/*
 * MORPH - every sound it comes with, played and measured: loudness, peak, what
 * the limiter had to take, clicks, the end.  With a folder named, a WAV of
 * each is left there.
 *
 *   gcc -O2 -Iapps/common/wt apps/morph/host/level.c apps/common/wt/wt*.c -lm -o level
 *   level [FOLDER] [from to]
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wt_factory.h"
#include "wt_math.h"

#define RATE 44100
static wt        s;
static wt_work   w;
static wt_table  t[2];
static int16_t   pcm[RATE * 12 * 2];

static int table(int o, const wt_source *q)
{
    static wt_expr e;
    if (q->kind == WTS_WAV || !wt_expr_parse(&e, q->text)) { printf("   %s: %s at %d\n", q->text, e.error, e.at); return 0; }
    free(t[o].d);
    t[o].frames = wt_expr_frames(&e, WT_FRAMES);
    t[o].d = malloc(wt_table_bytes(t[o].frames));
    return wt_table_expr(&t[o], &e, q->kind == WTS_PARTIALS, &w, 0, 0);
}
static void save(const char *dir, const char *name, int n)
{
    char p[300];
    snprintf(p, sizeof p, "%s/%s.wav", dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    const uint32_t h[11] = { 0x46464952, 36 + (uint32_t)n * 4, 0x45564157, 0x20746D66, 16, 0x00020001, RATE, RATE * 4, 0x00100004, 0x61746164, (uint32_t)n * 4 };
    fwrite(h, 4, 11, f); fwrite(pcm, 4, (size_t)n, f); fclose(f);
}
int main(int argc, char **argv)
{
    void *slow = malloc(wt_slow_size()), *fast = malloc(65536);
    int   wrong = 0;
    const char *dir = argc > 1 && argv[1][0] != '-' ? argv[1] : NULL;
    const int   from = argc > 3 ? atoi(argv[2]) : 0, to = argc > 3 ? atoi(argv[3]) : wt_nfpresets;
    wt_work_init(&w);
    if (from == 0) for (int i = 0; i < wt_nftables; i++) {
        const wt_source q = { wt_ftables[i].partials ? WTS_PARTIALS : WTS_WAVE, 0, "" };
        wt_source       r = q;
        if (strlen(wt_ftables[i].text) >= sizeof r.text) { printf("table %s is too long\n", wt_ftables[i].en); wrong = 1; }
        strncpy(r.text, wt_ftables[i].text, sizeof r.text - 1);
        if (!table(0, &r)) wrong = 1;
        else { int low = 32767; for (int f = 0; f < t[0].frames; f++) { int m = 0; for (int k = 0; k < WT_N; k++) if (abs(wt_frame(&t[0], f, 0)[k]) > m) m = abs(wt_frame(&t[0], f, 0)[k]); if (m < low) low = m; } if (low < 20000) { printf("table %s: a frame only %d high\n", wt_ftables[i].en, low); wrong = 1; } }
    }
    for (int i = from; i < to && i < wt_nfpresets; i++) {
        static wt_preset p;
        if (!wt_fpreset_get(i, 1, &p)) { printf("%s cannot be read\n", wt_fpresets[i].en); wrong = 1; continue; }
        for (const char *q = wt_fpresets[i].text; *q; ) { /* every line of it is understood */
            const char *e = strchr(q, '\n'), *k = memchr(q, '=', (size_t)(e - q));
            if (strncmp(q, "osc", 3) && strncmp(q, "mod", 3) && strncmp(q, "lfo", 3) && wt_param_by_key(q, (int)(k - q)) < 0) { printf("%s: no such number: %.*s\n", p.name, (int)(e - q), q); wrong = 1; }
            q = e + 1;
        }
        wt_init(&s, slow, RATE); wt_cache_give(&s, 0, fast, 65536);
        for (int o = 0; o < 2; o++) { if (!table(o, &p.osc[o])) wrong = 1; s.table[o] = &t[o]; }
        s.p = p.p;
        static const int chord[4] = { 48, 55, 60, 64 }, bass[4] = { 33, 36, 40, 33 };
        const int alone = wt_fpresets[i].cat == WC_BASS || p.p.v[WP_MODE], n = RATE * 12 / 64 * 64;
        int       at = 0;
        float     least = 1;
        for (int b = 0; b < n / 64; b++, at += 64) {
            if (alone) { for (int k = 0; k < 4; k++) { if (b == k * 690) wt_note_on(&s, (wt_fpresets[i].cat == WC_BASS ? bass[k] : 24 + bass[k]), 100); if (b == k * 690 + 600) wt_note_off(&s, wt_fpresets[i].cat == WC_BASS ? bass[k] : 24 + bass[k]); } }
            else for (int k = 0; k < 4; k++) { if (b == k * 8) wt_note_on(&s, chord[k], 100); if (b == 2760) wt_note_off(&s, chord[k]); }
            wt_render(&s, pcm + 2 * at, 64);
            if (s.lgain < least) least = s.lgain;
        }
        double top = 0, end = 0, dc = 0;
        for (int k = 0; k < RATE * 4 * 2; k++) { const double x = pcm[k] / 32768.0; dc += x; if (fabs(x) > top) top = fabs(x); }
        /* loudness as the ear has it: the loudest 0.4 s */
        double best = 0;
        for (int k = 0; k + 17640 < RATE * 4; k += 4410) { double q = 0; for (int j = 0; j < 17640 * 2; j++) { const double x = pcm[2 * k + j] / 32768.0; q += x * x; } if (q > best) best = q; }
        for (int k = RATE * 23; k < RATE * 24 - 200; k++) if (abs(pcm[k]) > end) end = abs(pcm[k]);
        const double loud = 10 * log10(best / (17640 * 2) + 1e-12), want = -15, v = p.p.v[WP_VOL] * pow(10, (want - loud) / 40);
        printf("%-16s %5.1f dB, peak %.2f, limiter %.2f, dc %+.4f, last second %3.0f%s", p.name, loud, top, least, dc / (RATE * 8), end, fabs(loud - want) > 1.5 ? "" : "\n");
        if (fabs(loud - want) > 1.5) { printf("   <- vol=%d\n", (int)(v > 1000 ? 1000 : v)); wrong |= loud < want - 3 || loud > want + 4.5; } /* the dense ones may be louder: that is what they are for */
        if (dir) save(dir, p.name, n);
    }
    return wrong;
}
