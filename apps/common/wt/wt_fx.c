/*
 * wt - what comes after the voices: drive, chorus, phaser, equalizer, echo,
 * room, compressor, in this order.
 *
 * The long lines lie in slow memory and are read and written a block at a
 * time; whatever is worked on sample by sample is in fast memory or short.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "wt_osc.h"

#define STEPS (1.0f / WT_B)
#define G(id) (s->base[id] + s->gm[id])
#define GC(id) wt_clamp(G(id), 0, 1)

#define CHO 2048
#define ROOM 4096
#define PRE 8192
#define FDN 8
#define AP 512

struct wt_fx {
    /* lines: in slow memory behind this */
    float   *cho[2], *room[FDN], *pre, *ap[4];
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
    int      ed, ed1, efade, eage;               /* eage: how much of the line has been written since it was switched on */
    float    elow[2], efb;
    int      rsize, rclean;                       /* rclean: lines still to be emptied after it was switched off */
    float    rlow[FDN], rg[FDN], rwet;
    float    env, cgain;
};
enum { X_D, X_C, X_H, X_Q, X_Y, X_R, X_K };

static int echo_len(uint32_t rate) { return (int)(rate * 2) & ~(WT_B - 1); }
uint32_t wt_fx_size(uint32_t rate)
{
    const uint32_t n = (uint32_t)sizeof(struct wt_fx) + 2 * CHO * 4 + FDN * ROOM * 4 + PRE * 4 + 4 * AP * 4 + 2u * 2u * (uint32_t)echo_len(rate) + 64;
    return n > sizeof(wt_work) ? n : (uint32_t)sizeof(wt_work);
}
void wt_fx_init(wt *s, void *mem)
{
    uint8_t *m = mem;
    const uint32_t n = wt_fx_size((uint32_t)s->rate);
    for (uint32_t i = 0; i < n; i++) m[i] = 0;
    wt_fx *x = mem;
    m += (sizeof *x + 15) & ~(size_t)15;
#define LINE(p, len) do { (p) = (void *)m; m += (len) * sizeof *(p); } while (0)
    LINE(x->cho[0], CHO); LINE(x->cho[1], CHO);
    for (int i = 0; i < FDN; i++) LINE(x->room[i], ROOM);
    LINE(x->pre, PRE);
    for (int i = 0; i < 4; i++) LINE(x->ap[i], AP);
    x->echon = echo_len((uint32_t)s->rate);
    LINE(x->echo[0], x->echon); LINE(x->echo[1], x->echon);
#undef LINE
    x->cgain = 1; x->rsize = -1;
    s->fx = x;
}
/* the amount of an effect moves over a hundredth of a second when it is switched */
static int amount(wt_fx *x, int k, float to, float *from, float *step)
{
    const float a = x->on[k], b = to > a ? wt_min(to, a + 0.15f) : wt_max(to, a - 0.15f);
    if (a == 0 && b == 0) return 0;
    *from = a; *step = (b - a) * STEPS;
    x->on[k] = b;
    return 1;
}

/* ---- drive, at twice the rate -------------------------------------------- */

static inline float pass(float *z, float c, float x) { const float y = c * (x - z[1]) + z[0]; z[0] = x; z[1] = y; return y; }
/* halves of an eighth-order half-band filter: z of eight */
static inline void twice(float *z, float x, float *a, float *b)
{
    *a = pass(z + 2, 0.5453536511f, pass(z, 0.0798664262f, x));
    *b = pass(z + 6, 0.8344118915f, pass(z + 4, 0.2838293449f, x));
}
static inline float half(float *z, float a, float b) /* a is the earlier of the two */
{
    const float y = pass(z + 6, 0.8344118915f, pass(z + 4, 0.2838293449f, a));
    return 0.5f * (y + pass(z + 2, 0.5453536511f, pass(z, 0.0798664262f, b)));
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
static void drive(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    if (!amount(x, X_D, s->p.v[WP_D_ON] ? GC(WP_D_MIX) : 0, &w, &dw)) return;
    const int   type = wt_clampi(s->p.v[WP_D_TYPE], 0, 4);
    const float d = GC(WP_D_DRIVE), g1 = 1 + d * d * 30, dg = ((x->drive > 0 ? g1 - x->drive : 0)) * STEPS, g0 = x->drive > 0 ? x->drive : g1;
    const float level = type == WD_FOLD ? 0.7f : wt_rcp(1 + d * 0.8f), hz = 400 * wt_exp2(GC(WP_D_TONE) * 5.6f), lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per));
    for (int h = 0; h < 2; h++) {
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
            if (h) x->crushp = p;
        } else for (int i = 0; i < WT_B; i++) {
            float a, b;
            twice(x->up[h], q[i] * g, &a, &b);
            const float y = half(x->down[h], shape(type, a), shape(type, b)) * level;
            c += (y - c) * 0.0007f; /* 5 Hz: a lopsided curve moves the middle */
            z += (y - c - z) * lp;
            q[i] += (z - q[i]) * m;
            g += dg; m += dw;
        }
        x->tone[h] = z; x->dc[h] = c;
    }
    x->drive = g1;
}

/* ---- chorus and phaser --------------------------------------------------- */

static void chorus(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    const int go = amount(x, X_C, s->p.v[WP_C_ON] ? GC(WP_C_MIX) : 0, &w, &dw);
    const uint32_t at = x->at;
    if (!go) { /* the lines go on being filled, or what was in them long ago is heard first */
        for (int i = 0; i < WT_B; i++) { const uint32_t k = (at + (uint32_t)i) & (CHO - 1); x->cho[0][k] = l[i]; x->cho[1][k] = r[i]; }
        x->cd[0] = x->cfb[0] = x->cfb[1] = 0;
        return;
    }
    const float t = GC(WP_C_DELAY), mid = (0.0004f + 0.024f * t * t) * s->rate, sway = mid * 0.95f * GC(WP_C_DEPTH), fb = 0.95f * wt_clamp(G(WP_C_FB), -1, 1);
    x->cphase += WT_B * s->per * 0.02f * wt_exp2(GC(WP_C_RATE) * 11);
    x->cphase -= wt_floor(x->cphase);
    for (int h = 0; h < 2; h++) {
        float      *q = h ? r : l, *line = x->cho[h], m = w, z = x->cfb[h];
        const float to = wt_clamp(mid + sway * wt_sin1(x->cphase + (h ? 0.25f : 0)), 1, CHO - WT_B - 4);
        if (x->cd[0] == 0 && !h) x->cd[1] = 0;
        float       d = x->cd[h] > 0 ? x->cd[h] : to;
        const float dd = (to - d) * STEPS;
        for (int i = 0; i < WT_B; i++) {
            const int   k = (int)d;
            const float f = d - (float)k;
            line[(at + (uint32_t)i) & (CHO - 1)] = q[i] + z * fb;
            const float a = line[(at + (uint32_t)(i - k)) & (CHO - 1)], b = line[(at + (uint32_t)(i - k - 1)) & (CHO - 1)];
            z = a + (b - a) * f;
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
    for (int h = 0; h < 2; h++) {
        float *q = h ? r : l, wet[WT_B], m = 2 * w;
        const float o = GC(WP_H_FREQ) * 10 + 2.5f * GC(WP_H_DEPTH) * wt_sin1(x->pphase + (h ? 0.12f : 0));
        const float g = wt_tan1(wt_min(20 * wt_exp2(wt_clamp(o, 1, 9.8f)) * s->per, 0.45f)), a = (g - 1) * wt_rcp(g + 1), fb = 0.92f * wt_clamp(G(WP_H_FB), -1, 1);
        const float c[2] = { x->pc[h] != 0 ? x->pc[h] : a, x->pfb }, d[2] = { (a - c[0]) * STEPS, (fb - x->pfb) * STEPS };
        for (int i = 0; i < WT_B; i++) wet[i] = q[i];
        wt_phaser(wet, x->ph[h], c, d); /* half of it is the way straight through: at 50 % the notches are deepest */
        for (int i = 0; i < WT_B; i++) { q[i] += (wet[i] - q[i]) * wt_min(m, 1) ; m += 2 * dw; }
        x->pc[h] = a;
        if (h) x->pfb = fb;
    }
}

/* ---- equalizer ----------------------------------------------------------- */

static void equal(wt *s, wt_fx *x, float *l, float *r)
{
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
        wt_svf(l, x->q[k][0], x->qc[k], d); wt_svf(r, x->q[k][1], x->qc[k], d);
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
static void echo(wt *s, wt_fx *x, float *l, float *r)
{
    float w, dw;
    const float mix = GC(WP_Y_MIX);
    if (!amount(x, X_Y, s->p.v[WP_Y_ON] ? mix : 0, &w, &dw)) { x->ed = 0; x->efade = 0; return; }
    const float sec = s->p.v[WP_Y_SYNC] ? wt_div_beats[wt_clampi(s->p.v[WP_Y_DIV], 0, WT_NDIV - 1)] * 60 * wt_rcp(wt_max(s->base[WP_TEMPO], 1)) : wt_time_s(wt_clampi(s->p.v[WP_Y_TIME], 0, 500));
    const int   n = x->echon, want = wt_clampi((int)(sec * s->rate), WT_B, n - WT_B);
    if (!x->ed) { x->ed = want; x->elow[0] = x->elow[1] = 0; x->eage = 0; }
    if (!x->efade && want != x->ed) { x->ed1 = want; x->efade = 16; } /* the old time goes out as the new one comes in */
    float (*const a)[WT_B] = s->lane[0].w, *const b = s->lane[0].w[2]; /* the voices are done with it */
    for (int h = 0; h < 2; h++) {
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
    for (int i = 0; i < WT_B; i++) {
        z0 += (a[0][i] - z0) * lp; z1 += (a[1][i] - z1) * lp;
        const float mid = 0.5f * (l[i] + r[i]) * wide;
        const float p = l[i] * (1 - wide) + mid * 1.4f + fb * (z0 + (z1 - z0) * wide), q = r[i] * (1 - wide) + fb * (z1 + (z0 - z1) * wide);
        x->echo[0][at] = (int16_t)(int32_t)wt_clamp(p * 16384, -32767, 32767); x->echo[1][at] = (int16_t)(int32_t)wt_clamp(q * 16384, -32767, 32767);
        if (++at == n) at = 0;
        l[i] += z0 * w; r[i] += z1 * w;
        w += dw;
    }
    x->elow[0] = z0; x->elow[1] = z1; x->ew = at;
    if (x->eage < n) x->eage += WT_B;
}

/* ---- room: eight lines that feed one another (a Hadamard matrix) --------- */

static void room(wt *s, wt_fx *x, float *l, float *r)
{
    static const int16_t len[FDN] = { 3989, 3643, 3203, 2857, 2473, 2111, 1709, 1381 }, dif[4] = { 142, 379, 107, 277 };
    float          w, dw, (*const v)[WT_B] = s->lane[0].w, (*const in)[WT_B] = s->lane[0].w + FDN;
    const uint32_t at = x->at;
    if (x->rclean) { /* a quarter of a line at a time: 45 ms, and no block waits for it */
        float *q = x->room[(x->rclean - 1) >> 2] + ((x->rclean - 1) & 3) * (ROOM / 4);
        for (int i = 0; i < ROOM / 4; i++) q[i] = 0;
        x->rclean--;
        return;
    }
    if (!amount(x, X_R, s->p.v[WP_R_ON] ? GC(WP_R_MIX) : 0, &w, &dw)) {
        if (x->rsize >= 0) { x->rsize = -1; x->rclean = FDN * 4; for (int i = 0; i < FDN; i++) x->rlow[i] = 0; }
        return;
    }
    const int size = wt_clampi(s->p.v[WP_R_SIZE], 0, 1000);
    if (x->rsize < 0) { x->rsize = size; x->rwet = 1; }
    /* another size is another room: this one is left, and then that one entered */
    const float wet0 = x->rwet;
    if (size != x->rsize) { x->rwet = wt_max(0, x->rwet - 0.12f); if (x->rwet == 0) x->rsize = size; } else x->rwet = wt_min(1, x->rwet + 0.06f);
    const float scale = (0.25f + 0.75f * (float)x->rsize * 0.001f) * s->rate * (1.0f / 44100), dec = GC(WP_R_DECAY), t60 = 0.25f * wt_exp2(dec * 6.4f), hz = 700 * wt_exp2((1 - GC(WP_R_DAMP)) * 4.6f);
    const float lp = wt_min(1, 1 - wt_exp2(-9.0647f * hz * s->per)), per = -9.9658f * wt_rcp(t60) * s->per;
    const uint32_t pre = (uint32_t)((float)wt_clampi(s->p.v[WP_R_PRE], 0, 1000) * 0.0001f * s->rate) + WT_B;

    /* in: later by a little, then smeared by all-passes */
    for (int i = 0; i < WT_B; i++) x->pre[(at + (uint32_t)i) & (PRE - 1)] = 0.5f * (l[i] + r[i]);
    for (int i = 0; i < WT_B; i++) { in[0][i] = x->pre[(at + (uint32_t)i - (pre - WT_B)) & (PRE - 1)]; in[1][i] = in[0][i] * 0.8f + 0.1f * (l[i] - r[i]); }
    for (int k = 0; k < 4; k++) {
        float *q = in[k >> 1], *line = x->ap[k];
        for (int i = 0; i < WT_B; i++) {
            const float d = line[(at + (uint32_t)i - (uint32_t)dif[k]) & (AP - 1)], u = q[i] + 0.62f * d;
            line[(at + (uint32_t)i) & (AP - 1)] = u;
            q[i] = d - 0.62f * u;
        }
    }
    for (int k = 0; k < FDN; k++) {
        const float    n = wt_clamp((float)len[k] * scale, WT_B + 1, ROOM - 1), g = wt_exp2(per * n);
        const uint32_t from = at - (uint32_t)n;
        const float   *line = x->room[k];
        float          z = x->rlow[k];
        for (int i = 0; i < WT_B; i++) { z += (line[(from + (uint32_t)i) & (ROOM - 1)] - z) * lp; v[k][i] = z * g; }
        x->rlow[k] = z;
    }
    float m = w * wet0;
    const float dm = ((w + dw * WT_B) * x->rwet - m) * STEPS;
    for (int i = 0; i < WT_B; i++) {
        const float a = v[0][i], b = v[1][i], c = v[2][i], d = v[3][i], e = v[4][i], f = v[5][i], g = v[6][i], h = v[7][i];
        l[i] = l[i] * (1 - 0.3f * m) + (a - c + e - g) * m * 0.9f; r[i] = r[i] * (1 - 0.3f * m) + (b - d + f - h) * m * 0.9f;
        const float a1 = a + b, b1 = a - b, c1 = c + d, d1 = c - d, e1 = e + f, f1 = e - f, g1 = g + h, h1 = g - h;
        const float a2 = a1 + c1, c2 = a1 - c1, b2 = b1 + d1, d2 = b1 - d1, e2 = e1 + g1, g2 = e1 - g1, f2 = f1 + h1, h2 = f1 - h1;
        const float k = 0.35355339f, p = in[0][i], q = in[1][i];
        v[0][i] = (a2 + e2) * k + p; v[4][i] = (a2 - e2) * k + p; v[1][i] = (b2 + f2) * k + q; v[5][i] = (b2 - f2) * k + q;
        v[2][i] = (c2 + g2) * k - p; v[6][i] = (c2 - g2) * k - p; v[3][i] = (d2 + h2) * k - q; v[7][i] = (d2 - h2) * k - q;
        m += dm;
    }
    for (int k = 0; k < FDN; k++) { float *line = x->room[k]; for (int i = 0; i < WT_B; i++) line[(at + (uint32_t)i) & (ROOM - 1)] = v[k][i]; }
}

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
