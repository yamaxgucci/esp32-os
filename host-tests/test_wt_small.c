/*
 * wt in its small build (WT_SMALL, for a chip without external memory): the
 * same engine with other sizes, so a program of its own.  It is held to its
 * budget, plays all it comes with, and is shaken: whatever the knobs, it stays
 * in its memory and below full scale.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wt_factory.h"
#include "wt_osc.h"

#define RATE 22050
static wt       *s;
static wt_work   work;
static wt_table  t[2];
static wt_preset p;
static uint8_t  *slow;
static int16_t   pcm[128];
static int       wrong, checks;
#define CHECK(x) do { checks++; if (!(x)) { wrong++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)

static void fresh(void)
{
    const uint32_t n = wt_slow_size();
    memset(slow + n, 0xA5, 64);
    wt_init(s, slow, RATE);
}
static int whole(void) { const uint32_t n = wt_slow_size(); for (int i = 0; i < 64; i++) if (slow[n + (uint32_t)i] != 0xA5) return 0; return 1; }
static void tables(int most)
{
    for (int o = 0; o < 2; o++) {
        static wt_expr e;
        CHECK(wt_expr_parse(&e, p.osc[o].text));
        free(t[o].d);
        t[o].frames = wt_expr_frames(&e, most);
        const uint32_t n = wt_table_bytes(t[o].frames);
        t[o].d = malloc(n + 2);
        t[o].d[n / 2] = 12345;
        CHECK(wt_table_expr(&t[o], &e, p.osc[o].kind == WTS_PARTIALS, &work, 0, 0));
        CHECK(t[o].d[n / 2] == 12345);
        s->table[o] = &t[o];
    }
}
static void factory(void)
{
    for (int i = 0; i < wt_nfpresets; i++) {
        fresh();
        CHECK(wt_fpreset_get(i, 1, &p));
        s->p = p.p;
        tables(4);
        double q = 0;
        const int n = RATE * 2 / WT_B, low = wt_fpresets[i].cat == WC_BASS ? 36 : 48;
        for (int b = 0; b < n; b++) {
            if (b == 0) { wt_note_on(s, low, 100); if (!p.p.v[WP_MODE]) { wt_note_on(s, low + 7, 100); wt_note_on(s, low + 12, 100); } }
            wt_render(s, pcm, WT_B);
            for (int k = 0; k < WT_B; k++) { q += pcm[2 * k] * (double)pcm[2 * k]; if (pcm[2 * k] != pcm[2 * k + 1]) wrong++; }
        }
        const double db = 10 * log10(q / (n * WT_B) / 32768 / 32768 + 1e-12);
        if (db < -36 || db > -8) printf("%s: %.1f dB\n", p.name, db);
        CHECK(db > -36 && db < -8);
        CHECK(whole());
    }
}
static void shaken(void)
{
    uint32_t r = 4711;
#define ANY(n) ((int)(wt_rand(&r) % (uint32_t)(n)))
    for (int n = 0; n < 40; n++) {
        fresh();
        (void)wt_fpreset_get(ANY(wt_nfpresets), 1, &p);
        s->p = p.p;
        tables(1 + ANY(WT_FRAMES));
        int loud = 0;
        for (int b = 0; b < 900; b++) {
            if (b % 30 == 0) for (int k = 0; k < 25; k++) { const int i = ANY(WT_NP); s->p.v[i] = (int16_t)(wt_params[i].least + ANY(wt_params[i].most - wt_params[i].least + 1)); }
            if (b % 50 == 0) s->p.slot[ANY(WT_SLOTS)] = (wt_slot){ (uint8_t)ANY(WT_NSRC), (uint8_t)ANY(WT_NP), (uint8_t)ANY(WT_NSRC), (uint8_t)ANY(2), (int8_t)(ANY(201) - 100) };
            if (b % 11 == 0) wt_note_on(s, ANY(128), 100);
            if (b % 13 == 0) wt_note_off(s, ANY(128));
            /* a table is taken away while it sounds, and comes back: so the program changes them */
            if (b % 200 == 199) s->table[ANY(2)] = NULL;
            if (b % 200 == 20) { s->table[0] = &t[0]; s->table[1] = &t[1]; }
            wt_render(s, pcm, WT_B);
            loud += !(s->peak[0] <= 1.0f);
        }
        CHECK(loud == 0);
        CHECK(whole());
    }
}
static void room(void)
{
    enum { N = RATE * 2 / WT_B };
    static float x[N * WT_B], l[WT_B], r[WT_B];
    for (int size = 300; size <= 900; size += 300) {
        fresh();
        s->p.v[WP_R_ON] = 1; s->p.v[WP_R_SIZE] = (int16_t)size; s->p.v[WP_R_DECAY] = 600; s->p.v[WP_R_MIX] = 1000;
        for (int i = 0; i < 200; i++) wt_render(s, pcm, WT_B);
        for (int b = 0; b < N; b++) {
            for (int i = 0; i < WT_B; i++) l[i] = r[i] = 0;
            if (!b) l[0] = r[0] = 1;
            wt_fx_run(s, l, r);
            for (int i = 0; i < WT_B; i++) x[b * WT_B + i] = b ? l[i] : 0;
        }
        const int at = RATE * 8 / 100, w = RATE / 100, from = RATE / 5, n = RATE / 4;
        double    q = 0, all = 0, top = 0;
        int       out = 0;
        for (int i = at - w; i < at + w; i++) q += x[i] * x[i];
        q = sqrt(q / (2 * w));
        for (int i = at - w; i < at + w; i++) out += fabs(x[i]) > q;
        for (int i = 0; i < n + RATE / 10; i++) x[i] = x[from + i] * (float)exp((from + i) * 6.9 / (RATE * 3.));
        for (int i = 0; i < n; i++) all += x[i] * x[i];
        for (int d = RATE / 150; d < RATE / 11; d++) { double c = 0; for (int i = 0; i < n; i++) c += x[i] * x[i + d]; if (fabs(c) > top) top = fabs(c); }
        printf("  wt small: room %d: density %.2f after 80 ms, repeats itself %.2f\n", size, out / (2. * w) / .3173, top / all);
        CHECK(out / (2. * w) / .3173 > .75); CHECK(top / all < .42);
    }
}
int main(void)
{
    /* what a CYD has for it, see apps/morph/README.md */
    printf("  wt small: engine %u, lines %u, a frame %u, work %u bytes\n", (unsigned)sizeof *s, (unsigned)wt_slow_size(), (unsigned)wt_table_bytes(1), (unsigned)sizeof(wt_work));
    CHECK(sizeof *s < 27 * 1024); CHECK(wt_slow_size() < 53 * 1024); CHECK(wt_table_bytes(1) < 4096); CHECK(sizeof(wt_work) < 12 * 1024);
    s = malloc(sizeof *s); slow = malloc(wt_slow_size() + 64);
    wt_work_init(&work);
    factory(); shaken(); room();
    printf("%d checks, %d failed\n", checks, wrong);
    return wrong != 0;
}
