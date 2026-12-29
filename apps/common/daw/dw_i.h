/* QUILT's engine - what dw_voice.c, in fast memory, does for dw_play.c.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef DW_I_H
#define DW_I_H
#include "dw.h"

extern const float dwi_inv[DW_B + 1]; /* 1 / n */
float dwi_osc(int wave, float *o, int n, float p, float w, float g0, float g1, float pw0, float pw1);
void  dwi_noise(float *o, int n, float g, uint32_t *rnd);
void  dwi_svf(float *o, int n, float *z, float g, float k, int out, float drive); /* out: 0 low 1 band 2 high */
void  dwi_ramp(float *o, int n, float g0, float g1);
void  dwi_add(float *l, float *r, const float *o, int n, float gl, float gr);
int   dwi_sample(dw_voice *v, float *o, int n, uint32_t step);
void  dwi_stretch(float *l, float *r, int n, const int16_t *d, uint32_t mask, uint32_t *at, uint32_t *fr, uint32_t step, int ch, float *g, float to);
void  dwi_mix(dw_lane *y, dw_tstate *t, float wd, float ws);
#endif
