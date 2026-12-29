/* pno - what its two halves share.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef PNO_INT_H
#define PNO_INT_H

#include "pno.h"

#define PNO_CUT 64              /* samples with one step */

/* pno_hot.c: what runs every block, in the memory of the chip */
void  pno_ifft(float (*restrict z)[2], const float *restrict tw);
void  pno_tones(pno *p);        /* one frame of all tones into p->z */
void  pno_window(pno *p, float (*restrict out)[PNO_CH]); /* the transform into sound */
void  pno_blow(pno *p, pno_hit *h, float (*restrict out)[PNO_CH], float g0, float g1, int fade); /* a block of a recording */

void  pno_room(pno_hall *h, float (*restrict io)[PNO_CH], float much);

/* pno.c */
void  pno_read(pno *p, pno_hit *h); /* begins to read its recordings */

#endif
