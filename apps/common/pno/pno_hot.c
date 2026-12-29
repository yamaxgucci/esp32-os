/* pno - the loops.  See pno.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "pno_int.h"

#include "wt_math.h"

#define mag(x) __builtin_fabsf(x)

/* 512 points, backwards in time, no scaling: four stages by four and one by
 * two; the result lies in the order of p->rev */
void pno_ifft(float (*restrict z)[2], const float *restrict tw)
{
    for (int len = PNO_N, st = 1; len > 2; len >>= 2, st <<= 2) {
        const int q = len >> 2;
        for (int k = 0; k < q; k++) {
            const float *w = tw + k * st * 6;
            const float  ar = w[0], ai = w[1], br = w[2], bi = w[3], cr = w[4], ci = w[5];
            for (float (*a)[2] = z + k; a < z + PNO_N; a += len) {
                float (*const b)[2] = a + q, (*const c)[2] = b + q, (*const d)[2] = c + q;
                const float r0 = a[0][0] + c[0][0], i0 = a[0][1] + c[0][1], r1 = a[0][0] - c[0][0], i1 = a[0][1] - c[0][1];
                const float r2 = b[0][0] + d[0][0], i2 = b[0][1] + d[0][1], r3 = b[0][0] - d[0][0], i3 = b[0][1] - d[0][1];
                const float xr = r1 - i3, xi = i1 + r3, yr = r0 - r2, yi = i0 - i2, vr = r1 + i3, vi = i1 - r3;
                a[0][0] = r0 + r2; a[0][1] = i0 + i2;
                b[0][0] = xr * ar - xi * ai; b[0][1] = xr * ai + xi * ar;
                c[0][0] = yr * br - yi * bi; c[0][1] = yr * bi + yi * br;
                d[0][0] = vr * cr - vi * ci; d[0][1] = vr * ci + vi * cr;
            }
        }
    }
    for (int i = 0; i < PNO_N; i += 2) {
        const float r = z[i][0], m = z[i][1], s = z[i + 1][0], n = z[i + 1][1];
        z[i][0] = r + s; z[i][1] = m + n; z[i + 1][0] = r - s; z[i + 1][1] = m - n;
    }
}

/* Every tone: its modes added up into one number a side, that number put into
 * five bins about its place and five about the mirror of it, the left side as
 * the real part of the sound and the right as the imaginary.  Who has become
 * too quiet is left out and the rest moves up. */
void pno_tones(pno *p)
{
    float (*const z)[2] = p->z;
    pno_t       *to = p->t;
    pno_m       *mo = p->m;
    const pno_m *m = p->m;
    const float  low = p->floor * 16;
    float        all = 0;
    for (const pno_t *t = p->t, *e = p->t + p->nt; t < e; t++) {
        const int    n = t->n;
        const pno_m *me = m + n;
        float        lr = 0, li = 0, size = 0;
#if PNO_CH == 2
        float        rr = 0, ri = 0;
#endif
        pno_m       *o = mo;
        const pno_t  is = *t;
        for (; m < me; m++, o++) {
            const float a = m->zr, b = m->zi, c = m->cr, d = m->ci;
            const float x = a * c - b * d, y = a * d + b * c; /* a frame later */
            lr += x * m->lr - y * m->li; li += x * m->li + y * m->lr;
#if PNO_CH == 2
            rr += x * m->rr - y * m->ri; ri += x * m->ri + y * m->rr;
#endif
            size += mag(x) + mag(y);
            if (o != m) { o->cr = c; o->ci = d; o->lr = m->lr; o->li = m->li; o->rr = m->rr; o->ri = m->ri; }
            o->zr = x; o->zi = y;
        }
        if (size * (float)is.ear < low) continue; /* what was written is written over */
        all += size;
        mo = o; *to++ = is;
        const float *k = p->kern[is.row];
#if PNO_CH == 2
        const float  ar = lr - ri, ai = li + rr, br = lr + ri, bi = rr - li;
#else
        const float  ar = lr, ai = li, br = lr, bi = -li;
#endif
        if (is.bin >= 0 && is.bin < PNO_N / 2 - PNO_W) {
            float *u = z[is.bin], *v = z[(PNO_N - is.bin) & (PNO_N - 1)];
            if (is.bin) {
                for (int i = 0; i < PNO_W; i++, u += 2, v -= 2) { const float w = *k++; u[0] += ar * w; u[1] += ai * w; v[0] += br * w; v[1] += bi * w; }
                continue;
            }
        }
        for (int i = 0; i < PNO_W; i++) {
            float *u = z[(is.bin + i) & (PNO_N - 1)], *v = z[(PNO_N - is.bin - i) & (PNO_N - 1)];
            const float w = *k++;
            u[0] += ar * w; u[1] += ai * w; v[0] += br * w; v[1] += bi * w;
        }
    }
    p->nt = (int)(to - p->t); p->nm = (int)(mo - p->m);
    p->loud = all;
}

void pno_window(pno *p, float (*restrict out)[PNO_CH])
{
    float (*const z)[2] = p->z;
    pno_ifft(z, p->tw);
    const uint16_t *rev = p->rev;
    const float    *w = p->post;
    for (int i = 0; i < PNO_B; i++) { /* the first half of this frame over the second of the last */
        const float *a = z[rev[PNO_N - PNO_B + i]], g = i ? w[PNO_B - i] : 0;
        for (int c = 0; c < PNO_CH; c++) out[i][c] = p->tail[i][c] + a[c] * g;
    }
    for (int i = 0; i < PNO_B; i++) { const float *a = z[rev[i]], g = w[i]; for (int c = 0; c < PNO_CH; c++) p->tail[i][c] = a[c] * g; }
}

/* ---- the recording of a blow ---- */

typedef struct { const uint32_t *w; uint32_t acc; int left; } rd;
static inline uint32_t bits(rd *r, int n)
{
    uint32_t v = r->acc;
    if (r->left < n) {
        const uint32_t w = *r->w++;
        v |= r->left ? w << r->left : w;
        r->acc = w >> (n - r->left); r->left += 32 - n;
        return v & ((1u << n) - 1);
    }
    r->acc = v >> n; r->left -= n;
    return v & ((1u << n) - 1);
}
static const float k_step[16] = { 1, 1.41421356f, 2, 2.82842712f, 4, 5.65685425f, 8, 11.3137085f, 16, 22.627417f, 32, 45.254834f, 64, 90.509668f, 128, 181.019336f };

/* n samples more of one layer, times g, added to o; they never cross a change of step */
static void codes(pno *p, pno_hit *h, int l, float *restrict o[PNO_CH], int n, float g)
{
    rd        r = { h->s[l].w, h->s[l].acc, h->s[l].left };
    const int bm = (int)(p->head->bits & 255);
#if PNO_CH == 2
    const int bs = (int)(p->head->bits >> 8);
#endif
    if (h->at % PNO_CUT == 0) {
        h->s[l].q[0] = h->s[l].c[8] * k_step[bits(&r, 4)];
#if PNO_CH == 2
        if (bs) h->s[l].q[1] = h->s[l].c[17] * k_step[bits(&r, 4)];
#endif
    }
    const float *c = h->s[l].c, q = h->s[l].q[0], half = (float)((1 << bm) - 1) * .5f;
    float       *y = h->s[l].h[0];
    float a0 = y[0], a1 = y[1], a2 = y[2], a3 = y[3], a4 = y[4], a5 = y[5], a6 = y[6], a7 = y[7];
#if PNO_CH == 2
    if (bs) {
        const float *d = c + 9, qs = h->s[l].q[1], hs = (float)((1 << bs) - 1) * .5f;
        float       *s = h->s[l].h[1];
        for (int i = 0; i < n; i++) {
            const float u = ((float)(int)bits(&r, bm) - half) * q + c[0] * a0 + c[1] * a1 + c[2] * a2 + c[3] * a3 + c[4] * a4 + c[5] * a5 + c[6] * a6 + c[7] * a7;
            a7 = a6; a6 = a5; a5 = a4; a4 = a3; a3 = a2; a2 = a1; a1 = a0; a0 = u;
            const float v = ((float)(int)bits(&r, bs) - hs) * qs + d[0] * s[0] + d[1] * s[1] + d[2] * s[2] + d[3] * s[3] + d[4] * s[4] + d[5] * s[5] + d[6] * s[6] + d[7] * s[7];
            s[7] = s[6]; s[6] = s[5]; s[5] = s[4]; s[4] = s[3]; s[3] = s[2]; s[2] = s[1]; s[1] = s[0]; s[0] = v;
            o[0][i] += (u + v) * g; o[1][i] += (u - v) * g;
        }
    } else
#endif
    for (int i = 0; i < n; i++) {
        const float u = ((float)(int)bits(&r, bm) - half) * q + c[0] * a0 + c[1] * a1 + c[2] * a2 + c[3] * a3 + c[4] * a4 + c[5] * a5 + c[6] * a6 + c[7] * a7;
        a7 = a6; a6 = a5; a5 = a4; a4 = a3; a3 = a2; a2 = a1; a1 = a0; a0 = u;
        for (int k = 0; k < PNO_CH; k++) o[k][i] += u * g;
    }
    y[0] = a0; y[1] = a1; y[2] = a2; y[3] = a3; y[4] = a4; y[5] = a5; y[6] = a6; y[7] = a7;
    h->s[l].w = r.w; h->s[l].acc = r.acc; h->s[l].left = r.left;
}

/* A block of it: the gain goes from g0 to g1, and with `fade` the tones come
 * in under it, so it goes out by the other half of their window. */
void pno_blow(pno *p, pno_hit *h, float (*restrict out)[PNO_CH], float g0, float g1, int fade)
{
    const pno_zone *z = p->zone + h->zone;
    float           s[PNO_CH][PNO_B + 32 + 16];
    const int       from = h->wait, n = PNO_B - from;
    const int       up = h->step > 0 ? 107 : h->step < 0 ? 101 : 1, down = h->step > 0 ? 101 : h->step < 0 ? 107 : 1; /* a semitone, to .1 cent */
    const int       want = (h->phase + n * up) / down + 8; /* samples from the first in buf */
    int             have = h->have;
    for (int c = 0; c < PNO_CH; c++) { for (int i = 0; i < have; i++) s[c][i] = h->buf[c][i]; for (int i = have; i < want; i++) s[c][i] = 0; }
    while (have < want) {
        int k = PNO_CUT - (int)(h->at % PNO_CUT);
        if (k > want - have) k = want - have;
        if (h->at + (uint32_t)k <= z->len) {
            float *o[PNO_CH];
            for (int c = 0; c < PNO_CH; c++) o[c] = s[c] + have;
            for (int l = 0; l <= h->two; l++) codes(p, h, l, o, k, h->g[l]);
        }
        h->at += (uint32_t)k; have += k;
    }
    float       gg[PNO_B], g = g0;
    const float d = (g1 - g0) * (1.0f / PNO_B);
    if (fade) for (int i = 0; i < n; i++, g += d) gg[i] = g * p->away[from + i];
    else for (int i = 0; i < n; i++, g += d) gg[i] = g;
    if (h->step == 0) {
        for (int c = 0; c < PNO_CH; c++) { const float *x = s[c] + 3; for (int i = 0; i < n; i++) out[from + i][c] += x[i] * gg[i]; }
    } else {
        const float (*const t)[8] = (const float (*)[8])p->sinc + (h->step > 0 ? 0 : 101);
        int at = 0, ph = h->phase;
        for (int i = 0; i < n; i++) {
            const float *w = t[ph];
            for (int c = 0; c < PNO_CH; c++) {
                const float *x = s[c] + at;
                out[from + i][c] += (x[0] * w[0] + x[1] * w[1] + x[2] * w[2] + x[3] * w[3] + x[4] * w[4] + x[5] * w[5] + x[6] * w[6] + x[7] * w[7]) * gg[i];
            }
            ph += up;
            while (ph >= down) { ph -= down; at++; }
        }
    }
    const int used = (h->phase + n * up) / down;
    h->phase = (h->phase + n * up) % down;
    h->have = have - used;
    for (int c = 0; c < PNO_CH; c++) for (int i = 0; i < h->have; i++) h->buf[c][i] = s[c][used + i];
    h->wait = 0; h->out += n;
}

#if PNO_CH == 2
/* Four short lines that smear, eight long ones that go round.  Every line of
 * them loses its highs as it goes.  In 16 bits: their noise lies 80 dB under
 * a piano. */
void pno_room(pno_hall *h, float (*restrict io)[PNO_CH], float much)
{
    static const uint16_t len[PNO_LINES] = { 1327, 1559, 1801, 2053, 2311, 2609, 2903, 3221 }, pre[4] = { 113, 163, 241, 379 };
    static const float    back[PNO_LINES] = { .868f, .847f, .826f, .804f, .782f, .758f, .734f, .709f }; /* 60 dB in 2.2 s */
    uint32_t at = h->at;
    float    l[PNO_LINES];
    for (int k = 0; k < PNO_LINES; k++) l[k] = h->low[k];
    for (int i = 0; i < PNO_B; i++, at++) {
        float x = (io[i][0] + io[i][1]) * (.35f * 16384);
        for (int k = 0; k < 4; k++) {
            int16_t *q = h->pre[k];
            const float d = (float)q[(at - pre[k]) & 511], v = x - .6f * d;
            q[at & 511] = (int16_t)wt_clamp(v, -32000, 32000);
            x = d + .6f * v;
        }
        float s = 0;
        for (int k = 0; k < PNO_LINES; k++) {
            const float d = (float)h->line[k][(at - len[k]) & (PNO_HALL - 1)] * back[k];
            l[k] += (d - l[k]) * .62f;
            s += l[k];
        }
        s *= 2.0f / PNO_LINES; /* a mirror: loses nothing, mixes all */
        for (int k = 0; k < PNO_LINES; k++) h->line[k][at & (PNO_HALL - 1)] = (int16_t)wt_clamp(l[k] - s + x, -32000, 32000);
        const float g = much * (1.0f / 16384);
        io[i][0] += (l[0] - l[2] + l[4] - l[6]) * g;
        io[i][1] += (l[1] - l[3] + l[5] - l[7]) * g;
    }
    for (int k = 0; k < PNO_LINES; k++) h->low[k] = l[k];
    h->at = at;
}
#endif
