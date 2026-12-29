/*
 * ag_mixpos - where in /dev/pcmmix's sound a frame of ours will be, and a note
 * for another program that is to sound at that very place.
 *
 * Each program has a ring of its own in the mixer, with more or less in it, so
 * a note given to a synthesizer when its frame was made was heard up to 127 ms
 * away from the frame (S3-CAM, 29 Dec 2026).  What has left the mixer is one
 * count for everybody (bytes_sent), and what is written now comes after what is
 * in the ring: the sum is a place both programs know, whoever is ahead.
 *
 * The place goes before the note as a pressure of one key on channel 16, which
 * is a message every system passes and no program here listens to:
 *
 *     0xAF  hi  lo      14 bits, in units of 4 frames, modulo 65536 frames
 *     the note          it alone is meant; a note without a stamp is for now
 *
 * Both in one write, so that nothing comes between.  Only to programs.
 *
 * A program that knows nothing of it plays such a note at once, and so early.
 * It is asked, then: whoever sends the notes says who it is, and whoever holds
 * notes for their places answers the same way, to that program alone:
 *
 *     0xAE  hi  lo      14 bits of the process that speaks
 *
 * No answer: the notes are sent at their time, as they always were.
 *
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AG_MIXPOS_H
#define AG_MIXPOS_H

#include "ag_pcm.h"

#define AG_MIXPOS_STATUS 0xAFu
#define AG_MIXPOS_HELLO  0xAEu
#ifndef AG_IOC_MIDIOUT_TO /* argon/midiout.h, which not every branch has yet */
#define AG_IOC_MIDIOUT_TO AG_IOC(AG_DEV_INPUT, 17)
#endif

/* The place of the next frame written; 0: this output does not say.
 * `held`: frames of ours in the ring. */
static inline int ag_mixpos_next(const ag_pcm_t *o, uint32_t *at, uint32_t *held)
{
    ag_audio_stats_t st;
    const uint32_t   fb = (uint32_t)o->channels * 2u;
    if (o->fd < 0 || o->sink != AG_PCM_SINK_DEV || ag_dev_ioctl(o->fd, AG_IOC_AUDIO_GETSTATS, &st, sizeof st) != AG_OK || st.ring_cap == 0u) {
        return 0;
    }
    *held = st.ring_used / fb;
    *at = (uint32_t)(st.bytes_sent / fb) + *held;
    return 1;
}

static inline void ag_mixpos_put(uint8_t e[4], uint32_t at)
{
    e[0] = AG_MIXPOS_STATUS;
    e[1] = (uint8_t)(at >> 9 & 127u);
    e[2] = (uint8_t)(at >> 2 & 127u);
    e[3] = 0;
}

/* From a stamp the whole place again, the one nearest to `near`. */
static inline uint32_t ag_mixpos_get(const uint8_t *e, uint32_t near)
{
    const uint32_t low = (uint32_t)(e[1] & 127u) << 9 | (uint32_t)(e[2] & 127u) << 2;
    return near + (uint32_t)(int32_t)(int16_t)(uint16_t)(low - near);
}

/* "I send places; do you hear them?"  Into a cord that points where the notes go. */
static inline void ag_mixpos_ask(ag_handle_t cord)
{
    const uint32_t me = (uint32_t)ag_getpid();
    const uint8_t  e[4] = { AG_MIXPOS_HELLO, (uint8_t)(me >> 7 & 127u), (uint8_t)(me & 127u), 0 };
    (void)ag_dev_write(cord, e, 4);
}
/* The answer to it, from who has read `m` out of /dev/midi and holds notes. */
static inline void ag_mixpos_answer(const uint8_t *m)
{
    uint32_t          to = (uint32_t)(m[1] & 127u) << 7 | (m[2] & 127u);
    const ag_handle_t h = ag_dev_open("/dev/midiout");
    if (h < 0) return;
    if (ag_dev_ioctl(h, AG_IOC_MIDIOUT_TO, &to, sizeof to) >= 0) ag_mixpos_ask(h);
    (void)ag_dev_close(h);
}

#endif /* AG_MIXPOS_H */
