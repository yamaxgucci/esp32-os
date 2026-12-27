/*
 * ArgonOS port: ESP-IDF - raw I/Q from the ESP32's own receiver.
 *
 * Espressif documents none of this.  The chip has a recorder for its factory
 * RF tests: it copies the receiver's samples into 64 KB of SRAM1 which the CPU
 * gives up meanwhile.  The register sequence is the one ESP-SDR worked out
 * (https://github.com/ESPARGOS/esp-sdr, GPL-3.0-or-later, main/targets/esp32),
 * itself from adctrig() in ESP-IDF's librftest.a; the same register, address
 * and marker are in the ESP-IDF 5.5.5 copy of that library.
 *
 * Only Wi-Fi channels, on purpose: the driver tunes and calibrates those, and
 * nothing here has to reach into the synthesiser.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_SDR) && CONFIG_ARGON_SDR

#include <stdbool.h>

#include <argon/port/sdr.h>
#include <argon/port/wifimon.h>

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "heap_memory_layout.h"
#include "soc/dport_access.h"
#include "soc/dport_reg.h"
#include "soc/soc.h"

#define BANK_LO  0x3ffe8000
#define BANK_HI  0x3fff8000
#define WORDS    16384u
#define MARKER   0xa55aa55au
#define GUARD    64u /* words past the samples that must come back untouched */

/* Nobody else's, in either address window: the recorder overwrites it. */
SOC_RESERVE_MEMORY_REGION(BANK_LO, BANK_HI, argon_sdr);

#define DUMP_CTRL   0x60033d90u
#define DUMP_STATUS 0x60033d94u
#define DUMP_BYTES  0x60033dc4u
#define ADC_CTRL    0x3ff460a0u
#define ADC_ON      (BIT(9) | BIT(8))
#define RX_GAIN     0x3ff5c02cu

extern void     rom_pbus_workmode(void);
extern void     rom_pbus_xpd_rx_on(int);
extern void     rom_pbus_xpd_tx_off(void);
extern void     rom_set_rxclk_en(int);
extern unsigned rom_chip_i2c_readReg(unsigned, unsigned, unsigned);
extern void     rom_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);

static bool s_on;

ag_err_t ag_port_sdr_start(uint8_t channel)
{
    if (channel < 1u || channel > 13u) {
        return -AG_EINVAL;
    }
    const ag_err_t err = ag_port_wifi_mon_start();
    if (err != AG_OK) {
        return err;
    }
    if (esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        return -AG_EIO;
    }
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    rom_set_rxclk_en(1);
    REG_CLR_BIT(RX_GAIN, BIT(23)); /* the receiver's own gain control */
    s_on = true;
    return AG_OK;
}

void ag_port_sdr_stop(void)
{
    if (s_on) {
        s_on = false;
        (void)ag_port_wifi_mon_stop();
    }
}

ag_err_t ag_port_sdr_capture(uint32_t n, uint32_t msps, const uint32_t **out,
                             uint32_t *us)
{
    volatile uint32_t *const bank = (volatile uint32_t *)BANK_LO;
    uint32_t                 rate;

    if (!s_on) {
        return -AG_ENODEV;
    }
    if (n < 256u || n > AG_SDR_MAX_SAMPLES) {
        return -AG_EINVAL;
    }
    switch (msps) {
    case 80: rate = 0; break;
    case 40: rate = BIT(15); break;
    case 16: rate = BIT(16); break;
    default: return -AG_EINVAL;
    }

    REG_WRITE(DUMP_CTRL, 0);
    const uint32_t end = (n + GUARD < WORDS) ? n + GUARD : WORDS;
    for (uint32_t i = 0; i < end; i++) {
        bank[i] = MARKER;
    }

    /* The receive filter wide open: a Wi-Fi channel is 20 MHz of it. */
    unsigned filt[2];
    for (unsigned k = 0; k < 2u; k++) {
        filt[k] = rom_chip_i2c_readReg(0x67, 1, 1u + k);
        rom_chip_i2c_writeReg(0x67, 1, 1u + k, filt[k] & 0x80u);
    }
    const uint32_t adc = DPORT_REG_READ(ADC_CTRL) & ADC_ON;
    DPORT_REG_WRITE(ADC_CTRL, DPORT_REG_READ(ADC_CTRL) | ADC_ON);
    esp_rom_delay_us(2);

    const uint32_t owner = DPORT_REG_READ(DPORT_IRAM_DRAM_AHB_SEL_REG);
    const uint32_t bytes = REG_READ(DUMP_BYTES);
    DPORT_REG_WRITE(DPORT_IRAM_DRAM_AHB_SEL_REG,
                    (owner & ~DPORT_MAC_DUMP_MODE_M) |
                        (3u << DPORT_MAC_DUMP_MODE_S));
    REG_WRITE(DUMP_BYTES, 0x03020100u);
    REG_WRITE(DUMP_CTRL, n | rate | BIT(31));

    const int64_t t0 = esp_timer_get_time();
    REG_SET_BIT(DUMP_CTRL, BIT(19));
    REG_CLR_BIT(DUMP_CTRL, BIT(19));
    while (!(REG_READ(DUMP_CTRL) & BIT(18)) &&
           esp_timer_get_time() - t0 < 20000) {
    }
    const bool     done = (REG_READ(DUMP_CTRL) & BIT(18)) != 0;
    const uint32_t count = REG_READ(DUMP_STATUS) & 0x7fffu;
    const uint32_t took = (uint32_t)(esp_timer_get_time() - t0);

    REG_WRITE(DUMP_CTRL, 0);
    esp_rom_delay_us(10);
    DPORT_REG_WRITE(DPORT_IRAM_DRAM_AHB_SEL_REG, owner);
    REG_WRITE(DUMP_BYTES, bytes);
    DPORT_REG_WRITE(ADC_CTRL, (DPORT_REG_READ(ADC_CTRL) & ~ADC_ON) | adc);
    for (unsigned k = 0; k < 2u; k++) {
        rom_chip_i2c_writeReg(0x67, 1, 1u + k, filt[k]);
    }

    if (us != NULL) {
        *us = took;
    }
    if (!done || count != n) {
        return -AG_ETIMEDOUT;
    }
    for (uint32_t i = 0; i < end; i++) {
        if ((bank[i] == MARKER) != (i >= n)) {
            return -AG_EIO;
        }
    }
    *out = (const uint32_t *)BANK_LO;
    return AG_OK;
}

void *ag_port_sdr_spare(uint32_t *bytes)
{
    const uint32_t used = (AG_SDR_SPARE_AFTER + GUARD) * 4u;
    *bytes = WORDS * 4u - used;
    return (void *)(BANK_LO + used);
}

#endif /* CONFIG_ARGON_SDR */
