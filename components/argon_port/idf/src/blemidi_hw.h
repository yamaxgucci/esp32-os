/* ArgonOS port - what bt_hw.c tells the BLE-MIDI central (blemidi_hw.c).
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ARGON_BLEMIDI_HW_H
#define ARGON_BLEMIDI_HW_H
#include <stdbool.h>
void ag_blemidi_up(void);         /* the radio's host runs                    */
void ag_blemidi_down(void);       /* and is about to stop                     */
void ag_blemidi_ended(void);      /* and has                                  */
void ag_blemidi_yield(bool on);   /* a scan or a connection of someone else's */
#endif
