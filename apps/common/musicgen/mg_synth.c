/*
 * MUSICGEN - the instrument.  See mg_synth.h.
 *
 * Voices are mono and placed with a pan; width comes from spreading the notes
 * of a pad and from the room.  The room and the echo run at half the rate in
 * 16-bit lines: they are dark anyway, and that is a quarter of the work and an
 * eighth of the memory of the version this was ported from.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "mg_synth_i.h"

static const uint8_t k_apl[6] = { 35, 95, 27, 69, 43, 105 };
static const float   k_apg[6] = { .7f, .7f, .65f, .65f, .6f, .6f };

/* ---- the renderer -------------------------------------------------------- */

#ifdef __xtensa__
#define SMALL __attribute__((noinline, optimize("Os")))
#else
#define SMALL
#endif

SMALL static void event(mg_synth *s, const mg_sev *e)
{
    if (e->type == MGE_ROOM) { s->r0 = s->room; s->rx = 0; s->rk = 8 * B / maxf(B, e->d); s->rt = 1; return; }
    if (e->tr >= s->n) return;
    chan *c = &s->ch[e->tr];
    if (e->type >= MGE_CUT) {
        const uint32_t pcs = (uint32_t)e->d, trs = (uint32_t)e->gl, hang = e->v | (uint32_t)e->fl << 8;
        if (e->type == MGE_LAY && (e->p || e->v || !e->fl)) { c->lay = e->p * (1.0f / 255); c->layt = e->v * (1.0f / 255); c->layk = (c->layt - c->lay) * B / maxf(B, e->d); return; }
        for (int i = 0; i < s->nv; i++) {
            voice *v = &s->v[i];
            if (!v->on || v->rel) continue;
            if (e->type == MGE_LAY) { if (v->tr == e->tr) v->end = s->frame; continue; }
            const int t = v->tr - e->tr;
            if (t < 0 || t >= MG_DECK || !(trs >> t & 1) || (pcs >> ((int)(v->kto + .5f) % 12) & 1)) continue;
            v->end = s->frame;
            if (hang >> t & 1) v->rk = maxf(v->rk, mgf_exp(-DT / .5f));
        }
        return;
    }
    if (e->type == 0) { mgi_note_on(s, e); return; }
    if (e->type == 2) { c->bend = e->d; return; }
    switch (e->v) {
    case 11: c->expt = mgf_pow(e->d * (1.0f / 127), 1.6f); break;
    case 1: c->mod = e->d * (1.0f / 127); break;
    case 74: c->cc74 = e->d; break;
    case 71: c->cc71 = e->d; break;
    case 10: c->pan = (e->d - 64) * (1.0f / 64); break;
    default: break;
    }
}

/* Add one oscillator to a block: 0 sine, 1 triangle, 2 saw, 3 square, and the
 * shapes between.  Returns the phase. */
/*
 * Phases are floats in turns between blocks and 32-bit integers inside one:
 * an integer wraps by itself, and the sine is a table look-up.  On the LX7
 * this is a third of what comparing and folding floats costs.
 */
#define TURN(a) ((float)((a) >> 8) * (1.0f / 16777216))
static inline float tri0(uint32_t a) /* -1 at 0, 1 at a half */
{
    const int32_t x = (int32_t)(a ^ 0x80000000u) >> 1;
    return 1 - (float)(x < 0 ? -x : x) * (1.0f / 536870912);
}
static inline float ramp(uint32_t a) { return (float)(int32_t)(a ^ 0x80000000u) * (1.0f / 2147483648.0f); }
static inline float blep(uint32_t a, uint32_t d, float di)
{
    if (a < d) { const float t = (float)(int32_t)a * di; return t + t - t * t - 1; }
    if (a > (uint32_t)-(int32_t)d) { const float t = (float)(int32_t)a * di; return t * t + t + t + 1; }
    return 0;
}
__attribute__((noinline)) float mgi_add_osc(const float *sn, float *o, float a0, float d0, float w, float g)
{
    uint32_t       a = FIX(a0);
    const uint32_t d = FIX(d0);
    if (w <= 1.0001f) {
        const float u = minf(1, w) * g, t = g - u;
        if (u < .02f * g) for (int i = 0; i < B; i++) { a += d; o[i] += SINE(a) * g; }
        else for (int i = 0; i < B; i++) { a += d; o[i] += SINE(a) * t + tri0(a + 0x40000000u) * u; }
        return TURN(a);
    }
    const float kt = (w < 2 ? 2 - w : 0) * g, ks = (w < 2 ? w - 1 : 3 - w) * .8f * g, kq = w > 2 ? (w - 2) * .6f * g : 0, di = mgf_rcp((float)(int32_t)d);
    if (kq != 0) for (int i = 0; i < B; i++) {
        a += d;
        const float b = blep(a, d, di), e = blep(a + 0x80000000u, d, di);
        o[i] += (ramp(a) - b) * ks + ((a >> 31 ? -1.0f : 1.0f) + b - e) * kq;
    } else for (int i = 0; i < B; i++) {
        a += d;
        o[i] += (ramp(a) - blep(a, d, di)) * ks + tri0(a) * kt;
    }
    return TURN(a);
}
/* mgf_tanh without its division, within 2 % */
static inline float bend(float x)
{
    if (x > 3.0f) return 1;
    if (x < -3.0f) return -1;
    const float q = x * x;
    return x * (.992516f + q * (-.257639f + q * (.0514144f + q * (-.0054844f + q * .00022869f))));
}

static void svf(float *x, float *z1, float *z2, float fc, float q)
{
    const float g = mgf_tan(3.1415927f * minf(fc, MG_RATE * .42f) * PER), k = mgf_rcp(maxf(.5f, q)), a1 = mgf_rcp(1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float a = *z1, b = *z2;
    for (int i = 0; i < B; i++) {
        const float v3 = x[i] - b, v1 = a1 * a + a2 * v3, v2 = b + a2 * a + a3 * v3;
        a = 2 * v1 - a; b = 2 * v2 - b; x[i] = v2;
    }
    *z1 = a; *z2 = b;
}

/*
 * The loops below are functions of their own, never inlined: the core has
 * sixteen float registers, and inside a big function the compiler runs out of
 * them and fetches every constant again for every sample.
 */
#ifdef __xtensa__
#define LEAF __attribute__((noinline))
#else
#define LEAF
#endif

/* A high-pass, a soft limit, four poles kept at half scale.  The limit is
 * mgf_tanh within 3 %. */
LEAF void mgi_ladder(float *o, float *z, float kh, float g, float K, float drv, float mg)
{
    float z0 = z[0], z1 = z[1], z2 = z[2], z3 = z[3], h = z[4];
    for (int i = 0; i < B; i++) {
        const float y = o[i];
        h += (y - h) * kh;
        float       x = (y - h) * drv - K * z3;
        const float q = x * x;
        if (q < 3.24f) x *= .9932189f + q * (-.2450364f + q * .0337016f);
        else x = x > 0 ? 1 : -1;
        z0 += g * (x - z0); z1 += g * (z0 - z1); z2 += g * (z1 - z2); z3 += g * (z2 - z3);
        o[i] = z3 * mg;
    }
    z[0] = z0; z[1] = z1; z[2] = z2; z[3] = z3; z[4] = h;
}
/* a band-pass of tangent `w` and 1/Q `iq`, added to o; the same response as a
 * state-variable filter for half the work, and these move slowly enough */
LEAF void mgi_formant(float *o, const float *in, float *b, float w, float iq, float gain)
{
    const float n = mgf_rcp(1 + w * (w + iq)), a1 = 2 * (w * w - 1) * n, a2 = (1 + w * (w - iq)) * n, k = w * n;
    float       s1 = b[0], s2 = b[1];
    for (int i = 0; i < B; i++) {
        const float x = in[i] * k, y = x + s1;
        s1 = s2 - a1 * y;
        s2 = -x - a2 * y;
        o[i] += y * gain;
    }
    b[0] = s1; b[1] = s2;
}
LEAF void mgi_fm_osc(const float *sn, float *o, float *pa, float *pm, float da, float dm, float fd, float t, float u)
{
    uint32_t       x = FIX(*pa), y = FIX(*pm);
    const uint32_t dx = FIX(da), dy = FIX(dm);
    const float    fs = fd * 65536;
    for (int i = 0; i < B; i++) {
        x += dx; y += dy;
        const uint32_t e = x + ((uint32_t)(int32_t)(SINE(y) * fs) << 16);
        o[i] += SINE(e) * t + tri0(e + 0x40000000u) * u;
    }
    *pa = TURN(x); *pm = TURN(y);
}
LEAF void mgi_tone(const float *sn, float *o, float *pa, float da, float ga, float gs)
{
    uint32_t       x = FIX(*pa);
    const uint32_t dx = FIX(da);
    for (int i = 0; i < B; i++) { x += dx; ga += gs; o[i] += SINE(x) * ga; }
    *pa = TURN(x);
}
/* three tones in one pass: most of a tone alone is fetching and storing `o` */
LEAF void mgi_tones(const float *sn, float *o, float **pa, const float *da, const float *ga, const float *gs)
{
    uint32_t       x = FIX(*pa[0]), y = FIX(*pa[1]), z = FIX(*pa[2]);
    const uint32_t dx = FIX(da[0]), dy = FIX(da[1]), dz = FIX(da[2]);
    float          a = ga[0], b = ga[1], c = ga[2];
    const float    sa = gs[0], sb = gs[1], sc = gs[2];
    for (int i = 0; i < B; i++) {
        float q = o[i];
        x += dx; y += dy; z += dz;
        a += sa; b += sb; c += sc;
        q += SINE(x) * a; q += SINE(y) * b; q += SINE(z) * c;
        o[i] = q;
    }
    *pa[0] = TURN(x); *pa[1] = TURN(y); *pa[2] = TURN(z);
}
LEAF void mgi_hiss(mg_synth *s, float *o, float g)
{
    uint32_t r = s->rnd;
    g *= 4.6566129e-10f;
    for (int i = 0; i < B; i++) { r = r * 1664525u + 1013904223u; o[i] += (float)(int32_t)r * g; }
    s->rnd = r;
}

/* ---- a fitted preset ----------------------------------------------------- */

/* ---- a small patch ------------------------------------------------------- */

static void patch_block(mg_synth *s, voice *v, const chan *c, float k, float *o)
{
    const patch *p = v->p;
    const float  f0 = 440.0f / MG_RATE * mgf_exp2((k - 69) * (1.0f / 12));
    int          i, u;
    for (i = 0; i < B; i++) o[i] = 0;
    if (p->osc == NOISE) for (i = 0; i < B; i++) o[i] = rnd(s) * .5f;
    else if (p->osc == CRACK) for (i = 0; i < B; i++) { const float x = rnd(s); v->cr *= .67f; if (mgf_abs(rnd(s)) < .0007f) v->cr = x * mgf_abs(x) * 2; o[i] = v->cr + x * .018f; }
    else {
        int n = p->n;
        if (s->level < 2 && n > 3) n = 3;
        if (s->level < 1 && n > 2) n = 2;
        const float g0 = n == p->n ? 1 : mgf_sqrt((float)p->n / n);
        for (u = 0; u < n; u++) {
            const float w = n > 1 ? (float)u / (n - 1) * 2 - 1 : 0, d = minf(.45f, f0 * mgf_exp2(w * p->det * (1.0f / 1200)));
            float a = v->p1[u];
            if (p->fmi > 0) {
                const float ix = p->fmi * mgf_exp(-3 * v->age * mgf_rcp(p->fmd)) * (.4f + .8f * v->vel) * (1 / PI2);
                float m = v->pm[u], dm = d * p->fmr;
                dm -= (float)(int)dm;
                mgi_fm_osc(s->sn, o, &a, &m, d, dm, ix, 1, 0);
                v->pm[u] = m;
            } else if (p->osc == ORG) {
                const float   *sn = s->sn;
                uint32_t       x = FIX(a);
                const uint32_t dx = FIX(d);
                for (i = 0; i < B; i++) { x += dx; o[i] += SINE(x) + .6f * SINE(x * 2) + .35f * SINE(x * 3); }
                a = TURN(x);
            } else if (p->osc == PULSE) { /* two saws, one a pulse behind the other */
                (void)mgi_add_osc(s->sn, o, a + 1 - p->pw - (float)(int)(a + 1 - p->pw), d, 2, 1.25f);
                a = mgi_add_osc(s->sn, o, a, d, 2, -1.25f);
            } else if (p->osc == STEPS) {
                uint32_t       x = FIX(a);
                const uint32_t dx = FIX(d);
                for (i = 0; i < B; i++) { x += dx; o[i] += (float)(int)(7.5f * tri0(x + 0x80000000u) + 8.0f) * (1 / 7.5f) - 1.0666667f; }
                a = TURN(x);
            } else a = mgi_add_osc(s->sn, o, a, d, p->osc == SAW ? 2 : p->osc == SQ ? 3 : p->osc == TRI ? 1 : 0, g0 * (p->osc == SAW ? 1.25f : p->osc == SQ ? 1.6667f : 1));
            v->p1[u] = a;
        }
        if (p->sub > 0) v->ps = mgi_add_osc(s->sn, o, v->ps, f0 * .5f, 0, p->sub * 2);
    }
    if (c->c.syn <= MGS_ACIDSQ) { /* the 303: filter envelope, accent, resonance */
        const int   ac = v->fl & ACC;
        v->fe *= mgf_exp(-DT * mgf_rcp(ac ? .09f : .07f + c->c.decay * .5f));
        const float fc = minf(MG_RATE * .4f, 70 * mgf_exp2(c->cc74s * (5.6f / 127) + v->fe * (.25f + c->c.env) * (ac ? 3.6f : 2.4f)));
        const float res = minf(.97f, .3f + c->cc71 * (.66f / 127) + (ac ? .05f : 0)), g = 1 - mgf_exp(-PI2 * .5f * PER * fc), kq = res * 4.1f, dv = ac ? 1.9f : 1.3f, og = (1 + kq * .35f) * (ac ? 1.5f : 1);
        float z1 = v->z1, z2 = v->z2, z3 = v->z3, z4 = v->z4;
        for (i = 0; i < B; i++) {
            const float in = o[i] * dv;
            for (int t = 0; t < 2; t++) { const float x = bend(in - kq * z4); z1 += g * (x - z1); z2 += g * (z1 - z2); z3 += g * (z2 - z3); z4 += g * (z3 - z4); }
            o[i] = bend(z4 * og);
        }
        v->z1 = z1; v->z2 = z2; v->z3 = z3; v->z4 = z4;
        return;
    }
    if (p->env != 0) v->fe = p->fs + (v->fe - p->fs) * mgf_exp(-DT * mgf_rcp(p->fd));
    v->lp += DT * p->lfohz;
    float x = p->env * (p->env != 0 ? v->fe : 0) + (c->cc74s - 64) * (2.6f / 64);
    if (p->lfo > 0) x += p->lfo * (mgf_sin1(v->lp) * .7f + mgf_sin1(v->lp * 2.71f) * .3f);
    if (p->osc != NOISE && p->osc != CRACK) x += (k - 60) * (.35f / 12);
    float fc = p->fc * mgf_exp2(x) * (.6f + .5f * v->vel);
    if (c->c.cut > 0) fc = minf(fc, c->c.cut);
    if (p->osc == NOISE && c->c.syn != MGS_WIND) fc *= .4f + 1.6f * v->lvl;
    svf(o, &v->z1, &v->z2, fc, .7f + p->q * 4 + maxf(0, c->cc71 - 64) * (3.0f / 64));
}

/* ---- a measured sound ---------------------------------------------------- */

static float measured_block(mg_synth *s, voice *v, const chan *c, float k, float *o, float *o2)
{
    mg_live *l = s->live;
    for (int i = 0; i < B; i++) o[i] = 0;
    if (o2) for (int i = 0; i < B; i++) o2[i] = 0;
    if (v->q.g.loop) {
        k += (mgf_sin1(v->age * .0684f + v->q.dr) + mgf_sin1(v->age * .113f + v->q.dr * 3)) * .045f;
        const int lap = lap_of(&v->q.g);
        if (v->q.r >= 0 && v->q.old < 0 && mg_live_left(l, v->q.r) <= lap) { /* the next round under the end of this one */
            const int n = mgi_round_of(s, &v->q.g, 0, ratio(k - v->q.g.root), v->amp * v->q.g.gain * c->g);
            if (n >= 0) { v->q.old = v->q.r; v->q.r = (int16_t)n; v->q.wait = MGL_AHEAD / B; }
        }
        else if (v->q.old >= 0 && v->q.wait && !--v->q.wait) mg_live_fade(l, v->q.old, mg_live_left(l, v->q.old) + MGL_AHEAD - B);
    }
    const float r = ratio(k - v->q.g.root + v->q.g.shift);
    if (v->q.old >= 0 && !mg_live_tones(l, v->q.old, r, v->q.g.gain, o, o2)) v->q.old = -1;
    if (v->q.r >= 0 && !mg_live_tones(l, v->q.r, r, v->q.g.gain, o, o2)) v->q.r = -1;
    float fc = v->q.fc;
    if (c->c.cut > 0) fc = minf(fc, c->c.cut);
    if (c->cc74s != 64) fc = minf(fc, 9000) * mgf_exp2((c->cc74s - 64) * .05f);
    /* the tones hardly reach that high; for the noise it costs nothing */
    if (fc < 8000) { svf(o, &v->z1, &v->z2, fc, .7f); if (o2) svf(o2, &v->z3, &v->z4, fc, .7f); }
    return fc < 15000 ? fc : 0;
}

/* A recording (IMA, four bits a sample).  Its top is taken down a little, on
 * the right more than on the left: see dull_l in mg_live.c. */
static const int16_t k_ima[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static float ima(voice *v, int c)
{
    static const int8_t step[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    const int at = v->q.at, t = k_ima[v->q.ix[c]];
    if (at >= v->q.n) return 0;
    const int b = v->q.d[c][at >> 1] >> (at & 1) * 4 & 15, d = (t >> 3) + (b & 1 ? t >> 2 : 0) + (b & 2 ? t >> 1 : 0) + (b & 4 ? t : 0);
    int       p = v->q.p[c] + (b & 8 ? -d : d), i = v->q.ix[c] + step[b & 7];
    p = p > 32767 ? 32767 : p < -32768 ? -32768 : p;
    v->q.p[c] = p; v->q.ix[c] = (uint8_t)(i < 0 ? 0 : i > 88 ? 88 : i);
    return (float)p;
}
static inline float dull(float *w, float x, int right)
{
    const float a = right ? .12f : .084f, b = right ? -.0123f : -.0262f, y = (1 - 2 * (a + b)) * w[2] + a * (w[1] + w[3]) + b * (w[0] + x);
    w[0] = w[1]; w[1] = w[2]; w[2] = w[3]; w[3] = x;
    return y;
}
static float recorded_block(voice *v, const chan *c, float k, float *o, float *o2)
{
    const float inc = ratio(k - v->q.g.root), g = v->q.g.gain;
    float       x = v->q.x, (*h)[4] = v->q.h;
    const int   sides = v->q.g.z[3] >> 7 ? 1 : 2;
    if (inc == 1 && x == 1) for (int i = 0; i < B; i++) { /* as it was recorded: nothing lies between the samples */
        o[i] = h[0][2] * g;
        if (o2) o2[i] = h[1][2] * g; else if (sides > 1) o[i] = (o[i] + h[1][2] * g) * .5f;
        for (int q = 0; q < sides; q++) { h[q][2] = h[q][3]; h[q][3] = dull(v->q.w[q], ima(v, q), q); }
        v->q.at++;
    } else for (int i = 0; i < B; i++) {
        while (x >= 1) { /* h[.][1] is where it stands */
            for (int q = 0; q < sides; q++) { h[q][0] = h[q][1]; h[q][1] = h[q][2]; h[q][2] = h[q][3]; h[q][3] = dull(v->q.w[q], ima(v, q), q); }
            v->q.at++; x -= 1;
        }
        const float *a = h[0], c1 = .5f * (a[2] - a[0]), c2 = a[0] - 2.5f * a[1] + 2 * a[2] - .5f * a[3], c3 = .5f * (a[3] - a[0]) + 1.5f * (a[1] - a[2]);
        const float l = (((c3 * x + c2) * x + c1) * x + a[1]) * g, r = (inc == 1 ? h[1][1] : h[1][1] + (h[1][2] - h[1][1]) * x) * g;
        if (o2) { o[i] = l; o2[i] = r; } else o[i] = sides > 1 ? (l + r) * .5f : l;
        x += inc;
    }
    v->q.x = x;
    if (v->q.at > v->q.n + 4) v->rel = 2; /* over */
    float fc = v->q.fc;
    if (c->c.cut > 0) fc = minf(fc, c->c.cut);
    if (c->cc74s != 64) fc = minf(fc, 9000) * mgf_exp2((c->cc74s - 64) * .05f);
    if (fc < 9000) { svf(o, &v->z1, &v->z2, fc, .7f); if (o2) svf(o2, &v->z3, &v->z4, fc, .7f); }
    return 0;
}

static void sung_block(voice *v, float *o)
{
    const int16_t *d = v->q.song + v->q.at;
    const float    g = v->q.g.gain;
    const int      n = v->q.n - v->q.at;
    if (n >= B) for (int i = 0; i < B; i++) o[i] = (float)d[i] * g;
    else { for (int i = 0; i < B; i++) o[i] = i < n ? (float)d[i] * g : 0; v->rel = 2; }
    v->q.at += B;
}

static void drum_block(mg_synth *s, voice *v, float *o)
{
    const float d1 = v->d1, d2 = v->d2;
    int         i;
    if (v->l1 > 1e-4f || v->l2 > 1e-4f) {
        const float f = v->f * mgf_exp2(v->sw), s1 = v->l1 * (d1 - 1) / B, s2 = v->l2 * (d2 - 1) / B, e = minf(.45f, f * v->r2);
        float a = v->p1[0], b = v->p1[1];
        const float g = v->l1, h = v->l2;
        v->sw *= v->sk;
        for (i = 0; i < B; i++) o[i] = 0;
        mgi_tone(s->sn, o, &a, f, g, s1);
        if (h > 1e-4f) mgi_tone(s->sn, o, &b, e, h, s2);
        v->p1[0] = a; v->p1[1] = b; v->l1 *= d1; v->l2 *= d2;
    } else for (i = 0; i < B; i++) o[i] = 0;
    if (v->nl > 1e-4f) {
        const float st = v->nl * (v->nd - 1) / B, kl = v->nlp, kh = v->nhp;
        float g = v->nl, a = v->z1, b = v->z2, c = v->z3;
        for (i = 0; i < B; i++) { a += (rnd(s) - a) * kl; b += (a - b) * kh; c += (a - b - c) * kh; g += st; o[i] += (a - b - c) * g; }
        v->z1 = a; v->z2 = b; v->z3 = c; v->nl *= v->nd;
    } else if (v->l1 <= 1e-4f && v->l2 <= 1e-4f) v->on = 0;
}

/* ---- one block ----------------------------------------------------------- */

typedef struct { float l[B], r[B], rev[B], dly[B], cho[B], v[B], w[B]; } mixbuf;

LEAF static float spread(const float *o, float *l, float *r, float a, float b, float sa, float sb)
{
    float pk = 0;
    for (int i = 0; i < B; i += 2) {
        a += sa; b += sb;
        l[i] += o[i] * a; r[i] += o[i] * b;
        a += sa; b += sb;
        l[i + 1] += o[i + 1] * a; r[i + 1] += o[i + 1] * b;
        if (!(i & 7)) pk = maxf(pk, mgf_abs(o[i] * (a + b)));
    }
    return pk;
}
LEAF static float one_side(const float *o, float *l, float a, float sa) /* one side alone */
{
    float pk = 0;
    for (int i = 0; i < B; i++) { a += sa; l[i] += o[i] * a; if (!(i & 15)) pk = maxf(pk, mgf_abs(o[i] * a)); }
    return pk;
}
LEAF static void send(float *to, const float *o, float g, float st)
{
    for (int i = 0; i < B; i++) { g += st; to[i] += o[i] * g; }
}
static void voice_block(mg_synth *s, voice *v, mixbuf *m)
{
    chan *c = &s->ch[v->tr];
    float A = 0, D = 1, S = 0;
    if (v->hold) { v->hold--; return; }
    if (!v->rel && v->kind != 2 && (int32_t)(s->frame - v->end) >= 0) v->rel = 1;
    if (v->kind == 1) { A = v->va->a; D = v->va->d; S = v->npar ? 1 : v->va->s; }
    else if (v->kind >= 3) { A = v->q.g.a; S = 1; }
    else if (v->kind == 0) { A = v->p->a; D = v->p->d; S = v->p->s; }
    if (v->rel) { v->lvl *= v->rk; if (v->rel == 2 || v->lvl < (s->level < 2 ? .0015f : .0004f)) { mgi_hush(s, v); return; } }
    else if (v->kind == 2) { }
    else if (v->kind == 0 && v->p->osc == NOISE && c->c.syn != MGS_WIND) { /* grows until the beat it leads to */
        const float left = (float)(int32_t)(v->end - s->frame) * (1.0f / MG_RATE), x = v->age * mgf_rcp(v->age + left + DT);
        v->lvl = x * x * x;
    }
    else if (!v->stage) { v->lvl += A <= DT ? 1 : DT * mgf_rcp(A); if (v->lvl >= 1) { v->lvl = 1; v->stage = 1; } }
    else v->lvl = S + (v->lvl - S) * mgf_exp(-3 * DT * mgf_rcp(D));
    if (v->kind == 3) { /* the tones follow in their own time */
        if (v->q.lead > 0) v->q.lead--;
        else if (v->rel) v->q.tl = minf(v->q.tl, v->lvl);
        else v->q.tl = minf(1, v->q.tl + (A <= DT ? 1 : DT * mgf_rcp(A)));
    }
    if (v->k != v->kto) { v->k = v->kto + (v->k - v->kto) * v->glide; if (mgf_abs(v->k - v->kto) < .005f) v->k = v->kto; }
    if (c->lays < 1e-4f && v->gl + v->gr < 1e-6f && v->kind != 3) { v->age += DT; return; } /* its part has not come up yet */
    float k = v->k + c->bend + v->tune;
    if (c->mod > 0) k += mgf_sin1(v->age * 5.2f) * c->mod * .45f * maxf(0, minf(1, (v->age - .17f) * 2.5f));

    float *o = m->v, *o2 = v->kind >= 3 && v->q.g.wide ? m->w : 0, fc = 0;
#ifdef MG_WIDE
    if (v->kind == 1 && s->level > 1) { o2 = m->w; mgi_va_wide(s, v, k, (c->cc74s - 64) * (1.0f / 64), o, o2); }
    else
#endif
    if (v->kind == 1) mgi_va_block(s, v, k, (c->cc74s - 64) * (1.0f / 64), o);
    else if (v->kind == 0) patch_block(s, v, c, k, o);
    else if (v->kind == 3) fc = measured_block(s, v, c, k, o, o2);
    else if (v->kind == 4) (void)recorded_block(v, c, k, o, o2);
    else if (v->kind == 5) sung_block(v, o);
    else drum_block(s, v, o);
    v->age += DT;

    const float all = v->amp * c->g * c->exps * c->w * c->lays * (c->c.duck > 0 ? 1 - c->c.duck * (1 - s->duck) : 1), g = all * (v->kind == 3 ? v->q.tl : v->lvl);
    const float pan = maxf(-1, minf(1, c->pan + v->pan)) * .125f + .125f;
    const float pl = 1.3f * mgf_sin1(pan + .25f), pr = 1.3f * mgf_sin1(pan), gl = g * pl, gr = g * pr;
    const float sl = (gl - v->gl) / B, sr = (gr - v->gr) / B, rv = c->c.rev * .5f, dl = c->c.dly * .7f, ch = c->c.cho * .5f;
    float pk = o2 ? one_side(o, m->l, v->gl, sl) + one_side(o2, m->r, v->gr, sr) : spread(o, m->l, m->r, v->gl, v->gr, sl, sr);
    if (v->kind == 3) { /* the tones are here; the noise is made for all the voices at once */
        const float q = v->q.g.gain;
        float       n2 = 0;
        /* the high part of the noise is made less far ahead than the low one */
        const float ng[2] = { all * q * v->lvl, all * q * (v->q.tl + (v->lvl - v->q.tl) * ((float)MGL_NEAR / MGL_AHEAD)) }, move = v->q.g.still ? 1 : ratio(k - v->q.g.root);
        for (int j = 0; j < 2; j++) {
            const int r = j ? v->q.old : v->q.r;
            if (r < 0) continue;
            mg_live_gains(s->live, r, ng, pl, pr, rv, dl, fc, move, v->amp * q * c->g * (v->rel ? v->lvl : 1));
            const float n = mg_live_level(s->live, r) * q; n2 += n * n;
        }
        pk = maxf(pk, 1.5f * mgf_sqrt(n2) * (gl + gr));
#ifdef MG_METER
        extern double mg_meter[MAXC][4];
        mg_meter[v->tr][0] += n2 * (gl + gr) * (gl + gr) * .49 * B;
#endif
        if (v->q.r < 0 && v->q.old < 0) v->on = 0;
    }
    float *const to[3] = { m->rev, m->dly, m->cho };
    const float  much[3] = { rv, dl, ch }, l0 = o2 ? v->gl : v->gl + v->gr, l1 = o2 ? sl : sl + sr;
    for (int i = 0; i < 3; i++) if (much[i] > 0) {
        send(to[i], o, l0 * much[i], l1 * much[i]);
        if (o2) send(to[i], o2, v->gr * much[i], sr * much[i]);
    }
#ifdef MG_METER /* host/levels.mjs: energy of each track, whole and by thirds */
    {
        extern double mg_meter[MAXC][4];
        double *q = mg_meter[v->tr], e = 0;
        int     i;
        float lo = v->hz[0], mi = v->hz[1];
        for (i = 0; i < B; i++) {
            const float x = o[i] * (gl + gr) * .7f;
            lo += (x - lo) * .108f; mi += (x - mi) * .435f;
            e += x * x; q[1] += lo * lo; q[2] += (mi - lo) * (mi - lo); q[3] += (x - mi) * (x - mi);
        }
        q[0] += e; v->hz[0] = lo; v->hz[1] = mi;
    }
#endif
    v->gl = gl; v->gr = gr;
    if (pk > c->pk) c->pk = pk;
    if (v->age > .4f) { v->qt = pk < (v->kind >= 3 ? .00028f : .0005f) ? v->qt + 1 : 0; if (v->qt > 28 && (v->kind >= 3 ? !v->q.g.loop : v->rel || S < .02f || v->npar)) mgi_hush(s, v); } /* a sound with a pause in it ends there */
}

static inline int16_t i16(float x)
{
    int32_t v = (int32_t)(x * 16000);
    if ((uint32_t)(v + 32768) > 65535u) v = v >> 31 ^ 32767;
    return (int16_t)v;
}
#define F16 (1.0f / 16000)

/*
 * Echo and room, one frame for every two, and back up along a straight line.
 * Every delay is longer than a block, so each line is worked through a block
 * at a time: few values to keep, and no going back to memory for them.
 */
#define H (B / 2)
LEAF static void echo(mg_synth *s, const float *dly, float *ea, float *eb)
{
    const float fb = minf(.85f, s->room.fb), dk = s->dk;
    float       la = s->la, lb = s->lb, ha = s->ha, hb = s->hb;
    int         w = s->dp, r = w - s->dlen;
    if (r < 0) r += s->dcap;
    /* another length: the echo steps out for a moment and comes back with it */
    float       eg = s->eg;
    const float es = (minf(1, maxf(0, eg + (s->dto != s->dlen ? -.04f : .04f))) - eg) / H;
    for (int i = 0; i < H; i++) {
        eg += es;
        la += (s->dl[r] * F16 - la) * dk; lb = SIDES > 1 ? lb + (s->dr[r] * F16 - lb) * dk : la;
        ha += (la - ha) * .1f; hb += (lb - hb) * .1f;
        ea[i] = (la - ha) * eg; eb[i] = (lb - hb) * eg;
        s->dl[w] = i16((dly[2 * i] + dly[2 * i + 1]) * .5f + eb[i] * fb);
        if (SIDES > 1) s->dr[w] = i16(ea[i] * (fb + .15f));
        if (++w >= s->dcap) w = 0;
        if (++r >= s->dcap) r = 0;
    }
    s->la = la; s->lb = lb; s->ha = ha; s->hb = hb; s->dp = w; s->eg = eg;
    if (s->dto != s->dlen && eg < .001f) s->dlen = s->dto;
}
LEAF static void apf(mg_synth *s, int i, const float *x, float *y)
{
    float      *a = s->ap[i];
    const float g = k_apg[i];
    const int   n = k_apl[i];
    int         p = s->app[i];
    for (int k = 0; k < H; k++) {
        const float d = a[p], in = x[k], q = d - g * in;
        a[p] = in + g * q; y[k] = q;
        if (++p >= n) p = 0;
    }
    s->app[i] = p;
}
/* one line of the room: out of its memory, damped; `y` its sway, `ys` a step */
LEAF static void line_out(mg_synth *s, int j, float *o, float y, float ys)
{
    const int16_t *q = s->rb[j];
    const int      cap = s->rcap[j];
    const float    damp = s->damp, g = s->rg[j];
    float          lp = s->rlp[j];
    int            t = s->rp[j] - s->rlen[j];
    if (t < 0) t += cap;
    for (int i = 0; i < H; i++) {
        float x;
        if (j < 4) { /* half the lines sway, so the tail does not ring */
            const int n = (int)y;
            int       a = t + n;
            if (a >= cap) a -= cap;
            const int b = a + 1 >= cap ? 0 : a + 1;
            x = q[a] + (q[b] - q[a]) * (y - (float)n);
            y += ys;
        } else x = q[t];
        if (++t >= cap) t = 0;
        lp += (x * F16 - lp) * damp;
        o[i] = lp * g;
    }
    s->rlp[j] = lp;
}
LEAF static void line_in(mg_synth *s, int j, const float *o, const float *sum, const float *in)
{
    int16_t  *q = s->rb[j];
    const int cap = s->rcap[j];
    int       p = s->rp[j];
    for (int i = 0; i < H; i++) { q[p] = i16(o[i] - sum[i] + in[i] * .5f); if (++p >= cap) p = 0; }
    s->rp[j] = p;
}
LEAF static void wet_side(float *out, float *hp, float *last, const float *a, const float *b, const float *c, const float *d, const float *e, const float *echo)
{
    float h = *hp, w0 = *last;
    for (int i = 0; i < H; i++) {
        const float l = a[i] - b[i] + c[i] - d[i] + e[i] * .5f;
        h += (l - h) * .07f;
        const float w = (l - h) * .62f + echo[i];
        out[2 * i] += (w0 + w) * .5f; out[2 * i + 1] += w;
        w0 = w;
    }
    *hp = h; *last = w0;
}
static void wet_block(mg_synth *s, const float *rev, const float *dly, mixbuf *m)
{
    float ea[H], eb[H], a[H], b[H], c[H], o[8][H], sum[H];
    int   i, j, r;
    echo(s, dly, ea, eb);
    /* frame by frame: this delay may be one frame or the whole ring */
    j = s->pp; r = j - s->prel;
    if (r < 0) r += s->precap;
    for (i = 0; i < H; i++) {
        s->pre[j] = i16((rev[2 * i] + rev[2 * i + 1]) * .5f + (ea[i] + eb[i]) * .15f);
        a[i] = s->pre[r] * F16;
        if (++j >= s->precap) j = 0;
        if (++r >= s->precap) r = 0;
    }
    s->pp = j;
    apf(s, 0, a, a); apf(s, 1, a, a);
    apf(s, 4, a, b); apf(s, 5, b, b);
    apf(s, 2, a, c); apf(s, 3, c, c);
    const float m0 = 1.5f + 1.3f * mgf_sn(s->ph);
    s->ph += .7f * H / (MG_RATE / 2);
    if (s->ph >= 1) s->ph -= 1;
    const float ms = (1.5f + 1.3f * mgf_sn(s->ph) - m0) / H;
    for (j = 0; j < 8; j++) line_out(s, j, o[j], j & 1 ? m0 : 3 - m0, j & 1 ? ms : -ms);
    for (i = 0; i < H; i++) sum[i] = (o[0][i] + o[1][i] + o[2][i] + o[3][i] + o[4][i] + o[5][i] + o[6][i] + o[7][i]) * .25f;
    for (j = 0; j < 8; j++) line_in(s, j, o[j], sum, j & 1 ? b : c);
    wet_side(m->l, &s->hpl, &s->ola, o[0], o[2], o[4], o[6], o[1], ea);
    wet_side(m->r, &s->hpr, &s->ora, o[1], o[3], o[5], o[7], o[0], eb);
}

static void chorus_block(mg_synth *s, mixbuf *m)
{
    const float ms = MG_RATE / 1000.0f;
    s->cph = mgf_frac(s->cph + .45f * DT);
    float d[2], dn[2];
    for (int j = 0; j < 2; j++) {
        d[j] = ((j ? 12.0f : 10.0f) + 2.6f * mgf_sin1(s->cph + j * .3f)) * ms;
        dn[j] = ((j ? 12.0f : 10.0f) + 2.6f * mgf_sin1(s->cph + .45f * DT + j * .3f)) * ms;
    }
    for (int i = 0; i < B; i++) {
        s->cb[s->cp] = CIN(m->cho[i]);
        for (int j = 0; j < 2; j++) {
            const float y = (float)(s->cp + 1024) - (d[j] + (dn[j] - d[j]) * ((float)i / B));
            const int   n = (int)y;
            const float x = s->cb[n & 1023] * COUT, z = s->cb[(n + 1) & 1023] * COUT;
            (j ? m->r : m->l)[i] += (x + (z - x) * (y - (float)n)) * 1.2f;
        }
        s->cp = (s->cp + 1) & 1023;
    }
}

static inline float soft(float x)
{
    const float a = mgf_abs(x);
    if (a < .6f) return x;
    const float y = .6f + .38f * bend((a - .6f) * (1 / .38f));
    return x < 0 ? -y : y;
}

LEAF static void side(float *x, float g, float gs, float a, float as, float og, float mk, float tone, float *plp, float *ptn)
{
    float lp = *plp, tn = *ptn;
    for (int i = 0; i < B; i++) {
        g += gs; a += as;
        lp += (x[i] * g - lp) * mk;
        tn += (lp - tn) * .348f;
        /* the browser version clips after undoing the drive; so does this */
        const float y = soft((tn + (lp - tn) * tone) * og) * a;
        x[i] = y > 1 ? 32767 : y < -1 ? -32767 : y * 32767;
    }
    *plp = lp; *ptn = tn;
}
static void master(mg_synth *s, mixbuf *m, float g, float gs, float a, float as, float og)
{
    side(m->l, g, gs, a, as, og, s->mk, s->tone, &s->lpl, &s->tnl);
    side(m->r, g, gs, a, as, og, s->mk, s->tone, &s->lpr, &s->tnr);
}

/* More sounds than the limit: a lower one alone would only keep new ones out,
 * and long chords would go on costing what they do.  The quietest fades. */
SMALL static void thin(mg_synth *s, int over)
{
    const float quick = mgf_exp(-DT / (over > 6 ? .02f : .05f)); /* the fast one is heard as a note cut off: for when a gap is near */
    voice      *q = 0;
    float       least = 1e9f;
    for (int i = 0; i < s->nv; i++) {
        voice *v = &s->v[i];
        if (!v->on) continue;
        if (v->rel && v->rk <= quick) return; /* one is on its way */
        const float k = v->gl + v->gr + (v->age < .1f ? 1 : 0);
        if (v->kind != 2 && k < least) { least = k; q = v; }
    }
    if (q) { q->rel = 1; q->rk = quick; s->cut++; }
}

#define ROOM 255 /* in the list: echo and room, of what the block before sent there - 3 ms late, which in a room is nowhere */
/* The voices of a block that no one has taken yet, one after another. */
static uint32_t share(mg_synth *s, mixbuf *m, volatile uint32_t *done)
{
    uint32_t mine = 0;
    for (;;) {
        uint32_t t = s->ticket;
        if ((t & 0xffff) >= t >> 16) return mine;
        if (!s->pair) s->ticket = t + 1;
        else t = __sync_fetch_and_add(&s->ticket, 1); /* how many there are comes with it: the block may have changed since */
        if ((t & 0xffff) >= t >> 16) return mine;
        if (s->list[t & 0xffff] == ROOM) wet_block(s, s->wrev, s->wdly, m);
        else voice_block(s, &s->v[s->list[t & 0xffff]], m);
        mine++;
        if (done) { FENCE(); *done = *done + 1u; }
    }
}
static inline void blank(mixbuf *m) { for (int i = 0; i < B; i++) m->l[i] = m->r[i] = m->rev[i] = m->dly[i] = m->cho[i] = 0; }
void mg_synth_help(mg_synth *s)
{
    mixbuf m;
    for (int i = 0; !s->busy; i++) if (i > 3000) return; /* called a moment early */
    blank(&m);
    s->hm = &m;
    FENCE();
    while (s->busy) if (!share(s, &m, &s->helped)) for (int i = 0; i < 24; i++) __asm__ volatile("nop");
}

void mg_synth_render(mg_synth *s, int16_t *out, int n, int channels)
{
    mixbuf m;
    s->busy = 1;
    for (; n >= B; n -= B) {
        int i, act = 0, usecho = 0;
        if (s->req != s->ack) mgi_take_piece(s);
        while (s->rd != s->wr) {
            FENCE();
            const mg_sev *e = &s->q[s->rd & s->qmask];
            if ((int32_t)(e->f - s->frame) > 0) break;
            event(s, e);
            FENCE();
            s->rd = s->rd + 1u;
        }
        blank(&m);
        if (s->duckhit) { s->duck = 1 - s->room.duck; s->duckhit = 0; }
        s->duck += (1 - s->duck) * .026f;
        for (i = 0; i < s->n; i++) {
            chan *c = &s->ch[i];
            c->exps += (c->expt - c->exps) * .078f;
            c->cc74s += (c->cc74 - c->cc74s) * .115f;
            c->w += ((c->c.mute ? 0.0f : 1.0f) - c->w) * .115f;
            c->g += (c->gt - c->g) * .115f;
            usecho |= c->c.cho > 0;
            if (c->layk != 0) { c->lay += c->layk; if ((c->layt - c->lay) * c->layk <= 0) { c->lay = c->layt; c->layk = 0; } }
            c->lays += (c->lay - c->lays) * .22f;
        }
        /* measured sounds share their tones and their noise: those are done here */
        uint32_t n1 = 0;
        if (s->pair) s->list[n1++] = ROOM; /* the longest one first */
        for (i = 0; i < s->nv; i++) if (s->v[i].on) { act++; if (s->v[i].kind != 3) s->list[n1++] = (uint8_t)i; }
        s->helped = 0;
        FENCE();
        s->ticket = n1 << 16;
        for (i = 0; i < s->nv; i++) if (s->v[i].on && s->v[i].kind == 3) voice_block(s, &s->v[i], &m);
        if (s->live) mg_live_noise(s->live, m.l, m.r, m.rev, m.dly);
        n1 -= share(s, &m, 0);
        if (n1) { /* the rest is in other hands */
            while (s->helped != n1) { }
            FENCE();
            mixbuf *q = s->hm;
            for (i = 0; i < B; i++) { m.l[i] += q->l[i]; m.r[i] += q->r[i]; m.rev[i] += q->rev[i]; m.dly[i] += q->dly[i]; m.cho[i] += q->cho[i]; }
            blank(q);
        }
        if (act > s->maxv) thin(s, act - s->maxv);
        s->active = act;
        if (s->rt && !(s->frame & (8 * B - 1))) mgi_room_move(s);
        if (usecho) chorus_block(s, &m);
        if (s->pair) for (i = 0; i < B; i++) { s->wrev[i] = m.rev[i]; s->wdly[i] = m.dly[i]; }
        else wet_block(s, m.rev, m.dly, &m);

        const float dr = s->room.drive, mg = mgf_db(s->room.gain), f0 = s->fd;
        if (s->fd < s->fdto) s->fd = minf(s->fdto, s->fd + s->fdk); else if (s->fd > s->fdto) s->fd = maxf(s->fdto, s->fd - s->fdk);
        const float a0 = f0 * f0 * (3 - 2 * f0) * s->master, a1 = s->fd * s->fd * (3 - 2 * s->fd) * s->master, og = 32767 * mgf_rcp(mgf_sqrt(dr));
        float env = s->env;
        for (i = 0; i < B; i++) {
            const float pk = maxf(mgf_abs(m.l[i]), mgf_abs(m.r[i])) * mg;
            env += (pk - env) * (pk > env ? .008f : .00012f);
        }
        s->env = env;
        const float gt = env > .35f ? mgf_pow(env * (1 / .35f), -.45f) : 1, gs = (gt - s->gain) / B, as = (a1 - a0) / B;
        master(s, &m, s->gain * dr * mg, gs * dr * mg, a0, as, og * (1.0f / 32767));
        for (i = 0; i < B; i++) {
            if (channels == 2) { *out++ = (int16_t)m.l[i]; *out++ = (int16_t)m.r[i]; }
            else *out++ = (int16_t)((m.l[i] + m.r[i]) * .5f);
        }
        s->gain = gt;
        s->frame += B;
    }
    s->busy = 0;
}
