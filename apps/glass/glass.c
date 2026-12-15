/*
 * ArgonOS - is the neighbour's glass this board's screen, and does a finger
 * on it come back?
 *
 *   run c:\glass.axe
 *
 * Written 11 November 2026 for the pedal on two boards, where both halves of
 * that question were open at once and the amplifier could answer neither.
 * STOMP draws its knobs if it has a screen and prints them as text if it has
 * not, and from the console those two look alike; and when it did stay silent
 * there was no way to tell a screen that was never acquired from a screen
 * that was acquired and painted where nobody was looking.  So: say the number
 * acquire returned, say the size it gave, put something unmistakable on the
 * glass, and time the pass - the whole picture over the wire is the cost that
 * decides whether a picture over this wire is worth having at all.
 *
 * Then every pointer event draws a square where the finger was, and prints
 * it.  A dot under the finger on the far board's glass is the whole claim.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>

AG_APP("GLASS", "1.0", "argon", 0);

#define RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

int ag_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    ag_gfxinfo_t info;
    const ag_err_t got = ag_gfx_acquire(&info);
    if (got != AG_OK) {
        ag_printf("glass: acquire said %d - no screen here\n", (int)got);
        /*
         * WHICH OF THE THREE WAYS IT FAILED.  -19 comes back from a board
         * with no display configured at all, from one whose only screen is
         * the neighbour's and could not be opened over the wire, and from
         * one where the open worked and the far end answered no size - and
         * the number alone cannot tell them apart.  So ask the registry
         * what it has, open each by name, and print what each step said.
         */
        for (uint32_t i = 0;; i++) {
            ag_devinfo_t d;
            if (ag_dev_enumerate(i, AG_DEV_DISPLAY, &d) != AG_OK) {
                if (i == 0) {
                    ag_printf("glass: not one display device in the registry\n");
                }
                break;
            }
            const ag_handle_t h = ag_dev_open(d.name);
            ag_printf("glass: %s (%s): open said %d\n", d.name,
                      d.driver, (int)h);
            if (h >= 0) {
                (void)ag_dev_close(h);
            }
        }
        return 1;
    }
    ag_printf("glass: %ux%u, stride %u, direct %d, double %d\n",
              (unsigned)info.width, (unsigned)info.height,
              (unsigned)info.stride, (int)info.direct, (int)info.double_buf);

    const int w = (int)info.width;
    const int h = (int)info.height;

    /* A whole picture, timed.  Drawing and sending are separate costs and the
     * second one is the wire's, so they are printed apart. */
    const uint32_t t0 = ag_millis();
    ag_gfx_clear(RGB(10, 14, 40));
    ag_gfx_fill_rect(0, 0, (uint16_t)(w / 3), (uint16_t)(h / 2), RGB(220, 60, 60));
    ag_gfx_fill_rect((int16_t)(w / 3), 0, (uint16_t)(w / 3), (uint16_t)(h / 2),
                     RGB(60, 200, 90));
    ag_gfx_fill_rect((int16_t)(2 * w / 3), 0, (uint16_t)(w - 2 * w / 3),
                     (uint16_t)(h / 2), RGB(80, 120, 240));
    ag_gfx_text(6, (int16_t)(h / 2 + 8), "GLASS - poke me", RGB(240, 240, 240),
                AG_GFX_TRANS);
    const uint32_t t1 = ag_millis();
    ag_gfx_flush(0, 0, info.width, info.height);
    const uint32_t t2 = ag_millis();
    ag_printf("glass: drawn in %u ms, the whole picture sent in %u ms\n",
              (unsigned)(t1 - t0), (unsigned)(t2 - t1));

    ag_printf("glass: poke the screen; q or 60 s of nothing ends it\n");

    int32_t seen = 0;
    for (;;) {
        ag_event_t ev;
        if (!ag_poll_event(&ev, 60000u)) {
            ag_printf("glass: nothing for 60 s, stopping\n");
            break;
        }
        if (ev.type == AG_EV_POINTER_DOWN || ev.type == AG_EV_POINTER_MOVE ||
            ev.type == AG_EV_POINTER_UP) {
            const int x = (int)ev.ptr.x, y = (int)ev.ptr.y;
            ag_printf("ptr %s x=%d y=%d buttons=%u\n",
                      (ev.type == AG_EV_POINTER_DOWN)   ? "down"
                      : (ev.type == AG_EV_POINTER_UP) ? "up"
                                                      : "move",
                      x, y, (unsigned)ev.ptr.buttons);
            const uint32_t ink = (ev.type == AG_EV_POINTER_UP)
                                     ? RGB(240, 200, 60)
                                     : RGB(255, 255, 255);
            int bx = x - 6, by = y - 6;
            if (bx < 0) { bx = 0; }
            if (by < 0) { by = 0; }
            if (bx > w - 12) { bx = w - 12; }
            if (by > h - 12) { by = h - 12; }
            ag_gfx_fill_rect((int16_t)bx, (int16_t)by, 12, 12, ink);
            /* Only the square travels: the wire is 115200 baud and a whole
             * picture on it is seconds, so a dot that costs a whole frame
             * would answer the finger long after the finger had gone. */
            ag_gfx_flush((uint16_t)bx, (uint16_t)by, 12, 12);
            seen++;
        } else if (ev.type == AG_EV_CHAR && ev.key.unicode == (uint32_t)'q') {
            break;
        } else if (ev.type == AG_EV_KEY_DOWN) {
            ag_printf("key down code=0x%04x uni=0x%x\n",
                      (unsigned)ev.key.keycode, (unsigned)ev.key.unicode);
        }
    }
    ag_printf("glass: %d pokes\n", (int)seen);
    ag_gfx_release();
    return 0;
}
