/*
 * wt - the inner loops: everything here runs for every sample of every voice,
 * and this file is what belongs in fast memory (hot_src in tools/apps.json).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "wt_osc.h"

void wt_add(float *o, const int16_t *t, int lg, uint32_t ph, uint32_t inc, float g, float dg)
{
    const int sh = 32 - lg;
    for (int i = 0; i < WT_B; i++) {
        const int16_t *q = t + (ph >> sh);
        const int32_t  a = q[0], b = q[1], f = (int32_t)((ph << lg) >> 17);
        o[i] += (float)(a * 32768 + (b - a) * f) * g;
        g += dg;
        ph += inc;
    }
}
#ifndef WT_SMALL /* there every byte of this file is one the room has not */
/* Two and three at once that differ in pitch only: the sum is made in whole
 * numbers, so what a point costs besides the reading is paid once.  Three of
 * a super saw take the time of one and a half. */
void wt_add2(float *o, const int16_t *t, int lg, const uint32_t *ph, const uint32_t *inc, float g, float dg)
{
    const int sh = 19 - lg;
    uint32_t  a = ph[0], b = ph[1];
    const uint32_t da = inc[0], db = inc[1];
    g *= 4; dg *= 4; /* 13 bits between two points, not 15: three fit in a word */
    for (int i = 0; i < WT_B; i++) {
        uint32_t       p = a >> sh;
        const int16_t *q = t + (p >> 13);
        int32_t        y = q[0] * 8192 + (q[1] - q[0]) * (int32_t)(p & 8191);
        p = b >> sh; q = t + (p >> 13);
        y += q[0] * 8192 + (q[1] - q[0]) * (int32_t)(p & 8191);
        a += da; b += db;
        o[i] += (float)y * g;
        g += dg;
    }
}
void wt_add3(float *o, const int16_t *t, int lg, const uint32_t *ph, const uint32_t *inc, float g, float dg)
{
    const int sh = 19 - lg;
    uint32_t  a = ph[0], b = ph[1], c = ph[2];
    const uint32_t da = inc[0], db = inc[1], dc = inc[2];
    g *= 4; dg *= 4;
    for (int i = 0; i < WT_B; i++) {
        uint32_t       p = a >> sh;
        const int16_t *q = t + (p >> 13);
        int32_t        y = q[0] * 8192 + (q[1] - q[0]) * (int32_t)(p & 8191);
        p = b >> sh; q = t + (p >> 13);
        y += q[0] * 8192 + (q[1] - q[0]) * (int32_t)(p & 8191);
        p = c >> sh; q = t + (p >> 13);
        y += q[0] * 8192 + (q[1] - q[0]) * (int32_t)(p & 8191);
        a += da; b += db; c += dc;
        o[i] += (float)y * g;
        g += dg;
    }
}
#endif
void wt_add_at(float *o, const int16_t *t, int lg, const uint32_t *ph, float g, float dg)
{
    const int sh = 32 - lg;
    for (int i = 0; i < WT_B; i++) {
        const uint32_t p = ph[i];
        const int16_t *q = t + (p >> sh);
        const int32_t  a = q[0], b = q[1], f = (int32_t)((p << lg) >> 17);
        o[i] += (float)(a * 32768 + (b - a) * f) * g;
        g += dg;
    }
}
/* The brightest copy has only four points for its last harmonic, and a straight
 * line between them would be heard on a bass; it is read through four points.
 * Only keys below 52 Hz are, so nobody pays for it who does not need it. */
static inline float curve(const int16_t *t, uint32_t p)
{
    const uint32_t k = p >> (32 - WT_LG);
    const float    u = (float)((p << WT_LG) >> 8) * (1.0f / 16777216), a = t[(k - 1) & (WT_N - 1)], b = t[k], c = t[k + 1], e = t[(k + 2) & (WT_N - 1)];
    return 32768.0f * (b + 0.5f * u * (c - a + u * (2 * a - 5 * b + 4 * c - e + u * (3 * (b - c) + e - a))));
}
void wt_add_fine(float *o, const int16_t *t, uint32_t ph, uint32_t inc, float g, float dg)
{
    for (int i = 0; i < WT_B; i++) { o[i] += curve(t, ph) * g; g += dg; ph += inc; }
}
void wt_add_fine_at(float *o, const int16_t *t, const uint32_t *ph, float g, float dg)
{
    for (int i = 0; i < WT_B; i++) { o[i] += curve(t, ph[i]) * g; g += dg; }
}
void wt_mix(float *o, const float *x, float g, float dg)
{
    for (int i = 0; i < WT_B; i++) { o[i] += x[i] * g; g += dg; }
}

void wt_put(float *o, const float *x, float g, float dg)
{
    for (int i = 0; i < WT_B; i++) { o[i] = x[i] * g; g += dg; }
}

/* ---- filters ------------------------------------------------------------- */

#define STEPS (1.0f / WT_B)
static inline float sat(float x) /* 1.5 comes out as 1, and nothing louder */
{
    x = wt_clamp(x, -1.5f, 1.5f);
    return x - x * x * x * (4.0f / 27);
}
/* two poles, trapezoidal (A. Simper's form); c: a1 a2 a3 m0 m1 m2, d how they move */
void wt_svf(float *x, float *s, const float *c, const float *d)
{
    float a1 = c[0], a2 = c[1], a3 = c[2], m0 = c[3], m1 = c[4], m2 = c[5], u = s[0], w = s[1];
    for (int i = 0; i < WT_B; i++) {
        const float v0 = x[i], v3 = v0 - w;
        const float v1 = a1 * u + a2 * v3, v2 = w + a2 * u + a3 * v3;
        u = 2 * v1 - u; w = 2 * v2 - w;
        x[i] = m0 * v0 + m1 * v1 + m2 * v2;
        a1 += d[0]; a2 += d[1]; a3 += d[2]; m0 += d[3]; m1 += d[4]; m2 += d[5];
    }
    s[0] = u; s[1] = w;
}
#ifndef WT_SMALL
/* Two sides with one set of numbers: they are read and moved once. */
void wt_svf2(float *restrict l, float *restrict r, float *restrict sl, float *restrict sr, const float *c, const float *d)
{
    for (int i = 0; i < 6; i++) if (d[i] != 0) { wt_svf(l, sl, c, d); wt_svf(r, sr, c, d); return; }
    const float a1 = c[0], a2 = c[1], a3 = c[2], m0 = c[3], m1 = c[4], m2 = c[5];
    for (int h = 0; h < 2; h++) {
        float *restrict x = h ? r : l, *restrict s = h ? sr : sl;
        float u = s[0], w = s[1];
        for (int i = 0; i < WT_B; i++) {
            const float v0 = x[i], v3 = v0 - w;
            const float v1 = a1 * u + a2 * v3, v2 = w + a2 * u + a3 * v3;
            u = v1 + v1 - u; w = v2 + v2 - w;
            x[i] = m0 * v0 + m1 * v1 + m2 * v2;
        }
        s[0] = u; s[1] = w;
    }
}
/* two poles that let the lows through, both sides */
static void low2(float *restrict l, float *restrict r, float *restrict sl, float *restrict sr, const float *c, const float *d)
{
    float       a1 = c[0], a2 = c[1], a3 = c[2], u = sl[0], w = sl[1], p = sr[0], q = sr[1];
    const float d1 = d[0], d2 = d[1], d3 = d[2];
    for (int i = 0; i < WT_B; i++) {
        float v3 = l[i] - w, v1 = a1 * u + a2 * v3, v2 = w + a2 * u + a3 * v3;
        l[i] = v2;
        u = v1 + v1 - u; w = v2 + v2 - w;
        v3 = r[i] - q; v1 = a1 * p + a2 * v3; v2 = q + a2 * p + a3 * v3;
        r[i] = v2;
        p = v1 + v1 - p; q = v2 + v2 - q;
        a1 += d1; a2 += d2; a3 += d3;
    }
    sl[0] = u; sl[1] = w; sr[0] = p; sr[1] = q;
}
#endif
/* the same as a band of its own, added to `o` */
static void band(float *o, const float *x, float *s, const float *c, const float *d)
{
    float a1 = c[0], a2 = c[1], g = c[2], u = s[0], w = s[1];
    for (int i = 0; i < WT_B; i++) {
        const float v3 = x[i] - w, v1 = a1 * u + a2 * v3;
        /* a3 = g a2, and g a2 u + a3 v3 + w is w + g v1 */
        const float v2 = w + g * v1;
        u = 2 * v1 - u; w = 2 * v2 - w;
        o[i] += v1;
        a1 += d[0]; a2 += d[1]; g += d[2];
    }
    s[0] = u; s[1] = w;
}
/* four poles in a row and the way back, solved at once; the input of the first
 * is where the transistors give in.  c: G, k, 1 / (1 + k G^4), 1 - G */
static void ladder(float *x, float *s, const float *c, const float *d)
{
    float G = c[0], k = c[1], n = c[2], q = c[3], a = s[0], b = s[1], e = s[2], f = s[3];
    for (int i = 0; i < WT_B; i++) {
        const float back = q * (f + G * (e + G * (b + G * a)));
        const float in = sat((x[i] * (1 + 0.5f * k) - k * back) * n);
        float v = (in - a) * G, y = v + a; a = y + v;
        v = (y - b) * G; y = v + b; b = y + v;
        v = (y - e) * G; y = v + e; e = y + v;
        v = (y - f) * G; y = v + f; f = y + v;
        x[i] = y;
        G += d[0]; k += d[1]; n += d[2]; q += d[3];
    }
    s[0] = a; s[1] = b; s[2] = e; s[3] = f;
}
/* six all-passes: c: a, feedback */
void wt_phaser(float *x, float *s, const float *c, const float *d)
{
    float a = c[0], fb = c[1];
    for (int i = 0; i < WT_B; i++) {
        const float in = x[i] + s[6] * fb;
        float       y = in;
        for (int j = 0; j < 6; j++) { const float v = a * y + s[j]; s[j] = y - a * v; y = v; }
        s[6] = y;
        x[i] = 0.5f * (in + y);
        a += d[0]; fb += d[1];
    }
}
float wt_tan1(float x) /* tan(pi x), x to .45 */
{
    return wt_sin1(x * 0.5f) * wt_rcp(wt_sin1(x * 0.5f + 0.25f));
}
void wt_poles(float *c, float g, float k)
{
    c[0] = wt_rcp(1 + g * (g + k)); c[1] = g * c[0]; c[2] = g * c[1];
}
const float wt_formant[5][3] = { /* octaves above 100 Hz: a e i o u */
    { 2.87f, 3.45f, 4.61f }, { 2.00f, 4.20f, 4.64f }, { 1.43f, 4.52f, 4.91f }, { 2.17f, 3.07f, 4.58f }, { 1.58f, 3.12f, 4.49f } };

static void aims(int type, float *c, float *c2, float hz, float cut01, float res, float rate)
{
    const float per = wt_rcp(rate), g = wt_tan1(wt_min(hz * per, 0.45f));
    float       k = 2 - 1.95f * res;
    switch (type) {
    default: /* LP12 */ wt_poles(c, g, k); c[3] = 0; c[4] = 0; c[5] = 1; break;
    case WF_BP12: wt_poles(c, g, k); c[3] = 0; c[4] = k; c[5] = 0; break;
    case WF_HP12: wt_poles(c, g, k); c[3] = 1; c[4] = -k; c[5] = -1; break;
    case WF_NOTCH: wt_poles(c, g, k); c[3] = 1; c[4] = -k; c[5] = 0; break;
    case WF_PEAK: k = 1.2f - 0.9f * res; wt_poles(c, g, k); c[3] = 1; c[4] = k * res * 5; c[5] = 0; break;
    case WF_LP24: wt_poles(c, g, 1.848f); c[3] = 0; c[4] = 0; c[5] = 1; wt_poles(c2, g, 1.848f - 1.80f * res); c2[3] = 0; c2[4] = 0; c2[5] = 1; break;
    case WF_BP24: k = 2 - 1.8f * res; wt_poles(c, g, k); c[3] = 0; c[4] = k; c[5] = 0; for (int i = 0; i < 6; i++) c2[i] = c[i]; break;
    case WF_HP24: wt_poles(c, g, 1.848f); c[3] = 1; c[4] = -1.848f; c[5] = -1; k = 1.848f - 1.80f * res; wt_poles(c2, g, k); c2[3] = 1; c2[4] = -k; c2[5] = -1; break;
    case WF_LADDER: { const float q = wt_rcp(1 + g), G = g * q, kk = res * 4.1f; c[0] = G; c[1] = kk; c[2] = wt_rcp(1 + kk * G * G * G * G); c[3] = q; break; }
    case WF_COMBP: case WF_COMBM: c[0] = wt_clamp(rate * wt_rcp(hz) - 0.43f, 1.0f, WT_LINE - 3); c[1] = (type == WF_COMBP ? 0.99f : -0.99f) * res; c[2] = 1 - 0.75f * res * res; break;
    case WF_PHASER: c[0] = (g - 1) * wt_rcp(g + 1); c[1] = res * 0.93f; break;
    case WF_VOWEL: {
        const float p = cut01 * 3.999f, u = p - (float)(int)p;
        const int   v = (int)p;
        k = 0.45f - 0.40f * res;
        for (int j = 0; j < 3; j++) {
            const float f = 100 * wt_exp2(wt_formant[v][j] + (wt_formant[v + 1][j] - wt_formant[v][j]) * u), gg = wt_tan1(wt_min(f * per, 0.45f));
            float t[3];
            wt_poles(t, gg, k);
            c[3 * j] = t[0]; c[3 * j + 1] = t[1]; c[3 * j + 2] = gg;
        }
        c[9] = wt_sqrt(k) * 0.9f; /* the top of a band is 1 / k high */
        break;
    }
    }
}
void wt_filter_run(wt_filter *f, float *l, float *r, int type, float cut, float cut01, float res, float drive, float mix, float rate)
{
    float c[12] = { 0 }, d[12], in[WT_B];
    aims(type, c, c + 6, cut, cut01, res, rate);
    if (f->type != type) {
        const int first = f->type < 0;
        for (int i = 0; i < 12; i++) f->c[i] = c[i];
        for (int h = 0; h < 2; h++) for (int i = 0; i < 8; i++) f->s[h][i] = 0;
        if (first) { f->drv = drive; f->mix = mix; }
        f->type = (int8_t)type; f->used = 0;
        if (type == WF_COMBP || type == WF_COMBM) for (int h = 0; h < 2; h++) if (f->line[h]) wt_comb_clean(f->line[h]);
    }
    for (int i = 0; i < 12; i++) d[i] = (c[i] - f->c[i]) * STEPS;
    if (r && f->used == 1) for (int i = 0; i < 8; i++) f->s[1][i] = f->s[0][i]; /* it was one side until now */
    f->used = r ? 2 : 1;
    const float dm = (mix - f->mix) * STEPS;
    const int   some = f->mix < 0.999f || mix < 0.999f;
    for (int h = 0; h < (r ? 2 : 1); h++) {
        float *x = h ? r : l, *s = f->s[h];
        if (some) for (int i = 0; i < WT_B; i++) in[i] = x[i];
        if (drive > 0.002f || f->drv > 0.002f) {
            float g = 1 + f->drv * f->drv * 20, w = wt_min(1, f->drv * 10), p = wt_rcp(1 + f->drv * 1.2f);
            const float dg = (1 + drive * drive * 20 - g) * STEPS, dw = (wt_min(1, drive * 10) - w) * STEPS, dp = (wt_rcp(1 + drive * 1.2f) - p) * STEPS;
            if (w == 1 && dw == 0) for (int i = 0; i < WT_B; i++) { x[i] = sat(x[i] * g) * p; g += dg; p += dp; }
            else for (int i = 0; i < WT_B; i++) { x[i] += w * (sat(x[i] * g) * p - x[i]); g += dg; w += dw; p += dp; }
        }
#ifndef WT_SMALL
        if (r && !some && (type == WF_LP24 || type == WF_LP12)) {
            if (!h) continue; /* both together, once both have been driven */
            low2(l, r, f->s[0], f->s[1], f->c, d);
            if (type == WF_LP24) low2(l, r, f->s[0] + 2, f->s[1] + 2, f->c + 6, d + 6);
            continue;
        }
#endif
        switch (type) {
        case WF_LADDER: ladder(x, s, f->c, d); break;
        case WF_COMBP: case WF_COMBM: if (f->line[h]) wt_comb(x, f->line[h], f->at, s, f->c, d); break;
        case WF_PHASER: wt_phaser(x, s, f->c, d); break;
        case WF_VOWEL: {
            float o[WT_B];
            for (int i = 0; i < WT_B; i++) o[i] = 0;
            for (int j = 0; j < 3; j++) band(o, x, s + 2 * j, f->c + 3 * j, d + 3 * j);
            float g = f->c[9];
            for (int i = 0; i < WT_B; i++) { x[i] = o[i] * g; g += d[9]; }
            break;
        }
        default:
            wt_svf(x, s, f->c, d);
            if (type == WF_LP24 || type == WF_BP24 || type == WF_HP24) wt_svf(x, s + 2, f->c + 6, d + 6);
        }
        if (some) { float m = f->mix; for (int i = 0; i < WT_B; i++) { x[i] = in[i] + (x[i] - in[i]) * m; m += dm; } }
    }
    f->at = (uint16_t)(f->at + WT_B);
    f->drv = drive; f->mix = mix;
    for (int i = 0; i < 12; i++) f->c[i] = c[i];
}
/* ---- frames in fast memory ----------------------------------------------- */

#define FRESH 12u /* blocks: what was played so lately is not thrown out for another */

const int16_t *wt_cache_get(wt_lane *ln, const wt_table *t, int which, int frame, int lv)
{
    wt_cache *c = &ln->cache;
    const int id = (which * WT_FRAMES + frame) * WT_LEVELS + lv, w = c->where[id];
    const int16_t *from = wt_frame(t, frame, lv);
    if (w) {
        const int sl = (w - 1) >> 2, part = (w - 1) & 3;
        c->s[sl].used[part] = c->tick;
        c->hits++;
        return (const int16_t *)(c->mem + sl * WT_SLAB + part * (WT_SLAB / c->s[sl].cls));
    }
    const int lg = wt_level_lg(lv), cls = lg == 11 ? 1 : lg == 10 ? 2 : 4;
    int       best = -1;
    uint32_t  age = FRESH;
    /* a place of the right size that is free or was not played for longest, else a whole slab */
    for (int i = 0; i < c->slabs; i++) {
        if (c->s[i].cls == cls) { for (int p = 0; p < cls; p++) { const uint32_t a = c->s[i].who[p] < 0 ? 0xFFFFFFFFu : c->tick - c->s[i].used[p]; if (a > age) { age = a; best = i * 4 + p; } } }
        else {
            uint32_t a = 0xFFFFFFFEu;
            for (int p = 0; p < c->s[i].cls; p++) if (c->s[i].who[p] >= 0 && c->tick - c->s[i].used[p] < a) a = c->tick - c->s[i].used[p];
            if (a > age) { age = a; best = i * 4 | 0x1000; }
        }
    }
    if (best < 0) { c->misses++; return from; }
    int sl = best >> 2, part = best & 3;
    if (best & 0x1000) {
        sl = (best & 0xFFF) >> 2; part = 0;
        for (int p = 0; p < 4; p++) { if (p < c->s[sl].cls && c->s[sl].who[p] >= 0) c->where[c->s[sl].who[p]] = 0; c->s[sl].who[p] = -1; }
        c->s[sl].cls = (uint8_t)cls;
    } else if (c->s[sl].who[part] >= 0) c->where[c->s[sl].who[part]] = 0;
    c->s[sl].who[part] = (int16_t)id; c->s[sl].used[part] = c->tick;
    c->where[id] = (uint8_t)(1 + sl * 4 + part);
    c->copies++;
    uint32_t       *to = (uint32_t *)(void *)(c->mem + sl * WT_SLAB + part * (WT_SLAB / cls));
    const uint32_t *fr = (const uint32_t *)(const void *)from;
    for (int i = 0; i < ((1 << lg) + 2) / 2; i++) to[i] = fr[i];
    return (const int16_t *)to;
}
