/*
 * MUSICGEN - from one piece into another without a silence between them.
 *
 * For about eight seconds both play: in one key, on one chord, at one tempo,
 * while the parts of the old hand over to the parts of the new in turn.  The
 * chords are a path found from the old key to the dominant of the new one.
 * A port of the browser version's bridge, held to it by host/bridge.mjs.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_BRIDGE_H
#define MG_BRIDGE_H

#include "mg.h"

typedef struct { int r, minor; } mg_triad;

typedef struct {
    mg_comp *c[2];               /* the old, the new */
    int      n, home, q, per, m, u, reps[2];
    double   t0, t1, r;
    mg_triad last;
    int      kkey, kmode;        /* where the old piece left off */
    struct { int key, mode; mg_triad t; } path[16];
    int      havepath, fi, fkey;
    char     fsig[28];
    double   env[2][MG_MAXTR][3];
    /* the bar just handed over */
    double   la[MG_MAXTR], lb[MG_MAXTR]; /* each part's level, from and to */
    int      ncut; double cutt[2]; uint16_t cut[2]; /* pitch classes that may sound on */
    uint16_t pit, hang;                 /* parts with pitch; those let go gently */
} mg_bridge;

/* `used`: which parts of the old one were heard lately.  `scratch`: any
 * composer's worth of memory; the new piece is tried out in it. */
void mg_bridge_init(mg_bridge *b, mg_comp *from, mg_comp *to, double sec, const mg_params *p, uint32_t used, mg_comp *scratch);
/* One step: composes a bar or two of each and calls `out` after every one,
 * the composer's `ev` being that bar.  Returns 1 when the crossing is over. */
typedef void (*mg_bridge_out)(void *ctx, mg_bridge *b, int isnew, int i, int of);
int  mg_bridge_next(mg_bridge *b, const mg_params *p, mg_bridge_out out, void *ctx);
double mg_bridge_env(const mg_bridge *b, int isnew, int tr, double u);

#endif /* MG_BRIDGE_H */
