/*
 * The piano on a computer: a list of what is played, into a WAV of 44100 Hz.
 *   play INSTRUMENT.PNO OUT.WAV [gain least single answer room pad filter attack release] < list
 * A line is a time in ms and `on KEY VEL`, `off KEY`, `pedal 0..127` or `end`.
 * It says how much sounded at once.  gcc -O2 -Iapps/common/pno -Iapps/common/wt -Iapps/piano
 *   tools/pno/play.c apps/common/pno/pno.c apps/common/pno/pno_hot.c apps/common/pno/pno_pad.c apps/common/wt/wt_math.c
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pno.h"

#ifndef TONES
#define TONES 900
#define MODES 2000
#endif
static pno   p;
static pno_t t[TONES];
static pno_m m[MODES];
static pno_c c[MODES];

#define PIECE_NOTE(key, vel) ((vel) ? pno_on(&p, key, (float)(vel), 0) : pno_off(&p, key))
#define PIECE_PEDAL(at) pno_pedal(&p, (float)((at) - 20) * (1.0f / 80))
#define PIECE_FOOT 0
#include "piano_piece.h"

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    void *d = malloc((size_t)n);
    rewind(f);
    if (fread(d, 1, (size_t)n, f) != (size_t)n || !pno_good(d, (uint32_t)n)) { fprintf(stderr, "not an instrument\n"); return 1; }
    fclose(f);
    static pno_hall hall;
    pno_init(&p, d, t, TONES, m, c, MODES, &hall);
    if (argc > 3) p.gain = (float)atof(argv[3]);
    if (argc > 4) p.least = (float)atof(argv[4]);
    if (argc > 5) p.single = atoi(argv[5]);
    if (argc > 6) p.answer = (float)atof(argv[6]);
    if (argc > 7) p.room = (float)atof(argv[7]);
    static pno_pad pad;
    if (argc > 8) { pno_pad_init(&pad); p.pad = &pad; pad.level = (float)atof(argv[8]); }
    if (argc > 9) pad.cut = (float)atof(argv[9]);
    if (argc > 10) pad.attack = (float)atof(argv[10]);
    if (argc > 11) pad.release = (float)atof(argv[11]);
    if (getenv("VOICE")) pno_voice(&p, atoi(getenv("VOICE")));
    f = fopen(argv[2], "wb");
    uint32_t h[11] = { 0x46464952, 0, 0x45564157, 0x20746D66, 16, 0x00020001, 44100, 176400, 0x00100004, 0x61746164, 0 };
    fwrite(h, 1, 44, f);
    if (getenv("PIECE")) { /* what `piano OUT.WAV sec=N` does, to the bit but for the last places of a float */
        const int n = atoi(getenv("PIECE")) * PNO_RATE / PNO_B;
        for (int i = 0; i < n; i++) {
            int16_t o[PNO_B * 4];
            if (i < n * 7 / 8) piece((int)((int64_t)i * PNO_B * 1000 / PNO_RATE)); else if (i == n * 7 / 8) piece(-1);
            pno_render(&p, o, 1);
            fwrite(o, 1, sizeof o, f);
        }
        h[10] = (uint32_t)(n * PNO_B * 8); h[1] = h[10] + 36;
        rewind(f); fwrite(h, 1, 44, f); fclose(f);
        return 0;
    }
    double   now = 0, sumt = 0, summ = 0, sumh = 0;
    char     line[100], what[16];
    int      a = 0, b = 0, mt = 0, mm = 0, mh = 0;
    long     blocks = 0;
    double   next = 0;
    int      over = 0, have = 0;
    for (;;) {
        for (;;) {
            if (!have) { if (!fgets(line, sizeof line, stdin)) { over = 1; break; } a = b = 0; if (sscanf(line, "%lf %15s %d %d", &next, what, &a, &b) < 2) continue; have = 1; }
            if (next >= now + 1000.0 * PNO_B / PNO_RATE) break;
            const int at = (int)((next - now) * PNO_RATE / 1000);
            if (!strcmp(what, "on")) pno_on(&p, a, (float)b, at < 0 ? 0 : at);
            else if (!strcmp(what, "off")) pno_off(&p, a);
            else if (!strcmp(what, "pedal")) pno_pedal(&p, (float)a / 127);
            else { over = 1; break; }
            have = 0;
        }
        if (over) break;
        int16_t o[PNO_B * 4];
        pno_render(&p, o, 1);
        fwrite(o, 1, sizeof o, f);
        now += 1000.0 * PNO_B / PNO_RATE; blocks++;
        sumt += p.nt; summ += p.nm; sumh += p.nhit;
        if (p.nt > mt) mt = p.nt;
        if (p.nm > mm) mm = p.nm;
        if (p.nhit > mh) mh = p.nhit;
    }
    h[10] = (uint32_t)(blocks * PNO_B * 8); h[1] = h[10] + 36;
    rewind(f); fwrite(h, 1, 44, f); fclose(f);
    printf("tones %d, mean %.0f of %d; modes %d, mean %.0f; blows %d, mean %.1f\n", mt, sumt / blocks, TONES, mm, summ / blocks, mh, sumh / blocks);
    return 0;
}
