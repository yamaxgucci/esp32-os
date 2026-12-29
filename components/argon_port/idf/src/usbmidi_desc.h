/* ArgonOS port - where a USB MIDI device's notes come out: its descriptors.
 * Host-tested (host-tests/test_midi.c).
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ARGON_USBMIDI_DESC_H
#define ARGON_USBMIDI_DESC_H
#include <stdint.h>

typedef struct {
    uint8_t  itf, ep; /* ep 0: it only takes notes                          */
    uint16_t mps;
    uint8_t  ep_out;  /* 0: it only gives them                              */
    uint16_t mps_out;
} usbmidi_in_t;

/* Every MIDIStreaming interface's IN and bulk OUT endpoint, the first of each;
 * how many such interfaces. */
uint32_t usbmidi_find(const uint8_t *cfg, uint32_t len, usbmidi_in_t *out,
                      uint32_t max);
#endif
