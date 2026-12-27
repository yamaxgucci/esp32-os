/* SPDX-License-Identifier: Apache-2.0 */
/* Takes pictures of the screen on the host:  mgshot <outdir> [en] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../mg_ui.h"
static mg_comp   c[3];
static mg_ev     ev[MG_MAXEV * 4];
static mg_bank   bank; /* empty: the page should show the switch */
static mg_player p;
static mg_ui     u;
static mg_synth *s;
static uint16_t  screen[MG_H][MG_W];
static const char *dir;
static void run(double sec)
{
    static int16_t o[MG_BLOCK * 2 * 2];
    static uint32_t ms;
    for (uint32_t n = 0; n < sec * MG_RATE; n += MG_BLOCK * 2) { while (mg_player_step(&p)) { } mg_synth_render(s, o, MG_BLOCK * 2, 2); ms += 6; mg_ui_tick(&u, ms); }
}
static void shot(const char *name)
{
    static uint16_t px[320 * 16];
    mg_rect r;
    char f[300];
    while (mg_ui_take(&u, &r)) for (int y = r.y; y < r.y + r.h; y += 16) { /* as the board does it */
        mg_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
        mg_ui_band(&u, px, q);
        for (int j = 0; j < q.h; j++) memcpy(&screen[q.y + j][q.x], px + j * q.w, (size_t)q.w * 2);
    }
    snprintf(f, sizeof f, "%s/%s.ppm", dir, name);
    FILE *o = fopen(f, "wb");
    fprintf(o, "P6 %d %d 255\n", MG_W, MG_H);
    for (int i = 0; i < MG_W * MG_H; i++) { const int v = ((uint16_t *)screen)[i]; fputc((v >> 11) * 255 / 31, o); fputc((v >> 5 & 63) * 255 / 63, o); fputc((v & 31) * 255 / 31, o); }
    fclose(o);
}
static void tap(int x, int y) { mg_ui_down(&u, x, y); mg_ui_up(&u); }
int main(int n, char **v)
{
    size_t lines;
    dir = v[1];
    s = malloc(mg_synth_size(1, &lines));
    mg_synth_init(s, 1, malloc(lines));
    mg_player_init(&p, c, s, ev, &bank);
    p.set.seed = 4711; p.set.intensity = .4f; p.set.valence = -.45f; p.set.tension = .45f;
    mg_ui_init(&u, &p, 77);
    if (n > 2) u.en = 1;
    shot("1-silent");
    tap(40, 210); run(9); shot("2-playing");
    mg_ui_down(&u, 90, 60); mg_ui_move(&u, 130, 50); mg_ui_up(&u); tap(186, 60); run(9); shot("3-moving");
    tap(100, 10); shot("4-style");
    tap(40, 34 + 41 * 3 + 10); tap(280, 60); run(6); shot("5-space");
    tap(20, 10); tap(200, 210); run(12); tap(60, 90); tap(160, 130); run(3); shot("6-parts");
    mg_ui_down(&u, 120, 95); mg_ui_move(&u, 130, 95); mg_ui_move(&u, 155, 96); shot("6-volume"); mg_ui_up(&u); mg_ui_down(&u, 250, 50); mg_ui_move(&u, 240, 50); mg_ui_move(&u, 215, 50); mg_ui_up(&u); shot("6-volumes");
    tap(260, 12); tap(60, 50); shot("7-solo");
    tap(20, 10); tap(290, 210); tap(290, 45); tap(290, 45); tap(290, 75); u.load = 47; shot("8-more");
    mg_ui_key(&u, 0x51, 0); shot("9-more-keys");
    tap(290, 31 + 6 * 26 + 10); run(1); shot("10-sounds");
    return 0;
}
