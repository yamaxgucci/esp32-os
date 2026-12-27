/*
 * ArgonOS - sdr: what the radio's receiver hears, as a spectrum.
 *
 *   sdr show [seconds]               the waterfall, on the screen
 *   sdr [channel] [shots] [msps]     the probe: default 7 50 80
 *
 * The probe prints 64 numbers across the receiver's 80 MHz: the strongest
 * each slice was in any shot (m) and its average (a), in dB with no absolute
 * zero.  They run from the HIGHEST frequency to the lowest: this receiver
 * hears the band mirrored (measured 27 Dec 2026, one access point from five
 * tunings), so an offset of +x MHz in the samples is x MHz below the centre.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shell/cmd_sdr.h"

#include <argon/port/sdr.h>

#if AG_PORT_HAS_SDR

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <argon/console.h>
#include <argon/display.h>
#include <argon/draw.h>
#include <argon/net.h>
#include <argon/power.h>
#include <argon/port/mem.h>
#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/port/wifi.h>
#include <argon/shell.h>

#include "dev/font8x16.h"

#define N      256u
#define BANDS  64u
#define PER    (N / BANDS)
#define SHOT   4096u

typedef struct {
    float re[N], im[N];
    float win[N];
    float cs[N / 2u], sn[N / 2u];
    float max[N], sum[N];
} work_t;

static work_t *work_new(void)
{
    work_t *w = ag_port_alloc(sizeof *w, AG_MEM_FAST | AG_MEM_BYTE);
    if (w == NULL) {
        return NULL;
    }
    memset(w, 0, sizeof *w);
    for (uint32_t i = 0; i < N; i++) {
        w->win[i] = 0.5f - 0.5f * cosf(6.2831853f * (float)i / (float)N);
        if (i < N / 2u) {
            w->cs[i] = cosf(6.2831853f * (float)i / (float)N);
            w->sn[i] = sinf(6.2831853f * (float)i / (float)N);
        }
    }
    return w;
}

static void fft(work_t *w)
{
    for (uint32_t i = 1, j = 0; i < N; i++) {
        uint32_t bit = N >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            float t = w->re[i]; w->re[i] = w->re[j]; w->re[j] = t;
            t = w->im[i]; w->im[i] = w->im[j]; w->im[j] = t;
        }
    }
    for (uint32_t len = 2; len <= N; len <<= 1) {
        const uint32_t half = len >> 1, step = N / len;
        for (uint32_t i = 0; i < N; i += len) {
            for (uint32_t k = 0; k < half; k++) {
                const float c = w->cs[k * step], s = w->sn[k * step];
                const uint32_t a = i + k, b = a + half;
                const float r = w->re[b] * c + w->im[b] * s;
                const float m = w->im[b] * c - w->re[b] * s;
                w->re[b] = w->re[a] - r;
                w->im[b] = w->im[a] - m;
                w->re[a] += r;
                w->im[a] += m;
            }
        }
    }
}

static int db(float p) { return (p < 1.0f) ? 0 : (int)(10.0f * log10f(p)); }

static void print_bands(const char *tag, const float *p)
{
    for (uint32_t b = 0; b < BANDS; b++) {
        float v = 0.0f;
        for (uint32_t k = 0; k < PER; k++) {
            /* bin 0 is the centre */
            v += p[(b * PER + k + N / 2u) % N];
        }
        if (b % 8u == 0u) {
            ag_console_printf("%s%02u", tag, (unsigned)b);
        }
        ag_console_printf(" %d%s", db(v / (float)PER), (b % 8u == 7u) ? "\n" : "");
    }
}

/* ---- the waterfall -------------------------------------------------------
 *
 * One tuning is enough: 80 MHz around 2442 are the whole 2.4 GHz band, all
 * thirteen channels.  Four pixels a megahertz.  A line of the waterfall is
 * the strongest of the shots taken for it, each measured against its own
 * noise (the receiver changes its gain between shots).
 *
 * The receiver's own whistles are taken out: they never pause and they are
 * narrow.  Both, because a download never pauses either - the quietest each
 * column has ever been, taken as its zero, hid one that was running when the
 * waterfall began.  So only what stands above the 12 MHz around it is taken
 * out.  A narrow transmitter without a pause goes with it; `f` shows all.
 */
#define COLS     N
#define WF_W     320
#define WF_H     240
#define WF_ROWS  144u
#define WF_TOP   80
#define SPEC_TOP 32
#define SPEC_H   46
#define BAND_H   16
#define LOW_MHZ  2402
#define LINE_US  45000
#define AROUND   20 /* columns each side: 12.8 MHz in all */
#define ZERO     64 /* half decibels: a level equal to the shot's noise */

typedef struct {
    work_t        *w;
    uint8_t       *hist; /* WF_ROWS lines of COLS levels, a ring           */
    uint32_t       next; /* the line to be written                         */
    uint8_t        line[COLS], peak[COLS];
    uint8_t        least[COLS]; /* the quietest a column has ever been     */
    uint8_t        zero[COLS];  /* what a column is measured from          */
    bool           raw;
    uint16_t       pal[64];
    uint16_t       px[WF_W * BAND_H];
} show_t;

static void palette(uint16_t *pal)
{
    static const uint8_t stop[5][3] = {
        {0, 0, 24}, {0, 40, 150}, {0, 190, 200}, {255, 220, 40}, {255, 40, 20}};
    for (uint32_t i = 0; i < 64u; i++) {
        const uint32_t s = i / 16u, f = i % 16u;
        uint32_t       c = 0;
        for (uint32_t k = 0; k < 3u; k++) {
            c = (c << 8) | ((stop[s][k] * (16u - f) + stop[s + 1u][k] * f) / 16u);
        }
        pal[i] = ag_draw_rgb_to_565(c);
    }
}

/* One shot into show->line, which keeps the strongest. */
static void hear(show_t *t, const uint32_t *iq)
{
    work_t *const w = t->w;
    memset(w->max, 0, sizeof w->max);
    for (uint32_t at = 0; at < SHOT; at += N) {
        for (uint32_t i = 0; i < N; i++) {
            w->re[i] = (float)ag_sdr_i(iq[at + i]) * w->win[i];
            w->im[i] = (float)ag_sdr_q(iq[at + i]) * w->win[i];
        }
        fft(w);
        for (uint32_t i = 0; i < N; i++) {
            const float p = w->re[i] * w->re[i] + w->im[i] * w->im[i];
            w->max[i] = (p > w->max[i]) ? p : w->max[i];
        }
    }
    uint8_t  lev[N], count[256] = {0};
    uint32_t seen = 0;
    int      mid = 0;
    for (uint32_t i = 0; i < N; i++) {
        lev[i] = (uint8_t)((w->max[i] < 1.0f) ? 0.0f : 20.0f * log10f(w->max[i]));
        if (count[lev[i]] < 255u) {
            count[lev[i]]++;
        }
    }
    while (mid < 255 && (seen += count[mid]) < N / 3u) {
        mid++;
    }
    for (uint32_t c = 0; c < COLS; c++) {
        const int v = (int)lev[(N / 2u - c) % N] - mid + ZERO;
        const uint8_t b = (uint8_t)((v < 0) ? 0 : (v > 255) ? 255 : v);
        t->line[c] = (b > t->line[c]) ? b : t->line[c];
    }
}

/* The zeros again, after `least` changed. */
static void set_zero(show_t *t)
{
    for (int c = 0; c < (int)COLS; c++) {
        uint8_t  count[256] = {0};
        const int lo = (c < AROUND) ? 0 : c - AROUND;
        const int hi = (c + AROUND >= (int)COLS) ? (int)COLS - 1 : c + AROUND;
        int       seen = 0, mid = -1;
        for (int k = lo; k <= hi; k++) {
            count[t->least[k]]++;
        }
        while (seen * 2 <= hi - lo) {
            seen += count[++mid];
        }
        t->zero[c] = (uint8_t)(ZERO + ((t->least[c] > mid) ? t->least[c] - mid : 0));
    }
}

/* Level 0-63 over 32 dB, starting 3 dB above the column's own zero. */
static uint32_t shade(const show_t *t, uint32_t c, uint8_t v)
{
    const int over = (int)v - (t->raw ? ZERO : t->zero[c]) - 6;
    return (over <= 0) ? 0u : (over > 63) ? 63u : (uint32_t)over;
}

static void text(ag_draw_surf_t *s, int x, int y, const char *str, uint16_t c)
{
    (void)ag_draw_text8x16(s, x, y, ag_font8x16, str, c, 0, 1, -1);
}

static void draw_band(show_t *t, int y0, int h)
{
    ag_draw_surf_t s = {.pix = t->px, .w = WF_W, .h = WF_H,
                        .row0 = (uint16_t)y0, .rows = (uint16_t)h};
    memset(t->px, 0, sizeof t->px);
    if (y0 < SPEC_TOP) {
        char num[3];
        text(&s, 0, 0, "2.4 GHz", 0xffff);
        text(&s, 128, 0, t->raw ? "raw" : "", 0xfd20);
        text(&s, 216, 0, "tap to exit", 0x8410);
        for (int ch = 1; ch <= 13; ch++) {
            num[0] = (char)((ch > 9) ? '1' : '0' + ch);
            num[1] = (char)((ch > 9) ? '0' + ch - 10 : 0);
            num[2] = 0;
            text(&s, (2407 + 5 * ch - LOW_MHZ) * 4 - ((ch > 9) ? 8 : 4), 16, num,
                 0x07ff);
        }
    } else if (y0 >= WF_TOP + (int)WF_ROWS) {
        for (int mhz = 2410; mhz <= 2470; mhz += 20) {
            char num[5] = {'2', '4', (char)('0' + (mhz / 10) % 10), '0', 0};
            text(&s, (mhz - LOW_MHZ) * 4 - 16, WF_TOP + (int)WF_ROWS, num, 0x8410);
        }
    } else {
        for (int y = y0; y < y0 + h; y++) {
            uint16_t *const row = &t->px[(y - y0) * WF_W];
            if (y >= WF_TOP) {
                const uint32_t back = (uint32_t)(y - WF_TOP) + 1u;
                const uint8_t *l =
                    &t->hist[((t->next + WF_ROWS - back) % WF_ROWS) * COLS];
                for (uint32_t x = 0; x < WF_W; x++) {
                    const uint32_t c = x * COLS / WF_W;
                    row[x] = t->pal[shade(t, c, l[c])];
                }
            } else {
                const int up = SPEC_TOP + SPEC_H - y; /* 1.. from the bottom */
                for (uint32_t x = 0; up >= 1 && x < WF_W; x++) {
                    const uint32_t c = x * COLS / WF_W;
                    const int now = (int)shade(t, c, t->line[c]) * SPEC_H / 63;
                    const int top = (int)shade(t, c, t->peak[c]) * SPEC_H / 63;
                    row[x] = (up <= now)  ? t->pal[8 + up * 55 / SPEC_H]
                             : (up == top) ? 0x8410
                                           : 0;
                }
            }
        }
    }
}

static bool draw(show_t *t, int from, int to)
{
    for (int y = from; y < to; y += BAND_H) {
        draw_band(t, y, BAND_H);
        const ag_blit_t b = {.px = t->px, .stride = WF_W * 2u, .surf_w = WF_W,
                             .surf_h = WF_H, .x = 0, .y = (uint16_t)y,
                             .w = WF_W, .h = BAND_H};
        if (ag_gfx_api_table.present(&b) != AG_OK) {
            return false;
        }
    }
    return true;
}

static int show(int seconds)
{
    ag_port_wifi_status_t st;
    const bool was_off =
        ag_port_wifi_status(&st) != AG_OK || st.state == AG_WIFI_OFF;
    uint32_t     room = 0;
    ag_gfxinfo_t info;
    ag_err_t     err;

    ag_powerctl_bus_needed();
    err = ag_net_init();

    if (err == AG_OK) {
        err = ag_port_sdr_start(7);
    }
    if (err != AG_OK) {
        ag_console_printf("sdr: the radio is not free (%d); try `wifi off` first\n", (int)err);
        return 1;
    }
    show_t *t = ag_port_alloc(sizeof *t, AG_MEM_FAST | AG_MEM_BYTE);
    work_t *w = work_new();
    const char *why = NULL;
    if (t == NULL || w == NULL) {
        why = "no memory";
    } else if ((err = ag_gfx_api_table.acquire(&info)) != AG_OK) {
        why = "no screen";
    } else if (info.width != WF_W || info.height != WF_H) {
        ag_gfx_api_table.release();
        why = "the screen is not 320x240";
    }
    if (why != NULL) {
        ag_port_free(t);
        ag_port_free(w);
        ag_port_sdr_stop();
        ag_console_printf("sdr: %s\n", why);
        return 1;
    }
    memset(t, 0, sizeof *t);
    memset(t->least, 255, sizeof t->least);
    memset(t->zero, ZERO, sizeof t->zero);
    t->w = w;
    t->hist = ag_port_sdr_spare(&room);
    palette(t->pal);
    memset(t->hist, 0, WF_ROWS * COLS);

    uint32_t      lines = 0, shots = 0, bad = 0, sum[COLS / 8u] = {0};
    const int64_t began = ag_port_us();
    int64_t       drawing = 0;
    bool          run = true;
    ag_console_flush_input();
    (void)draw(t, 0, WF_H);
    while (run && !ag_shell_interrupted()) {
        const int64_t t0 = ag_port_us();
        memset(t->line, 0, sizeof t->line);
        do {
            const uint32_t *iq = NULL;
            shots++;
            if (ag_port_sdr_capture(SHOT, 80, &iq, NULL) == AG_OK) {
                hear(t, iq);
            } else if (++bad > 100u && bad > shots / 2u) {
                run = false;
            }
        } while (run && ag_port_us() - t0 < LINE_US);

        bool quieter = false;
        for (uint32_t c = 0; c < COLS; c++) {
            if (t->line[c] < t->least[c]) {
                t->least[c] = t->line[c];
                quieter = true;
            }
        }
        if (quieter) {
            set_zero(t);
        }
        for (uint32_t c = 0; c < COLS; c++) {
            t->peak[c] = (t->line[c] >= t->peak[c]) ? t->line[c]
                                                    : (uint8_t)(t->peak[c] - 1u);
            sum[c / 8u] += (t->line[c] > t->zero[c]) ? (uint32_t)(t->line[c] - t->zero[c]) : 0u;
        }
        memcpy(&t->hist[t->next * COLS], t->line, COLS);
        t->next = (t->next + 1u) % WF_ROWS;
        lines++;

        const int64_t t1 = ag_port_us();
        run = run && draw(t, SPEC_TOP, WF_TOP + (int)WF_ROWS);
        drawing += ag_port_us() - t1;

        ag_event_t ev;
        for (uint32_t wait = 10; ag_console_read_event(&ev, wait); wait = 0) {
            if (ev.type == AG_EV_QUIT || ev.type == AG_EV_POINTER_DOWN) {
                run = false;
            } else if (ev.type == AG_EV_KEY_DOWN) {
                if (ev.key.unicode == 'f' || ev.key.unicode == 'F') {
                    t->raw = !t->raw;
                    (void)draw(t, 0, SPEC_TOP);
                } else {
                    run = false;
                }
            }
        }
        if (seconds > 0 && ag_port_us() - began > (int64_t)seconds * 1000000) {
            run = false;
        }
    }
    const uint32_t ms = (uint32_t)((ag_port_us() - began) / 1000);
    ag_shell_clear_interrupted();
    ag_gfx_api_table.release();
    ag_port_sdr_stop();

    uint32_t best = 0;
    for (uint32_t i = 1; i < COLS / 8u; i++) {
        best = (sum[i] > sum[best]) ? i : best;
    }
    ag_console_printf("%u lines in %u ms, %u shots, %u bad, drawing %u ms a line\n",
                      (unsigned)lines, (unsigned)ms, (unsigned)shots,
                      (unsigned)bad,
                      (unsigned)(lines ? drawing / 1000 / lines : 0));
    ag_console_printf("busiest around %u MHz\n",
                      (unsigned)(LOW_MHZ + best * 5u / 2u + 1u));
    for (uint32_t i = 0; lines && i < COLS / 8u; i++) {
        ag_console_printf("%u%s", (unsigned)(sum[i] / lines / 16u),
                          (i % 16u == 15u) ? "\n" : " ");
    }
    ag_port_free(t);
    ag_port_free(w);
    if (was_off) {
        (void)ag_port_wifi_stop();
    }
    ag_console_puts("sdr end\n");
    return (bad == 0u) ? 0 : 1;
}

int ag_cmd_sdr(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "show") == 0) {
        return show((argc > 2) ? atoi(argv[2]) : 0);
    }
    const int channel = (argc > 1) ? atoi(argv[1]) : 7;
    const int shots = (argc > 2) ? atoi(argv[2]) : 50;
    const int msps = (argc > 3) ? atoi(argv[3]) : 80;

    if (channel < 1 || channel > 13 || shots < 1 ||
        (msps != 80 && msps != 40 && msps != 16)) {
        ag_console_puts("usage: sdr show [seconds] | [channel 1-13] [shots] [80|40|16]\n");
        return 1;
    }
    ag_err_t err = ag_net_init();
    if (err == AG_OK) {
        err = ag_port_sdr_start((uint8_t)channel);
    }
    if (err != AG_OK) {
        ag_console_printf("sdr: the radio is not free (%d); try `wifi off` first\n", (int)err);
        return 1;
    }
    work_t *w = work_new();
    if (w == NULL) {
        ag_port_sdr_stop();
        ag_console_puts("sdr: no memory\n");
        return 1;
    }

    unsigned good = 0, late = 0, torn = 0, clip = 0;
    uint32_t us_min = 0xffffffffu, us_max = 0;
    for (int s = 0; s < shots; s++) {
        const uint32_t *iq = NULL;
        uint32_t        us = 0;
        err = ag_port_sdr_capture(SHOT, (uint32_t)msps, &iq, &us);
        if (err != AG_OK) {
            if (err == -AG_EIO) { torn++; } else { late++; }
            continue;
        }
        good++;
        us_min = (us < us_min) ? us : us_min;
        us_max = (us > us_max) ? us : us_max;
        for (uint32_t at = 0; at < SHOT; at += N) {
            for (uint32_t i = 0; i < N; i++) {
                const int re = ag_sdr_i(iq[at + i]), im = ag_sdr_q(iq[at + i]);
                clip += (re >= 511 || re <= -512 || im >= 511 || im <= -512);
                w->re[i] = (float)re * w->win[i];
                w->im[i] = (float)im * w->win[i];
            }
            fft(w);
            for (uint32_t i = 0; i < N; i++) {
                const float p = w->re[i] * w->re[i] + w->im[i] * w->im[i];
                w->sum[i] += p;
                w->max[i] = (p > w->max[i]) ? p : w->max[i];
            }
        }
        if ((s & 7) == 7) {
            ag_port_task_delay(ag_port_ms_to_ticks(10));
        }
    }
    ag_port_sdr_stop();

    ag_console_printf("sdr ch %d centre %d MHz, %d MS/s\n", channel,
                      2407 + 5 * channel, msps);
    ag_console_printf("shots %d good %u late %u torn %u\n", shots, good, late,
                      torn);
    if (good != 0u) {
        ag_console_printf("%u samples in %u-%u us, clipped %u\n",
                          (unsigned)SHOT, (unsigned)us_min, (unsigned)us_max,
                          clip);
        for (uint32_t i = 0; i < N; i++) {
            w->sum[i] /= (float)(good * (SHOT / N));
        }
        print_bands("m", w->max);
        print_bands("a", w->sum);
    }
    ag_port_free(w);
    ag_console_puts("sdr end\n");
    return (good == (unsigned)shots) ? 0 : 1;
}

#endif /* AG_PORT_HAS_SDR */
