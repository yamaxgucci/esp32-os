/*
 * MORPH - the screen without a board: a picture of every page, and a random
 * hand let loose on it.
 *
 *   gcc -O2 -Iapps/common/wt -Iapps/morph -Iapps/musicgen -Isdk/include apps/morph/host/shot.c \
 *       apps/morph/morph_ui.c apps/musicgen/mg_font.c apps/common/wt/wt*.c -lm -o shot
 *   shot FOLDER [en]          PPM pictures
 *   shot fuzz N               N random touches; it must neither fall nor paint outside
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "morph_ui.h"
#include "wt_math.h"

static wt        s;
static wt_preset t;
static mui       u;
static wt_work   w;
static wt_table  tab[2];
static uint16_t  glass[MUI_W * MUI_H];
static int16_t   pcm[150 * 2 + 640];
static uint32_t  ms = 1000;
static const char *dir;

static void note(void *a, int k, int v) { (void)a; if (v) wt_note_on(&s, k, v); else wt_note_off(&s, k); }
static void table(int o)
{
    static wt_expr e;
    static wt_table two[2];
    const wt_source *q = &t.osc[o];
    if (q->kind == WTS_WAV || !wt_expr_parse(&e, q->text)) return;
    two[o] = tab[o];
    tab[o].frames = wt_expr_frames(&e, 16); tab[o].d = malloc(wt_table_bytes(tab[o].frames));
    (void)wt_table_expr(&tab[o], &e, q->kind == WTS_PARTIALS, &w, 0, 0);
    s.table[o] = &tab[o];
    free(two[o].d);
}
static void run(int blocks)
{
    static uint16_t px[MUI_W * 16 + 2];
    for (int i = 0; i < blocks; i++) { wt_render(&s, pcm, 192); ms += 5; }
    u.pcm = pcm; u.voices = s.sounding; u.load = 37;
    if (u.wish == MW_TABLE) { if (u.arg == 2) { table(0); table(1); } else if (u.arg < 2) table(u.arg); }
    if (u.wish == MW_MINE) { u.nmine = 3; strcpy(u.mine[0], "MY BASS"); strcpy(u.mine[1], "PAD 7"); strcpy(u.mine[2], "TEST"); }
    if (u.wish == MW_WAVES) { u.nfile = 14; for (int i = 0; i < 14; i++) sprintf(u.file[i], "WAVE%02d.WAV", i); }
    u.wish = 0;
    mui_tick(&u, ms);
    mui_rect r;
    while (mui_take(&u, &r)) for (int y = r.y; y < r.y + r.h; y += 16) {
        const mui_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
        if (q.x < 0 || q.y < 0 || q.x + q.w > MUI_W || q.y + q.h > MUI_H) { printf("outside: %d %d %d %d\n", q.x, q.y, q.w, q.h); exit(1); }
        px[q.w * q.h] = 0xBEEF;
        mui_band(&u, px, q);
        if (px[q.w * q.h] != 0xBEEF) { printf("painted past the end\n"); exit(1); }
        for (int j = 0; j < q.h; j++) memcpy(&glass[(q.y + j) * MUI_W + q.x], &px[j * q.w], (size_t)q.w * 2);
    }
}
static void tap(int x, int y) { mui_down(&u, 0, x, y); run(1); mui_up(&u, 0); ms += 500; run(20); }
static void shot(const char *name)
{
    char p[300];
    static uint16_t was[MUI_W * MUI_H];
    run(20);
    snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    FILE *f = fopen(p, "wb");
    fprintf(f, "P6 %d %d 255\n", MUI_W, MUI_H);
    for (int i = 0; i < MUI_W * MUI_H; i++) { const int c = glass[i]; fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f); }
    fclose(f);
    /* what was painted piece by piece is what is painted at once */
    memcpy(was, glass, sizeof was);
    mui_rect r = { 0, 0, MUI_W, MUI_H };
    for (int y = 0; y < MUI_H; y += 16) { r.y = (int16_t)y; r.h = 16; mui_band(&u, &glass[y * MUI_W], r); }
    int d = 0;
    for (int i = 0; i < MUI_W * MUI_H; i++) d += was[i] != glass[i];
    printf("%-12s %s\n", name, d ? "DIFFERS when painted anew" : "ok");
    if (d) printf("   %d points\n", d);
}
int main(int argc, char **argv)
{
    void *slow = malloc(wt_slow_size());
    wt_work_init(&w);
    wt_init(&s, slow, 44100);
    if (argc < 2) return 2;
    wt_fpreset_get(0, argc > 2 && argv[2][0] == 'e', &t); s.p = t.p;
    mui_init(&u, &s, &t);
    u.note = note; u.en = argc > 2 && argv[2][0] == 'e';
    strcpy(u.out, "/dev/pcmmix");
    table(0); table(1);
    if (!strcmp(argv[1], "fuzz")) {
        uint32_t r = argc > 3 ? (uint32_t)atoi(argv[3]) : 3;
        const int n = argc > 2 ? atoi(argv[2]) : 10000;
        u.en = 0;
        for (int i = 0; i < n; i++) {
            const int f = (int)(wt_rand(&r) % 6) - (int)(wt_rand(&r) % 20 == 0), x = (int)(wt_rand(&r) % 330) - 5, y = (int)(wt_rand(&r) % 250) - 5;
            switch (wt_rand(&r) % 8) {
            case 0: case 1: case 2: mui_down(&u, f, x, y); break;
            case 3: mui_move(&u, f, x, y); break;
            case 4: case 5: mui_up(&u, f); break;
            case 6: { const int k = (int)(wt_rand(&r) % 140); (void)mui_key(&u, k, (int)(wt_rand(&r) % 128), (int)(wt_rand(&r) & 1)); if (wt_rand(&r) & 1) mui_keyup(&u, k); break; }
            default: break;
            }
            if (i % 4 == 0) run(1);
            for (int k = 0; k < WT_NP; k++) if (s.p.v[k] < wt_params[k].least || s.p.v[k] > wt_params[k].most) { printf("%s = %d\n", wt_params[k].key, s.p.v[k]); return 1; }
        }
        printf("%d touches\n", n);
        return 0;
    }
    dir = argv[1];
    mui_down(&u, 1, 60, 230); run(60); shot("1-home");
    tap(160, 40); shot("1-list"); tap(30, 165); shot("1-mine"); tap(30, 190);
    tap(280, 190); shot("1-setup"); tap(280, 35);
    tap(40, 190); shot("1-name"); tap(60, 92);
    tap(68, 10); run(40); shot("2-osc-a"); tap(240, 62); shot("2-tables"); tap(280, 35); tap(255, 95); shot("2-formula"); tap(130, 95); shot("2-partials"); tap(210, 95);
    tap(60, 130); shot("2-warp"); tap(280, 35); tap(100, 36); shot("2-osc-b"); tap(300, 95); shot("2-wav"); tap(280, 35); tap(160, 36); shot("2-sub");
    tap(115, 10); shot("3-filter"); tap(60, 125); shot("3-types"); tap(280, 35);
    tap(160, 10); shot("4-env1"); tap(80, 36); shot("4-env2");
    tap(205, 10); shot("5-lfo"); mui_down(&u, 0, 5, 60); for (int i = 0; i < 31; i++) { mui_move(&u, 0, i * 10, 60 + (i * 37) % 60); run(1); } mui_up(&u, 0); shot("5-drawn"); tap(290, 140); shot("5-steps");
    tap(240, 36); shot("5-give"); tap(115, 10); mui_down(&u, 0, 140, 125); run(1); mui_move(&u, 0, 160, 110); run(1); mui_up(&u, 0); ms += 3000; shot("5-given");
    tap(250, 10); shot("6-matrix"); tap(30, 120); shot("6-source"); tap(60, 90); shot("6-group"); tap(60, 90); shot("6-target"); tap(60, 90); shot("6-new"); 
    tap(300, 10); shot("7-drive"); tap(70, 137); shot("7-echo"); tap(70, 162); shot("7-room");
    return 0;
}
