/*
 * PIANO - the screen without a board: pictures, and a random hand.
 *   gcc -O2 -Iapps/common/wt -Iapps/piano -Iapps/musicgen -Isdk/include apps/piano/host/shot.c
 *       apps/piano/piano_ui.c apps/musicgen/mg_font.c apps/common/wt/wt_math.c -o shot
 *   shot FOLDER | shot fuzz N
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "piano_ui.h"

static pui      u;
static uint16_t glass[PUI_W * PUI_H], again[PUI_W * PUI_H];
static uint32_t ms;
static int      held;
static void note(void *a, int k, int v) { (void)a; if (k < 0 || k > 127) exit(3); held += v ? 1 : -1; if (k >= 21 && k <= 108 && v) u.rings[(k - 21) >> 5] |= 1u << ((k - 21) & 31); }
static void paint(uint16_t *to, pui_rect r)
{
    static uint16_t px[PUI_W * 16 + 1];
    for (int y = r.y; y < r.y + r.h; y += 16) {
        const pui_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
        if (q.x < 0 || q.y < 0 || q.x + q.w > PUI_W || q.y + q.h > PUI_H) { printf("outside\n"); exit(1); }
        px[q.w * q.h] = 0xBEEF;
        pui_band(&u, px, q);
        if (px[q.w * q.h] != 0xBEEF) { printf("past the end\n"); exit(1); }
        for (int j = 0; j < q.h; j++) memcpy(&to[(q.y + j) * PUI_W + q.x], &px[j * q.w], (size_t)q.w * 2);
    }
}
static void run(const char *say)
{
    pui_rect r;
    pui_tick(&u, ms += 20);
    while (pui_take(&u, &r)) paint(glass, r);
    paint(again, (pui_rect){ 0, 0, PUI_W, PUI_H });
    if (memcmp(again, glass, sizeof glass)) { printf("%s: DIFFERS when painted anew\n", say); exit(1); }
}
static void shot(const char *dir, const char *name)
{
    char p[300];
    run(name);
    snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) exit(2);
    fprintf(f, "P6 %d %d 255\n", PUI_W, PUI_H);
    for (int i = 0; i < PUI_W * PUI_H; i++) { const int c = glass[i]; fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f); }
    fclose(f);
    printf("%s ok\n", name);
}
int main(int argc, char **argv)
{
    pui_init(&u);
    u.voices = 2;
    u.note = note;
    if (argc > 2) {
        srand(7);
        for (int i = 0; i < atoi(argv[2]); i++) {
            const int f = rand() % 5, x = rand() % 340 - 10, y = rand() % 260 - 10;
            switch (rand() % 6) { case 0: case 1: pui_down(&u, f, x, y); break; case 2: case 3: pui_move(&u, f, x, y); break; case 4: pui_up(&u, f); break; default: { const int c = rand() % 128; (void)pui_key(&u, c, 0); if (rand() % 2) pui_keyup(&u, c); } }
            for (int k = 0; k < PK_N; k++) if (u.knob[k] < 0 || u.knob[k] > 100) return 4;
            if (i % 16 == 0) run("fuzz");
        }
        for (int i = 0; i < 5; i++) pui_up(&u, i);
        for (int i = 0; i < 256; i++) pui_keyup(&u, i);
        printf("held after all is let go: %d\n", held);
        return held != 0;
    }
    if (argc < 2) return 2;
    shot(argv[1], "ru");
    u.en = 1; u.midi = 1; u.notes = 5; u.load = 9;
    pui_down(&u, 0, 40, 220); pui_down(&u, 1, 87, 220); pui_down(&u, 2, 135, 150); u.lift = 100; u.foot = 1; u.sel = 2; u.knob[2] = 70;
    u.wire[1] |= 1u << (36 - 32);
    shot(argv[1], "chord");
    pui_down(&u, 3, 90, 8); pui_up(&u, 3); u.voice = 1; u.knob[PK_PAD] = 50; u.sel = PK_FILTER;
    shot(argv[1], "pad");
    pui_down(&u, 3, 20, 8); pui_up(&u, 3);
    u.knobs = 4; pui_all(&u); u.demo = 1; pui_up(&u, 0); pui_up(&u, 1); pui_up(&u, 2); pui_down(&u, 0, 310, 110);
    shot(argv[1], "cyd");
    return 0;
}
