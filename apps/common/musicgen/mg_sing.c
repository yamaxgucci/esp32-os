/* MUSICGEN - see mg_sing.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_sing.h"
#ifndef MG_SMALL
#include "mg_synth_i.h"

/*
 * "MGX1", u32 size, u16 syllables, 0; for each: u32 where, i16 pitch * 100,
 * i16 thousandths of a second.  A syllable: u32 samples, u16 frames of 64,
 * u8 harmonics, u8 bands of low and of high noise, 0, u16 frames of either,
 * f32 pitch in Hz; f32 pitch of each frame; u16 phase of each harmonic; then
 * bytes of .4 dB: harmonics by frame, low noise by frame, high noise by frame.
 */
#define NSYL 24
#define NX 5
#define LOW 54
#define HIGH 67
#define MAXH 40      /* harmonics made: up to 5200 Hz */
#define MAXT 620     /* frames of a note */
#define NRING 2048
#define PORTION 48   /* frames made in one go: a finger does not wait for a whole note */
#define SCALE 16384.0f
static const double k_x[NX] = { .75, 1, 1.25, 1.55, 1.9 }; /* longer than that a vowel stands still, and is a saxophone */

typedef struct { int n, frames, nh, nb[2], nf[2]; float ref; const uint8_t *f0, *rel, *a, *e[2]; double pitch, len; } syl;
typedef struct { uint8_t u, x, p; } job;
struct mg_sing {
    int      n;
    syl      s[NSYL];
    mg_sung  t[MG_SUNG];
    job      j[MG_SUNG];
    int      from[MG_SUNG]; uint32_t until[MG_SUNG];
    int      head, count, todo;   /* places in use, in order; of the last `todo` the sound is still to be made */
    int16_t *ring; int nring;
    uint32_t rnd;
    float    pw[256];             /* a byte of noise as power */
    struct { int k0, k1, nb; uint8_t l[512], h[512]; float w[512]; } band[2];
    /* the note being made */
    float    src[MAXT + 1], c0[MAXT + 1], slow[MAXT + 1], dr[MAXT + 1], mo[MAXT + 1], f[MAXT + 1], raw[MAXT + 201], w[128];
    int      i, nh, next[2]; float pa[MAXH], lev[MAXH], sum; /* how far it is; i 0: not begun */
    float    re[1024], im[1024], ola[NRING];
};

static int      r16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return (uint32_t)r16(p) | (uint32_t)r16(p + 2) << 16; }
static float    rf(const uint8_t *p) { union { uint32_t u; float f; } x = { r32(p) }; return x.f; }
static double   lg2(double x) { return (double)mgf_log2((float)x); }

size_t mg_sing_size(void) { return sizeof(mg_sing); }
const mg_sung *mg_sing_table(const mg_sing *g) { return g->t; }
void mg_sing_reset(mg_sing *g)
{
    g->head = g->count = g->todo = g->i = 0;
    for (int i = 0; i < MG_SUNG; i++) g->t[i].n = 0;
}
int mg_sing_init(mg_sing *g, const uint8_t *f, uint32_t size, int16_t *ring, int nring)
{
    uint8_t *z = (uint8_t *)g;
    for (size_t i = 0; i < sizeof *g; i++) z[i] = 0;
    g->ring = ring; g->nring = nring; g->rnd = 4711;
    if (size < 12 || f[0] != 'M' || f[1] != 'G' || f[2] != 'X' || f[3] != '1' || r32(f + 4) != size) return 0;
    const int n = r16(f + 8);
    if (n < 1 || n > NSYL || 12u + 8u * (uint32_t)n > size) return 0;
    for (int i = 0; i < n; i++) {
        syl           *s = &g->s[i];
        const uint8_t *d = f + 12 + 8 * i;
        const uint32_t at = r32(d);
        if (at > size || size - at < 18) return 0;
        s->pitch = (int16_t)r16(d + 4) / 100.0; s->len = r16(d + 6) / 1000.0;
        d = f + at;
        s->n = (int)r32(d); s->frames = r16(d + 4); s->nh = d[6]; s->nb[0] = d[7]; s->nb[1] = d[8]; s->nf[0] = r16(d + 10); s->nf[1] = r16(d + 12); s->ref = rf(d + 14);
        s->f0 = d + 18; s->rel = s->f0 + 4 * s->frames; s->a = s->rel + 2 * s->nh; s->e[0] = s->a + s->frames * s->nh; s->e[1] = s->e[0] + s->nf[0] * s->nb[0];
        if (s->n < 1000 || s->n * 2 > (MAXT - 4) * B || s->frames < 3 || s->nh < 2 || !s->nb[0] || !s->nb[1] || !s->nf[0] || !s->nf[1] || !(s->ref > 40 && s->ref < 2000) || !(s->len > .05) ||
            size - at < 18u + 4u * (uint32_t)s->frames + 2u * (uint32_t)s->nh + (uint32_t)(s->frames * s->nh) + (uint32_t)(s->nf[0] * s->nb[0]) + (uint32_t)(s->nf[1] * s->nb[1])) return 0;
        for (int k = 0; k < s->frames; k++) { const float q = rf(s->f0 + 4 * k); if (!(q > 40 && q < 2000)) return 0; }
        if (s->nb[0] != g->s[0].nb[0] || s->nb[1] != g->s[0].nb[1]) return 0;
    }
    g->n = n;
    for (int i = 1; i < 256; i++) g->pw[i] = 2500 * mgf_exp2((float)(i - 255) * .13287713f);
    for (int q = 0; q < 2; q++) { /* which bands sound on each line of the spectrum */
        const int   N = q ? 256 : 1024, nb = g->s[0].nb[q];
        const float lo = q ? 620 : 30, hi = q ? 11025 : 620, e0 = mgf_log2(1 + .00437f * lo), e1 = mgf_log2(1 + .00437f * hi);
#define HZ(i) ((mgf_exp2(e0 + (e1 - e0) * (float)(i) / (float)nb) - 1) / .00437f)
#define MID(i) ((HZ(i) + HZ((i) + 1)) * .5f)
        int j = 0;
        g->band[q].k0 = N;
        for (int k = 1; k < N / 2; k++) {
            const float x = (float)k * MG_RATE / (float)N;
            if (x < lo || (!q && x >= hi)) continue;
            if (k < g->band[q].k0) g->band[q].k0 = k;
            g->band[q].k1 = k + 1;
            while (j < nb && MID(j) < x) j++;
            const int l = j ? j - 1 : 0, h = j < nb ? j : nb - 1;
            g->band[q].l[k] = (uint8_t)l; g->band[q].h[k] = (uint8_t)h; g->band[q].w[k] = h > l ? (x - MID(l)) / (MID(h) - MID(l)) : 0;
        }
    }
    mg_sing_reset(g);
    return 1;
}

/* ---- which syllable ------------------------------------------------------ */

void mg_sing_dress(mg_sing *g, mg_comp *c)
{
    for (int i = 0; i < c->ntr; i++) {
        mg_track *t = &c->tr[i];
        if (t->id[0] != 'm' || t->id[1] != 'e' || t->id[2] != 'l' || t->id[3]) continue;
        t->ru = "Голос"; t->en = "Voice"; t->syn = MGS_SING; t->vol = -2; t->pan = 0; t->rev = .42f; t->dly = .2f; t->cho = 0; t->duck = 0; t->cut = 9000; t->atk = .002f;
        t->lo = LOW; t->hi = HIGH; t->tune = 0; t->mono = 1;
        c->sing = g; c->singer = (uint8_t)i;
    }
}

void mg_sing_bar(mg_comp *c)
{
    const mg_sing *g = c->sing;
    const double   k = 60 / c->bpmnow;
    mg_rng         R = mg_rng_new(mg_hash_i(mg_hash_s(c->h0, "vox"), c->bar));
    uint16_t       ord[64];
    int            n = 0, w = 0;
    /* grace notes and the instrument's own vibrato are not for a voice */
    for (int i = 0; i < c->ev.n; i++) {
        const uint16_t id = c->ev.ix[i];
        const mg_ev   *e = &c->ev.pool[id];
        if (e->tr == c->singer && (e->type != MG_NOTE || e->d * k < .15 || n == 64)) continue;
        c->ev.ix[w++] = id;
        if (e->tr != c->singer) continue;
        int j = n++;
        for (; j > 0 && c->ev.pool[ord[j - 1]].t > e->t; j--) ord[j] = ord[j - 1];
        ord[j] = id;
    }
    c->ev.n = (uint16_t)w;
    for (int i = 0; i < n; i++) {
        mg_ev *e = &c->ev.pool[ord[i]];
        double cost[NSYL], lo = 1e9, sum = 0;
        while (e->p > HIGH) e->p -= 12;
        while (e->p < LOW) e->p += 12;
        const double d = mg_min(e->d * 1.02, i + 1 < n ? (c->ev.pool[ord[i + 1]].t - e->t) * 1.05 : 99) * k;
        int          u, x = 0;
        if (d <= 0) { /* two at once: the later one is sung */
            for (u = w = 0; u < c->ev.n; u++) if (c->ev.ix[u] != ord[i]) c->ev.ix[w++] = c->ev.ix[u];
            c->ev.n = (uint16_t)w;
            continue;
        }
        for (u = 0; u < g->n; u++) {
            const double s = mg_abs(g->s[u].pitch - e->p), q = d / g->s[u].len;
            double       y = s / 2.2 + (q > 1 ? 4 * mg_max(0, lg2(q / 1.8)) : 3 * mg_max(0, lg2(.8 / q)));
            for (int z = 0; z < c->nsung; z++) if (c->sung[z] == u) { y += 2.5; break; }
            if (c->nsung && c->sung[c->nsung - 1] == u) y += 3;
            if (!u && d < .6) y += 20; /* the first is two of them, on one note: for a long one */
            cost[u] = s > 5.2 ? 1e9 : y;
            lo = mg_min(lo, cost[u]);
        }
        for (u = 0; u < g->n; u++) sum += cost[u] = cost[u] < 1e8 ? mg_exp((lo - cost[u]) * 1.6) : 0;
        double r = mg_f(&R) * sum;
        for (u = 0; u < g->n && (r -= cost[u]) >= 0; u++) { }
        if (u == g->n) for (u = 0; u < g->n - 1 && cost[u] < 1; u++) { }
        const double q = mg_max(k_x[0], mg_min(k_x[NX - 1], d / g->s[u].len));
        for (int z = 1; z < NX; z++) if (mg_abs(lg2(k_x[z] / q)) < mg_abs(lg2(k_x[x] / q))) x = z;
        e->v = (int16_t)mg_round(127 * mg_pow(.666 * (.55 + .5 * e->v / 127), 1 / 1.7));
        e->gl = (float)(u * NX + x);
        if (c->nsung == 3) { c->sung[0] = c->sung[1]; c->sung[1] = c->sung[2]; c->nsung = 2; }
        c->sung[c->nsung++] = (uint8_t)u;
    }
}

/* ---- room for it --------------------------------------------------------- */

int mg_sing_ask(mg_sing *g, const mg_ev *e, uint32_t f, uint32_t now)
{
    const int u = (int)e->gl / NX, x = (int)e->gl % NX;
    while (g->count > g->todo && (int32_t)(now - g->until[g->head]) > 0) { g->t[g->head].n = 0; g->head = (g->head + 1) % MG_SUNG; g->count--; }
    if (g->count == MG_SUNG - 1 || e->type != MG_NOTE || u >= g->n) return -1;
    const int n = (int)((double)g->s[u].n * k_x[x] + .5), id = (g->head + g->count) % MG_SUNG;
    int       at = 0;
    if (g->count) {
        const int last = (id + MG_SUNG - 1) % MG_SUNG, tail = g->from[g->head];
        at = g->from[last] + g->t[last].len;
        if (at > tail) { if (at + n > g->nring) { at = 0; if (n >= tail) return -1; } }
        else if (at + n >= tail) return -1;
    }
    if (at + n > g->nring) return -1;
    g->from[id] = at; g->until[id] = f + (uint32_t)n + MG_RATE / 8;
    g->t[id].d = g->ring + at; g->t[id].len = n; g->t[id].n = 0;
    g->j[id] = (job){ (uint8_t)u, (uint8_t)x, (uint8_t)e->p };
    g->count++; g->todo++;
    return id;
}

/* ---- the note ------------------------------------------------------------ */

static uint32_t draw(mg_sing *g) { return g->rnd = g->rnd * 1664525u + 1013904223u; }
static float    bell(mg_sing *g) { float s = 0; for (int i = 0; i < 6; i++) s += (float)(int32_t)draw(g) * 4.6566129e-10f; return s * .70710678f; } /* near enough to a normal one */

/* what a window of `len` leaves of x, the ends going on as they are */
static void smooth(mg_sing *g, float *o, const float *x, int n, int len, int nx)
{
    float     s = 0;
    const int h = len / 2;
    for (int j = 0; j < len; j++) s += g->w[j] = .5f - .5f * mgf_sin1((float)j / (float)(len - 1) + .25f);
    for (int j = 0; j < len; j++) g->w[j] /= s;
    for (int i = 0; i < n; i++) {
        float v = 0;
        for (int j = 0; j < len; j++) { int k = i + j - h; k = k < 0 ? 0 : k > nx - 1 ? nx - 1 : k; v += g->w[j] * x[k]; }
        o[i] = v;
    }
}
static void wave(mg_sing *g, float *o, int n, int len, int extra)
{
    for (int i = 0; i < n + extra; i++) g->raw[i] = bell(g);
    smooth(g, o, g->raw, n, len, n + extra);
}

static void fft(float *re, float *im, int n, const float *sn) /* inverse, in place */
{
    for (int i = 1, j = 0; i < n; i++) {
        int b = n >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j ^= b;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const int h = len >> 1, st = SN / len;
        for (int k = 0; k < h; k++) {
            const float c = sn[(k * st + SN / 4) & (SN - 1)], s = sn[k * st];
            for (int p = k; p < n; p += len) {
                const int   q = p + h;
                const float x = re[q] * c - im[q] * s, y = re[q] * s + im[q] * c;
                re[q] = re[p] - x; im[q] = im[p] - y; re[p] += x; im[p] += y;
            }
        }
    }
}
/* two frames of breath at once, into what is still to come */
static void breath(mg_sing *g, const syl *s, int q, int i, int T, const float *sn)
{
    const int N = q ? 256 : 1024, H = N / 4, nb = s->nb[q];
    float    *re = g->re, *im = g->im;
    for (int k = 0; k < N; k++) re[k] = im[k] = 0;
    for (int c = 0; c < 2; c++) {
        int z = (i + c) * H / B, row;
        if (z > T - 1) z = T - 1;
        row = (int)(g->src[z] / (float)H + .5f);
        if (row > s->nf[q] - 1) row = s->nf[q] - 1;
        const uint8_t *e = s->e[q] + row * nb;
        for (int k = g->band[q].k0; k < g->band[q].k1; k++) {
            const float a = g->pw[e[g->band[q].l[k]]], w = g->band[q].w[k], p = a + (g->pw[e[g->band[q].h[k]]] - a) * w;
            if (p < 1e-12f) continue;
            const float    G = mgf_sqrt(p);
            const uint32_t t = draw(g) >> 22;
            const float    x = G * sn[(t + SN / 4) & (SN - 1)], y = G * sn[t];
            if (c) { re[k] -= y; im[k] += x; re[N - k] += y; im[N - k] += x; }
            else { re[k] += x; im[k] += y; re[N - k] += x; im[N - k] -= y; }
        }
    }
    fft(re, im, N, sn);
    const float gain = 2.0f * (float)H / (float)N / (float)N;
    for (int k = 0; k < N; k++) {
        const float w = mgf_abs(sn[k * (SN / 2) / N]) * gain; /* the root of the window */
        const int   a = i * H - N / 2 + k;
        if (a >= 0) g->ola[a & (NRING - 1)] += re[k] * w;
        if (a + H >= 0) g->ola[(a + H) & (NRING - 1)] += im[k] * w;
    }
}

static inline float clf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static void plan(mg_sing *g, const syl *s, int p, int n, int T)
{
    const int   ex = n - s->n, at = s->n / 4 < 1543 ? s->n / 4 : 1543, end = s->n / 4 < 1102 ? s->n / 4 : 1102;
    const float glide = s->n < 8820 ? .7f : .5f;
    float       mean = 0, low = 1e9f, sd = 0;
    int         i, k;
    /* where in the syllable each moment is: both ends as they were, the middle slower - the mouth moves all the time */
    for (i = 0; i < T; i++) {
        const float t = (float)(i * B);
        g->src[i] = maxf(0, t < (float)at ? t : t > (float)(n - end) ? t - (float)ex : (float)at + (t - (float)at) * (float)(s->n - at - end) / (float)(n - at - end));
        const float z = minf((float)s->frames - 1.001f, g->src[i] * (1.0f / B)), a = rf(s->f0 + 4 * (int)z), b = rf(s->f0 + 4 * (int)z + 4);
        g->f[i] = a + (b - a) * (z - (float)(int)z);
        g->c0[i] = clf(12 * mgf_log2(g->f[i] / s->ref), -7, 7);
    }
    smooth(g, g->slow, g->c0, T, 55, T);
    MG_BREATH();
    wave(g, g->dr, T, 80, 80);
    MG_BREATH();
    wave(g, g->mo, T, 120, 200);
    MG_BREATH();
    for (i = 0; i < T; i++) sd += g->mo[i] * g->mo[i];
    sd = mgf_sqrt(sd / (float)T) + 1e-9f;
    /* the pitch stays on its note; the way up to it and the trembling remain */
    for (i = 0; i < T; i++) {
        const float t = (float)(i * B) * PER, e = t * 20;
        float       c = clf((g->c0[i] - g->slow[i]) * glide, -1, 1) * minf(1, e) + g->slow[i] * (.1f + glide * .8f * mgf_exp(-e * e));
        if (ex > 0) c += .3f * clf((t - .35f) * 2, 0, 1) * mgf_sin1(5.4f * t + .6f / PI2 * g->dr[i] + 8) + .12f * g->dr[i];
        c = 440 * mgf_exp2(((float)p - 69 + c) * (1.0f / 12));
        g->mo[i] = (1 + .035f * clf(g->mo[i] / sd, -2, 2) * clf((t - .12f) * 5, 0, 1)) * c / g->f[i]; /* a harmonic of ours, counted in those of the recording */
        g->f[i] = c;
        mean += c / (float)T; low = minf(low, c);
    }
    int nh = (int)(5200 / low);
    if (nh > MAXH) nh = MAXH;
    for (k = 0; k < nh; k++) {
        const float h = (float)(k + 1) * mean / s->ref;
        int         r = (int)(h + .5f) - 1;
        if (r > s->nh - 1) r = s->nh - 1;
        g->pa[k] = mgf_frac((h >= 1 ? (float)r16(s->rel + 2 * r) / 65535 : 0) + .25f); g->lev[k] = 0;
    }
    for (i = 0; i < NRING; i++) g->ola[i] = 0;
    g->nh = nh; g->next[0] = g->next[1] = 0; g->sum = 0;
}
int mg_sing_work(mg_sing *g, const float *sn)
{
    if (!g->todo) return 0;
    const int  id = (g->head + g->count - g->todo) % MG_SUNG, n = g->t[id].len, T = (n + B - 1) / B + 1;
    const syl *s = &g->s[g->j[id].u];
    int16_t   *out = g->ring + g->from[id];
    float     *pa = g->pa, *lev = g->lev;
    int        i = g->i, k;
    if (!i) plan(g, s, g->j[id].p, n, T);
    const int to = T - i < PORTION ? T : i + PORTION, nh = g->nh;
    for (; i < to; i++) {
        float       o[B], now[MAXH];
        const float z = minf((float)s->frames - 1.001f, g->src[i] * (1.0f / B)), w = z - (float)(int)z;
        const uint8_t *a = s->a + (int)z * s->nh, *b = a + s->nh;
        for (k = 0; k < nh; k++) {
            const float x = (float)(k + 1) * g->mo[i], q = clf(x - 1, 0, (float)s->nh - 1.001f);
            const int   h = (int)q;
            const float v = q - (float)h, l = (float)a[h] + (float)(a[h + 1] - a[h]) * v, m = (float)b[h] + (float)(b[h + 1] - b[h]) * v;
            const float dB = (l + (m - l) * w - 255) * .4f - clf(x - (float)s->nh, 0, 9) * 9 - clf(1 - x, 0, 1) * 3;
            now[k] = mgf_db(dB) * clf((5200 - (float)(k + 1) * g->f[i]) * (1.0f / 300), 0, 1);
        }
        if (i) { /* the block between the last moment and this one */
            const int   from = (i - 1) * B, m = n - from < B ? n - from : B;
            const float f = (g->f[i - 1] + g->f[i]) * .5f * PER;
            for (int j = 0; j < B; j++) { float *p = &g->ola[(from + j) & (NRING - 1)]; o[j] = *p; *p = 0; }
            for (k = 0; k < nh; k++) if (lev[k] > 3e-5f || now[k] > 3e-5f) mgi_tone(sn, o, &pa[k], (float)(k + 1) * f, lev[k], (now[k] - lev[k]) * (1.0f / B)); else pa[k] = mgf_frac(pa[k] + (float)(k + 1) * f * B);
            for (int j = 0; j < m; j++) {
                const int p = from + j;
                float     y = o[j];
                if (p < 110) y *= (float)p * (1.0f / 109);
                if (p >= n - 440) { const float q = (float)(n - 1 - p) * (1.0f / 439); y *= q * q; }
                if (p < MG_RATE / 2) g->sum += y * y;
                y = clf(y * SCALE, -32767, 32767);
                out[p] = (int16_t)(y < 0 ? y - .5f : y + .5f);
            }
        }
        for (k = 0; k < nh; k++) lev[k] = now[k];
        for (k = 0; k < 2; k++) { const int H = k ? 64 : 256; while (g->next[k] * H - 2 * H < (i + 1) * B && g->next[k] * H < n + H) { breath(g, s, k, g->next[k], T, sn); g->next[k] += 2; } }
        MG_BREATH();
    }
    g->i = i;
    if (i < T) return 1;
    g->i = 0;
    g->t[id].gain = .264f / SCALE / mgf_sqrt(g->sum / (float)(n < MG_RATE / 2 ? n : MG_RATE / 2) + 1e-9f);
    FENCE();
    g->t[id].n = n;
    g->todo--;
    return 1;
}
#endif /* MG_SMALL */
