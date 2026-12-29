/*
 * QUILT's engine - after the tracks: the echo, the room, the limiter.
 *
 * The room works at half the rate in 19 KB, so that it fits into fast memory:
 * one of ten times the size in ordinary memory cost another program on this
 * chip a third of a core.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw_i.h"
#include "dw_math.h"
#include <string.h>

#define E_SCALE 12000.0f
#define R_SCALE 12000.0f
#define HALF (DW_CHUNK / 2)

/* points at 22 050 Hz; no two have a common measure */
static const uint16_t k_len[12] = { 113, 181, 271, 379, 631, 743, 857, 971, 1093, 1213, 1327, 1451 };
#define ROOM_POINTS (113 + 181 + 271 + 379 + 631 + 743 + 857 + 971 + 1093 + 1213 + 1327 + 1451)

size_t dw_room_size(void) { return ROOM_POINTS * sizeof(int16_t); }

static inline int16_t pack(float x, float k) { x *= k; return (int16_t)(x > 32700 ? 32700 : x < -32700 ? -32700 : x); }

static void echo(dw *d, float *l, float *r, const float *in)
{
    static const uint8_t time[8] = { 24, 32, 48, 72, 64, 96, 144, 192 };
    const dw_song *s = d->s;
    const float    want = dw_min((float)((uint64_t)time[s->g[DG_DTIME] & 7] << 32) * dw_rcp((float)d->inc), (float)(d->dcap - DW_CHUNK - 2));
    const float    fb = (float)s->g[DG_DFB] * (.92f / 127), c = .06f + (float)s->g[DG_DTONE] * (.8f / 127);
    if (d->dlen < 1) d->dlen = want;
    const float    dv = dw_clamp((want - d->dlen) * (1.0f / DW_CHUNK), -.5f, .5f); /* a new time is slid to, as a tape would */
    const uint32_t mask = d->dcap - 1;
    uint32_t       w = d->dpos;
    float          len = d->dlen, z0 = d->dz[0], z1 = d->dz[1], h0 = d->dhp[0], h1 = d->dhp[1];
    for (int i = 0; i < DW_CHUNK; i++, w++) {
        len += dv;
        const uint32_t k = (uint32_t)len, a = (w - k) & mask, b = (a - 1) & mask;
        const float    f = len - (float)k;
        const float    x = ((float)d->dl[2 * a] + (float)(d->dl[2 * b] - d->dl[2 * a]) * f) * (1 / E_SCALE), y = ((float)d->dl[2 * a + 1] + (float)(d->dl[2 * b + 1] - d->dl[2 * a + 1]) * f) * (1 / E_SCALE);
        l[i] += x; r[i] += y;
        z0 += (x - z0) * c; z1 += (y - z1) * c;
        h0 += (z0 - h0) * .012f; h1 += (z1 - h1) * .012f; /* the repeats grow thinner below as well */
        d->dl[2 * (w & mask)] = pack(in[i] + (z1 - h1) * fb, E_SCALE); /* left, right, left */
        d->dl[2 * (w & mask) + 1] = pack((z0 - h0) * fb, E_SCALE);
    }
    d->dpos = w & mask;
    d->dlen = dv > -.5f && dv < .5f ? want : len;
    d->dz[0] = z0; d->dz[1] = z1; d->dhp[0] = h0; d->dhp[1] = h1;
}

static void room(dw *d, float *l, float *r, const float *in)
{
    const dw_song *s = d->s;
    const int      now = s->g[DG_RSIZE] | s->g[DG_RDAMP] << 8 | 1 << 16;
    int16_t       *line[12];
    int16_t       *m = d->rl;
    if (now != d->rwas) {
        d->rwas = now;
        const float rt = .25f * dw_exp2((float)s->g[DG_RSIZE] * (5.2f / 127)); /* a quarter of a second to nine */
        for (int i = 0; i < 12; i++) d->rlen[i] = d->rate > 30000 ? k_len[i] : k_len[i] / 2u + (i & 1u);
        for (int i = 0; i < 8; i++) d->rg[i] = dw_exp2(-9.966f * (float)d->rlen[4 + i] * 2 * d->per * dw_rcp(rt)) * .35355339f;
    }
    for (int i = 0; i < 12; i++) { line[i] = m; m += k_len[i]; }
    const float c = 1 - (float)s->g[DG_RDAMP] * (.8f / 127), gd = ((d->thin > 2 ? 0.0f : 1.0f) - d->rmix) * (1.0f / 8); /* gone or back in eight turns */
    float       gm = d->rmix;
    float       ol = d->rol, or_ = d->ror;
    d->rph += .7f * DW_CHUNK * d->per;
    if (d->rph >= 1) d->rph -= 1;
    for (int i = 0; i < HALF; i++) {
        float x = (in[2 * i] + in[2 * i + 1]) * .5f;
        d->rhp += (x - d->rhp) * .02f; /* no mud */
        x -= d->rhp;
        for (int k = 0; k < 4; k++) {
            const uint32_t p = d->rpos[k];
            const float    y = (float)line[k][p] * (1 / R_SCALE), v = x - .62f * y;
            line[k][p] = pack(v, R_SCALE);
            x = y + .62f * v;
            d->rpos[k] = p + 1 < d->rlen[k] ? p + 1 : 0;
        }
        float y[8], a = 0;
        for (int k = 0; k < 8; k++) {
            const float q = (float)line[4 + k][d->rpos[4 + k]] * (1 / R_SCALE);
            d->rz[k] += (q - d->rz[k]) * c;
            y[k] = d->rz[k];
        }
        /* everyone to everyone: three rounds of sums and differences */
        for (int h = 1; h < 8; h += h) for (int k = 0; k < 8; k += 2 * h) for (int j = k; j < k + h; j++) { a = y[j]; const float b = y[j + h]; y[j] = a + b; y[j + h] = a - b; }
        for (int k = 0; k < 8; k++) {
            const uint32_t p = d->rpos[4 + k];
            line[4 + k][p] = pack(y[k] * d->rg[k] + (k & 1 ? -x : x) * .5f, R_SCALE);
            d->rpos[4 + k] = p + 1 < d->rlen[4 + k] ? p + 1 : 0;
        }
        const float nl = (d->rz[0] - d->rz[2] + d->rz[4] - d->rz[6]) * .8f, nr = (d->rz[1] - d->rz[3] + d->rz[5] - d->rz[7]) * .8f;
        gm += gd * (1.0f / HALF);
        l[2 * i] += (ol + nl) * .5f * gm; l[2 * i + 1] += nl * gm;
        r[2 * i] += (or_ + nr) * .5f * gm; r[2 * i + 1] += nr * gm;
        ol = nl; or_ = nr;
    }
    d->rol = ol; d->ror = or_;
    d->rmix = gm;
}

/* Loudness for a block is chosen a block ahead: both ends of the way it goes
 * are low enough for what lies between them, so nothing is ever over. */
static void limit(dw *d, const float *l, const float *r, int16_t *o)
{
    const dw_song *s = d->s;
    const float    v = (float)s->g[DG_VOL] * (1.0f / 100), push = 1 + (float)s->g[DG_PUSH] * (3.0f / 127), want = v * v * push * .6f, g0 = d->vol, dg = (want - g0) * (1.0f / DW_CHUNK);
    const float    c0 = 90 * d->per; /* nothing under 14 Hz: it is only in the way of the rest */
    float          g = g0, pl = 0, pr = 0, least = 1, u = d->still[0], w = d->still[1];
    d->vol = want;
    for (int b = 0; b < DW_BLOCKS; b++, l += DW_B, r += DW_B) {
        float x[DW_B], y[DW_B], top = 0;
        for (int i = 0; i < DW_B; i++) {
            g += dg;
            const float a = l[i], b1 = r[i];
            u += (a - u) * c0; w += (b1 - w) * c0;
            x[i] = (a - u) * g; y[i] = (b1 - w) * g;
            const float p = dw_abs(x[i]), q = dw_abs(y[i]);
            if (p > top) top = p;
            if (q > top) top = q;
        }
        const float need = top > .94f ? .94f * dw_rcp(top) : 1;
        float       to = d->lg + (1 - d->lg) * .012f;
        if (to > need) to = need;
        if (to > d->lneed) to = d->lneed;
        const float dq = (to - d->lg) * (1.0f / DW_B);
        float       q = d->lg;
        for (int i = 0; i < DW_B; i++) {
            q += dq;
            const float a = d->lim[0][i] * q, c = d->lim[1][i] * q, a1 = a < 0 ? -a : a, c1 = c < 0 ? -c : c;
            if (a1 > pl) pl = a1;
            if (c1 > pr) pr = c1;
            *o++ = (int16_t)(a * 32767.0f); *o++ = (int16_t)(c * 32767.0f);
        }
        memcpy(d->lim[0], x, sizeof x);
        memcpy(d->lim[1], y, sizeof y);
        d->lg = to; d->lneed = need;
        if (to < least) least = to;
    }
    d->still[0] = u; d->still[1] = w;
    d->peak[0] = pl > d->peak[0] ? pl : d->peak[0] * .93f;
    d->peak[1] = pr > d->peak[1] ? pr : d->peak[1] * .93f;
    d->gr = least;
}

void dwi_after(dw *d, int16_t *o)
{
    dw_lane *y = &d->lane[0];
    if (!d->inc) d->inc = ((uint64_t)d->s->tempo * DW_PPQ << 32) / (600u * d->rate);
    echo(d, y->l, y->r, y->d);
    if (d->thin < 3 || d->rmix > .002f) room(d, y->l, y->r, y->s);
    else if (d->rmix != 0) { /* silent now: when it comes back it begins empty */
        d->rmix = 0; memset(d->rl, 0, dw_room_size()); memset(d->rz, 0, sizeof d->rz); d->rol = d->ror = 0;
    }
    if (d->click) { d->clenv = .35f; d->clph = 0; }
    if (d->clenv > 1e-3f) {
        const float g = d->s->g[DG_CLICK] ? (float)d->s->g[DG_CLICK] * (1.0f / 80) : .8f;
        for (int i = d->click ? d->click - 1 : 0; i < DW_CHUNK; i++) {
            const float x = dw_sin1(d->clph) * d->clenv * g;
            y->l[i] += x; y->r[i] += x;
            d->clph += d->clinc; d->clenv *= .9985f;
            if (d->clph >= 1) d->clph -= 1;
        }
    }
    d->click = 0;
    limit(d, y->l, y->r, o);
}
