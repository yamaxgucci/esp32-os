/* SPDX-License-Identifier: Apache-2.0 */
/* The program in a browser: the same screen, the same synthesizer, compiled
 * for wasm32 with no library at all.  host/web.mjs builds the page. */
#include "mg_live.h"
#include "../mg_ui.h"
#define OUT __attribute__((visibility("default")))

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

static mg_comp   c[3];
static mg_ev     ev[MG_MAXEV * 4];
static mg_player p;
static mg_ui     u;
static mg_bank   bank;
static mg_inst   inst[MG_DECKS * MG_DECK];
static mg_synth *s;
static mg_live  *live;
static _Alignas(16) uint8_t pool[1024 * 1024];
static size_t    used;
static uint8_t   file[5 << 20];
#ifndef MG_SMALL
static int16_t   ring[6 * MG_RATE];
#endif
static int16_t   pcm[1024 * 2];
static uint16_t  band[MG_W * 16];
static uint32_t  screen[MG_W * MG_H];

static void *take(size_t n) { void *q = pool + used; used += (n + 15) & ~(size_t)15; return used <= sizeof pool ? q : 0; }

OUT uint8_t  *web_file(void) { return file; }
OUT int16_t  *web_pcm(void) { return pcm; }
OUT uint32_t *web_screen(void) { return screen; }
/* level 1: as on the board; 2: as in the browser version, with two sides to every preset */
OUT int web_init(uint32_t size, uint32_t vox, uint32_t rnd, int en, int level) /* vox: bytes of MUSICGEN.VOX right after the bank */
{
#ifdef MG_SMALL
    level = 0;
#endif
    size_t lines, n = mg_synth_size(level, &lines);
    s = take(n);
    void *mem = take(lines);
    size_t hot;
    live = take(mg_live_size(&hot));
    void *core = take(hot);
    if (!core) return 0;
    mg_synth_init(s, level, mem);
    mg_live_init(live, core);
    const int have = size && mg_bank_init(&bank, file, size, inst);
    mg_synth_bank(s, inst, have ? live : 0);
    mg_player_init(&p, c, s, ev, have ? &bank : 0);
#ifndef MG_SMALL
    mg_sing *g = vox ? take(mg_sing_size()) : 0;
    if (g && mg_sing_init(g, file + size, vox, ring, (int)(sizeof ring / 2))) { mg_synth_sung(s, mg_sing_table(g)); p.sing = g; }
#else
    (void)vox;
#endif
    mg_ui_init(&u, &p, rnd);
    mg_ui_style(&u, 0); p.set.seed = 1 + rnd % 9999;
    u.en = en;
    mg_ui_all(&u);
    mg_synth_treble(s, (float)u.treble); mg_synth_master(s, (float)u.volume);
    return 1 + have;
}
OUT void web_render(int n)
{
    while (mg_player_step(&p)) { }
    mg_synth_render(s, pcm, n, 2);
#ifdef MG_SMALL /* that board has one speaker, on a converter of eight bits */
    for (int i = 0; i < n; i++) { const int x = (pcm[2 * i] + pcm[2 * i + 1]) / 2; pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(x + 128 > 32767 ? 32512 : (x + 128) & ~255); }
#endif
}
OUT void web_down(int x, int y) { mg_ui_down(&u, x, y); }
OUT void web_move(int x, int y) { mg_ui_move(&u, x, y); }
OUT void web_up(void) { mg_ui_up(&u); }
OUT int  web_key(int k, int again) { return mg_ui_key(&u, k, again); }
OUT int  web_tones(void) { return mg_live_count(live, 0); }
OUT int  web_voices(void) { return mg_synth_active(s); }
/* what the listener has set, in and out of web_keep(): the page keeps it */
static uint8_t   keep[MG_KEEP];
OUT uint8_t *web_keep(void) { return keep; }
OUT int  web_save(void) { return mg_ui_save(&u, keep); }
OUT int  web_load(int n)
{
    const int ok = mg_ui_load(&u, keep, n);
    if (ok) { mg_synth_treble(s, (float)u.treble); mg_synth_master(s, (float)u.volume); }
    return ok;
}
OUT int  web_playing(void) { return p.playing; }
/* paints what changed; 0: nothing did */
OUT int web_paint(uint32_t ms)
{
    mg_rect r;
    int     any = 0;
    if (!p.playing) (void)mg_player_step(&p);
    mg_ui_tick(&u, ms);
    while (mg_ui_take(&u, &r)) {
        any = 1;
        for (int y = r.y; y < r.y + r.h; y += 16) {
            const mg_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
            mg_ui_band(&u, band, q);
            for (int j = 0; j < q.h; j++) for (int i = 0; i < q.w; i++) {
                const uint32_t v = band[j * q.w + i];
                screen[(q.y + j) * MG_W + q.x + i] = 0xff000000u | (v & 31) * 255 / 31 << 16 | (v >> 5 & 63) * 255 / 63 << 8 | (v >> 11) * 255 / 31;
            }
        }
    }
    return any;
}
