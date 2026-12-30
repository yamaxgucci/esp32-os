/*
 * ag_mixwait - a synthesizer's side of ag_mixpos.h: notes that came early, with
 * the place in the mixer's sound where they are to begin, wait for it here.
 *
 * The thread that reads MIDI makes a stamp of the message 0xAF and hands it on
 * with the message that follows it; the thread that makes the sound keeps the
 * list.  A note without a stamp never comes here: it is played at once.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AG_MIXWAIT_H
#define AG_MIXWAIT_H

#include "ag_mixpos.h"

#define AG_MIXWAIT_N 96

typedef struct {
    struct { uint32_t at, what; } e[AG_MIXWAIT_N]; /* as they came */
    int n;
} ag_mixwait_t;

/* 0 is no stamp */
static inline uint16_t ag_mixstamp(const uint8_t *m) { return (uint16_t)(0x8000u | (uint32_t)(m[1] & 127u) << 7 | (m[2] & 127u)); }
static inline uint32_t ag_mixstamp_place(uint16_t stamp, uint32_t near)
{
    const uint8_t m[4] = { AG_MIXPOS_STATUS, (uint8_t)(stamp >> 7 & 127u), (uint8_t)(stamp & 127u), 0 };
    return ag_mixpos_get(m, near);
}

/* 0: it is not to wait - its place is before `end`, or further off than half a
 * second, which nobody asks for: then the sender has another sound in mind. */
static inline int ag_mixwait_put(ag_mixwait_t *w, uint32_t at, uint32_t end, uint32_t rate, uint32_t what)
{
    const int32_t far = (int32_t)(at - end);
    if (far < 0 || far > (int32_t)(rate / 2u) || w->n >= AG_MIXWAIT_N) return 0;
    w->e[w->n].at = at;
    w->e[w->n++].what = what;
    return 1;
}
/* The next one whose place is before `end`. */
static inline int ag_mixwait_get(ag_mixwait_t *w, uint32_t end, uint32_t *at, uint32_t *what)
{
    for (int i = 0; i < w->n; i++) if ((int32_t)(w->e[i].at - end) < 0) {
        *at = w->e[i].at;
        *what = w->e[i].what;
        for (w->n--; i < w->n; i++) w->e[i] = w->e[i + 1];
        return 1;
    }
    return 0;
}

#endif /* AG_MIXWAIT_H */
