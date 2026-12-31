/*
 * ArgonOS - the pull from the bottom edge (argon/edgepull.h).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <argon/edgepull.h>

static bool at(ag_edgepull_t *e, int type, int x, int y, uint32_t t, bool rest)
{
    ag_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.ptr.x = (int16_t)x;
    ev.ptr.y = (int16_t)y;
    return ag_edgepull_feed(e, &ev, t, 320, 240, rest);
}

/* A line drawn in ten steps, `hold` ms at its beginning; how often it fired. */
static int drag(ag_edgepull_t *e, int x0, int y0, int x1, int y1, uint32_t ms,
                uint32_t hold, bool rest)
{
    int n = at(e, AG_EV_POINTER_DOWN, x0, y0, 1000, rest);
    for (int i = 1; i <= 10; i++) {
        n += at(e, AG_EV_POINTER_MOVE, x0 + (x1 - x0) * i / 10,
                y0 + (y1 - y0) * i / 10, 1000 + hold + ms * (uint32_t)i / 10, rest);
    }
    return n;
}

void run_edgepull_tests(void)
{
    ag_edgepull_t e;
    memset(&e, 0, sizeof(e));

    AG_CHECK(drag(&e, 160, 230, 165, 90, 200, 0, false) == 1);
    AG_CHECK(ag_edgepull_taken(&e));
    (void)at(&e, AG_EV_POINTER_UP, 165, 90, 1300, false);
    AG_CHECK(!ag_edgepull_taken(&e));

    /* the kernel counts wrapped milliseconds */
    (void)at(&e, AG_EV_POINTER_DOWN, 160, 235, 0xFFFFFFF0u, false);
    (void)at(&e, AG_EV_POINTER_MOVE, 160, 200, 0x10u, false);
    AG_CHECK(at(&e, AG_EV_POINTER_MOVE, 160, 100, 0x60u, false));
    (void)at(&e, AG_EV_POINTER_UP, 160, 100, 0x70u, false);

    AG_CHECK(drag(&e, 160, 180, 160, 40, 200, 0, false) == 0);  /* not the edge */
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, false);
    AG_CHECK(drag(&e, 160, 230, 160, 170, 200, 0, false) == 0); /* too short */
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, false);
    AG_CHECK(drag(&e, 40, 230, 280, 100, 200, 0, false) == 0);  /* aslant */
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, false);
    AG_CHECK(drag(&e, 160, 230, 160, 90, 2500, 0, false) == 0); /* a slow drag */
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, false);

    /* a console in cells: 40 by 30 */
    ag_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = AG_EV_POINTER_DOWN;
    ev.ptr.x = 20;
    ev.ptr.y = 28;
    int n = ag_edgepull_feed(&e, &ev, 1000, 40, 30, false);
    ev.type = AG_EV_POINTER_MOVE;
    for (int y = 26; y >= 12; y -= 2) {
        ev.ptr.y = (int16_t)y;
        n += ag_edgepull_feed(&e, &ev, 1200, 40, 30, false);
    }
    AG_CHECK(n == 1);
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, false);

    /* a program that keeps its edges: only after a rest */
    AG_CHECK(drag(&e, 160, 230, 160, 90, 200, 0, true) == 0);
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, true);
    AG_CHECK(drag(&e, 160, 230, 160, 90, 200, 600, true) == 1);
    (void)at(&e, AG_EV_POINTER_UP, 0, 0, 0, true);

    /* a mouse is seen moving with no button down, and drags are its own */
    (void)at(&e, AG_EV_POINTER_MOVE, 160, 236, 900, false);
    AG_CHECK(drag(&e, 160, 236, 160, 90, 200, 0, false) == 0);
}
