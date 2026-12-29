/*
 * wt - wavetables: up to 64 cycles in a row, each kept at ten brightnesses.
 *
 * A cycle read faster than it was drawn has harmonics above half the sampling
 * rate, and those come back as other notes: that is the aliasing one hears in
 * a cheap synthesizer.  So a frame is stored as ten copies with 512, 256 ... 1
 * harmonics, made through a Fourier transform, and a note plays the richest
 * one that stays below the limit.  A copy has at least eight points for every
 * harmonic it holds (four in the first), which is what linear interpolation
 * needs to stay out of hearing.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef WT_TABLE_H
#define WT_TABLE_H

#include <stdint.h>

#include "wt_expr.h"

#ifdef WT_SMALL              /* a machine with no memory outside the chip: a quarter of everything */
#define WT_LG 9
#define WT_LEVELS 8          /* 128 >> level harmonics */
#define WT_FRAMES 8
#define WT_TMP 512
#else
#define WT_LG 11
#define WT_LEVELS 10         /* 512 >> level harmonics */
#define WT_FRAMES 64
#define WT_TMP 2048
#endif
#define WT_N (1 << WT_LG)    /* points of a frame as it is drawn */
#define WT_ONE 26000.0f      /* what 1.0 is stored as: cutting harmonics off makes peaks higher */

/* lengths: 2048 2048 1024 1024 512 512 256 256 256 256, or 512 512 256 256 128
 * 128 64 64; one more point at the end of each */
static inline int wt_level_lg(int l) { return l < 2 ? WT_LG : l < 4 ? WT_LG - 1 : l < 6 ? WT_LG - 2 : WT_LG - 3; }
static inline int wt_level_harm(int l) { return WT_N / 4 >> l; }
int  wt_level_at(int l);     /* where the level begins in a frame */
#define WT_FRAME_PTS (2 * WT_N + 2 * (WT_N / 2) + 2 * (WT_N / 4) + (WT_LEVELS - 6) * (WT_N / 8) + 2 * WT_LEVELS) /* the last: the points at the ends, made even */

typedef struct {
    int16_t *d;              /* frames * WT_FRAME_PTS */
    int      frames;
    char     name[24];
} wt_table;

static inline uint32_t wt_table_bytes(int frames) { return (uint32_t)frames * WT_FRAME_PTS * 2u; }
static inline int16_t *wt_frame(const wt_table *t, int f, int l) { return t->d + (uint32_t)f * WT_FRAME_PTS + wt_level_at(l); }

/* What the making of a table needs beside the table: 2 * 2048 numbers to work
 * in twice over, and the sines.  45 KB (11 in the small build); it may be slow memory. */
typedef struct { float re[WT_N], im[WT_N], cr[WT_N / 2 + 1], ci[WT_N / 2 + 1], sn[WT_N + WT_N / 4], x[WT_N + 8]; uint8_t tmp[WT_TMP]; } wt_work;
void wt_work_init(wt_work *w);

/* Two frames at a time go through one transform, as its two halves: the first
 * is drawn in w->re, the second in w->im (all zero if there is none).  `each`:
 * bring every frame to full height; otherwise multiply by `gain`. */
void wt_table_put(wt_table *t, int frame, wt_work *w, int each, float gain);

/* From a formula.  `partials`: it says how loud harmonic n is, else what the
 * wave is at x.  Calls `step` (may be 0) with the frames done; a 0 from it
 * stops the work.  Returns 1 when done. */
int  wt_table_expr(wt_table *t, wt_expr *e, int partials, wt_work *w, int (*step)(void *, int), void *arg);
int  wt_expr_frames(const wt_expr *e, int most); /* how many frames it is worth */

/* A file of sound.  `read` puts n bytes from `at` into `to` and returns how
 * many there were. */
typedef struct {
    int32_t (*read)(void *arg, uint32_t at, void *to, int32_t n);
    void    *arg;
    uint32_t data, frames, rate;    /* where the samples begin, how many moments, how many a second */
    uint16_t channels, bits;        /* bits 32 with `real` 1 is float */
    uint8_t  real;
    int      cycle;                 /* length of a frame as the file itself says it, 0 if it does not */
} wt_wav;
int  wt_wav_open(wt_wav *f);                     /* 1: PCM of 8, 16, 24, 32 bits or float */
int  wt_wav_read(wt_wav *f, uint32_t at, float *to, int n, uint8_t *tmp, int tmpn); /* mono, -1..1; past the end zeros */
/* How the file is cut.  size 0: by itself - what the file says, one cycle if
 * it is short, 2048 if that divides it, else the period that is heard in it. */
typedef struct { float step; int frames; uint32_t first; float cycle; uint8_t pitched; } wt_cut;
void wt_wav_cut(wt_wav *f, int size, int most, wt_work *w, wt_cut *c);
int  wt_table_wav(wt_table *t, wt_wav *f, const wt_cut *c, wt_work *w, int (*step)(void *, int), void *arg);

#endif /* WT_TABLE_H */
