/*
 * ArgonOS - when the mixer may take a period from everybody.
 *
 * It took one as soon as ANY program had one, and gave silence for the rest.
 * Two programs that both play to the end of their time write in turn, so each
 * period came out alone, half the sound was silence and there was twice as much
 * of it (28 Dec 2026, the sequencer and the synthesizer it plays).
 *
 * Now everybody who is playing is waited for.  Who is not - a program between
 * two effects, one that has stopped - is known by its having written nothing for
 * three periods, which is less than a sink keeps in hand.  A program that writes
 * in longer pieces than that is let go once or twice at first; what it writes
 * then stays over in its ring and is the reserve that stops it happening again.
 *
 * Who runs ahead of the others waits for room in its ring (mix_write_session).
 *
 * host-tests/test_pcmmix.c: the mixer whole, under programs of every kind.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PCMMIX_GATE_H
#define ARGON_PCMMIX_GATE_H

#include <stdbool.h>
#include <stdint.h>

#define AG_MIX_QUIET 3 /* periods */

typedef enum { AG_MIX_NOTHING, AG_MIX_WAIT, AG_MIX_GO } ag_mix_gate_t;

/* have: whole periods in its ring; quiet: how long ago it wrote last. */
static inline ag_mix_gate_t ag_mix_gate(const uint32_t *have, const int64_t *quiet_us, uint32_t n, int64_t period_us)
{
    bool any = false, wait = false;
    for (uint32_t i = 0; i < n; i++) {
        any = any || have[i] != 0u;
        wait = wait || (have[i] == 0u && quiet_us[i] < AG_MIX_QUIET * period_us);
    }
    return !any ? AG_MIX_NOTHING : wait ? AG_MIX_WAIT : AG_MIX_GO;
}

#endif
