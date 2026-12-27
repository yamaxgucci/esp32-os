/*
 * eUICC - the cable.  See eu_wire.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "eu_wire.h"

#include <string.h>

static uint16_t crc16(const uint8_t *p, uint32_t n)
{
    uint16_t c = 0xFFFF;
    while (n-- > 0) {
        c ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) {
            c = (uint16_t)((c & 0x8000) != 0 ? c << 1 ^ 0x1021 : c << 1);
        }
    }
    return c;
}

int eu_wire_feed(eu_wire_t *r, uint8_t byte, uint32_t *len)
{
    if (r->n == 0 && byte != 'e') {
        return 0;
    }
    if (r->n == 1 && byte != 'u') {
        r->n = byte == 'e';
        return 0;
    }
    r->b[r->n++] = byte;
    if (r->n < 6) {
        return 0;
    }
    const uint32_t k = r->b[4] | (uint32_t)r->b[5] << 8;
    if (k > EU_WIRE_PAYLOAD) {
        r->n = 0;
        r->bad++;
        return 0;
    }
    if (r->n < k + 8) {
        return 0;
    }
    r->n = 0;
    if (crc16(r->b + 2, k + 4) !=
        (uint16_t)(r->b[k + 6] | (uint16_t)r->b[k + 7] << 8)) {
        r->bad++;
        return 0;
    }
    *len = k;
    return 1;
}

uint32_t eu_wire_frame(uint8_t *out, uint8_t type, uint8_t seq,
                       const void *payload, uint32_t len)
{
    out[0] = 'e';
    out[1] = 'u';
    out[2] = type;
    out[3] = seq;
    out[4] = (uint8_t)len;
    out[5] = (uint8_t)(len >> 8);
    if (len > 0) {
        memcpy(out + 6, payload, len);
    }
    const uint16_t c = crc16(out + 2, len + 4);
    out[6 + len] = (uint8_t)c;
    out[7 + len] = (uint8_t)(c >> 8);
    return len + 8;
}
