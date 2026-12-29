/*
 * ArgonOS - a USB sound card's descriptors, and the rate changer.
 *
 * The card is a headset adapter as they come: a control interface with a
 * speaker and a microphone, each behind its own feature unit, playback in 16
 * and in 24 bits, capture, and the volume keys.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <math.h>
#include <stdlib.h>

#include "../components/argon_port/idf/src/uac.h"

#include "test.h"

#define RATE3(r) (uint8_t)(r), (uint8_t)((r) >> 8), (uint8_t)((r) >> 16)

static const uint8_t k_card[] = {
    9, 2, 0, 0, 4, 1, 0, 0x80, 50,
    9, 4, 0, 0, 0, 1, 1, 0, 0,                        /* control              */
    10, 0x24, 1, 0, 1, 72, 0, 2, 1, 2,
    12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0,     /* 1: from the cable    */
    12, 0x24, 2, 4, 0x01, 0x02, 0, 1, 0, 0, 0, 0,     /* 4: the microphone    */
    9, 0x24, 3, 3, 0x02, 0x03, 0, 2, 0,               /* 3: phones, from 2    */
    9, 0x24, 3, 6, 0x01, 0x01, 0, 5, 0,               /* 6: to the cable      */
    8, 0x24, 6, 5, 4, 1, 3, 0,                        /* 5: the microphone's  */
    10, 0x24, 6, 2, 1, 1, 1, 2, 2, 0,                 /* 2: mute all, volume each */
    9, 4, 1, 0, 0, 1, 2, 0, 0,
    9, 4, 1, 1, 2, 1, 2, 0, 0,                        /* 24 bits, 48 only     */
    7, 0x24, 1, 1, 1, 1, 0,
    11, 0x24, 2, 1, 2, 3, 24, 1, RATE3(48000),
    9, 5, 0x01, 0x05, 0x26, 1, 1, 0, 0x81,
    7, 0x25, 1, 1, 0, 0, 0,
    9, 5, 0x81, 0x11, 3, 0, 1, 1, 0,
    9, 4, 1, 2, 2, 1, 2, 0, 0,                        /* 16 bits, both        */
    7, 0x24, 1, 1, 1, 1, 0,
    14, 0x24, 2, 1, 2, 2, 16, 2, RATE3(44100), RATE3(48000),
    9, 5, 0x01, 0x05, 0xC4, 0, 1, 0, 0x81,
    7, 0x25, 1, 1, 0, 0, 0,
    9, 5, 0x81, 0x11, 3, 0, 1, 1, 0,
    9, 4, 2, 0, 0, 1, 2, 0, 0,
    9, 4, 2, 1, 1, 1, 2, 0, 0,                        /* capture              */
    7, 0x24, 1, 6, 1, 1, 0,
    11, 0x24, 2, 1, 2, 2, 16, 1, RATE3(48000),
    9, 5, 0x83, 0x0D, 0xD0, 0, 1, 0, 0,
    7, 0x25, 1, 1, 0, 0, 0,
    9, 4, 3, 0, 1, 3, 0, 0, 0,                        /* the keys             */
    9, 0x21, 0x11, 1, 0, 1, 0x22, 47, 0,
    7, 5, 0x82, 3, 16, 0, 1,
};

static void test_card(void)
{
    uac_out_t o;
    AG_CHECK(uac_find_out(k_card, sizeof(k_card), 600, &o) == UAC_OK);
    AG_CHECK(o.itf == 1 && o.alt == 2 && o.ep == 0x01 && o.mps == 196);
    AG_CHECK(o.channels == 2 && o.bytes == 2 && o.rate_ctl);
    AG_CHECK(o.fb_ep == 0x81 && o.fb_mps == 3);
    AG_CHECK(o.rates == 2 && o.rate[0] == 44100 && o.rate[1] == 48000);
    AG_CHECK(o.ac_itf == 0 && o.fu == 2 && o.fu_mute == 1 && o.fu_vol == 6);
    AG_CHECK(uac_pick_rate(&o, 22050) == 44100);
    AG_CHECK(uac_pick_rate(&o, 24000) == 48000);
    AG_CHECK(uac_pick_rate(&o, 32000) == 44100);
    AG_CHECK(uac_pick_rate(&o, 48000) == 48000);
    AG_CHECK(uac_pick_rate(&o, 96000) == 48000);
    /* a host with small packets has nowhere to play, and says so */
    AG_CHECK(uac_find_out(k_card, sizeof(k_card), 128, &o) == UAC_NONE);
}

/* cut short or scrambled it may find nothing, but it must come back */
static void test_broken(void)
{
    uac_out_t o;
    uint8_t   b[sizeof(k_card)];
    for (uint32_t n = 0; n < sizeof(k_card); n++) {
        uint8_t *p = malloc(n ? n : 1); /* its own piece, so a step past it is seen */
        memcpy(p, k_card, n);
        (void)uac_find_out(p, n, 600, &o);
        free(p);
    }
    uint32_t r = 1;
    for (int t = 0; t < 20000; t++) {
        memcpy(b, k_card, sizeof(b));
        for (int k = 0; k < 4; k++) { r = r * 1664525u + 1013904223u; b[(r >> 8) % sizeof(b)] = (uint8_t)(r >> 24); }
        if (uac_find_out(b, sizeof(b), 600, &o) == UAC_OK) {
            AG_CHECK(o.ep != 0 && o.mps <= 600 && o.channels >= 1 && o.channels <= 2 && o.bytes >= 2 && o.bytes <= 4 && o.rates <= UAC_RATES);
        }
    }
}

/* a tone through the changer: how loud it comes out and what else does, in dB */
static void tone(uint32_t in, uint32_t out, double hz, uint32_t ppm, double *gain, double *rest)
{
    enum { N = 8000 };
    static int16_t x[N * 2], y[N * 8 * 2];
    int16_t       *h = malloc(uac_src_need(in, out) * sizeof(int16_t));
    uac_src_t      s;
    uint32_t       made = 0, at = 0;
    for (int i = 0; i < N; i++) { x[i * 2] = (int16_t)lrint(20000 * sin(6.283185307 * hz * i / in)); x[i * 2 + 1] = (int16_t)-x[i * 2]; }
    uac_src_init(&s, in, out, h);
    uac_src_slow(&s, ppm);
    hz *= 1 - ppm / 1e6; /* as much lower as it is longer */
    while (at < N) { /* in uneven pieces, as programs write */
        uint32_t n = (at * 7u) % 300u + 1u;
        n = n > N - at ? N - at : n;
        made += uac_src_run(&s, x + at * 2, &n, 2, y + made * 2, 128);
        at += n;
    }
    { uint32_t none = 0; made += uac_src_run(&s, x, &none, 2, y + made * 2, 128); } /* what the last full piece left */
    AG_CHECK(labs((long)made - (long)((double)N * out / in * (1 + ppm / 1e6))) <= 40); /* the filter's own length */
    double   a = 0, b = 0, e = 0, cc = 0, ss = 0, cs = 0; /* least squares: the piece is no whole number of periods */
    const int from = 400, to = (int)made - 400;
    for (int i = from; i < to; i++) { const double p = 6.283185307 * hz * i / out, c = cos(p), d = sin(p); a += y[i * 2] * c; b += y[i * 2] * d; cc += c * c; ss += d * d; cs += c * d; }
    { const double q = cc * ss - cs * cs, t = (a * ss - b * cs) / q; b = (b * cc - a * cs) / q; a = t; }
    for (int i = from; i < to; i++) {
        const double p = 6.283185307 * hz * i / out, d = y[i * 2] - a * cos(p) - b * sin(p);
        e += d * d;
        if (abs(y[i * 2] + y[i * 2 + 1]) > 2) { AG_CHECK(!"the sides differ"); break; }
    }
    *gain = 20 * log10(sqrt(a * a + b * b) / 20000);
    *rest = 10 * log10(e / (to - from) * 2 / (a * a + b * b));
    free(h);
}

static void test_changer(void)
{
    static const struct { uint32_t in, out; double hz, loss, rest; } k[] = {
        { 22050, 44100, 1000, .05, -75 }, { 22050, 44100, 8000, .1, -70 }, { 22050, 48000, 1000, .05, -70 },
        { 22050, 48000, 8000, .1, -65 },  { 11025, 48000, 3000, .1, -65 }, { 48000, 44100, 1000, .05, -70 },
        { 48000, 44100, 15000, .3, -65 }, { 32000, 48000, 10000, .1, -65 }, { 44100, 48000, 15000, .1, -65 },
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        double g, r;
        tone(k[i].in, k[i].out, k[i].hz, 0, &g, &r);
        if (fabs(g) > k[i].loss || r > k[i].rest) {
            printf("  %u -> %u, %.0f Hz: %.2f dB, rest %.1f dB\n", (unsigned)k[i].in, (unsigned)k[i].out, k[i].hz, g, r);
        }
        AG_CHECK(fabs(g) <= k[i].loss && r <= k[i].rest);
    }
}

/* The card's clock is the faster one: what is in hand stays, and the sound is as clean. */
static void test_two_clocks(void)
{
    static const uint32_t k_in[] = { 22050, 44100 };
    static int16_t        x[256 * 2], y[128 * 2];
    for (int i = 0; i < 2; i++) {
        double g, r;
        tone(k_in[i], 48000, 1000, 4000, &g, &r); AG_CHECK(fabs(g) <= .05 && r <= -60);
        tone(k_in[i], 48000, 1000, 300, &g, &r); AG_CHECK(fabs(g) <= .05 && r <= -60);
        int16_t  *h = malloc(uac_src_need(k_in[i], 48000) * sizeof(int16_t));
        uac_src_t s;
        uac_src_init(&s, k_in[i], 48000, h);
        double have = 2304, least = have;
        for (int n = 0; n < 60 * 48000 / 557; n++) { /* a minute; the card 1500 millionths fast, far more than any is */
            uint32_t at = 0;
            while (at < 256) { uint32_t k = 256 - at; uac_src_slow(&s, uac_slow_for((uint32_t)have, 2304)); have += uac_src_run(&s, x, &k, 2, y, 128); at += k; }
            have -= 256.0 / k_in[i] * 48000 * 1.0015;
            least = have < least ? have : least;
        }
        AG_CHECK(least > 1000); /* 4300 frames are gone without it */
        free(h);
    }
}

void run_uac_tests(void)
{
    test_two_clocks();
    test_card();
    test_broken();
    test_changer();
}
