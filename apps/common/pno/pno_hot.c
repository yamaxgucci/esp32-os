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
    pno_c       *co = p->c;
    const pno_m *m = p->m;
    const pno_c *c = p->c;
    const float  low = p->floor * 16;
    float        all = 0;
    for (int i = 0; i < PNO_LOUD; i++) p->hist[i] = 0;
    for (const pno_t *t = p->t, *e = p->t + p->nt; t < e; t++) {
        const int    n = t->n;
        float        lr = 0, li = 0, size = 0;
#if PNO_CH == 2
        float        rr = 0, ri = 0;
#endif
        const pno_t  is = *t;
        pno_m       *o = mo;
        pno_c       *q = co;
        for (const pno_m *me = m + n; m < me; m++, c++, o++, q++) {
            const float a = m->zr, b = m->zi, cr = c->cr, ci = c->ci;
            const float x = a * cr - b * ci, y = a * ci + b * cr; /* a frame later */
            const float l = (float)c->lr, k = (float)c->li;
            lr += x * l - y * k; li += x * k + y * l;
#if PNO_CH == 2
            const float g = (float)c->rr, h = (float)c->ri;
            rr += x * g - y * h; ri += x * h + y * g;
#endif
            size += mag(x) + mag(y);
            if (q != c) *q = *c;
            o->zr = x; o->zi = y;
        }
        const union { float f; uint32_t u; } heard = { size * (float)is.ear };
        if (heard.f < low) continue; /* what was written is written over */
        all += size;
        const int at = (133 << 1) - (int)(heard.u >> 22); /* halves of a power of two below 64 */
        p->hist[at < 0 ? 0 : at < PNO_LOUD ? at : PNO_LOUD - 1] += (uint16_t)n;
        if (to != t) *to = is;
        mo = o; co = q; to++;
        const float *k = p->kern[is.row];
        const float  one = 1.0f / 127;
#if PNO_CH == 2
        const float  ar = (lr - ri) * one, ai = (li + rr) * one, br = (lr + ri) * one, bi = (rr - li) * one;
#else
        const float  ar = lr * one, ai = li * one, br = ar, bi = -ai;
#endif
        if (is.bin > 0 && is.bin < PNO_N / 2 - PNO_W) {
            float *u = z[is.bin], *v = z[PNO_N - is.bin];
            for (int i = 0; i < PNO_W; i++, u += 2, v -= 2) { const float w = *k++; u[0] += ar * w; u[1] += ai * w; v[0] += br * w; v[1] += bi * w; }
            continue;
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

/* x[n] through 1 / (1 - sum of c[k] z^-k-1), in place; h: what it remembers,
 * its terms already summed, so that no product waits for another. */
static void predict(const float *restrict c, float *restrict h, float *restrict x, int n)
{
    float a = h[0], b = h[1], d = h[2], e = h[3], f = h[4], g = h[5], i = h[6], j = h[7], u;
    const float c0 = c[0], c1 = c[1], c2 = c[2], c3 = c[3];
#define STEP(a, b, d, e, f, g, i, j) u = *x + a; *x++ = u; b += c0 * u; d += c1 * u; e += c2 * u; f += c3 * u; g += c[4] * u; i += c[5] * u; j += c[6] * u; a = c[7] * u;
    for (; n >= 8; n -= 8) {
        STEP(a, b, d, e, f, g, i, j) STEP(b, d, e, f, g, i, j, a) STEP(d, e, f, g, i, j, a, b) STEP(e, f, g, i, j, a, b, d)
        STEP(f, g, i, j, a, b, d, e) STEP(g, i, j, a, b, d, e, f) STEP(i, j, a, b, d, e, f, g) STEP(j, a, b, d, e, f, g, i)
    }
    for (; n; n--) { STEP(a, b, d, e, f, g, i, j) const float t = a; a = b; b = d; d = e; e = f; f = g; g = i; i = j; j = t; }
#undef STEP
    h[0] = a; h[1] = b; h[2] = d; h[3] = e; h[4] = f; h[5] = g; h[6] = i; h[7] = j;
}
/* n samples more of one layer, times g, into o or, `more`, added to it; they
 * never cross a change of step */
static void codes(pno *p, pno_hit *h, int l, float *restrict o[PNO_CH], int n, float g, int more)
{
    rd        r = { h->s[l].w, h->s[l].acc, h->s[l].left };
    const int bm = (int)(p->head->bits & 255), nm = 1 << bm;
    float     x[PNO_CUT], tm[8];
#if PNO_CH == 2
    const int bs = (int)(p->head->bits >> 8), ns = 1 << bs;
    float     y[PNO_CUT], ts[8];
#endif
    if (h->at % PNO_CUT == 0) {
        h->s[l].q[0] = h->s[l].c[8] * k_step[bits(&r, 4)];
#if PNO_CH == 2
        if (bs) h->s[l].q[1] = h->s[l].c[17] * k_step[bits(&r, 4)];
#endif
    }
    const float qm = h->s[l].q[0];
    for (int i = 0; i < nm; i++) tm[i] = ((float)i - (float)(nm - 1) * .5f) * qm;
#if PNO_CH == 2
    if (bs) {
        const float qs = h->s[l].q[1];
        for (int i = 0; i < ns; i++) ts[i] = ((float)i - (float)(ns - 1) * .5f) * qs;
        for (int i = 0; i < n; i++) { const uint32_t v = bits(&r, bm + bs); x[i] = tm[v & (uint32_t)(nm - 1)]; y[i] = ts[v >> bm]; }
        predict(h->s[l].c, h->s[l].h[0], x, n);
        predict(h->s[l].c + 9, h->s[l].h[1], y, n);
        float *const a = o[0], *const b = o[1];
        if (more) for (int i = 0; i < n; i++) { const float u = x[i] * g, v = y[i] * g; a[i] += u + v; b[i] += u - v; }
        else for (int i = 0; i < n; i++) { const float u = x[i] * g, v = y[i] * g; a[i] = u + v; b[i] = u - v; }
    } else
#endif
    {
        for (int i = 0; i < n; i++) x[i] = tm[bits(&r, bm)];
        predict(h->s[l].c, h->s[l].h[0], x, n);
        for (int k = 0; k < PNO_CH; k++) { if (more) for (int i = 0; i < n; i++) o[k][i] += x[i] * g; else for (int i = 0; i < n; i++) o[k][i] = x[i] * g; }
    }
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
    for (int c = 0; c < PNO_CH; c++) for (int i = 0; i < have; i++) s[c][i] = h->buf[c][i];
    while (have < want) {
        int k = PNO_CUT - (int)(h->at % PNO_CUT);
        if (k > want - have) k = want - have;
        if (h->at + (uint32_t)k <= z->len) {
            float *o[PNO_CH];
            for (int c = 0; c < PNO_CH; c++) o[c] = s[c] + have;
            for (int l = 0; l <= h->two; l++) codes(p, h, l, o, k, h->g[l], l);
        } else for (int c = 0; c < PNO_CH; c++) for (int i = 0; i < k; i++) s[c][have + i] = 0;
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
 * a piano.  A line at a time and not a sample at a time: side by side the
 * lines push one another out of the cache, and that cost eight times more. */
#define CHUNK 96 /* no line is shorter */
static inline int16_t held(float x)
{
    const int v = (int)x;
    return (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v);
}
void pno_room(pno_hall *h, float (*restrict io)[PNO_CH], float much, float *restrict work)
{
    static const uint16_t len[PNO_LINES] = { 1327, 1559, 1801, 2053, 2311, 2609, 2903, 3221 }, pre[4] = { 113, 163, 241, 379 };
    static const float    back[PNO_LINES] = { .868f, .847f, .826f, .804f, .782f, .758f, .734f, .709f }; /* 60 dB in 2.2 s */
    float *const x = work + PNO_LINES * CHUNK, *const s = x + CHUNK;
    for (int b = 0; b < PNO_B; b += CHUNK, io += CHUNK, h->at += CHUNK) {
        const uint32_t at = h->at;
        for (int i = 0; i < CHUNK; i++) { x[i] = (io[i][0] + io[i][1]) * (.35f * 16384); s[i] = 0; }
        for (int k = 0; k < 4; k++) {
            int16_t *const q = h->pre[k];
            for (int i = 0; i < CHUNK; i++) {
                const float d = (float)q[(at + (uint32_t)i - pre[k]) & 511], v = x[i] - .6f * d;
                q[(at + (uint32_t)i) & 511] = held(v);
                x[i] = d + .6f * v;
            }
        }
        for (int k = 0; k < PNO_LINES; k++) {
            const int16_t *const q = h->line[k];
            const float g = back[k];
            float *const o = work + k * CHUNK;
            float l = h->low[k];
            for (int i = 0; i < CHUNK; i++) {
                l += ((float)q[(at + (uint32_t)i - len[k]) & (PNO_HALL - 1)] * g - l) * .62f;
                o[i] = l; s[i] += l;
            }
            h->low[k] = l;
        }
        for (int i = 0; i < CHUNK; i++) s[i] = x[i] - s[i] * (2.0f / PNO_LINES); /* a mirror: loses nothing, mixes all */
        const float g = much * (1.0f / 16384);
        for (int k = 0; k < PNO_LINES; k++) {
            int16_t *const q = h->line[k];
            const float *const o = work + k * CHUNK, to = k & 2 ? -g : g;
            const int c = k & 1;
            for (int i = 0; i < CHUNK; i++) { q[(at + (uint32_t)i) & (PNO_HALL - 1)] = held(o[i] + s[i]); io[i][c] += o[i] * to; }
        }
    }
}
#endif

/* ---- the pad, see pno_pad.c ---- */

/* Two strings into two sides; the loudness goes in steps of four samples. */
void pno_pad_saws(const int16_t *restrict t, uint32_t ph[2], uint32_t d0, uint32_t d1, float g, float dg, float s[PNO_CH][PNO_B])
{
#define SH (32 - PNO_PAD_BITS)
#define READ(p) (t[(p) >> SH] + ((t[((p) >> SH) + 1] - t[(p) >> SH]) * (int32_t)((p) >> (SH - 12) & 4095) >> 12))
    uint32_t p0 = ph[0], p1 = ph[1];
    float   *restrict x = s[0], *restrict y = s[PNO_CH - 1];
    for (int n = 0; n < PNO_B; n += 4, g += dg) for (int j = n; j < n + 4; j++) {
        const int32_t a = READ(p0), b = READ(p1);
        p0 += d0; p1 += d1;
        if (PNO_CH == 2) { x[j] += (float)a * g; y[j] += (float)b * g; }
        else x[j] += (float)(a + (b * 9 >> 4)) * g; /* into one speaker: two as loud would silence one another now and then */
    }
    ph[0] = p0; ph[1] = p1;
#undef READ
#undef SH
}
void pno_pad_low(float x[PNO_B], float *pa, float *pb, float g, float h)
{
    float a = *pa, b = *pb;
    for (int n = 0; n < PNO_B; n++) {
        const float e = x[n] - b, band = (a + g * e) * h, low = b + g * band;
        a = 2 * band - a; b = 2 * low - b;
        x[n] = low;
    }
    *pa = wt_abs(a) < 1e-12f ? 0 : a; *pb = wt_abs(b) < 1e-12f ? 0 : b;
}
