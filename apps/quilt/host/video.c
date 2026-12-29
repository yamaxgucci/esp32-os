/*
 * QUILT and MORPH shown at work: a film made on a computer, picture and sound.
 *
 *   video OUT.avi [list] [preset=N] [morph]        morph: its sound alone
 *
 * The screens and the engines are the programs' own, and the notes of QUILT's
 * MIDI track go to MORPH as they do on the board; the fingers are a list of
 * gestures below.  An emulator is too slow to play in time, so time here is
 * counted: 1470 frames of sound to a picture.  Needs MORPH's sources (another
 * branch) and ffmpeg; how it is built: apps/quilt/README.md.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ql_ui.h"
#include "morph_ui.h"

#define RATE 44100
#define FPS 30
#define SC 4
#define SECS 15.4
enum { W = 320, H = 240 };

static dw *d; static dw_song *s; static dw_undo *un; static qui q; static dw_inst inst[DW_FACTORY];
static wt m; static wt_preset mt; static mui u; static wt_work work; static wt_table tab[2];
static uint16_t glass[2][W * H];
static uint8_t  big[W * SC * H * SC * 3];
static int      front;
static double   now = -1;

static void note(void *a, int k, int v) { (void)a; if (v) wt_note_on(&m, k, v); else wt_note_off(&m, k); }
static void table(int o)
{
    static wt_expr e;
    const wt_source *k = &mt.osc[o];
    if (k->kind == WTS_WAV || !wt_expr_parse(&e, k->text)) return;
    tab[o].frames = wt_expr_frames(&e, 16); tab[o].d = malloc(wt_table_bytes(tab[o].frames));
    (void)wt_table_expr(&tab[o], &e, k->kind == WTS_PARTIALS, &work, 0, 0);
    m.table[o] = &tab[o];
}

/* ---- the hand ------------------------------------------------------------- */

/* where: a thing of QUILT's page by kind and id (kind 0: the point itself, and always so in MORPH) */
typedef struct { double t, len; int app, kind, id, x, y; int dx, dy; int back; } hand; /* back: there and back again */
enum { BTN = 1, TAB = 4, KNOB = 5, CELL = 6, SCENE = 8, ROW = 10, STRIP = 19 };
static hand script[] = {
    { .45, .15, 0, SCENE, 2 },
    { 2.35, .15, 0, CELL, 2 * DW_TRACKS },
    { 2.70, .15, 0, BTN, 7 },
    { 3.15, 1.35, 0, ROW, 5, .dx = 250 },
    { 4.70, .12, 0, TAB, QP_SCENES },
    { 5.00, .12, 0, CELL, 2 * DW_TRACKS + 4 },
    { 5.30, .12, 0, TAB, QP_SOUND },
    { 5.60, .12, 0, BTN, 37 },
    { 5.95, 1.75, 0, KNOB, 18, .dy = 110, .back = 1 },
    { 7.90, .15, 0, TAB, QP_MIX },
    { 8.25, .75, 0, STRIP, 7, .dy = -28 },
    { 9.65, 1.45, 1, 0, 0, 180, 76, .dy = -90, .back = 1 },
    { 11.25, .15, 1, 0, 0, 68, 11 },
    { 11.60, 1.30, 1, 0, 0, 20, 126, .dy = -120, .back = 1 },
    { 13.05, .15, 1, 0, 0, 114, 11 },
    { 13.35, 1.10, 1, 0, 0, 100, 125, .dy = 75, .back = 1 },
};
static const struct { double t; int app; } turns[] = { { 9.30, 1 }, { 14.60, 0 } };
static double fx = 160, fy = 120, press; /* where the finger is, how much of it is seen */

static void hands(void)
{
    static int down = -1; static double x0, y0;
    press *= .80;
    for (int i = 0; i < (int)(sizeof script / sizeof *script); i++) {
        hand *h = &script[i];
        if (now >= h->t && h->len > 0 && down < 0 && now < h->t + h->len) {
            x0 = h->x; y0 = h->y;
            if (h->kind) {
                int found = 0;
                for (int k = 0; k < q.n; k++) if (q.it[k].kind == h->kind && q.it[k].id == h->id) { const q_rect r = q.it[k].r; x0 = r.x + r.w / 2; y0 = r.y + r.h / 2; if (h->kind == ROW) x0 = r.x + 8; found = 1; }
                if (!found) { printf("%.2f: no thing of kind %d id %d on page %d\n", now, h->kind, h->id, q.page); h->len = 0; continue; }
            }
            down = i; fx = x0; fy = y0; press = 1;
            if (h->app) mui_down(&u, 0, (int)fx, (int)fy); else qui_down(&q, 0, (int)fx, (int)fy);
        }
        if (down == i) {
            double k = (now - h->t) / h->len; k = k > 1 ? 1 : k;
            press = 1;
            const double e = h->back == 1 ? .5 - .5 * cos(k * 6.2831853) : .5 - .5 * cos(k * 3.14159265);
            fx = x0 + h->dx * e; fy = y0 + h->dy * e;
            if (h->app) mui_move(&u, 0, (int)fx, (int)fy); else qui_move(&q, 0, (int)fx, (int)fy);
            if (k >= 1) { if (h->app) mui_up(&u, 0); else qui_up(&q, 0); down = -1; h->len = 0; }
        }
    }
}

/* ---- the picture ------------------------------------------------------------ */

static void paint(void)
{
    static uint16_t px[W * 16 + 2];
    q_rect r; mui_rect a;
    while (qui_take(&q, &r)) for (int y = r.y; y < r.y + r.h; y += 16) {
        const q_rect b = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
        qui_band(&q, px, b);
        for (int j = 0; j < b.h; j++) memcpy(&glass[0][(b.y + j) * W + b.x], &px[j * b.w], (size_t)b.w * 2);
    }
    while (mui_take(&u, &a)) for (int y = a.y; y < a.y + a.h; y += 16) {
        const mui_rect b = { a.x, (int16_t)y, a.w, (int16_t)(a.y + a.h - y < 16 ? a.y + a.h - y : 16) };
        mui_band(&u, px, b);
        for (int j = 0; j < b.h; j++) memcpy(&glass[1][(b.y + j) * W + b.x], &px[j * b.w], (size_t)b.w * 2);
    }
    for (int y = 0; y < H * SC; y++) for (int x = 0; x < W * SC; x++) {
        const int c = glass[front][y / SC * W + x / SC];
        uint8_t *o = &big[(y * W * SC + x) * 3];
        double v[3] = { (c >> 11) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31 };
        if (press > .03) {
            const double l = hypot(x - fx * SC, y - fy * SC), ring = fabs(l - 34) < 4 ? 1 - fabs(l - 34) / 4 : 0, in = l < 34 ? .28 : 0;
            const double k = (ring > in ? ring : in) * press;
            for (int i = 0; i < 3; i++) v[i] += (255 - v[i]) * k;
        }
        for (int i = 0; i < 3; i++) o[i] = (uint8_t)v[i];
    }
}

int main(int argc, char **argv)
{
    const char *out = "video.avi"; int preset = 25, alone = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "list")) { for (int k = 0; k < wt_nfpresets; k++) { wt_fpreset_get(k, 0, &mt); printf("%d %s: waves %s, filter %d, mode %d, cutoff %d\n", k, mt.name, mt.osc[0].text, mt.p.v[WP_F1_TYPE], mt.p.v[WP_MODE], mt.p.v[WP_F1_CUT]); } return 0; }
        else if (!strncmp(argv[i], "preset=", 7)) preset = atoi(argv[i] + 7);
        else if (!strcmp(argv[i], "morph")) alone = 1;
        else out = argv[i];
    }
    d = calloc(1, sizeof *d); s = calloc(1, sizeof *s); un = calloc(1, sizeof *un);
    dw_demo(s, 0);
    dw_init(d, s, RATE, calloc(1, dw_slow_size(RATE)), calloc(1, dw_room_size()));
    for (int t = 0; t < s->ntr; t++) if (s->tr[t].kind == DK_PCM && s->tr[t].inst[0] == '*') { const int w = s->tr[t].inst[1] - '0'; if (!inst[w].n) dw_factory_make(w, &inst[w], calloc(dw_factory_frames(w), 2), RATE); d->t[t].inst = &inst[w]; }
    static int16_t air[200000]; static dw_head head[DW_HEADS]; static dw_stream st[DW_TRACKS][2];
    const uint32_t an = dw_demo_wav(air, 0, 200000);
    head[0] = (dw_head){ .d = air, .from = 0, .n = an, .ok = 1, .file = 0 };
    d->head = head; d->nhead = 1; d->fstep[0] = 32768; d->fend[0] = an; d->fch[0] = 1;
    for (int t = 0; t < DW_TRACKS; t++) for (int k = 0; k < 2; k++) { st[t][k].cap = 32768; st[t][k].ring = malloc(32768 * 4); d->t[t].st[k] = &st[t][k]; }
    qui_init(&q, d, un, W, H); qui_opened(&q); q.nout = 1; strcpy(q.out[0], "MORPH"); q.kept = q.rev;

    wt_work_init(&work);
    wt_init(&m, malloc(wt_slow_size()), RATE);
    wt_fpreset_get(preset, 0, &mt); m.p = mt.p;
    mui_init(&u, &m, &mt); u.note = note; u.midi = 1; u.preset = preset; strcpy(u.out, "pcmmix");
    table(0); table(1);

    char cmd[600];
    snprintf(cmd, sizeof cmd, "%s.wav", out);
    FILE *wav = fopen(cmd, "wb+");
    snprintf(cmd, sizeof cmd, "ffmpeg -v error -y -f rawvideo -pix_fmt rgb24 -s %dx%d -r %d -i - -c:v libx264 -qp 0 -preset ultrafast \"%s\"", W * SC, H * SC, FPS, out);
    FILE *film = popen(cmd, "wb");
    if (!wav || !film) return 1;
    uint8_t h[44]; dw_wav_head(h, 0, RATE, 2); fwrite(h, 1, 44, wav);

    /* three bars of the verse go by before the film begins, so that the scene changes in it soon */
    const double bar = 240.0 / (s->tempo / 10.0), before = 2.75 * bar;
    dw_send(d, 0, DC_PLAY, 1, 1, 0); q.sc = 1;
    uint32_t n = 0, pictures = 0, kept = 0; int turn = 0, top = 0; double ea = 1, eb = 1;
    const uint32_t skip = (uint32_t)(before * RATE), end = skip + (uint32_t)(SECS * RATE);
    while (n < end) {
        static int16_t a[DW_CHUNK * 2], b[DW_CHUNK * 2];
        dw_midi e;
        dw_render(d, a);
        while (dw_midi_get(d, &e)) if (e.tr != 255) {
            const int k = e.d1 & 127, v = e.d2 & 127, on = (e.st & 0xF0) == 0x90 && v;
            if ((e.st & 0xE0) == 0x80) { if (on) u.wire[k >> 5] |= 1u << (k & 31); else u.wire[k >> 5] &= ~(1u << (k & 31)); note(0, k, on ? v : 0); }
            else if ((e.st & 0xF0) == 0xB0) { const int to = k == 7 ? WP_VOL : k == 71 ? WP_F1_RES : k == 74 ? WP_F1_CUT : -1; if (to >= 0) { m.p.v[to] = (int16_t)(v * 1000 / 127); u.touched = 1; } } /* as morph.c does */
        }
        wt_render(&m, b, DW_CHUNK);
        u.pcm = b; u.voices = m.sounding; u.load = 20; q.load = 43; /* as on the S3-CAM, both at 22 050 */
        if (now > 2.2) for (int i = 0; i < DW_CHUNK * 2; i++) { ea += (double)a[i] * a[i]; eb += (double)b[i] * b[i]; }
        for (int i = 0; i < DW_CHUNK * 2; i++) { int v = ((alone ? 0 : a[i] * 3) + b[i] * 3) / 7; if (abs(v) > top) top = abs(v); a[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
        n += DW_CHUNK;
        now = ((double)n - skip) / RATE;
        const uint32_t ms = 1000 + (uint32_t)((uint64_t)n * 1000 / RATE);
        qui_tick(&q, ms); mui_tick(&u, ms); q.wish = u.wish = 0;
        if (n > skip) { fwrite(a, 4, DW_CHUNK, wav); kept += DW_CHUNK; }
        if (now >= (double)pictures / FPS) {
            if (turn < 2 && now >= turns[turn].t) { front = turns[turn].app; if (turn == 1) { q.page = QP_SCENES; } turn++; }
            hands();
            paint();
            fwrite(big, 1, sizeof big, film); pictures++;
        }
    }
    dw_wav_head(h, kept, RATE, 2); rewind(wav); fwrite(h, 1, 44, wav); fclose(wav);
    printf("%u pictures, %.1f s, loudest %d%%, MORPH %.1f dB of QUILT, film %d\n", (unsigned)pictures, (double)kept / RATE, top * 100 / 32767, 10 * log10(eb / ea), pclose(film));
    return 0;
}
