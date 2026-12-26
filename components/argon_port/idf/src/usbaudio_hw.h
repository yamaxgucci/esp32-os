/* ArgonOS port - what usb_hw.c calls when the USB host comes up and goes down.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ARGON_USBAUDIO_HW_H
#define ARGON_USBAUDIO_HW_H
void ag_usbaudio_up(void);
void ag_usbaudio_down(void); /* before the host library goes */
#endif
