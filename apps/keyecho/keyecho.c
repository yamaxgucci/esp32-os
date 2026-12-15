/*
 * ArgonOS - say what arrives at the keyboard, and from where.
 *
 *   run t:\keyecho.axe            until `q`, or thirty seconds of silence
 *   run t:\keyecho.axe 5          five events, then stop
 *
 * It exists because input is the one thing that did not cross the wire.
 * Screen, text, sound, files and whole running programs went between boards;
 * a key did not, so a program on the board with the codec could be watched
 * from the board with the screen and not used (10 Nov 2026, NP_OP_IN).  A
 * claim like "the touch reaches the other board now" needs something whose
 * output is unambiguous, and the amplifier's panel is not that: it answers a
 * knob with a shade of a pixel.
 *
 * One line per event, in a shape a test can match:
 *
 *   key down code=0x0004 uni=0x61 mods=0x0000
 *   key char uni=0x71
 *   ptr down x=120 y=64 buttons=1
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>

AG_APP("KEYECHO", "1.0", "argon", 0);

static const char *kind_of(ag_event_type_t t)
{
    switch (t) {
    case AG_EV_KEY_DOWN:
        return "key down";
    case AG_EV_KEY_UP:
        return "key up";
    case AG_EV_CHAR:
        return "key char";
    case AG_EV_POINTER_DOWN:
        return "ptr down";
    case AG_EV_POINTER_UP:
        return "ptr up";
    case AG_EV_POINTER_MOVE:
        return "ptr move";
    case AG_EV_WHEEL:
        return "wheel";
    default:
        return NULL;
    }
}

int ag_main(int argc, char **argv)
{
    int32_t want = 0;
    if (argc > 1 && argv[1] != 0) {
        /* No atoi in the SDK, and one line is cheaper than a shim. */
        const char *p = argv[1];
        while (*p >= '0' && *p <= '9') {
            want = want * 10 + (*p++ - '0');
        }
    }
    int32_t seen = 0;

    ag_printf("keyecho: ready%s\n", (want > 0) ? "" : " (q to stop)");

    for (;;) {
        ag_event_t ev;
        /*
         * Thirty seconds, so a run nobody types at ends by itself rather
         * than holding a slot - this is used from a test harness as often
         * as by a person.
         */
        if (!ag_poll_event(&ev, 30000u)) {
            ag_printf("keyecho: nothing for 30 s, stopping\n");
            break;
        }
        const char *kind = kind_of(ev.type);
        if (kind == NULL) {
            continue;
        }
        if (ev.type == AG_EV_KEY_DOWN || ev.type == AG_EV_KEY_UP) {
            ag_printf("%s code=0x%04x uni=0x%x mods=0x%04x\n", kind,
                      (unsigned)ev.key.keycode, (unsigned)ev.key.unicode,
                      (unsigned)ev.key.mods);
        } else if (ev.type == AG_EV_CHAR) {
            ag_printf("%s uni=0x%x\n", kind, (unsigned)ev.key.unicode);
        } else {
            ag_printf("%s x=%d y=%d buttons=%u\n", kind, (int)ev.ptr.x,
                      (int)ev.ptr.y, (unsigned)ev.ptr.buttons);
        }
        seen++;
        if (want > 0 && seen >= want) {
            break;
        }
        if (want <= 0 && ev.type == AG_EV_CHAR && ev.key.unicode == (uint32_t)'q') {
            break;
        }
    }
    ag_printf("keyecho: %d events\n", (int)seen);
    return 0;
}
