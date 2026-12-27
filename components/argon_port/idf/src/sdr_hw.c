/*
 * ArgonOS port: ESP-IDF - raw I/Q from the ESP32's own receiver.
 *
 * Espressif documents none of this.  The chip has a recorder for its factory
 * RF tests: it copies the receiver's samples into 32 or 64 KB of SRAM1 which the
 * CPU gives up meanwhile.  The register sequence is the one ESP-SDR worked out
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

#include <argon/port/mem.h>
#include <argon/port/wifi.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "soc/dport_access.h"
#include "soc/dport_reg.h"
#include "soc/soc.h"

#define WORDS    8192u /* 32 KB */
#define MARKER   0xa55aa55au
#define GUARD    64u /* words past the samples that must come back untouched */

/*
 * Where it can write, and the value that says so (DPORT_MAC_DUMP_MODE; found
 * by filling all 64 KB and looking, 27 Dec 2026 - the third value is both).
 * The upper one first: large blocks grow from the bottom of memory, and the
 * lower one is the first they reach.
 */
static const struct { uintptr_t at; uint32_t mode; } k_bank[2] = {
    {0x3fff0000u, 1u}, {0x3ffe8000u, 2u}};
static void    *s_bank;
static uint32_t s_mode;
static bool  s_nvs, s_loop;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/*
 * The radio and nothing above it.  ag_port_wifi_start brings up the network
 * too, and that leaves a thread, a queue and tables behind for good - 11 KB on
 * the CYD.  A receiver needs none of it, and gives back all it took.
 */
static ag_err_t radio_up(uint8_t channel)
{
    nvs_stats_t st;
    /* the PHY's calibration is kept there: a second less, and no test tones */
    s_nvs = nvs_get_stats(NULL, &st) == ESP_ERR_NVS_NOT_INITIALIZED &&
            nvs_flash_init() == ESP_OK;
    s_loop = esp_event_loop_create_default() == ESP_OK;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("wifi_init", ESP_LOG_WARN);
    const esp_err_t e = esp_wifi_init(&cfg);
    if (e != ESP_OK) {
        return (e == ESP_ERR_NO_MEM) ? -AG_ENOMEM : -AG_EIO;
    }
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK ||
        esp_wifi_start() != ESP_OK ||
        esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK ||
        esp_wifi_set_promiscuous(true) != ESP_OK ||
        esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        return -AG_EIO;
    }
    return AG_OK;
}

static void radio_down(void)
{
    (void)esp_wifi_set_promiscuous(false);
    (void)esp_wifi_stop();
    (void)esp_wifi_deinit();
    if (s_loop) {
        (void)esp_event_loop_delete_default();
    }
    if (s_nvs) {
        (void)nvs_flash_deinit();
    }
    s_loop = s_nvs = false;
}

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
    ag_port_wifi_status_t st;
    if (s_bank != NULL ||
        (ag_port_wifi_status(&st) == AG_OK && st.state != AG_WIFI_OFF)) {
        return -AG_EBUSY;
    }
    /* before the radio, whose buffers would settle in it */
    for (unsigned i = 0; i < 2u && s_bank == NULL; i++) {
        s_mode = k_bank[i].mode;
        s_bank = ag_port_mem_take_at(k_bank[i].at, WORDS * 4u);
    }
    if (s_bank == NULL) {
        return -AG_ENOMEM;
    }
    const ag_err_t err = radio_up(channel);
    if (err != AG_OK) {
        radio_down();
        ag_port_free(s_bank);
        s_bank = NULL;
        return err;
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
    /* the bank and not s_on: a process can be killed halfway through start */
    if (s_bank != NULL) {
        s_on = false;
        radio_down();
        ag_port_free(s_bank);
        s_bank = NULL;
    }
}

bool ag_port_sdr_busy(void) { return s_bank != NULL; }

ag_err_t ag_port_sdr_capture(uint32_t n, uint32_t msps, const uint32_t **out,
                             uint32_t *us)
{
    volatile uint32_t *const bank = (volatile uint32_t *)s_bank;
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

    /* Not to be switched out, or killed, with the memory given away. */
    portENTER_CRITICAL(&s_mux);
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
                        (s_mode << DPORT_MAC_DUMP_MODE_S));
    REG_WRITE(DUMP_BYTES, 0x03020100u);
    REG_WRITE(DUMP_CTRL, n | rate | BIT(31));

    const int64_t t0 = esp_timer_get_time();
    REG_SET_BIT(DUMP_CTRL, BIT(19));
    REG_CLR_BIT(DUMP_CTRL, BIT(19));
    while (!(REG_READ(DUMP_CTRL) & BIT(18)) &&
           esp_timer_get_time() - t0 < (int64_t)(200u + 2u * n / msps)) {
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
    portEXIT_CRITICAL(&s_mux);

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
    *out = (const uint32_t *)s_bank;
    return AG_OK;
}

#endif /* CONFIG_ARGON_SDR */
