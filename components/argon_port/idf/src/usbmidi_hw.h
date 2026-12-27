/* ArgonOS port - what usb_hw.c tells the MIDI client: a device has come
 * (looked at on usb_hw's client and task), and the host is about to go.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ARGON_USBMIDI_HW_H
#define ARGON_USBMIDI_HW_H
#include <stdint.h>
#include "usb/usb_host.h"
void ag_usbmidi_look(usb_host_client_handle_t client, uint8_t addr);
void ag_usbmidi_down(void);
#endif
