/*
 * wt - what comes after the voices: drive, chorus, phaser, equalizer, echo,
 * room, compressor, in this order.
 *
 * The long lines lie in slow memory and are read and written a block at a
 * time; whatever is worked on sample by sample is in fast memory or short.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#if defined __XTENSA__ && !defined WT_SMALL /* on the CYD code is short of room, not of time */
#pragma GCC optimize ("O2")
#endif
#include "wt_osc.h"

#define STEPS (1.0f / WT_B)
#define G(id) (s->base[id] + s->gm[id])
#define GC(id) wt_clamp(G(id), 0, 1)

#define FDN 8
#ifdef WT_SMALL       /* 40 KB in all, for 22 kHz; the lines in 16 bits */
#define CHO 1024
#define ROOM 1024
#define PRE 1024
#define ECHO 8192     /* .37 s */
#define APS 4
#define AP 256
#define SWAY 14
typedef volatile uint32_t line_t; /* two points in each, and never touched but as a whole: see get() */
typedef int16_t cho_t;
#define CHO_ONE 8192
#else
#define CHO 2048
#define ROOM 8192
#define PRE 8192
#define APS 8         /* all-passes before the room, four a side */
#define AP 1024
#define WALLS 6
#define SWAY 22       /* points; at the quickest that is 5 cents */
typedef float   cho_t;
typedef int16_t line_t;      /* the lines of the room */
#define CHO_ONE 1
#endif

struct wt_fx {
    /* lines: in slow memory behind this */
    cho_t   *cho[2];
    line_t  *in[FDN];
    line_t  *room[FDN], *pre, *ap[APS];
    int16_t *echo[2];
    int      echon;
    /* where they are */
    uint32_t at;
    int      ew;
    /* how much of each there is just now: 0 when it is off */
    float    on[7];
    float    up[2][8], down[2][8], tone[2], drive, crush[2], crushp, dc[2];
    float    cphase, cfb[2], cd[2];
    float    ph[2][8], pc[2], pphase, pfb;
    float    q[2][2][2], qc[2][6];
    volatile int lent, asked;                     /* of the echo's line, see wt_borrow() */
    int      ed, ed1, efade, eage;               /* eage: how much of the line has been written since it was switched on */
    float    elow[2], efb;
    int      rsize, rclean;                       /* rclean: lines still to be emptied after it was switched off */
    float    rlow[FDN], rcut[2], rwet, rphase, rmod[FDN], rgain[FDN];
    float    env, cgain;
};
enum { X_D, X_C, X_H, X_Q, X_Y, X_R, X_K };

#ifdef WT_SMALL
uint32_t wt_fx_size(uint32_t piece)
{
    return piece == 0 ? (FDN * ROOM + PRE + APS * AP) * 2 : piece == 2 ? ECHO * 2 : (uint32_t)(sizeof(struct wt_fx) + CHO * sizeof(cho_t) + 16);
}
/* The memory of code can be read and written, but only four bytes at once.
 * Blocks are written where a word begins, and read from anywhere. */
static void get(const line_t *line, uint32_t size, uint32_t from, int n, int16_t *to)
{
    uint32_t at = from & (size - 1), v = line[at >> 1];
    for (int i = 0; i < n; i++) {
        if (at & 1) { to[i] = (int16_t)(v >> 16); at = (at + 1) & (size - 1); v = line[at >> 1]; }
        else { to[i] = (int16_t)v; at++; }
    }
}
static void put(line_t *line, uint32_t at, const int16_t *x)
{
    line += at >> 1;
    for (int i = 0; i < WT_B; i += 2) *line++ = (uint16_t)x[i] | (uint32_t)(uint16_t)x[i + 1] << 16;
}
typedef int16_t __attribute__((may_alias)) half_t;
static inline int16_t whole(float x) { return (int16_t)(int32_t)wt_clamp(x, -32767, 32767); }
#else
static int echo_len(uint32_t rate) { return (int)(rate * 2) & ~(WT_B - 1); }
uint32_t wt_fx_size(uint32_t rate)
{
    const uint32_t n = (uint32_t)sizeof(struct wt_fx) + 2 * CHO * 4 + (FDN * ROOM + PRE + (APS + FDN) * AP) * (uint32_t)sizeof(line_t) + 2u * 2u * (uint32_t)echo_len(rate) + 64;
    return n > sizeof(wt_work) ? n : (uint32_t)sizeof(wt_work);
}
#endif
#ifdef WT_SMALL
void wt_fx_init(wt *s, void *words, void *echo, void *mem)
{
    uint8_t *m = mem;
    line_t  *q = words;
    wt_fx   *x = mem;
    for (uint32_t i = 0; i < wt_fx_size(0) / 4; i++) q[i] = 0;
    for (uint32_t i = 0; i < ECHO; i++) ((int16_t *)echo)[i] = 0;
    for (uint32_t i = 0; i < wt_fx_size(3); i++) m[i] = 0;
    for (int i = 0; i < FDN; i++, q += ROOM / 2) x->room[i] = q;
    x->pre = q; q += PRE / 2;
    for (int i = 0; i < APS; i++, q += AP / 2) x->ap[i] = q;
    x->echo[0] = echo; x->echon = ECHO;
    x->cho[0] = (cho_t *)(void *)(m + sizeof *x);
    x->cgain = 1; x->rsize = -1;
    s->fx = x;
}
#else
void wt_fx_init(wt *s, void *mem)
{
    uint8_t *m = mem;
    const uint32_t n = wt_fx_size((uint32_t)s->rate);
    for (uint32_t i = 0; i < n; i++) m[i] = 0;
    wt_fx *x = mem;
    m += (sizeof *x + 15) & ~(size_t)15;
#define LINE(p, len) do { (p) = (void *)m; m += (len) * sizeof *(p); } while (0)
    for (int i = 0; i < WT_SIDES; i++) LINE(x->cho[i], CHO);
    for (int i = 0; i < FDN; i++) LINE(x->room[i], ROOM);
    LINE(x->pre, PRE);
    for (int i = 0; i < APS; i++) LINE(x->ap[i], AP);
    for (int i = 0; i < FDN && WT_SIDES > 1; i++) LINE(x->in[i], AP);
    x->echon = echo_len((uint32_t)s->rate);
    for (int i = 0; i < WT_SIDES; i++) LINE(x->echo[i], x->echon);
#undef LINE
    x->cgain = 1; x->rsize = -1;
    s->fx = x;
}
#endif
/* the amount of an effect moves over a hundredth of a second when it is switched */
static int amount(wt_fx *x, int k, float to, float *from, float *step)
{
    const float a = x->on[k], b = to > a ? wt_min(to, a + 0.15f) : wt_max(to, a - 0.15f);
    if (a == 0 && b == 0) return 0;
    *from = a; *step = (b - a) * STEPS;
    x->on[k] = b;
    return 1;
}

/* ---- the comb filter ----------------------------------------------------- */

#define LINE WT_LINE
#ifdef WT_SMALL
static inline float line_at(const wt_line *line, int i) { i &= LINE - 1; const uint32_t w = line[i >> 1]; return (float)(int16_t)(i & 1 ? w >> 16 : w) * (1.0f / 2048); }
static inline void  line_to(wt_line *line, int i, float x)
{
    i &= LINE - 1;
    const uint32_t v = (uint16_t)(int16_t)(int32_t)(wt_clamp(x, -15.99f, 15.99f) * 2048), w = line[i >> 1];
    line[i >> 1] = i & 1 ? (w & 0xFFFF) | v << 16 : (w & 0xFFFF0000u) | v;
}
#define LINE_WORDS (LINE / 2)
#else
static inline float line_at(const wt_line *line, int i) { return line[i & (LINE - 1)]; }
static inline void  line_to(wt_line *line, int i, float x) { line[i & (LINE - 1)] = x; }
#define LINE_WORDS LINE
#endif
void wt_comb_clean(wt_line *line) { for (int i = 0; i < LINE_WORDS; i++) line[i] = 0; }
/* Here and not among the filters: that file lies in the memory of code, and on
 * the CYD the room wants that.  c: delay in points, feedback, gain */
void wt_comb(float *x, wt_line *line, int at, float *s, const float *c, const float *d)
{
    float len = c[0], fb = c[1], g = c[2], z = s[0];
    for (int i = 0; i < WT_B; i++) {
        const int   k = (int)len;
        const float f = len - (float)k, a = line_at(line, at - k), b = line_at(line, at - k - 1);
        const float y = a + (b - a) * f;
        z += (y - z) * 0.7f; /* every time round a little darker, as a string */
        const float v = x[i] + z * fb;
        line_to(line, at, v);
        at++;
        x[i] = v * g;
        len += d[0]; fb += d[1]; g += d[2];
    }
    s[0] = z;
}
#undef LINE

/* ---- drive, at twice the rate -------------------------------------------- */

/* Halves of an eighth-order half-band filter, four all-passes.  What went into
 * one a point ago is what came out of the one before it: five numbers are kept
 * going up and six coming down, and with a loop for each they stay in registers. */
static void twice(float *z, const float *restrict q, float g, float dg, float *restrict o)
{
    float x1 = z[0], a1 = z[1], a2 = z[2], b1 = z[3], b2 = z[4];
    for (int i = 0; i < WT_B; i++) {
        const float x = q[i] * g, a = 0.0798664262f * (x - a1) + x1, b = 0.2838293449f * (x - b1) + x1;
        a2 = 0.5453536511f * (a - a2) + a1; a1 = a;
        b2 = 0.8344118915f * (b - b2) + b1; b1 = b;
        x1 = x;
        o[2 * i] = a2; o[2 * i + 1] = b2;
        g += dg;
    }
    z[0] = x1; z[1] = a1; z[2] = a2; z[3] = b1; z[4] = b2;
}
static void half(float *z, float *o) /* the earlier of two comes first */
{
    float x1 = z[0], a1 = z[1], a2 = z[2], y1 = z[3], b1 = z[4], b2 = z[5];
    for (int i = 0; i < WT_B; i++) {
        const float x = o[2 * i + 1], y = o[2 * i], a = 0.0798664262f * (x - a1) + x1, b = 0.2838293449f * (y - b1) + y1;
        a2 = 0.5453536511f * (a - a2) + a1; a1 = a; x1 = x;
        b2 = 0.8344118915f * (b - b2) + b1; b1 = b; y1 = y;
        o[i] = 0.5f * (a2 + b2);
    }
    z[0] = x1; z[1] = a1; z[2] = a2; z[3] = y1; z[4] = b1; z[5] = b2;
}
static inline float shape(int type, float x)
{
    switch (type) {
    case WD_SOFT: x = wt_clamp(x, -1.5f, 1.5f); return x - x * x * x * (4.0f / 27);
    case WD_HARD: return wt_clamp(x, -1, 1);
    case WD_TUBE: x += 0.35f; x = wt_clamp(x, -1.0f, 1.9f); return (x > 0 ? x - x * x * 0.2632f : x + x * x * 0.5f) - 0.3178f; /* one side gives in before the other */
    default: return wt_sin1(x * 0.25f);
    }
}
static void bent(int type, float *o)
{
#define EACH(t) for (int i = 0; i < 2 * WT_B; i++) o[i] = shape(t, o[i]); break
    switch (type) {
    case WD_SOFT: EACH(WD_SOFT);
    case WD_HARD: EACH(WD_HARD);
    case WD_TUBE: EACH(WD_TUBE);
    default: EACH(WD_FOLD);
    }
#undef EACH
}
WT_FAST static void drive(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    if (!amount(x, X_D, s->p.v[WP_D_ON] ? GC(WP_D_MIX) : 0, &w, &dw)) return;
    const int   type = wt_clampi(s->p.v[WP_D_TYPE], 0, 4);
    const float d = GC(WP_D_DRIVE), g1 = 1 + d * d * 30, dg = ((x->drive > 0 ? g1 - x->drive : 0)) * STEPS, g0 = x->drive > 0 ? x->drive : g1;
    const float level = type == WD_FOLD ? 0.7f : wt_rcp(1 + d * 0.8f), hz = 400 * wt_exp2(GC(WP_D_TONE) * 5.6f), lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per));
    for (int h = 0; h < WT_SIDES; h++) {
        float *q = h ? r : l, g = g0, m = w, z = x->tone[h], c = x->dc[h];
        if (type == WD_CRUSH) { /* fewer steps and fewer moments: what it does wrong is what it is for */
            const float step = wt_exp2(9 * d - 11), inv = wt_rcp(step), rate = 1 - d * 0.93f;
            float       p = x->crushp, held = x->crush[h];
            for (int i = 0; i < WT_B; i++) {
                p += rate;
                if (p >= 1) { p -= 1; held = wt_floor(wt_clamp(q[i], -4, 4) * inv + 0.5f) * step; }
                z += (held - z) * lp;
                q[i] += (z - q[i]) * m; m += dw;
            }
            x->crush[h] = held;
            if (h == WT_SIDES - 1) x->crushp = p;
        } else {
            float two[2 * WT_B];
            twice(x->up[h], q, g, dg, two);
            bent(type, two);
            half(x->down[h], two);
            for (int i = 0; i < WT_B; i++) {
            const float y = two[i] * level;
            c += (y - c) * 0.0007f; /* 5 Hz: a lopsided curve moves the middle */
            z += (y - c - z) * lp;
            q[i] += (z - q[i]) * m;
            m += dw;
            }
        }
        x->tone[h] = z; x->dc[h] = c;
    }
    x->drive = g1;
}

/* ---- chorus and phaser --------------------------------------------------- */

static inline cho_t cho(float x)
{
#ifdef WT_SMALL
    return whole(x * CHO_ONE);
#else
    return x;
#endif
}
static void chorus(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    const int go = amount(x, X_C, s->p.v[WP_C_ON] ? GC(WP_C_MIX) : 0, &w, &dw);
    const uint32_t at = x->at;
    if (!go) { /* the lines go on being filled, or what was in them long ago is heard first */
        for (int i = 0; i < WT_B; i++) { const uint32_t k = (at + (uint32_t)i) & (CHO - 1); x->cho[0][k] = cho(l[i]); if (WT_SIDES > 1) x->cho[1][k] = cho(r[i]); }
        x->cd[0] = x->cfb[0] = x->cfb[1] = 0;
        return;
    }
    const float t = GC(WP_C_DELAY), mid = (0.0004f + 0.024f * t * t) * s->rate, sway = mid * 0.95f * GC(WP_C_DEPTH), fb = 0.95f * wt_clamp(G(WP_C_FB), -1, 1);
    x->cphase += WT_B * s->per * 0.02f * wt_exp2(GC(WP_C_RATE) * 11);
    x->cphase -= wt_floor(x->cphase);
    for (int h = 0; h < WT_SIDES; h++) {
        float      *q = h ? r : l, m = w, z = x->cfb[h];
        cho_t      *line = x->cho[h];
        const float to = wt_clamp(mid + sway * wt_sin1(x->cphase + (h ? 0.25f : 0)), 1, CHO - WT_B - 4);
        if (x->cd[0] == 0 && !h) x->cd[1] = 0;
        float       d = x->cd[h] > 0 ? x->cd[h] : to;
        const float dd = (to - d) * STEPS;
        for (int i = 0; i < WT_B; i++) {
            const int   k = (int)d;
            const float f = d - (float)k;
            line[(at + (uint32_t)i) & (CHO - 1)] = cho(q[i] + z * fb);
            const float a = line[(at + (uint32_t)(i - k)) & (CHO - 1)], b = line[(at + (uint32_t)(i - k - 1)) & (CHO - 1)];
            z = (a + (b - a) * f) * (1.0f / CHO_ONE);
            q[i] = q[i] * (1 - 0.5f * m) + z * m * 0.85f;
            d += dd; m += dw;
        }
        x->cd[h] = to; x->cfb[h] = z;
    }
}
static void phase(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    if (!amount(x, X_H, s->p.v[WP_H_ON] ? GC(WP_H_MIX) : 0, &w, &dw)) return;
    x->pphase += WT_B * s->per * 0.02f * wt_exp2(GC(WP_H_RATE) * 11);
    x->pphase -= wt_floor(x->pphase);
    for (int h = 0; h < WT_SIDES; h++) {
        float *q = h ? r : l, wet[WT_B], m = 2 * w;
        const float o = GC(WP_H_FREQ) * 10 + 2.5f * GC(WP_H_DEPTH) * wt_sin1(x->pphase + (h ? 0.12f : 0));
        const float g = wt_tan1(wt_min(20 * wt_exp2(wt_clamp(o, 1, 9.8f)) * s->per, 0.45f)), a = (g - 1) * wt_rcp(g + 1), fb = 0.92f * wt_clamp(G(WP_H_FB), -1, 1);
        const float c[2] = { x->pc[h] != 0 ? x->pc[h] : a, x->pfb }, d[2] = { (a - c[0]) * STEPS, (fb - x->pfb) * STEPS };
        for (int i = 0; i < WT_B; i++) wet[i] = q[i];
        wt_phaser(wet, x->ph[h], c, d); /* half of it is the way straight through: at 50 % the notches are deepest */
        for (int i = 0; i < WT_B; i++) { q[i] += (wet[i] - q[i]) * wt_min(m, 1) ; m += 2 * dw; }
        x->pc[h] = a;
        if (h == WT_SIDES - 1) x->pfb = fb;
    }
}

/* ---- equalizer ----------------------------------------------------------- */

static void equal(wt *s, wt_fx *x, float *l, float *r)
{
    (void)r;
    float w, dw;
    if (!amount(x, X_Q, s->p.v[WP_Q_ON] ? 1 : 0, &w, &dw)) return;
    for (int k = 0; k < 2; k++) {
        const float db = wt_clamp(G(k ? WP_Q_HIG : WP_Q_LOG), -240, 240) * w * 0.1f, A = wt_exp2(db * 0.0830482f), root = wt_sqrt(A);
        const float t = wt_tan1(wt_min(20 * wt_exp2(GC(k ? WP_Q_HIF : WP_Q_LOF) * 10) * s->per, 0.45f)), kk = 1.41421356f;
        float       c[6], d[6];
        if (k) { wt_poles(c, t * root, kk); c[3] = A * A; c[4] = kk * (1 - A) * A; c[5] = 1 - A * A; }
        else { wt_poles(c, t * wt_rcp(root), kk); c[3] = 1; c[4] = kk * (A - 1); c[5] = A * A - 1; }
        const int first = x->qc[k][0] == 0;
        for (int i = 0; i < 6; i++) { if (first) x->qc[k][i] = c[i]; d[i] = (c[i] - x->qc[k][i]) * STEPS; }
#ifdef WT_SMALL
        wt_svf(l, x->q[k][0], x->qc[k], d);
#else
        wt_svf2(l, r, x->q[k][0], x->q[k][1], x->qc[k], d);
#endif
        for (int i = 0; i < 6; i++) x->qc[k][i] = c[i];
    }
}

/* ---- echo ---------------------------------------------------------------- */

static void take(const int16_t *line, int n, int now, int d, int age, float *to)
{
    int at = now - d, i = 0;
    if (at < 0) at += n;
    for (; i < WT_B && i < d - age; i++) { to[i] = 0; if (++at == n) at = 0; } /* what is older than the echo is not of it */
    for (; i < WT_B; i++) { to[i] = (float)line[at] * (1.0f / 16384); if (++at == n) at = 0; }
}
#ifdef WT_SMALL
void  wt_borrow(wt *s, int on) { if (!on) s->fx->lent = 0; __sync_synchronize(); s->fx->asked = on; }
void *wt_borrowed(const wt *s) { return s->fx->lent ? s->fx->echo[0] : 0; }
#endif
static void echo(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    const float mix = GC(WP_Y_MIX);
    if (!amount(x, X_Y, s->p.v[WP_Y_ON] && !x->asked ? mix : 0, &w, &dw)) { x->ed = 0; x->efade = 0; __sync_synchronize(); x->lent = x->asked; return; }
    float       sec = s->p.v[WP_Y_SYNC] ? wt_div_beats[wt_clampi(s->p.v[WP_Y_DIV], 0, WT_NDIV - 1)] * 60 * wt_rcp(wt_max(s->base[WP_TEMPO], 1)) : wt_time_s(wt_clampi(s->p.v[WP_Y_TIME], 0, 500));
#ifdef WT_SMALL
    while (sec * s->rate > ECHO - WT_B) sec *= 0.5f; /* longer than there is: half of it is in time as well */
#endif
    const int   n = x->echon, want = wt_clampi((int)(sec * s->rate), WT_B, n - WT_B);
    if (!x->ed) { x->ed = want; x->elow[0] = x->elow[1] = 0; x->eage = 0; }
    if (!x->efade && want != x->ed) { x->ed1 = want; x->efade = 16; } /* the old time goes out as the new one comes in */
    float (*const a)[WT_B] = s->lane[0].w, *const b = s->lane[0].w[2]; /* the voices are done with it */
    for (int h = 0; h < WT_SIDES; h++) {
        take(x->echo[h], n, x->ew, x->ed, x->eage, a[h]);
        if (x->efade) {
            take(x->echo[h], n, x->ew, x->ed1, x->eage, b);
            float g = (float)(16 - x->efade) * (1.0f / 16);
            for (int i = 0; i < WT_B; i++) { a[h][i] += (b[i] - a[h][i]) * g; g += STEPS * (1.0f / 16); }
        }
    }
    if (x->efade && !--x->efade) x->ed = x->ed1;
    const float hz = 300 * wt_exp2(GC(WP_Y_TONE) * 6), lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per)), fb = GC(WP_Y_FB) * 0.98f, wide = GC(WP_Y_WIDE);
    float       z0 = x->elow[0], z1 = x->elow[1];
    int         at = x->ew;
    /* it begins to hear in the middle of a note: gently, or it would say that click over and over */
    float       ear = wt_min((float)x->eage, 128) * (1.0f / 128);
    const float dear = x->eage < 128 ? 1.0f / 128 : 0;
#ifdef WT_SMALL
    (void)r; (void)wide; (void)z1;
    for (int i = 0; i < WT_B; i++) {
        z0 += (a[0][i] - z0) * lp;
        x->echo[0][at] = (int16_t)(int32_t)wt_clamp((l[i] + fb * z0) * ear * 16384, -32767, 32767);
        if (++at == n) at = 0;
        l[i] += z0 * w;
        w += dw; ear += dear;
    }
    x->elow[0] = z0; x->ew = at;
#else
    for (int i = 0; i < WT_B; i++) {
        z0 += (a[0][i] - z0) * lp; z1 += (a[1][i] - z1) * lp;
        const float mid = 0.5f * (l[i] + r[i]) * wide;
        const float p = l[i] * (1 - wide) + mid * 1.4f + fb * (z0 + (z1 - z0) * wide), q = r[i] * (1 - wide) + fb * (z1 + (z0 - z1) * wide);
        x->echo[0][at] = (int16_t)(int32_t)wt_clamp(p * ear * 16384, -32767, 32767); x->echo[1][at] = (int16_t)(int32_t)wt_clamp(q * ear * 16384, -32767, 32767);
        if (++at == n) at = 0;
        l[i] += z0 * w; r[i] += z1 * w;
        w += dw; ear += dear;
    }
    x->elow[0] = z0; x->elow[1] = z1; x->ew = at;
#endif
    if (x->eage < n) x->eage += WT_B;
}

/* ---- room ----------------------------------------------------------------
 *
 * Three things one after another.  The first walls: a few echoes a side, so
 * that there is a room before the tail has grown.  Four all-passes a side,
 * which smear every click into hundreds.  Then eight lines that feed one
 * another through a Hadamard matrix, each with an all-pass of its own, and
 * each getting longer and shorter all the time by a few points: a line that
 * stands still rings at the same tones for as long as it is heard, and that
 * is the metal of a cheap reverb. */

#ifndef WT_SMALL
/* A block of a line that goes round.  Blocks are written where no line ends,
 * and read from anywhere: `to` is only for the one that lies across the end. */
/* Sixteen bits, though there is room for more: the memory outside the chip is
 * what a room waits for, and this is half of it (S3-CAM, 29 Dec 2026).  What a
 * step is worth follows the loudness of the room block by block, or a tail
 * would sink into the steps and break off. */
static inline line_t whole(float x)
{
    int32_t i;
#ifdef __XTENSA__
    __asm__ ("round.s %0, %1, 0\n\tclamps %0, %0, 15" : "=a"(i) : "f"(x));
#else
    i = wt_clampi((int32_t)wt_floor(x + 0.5f), -32768, 32767);
#endif
    return (line_t)i;
}
/* The largest of some numbers, as whole ones: for that the bits serve as well. */
static inline uint32_t tall(uint32_t top, const float *x)
{
    const uint32_t u = ((const wt_bits *)(const void *)x)->u << 1;
    return u > top ? u : top;
}
/* A block of a line that goes round, from anywhere: it lies in two blocks of
 * those that were written, each with a step of its own.
 *     PIECES(line, size, from, z, step) { z[i], i goes on by itself } */
#define PIECES(line, size, from, z, step) \
    for (uint32_t i = 0, end = WT_B - ((from) & (WT_B - 1)), part_ = 0; part_ < 2; part_++, end = WT_B) \
        for (const line_t *z = (line) + (((from) + i) & ((size) - 1)) - i, *once_ = z; once_; once_ = 0) \
            for (const float step = s->rstep[((from) + i) / WT_B & 127]; i < end; i++)
WT_FAST static void smear(const wt *s, float *restrict q, line_t *restrict line, uint32_t at, uint32_t d, float g, float up) /* d >= WT_B */
{
    line_t *restrict o = line + (at & (AP - 1));
    const uint32_t from = at - d;
    PIECES(line, AP, from, z, step) {
        const float y = (float)z[i] * step, u = q[i] + g * y;
        o[i] = whole(u * up);
        q[i] = y - g * u;
    }
}
WT_FAST static void room(wt *s, wt_fx *x, float *l, float *r)
{
    static const int16_t len[FDN] = { 5303, 4759, 4211, 3767, 3257, 2857, 2441, 2089 }, in[FDN] = { 613, 547, 797, 443, 691, 379, 877, 311 };
    static const int16_t dif[APS] = { 159, 211, 563, 411, 173, 229, 541, 389 }, wall[2][WALLS] = { { 89, 487, 1013, 1583, 2203, 367 }, { 131, 577, 919, 1487, 2069, 283 } };
    static const float   wallg[WALLS] = { 0.6f, 0.5f, -0.45f, 0.4f, 0.3f, -0.5f };
    float          w, dw, (*const v)[WT_B] = s->lane[0].w, (*const q)[WT_B] = s->lane[0].w + FDN, (*const e)[WT_B] = s->lane[0].w + FDN + 2;
    const uint32_t at = x->at;
    if (x->rclean) { /* a piece of a line at a time: 90 ms, and no block waits for it */
        const int c = --x->rclean;
        line_t   *z = (c >> 3 < FDN ? x->room[c >> 3] : x->pre) + (c & 7) * (ROOM / 8); /* PRE is as long */
        for (int i = 0; i < ROOM / 8; i++) z[i] = 0;
        if (c < APS + FDN) { z = c < APS ? x->ap[c] : x->in[c - APS]; for (int i = 0; i < AP; i++) z[i] = 0; }
        return;
    }
    if (!amount(x, X_R, s->p.v[WP_R_ON] ? GC(WP_R_MIX) : 0, &w, &dw)) {
        if (x->rsize >= 0) { x->rsize = -1; x->rclean = (FDN + 1) * 8; x->rcut[0] = x->rcut[1] = 0; for (int i = 0; i < FDN; i++) x->rlow[i] = 0; }
        return;
    }
    const int size = wt_clampi(s->p.v[WP_R_SIZE], 0, 1000);
    if (x->rsize < 0) { x->rsize = size; x->rwet = 1; }
    /* another size is another room: this one is left, and then that one entered */
    const float wet0 = x->rwet;
    if (size != x->rsize) { x->rwet = wt_max(0, x->rwet - 0.12f); if (x->rwet == 0) x->rsize = size; } else x->rwet = wt_min(1, x->rwet + 0.06f);
    const float big = 0.25f + 0.75f * (float)x->rsize * 0.001f, khz = s->rate * (1.0f / 44100), scale = big * khz;
    const float dec = GC(WP_R_DECAY), t60 = 0.25f * wt_exp2(dec * 6.4f), hz = 1100 * wt_exp2((1 - GC(WP_R_DAMP)) * 4.0f);
    const float lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per)), per = -9.9658f * wt_rcp(t60) * s->per, hp = 1 - wt_exp2(-9.0647f * 110 * s->per);
    const uint32_t pre = (uint32_t)((float)wt_clampi(s->p.v[WP_R_PRE], 0, 1000) * 0.0001f * s->rate) + WT_B;

    /* in, without the lowest: a bass in a room is mud */
    float c0 = x->rcut[0], c1 = x->rcut[1];
    uint32_t top = 0;
    for (int i = 0; i < WT_B; i++) {
        const float m = 0.5f * (l[i] + r[i]), d = 0.35f * (l[i] - r[i]);
        c0 += (m - c0) * hp;
        q[0][i] = m - c0;
        c1 += (d - c1) * hp;
        q[1][i] = d - c1;
        top = tall(tall(top, &q[0][i]), &q[1][i]);
    }
    x->rcut[0] = c0; x->rcut[1] = c1;
    /* The loudest there is just now lies three bits under the top of a line, and
     * is forgotten slowly: what the short lines still hold may be louder. */
    const wt_bits loud = { .u = top >> 1 };
    s->rhold = wt_max(wt_max(loud.f, s->rhold * 0.93f), 1e-6f);
    const wt_bits b2 = { s->rhold };
    const int     e2 = (int)(b2.u >> 23) - 126;                  /* rhold < 2^e2 */
    const wt_bits up_ = { .i = (127 + 12 - e2) << 23 }, step_ = { .i = (127 - 12 + e2) << 23 };
    const float   up = up_.f;
    s->rstep[at / WT_B & 127] = step_.f;
    line_t *const p1 = x->pre + (at & (PRE - 1));
    for (int i = 0; i < WT_B; i++) p1[i] = whole(q[0][i] * up);
    PIECES(x->pre, PRE, at - (pre - WT_B), z, step) { const float m = (float)z[i] * step, d = q[1][i]; q[0][i] = m + d; q[1][i] = m - d; }
    for (int h = 0; h < 2; h++) {
        for (int i = 0; i < WT_B; i++) e[h][i] = 0;
        for (int k = 0; k < WALLS; k++) { /* out of the lines themselves: what goes in there is smeared already */
            const uint32_t from = at - (uint32_t)wt_max((float)wall[h][k] * scale, WT_B);
            PIECES(x->room[(2 * k + h) & (FDN - 1)], ROOM, from, z, step) e[h][i] += (float)z[i] * (step * wallg[k]);
        }
        for (int k = 0; k < 4; k++) smear(s, q[h], x->ap[h * 4 + k], at, (uint32_t)((float)dif[h * 4 + k] * khz), 0.7f, up);
    }
    x->rphase += WT_B * s->per * 0.13f;
    x->rphase -= wt_floor(x->rphase);
    for (int k = 0; k < FDN; k++) {
        const float  n = wt_clamp((float)len[k] * scale, WT_B + 2 * SWAY, ROOM - WT_B - 2 * SWAY), a = (float)in[k] * scale;
        const float  g = wt_exp2(per * (n + wt_max(a, WT_B)));
        const line_t *line = x->room[k];
        /* each at its own pace: 0.4 .. 0.9 Hz */
        const float to = SWAY * khz * wt_sin1(x->rphase * (float)(3 + (k * 3 & 7) % 5) + (float)k * 0.137f), d0 = x->rmod[k], dd = (to - d0) * STEPS;
        float       z = x->rlow[k], d = n + d0, h = x->rgain[k] > 0 ? x->rgain[k] : g;
        const float dh = (g - h) * STEPS;
        const int   j0 = (int)d;
        const uint32_t from = at - (uint32_t)j0, before = from - 1;
        if ((int)(d + dd * WT_B) == j0 && (int)(d - dd) == j0) {
            /* nearly always: between the same two points all the way */
            float f = d - (float)j0, y1 = (float)line[before & (ROOM - 1)] * s->rstep[before / WT_B & 127];
            PIECES(line, ROOM, from, q0, step) {
                const float y = (float)q0[i] * step;
                z += (y + (y1 - y) * f - z) * lp;
                v[k][i] = z * h;
                y1 = y; f += dd; h += dh;
            }
        } else for (int i = 0; i < WT_B; i++) {
            const int      j = (int)d;
            const float    f = d - (float)j;
            const uint32_t p = at + (uint32_t)i - (uint32_t)j;
            const float    y = (float)line[p & (ROOM - 1)] * s->rstep[p / WT_B & 127];
            z += (y + ((float)line[(p - 1) & (ROOM - 1)] * s->rstep[(p - 1) / WT_B & 127] - y) * f - z) * lp;
            v[k][i] = z * h;
            d += dd; h += dh;
        }
        x->rlow[k] = z; x->rmod[k] = to; x->rgain[k] = g;
    }
    float m = w * wet0;
    const float dm = ((w + dw * WT_B) * x->rwet - m) * STEPS;
    top = 0; /* how loud the lines are, for the block to come: one point in four shows it */
    for (int k = 0; k < FDN; k++) for (int i = k & 3; i < WT_B; i += 4) top = tall(top, &v[k][i]);
    { const wt_bits t = { .u = top >> 1 }; s->rhold = wt_max(s->rhold, t.f); }
    for (int i = 0; i < WT_B; i++) {
        const float a = v[0][i], b = v[1][i], c = v[2][i], d = v[3][i], f0 = v[4][i], f = v[5][i], g = v[6][i], h = v[7][i];
        l[i] = l[i] * (1 - 0.3f * m) + (a - c + f0 - g + e[0][i]) * m * 0.76f; r[i] = r[i] * (1 - 0.3f * m) + (b - d + f - h + e[1][i]) * m * 0.76f;
        const float a1 = a + b, b1 = a - b, c1_ = c + d, d1 = c - d, e1 = f0 + f, f1 = f0 - f, g1 = g + h, h1 = g - h;
        const float a2 = a1 + c1_, c2 = a1 - c1_, b2 = b1 + d1, d2 = b1 - d1, e2 = e1 + g1, g2 = e1 - g1, f2 = f1 + h1, h2 = f1 - h1;
        const float k = 0.35355339f, p = q[0][i], u = q[1][i];
        v[0][i] = (a2 + e2) * k + p; v[4][i] = (a2 - e2) * k + p; v[1][i] = (b2 + f2) * k + u; v[5][i] = (b2 - f2) * k + u;
        v[2][i] = (c2 + g2) * k - p; v[6][i] = (c2 - g2) * k - p; v[3][i] = (d2 + h2) * k - u; v[7][i] = (d2 - h2) * k - u;
        m += dm;
    }
    for (int k = 0; k < FDN; k++) {
        smear(s, v[k], x->in[k], at, (uint32_t)wt_max((float)in[k] * scale, WT_B), 0.6f, up);
        line_t *line = x->room[k] + (at & (ROOM - 1));
        /* while one size gives way to another the lines go down to nothing with it: a step that got into them would come back */
        float       o = wet0 * up;
        const float od = (x->rwet - wet0) * up * STEPS;
        for (int i = 0; i < WT_B; i++) { line[i] = whole(v[k][i] * o); o += od; }
    }
}
#else
/* The same with short lines, one side, and no all-passes among them: a small
 * room in 21 KB instead of 330.  Lines are in 16 bits, 1.0 is 8192. */
static void room(wt *s, wt_fx *x, float *l, float *r)
{
    static const int16_t len[FDN] = { 1007, 907, 811, 719, 641, 557, 467, 401 }, dif[APS] = { 79, 113, 167, 229 }, wall[4] = { 97, 241, 389, 587 };
    static const float   wallg[4] = { 0.7f, -0.55f, 0.5f, 0.4f };
    float          w, dw, (*const v)[WT_B] = s->lane[0].w, *const q = s->lane[0].w[FDN], *const e = s->lane[0].w[FDN + 1];
    const uint32_t at = x->at, here = at & (ROOM - 1);
    int16_t        some[WT_B + 2 * SWAY + 4];
    half_t        *const out = (half_t *)(void *)s->lane[0].w[FDN + 2]; /* four blocks of numbers hold eight of these */
    (void)r;
    if (x->rclean) {
        line_t *z = --x->rclean < FDN ? x->room[x->rclean] : x->pre;
        for (int i = 0; i < ROOM / 2; i++) z[i] = 0;
        if (x->rclean < APS) for (int i = 0; i < AP / 2; i++) x->ap[x->rclean][i] = 0;
        return;
    }
    if (!amount(x, X_R, s->p.v[WP_R_ON] ? GC(WP_R_MIX) : 0, &w, &dw)) {
        if (x->rsize >= 0) { x->rsize = -1; x->rclean = FDN + 1; x->rcut[0] = 0; for (int i = 0; i < FDN; i++) x->rlow[i] = 0; }
        return;
    }
    const int size = wt_clampi(s->p.v[WP_R_SIZE], 0, 1000);
    if (x->rsize < 0) { x->rsize = size; x->rwet = 1; }
    const float wet0 = x->rwet;
    if (size != x->rsize) { x->rwet = wt_max(0, x->rwet - 0.25f); if (x->rwet == 0) x->rsize = size; } else x->rwet = wt_min(1, x->rwet + 0.12f);
    const float scale = 0.25f + 0.75f * (float)x->rsize * 0.001f;
    const float t60 = 0.25f * wt_exp2(GC(WP_R_DECAY) * 6.4f), hz = 1100 * wt_exp2((1 - GC(WP_R_DAMP)) * 4.0f);
    const float lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per)), per = -9.9658f * wt_rcp(t60) * s->per, hp = 1 - wt_exp2(-9.0647f * 110 * s->per);
    const uint32_t pre = (uint32_t)wt_min((float)wt_clampi(s->p.v[WP_R_PRE], 0, 1000) * 0.0001f * s->rate, PRE - WT_B);

    float c0 = x->rcut[0];
    for (int i = 0; i < WT_B; i++) {
        c0 += (l[i] - c0) * hp;
        some[i] = whole((l[i] - c0) * 8192);
        e[i] = 0;
    }
    put(x->pre, here, some);
    get(x->pre, PRE, at - pre, WT_B, some);
    for (int i = 0; i < WT_B; i++) q[i] = (float)some[i];
    x->rcut[0] = c0;
    for (int k = 0; k < APS; k++) { /* every one is longer than a block */
        get(x->ap[k], AP, at - (uint32_t)dif[k], WT_B, some);
        for (int i = 0; i < WT_B; i++) {
            const float z = (float)some[i], u = q[i] + 0.65f * z;
            some[i] = whole(u);
            q[i] = z - 0.65f * u;
        }
        put(x->ap[k], at & (AP - 1), some);
    }
    for (int i = 0; i < WT_B; i++) q[i] *= 1.0f / 8192;
    for (int k = 0; k < 4; k++) {
        const uint32_t from = at - (uint32_t)wt_max((float)wall[k] * scale, WT_B);
        get(x->room[2 * k], ROOM, from, WT_B, some);
        for (int i = 0; i < WT_B; i++) e[i] += (float)some[i] * (wallg[k] * (1.0f / 8192));
    }
    x->rphase += WT_B * s->per * 0.13f;
    x->rphase -= wt_floor(x->rphase);
    for (int k = 0; k < FDN; k++) {
        const float   n = wt_min((float)len[k] * scale, ROOM - SWAY - 2), g = wt_exp2(per * n) * (1.0f / 8192);
        const float   to = SWAY * wt_sin1(x->rphase * (float)(3 + (k * 3 & 7) % 5) + (float)k * 0.137f), d0 = x->rmod[k], dd = (to - d0) * STEPS;
        float         z = x->rlow[k], d = n + d0, h = x->rgain[k] > 0 ? x->rgain[k] : g;
        const float   dh = (g - h) * STEPS;
        const int     far = (int)wt_max(d, n + to) + 1, near = (int)wt_min(d, n + to); /* what the block reads lies between */
        get(x->room[k], ROOM, at - (uint32_t)far, WT_B + far - near, some);
        for (int i = 0; i < WT_B; i++) {
            const int      j = (int)d;
            const float    f = d - (float)j;
            const int16_t *p = some + i + far - j;
            const float    y = (float)p[0];
            z += (y + ((float)p[-1] - y) * f - z) * lp;
            v[k][i] = z * h;
            d += dd; h += dh;
        }
        x->rlow[k] = z; x->rmod[k] = to; x->rgain[k] = g;
    }
    float       m = w * wet0, o = wet0 * 8192;
    const float dm = ((w + dw * WT_B) * x->rwet - m) * STEPS, od = (x->rwet - wet0) * 8192 * STEPS;
    for (int i = 0; i < WT_B; i++) {
        const float a = v[0][i], b = v[1][i], c = v[2][i], d = v[3][i], f0 = v[4][i], f = v[5][i], g = v[6][i], h = v[7][i];
        l[i] = l[i] * (1 - 0.3f * m) + (a - c + f0 - g + e[i]) * m * 0.38f;
        const float a1 = a + b, b1 = a - b, c1 = c + d, d1 = c - d, e1 = f0 + f, f1 = f0 - f, g1 = g + h, h1 = g - h;
        const float a2 = a1 + c1, c2 = a1 - c1, b2 = b1 + d1, d2 = b1 - d1, e2 = e1 + g1, g2 = e1 - g1, f2 = f1 + h1, h2 = f1 - h1;
        const float k = 0.35355339f, p = q[i];
        const float t[FDN] = { (a2 + e2) * k + p, (b2 + f2) * k - p, (c2 + g2) * k + p, (d2 + h2) * k + p, (a2 - e2) * k - p, (b2 - f2) * k - p, (c2 - g2) * k + p, (d2 - h2) * k - p }; /* signs found by trying: others ring more */
        for (int n = 0; n < FDN; n++) out[n * WT_B + i] = whole(t[n] * o);
        m += dm; o += od;
    }
    for (int n = 0; n < FDN; n++) put(x->room[n], here, out + n * WT_B);
}
#endif

/* ---- compressor ---------------------------------------------------------- */

static void press(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw, top = 1e-4f;
    if (!amount(x, X_K, s->p.v[WP_K_ON] ? 1 : 0, &w, &dw)) { x->cgain = 1; x->env = 0; return; }
    for (int i = 0; i < WT_B; i++) top = wt_max(top, wt_max(wt_abs(l[i]), wt_abs(r[i])));
    x->env += (top - x->env) * (top > x->env ? 0.3f : 0.012f); /* 4 ms up, 120 ms down */
    const float amt = GC(WP_K_AMT), low = -1 - 5 * amt, over = wt_max(0, wt_log2(x->env + 1e-4f) - low); /* in octaves of loudness */
    const float to = 1 + (wt_exp2(-0.75f * over - 0.55f * low) - 1) * w, d = (to - x->cgain) * STEPS;
    float       g = x->cgain;
    for (int i = 0; i < WT_B; i++) { l[i] *= g; r[i] *= g; g += d; }
    x->cgain = to;
}

void wt_fx_run(wt *s, float *l, float *r)
{
    wt_fx *x = s->fx;
    drive(s, x, l, r);
    chorus(s, x, l, r);
    phase(s, x, l, r);
    equal(s, x, l, r);
    echo(s, x, l, r);
    room(s, x, l, r);
    press(s, x, l, r);
    x->at += WT_B;
}

/* ---- the curve of a filter, for the screen --------------------------------- */

float wt_filter_gain(int type, float cut, float res, float hz, float rate)
{
    /* the answer to one spike, turned into one frequency of its spectrum would
     * be slow; the formulas of the analogue models are near enough to draw */
    const float w = hz * wt_rcp(cut), k = 2 - 1.95f * res;
    float       re = 1 - w * w, im = k * w, n = wt_rcp(re * re + im * im + 1e-6f), a = 1;
    switch (type) {
    case WF_LP12: a = n; break;
    case WF_BP12: a = im * im * n; break;
    case WF_HP12: a = w * w * w * w * n; break;
    case WF_NOTCH: a = re * re * n; break;
    case WF_PEAK: { const float q = 1.2f - 0.9f * res, i2 = q * w, up = q * w * (1 + res * 5); a = (re * re + up * up) * wt_rcp(re * re + i2 * i2 + 1e-6f); break; }
    case WF_LP24: case WF_LADDER: case WF_HP24: {
        const float i1 = 1.848f * w, i2 = (1.848f - 1.80f * res) * w, m = wt_rcp((re * re + i1 * i1) * (re * re + i2 * i2) + 1e-6f), w4 = w * w * w * w;
        a = type == WF_HP24 ? w4 * w4 * m : m;
        break;
    }
    case WF_BP24: { const float i2 = (2 - 1.8f * res) * w, m = i2 * i2 * wt_rcp(re * re + i2 * i2 + 1e-6f); a = m * m; break; }
    case WF_COMBP: case WF_COMBM: {
        const float fb = (type == WF_COMBP ? 0.99f : -0.99f) * res * 0.8f, co = wt_sin1(w + 0.25f), g = 1 - 0.75f * res * res;
        a = g * g * wt_rcp(1 + fb * fb - 2 * fb * co);
        break;
    }
    case WF_PHASER: { /* the angle of six first-order all-passes */
        const float t = w * wt_rcp(1 + w) * 0.5f; /* near atan(w)/pi */
        const float co = wt_sin1(6 * t + 0.25f);
        a = 0.5f * (1 + co) * wt_rcp(1 + res * res * 0.8f - 2 * res * 0.9f * co + 1e-3f) * (1 - 0.5f * res);
        break;
    }
    default: { /* vowel: hz over the three */
        const float p = wt_clamp(wt_log2(cut * (1.0f / 20)) * 0.1f, 0, 1) * 3.999f, u = p - (float)(int)p;
        const int   v = (int)p;
        a = 0;
        for (int j = 0; j < 3; j++) {
            const float f = 100 * wt_exp2(wt_formant[v][j] + (wt_formant[v + 1][j] - wt_formant[v][j]) * u), x = hz * wt_rcp(f), kk = 0.45f - 0.40f * res;
            const float r2 = 1 - x * x, i2 = kk * x;
            a += kk * 0.8f * x * x * wt_rcp(r2 * r2 + i2 * i2 + 1e-6f);
        }
    }
    }
    (void)rate;
    return wt_sqrt(a);
}
