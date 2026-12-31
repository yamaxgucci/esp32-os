/*
 * ArgonOS - the pull from the bottom edge of the glass that means "home".
 *
 * Only the arithmetic: events in, an answer out, no clock and no kernel, so
 * that a host test can put a finger through it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_EDGEPULL_H
#define ARGON_EDGEPULL_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

typedef struct {
    int16_t  x0, y0;
    uint32_t t0;     /* when it came down, and then when it left the edge */
    uint8_t  state;
    bool     mouse;  /* it moves without touching, so it is not a finger  */
} ag_edgepull_t;

/* How long a finger rests at the edge of a program that keeps its edges. */
#define AG_EDGEPULL_REST_MS 500u

/*
 * One pointer event, in pixels of a surface w by h.  True on the event that
 * completes the pull; the rest of that touch is then `taken` until it ends.
 * `rest`: the program has asked for its edges, so the finger must rest first.
 */
bool ag_edgepull_feed(ag_edgepull_t *e, const ag_event_t *ev, uint32_t now_ms,
                      uint16_t w, uint16_t h, bool rest);

/* The touch belongs to the system by now: the program is not to see it. */
bool ag_edgepull_taken(const ag_edgepull_t *e);

#endif /* ARGON_EDGEPULL_H */
