/*
 * wt - the instrument: patch, matrix, envelopes, voices.  See wt.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#if defined __XTENSA__ && !defined WT_SMALL /* on the CYD code is short of room, not of time */
#pragma GCC optimize ("O2")
#endif
#include "wt_osc.h"

#define STEPS (1.0f / WT_B)

/* ---- the numbers --------------------------------------------------------- */

#define X(n, k, kind, a, b, d, m) { k, a, b, d, m, kind },
const wt_param wt_params[WT_NP] = { WT_PARAMS(X) };
#undef X
const float wt_div_beats[WT_NDIV] = { 32, 16, 8, 4, 2, 1.5f, 1.3333333f, 1, 0.75f, 0.6666667f, 0.5f, 0.375f, 0.3333333f, 0.25f, 0.1666667f, 0.125f };
const char  wt_div_name[WT_NDIV][6] = { "8", "4", "2", "1", "1/2", "1/4.", "1/2T", "1/4", "1/8.", "1/4T", "1/8", "1/16.", "1/8T", "1/16", "1/16T", "1/32" };
const char  wt_src_key[WT_NSRC][6] = { "-", "env1", "env2", "env3", "lfo1", "lfo2", "lfo3", "lfo4", "vel", "note", "wheel", "bend", "touch", "rnd", "m1", "m2", "m3", "m4", "alt" };

int wt_param_by_key(const char *key, int n)
{
    for (int i = 0; i < WT_NP; i++) {
        int j = 0;
        while (j < n && wt_params[i].key[j] && wt_params[i].key[j] == key[j]) j++;
        if (j == n && !wt_params[i].key[j]) return i;
    }
    return -1;
}
float wt_time_s(int v) { const float x = (float)v * 0.001f; return 10 * x * x * x; }
float wt_freq_hz(int v) { return 20 * wt_exp2((float)v * 0.01f); }
float wt_rate_hz(int v) { return 0.02f * wt_exp2((float)v * 0.011f); }

void wt_shape_set(wt_shape *s, int which)
{
    uint32_t r = 77777;
    s->steps = which >= 4;
    for (int i = 0; i < WT_SHAPE; i++) {
        const float x = (float)i * (1.0f / WT_SHAPE);
        float       y;
        switch (which) {
        case 0: y = 0.5f + 0.5f * wt_sin1(x); break;
        case 1: y = x < 0.25f ? 0.5f + 2 * x : x < 0.75f ? 1.5f - 2 * x : 2 * x - 1.5f; break;
        case 2: y = (float)i * (1.0f / (WT_SHAPE - 1)); break;
        case 3: y = 1 - (float)i * (1.0f / (WT_SHAPE - 1)); break;
        case 4: y = x < 0.5f ? 1 : 0; break;
        default: if (i % 4 == 0) (void)wt_rand(&r); { uint32_t q = r; y = wt_rand1(&q); }
        }
        s->y[i] = (uint8_t)(y * 255 + 0.5f);
    }
}
void wt_patch_init(wt_patch *p)
{
    for (int i = 0; i < WT_NP; i++) p->v[i] = wt_params[i].first;
    p->v[WP_A_ON] = 1;
    for (int i = 0; i < WT_SLOTS; i++) { p->slot[i].src = p->slot[i].dst = p->slot[i].via = p->slot[i].flags = 0; p->slot[i].depth = 0; }
    for (int i = 0; i < 4; i++) wt_shape_set(&p->shape[i], 0);
}
float wt_shape_at(const wt_shape *s, float x)
{
    x = (x - wt_floor(x)) * WT_SHAPE;
    int i = (int)x;
    if (i >= WT_SHAPE) i = WT_SHAPE - 1;
    const float a = (float)s->y[i] * (1.0f / 255);
    if (s->steps) return a;
    /* the last point leads back to the first - but a ramp must fall at once, so a
     * jump of more than half the height is a jump */
    const float b = (float)s->y[(i + 1) & (WT_SHAPE - 1)] * (1.0f / 255);
    if (i == WT_SHAPE - 1 && wt_abs(b - a) > 0.5f) return a;
    return a + (b - a) * (x - (float)i);
}

/* ---- starting ------------------------------------------------------------ */

#ifdef WT_SMALL
uint32_t wt_slow_size(int piece) { return piece == 1 ? WT_COMBS * WT_LINE * 2 : wt_fx_size(piece); }
#else
#define LINES ((uint32_t)(WT_VOICES) * 4 * WT_LINE * 4)
uint32_t wt_slow_size(void) { return wt_table_bytes(4) + LINES + wt_fx_size(48000); }
#endif

static float unit(const wt_param *q, int v) { return q->kind == WK_PCT || q->kind == WK_BI || q->kind == WK_TIME || q->kind == WK_FREQ || q->kind == WK_RATE ? (float)v * 0.001f : (float)v; }

#ifdef WT_SMALL
void wt_init(wt *s, void *const slow[WT_SLOWS], uint32_t rate)
{
    uint8_t *b = (uint8_t *)s, *m = slow[1];
#else
void wt_init(wt *s, void *slow, uint32_t rate)
{
    uint8_t *b = (uint8_t *)s, *m = slow;
#endif
    for (uint32_t i = 0; i < sizeof *s; i++) b[i] = 0;
    s->rate = (float)rate; s->per = wt_rcp(s->rate);
    /* At 44.1 kHz what turns back above 17.6 kHz is let turn back: nobody hears
     * it, and the note keeps harmonics up to 13 kHz at least.  At 22 kHz that
     * would be heard. */
    s->lim = (rate >= 40000 ? 0.6f : 0.5f);
    s->rng = 0x2545F491; s->limit = WT_POLY; s->thin = WT_UNI; s->lanes = 1; s->lgain = 1;
    wt_patch_init(&s->p);
#ifdef WT_SMALL
    for (int i = 0; i < WT_VOICES; i++) s->v[i].f[0].type = s->v[i].f[1].type = -1;
    for (int i = 0; i < WT_COMBS; i++) { s->combs[i] = (wt_line *)(void *)m; m += WT_LINE * 2; }
#else
    s->basic.d = (int16_t *)(void *)m; s->basic.frames = 4; m += wt_table_bytes(4);
    for (int i = 0; i < WT_VOICES; i++) for (int f = 0; f < 2; f++) { for (int h = 0; h < 2; h++) { s->v[i].f[f].line[h] = (float *)(void *)m; m += WT_LINE * 4; } s->v[i].f[f].type = -1; }
    /* the sub's four waves, straight from their series: the effects' memory is
     * free until they are set up, and the work wants 53 KB */
    {
        wt_work *w = (wt_work *)(void *)m;
        wt_expr  e;
        wt_work_init(w);
        if (wt_expr_parse(&e, "w<.2 ? n==1 : w<.5 ? (n%2)*(1-(n%4)+1)/n^2 : w<.8 ? 1/n : (n%2)/n")) (void)wt_table_expr(&s->basic, &e, 1, w, 0, 0);
    }
#endif
#ifdef WT_SMALL
    wt_fx_init(s, slow[0], slow[2], slow[3]);
#else
    wt_fx_init(s, m);
#endif
    for (int i = 0; i < WT_NP; i++) s->base[i] = unit(&wt_params[i], s->p.v[i]);
}
void wt_cache_give(wt *s, int lane, void *mem, uint32_t bytes)
{
    wt_cache *c = &s->lane[lane].cache;
    c->mem = mem; c->slabs = mem ? wt_clampi((int)(bytes / WT_SLAB), 0, WT_SLABS) : 0;
    for (int i = 0; i < WT_SLABS; i++) { c->s[i].cls = 1; for (int p = 0; p < 4; p++) c->s[i].who[p] = -1; }
    for (unsigned i = 0; i < sizeof c->where; i++) c->where[i] = 0;
}

/* ---- sources and the matrix ---------------------------------------------- */

#define V(id) (s->base[id] + v->m[id])
#define PC(id) wt_clamp(V(id), 0, 1)
#define G(id) (s->base[id] + s->gm[id])
#define ENUM(id) wt_clampi(s->p.v[id], wt_params[id].least, wt_params[id].most)

static float seconds(float x) { x = wt_clamp(x, 0, 1); return 10 * x * x * x; }

static void env_step(const wt *s, wt_voice *v, wt_env *e, int at, float dt)
{
    if (v->st == 2 && e->st < 4) { e->st = 4; e->t = 0; }
    if (e->st == 0) { if (e->t < seconds(V(at + WP_E1_DLY - WP_E1_DLY))) { e->t += dt; return; } e->st = 1; e->t = 0; }
    if (e->st == 1) {
        const float a = seconds(V(at + WP_E1_ATT - WP_E1_DLY));
        e->v += a > dt ? dt * wt_rcp(a) : 1;
        if (e->v < 1) return;
        e->v = 1; e->st = 2; e->t = 0;
        return;
    }
    if (e->st == 2) { if (e->t < seconds(V(at + WP_E1_HOLD - WP_E1_DLY))) { e->t += dt; return; } e->st = 3; }
    const float to = e->st == 3 ? PC(at + WP_E1_SUS - WP_E1_DLY) : 0;
    const float t = seconds(V(at + (e->st == 3 ? WP_E1_DEC : WP_E1_REL) - WP_E1_DLY));
    /* two hundredths are left of the way when the time is up */
    e->v = t > 0.0005f ? to + (e->v - to) * wt_exp2(-5.6f * dt * wt_rcp(t)) : to;
}
static void sources(const wt *s, const wt_voice *v, float *u, float *weight)
{
    u[WS_NONE] = 0;
    for (int i = 0; i < 3; i++) u[WS_ENV1 + i] = v->env[i].v;
    for (int i = 0; i < 4; i++) {
        const int at = WP_L1_RATE + i * WT_LFOP;
        float     x = ENUM(at + WP_L1_MODE - WP_L1_RATE) ? v->lfo[i] : s->clock[i];
        if (ENUM(at + WP_L1_MODE - WP_L1_RATE) == 2) x = wt_min(x, 0.99999f);
        u[WS_LFO1 + i] = wt_shape_at(&s->p.shape[i], x + s->base[at + WP_L1_PHASE - WP_L1_RATE]);
        const float rise = seconds(s->base[at + WP_L1_RISE - WP_L1_RATE]);
        weight[i] = v->age < rise ? v->age * wt_rcp(rise) : 1;
    }
    u[WS_VEL] = v->vel; u[WS_NOTE] = v->note * (1.0f / 127); u[WS_WHEEL] = s->wheel; u[WS_BEND] = s->bend * 0.5f + 0.5f;
    u[WS_TOUCH] = s->touch; u[WS_RND] = v->rnd; u[WS_ALT] = v->alt;
    for (int i = 0; i < 4; i++) u[WS_M1 + i] = s->base[WP_M1 + i];
}
static void matrix(const wt *s, const wt_voice *v, float *m)
{
    float u[WT_NSRC], weight[4];
    sources(s, v, u, weight);
    for (int i = 0; i < WT_SLOTS; i++) if (s->p.slot[i].src && s->p.slot[i].dst < WT_NP) m[s->p.slot[i].dst] = 0;
    for (int i = 0; i < WT_SLOTS; i++) {
        const wt_slot q = s->p.slot[i];
        if (!q.src || !q.depth || q.src >= WT_NSRC || q.dst >= WT_NP) continue;
        float x = u[q.src];
        if (q.src == WS_BEND || (q.flags & WT_BIPOLAR)) x = 2 * x - 1;
        if (q.src >= WS_LFO1 && q.src <= WS_LFO4) x *= weight[q.src - WS_LFO1];
        if (q.via && q.via < WT_NSRC) x *= u[q.via];
        m[q.dst] += x * (float)q.depth * 0.01f * (float)wt_params[q.dst].full;
    }
}

/* ---- oscillators --------------------------------------------------------- */

typedef struct { const int16_t *t; int lg, lv; float a, b; } part; /* a frame and its gain at both ends of the block */

static void part_add(wt_lane *ln, const wt_table *t, int which, int f, int lv, float a, float b, part *p, int8_t *id_f, int8_t *id_l, int *n)
{
    if (a == 0 && b == 0) return;
    for (int i = 0; i < *n; i++) if (id_f[i] == f && id_l[i] == lv) { p[i].a += a; p[i].b += b; return; }
    p[*n].t = which < 2 ? wt_cache_get(ln, t, which, f, lv) : wt_frame(t, f, lv);
    p[*n].lg = wt_level_lg(lv); p[*n].lv = lv; p[*n].a = a; p[*n].b = b;
    id_f[*n] = (int8_t)f; id_l[*n] = (int8_t)lv; ++*n;
}
/* what is to be added up to go from place p0 at level l0 to p1 at l1 */
static int parts(wt_lane *ln, const wt_table *t, int which, float p0, int l0, float p1, int l1, part *p)
{
    int8_t    f[4], l[4];
    int       n = 0;
    const int f0 = wt_clampi((int)p0, 0, t->frames - 1), f1 = wt_clampi((int)p1, 0, t->frames - 1);
    const float u0 = f0 + 1 < t->frames ? p0 - (float)f0 : 0, u1 = f1 + 1 < t->frames ? p1 - (float)f1 : 0;
    const float k = 1.0f / (32768.0f * WT_ONE);
    part_add(ln, t, which, f0, l0, (1 - u0) * k, 0, p, f, l, &n);
    if (u0 > 0) part_add(ln, t, which, f0 + 1, l0, u0 * k, 0, p, f, l, &n);
    part_add(ln, t, which, f1, l1, 0, (1 - u1) * k, p, f, l, &n);
    if (u1 > 0) part_add(ln, t, which, f1 + 1, l1, 0, u1 * k, p, f, l, &n);
    return n;
}
static void add(float *o, const part *p, uint32_t ph, uint32_t inc, const uint32_t *q, float g, float to)
{
    const float a = p->a * g, d = (p->b * to - a) * STEPS;
    if (p->lv) { if (q) wt_add_at(o, p->t, p->lg, q, a, d); else wt_add(o, p->t, p->lg, ph, inc, a, d); }
    else if (q) wt_add_fine_at(o, p->t, q, a, d); else wt_add_fine(o, p->t, ph, inc, a, d);
}
/* Saws of one loudness that go to one place, up to three of them. */
typedef struct { float *to, g, h; int n; uint32_t ph[3], inc[3]; } bunch;
static void bunch_play(bunch *b, const part *p, int n)
{
    for (int k = 0; k < n && b->n; k++) {
#ifndef WT_SMALL
        if (b->n > 1) { /* without the four points of the lowest keys: what they take away lies far below what several saws do to one another */ (b->n == 2 ? wt_add2 : wt_add3)(b->to, p[k].t, p[k].lg, b->ph, b->inc, p[k].a * b->g, (p[k].b * b->h - p[k].a * b->g) * STEPS); continue; }
#endif
        for (int i = 0; i < b->n; i++) add(b->to, &p[k], b->ph[i], b->inc[i], NULL, b->g, b->h);
    }
    b->n = 0;
}
static int level_for(const wt *s, float inc) /* inc: cycles a sample */
{
    int l = 0;
    while (l < WT_LEVELS - 1 && (float)wt_level_harm(l) * inc > s->lim) l++;
    return l;
}
static float ends(const part *p, int n, float x, int last) /* the wave at x, at an end of the block */
{
    float r = 0;
    for (int i = 0; i < n; i++) {
        const float y = x * (float)(1 << p[i].lg);
        const int   k = (int)y;
        r += (last ? p[i].b : p[i].a) * 32768.0f * ((float)p[i].t[k] + (float)(p[i].t[k + 1] - p[i].t[k]) * (y - (float)k));
    }
    return r;
}
#define P32 (1.0f / 4294967296.0f)
static uint32_t turn(float x) { return (uint32_t)(int32_t)(x * 134217728.0f) << 5; } /* 0..15.99 cycles */

/* where in the cycle to read for every place in it */
WT_COLD static void bend(uint32_t *q, int mode, uint32_t ph, uint32_t inc, float a, float da, const float *mod)
{
    switch (mode) {
    case WW_SYNC: case WW_SOFT:
        for (int i = 0; i < WT_B; i++) { q[i] = turn((float)ph * P32 * a); a += da; ph += inc; }
        break;
    case WW_FM: case WW_FMSUB:
        for (int i = 0; i < WT_B; i++) { q[i] = ph + ((uint32_t)(int32_t)(mod[i] * a * 134217728.0f) << 5); a += da; ph += inc; }
        break;
    case WW_PWM: {
        for (int i = 0; i < WT_B; i++) { const float x = (float)ph * P32 * a; q[i] = x >= 1 ? 0 : turn(x); a += da; ph += inc; }
        break;
    }
    default: { /* two straight pieces that meet at a; the second goes on (bend) or back (mirror) */
        const float  b = a + da * (WT_B / 2), k1 = wt_rcp(b), k2 = wt_rcp(1 - b);
        const int    back = mode == WW_MIRROR;
        for (int i = 0; i < WT_B; i++) {
            const float x = (float)ph * P32;
            float       y;
            if (back) y = x < b ? x * k1 : (1 - x) * k2;
            else y = x < b ? 0.5f * x * k1 : 0.5f + 0.5f * (x - b) * k2;
            q[i] = turn(wt_clamp(y, 0, 1));
            ph += inc;
        }
    }
    }
}
/* the amount of the knob as the number `bend` wants, and how much faster the
 * wave then goes at its fastest: that decides how bright a copy may be read */
static float warp_of(int mode, float x, float *fast)
{
    float a;
    switch (mode) {
    case WW_SYNC: case WW_SOFT: a = wt_exp2(x * 3.99f); *fast = a; return a;
    case WW_BENDP: a = 0.5f - 0.47f * x; *fast = 0.5f * wt_rcp(a); return a;
    case WW_BENDM: a = 0.5f - 0.47f * x; *fast = 0.5f * wt_rcp(a); return 1 - a;
    case WW_PWM: a = wt_rcp(1 - 0.95f * x); *fast = a; return a;
    case WW_MIRROR: a = 0.5f - 0.45f * x; *fast = wt_rcp(a); return a;
    case WW_FM: case WW_FMSUB: a = x * x * 1.5f; *fast = 1 + a * 6.2832f; return a;
    default: *fast = 1; return x;
    }
}
/* Voices of a unison an even step apart beat in step: all of it swells and
 * sinks together, over and over.  These are the steps of the JP-8000, measured
 * by A. Szabo (How to Emulate the Super Saw, 2010); other numbers of voices
 * stand on the same line.  x: -1..1 */
static float apart(float x)
{
    static const float at[8] = { -1, -0.5716f, -0.1775f, 0, 0.1810f, 0.5650f, 0.9767f, 0.9767f };
    const float p = (x + 1) * 3, f = wt_floor(p);
    const int   i = (int)f;
    return at[i] + (at[i + 1] - at[i]) * (p - f);
}
/* one oscillator into l, r (r 0: one side).  `mod` is what modulates it.  The
 * height is 1 whatever the number of voices. */
static void osc_run(const wt *s, wt_lane *ln, wt_voice *v, int which, float freq, float other, const float *mod, float *l, float *r)
{
    wt_oscs        *o = &v->o[which];
    const wt_table *t = s->seen[which];
    const int       at = which * WT_OSCP, uni = wt_clampi(s->p.v[WP_A_UNI + at], 1, WT_UNI), mode = ENUM(WP_A_WARP + at);
    const float     pos = PC(WP_A_POS + at) * (float)(t->frames - 1), det = PC(WP_A_DET + at), amt = PC(WP_A_AMT + at);
    const float     bl = PC(WP_A_BLEND + at), wide = r ? PC(WP_A_WIDTH + at) : 0;
    const float     base = freq * s->per, spread = det * det * WT_LG2 * 0.6931472f;
    float           fast, fast0;
    const float     w1 = warp_of(mode, amt, &fast);
    const int       bent = mode > WW_OFF && mode < WW_AM;
    const int       fresh = o->fresh;
    if (fresh) { o->pos = pos; o->amt = amt; }
    const float     w0 = warp_of(mode, o->amt, &fast0);
    const int       lv = level_for(s, base * (1 + (uni > 1 ? spread : 0)) * (mode == WW_FM || mode == WW_FMSUB ? 1 + (wt_max(fast, fast0) - 1) * wt_max(other * wt_rcp(freq), 0.25f) : wt_max(fast, fast0)));
    if (fresh || o->lv < 0) o->lv = (int8_t)lv;
    if (o->pos > (float)(t->frames - 1)) o->pos = pos; /* another table */
    part            p[4];
    uint32_t *const q = ln->q;
    const int       n = parts(ln, t, which, o->pos, o->lv, pos, lv, p);
    const float     gc = wt_min(1, 2 - 2 * bl), gs = wt_min(1, 2 * bl);
    /* Too much for the machine, and saws go before notes do.  The middle stays
     * and the outermost, so it is as wide as it was; one that goes or comes back
     * takes a block. */
    const int       cap0 = fresh ? wt_clampi(s->thin, 3, WT_UNI) : o->thin, cap1 = wt_clampi(s->thin, 3, WT_UNI);
    float           power = 0, power1 = 0;
    for (int u = 0; u < uni; u++) { const int c = 2 * u == uni - 1 || (uni % 2 == 0 && (2 * u == uni || 2 * u == uni - 2)); const int out = u < uni - 1 - u ? u : uni - 1 - u; const float g = uni == 1 || c ? gc : gs, z = uni == 1 ? 1 : g * g; if (c || 2 * out < cap0 - 1) power += z; if (c || 2 * out < cap1 - 1) power1 += z; }
    const float     norm = wt_rcp(wt_max(wt_sqrt(power), 0.05f)), norm1 = wt_rcp(wt_max(wt_sqrt(power1), 0.05f)), dp = uni > 1 ? 2 * wt_rcp((float)(uni - 1)) : 0;
    const float     near_ = r ? wt_sqrt(1 + wide) : 1, far_ = r ? wt_sqrt(1 - wide) : 0;
    float    *const left = ln->w[13], *const right = ln->w[14], *const mid = ln->w[15];
    for (int i = 0; i < WT_B; i++) left[i] = right[i] = mid[i] = 0;
    int   used = 0;
    bunch some[6] = { { 0 } }; /* left, right and the middle, each of those that stay and those that go */
    for (int u = 0; u < uni; u++) {
        const float x = uni == 1 ? 0 : (float)u * dp - 1, d = apart(x) * spread;
        const int   c = uni == 1 || 2 * u == uni - 1 || (uni % 2 == 0 && (2 * u == uni || 2 * u == uni - 2));
        const float f = wt_min(base * (1 + d * (1 + d * (0.5f + d * (1.0f / 6)))), 0.49f);
        const uint32_t inc = (uint32_t)(int32_t)(f * 2147483648.0f) << 1, ph = o->ph[u];
        const int   outer = u < uni - 1 - u ? u : uni - 1 - u;
        const float g = uni == 1 ? 1 : c || 2 * outer < cap0 - 1 ? (c ? gc : gs) * norm : 0, g1 = uni == 1 ? 1 : c || 2 * outer < cap1 - 1 ? (c ? gc : gs) * norm1 : 0;
        float      *to = mid;
        if (r && uni > 1 && 2 * u != uni - 1) { const int side = (outer & 1) ^ (u > outer); to = side ? right : left; used |= 2; } else used |= 1;
        if (g > 0.001f || g1 > 0.001f) {
            if (!bent) {
                bunch *b = some;
                while (b->n && (b->to != to || b->g != g || b->h != g1)) b++; /* left, right, the middle; on one side the middle in two loudnesses */
                b->to = to; b->g = g; b->h = g1; b->ph[b->n] = ph; b->inc[b->n] = inc;
                if (++b->n == 3) bunch_play(b, p, n);
            }
            else {
                float *const one = ln->w[16], *put = mode == WW_SOFT ? one : to;
                bend(q, mode, ph, inc, w0, (w1 - w0) * STEPS, mod);
                if (put == one) for (int i = 0; i < WT_B; i++) one[i] = 0;
                for (int k = 0; k < n; k++) add(put, &p[k], 0, 0, q, g, g1);
                if (put == one) { /* let down at the ends of the cycle, so that nothing jumps */
                    uint32_t z = ph;
                    for (int i = 0; i < WT_B; i++) { float y = (float)z * P32 * 2 - 1; y *= y; y *= y; to[i] += one[i] * (1 - y * y); z += inc; }
                } else if (mode == WW_SYNC) { /* the jump where the cycle begins again, rounded off */
                    const float per = wt_rcp(f), e = w1 - wt_floor(w1), step = ends(p, n, 0, 1) - ends(p, n, e, 1);
                    uint32_t    z = ph;
                    for (int i = 0; i <= WT_B; i++) {
                        if (z < inc && (i || !fresh)) {
                            const float y = wt_min((float)z * P32 * per, 1);
                            if (i) put[i - 1] += step * g * y * y * 0.5f;
                            if (i < WT_B) put[i] -= step * g * (1 - y) * (1 - y) * 0.5f;
                        }
                        z += inc;
                    }
                }
            }
        }
        o->ph[u] = ph + inc * WT_B;
    }
    for (int i = 0; i < 6; i++) bunch_play(&some[i], p, n);
    if (mode >= WW_AM) for (int b = 0; b < 3; b++) { /* loudness from the other one */
        float      *x = b == 0 ? mid : b == 1 ? left : right, a = o->amt;
        const float da = (amt - o->amt) * STEPS, half = mode == WW_AM ? 0.5f : 1;
        if (!(used & (b ? 2 : 1))) continue;
        for (int i = 0; i < WT_B; i++) { x[i] *= 1 - a * half + a * half * mod[i]; a += da; }
    }
    if (!r) { for (int i = 0; i < WT_B; i++) l[i] = mid[i]; }
    else if (used == 1) for (int i = 0; i < WT_B; i++) l[i] = r[i] = mid[i];
    else for (int i = 0; i < WT_B; i++) { l[i] = mid[i] + left[i] * near_ + right[i] * far_; r[i] = mid[i] + right[i] * near_ + left[i] * far_; }
    o->pos = pos; o->lv = (int8_t)lv; o->amt = amt; o->thin = (int8_t)cap1; o->fresh = 0;
}
#ifdef WT_SMALL
/* worked out as it goes, the jumps rounded off over two points: four tables are 16 KB */
static inline float corner(float x, float f, float per) /* x since the jump */
{
    if (x < f) { x = x * per - 1; return -x * x; }
    if (x > 1 - f) { x = (x - 1) * per + 1; return x * x; }
    return 0;
}
static void sub_run(const wt *s, wt_voice *v, float freq, float *o)
{
    const int   shape = ENUM(WP_SUB_SHAPE);
    const float f = wt_min(freq * s->per, 0.49f), per = wt_rcp(f);
    if (v->fresh) v->subl = (float)shape;
    const int      was = (int)v->subl;
    const uint32_t inc = (uint32_t)(int32_t)(f * 2147483648.0f) << 1;
    for (int i = 0; i < WT_B; i++) o[i] = 0;
    for (int k = was == shape; k < 2; k++) {
        const int   w = k ? shape : was;
        float       g = 0.85f * (float)(was == shape ? 1 : !k), x;
        const float dg = was == shape ? 0 : (k ? 0.85f : -0.85f) * STEPS;
        uint32_t    ph = v->subp;
        for (int i = 0; i < WT_B; i++, ph += inc, g += dg) {
            x = (float)ph * P32;
            if (w == 0) x = wt_sin1(x) * 1.17f;
            else if (w == 1) x = (x < 0.25f ? 4 * x : x < 0.75f ? 2 - 4 * x : 4 * x - 4) * 1.17f;
            else if (w == 2) x = 1 - 2 * x + corner(x, f, per);
            else x = (x < 0.5f ? 1 : -1) + corner(x, f, per) - corner(x < 0.5f ? x + 0.5f : x - 0.5f, f, per);
            o[i] += x * g;
        }
    }
    v->subp += inc * WT_B; v->subl = (float)shape;
}
/* a line nobody that sounds has; there may be none */
static void comb_line(wt *s, wt_filter *f)
{
    for (int i = 0; i < WT_COMBS; i++) {
        int taken = 0;
        for (int k = 0; k < WT_VOICES; k++) for (int h = 0; h < 2; h++) if (&s->v[k].f[h] != f && s->v[k].st && s->v[k].f[h].line[0] == s->combs[i]) taken = 1;
        if (!taken) { f->line[0] = s->combs[i]; return; }
    }
}
#else
static void sub_run(const wt *s, wt_voice *v, float freq, float *o)
{
    const int   shape = ENUM(WP_SUB_SHAPE);
    const float f = wt_min(freq * s->per, 0.49f);
    const int   lv = level_for(s, f);
    part        p[4];
    const uint32_t inc = (uint32_t)(int32_t)(f * 2147483648.0f) << 1;
    if (v->fresh) { v->subl = (float)shape; v->sublv = (int8_t)lv; }
    const int   n = parts(NULL, &s->basic, 2, v->subl, v->sublv, (float)shape, lv, p);
    for (int i = 0; i < WT_B; i++) o[i] = 0;
    if (v->subl == 0 && shape == 0) for (int k = 0; k < n; k++) p[k].lv = 1; /* a sine needs no four points */
    for (int k = 0; k < n; k++) add(o, &p[k], v->subp, inc, NULL, 1, 1);
    v->subp += inc * WT_B; v->subl = (float)shape; v->sublv = (int8_t)lv;
}
#endif
static void noise_run(const wt *s, wt_voice *v, float *o)
{
    const float pitch = V(WP_NOI_PITCH) + (s->p.v[WP_NOI_KEY] ? v->note - (float)s->p.v[WP_NOI_ROOT] : 0);
    float      *z = v->nz;
    uint32_t    r = v->rng;
    switch (ENUM(WP_NOI_TYPE)) {
    case WN_WHITE: for (int i = 0; i < WT_B; i++) o[i] = (float)(int32_t)wt_rand(&r) * (0.7f / 2147483648.0f); break;
    case WN_PINK:
        for (int i = 0; i < WT_B; i++) { /* P. Kellet's three poles */
            const float x = (float)(int32_t)wt_rand(&r) * (1.0f / 2147483648.0f);
            z[0] = 0.99765f * z[0] + x * 0.0990460f; z[1] = 0.96300f * z[1] + x * 0.2965164f; z[2] = 0.57000f * z[2] + x * 1.0526913f;
            o[i] = (z[0] + z[1] + z[2] + x * 0.1848f) * 0.35f;
        }
        break;
    case WN_BROWN: for (int i = 0; i < WT_B; i++) { z[0] = 0.996f * z[0] + (float)(int32_t)wt_rand(&r) * (0.075f / 2147483648.0f); o[i] = z[0] * 1.6f; } break;
    case WN_DUST: {
        const uint32_t rare = (uint32_t)wt_clamp(20 * wt_exp2(pitch * WT_LG2) * s->per * 4294967296.0f, 1000, 4e9f);
        for (int i = 0; i < WT_B; i++) { if (wt_rand(&r) < rare) z[0] += 1.6f * (float)(int32_t)wt_rand(&r) * (1.0f / 2147483648.0f); z[1] += (z[0] - z[1]) * 0.5f; o[i] = z[1]; z[0] *= 0.72f; }
        break;
    }
    case WN_STEP: { /* a random height, held: a clock that follows the key */
        const float d = wt_min(2093 * wt_exp2(pitch * WT_LG2) * s->per, 1);
        for (int i = 0; i < WT_B; i++) { z[1] += d; if (z[1] >= 1) { z[1] -= 1; z[0] = (float)(int32_t)wt_rand(&r) * (0.7f / 2147483648.0f); } o[i] = z[0]; }
        break;
    }
    default: {
        const wt_sample *a = &s->sample;
        if (v->fresh) { v->npos = a->d ? (uint32_t)(PC(WP_NOI_START) * (float)a->frames) : 0; v->nfrac = 0; }
        const float    d = wt_clamp(a->rate * s->per * wt_exp2(pitch * WT_LG2), 0, 32);
        const uint32_t whole = (uint32_t)d, frac = (uint32_t)((d - (float)whole) * 65536.0f);
        for (int i = 0; i < WT_B; i++) {
            if (!a->d || v->npos + 3 >= a->frames) { if (a->d && s->p.v[WP_NOI_LOOP] && a->frames > 8) v->npos = (uint32_t)(PC(WP_NOI_START) * (float)(a->frames - 8)); else { o[i] = 0; continue; } }
            const int16_t *q = a->d + v->npos;
            const float    u = (float)v->nfrac * (1.0f / 65536), x = q[0], b = q[1], c = q[2], e = q[3];
            o[i] = (b + 0.5f * u * (c - x + u * (2 * x - 5 * b + 4 * c - e + u * (3 * (b - c) + e - x)))) * (1.0f / 32768);
            v->nfrac += frac; v->npos += whole + (v->nfrac >> 16); v->nfrac &= 65535;
        }
    }
    }
    v->rng = r;
}

/* ---- a voice ------------------------------------------------------------- */

/* what goes where: 0,1 into filter 1; 2,3 into filter 2; 4,5 past both */
static void send(float in[6][WT_B], uint8_t *full, int route, const float *l, const float *r, const float *g0, const float *g1, int two)
{
    for (int b = 0; b < 3; b++) {
        if (!(route == b || (route == WR_BOTH && b < 2) || (route == WR_DRY && b == 2))) continue;
        void (*const to)(float *, const float *, float, float) = full[b] ? wt_mix : wt_put;
        full[b] = 1;
        to(in[2 * b], l, g0[0], (g1[0] - g0[0]) * STEPS);
        if (two) to(in[2 * b + 1], r, g0[1], (g1[1] - g0[1]) * STEPS);
    }
}
static void sides(float level, float pan, int two, float *g) /* one side alone is not panned */
{
    g[0] = two ? level * wt_sqrt(1 - pan) : level;
    g[1] = two ? level * wt_sqrt(1 + pan) : level;
}
static void voice_run(wt *s, wt_lane *ln, wt_voice *v)
{
    const float dt = WT_B * s->per;
    /* what moves it */
    for (int i = 0; i < 3; i++) env_step(s, v, &v->env[i], WP_E1_DLY + i * WT_ENVP, dt);
    for (int i = 0; i < 4; i++) {
        const int at = WP_L1_RATE + i * WT_LFOP;
        if (!v->fresh) v->lfo[i] += dt * (s->p.v[at + 1] ? s->base[WP_TEMPO] * (1.0f / 60) * wt_rcp(wt_div_beats[ENUM(at + 2)]) : 0.02f * wt_exp2(PC(at) * 11));
        if (ENUM(at + WP_L1_MODE - WP_L1_RATE) == 1) v->lfo[i] -= wt_floor(v->lfo[i]);
        else if (v->lfo[i] > 1) v->lfo[i] = 1;
    }
    matrix(s, v, v->m);
    v->age += dt;
    if (v->note != v->aim) {
        v->note += v->slide * dt;
        if ((v->slide > 0) == (v->note >= v->aim)) v->note = v->aim;
    }
    const float key = v->note + s->bend * (float)s->p.v[WP_BEND] + V(WP_PITCH);
    float f[2], (*const in)[WT_B] = ln->w, (*const x)[WT_B] = ln->w + 6, (*const y)[WT_B] = ln->w + 8, *const sub = ln->w[10], (*const mono)[WT_B] = ln->w + 11;
    int   on[2], want[2], order[2] = { 0, 1 };
    for (int o = 0; o < 2; o++) {
        const int at = o * WT_OSCP;
        on[o] = s->p.v[WP_A_ON + at] && s->seen[o];
        f[o] = 440 * wt_exp2((key - 69 + 12.0f * (float)s->p.v[WP_A_OCT + at] + V(WP_A_SEMI + at) + 0.01f * V(WP_A_FINE + at)) * WT_LG2);
    }
    const int wa = ENUM(WP_A_WARP), wb = ENUM(WP_B_WARP);
#define OTHER(w) ((w) == WW_FM || (w) == WW_AM || (w) == WW_RM)
    want[0] = s->seen[0] && on[1] && OTHER(wb); want[1] = s->seen[1] && on[0] && OTHER(wa); /* one that is off modulates all the same */
    if (want[1]) { order[0] = 1; order[1] = 0; }
    /* two sides, once it is needed: a filter that has been two stays two */
    if (s->p.v[WP_PAN] || v->m[WP_PAN] != 0) v->stereo = 1;
    for (int o = 0; o < 2; o++) if (on[o]) { const int at = o * WT_OSCP; if (s->p.v[WP_A_PAN + at] || v->m[WP_A_PAN + at] != 0 || (s->p.v[WP_A_UNI + at] > 1 && (s->p.v[WP_A_WIDTH + at] > 0 || v->m[WP_A_WIDTH + at] > 0))) v->stereo = 1; }
    if (s->p.v[WP_NOI_ON] && (s->p.v[WP_NOI_PAN] || v->m[WP_NOI_PAN] != 0)) v->stereo = 1;
    const int two = WT_SIDES > 1 && v->stereo;
    uint8_t   full[3] = { 0, 0, 0 };

    const int subm = ((on[0] || v->o[0].g[0] > 0) && wa == WW_FMSUB) || ((on[1] || v->o[1].g[0] > 0) && wb == WW_FMSUB); /* one switched off sounds for a block more */
    const float fsub = 440 * wt_exp2((key - 69 + 12.0f * (float)s->p.v[WP_SUB_OCT]) * WT_LG2);
    float g[2];
    if (s->p.v[WP_SUB_ON] || subm || v->nl > 0) {
        sub_run(s, v, fsub, sub);
        sides(s->p.v[WP_SUB_ON] ? PC(WP_SUB_LEVEL) : 0, 0, two, g);
        if (v->fresh) v->nl = g[0];
        const float a[2] = { v->nl, v->nl };
        send(in, full, ENUM(WP_SUB_ROUTE), sub, sub, a, g, two);
        v->nl = g[0];
    }
    for (int k = 0; k < 2; k++) {
        const int o = order[k], at = o * WT_OSCP;
        wt_oscs  *q = &v->o[o];
        if (!s->seen[o] || (!on[o] && !want[o] && q->g[0] <= 0)) { q->fresh = 1; q->g[0] = q->g[1] = 0; continue; } /* one switched off takes a block to go */
        const int warp = o ? wb : wa;
        const float *mod = warp == WW_FMSUB ? sub : OTHER(warp) && s->seen[!o] && (want[!o]) ? mono[!o] : NULL;
        if (k == 0 && mod == mono[!o]) mod = v->hold; /* each modulates the other: the first hears the block before */
        if (!mod) mod = s->nothing;
        osc_run(s, ln, v, o, f[o], warp == WW_FMSUB ? fsub : f[!o], mod, x[0], two ? x[1] : NULL);
        if (want[o]) for (int i = 0; i < WT_B; i++) mono[o][i] = two ? 0.5f * (x[0][i] + x[1][i]) : x[0][i];
        if (want[0] && want[1] && k == 1) for (int i = 0; i < WT_B; i++) v->hold[i] = mono[o][i];
        sides(on[o] ? PC(WP_A_LEVEL + at) : 0, wt_clamp(V(WP_A_PAN + at), -1, 1), two, g);
        if (v->fresh) { q->g[0] = g[0]; q->g[1] = g[1]; }
        if (on[o] || q->g[0] > 0) send(in, full, ENUM(WP_A_ROUTE + at), x[0], x[1], q->g, g, two);
        q->g[0] = g[0]; q->g[1] = g[1];
    }
    if (s->p.v[WP_NOI_ON] || v->ng[0] > 0) {
        noise_run(s, v, y[0]);
        sides(s->p.v[WP_NOI_ON] ? PC(WP_NOI_LEVEL) : 0, wt_clamp(V(WP_NOI_PAN), -1, 1), two, g);
        if (v->fresh) { v->ng[0] = g[0]; v->ng[1] = g[1]; }
        send(in, full, ENUM(WP_NOI_ROUTE), y[0], y[0], v->ng, g, two);
        v->ng[0] = g[0]; v->ng[1] = g[1];
    }
    for (int k = 0; k < 2; k++) {
        const int at = k * WT_FILTP, serial = k == 0 && !s->p.v[WP_PARALLEL] && s->p.v[WP_F2_ON];
        float    *l = in[2 * k], *r = two ? in[2 * k + 1] : NULL, *to = in[serial ? 2 : 4], *too = in[serial ? 3 : 5];
        if (!full[k]) { v->f[k].type = -1; continue; }
        if (s->p.v[WP_F1_ON + at]) {
            const float cut = PC(WP_F1_CUT + at), hz = 20 * wt_exp2(10 * V(WP_F1_CUT + at) + PC(WP_F1_KEY + at) * (key - 60) * WT_LG2);
            int       type = ENUM(WP_F1_TYPE + at);
#ifdef WT_SMALL
            if (type == WF_COMBP || type == WF_COMBM) { if (!v->f[k].line[0]) comb_line(s, &v->f[k]); if (!v->f[k].line[0]) type = WF_LP24; }
#endif
            wt_filter_run(&v->f[k], l, r, type, wt_clamp(hz, 20, 20000), cut, PC(WP_F1_RES + at), PC(WP_F1_DRIVE + at), PC(WP_F1_MIX + at), s->rate);
            if (v == &s->v[s->last]) s->cut_now[k] = cut;
        } else v->f[k].type = -1;
        if (full[serial ? 1 : 2]) {
            for (int i = 0; i < WT_B; i++) to[i] += l[i];
            if (two) for (int i = 0; i < WT_B; i++) too[i] += r[i];
        } else {
            for (int i = 0; i < WT_B; i++) to[i] = l[i];
            if (two) for (int i = 0; i < WT_B; i++) too[i] = r[i];
        }
        full[serial ? 1 : 2] = 1;
    }
    if (!full[2]) for (int b = 4; b < 6; b++) for (int i = 0; i < WT_B; i++) in[b][i] = 0;
    /* loudness: the first envelope, the force of the key, and the way out for one taken away */
    if (v->st == 3) v->fade = v->fade > 0.6f ? 0.5f : 0;
    const float force = 1 - s->base[WP_VEL] * (1 - v->vel * v->vel), amp = v->env[0].v * force * v->fade * 0.33f;
    sides(amp, wt_clamp(V(WP_PAN), -1, 1), two, g);
    float a = v->gl, b = v->gr;
    const float da = (g[0] - a) * STEPS, db = (g[1] - b) * STEPS;
    const float *l = in[4], *r = two ? in[5] : in[4];
    float *dl = ln->dry[0], *dr = ln->dry[1];
    if (WT_SIDES == 1) wt_mix(dl, l, a, da);
    else for (int i = 0; i < WT_B; i++) { dl[i] += l[i] * a; dr[i] += r[i] * b; a += da; b += db; }
    v->gl = g[0]; v->gr = g[1];
    v->fresh = 0;
    if ((v->st == 3 && v->fade == 0) || (v->env[0].st == 4 && v->env[0].v < 2e-4f)) v->st = 0;
}

/* ---- keys ---------------------------------------------------------------- */

static void start(wt *s, wt_voice *v, int key, int vel, float from)
{
    v->key = (uint8_t)key; v->born = ++s->seq; v->vel = (float)vel * (1.0f / 127);
    v->rnd = wt_rand1(&s->rng); v->alt = (float)(s->seq & 1);
    v->aim = (float)key; v->note = from >= 0 ? from : (float)key;
    const float gl = seconds(s->base[WP_GLIDE]);
    if (gl < 0.002f) v->note = v->aim;
    v->slide = (v->aim - v->note) * (gl > 0.002f ? wt_rcp(gl) : 0);
    v->age = 0; v->gl = v->gr = 0; v->fade = 1; v->fresh = 1; v->stereo = 0;
    v->rng = wt_rand(&s->rng) | 1;
    for (int i = 0; i < 3; i++) { v->env[i].v = 0; v->env[i].st = 0; v->env[i].t = 0; }
    for (int i = 0; i < 4; i++) { v->lfo[i] = 0; v->nz[i] = 0; }
    v->nl = v->ng[0] = v->ng[1] = v->o[0].g[0] = v->o[1].g[0] = 0;
    for (int i = 0; i < WT_NP; i++) v->m[i] = 0;
    for (int i = 0; i < WT_B; i++) v->hold[i] = 0;
    for (int o = 0; o < 2; o++) {
        const int at = o * WT_OSCP;
        v->o[o].fresh = 1; v->o[o].lv = -1;
        for (int u = 0; u < WT_UNI; u++) {
            const float p = s->base[WP_A_PHASE + at] + s->base[WP_A_RAND + at] * wt_rand1(&s->rng);
            v->o[o].ph[u] = (uint32_t)(int32_t)((p - wt_floor(p)) * 2147483648.0f) << 1;
        }
    }
    v->subp = 0;
    for (int f = 0; f < 2; f++) {
        v->f[f].type = -1;
#ifdef WT_SMALL
        v->f[f].line[0] = NULL;
#endif
    }
    v->st = 1;
    s->last = (int)(v - s->v);
}
static wt_voice *room(wt *s, int most) /* a silent voice; one is taken from those that play if there are `most` */
{
    int       n = 0;
    wt_voice *old = NULL, *gone = NULL, *best = NULL;
    for (int i = 0; i < WT_VOICES; i++) {
        wt_voice *v = &s->v[i];
        if (v->st == 0) { if (!best) best = v; continue; }
        if (v->st == 3) { if (!gone || v->fade < gone->fade) gone = v; continue; }
        n++;
        /* first those let go, then the oldest */
        if (!old || (v->st == 2) > (old->st == 2) || (v->st == old->st && v->born < old->born)) old = v;
    }
    if (n >= most && old) old->st = 3;
    return best ? best : gone ? gone : old;
}
static int poly(const wt *s) { return wt_clampi(ENUM(WP_POLY), 1, s->limit < 1 ? 1 : s->limit); }

void wt_note_on(wt *s, int key, int vel)
{
    if (vel <= 0) { wt_note_off(s, key); return; }
    key = wt_clampi(key, 0, 127); vel = wt_clampi(vel, 1, 127);
    s->kept[key >> 3] = (uint8_t)(s->kept[key >> 3] & ~(1 << (key & 7)));
    for (int i = 0; i < s->nheld; i++) if (s->held[i] == key) { for (; i + 1 < s->nheld; i++) { s->held[i] = s->held[i + 1]; s->vels[i] = s->vels[i + 1]; } s->nheld--; }
    if (s->nheld == (int)sizeof s->held) { for (int i = 0; i + 1 < s->nheld; i++) { s->held[i] = s->held[i + 1]; s->vels[i] = s->vels[i + 1]; } s->nheld--; }
    s->held[s->nheld] = (uint8_t)key; s->vels[s->nheld++] = (uint8_t)vel;
    if (ENUM(WP_MODE)) {
        wt_voice *v = &s->v[s->last];
        if (v->st == 1 && ENUM(WP_MODE) == 2) { /* legato: the sound goes on, only the pitch moves */
            const float gl = seconds(s->base[WP_GLIDE]);
            v->key = (uint8_t)key; v->aim = (float)key;
            v->slide = gl > 0.002f ? (v->aim - v->note) * wt_rcp(gl) : 0;
            if (gl <= 0.002f) v->note = v->aim;
            return;
        }
        const float from = v->st ? v->note : -1;
        for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st) s->v[i].st = 3;
        start(s, room(s, WT_VOICES), key, vel, from);
        return;
    }
    const float from = s->seq ? s->v[s->last].note : -1;
    for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st == 1 && s->v[i].key == key) s->v[i].st = 2;
    start(s, room(s, poly(s)), key, vel, from);
}
static void let_go(wt *s, int key)
{
    for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st == 1 && s->v[i].key == key) s->v[i].st = 2;
}
void wt_note_off(wt *s, int key)
{
    key = wt_clampi(key, 0, 127);
    int was = 0;
    for (int i = 0; i < s->nheld; i++) if (s->held[i] == key) { was = 1; for (; i + 1 < s->nheld; i++) { s->held[i] = s->held[i + 1]; s->vels[i] = s->vels[i + 1]; } s->nheld--; }
    if (!was) return;
    if (s->pedal) { s->kept[key >> 3] |= (uint8_t)(1 << (key & 7)); return; }
    if (ENUM(WP_MODE) && s->nheld) { /* back to the key that is still down */
        wt_voice *v = &s->v[s->last];
        if (v->st != 1 || v->key != key) return;
        const int back = s->held[s->nheld - 1], vel = s->vels[s->nheld - 1];
        s->nheld--; /* put there again by what follows */
        wt_note_on(s, back, vel);
        return;
    }
    let_go(s, key);
}
void wt_pedal(wt *s, int down)
{
    s->pedal = down != 0;
    if (down) return;
    for (int k = 0; k < 128; k++) if (s->kept[k >> 3] >> (k & 7) & 1) let_go(s, k);
    for (int i = 0; i < 16; i++) s->kept[i] = 0;
}
void wt_quiet(wt *s, int now)
{
    s->nheld = 0; s->pedal = 0;
    for (int i = 0; i < 16; i++) s->kept[i] = 0;
    for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st) { if (now) s->v[i].st = 3; else if (s->v[i].st == 1) s->v[i].st = 2; }
}
int wt_tables_seen(const wt *s) { return s->seen[0] == s->table[0] && s->seen[1] == s->table[1]; }

/* ---- a block ------------------------------------------------------------- */

/* Turns of the processor's own clock: only what one core has measured itself may
 * be taken from one another.  Elsewhere 0, and then who waits for whom tells. */
static inline uint32_t turns(void)
{
    uint32_t c = 0;
#if defined __XTENSA__ && !defined WT_SMALL
    __asm__ volatile ("rsr.ccount %0" : "=a"(c));
#endif
    return c;
}
static void lane_run(wt *s, int k)
{
#ifndef WT_SMALL
    const uint32_t t = turns();
#endif
    wt_lane *ln = &s->lane[k];
    ln->cache.tick++;
    for (int i = 0; i < WT_B; i++) ln->dry[0][i] = ln->dry[1][i] = 0;
    for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st && s->v[i].lane == k) voice_run(s, ln, &s->v[i]);
#ifndef WT_SMALL
    s->lane_t[k] = turns() - t;
#endif
}
void wt_pair(wt *s, void (*call)(void *), void *arg) { s->call = call; s->callarg = arg; s->lanes = call ? 2 : 1; }
void wt_help(wt *s)
{
    if (s->done == s->job) return;
    __sync_synchronize();
    lane_run(s, 1);
    __sync_synchronize();
    s->done = s->job;
}
static uint32_t dsts(const wt *s)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < WT_SLOTS; i++) h = (h ^ (s->p.slot[i].src ? s->p.slot[i].dst + 1u : 0u)) * 16777619u;
    return h;
}
static void block(wt *s)
{
    for (int o = 0; o < 2; o++) if (s->seen[o] != s->table[o]) {
        s->seen[o] = s->table[o];
        for (int k = 0; k < 2; k++) { /* what is kept of the old one is nobody's now */
            wt_cache *c = &s->lane[k].cache;
            for (int i = 0; i < c->slabs; i++) for (int p = 0; p < 4; p++) if (c->s[i].who[p] >= 0 && c->s[i].who[p] / (WT_FRAMES * WT_LEVELS) == o) { c->where[c->s[i].who[p]] = 0; c->s[i].who[p] = -1; }
        }
    }
    /* the knobs, a little slower than the hand */
#ifndef WT_SMALL
    /* most of the time nobody turns any: to see that takes a twentieth of the time */
    int moved = s->moving || !s->blocks;
    for (int i = 0; i < WT_NP && !moved; i++) moved = s->p.v[i] != s->still[i];
    s->moving = 0;
    if (moved)
#endif
    for (int i = 0; i < WT_NP; i++) {
        const wt_param *q = &wt_params[i];
        const float     x = unit(q, wt_clampi(s->p.v[i], q->least, q->most));
        if (!s->blocks || q->kind == WK_INT || q->kind == WK_ENUM || q->kind == WK_ONOFF || q->kind == WK_NOTE || wt_abs(x - s->base[i]) < 1e-4f) s->base[i] = x;
        else s->base[i] += (x - s->base[i]) * 0.2f;
#ifndef WT_SMALL
        s->still[i] = s->p.v[i];
        if (s->base[i] != x) s->moving = 1;
#endif
    }
    const uint32_t d = dsts(s);
    if (d != s->dsts) {
        s->dsts = d;
        for (int i = 0; i < WT_NP; i++) { s->gm[i] = 0; for (int k = 0; k < WT_VOICES; k++) s->v[k].m[i] = 0; }
    }
    const float dt = WT_B * s->per;
    for (int i = 0; i < 4; i++) {
        const int at = WP_L1_RATE + i * WT_LFOP;
        s->clock[i] += dt * (s->p.v[at + 1] ? s->base[WP_TEMPO] * (1.0f / 60) * wt_rcp(wt_div_beats[ENUM(at + 2)]) : 0.02f * wt_exp2(wt_clamp(G(at), 0, 1) * 11));
        s->clock[i] -= wt_floor(s->clock[i]);
    }
    /* the limit came down: those that sound already are too many as well */
    for (;;) {
        wt_voice *old = 0;
        int       on = 0;
        for (int i = 0; i < WT_VOICES; i++) {
            wt_voice *v = &s->v[i];
            if (v->st != 1 && v->st != 2) continue;
            on++;
            if (!old || (v->st == 2) > (old->st == 2) || (v->st == old->st && v->born < old->born)) old = v;
        }
        if (on <= (s->limit < 1 ? 1 : s->limit)) break;
        old->st = 3;
    }
    /* Who plays where: each to the core that has less to do.  With two, the first
     * works on the effects of the block before while the second plays: a room is
     * three voices' worth, and done after the voices it left the second core with
     * nothing to do (S3-CAM, 29 Dec 2026: one voice of Titan was all there was
     * time for, and the other core idle).  It costs a block, 1.5 ms.  What the
     * effects weigh is learnt from who has to wait for whom. */
#ifdef WT_SMALL
    int n = 0, load[2] = { 0, 0 };
    const int ahead = 0;
#else
    const int ahead = s->lanes > 1, lean = ahead ? s->lean : 0;
    int n = 0, load[2] = { lean, 0 };
#endif
    for (int i = 0; i < WT_VOICES; i++) if (s->v[i].st) { n += s->v[i].st != 3; const int k = s->lanes > 1 && load[1] < load[0]; s->v[i].lane = (uint8_t)k; load[k] += 16; }
    s->sounding = n;
    const int both = load[1] > 0;
#ifndef WT_SMALL
    const uint32_t t0 = turns();
    uint32_t       fx_t = 0;
#endif
    float    *l = s->bus[0], *r = s->bus[1];
    if (both) { __sync_synchronize(); s->job++; s->call(s->callarg); }
#ifndef WT_SMALL
    if (ahead) {
        for (int i = 0; i < WT_B; i++) { l[i] = s->before[0][i]; r[i] = s->before[1][i]; }
        wt_fx_run(s, l, r);
        l = s->before[0]; r = s->before[1];
        fx_t = turns() - t0;
    }
#endif
    lane_run(s, 0);
#ifndef WT_SMALL
    if (ahead && !fx_t) { if (!both || s->done == s->job) s->lean += s->lean < 16 * WT_VOICES; else s->lean -= s->lean > 0; }
#endif
    if (both) {
        /* The other half takes as long as this one.  If it is not there long after,
         * its core has other business, and that may be waiting for this one. */
        for (uint32_t n = 0; s->done != s->job;) if (++n > 50000 && s->rest) { s->rest(); n = 40000; }
        __sync_synchronize();
    }
#ifndef WT_SMALL
    if (fx_t) {
        const int on1 = load[1] / 16, on0 = (load[0] - lean) / 16;
        if (on0 + on1) {
            const float each = (float)((on0 ? s->lane_t[0] : 0) + (on1 ? s->lane_t[1] : 0)) * wt_rcp((float)(on0 + on1));
            s->voice_t += (each - s->voice_t) * (s->voice_t > 0 ? 0.1f : 1);
        }
        if (s->voice_t > 0) s->lean = (int)wt_min(16.0f * (float)fx_t * wt_rcp(s->voice_t), 16 * WT_VOICES);
    }
#endif

    const wt_voice *v = &s->v[s->last];
    matrix(s, v, s->gm);
    float u[WT_NSRC], weight[4];
    sources(s, v, u, weight);
    for (int i = 0; i < 4; i++) s->lfo_now[i] = ENUM(WP_L1_MODE + i * WT_LFOP) ? v->lfo[i] : s->clock[i];
    for (int i = 0; i < 3; i++) s->env_now[i] = v->st ? v->env[i].v : 0;
    for (int o = 0; o < 2; o++) s->pos_now[o] = v->st && !v->o[o].fresh && s->seen[o] && s->seen[o]->frames > 1 ? v->o[o].pos * wt_rcp((float)(s->seen[o]->frames - 1)) : s->base[WP_A_POS + o * WT_OSCP];

    for (int i = 0; i < WT_B; i++) { l[i] = s->lane[0].dry[0][i]; r[i] = s->lane[0].dry[1][i]; }
    if (both) for (int i = 0; i < WT_B; i++) { l[i] += s->lane[1].dry[0][i]; r[i] += s->lane[1].dry[1][i]; }
    if (!ahead) wt_fx_run(s, l, r);
    if (WT_SIDES == 1) for (int i = 0; i < WT_B; i++) r[i] = l[i];
    s->blocks++;
}
/* the end of it: volume, and a gain that sees a peak one block before it comes */
static void finish(wt *s, int16_t *out)
{
    const float vol = wt_clamp(G(WP_VOL), 0, 1), dg = (vol * vol * 2 - s->vol) * STEPS;
    float       g = s->vol;
    float       top = 0, pk[2] = { 0, 0 };
    float      *l = s->bus[0], *r = s->bus[1];
    for (int i = 0; i < WT_B; i++) { g += dg; l[i] *= g; r[i] *= g; top = wt_max(top, wt_max(wt_abs(l[i]), wt_abs(r[i]))); }
    s->vol = vol * vol * 2;
    /* `late` is what is played now; its own peak is in lpeak */
    const float need = wt_max(top, s->lpeak), aim = need > 0.97f ? 0.97f * wt_rcp(need) : 1;
    const float to = aim < s->lgain ? aim : s->lgain + (aim - s->lgain) * 0.02f, d = (to - s->lgain) * STEPS;
    float       a = s->lgain;
    for (int i = 0; i < WT_B; i++) {
        a += d;
        const float x = s->late[0][i] * a, y = s->late[1][i] * a;
        pk[0] = wt_max(pk[0], wt_abs(x)); pk[1] = wt_max(pk[1], wt_abs(y));
        out[2 * i] = (int16_t)(int32_t)wt_clamp(x * 32767 + (x < 0 ? -0.5f : 0.5f), -32767, 32767);
        out[2 * i + 1] = (int16_t)(int32_t)wt_clamp(y * 32767 + (y < 0 ? -0.5f : 0.5f), -32767, 32767);
        s->late[0][i] = l[i]; s->late[1][i] = r[i];
    }
    s->lgain = to; s->lpeak = top;
    for (int h = 0; h < 2; h++) s->peak[h] = wt_max(pk[h], s->peak[h] * 0.985f);
}
void wt_render(wt *s, int16_t *out, int frames)
{
    for (; frames >= WT_B; frames -= WT_B, out += 2 * WT_B) { block(s); finish(s, out); }
}
