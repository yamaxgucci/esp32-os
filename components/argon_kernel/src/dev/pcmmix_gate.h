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
 * And nobody is waited for when the sink is about to run dry.  A program that has
 * not the time to make its sound otherwise slowed everybody to its own pace: on
 * the S3-CAM a song beside a busy synthesizer went at 82 % of its speed (28 Dec
 * 2026).  Now the holes are its own.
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
#define AG_MIX_LEAST 2 /* periods in the sink, under which nobody is waited for */

typedef enum { AG_MIX_NOTHING, AG_MIX_WAIT, AG_MIX_GO } ag_mix_gate_t;

/* have: whole periods in its ring; quiet: how long ago it wrote last;
 * lead: for how long the sink has sound. */
static inline ag_mix_gate_t ag_mix_gate(const uint32_t *have, const int64_t *quiet_us, uint32_t n, int64_t period_us, int64_t lead_us)
{
    bool any = false, wait = false;
    for (uint32_t i = 0; i < n; i++) {
        any = any || have[i] != 0u;
        wait = wait || (have[i] == 0u && quiet_us[i] < AG_MIX_QUIET * period_us);
    }
    return !any ? AG_MIX_NOTHING : wait && lead_us >= AG_MIX_LEAST * period_us ? AG_MIX_WAIT : AG_MIX_GO;
}

#endif
