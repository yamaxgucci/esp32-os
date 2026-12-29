/*
 * QUILT's engine - the factory's recordings, which nobody has recorded: they
 * are calculated when a track first wants them, so there is nothing to carry
 * and nobody's to ask.
 *
 * A held sound's loop is a whole number of turns of everything in it: every
 * partial is moved to the nearest frequency that is, and its loudness stands
 * still from where the loop begins.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include "dw_math.h"
#include <string.h>

const char *const dw_factory_ru[DW_FACTORY] = { "Ударные ритм-бокс", "Ударные живые", "Клавиши", "Бас щипком", "Хор", "Колокольчики" };
const char *const dw_factory_en[DW_FACTORY] = { "Drum box", "Drum room", "Keys", "Plucked bass", "Choir", "Bells" };

typedef struct { int16_t *m; uint32_t at; dw_inst *in; uint32_t rate; } maker;

/* ---- drums --------------------------------------------------------------------- */

typedef struct { float a, b; } poles;
static float low(poles *z, float x, float f) { z->a += (x - z->a) * f; return z->a; }
static float high(poles *z, float x, float f) { return x - low(z, x, f); }
static float band(poles *z, float x, float g, float k) /* resonant */
{
    const float a1 = dw_rcp(1 + g * (g + k)), v3 = x - z->b, v1 = a1 * z->a + g * a1 * v3, v2 = z->b + g * v1;
    z->a = 2 * v1 - z->a; z->b = 2 * v2 - z->b;
    return v1 * k;
}
static float die(float t, float tau) { return dw_exp2(-1.4427f * t * dw_rcp(tau)); }
/* six squares that agree about nothing: a cymbal */
static float metal(float *p, float per, float up)
{
    static const float f[6] = { 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f };
    float x = 0;
    for (int i = 0; i < 6; i++) { p[i] += f[i] * up * per; if (p[i] >= 1) p[i] -= dw_floor(p[i]); x += p[i] < .5f ? 1 : -1; }
    return x * (1.0f / 6);
}
enum { KICK_A, KICK_B, SNARE_A, SNARE_B, CLAP, HAT_A, HAT_B, OPEN, TOM, CRASH, RIDE, COW, SHAKE, RIM, HITS };
static const struct { uint16_t rate; uint16_t ms; float gain; } k_hit[HITS] = {
    { 22050, 450, 1.0f }, { 22050, 320, .95f }, { 44100, 280, .8f }, { 44100, 300, .8f }, { 44100, 260, .75f }, { 44100, 80, .42f }, { 44100, 90, .4f },
    { 44100, 380, .4f }, { 22050, 500, .8f }, { 32000, 1100, .45f }, { 32000, 800, .35f }, { 22050, 280, .45f }, { 44100, 110, .35f }, { 44100, 60, .55f } };
static uint32_t hit_frames(int w) { return (uint32_t)k_hit[w].rate * k_hit[w].ms / 1000u; }

static void hit(int w, int16_t *o)
{
    const uint32_t n = hit_frames(w);
    const float    per = dw_rcp((float)k_hit[w].rate), nyq = 6.2832f * per;
    float          ph = 0, ph2 = 0, m[6] = { 0 };
    poles          z = { 0, 0 }, y = { 0, 0 }, q = { 0, 0 };
    uint32_t       r = 77777u + (uint32_t)w * 9973u;
    for (uint32_t i = 0; i < n; i++) {
        const float t = (float)i * per, ns = dw_rand1(&r);
        float       x = 0;
        switch (w) {
        case KICK_A: ph += (47 + 120 * die(t, .026f) + 500 * die(t, .004f)) * per; x = dw_soft(1.5f * dw_sin1(ph) * die(t, .17f)) + .2f * high(&z, ns, .4f) * die(t, .003f); break;
        case KICK_B: ph += (58 + 75 * die(t, .020f)) * per; x = 1.1f * dw_sin1(ph) * die(t, .09f) + .7f * low(&z, ns, .15f) * die(t, .02f) + .3f * high(&y, ns, .5f) * die(t, .004f); break;
        case SNARE_A: ph += 183 * (1 + .5f * die(t, .012f)) * per; ph2 += 331 * per; x = .8f * dw_sin1(ph) * die(t, .06f) + .4f * dw_sin1(ph2) * die(t, .035f) + .75f * high(&z, ns, 1400 * nyq) * die(t, .085f); break;
        case SNARE_B: ph += 208 * (1 + .25f * die(t, .02f)) * per; ph2 += 297 * per; x = .7f * dw_sin1(ph) * die(t, .08f) + .3f * dw_sin1(ph2) * die(t, .05f) + 1.1f * band(&y, high(&z, ns, 900 * nyq), .32f, .9f) * (die(t, .1f) + .3f * die(t, .012f)); break;
        case CLAP: { float e = .75f * die(t, .075f) * (t > .024f); for (int k = 0; k < 3; k++) { const float a = t - (float)k * .0105f; if (a >= 0) e += die(a, .0035f); } x = 1.6f * band(&z, high(&y, ns, 500 * nyq), .085f, .55f) * e; break; }
        case HAT_A: x = high(&z, high(&y, metal(m, per, 1.6f) + .25f * ns, 7000 * nyq), 7000 * nyq) * die(t, .018f) * 1.5f; break;
        case HAT_B: x = high(&z, high(&y, .45f * metal(m, per, 2.3f) + .55f * ns, 6000 * nyq), 6000 * nyq) * die(t, .022f) * 1.5f; break;
        case OPEN: x = high(&z, high(&y, metal(m, per, 1.6f) + .3f * ns, 6500 * nyq), 6500 * nyq) * die(t, .13f) * 1.5f; break;
        case TOM: ph += 98 * (1 + .55f * die(t, .045f)) * per; x = dw_sin1(ph) * die(t, .15f) + .3f * low(&z, ns, .25f) * die(t, .012f); break;
        case CRASH: x = high(&z, .5f * metal(m, per, 2.7f) + .6f * ns, 3000 * nyq) * (.75f * die(t, .33f) + .5f * die(t, .05f)); break;
        case RIDE: x = high(&z, metal(m, per, 3.3f), 3800 * nyq) * (.35f * die(t, .3f) + .4f * die(t, .03f)) + .12f * band(&q, ns, .6f, .4f) * die(t, .2f); break;
        case COW: ph += 541 * per; ph2 += 807 * per; ph -= dw_floor(ph); ph2 -= dw_floor(ph2); x = 1.7f * band(&z, (ph < .5f ? .5f : -.5f) + (ph2 < .5f ? .5f : -.5f), .37f, .5f) * (.5f * die(t, .07f) + .5f * die(t, .012f)); break;
        case SHAKE: x = band(&z, ns, 1.2f, .7f) * (t < .018f ? t * 55 : die(t - .018f, .022f)) * 1.4f; break;
        default: ph += 1710 * per; ph2 += 486 * per; x = .7f * dw_sin1(ph) * die(t, .006f) + .6f * dw_sin1(ph2) * die(t, .009f) + .3f * ns * die(t, .002f); break;
        }
        if (i > n - 256) x *= (float)(n - i) * (1.0f / 256);
        o[i] = (int16_t)(dw_clamp(x, -1, 1) * 32000);
    }
}
static dw_zone *zone(maker *k, const int16_t *d, uint32_t n, uint32_t rate, int lo, int hi, int root, float gain)
{
    dw_zone *z = &k->in->z[k->in->n++];
    memset(z, 0, sizeof *z);
    z->d = d; z->n = n; z->ratio = (float)rate * dw_rcp((float)k->rate);
    z->lo = (uint8_t)lo; z->hi = (uint8_t)hi; z->vhi = 127; z->root = (uint8_t)root; z->gain = gain;
    return z;
}
/* which key plays what: the General MIDI places */
static const struct { uint8_t key, a, b; int8_t semi, pan; uint8_t group; } k_kit[] = {
    { 36, KICK_A, KICK_B, 0, 0, 0 }, { 35, KICK_A, KICK_B, -3, 0, 0 }, { 37, RIM, RIM, 0, 20, 0 }, { 38, SNARE_A, SNARE_B, 0, 0, 0 }, { 39, CLAP, CLAP, 0, -10, 0 },
    { 40, SNARE_A, SNARE_B, 3, 0, 0 }, { 41, TOM, TOM, -3, -45, 0 }, { 42, HAT_A, HAT_B, 0, 25, 1 }, { 43, TOM, TOM, 0, -30, 0 }, { 44, HAT_A, HAT_B, -4, 25, 1 },
    { 45, TOM, TOM, 3, -10, 0 }, { 46, OPEN, OPEN, 0, 25, 1 }, { 47, TOM, TOM, 6, 10, 0 }, { 48, TOM, TOM, 9, 30, 0 }, { 49, CRASH, CRASH, 0, -35, 0 },
    { 50, TOM, TOM, 13, 45, 0 }, { 51, RIDE, RIDE, 0, 35, 0 }, { 54, SHAKE, SHAKE, 4, -30, 0 }, { 56, COW, COW, 0, 20, 0 }, { 57, CRASH, CRASH, 3, 35, 0 }, { 70, SHAKE, SHAKE, 0, -30, 0 } };
#define KIT ((int)(sizeof k_kit / sizeof k_kit[0]))
static void kit(maker *k, int b)
{
    const int16_t *at[HITS] = { 0 };
    k->in->drums = 1;
    for (int i = 0; i < KIT; i++) {
        const int w = b ? k_kit[i].b : k_kit[i].a;
        if (!at[w]) { at[w] = k->m + k->at; hit(w, k->m + k->at); k->at += hit_frames(w); }
        dw_zone *z = zone(k, at[w], hit_frames(w), k_hit[w].rate, k_kit[i].key, k_kit[i].key, k_kit[i].key, k_hit[w].gain * .62f);
        z->ratio *= dw_exp2((float)k_kit[i].semi * (1.0f / 12));
        z->pan = (float)k_kit[i].pan * .01f;
        z->flags = DZ_ONCE;
        z->group = z->off_by = k_kit[i].group;
    }
}
static uint32_t kit_frames(int b)
{
    uint32_t n = 0, seen = 0;
    for (int i = 0; i < KIT; i++) { const int w = b ? k_kit[i].b : k_kit[i].a; if (!(seen >> w & 1)) n += hit_frames(w); seen |= 1u << w; }
    return n;
}

/* ---- held sounds ------------------------------------------------------------------- */

typedef struct { float f, a, tau, rest; } part; /* Hz; loudness, how fast it goes, and to what share */
#define SR 22050
static void tones(int16_t *o, uint32_t n, uint32_t l0, const part *p, int np, uint32_t *rnd)
{
    enum { MOST = 40 };
    float x[MOST], y[MOST], c[MOST], s[MOST], g[MOST], b[MOST], fa[MOST], buf[64], sum = 0;
    if (np > MOST) np = MOST;
    const float lap = (float)(n - l0) * (1.0f / SR), ilap = dw_rcp(lap);
    for (int i = 0; i < np; i++) {
        const float w = dw_floor(p[i].f * lap + .5f) * ilap * (1.0f / SR), ph = .5f + .5f * dw_rand1(rnd);
        if (w >= .48f) { np = i; break; }
        c[i] = dw_sin1(w + .25f); s[i] = dw_sin1(w);
        x[i] = dw_sin1(ph + .25f); y[i] = dw_sin1(ph);
        b[i] = p[i].a * p[i].rest; g[i] = p[i].a - b[i];
        fa[i] = dw_exp2(-1.4427f * 64 * (1.0f / SR) * dw_rcp(p[i].tau));
        sum += p[i].a;
    }
    float top = 0;
    const float k = 30000 * dw_rcp(sum);
    for (uint32_t at = 0; at < n; at += 64) {
        const int m = n - at < 64 ? (int)(n - at) : 64;
        memset(buf, 0, sizeof buf);
        for (int i = 0; i < np; i++) {
            const float a0 = b[i] + g[i], g1 = at >= l0 ? g[i] : g[i] * fa[i], da = (b[i] + g1 - a0) * (1.0f / 64);
            float       a = a0, u = x[i], v = y[i];
            for (int j = 0; j < m; j++) { a += da; buf[j] += v * a; const float t = u * c[i] - v * s[i]; v = v * c[i] + u * s[i]; u = t; }
            const float fix = 1.5f - .5f * (u * u + v * v); /* it must not grow over a second */
            x[i] = u * fix; y[i] = v * fix; g[i] = g1;
        }
        for (int j = 0; j < m; j++) {
            float z = buf[j] * k;
            if (at == 0) z *= (float)j * (1.0f / 64);
            if (dw_abs(z) > top) top = dw_abs(z);
            o[at + (uint32_t)j] = (int16_t)z;
        }
    }
    const float up = top > 1 ? 26000 * dw_rcp(top) : 1;
    for (uint32_t i = 0; i < n; i++) o[i] = (int16_t)((float)o[i] * up);
}
/* an octave or so apart; the frames of one, and where its loop begins */
static const struct { uint8_t n, first, step; uint16_t frames, loop; } k_held[4] = {
    { 5, 36, 12, 15000, 11000 }, { 3, 28, 12, 13000, 9000 }, { 4, 45, 9, 22050, 4410 }, { 3, 60, 12, 20000, 9000 } };

static float peak_at(float f, float c, float w) { const float x = (f - c) * dw_rcp(w); return dw_rcp(1 + x * x); }
static void held(maker *k, int w)
{
    uint32_t r = 4242u + (uint32_t)w;
    for (int i = 0; i < k_held[w].n; i++) {
        const int   key = k_held[w].first + i * k_held[w].step;
        const float f = 440 * dw_exp2((float)(key - 69) * (1.0f / 12));
        part        p[40];
        int         np = 0;
        switch (w) {
        case 0: /* a struck reed: a strong first, a bell above it that is soon gone */
            for (int h = 1; h <= 14 && np < 40; h++) { const float hh = (float)h; p[np++] = (part){ f * hh * (1 + .0002f * hh * hh), dw_rcp(hh * hh) * (h == 1 ? 1 : h & 1 ? .7f : .9f), .5f * dw_rcp(hh * .6f + .4f), .35f * dw_rcp(hh) }; }
            p[np++] = (part){ f * 7.02f, .22f, .08f, 0 }; p[np++] = (part){ f * 13.4f, .1f, .03f, 0 };
            break;
        case 1: /* a string plucked a seventh of the way along */
            for (int h = 1; h <= 24; h++) { const float hh = (float)h; p[np++] = (part){ f * hh * (1 + .00012f * hh * hh), dw_abs(dw_sin1(hh * .5f * .143f)) * dw_rcp(hh) * 1.5f, .55f * dw_rcp(1 + hh * .55f), .25f * dw_rcp(hh) }; }
            break;
        case 2: /* voices singing "aah": three to every harmonic, each a little off */
            for (int h = 1; h <= 13; h++) {
                const float hf = f * (float)h, a = (peak_at(hf, 700, 160) + .55f * peak_at(hf, 1180, 180) + .22f * peak_at(hf, 2700, 300) + .05f) * dw_rcp(.6f + .4f * (float)h);
                for (int j = -1; j <= 1; j++) p[np++] = (part){ hf * (1 + .0028f * (float)j) + (float)j * 1.0f, a * (j ? .8f : 1), 1, 1 };
            }
            break;
        default: { /* a bar of metal */
            static const float q[7] = { 1, 2.756f, 5.404f, 8.933f, 2.0f, 4.07f, 13.34f }, a[7] = { 1, .55f, .3f, .14f, .12f, .1f, .07f };
            for (int j = 0; j < 7; j++) p[np++] = (part){ f * q[j], a[j], 1.1f * dw_rcp(q[j]), j ? 0 : .3f };
            break; }
        }
        int16_t *o = k->m + k->at;
        tones(o, k_held[w].frames, k_held[w].loop, p, np, &r);
        const int lo = i == 0 ? 0 : key - k_held[w].step / 2, hi = i == k_held[w].n - 1 ? 127 : key + (k_held[w].step - 1) / 2;
        dw_zone  *z = zone(k, o, k_held[w].frames, SR, lo, hi, key, .5f);
        z->flags = DZ_LOOP; z->l0 = k_held[w].loop; z->l1 = z->n;
        k->at += k_held[w].frames;
    }
}

uint32_t dw_factory_frames(int which) { return which < 2 ? kit_frames(which) : (uint32_t)k_held[which - 2].n * k_held[which - 2].frames; }
void dw_factory_make(int which, dw_inst *in, int16_t *mem, uint32_t rate)
{
    maker k = { mem, 0, in, rate };
    memset(in, 0, sizeof *in);
    if (which < 2) kit(&k, which);
    else held(&k, which - 2);
}
