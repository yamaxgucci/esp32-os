/*
 * ArgonOS port: ESP-IDF - the station's frames, lent to somebody else.
 *
 * Private to the port: wifi_hw.c owns the station and its netif, usbnet_hw.c
 * borrows the frames for a computer at the end of a USB cable.  Nothing above
 * the port sees this.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_IDF_WIFI_DIVERT_H
#define ARGON_PORT_IDF_WIFI_DIVERT_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

/*
 * A frame the station received, whole Ethernet header and all.  Called on the
 * radio's own task: copy what is wanted and return - the buffer is the driver's
 * and is given back the moment this returns.
 */
typedef void (*ag_port_wifi_frame_fn)(const void *frame, uint16_t len);

/* The station associated (true) or lost its network (false). */
typedef void (*ag_port_wifi_link_fn)(bool up);

/*
 * From now on every frame for the station goes to `frame` and none to this
 * board's IP stack, and `link` hears every association and loss - once at
 * once, with the state as it is.  NULL, NULL gives the frames back to the
 * netif.  -AG_ENODEV while the radio is off.
 */
ag_err_t ag_port_wifi_sta_divert(ag_port_wifi_frame_fn frame,
                                 ag_port_wifi_link_fn link);

/*
 * One Ethernet frame out on the air as the station, source address and all.
 * -AG_ENODEV when not associated, -AG_EAGAIN when the radio's queue is full
 * (the frame is dropped; TCP above it will send it again).
 */
ag_err_t ag_port_wifi_sta_send(const void *frame, uint16_t len);

#endif /* ARGON_PORT_IDF_WIFI_DIVERT_H */
