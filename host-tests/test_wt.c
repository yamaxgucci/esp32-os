/*
 * ArgonOS - tests for the wavetable synthesizer (apps/common/wt, MORPH).
 *
 * Sound is judged here by numbers: how high a harmonic comes out and how much
 * there is between the harmonics, how large a step two samples ever make when
 * a key goes down or a knob is turned, how loud the loudest patch gets.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "test.h"

#include <math.h>
#include <stdlib.h>

#include "wt.h"
#include "wt_factory.h"
#include "wt_osc.h"
#include "wt_math.h"

#define RATE 44100
#define PI 3.14159265358979323846

static wt      *s_s;
static void    *s_slow, *s_fast[2];
static wt_work  s_w;
static wt_table s_t[2];
static int16_t *s_pcm;     /* the last take, stereo */
#define TAKE (RATE * 4 / 64 * 64)

static void table(int o, const char *text, int partials)
{
    static wt_expr e;
    AG_CHECK(wt_expr_parse(&e, text));
    free(s_t[o].d);
    s_t[o].frames = wt_expr_frames(&e, WT_FRAMES);
    s_t[o].d = malloc(wt_table_bytes(s_t[o].frames));
    AG_CHECK(wt_table_expr(&s_t[o], &e, partials, &s_w, 0, 0));
}
static void ready(void)
{
    if (!s_s) { s_s = malloc(sizeof *s_s); s_slow = malloc(wt_slow_size()); s_fast[0] = malloc(65536); s_pcm = malloc(TAKE * 4); wt_work_init(&s_w); }
}
static void fresh(void)
{
    wt_init(s_s, s_slow, RATE);
    wt_cache_give(s_s, 0, s_fast[0], 65536);
    s_s->table[0] = &s_t[0]; s_s->table[1] = &s_t[1];
    s_s->p.v[WP_F1_ON] = 0;
    s_s->p.v[WP_A_RAND] = s_s->p.v[WP_B_RAND] = 0;
}
static void take(int from, int n) { wt_render(s_s, s_pcm + 2 * from, n); }

/* the spectrum of the left side from `at`, 32768 points, Blackman-Harris: amplitudes, 1 = full scale */
#define FN 32768
static double s_mag[FN / 2];
static void spectrum(int at)
{
    static double re[FN], im[FN];
    double        cg = 0;
    for (int i = 0; i < FN; i++) {
        const double a = 2 * PI * i / FN, w = 0.35875 - 0.48829 * cos(a) + 0.14128 * cos(2 * a) - 0.01168 * cos(3 * a);
        re[i] = s_pcm[2 * (at + i)] / 32768.0 * w; im[i] = 0; cg += w;
    }
    for (int i = 1, j = 0; i < FN; i++) { int b = FN >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; } }
    for (int h = 1; h < FN; h <<= 1) for (int k = 0; k < h; k++) {
        const double c = cos(PI * k / h), s = -sin(PI * k / h);
        for (int a = k; a < FN; a += 2 * h) { const double x = re[a + h] * c - im[a + h] * s, y = re[a + h] * s + im[a + h] * c; re[a + h] = re[a] - x; im[a + h] = im[a] - y; re[a] += x; im[a] += y; }
    }
    for (int i = 0; i < FN / 2; i++) s_mag[i] = 2 * sqrt(re[i] * re[i] + im[i] * im[i]) / cg;
}
static double db(double x) { return 20 * log10(x + 1e-12); }
static double near_hz(double hz) { double m = 0; const int k = (int)(hz * FN / RATE + .5); for (int i = k - 3; i <= k + 3; i++) if (i > 0 && i < FN / 2 && s_mag[i] > m) m = s_mag[i]; return m; }
/* the loudest thing up to `top` that is no harmonic of hz, against the loudest harmonic: dB */
static double between(double hz, double top)
{
    double worst = 0, best = 0;
    for (int i = 8; i < top * FN / RATE && i < FN / 2; i++) {
        const double h = i * (double)RATE / FN / hz, d = fabs(h - floor(h + .5)) * hz * FN / RATE; /* bins away from a harmonic */
        if (d < 6) { if (s_mag[i] > best) best = s_mag[i]; } else if (s_mag[i] > worst) worst = s_mag[i];
    }
    return db(worst) - db(best);
}
static double key_hz(int k) { return 440 * pow(2, (k - 69) / 12.0); }

static void test_math(void)
{
    double e1 = 0, e2 = 0, e3 = 0, e4 = 0, e5 = 0;
    for (int i = 1; i < 20000; i++) {
        const float x = (float)i * .013f;
        e1 = fmax(e1, fabs(wt_rcp(x) * (double)x - 1));
        e2 = fmax(e2, fabs(wt_exp2(x * .1f - 13) / pow(2, (double)(x * .1f - 13)) - 1));
        e3 = fmax(e3, fabs(wt_sin1(x) - sin(2 * PI * (double)x)));
        e4 = fmax(e4, fabs(wt_log2(x) - log2((double)x)));
        e5 = fmax(e5, fabs(wt_sqrt(x) / sqrt((double)x) - 1));
    }
    printf("  wt: errors: rcp %.1e exp2 %.1e sin %.1e log2 %.1e sqrt %.1e\n", e1, e2, e3, e4, e5);
    AG_CHECK(e1 < 1e-6 && e2 < 1e-5 && e3 < 3e-5 && e4 < 5e-6 && e5 < 1e-6);
    AG_CHECK(fabs(wt_tanh(.7f) - tanh(.7)) < 1e-5 && fabs(wt_tanh(-3) - tanh(-3)) < 1e-5);
}

static float ev(const char *t, float x, float w)
{
    static wt_expr e;
    if (!wt_expr_parse(&e, t)) { printf("  %s: %s at %d\n", t, e.error, e.at); return -12345; }
    e.var[WT_VX] = x; e.var[WT_VT] = x * 6.2831853f; e.var[WT_VW] = w; e.var[WT_VN] = 3;
    return wt_expr_eval(&e);
}
static void test_expr(void)
{
    static wt_expr e;
#define NEAR(a, b) AG_CHECK(fabs((a) - (b)) < 1e-4)
    NEAR(ev("1+2*3", 0, 0), 7); NEAR(ev("(1+2)*3", 0, 0), 9); NEAR(ev("2^3^2", 0, 0), 512); NEAR(ev("-2^2", 0, 0), -4);
    NEAR(ev("7-3-2", 0, 0), 2); NEAR(ev("8/4/2", 0, 0), 1); NEAR(ev("7.5%2", 0, 0), 1.5); NEAR(ev("2^-1", 0, 0), .5);
    NEAR(ev("sin(t)", .25f, 0), 1); NEAR(ev("cos(2*pi*x)", .5f, 0), -1); NEAR(ev("SAW(x)", .25f, 0), .5); NEAR(ev("tri(x)", .25f, 0), 1);
    NEAR(ev("x<.5?1:-1", .3f, 0), 1); NEAR(ev("x<.5 ? 1 : -1", .7f, 0), -1); NEAR(ev("sum(k,1,4,k)", 0, 0), 10); NEAR(ev("sum(k,1,2,sum(j,1,3,j*k))", 0, 0), 18);
    NEAR(ev("mix(2,4,w)", 0, .5f), 3); NEAR(ev("clamp(5,0,1)", 0, 0), 1); NEAR(ev("n==3", 0, 0), 1); NEAR(ev("exp(ln(5))", 0, 0), 5);
    NEAR(ev("fold(1.5)", 0, 0), .5); NEAR(ev("atan(1)*4", 0, 0), PI); NEAR(ev("sin(x)/x", 0, 0), 0); NEAR(ev("1/0", 0, 0), 0); NEAR(ev("sqrt(-1)", 0, 0), 0);
    AG_CHECK(ev("rnd(5)", 0, 0) == ev("rnd(5)", 0, 0) && ev("rnd(5)", 0, 0) != ev("rnd(6)", 0, 0));
    static const char *const wrong[] = { "", "1+", "sin(x", "sin x", "foo(1)", "1 2", "y", "min(1)", "sum(1,2,3)", "((((((((((((((((((((((((((((((((((1))))))))))))))))))))))))))))))))))", ")", "1..2", "x?1", "sum(k,1,9)", "-", "@" };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) { AG_CHECK(!wt_expr_parse(&e, wrong[i])); AG_CHECK(e.error != NULL); }
    /* whatever is typed, it answers with a number */
    uint32_t r = 5;
    static const char bits[] = "xtwn0123456789.+-*/^%()<>=?:, sincoexpqrtumk";
    for (int i = 0; i < 200000; i++) {
        char t[40];
        int  n = (int)(wt_rand(&r) % 39);
        for (int j = 0; j < n; j++) t[j] = bits[wt_rand(&r) % (sizeof bits - 1)];
        t[n] = 0;
        if (wt_expr_parse(&e, t) && wt_expr_cost(&e) < 5000) { e.var[0] = .3f; const float v = wt_expr_eval(&e); if (!(v > -2e6f && v < 2e6f)) { printf("  %s gives %f\n", t, v); AG_CHECK(0); break; } }
    }
    AG_CHECK(wt_expr_parse(&e, "sin(t)") && !e.uses_w && wt_expr_frames(&e, 64) == 1);
}

static void test_table(void)
{
    /* a sawtooth: harmonic n is 1/n high in every copy that has it, and there is none above */
    table(0, "saw(x)", 0);
    for (int l = 0; l < WT_LEVELS; l++) {
        const int      lg = wt_level_lg(l), n = 1 << lg, h = wt_level_harm(l);
        const int16_t *d = wt_frame(&s_t[0], 0, l);
        double         a1 = 0;
        AG_CHECK_INT(d[n], d[0]);
        for (int k = 1; k < n / 2 && k <= 2 * h; k = k < 8 ? k + 1 : k * 2) {
            double c = 0, s = 0;
            for (int i = 0; i < n; i++) { c += d[i] * cos(2 * PI * k * i / n); s += d[i] * sin(2 * PI * k * i / n); }
            const double a = 2 * sqrt(c * c + s * s) / n;
            if (k == 1) a1 = a;
            if (k <= h) AG_CHECK(fabs(a * k / a1 - 1) < .03 + 4.0 * k / a1); else AG_CHECK(a < 2);
        }
    }
    /* harmonics asked for by number come out as asked */
    table(0, "n==5 ? 1 : n==7 ? .5 : 0", 1);
    const int16_t *d = wt_frame(&s_t[0], 0, 0);
    double a5 = 0, a7 = 0, a6 = 0;
    for (int i = 0; i < WT_N; i++) { a5 += d[i] * sin(2 * PI * 5 * i / WT_N); a7 += d[i] * sin(2 * PI * 7 * i / WT_N); a6 += d[i] * sin(2 * PI * 6 * i / WT_N); }
    AG_CHECK(fabs(a7 / a5 - .5) < .001 && fabs(a6 / a5) < .001);
}

/* a file in memory */
typedef struct { uint8_t *d; int n; } mem;
static int32_t mem_read(void *a, uint32_t at, void *to, int32_t n) { const mem *m = a; if (at >= (uint32_t)m->n) return 0; if (n > m->n - (int)at) n = m->n - (int)at; memcpy(to, m->d + at, (size_t)n); return n; }
static void le(uint8_t *p, uint32_t v, int n) { while (n--) { *p++ = (uint8_t)v; v >>= 8; } }
static mem wav(int bits, int real, int ch, int frames, int clm, double (*f)(int))
{
    const int each = bits / 8 * ch, at = 44 + (clm ? 56 : 0);
    mem m = { calloc(1, (size_t)(at + each * frames)), at + each * frames };
    memcpy(m.d, "RIFF", 4); le(m.d + 4, (uint32_t)m.n - 8, 4); memcpy(m.d + 8, "WAVEfmt ", 8); le(m.d + 16, 16, 4); le(m.d + 20, real ? 3 : 1, 2); le(m.d + 22, (uint32_t)ch, 2);
    le(m.d + 24, RATE, 4); le(m.d + 28, (uint32_t)(RATE * each), 4); le(m.d + 32, (uint32_t)each, 2); le(m.d + 34, (uint32_t)bits, 2);
    int o = 36;
    if (clm) { memcpy(m.d + o, "clm ", 4); le(m.d + o + 4, 48, 4); memcpy(m.d + o + 8, "<!>", 3); m.d[o + 11] = (uint8_t)('0' + clm / 1000 % 10); m.d[o + 12] = (uint8_t)('0' + clm / 100 % 10); m.d[o + 13] = (uint8_t)('0' + clm / 10 % 10); m.d[o + 14] = (uint8_t)('0' + clm % 10); m.d[o + 15] = ' '; o += 56; }
    memcpy(m.d + o, "data", 4); le(m.d + o + 4, (uint32_t)(each * frames), 4); o += 8;
    for (int i = 0; i < frames; i++) for (int c = 0; c < ch; c++, o += bits / 8) {
        const double x = f(i);
        if (real) { union { float f; uint32_t u; } b; b.f = (float)x; le(m.d + o, b.u, 4); }
        else if (bits == 8) m.d[o] = (uint8_t)(int)(x * 127 + 128);
        else le(m.d + o, (uint32_t)(int32_t)(x * (pow(2, bits - 1) - 1)), bits / 8);
    }
    return m;
}
static double f_cycles(int i) { return .5 * sin(2 * PI * i / 256.0) * (i / 256 + 1) / 8; }  /* louder with every cycle of 256 */
static double f_voice(int i) { double s = 0; for (int k = 1; k < 12; k++) s += sin(2 * PI * k * 173.0 * i / RATE) / k; return s * .3; }
static double at_harmonic(const int16_t *d, int k) { double c = 0, s = 0; for (int i = 0; i < WT_N; i++) { c += d[i] * cos(2 * PI * k * i / WT_N); s += d[i] * sin(2 * PI * k * i / WT_N); } return 2 * sqrt(c * c + s * s) / WT_N; }
static void test_wav(void)
{
    static const struct { int bits, real, ch; } k[] = { { 8, 0, 1 }, { 16, 0, 1 }, { 16, 0, 2 }, { 24, 0, 1 }, { 32, 0, 2 }, { 32, 1, 1 } };
    for (unsigned i = 0; i < 6; i++) {
        mem      m = wav(k[i].bits, k[i].real, k[i].ch, 2048, 256, f_cycles);
        wt_wav   f = { .read = mem_read, .arg = &m };
        wt_cut   c;
        wt_table t;
        AG_CHECK(wt_wav_open(&f)); AG_CHECK_INT(f.frames, 2048); AG_CHECK_INT(f.cycle, 256);
        wt_wav_cut(&f, 0, 64, &s_w, &c); AG_CHECK_INT(c.frames, 8);
        t.frames = c.frames; t.d = malloc(wt_table_bytes(c.frames));
        AG_CHECK(wt_table_wav(&t, &f, &c, &s_w, 0, 0));
        /* a pure tone in every frame, and as loud beside its neighbours as in the file */
        const double a = at_harmonic(wt_frame(&t, 7, 0), 1), b = at_harmonic(wt_frame(&t, 3, 0), 1);
        AG_CHECK(fabs(a / WT_ONE - 1) < .02); AG_CHECK(fabs(b / a - .5) < .02); AG_CHECK(at_harmonic(wt_frame(&t, 7, 0), 2) < a * .01);
        free(t.d); free(m.d);
    }
    { /* a recording: the period is found */
        mem    m = wav(16, 0, 1, 50000, 0, f_voice);
        wt_wav f = { .read = mem_read, .arg = &m };
        wt_cut c;
        AG_CHECK(wt_wav_open(&f)); wt_wav_cut(&f, 0, 64, &s_w, &c);
        AG_CHECK(c.pitched); AG_CHECK(fabs(c.cycle - RATE / 173.0) < .5); AG_CHECK_INT(c.frames, 64);
        wt_table t = { malloc(wt_table_bytes(64)), 64, "" };
        AG_CHECK(wt_table_wav(&t, &f, &c, &s_w, 0, 0));
        const double a = at_harmonic(wt_frame(&t, 30, 0), 1);
        for (int h = 2; h < 9; h++) AG_CHECK(fabs(at_harmonic(wt_frame(&t, 30, 0), h) * h / a - 1) < .15);
        free(t.d);
        /* a file cut off, and files of rubbish */
        m.n = 20000; AG_CHECK(wt_wav_open(&f)); AG_CHECK(f.frames < 10000 && f.frames > 9900);
        uint32_t r = 9;
        for (int i = 0; i < 20000; i++) { mem q = { m.d, 200 }; uint8_t keep[200]; memcpy(keep, m.d, 200); for (int j = 0; j < 4; j++) m.d[4 + wt_rand(&r) % 60] = (uint8_t)wt_rand(&r); wt_wav g = { .read = mem_read, .arg = &q }; if (wt_wav_open(&g)) { wt_wav_cut(&g, 0, 64, &s_w, &c); AG_CHECK(c.frames >= 1 && c.frames <= 64); } memcpy(m.d, keep, 200); }
        free(m.d);
    }
}

/* the main thing: a bright wave on any key, and nothing between its harmonics */
static void test_alias(void)
{
    table(0, "saw(x)", 0);
    double worst = -200;
    int    wk = 0;
    for (int k = 24; k <= 108; k += 5) {
        fresh();
        wt_note_on(s_s, k, 127);
        take(0, 8192 + FN);
        spectrum(8192);
        const double a = between(key_hz(k), 16000);
        if (a > worst) { worst = a; wk = k; }
        AG_CHECK(a < -70);
        /* in tune, and with harmonics up to 12 kHz as high as they should be */
        const double one = near_hz(key_hz(k));
        AG_CHECK(one > .05);
        for (int h = 2; h * key_hz(k) < 12000 && h < 500; h = h * 3 / 2 + 1) { const double d = db(near_hz(h * key_hz(k)) * h / one); if (fabs(d) > 2.0) printf("  key %d harmonic %d: %.2f dB\n", k, h, d); AG_CHECK(fabs(d) < 2.0); }
    }
    printf("  wt: a saw on 18 keys: aliasing below 16 kHz at most %.1f dB (key %d)\n", worst, wk);
    /* the hardest wave there is: all 512 harmonics as loud as the first */
    table(0, "1", 1);
    worst = -200;
    for (int k = 24; k <= 100; k += 7) { fresh(); wt_note_on(s_s, k, 127); take(0, 8192 + FN); spectrum(8192); worst = fmax(worst, between(key_hz(k), 16000)); }
    printf("  wt: 512 harmonics as loud as one another: %.1f dB\n", worst);
    AG_CHECK(worst < -22);
    /* and one that somebody would use: the first 128 of them */
    table(0, "n<=128", 1);
    worst = -200;
    for (int k = 24; k <= 100; k += 7) { fresh(); wt_note_on(s_s, k, 127); take(0, 8192 + FN); spectrum(8192); worst = fmax(worst, between(key_hz(k), 16000)); }
    printf("  wt: 128 harmonics as loud as one another: %.1f dB\n", worst);
    AG_CHECK(worst < -32);
    /* bent, synced and modulated: what is left */
    static const char *const nm[] = { "off", "sync", "soft sync", "bend+", "bend-", "pwm", "mirror", "fm", "fm sub", "am", "rm" };
    table(0, "sin(t)", 0); table(1, "sin(t)", 0);
    for (int w = WW_SYNC; w < WT_NWARP; w++) {
        double m = -200;
        for (int k = 36; k <= 84; k += 12) {
            fresh();
            s_s->p.v[WP_A_WARP] = (int16_t)w; s_s->p.v[WP_A_AMT] = 400;
            wt_note_on(s_s, k, 127); take(0, 8192 + FN); spectrum(8192);
            m = fmax(m, between(key_hz(k) * (w >= WW_FMSUB ? .5 : 1), 16000));
        }
        printf("  wt: warp %-9s of a sine at 40%%, keys 36-84: %.1f dB\n", nm[w], m);
        AG_CHECK(m < (w == WW_SYNC ? -30 : -45));
    }
}

/* the largest step from one sample to the next: a click is a step that the wave has not of its own */
static int step(int from, int n) { int m = 0; for (int i = from + 1; i < from + n; i++) for (int c = 0; c < 2; c++) { const int d = abs(s_pcm[2 * i + c] - s_pcm[2 * i - 2 + c]); if (d > m) m = d; } return m; }
static void test_clicks(void)
{
    /* A sine of 110 Hz moves by 1.6 % of its height a sample at most; whatever moves faster is a click. */
    table(0, "sin(t)", 0); table(1, "sin(t)", 0);
    for (int phase = 0; phase <= 500; phase += 250) {
        fresh();
        s_s->p.v[WP_A_PHASE] = (int16_t)phase; s_s->p.v[WP_E1_ATT] = 0; s_s->p.v[WP_E1_REL] = 0;
        wt_note_on(s_s, 45, 127); take(0, 8192); const int held = step(6000, 2000);
        wt_note_off(s_s, 45); take(8192, 8192);
        const int down = step(0, 1000), up = step(8192, 1000);
        /* the shortest ramp there is, 64 samples: about one step of the sine more */
        if (down > held * 3 || up > held * 3) printf("  phase %d: held %d, down %d, up %d\n", phase, held, down, up);
        AG_CHECK(held > 100 && down < held * 3 && up < held * 3);
    }
    /* a key taken away because there are too many */
    fresh(); s_s->p.v[WP_POLY] = 2; s_s->p.v[WP_E1_ATT] = 200;
    wt_note_on(s_s, 45, 127); wt_note_on(s_s, 45 + 12, 127); take(0, 32000); const int two = step(20000, 12000);
    wt_note_on(s_s, 50, 127); take(32000, 1024);
    AG_CHECK(step(32000, 1024) < two * 2);
    AG_CHECK_INT(s_s->sounding, 2);
    /* every knob from one end to the other while a note sounds */
    static const char *const from = "a.on"; (void)from;
    for (int i = 0; i < WT_NP; i++) {
        const wt_param *q = &wt_params[i];
        if (q->kind == WK_INT || q->kind == WK_ENUM || q->kind == WK_ONOFF || q->kind == WK_NOTE) continue;
        if (i == WP_TEMPO || (i >= WP_L1_RATE && i < WP_M1)) continue;
        fresh();
        s_s->p.v[WP_B_ON] = 1; s_s->p.v[WP_SUB_ON] = 1; s_s->p.v[WP_F1_ON] = 1; s_s->p.v[WP_F2_ON] = 1; s_s->p.v[WP_F2_CUT] = 700; s_s->p.v[WP_E1_SUS] = 1000;
        s_s->p.v[WP_VOL] = 500;
        if (i >= WP_D_ON) for (int k = 0; k < WT_NP; k++) if (k >= WP_D_ON && wt_params[k].kind == WK_ONOFF && k != WP_Y_SYNC && wt_params[k].key[0] == q->key[0]) s_s->p.v[k] = 1;
        s_s->p.v[i] = q->least;
        wt_note_on(s_s, 45, 127); take(0, 44096); const int a = step(30000, 14000);
        s_s->p.v[i] = q->most; take(44096, 44096); const int b = step(44096 + 30000, 14000);
        s_s->p.v[i] = q->least; take(88192, 32000);
        const int m = step(44096, 4000) > step(88192, 4000) ? step(44096, 4000) : step(88192, 4000), calm = (a > b ? a : b) + 60;
        if (m > calm * 3) printf("  wt: %s jumps by %d where the sound itself moves by %d\n", q->key, m, calm);
        AG_CHECK(m <= calm * 3);
    }
}

/* a filter does what it says: 40 dB, 24 dB an octave, and it opens where it is told */
static void test_filter(void)
{
    static const struct { int type; double low, at, high; } k[] = { /* two octaves below, at, two above 1280 Hz */
        { WF_LP12, 0, -3, -24 }, { WF_LP24, 0, -3, -48 }, { WF_HP12, -24, -3, 0 }, { WF_HP24, -48, -3, 0 }, { WF_LADDER, -1, -12, -49 }, { WF_BP12, -10, 0, -10 } };
    table(0, "sin(t)", 0);
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) for (int o = -1; o <= 1; o++) {
        double a[2];
        for (int on = 0; on < 2; on++) {
            fresh();
            s_s->p.v[WP_F1_ON] = (int16_t)on; s_s->p.v[WP_F1_TYPE] = (int16_t)k[i].type; s_s->p.v[WP_F1_CUT] = 600; s_s->p.v[WP_F1_RES] = (int16_t)(k[i].type == WF_LADDER ? 0 : k[i].type == WF_LP24 || k[i].type == WF_HP24 ? 600 : 300); s_s->p.v[WP_E1_SUS] = 1000;
            wt_note_on(s_s, 87 + 24 * o, 127); take(0, 8192 + FN); spectrum(8192);
            a[on] = db(near_hz(key_hz(87 + 24 * o)));
        }
        const double want = o < 0 ? k[i].low : o ? k[i].high : k[i].at, got = a[1] - a[0];
        if (fabs(got - want) > (o ? 3.5 : 3.0)) printf("  wt: filter %d, %d octaves: %.1f dB, wanted %.1f\n", k[i].type, 2 * o, got, want);
        AG_CHECK(fabs(got - want) <= (o ? 3.5 : 3.0));
    }
}

static double rms(int from, int n) { double e = 0; for (int i = from; i < from + n; i++) e += (double)s_pcm[2 * i] * s_pcm[2 * i]; return sqrt(e / n) / 32768; }
static void test_matrix(void)
{
    table(0, "saw(x)", 0);
    /* wheel to pitch, 12 of 100 semitones: an octave up */
    fresh(); s_s->p.slot[0] = (wt_slot){ WS_WHEEL, WP_PITCH, 0, 0, 12 };
    s_s->wheel = 1; wt_note_on(s_s, 57, 127); take(0, 8192 + FN); spectrum(8192);
    AG_CHECK(near_hz(440) > .05 && near_hz(220) < near_hz(440) * .01);
    /* the same as bipolar with the wheel down is an octave down; and `via` closes it */
    s_s->p.slot[0].flags = WT_BIPOLAR; s_s->wheel = 0; take(0, 8192 + FN); spectrum(8192); AG_CHECK(near_hz(110) > .05);
    s_s->p.slot[0].via = WS_M1; take(0, 8192 + FN); spectrum(8192); AG_CHECK(near_hz(220) > .05);
    /* a square LFO on loudness: loud and silent by turns */
    fresh(); s_s->p.slot[3] = (wt_slot){ WS_LFO2, WP_A_LEVEL, 0, 0, -100 }; wt_shape_set(&s_s->p.shape[1], 4);
    s_s->p.v[WP_L2_SYNC] = 1; s_s->p.v[WP_L2_DIV] = 7; s_s->p.v[WP_TEMPO] = 60; s_s->p.v[WP_E1_SUS] = 1000; /* a second */
    wt_note_on(s_s, 57, 127); take(0, RATE * 2);
    AG_CHECK(rms(4000, 14000) < 1e-3 && rms(26000, 14000) > .05 && rms(48000, 14000) < 1e-3);
    /* a slot emptied leaves nothing behind */
    s_s->p.slot[3].src = 0; take(0, RATE); AG_CHECK(rms(0, 8000) > .03 && rms(26000, 8000) > .05);
}
static void test_voices(void)
{
    table(0, "saw(x)", 0);
    fresh(); s_s->p.v[WP_E1_REL] = 100;
    for (int k = 0; k < 40; k++) { wt_note_on(s_s, 40 + k, 90); take(0, 640); AG_CHECK(s_s->sounding <= 8); }
    for (int k = 0; k < 40; k++) wt_note_off(s_s, 40 + k);
    take(0, RATE); AG_CHECK_INT(s_s->sounding, 0); AG_CHECK_INT(step(RATE - 1000, 900), 0);
    /* seven saws are not an even step apart: evenly, all their beats come round together, over and over */
    fresh(); s_s->p.v[WP_A_UNI] = 7; s_s->p.v[WP_A_DET] = 500; wt_note_on(s_s, 57, 100); take(0, 640);
    {
        const wt_oscs *o = &s_s->v[s_s->last].o[0];
        uint32_t       was[7];
        float          step_[6];
        for (int i = 0; i < 7; i++) was[i] = o->ph[i];
        take(0, 64);
        for (int i = 0; i < 6; i++) { step_[i] = (float)(int32_t)((o->ph[i + 1] - was[i + 1]) - (o->ph[i] - was[i])); AG_CHECK(step_[i] > 0); }
        AG_CHECK(step_[1] < step_[0] * 1.05f && step_[2] < step_[1] * .6f && step_[3] < step_[4] * .6f);
    }
    /* a core that cannot keep up: those that sound already go as well, without a click, and the newest stay */
    fresh(); for (int k = 0; k < 6; k++) wt_note_on(s_s, 40 + k, 90);
    take(0, 6400); AG_CHECK_INT(s_s->sounding, 6);
    s_s->limit = 2; take(0, 640); AG_CHECK_INT(s_s->sounding, 2);
    { int kept = 0; for (int i = 0; i < WT_POLY + 4; i++) if (s_s->v[i].st == 1) kept += s_s->v[i].key == 44 || s_s->v[i].key == 45; AG_CHECK_INT(kept, 2); }
    s_s->limit = WT_POLY;
    /* one voice: the key still held comes back */
    fresh(); s_s->p.v[WP_MODE] = 2;
    wt_note_on(s_s, 45, 100); take(0, 6400); wt_note_on(s_s, 57, 100); take(0, 8192 + FN); spectrum(8192);
    AG_CHECK_INT(s_s->sounding, 1); AG_CHECK(near_hz(220) > .05 && near_hz(110) < .002);
    wt_note_off(s_s, 57); take(0, 8192 + FN); spectrum(8192); AG_CHECK(near_hz(110) > .05);
    wt_note_off(s_s, 45); take(0, RATE * 2); AG_CHECK_INT(s_s->sounding, 0);
    /* glide: half way in half the time */
    fresh(); s_s->p.v[WP_MODE] = 2; s_s->p.v[WP_GLIDE] = 464; /* 1 s */
    wt_note_on(s_s, 48, 100); take(0, 640); wt_note_on(s_s, 60, 100); take(0, RATE / 2 / 64 * 64);
    AG_CHECK(fabs(s_s->v[s_s->last].note - 54) < .3);
    /* pedal */
    fresh(); wt_pedal(s_s, 1); wt_note_on(s_s, 60, 90); wt_note_off(s_s, 60); take(0, 6400); AG_CHECK_INT(s_s->v[s_s->last].st, 1); wt_pedal(s_s, 0); take(0, 640); AG_CHECK_INT(s_s->v[s_s->last].st, 2);
}

/* any patch at all: it does not break, does not go over full scale, and falls silent */
static void test_any(void)
{
    static const char *const f[] = { "saw(x)*(1-w)+sqr(x)*w", "noise()", "fold(sin(t)*(1+8*w))" };
    uint32_t r = 2026;
    double   loud = 0;
    for (int i = 0; i < 2; i++) table(i, f[i ? 2 : 0], 0);
    for (int round = 0; round < 120; round++) {
        fresh();
        for (int i = 0; i < WT_NP; i++) { const wt_param *q = &wt_params[i]; if (wt_rand(&r) % 3) s_s->p.v[i] = (int16_t)(q->least + (int)(wt_rand(&r) % (uint32_t)(q->most - q->least + 1))); }
        s_s->p.v[WP_VOL] = 1000; s_s->p.v[WP_E1_REL] = 200; s_s->p.v[WP_R_DECAY] = 100; s_s->p.v[WP_Y_FB] = 100;
        for (int i = 0; i < WT_SLOTS; i++) { int d; do d = (int)(wt_rand(&r) % WT_NP); while (!wt_params[d].full); if (d == WP_E1_REL || d == WP_R_DECAY || d == WP_Y_FB) continue; s_s->p.slot[i] = (wt_slot){ (uint8_t)(wt_rand(&r) % WT_NSRC), (uint8_t)d, (uint8_t)(wt_rand(&r) % 4 ? 0 : wt_rand(&r) % WT_NSRC), (uint8_t)(wt_rand(&r) & 1), (int8_t)((int)(wt_rand(&r) % 201) - 100) }; }
        s_s->wheel = wt_rand1(&r); s_s->bend = wt_rand1(&r) * 2 - 1;
        for (int k = 0; k < 6; k++) { wt_note_on(s_s, 24 + (int)(wt_rand(&r) % 90), 1 + (int)(wt_rand(&r) % 127)); take(0, 6400); loud = fmax(loud, rms(0, 6400)); }
        for (int i = 0; i < WT_POLY + 4; i++) for (int k = 0; k < 2; k++) for (int j = 0; j < 8; j++) if (!(fabs(s_s->v[i].f[k].s[0][j]) < 1e4)) { printf("  wt: round %d: filter type %d runs away\n", round, s_s->p.v[k ? WP_F2_TYPE : WP_F1_TYPE]); AG_CHECK(0); j = 8; }
        wt_quiet(s_s, 0);
        for (int k = 0; k < 8; k++) { take(0, TAKE); if (!s_s->sounding && step(TAKE - 2000, 2000) <= 3) break; }
        if (s_s->sounding || step(TAKE - 2000, 2000) > 3) { printf("  wt: round %d is not silent: %d voices, step %d\n", round, s_s->sounding, step(TAKE - 2000, 2000)); AG_CHECK(0); }
    }
    printf("  wt: 120 random patches: the loudest %.2f RMS, none over full scale\n", loud);
}
static void test_preset(void)
{
    static wt_preset a, b;
    static char      t[4096];
    uint32_t         r = 77;
    wt_preset_init(&a);
    for (int i = 0; i < WT_NP; i++) a.p.v[i] = (int16_t)(wt_params[i].least + (int)(wt_rand(&r) % (uint32_t)(wt_params[i].most - wt_params[i].least + 1)));
    a.p.slot[0] = (wt_slot){ WS_LFO1, WP_F1_CUT, WS_WHEEL, WT_BIPOLAR, -35 }; a.p.slot[1] = (wt_slot){ WS_ENV2, WP_A_POS, 0, 0, 100 };
    wt_shape_set(&a.p.shape[2], 5);
    strcpy(a.name, "Проба"); a.osc[1].kind = WTS_WAV; a.osc[1].size = 600; strcpy(a.osc[1].text, "A:\\X=1.WAV"); strcpy(a.sample, "C:\\R.WAV");
    const int n = wt_preset_write(&a, t, sizeof t);
    AG_CHECK(n > 0); AG_CHECK(wt_preset_read(&b, t, n));
    AG_CHECK(!memcmp(a.p.v, b.p.v, sizeof a.p.v)); AG_CHECK(!memcmp(a.p.slot, b.p.slot, sizeof a.p.slot)); AG_CHECK(!memcmp(a.p.shape, b.p.shape, sizeof a.p.shape));
    AG_CHECK_STR(b.name, a.name); AG_CHECK_STR(b.osc[1].text, a.osc[1].text); AG_CHECK_INT(b.osc[1].size, 600); AG_CHECK_INT(b.osc[1].kind, WTS_WAV); AG_CHECK_STR(b.sample, a.sample);
    AG_CHECK_INT(wt_preset_write(&a, t, 100), 0); AG_CHECK(!wt_preset_read(&b, "RIFF....", 8));
    for (int i = 0; i < 20000; i++) { t[wt_rand(&r) % (uint32_t)n] = (char)wt_rand(&r); if (i % 50 == 0) (void)wt_preset_write(&a, t, sizeof t); (void)wt_preset_read(&b, t, n); }
    /* no two numbers of one name */
    for (int i = 0; i < WT_NP; i++) AG_CHECK_INT(wt_param_by_key(wt_params[i].key, (int)strlen(wt_params[i].key)), i);
}

/* what it comes with: every line is understood, every sound sounds, none is too loud, all end */
static void test_factory(void)
{
    static wt_preset p;
    for (int i = 0; i < wt_nftables; i++) { AG_CHECK(strlen(wt_ftables[i].text) < sizeof p.osc[0].text); table(0, wt_ftables[i].text, wt_ftables[i].partials); }
    for (int i = 0; i < wt_nfpresets; i++) {
        for (int en = 0; en < 2; en++) { static wt_preset q; AG_CHECK(wt_fpreset_get(i, en, &q)); AG_CHECK_STR(q.name, en ? wt_fpresets[i].en : wt_fpresets[i].ru); } /* whole */
        AG_CHECK(wt_fpreset_get(i, 0, &p)); AG_CHECK(wt_fpreset_get(i, 1, &p));
        int mods = 0, slots = 0;
        for (const char *q = wt_fpresets[i].text; *q;) {
            const char *e = strchr(q, '\n'), *k = memchr(q, '=', (size_t)(e - q));
            if (!strncmp(q, "mod=", 4)) mods++; else if (strncmp(q, "osc", 3) && strncmp(q, "lfo", 3)) AG_CHECK(wt_param_by_key(q, (int)(k - q)) >= 0);
            q = e + 1;
        }
        for (int k = 0; k < WT_SLOTS; k++) slots += p.p.slot[k].src != 0;
        AG_CHECK_INT(slots, mods);
        for (int o = 0; o < 2; o++) table(o, p.osc[o].text, p.osc[o].kind == WTS_PARTIALS);
        fresh(); s_s->p = p.p;
        wt_note_on(s_s, 45, 100); take(0, TAKE);
        const double a = rms(0, TAKE);
        if (a < .008) printf("  wt: %s is silent: %f\n", p.name, a);
        AG_CHECK(a >= .008);
        wt_quiet(s_s, 1); take(0, 640); AG_CHECK_INT(s_s->sounding, 0);
    }
}

/* One click into the room.  Soon it is as dense as noise - no single echoes are
 * heard - and the tail does not come round again: that is the ringing. */
static void room_run(float *to, int blocks, int click)
{
    static float l[64], r[64];
    for (int b = 0; b < blocks; b++) {
        for (int i = 0; i < 64; i++) l[i] = r[i] = 0;
        if (!b && click) l[0] = r[0] = 1;
        wt_fx_run(s_s, l, r);
        if (to) for (int i = 0; i < 64; i++) to[b * 64 + i] = b ? l[i] : 0;
    }
}
static void test_room(void)
{
    enum { N = 64 * 700 };
    float *x = malloc(N * sizeof *x);
    table(0, "sin(t)", 0); table(1, "sin(t)", 0);
    for (int size = 300; size <= 900; size += 300) {
        fresh(); s_s->p.v[WP_R_ON] = 1; s_s->p.v[WP_R_SIZE] = (int16_t)size; s_s->p.v[WP_R_DECAY] = 600; s_s->p.v[WP_R_MIX] = 1000;
        take(0, 640); room_run(x, N / 64, 1);
        const int at = RATE * 8 / 100, w = 441;
        double    q = 0, top = 0, all = 0;
        int       out = 0;
        for (int i = at - w; i < at + w; i++) q += x[i] * x[i];
        q = sqrt(q / (2 * w));
        for (int i = at - w; i < at + w; i++) out += fabs(x[i]) > q;
        const double dense = out / (2. * w) / .3173;
        const int    from = RATE / 5, n = 12000;
        for (int i = 0; i < n + 4000; i++) x[i] = x[from + i] * (float)exp((from + i) * 6.9 / (RATE * 3.));
        for (int i = 0; i < n; i++) all += x[i] * x[i];
        for (int d = 300; d < 4000; d++) { double c = 0; for (int i = 0; i < n; i++) c += x[i] * x[i + d]; if (fabs(c) > top) top = fabs(c); }
        printf("  wt: room %d: density %.2f after 80 ms (noise: 1), repeats itself %.2f\n", size, dense, top / all);
        AG_CHECK(dense > .75); AG_CHECK(top / all < .3);
        /* off, and on again: nothing is left of what was there */
        s_s->p.v[WP_R_ON] = 0; take(0, 64 * 90); s_s->p.v[WP_R_ON] = 1; take(0, 640); room_run(x, 400, 0);
        double left = 0; for (int i = 0; i < 400 * 64; i++) left = fmax(left, fabs(x[i]));
        AG_CHECK(left < 1e-5);
    }
    free(x);
}

/* Two cores play what one plays, a block later: every factory sound, with a
 * helper that is there at once and with one that comes when it is waited for. */
static int  s_lazy, s_called;
static void pair_call(void *a) { (void)a; s_called++; if (!s_lazy) wt_help(s_s); }
static void pair_rest(void) { wt_help(s_s); }
static void test_pair(void)
{
    enum { N = 64 * 200 };
    static wt_preset p;
    static int16_t   one[2 * N];
    static void     *second;
    if (!second) second = malloc(65536);
    for (int i = 0; i < wt_nfpresets; i++) {
        AG_CHECK(wt_fpreset_get(i, 1, &p));
        for (int o = 0; o < 2; o++) table(o, p.osc[o].text, p.osc[o].kind == WTS_PARTIALS);
        for (int way = 0; way < 3; way++) {
            fresh(); s_s->p = p.p; take(0, 64 * 40);
            if (way) { wt_cache_give(s_s, 1, second, 65536); s_s->rest = pair_rest; s_lazy = way == 2; s_called = 0; wt_pair(s_s, pair_call, NULL); }
            /* the effects have a clock of their own, and with two cores it is a block ahead of the voices:
             * by that a moving knob differs (-53 dB in Riser, the rest under -60) */
            else { float l[64] = { 0 }, r[64] = { 0 }; wt_fx_run(s_s, l, r); }
            for (int k = 0; k < 3; k++) wt_note_on(s_s, 45 + 7 * k, 100);
            take(0, N);
            if (!way) { memcpy(one, s_pcm, sizeof one); continue; }
            double off = 0, all = 0;
            for (int k = 0; k < 2 * (N - 64); k++) { const double d = s_pcm[k + 128] - one[k]; off += d * d; all += (double)one[k] * one[k]; }
            if (off > all * 1e-5) printf("  wt: %s, two cores %d: off by %.1f dB\n", p.name, way, 10 * log10(off / all));
            AG_CHECK(off <= all * 1e-5); AG_CHECK(s_called > 0);
            for (int k = 0; k < 128; k++) AG_CHECK_INT(s_pcm[k], 0);
        }
    }
    free(second); second = 0;
}

/* Fewer saws in a unison while it sounds: no louder, no quieter, no wider or
 * narrower, and no click on the way - down, down again and all the way back. */
static void test_thin(void)
{
    enum { N = 64 * 1200 };
    table(0, "saw(x)", 0);
    for (int uni = 4; uni <= WT_UNI; uni++) for (int wide = 0; wide < 2; wide++) {
        double loud[4], step[4];
        for (int way = 0; way < 4; way++) { /* 7 all the way, 5, 3, and one after another every 40 ms */
            fresh();
            s_s->p.v[WP_A_UNI] = (int16_t)uni; s_s->p.v[WP_A_DET] = 400; s_s->p.v[WP_A_WIDTH] = (int16_t)(wide * 1000); s_s->p.v[WP_E1_SUS] = 1000;
            s_s->thin = way == 1 ? 5 : way == 2 ? 3 : WT_UNI;
            wt_note_on(s_s, 57, 127);
            for (int b = 0; b < N / 64; b++) { if (way == 3 && b % 28 == 0) s_s->thin = (int[]){ WT_UNI, 5, 3, 5 }[b / 28 % 4]; wt_render(s_s, s_pcm + 128 * b, 64); }
            loud[way] = 0; step[way] = 0;
            for (int i = 8192; i < N - 1; i++) { loud[way] += (double)s_pcm[2 * i] * s_pcm[2 * i]; const double d = s_pcm[2 * i + 2] - s_pcm[2 * i]; step[way] += fabs(d) > 3000 ? 1 : 0; }
        }
        for (int way = 1; way < 4; way++) {
            const double d = 10 * log10(loud[way] / loud[0]);
            if (fabs(d) > 1.6) printf("  wt: %d saws, wide %d, way %d: %.1f dB\n", uni, wide, way, d);
            AG_CHECK(fabs(d) < 1.6);
        }
        AG_CHECK(step[3] <= 1.35 * wt_max((float)step[0], wt_max((float)step[1], (float)step[2])) + 20);
    }
}

/* in parts, so that they can also be run beside each other */
int wt_test_part(int i)
{
    static void (*const k[])(void) = { test_math, test_expr, test_table, test_wav, test_alias, test_clicks, test_filter, test_matrix, test_voices, test_preset, test_any, test_factory, test_room, test_pair, test_thin };
    if (i >= (int)(sizeof k / sizeof k[0])) return 0;
    ready();
    k[i]();
    for (int o = 0; o < 2; o++) { free(s_t[o].d); s_t[o].d = 0; }
    return 1;
}
void run_wt_tests(void)
{
    for (int i = 0; wt_test_part(i); i++) { }
    free(s_s); free(s_slow); free(s_fast[0]); free(s_pcm); s_s = 0;
}
