/*
 * ArgonOS - the battery, as far as the board can tell.
 *
 * Most boards with a cell on them have no fuel gauge: a divider into an ADC
 * pin is all, and that is what [battery] in BOARD.CFG describes.  So the
 * voltage is measured; the charge is an estimate from it; whether it is
 * charging is inferred from a USB host being there; and the capacity is
 * whatever the board's file says, because nothing on the board can know it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_BATTERY_H
#define ARGON_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

typedef enum {
    AG_BATTERY_UNKNOWN = 0, /* no USB host to judge by                       */
    AG_BATTERY_DISCHARGING, /* nothing on the USB socket that sends frames   */
    AG_BATTERY_CHARGING,    /* a USB host, and the cell below full           */
    AG_BATTERY_FULL,        /* a USB host, and the cell at full voltage -
                             * full, or the last of a charge: the charger
                             * holds that voltage through both             */
} ag_battery_state_t;

typedef struct {
    int32_t            mv;           /* at the cell                          */
    int32_t            pin_mv;       /* at the ADC pin, before the divider   */
    uint8_t            pct;          /* 0..100, from the voltage             */
    bool               calibrated;   /* the chip's ADC calibration was used  */
    ag_battery_state_t state;
    uint32_t           capacity_mah; /* [battery] capacity_mah; 0 not given  */
    uint32_t           full_mv;      /* [battery] full_mv                    */
    int                pin;
} ag_battery_t;

/* -AG_ENODEV when BOARD.CFG has no [battery], -AG_ENOTSUP without an ADC. */
ag_err_t ag_battery_read(ag_battery_t *out);

#endif /* ARGON_BATTERY_H */
