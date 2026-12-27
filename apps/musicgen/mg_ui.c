/* MUSICGEN - the screen.  See mg_ui.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0 */
#include "mg_ui.h"

#include <argon/keys.h>

#include "mg_font.h"

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
#define BG RGB(14, 15, 20)
#define PANEL RGB(34, 36, 46)
#define EDGE RGB(62, 65, 82)
#define TEXT RGB(236, 234, 226)
#define DIM RGB(150, 152, 164)

static const uint16_t k_accent[MG_NSTYLES] = { RGB(232, 150, 52), RGB(176, 220, 40), RGB(255, 70, 170), RGB(80, 170, 255), RGB(236, 128, 96) };
#define ACC (k_accent[u->p->set.style])
#define L(ru, enn) (u->en ? (enn) : (ru))

/* ---- drawing into one band ----------------------------------------------- */

typedef struct { uint16_t *px; mg_rect r; } band;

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
static void box(const band *b, int x, int y, int w, int h, uint16_t c) /* rounded corners */
{
    static const uint8_t in[4] = { 4, 2, 1, 1 };
    if (h < 10 || w < 10) { fill(b, x, y, w, h, c); return; }
    for (int i = 0; i < 4; i++) { fill(b, x + in[i], y + i, w - 2 * in[i], 1, c); fill(b, x + in[i], y + h - 1 - i, w - 2 * in[i], 1, c); }
    fill(b, x, y + 4, w, h - 8, c);
}
static void frame(const band *b, int x, int y, int w, int h, uint16_t line, uint16_t in, int t)
{
    box(b, x, y, w, h, line);
    box(b, x + t, y + t, w - 2 * t, h - 2 * t, in);
}
static void disc(const band *b, int cx, int cy, int r, uint16_t c)
{
    for (int j = -r; j <= r; j++) {
        int i = 0;
        while ((i + 1) * (i + 1) + j * j <= r * r + r / 2) i++;
        fill(b, cx - i, cy + j, 2 * i + 1, 1, c);
    }
}
static uint16_t blend(uint16_t a, uint16_t b, int t) /* t 0..15 towards b */
{
    const int r = (a >> 11) + (((b >> 11) - (a >> 11)) * t) / 15;
    const int g = (a >> 5 & 63) + (((b >> 5 & 63) - (a >> 5 & 63)) * t) / 15;
    const int l = (a & 31) + (((b & 31) - (a & 31)) * t) / 15;
    return (uint16_t)(r << 11 | g << 5 | l);
}
static const mg_glyph *glyph(const mg_font *f, const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    int cp = *p++;
    if (cp >= 0xE0) { cp = (cp & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (cp >= 0xC0) cp = (cp & 31) << 6 | (*p++ & 63);
    *s = (const char *)p;
    int lo = 0, hi = f->n - 1;
#define CP(i) (mg_far((const uint8_t *)&f->tab[i]) | mg_far((const uint8_t *)&f->tab[i] + 1) << 8)
    while (lo < hi) { const int m = (lo + hi) / 2; if (CP(m) < cp) lo = m + 1; else hi = m; }
    static mg_glyph out; /* one is looked at at a time */
    const uint8_t  *from = (const uint8_t *)&f->tab[CP(lo) == cp ? lo : 0];
    for (unsigned i = 0; i < sizeof out; i++) ((uint8_t *)&out)[i] = (uint8_t)mg_far(from + i);
    return &out;
}
static int width(const mg_font *f, const char *s)
{
    int w = 0;
    while (*s) w += glyph(f, &s)->adv;
    return w;
}
static int text(const band *b, const mg_font *f, int x, int y, const char *s, uint16_t c)
{
    if (y >= b->r.y + b->r.h || y + f->height <= b->r.y) return x;
    while (*s) {
        const mg_glyph *g = glyph(f, &s);
        const uint8_t  *q = f->bits + g->off;
        const int       st = (g->w + 1) / 2;
        for (int j = 0; j < g->h; j++, q += st) {
            const int yy = y + g->y + j - b->r.y;
            if (yy < 0 || yy >= b->r.h) continue;
            for (int i = 0; i < g->w; i++) {
                const int xx = x + g->x + i - b->r.x, t = mg_far(q + (i >> 1)) >> (i & 1 ? 4 : 0) & 15;
                if (t && xx >= 0 && xx < b->r.w) { uint16_t *o = &b->px[yy * b->r.w + xx]; *o = blend(*o, c, t); }
            }
        }
        x += g->adv;
    }
    return x;
}
static void center(const band *b, const mg_font *f, int x, int y, int w, const char *s, uint16_t c)
{
    text(b, f, x + (w - width(f, s)) / 2, y, s, c);
}
/* a label in a box: one line, or two broken at a space */
static void label(const band *b, const mg_font *f, int x, int y, int w, int h, const char *s, uint16_t c)
{
    char l[40];
    int  n = 0, cut = -1;
    if (width(f, s) > w - 6) for (int i = 0; s[i]; i++) if (s[i] == ' ') cut = i;
    if (cut < 0 || cut > 38) { center(b, f, x, y + (h - f->height) / 2, w, s, c); return; }
    for (; n < cut; n++) l[n] = s[n];
    l[n] = 0;
    const int lh = f->height - 3;
    center(b, f, x, y + h / 2 - lh, w, l, c);
    center(b, f, x, y + h / 2 - 1, w, s + cut + 1, c);
}

static char *num(char *o, int v, int sign)
{
    char t[8];
    int  n = 0;
    if (v < 0) { *o++ = '-'; v = -v; } else if (sign && v) *o++ = '+';
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *o++ = t[--n];
    *o = 0;
    return o;
}
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }

/* ---- where things are ---------------------------------------------------- */

static const mg_rect k_head = { 0, 0, 320, 28 }, k_pad = { 6, 32, 150, 150 }, k_sl = { 164, 32, 44, 150 }, k_info = { 216, 32, 98, 78 }, k_met = { 216, 114, 98, 68 };
#define BTN_Y 188
#define BTN_H 48
static mg_rect btn(int i) { return (mg_rect){ (int16_t)(6 + i * 78), BTN_Y, 74, BTN_H }; }
static mg_rect style_r(int i) { return (mg_rect){ 6, (int16_t)(34 + i * 41), 130, 37 }; }
static mg_rect sub_r(int i) { return (mg_rect){ (int16_t)(144 + i % 2 * 87), (int16_t)(34 + i / 2 * 51), 83, 47 }; }
static mg_rect part_r(int i) { return (mg_rect){ (int16_t)(6 + i % 3 * 104), (int16_t)(34 + i / 3 * 41), 100, 37 }; }
#define NMORE 8
#define GAIN_MIN -18 /* dB */
#define GAIN_MAX 12
static mg_rect more_r(int i, int plus) { return (mg_rect){ (int16_t)(plus ? 268 : 216), (int16_t)(31 + i * 26), 48, 24 }; }
/* the number: 1 to 9, then rub out, 0, done */
static mg_rect key_r(int i) { return (mg_rect){ (int16_t)(134 + i % 3 * 61), (int16_t)(34 + i / 3 * 51), 58, 47 }; }
static const mg_rect k_seed = { 222, 0, 98, 28 };
static const mg_rect k_back = { 0, 0, 84, 30 }, k_solo = { 216, 2, 98, 28 };

static int in(mg_rect r, int x, int y, int slop)
{
    return x >= r.x - slop && x < r.x + r.w + slop && y >= r.y - slop && y < r.y + r.h + slop;
}
static void mark(mg_ui *u, mg_rect r)
{
    for (int i = 0; i < u->nd; i++) {
        const mg_rect q = u->dirty[i];
        if (r.x >= q.x && r.y >= q.y && r.x + r.w <= q.x + q.w && r.y + r.h <= q.y + q.h) return;
    }
    if (u->nd == 12) { mg_ui_all(u); return; }
    u->dirty[u->nd++] = r;
}
void mg_ui_all(mg_ui *u) { u->nd = 1; u->dirty[0] = (mg_rect){ 0, 0, MG_W, MG_H }; }
int mg_ui_take(mg_ui *u, mg_rect *r)
{
    if (!u->nd) return 0;
    *r = u->dirty[0];
    u->nd--;
    for (int i = 0; i < u->nd; i++) u->dirty[i] = u->dirty[i + 1];
    return 1;
}
static void go(mg_ui *u, int page) { u->page = page; u->cursor = 0; u->drag = 0; mg_ui_all(u); }

void mg_ui_init(mg_ui *u, mg_player *p, uint32_t rnd)
{
    uint8_t *z = (uint8_t *)u;
    for (size_t i = 0; i < sizeof *u; i++) z[i] = 0;
    u->p = p; u->rnd = rnd | 1; u->shownbar = -1;
    mg_ui_all(u);
}

/* ---- painting ------------------------------------------------------------ */

static void button(const mg_ui *u, const band *b, mg_rect r, const char *s, int on, int cur, const mg_font *f)
{
    frame(b, r.x, r.y, r.w, r.h, cur && u->keys ? TEXT : on ? ACC : EDGE, on ? blend(PANEL, ACC, 5) : PANEL, cur && u->keys ? 2 : 1);
    if (s) label(b, f, r.x, r.y, r.w, r.h, s, TEXT);
}
static void title(const mg_ui *u, const band *b, const char *s)
{
    fill(b, 0, 0, MG_W, 28, PANEL);
    for (int i = 0; i < 7; i++) { fill(b, 10 + i, 14 - i, 2, 1, ACC); fill(b, 10 + i, 14 + i, 2, 1, ACC); }
    text(b, &mg_font_bold, 26, 3, s, TEXT);
}

static int mixed(const mg_player *p) /* are the parts not as the piece has them */
{
    int m = (p->mutes | p->solo) != 0;
    for (int i = 0; i < p->c->ntr; i++) m |= p->gain[i] != 0;
    return m;
}

static void paint_main(const mg_ui *u, const band *b)
{
    const mg_player *p = u->p;
    const mg_style  *S = &mg_styles[p->set.style];
    char             s[48], *o;
    int              i, x;

    /* which music this is; the whole strip is the way to another */
    fill(b, 0, 0, MG_W, 28, PANEL);
    x = text(b, &mg_font_bold, 8, 3, L(S->ru, S->en), ACC);
    x = text(b, &mg_font_bold, x + 8, 3, L(S->subs_ru[p->set.sub], S->subs_en[p->set.sub]), TEXT);
    for (i = 0; i < 5; i++) fill(b, x + 9 + i, 13 + i, 11 - 2 * i, 1, DIM);
    o = put(s, "\xE2\x84\x96 "); num(o, (int)p->set.seed, 0);
    text(b, &mg_font_small, 312 - width(&mg_font_small, s), 6, s, DIM);

    /* the mood: gloom to light across, calm to dread upwards */
    if (b->r.y + b->r.h > k_pad.y && b->r.y < k_pad.y + k_pad.h && b->r.x < k_pad.x + k_pad.w) {
        for (int y = 0; y < k_pad.h; y++) {
            const int yy = k_pad.y + y - b->r.y;
            if (yy < 0 || yy >= b->r.h) continue;
            for (x = 0; x < k_pad.w; x++) {
                const int xx = k_pad.x + x - b->r.x;
                if (xx < 0 || xx >= b->r.w) continue;
                const int t = (k_pad.h - y) * 255 / k_pad.h, v = x * 255 / k_pad.w, dith = ((x ^ y) & 1) * 3;
                b->px[yy * b->r.w + xx] = RGB(18 + dith + (t * 74 + v * 58) / 255, 22 + dith + (v * 96 * (300 - t) / 300) / 255, 40 + dith + ((255 - t) * 62 + (255 - v) * 22) / 255);
            }
        }
        const int cx = k_pad.x + k_pad.w / 2, cy = k_pad.y + k_pad.h / 2;
        fill(b, k_pad.x, cy, k_pad.w, 1, RGB(74, 78, 96)); fill(b, cx, k_pad.y, 1, k_pad.h, RGB(74, 78, 96));
        center(b, &mg_font_small, k_pad.x, k_pad.y + 2, k_pad.w, L("тревога", "dread"), DIM);
        center(b, &mg_font_small, k_pad.x, k_pad.y + k_pad.h - 18, k_pad.w, L("покой", "calm"), DIM);
        text(b, &mg_font_small, k_pad.x + 5, cy - 17, L("мрак", "gloom"), DIM);
        text(b, &mg_font_small, k_pad.x + k_pad.w - 5 - width(&mg_font_small, L("свет", "light")), cy - 17, L("свет", "light"), DIM);
#define PX(v) (k_pad.x + 8 + (int)(((v) + 1) * .5f * (k_pad.w - 17)))
#define PY(t) (k_pad.y + 8 + (int)((1 - (t)) * (k_pad.h - 17)))
        if (p->moving > 0) disc(b, PX(p->cur[1]), PY(p->cur[2]), 4, blend(BG, ACC, 9));
        disc(b, PX(p->set.valence), PY(p->set.tension), 9, BG);
        disc(b, PX(p->set.valence), PY(p->set.tension), 7, ACC);
    }

    /* the intensity: a column to push up and down */
    frame(b, k_sl.x, k_sl.y, k_sl.w, k_sl.h, u->keys && u->cursor == 9 ? TEXT : EDGE, PANEL, 1);
    const int room = k_sl.h - 8, h = (int)(p->set.intensity * room), hc = (int)(p->cur[0] * room);
    for (i = 0; i < h; i += 4) fill(b, k_sl.x + 4, k_sl.y + k_sl.h - 4 - i - 3, k_sl.w - 8, 3, blend(ACC, RGB(255, 240, 220), i * 8 / room));
    if (p->playing && p->moving > 0) fill(b, k_sl.x + 2, k_sl.y + k_sl.h - 4 - hc, k_sl.w - 4, 2, TEXT);
    o = num(s, (int)(p->set.intensity * 100 + .5f), 0); put(o, "%");
    {
        const int ty = h > 26 ? k_sl.y + k_sl.h - 24 : k_sl.y + k_sl.h - h - 26;
        if (h > 26) box(b, k_sl.x + 3, ty - 1, k_sl.w - 6, 22, BG);
        center(b, &mg_font_bold, k_sl.x, ty, k_sl.w, s, TEXT);
    }
    if (h > room - 20) box(b, k_sl.x + 3, k_sl.y + 3, k_sl.w - 6, 19, BG);
    center(b, &mg_font_small, k_sl.x, k_sl.y + 3, k_sl.w, L("сила", "force"), DIM);

    /* what is being played */
    float          pos = 0;
    const mg_view *v = mg_player_now(p, &pos);
    static const char *const ru[] = { "локрийский", "фригийский", "хиджаз", "гарм. минор", "минор", "дорийский", "миксолид.", "мажор", "лидийский" };
    static const char *const en[] = { "locrian", "phrygian", "hijaz", "harm. minor", "minor", "dorian", "mixolydian", "major", "lydian" };
    static const char *const pc[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    x = k_info.x;
    if (v) {
        text(b, &mg_font_bold, x, k_info.y - 2, L(v->sec->ru, v->sec->en), TEXT);
        o = put(put(s, pc[v->key]), " "); put(o, L(ru[v->mode], en[v->mode]));
        text(b, &mg_font_small, x, k_info.y + 19, s, DIM);
        o = put(put(s, v->chord), "  "); put(num(o, v->bpm, 0), L(" уд/мин", " bpm"));
        text(b, &mg_font_small, x, k_info.y + 36, s, DIM);
        const int left = (int)(v->bar % 4);
        for (i = 0; i < 4; i++) {
            fill(b, x + i * 25, k_info.y + 60, 22, 6, PANEL);
            fill(b, x + i * 25, k_info.y + 60, i < left ? 22 : i == left ? (int)(pos * 22) : 0, 6, ACC);
        }
    } else {
        text(b, &mg_font_bold, x, k_info.y - 2, p->playing ? L("Сочиняю", "Composing") : L("Тишина", "Silence"), DIM);
        if (u->nosound) { text(b, &mg_font_small, x, k_info.y + 19, L("звуковой", "no sound"), RGB(240, 120, 90)); text(b, &mg_font_small, x, k_info.y + 34, L("выход не найден", "output found"), RGB(240, 120, 90)); }
    }
    /* the parts, each a bar of its own */
    fill(b, k_met.x, k_met.y + k_met.h - 1, k_met.w, 1, EDGE);
    const int n = p->c->ntr, bw = n ? k_met.w / n : 10;
    if (p->playing) for (i = 0; i < n; i++) {
        const int off = p->solo ? !(p->solo >> i & 1) : (int)(p->mutes >> i & 1), hh = off ? 2 : (int)(u->meter[i] * (k_met.h - 4)) + 2;
        fill(b, k_met.x + i * bw, k_met.y + k_met.h - 1 - hh, bw - 2, hh, off ? EDGE : ACC);
    }

    /* the buttons */
    mg_rect r = btn(0);
    button(u, b, r, 0, p->playing, u->cursor == 1, 0);
    x = r.x + r.w / 2; i = r.y + 15;
    if (p->playing) fill(b, x - 7, i - 6, 14, 14, TEXT); else for (int j = 0; j < 8; j++) { fill(b, x - 6, i - 7 + j, 2 * j + 1, 1, TEXT); fill(b, x - 6, i + 8 - j, 2 * j + 1, 1, TEXT); }
    center(b, &mg_font_small, r.x, r.y + 28, r.w, p->playing ? L("стоп", "stop") : L("играть", "play"), DIM);
    button(u, b, btn(1), L("Другая пьеса", "New piece"), 0, u->cursor == 2, &mg_font_small);
    button(u, b, btn(2), L("Партии и громкость", "Parts and volumes"), mixed(p), u->cursor == 3, &mg_font_small);
    button(u, b, btn(3), L("Ещё", "More"), 0, u->cursor == 4, &mg_font_small);
}

static void paint_style(const mg_ui *u, const band *b)
{
    const mg_set *t = &u->p->set;
    title(u, b, L("Стиль и место", "Style and place"));
    for (int i = 0; i < MG_NSTYLES; i++) {
        const mg_rect r = style_r(i);
        frame(b, r.x, r.y, r.w, r.h, i == t->style ? k_accent[i] : EDGE, i == t->style ? blend(PANEL, k_accent[i], 5) : PANEL, i == t->style ? 2 : 1);
        fill(b, r.x + 6, r.y + 8, 4, r.h - 16, k_accent[i]);
        text(b, &mg_font_bold, r.x + 18, r.y + 7, L(mg_styles[i].ru, mg_styles[i].en), TEXT);
    }
    for (int i = 0; i < mg_styles[t->style].nsub; i++)
        button(u, b, sub_r(i), L(mg_styles[t->style].subs_ru[i], mg_styles[t->style].subs_en[i]), i == t->sub, 0, &mg_font_small);
}

static void paint_parts(const mg_ui *u, const band *b)
{
    const mg_player *p = u->p;
    title(u, b, L("Партии", "Parts"));
    button(u, b, k_solo, L("только одну", "solo"), u->solo, 0, &mg_font_small);
    center(b, &mg_font_small, 84, 6, 132, L("тяните: громкость", "drag: volume"), DIM);
    for (int i = 0; i < p->c->ntr; i++) {
        const mg_rect r = part_r(i);
        const int     off = p->solo ? !(p->solo >> i & 1) : (int)(p->mutes >> i & 1);
        frame(b, r.x, r.y, r.w, r.h, u->keys && u->cursor == i ? TEXT : off ? EDGE : ACC, off ? BG : PANEL, u->keys && u->cursor == i ? 2 : 1);
        /* the whole tile is a fader */
        const int vx = 3 + (p->gain[i] - GAIN_MIN) * (r.w - 8) / (GAIN_MAX - GAIN_MIN), zx = 3 - GAIN_MIN * (r.w - 8) / (GAIN_MAX - GAIN_MIN);
        if (!off) fill(b, r.x + 2, r.y + 4, vx - 2, r.h - 8, blend(PANEL, ACC, 4));
        fill(b, r.x + zx, r.y + 2, 2, 3, DIM);
        fill(b, r.x + vx - 1, r.y + 1, 4, 5, off ? EDGE : TEXT);
        if (u->drag == 4 && u->part == i) { char s[12]; put(num(s, p->gain[i], 1), L(" дБ", " dB")); center(b, &mg_font_bold, r.x, r.y + 5, r.w, s, TEXT); }
        else label(b, &mg_font_small, r.x, r.y - 2, r.w, r.h - 2, L(p->c->tr[i].ru, p->c->tr[i].en), off ? DIM : TEXT);
        fill(b, r.x + 6, r.y + r.h - 6, r.w - 12, 3, off ? BG : EDGE);
        if (!off && p->playing) fill(b, r.x + 6, r.y + r.h - 6, (int)(u->meter[i] * (r.w - 12)), 3, ACC);
    }
}

static void paint_seed(const mg_ui *u, const band *b)
{
    char s[12];
    title(u, b, L("Номер пьесы", "Piece number"));
    num(s, u->typed ? u->typed : (int)u->p->set.seed, 0);
    frame(b, 6, 34, 120, 47, u->typed ? ACC : EDGE, PANEL, u->typed ? 2 : 1);
    center(b, &mg_font_bold, 6, 46, 120, s, u->typed ? TEXT : DIM);
    text(b, &mg_font_small, 8, 92, L("Тот же номер,", "The same number,"), DIM);
    text(b, &mg_font_small, 8, 109, L("место и сила:", "place and force:"), DIM);
    text(b, &mg_font_small, 8, 126, L("та же музыка", "the same music"), DIM);
    for (int i = 0; i < 12; i++) {
        const mg_rect r = key_r(i);
        num(s, i == 10 ? 0 : i + 1, 0);
        button(u, b, r, i == 9 ? 0 : i == 11 ? L("играть", "play") : s, i == 11 && u->typed, u->cursor == i, i == 11 ? &mg_font_small : &mg_font_bold);
        if (i == 9) { for (int j = 0; j < 7; j++) { fill(b, r.x + 20 + j, r.y + 23 - j, 2, 1, TEXT); fill(b, r.x + 20 + j, r.y + 23 + j, 2, 1, TEXT); } fill(b, r.x + 21, r.y + 22, 18, 2, TEXT); }
    }
}

static const uint8_t k_smooth[6] = { 0, 10, 20, 30, 60, 120 };

static void paint_more(const mg_ui *u, const band *b)
{
    const mg_set *t = &u->p->set;
    static const char *const ru[NMORE] = { "Плавность", "Темп", "Высокие", "Громкость", "Разделы", "Удары вразброс", "Звуки места", "Язык" };
    static const char *const en[NMORE] = { "Smoothness", "Tempo", "Treble", "Volume", "Sections", "Loose hits", "Place sounds", "Language" };
    title(u, b, L("Настройки", "Settings"));
    if (u->load) { char s[24]; put(num(put(s, L("нагрузка ", "load ")), u->load, 0), "%"); text(b, &mg_font_small, 312 - width(&mg_font_small, s), 6, s, DIM); }
    for (int i = 0; i < NMORE; i++) {
        char      s[24];
        const int y = more_r(i, 0).y, two = i < 4, sung = i == 5 && t->style == MG_LOFI, dead = (i == 5 || i == 6) && t->style && !sung, none = (i == 6 && !u->p->bank) || (sung && !u->p->sing);
        if (u->keys && u->cursor == i) fill(b, 2, y + 3, 3, 18, TEXT);
        text(b, &mg_font_small, 10, y + 3, sung ? L("Голос", "Voice") : L(ru[i], en[i]), dead ? EDGE : TEXT);
        s[0] = 0;
        if (i == 0) { if (t->smooth) put(num(s, t->smooth, 0), L(" с", " s")); else put(s, L("сразу", "at once")); }
        if (i == 1) put(num(s, (int)(t->tempo * 100 + .5f), 0), "%");
        if (i == 2) put(num(s, u->treble, 1), L(" дБ", " dB"));
        if (i == 3) put(num(s, u->volume, 1), L(" дБ", " dB"));
        if (two) {
            center(b, &mg_font_small, 130, y + 3, 84, s, ACC);
            for (int k = 0; k < 2; k++) {
                const mg_rect r = more_r(i, k);
                button(u, b, r, 0, 0, 0, 0);
                fill(b, r.x + r.w / 2 - 5, r.y + r.h / 2 - 1, 11, 2, TEXT);
                if (k) fill(b, r.x + r.w / 2 - 1, r.y + r.h / 2 - 6, 2, 11, TEXT);
            }
        } else {
            const int on = i == 4 ? t->arc : i == 5 ? (sung ? t->voice && !none : t->free_hits) : i == 6 ? t->real && !none : 0;
            mg_rect   r = more_r(i, 0);
            r.w = 100;
            button(u, b, r, dead ? L("для «Пустоши»", "Wasteland") : none ? L("нет файла", "no file") : i == 7 ? L("русский", "English") : on ? L(sung ? "включён" : "включены", "on") : L(sung ? "выключен" : "выключены", "off"), on && !dead, 0, &mg_font_small);
        }
    }
}

void mg_ui_band(const mg_ui *u, uint16_t *px, mg_rect r)
{
    const band b = { px, r };
    fill(&b, r.x, r.y, r.w, r.h, BG);
    switch (u->page) {
    case MGP_STYLE: paint_style(u, &b); break;
    case MGP_PARTS: paint_parts(u, &b); break;
    case MGP_MORE: paint_more(u, &b); break;
    case MGP_SEED: paint_seed(u, &b); break;
    default: paint_main(u, &b);
    }
}

/* ---- what a touch or a key does ------------------------------------------ */

static void restart(mg_ui *u) { if (u->p->playing) mg_player_start(u->p); }
static void play(mg_ui *u)
{
    if (u->p->playing) mg_player_stop(u->p); else mg_player_start(u->p);
    mg_ui_all(u);
}
static void another(mg_ui *u)
{
    u->rnd ^= u->rnd << 13; u->rnd ^= u->rnd >> 17; u->rnd ^= u->rnd << 5;
    u->p->set.seed = 1 + u->rnd % 99999;
    if (u->p->playing) restart(u); else mg_player_start(u->p);
    mg_ui_all(u);
}
void mg_ui_style(mg_ui *u, int style) /* a style starts in the mood it is known for */
{
    mg_set *t = &u->p->set;
    t->style = style; t->sub = 0;
    t->intensity = (float)mg_styles[style].intensity; t->valence = (float)mg_styles[style].valence; t->tension = (float)mg_styles[style].tension;
}
static mg_parts *parts_of(mg_ui *u, int style, int sub)
{
    int i = sub;
    while (style-- > 0) i += mg_styles[style].nsub;
    return &u->parts[i < MG_NPLACES ? i : 0];
}
static void parts_out(mg_ui *u) /* of the player, to be found again */
{
    const mg_player *p = u->p;
    mg_parts        *q = parts_of(u, p->set.style, p->set.sub);
    for (int i = 0; i < MG_MAXTR; i++) q->gain[i] = p->gain[i];
    q->mutes = (uint16_t)p->mutes;
}
static void parts_in(mg_ui *u)
{
    mg_player      *p = u->p;
    const mg_parts *q = parts_of(u, p->set.style, p->set.sub);
    for (int i = 0; i < MG_MAXTR; i++) p->gain[i] = q->gain[i];
    p->mutes = q->mutes; p->solo = 0;
}
void mg_ui_go(mg_ui *u, int style, int sub)
{
    parts_out(u);
    if (style != u->p->set.style) mg_ui_style(u, style);
    u->p->set.sub = sub;
    parts_in(u);
}

/* ---- what is kept from one time to the next ------------------------------ */

static uint8_t *w16(uint8_t *q, int x) { q[0] = (uint8_t)x; q[1] = (uint8_t)(x >> 8); return q + 2; }
static int      r16(const uint8_t *q) { return (int16_t)(q[0] | q[1] << 8); }
static int      per(float x) { return (int)(x * 1000 + (x < 0 ? -.5f : .5f)); }
static int      in_(int x, int a, int b) { return x < a ? a : x > b ? b : x; }
#define KEEP_HEAD 34
int mg_ui_save(mg_ui *u, uint8_t *to)
{
    const mg_player *p = u->p;
    const mg_set    *t = &p->set;
    uint8_t         *q = to;
    parts_out(u);
    *q++ = 'M'; *q++ = 'G'; *q++ = 'S'; *q++ = '1';
    q = w16(q, (int)(t->seed & 0xffff)); q = w16(q, (int)(t->seed >> 16));
    q = w16(q, t->style); q = w16(q, t->sub); q = w16(q, per(t->intensity)); q = w16(q, per(t->valence)); q = w16(q, per(t->tension));
    q = w16(q, t->smooth); q = w16(q, per(t->tempo)); q = w16(q, u->treble); q = w16(q, u->volume);
    q = w16(q, (t->arc != 0) | (t->free_hits != 0) << 1 | (t->real != 0) << 2 | (u->en != 0) << 3 | (u->solo != 0) << 4 | (t->voice != 0) << 5);
    q = w16(q, (int)(p->solo & 0xffff)); q = w16(q, 0); q = w16(q, 0);
    for (int i = 0; i < MG_NPLACES; i++) { for (int j = 0; j < MG_MAXTR; j++) *q++ = (uint8_t)u->parts[i].gain[j]; q = w16(q, u->parts[i].mutes); }
    unsigned c = 1;
    for (const uint8_t *r = to; r < q; r++) c = (c * 31 + *r) & 0xffff;
    q = w16(q, (int)c);
    return (int)(q - to);
}
typedef char keep_fits[KEEP_HEAD + MG_NPLACES * (MG_MAXTR + 2) + 2 <= MG_KEEP ? 1 : -1];
int mg_ui_load(mg_ui *u, const uint8_t *q, int size)
{
    mg_player *p = u->p;
    mg_set    *t = &p->set;
    unsigned   c = 1;
    if (size != KEEP_HEAD + MG_NPLACES * (MG_MAXTR + 2) + 2 || q[0] != 'M' || q[1] != 'G' || q[2] != 'S' || q[3] != '1') return 0;
    for (int i = 0; i < size - 2; i++) c = (c * 31 + q[i]) & 0xffff;
    if (c != (unsigned)(q[size - 2] | q[size - 1] << 8)) return 0;
    q += 4;
    t->seed = (uint32_t)in_((int)((uint32_t)(q[0] | q[1] << 8) | (uint32_t)(q[2] | q[3] << 8) << 16), 1, 99999);
    t->style = in_(r16(q + 4), 0, MG_NSTYLES - 1); t->sub = in_(r16(q + 6), 0, mg_styles[t->style].nsub - 1);
    t->intensity = (float)in_(r16(q + 8), 0, 1000) / 1000; t->valence = (float)in_(r16(q + 10), -1000, 1000) / 1000; t->tension = (float)in_(r16(q + 12), 0, 1000) / 1000;
    t->smooth = in_(r16(q + 14), 0, 120); t->tempo = (float)in_(r16(q + 16), 700, 1400) / 1000;
    u->treble = in_(r16(q + 18), -12, 6); u->volume = in_(r16(q + 20), -30, 6);
    const int f = r16(q + 22), solo = r16(q + 24) & 0xffff;
    t->arc = f & 1; t->free_hits = f >> 1 & 1; t->real = f >> 2 & 1; u->en = f >> 3 & 1; u->solo = f >> 4 & 1; t->voice = f >> 5 & 1;
    q += KEEP_HEAD - 4;
    for (int i = 0; i < MG_NPLACES; i++, q += MG_MAXTR + 2) {
        for (int j = 0; j < MG_MAXTR; j++) u->parts[i].gain[j] = (int8_t)in_((int8_t)q[j], GAIN_MIN, GAIN_MAX);
        u->parts[i].mutes = (uint16_t)r16(q + MG_MAXTR);
    }
    parts_in(u);
    p->solo = u->solo ? (uint32_t)solo : 0;
    mg_ui_all(u);
    return 1;
}
static void pick(mg_ui *u, int style, int sub)
{
    const mg_player *p = u->p;
    if (style == p->set.style && sub == p->set.sub) return;
    mg_ui_go(u, style, sub);
    restart(u);
    mg_ui_all(u);
}
static float cl(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static void mood(mg_ui *u, float v, float t)
{
    u->p->set.valence = cl(v, -1, 1); u->p->set.tension = cl(t, 0, 1);
    mark(u, k_pad);
}
static void force(mg_ui *u, float x) { u->p->set.intensity = cl(x, 0, 1); mark(u, k_sl); }
static int leaving(const mg_player *p) { return p->wait || p->fresh || (p->crossing && !p->turned); } /* these parts are on their way out */
static void loud(mg_ui *u, int i, float db)
{
    mg_player *p = u->p;
    if (i < 0 || i >= p->c->ntr || leaving(p)) return;
    const int g = db > -1 && db < 1 ? 0 : (int)cl(db + (db < 0 ? -.5f : .5f), GAIN_MIN, GAIN_MAX);
    if (g != p->gain[i]) { p->gain[i] = (int8_t)g; mg_player_mix(p); }
    mark(u, part_r(i));
}
static void part(mg_ui *u, int i)
{
    mg_player *p = u->p;
    if (i < 0 || i >= p->c->ntr || leaving(p)) return;
    if (u->solo) p->solo = p->solo == 1u << i ? 0 : 1u << i; else p->mutes ^= 1u << i;
    mg_player_mix(p);
    mg_ui_all(u);
}
static void more(mg_ui *u, int i, int d)
{
    mg_set *t = &u->p->set;
    int     k = 0;
    switch (i) {
    case 0:
        while (k < 5 && k_smooth[k] < t->smooth) k++;
        k += d;
        t->smooth = k_smooth[k < 0 ? 0 : k > 5 ? 5 : k];
        break;
    case 1: t->tempo = cl((float)((int)(t->tempo * 20 + .5f) + d) / 20, .7f, 1.4f); break;
    case 2: u->treble = (int)cl((float)(u->treble + 2 * d), -12, 6); mg_synth_treble(u->p->s, (float)u->treble); break;
    case 3: u->volume = (int)cl((float)(u->volume + 2 * d), -30, 6); mg_synth_master(u->p->s, (float)u->volume); break;
    case 4: t->arc = !t->arc; break;
    case 5:
        if (t->style == MG_LOFI && u->p->sing) { t->voice = !t->voice; restart(u); break; }
        if (t->style) return;
        t->free_hits = !t->free_hits; restart(u); break;
    case 6: if (t->style || !u->p->bank) return; t->real = !t->real; restart(u); break;
    default: u->en = !u->en;
    }
    if (i == 7) mg_ui_all(u); else mark(u, (mg_rect){ 0, more_r(i, 0).y, MG_W, 26 });
}

static void type(mg_ui *u, int i) /* a key of the number page */
{
    const int d = i == 10 ? 0 : i + 1;
    if (i == 9) u->typed /= 10;
    else if (i < 11) { if (u->typed < 100000) u->typed = u->typed * 10 + d; }
    else {
        if (u->typed) u->p->set.seed = (uint32_t)u->typed;
        go(u, MGP_MAIN);
        mg_player_restart(u->p); /* a number is asked for to hear that piece, not the way to it */
        return;
    }
    mg_ui_all(u);
}
static void ask_seed(mg_ui *u) { u->typed = 0; go(u, MGP_SEED); u->cursor = 4; }
static void drag(mg_ui *u, int x, int y)
{
    if (u->drag == 1) mood(u, (float)(x - k_pad.x - 8) / (k_pad.w - 17) * 2 - 1, 1 - (float)(y - k_pad.y - 8) / (k_pad.h - 17));
    if (u->drag == 2) force(u, (float)(k_sl.y + k_sl.h - 4 - y) / (k_sl.h - 8));
    if (u->drag == 3 && (x - u->x0 > 6 || x - u->x0 < -6)) { u->drag = 4; u->x0 = x; }
    if (u->drag == 4) loud(u, u->part, (float)u->gain0 + (float)((x - u->x0) * (GAIN_MAX - GAIN_MIN)) / 92);
}
void mg_ui_down(mg_ui *u, int x, int y)
{
    int i;
    if (u->keys) { u->keys = 0; mg_ui_all(u); }
    if (u->page != MGP_MAIN && in(k_back, x, y, 0)) { go(u, MGP_MAIN); return; }
    switch (u->page) {
    case MGP_MAIN:
        if (in(k_seed, x, y, 0)) { ask_seed(u); return; }
        if (in(k_head, x, y, 0)) { go(u, MGP_STYLE); return; }
        u->drag = in(k_pad, x, y, 3) ? 1 : in(k_sl, x, y, 4) ? 2 : 0;
        if (u->drag) { drag(u, x, y); return; }
        for (i = 0; i < 4; i++) if (in(btn(i), x, y, 2)) { if (i == 0) play(u); else if (i == 1) another(u); else go(u, i == 2 ? MGP_PARTS : MGP_MORE); return; }
        break;
    case MGP_STYLE:
        for (i = 0; i < MG_NSTYLES; i++) if (in(style_r(i), x, y, 2)) { pick(u, i, i == u->p->set.style ? u->p->set.sub : 0); return; }
        for (i = 0; i < mg_styles[u->p->set.style].nsub; i++) if (in(sub_r(i), x, y, 2)) { pick(u, u->p->set.style, i); return; }
        break;
    case MGP_PARTS:
        if (in(k_solo, x, y, 2)) { u->solo = !u->solo; if (!u->solo) u->p->solo = 0; mg_player_mix(u->p); mg_ui_all(u); return; }
        for (i = 0; i < u->p->c->ntr; i++) if (in(part_r(i), x, y, 2)) { u->drag = 3; u->part = i; u->x0 = x; u->gain0 = u->p->gain[i]; return; }
        break;
    case MGP_SEED:
        for (i = 0; i < 12; i++) if (in(key_r(i), x, y, 1)) { type(u, i); return; }
        break;
    default:
        for (i = 0; i < NMORE; i++) for (int k = 0; k < 2; k++) if (in(more_r(i, k), x, y, 1)) { more(u, i, k ? 1 : -1); return; }
    }
}
void mg_ui_move(mg_ui *u, int x, int y) { if (u->drag) drag(u, x, y); }
void mg_ui_up(mg_ui *u)
{
    const int d = u->drag;
    u->drag = 0;
    if (d == 3) part(u, u->part); /* touched and let go: on or off */
    if (d == 4) mark(u, part_r(u->part));
}

int mg_ui_key(mg_ui *u, int k, int rep)
{
    mg_set *t = &u->p->set;
    int     n, i;
    if (u->page == MGP_SEED) {
        if (k >= AG_KEY_1 && k <= AG_KEY_0) { if (!rep) type(u, k == AG_KEY_0 ? 10 : k - AG_KEY_1); return 0; }
        if (k == AG_KEY_BACKSPACE) { type(u, 9); return 0; }
        if (k == AG_KEY_ENTER && !rep && (!u->keys || u->typed)) { type(u, 11); return 0; }
    } else if (k == AG_KEY_0 && !rep) { ask_seed(u); return 0; }
    if (k >= AG_KEY_1 && k < AG_KEY_1 + MG_NSTYLES && !rep) { pick(u, k - AG_KEY_1, 0); return 0; }
    if (k == AG_KEY_Q) return 1;
    if (k == AG_KEY_ESC) { if (u->page == MGP_MAIN) return 1; go(u, MGP_MAIN); return 0; }
    if (!rep) switch (k) {
    case AG_KEY_N: another(u); return 0;
    case AG_KEY_S: go(u, u->page == MGP_STYLE ? MGP_MAIN : MGP_STYLE); return 0;
    case AG_KEY_P: go(u, u->page == MGP_PARTS ? MGP_MAIN : MGP_PARTS); return 0;
    case AG_KEY_O: go(u, u->page == MGP_MORE ? MGP_MAIN : MGP_MORE); return 0;
    case AG_KEY_TAB: go(u, (u->page + 1) & 3); return 0;
    case AG_KEY_SPACE: if (u->page != MGP_PARTS) { play(u); return 0; } break;
    default: break;
    }
    if (u->page == MGP_PARTS && (k == AG_KEY_EQUAL || k == AG_KEY_MINUS)) {
        if (!u->keys) { u->keys = 1; mg_ui_all(u); }
        if (u->cursor < u->p->c->ntr) loud(u, u->cursor, (float)(u->p->gain[u->cursor] + (k == AG_KEY_EQUAL ? 1 : -1)));
        return 0;
    }
    if (k == AG_KEY_EQUAL || k == AG_KEY_PAGEUP) { force(u, t->intensity + .05f); return 0; }
    if (k == AG_KEY_MINUS || k == AG_KEY_PAGEDOWN) { force(u, t->intensity - .05f); return 0; }
    const int dx = k == AG_KEY_RIGHT ? 1 : k == AG_KEY_LEFT ? -1 : 0, dy = k == AG_KEY_DOWN ? 1 : k == AG_KEY_UP ? -1 : 0;
    const int ok = (k == AG_KEY_ENTER || k == AG_KEY_SPACE) && !rep;
    if (!dx && !dy && !ok) return 0;
    if (!u->keys) { u->keys = 1; mg_ui_all(u); }
    switch (u->page) {
    case MGP_MAIN:
        if (ok) play(u); else mood(u, t->valence + dx * .1f, t->tension - dy * .05f);
        break;
    case MGP_STYLE:
        n = mg_styles[t->style].nsub;
        if (ok) go(u, MGP_MAIN);
        else if (dy) pick(u, mg_mod(t->style + dy, MG_NSTYLES), 0);
        else pick(u, t->style, mg_mod(t->sub + dx, n));
        break;
    case MGP_PARTS:
        n = u->p->c->ntr;
        if (ok) { part(u, u->cursor); break; }
        i = u->cursor + dx + 3 * dy;
        if (i >= 0 && i < n) u->cursor = i;
        mg_ui_all(u);
        break;
    case MGP_SEED:
        if (ok) { type(u, u->cursor); break; }
        i = u->cursor + dx + 3 * dy;
        if (i >= 0 && i < 12) u->cursor = i;
        mg_ui_all(u);
        break;
    default:
        if (dy) { u->cursor = mg_mod(u->cursor + dy, NMORE); mg_ui_all(u); } else more(u, u->cursor, dx ? dx : 1);
    }
    return 0;
}

void mg_ui_tick(mg_ui *u, uint32_t ms)
{
    mg_player *p = u->p;
    if (ms - u->last < 90) return;
    u->last = ms;
    for (int i = 0; i < p->c->ntr; i++) { /* decibels, with a slow fall */
        const float k = mg_synth_peak(p->s, p->deck * MG_DECK + i), x = k > 1e-4f ? cl((mgf_log2(k) * 6.02f + 48) / 44, 0, 1) : 0;
        u->meter[i] = x > u->meter[i] - .08f ? x : u->meter[i] - .08f;
        if (u->meter[i] < 0) u->meter[i] = 0;
    }
    if (u->shownpiece != p->pieces) { u->shownpiece = p->pieces; mg_ui_all(u); }
    float          pos = 0;
    const mg_view *v = mg_player_now(p, &pos);
    if (u->page == MGP_MAIN) {
        const int bar = v ? v->bar : p->playing ? -2 : -3, q = (int)(pos * 22);
        if (bar != u->shownbar) {
            mark(u, k_info);
            if (p->moving > 0) { mark(u, k_pad); mark(u, k_sl); }
        } else if (q != u->shownpos) mark(u, (mg_rect){ k_info.x, (int16_t)(k_info.y + 60), k_info.w, 6 });
        u->shownbar = bar; u->shownpos = q;
        if (p->playing) mark(u, k_met);
    } else if (u->page == MGP_PARTS && p->playing)
        for (int i = 0; i < p->c->ntr; i += 3) { const mg_rect r = part_r(i); mark(u, (mg_rect){ 0, (int16_t)(r.y + r.h - 6), MG_W, 3 }); }
}
