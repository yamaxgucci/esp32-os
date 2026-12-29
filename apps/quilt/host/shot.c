/*
 * QUILT - the screen without a board: a picture of every page, and a random
 * hand let loose on it.
 *
 *   gcc -O2 -Iapps/common/daw -Iapps/quilt -Iapps/musicgen -Isdk/include apps/quilt/host/shot.c \
 *       apps/quilt/ql_ui.c apps/musicgen/mg_font.c apps/common/daw/dw_*.c -lm -o shot
 *   shot FOLDER [en] [WxH]     PPM pictures; words that do not fit are named
 *   shot fuzz N [WxH]          N random touches; it must neither fall nor paint outside
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ql_ui.h"

static dw       *d;
static dw_song  *s;
static dw_undo  *un;
static qui       u;
static dw_inst   inst[DW_FACTORY];
static uint16_t  glass[1024 * 800], line_[1024 * 16 + 1];
static uint32_t  ms = 1000;
static int       W = 320, H = 240, bad, tight;
static const char *dir, *where;
static int       fx, fy, tx, ty; /* where the last difference was */

static void told(const char *t, int has, int needs)
{
    static char seen[200][40]; static int n;
    for (int i = 0; i < n; i++) if (!strncmp(seen[i], t, 39)) return;
    if (n < 200) { strncpy(seen[n], t, 39); n++; }
    printf("  tight on %s: \"%s\" has %d, needs %d\n", where, t, has, needs);
    tight++;
}
static void give(void) { for (int t = 0; t < DW_TRACKS; t++) d->t[t].inst = s->tr[t].kind == DK_PCM && s->tr[t].inst[0] == '*' ? &inst[(s->tr[t].inst[1] - '0') % DW_FACTORY] : NULL; for (int i = 0; i < DW_FILES; i++) { d->fstep[i] = s->file[i][0] ? 32768 : 0; d->fend[i] = 1 << 20; d->fch[i] = 1; } }
static void run(int turns)
{
    int16_t out[DW_CHUNK * 2];
    for (int i = 0; i < turns; i++) { dw_midi m; dw_render(d, out); while (dw_midi_get(d, &m)) { } ms += 6; if (dw_rec_take(d, un, 24)) u.rev++; }
    if (u.wish == QW_LIST && u.arg != QO_OUT) { u.nfile = 14; for (int i = 0; i < 14; i++) snprintf(u.file[i], DW_PATH, "A:\\QUILT\\SONG%02d.%s", i, u.arg == QO_OPEN ? "QLT" : u.arg == QO_MID ? "MID" : "WAV"); }
    if (u.wish == QW_LIST && u.arg == QO_OUT) { u.nout = 2; strcpy(u.out[0], "MORPH"); strcpy(u.out[1], "USB Synthesizer"); }
    if (u.wish == QW_DEMO) { dw_demo(s, u.arg); dw_forget(d); qui_opened(&u); }
    if (u.wish == QW_NEW) { dw_song_new(s); dw_forget(d); qui_opened(&u); }
    if (u.wish == QW_WAV) { const int c = s->cell[u.sc][u.tr]; if (c < DW_CLIPS && s->clip[c].nreg < DW_REGS) { dw_clip *q = &s->clip[c]; q->reg[q->nreg] = (dw_region){ (uint16_t)(q->nreg * 96), 0, 0, (uint8_t)dw_file_of(s, u.file[u.arg]), 100, 0, 0 }; q->nreg++; } }
    u.wish = 0;
    give();
    qui_tick(&u, ms);
    q_rect r;
    while (qui_take(&u, &r)) for (int y = r.y; y < r.y + r.h; y += 16) {
        const q_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < 16 ? r.y + r.h - y : 16) };
        if (q.x < 0 || q.y < 0 || q.x + q.w > W || q.y + q.h > H) { printf("outside: %d %d %d %d\n", q.x, q.y, q.w, q.h); exit(1); }
        line_[q.w * q.h] = 0xBEEF;
        qui_band(&u, line_, q);
        if (line_[q.w * q.h] != 0xBEEF) { printf("painted past the end\n"); exit(1); }
        for (int j = 0; j < q.h; j++) memcpy(&glass[(q.y + j) * W + q.x], &line_[j * q.w], (size_t)q.w * 2);
    }
}
/* what was painted piece by piece is what is painted at once */
static int differs(void)
{
    int n = 0;
    fx = W; fy = H; tx = ty = 0;
    for (int y = 0; y < H; y += 16) { const q_rect r = { 0, (int16_t)y, (int16_t)W, (int16_t)(H - y < 16 ? H - y : 16) }; qui_band(&u, line_, r); for (int i = 0; i < W * r.h; i++) if (line_[i] != glass[y * W + i]) { const int x = i % W, v = y + i / W; n++; if (x < fx) fx = x; if (x > tx) tx = x; if (v < fy) fy = v; if (v > ty) ty = v; } }
    return n;
}
/* things of one page lie side by side */
static void overlaps(const char *name)
{
    for (int i = 0; i < u.n; i++) for (int k = 0; k < i; k++) {
        const q_rect *a = &u.it[i].r, *b = &u.it[k].r;
        if (u.it[i].kind == 13 || u.it[i].kind == 24 || u.it[i].kind == 16 || u.it[k].kind == 15 || u.it[i].kind == 22) continue;
        if (a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h) { printf("  %s: %d (kind %d id %d) lies over %d (kind %d id %d)\n", name, i, u.it[i].kind, u.it[i].id, k, u.it[k].kind, u.it[k].id); bad++; }
        if (a->x < 0 || a->y < 0 || a->x + a->w > W || a->y + a->h > H) { printf("  %s: %d leaves the screen\n", name, i); bad++; }
    }
}
static void shot(const char *name)
{
    char p[300];
    where = name;
    run(1);
    snprintf(p, sizeof p, "%s/%s.ppm", dir, name);
    FILE *f = fopen(p, "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int i = 0; i < W * H; i++) { const int c = glass[i]; fputc((c >> 11) * 255 / 31, f); fputc((c >> 5 & 63) * 255 / 63, f); fputc((c & 31) * 255 / 31, f); }
    fclose(f);
    const int n = differs();
    if (n) { printf("  %s DIFFERS when painted anew: %d points\n", name, n); bad++; }
    overlaps(name);
}
/* A finger quicker than the painter: the second touch is of what the first has brought. */
static void hurry(void)
{
    static const int at[2][2] = { { 277, 72 }, { 300, 40 } }; /* the examples, and their X: Song: NAME lies under it */
    if (W != 320 || H != 240) return;
    u.page = QP_FILE;
    run(1);
    for (int i = 0; i < 2; i++) {
        qui_down(&u, 0, at[i][0], at[i][1]); qui_up(&u, 0); /* and nothing painted between */
        if (!i && u.over == QO_NONE) { printf("  a quick finger: no list came\n"); bad++; }
    }
    if (u.over != QO_NONE) { printf("  a quick finger: the X was not hit, over %d\n", u.over); bad++; }
    u.over = QO_NONE; u.page = QP_SCENES; run(1);
}
static int next(uint32_t *r) { *r = *r * 1664525u + 1013904223u; return (int)(*r >> 8); }
static void demo(int i) { u.wish = QW_DEMO; u.arg = i; run(1); }
int main(int argc, char **argv)
{
    int fuzz = 0;
    d = calloc(1, sizeof *d); s = calloc(1, sizeof *s); un = calloc(1, sizeof *un);
    dw_song_new(s);
    dw_init(d, s, 22050, calloc(1, dw_slow_size(22050)), calloc(1, dw_room_size()));
    for (int i = 0; i < DW_FACTORY; i++) dw_factory_make(i, &inst[i], calloc(dw_factory_frames(i), 2), 22050);
    for (int i = 1; i < argc; i++) { int a, b; if (sscanf(argv[i], "%dx%d", &a, &b) == 2) { W = a; H = b; } }
    qui_init(&u, d, un, W, H);
    if (argc > 2 && !strcmp(argv[1], "fuzz")) {
        fuzz = atoi(argv[2]);
        demo(0);
        hurry();
        uint32_t r = 12345;
        #define RND(n) (next(&r) % (n))
        int x[Q_FINGERS] = { 0 }, y[Q_FINGERS] = { 0 };
        for (int i = 0; i < fuzz; i++) {
            const int k = RND(3), w = RND(12);
            if (w < 4) { x[k] = RND(W); y[k] = RND(H); qui_down(&u, k, x[k], y[k]); }
            else if (w < 8) { x[k] += RND(61) - 30; y[k] += RND(61) - 30; qui_move(&u, k, x[k], y[k]); }
            else if (w < 11) qui_up(&u, k);
            else { const int c = 4 + RND(80); (void)qui_key(&u, c, 32 + RND(90), RND(8) == 0, 0); if (RND(3)) qui_keyup(&u, c); }
            run(1);
            if (i % 16 == 0) { where = "fuzz"; const int n = differs(); if (n) { printf("differs after %d: %d points in %d,%d..%d,%d, page %d over %d\n", i, n, fx, fy, tx, ty, u.page, u.over); bad++; if (bad > 5) break; qui_all(&u); run(1); } }
            dw_song *copy = malloc(sizeof *copy); memcpy(copy, s, sizeof *s);
            const int was = dw_song_ok(copy);
            if (was) { size_t q = 0; while (q < sizeof *s && ((char *)copy)[q] == ((char *)s)[q]) q++; printf("the song is broken after %d: byte %u of it, clip %d, byte %d of that\n", i, (unsigned)q, q >= offsetof(dw_song, clip) ? (int)((q - offsetof(dw_song, clip)) / sizeof(dw_clip)) : -1, q >= offsetof(dw_song, clip) ? (int)((q - offsetof(dw_song, clip)) % sizeof(dw_clip)) : 0); bad++; free(copy); break; }
            free(copy);
        }
        printf("fuzz: %d touches, %d bad\n", fuzz, bad);
        return bad != 0;
    }
    dir = argc > 1 ? argv[1] : ".";
    qui_tight = told;
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "en")) { u.en = 1; qui_all(&u); }
    shot("00-new");
    demo(0);
    u.page = QP_SCENES; shot("01-scenes");
    dw_send(d, 0, DC_PLAY, 1, 1, 0); run(300); u.sc = 1; u.tr = 0;
    shot("02-playing");
    u.sel = 1; shot("03-scene"); u.sel = 2; shot("04-track"); u.sel = 0;
    for (int t = 0; t < s->ntr; t++) for (int c = 0; c < s->nsc; c++) if (s->cell[c][t] < DW_CLIPS) {
        char n[40];
        u.page = QP_SCENES; run(1); u.sc = c; u.tr = t; u.sel = 0; u.lk = DW_NONE; run(1);
        (void)qui_key(&u, 0x28, 0, 0, 0); run(1);
        snprintf(n, sizeof n, "10-clip-%d", t + 1); shot(n);
        if (s->tr[t].kind != DK_AUDIO) { u.tool = 1; u.zoom = 3; u.piano = 1; shot("11-loud"); u.tool = 2; u.zoom = 2; if (u.lk == DW_NONE) u.lk = s->clip[s->cell[c][t]].lane_of[0]; snprintf(n, sizeof n, "12-lane-%d", t + 1); shot(n); u.piano = 0; u.tool = 0; }
        break;
    }
    u.page = QP_SOUND;
    for (int t = 0; t < s->ntr; t++) { u.tr = t; for (int g = 0; g < 4; g++) { char n[40]; u.group = g; if (s->tr[t].kind == DK_AUDIO && g) break; snprintf(n, sizeof n, "20-sound-%d-%d", t + 1, g); shot(n); } }
    u.group = 0;
    u.page = QP_MIX; for (int m = 0; m < 5; m++) { char n[40]; u.mix = m; snprintf(n, sizeof n, "30-mix-%d", m); shot(n); }
    u.mix = 0; u.page = QP_FILE; shot("40-file");
    u.tr = 0;
    for (int o = 1; o <= QO_NAME; o++) {
        char n[40];
        if (o == QO_LANE || o == QO_CLIP) { u.page = QP_CLIP; }
        u.over = o; u.lfrom = 0; u.lk = DP_FX; if (o >= QO_OPEN && o <= QO_OUT) { u.wish = QW_LIST; u.arg = o; }
        for (u.naming = 0; u.naming < (o == QO_NAME ? 3 : 1); u.naming++) { snprintf(n, sizeof n, "50-list-%02d-%d", o, u.naming); shot(n); }
        u.over = 0;
    }
    for (int k = 0; k < dw_npinfos; k++) if (dw_pinfos[k].list && dw_pinfos[k].list[0]) { u.tr = dw_pinfos[k].kinds & 1 ? 1 : 1; for (int t = 0; t < s->ntr; t++) if (dw_pinfos[k].kinds >> s->tr[t].kind & 1) { u.tr = t; break; } u.lk = dw_pinfos[k].id; u.over = QO_VALUE; shot("51-values"); u.over = 0; u.page = QP_SOUND; const int was = s->tr[u.tr].p[u.lk]; for (int v = 0; v <= dw_pinfos[k].max; v++) { s->tr[u.tr].p[u.lk] = (uint8_t)v; for (u.group = 0; u.group < 4; u.group++) shot("52-choices"); } s->tr[u.tr].p[u.lk] = (uint8_t)was; u.group = 0; }
    static const char *const say[][2] = { { "больше клипов не помещается", "no more clips fit" }, { "в клипе уже четыре ручки", "the clip has four knobs already" }, { "взято, выбери клетку", "taken: now choose a place" }, { "это другой вид дорожки", "that is another kind of track" }, { "здесь нет входа (см. pcm0)", "no input here (see pcm0)" }, { "карты нет; на C: - когда тихо", "no card; to C: only in silence" }, { "нет места: сделай клип длиннее", "no place: make the clip longer" }, { "нот 12345, не поместилось 12345", "12345 notes, 12345 did not fit" }, { "записан A:\\QUILT\\ABCDEFGH.WAV", "written: A:\\QUILT\\ABCDEFGH.WAV" }, { "в клипе уже восемь кусков", "the clip has eight pieces already" }, { "USB Synthesizer 2 не запущен", "USB Synthesizer 2 is not running" } };
    for (int i = 0; i < 11; i++) { qui_say(&u, say[i][0], say[i][1]); shot("60-say"); }
    printf("%d x %d %s: %d bad, %d words too long\n", W, H, u.en ? "en" : "ru", bad, tight);
    return bad != 0;
}
