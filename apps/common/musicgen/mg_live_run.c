/* MUSICGEN - the part of mg_live.c that runs every block, and so in fast memory.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_live_i.h"

/* ---- tones --------------------------------------------------------------- */

static float loud(const mg_live *l, float v)
{
    const int k = (int)v;
    return l->db[k] + (l->db[k + 1] - l->db[k]) * (v - (float)k);
}

/* on to the segment that holds the moment a; 0: the tone is over */
static inline int seek(ltone *t, float a)
{
    while (a >= (float)t->t1) {
        if (!t->left) return 0;
        t->t0 = t->t1; t->f0 = t->f1; t->l0 = t->l1; t->r0 = t->r1;
        t->t1 += t->p[0] * 16; t->f1 += (float)((int8_t)t->p[1] * 5); SIDES(t->l1, t->r1, t->p[2], t->p[3]);
        t->p += 4; t->left--;
    }
    return 1;
}

static void osc(const float *sn, float *a, uint32_t *phase, uint32_t d, float x, float dx, int n)
{
    uint32_t ph = *phase;
    dx *= 4;
    for (int i = 0; i < n; i += 4, a += 4) { /* the level stands still for four samples */
        const float p0 = sn[(ph + d) >> SH], p1 = sn[(ph + 2 * d) >> SH], p2 = sn[(ph + 3 * d) >> SH];
        ph += 4 * d;
        a[0] += p0 * x; a[1] += p1 * x; a[2] += p2 * x; a[3] += sn[ph >> SH] * x;
        x += dx;
    }
    *phase = ph;
}

/* the same for two sides, which differ in phase and level but not in pitch */
static void osc2(const float *sn, float *a, float *b, uint32_t *phase, uint32_t off, uint32_t d, float l, float dl, float r, float dr, int n)
{
    uint32_t ph = *phase;
    dl *= 4; dr *= 4;
    for (int i = 0; i < n; i += 4, a += 4, b += 4) {
        const uint32_t p0 = ph + d, p1 = p0 + d, p2 = p1 + d, p3 = p2 + d;
        a[0] += sn[p0 >> SH] * l; a[1] += sn[p1 >> SH] * l; a[2] += sn[p2 >> SH] * l; a[3] += sn[p3 >> SH] * l;
        b[0] += sn[(p0 + off) >> SH] * r; b[1] += sn[(p1 + off) >> SH] * r; b[2] += sn[(p2 + off) >> SH] * r; b[3] += sn[(p3 + off) >> SH] * r;
        ph = p3; l += dl; r += dr;
    }
    *phase = ph;
}

/* room for a tone this loud, taken from the quietest there is */
static int room(mg_live *l, float loudness)
{
    int     from = -1, at = -1;
    if (l->free >= 0) return 1;
    for (int i = 0; i < MGL_READERS; i++) {
        const reader *r = &l->r[i];
        if (!r->on) continue;
        for (int q = r->head, last = -1; q >= 0; last = q, q = l->tone[q].next) {
            const ltone *t = &l->tone[q];
            const float  x = l->db[(int)maxf(maxf(t->l0, t->l1), maxf(t->r0, t->r1))] * r->weight;
            if (x < loudness) { loudness = x; from = i; at = last; }
        }
    }
    if (from < 0) return 0;
    int16_t      *p = at < 0 ? &l->r[from].head : &l->tone[at].next;
    const int16_t q = *p;
    *p = l->tone[q].next; l->tone[q].next = -1; l->free = q; l->nt--;
    return 1;
}

int mg_live_tones(mg_live *l, int i, float pitch, float gain, float *o, float *o2)
{
    reader   *r = &l->r[i];
    const int out = l->now - r->st;
    if (!r->on) return 0;
    if (out < 0) return 1; /* not begun */
    r->w0 = r->w1; r->w1 = maxf(0, minf(1, r->w1 + r->dw));
    if (out >= r->len || (r->dw < 0 && r->w0 <= 0)) { mg_live_close(l, i); return 0; }
    /* a turn is two steps; in the sound's own time a step is this long */
    const float step = STEP * r->rate, pos = r->from + (float)out * r->rate, late = pos + step * 1.5f;
    while (r->left && (float)(r16(r->tone + 4) * 16) < late) { /* tones that begin now */
        const uint8_t *p = r->tone;
        const int      m = r16(p), first = p[8] > p[9] ? p[8] : p[9], then = m < 2 ? 0 : p[12] > p[13] ? p[12] : p[13];
        r->left--; r->tone += 10 + 4 * (m - 1);
        if (!room(l, l->db[then > first ? then : first] * r->weight)) continue;
        ltone *t = &l->tone[l->free];
        t->t0 = t->t1 = r16(p + 4) * 16;
        t->left = m - 1; t->ph = (uint32_t)p[2] * 16777216u + 0x40000000u; t->dph = (uint32_t)p[3] * 16777216u;
        t->f0 = t->f1 = (float)r16(p + 6); SIDES(t->l1, t->r1, p[8], p[9]); t->l0 = t->l1; t->r0 = t->r1; t->p = p + 10;
        if (!seek(t, maxf(pos, (float)t->t0))) continue;
        const int16_t q = l->free;
        l->free = t->next; t->next = r->head; r->head = q; l->nt++;
    }
    const float g0 = gain * bend(r->w0), dg = (gain * bend(r->w1) - g0) * .5f, k = pitch * (20.0f / SR), inv = mgf_rcp(r->mv);
    for (int16_t *at = &r->head; *at >= 0;) {
        ltone *t = &l->tone[*at];
        int    alive = 1;
        for (int h = 0, m; h < 2 && alive; h += m) {
            const float a = pos + step * (float)h, g = g0 + dg * (float)h;
            m = 1;
            if (a + step * .5f < (float)t->t0) continue; /* begins with the next step */
            if (!seek(t, a)) { alive = 0; break; }
            if (!h && a >= (float)t->t0 && a + 2 * step <= (float)t->t1) m = 2; /* nothing happens to it in between: both steps at once */
            const float len = step * (float)m, rc = mgf_rcp((float)(t->t1 - t->t0)), u = maxf(0, (a - (float)t->t0) * rc), w = minf(1, (a + len - (float)t->t0) * rc), g1 = g + dg * (float)m;
            const float is = m == 1 ? 1.0f / STEP : .5f / STEP;
            const float f = k * mgf_exp2((t->f0 + (t->f1 - t->f0) * (u + w) * .5f) * (1.0f / 6000));
            const float fs = f * inv, el = dull_l(fs * fs);
            float x = loud(l, t->l0 + (t->l1 - t->l0) * u) * g * el, y = loud(l, t->l0 + (t->l1 - t->l0) * w) * g1 * el;
#if OUTS == 1
            const float xr = x, yr = y;
#else
            const float er = dull_r(fs * fs), xr = loud(l, t->r0 + (t->r1 - t->r0) * u) * g * er, yr = loud(l, t->r0 + (t->r1 - t->r0) * w) * g1 * er;
#endif
            const uint32_t d = (uint32_t)(minf(.49f, f) * 4294967296.0f);
            if (f < .49f && x + y + xr + yr > 4e-6f && o2) osc2(l->sn, o + h * STEP, o2 + h * STEP, &t->ph, t->dph, d, x, (y - x) * is, xr, (yr - xr) * is, STEP * m);
            else if (f < .49f && x + y + xr + yr > 4e-6f) { if (OUTS > 1) { x = mgf_sqrt((x * x + xr * xr) * .5f); y = mgf_sqrt((y * y + yr * yr) * .5f); } osc(l->sn, o + h * STEP, &t->ph, d, x, (y - x) * is, STEP * m); }
            else t->ph += d * (uint32_t)(STEP * m);
        }
        if (alive) at = &t->next;
        else { const int16_t q = *at; *at = t->next; t->next = l->free; l->free = q; l->nt--; }
    }
    return 1;
}

/* ---- noise --------------------------------------------------------------- */

static void fft(mg_live *l) /* 256, inverse, in place */
{
    enum { N = 256 };
    float *re = l->re, *im = l->im;
    for (int i = 1, j = 0; i < N; i++) {
        int b = N >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j ^= b;
        if (i < j) { const float a = re[i], c = im[i]; re[i] = re[j]; im[i] = im[j]; re[j] = a; im[j] = c; }
    }
    for (int i = 0; i < N; i += 4) { /* the first two rounds have no multiplications */
        const float a = re[i] + re[i + 1], b = re[i] - re[i + 1], c = re[i + 2] + re[i + 3], d = re[i + 2] - re[i + 3];
        const float e = im[i] + im[i + 1], f = im[i] - im[i + 1], g = im[i + 2] + im[i + 3], h = im[i + 2] - im[i + 3];
        re[i] = a + c; re[i + 2] = a - c; im[i] = e + g; im[i + 2] = e - g;
        re[i + 1] = b - h; re[i + 3] = b + h; im[i + 1] = f + d; im[i + 3] = f - d;
    }
    for (int len = 8; len <= N; len <<= 1) {
        const int h = len >> 1, st = NSIN / len;
        for (int k = 0; k < h; k++) {
            const float s = l->sn[k * st], c = l->sn[k * st + NSIN / 4];
            for (int p = k; p < N; p += len) {
                const int   q = p + h;
                const float x = re[q] * c - im[q] * s, y = re[q] * s + im[q] * c, a = re[p], b = im[p];
                re[q] = a - x; im[q] = b - y; re[p] = a + x; im[p] = b + y;
            }
        }
    }
}

static inline float root(const mg_live *l, float v) { return v < 1 ? 0 : 50 * loud(l, v); }

/* A sound played higher takes its noise along: what sounds at f was at f / mv,
 * maybe in the other tier, whose lines are four times as far apart. */
static void moved(const mg_live *l, const reader *r, int k, float f, float *w, float *v)
{
    static const float el[2] = { .0535001f, .5693033f }, len[2] = { .5158032f, 1.1224786f };
    f *= mgf_rcp(r->mv);
    *w = *v = 0;
    if (f > SR / 2) return;
    const int   s = f >= 620, n = l->t[s].nb, at = s ? l->t[0].nb : 0;
    if (!n) return;
    const float x = maxf(0, minf((float)n - 1.001f, (mgf_log2(1 + .00437f * f) * .30103f - el[s]) / len[s] * (float)n - .5f)), g = mgf_sqrt(mgf_rcp(r->mv)) * (s == k ? 1 : s ? 2 : .5f);
    const int   i = (int)x;
    const float u = x - (float)i;
    *w = (r->pl[at + i] + (r->pl[at + i + 1] - r->pl[at + i]) * u) * g; *v = (r->pr[at + i] + (r->pr[at + i + 1] - r->pr[at + i]) * u) * g;
}

/* One frame of the noise of all readers.  Of every band the table holds how
 * loud it is on the left, on the right, and how much the sides have in common:
 * a sound in the middle must stay in the middle.
 * A frame reaches half its length back.  The noise of a stroke must not be
 * heard before the stroke, so sounds that have just begun (`st`: when) are
 * made on their own, and what lies before is cut off. */
static inline int fresh(const reader *r, int c, int N) { return r->on && r->sharp && c >= r->st && c - r->st < N / 2; }
static void part(mg_live *l, int k, int st, float *er, float *ed, float *es)
{
    ltier    *t = &l->t[k];
    const int c = t->next, N = t->n, own = st >= 0;
    float     ll[NB] = { 0 }, rr[NB] = { 0 }, lr[NB] = { 0 };
    int       any = 0;
    for (int i = 0; i < MGL_READERS; i++) {
        reader *r = &l->r[i];
        if (!r->on || (fresh(r, c, N) ? r->st != st : own)) continue;
        const int a = c - r->st;
        if (a < 0 || a >= r->len) { r->lev[k] = 0; continue; }
        const float x = (r->from + (float)a * r->rate) / (float)t->hop, e = bend(r->w1), gl = e * r->gl[k], gr = e * r->gr[k], g = gl + gr;
        const int same = r->mv > .97f && r->mv < 1.03f, own0 = k ? l->t[0].nb : 0;
        const float inv = mgf_rcp(r->mv) * (1.0f / SR);
        float sum = 0;
        band *q = &r->b[own0];
        for (int j = 0; j < t->nb; j++, q++) {
            while (q->left && x > (float)q->t1) { q->t0 = q->t1; q->l0 = q->l1; q->t1 = (uint16_t)(q->t1 + q->p[0]); q->r0 = q->r1; SIDES(q->l1, q->r1, q->p[1], q->p[2]); q->p += 3; q->left--; }
            const float u = q->t1 > q->t0 ? (x - (float)q->t0) / (float)(q->t1 - q->t0) : 1;
            const int   off = x > (float)q->t1 || !(q->l0 | q->l1 | q->r0 | q->r1);
            r->pl[own0 + j] = off ? 0 : root(l, (float)q->l0 + (float)(q->l1 - q->l0) * u); r->pr[own0 + j] = OUTS == 1 ? r->pl[own0 + j] : off ? 0 : root(l, (float)q->r0 + (float)(q->r1 - q->r0) * u);
        }
        q = &r->b[own0];
        for (int j = 0; j < t->nb; j++, q++) {
            float w = r->pl[own0 + j], v = r->pr[own0 + j];
            if (!same) moved(l, r, k, t->fc[j], &w, &v);
            if (w + v <= 0) continue;
            if (same) { w *= t->dl[j]; v *= OUTS > 1 ? t->dr[j] : t->dl[j]; }
            else { float f = t->fc[j] * inv, a; f *= f; a = dull_l(f); w *= a; if (OUTS > 1) a = dull_r(f); v *= a; }
            float both = w * v; /* what the sides share, were they alike */
            w *= w; v *= v;
            if (r->ifc > 0) { float f = t->fc[j] * r->ifc; f *= f; f = mgf_rcp(1 + f * f); w *= f; v *= f; both *= f; }
            (void)both;
            if (OUTS == 1) ll[j] += w * (gl * gl + gr * gr + 2 * gl * gr * ((float)q->co * (1.0f / 255))); /* the sum of the sides */
            else { ll[j] += w * gl * gl; rr[j] += v * gr * gr; lr[j] += both * gl * gr * ((float)q->co * (1.0f / 255)); }
            sum += (w + v) * .5f * t->cnt[j];
        }
        r->lev[k] = sum * 4 * t->gain * t->gain;
        sum *= t->gain * t->gain * g * g;
        *es += sum; *er += sum * r->rev * r->rev; *ed += sum * r->dly * r->dly;
        any |= sum > 0;
    }
    if (!any) return;
    enum { M = 256 };
    for (int i = 0; i < M; i++) l->re[i] = l->im[i] = 0;
    for (int i = t->lo; i <= t->hi; i++) {
        const int   a = t->ia[i], b = t->ib[i];
#if OUTS == 1
        const float x = mgf_sqrt(ll[a] + (ll[b] - ll[a]) * t->w[i]);
        l->rnd = l->rnd * 1664525u + 1013904223u;
        const int   p = l->rnd >> SH;
        l->re[i] = l->re[M - i] = l->sn[(p + NSIN / 4) & (NSIN - 1)] * x; l->im[i] = l->sn[p] * x; l->im[M - i] = -l->im[i];
#else
        const float w = t->w[i], x = mgf_sqrt(ll[a] + (ll[b] - ll[a]) * w + 4e-12f), y = (lr[a] + (lr[b] - lr[a]) * w) * mgf_rcp(x), z = mgf_sqrt(maxf(0, rr[a] + (rr[b] - rr[a]) * w - y * y)); /* right = what it shares with the left, y, and its own, z */
        l->rnd = l->rnd * 1664525u + 1013904223u;
        const int   p = l->rnd >> SH, q = l->rnd >> 10 & (NSIN - 1);
        const float c0 = l->sn[(p + NSIN / 4) & (NSIN - 1)], s0 = l->sn[p];
        const float xr = c0 * x, xi = s0 * x, yr = c0 * y + l->sn[(q + NSIN / 4) & (NSIN - 1)] * z, yi = s0 * y + l->sn[q] * z;
        l->re[i] = xr - yi; l->im[i] = xi + yr; l->re[M - i] = xr + yi; l->im[M - i] = yr - xi;
#endif
    }
    fft(l);
    const int at = c - N / 2 - l->now, lo = own && st > l->now ? st - l->now : 0;
    float    *o0 = l->o[0] + at, *o1 = l->o[OUTS - 1] + at;
    if (k) for (int i = at < lo ? lo - at : 0; i < N; i++) { const float w = l->sn[i * (NSIN / 2 / 256)] * t->gain; o0[i] += l->re[i] * w; if (OUTS > 1) o1[i] += l->im[i] * w; }
    else for (int i = 0; i < M; i++) { /* nothing above 620 Hz: every fourth sample is enough, the rest lie between */
        const int   j = (i + 1) & (M - 1);
        const float x = l->re[i], y = l->im[i], dx = (l->re[j] - x) * .25f, dy = (l->im[j] - y) * .25f;
        for (int q = at + i * 4 < lo ? lo - at - i * 4 : 0; q < 4; q++) { const float w = l->sn[(i * 4 + q) * (NSIN / 1024) / 2] * t->gain; o0[i * 4 + q] += (x + dx * (float)q) * w; if (OUTS > 1) o1[i * 4 + q] += (y + dy * (float)q) * w; }
    }
}

static void frame(mg_live *l, int k, float *er, float *ed, float *es)
{
    const int c = l->t[k].next, N = l->t[k].n;
    part(l, k, -1, er, ed, es);
    for (int i = 0; i < MGL_READERS; i++) {
        const reader *r = &l->r[i];
        int           j = 0;
        if (!fresh(r, c, N)) continue;
        while (j < i && !(fresh(&l->r[j], c, N) && l->r[j].st == r->st)) j++;
        if (j == i) part(l, k, r->st, er, ed, es); /* all that began together, once */
    }
    l->t[k].next += l->t[k].hop;
}

void mg_live_noise(mg_live *l, float *left, float *right, float *rev, float *dly)
{
    float er = 0, ed = 0, es = 0;
    for (int k = 0; k < 2; k++) if (l->t[k].nb) {
        if (l->t[k].next < l->now) l->t[k].next = l->now; /* the first sound of all */
        while (l->t[k].next - l->t[k].n / 2 < l->now + B) frame(l, k, &er, &ed, &es);
    }
    float r1 = l->rv, d1 = l->dl;
    if (es > 1e-14f) { const float q = mgf_rcp(es); r1 += (mgf_sqrt(er * q) - r1) * .2f; d1 += (mgf_sqrt(ed * q) - d1) * .2f; }
    const float dr = (r1 - l->rv) * (1.0f / B), dd = (d1 - l->dl) * (1.0f / B);
    float r = l->rv, d = l->dl;
    for (int i = 0; i < B; i++) {
        const float x = l->o[0][i], y = l->o[OUTS - 1][i], s = OUTS > 1 ? x + y : x; /* one side holds the sum of both */
        if (OUTS > 1) { left[i] += x; right[i] += y; } else { left[i] += x * .5f; right[i] += x * .5f; } rev[i] += s * r; dly[i] += s * d;
        r += dr; d += dd;
    }
    l->rv = r1; l->dl = d1;
    for (int c = 0; c < OUTS; c++) { float *o = l->o[c]; int i = 0; for (; i < TAIL - B; i++) o[i] = o[i + B]; for (; i < TAIL; i++) o[i] = 0; }
    l->now += B;
}
