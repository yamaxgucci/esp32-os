/*
 * ArgonOS - the battery, read from the [battery] section of BOARD.CFG.
 *
 *   [battery]
 *   pin           = 4      ; the ADC pin the divider feeds
 *   scale_permille = 3022  ; cell volts per pin volt, x1000 (a 1:3 divider,
 *                          ; with the vendor's own correction)
 *   full_mv       = 4200   ; what the charger stops at
 *   capacity_mah  = 0      ; the cell's, when somebody has written it down
 *
 * The charge is read off the open-circuit curve of a lithium-ion cell.  It is
 * an estimate twice over: a cell under load reads low, and one on the charger
 * reads high - a cell at 60% on the charger looks like 80%.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/battery.h>

#include <argon/cfg.h>
#include <argon/ioclaim.h>
#include <argon/proc.h>
#include <argon/port/io.h>
#include <argon/port/uart.h>

#include "core/sysconfig.h"

/* Open-circuit volts of a lithium-ion cell against its charge, a typical curve. */
static const struct {
    uint16_t mv;
    uint8_t  pct;
} k_curve[] = {
    {4200, 100}, {4150, 95}, {4110, 90}, {4080, 85}, {4020, 80}, {3980, 75},
    {3950, 70},  {3910, 65}, {3870, 60}, {3850, 55}, {3840, 50}, {3820, 45},
    {3800, 40},  {3790, 35}, {3770, 30}, {3750, 25}, {3730, 20}, {3710, 15},
    {3690, 10},  {3610, 5},  {3270, 0},
};

static uint8_t pct_of(int32_t mv)
{
    const uint32_t n = sizeof(k_curve) / sizeof(k_curve[0]);
    if (mv >= k_curve[0].mv) {
        return 100;
    }
    for (uint32_t i = 1; i < n; i++) {
        if (mv >= k_curve[i].mv) {
            const int32_t hi = k_curve[i - 1].mv, lo = k_curve[i].mv;
            const int32_t p = k_curve[i].pct +
                              (int32_t)(k_curve[i - 1].pct - k_curve[i].pct) *
                                  (mv - lo) / (hi - lo);
            return (uint8_t)p;
        }
    }
    return 0;
}

ag_err_t ag_battery_read(ag_battery_t *out)
{
    if (out == NULL) {
        return -AG_EINVAL;
    }
    const ag_cfg_t *cfg = ag_sysconfig();
    const int pin = (int)ag_cfg_get_int(cfg, "battery.pin", -1);
    if (pin < 0) {
        return -AG_ENODEV;
    }
#if AG_PORT_HAS_ADC
    int ch = -1;
    for (int c = 0; c < AG_PORT_ADC_CHANNELS; c++) {
        if (AG_PORT_ADC_GPIO(c) == pin) {
            ch = c;
            break;
        }
    }
    if (ch < 0) {
        return -AG_ENOTSUP; /* not an ADC pin on this chip */
    }
    const ag_err_t claimed = ag_io_claim(pin, AG_PID_KERNEL, "battery");
    if (claimed != AG_OK) {
        return claimed;
    }

    /* Sixteen readings: one is a few millivolts of noise either way. */
    int32_t sum = 0;
    int     n = 0;
    bool    cal = true;
    for (int i = 0; i < 16; i++) {
        int32_t v = ag_port_adc_read_mv(ch);
        if (v == -AG_ENOTSUP) {
            /* No calibration: the raw count on a straight line to 3.1 V. */
            const int32_t raw = ag_port_adc_read(ch);
            if (raw < 0) {
                return raw;
            }
            v = raw * 3100 / 4095;
            cal = false;
        } else if (v < 0) {
            return v;
        }
        sum += v;
        n++;
    }
    const int32_t pin_mv = sum / n;
    const int32_t scale = (int32_t)ag_cfg_get_int(cfg, "battery.scale_permille", 2000);

    out->pin = pin;
    out->pin_mv = pin_mv;
    out->mv = pin_mv * scale / 1000;
    out->calibrated = cal;
    out->pct = pct_of(out->mv);
    out->full_mv = (uint32_t)ag_cfg_get_int(cfg, "battery.full_mv", 4200);
    out->capacity_mah = (uint32_t)ag_cfg_get_int(cfg, "battery.capacity_mah", 0);

    const int host = ag_port_uart_host_present(AG_PORT_UART_CONSOLE);
    if (host < 0) {
        out->state = AG_BATTERY_UNKNOWN;
    } else if (host == 0) {
        out->state = AG_BATTERY_DISCHARGING;
    } else if (out->mv >= (int32_t)out->full_mv - 50) {
        out->state = AG_BATTERY_FULL;
    } else {
        out->state = AG_BATTERY_CHARGING;
    }
    return AG_OK;
#else
    return -AG_ENOTSUP;
#endif
}
