/* wt - what the files of the engine share; not for others.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef WT_OSC_H
#define WT_OSC_H

#include <stddef.h>

#include "wt.h"
#include "wt_math.h"

#define WT_LG2 (1.0f / 12)

/* one frame, read at a steady pace and added with a gain that moves */
void wt_add(float *o, const int16_t *t, int lg, uint32_t ph, uint32_t inc, float g, float dg);
/* the same, read where `ph` says */
void wt_add_at(float *o, const int16_t *t, int lg, const uint32_t *ph, float g, float dg);
/* both again, for a frame of level 0 */
void wt_add_fine(float *o, const int16_t *t, uint32_t ph, uint32_t inc, float g, float dg);
void wt_add_fine_at(float *o, const int16_t *t, const uint32_t *ph, float g, float dg);
/* o += x * g, g moving */
void wt_mix(float *o, const float *x, float g, float dg);
void wt_filter_run(wt_filter *f, float *l, float *r, int type, float cut, float cut01, float res, float drive, float mix, float rate);

/* two poles: c is a1 a2 a3 and what is taken of the input, the band and the low side; d how they move */
void  wt_svf(float *x, float *s, const float *c, const float *d);
void  wt_poles(float *c, float g, float k);
void  wt_phaser(float *x, float *s, const float *c, const float *d);
float wt_tan1(float x); /* tan(pi x), x to .45 */

/* finds the frame a voice reads: in fast memory if it can be had */
const int16_t *wt_cache_get(wt_lane *ln, const wt_table *t, int which, int frame, int lv);

void     wt_comb(float *x, wt_line *line, int at, float *s, const float *c, const float *d);
void     wt_comb_clean(wt_line *line);
#ifdef WT_SMALL
uint32_t wt_fx_size(uint32_t piece); /* the pieces of wt_slow_size() */
void     wt_fx_init(wt *s, void *words, void *echo, void *mem);
#else
uint32_t wt_fx_size(uint32_t rate);
void     wt_fx_init(wt *s, void *mem);
#endif
void     wt_fx_run(wt *s, float *l, float *r); /* s->base and s->gm say how */

#endif
