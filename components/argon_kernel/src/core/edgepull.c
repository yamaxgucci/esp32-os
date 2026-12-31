/*
 * ArgonOS - the pull from the bottom edge.  See argon/edgepull.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/edgepull.h>

enum { E_UP = 0, E_EDGE, E_GOING, E_NOT, E_TAKEN };

#define TIME_MS 700u /* from the edge to the end of it: slower is a drag */

static int32_t mag(int32_t v) { return v < 0 ? -v : v; }

bool ag_edgepull_taken(const ag_edgepull_t *e) { return e->state == E_TAKEN; }

bool ag_edgepull_feed(ag_edgepull_t *e, const ag_event_t *ev, uint32_t now_ms,
                      uint16_t w, uint16_t h, bool rest)
{
    if (ev->ptr.slot != 0) {
        return false; /* the second finger of a chord */
    }
    if (ev->type == AG_EV_POINTER_UP) {
        e->state = E_UP;
        return false;
    }
    if (ev->type == AG_EV_POINTER_DOWN) {
        /* A tenth of the glass: a resistive one is at its worst at the edges. */
        const bool edge = h != 0 && w != 0 && !e->mouse &&
                          ev->ptr.y >= (int32_t)h - (int32_t)h / 9;
        e->state = edge ? E_EDGE : E_NOT;
        e->x0 = ev->ptr.x;
        e->y0 = ev->ptr.y;
        e->t0 = now_ms;
        e->mouse = false; /* asked anew each time: a press may have been lost */
        return false;
    }
    if (ev->type != AG_EV_POINTER_MOVE) {
        return false;
    }
    if (e->state == E_UP) {
        e->mouse = true;
        return false;
    }
    const int32_t up = (int32_t)e->y0 - ev->ptr.y;
    const int32_t aside = mag((int32_t)ev->ptr.x - e->x0);
    if (e->state == E_EDGE && (up > h / 20 || aside > h / 20)) {
        e->state = (rest && now_ms - e->t0 < AG_EDGEPULL_REST_MS) ? E_NOT : E_GOING;
        e->t0 = now_ms;
    }
    if (e->state != E_GOING) {
        return false;
    }
    if (now_ms - e->t0 > TIME_MS || aside > h / 12 + (up > 0 ? up / 2 : 0)) {
        e->state = E_NOT;
        return false;
    }
    if (up < (int32_t)h * 2 / 5) {
        return false;
    }
    e->state = E_TAKEN;
    return true;
}
