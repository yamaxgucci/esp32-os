/* MUSICGEN - sounds of the bank, played straight from their measurements.
 *
 * Nothing is rendered beforehand and nothing is kept: the tones of a sound are
 * oscillators that walk along their points, and the noise of ALL voices is one
 * noise.  Noises are independent, so their powers add; a voice only adds its
 * bands to a common table, which becomes sound once a frame.  One more voice
 * costs its tones and little else.
 *
 * A reader is one pass through one sound.  A held note is a chain of them,
 * each fading into the next.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef MG_LIVE_H
#define MG_LIVE_H
#include <stddef.h>
#include <stdint.h>

#define MGL_B       64  /* samples a turn */
#define MGL_AHEAD   512 /* a reader is heard this much after it was opened */
#define MGL_NEAR    128
#ifdef MG_SMALL
#define MGL_READERS 14
#define MGL_TONES   96
#elif defined MG_WIDE
#define MGL_READERS 48
#define MGL_TONES   768
#else
#define MGL_READERS 22
#endif
#ifndef MGL_TONES
#define MGL_TONES   128 /* sounding together, all readers */
#endif

typedef struct mg_live mg_live;
/* bytes of the state, and of the part that is touched for every sample: keep that in fast memory */
size_t mg_live_size(size_t *fast);
void   mg_live_init(mg_live *l, void *fast);
void   mg_live_reset(mg_live *l); /* silence */
/* z, nz: a sound and the noise part of it; plays samples from..to, fading in
 * over `fade`, `rate` times as fast as measured (its pitch is another matter).
 * `weight`: how loud it will be; when there are too many tones the quietest goes.
 * Returns the reader, or -1. */
int    mg_live_open(mg_live *l, const uint8_t *z, const uint8_t *nz, int from, int to, int fade, float rate, float weight);
void   mg_live_fade(mg_live *l, int r, int len);    /* out, over `len` samples */
void   mg_live_close(mg_live *l, int r);
int    mg_live_left(const mg_live *l, int r);       /* samples between a reader opened now and the end of this one */
/* adds a turn of tones to `o`, and the right side of them to `o2` unless that is 0 (always the same way
 * for one reader); pitch and gain are ratios.  0: it has ended */
int    mg_live_tones(mg_live *l, int r, float pitch, float gain, float *o, float *o2);
/* what its noise goes through this turn: gains for its low and its high part (they are made that much
 * ahead: MGL_AHEAD and MGL_NEAR samples), left, right, shares for the room and the echo, a low-pass (0: none);
 * move: how much higher it is played than it was measured */
void   mg_live_gains(mg_live *l, int r, const float g[2], float left, float right, float rev, float dly, float fc, float move, float weight);
float  mg_live_level(const mg_live *l, int r);      /* of its noise, about, before the gains */
/* once a turn, after all the readers: adds the noise, and time moves on */
void   mg_live_noise(mg_live *l, float *left, float *right, float *rev, float *dly);
int    mg_live_count(const mg_live *l, int *readers); /* tones */
#endif
