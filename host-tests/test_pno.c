/*
 * pno, the piano: is a tone where and as loud as its table says, does nothing
 * click, does the pedal hold and the damper stop, and does it stay in its
 * memory and below full scale whatever is played.  The same file is built
 * twice, once with PNO_SMALL and the small instrument.
 *
 * How near it is to the recordings is not asked here: they are 390 MB.  That
 * is tools/pno/compare.py.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pno_int.h"

#define TONES 800
#define MODES 1800
#define GUARD 64
static int wrong, checks;
#define CHECK(x) do { checks++; if (!(x)) { wrong++; if (wrong < 40) printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)

static uint32_t *data;
static uint32_t  bytes;
static pno      *p;
static pno_t    *t;
static pno_m    *m;
static pno_c    *c;
static pno_hall *hall;
static float     out[PNO_B][PNO_CH];

static void fresh(void)
{
    memset(t + TONES, 0xA5, GUARD); memset(m + MODES, 0xA5, GUARD); memset(c + MODES, 0xA5, GUARD);
    pno_init(p, data, t, TONES, m, c, MODES, PNO_CH == 2 ? hall : NULL);
    p->least = 0;
}
static int whole(void)
{
    for (int i = 0; i < GUARD; i++) if (((uint8_t *)(t + TONES))[i] != 0xA5 || ((uint8_t *)(m + MODES))[i] != 0xA5 || ((uint8_t *)(c + MODES))[i] != 0xA5) return 0;
    return p->nt >= 0 && p->nt <= TONES && p->nm >= 0 && p->nm <= MODES;
}
static double run(int blocks) /* how loud, in dB */
{
    double e = 0;
    for (int i = 0; i < blocks; i++) {
        pno_block(p, out);
        for (int j = 0; j < PNO_B; j++) for (int c = 0; c < PNO_CH; c++) e += (double)out[j][c] * out[j][c];
    }
    return 10 * log10(e / (blocks * PNO_B * PNO_CH) + 1e-20);
}

static void instrument(void)
{
    CHECK(pno_good(data, bytes));
    CHECK(!pno_good(data, bytes - 4));
    data[bytes / 8] ^= 0x100;
    CHECK(!pno_good(data, bytes));
    data[bytes / 8] ^= 0x100;
    const pno_head *h = (const pno_head *)data;
    const pno_zone *z = (const pno_zone *)(h + 1);
    const uint32_t *n = (const uint32_t *)(z + h->zones);
    uint32_t        tones = 0, modes = 0;
    for (uint32_t i = 0; i < h->zones; i++) {
        static uint32_t from;
        if (i == 0 || (h->first && i >= h->first && z[i].key <= z[i - 1].key)) from = i; /* another piano begins with the lowest key again */
        CHECK(z[i].key == 21 + 3 * (i - from) && z[i].tone == tones && z[i].mode == modes);
        for (uint32_t k = 0; k < z[i].ntone; k++) {
            CHECK(n[(tones + k) * 2 + 1] >= 1 && n[(tones + k) * 2 + 1] <= 3);
            if (k) CHECK(((const float *)n)[(tones + k) * 2] >= ((const float *)n)[(tones + k) * 2 - 2]); /* the answer of other strings relies on it */
            modes += n[(tones + k) * 2 + 1];
        }
        tones += z[i].ntone;
        CHECK(z[i].ntone < 256 && z[i].start + 2 * 204 + 11 <= z[i].len); /* a semitone up, two blocks more than its start */
        for (int l = 0; l < PNO_LAYERS; l++) CHECK(z[i].hit[l] < h->words && pno_f(z[i].level[l]) > 0 && pno_f(z[i].level[l]) <= 1);
    }
    CHECK(tones == h->tones && modes == h->modes);
}
/* the transform against the sum it stands for */
static void exact(void)
{
    static const int keys[] = { 21, 34, 47, 60, 74, 88, 101 };
    for (unsigned k = 0; k < sizeof keys / sizeof keys[0]; k++) {
        fresh();
        p->answer = 0; p->room = 0;
        pno_on(p, keys[k], 100, 5);
        while (p->nhit || !p->nt) pno_block(p, out); /* until only tones sound */
        for (int b = 0; b < 8; b++) {
            const int nt = p->nt, nm = p->nm;
            static pno_m was[MODES];
            static pno_c by[MODES];
            static pno_t of[TONES];
            memcpy(was, m, sizeof *m * (size_t)nm); memcpy(by, c, sizeof *c * (size_t)nm); memcpy(of, t, sizeof *t * (size_t)nt); /* each as it is at the start of the block to come */
            pno_block(p, out);
            if (p->nt != nt) continue; /* one has died away, and is not in this frame */
            double e = 0, s = 0;
            for (int i = 0; i < PNO_B; i++) for (int side = 0; side < PNO_CH; side++) {
                const double w = 0.5 - 0.5 * cos(3.14159265358979 * i / PNO_B);
                double       y = 0;
                const pno_m *q = was;
                const pno_c *v = by;
                for (int j = 0; j < nt; j++) {
                    const double f = 2 * 3.14159265358979 * ((of[j].bin + 2 - 0.5) + (of[j].row + 0.5) / PNO_ROWS) / PNO_N;
                    double       ar = 0, ai = 0, br = 0, bi = 0;
                    for (int g = 0; g < of[j].n; g++, q++, v++) {
                        const double lr = (side ? v->rr : v->lr) / 127.0, li = (side ? v->ri : v->li) / 127.0, xr = q->zr * lr - q->zi * li, xi = q->zr * li + q->zi * lr;
                        ar += xr; ai += xi; br += xr * v->cr - xi * v->ci; bi += xr * v->ci + xi * v->cr;
                    }
                    y += (1 - w) * (ar * cos(f * i) - ai * sin(f * i)) + w * (br * cos(f * (i - PNO_B)) - bi * sin(f * (i - PNO_B)));
                }
                e += (y - out[i][side]) * (y - out[i][side]); s += y * y;
            }
            if (!(e < s * 1e-5)) printf("key %d: %.1f dB\n", keys[k], 10 * log10(e / s));
            CHECK(e < s * 1e-5); /* 50 dB under it */
        }
    }
}
/* where the recording goes over into tones nothing jumps: the loudness of short
 * pieces of the difference of neighbours, before, there and after */
static void seams(void)
{
    for (int key = 21; key <= 108; key++) for (int vel = 20; vel <= 127; vel += 53) {
        fresh();
        p->answer = 0;
        pno_on(p, key, (float)vel, 0);
        double at[80], last = 0;
        int    n = 0, seam = 0;
        for (; n < 80 && (!seam || n < seam + 6); n++) {
            const int hits = p->nhit || n == 0;
            double e = 0;
            pno_block(p, out);
            for (int i = 0; i < PNO_B; i++) { const double d = out[i][0] - last; last = out[i][0]; e += d * d; }
            at[n] = 10 * log10(e + 1e-14);
            if (hits && !p->nhit) seam = n;
        }
        CHECK(seam > 4);
        double before = -200;
        for (int i = seam - 4; i < seam; i++) if (at[i] > before) before = at[i];
        const double now = at[seam] > at[seam + 1] ? at[seam] : at[seam + 1];
        if (now > before + 4) printf("key %d velocity %d: %.1f dB up at the seam\n", key, vel, now - before);
        CHECK(now <= before + 4);
    }
}
static double loud(int key, int vel) { fresh(); p->answer = 0; pno_on(p, key, (float)vel, 0); return run(60); }
static void steps(void)
{
    double worst = 0;
    for (int key = 21; key <= 108; key += 5) { /* harder is louder, a little at a time */
        double was = -200;
        for (int v = 1; v <= 127; v++) {
            const double x = loud(key, v);
            if (v > 8) { if (!(x > was - 0.1)) printf("key %d velocity %d: %.2f dB\n", key, v, x - was); CHECK(x > was - 0.1); CHECK(x < was + 1.7); if (x - was > worst) worst = x - was; }
            was = x;
        }
    }
    double wide = 0, was = loud(21, 80);
    for (int key = 22; key <= 108; key++) { const double x = loud(key, 80), d = fabs(x - was); if (d > wide) wide = d; CHECK(d < 7); was = x; }
    printf("  a step of velocity at most %.1f dB, of a key %.1f dB\n", worst, wide);
}
static void pedal(void)
{
    static const int keys[] = { 24, 45, 60, 80 };
    for (int i = 0; i < 4; i++) {
        double x[4];
        for (int how = 0; how < 4; how++) { /* held, on the pedal, half of it, let go */
            fresh();
            pno_pedal(p, how == 1 ? 1 : how == 2 ? .5f : 0);
            pno_on(p, keys[i], 90, 0);
            (void)run(40);
            if (how) pno_off(p, keys[i]);
            (void)run(70);
            x[how] = run(20);
        }
        CHECK(fabs(x[0] - x[1]) < 1.5); CHECK(x[2] < x[1] - 3); CHECK(x[3] < x[2] - 6); CHECK(x[3] < x[0] - 40);
        if (keys[i] == 60) printf("  C4 .6 s after: held %.0f dB, pedal %.0f, half %.0f, let go %.0f\n", x[0], x[1], x[2], x[3]);
    }
    /* above F6 there is no damper */
    fresh(); pno_on(p, 96, 90, 0); (void)run(10); pno_off(p, 96); const double a = run(30);
    fresh(); pno_on(p, 96, 90, 0); (void)run(10); const double b = run(30);
    CHECK(fabs(a - b) < .1);
    /* what is let go of ends, and leaves nothing */
    fresh();
    for (int k = 21; k < 90; k += 7) pno_on(p, k, 100, 0);
    (void)run(50);
    pno_quiet(p);
    (void)run(400);
    CHECK(p->nt == 0 && p->nm == 0 && p->nhit == 0);
    (void)run(2);
    CHECK(run(1) < -190);
}
/* the pedal opens all the strings: they answer one that is struck, though
 * nobody has touched them, and stop when it is let go of */
static void opened(void)
{
    static const int keys[] = { 36, 48, 60, 72 };
    for (int i = 0; i < 4; i++) {
        double x[2];
        int    own = 0, many = 0;
        for (int how = 0; how < 2; how++) {
            fresh();
            p->answer = (float)how;
            pno_pedal(p, 1);
            for (int k = 21; k <= 108; k++) CHECK(p->amount[k - 21] == 0);
            pno_on(p, keys[i], 100, 0);
            (void)run(120);
            if (how) many = pno_strings(p); else own = pno_strings(p);
            x[how] = run(20);
        }
        CHECK(own == 1); CHECK(many >= 8);
        CHECK(fabs(x[1] - x[0]) < 3); /* a halo, not a second note */
        pno_pedal(p, 0); /* the key is still held */
        (void)run(200);
        CHECK(pno_strings(p) == 1);
        pno_off(p, keys[i]);
        (void)run(200);
        CHECK(p->nt == 0);
        if (keys[i] == 48) printf("  C3 on the pedal: %d strings sound, and by itself %d\n", many, own);
    }
    /* and without the pedal nobody answers */
    fresh(); pno_on(p, 48, 100, 0); (void)run(120); CHECK(pno_strings(p) == 1);
}
static void again(void) /* a key struck again and again costs no more than once */
{
    fresh();
    p->answer = 0;
    pno_pedal(p, 1);
    pno_on(p, 45, 90, 0); (void)run(40);
    const int n = p->nt;
    for (int i = 0; i < 30; i++) { pno_off(p, 45); pno_on(p, 45, 90, i * 6); (void)run(7); }
    (void)run(30);
    CHECK(p->nt <= n + 3);
    /* and an open string an octave down answers */
    fresh(); pno_on(p, 72, 100, 0); (void)run(40); pno_off(p, 72); (void)run(40); const double shut = run(20);
    fresh(); pno_on(p, 60, 1, 0); (void)run(40); pno_on(p, 72, 100, 0); (void)run(40); pno_off(p, 72); (void)run(40); const double open = run(20);
    printf("  C5 let go of: %.0f dB, and with C4 held %.0f\n", shut, open);
    CHECK(open > shut + 6 && open < -30);
}
/* the pad under it */
static pno_pad pad;
static double high(double *all) /* of what is above 2 kHz, dB against all of it */
{
    static float x[PNO_B * 40];
    for (int i = 0; i < 40; i++) { float o[PNO_B][PNO_CH]; pno_block(p, o); for (int k = 0; k < PNO_B; k++) x[i * PNO_B + k] = o[k][0]; }
    double a = 0, h = 0, l1 = 0, l2 = 0;
    for (int i = 0; i < PNO_B * 40; i++) { l1 += (x[i] - l1) * .43; l2 += (l1 - l2) * .43; a += x[i] * x[i]; h += (x[i] - l2) * (x[i] - l2); }
    if (all) *all = 10 * log10(a / (PNO_B * 40) + 1e-20);
    return 10 * log10(h / (a + 1e-20) + 1e-12);
}
static void padded(void)
{
    static float a[60][PNO_B][PNO_CH], b[60][PNO_B][PNO_CH];
    /* turned off it changes nothing, to the bit */
    for (int how = 0; how < 2; how++) {
        fresh();
        if (how) { pno_pad_init(&pad); p->pad = &pad; }
        pno_pedal(p, 1); pno_on(p, 40, 90, 0); pno_on(p, 64, 90, 7);
        for (int i = 0; i < 60; i++) pno_block(p, how ? b[i] : a[i]);
    }
    CHECK(memcmp(a, b, sizeof a) == 0);
    /* it rises in the time it was told, stays, and goes in the time it was told */
    double x[5];
    for (int slow = 0; slow < 2; slow++) {
        fresh(); pno_pad_init(&pad); p->pad = &pad;
        pad.level = .5f; pad.at_level = .5f; pad.attack = slow ? 1.f : .05f; pad.release = slow ? 1.f : .1f;
        pno_on(p, 57, 100, 0);
        for (int i = 0; i < PNO_HITS; i++) p->hit[i].on = 0; /* the piano itself is not heard */
        (void)run(12); x[0] = run(4); (void)run(100); x[1] = run(8); (void)run(200); x[2] = run(8);
        pno_off(p, 57); (void)run(20); x[3] = run(4); (void)run(140); x[4] = run(8);
        const double beat = PNO_CH == 1 ? 11 : 2.5; /* two strings into one speaker */
        CHECK(fabs(x[1] - x[2]) < beat || slow); CHECK(x[2] > -35); CHECK(x[4] < -150); CHECK(pad.sounds == 0);
        if (slow) CHECK(x[0] < x[2] - 20 && x[3] > x[2] - 8); else CHECK(fabs(x[0] - x[2]) < beat + .5 && x[3] < x[2] - 40);
    }
    /* the filter, and how loud it is over the keys; nothing folds back at the top */
    for (int key = 33; key <= 93; key += 12) {
        double h[3], l[3];
        for (int c = 0; c < 3; c++) {
            fresh(); pno_pad_init(&pad); p->pad = &pad;
            pad.level = pad.at_level = .5f; pad.attack = .01f; pad.cut = pad.at_cut = (float)c * .5f;
            pno_on(p, key, 100, 0);
            for (int i = 0; i < PNO_HITS; i++) p->hit[i].on = 0;
            (void)run(20); h[c] = high(&l[c]);
        }
        CHECK(h[0] < h[1] && h[1] < h[2] + .5); CHECK(l[2] > -30 && l[2] < -8);
        printf("  pad %d: %.0f %.0f %.0f dB, above 2 kHz %.0f %.0f %.0f\n", key, l[0], l[1], l[2], h[0], h[1], h[2]);
    }
    /* the pedal holds it, all let go is quiet */
    fresh(); pno_pad_init(&pad); p->pad = &pad; pad.level = .5f; pad.release = .1f; pad.attack = .01f;
    pno_pedal(p, 1); pno_on(p, 60, 100, 0); (void)run(30); pno_off(p, 60); (void)run(60); CHECK(pad.sounds == 1);
    pno_quiet(p); (void)run(60); CHECK(pad.sounds == 0);
}
/* another piano: no click on the way to it, every key sounds, the high ones are the first one's */
static void others(void)
{
    static int16_t pcm[PNO_B * 2];
    const int      n = pno_voices(p);
    for (int v = 1; v < n; v++) {
        double worst = 0, was = -200;
        fresh();
        uint8_t first[88];
        memcpy(first, p->near, sizeof first);
        pno_pedal(p, 1);
        for (int k = 0; k < 4; k++) pno_on(p, 36 + 7 * k, 90, 0);
        for (int i = 0; i < 60; i++) pno_render(p, pcm, 0);
        int before = 0, after = 0, last = pcm[PNO_B * 2 - 2];
        for (int i = 0; i < PNO_B; i++) { const int d = abs(pcm[i * 2] - (i ? pcm[i * 2 - 2] : pcm[0])); if (d > before) before = d; }
        pno_voice(p, v);
        for (int b = 0; b < 3; b++) { pno_render(p, pcm, 0); for (int i = 0; i < PNO_B; i++) { const int d = abs(pcm[i * 2] - last); last = pcm[i * 2]; if (d > after) after = d; } }
        CHECK(after <= before * 2 + 8);
        CHECK(p->nt == 0 && p->voice == v && p->swap == 0);
        int own = 0;
        for (int k = 0; k < 88; k++) { own += p->near[k] != first[k]; if (k + 21 > 70) CHECK(p->near[k] == first[k]); CHECK(abs((int)p->zone[p->near[k]].key - k - 21) <= 1); }
        CHECK(own > 40);
        for (int key = 21; key <= 75; key++) {
            fresh(); p->answer = 0; pno_voice(p, v); pno_render(p, pcm, 0); pno_render(p, pcm, 0);
            pno_on(p, key, 90, 0);
            const double x = run(46); /* .4 s */
            if (key > 21 && fabs(x - was) > worst) worst = fabs(x - was);
            was = x;
        }
        printf("  piano %d: %d keys of its own, a step of a key at most %.1f dB\n", v, own, worst);
        CHECK(worst < 5);
        pno_voice(p, 0); pno_render(p, pcm, 0); pno_render(p, pcm, 0);
        CHECK(memcmp(first, p->near, sizeof first) == 0);
    }
    pno_voice(p, 99); CHECK(p->voice == n - 1);
}
static void shaken(void)
{
    static int16_t pcm[PNO_B * 4];
    int            most = 0, peak = 0;
    srand(5);
    for (int how = 0; how < 3; how++) {
        fresh();
        pno_pad_init(&pad); p->pad = &pad;
        p->least = how ? 1e-4f : 0; p->room = .5f; p->gain = .8f;
        for (int i = 0; i < 1500; i++) {
            const int n = how == 2 ? rand() % 6 : rand() % 3;
            for (int k = 0; k < n; k++) switch (rand() % 8) {
            case 0: case 1: case 2: case 3: pno_on(p, 15 + rand() % 100, (float)(rand() % 140), rand() % 250); break;
            case 4: case 5: pno_off(p, 15 + rand() % 100); break;
            case 6: pno_pedal(p, (float)(rand() % 5) * .3f - .1f); break;
            default: p->single = rand() % 2; pad.level = (float)(rand() % 6) * .1f; pad.cut = (float)(rand() % 11) * .1f; pad.attack = (float)(rand() % 5) * .2f; pad.release = (float)(rand() % 5) * .3f; p->bright = (float)(rand() % 21 - 10) * .1f; if (rand() % 40 == 0) pno_quiet(p);
            }
            if (i % 370 == 369) pno_voice(p, i % 4);
            pno_render(p, pcm, i % 3 != 0);
            CHECK(whole());
            for (int k = 0; k < PNO_B * (i % 3 ? 4 : 2); k++) { const int a = abs(pcm[k]); if (a > peak) peak = a; }
            if (p->nm > most) most = p->nm;
            for (int k = 0; k < PNO_B; k++) CHECK(p->mix[16 + k][0] == p->mix[16 + k][0] && fabsf(p->mix[16 + k][0]) < 100);
        }
    }
    printf("  shaken: at most %d modes, peak %d\n", most, peak);
    CHECK(peak < 32767 && most > MODES / 2);
}
int main(int argc, char **argv)
{
    FILE *f = fopen(argc > 1 ? argv[1] : PNO_FILE, "rb");
    if (!f) { printf("no instrument\n"); return 1; }
    fseek(f, 0, SEEK_END);
    bytes = (uint32_t)ftell(f);
    rewind(f);
    data = malloc(bytes);
    if (fread(data, 1, bytes, f) != bytes) return 1;
    fclose(f);
    p = malloc(sizeof *p); t = malloc(sizeof *t * TONES + GUARD); m = malloc(sizeof *m * MODES + GUARD); c = malloc(sizeof *c * MODES + GUARD); hall = malloc(sizeof *hall);
    printf("  engine %u B, instrument %u KB\n", (unsigned)sizeof *p, bytes / 1024);
    instrument(); exact(); seams(); steps(); pedal(); opened(); again(); padded(); others(); shaken();
    printf("pno: %d checks, %d failed\n", checks, wrong);
    return wrong != 0;
}
