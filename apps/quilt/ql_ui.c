/* QUILT - the screen.  See ql_ui.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "ql_ui.h"

#include <argon/keys.h>
#include <string.h>

#include "mg_font.h"

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
#define BG RGB(18, 18, 24)
#define PANEL RGB(34, 35, 46)
#define PANEL2 RGB(48, 50, 64)
#define EDGE RGB(74, 77, 96)
#define TEXT RGB(236, 236, 242)
#define DIM RGB(150, 153, 172)
#define RED RGB(240, 86, 86)
#define GREEN RGB(96, 208, 120)
#define L(ru, enn) (u->en ? (enn) : (ru))
#define SMALL (&mg_font_small)
#define BOLD (&mg_font_bold)
#define R(x, y, w, h) ((q_rect){ (int16_t)(x), (int16_t)(y), (int16_t)(w), (int16_t)(h) })

void (*qui_tight)(const char *text, int has, int needs);

static const uint16_t k_kind[DK_KINDS] = { RGB(255, 138, 92), RGB(255, 200, 80), RGB(92, 176, 255), RGB(190, 140, 255) };
typedef struct { const char *ru, *en; } word;
static const word k_page[QP_N] = { { "Сцены", "Scenes" }, { "Клип", "Clip" }, { "Звук", "Sound" }, { "Микшер", "Mixer" }, { "Файл", "File" } };
static const word k_kindw[DK_KINDS] = { { "Аналоговый синт", "Analogue synth" }, { "Синт на записях", "Sample synth" }, { "Аудио с карты", "Audio from card" }, { "MIDI наружу", "MIDI out" } };
static const struct { uint8_t key; word w; } k_drum[] = {
    { 36, { "Бочка", "Kick" } }, { 38, { "Малый", "Snare" } }, { 39, { "Хлоп", "Clap" } }, { 37, { "Обод", "Rim" } },
    { 42, { "Хэт", "Hat" } }, { 46, { "Хэт о", "Hat o" } }, { 41, { "Том н", "Tom l" } }, { 45, { "Том с", "Tom m" } },
    { 48, { "Том в", "Tom h" } }, { 49, { "Крэш", "Crash" } }, { 51, { "Райд", "Ride" } }, { 56, { "Колок", "Bell" } } };
#define NDRUM 12

/* ---- a knob is any number that can be turned, wherever it is kept ---------- */

enum { KG = 100, K_TEMPO = 120, K_NUM, K_DEN, K_SWING, K_LOOP, K_COUNT, K_SYNC, K_LANG, K_CHAN, K_PROG, K_DELAY, K_CLIPLEN, K_REP, K_BARS, K_RGAIN, K_RFROM, K_RLOOP, K_LOOK };
static const dw_pinfo k_own[] = {
    { K_TEMPO, 15, 0, 200, 0, "Темп", "Tempo", 0 }, { K_NUM, 15, 0, 11, 0, "Долей", "Beats", 0 }, { K_DEN, 15, 0, 2, 0, "Доля", "Beat", "1/2|1/4|1/8" },
    { K_SWING, 15, 0, 100, 0, "Свинг", "Swing", 0 }, { K_LOOP, 15, 0, 1, 0, "По кругу", "Go round", "нет|да" }, { K_COUNT, 15, 0, 1, 0, "Отсчёт", "Count in", "нет|да" },
    { K_SYNC, 15, 0, 1, 0, "MIDI такт", "MIDI clock", "нет|да" }, { K_LANG, 15, 0, 1, 0, "Язык", "Language", "русский|English" },
    { K_CHAN, 15, 0, 15, 0, "Канал", "Channel", 0 }, { K_PROG, 15, 0, 128, 0, "Программа", "Program", 0 }, { K_DELAY, 15, 0, 100, 0, "Позже, мс", "Later, ms", 0 },
    { K_CLIPLEN, 15, 0, 15, 0, "Длина, т.", "Bars", 0 }, { K_REP, 15, 0, 15, 0, "Повторов", "Times", 0 }, { K_BARS, 15, 0, 16, 0, "Тактов", "Bars", 0 },
    { K_RGAIN, 15, 0, 200, 0, "Громкость", "Volume", 0 }, { K_RFROM, 15, 0, 127, 0, "Начало, с", "From, s", 0 }, { K_RLOOP, 15, 0, 1, 0, "По кругу", "Loop", "нет|да" },
};
static const struct { const char *ru, *en; } k_words[] = {
    { "нет", "none" }, { "да", "yes" }, { "дрож. края", "drive" }, { "цифра", "crush" }, { "хорус", "chorus" }, { "тембр", "tone" }, { "сжатие", "comp" }, { "нарезка", "chop" }, { "качка", "pump" },
    { "пила", "saw" }, { "импульс", "pulse" }, { "треуг.", "tri" }, { "синус", "sine" }, { "3 пилы", "3 saws" }, { "НЧ 24", "LP 24" }, { "НЧ 12", "LP 12" }, { "полоса", "band" }, { "ВЧ", "HP" },
    { "квадрат", "square" }, { "случай", "random" }, { "много", "many" }, { "один", "one" }, { "легато", "legato" }, { "русский", "Russian" },
    { "1/8 т", "1/8 t" }, { "1/4 т", "1/4 t" } };
static const uint8_t k_grid[] = { 96, 48, 32, 24, 16, 12, 1 };
static const char *const k_gridw[] = { "1/4", "1/8", "1/8т", "1/16", "1/16т", "1/32", "-" }, *const k_gridwe[] = { "1/4", "1/8", "1/8t", "1/16", "1/16t", "1/32", "-" };
#define NGRID 7

static int lim(int x, int a, int b) { return x < a ? a : x > b ? b : x; }
static int inside(q_rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
static char *num(char *o, int v)
{
    char t[12]; int n = 0;
    if (v < 0) { *o++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *o++ = t[--n];
    *o = 0;
    return o;
}
static char *tenth(char *o, int v) { o = num(o, v / 10); *o++ = '.'; *o++ = (char)('0' + v % 10); *o = 0; return o; }
static void note_name(char *o, int k) { static const char n[12][3] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; (void)num(put(o, n[k % 12]), k / 12 - 1); }

static dw_track *trk(const qui *u) { return &u->s->tr[u->tr]; }
static int clip_at(const qui *u, int sc, int t) { return sc < u->s->nsc && t < u->s->ntr ? u->s->cell[sc][t] : DW_NONE; }
static dw_clip *clip_(const qui *u) { const int c = clip_at(u, u->sc, u->tr); return c < DW_CLIPS ? &u->s->clip[c] : NULL; }
int qui_drums(const qui *u, int t)
{
    const dw_track *r = &u->s->tr[t];
    if (r->kind != DK_PCM) return 0;
    const dw_inst *in = u->d->t[t].inst;
    return in ? in->drums : r->inst[0] == '*' && (r->inst[1] == '0' || r->inst[1] == '1');
}
static void lock(qui *u, int on) { if (u->d->lock) u->d->lock(u->d->lock_arg, on); }
#define EDIT(what) do { lock(u, 1); what; lock(u, 0); u->rev++; } while (0)
static void mark(qui *u, int clip) { if (!u->marked) { dw_mark(u->un, u->s, clip); u->marked = 1; } }

static const dw_pinfo *info(const qui *u, int id)
{
    if (id >= KG && id < KG + DG_N) return &dw_ginfos[id - KG];
    if (id >= K_TEMPO) { for (unsigned i = 0; i < sizeof k_own / sizeof k_own[0]; i++) if (k_own[i].id == id) return &k_own[i]; return NULL; }
    if (trk(u)->kind == DK_MIDI && id >= DP_CCV && id < DP_CCN + DP_KNOBS) { static const dw_pinfo cc = { 0, 15, 0, 127, 0, "CC", "CC", 0 }; return &cc; }
    return dw_pinfo_of(trk(u)->kind, id);
}
static dw_region *region(const qui *u) { dw_clip *c = clip_(u); return c && u->reg < c->nreg ? &c->reg[u->reg] : NULL; }
static uint32_t frate(const qui *u, int file) { const uint32_t st = u->d->fstep[file & (DW_FILES - 1)]; return st ? (uint32_t)(((uint64_t)st * u->d->rate + 32768) >> 16) : 44100; }
static int kget(const qui *u, int id)
{
    const dw_song   *s = u->s;
    const dw_clip   *c = clip_(u);
    const dw_region *g = region(u);
    if (id < DP_N) return trk(u)->p[id];
    if (id < KG + DG_N) return s->g[id - KG];
    switch (id) {
    case K_TEMPO: return s->tempo / 10 - 40;
    case K_NUM: return s->num - 1;
    case K_DEN: return s->den == 2 ? 0 : s->den == 8 ? 2 : 1;
    case K_SWING: return s->swing;
    case K_LOOP: return s->loop;
    case K_COUNT: return u->count;
    case K_SYNC: return u->sync;
    case K_LANG: return u->en;
    case K_CHAN: return trk(u)->chan;
    case K_PROG: return trk(u)->prog == 255 ? 0 : trk(u)->prog + 1;
    case K_DELAY: return trk(u)->delay;
    case K_CLIPLEN: return c ? (c->len + dw_bar(s) - 1) / dw_bar(s) - 1 : 0;
    case K_REP: return s->sc[u->sc].rep - 1;
    case K_BARS: return s->sc[u->sc].bars;
    case K_RGAIN: return g ? g->gain : 0;
    case K_RFROM: return g ? (int)(g->from * 10 / frate(u, g->file)) : 0;
    case K_RLOOP: return g ? g->loop : 0;
    default: return 0;
    }
}
static void kset(qui *u, int id, int v)
{
    dw_song   *s = u->s;
    dw_clip   *c = clip_(u);
    dw_region *g = region(u);
    if (v == kget(u, id)) return;
    if (id < DP_N) { trk(u)->p[id] = (uint8_t)v; u->rev++; (void)dw_send(u->d, 0, DC_KNOB, u->tr, id, v); return; }
    if (id < KG + DG_N) { s->g[id - KG] = (uint8_t)v; u->rev++; return; }
    switch (id) {
    case K_TEMPO: s->tempo = (uint16_t)(v * 10 + 400); break;
    case K_NUM: EDIT(s->num = (uint8_t)(v + 1)); break;
    case K_DEN: EDIT(s->den = (uint8_t)(2 << v)); break;
    case K_SWING: s->swing = (uint8_t)v; break;
    case K_LOOP: s->loop = (uint8_t)v; break;
    case K_COUNT: u->count = v; return;
    case K_SYNC: u->sync = v; u->d->clock = v; return;
    case K_LANG: u->en = v; qui_all(u); return;
    case K_CHAN: (void)dw_send(u->d, 0, DC_QUIET, 0, 0, 0); trk(u)->chan = (uint8_t)v; (void)dw_send(u->d, 0, DC_TELL, u->tr, 0, 0); break;
    case K_PROG: trk(u)->prog = v ? (uint8_t)(v - 1) : 255; break;
    case K_DELAY: trk(u)->delay = (uint8_t)v; break;
    case K_CLIPLEN: if (c && (v + 1) * dw_bar(s) <= DW_MAXLEN) { mark(u, clip_at(u, u->sc, u->tr)); EDIT(dw_clip_len(c, (v + 1) * dw_bar(s))); } break;
    case K_REP: mark(u, 255); EDIT(s->sc[u->sc].rep = (uint8_t)(v + 1)); break;
    case K_BARS: mark(u, 255); EDIT(s->sc[u->sc].bars = (uint8_t)v); break;
    case K_RGAIN: if (g) { mark(u, clip_at(u, u->sc, u->tr)); g->gain = (uint8_t)v; } break;
    case K_RFROM: if (g) { mark(u, clip_at(u, u->sc, u->tr)); EDIT(g->from = (uint32_t)v * frate(u, g->file) / 10); } break;
    case K_RLOOP: if (g) { mark(u, clip_at(u, u->sc, u->tr)); EDIT(g->loop = (uint8_t)v); } break;
    default: break;
    }
    u->rev++;
}
/* the i-th of the choices, in the person's language; 0: there is none */
static int choice(const qui *u, const char *list, int i, char *o)
{
    for (; i > 0; i--) { while (*list && *list != '|') list++; if (!*list++) return 0; }
    int n = 0;
    while (list[n] && list[n] != '|' && n < 30) { o[n] = list[n]; n++; }
    o[n] = 0;
    for (unsigned k = 0; k < sizeof k_words / sizeof k_words[0] && u->en; k++) if (!strcmp(o, k_words[k].ru)) { (void)put(o, k_words[k].en); break; }
    return n > 0;
}
static void kname(const qui *u, int id, char *o)
{
    const dw_pinfo *p = info(u, id);
    if (trk(u)->kind == DK_MIDI && id >= DP_CCV && id < DP_CCV + DP_KNOBS) { (void)num(put(o, "CC "), trk(u)->p[id - DP_CCV + DP_CCN]); return; }
    if (trk(u)->kind == DK_MIDI && id >= DP_CCN && id < DP_CCN + DP_KNOBS) { (void)num(put(o, L("Ручка ", "Knob ")), id - DP_CCN + 1); return; }
    (void)put(o, p ? L(p->ru, p->en) : "?");
}
static void kvalue(const qui *u, int id, char *o)
{
    const dw_pinfo *p = info(u, id);
    const int       v = kget(u, id);
    if (!p) { o[0] = 0; return; }
    if (trk(u)->kind == DK_MIDI && id >= DP_CCV && id < DP_CCN + DP_KNOBS) { if (v > 127) (void)put(o, "-"); else (void)num(o, v); return; }
    switch (id) {
    case K_TEMPO: (void)tenth(o, u->s->tempo); if (u->s->tempo % 10 == 0) (void)num(o, u->s->tempo / 10); return;
    case K_NUM: case K_CHAN: case K_CLIPLEN: case K_REP: (void)num(o, v + 1); return;
    case K_PROG: if (v) (void)num(o, v); else (void)put(o, L("нет", "none")); return;
    case K_BARS: if (v) (void)num(o, v); else (void)put(o, L("сами", "auto")); return;
    case K_RFROM: (void)tenth(o, v); return;
    case DP_SEMI: { char *q = o; if (v > 24) *q++ = '+'; (void)num(q, v - 24); return; }
    default: break;
    }
    if (id == KG + DG_CLICK && v == 0) { (void)put(o, L("нет", "off")); return; }
    if (p->list && p->list[0]) { if (!choice(u, p->list, v, o)) (void)num(o, v); return; }
    if (p->mid) { char *q = o; if (v > 64) *q++ = '+'; (void)num(q, v - 64); return; }
    (void)num(o, v);
}

/* ---- drawing --------------------------------------------------------------- */

typedef struct { uint16_t *px; q_rect r; } band;
static void fill(const band *b, int x, int y, int w, int h, uint16_t c)
{
    int x1 = x + w, y1 = y + h;
    if (x < b->r.x) x = b->r.x;
    if (y < b->r.y) y = b->r.y;
    if (x1 > b->r.x + b->r.w) x1 = b->r.x + b->r.w;
    if (y1 > b->r.y + b->r.h) y1 = b->r.y + b->r.h;
    for (int j = y; j < y1; j++) {
        uint16_t *q = b->px + (j - b->r.y) * b->r.w - b->r.x;
        for (int i = x; i < x1; i++) q[i] = c;
    }
}
static uint16_t blend(uint16_t a, uint16_t b, int t) /* t 0..15 towards b */
{
    const int r = (a >> 11) + (((b >> 11) - (a >> 11)) * t) / 15, g = (a >> 5 & 63) + (((b >> 5 & 63) - (a >> 5 & 63)) * t) / 15, l = (a & 31) + (((b & 31) - (a & 31)) * t) / 15;
    return (uint16_t)(r << 11 | g << 5 | l);
}
static void box(const band *b, q_rect r, uint16_t c) /* corners taken off */
{
    if (r.h < 6 || r.w < 6) { fill(b, r.x, r.y, r.w, r.h, c); return; }
    fill(b, r.x + 2, r.y, r.w - 4, 1, c); fill(b, r.x + 1, r.y + 1, r.w - 2, 1, c);
    fill(b, r.x, r.y + 2, r.w, r.h - 4, c);
    fill(b, r.x + 1, r.y + r.h - 2, r.w - 2, 1, c); fill(b, r.x + 2, r.y + r.h - 1, r.w - 4, 1, c);
}
static void frame(const band *b, q_rect r, uint16_t line, uint16_t in) { box(b, r, line); box(b, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), in); }
static const mg_glyph *glyph(const mg_font *f, const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    int cp = *p++;
    if (cp >= 0xE0 && p[0] && p[1]) { cp = (cp & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (cp >= 0xC0 && *p) cp = (cp & 31) << 6 | (*p++ & 63);
    *s = (const char *)p;
    int lo = 0, hi = f->n - 1;
    while (lo < hi) { const int m = (lo + hi) / 2; if (f->tab[m].cp < cp) lo = m + 1; else hi = m; }
    return &f->tab[f->tab[lo].cp == cp ? lo : 0];
}
static int width(const mg_font *f, const char *s) { int w = 0; while (*s) w += glyph(f, &s)->adv; return w; }
static void text_to(const band *b, const mg_font *f, int x, int y, int x1, const char *s, uint16_t c)
{
    if (x1 > b->r.x + b->r.w) x1 = b->r.x + b->r.w;
    if (y >= b->r.y + b->r.h || y + f->height <= b->r.y) return;
    while (*s) {
        const mg_glyph *g = glyph(f, &s);
        const uint8_t  *q = f->bits + g->off;
        const int       st = (g->w + 1) / 2;
        for (int j = 0; j < g->h; j++, q += st) {
            const int yy = y + g->y + j - b->r.y;
            if (yy < 0 || yy >= b->r.h) continue;
            for (int i = 0; i < g->w; i++) {
                const int xx = x + g->x + i - b->r.x, t = q[i >> 1] >> (i & 1 ? 4 : 0) & 15;
                if (t && xx >= 0 && xx < x1 - b->r.x) { uint16_t *o = &b->px[yy * b->r.w + xx]; *o = blend(*o, c, t); }
            }
        }
        x += g->adv;
    }
}
/* where: -1 left, 0 middle.  A name the person has given may be cut; a word of ours may not. */
static void words(const band *b, const mg_font *f, q_rect r, int where, const char *s, uint16_t c, int ours)
{
    int  w = width(f, s);
    char cut[64];
    if (ours && w > r.w && qui_tight) qui_tight(s, r.w, w);
    if (!ours && w > r.w) { /* as much of it as there is place for, and two points */
        const int most = r.w - width(f, "..");
        const char *p = s;
        w = 0;
        while (*p && p - s < 60) { const char *q = p; const int a = glyph(f, &q)->adv; if (w + a > most) break; w += a; p = q; }
        const size_t n = (size_t)(p - s);
        memcpy(cut, s, n); memcpy(cut + n, "..", 3);
        s = cut; w = r.w;
    }
    text_to(b, f, where < 0 || w > r.w ? r.x : r.x + (r.w - w) / 2, r.y + (r.h - f->height) / 2, r.x + r.w, s, c);
}
static void play_sign(const band *b, int cx, int cy, int r, uint16_t c) { for (int i = 0; i < 2 * r; i++) { const int h = r - i / 2; fill(b, cx - r + i + 1, cy - h, 1, 2 * h + 1, c); } }
static void disc(const band *b, int cx, int cy, int r, uint16_t c) { for (int j = -r; j <= r; j++) { int i = 0; while ((i + 1) * (i + 1) + j * j <= r * r + r / 2) i++; fill(b, cx - i, cy + j, 2 * i + 1, 1, c); } }
static void arrow(const band *b, int cx, int cy, int dir, uint16_t c) /* back or forward: a hook with a head */
{
    for (int i = 0; i < 5; i++) fill(b, cx + dir * (7 - i), cy - 1 - i, 1, 2 * i + 1, c);
    fill(b, dir < 0 ? cx - 3 : cx - 6, cy - 2, 10, 2, c); fill(b, dir < 0 ? cx + 5 : cx - 6, cy - 2, 2, 8, c);
}
static void kind_sign(const band *b, int x, int y, int kind, uint16_t c) /* 11 x 9 */
{
    switch (kind) {
    case DK_VA: for (int i = 0; i < 10; i++) fill(b, x + i, y + 8 - i % 5 * 2, 1, i % 5 == 4 ? 9 : 2, c); break;                     /* a saw */
    case DK_PCM: for (int i = 0; i < 9; i += 2) fill(b, x + i + 1, y + 4 - "\2\4\3\1\2"[i / 2], 1, 2 * "\2\4\3\1\2"[i / 2] + 1, c); break; /* a recording */
    case DK_AUDIO: fill(b, x, y + 1, 11, 1, c); fill(b, x, y + 7, 11, 1, c); disc(b, x + 3, y + 4, 1, c); disc(b, x + 8, y + 4, 1, c); break; /* a tape */
    default: disc(b, x + 5, y + 4, 4, c); fill(b, x + 3, y + 3, 1, 2, BG); fill(b, x + 7, y + 3, 1, 2, BG); fill(b, x + 5, y + 1, 1, 2, BG); break; /* a socket */
    }
}

/* ---- what is on a page ------------------------------------------------------- */

enum { I_BTN = 1, I_POS, I_LOAD, I_TAB, I_KNOB, I_CELL, I_TRACK, I_SCENE, I_LABEL, I_ROW, I_KEYNAME, I_RULER, I_HEAD, I_LANE, I_AUDIO, I_REGION, I_PIANO, I_PAD, I_STRIP, I_METER, I_LINE, I_COVER, I_TITLE, I_SAY, I_TYPED, I_KEYB };
enum { A_PLAY = 1, A_REC, A_MODE, A_UNDO, A_REDO, /* scenes */ A_NEWCLIP, A_EDIT, A_COPY, A_PASTE, A_DEL, A_SCINS, A_SCDUP, A_SCDEL, A_TRNEW, A_TRDEL, A_TRKIND, A_TRNAME, A_TRSOUND, A_SCNAME,
       /* clip */ A_DRAW, A_LOUD, A_KNOBS, A_GRID, A_ZIN, A_ZOUT, A_PIANO, A_MORE, A_LANE, A_LANECLR, A_RADD, A_RDEL, A_RNEXT, /* sound */ A_PREV, A_NEXT, A_PRESET, A_G0, A_G1, A_G2, A_G3, A_ODN, A_OUP, A_OUT,
       /* mixer */ A_M0, A_M1, A_M2, A_M3, A_M4, A_MUTE = 80, A_SOLO = 96, /* file */ A_FNAME = 112, A_FOPEN, A_FSAVE, A_FNEW, A_FDEMO, A_FMOUT, A_FMIN, A_FWAV, A_FQUIT, A_CLOSE, A_OK, A_SAVEOPEN };

static void add(qui *u, int kind, q_rect r, int id, int st) { if (u->n < Q_ITEMS && r.w > 0 && r.h > 0) u->it[u->n++] = (q_item){ r, (uint8_t)kind, (uint8_t)st, (int16_t)id }; }
#define TOP(u) ((u)->h >= 400 ? 34 : 26)
#define FOOT(u) ((u)->h >= 400 ? 40 : 28)
#define PIANO_H(u) ((u)->h >= 400 ? 84 : 42)
static const uint8_t k_step[] = { 5, 9, 16, 26, 40 }, k_rowh[] = { 12, 12, 13, 18, 24 };
static int stepw(const qui *u) { return k_step[u->zoom] * (u->w >= 480 ? 3 : 2) / 2; }
static int rowh(const qui *u) { return k_rowh[u->zoom] * (u->h >= 400 ? 3 : 2) / 2; }
static int keysw(const qui *u) { return qui_drums(u, u->tr) ? 46 : 34; }
static int x_of(const qui *u, int tick) { return keysw(u) + (tick - u->left) * stepw(u) / DW_STEP; }
static int tick_of(const qui *u, int x) { return u->left + (x - keysw(u)) * DW_STEP / stepw(u); }
static int row_key(const qui *u, int i) { if (!qui_drums(u, u->tr)) return u->top - i; const int k = u->top - i; return k >= 0 && k < NDRUM ? k_drum[k].key : -1; }

static const uint8_t k_groups[DK_KINDS][4][13] = { /* a count, then knobs */
    { { 11, DP_W1, DP_W2, DP_MIX, DP_OCT, DP_SEMI, DP_FINE, DP_PW, DP_SUB, DP_NOISE, DP_GLIDE, DP_MODE }, { 11, DP_FTYPE, DP_CUT, DP_RES, DP_DRV, DP_FENV, DP_FA, DP_FD, DP_FS, DP_FR, DP_KEYT, DP_VELF },
      { 10, DP_AA, DP_AD, DP_AS, DP_AR, DP_LRATE, DP_LWAVE, DP_LPIT, DP_LCUT, DP_LPW, DP_VELA }, { 7, DP_FX, DP_FXA, DP_FXB, DP_VOL, DP_DLY, DP_REV, DP_PAN } },
    { { 5, DP_OCT, DP_SEMI, DP_FINE, DP_GLIDE, DP_MODE }, { 11, DP_FTYPE, DP_CUT, DP_RES, DP_DRV, DP_FENV, DP_FA, DP_FD, DP_FS, DP_FR, DP_KEYT, DP_VELF },
      { 9, DP_AA, DP_AD, DP_AS, DP_AR, DP_LRATE, DP_LWAVE, DP_LPIT, DP_LCUT, DP_VELA }, { 7, DP_FX, DP_FXA, DP_FXB, DP_VOL, DP_DLY, DP_REV, DP_PAN } },
    { { 0 }, { 0 }, { 0 }, { 7, DP_FX, DP_FXA, DP_FXB, DP_VOL, DP_DLY, DP_REV, DP_PAN } },
    { { 5, K_CHAN, K_PROG, K_DELAY, DP_VOL, DP_PAN }, { 8, DP_CCV, DP_CCV + 1, DP_CCV + 2, DP_CCV + 3, DP_CCV + 4, DP_CCV + 5, DP_CCV + 6, DP_CCV + 7 }, { 8, DP_CCN, DP_CCN + 1, DP_CCN + 2, DP_CCN + 3, DP_CCN + 4, DP_CCN + 5, DP_CCN + 6, DP_CCN + 7 }, { 0 } } };
static const word k_groupw[DK_KINDS][4] = {
    { { "Волна", "Wave" }, { "Фильтр", "Filter" }, { "Форма", "Shape" }, { "Эфф.", "FX" } }, { { "Высота", "Pitch" }, { "Фильтр", "Filter" }, { "Форма", "Shape" }, { "Эфф.", "FX" } },
    { { "", "" }, { "", "" }, { "", "" }, { "Эфф.", "FX" } }, { { "Кому", "To" }, { "Ручки", "Knobs" }, { "CC №", "CC no" }, { "", "" } } };

static void knobs(qui *u, const uint8_t *k, int n, int y, int rows, int h)
{
    const int cols = u->w >= 480 ? 6 : 4, w = u->w / cols;
    for (int i = 0; i < n && i < cols * rows; i++) add(u, I_KNOB, R(i % cols * w + 2, y + i / cols * h + 1, w - 4, h - 3), k[i], 0);
}
static void buttons(qui *u, const uint8_t *a, int n, int x, int y, int w, int h) { for (int i = 0; i < n; i++) add(u, I_BTN, R(x + w * i / n + 1, y + 1, w * (i + 1) / n - w * i / n - 2, h - 2), a[i], 0); }
static void piano(qui *u, int y, int h)
{
    if (qui_drums(u, u->tr)) { for (int i = 0; i < NDRUM; i++) add(u, I_PAD, R(i % 6 * u->w / 6 + 1, y + (i / 6 ? 0 : h / 2) + 1, u->w / 6 - 2, h / 2 - 2), i, 0); return; }
    add(u, I_BTN, R(1, y + 1, 26, h / 2 - 2), A_OUP, 0); add(u, I_BTN, R(1, y + h / 2 + 1, 26, h / 2 - 2), A_ODN, 0);
    add(u, I_PIANO, R(29, y, u->w - 29, h), 0, 0);
}
static int list_count(const qui *u);
static void layout(qui *u)
{
    const dw_song  *s = u->s;
    const dw_track *t = trk(u);
    const int W = u->w, H = u->h, T = TOP(u), F = FOOT(u), y0 = T, y1 = H - F;
    u->n = 0;
    { /* the transport */
        const int w[8] = { 30, 30, 58, 60, 42, 44, 28, 28 };
        int       x = 0;
        for (int i = 0; i < 8; i++) {
            const int    k = w[i] * W / 320;
            const q_rect r = R(x + 1, 1, k - 2, T - 3);
            switch (i) {
            case 0: add(u, I_BTN, r, A_PLAY, 0); break;
            case 1: add(u, I_BTN, r, A_REC, 0); break;
            case 2: add(u, I_BTN, r, A_MODE, 0); break;
            case 3: add(u, I_POS, r, 0, 0); break;
            case 4: add(u, I_KNOB, r, K_TEMPO, 1); break;
            case 5: add(u, I_LOAD, r, 0, 0); break;
            case 6: add(u, I_BTN, r, A_UNDO, 0); break;
            default: add(u, I_BTN, r, A_REDO, 0); break;
            }
            x += k;
        }
    }
    if (u->over == QO_NAME) {
        add(u, I_TITLE, R(0, y0, W - 40, 26), 0, 0); add(u, I_BTN, R(W - 38, y0 + 1, 37, 25), A_CLOSE, 0);
        add(u, I_TYPED, R(4, y0 + 29, W - 8, 28), 0, 0);
        const int kh = (H - y0 - 60) / 5, kw = W / 10;
        for (int i = 0; i < 50; i++) if (i != 49) add(u, I_KEYB, R(i % 10 * kw + 1 + (W - kw * 10) / 2, y0 + 60 + i / 10 * kh + 1, i == 48 ? kw * 2 - 2 : kw - 2, kh - 2), i, 0);
        goto say;
    }
    if (u->over) {
        const int cols = W >= 300 ? 2 : 1, h = H >= 400 ? 36 : 30, n = list_count(u), rows = (H - y0 - 28) / h;
        add(u, I_TITLE, R(0, y0, W - 40, 27), 0, 0); add(u, I_BTN, R(W - 38, y0 + 1, 37, 25), A_CLOSE, 0);
        u->lmax = (n + cols - 1) / cols - rows; if (u->lmax < 0) u->lmax = 0;
        u->lfrom = lim(u->lfrom, 0, u->lmax);
        for (int i = 0; i < rows * cols; i++) { const int k = u->lfrom * cols + i; if (k < n) add(u, I_LINE, R(i % cols * (W - 6) / cols + 1, y0 + 28 + i / cols * h + 1, (W - 6) / cols - 2, h - 2), k, 0); }
        add(u, I_COVER, R(W - 5, y0 + 28, 4, rows * h), 0, 0);
        goto say;
    }
    for (int i = 0; i < QP_N; i++) add(u, I_TAB, R(i * W / QP_N, y1, (i + 1) * W / QP_N - i * W / QP_N, F), i, 0);
    switch (u->page) {
    case QP_SCENES: {
        const int hh = 24, ab = 30, sw = 38, cols = lim(s->ntr + (s->ntr < DW_TRACKS), 5, DW_TRACKS), cw = (W - sw) / cols, rows = lim((y1 - y0 - hh - ab) / 27, 3, 16), rh = (y1 - y0 - hh - ab) / rows;
        const int most = s->nsc + (s->nsc < DW_SCENES) - rows;
        u->from = lim(u->from, 0, most > 0 ? most : 0);
        for (int c = 0; c < s->ntr; c++) add(u, I_TRACK, R(sw + c * cw + 1, y0 + 1, cw - 2, hh - 2), c, 0);
        if (s->ntr < DW_TRACKS) add(u, I_BTN, R(sw + s->ntr * cw + 1, y0 + 1, cw - 2, hh - 2), A_TRNEW, 0);
        for (int i = 0; i < rows; i++) {
            const int k = u->from + i, y = y0 + hh + i * rh;
            if (k < s->nsc) { add(u, I_SCENE, R(1, y + 1, sw - 2, rh - 2), k, 0); for (int c = 0; c < s->ntr; c++) add(u, I_CELL, R(sw + c * cw + 1, y + 1, cw - 2, rh - 2), k * DW_TRACKS + c, 0); }
            else if (k == s->nsc && k < DW_SCENES) add(u, I_BTN, R(1, y + 1, sw - 2, rh - 2), A_SCINS, 0);
        }
        static const uint8_t none[] = { A_NEWCLIP, A_PASTE }, some[] = { A_EDIT, A_COPY, A_PASTE, A_DEL }, scene[] = { A_SCINS, A_SCDUP, A_SCDEL }, track[] = { A_TRSOUND, A_TRNAME, A_TRKIND, A_TRDEL };
        const int y = y1 - ab;
        if (u->sel == 1) { const int kw = 58 * W / 320; add(u, I_KNOB, R(2, y + 1, kw - 3, ab - 3), K_REP, 1); add(u, I_KNOB, R(2 + kw, y + 1, kw - 3, ab - 3), K_BARS, 1); buttons(u, scene, 3, 2 * kw + 2, y, W - 2 * kw - 2, ab); }
        else if (u->sel == 2) { add(u, I_LABEL, R(2, y + 1, W * 3 / 10 - 4, ab - 2), u->tr, 0); buttons(u, track, 4, W * 3 / 10, y, W - W * 3 / 10, ab); }
        else { add(u, I_LABEL, R(2, y + 1, W * 3 / 10 - 4, ab - 2), u->tr, 0); if (clip_(u)) buttons(u, some, 4, W * 3 / 10, y, W - W * 3 / 10, ab); else buttons(u, none, 2, W * 3 / 10, y, W - W * 3 / 10, ab); }
        break;
    }
    case QP_CLIP: {
        dw_clip *c = clip_(u);
        if (!c) { add(u, I_LABEL, R(4, y0 + 30, W - 8, 30), 100, 0); static const uint8_t a[] = { A_NEWCLIP }; buttons(u, a, 1, W / 4, y0 + 70, W / 2, 40); break; }
        if (t->kind == DK_AUDIO) {
            static const uint8_t a[] = { A_RADD, A_RNEXT, A_RDEL, A_ZOUT, A_ZIN, A_MORE }, k[] = { K_RFROM, K_RGAIN, K_RLOOP, K_CLIPLEN };
            const int kh = 42, aw = y1 - y0 - 28 - 16 - kh;
            buttons(u, a, 6, 0, y0, W, 28);
            add(u, I_RULER, R(0, y0 + 28, W, 16), 0, 0);
            add(u, I_AUDIO, R(0, y0 + 44, W, aw), 0, 0);
            for (int i = 0; i < c->nreg; i++) {
                int x = x_of(u, c->reg[i].at), e = x_of(u, c->reg[i].at + (c->reg[i].len ? c->reg[i].len : c->len - c->reg[i].at));
                if (i + 1 < c->nreg && c->reg[i + 1].at > c->reg[i].at && x_of(u, c->reg[i + 1].at) < e) e = x_of(u, c->reg[i + 1].at);
                if (x < keysw(u)) x = keysw(u);
                if (e > W) e = W;
                add(u, I_REGION, R(x, y0 + 48, e - x - 1, aw - 8), i, 0);
            }
            knobs(u, k, 4, y1 - kh, 1, kh);
        } else {
            static const uint8_t a[] = { A_DRAW, A_LOUD, A_KNOBS, A_GRID, A_ZOUT, A_ZIN, A_PIANO, A_MORE };
            const int aw[8] = { 38, 38, 46, 46, 32, 32, 44, 44 };
            int x = 0;
            for (int i = 0; i < 8; i++) { const int k = aw[i] * W / 320; add(u, I_BTN, R(x + 1, y0 + 1, k - 2, 26), a[i], 0); x += k; }
            const int low = u->piano ? PIANO_H(u) : 0, lane = u->tool == 2 ? (H >= 400 ? 110 : 66) : 0, gy = y0 + 28 + 16, gh = y1 - low - lane - gy, rh = rowh(u);
            const int rows = lim(gh / rh, 1, qui_drums(u, u->tr) ? NDRUM : 60), most = qui_drums(u, u->tr) ? NDRUM - 1 : 127;
            u->top = lim(u->top, rows - 1, most);
            add(u, I_RULER, R(0, y0 + 28, W, 16), 0, 0);
            const int rr = gh / rows; /* the rows fill the place */
            for (int i = 0; i < rows; i++) { const int h = i == rows - 1 ? gh - rr * i : rr; add(u, I_KEYNAME, R(0, gy + i * rr, keysw(u), h), i, 0); add(u, I_ROW, R(keysw(u), gy + i * rr, W - keysw(u), h), i, 0); }
            if (lane) { add(u, I_BTN, R(1, y1 - low - lane + 1, W * 3 / 4 - 2, 22), A_LANE, 0); add(u, I_BTN, R(W * 3 / 4 + 1, y1 - low - lane + 1, W / 4 - 2, 22), A_LANECLR, 0); add(u, I_LANE, R(0, y1 - low - lane + 24, W, lane - 25), 0, 0); }
            if (low) piano(u, y1 - low, low);
        }
        if (u->d->playing && u->d->t[u->tr].clip == clip_at(u, u->sc, u->tr)) {
            const int k = (int)u->d->tick - (int)u->d->t[u->tr].base, x = x_of(u, c->len ? k % c->len : 0);
            if (k >= 0 && x >= keysw(u) && x < W) add(u, I_HEAD, R(x, y0 + 28, 2, y1 - y0 - 28 - (t->kind == DK_AUDIO ? 42 : u->piano ? PIANO_H(u) : 0)), 0, 0);
        }
        break;
    }
    case QP_SOUND: {
        const int hh = 28, ph = PIANO_H(u), kh = (y1 - y0 - hh - ph - 1) / 3, gn = t->kind == DK_AUDIO ? 0 : t->kind == DK_MIDI ? 3 : 4, gw = 49 * W / 320, nx = W - gn * gw;
        static const uint8_t p[] = { A_PREV }, n[] = { A_NEXT }, name[] = { A_PRESET };
        if (u->group >= (gn ? gn : 4)) u->group = 0;
        buttons(u, p, 1, 0, y0, 26, hh); buttons(u, name, 1, 26, y0, nx - 52, hh); buttons(u, n, 1, nx - 26, y0, 26, hh);
        for (int i = 0; i < gn; i++) { const uint8_t g = (uint8_t)(A_G0 + i); buttons(u, &g, 1, nx + i * gw, y0, gw, hh); }
        const uint8_t *k = k_groups[t->kind][gn ? u->group : 3];
        knobs(u, k + 1, k[0], y0 + hh, 3, kh);
        if (t->kind == DK_AUDIO) add(u, I_LABEL, R(4, y1 - ph, W - 8, ph), 101, 0);
        else piano(u, y1 - ph, ph);
        break;
    }
    case QP_MIX: {
        static const uint8_t m[] = { A_M0, A_M1, A_M2, A_M3, A_M4 };
        buttons(u, m, 5, 0, y0, W, 28);
        if (u->mix == 4) {
            static const uint8_t k[] = { KG + DG_VOL, KG + DG_PUSH, KG + DG_RSIZE, KG + DG_RDAMP, KG + DG_DTIME, KG + DG_DFB, KG + DG_DTONE };
            knobs(u, k, 7, y0 + 30, 2, 44);
            add(u, I_LABEL, R(4, y0 + 122, 80, 40), 102, 0);
            for (int i = 0; i < 2; i++) add(u, I_METER, R(90, y0 + 126 + i * 18, W - 96, 14), DW_TRACKS + i, 0);
            break;
        }
        const int w = W / DW_TRACKS, y = y0 + 29, bh = H >= 400 ? 34 : 25;
        for (int i = 0; i < s->ntr; i++) {
            add(u, I_TRACK, R(i * w + 1, y, w - 2, 20), i, 1);
            const int two = bh * 2, fh = y1 - y - 21 - two;
            add(u, I_STRIP, R(i * w + 1, y + 21, w - 10, fh - 1), i, 0);
            add(u, I_METER, R(i * w + w - 8, y + 21, 6, fh - 1), i, 1);
            add(u, I_BTN, R(i * w + 1, y1 - two, w - 2, bh - 1), A_MUTE + i, 0);
            add(u, I_BTN, R(i * w + 1, y1 - bh, w - 2, bh - 1), A_SOLO + i, 0);
        }
        break;
    }
    default: {
        static const uint8_t name[] = { A_FNAME }, a[] = { A_FSAVE, A_FOPEN, A_FNEW, A_FDEMO }, b[] = { A_FMOUT, A_FMIN, A_FWAV, A_FQUIT }, k[] = { K_NUM, K_DEN, K_SWING, K_LOOP, KG + DG_CLICK, K_COUNT, K_SYNC, K_LANG };
        const int bh = H >= 400 ? 40 : 32, cols = W >= 480 ? 2 : 2, kh = (y1 - y0 - 30 - 2 * bh) / cols;
        buttons(u, name, 1, 0, y0, W, 30); buttons(u, a, 4, 0, y0 + 30, W, bh); buttons(u, b, 4, 0, y0 + 30 + bh, W, bh);
        knobs(u, k, 8, y0 + 30 + 2 * bh, 2, kh > 60 ? 60 : kh);
        break;
    }
    }
say:
    if (u->say || u->busy) add(u, I_SAY, R(W / 16, H - F - 34, W - W / 8, 30), 0, 0);
}

/* ---- lists ------------------------------------------------------------------- */

static const word k_clipw[] = { { "Выровнять по сетке", "Snap to the grid" }, { "Наполовину", "Half way to it" }, { "Октавой выше", "An octave up" }, { "Октавой ниже", "An octave down" }, { "Полутоном выше", "A semitone up" }, { "Полутоном ниже", "A semitone down" }, { "Вдвое длиннее", "Twice as long" }, { "На такт длиннее", "A bar longer" }, { "На такт короче", "A bar shorter" }, { "Стереть ноты", "Clear the notes" } };
static int lanes_n(const qui *u, int *id) /* knobs that can be written down; id[] of 48 */
{
    int n = 0;
    if (trk(u)->kind == DK_MIDI) { for (int i = 0; i < DP_KNOBS; i++) id[n++] = trk(u)->p[DP_CCN + i]; id[n++] = 7; id[n++] = 10; id[n++] = 128; return n; }
    for (int i = 0; i < dw_npinfos && n < 48; i++) if ((dw_pinfos[i].kinds >> trk(u)->kind & 1) && !dw_pinfos[i].list) id[n++] = dw_pinfos[i].id;
    return n;
}
static void lane_name(const qui *u, int what, char *o)
{
    if (trk(u)->kind != DK_MIDI) { kname(u, what, o); return; }
    if (what == 128) (void)put(o, L("Изгиб тона", "Pitch bend")); else if (what == 7) (void)put(o, L("Громкость", "Volume")); else if (what == 10) (void)put(o, L("Панорама", "Pan")); else (void)num(put(o, "CC "), what);
}
static int presets(const qui *u, int i, int *which) /* the i-th that suits the track; how many there are */
{
    int n = 0;
    for (int k = 0; k < dw_npresets; k++) if (dw_presets[k].kind == trk(u)->kind) { if (n == i && which) *which = k; n++; }
    return n;
}
static int list_count(const qui *u)
{
    int  id[48];
    char t[40];
    switch (u->over) {
    case QO_PRESET: return presets(u, -1, NULL) + (trk(u)->kind == DK_PCM);
    case QO_KIND: return DK_KINDS;
    case QO_VALUE: { const dw_pinfo *p = info(u, u->lk); int n = 0; while (p && p->list && n <= p->max && choice(u, p->list, n, t)) n++; return n; }
    case QO_LANE: return lanes_n(u, id);
    case QO_CLIP: return trk(u)->kind == DK_AUDIO ? 3 : 10;
    case QO_OPEN: case QO_MID: case QO_WAV: case QO_INST: return u->nfile;
    case QO_OUT: return u->nout + 1;
    case QO_DEMO: return DW_DEMOS;
    case QO_QUIT: case QO_NEW: return 2;
    default: return 0;
    }
}
static void list_text(const qui *u, int i, char *o) /* of 64 */
{
    int id[48], k = 0;
    o[0] = 0;
    switch (u->over) {
    case QO_PRESET: if (i >= presets(u, i, &k)) (void)put(o, L("С карты...", "From the card...")); else (void)put(o, L(dw_presets[k].ru, dw_presets[k].en)); break;
    case QO_KIND: (void)put(o, L(k_kindw[i].ru, k_kindw[i].en)); break;
    case QO_VALUE: (void)choice(u, info(u, u->lk)->list, i, o); break;
    case QO_LANE: (void)lanes_n(u, id); lane_name(u, id[i], o); break;
    case QO_CLIP: { const int q = trk(u)->kind == DK_AUDIO ? i + 6 : i; (void)put(o, L(k_clipw[q].ru, k_clipw[q].en)); break; }
    case QO_OPEN: case QO_MID: case QO_WAV: case QO_INST: { const char *p = u->file[i], *b = p; for (; *p; p++) if (*p == '\\' || *p == '/') b = p + 1; memcpy(o, b, strlen(b) + 1); break; }
    case QO_OUT: if (i) (void)put(o, u->out[i - 1]); else (void)put(o, L("все программы", "every program")); break;
    case QO_DEMO: (void)put(o, u->en ? dw_demo_en[i] : dw_demo_ru[i]); break;
    case QO_QUIT: (void)put(o, i ? L("Выйти без записи", "Leave, do not save") : L("Сохранить и выйти", "Save and leave")); break;
    case QO_NEW: (void)put(o, i ? L("Бросить эту песню", "Drop this song") : L("Сначала сохранить", "Save it first")); break;
    default: break;
    }
}
static const char *title(const qui *u)
{
    switch (u->over) {
    case QO_PRESET: return L("Звук дорожки", "Sound of the track");
    case QO_KIND: return L("Вид дорожки", "Kind of track");
    case QO_VALUE: { const dw_pinfo *p = info(u, u->lk); return p ? L(p->ru, p->en) : ""; }
    case QO_LANE: return L("Какую ручку записать", "Which knob to write");
    case QO_CLIP: return L("Что сделать с клипом", "What to do with the clip");
    case QO_OPEN: return u->nfile ? L("Открыть песню", "Open a song") : L("Песен на карте нет", "No songs on the card");
    case QO_MID: return u->nfile ? L("Взять из .MID", "Take from a .MID") : L("Файлов .MID нет", "No .MID files");
    case QO_WAV: return u->nfile ? L("Файл WAV", "A WAV file") : L("Файлов WAV нет", "No WAV files");
    case QO_INST: return u->nfile ? L("Инструмент с карты", "Instrument from the card") : L("Нет ни SFZ, ни WAV", "No SFZ or WAV");
    case QO_OUT: return L("Кто играет эти ноты", "Who plays these notes");
    case QO_DEMO: return L("Примеры песен", "Songs to try");
    case QO_QUIT: return L("Песня не сохранена", "The song is not saved");
    case QO_NEW: return L("Песня не сохранена", "The song is not saved");
    case QO_NAME: return u->naming == 0 ? L("Имя песни", "Name of the song") : u->naming == 1 ? L("Имя дорожки", "Name of the track") : L("Имя сцены", "Name of the scene");
    default: return "";
    }
}
static void open_list(qui *u, int what) { u->over = what; u->lfrom = 0; if (what == QO_OPEN || what == QO_MID || what == QO_WAV || what == QO_INST || what == QO_OUT) { u->nfile = 0; u->wish = QW_LIST; u->arg = what; } }

/* ---- what a button says ------------------------------------------------------- */

static int dirty_song(const qui *u) { return u->rev != u->kept; }
/* 0 plain, 1 lit, 2 not to be had */
static const char *button(const qui *u, int a, char *o, int *lit)
{
    const dw_song *s = u->s;
    *lit = 0;
    if (a >= A_MUTE && a < A_MUTE + 16) { *lit = s->tr[a - A_MUTE].mute; return L("Тих", "Mute"); }
    if (a >= A_SOLO && a < A_SOLO + 16) { *lit = s->tr[a - A_SOLO].solo; return L("Соло", "Solo"); }
    switch (a) {
    case A_PLAY: *lit = u->d->playing; return NULL;
    case A_REC: *lit = u->d->rec; return NULL;
    case A_MODE: *lit = u->song; return u->song ? L("Песня", "Song") : L("Сцена", "Scene");
    case A_UNDO: *lit = u->un->at > 0 ? 0 : 2; return NULL;
    case A_REDO: *lit = u->un->at < u->un->n ? 0 : 2; return NULL;
    case A_NEWCLIP: return L("Новый клип", "New clip");
    case A_EDIT: return L("Открыть", "Open");
    case A_COPY: return L("Копия", "Copy");
    case A_PASTE: *lit = u->cut[0] < 0 ? 2 : 0; return L("Вставить", "Paste");
    case A_DEL: case A_TRDEL: case A_SCDEL: *lit = (a == A_TRDEL && s->ntr < 2) || (a == A_SCDEL && s->nsc < 2) ? 2 : 0; return L("Удалить", "Delete");
    case A_TRNEW: return "+";
    case A_SCINS: return "+";
    case A_SCDUP: return L("Копия", "Copy");
    case A_TRSOUND: return L("Звук", "Sound");
    case A_TRNAME: return L("Имя", "Name");
    case A_TRKIND: return L("Вид", "Kind");
    case A_DRAW: *lit = u->tool == 0; return L("Рис", "Draw");
    case A_LOUD: *lit = u->tool == 1; return L("Сила", "Loud");
    case A_KNOBS: *lit = u->tool == 2; return L("Ручка", "Knob");
    case A_GRID: return u->en ? k_gridwe[u->grid] : k_gridw[u->grid];
    case A_ZIN: return "+";
    case A_ZOUT: return "-";
    case A_PIANO: *lit = u->piano; return L("Клав", "Keys");
    case A_MORE: return L("Ещё", "More");
    case A_LANE: { dw_clip *c = clip_(u); if (c && c->lane_of[0] != DW_NONE && u->lk != DW_NONE) lane_name(u, u->lk, o); else (void)put(o, L("Выбрать ручку...", "Choose a knob...")); return o; }
    case A_LANECLR: return L("Стереть", "Clear");
    case A_RADD: return L("Файл +", "File +");
    case A_RNEXT: return L("След.", "Next");
    case A_RDEL: *lit = region(u) ? 0 : 2; return L("Удалить", "Delete");
    case A_PREV: return "<";
    case A_NEXT: return ">";
    case A_PRESET: { char *q = num(o, u->tr + 1); *q++ = ' '; (void)put(q, trk(u)->kind != DK_MIDI ? trk(u)->name : trk(u)->out[0] ? trk(u)->out : L("всем", "to all")); return o; }
    case A_G0: case A_G1: case A_G2: case A_G3: *lit = u->group == a - A_G0; return L(k_groupw[trk(u)->kind][a - A_G0].ru, k_groupw[trk(u)->kind][a - A_G0].en);
    case A_OUP: return "+";
    case A_ODN: return "-";
    case A_M0: *lit = u->mix == 0; return L("Громк.", "Volume");
    case A_M1: *lit = u->mix == 1; return L("Пан.", "Pan");
    case A_M2: *lit = u->mix == 2; return L("Эхо", "Echo");
    case A_M3: *lit = u->mix == 3; return L("Зал", "Room");
    case A_M4: *lit = u->mix == 4; return L("Общее", "Whole");
    case A_FNAME: { char *q = put(o, L("Песня: ", "Song: ")); q = put(q, s->name); if (dirty_song(u)) (void)put(q, " *"); return o; }
    case A_FSAVE: return L("Сохранить", "Save");
    case A_FOPEN: return L("Открыть", "Open");
    case A_FNEW: return L("Новая", "New");
    case A_FDEMO: return L("Примеры", "Demos");
    case A_FMOUT: return L("В .MID", "To .MID");
    case A_FMIN: return L("Из .MID", "From .MID");
    case A_FWAV: return L("В WAV", "To WAV");
    case A_FQUIT: return L("Выход", "Quit");
    case A_CLOSE: return "X";
    default: return "";
    }
}
static const char k_keyb[] = "1234567890QWERTYUIOPASDFGHJKL-ZXCVBNM_.";

/* ---- painting ------------------------------------------------------------------ */

static uint16_t tcol(const qui *u, int t) { return k_kind[u->s->tr[t].kind & 3]; }
static int heard_(const qui *u, int t)
{
    int solo = 0;
    for (int i = 0; i < u->s->ntr; i++) solo |= u->s->tr[i].solo;
    return !u->s->tr[t].mute && (!solo || u->s->tr[t].solo);
}
static int black(int k) { return 0x54A >> k % 12 & 1; }
static int strip_id(const qui *u) { return u->mix == 1 ? DP_PAN : u->mix == 2 ? DP_DLY : u->mix == 3 ? DP_REV : DP_VOL; }
static int strip_has(const qui *u, int t) { return dw_pinfo_of(u->s->tr[t].kind, strip_id(u)) != NULL; }

/* the piano: seven whites an octave */
static int piano_whites(const qui *u, const q_item *i) { (void)u; return lim(i->r.w / (u->h >= 400 ? 30 : 20), 7, 28); }
static int piano_base(const qui *u) { return u->oct * 12; }
static int white_key(const qui *u, int w) { static const uint8_t k[7] = { 0, 2, 4, 5, 7, 9, 11 }; return piano_base(u) + w / 7 * 12 + k[w % 7]; }
static int piano_key(const qui *u, const q_item *i, int x, int y)
{
    const int n = piano_whites(u, i), w = i->r.w / n;
    x -= i->r.x;
    const int k = lim(x / w, 0, n - 1), key = white_key(u, k);
    if (y - i->r.y < i->r.h * 6 / 10) {
        if (x - k * w > w * 2 / 3 && black(key + 1) && k + 1 < n) return key + 1;
        if (x - k * w < w / 3 && k > 0 && black(key - 1)) return key - 1;
    }
    return key;
}
static int held(const qui *u, int key) { return key >= 0 && key < 128 && (u->down[key >> 5] >> (key & 31) & 1); }

static void grid_lines(const qui *u, const band *b, q_rect r, uint16_t bar, uint16_t beat, uint16_t step)
{
    const int whole = dw_bar(u->s), q = DW_PPQ * 4 / u->s->den, g = k_grid[u->grid] >= 12 ? k_grid[u->grid] : DW_STEP;
    const int from = b->r.x > r.x ? tick_of(u, b->r.x - 1) : u->left;
    for (int t = (from < 0 ? 0 : from) / g * g; ; t += g) {
        const int x = x_of(u, t);
        if (x >= r.x + r.w || x > b->r.x + b->r.w) break;
        if (x >= r.x) fill(b, x, r.y, 1, r.h, t % whole == 0 ? bar : t % q == 0 ? beat : step);
    }
}
static void paint(const qui *u, const band *b, const q_item *i)
{
    const dw_song *s = u->s;
    const q_rect   r = i->r;
    char           o[80];
    int            lit = 0;
    switch (i->kind) {
    case I_BTN: {
        const char    *t = button(u, i->id, o, &lit);
        const uint16_t c = i->id == A_REC ? RED : i->id >= A_MUTE && i->id < A_SOLO ? RGB(200, 90, 90) : i->id >= A_SOLO && i->id < A_FNAME ? RGB(90, 170, 110) : i->id == A_PLAY ? GREEN : RGB(104, 112, 190);
        box(b, r, lit == 1 ? c : PANEL2);
        const uint16_t w = lit == 2 ? EDGE : TEXT;
        const int      cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        if (i->id == A_PLAY) { if (lit) fill(b, cx - 5, cy - 5, 11, 11, TEXT); else play_sign(b, cx, cy, 6, GREEN); }
        else if (i->id == A_REC) disc(b, cx, cy, 5, lit ? TEXT : RED);
        else if (i->id == A_UNDO) arrow(b, cx, cy, -1, w);
        else if (i->id == A_REDO) arrow(b, cx, cy, 1, w);
        else words(b, SMALL, R(r.x + 2, r.y, r.w - 4, r.h), 0, t, w, i->id != A_PRESET && i->id != A_FNAME);
        if (i->id == A_PRESET) fill(b, r.x + 4, r.y + r.h - 3, r.w - 8, 2, tcol(u, u->tr));
        break;
    }
    case I_POS: {
        const dw *d = u->d;
        const int bar = dw_bar(s), q = DW_PPQ * 4 / s->den;
        char     *p = num(o, (d->playing ? d->scene : u->sc) + 1);
        p = put(p, " ");
        if (d->count > 0) (void)num(put(p, "-"), (d->count + q - 1) / q);
        else { const int k = d->playing ? (int)d->tick : 0; p = num(p, k / bar + 1); *p++ = '.'; (void)num(p, k % bar / q + 1); }
        box(b, r, PANEL);
        words(b, SMALL, r, 0, o, d->playing ? TEXT : DIM, 1);
        break;
    }
    case I_LOAD:
        box(b, r, PANEL);
        if (u->gaps) { (void)num(put(o, "! "), (int)(u->gaps > 9999 ? 9999 : u->gaps)); words(b, SMALL, r, 0, o, RED, 1); }
        else { (void)put(num(o, u->load), "%"); words(b, SMALL, r, 0, o, u->load > 85 ? RED : DIM, 1); }
        break;
    case I_TAB: {
        const int on = u->page == i->id;
        fill(b, r.x, r.y, r.w, r.h, on ? PANEL2 : PANEL);
        fill(b, r.x, r.y, r.w, on ? 2 : 1, on ? RGB(128, 136, 230) : EDGE);
        words(b, SMALL, R(r.x + 1, r.y + 1, r.w - 2, r.h - 1), 0, L(k_page[i->id].ru, k_page[i->id].en), on ? TEXT : DIM, 1);
        break;
    }
    case I_KNOB: {
        const dw_pinfo *p = info(u, i->id);
        const int       v = kget(u, i->id), most = p ? p->max : 127;
        char            n[40];
        kvalue(u, i->id, o); kname(u, i->id, n);
        box(b, r, PANEL);
        const int choice_ = p && p->list && p->list[0], x = r.x + 4, w = r.w - 8, y = r.y + r.h - 5;
        const uint16_t c = i->id >= KG ? RGB(128, 136, 230) : tcol(u, u->tr);
        if (i->st == 1) { /* small: only the number */
            if (i->id == K_TEMPO) words(b, SMALL, r, 0, o, TEXT, 1);
            else { char q[60]; (void)put(put(q, i->id == K_REP ? "x" : L("т ", "b ")), o); words(b, SMALL, r, 0, q, TEXT, 1); }
            break;
        }
        const int up = r.h >= 38 ? 0 : 1;
        words(b, SMALL, R(r.x + 3, r.y - up, r.w - 6, 17), 0, n, DIM, 1);
        words(b, SMALL, R(r.x + 3, r.y + 16 - 2 * up, r.w - 6, 18), 0, o, TEXT, 1);
        if (choice_) { fill(b, r.x + r.w - 7, r.y + 4, 4, 1, DIM); fill(b, r.x + r.w - 6, r.y + 5, 2, 1, DIM); break; }
        fill(b, x, y, w, 3, EDGE);
        const int e = most && !(v > 127 && most == 127) ? lim(v, 0, most) * w / most : 0;
        if (p && p->mid) { const int m = w / 2; fill(b, x + (e < m ? e : m), y, (e < m ? m - e : e - m) + 1, 3, c); }
        else fill(b, x, y, e, 3, c);
        break;
    }
    case I_TRACK: {
        const int on = u->tr == i->id, h = heard_(u, i->id);
        box(b, r, on ? tcol(u, i->id) : PANEL2);
        const uint16_t c = on ? BG : h ? tcol(u, i->id) : EDGE;
        (void)num(o, i->id + 1);
        if (r.w >= 90) { char *q = o + strlen(o); *q++ = ' '; (void)put(q, s->tr[i->id].name); kind_sign(b, r.x + 4, r.y + (r.h - 9) / 2, s->tr[i->id].kind, c); words(b, SMALL, R(r.x + 19, r.y, r.w - 22, r.h), -1, o, c, 0); break; }
        const int w = 11 + 4 + width(SMALL, o), x = r.x + (r.w - w) / 2;
        kind_sign(b, x, r.y + (r.h - 9) / 2, s->tr[i->id].kind, c);
        words(b, SMALL, R(x + 15, r.y, w, r.h), -1, o, c, 0);
        break;
    }
    case I_SCENE: {
        const int on = u->sel == 1 && u->sc == i->id, plays = u->d->playing && u->d->scene == i->id, next = u->d->playing && u->d->next == i->id;
        frame(b, r, on ? TEXT : plays ? GREEN : next ? RGB(220, 180, 60) : PANEL2, plays ? RGB(36, 84, 50) : PANEL2);
        play_sign(b, r.x + 9, r.y + r.h / 2, 4, plays ? GREEN : next ? RGB(220, 180, 60) : DIM);
        (void)num(o, i->id + 1);
        words(b, SMALL, R(r.x + 14, r.y, r.w - 15, r.h), 0, o, TEXT, 1);
        break;
    }
    case I_CELL: {
        const int sc = i->id / DW_TRACKS, t = i->id % DW_TRACKS, k = clip_at(u, sc, t), on = u->sel == 0 && u->sc == sc && u->tr == t;
        const int plays = u->d->playing && u->d->scene == sc && k < DW_CLIPS;
        if (k >= DW_CLIPS) { frame(b, r, on ? TEXT : PANEL2, on ? PANEL : BG); break; }
        const dw_clip *c = &s->clip[k];
        const uint16_t col = heard_(u, t) ? tcol(u, t) : EDGE;
        frame(b, r, on ? TEXT : plays ? GREEN : blend(BG, col, 9), blend(BG, col, 4));
        const int w = r.w - 6, h = r.h - 8;
        if (s->tr[t].kind == DK_AUDIO) for (int q = 0; q < c->nreg; q++) { const int x = c->reg[q].at * w / c->len, e = c->reg[q].len ? c->reg[q].len * w / c->len : w - x; fill(b, r.x + 3 + x, r.y + 5, (e < w - x ? e : w - x) - 1, h - 2, col); }
        int lo = 127, hi = 0;
        for (int q = 0; q < c->n; q++) { if (c->note[q].key < lo) lo = c->note[q].key; if (c->note[q].key > hi) hi = c->note[q].key; }
        const int span = hi - lo < 11 ? 11 : hi - lo;
        for (int q = 0; q < c->n; q++) { const int x = c->note[q].at * w / c->len, e = (c->note[q].at + c->note[q].len) * w / c->len; fill(b, r.x + 3 + x, r.y + 4 + (hi - c->note[q].key) * (h - 2) / span, e - x > 1 ? (e < w ? e : w) - x : 1, 2, col); }
        break;
    }
    case I_LABEL:
        if (i->id == 100) { words(b, SMALL, r, 0, L("В этой клетке ещё нет клипа", "There is no clip in this place yet"), DIM, 1); break; }
        if (i->id == 101) { words(b, SMALL, R(r.x, r.y, r.w, r.h / 2), 0, L("Записи ставятся на странице", "Recordings are placed on the"), DIM, 1); words(b, SMALL, R(r.x, r.y + r.h / 2, r.w, r.h / 2), 0, L("«Клип»", "Clip page"), DIM, 1); break; }
        if (i->id == 102) { words(b, SMALL, R(r.x, r.y, r.w, 20), -1, L("Уровень", "Level"), DIM, 1); (void)num(o, (int)((1 - u->d->gr) * 100)); { char q[40]; (void)put(put(put(q, L("сжато ", "less ")), o), "%"); words(b, SMALL, R(r.x, r.y + 20, r.w, 20), -1, q, u->d->gr < .7f ? RED : DIM, 1); } break; }
        kind_sign(b, r.x + 2, r.y + r.h / 2 - 5, s->tr[i->id].kind, tcol(u, i->id));
        words(b, SMALL, R(r.x + 16, r.y, r.w - 16, r.h), -1, s->tr[i->id].name, TEXT, 0);
        break;
    case I_KEYNAME: {
        const int k = row_key(u, i->id), d = qui_drums(u, u->tr);
        if (d) { fill(b, r.x, r.y, r.w - 1, r.h - 1, held(u, k) ? tcol(u, u->tr) : PANEL2); if (k >= 0) words(b, SMALL, R(r.x + 1, r.y - 1, r.w - 3, r.h), 0, L(k_drum[u->top - i->id].w.ru, k_drum[u->top - i->id].w.en), TEXT, 1); break; }
        fill(b, r.x, r.y, r.w - 1, r.h, held(u, k) ? tcol(u, u->tr) : black(k) ? RGB(60, 62, 76) : RGB(205, 206, 214));
        if (k % 12 == 0 || k % 12 == 5) fill(b, r.x, r.y + r.h - 1, r.w - 1, 1, RGB(110, 112, 124));
        if (k % 12 == 0) { note_name(o, k); words(b, SMALL, R(r.x + 6, r.y - 1, r.w - 8, r.h), -1, o, BG, 1); }
        break;
    }
    case I_ROW: {
        const dw_clip *c = clip_(u);
        const int      k = row_key(u, i->id), d = qui_drums(u, u->tr), end = c ? x_of(u, c->len) : r.x;
        fill(b, r.x, r.y, r.w, r.h, d ? (i->id & 1 ? RGB(28, 29, 38) : PANEL) : black(k) ? RGB(26, 27, 35) : PANEL);
        grid_lines(u, b, r, RGB(120, 124, 150), RGB(72, 75, 94), RGB(46, 48, 62));
        fill(b, r.x, r.y + r.h - 1, r.w, 1, k % 12 == 0 && !d ? RGB(84, 88, 110) : RGB(22, 23, 30));
        if (end < r.x + r.w) fill(b, end > r.x ? end : r.x, r.y, r.x + r.w - (end > r.x ? end : r.x), r.h, BG);
        for (int q = 0; c && q < c->n; q++) if (c->note[q].key == k) {
            const int x = x_of(u, c->note[q].at), e = x_of(u, c->note[q].at + c->note[q].len), x0 = x < r.x ? r.x : x, w = (e > r.x + r.w ? r.x + r.w : e) - x0 - 1, v = c->note[q].vel & 127;
            if (e <= r.x || x >= r.x + r.w) continue;
            const uint16_t col = blend(RGB(70, 72, 90), tcol(u, u->tr), 4 + v * 11 / 127);
            box(b, R(x0, r.y + 1, w < 3 ? 3 : w, r.h - 3), col);
            if (u->tool == 1) { const int h = (r.h - 3) * v / 127; fill(b, x0, r.y + 1 + (r.h - 3) - h, 3, h, TEXT); if (w > 26 && r.h >= 15) { (void)num(o, v); words(b, SMALL, R(x0 + 4, r.y, w - 4, r.h - 1), 0, o, BG, 1); } }
        }
        break;
    }
    case I_RULER: {
        fill(b, r.x, r.y, r.w, r.h, BG);
        const int bar = dw_bar(s);
        for (int t = u->left / bar * bar; x_of(u, t) < r.x + r.w; t += bar) { const int x = x_of(u, t); if (x < keysw(u) - 1) continue; fill(b, x, r.y, 1, r.h, EDGE); (void)num(o, t / bar + 1); text_to(b, SMALL, x + 3, r.y - 1, r.x + r.w, o, DIM); }
        break;
    }
    case I_HEAD: fill(b, r.x, r.y, 2, r.h, TEXT); break;
    case I_LANE: {
        const dw_clip *c = clip_(u);
        const int      l = c && u->lk != DW_NONE ? dw_lane_of((dw_clip *)c, u->lk, 0) : -1, h = r.h - 2;
        fill(b, r.x, r.y, r.w, r.h, BG);
        fill(b, keysw(u), r.y, r.w, 1, EDGE); fill(b, keysw(u), r.y + r.h - 1, r.w, 1, EDGE);
        for (int k = u->left / DW_STEP; c && k * DW_STEP < c->len; k++) {
            const int x = x_of(u, k * DW_STEP), w = x_of(u, (k + 1) * DW_STEP) - x;
            if (x >= r.x + r.w) break;
            if (x < keysw(u)) continue;
            if (l < 0 || c->lane[l][k] == DW_HOLD) { fill(b, x, r.y + r.h / 2, 1, 1, EDGE); continue; }
            const int y = c->lane[l][k] * h / 127;
            fill(b, x, r.y + 1 + h - y, w > 2 ? w - 1 : w, y ? y : 1, tcol(u, u->tr));
        }
        words(b, SMALL, R(r.x + 1, r.y, keysw(u) - 2, 18), 0, "127", DIM, 1); words(b, SMALL, R(r.x + 1, r.y + r.h - 18, keysw(u) - 2, 18), 0, "0", DIM, 1);
        break;
    }
    case I_AUDIO: {
        const dw_clip *c = clip_(u);
        fill(b, r.x, r.y, r.w, r.h, PANEL);
        grid_lines(u, b, R(keysw(u), r.y, r.w - keysw(u), r.h), RGB(120, 124, 150), RGB(72, 75, 94), RGB(46, 48, 62));
        const int e = c ? x_of(u, c->len) : 0;
        fill(b, r.x, r.y, keysw(u), r.h, BG);
        if (e < r.x + r.w) fill(b, e > keysw(u) ? e : keysw(u), r.y, r.w, r.h, BG);
        if (c && !c->nreg) words(b, SMALL, R(r.x, r.y + r.h / 2 - 10, r.w, 20), 0, L("«Файл +» - взять запись с карты", "\"File +\" takes one from the card"), TEXT, 1);
        break;
    }
    case I_REGION: {
        const dw_clip *c = clip_(u);
        if (!c || i->id >= c->nreg) break;
        const dw_region *g = &c->reg[i->id];
        const char      *p = s->file[g->file & (DW_FILES - 1)], *n = p;
        for (; *p; p++) if (*p == '\\' || *p == '/') n = p + 1;
        const uint16_t col = tcol(u, u->tr);
        frame(b, r, u->reg == i->id ? TEXT : col, blend(BG, col, 6));
        if (r.w > 20) words(b, SMALL, R(r.x + 5, r.y + 2, r.w - 8, 18), -1, n, TEXT, 0);
        for (int k = 4; k < r.w - 4; k += 3) { const int h = 3 + (k * 37 + k / 7 * 53) % (r.h > 40 ? (r.h - 30) / 2 : 6); fill(b, r.x + k, r.y + 12 + r.h / 2 - h, 1, 2 * h, blend(BG, col, 11)); }
        if (!u->d->fstep[g->file & (DW_FILES - 1)] && r.w > 40) words(b, SMALL, R(r.x + 5, r.y + r.h - 22, r.w - 8, 18), -1, L("нет файла", "no file"), RED, 0);
        fill(b, r.x + r.w - 4, r.y + r.h / 2 - 8, 2, 16, TEXT);
        break;
    }
    case I_PIANO: {
        const int n = piano_whites(u, i), w = r.w / n;
        fill(b, r.x, r.y, r.w, r.h, BG);
        for (int k = 0; k < n; k++) {
            const int key = white_key(u, k);
            if (key > 127) break;
            fill(b, r.x + k * w, r.y + 1, w - 1, r.h - 2, held(u, key) ? tcol(u, u->tr) : RGB(224, 224, 230));
            if (key % 12 == 0) { note_name(o, key); words(b, SMALL, R(r.x + k * w, r.y + r.h - 18, w - 1, 18), 0, o, RGB(90, 92, 104), 1); }
        }
        for (int k = 0; k < n - 1; k++) { const int key = white_key(u, k) + 1; if (key <= 127 && black(key)) box(b, R(r.x + (k + 1) * w - w / 3, r.y + 1, w * 2 / 3, r.h * 6 / 10), held(u, key) ? tcol(u, u->tr) : RGB(30, 30, 38)); }
        break;
    }
    case I_PAD: {
        const int on = held(u, k_drum[i->id].key);
        box(b, r, on ? tcol(u, u->tr) : PANEL2);
        words(b, SMALL, r, 0, L(k_drum[i->id].w.ru, k_drum[i->id].w.en), on ? BG : TEXT, 1);
        break;
    }
    case I_STRIP: {
        box(b, r, PANEL);
        if (!strip_has(u, i->id)) { words(b, SMALL, r, 0, "-", EDGE, 1); break; }
        const int v = s->tr[i->id].p[strip_id(u)], h = r.h - 24, y = r.y + 3 + h - v * h / 127, x = r.x + 4, w = r.w - 8;
        fill(b, r.x + r.w / 2 - 1, r.y + 3, 2, h, EDGE);
        if (u->mix == 1) { const int m = r.y + 3 + h - 64 * h / 127; fill(b, x, y < m ? y : m, w, (y < m ? m - y : y - m) + 1, blend(BG, tcol(u, i->id), 9)); }
        else fill(b, x, y, w, r.y + 3 + h - y, blend(BG, tcol(u, i->id), 9));
        box(b, R(r.x + 1, y - 3, r.w - 2, 6), TEXT);
        if (u->mix == 1) { char *q = o; if (v > 64) *q++ = '+'; (void)num(q, v - 64); } else (void)num(o, v);
        words(b, SMALL, R(r.x, r.y + r.h - 19, r.w, 18), 0, o, TEXT, 1);
        break;
    }
    case I_METER: {
        const float m = u->meter[i->id];
        const int   n = i->st ? r.h : r.w, e = lim((int)(m * (float)n), 0, n), hot = n * 9 / 10;
        fill(b, r.x, r.y, r.w, r.h, PANEL);
        if (i->st) { fill(b, r.x, r.y + n - (e < hot ? e : hot), r.w, e < hot ? e : hot, GREEN); if (e > hot) fill(b, r.x, r.y + n - e, r.w, e - hot, RED); }
        else { fill(b, r.x, r.y, e < hot ? e : hot, r.h, GREEN); if (e > hot) fill(b, r.x + hot, r.y, e - hot, r.h, RED); }
        break;
    }
    case I_TITLE: words(b, SMALL, R(r.x + 6, r.y, r.w - 8, r.h), -1, title(u), TEXT, 1); break;
    case I_LINE:
        list_text(u, i->id, o);
        box(b, r, u->over == QO_VALUE && kget(u, u->lk) == i->id ? RGB(104, 112, 190) : PANEL2);
        words(b, SMALL, R(r.x + 6, r.y, r.w - 8, r.h), -1, o, TEXT, !(u->over >= QO_OPEN && u->over <= QO_OUT));
        break;
    case I_COVER: if (u->lmax > 0) { const int rows = u->lmax + r.h / (u->h >= 400 ? 36 : 30), h = r.h * (rows - u->lmax) / rows; fill(b, r.x, r.y, r.w, r.h, PANEL); fill(b, r.x, r.y + u->lfrom * (r.h - h) / u->lmax, r.w, h, DIM); } break;
    case I_SAY:
        frame(b, r, RGB(128, 136, 230), RGB(44, 46, 80));
        if (u->busy) { fill(b, r.x + 2, r.y + r.h - 5, (r.w - 4) * lim(u->busy, 0, 100) / 100, 3, RGB(128, 136, 230)); }
        words(b, SMALL, R(r.x + 4, r.y, r.w - 8, r.h - 2), 0, u->say ? u->said : "...", TEXT, 1);
        break;
    case I_TYPED: { char *p = put(o, u->text); (void)put(p, "_"); frame(b, r, EDGE, PANEL); words(b, BOLD, R(r.x + 6, r.y, r.w - 12, r.h), -1, o, TEXT, 0); break; }
    case I_KEYB: {
        o[0] = i->id < 39 ? k_keyb[i->id] : 0; o[1] = 0;
        const char *t = i->id == 39 ? L("пр", "sp") : i->id == 47 ? "<-" : i->id == 48 ? L("Готово", "Done") : o;
        if (i->id > 39 && i->id < 47) break;
        box(b, r, i->id == 48 ? RGB(104, 112, 190) : PANEL2);
        words(b, SMALL, r, 0, t, TEXT, 1);
        break;
    }
    default: break;
    }
}

/* ---- what has changed ------------------------------------------------------------- */

static uint32_t mix_(uint32_t h, uint32_t v) { h ^= v; h *= 16777619u; return h ^ h >> 13; }
static uint32_t mixs(uint32_t h, const char *s) { while (*s) h = mix_(h, (uint8_t)*s++); return h; }
static void sums(qui *u)
{
    if (u->sumrev == u->rev) return;
    u->sumrev = u->rev;
    for (int i = 0; i < DW_CLIPS; i++) {
        const dw_clip *c = &u->s->clip[i];
        uint32_t       h = 2166136261u;
        if (c->used) { h = mix_(mix_(h, c->n), c->len); for (int k = 0; k < c->n; k++) h = mix_(mix_(h, (uint32_t)c->note[k].at << 16 | c->note[k].len), (uint32_t)c->note[k].key << 8 | c->note[k].vel); for (int k = 0; k < c->nreg; k++) h = mix_(mix_(h, c->reg[k].at), c->reg[k].len + ((uint32_t)c->reg[k].file << 16)); }
        u->sum[i] = h;
    }
}
static uint32_t shown(const qui *u, const q_item *i)
{
    const dw_song *s = u->s;
    char           o[80];
    int            lit = 0;
    uint32_t       h = mix_(mix_(mix_(2166136261u, i->kind), (uint32_t)i->id), (uint32_t)u->en << 8 | i->st);
    switch (i->kind) {
    case I_BTN: { const char *t = button(u, i->id, o, &lit); h = mix_(t ? mixs(h, t) : h, (uint32_t)lit); if (i->id == A_PRESET) h = mix_(h, trk(u)->kind); break; }
    case I_POS: { const int q = DW_PPQ * 4 / s->den; h = mix_(mix_(h, u->d->playing ? u->d->tick / (uint32_t)q : (uint32_t)u->sc), (uint32_t)(u->d->scene * 2 + u->d->playing)); h = mix_(mix_(h, (uint32_t)(u->d->count > 0 ? (u->d->count + q - 1) / q : 0)), (uint32_t)(dw_bar(s) * 16 + s->den)); break; }
    case I_LOAD: h = mix_(mix_(h, (uint32_t)u->load), u->gaps); break;
    case I_TAB: h = mix_(h, u->page == i->id); break;
    case I_KNOB: kname(u, i->id, o); h = mixs(mix_(h, (uint32_t)kget(u, i->id)), o); h = mix_(h, trk(u)->kind); if (i->id == K_TEMPO) h = mix_(h, s->tempo); break;
    case I_TRACK: h = mix_(mix_(h, (uint32_t)(u->tr == i->id) * 2 + (uint32_t)heard_(u, i->id)), s->tr[i->id].kind); if (i->r.w >= 90) h = mixs(h, s->tr[i->id].name); break;
    case I_SCENE: h = mix_(h, (uint32_t)(u->sel == 1 && u->sc == i->id) + (u->d->playing ? (u->d->scene == i->id) * 2 + (u->d->next == i->id) * 4 : 0)); break;
    case I_CELL: { const int sc = i->id / DW_TRACKS, t = i->id % DW_TRACKS, k = clip_at(u, sc, t); h = mix_(mix_(h, k < DW_CLIPS ? u->sum[k] : 1), (uint32_t)(u->sel == 0 && u->sc == sc && u->tr == t) + (u->d->playing && u->d->scene == sc) * 2 + heard_(u, t) * 4 + s->tr[t].kind * 8); break; }
    case I_LABEL: if (i->id < DW_TRACKS) h = mixs(mix_(h, s->tr[i->id].kind), s->tr[i->id].name); else if (i->id == 102) h = mix_(h, (uint32_t)((1 - u->d->gr) * 100)); break;
    case I_KEYNAME: { const int k = row_key(u, i->id); h = mix_(mix_(h, (uint32_t)k), (uint32_t)held(u, k) + (uint32_t)trk(u)->kind * 2); break; }
    case I_ROW: {
        const dw_clip *c = clip_(u);
        const int      k = row_key(u, i->id);
        h = mix_(mix_(mix_(h, (uint32_t)k), (uint32_t)(u->left * 8 + u->zoom)), (uint32_t)(u->grid * 8 + (u->tool == 1)) + trk(u)->kind * 256u);
        h = mix_(mix_(h, c ? c->len : 0), (uint32_t)(s->num * 16 + s->den));
        for (int q = 0; c && q < c->n; q++) if (c->note[q].key == k) h = mix_(mix_(h, (uint32_t)c->note[q].at << 16 | c->note[q].len), c->note[q].vel & 127);
        break;
    }
    case I_RULER: h = mix_(mix_(h, (uint32_t)(u->left * 8 + u->zoom)), (uint32_t)(dw_bar(s) + keysw(u) * 4096)); break;
    case I_LANE: { const dw_clip *c = clip_(u); const int l = c && u->lk != DW_NONE ? dw_lane_of((dw_clip *)c, u->lk, 0) : -1; h = mix_(mix_(h, (uint32_t)(u->left * 8 + u->zoom)), (uint32_t)(l + 1) + (c ? c->len * 8u : 0)); for (int k = 0; l >= 0 && k < c->len / DW_STEP; k++) h = mix_(h, c->lane[l][k]); break; }
    case I_AUDIO: { const dw_clip *c = clip_(u); h = mix_(mix_(mix_(h, (uint32_t)(u->left * 8 + u->zoom)), (uint32_t)u->grid), c ? c->len * 16u + c->nreg : 0); break; }
    case I_REGION: { const dw_clip *c = clip_(u); if (c && i->id < c->nreg) h = mixs(mix_(h, (uint32_t)(u->reg == i->id) + (u->d->fstep[c->reg[i->id].file & (DW_FILES - 1)] != 0) * 2), s->file[c->reg[i->id].file & (DW_FILES - 1)]); break; }
    case I_PIANO: h = mix_(mix_(h, (uint32_t)u->oct), trk(u)->kind); for (int k = 0; k < 4; k++) h = mix_(h, u->down[k]); break;
    case I_PAD: h = mix_(h, (uint32_t)held(u, k_drum[i->id].key)); break;
    case I_STRIP: h = mix_(mix_(h, strip_has(u, i->id) ? s->tr[i->id].p[strip_id(u)] : 255), (uint32_t)(u->mix * 4 + s->tr[i->id].kind)); break;
    case I_METER: { const int n = i->st ? i->r.h : i->r.w; h = mix_(h, (uint32_t)lim((int)(u->meter[i->id] * (float)n), 0, n)); break; }
    case I_TITLE: h = mixs(h, title(u)); break;
    case I_LINE: list_text(u, i->id, o); h = mixs(mix_(h, u->over == QO_VALUE && kget(u, u->lk) == i->id), o); break;
    case I_COVER: h = mix_(mix_(h, (uint32_t)u->lfrom), (uint32_t)u->lmax); break;
    case I_SAY: h = mix_(u->say ? mixs(h, u->said) : h, (uint32_t)u->busy); break;
    case I_TYPED: h = mixs(h, u->text); break;
    default: break;
    }
    return h;
}
static void spoil(qui *u, q_rect r)
{
    for (int i = 0; i < u->nd; i++) { const q_rect *q = &u->dirty[i]; if (r.x >= q->x && r.y >= q->y && r.x + r.w <= q->x + q->w && r.y + r.h <= q->y + q->h) return; }
    if (u->nd < 32) { u->dirty[u->nd++] = r; return; }
    q_rect *q = &u->dirty[31]; /* no room: the last one grows */
    const int x1 = r.x + r.w > q->x + q->w ? r.x + r.w : q->x + q->w, y1 = r.y + r.h > q->y + q->h ? r.y + r.h : q->y + q->h;
    if (r.x < q->x) q->x = r.x;
    if (r.y < q->y) q->y = r.y;
    q->w = (int16_t)(x1 - q->x); q->h = (int16_t)(y1 - q->y);
}
static void look(qui *u)
{
    sums(u);
    memcpy(u->was, u->it, sizeof(q_item) * (size_t)u->n);
    u->nwas = u->n;
    layout(u);
    /* another page, or the page built another way: all of it but what stands where it stood */
    int same = u->n == u->nwas;
    for (int i = 0; same && i < u->n; i++) same = u->it[i].kind == u->was[i].kind;
    if (u->all) { u->all = 0; u->nd = 0; spoil(u, R(0, 0, u->w, u->h)); for (int i = 0; i < u->n; i++) u->hash[i] = shown(u, &u->it[i]); return; }
    if (!same) {
        int k = 0; /* the head and the words come and go at the end of the list */
        while (k < u->n && k < u->nwas && !memcmp(&u->it[k].r, &u->was[k].r, sizeof(q_rect)) && u->it[k].kind == u->was[k].kind) k++;
        const int less = u->n < u->nwas ? u->n : u->nwas, more = u->n > u->nwas ? u->n : u->nwas;
        if (less - k > 1 || more - k > 3) { spoil(u, R(0, TOP(u), u->w, u->h - TOP(u))); for (int i = 0; i < u->n; i++) { const uint32_t h = shown(u, &u->it[i]); if (i < 8 && h != u->hash[i]) spoil(u, u->it[i].r); u->hash[i] = h; } return; }
        for (int i = k; i < u->nwas; i++) spoil(u, u->was[i].r);
        for (int i = k; i < u->n; i++) { spoil(u, u->it[i].r); u->hash[i] = shown(u, &u->it[i]); }
        for (int i = 0; i < k; i++) { const uint32_t h = shown(u, &u->it[i]); if (h != u->hash[i]) { u->hash[i] = h; spoil(u, u->it[i].r); } }
        return;
    }
    for (int i = 0; i < u->n; i++) {
        const uint32_t h = shown(u, &u->it[i]);
        const int      moved = memcmp(&u->it[i].r, &u->was[i].r, sizeof(q_rect)) != 0;
        if (h == u->hash[i] && !moved) continue;
        if (moved) spoil(u, u->was[i].r);
        spoil(u, u->it[i].r);
        u->hash[i] = h;
    }
}
int qui_take(qui *u, q_rect *r)
{
    if (!u->nd) look(u);
    if (!u->nd) return 0;
    *r = u->dirty[0];
    u->nd--;
    memmove(u->dirty, u->dirty + 1, sizeof(q_rect) * (size_t)u->nd);
    return 1;
}
void qui_band(qui *u, uint16_t *px, q_rect r)
{
    const band b = { px, r };
    for (int i = 0; i < r.w * r.h; i++) px[i] = BG;
    for (int i = 0; i < u->n; i++) {
        const q_rect *q = &u->it[i].r;
        if (q->x >= r.x + r.w || q->y >= r.y + r.h || q->x + q->w <= r.x || q->y + q->h <= r.y) continue;
        /* nothing leaves its own place */
        paint(u, &b, &u->it[i]);
    }
}
void qui_all(qui *u) { u->all = 1; }

/* ---- hands -------------------------------------------------------------------------- */

static void press(qui *u, int key, int vel)
{
    if (key < 0 || key > 127) return;
    if (vel) u->down[key >> 5] |= 1u << (key & 31); else u->down[key >> 5] &= ~(1u << (key & 31));
    (void)dw_send(u->d, 0, DC_NOTE, u->tr, key, vel);
}
static void choose_track(qui *u, int t)
{
    if (t == u->tr) return;
    for (int k = 0; k < 128; k++) if (held(u, k)) press(u, k, 0);
    u->tr = t; u->d->live = t; u->reg = 0; u->group = 0; u->lk = DW_NONE;
    dw_clip *c = clip_(u);
    if (c && c->lane_of[0] != DW_NONE) u->lk = c->lane_of[0];
}
/* the notes of the clip into view */
static void show_notes(qui *u)
{
    const dw_clip *c = clip_(u);
    u->left = 0; u->reg = 0;
    if (c) { u->lk = c->lane_of[0]; }
    if (qui_drums(u, u->tr)) { u->top = 0; return; }
    int hi = 0, lo = 127;
    for (int i = 0; c && i < c->n; i++) { if (c->note[i].key > hi) hi = c->note[i].key; if (c->note[i].key < lo) lo = c->note[i].key; }
    u->top = c && c->n ? (hi - lo < 12 ? lo + 12 : hi + 1) : 71;
}
static void new_clip(qui *u)
{
    if (clip_(u)) return;
    int len = dw_scene_empty(u->s, u->sc) ? dw_bar(u->s) * 2 : dw_scene_len(u->s, u->sc);
    if (len > DW_MAXLEN) len = DW_MAXLEN;
    mark(u, dw_clip_next(u->s));
    int k;
    EDIT(k = dw_clip_new(u->s, u->sc, u->tr, len));
    if (k < 0) qui_say(u, "больше клипов не помещается", "no more clips fit");
}
static void play(qui *u, int on)
{
    if (!on) { (void)dw_send(u->d, 0, DC_STOP, 0, 0, 0); u->d->rec = 0; return; }
    (void)dw_send(u->d, 0, DC_PLAY, u->sc, u->song, u->count || u->d->rec);
}
static void record(qui *u)
{
    if (trk(u)->kind == DK_AUDIO) { if (u->d->playing) u->sc = u->d->scene; new_clip(u); u->wish = QW_AUREC; return; } /* from the board's input */
    if (u->d->rec) { u->d->rec = 0; return; }
    if (u->d->playing) u->sc = u->d->scene;
    new_clip(u);
    u->d->rec = 1;
    if (!u->d->playing) { u->song = 0; play(u, 1); }
}
static void typed(qui *u, int c) /* 8 back, 13 done */
{
    size_t n = strlen(u->text);
    const size_t most = u->naming == 2 ? 7 : u->naming == 0 ? 8 : 12; /* a song's is a file's name on the card */
    if (c == 8) { while (n && ((uint8_t)u->text[n - 1] & 0xC0) == 0x80) n--; if (n) u->text[n - 1] = 0; return; }
    if (c != 13) { if (n < most) { u->text[n] = (char)(c >= 'a' && c <= 'z' ? c - 32 : c); u->text[n + 1] = 0; } return; }
    if (n) {
        if (u->naming == 0) memcpy(u->s->name, u->text, n + 1);
        else if (u->naming == 1) memcpy(trk(u)->name, u->text, n + 1);
        else memcpy(u->s->sc[u->sc].name, u->text, n + 1);
        u->rev++;
    }
    u->over = QO_NONE;
}
static void ask_name(qui *u, int which)
{
    u->naming = which; u->over = QO_NAME;
    const char *n = which == 0 ? u->s->name : which == 1 ? trk(u)->name : u->s->sc[u->sc].name;
    int plain = 1;
    for (const char *p = n; *p; p++) if ((uint8_t)*p >= 128) plain = 0;
    u->text[0] = 0;
    if (plain && strlen(n) < sizeof u->text) memcpy(u->text, n, strlen(n) + 1);
}
static void action(qui *u, int a)
{
    dw_song  *s = u->s;
    dw_clip  *c = clip_(u);
    const int here = clip_at(u, u->sc, u->tr);
    u->marked = 0;
    if (a >= A_MUTE && a < A_MUTE + 16) { s->tr[a - A_MUTE].mute ^= 1; u->rev++; return; }
    if (a >= A_SOLO && a < A_SOLO + 16) { s->tr[a - A_SOLO].solo ^= 1; u->rev++; return; }
    switch (a) {
    case A_PLAY: play(u, !u->d->playing); break;
    case A_REC: record(u); break;
    case A_MODE: u->song = !u->song; u->d->song = u->song; break;
    case A_UNDO: case A_REDO: { int ok; lock(u, 1); ok = dw_undo_step(u->un, s, a == A_REDO); lock(u, 0); if (ok) { u->rev++; if (u->sc >= s->nsc) u->sc = s->nsc - 1; } break; }
    case A_NEWCLIP: new_clip(u); if (clip_(u)) { u->page = QP_CLIP; show_notes(u); } break;
    case A_EDIT: u->page = QP_CLIP; show_notes(u); break;
    case A_COPY: u->cut[0] = u->sc; u->cut[1] = u->tr; qui_say(u, "взято, выбери клетку", "taken: now choose a place"); break;
    case A_PASTE:
        if (u->cut[0] < 0 || clip_at(u, u->cut[0], u->cut[1]) >= DW_CLIPS) break;
        if (s->tr[u->cut[1]].kind != trk(u)->kind && (s->tr[u->cut[1]].kind == DK_AUDIO || trk(u)->kind == DK_AUDIO)) { qui_say(u, "это другой вид дорожки", "that is another kind of track"); break; }
        mark(u, c ? here : dw_clip_next(s));
        EDIT((void)dw_clip_copy(s, u->cut[0], u->cut[1], u->sc, u->tr));
        break;
    case A_DEL: if (c) { mark(u, here); EDIT(dw_clip_kill(s, u->sc, u->tr)); } break;
    case A_SCINS: mark(u, 255); EDIT((void)dw_scene_ins(s, u->sel == 1 ? u->sc + 1 : s->nsc)); if (u->sel == 1) u->sc++; else { u->sel = 1; u->sc = s->nsc - 1; } if (u->sc >= s->nsc) u->sc = s->nsc - 1; break;
    case A_SCDUP: mark(u, 255); EDIT(dw_scene_dup(s, u->sc)); u->sc = lim(u->sc + 1, 0, s->nsc - 1); break;
    case A_SCDEL: if (s->nsc > 1) { mark(u, 255); EDIT(dw_scene_del(s, u->sc)); u->sc = lim(u->sc, 0, s->nsc - 1); u->cut[0] = -1; } break;
    case A_TRNEW: if (s->ntr < DW_TRACKS) { EDIT(dw_track_init(s, s->ntr, DK_VA); s->ntr++); choose_track(u, s->ntr - 1); u->sel = 2; open_list(u, QO_KIND); } break;
    case A_TRDEL: if (s->ntr > 1) { const int t = u->tr; (void)dw_send(u->d, 0, DC_CUT, 0, 0, 0); EDIT(dw_track_del(s, t)); u->un->n = u->un->at = 0; u->cut[0] = -1; u->tr = -1; choose_track(u, lim(t, 0, s->ntr - 1)); } break;
    case A_TRKIND: open_list(u, QO_KIND); break;
    case A_TRNAME: ask_name(u, 1); break;
    case A_TRSOUND: u->page = QP_SOUND; break;
    case A_DRAW: u->tool = 0; break;
    case A_LOUD: u->tool = 1; break;
    case A_KNOBS: u->tool = 2; if (c && u->lk == DW_NONE) u->lk = c->lane_of[0]; break;
    case A_GRID: u->grid = (u->grid + 1) % NGRID; if (k_grid[u->grid] > 1) u->len = k_grid[u->grid]; break;
    case A_ZIN: if (u->zoom < 4) u->zoom++; break;
    case A_ZOUT: if (u->zoom > 0) u->zoom--; break;
    case A_PIANO: u->piano = !u->piano; break;
    case A_MORE: open_list(u, QO_CLIP); break;
    case A_LANE: open_list(u, QO_LANE); break;
    case A_LANECLR: { const int l = c && u->lk != DW_NONE ? dw_lane_of(c, u->lk, 0) : -1; if (l >= 0) { mark(u, here); EDIT(memset(c->lane[l], DW_HOLD, DW_STEPS); c->lane_of[l] = DW_NONE); u->lk = c->lane_of[0]; } break; }
    case A_RADD: open_list(u, QO_WAV); break;
    case A_RNEXT: if (c && c->nreg) { u->reg = (u->reg + 1) % c->nreg; u->left = lim(c->reg[u->reg].at - DW_PPQ, 0, DW_MAXLEN); } break;
    case A_RDEL: if (c && u->reg < c->nreg) { mark(u, here); EDIT(memmove(&c->reg[u->reg], &c->reg[u->reg + 1], sizeof c->reg[0] * (size_t)(c->nreg - u->reg - 1)); c->nreg--); if (u->reg) u->reg--; } break;
    case A_PREV: choose_track(u, (u->tr + s->ntr - 1) % s->ntr); break;
    case A_NEXT: choose_track(u, (u->tr + 1) % s->ntr); break;
    case A_PRESET: open_list(u, trk(u)->kind == DK_MIDI ? QO_OUT : trk(u)->kind == DK_AUDIO ? QO_KIND : QO_PRESET); break;
    case A_G0: case A_G1: case A_G2: case A_G3: u->group = a - A_G0; break;
    case A_OUP: if (u->oct < 8) u->oct++; break;
    case A_ODN: if (u->oct > 0) u->oct--; break;
    case A_M0: case A_M1: case A_M2: case A_M3: case A_M4: u->mix = a - A_M0; break;
    case A_FNAME: ask_name(u, 0); break;
    case A_FSAVE: u->wish = QW_SAVE; break;
    case A_FOPEN: open_list(u, QO_OPEN); break;
    case A_FNEW: if (dirty_song(u)) open_list(u, QO_NEW); else u->wish = QW_NEW; break;
    case A_FDEMO: open_list(u, QO_DEMO); break;
    case A_FMOUT: u->wish = QW_MIDOUT; break;
    case A_FMIN: open_list(u, QO_MID); break;
    case A_FWAV: u->wish = QW_WAVOUT; break;
    case A_FQUIT: if (dirty_song(u)) open_list(u, QO_QUIT); else u->wish = QW_QUIT; break;
    case A_CLOSE: u->over = QO_NONE; break;
    default: break;
    }
}
static void pick(qui *u, int i)
{
    const int over = u->over, here = clip_at(u, u->sc, u->tr);
    dw_clip  *c = clip_(u);
    int       id[48], k = 0;
    u->over = QO_NONE; u->marked = 0;
    switch (over) {
    case QO_PRESET:
        if (i >= presets(u, i, &k)) { open_list(u, QO_INST); break; }
        EDIT(dw_preset_put(u->s, u->tr, k, u->en));
        break;
    case QO_KIND:
        if (trk(u)->kind == i) break;
        if ((trk(u)->kind == DK_AUDIO) != (i == DK_AUDIO)) { /* the clips of one mean nothing to the other */
            lock(u, 1); for (int q = 0; q < u->s->nsc; q++) dw_clip_kill(u->s, q, u->tr); lock(u, 0);
            u->un->n = u->un->at = 0;
        }
        (void)dw_send(u->d, 0, DC_CUT, 0, 0, 0);
        EDIT(dw_track_init(u->s, u->tr, i));
        for (k = 0; k < dw_npresets && dw_presets[k].kind != i; k++) { }
        if (k < dw_npresets) EDIT(dw_preset_put(u->s, u->tr, k, u->en));
        u->group = 0;
        break;
    case QO_VALUE: kset(u, u->lk, i); break;
    case QO_LANE: (void)lanes_n(u, id); if (c) { mark(u, here); int l; EDIT(l = dw_lane_of(c, id[i], 1)); if (l < 0) qui_say(u, "в клипе уже четыре ручки", "the clip has four knobs already"); else u->lk = id[i]; } break;
    case QO_CLIP: {
        if (!c) break;
        const int q = trk(u)->kind == DK_AUDIO ? i + 6 : i, bar = dw_bar(u->s), g = k_grid[u->grid] > 1 ? k_grid[u->grid] : DW_STEP;
        mark(u, here);
        lock(u, 1);
        if (q < 2) dw_quantize(c, g, q ? 50 : 100);
        else if (q < 6) dw_transpose(c, q == 2 ? 12 : q == 3 ? -12 : q == 4 ? 1 : -1);
        else if (q == 6 && c->len * 2 <= DW_MAXLEN) dw_clip_len(c, c->len * 2);
        else if (q == 7 && c->len + bar <= DW_MAXLEN) dw_clip_len(c, c->len + bar);
        else if (q == 8 && c->len > bar) dw_clip_len(c, c->len - bar);
        else if (q == 9) c->n = 0;
        lock(u, 0);
        u->rev++;
        break;
    }
    case QO_OPEN: u->wish = QW_OPEN; u->arg = i; break;
    case QO_MID: u->wish = QW_MIDIN; u->arg = i; break;
    case QO_WAV: u->wish = QW_WAV; u->arg = i; break;
    case QO_INST: u->wish = QW_INST; u->arg = i; break;
    case QO_OUT: u->wish = QW_OUT; u->arg = i; break;
    case QO_DEMO: u->wish = QW_DEMO; u->arg = i; break;
    case QO_QUIT: u->wish = i ? QW_QUIT : QW_SAVE; u->arg = i ? 0 : QW_QUIT; break;
    case QO_NEW: u->wish = i ? QW_NEW : QW_SAVE; u->arg = i ? 0 : QW_NEW; break;
    default: break;
    }
}

static int snap(const qui *u, int t) { const int g = k_grid[u->grid]; return t < 0 ? 0 : t / g * g; }
static const q_item *hit(const qui *u, int x, int y)
{
    for (int i = u->n - 1; i >= 0; i--) if (u->it[i].kind != I_HEAD && u->it[i].kind != I_SAY && inside(u->it[i].r, x, y)) return &u->it[i];
    return NULL;
}
static int row_at(const qui *u, int y) /* the key of the row there, -1 none */
{
    for (int i = 0; i < u->n; i++) if (u->it[i].kind == I_ROW && y >= u->it[i].r.y && y < u->it[i].r.y + u->it[i].r.h) return row_key(u, u->it[i].id);
    return -1;
}
static void lane_draw(qui *u, int x0, int x1, int y) /* every step between two places of the finger */
{
    dw_clip *c = clip_(u);
    if (!c || u->lk == DW_NONE) return;
    for (int i = 0; i < u->n; i++) if (u->it[i].kind == I_LANE) {
        const q_rect r = u->it[i].r;
        const int    v = lim((r.y + r.h - 2 - y) * 127 / (r.h - 3), 0, 127);
        int          a = tick_of(u, x0) / DW_STEP, b = tick_of(u, x1) / DW_STEP;
        if (a > b) { const int t = a; a = b; b = t; }
        mark(u, clip_at(u, u->sc, u->tr));
        lock(u, 1);
        const int l = dw_lane_of(c, u->lk, 1);
        for (int k = lim(a, 0, DW_STEPS - 1); l >= 0 && k <= b && k * DW_STEP < c->len; k++) dw_lane_set(c, l, k, v);
        lock(u, 0);
        u->rev++;
    }
}
static void draw_at(qui *u, int k, int x, int y) /* the finger k comes down among the notes */
{
    dw_clip *c = clip_(u);
    const int key = row_at(u, y), t = tick_of(u, x), here = clip_at(u, u->sc, u->tr), drums = qui_drums(u, u->tr);
    if (!c || key < 0 || t < 0 || t >= c->len) return;
    int n = dw_note_find(c, t, key);
    u->f[k].how = 0; u->f[k].id = (int16_t)n; u->f[k].key = -1;
    if (u->tool == 1) { /* loudness: up and down */
        if (n < 0) { int d = 1 << 20; for (int i = 0; i < c->n; i++) if (c->note[i].key == key) { const int e = c->note[i].at > t ? c->note[i].at - t : t - c->note[i].at; if (e < d) { d = e; n = i; } } if (d > DW_STEP * 2) n = -1; }
        if (n >= 0) { u->f[k].how = 4; u->f[k].id = (int16_t)n; u->f[k].v0 = c->note[n].vel & 127; press(u, key, u->f[k].v0); u->f[k].key = key; }
        return;
    }
    if (n >= 0) {
        const int x1 = x_of(u, c->note[n].at + c->note[n].len), w = x1 - x_of(u, c->note[n].at);
        u->f[k].how = !drums && w >= 18 && x > x1 - (w / 3 < 14 ? w / 3 : 14) ? 2 : 1; /* its end, or all of it */
        u->f[k].v0 = c->note[n].at; u->f[k].v1 = c->note[n].len;
        press(u, key, c->note[n].vel & 127); u->f[k].key = key;
        return;
    }
    mark(u, here);
    const int at = snap(u, t), len = drums ? DW_STEP : u->len;
    EDIT(n = dw_note_add(u->s, c, at, at + len > c->len ? c->len - at : len, key, 100));
    if (n < 0) { qui_say(u, "в клипе больше нет места", "the clip is full"); return; }
    u->f[k].how = drums ? 5 : 3; u->f[k].id = (int16_t)n; u->f[k].v0 = at; u->f[k].v1 = len;
    press(u, key, 100); u->f[k].key = key;
}
void qui_down(qui *u, int k, int x, int y)
{
    if (k < 0 || k >= Q_FINGERS) return;
    if (u->f[k].on) qui_up(u, k);
    look(u); /* where things are by now, painted or not: the touch before may have changed the page */
    const q_item *i = hit(u, x, y);
    memset(&u->f[k], 0, sizeof u->f[k]);
    u->f[k].key = -1;
    if (!i) return;
    int others = 0;
    for (int q = 0; q < Q_FINGERS; q++) others |= u->f[q].on && u->f[q].kind != I_PIANO && u->f[q].kind != I_PAD;
    if (!others) u->marked = 0;
    u->f[k].on = 1; u->f[k].kind = i->kind; u->f[k].id = i->id; u->f[k].at = u->ms;
    u->f[k].x0 = u->f[k].x = (int16_t)x; u->f[k].y0 = u->f[k].y = (int16_t)y;
    switch (i->kind) {
    case I_KNOB: u->f[k].v0 = kget(u, i->id); break;
    case I_STRIP: choose_track(u, i->id); if (strip_has(u, i->id)) u->f[k].v0 = trk(u)->p[strip_id(u)]; break;
    case I_PIANO: u->f[k].key = piano_key(u, i, x, y); press(u, u->f[k].key, lim(60 + (y - i->r.y) * 67 / i->r.h, 1, 127)); break;
    case I_PAD: u->f[k].key = k_drum[i->id].key; press(u, u->f[k].key, 110); break;
    case I_KEYNAME: u->f[k].key = row_key(u, i->id); u->f[k].v0 = u->top; if (u->f[k].key >= 0) press(u, u->f[k].key, 100); break;
    case I_ROW: draw_at(u, k, x, y); break;
    case I_RULER: case I_AUDIO: u->f[k].v0 = u->left; break;
    case I_LANE: lane_draw(u, x, x, y); break;
    case I_REGION: { const dw_region *g = &clip_(u)->reg[i->id]; u->reg = i->id; u->f[k].how = x > i->r.x + i->r.w - 16 ? 2 : 1; u->f[k].v0 = g->at; u->f[k].v1 = tick_of(u, i->r.x + i->r.w + 1) - g->at; break; }
    case I_LINE: case I_COVER: u->f[k].v0 = u->lfrom; break;
    case I_CELL: case I_SCENE: u->f[k].v0 = u->from; break;
    default: break;
    }
}
void qui_move(qui *u, int k, int x, int y)
{
    if (k < 0 || k >= Q_FINGERS || !u->f[k].on) return;
    const int dx = x - u->f[k].x0, dy = y - u->f[k].y0, wx = u->f[k].x;
    u->f[k].x = (int16_t)x; u->f[k].y = (int16_t)y;
    if (!u->f[k].moved && dx * dx + dy * dy < 25) return;
    const int first = !u->f[k].moved;
    u->f[k].moved = 1;
    dw_clip *c = clip_(u);
    switch (u->f[k].kind) {
    case I_KNOB: {
        const dw_pinfo *p = info(u, u->f[k].id);
        if (!p) break;
        const int most = p->max, far = most < 20 ? most * 14 : 150; /* up or to the right is more */
        kset(u, u->f[k].id, lim((u->f[k].v0 > most ? 0 : u->f[k].v0) + (dx - dy) * most / (far ? far : 1), 0, most));
        break;
    }
    case I_STRIP: if (u->tr == u->f[k].id && strip_has(u, u->tr)) { int v = lim(u->f[k].v0 - dy * 127 / (u->h - TOP(u) - FOOT(u) - 100), 0, 127); if (u->mix == 1 && v > 60 && v < 68) v = 64; kset(u, strip_id(u), v); } break;
    case I_PIANO: for (int i = 0; i < u->n; i++) if (u->it[i].kind == I_PIANO) { const int key = piano_key(u, &u->it[i], x, y); if (key != u->f[k].key) { press(u, u->f[k].key, 0); u->f[k].key = key; press(u, key, 100); } } break;
    case I_KEYNAME:
        if (first && u->f[k].key >= 0) { press(u, u->f[k].key, 0); u->f[k].key = -1; }
        u->top = lim(u->f[k].v0 + dy / rowh(u), 0, 127);
        break;
    case I_RULER: case I_AUDIO: u->left = lim((u->f[k].v0 - dx * DW_STEP / stepw(u)) / DW_STEP * DW_STEP, 0, c && c->len > DW_PPQ ? c->len - DW_PPQ : 0); break;
    case I_LANE: lane_draw(u, wx, x, y); break;
    case I_ROW: {
        if (!c) break;
        const int n = u->f[k].id, here = clip_at(u, u->sc, u->tr), g = k_grid[u->grid], t = tick_of(u, x);
        if (u->f[k].how == 5) { /* drums: one after another along the row */
            const int at = snap(u, t);
            if (at != u->f[k].v0 && at < c->len && u->f[k].key >= 0 && dw_note_find(c, at, u->f[k].key) < 0) { EDIT((void)dw_note_add(u->s, c, at, DW_STEP, u->f[k].key, 100)); }
            u->f[k].v0 = at;
            break;
        }
        if (n < 0 || n >= c->n) break;
        const int d = (x - u->f[k].x0) * DW_STEP / stepw(u);
        if (u->f[k].how == 1) {
            const int key = row_at(u, y), at = lim((u->f[k].v0 + d + g / 2) / g * g, 0, c->len - 1), to = key < 0 ? c->note[n].key : key;
            if (at == c->note[n].at && to == c->note[n].key) break;
            mark(u, here);
            int m;
            EDIT(m = dw_note_move(c, n, at, to));
            u->f[k].id = (int16_t)m;
            if (to != u->f[k].key) { press(u, u->f[k].key, 0); u->f[k].key = to; press(u, to, 100); }
        } else if (u->f[k].how == 2 || u->f[k].how == 3) {
            const int len = lim((u->f[k].v1 + d + g / 2) / g * g, g > 1 ? g : 4, c->len - c->note[n].at);
            if (len == c->note[n].len) break;
            mark(u, here);
            EDIT(c->note[n].len = (uint16_t)len);
            u->len = len;
        } else if (u->f[k].how == 4) {
            mark(u, here);
            EDIT(c->note[n].vel = (uint8_t)lim(u->f[k].v0 - dy, 1, 127));
        }
        break;
    }
    case I_REGION: {
        if (!c || u->f[k].id >= c->nreg) break;
        dw_region *q = &c->reg[u->f[k].id];
        const int  g = k_grid[u->grid] > 1 ? k_grid[u->grid] : 1, d = dx * DW_STEP / stepw(u), here = clip_at(u, u->sc, u->tr);
        const int  lo = u->f[k].id ? c->reg[u->f[k].id - 1].at + DW_STEP : 0, hi = u->f[k].id + 1 < c->nreg ? c->reg[u->f[k].id + 1].at - DW_STEP : c->len - DW_STEP; /* they stay in order */
        mark(u, here);
        if (u->f[k].how == 1) EDIT(q->at = (uint16_t)lim((u->f[k].v0 + d + g / 2) / g * g, lo, hi < lo ? lo : hi));
        else EDIT(q->len = (uint16_t)lim((u->f[k].v1 + d + g / 2) / g * g, DW_STEP, c->len - q->at));
        break;
    }
    case I_LINE: case I_COVER: u->lfrom = lim(u->f[k].v0 - dy / (u->h >= 400 ? 36 : 30), 0, u->lmax); break;
    case I_CELL: case I_SCENE: u->from = u->f[k].v0 - dy / 27; break;
    default: break;
    }
}
void qui_up(qui *u, int k)
{
    if (k < 0 || k >= Q_FINGERS || !u->f[k].on) return;
    const int kind = u->f[k].kind, id = u->f[k].id, moved = u->f[k].moved, twice = u->lasttap == kind * 1000 + id && u->ms - u->lastat < 450;
    const uint32_t held_ = u->ms - u->f[k].at;
    u->f[k].on = 0;
    if (u->f[k].key >= 0) press(u, u->f[k].key, 0);
    const q_item *i = hit(u, u->f[k].x, u->f[k].y);
    const int     on = i && i->kind == kind && i->id == id;
    if (kind == I_ROW) {
        dw_clip *c = clip_(u);
        if (!moved && u->f[k].how == 1 && c && id >= 0 && id < c->n && held_ < 600) { mark(u, clip_at(u, u->sc, u->tr)); EDIT(dw_note_del(c, id)); }
        return;
    }
    if (moved && kind != I_BTN && kind != I_TAB && kind != I_KEYB) return;
    if (!on) return;
    u->lasttap = kind * 1000 + id; u->lastat = u->ms;
    switch (kind) {
    case I_BTN: action(u, id); break;
    case I_TAB: if (id == QP_CLIP && u->page != QP_CLIP) show_notes(u); u->page = id; break;
    case I_LINE: pick(u, id); break;
    case I_KEYB: typed(u, id < 39 ? k_keyb[id] : id == 39 ? ' ' : id == 47 ? 8 : 13); break;
    case I_TRACK: if (u->tr == id && u->sel == 2 && u->page == QP_SCENES && twice) u->page = QP_SOUND; choose_track(u, id); u->sel = 2; break;
    case I_CELL: { const int sc = id / DW_TRACKS, t = id % DW_TRACKS, same = u->sel == 0 && u->sc == sc && u->tr == t; u->sc = sc; choose_track(u, t); u->sel = 0; if (same) action(u, clip_(u) ? A_EDIT : A_NEWCLIP); break; }
    case I_SCENE: u->sc = id; u->sel = 1; if (u->d->playing) (void)dw_send(u->d, 0, DC_SCENE, id, 0, 0); else if (twice) play(u, 1); break;
    case I_KNOB: { const dw_pinfo *p = info(u, id); if (id == K_TEMPO) { u->page = QP_FILE; break; } if (p && p->list && p->list[0]) { if (p->max == 1) kset(u, id, !kget(u, id)); else { u->lk = id; open_list(u, QO_VALUE); } } else if (twice && p && id < K_TEMPO) kset(u, id, p->def); break; }
    default: break;
    }
}

/* ---- keys ----------------------------------------------------------------------------- */

static int key_note(const qui *u, int code) /* two rows of the keyboard are two octaves */
{
    static const uint8_t lo[] = { AG_KEY_Z, AG_KEY_S, AG_KEY_X, AG_KEY_D, AG_KEY_C, AG_KEY_V, AG_KEY_G, AG_KEY_B, AG_KEY_H, AG_KEY_N, AG_KEY_J, AG_KEY_M, AG_KEY_COMMA, AG_KEY_L, AG_KEY_PERIOD };
    static const uint8_t hi[] = { AG_KEY_Q, AG_KEY_2, AG_KEY_W, AG_KEY_3, AG_KEY_E, AG_KEY_R, AG_KEY_5, AG_KEY_T, AG_KEY_6, AG_KEY_Y, AG_KEY_7, AG_KEY_U, AG_KEY_I, AG_KEY_9, AG_KEY_O, AG_KEY_0, AG_KEY_P };
    int n = -1;
    for (unsigned i = 0; i < sizeof lo; i++) if (lo[i] == code) n = (int)i;
    for (unsigned i = 0; i < sizeof hi; i++) if (hi[i] == code) n = 12 + (int)i;
    if (n < 0) return -1;
    if (qui_drums(u, u->tr)) return n < NDRUM ? k_drum[n].key : -1;
    n += u->oct * 12;
    return n < 128 ? n : -1;
}
int qui_key(qui *u, int code, int ch, int ctrl, int repeat)
{
    code &= 255;
    if (u->over == QO_NAME) {
        if (code == AG_KEY_ESC) u->over = QO_NONE;
        else if (code == AG_KEY_ENTER || code == AG_KEY_KP_ENTER) typed(u, 13);
        else if (code == AG_KEY_BACKSPACE) typed(u, 8);
        else if ((ch >= '0' && ch <= '9') || ((ch | 32) >= 'a' && (ch | 32) <= 'z') || ch == '-' || ch == '_' || ch == ' ' || ch == '.') typed(u, ch);
        return 0;
    }
    if (ctrl) {
        if (repeat) return 0;
        if (code == AG_KEY_Z) action(u, A_UNDO); else if (code == AG_KEY_Y) action(u, A_REDO); else if (code == AG_KEY_S) action(u, A_FSAVE); else if (code == AG_KEY_O) action(u, A_FOPEN);
        else if (code == AG_KEY_C && clip_(u)) action(u, A_COPY); else if (code == AG_KEY_V) action(u, A_PASTE);
        return 0;
    }
    if (code == AG_KEY_ESC) { if (u->over) u->over = QO_NONE; else action(u, A_FQUIT); return 0; }
    if (u->over) { if (code == AG_KEY_DOWN) u->lfrom++; else if (code == AG_KEY_UP && u->lfrom) u->lfrom--; return 0; }
    const int n = key_note(u, code);
    if (n >= 0) { if (!repeat && !u->kbd[code]) { u->kbd[code] = (uint8_t)(n + 1); press(u, n, 100); } return 0; }
    if (code >= AG_KEY_F1 && code < AG_KEY_F1 + QP_N) { if (code == AG_KEY_F2) show_notes(u); u->page = code - AG_KEY_F1; return 0; }
    const int clip = u->page == QP_CLIP;
    switch (code) {
    case AG_KEY_SPACE: if (!repeat) action(u, A_PLAY); break;
    case AG_KEY_F9: if (!repeat) action(u, A_REC); break;
    case AG_KEY_TAB: if (!repeat) action(u, A_MODE); break;
    case AG_KEY_MINUS: action(u, A_ODN); break;
    case AG_KEY_EQUAL: action(u, A_OUP); break;
    case AG_KEY_LEFT: if (clip) u->left = lim(u->left - DW_PPQ, 0, DW_MAXLEN); else { choose_track(u, lim(u->tr - 1, 0, u->s->ntr - 1)); u->sel = 0; } break;
    case AG_KEY_RIGHT: if (clip) { const dw_clip *c = clip_(u); if (c && u->left + DW_PPQ < c->len) u->left += DW_PPQ; } else { choose_track(u, lim(u->tr + 1, 0, u->s->ntr - 1)); u->sel = 0; } break;
    case AG_KEY_UP: if (clip) u->top++; else { u->sc = lim(u->sc - 1, 0, u->s->nsc - 1); u->sel = 0; if (u->sc < u->from) u->from = u->sc; } break;
    case AG_KEY_DOWN: if (clip) u->top--; else { u->sc = lim(u->sc + 1, 0, u->s->nsc - 1); u->sel = 0; if (u->sc > u->from + 4) u->from = u->sc - 4; } break;
    case AG_KEY_ENTER: if (!repeat && u->page == QP_SCENES) action(u, clip_(u) ? A_EDIT : A_NEWCLIP); break;
    case AG_KEY_DELETE: if (!repeat && u->page == QP_SCENES) action(u, A_DEL); break;
    default: break;
    }
    return 0;
}
void qui_keyup(qui *u, int code)
{
    code &= 255;
    if (u->kbd[code]) { press(u, u->kbd[code] - 1, 0); u->kbd[code] = 0; }
}

/* ---- the rest ---------------------------------------------------------------------------- */

void qui_say(qui *u, const char *ru, const char *en)
{
    const char *t = L(ru, en);
    size_t      n = 0;
    while (t[n] && n + 1 < sizeof u->said) { u->said[n] = t[n]; n++; }
    u->said[n] = 0;
    u->say = u->said; u->sayto = u->ms + 2500;
}
void qui_tick(qui *u, uint32_t ms)
{
    u->ms = ms;
    if (u->say && (int32_t)(ms - u->sayto) > 0) u->say = NULL;
    if (ms - u->slow < 80) return;
    u->slow = ms;
    for (int i = 0; i < DW_TRACKS + 2; i++) { /* a place on the meter: 48 dB of it */
        float p = i < DW_TRACKS ? u->d->t[i].peak : u->d->peak[i - DW_TRACKS], m = 0;
        for (float f = 1; m < 1 && p < f; f *= .7079458f) m += 1.0f / 16;
        m = 1 - m;
        u->meter[i] = m < 0 ? 0 : m;
    }
}
void qui_opened(qui *u)
{
    u->un->n = u->un->at = 0;
    u->sc = u->from = 0; u->tr = -1; choose_track(u, 0);
    u->sel = 0; u->cut[0] = -1; u->over = QO_NONE; u->reg = 0;
    u->kept = u->rev;
    u->sumrev = u->rev - 1;
    qui_all(u);
}
void qui_init(qui *u, dw *d, dw_undo *un, int w, int h)
{
    memset(u, 0, sizeof *u);
    u->d = d; u->s = d->s; u->un = un; u->w = w; u->h = h;
    u->grid = 3; u->len = DW_STEP; u->zoom = 2; u->top = 71; u->oct = 4; u->lk = DW_NONE; u->song = 1; u->cut[0] = -1;
    qui_opened(u);
}
