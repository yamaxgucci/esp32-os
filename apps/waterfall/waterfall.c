/*
 * WATERFAL - the whole 2.4 GHz band, as this board's own receiver hears it.
 *
 *   waterfal [seconds]      a tap, or any key but F, leaves
 *
 * One tuning is enough: 80 MHz around 2442 are all thirteen Wi-Fi channels,
 * four pixels a megahertz.  On top the band now, with its recent peaks; under
 * it the past, the newest line first.  A line is the strongest of the shots
 * taken for it, each measured against its own noise (the receiver changes its
 * gain between shots).  The shots are 51 us each and about seventy a second,
 * so most of what is short is missed.
 *
 * The receiver's own whistles are taken out: they never pause and they are
 * narrow.  Both, because a download never pauses either - the quietest each
 * column has ever been, taken as its zero, hid one that was running when the
 * program began.  So only what stands above the 12 MHz around it is taken
 * out.  A narrow transmitter without a pause goes with it; F shows all.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#define AG_APP_ABI_MINOR 83u
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>

#include "font8x8.h"

AG_APP_SIZED("WATERFAL", "1.0", "argon", AG_AXE_NEEDS_GFX | AG_AXE_WANT_XIP, 6 * 1024, 4 * 1024);

#define N        256 /* bins, and the columns of a line */
#define SHOT     4096
#define W        320
#define H        240
#define ROWS     144
#define TOP      80
#define SPEC_TOP 32
#define SPEC_H   46
#define BAND     8
#define LOW_MHZ  2402
#define LINE_MS  45
#define AROUND   20 /* columns each side: 12.8 MHz in all */
#define ZERO     64 /* half decibels: a level equal to the shot's noise */

typedef struct {
    float    re[N], im[N], win[N], cs[N / 2], sn[N / 2], top[N];
    uint8_t  line[N], peak[N];
    uint8_t  least[N]; /* the quietest a column has ever been */
    uint8_t  zero[N];  /* what a column is measured from */
    uint16_t pal[64];
    uint16_t px[W * BAND];
} state;

static state   *s;
/* The past, a ring of ROWS lines of N levels.  In pieces: the receiver leaves
 * the memory in pieces, and one of 36 KB is not among them. */
#define PIECE 16 /* lines */
static uint8_t *s_past[ROWS / PIECE];
static uint8_t *past(int line) { return s_past[line / PIECE] + line % PIECE * N; }
static int      s_next, s_raw;

/* 20 log10(x) for x >= 1, to a tenth */
static float db2(float x)
{
    union { float f; uint32_t u; } v = { x };
    const int e = (int)(v.u >> 23) - 127;
    v.u = (v.u & 0x7fffffu) | 0x3f800000u;
    const float m = v.f;
    return 6.0206f * ((float)e + (-0.33333f * m + 2.0f) * m - 1.66667f);
}

static void tables(void)
{
    /* one step round the circle, over and over */
    const double c1 = 0.99969881869620422, s1 = 0.024541228522912288;
    double c = 1, sn = 0;
    for (int i = 0; i < N; i++) {
        s->win[i] = (float)(0.5 - 0.5 * c);
        if (i < N / 2) { s->cs[i] = (float)c; s->sn[i] = (float)sn; }
        const double t = c * c1 - sn * s1;
        sn = sn * c1 + c * s1;
        c = t;
    }
    static const uint8_t stop[5][3] = { {0, 0, 24}, {0, 40, 150}, {0, 190, 200}, {255, 220, 40}, {255, 40, 20} };
    for (int i = 0; i < 64; i++) {
        int k[3];
        for (int j = 0; j < 3; j++) k[j] = (stop[i / 16][j] * (16 - i % 16) + stop[i / 16 + 1][j] * (i % 16)) / 16;
        s->pal[i] = (uint16_t)((k[0] >> 3) << 11 | (k[1] >> 2) << 5 | k[2] >> 3);
    }
}

static void fft(float *re, float *im)
{
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        const int half = len >> 1, step = N / len;
        for (int i = 0; i < N; i += len) for (int k = 0; k < half; k++) {
            const float c = s->cs[k * step], sn = s->sn[k * step];
            const int   a = i + k, b = a + half;
            const float r = re[b] * c + im[b] * sn, m = im[b] * c - re[b] * sn;
            re[b] = re[a] - r; im[b] = im[a] - m;
            re[a] += r; im[a] += m;
        }
    }
}

/* One shot into s->line, which keeps the strongest. */
static void hear(const uint32_t *iq)
{
    memset(s->top, 0, sizeof s->top);
    for (int at = 0; at < SHOT; at += N) {
        for (int i = 0; i < N; i++) {
            s->re[i] = (float)ag_sdr_i(iq[at + i]) * s->win[i];
            s->im[i] = (float)ag_sdr_q(iq[at + i]) * s->win[i];
        }
        fft(s->re, s->im);
        for (int i = 0; i < N; i++) {
            const float p = s->re[i] * s->re[i] + s->im[i] * s->im[i];
            if (p > s->top[i]) s->top[i] = p;
        }
    }
    uint8_t  lev[N];
    uint16_t count[256];
    int      mid = 0, seen = 0;
    memset(count, 0, sizeof count);
    for (int i = 0; i < N; i++) {
        const int v = s->top[i] < 1 ? 0 : (int)db2(s->top[i]);
        count[lev[i] = (uint8_t)(v > 255 ? 255 : v)]++;
    }
    while ((seen += count[mid]) < N / 3) mid++; /* the noise: a third of the band is always quiet */
    for (int c = 0; c < N; c++) {
        const int v = lev[(N / 2 - c) & (N - 1)] - mid + ZERO; /* the band comes mirrored */
        const uint8_t b = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        if (b > s->line[c]) s->line[c] = b;
    }
}

static void set_zero(void)
{
    for (int c = 0; c < N; c++) {
        uint8_t   count[256];
        const int lo = c < AROUND ? 0 : c - AROUND, hi = c + AROUND >= N ? N - 1 : c + AROUND;
        int       seen = 0, mid = -1;
        memset(count, 0, sizeof count);
        for (int k = lo; k <= hi; k++) count[s->least[k]]++;
        while (seen * 2 <= hi - lo) seen += count[++mid];
        s->zero[c] = (uint8_t)(ZERO + (s->least[c] > mid ? s->least[c] - mid : 0));
    }
}

/* 0-63 over 32 dB, starting 3 dB above the column's own zero */
static int shade(int c, int v)
{
    const int over = v - (s_raw ? ZERO : s->zero[c]) - 6;
    return over < 0 ? 0 : over > 63 ? 63 : over;
}

/* 8x8 letters at twice the height; y0 is the first row of the band in s->px */
static void text(int y0, int x, int y, const char *t, uint16_t colour)
{
    for (; *t; t++, x += 8) for (int r = 0; r < BAND; r++) {
        const int at = y0 + r - y;
        if (at < 0 || at >= 16) continue;
        const uint8_t bits = k_font8x8[(uint8_t)*t][at / 2];
        for (int k = 0; k < 8; k++) if (bits >> k & 1 && x + k >= 0 && x + k < W) s->px[r * W + x + k] = colour;
    }
}

static void band(int y0)
{
    char n[5];
    memset(s->px, 0, sizeof s->px);
    if (y0 < SPEC_TOP) {
        text(y0, 0, 0, "2.4 GHz", 0xffff);
        if (s_raw) text(y0, 128, 0, "raw", 0xfd20);
        text(y0, 216, 0, "tap to exit", 0x8410);
        for (int ch = 1; ch <= 13; ch++) {
            n[0] = (char)(ch > 9 ? '1' : '0' + ch); n[1] = (char)(ch > 9 ? '0' + ch - 10 : 0); n[2] = 0;
            text(y0, (2407 + 5 * ch - LOW_MHZ) * 4 - (ch > 9 ? 8 : 4), 16, n, 0x07ff);
        }
        return;
    }
    if (y0 >= TOP + ROWS) {
        for (int mhz = 2410; mhz <= 2470; mhz += 20) {
            n[0] = '2'; n[1] = '4'; n[2] = (char)('0' + mhz / 10 % 10); n[3] = '0'; n[4] = 0;
            text(y0, (mhz - LOW_MHZ) * 4 - 16, TOP + ROWS, n, 0x8410);
        }
        return;
    }
    for (int r = 0; r < BAND; r++) {
        const int y = y0 + r;
        uint16_t *row = s->px + r * W;
        if (y >= TOP) {
            const uint8_t *l = past((s_next + 2 * ROWS - 1 - (y - TOP)) % ROWS);
            for (int x = 0; x < W; x++) { const int c = x * N / W; row[x] = s->pal[shade(c, l[c])]; }
        } else {
            const int up = SPEC_TOP + SPEC_H - y; /* 1.. from the bottom */
            for (int x = 0; up >= 1 && x < W; x++) {
                const int c = x * N / W;
                const int now = shade(c, s->line[c]) * SPEC_H / 63, top = shade(c, s->peak[c]) * SPEC_H / 63;
                row[x] = up <= now ? s->pal[8 + up * 55 / SPEC_H] : up == top ? 0x8410 : 0;
            }
        }
    }
}

static void draw(int from, int to)
{
    for (int y = from; y < to; y += BAND) {
        band(y);
        const ag_blit_t b = { .px = s->px, .stride = W * 2, .surf_w = W, .surf_h = H, .x = 0, .y = (uint16_t)y, .w = W, .h = BAND };
        (void)ag_gfx_present(&b);
    }
}

/* The program's own arena first - it is there anyway - then the system's. */
static void *get(size_t n)
{
    void *p = ag_malloc(n);
    if (!p) p = ag_malloc_caps(n, AG_MEM_FAST | AG_MEM_DMA);
    if (p) memset(p, 0, n);
    return p;
}

/* What a person can do about it, when the receiver is not to be had. */
static const char *why(ag_err_t e)
{
    switch (-e) {
    case AG_EBUSY: return "the radio is in use: type `wifi off` and start again";
    case AG_ENOMEM: return "not enough memory: close other programs and start again";
    default: return "the receiver did not start";
    }
}

static int run(const ag_sdr_api_t *sdr, uint32_t limit_ms)
{
    ag_gfxinfo_t info;
    uint32_t     lines = 0, shots = 0, bad = 0;
    int          quit = 0, down = 0, all = 1;

    if (ag_gfx_acquire(&info) != AG_OK) { ag_printf("waterfal: no screen\n"); return 1; }
    if (info.width != W || info.height != H) {
        ag_gfx_release();
        ag_printf("waterfal: needs a 320x240 screen\n");
        return 1;
    }
    const uint32_t t0 = ag_millis();
    while (!quit) {
        const uint32_t t1 = ag_millis();
        ag_heartbeat();
        memset(s->line, 0, sizeof s->line);
        do {
            const uint32_t *iq = NULL;
            shots++;
            if (sdr->capture(SHOT, 80, &iq) == AG_OK) hear(iq);
            else if (++bad > 100 && bad > shots / 2) quit = 1;
        } while (!quit && ag_millis() - t1 < LINE_MS);

        int quieter = 0;
        for (int c = 0; c < N; c++) if (s->line[c] < s->least[c]) { s->least[c] = s->line[c]; quieter = 1; }
        if (quieter) set_zero();
        for (int c = 0; c < N; c++) s->peak[c] = s->line[c] >= s->peak[c] ? s->line[c] : (uint8_t)(s->peak[c] - 1);
        memcpy(past(s_next), s->line, N);
        s_next = (s_next + 1) % ROWS;
        lines++;
        if (ag_focused()) { draw(all ? 0 : SPEC_TOP, all ? H : TOP + ROWS); all = 0; }

        ag_event_t ev;
        for (uint32_t wait = 10; ag_poll_event(&ev, wait); wait = 0) switch (ev.type) {
        case AG_EV_QUIT: quit = 1; break;
        case AG_EV_FOCUS_GAINED: (void)ag_gfx_acquire(&info); all = 1; break;
        /* on letting go: the finger that started this is not to end it, nor
         * is the one that ends it to press what is underneath */
        case AG_EV_POINTER_DOWN: down = 1; break;
        case AG_EV_POINTER_UP: quit |= down; break;
        case AG_EV_KEY_DOWN:
            if ((ev.key.unicode | 32) == 'f') { s_raw = !s_raw; all = 1; }
            else quit = 1;
            break;
        default: break;
        }
        if (limit_ms && ag_millis() - t0 > limit_ms) quit = 1;
    }
    const uint32_t ms = ag_millis() - t0;
    ag_gfx_release();
    ag_printf("waterfal: %u lines in %u ms, %u shots, %u bad\n", (unsigned)lines, (unsigned)ms, (unsigned)shots, (unsigned)bad);
    return bad ? 1 : 0;
}

int ag_main(int argc, char **argv)
{
    uint32_t secs = 0;
    for (const char *a = argc > 1 ? argv[1] : ""; *a >= '0' && *a <= '9'; a++) secs = secs * 10 + (uint32_t)(*a - '0');

    const ag_sdr_api_t *sdr = AG_HAS(ag_api(), sdr) ? ag_api()->sdr : NULL;
    if (!sdr) { ag_printf("waterfal: this board has no receiver to listen with\n"); return 1; }
    (void)ag_power_declare(AG_POWER_FIT_FULL_ONLY, "listens to the band");

    ag_err_t e = sdr->start(7);
    if (e == AG_OK) { /* after it: the receiver's memory has to be where it has to be */
        s = get(sizeof *s);
        int have = s != NULL;
        for (int i = 0; i < ROWS / PIECE; i++) have &= (s_past[i] = get(PIECE * N)) != NULL;
        if (!have) e = -AG_ENOMEM;
    }
    int code = 1;
    if (e == AG_OK) {
        memset(s->least, 255, N);
        memset(s->zero, ZERO, N);
        tables();
        code = run(sdr, secs * 1000);
    } else ag_printf("waterfal: %s\n", why(e));
    if (s) ag_free(s);
    for (int i = 0; i < ROWS / PIECE; i++) if (s_past[i]) ag_free(s_past[i]);
    sdr->stop();
    return code;
}
