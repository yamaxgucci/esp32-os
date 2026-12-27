/*
 * eUICC - APDUs over a cable of bytes: the card is on one end (ESIM.AXE), a PC
 * with an LPA on the other (tools/esim/bridge.py).
 *
 *   "eu"  type  seq  length (2, low first)  payload  CRC-16 (2, low first)
 *
 * The CRC is CCITT, 0x1021 from 0xFFFF, over everything from the type on.  The
 * PC asks and the card answers with the same seq and the type in small letters:
 *
 *   H  hello             h  version, state (EU_OK...), EID
 *   R  reset the card    r
 *   A  a command APDU    a  the response
 *   Q  done with it      q  and the console has its port back
 *
 * The PC sends a question again when no answer comes, with the same seq.  The
 * card then repeats the answer and does not do the thing twice: an APDU done
 * twice would break a chain of STORE DATA.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_WIRE_H
#define EU_WIRE_H

#include <stddef.h>
#include <stdint.h>

#define EU_WIRE_PAYLOAD 264
#define EU_WIRE_MAX (EU_WIRE_PAYLOAD + 8)
#define EU_WIRE_VERSION 1

typedef struct {
    uint32_t n, bad;
    uint8_t  b[EU_WIRE_MAX];
} eu_wire_t;

/* One byte in.  1: a whole frame, its type in b[2], its seq in b[3], its
 * payload from b[6] and *len bytes of it; good until the next byte. */
int eu_wire_feed(eu_wire_t *r, uint8_t byte, uint32_t *len);

/* A frame around `len` bytes; `out` has room for EU_WIRE_MAX.  Its size. */
uint32_t eu_wire_frame(uint8_t *out, uint8_t type, uint8_t seq,
                       const void *payload, uint32_t len);

#endif /* EU_WIRE_H */
