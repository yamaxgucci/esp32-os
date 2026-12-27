/*
 * ArgonOS - sdr: what the radio's receiver hears, as a spectrum.
 *
 *   sdr [channel] [shots] [msps]     default 7 50 80
 *
 * The probe; the picture is WATERFAL.AXE.  Prints 64 numbers across the
 * receiver's 80 MHz: the strongest each slice was in any shot (m) and its
 * average (a), in dB with no absolute zero.  They run from the HIGHEST frequency to the lowest: this receiver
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
#include <argon/power.h>
#include <argon/port/mem.h>
#include <argon/port/task.h>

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

int ag_cmd_sdr(int argc, char **argv)
{
    const int channel = (argc > 1) ? atoi(argv[1]) : 7;
    const int shots = (argc > 2) ? atoi(argv[2]) : 50;
    const int msps = (argc > 3) ? atoi(argv[3]) : 80;

    if (channel < 1 || channel > 13 || shots < 1 ||
        (msps != 80 && msps != 40 && msps != 16)) {
        ag_console_puts("usage: sdr [channel 1-13] [shots] [80|40|16]\n");
        return 1;
    }
    ag_powerctl_bus_needed();
    ag_err_t err = ag_port_sdr_start((uint8_t)channel);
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
