/* wt - wavetables.  See wt_table.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0 */
#include "wt_table.h"

#include <stddef.h>

#include "wt_math.h"

int wt_level_at(int l)
{
    static const uint16_t at[WT_LEVELS] = { 0, 2050, 4100, 5126, 6152, 6666, 7180, 7438, 7696, 7954 };
    return at[l];
}

/* ---- the transform ------------------------------------------------------- */

void wt_work_init(wt_work *w)
{
    for (int i = 0; i < WT_N + WT_N / 4; i++) w->sn[i] = wt_sin1((float)i * (1.0f / WT_N));
}
/* complex, in place, 2^lg points; `back` for the other direction, not divided */
static void fft(const wt_work *w, float *re, float *im, int lg, int back)
{
    const int n = 1 << lg;
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int half = 1, step = WT_N / 2; half < n; half <<= 1, step >>= 1) {
        for (int k = 0; k < half; k++) {
            const float c = w->sn[k * step + WT_N / 4], s = back ? w->sn[k * step] : -w->sn[k * step];
            for (int a = k; a < n; a += half << 1) {
                const int   b = a + half;
                const float x = re[b] * c - im[b] * s, y = re[b] * s + im[b] * c;
                re[b] = re[a] - x; im[b] = im[a] - y;
                re[a] += x; im[a] += y;
            }
        }
    }
}
static int16_t point(float x) { x += x < 0 ? -0.5f : 0.5f; return (int16_t)(int32_t)wt_clamp(x, -32767, 32767); }
static float height(const float *x, int n)
{
    float k = 0;
    for (int i = 0; i < n; i++) k = wt_max(k, wt_abs(x[i]));
    return k;
}
/* the harmonics are in re, im: bin k of the pair of frames, 0 .. WT_N */
static void levels(wt_table *t, int frame, wt_work *w, int each, float gain)
{
    float     ga = gain, gb = gain;
    const int two = frame + 1 < t->frames;
    /* harmonics 0..512 and -512..-1, kept aside: every level starts from them */
    for (int k = 0; k <= WT_N / 4; k++) { w->cr[k] = w->re[k]; w->ci[k] = w->im[k]; }
    for (int k = 1; k <= WT_N / 4; k++) { w->cr[WT_N / 4 + k] = w->re[WT_N - k]; w->ci[WT_N / 4 + k] = w->im[WT_N - k]; }
    for (int l = 0; l < WT_LEVELS; l++) {
        const int lg = wt_level_lg(l), n = 1 << lg, h = wt_level_harm(l);
        for (int i = 0; i < n; i++) w->re[i] = w->im[i] = 0;
        for (int k = 1; k <= h && k < n / 2; k++) {
            w->re[k] = w->cr[k]; w->im[k] = w->ci[k];
            w->re[n - k] = w->cr[WT_N / 4 + k]; w->im[n - k] = w->ci[WT_N / 4 + k];
        }
        fft(w, w->re, w->im, lg, 1);
        if (l == 0 && each) {
            const float a = height(w->re, n), b = height(w->im, n);
            ga = a > 1e-5f ? wt_rcp(a) : 0; gb = b > 1e-5f ? wt_rcp(b) : 0;
        }
        int16_t *a = wt_frame(t, frame, l), *b = two ? wt_frame(t, frame + 1, l) : NULL;
        for (int i = 0; i < n; i++) a[i] = point(w->re[i] * ga * WT_ONE);
        a[n] = a[0];
        if (b) { for (int i = 0; i < n; i++) b[i] = point(w->im[i] * gb * WT_ONE); b[n] = b[0]; }
    }
}
void wt_table_put(wt_table *t, int frame, wt_work *w, int each, float gain)
{
    fft(w, w->re, w->im, WT_LG, 0);
    levels(t, frame, w, each, gain * (1.0f / WT_N));
}

/* ---- from a formula ------------------------------------------------------ */

int wt_expr_frames(const wt_expr *e, int most)
{
    int n = 1;
    if (e->uses_w) n = wt_expr_cost(e) > 60 ? 16 : 32;
    return n < most ? n : most;
}
int wt_table_expr(wt_table *t, wt_expr *e, int partials, wt_work *w, int (*step)(void *, int), void *arg)
{
    const float d = t->frames > 1 ? wt_rcp((float)(t->frames - 1)) : 0;
    for (int f = 0; f < t->frames; f += 2) {
        for (int i = 0; i < WT_N; i++) w->re[i] = w->im[i] = 0;
        for (int h = 0; h < 2 && f + h < t->frames; h++) {
            e->var[WT_VW] = (float)(f + h) * d;
            e->rnd = 0x1234567; /* the same noise in every frame, or moving along the table would hiss */
            if (partials) for (int n = 1; n <= WT_N / 4; n++) {
                /* a sine of harmonic n is -i/2 in bin n and i/2 in bin -n; the second frame is i times that */
                e->var[WT_VN] = (float)n; e->var[WT_VX] = (float)n * (1.0f / 512); e->var[WT_VT] = e->var[WT_VX] * 6.2831853f;
                const float a = 0.5f * wt_expr_eval(e);
                if (!h) { w->im[n] -= a; w->im[WT_N - n] += a; } else { w->re[n] += a; w->re[WT_N - n] -= a; }
            } else for (int i = 0; i < WT_N; i++) {
                e->var[WT_VX] = (float)i * (1.0f / WT_N); e->var[WT_VT] = e->var[WT_VX] * 6.2831853f; e->var[WT_VN] = 1;
                (h ? w->im : w->re)[i] = wt_expr_eval(e);
            }
            if (step && !step(arg, f + h)) return 0;
        }
        if (partials) levels(t, f, w, 1, 1); else wt_table_put(t, f, w, 1, 1);
    }
    return 1;
}

/* ---- from a file --------------------------------------------------------- */

static uint32_t le(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }
static int tag(const uint8_t *p, const char *t) { return p[0] == (uint8_t)t[0] && p[1] == (uint8_t)t[1] && p[2] == (uint8_t)t[2] && p[3] == (uint8_t)t[3]; }

int wt_wav_open(wt_wav *f)
{
    uint8_t  h[40];
    uint32_t at = 12, bytes = 0;
    f->data = f->frames = 0; f->channels = f->bits = 0; f->cycle = 0; f->real = 0;
    if (f->read(f->arg, 0, h, 12) != 12 || !tag(h, "RIFF") || !tag(h + 8, "WAVE")) return 0;
    for (int i = 0; i < 64; i++) {
        if (f->read(f->arg, at, h, 8) != 8) break;
        const uint32_t n = le(h + 4, 4), body = at + 8;
        if (tag(h, "fmt ") && n >= 16) {
            const int got = f->read(f->arg, body, h, n < 40 ? (int32_t)n : 40);
            if (got < 16) return 0;
            uint32_t kind = le(h, 2);
            if (kind == 0xFFFE && got >= 26) kind = le(h + 24, 2);
            f->channels = (uint16_t)le(h + 2, 2); f->rate = le(h + 4, 4); f->bits = (uint16_t)le(h + 14, 2);
            f->real = kind == 3;
            if (kind != 1 && kind != 3) return 0;
        } else if (tag(h, "data")) {
            f->data = body; bytes = n;
        } else if (tag(h, "clm ")) { /* "<!>2048 ...": the length of a cycle, as wavetable editors leave it */
            const int got = f->read(f->arg, body, h, n < 16 ? (int32_t)n : 16);
            int       v = 0;
            for (int k = 3; k < got && h[k] >= '0' && h[k] <= '9' && v < 100000; k++) v = v * 10 + h[k] - '0';
            if (got > 3 && h[0] == '<' && v >= 16 && v <= 65536) f->cycle = v;
        }
        if (n > 0x7FFFFFFFu - body) break;
        at = body + n + (n & 1);
    }
    if (!f->data || !f->channels || f->channels > 8 || f->rate < 100) return 0;
    if (f->real ? f->bits != 32 : f->bits != 8 && f->bits != 16 && f->bits != 24 && f->bits != 32) return 0;
    const uint32_t each = (uint32_t)f->channels * f->bits / 8;
    f->frames = bytes / each;
    /* a recorder that was switched off leaves a length of nothing or of everything: look what is there */
    uint8_t probe[1];
    if (f->frames && f->read(f->arg, f->data + f->frames * each - 1, probe, 1) != 1) {
        uint32_t lo = 0, hi = f->frames;
        while (lo + 1 < hi) { const uint32_t m = lo + (hi - lo) / 2; if (f->read(f->arg, f->data + m * each - 1, probe, 1) == 1) lo = m; else hi = m; }
        f->frames = lo;
    }
    return f->frames > 0;
}
int wt_wav_read(wt_wav *f, uint32_t at, float *to, int n, uint8_t *tmp, int tmpn)
{
    const int each = f->channels * f->bits / 8, most = tmpn / each;
    int       done = 0;
    while (done < n) {
        int k = n - done < most ? n - done : most, got = 0;
        if (at + (uint32_t)done < f->frames) {
            if ((uint32_t)k > f->frames - at - (uint32_t)done) k = (int)(f->frames - at - (uint32_t)done);
            got = f->read(f->arg, f->data + (at + (uint32_t)done) * (uint32_t)each, tmp, k * each) / each;
        }
        if (got <= 0) break;
        for (int i = 0; i < got; i++) {
            const uint8_t *p = tmp + i * each;
            float          s = 0;
            for (int c = 0; c < f->channels; c++, p += f->bits / 8) {
                if (f->real) { wt_bits b; b.u = le(p, 4); s += (b.u & 0x7F800000u) == 0x7F800000u ? 0 : b.f; }
                else if (f->bits == 8) s += (float)(p[0] - 128) * (1.0f / 128);
                else s += (float)(int32_t)(le(p, f->bits / 8) << (32 - f->bits)) * (1.0f / 2147483648.0f);
            }
            to[done + i] = f->channels == 2 ? s * 0.5f : f->channels == 1 ? s : s * wt_rcp((float)f->channels);
        }
        done += got;
    }
    const int real = done;
    while (done < n) to[done++] = 0;
    return real;
}
/* the period of what is in x[0..WT_N): in points, 0 if there is none */
static float period(const float *x)
{
    float e0 = 1e-9f, best = 0;
    int   at = 0;
    for (int i = 0; i < WT_N / 2; i++) e0 += x[i] * x[i];
    if (e0 < 1e-4f) return 0;
    float was = 1;
    int   rise = 0;
    float around[3] = { 0, 0, 0 }, now = 0;
    for (int lag = 16; lag < WT_N / 2; lag++) {
        float s = 0, e = 1e-9f;
        for (int i = 0; i < WT_N / 2; i += 2) { s += x[i] * x[i + lag]; e += x[i + lag] * x[i + lag]; }
        const float r = 2 * s * wt_rcp(wt_sqrt(e0 * 2 * e));
        if (r > was) rise = 1; /* past the slope that every wave has beside itself */
        if (at && lag == at + 1) around[2] = r;
        /* the first peak that is nearly the best one: a later one is two periods */
        if (rise && r > 0.6f && r > best * 1.03f) { best = r; at = lag; around[0] = now; around[1] = r; }
        now = r; was = r;
    }
    if (!at) return 0;
    const float d = around[0] - 2 * around[1] + around[2]; /* the top lies between points */
    return (float)at + (d < -1e-6f ? wt_clamp(0.5f * (around[0] - around[2]) * wt_rcp(d), -0.5f, 0.5f) : 0);
}
void wt_wav_cut(wt_wav *f, int size, int most, wt_work *w, wt_cut *c)
{
    if (most > WT_FRAMES) most = WT_FRAMES;
    c->first = 0; c->pitched = 0;
    float cyc = (float)size;
    if (size <= 0) {
        if (f->cycle) cyc = (float)f->cycle;
        else if (f->frames <= 4096 && f->frames % 2048) cyc = (float)f->frames;
        else if (f->frames % 2048 == 0 && f->frames <= 256 * 2048) cyc = 2048;
        else {
            (void)wt_wav_read(f, f->frames / 2 > WT_N / 2 ? f->frames / 2 - WT_N / 2 : 0, w->re, WT_N, w->tmp, sizeof w->tmp);
            cyc = period(w->re);
            c->pitched = cyc > 0;
            if (cyc <= 0) cyc = 2048;
        }
    }
    if (cyc > (float)f->frames) cyc = (float)f->frames;
    if (cyc < 2) cyc = 2;
    const int n = (int)((float)f->frames * wt_rcp(cyc) + 0.001f);
    c->cycle = cyc;
    c->frames = n < 1 ? 1 : n > most ? most : n;
    c->step = c->frames > 1 ? (n > most ? ((float)f->frames - 2 * cyc) * wt_rcp((float)(most - 1)) : cyc) : 0; /* the whole file, in as many looks */
    if (!c->pitched && n > most) { /* whole cycles only */
        const float k = wt_floor((float)(n - 1) * wt_rcp((float)(most - 1)));
        c->step = cyc * (k < 1 ? 1 : k);
    }
}
/* one cycle from `at` into to[WT_N], drawn anew at 2048 points; x is room for
 * what is read, `most` points */
static void cycle(wt_wav *f, uint32_t at, float cyc, float *to, float *x, int most, uint8_t *tmp, int tmpn)
{
    const int long_ = (int)cyc + 3;
    if (long_ > most) { /* a cycle longer than there is room for: every so many points */
        const float d = cyc * (1.0f / WT_N);
        for (int i = 0; i < WT_N; i += 256) {
            for (int j = 0; j < 256; j++) { float v[1]; (void)wt_wav_read(f, at + (uint32_t)((float)(i + j) * d), v, 1, tmp, tmpn); to[i + j] = v[0]; }
        }
        return;
    }
    (void)wt_wav_read(f, at, x, long_, tmp, tmpn);
    if ((float)(int)cyc == cyc) { x[(int)cyc] = x[0]; x[(int)cyc + 1] = x[1]; x[(int)cyc + 2] = x[2]; }
    const float d = cyc * (1.0f / WT_N);
    const int   n = (int)cyc, whole = (float)n == cyc;
    if (whole && n == WT_N) { for (int i = 0; i < WT_N; i++) to[i] = x[i]; return; }
    for (int i = 0; i < WT_N; i++) {
        const float p = (float)i * d;
        const int   k = (int)p;
        const float u = p - (float)k, a = k ? x[k - 1] : whole ? x[n - 1] : x[0], b = x[k], c = x[k + 1], e = x[k + 2 < long_ ? k + 2 : long_ - 1];
        to[i] = b + 0.5f * u * (c - a + u * (2 * a - 5 * b + 4 * c - e + u * (3 * (b - c) + e - a)));
    }
    /* a period cut out of a recording does not end where it began: spread the step over it */
    if (!whole) { const float gap = to[0] - (to[WT_N - 1] + (to[WT_N - 1] - to[WT_N - 2])); for (int i = 0; i < WT_N; i++) to[i] += gap * ((float)i * (1.0f / WT_N) - 0.5f); }
}
int wt_table_wav(wt_table *t, wt_wav *f, const wt_cut *c, wt_work *w, int (*step)(void *, int), void *arg)
{
    /* The loudest place of the file, looked for in the same cuts: frames keep
     * their loudness beside each other, unlike those of a formula. */
    float peak = 0;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < t->frames; i += 2) {
        for (int h = 0; h < 2; h++) {
            float *to = h ? w->im : w->re;
            if (i + h >= t->frames) { for (int k = 0; k < WT_N; k++) to[k] = 0; continue; }
            uint32_t at = c->first + (uint32_t)((float)(i + h) * c->step);
            if (c->pitched) { /* begin where the wave goes up through zero, so that neighbours look alike */
                const int n = (int)c->cycle < WT_N - 2 ? (int)c->cycle : WT_N - 2;
                (void)wt_wav_read(f, at, w->x, n, w->tmp, sizeof w->tmp);
                float least = 0; int k0, lowat = 0;
                for (int k = 0; k < n; k++) if (w->x[k] < least) { least = w->x[k]; lowat = k; }
                for (k0 = lowat; k0 < n - 1 && w->x[k0] < 0; k0++) { }
                at += (uint32_t)k0;
            }
            cycle(f, at, c->cycle, to, w->x, WT_N + 8, w->tmp, sizeof w->tmp);
            if (!pass) { float mean = 0; for (int k = 0; k < WT_N; k++) mean += to[k]; mean *= 1.0f / WT_N; for (int k = 0; k < WT_N; k++) peak = wt_max(peak, wt_abs(to[k] - mean)); }
            else if (step && !step(arg, i + h)) return 0;
        }
        if (pass) wt_table_put(t, i, w, 0, peak > 1e-5f ? wt_rcp(peak) : 0);
    }
    return 1;
}
