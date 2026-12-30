/*
 * ag_pcm_stock - what a program keeps ready in the mixer, held where it should be.
 *
 * Programs that play together each have a queue in /dev/pcmmix, and keep their
 * own time.  Two things went wrong with that (S3-CAM, 29 Dec 2026):
 *
 * - A write that took long was taken for a full output, and the time forgiven.
 *   It had waited for ANOTHER program; the queue was empty and stayed so, and
 *   from then on every small delay was a hole, hundreds in a minute.
 * - When the mixer waited for one program the queues of the others grew, to
 *   127 ms, and stayed: notes sent to such a program sounded that much late.
 *
 * So the mixer is asked what it holds.  What is spent is made anew, and what is
 * over is let run out, an eighth of a block at a time: nothing is cut or left out.
 *
 * Only the mixer counts so.  With any other output all this does nothing and
 * says "not known": they answer the same question with a queue of nought.
 *
 * In a turn: ag_pcm_stock_before, ag_pcm_write, ag_pcm_stock_after, ag_pcm_pace_wait,
 * ag_pcm_stock_pace.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef AG_PCM_STOCK_H
#define AG_PCM_STOCK_H

#include "ag_pcm.h"

typedef struct {
    uint32_t left, sent;    /* frames of ours in the mixer after the last write; all it had sent */
    uint32_t holes, wants;  /* silences put in for us; how often anybody had nothing, ourselves too */
    uint32_t least, turns;  /* the least it held, in this look of 32 turns */
    int32_t  owe;           /* us to be made anew; below nought: too much is ready */
    int32_t  ahead;         /* us that are to be ready now, see ag_pcm_stock_ahead */
    int8_t   on;            /* 0 not looked yet, 1 it is the mixer, -1 it is not */
} ag_pcm_stock_t;

static inline int ag_pcm_stock_ask(ag_pcm_t *o, ag_pcm_stock_t *s, uint32_t *held, uint32_t *sent, int *full)
{
    ag_audio_stats_t st;
    const uint32_t   fb = 2u * o->channels;
    if (s->on == 0) {
        static const char name[] = "pcmmix";
        size_t            n = 0, i = 0;
        while (o->path[n]) n++;
        if (n >= sizeof name - 1) while (i < sizeof name - 1 && o->path[n - (sizeof name - 1) + i] == name[i]) i++;
        s->on = i == sizeof name - 1 ? 1 : -1;
        s->least = ~0u;
        s->turns = 0;
    }
    if (s->on < 0 || o->fd < 0 || fb == 0u || ag_dev_ioctl(o->fd, AG_IOC_AUDIO_GETSTATS, &st, sizeof st) != AG_OK) return 0;
    *held = st.ring_used / fb;
    *sent = (uint32_t)(st.bytes_sent / fb);
    *full = st.ring_used > st.ring_cap / 2u;
    s->wants = st.eagain_events;
    return 1;
}

/* Before a write: has the mixer played on without us?  1: it is known. */
static inline int ag_pcm_stock_before(ag_pcm_t *o, ag_pcm_stock_t *s)
{
    uint32_t held, sent;
    int      full;
    if (!ag_pcm_stock_ask(o, s, &held, &sent, &full)) return 0;
    if (s->turns++ != 0u) {
        const int32_t hole = (int32_t)(sent - s->sent) - (int32_t)(s->left - held);
        if (hole > 0 && hole < (int32_t)o->rate) {
            s->holes++;
            s->owe = (s->owe > 0 ? s->owe : 0) + (int32_t)((uint32_t)hole * 1000u / o->rate * 1000u);
        }
        if (held < s->least) s->least = held;
    }
    return 1;
}

/* After it: 1 the output is full, 0 it is not, -1 not known.  ahead_us: what is to be ready. */
static inline int ag_pcm_stock_after(ag_pcm_t *o, ag_pcm_stock_t *s, int32_t ahead_us)
{
    int full;
    if (!ag_pcm_stock_ask(o, s, &s->left, &s->sent, &full)) return -1;
    if (s->turns % 32u == 0u) {
        const int32_t over = (int32_t)((s->least > o->rate ? o->rate : s->least) * 1000u / o->rate * 1000u) - ahead_us;
        if (over > 0) s->owe = -over;
        s->least = ~0u;
    }
    return full;
}

/* So much is to be ready from now on.  More than before is made anew; of less
 * the rest runs out by itself. */
static inline int32_t ag_pcm_stock_ahead(ag_pcm_stock_t *s, int32_t us)
{
    if (s->ahead != 0 && us > s->ahead) s->owe = (s->owe > 0 ? s->owe : 0) + us - s->ahead;
    return s->ahead = us;
}

/* A note came `late` frames after its place: whoever sent it keeps less ready
 * than we do.  Of the `held` that lie in the mixer what is over goes, but no more. */
static inline void ag_pcm_stock_yield(const ag_pcm_t *o, ag_pcm_stock_t *s, uint32_t held, int32_t late, int32_t ahead_us)
{
    if (s->on <= 0 || late <= 0 || held > o->rate || late > (int32_t)o->rate) return;
    const int32_t over = (int32_t)(held * 1000u / o->rate * 1000u) - ahead_us, by = (int32_t)((uint32_t)late * 1000u / o->rate * 1000u);
    const int32_t give = over < by ? over : by;
    if (give > 0 && s->owe > -give) s->owe = -give;
}

/* After the wait: the next turn a little sooner, or later. */
static inline void ag_pcm_stock_pace(ag_pcm_t *o, ag_pcm_stock_t *s, int32_t ahead_us, int late)
{
    const int32_t step = (int32_t)(o->chunk_us / 8u);
    if (s->owe > ahead_us) s->owe = ahead_us;
    if (s->owe > 0 && !late) { o->next_due -= (ag_time_t)step; s->owe -= step; }
    else if (s->owe <= -step) { o->next_due += (ag_time_t)step; s->owe += step; }
}

#endif
