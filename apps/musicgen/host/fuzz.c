/* SPDX-License-Identifier: Apache-2.0 */
/* Random fingers and keys on the screen code:  fuzz [seed] [steps] [bank] */
#include <stdio.h>
#include <stdlib.h>

#include "mg_live.h"
#include "../mg_ui.h"
#ifdef MG_SMALL
#define LV 0
#else
#define LV 1
#endif
static mg_sing *singer(mg_synth *s) /* VOX=file */
{
#ifndef MG_SMALL
    static uint8_t x[1 << 20]; static int16_t ring[6 * MG_RATE];
    FILE *h = getenv("VOX") ? fopen(getenv("VOX"), "rb") : 0;
    if (!h) return 0;
    mg_sing *g = malloc(mg_sing_size());
    if (!mg_sing_init(g, x, (uint32_t)fread(x, 1, sizeof x, h), ring, 6 * MG_RATE)) { printf("no voice\n"); exit(1); }
    fclose(h); mg_synth_sung(s, mg_sing_table(g));
    return g;
#else
    (void)s; return 0;
#endif
}
int main(int n, char **v)
{
    static mg_comp c[3]; static mg_ev ev[MG_MAXEV * 4]; static mg_player p; static mg_ui u;
    static int16_t o[512]; static uint16_t px[320 * 16];
    size_t lines; long touched = 0, bars = 0; int played = 0; uint32_t ms = 0;
    mg_synth *s = malloc(mg_synth_size(LV, &lines));
    srand(n > 1 ? atoi(v[1]) : 1);
    mg_synth_init(s, LV, malloc(lines));
    static mg_bank bank; static mg_inst inst[MG_DECKS * MG_DECK]; static uint8_t f[4 << 20]; int have = 0;
    if (n > 3) { FILE *h = fopen(v[3], "rb"); if (h) { have = mg_bank_init(&bank, f, (uint32_t)fread(f, 1, sizeof f, h), inst); fclose(h); } if (!have) { printf("no bank\n"); return 1; } }
    size_t hot; mg_live *live = malloc(mg_live_size(&hot)); mg_live_init(live, malloc(hot)); mg_synth_bank(s, inst, live);
    mg_player_init(&p, c, s, ev, have ? &bank : 0); p.sing = singer(s); p.set.voice = p.sing != 0; mg_ui_init(&u, &p, 9);
    for (int i = 0; i < (n > 2 ? atoi(v[2]) : 20000); i++) {
        const int r = rand() % 40;
        if (r == 0) { mg_ui_down(&u, rand() % 340 - 10, rand() % 260 - 10); touched++; }
        if (r == 1) mg_ui_move(&u, rand() % 400 - 40, rand() % 300 - 30);
        if (r == 2) mg_ui_up(&u);
        if (r == 3) (void)mg_ui_key(&u, 4 + rand() % 0x50, rand() & 1);
        bars += mg_player_step(&p);
        for (int k = 0; k < 4; k++) mg_synth_render(s, o, 256, 2);
        mg_ui_tick(&u, ms += 46);
        mg_rect q;
        while (mg_ui_take(&u, &q)) {
            if (q.x < 0 || q.y < 0 || q.w <= 0 || q.h <= 0 || q.x + q.w > 320 || q.y + q.h > 240) { printf("bad rectangle %d %d %d %d\n", q.x, q.y, q.w, q.h); return 1; }
            for (int y = q.y; y < q.y + q.h; y += 16) { mg_rect w = { q.x, (int16_t)y, q.w, (int16_t)(q.y + q.h - y < 16 ? q.y + q.h - y : 16) }; mg_ui_band(&u, px, w); }
        }
        for (int k = 0; k < 512; k++) if (o[k] > 200 || o[k] < -200) { played++; break; }
    }
    printf("%ld touches, %ld bars, sound in %d steps\n", touched, bars, played);
    return 0;
}
