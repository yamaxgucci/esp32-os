/*
 * QUILT's engine - the inner loops: what runs once a frame of every voice.
 * Apart from the rest because this file goes into fast instruction memory.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include "dw_math.h"
#include "dw_i.h"

/* ---- waves --------------------------------------------------------------------
 *
 * A step in a wave is rounded over the two samples beside it (polyBLEP): below
 * 5 kHz what is mirrored back stays under what the ear finds in a mix. */

static inline float blep(float p, float w, float iw)
{
    if (p < w) { p = p * iw; return p + p - p * p - 1.0f; }
    if (p > 1.0f - w) { p = (p - 1.0f) * iw; return p * p + p + p + 1.0f; }
    return 0.0f;
}
static float saw(float *o, int n, float p, float w, float g, float dg)
{
    const float iw = dw_rcp(w);
    for (int i = 0; i < n; i++) {
        g += dg;
        o[i] += (p + p - 1.0f - blep(p, w, iw)) * g;
        p += w;
        if (p >= 1.0f) p -= 1.0f;
    }
    return p;
}
static float pulse(float *o, int n, float p, float w, float g, float dg, float pw, float dpw)
{
    const float iw = dw_rcp(w);
    for (int i = 0; i < n; i++) {
        g += dg; pw += dpw;
        float q = p + 1.0f - pw;
        if (q >= 1.0f) q -= 1.0f;
        /* two saws apart; what is left of a still part is taken away */
        o[i] += (p < pw ? 1.0f : -1.0f) * g + (blep(p, w, iw) - blep(q, w, iw)) * g - (pw + pw - 1.0f) * g;
        p += w;
        if (p >= 1.0f) p -= 1.0f;
    }
    return p;
}
static float tri(float *o, int n, float p, float w, float g, float dg)
{
    for (int i = 0; i < n; i++) {
        g += dg;
        const float x = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
        o[i] += x * g;
        p += w;
        if (p >= 1.0f) p -= 1.0f;
    }
    return p;
}
static float sine(float *o, int n, float p, float w, float g, float dg)
{
    for (int i = 0; i < n; i++) {
        g += dg;
        float x = p < 0.5f ? p : p - 1.0f; /* -.5 .. .5 */
        if (x > 0.25f) x = 0.5f - x;
        else if (x < -0.25f) x = -0.5f - x;
        const float y = x * x;
        o[i] += x * (6.2831853f + y * (-41.341702f + y * (81.605249f + y * (-76.70586f + y * 39.71067f)))) * g;
        p += w;
        if (p >= 1.0f) p -= 1.0f;
    }
    return p;
}
float dwi_osc(int wave, float *o, int n, float p, float w, float g0, float g1, float pw0, float pw1)
{
    const float in = dwi_inv[n], dg = (g1 - g0) * in;
    switch (wave) {
    case 1: return pulse(o, n, p, w, g0, dg, pw0, (pw1 - pw0) * in);
    case 2: return tri(o, n, p, w, g0, dg);
    case 3: return sine(o, n, p, w, g0, dg);
    default: return saw(o, n, p, w, g0, dg);
    }
}
void dwi_noise(float *o, int n, float g, uint32_t *rnd)
{
    uint32_t x = *rnd;
    const float k = g * 4.6566129e-10f;
    for (int i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; o[i] += (float)(int32_t)x * k; }
    *rnd = x;
}

/* ---- the filter: two poles whose state stays put when the knob moves ------------ */

void dwi_svf(float *o, int n, float *z, float g, float k, int out, float drive)
{
    const float a1 = dw_rcp(1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float       s1 = z[0], s2 = z[1];
    for (int i = 0; i < n; i++) {
        float x = o[i];
        if (drive > 0) x = dw_soft(x * drive);
        const float v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = v1 + v1 - s1;
        s2 = v2 + v2 - s2;
        o[i] = out == 0 ? v2 : out == 1 ? v1 * k : x - k * v1 - v2;
    }
    z[0] = s1; z[1] = s2;
}
void dwi_ramp(float *o, int n, float g0, float g1)
{
    const float dg = (g1 - g0) * dwi_inv[n];
    for (int i = 0; i < n; i++) { g0 += dg; o[i] *= g0; }
}
void dwi_add(float *l, float *r, const float *o, int n, float gl, float gr)
{
    for (int i = 0; i < n; i++) { l[i] += o[i] * gl; r[i] += o[i] * gr; }
}

/* ---- recordings ------------------------------------------------------------------- */

static inline float curve(float a, float b, float c, float d, float f)
{
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * f + c2) * f + c1) * f + b;
}
/* frames made: fewer than n when the recording is over */
int dwi_sample(dw_voice *v, float *o, int n, uint32_t step)
{
    const dw_zone *z = v->zn;
    const int16_t *d = z->d;
    const int      loop = (z->flags & DZ_LOOP) != 0;
    const uint32_t end = loop ? z->l1 : z->n, lap = z->l1 - z->l0;
    uint32_t       pos = v->pos, frac = v->frac; /* step and frac: 16 bits below the point */
    int            i = 0;
    while (i < n) {
        /* as far as four points can be read without looking */
        while (i < n && pos >= 1 && pos + 2 < end) {
            const int16_t *p = d + pos;
            o[i++] = curve(p[-1], p[0], p[1], p[2], (float)frac * (1.0f / 65536)) * (1.0f / 32768);
            frac += step;
            pos += frac >> 16;
            frac &= 0xFFFF;
        }
        if (i >= n) break;
        if (pos >= end) {
            if (!loop || !lap) break;
            pos -= lap * ((pos - end) >= lap ? 2u : 1u);
            continue;
        }
        float q[4];
        for (int k = 0; k < 4; k++) {
            int64_t at = (int64_t)pos + k - 1;
            if (at < 0) at = 0;
            if (at >= end) at = loop ? at - lap : -1;
            q[k] = at < 0 ? 0 : (float)d[at];
        }
        o[i++] = curve(q[0], q[1], q[2], q[3], (float)frac * (1.0f / 65536)) * (1.0f / 32768);
        frac += step;
        pos += frac >> 16;
        frac &= 0xFFFF;
    }
    v->pos = pos; v->frac = frac;
    return i;
}
/* of two sides, `ch` of them in the memory; pos goes on, frames made */
void dwi_stretch(float *l, float *r, int n, const int16_t *d, uint32_t mask, uint32_t *at, uint32_t *fr, uint32_t step, int ch, float *g, float to)
{
    uint32_t pos = *at, frac = *fr;
    float    k = *g;
    const float dk = (to - k) * dwi_inv[n];
    for (int i = 0; i < n; i++) {
        const uint32_t a = (pos & mask) * (uint32_t)ch, b = ((pos + 1) & mask) * (uint32_t)ch;
        const float    f = (float)frac * (1.0f / 65536);
        k += dk;
        const float x = ((float)d[a] + (float)(d[b] - d[a]) * f) * (1.0f / 32768) * k;
        l[i] += x;
        r[i] += ch == 1 ? x : ((float)d[a + 1] + (float)(d[b + 1] - d[a + 1]) * f) * (1.0f / 32768) * k;
        frac += step;
        pos += frac >> 16;
        frac &= 0xFFFF;
    }
    *at = pos; *fr = frac; *g = k;
}
/* a track into the sum, and to the echo and the room */
void dwi_mix(dw_lane *y, dw_tstate *t, float wd, float ws)
{
    const float k = 1.0f / DW_CHUNK, dl = (t->wl - t->gl) * k, dr = (t->wr - t->gr) * k, dd = (wd - t->gd) * k, ds = (ws - t->gs) * k;
    float       gl = t->gl, gr = t->gr, gd = t->gd, gs = t->gs, top = 0;
    const int   send = wd > 0 || ws > 0 || gd > 0 || gs > 0;
    for (int i = 0; i < DW_CHUNK; i++) {
        gl += dl; gr += dr;
        const float a = y->tl[i] * gl, b = y->tr[i] * gr, m = a + b, h = m < 0 ? -m : m;
        y->l[i] += a; y->r[i] += b;
        if (h > top) top = h;
        if (send) { gd += dd; gs += ds; y->d[i] += m * gd; y->s[i] += m * gs; }
    }
    t->gl = t->wl; t->gr = t->wr; t->gd = wd; t->gs = ws;
    top *= 0.5f;
    t->peak = top > t->peak ? top : t->peak * 0.93f;
}
