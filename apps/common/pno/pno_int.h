/* pno - what its two halves share.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef PNO_INT_H
#define PNO_INT_H

#include "pno.h"

/* With -DPNO_TIME: how many turns of the processor each part takes. */
#ifdef PNO_TIME
extern uint32_t pno_time[8], pno_top[8], pno_low[8];
static inline uint32_t pno_now(void) { uint32_t c; __asm__ volatile("rsr %0, ccount" : "=a"(c)); return c; }
#define TIC uint32_t tic_ = pno_now()
#define TOC(k) do { const uint32_t n_ = pno_now(), d_ = n_ - tic_; pno_time[k] += d_; if (d_ > pno_top[k]) pno_top[k] = d_; if (d_ < pno_low[k]) pno_low[k] = d_; tic_ = n_; } while (0)
#else
#define TIC
#define TOC(k)
#endif

#define PNO_CUT 64              /* samples with one step */

/* pno_hot.c: what runs every block, in the memory of the chip */
void  pno_ifft(float (*restrict z)[2], const float *restrict tw);
void  pno_tones(pno *p);        /* one frame of all tones into p->z */
void  pno_window(pno *p, float (*restrict out)[PNO_CH]); /* the transform into sound */
void  pno_blow(pno *p, pno_hit *h, float (*restrict out)[PNO_CH], float g0, float g1, int fade); /* a block of a recording */

void  pno_room(pno_hall *h, float (*restrict io)[PNO_CH], float much, float *restrict work); /* work: 960 floats */

/* pno.c */
void  pno_read(pno *p, pno_hit *h); /* begins to read its recordings */

void pno_pad_on(pno_pad *q, int key, float vel);
void pno_pad_off(pno_pad *q, int key);
void pno_pad_quiet(pno_pad *q);
void pno_pad_mix(pno_pad *q, float (*restrict out)[PNO_CH]);
void pno_pad_saws(const int16_t *t, uint32_t ph[2], uint32_t d0, uint32_t d1, float g, float dg, float s[PNO_CH][PNO_B]);
void pno_pad_low(float x[PNO_B], float *pa, float *pb, float g, float h);
#endif
