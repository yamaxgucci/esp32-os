/*
 * ArgonOS port - where a USB MIDI device's notes come out, and go in: its descriptors.
 *
 * Class audio, subclass MIDIStreaming, bulk or interrupt IN, bulk OUT.  Only the setting
 * every interface wakes up in (0) is looked at: a MIDI 2.0 device keeps its
 * MIDI 1.0 there on purpose, and it needs no request to be chosen.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "usbmidi_desc.h"

#include <stdbool.h>

uint32_t usbmidi_find(const uint8_t *cfg, uint32_t len, usbmidi_in_t *out,
                      uint32_t max)
{
    uint32_t n = 0;
    bool     midi = false; /* inside such an interface                      */
    bool     open = false; /* and out[n - 1] is it                          */
    uint8_t  itf = 0;

    for (uint32_t at = 0; at + 2u <= len; at += cfg[at]) {
        const uint8_t *d = cfg + at;
        if (d[0] < 2u || at + d[0] > len) {
            break; /* a length that leads nowhere, or out of the block */
        }
        if (d[1] == 4u && d[0] >= 9u) { /* interface */
            itf = d[2];
            midi = d[3] == 0u && d[5] == 1u && d[6] == 3u;
            open = false;
        } else if (d[1] == 5u && d[0] >= 7u && midi) { /* endpoint */
            const uint8_t  kind = d[3] & 3u;
            const uint16_t mps = (uint16_t)((d[4] | d[5] << 8) & 0x7FF);
            const bool     in = (d[2] & 0x80u) != 0u;
            if (mps < (in ? 1u : 4u) || !(kind == 2u || (in && kind == 3u))) {
                continue;
            }
            if (!open) {
                if (n == max) {
                    break;
                }
                out[n++] = (usbmidi_in_t){ .itf = itf };
                open = true;
            }
            if (in && out[n - 1u].ep == 0u) {
                out[n - 1u].ep = d[2];
                out[n - 1u].mps = mps;
            } else if (!in && out[n - 1u].ep_out == 0u) {
                out[n - 1u].ep_out = d[2];
                out[n - 1u].mps_out = mps;
            }
        }
    }
    return n;
}
