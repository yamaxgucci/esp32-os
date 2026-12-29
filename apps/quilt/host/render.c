/*
 * QUILT on a computer: a song into a WAV, without a board.
 *
 *   render demo=0 OUT.WAV [sec=60] [solo=TRACK] [rate=44100]
 *   render SONG.QLT OUT.WAV          render FILE.MID OUT.WAV
 *   render sounds OUT.WAV            a phrase with every factory sound
 *   render demo=0 save=SONG.QLT | save=SONG.MID
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int32_t from_file(void *arg, uint32_t at, void *to, int32_t n) { FILE *f = arg; if (fseek(f, (long)at, SEEK_SET)) return 0; return (int32_t)fread(to, 1, (size_t)n, f); }
static int to_file(void *arg, const void *b, int n) { return fwrite(b, 1, (size_t)n, arg) == (size_t)n; }
static int32_t from_air(void *arg, uint32_t at, void *to, int32_t n) { (void)arg; (void)at; (void)to; (void)n; return 0; }

static dw_song  s;
static dw       d;
static dw_inst  in[DW_FACTORY];
static int16_t *mem[DW_FACTORY];
static dw_head  head[DW_HEADS];
static dw_stream st[DW_TRACKS][2];

static void instruments(uint32_t rate)
{
    for (int t = 0; t < s.ntr; t++) if (s.tr[t].kind == DK_PCM && s.tr[t].inst[0] == '*') {
        const int w = s.tr[t].inst[1] - '0';
        if (!mem[w]) { mem[w] = malloc(dw_factory_frames(w) * 2); dw_factory_make(w, &in[w], mem[w], rate); }
        d.t[t].inst = &in[w];
    }
}
int main(int argc, char **argv)
{
    const char *open_ = NULL, *out = NULL, *save = NULL;
    int demo = -1, sec = 0, solo = -1, rate = 44100, sounds = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "demo=", 5)) demo = atoi(a + 5);
        else if (!strncmp(a, "sec=", 4)) sec = atoi(a + 4);
        else if (!strncmp(a, "solo=", 5)) solo = atoi(a + 5);
        else if (!strncmp(a, "rate=", 5)) rate = atoi(a + 5);
        else if (!strncmp(a, "save=", 5)) save = a + 5;
        else if (!strcmp(a, "sounds")) sounds = 1;
        else if (strstr(a, ".WAV") || strstr(a, ".wav")) out = a;
        else open_ = a;
    }
    if (open_) {
        FILE *f = fopen(open_, "rb");
        if (!f) { printf("no %s\n", open_); return 1; }
        const dw_src q = { from_file, f };
        fseek(f, 0, SEEK_END);
        const uint32_t n = (uint32_t)ftell(f);
        if (strstr(open_, ".mid") || strstr(open_, ".MID")) { dw_smf_told t; const int r = dw_smf_read(&s, &q, n, &t); printf("mid: %d, %d notes, %d lost, %d bars, %d tempos\n", r, t.notes, t.lost, t.bars, t.tempos); }
        else printf("song: %d\n", dw_song_read(&s, &q));
        fclose(f);
    } else dw_demo(&s, demo < 0 ? 0 : demo);
    if (sounds) {
        dw_song_new(&s);
        s.nsc = (uint8_t)dw_npresets; s.ntr = 1; s.loop = 0;
    }
    if (save) {
        FILE *f = fopen(save, "wb");
        const dw_sink k = { to_file, f };
        const int r = strstr(save, ".MID") ? dw_smf_write(&s, &k) : dw_song_write(&s, &k);
        printf("saved %d, %ld bytes\n", r, ftell(f));
        fclose(f);
        return !r;
    }
    if (!out) return 1;
    dw_init(&d, &s, (uint32_t)rate, malloc(dw_slow_size((uint32_t)rate)), malloc(dw_room_size()));
    static int16_t air[200000];
    const uint32_t an = dw_demo_wav(air, 0, 200000);
    (void)from_air;
    head[0] = (dw_head){ .d = air, .from = 0, .n = an, .ok = 1, .file = 0 };
    d.head = head; d.nhead = 1;
    d.fstep[0] = (uint32_t)(22050.0 / rate * 65536); d.fend[0] = an; d.fch[0] = 1;
    for (int t = 0; t < DW_TRACKS; t++) for (int k = 0; k < 2; k++) { st[t][k].cap = 32768; st[t][k].ring = malloc(32768 * 4); d.t[t].st[k] = &st[t][k]; }
    instruments((uint32_t)rate);
    if (solo >= 0) s.tr[solo].solo = 1;
    FILE *f = fopen(out, "wb");
    uint8_t h[44] = { 0 };
    fwrite(h, 1, 44, f);
    static int16_t pcm[DW_CHUNK * 2];
    uint32_t n = 0, most = 0;
    double   busy = 0;
    if (!sounds) { s.loop = 0; dw_send(&d, 0, DC_PLAY, 0, 1, 0); }
    uint32_t tail = 0;
    float    gr = 1;
    for (;; n += DW_CHUNK) {
        if (sounds) {
            const uint32_t each = (uint32_t)rate * 4, k = n / each, at = n % each;
            if (k >= (uint32_t)dw_npresets) break;
            if (at < DW_CHUNK) { dw_send(&d, 0, DC_CUT, 0, 0, 0); dw_preset_put(&s, 0, (int)k, 1); instruments((uint32_t)rate); }
            static const uint8_t ch[3][4] = { { 57, 60, 64, 69 }, { 53, 57, 60, 65 }, { 36, 38, 42, 46 } };
            const int cat = dw_presets[k].cat;
            for (int i = 0; i < 4; i++) {
                const int one = cat == 0 || cat == 1 || cat == 5, key = cat == 5 ? ch[2][i] : ch[0][i] - (cat == 0 ? 24 : 0) + (cat == 1 ? 12 : 0);
                const uint32_t a = (uint32_t)rate / 10 + (one ? (uint32_t)i * (uint32_t)rate / 2 : 0), b = a + (one ? (uint32_t)rate * 2 / 5 : (uint32_t)rate * 2);
                if (at <= a && at + DW_CHUNK > a) dw_send(&d, 0, DC_NOTE, 0, key, 100);
                if (at <= b && at + DW_CHUNK > b) dw_send(&d, 0, DC_NOTE, 0, key, 0);
            }
        } else if (!d.playing && n > DW_CHUNK && ++tail > (uint32_t)rate * 3 / DW_CHUNK) break;
        if (sec && n > (uint32_t)(sec * rate)) break;
        const clock_t c = clock();
        dw_render(&d, pcm);
        busy += (double)(clock() - c) / CLOCKS_PER_SEC;
        if ((uint32_t)d.sounding > most) most = (uint32_t)d.sounding;
        if (d.gr < gr) gr = d.gr;
        fwrite(pcm, 4, DW_CHUNK, f);
    }
    fseek(f, 0, SEEK_SET);
    dw_wav_head(h, n, (uint32_t)rate, 2);
    fwrite(h, 1, 44, f);
    fclose(f);
    printf("%s: %.1f s in %.2f s, voices at most %u, notes without a voice %u, starved %u, limiter at most %.1f dB, midi lost %u\n", s.name, (double)n / rate, busy, most, d.dropped, d.starved, 6.02 * __builtin_log2(gr), d.mlost);
    return 0;
}
