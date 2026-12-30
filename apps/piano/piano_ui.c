/* PIANO - the screen.  See piano_ui.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "piano_ui.h"

#include <argon/keys.h>

#include "mg_font.h"
#include "wt_math.h"

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
#define BG RGB(18, 15, 14)
#define PANEL RGB(40, 33, 30)
#define EDGE RGB(84, 70, 62)
#define TEXT RGB(240, 234, 226)
#define DIM RGB(168, 154, 142)
#define GOLD RGB(232, 178, 88)
#define GLOW RGB(250, 206, 120)
#define L(ru, enn) (u->en ? (enn) : (ru))
#define SMALL (&mg_font_small)
#define BOLD (&mg_font_bold)
#define R(x, y, w, h) ((pui_rect){ (int16_t)(x), (int16_t)(y), (int16_t)(w), (int16_t)(h) })
#define STRIP_Y 102
#define KEYS_Y 126
#define BLACK_H 66
#define WHITES 14
#define PAD_X 76                               /* the second word of the head */

typedef struct { uint16_t *px; pui_rect r; } band;

/* ---- drawing ------------------------------------------------------------- */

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
    const int r = (a >> 11) + (((b >> 11) - (a >> 11)) * t) / 15;
    const int g = (a >> 5 & 63) + (((b >> 5 & 63) - (a >> 5 & 63)) * t) / 15;
    const int l = (a & 31) + (((b & 31) - (a & 31)) * t) / 15;
    return (uint16_t)(r << 11 | g << 5 | l);
}
static const mg_glyph *glyph(const mg_font *f, const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    int cp = *p++;
    if (cp >= 0xC0 && *p) cp = (cp & 31) << 6 | (*p++ & 63);
    *s = (const char *)p;
    int lo = 0, hi = f->n - 1;
#ifdef MG_SMALL /* the font lies in flash among the code: see mg_far */
#define CP(i) (mg_far((const uint8_t *)&f->tab[i]) | mg_far((const uint8_t *)&f->tab[i] + 1) << 8)
    while (lo < hi) { const int m = (lo + hi) / 2; if (CP(m) < cp) lo = m + 1; else hi = m; }
    static mg_glyph out; /* one is looked at at a time */
    const uint8_t  *from = (const uint8_t *)&f->tab[CP(lo) == cp ? lo : 0];
    for (unsigned i = 0; i < sizeof out; i++) ((uint8_t *)&out)[i] = (uint8_t)mg_far(from + i);
    return &out;
#else
    while (lo < hi) { const int m = (lo + hi) / 2; if (f->tab[m].cp < cp) lo = m + 1; else hi = m; }
    return &f->tab[f->tab[lo].cp == cp ? lo : 0];
#endif
}
static int width(const mg_font *f, const char *s) { int w = 0; while (*s) w += glyph(f, &s)->adv; return w; }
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
static void center(const band *b, const mg_font *f, pui_rect r, int dy, const char *s, uint16_t c) { text(b, f, r.x + (r.w - width(f, s)) / 2, r.y + dy, s, c); }
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
static char *num(char *o, int v)
{
    char t[8];
    int  n = 0;
    if (v < 0) { *o++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *o++ = t[--n];
    *o = 0;
    return o;
}
static int lim(int x, int a, int b) { return x < a ? a : x > b ? b : x; }
static int in(pui_rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static int cull(const band *b, pui_rect r) { return r.x >= b->r.x + b->r.w || r.y >= b->r.y + b->r.h || r.x + r.w <= b->r.x || r.y + r.h <= b->r.y; }

/* ---- the pieces ---------------------------------------------------------- */

enum { S_HEAD, S_KNOB, S_BTN = S_KNOB + PK_N, S_STRIP = S_BTN + 7, S_KEYS, S_END = S_KEYS + WHITES };
enum { B_PEDAL, B_LOW, B_HIGH, B_VOICE, B_DEMO, B_LANG, B_QUIT };

static int slot(const pui *u, int k) { return u->page ? k - PK_PIANO : k < u->knobs ? k : -1; } /* where on the page, or less than 0 */
static pui_rect place(const pui *u, int i)
{
    static const int16_t btn[7][2] = { { 2, 56 }, { 60, 28 }, { 90, 28 }, { 120, 60 }, { 182, 56 }, { 240, 28 }, { 270, 48 } };
    if (i == S_HEAD) return R(0, 0, PUI_W, 22);
    if (i < S_BTN) { const int k = slot(u, i - S_KNOB), n = u->page ? PK_N - PK_PIANO : u->knobs; return k >= 0 && k < n ? R(k * PUI_W / n, 23, (k + 1) * PUI_W / n - k * PUI_W / n, 50) : R(0, 0, 0, 0); }
    if (i < S_STRIP) return R(btn[i - S_BTN][0], 75, btn[i - S_BTN][1], 24);
    if (i == S_STRIP) return R(0, STRIP_Y, PUI_W, 22);
    i -= S_KEYS;
    return R(i * PUI_W / WHITES, KEYS_Y, (i + 1) * PUI_W / WHITES - i * PUI_W / WHITES, PUI_H - KEYS_Y);
}
static const uint8_t k_white[7] = { 0, 2, 4, 5, 7, 9, 11 };
static int white(const pui *u, int i) { return 12 * (u->oct + 1) + i / 7 * 12 + k_white[i % 7]; }
static int lit(const pui *u, int k) { return k >= 0 && k < 128 && ((u->down[k >> 5] | u->wire[k >> 5]) >> (k & 31) & 1); }
static int rings(const pui *u, int k) { k -= 21; return k >= 0 && k < 88 && (u->rings[k >> 5] >> (k & 31) & 1); }
static uint32_t mix(uint32_t h, uint32_t x) { return (h ^ x) * 16777619u; }

static uint32_t looks(const pui *u, int i) /* a number made of all that a piece shows */
{
    uint32_t h = mix(2166136261u, (uint32_t)u->en + 1);
    if (i == S_HEAD) { h = mix(mix(h, (uint32_t)u->notes), (uint32_t)u->load); h = mix(mix(h, (uint32_t)u->midi), (uint32_t)u->page); }
    else if (i < S_BTN) h = mix(mix(mix(h, (uint32_t)u->knob[i - S_KNOB]), u->sel == i - S_KNOB), (uint32_t)u->page);
    else if (i < S_STRIP) { if (i == S_BTN + B_PEDAL) h = mix(mix(h, (uint32_t)u->foot), (uint32_t)u->lift / 5); if (i == S_BTN + B_DEMO) h = mix(h, (uint32_t)u->demo); if (i == S_BTN + B_VOICE) h = mix(h, (uint32_t)u->voice); }
    else if (i == S_STRIP) { for (int k = 0; k < 3; k++) h = mix(h, u->rings[k]); for (int k = 0; k < 4; k++) h = mix(h, u->down[k] | u->wire[k]); h = mix(h, (uint32_t)u->oct); }
    else { const int w = white(u, i - S_KEYS); for (int k = w - 1; k <= w + 1; k++) h = mix(h, (uint32_t)(lit(u, k) * 2 + rings(u, k))); h = mix(h, (uint32_t)u->oct); }
    return h | 1; /* never 0 */
}

static void button(const band *b, pui_rect r, const char *s, int on)
{
    const uint16_t line = on ? GOLD : EDGE, back = on ? blend(PANEL, GOLD, 5) : PANEL;
    fill(b, r.x + 1, r.y, r.w - 2, r.h, line); fill(b, r.x, r.y + 1, r.w, r.h - 2, line);
    fill(b, r.x + 1, r.y + 1, r.w - 2, r.h - 2, back);
    if (s) center(b, SMALL, r, (r.h - 18) / 2, s, on ? TEXT : blend(DIM, TEXT, 9));
}
static void knob(const pui *u, const band *b, int id, pui_rect r)
{
    static const char *const name[PK_N][2] = { { "громкость", "volume" }, { "удар", "touch" }, { "тембр", "tone" }, { "струны", "strings" }, { "комната", "room" },
        { "пэд", "pad" }, { "фильтр", "filter" }, { "атака", "attack" }, { "спад", "release" } };
    const int middle = id == PK_TOUCH || id == PK_TONE, at = u->knob[id] * 250 / 100, lo = middle ? at < 125 ? at : 125 : 0, hi = middle ? at < 125 ? 125 : at : at;
    const int x = r.x + r.w / 2 - 16;
    if (u->sel == id) fill(b, r.x + 2, r.y, r.w - 4, r.h, blend(BG, GOLD, 3));
    for (int j = 0; j < 32; j++) {
        const int yy = r.y + 1 + j - b->r.y;
        if (yy < 0 || yy >= b->r.h) continue;
        for (int i = 0; i < 32; i++) {
            const int xx = x + i - b->r.x, an = u->ka[j][i];
            if (xx < 0 || xx >= b->r.w || !u->kc[j][i] || an == 255) continue;
            uint16_t *o = &b->px[yy * b->r.w + xx];
            *o = blend(*o, an >= lo && an <= hi + 3 ? GOLD : EDGE, u->kc[j][i]);
        }
    }
    char s[8];
    (void)num(s, middle ? u->knob[id] * 2 - 100 : u->knob[id]);
    center(b, SMALL, R(r.x, r.y, r.w, 32), 8, s, TEXT);
    center(b, SMALL, r, 31, name[id][u->en], u->sel == id ? TEXT : DIM);
}
static void paint_key(const pui *u, const band *b, int i)
{
    const pui_rect r = place(u, S_KEYS + i);
    const int      k = white(u, i);
    char           s[8];
    if (k > 108 || k < 21) { fill(b, r.x, r.y, r.w, r.h, BG); return; }
    const uint16_t ivory = RGB(238, 232, 220), c = lit(u, k) ? GLOW : rings(u, k) ? blend(ivory, GOLD, 4) : ivory;
    fill(b, r.x, r.y, r.w, r.h, BG);
    fill(b, r.x, r.y, r.w - 1, r.h - 1, c);
    fill(b, r.x, r.y + r.h - 5, r.w - 1, 4, blend(c, BG, lit(u, k) ? 1 : 4));
    if (i % 7 == 0) { (void)num(put(s, "C"), u->oct + i / 7); center(b, SMALL, R(r.x, r.y, r.w - 1, r.h), r.h - 26, s, RGB(120, 108, 98)); }
}
static void paint_black(const pui *u, const band *b, int i) /* the one between white i and i + 1 */
{
    const int k = white(u, i) + 1, x = (i + 1) * PUI_W / WHITES - 8;
    if (i % 7 == 2 || i % 7 == 6 || k > 108 || k < 21) return;
    const uint16_t c = lit(u, k) ? GLOW : rings(u, k) ? blend(RGB(34, 28, 26), GOLD, 5) : RGB(34, 28, 26);
    fill(b, x, KEYS_Y, 15, BLACK_H, RGB(8, 6, 6));
    fill(b, x + 1, KEYS_Y, 13, BLACK_H - (lit(u, k) ? 3 : 6), c);
    fill(b, x + 3, KEYS_Y, 2, BLACK_H - 12, blend(c, TEXT, 2));
}
static int strip_x(int white_no) { return 4 + white_no * 6; }
static void paint_strip(const pui *u, const band *b)
{
    const pui_rect r = place(u, S_STRIP);
    fill(b, r.x, r.y, r.w, r.h, BG);
    const int from = (u->oct * 7 + 7) - 12; /* white keys from A0 */
    fill(b, strip_x(from < 0 ? 0 : from) - 2, r.y, (from < 0 ? WHITES + from : from + WHITES > 52 ? 52 - from : WHITES) * 6 + 3, r.h, GOLD);
    for (int pass = 0; pass < 2; pass++) for (int k = 21, w = 0; k <= 108; k++) {
        const int n = k % 12, black = n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
        const int on = lit(u, k), so = rings(u, k);
        if (!black && !pass) fill(b, strip_x(w), r.y + 2, 5, r.h - 4, on ? GLOW : so ? blend(RGB(200, 192, 180), GOLD, 9) : RGB(200, 192, 180));
        if (black && pass) fill(b, strip_x(w) - 2, r.y + 2, 3, r.h - 11, on ? GLOW : so ? GOLD : RGB(24, 20, 18));
        w += !black;
    }
}
void pui_band(pui *u, uint16_t *px, pui_rect r)
{
    const band  bb = { px, r }, *b = &bb;
    static const char *const btn[7][2] = { { "педаль", "pedal" }, { 0, 0 }, { 0, 0 }, { "тёплый", "warm" }, { "пример", "demo" }, { "EN", "RU" }, { "выход", "quit" } };
    char        s[40];
    fill(b, r.x, r.y, r.w, r.h, BG);
    for (int i = 0; i < S_END; i++) {
        const pui_rect q = place(u, i);
        if (cull(b, q)) continue;
        if (i == S_HEAD) {
            text(b, BOLD, 6, 1, L("Рояль", "Piano"), u->page ? DIM : GOLD);
            text(b, BOLD, PAD_X, 1, L("Пэд", "Pad"), u->page ? GOLD : DIM);
            fill(b, u->page ? PAD_X : 6, 20, width(BOLD, u->page ? L("Пэд", "Pad") : L("Рояль", "Piano")), 2, GOLD);
            char *o = num(s, u->notes);
            o = put(o, L(" нот  ", " notes  ")); o = num(o, u->load); (void)put(o, "%");
            text(b, SMALL, PUI_W - 6 - width(SMALL, s), 2, s, DIM);
            if (u->midi) text(b, SMALL, 144, 2, "MIDI", DIM);
        } else if (i < S_BTN) knob(u, b, i - S_KNOB, q);
        else if (i < S_STRIP) {
            const int k = i - S_BTN;
            button(b, q, k == B_VOICE && u->voice == 1 ? L("яркий", "bright") : k == B_VOICE && u->voice ? L("ясный", "clear") : btn[k][u->en], (k == B_PEDAL && u->foot) || (k == B_DEMO && u->demo));
            if (k == B_PEDAL) fill(b, q.x + 3, q.y + q.h - 4, (q.w - 6) * u->lift / 100, 2, GOLD); /* where it is */
            if (k == B_LOW || k == B_HIGH) for (int j = 0; j < 6; j++) fill(b, k == B_HIGH ? q.x + q.w / 2 + 2 - j : q.x + q.w / 2 - 3 + j, q.y + q.h / 2 - j, 1, 2 * j + 1, TEXT);
        } else if (i == S_STRIP) paint_strip(u, b);
        else paint_key(u, b, i - S_KEYS);
    }
    for (int i = 0; i < WHITES; i++) paint_black(u, b, i);
}

void pui_all(pui *u) { u->whole = 1; }
int pui_take(pui *u, pui_rect *r)
{
    if (u->whole) { /* all of it, in slices: a finger is looked at between them */
        if (u->whole == 1) for (int i = 0; i < S_END; i++) u->shown[i] = looks(u, i);
        *r = R(0, (u->whole - 1) * 40, PUI_W, 40);
        u->whole = (uint8_t)(u->whole == PUI_H / 40 ? 0 : u->whole + 1);
        return 1;
    }
    /* what is touched first: the keys, and what stands still last */
    for (int i = S_END - 1; i >= 0; i--) {
        const uint32_t h = looks(u, i);
        if (h == u->shown[i]) continue;
        u->shown[i] = h;
        *r = place(u, i);
        if (r->w) return 1;
    }
    return 0;
}

/* ---- hands ---------------------------------------------------------------- */

static void play(pui *u, int k, int v)
{
    if (k < 0 || k > 127) return;
    if (v) u->down[k >> 5] |= 1u << (k & 31); else u->down[k >> 5] &= ~(1u << (k & 31));
    if (u->note) u->note(u->arg, k, v);
}
static int key_at(const pui *u, int x, int y, int *vel)
{
    const int i = lim(x * WHITES / PUI_W, 0, WHITES - 1);
    *vel = lim(36 + (y - KEYS_Y) * 84 / (PUI_H - KEYS_Y), 30, 120);
    if (y < KEYS_Y + BLACK_H) for (int j = i - 1; j <= i; j++) if (j >= 0 && j % 7 != 2 && j % 7 != 6) {
        const int bx = (j + 1) * PUI_W / WHITES - 8;
        if (x >= bx && x < bx + 15) { *vel = lim(36 + (y - KEYS_Y) * 84 / BLACK_H, 30, 120); return white(u, j) + 1; }
    }
    return white(u, i);
}
static void press(pui *u, int b)
{
    switch (b) {
    case B_PEDAL: u->foot = !u->foot; if (u->pedal) u->pedal(u->arg, u->foot); break;
    case B_LOW: if (u->oct > 0) u->oct--; break;
    case B_HIGH: if (u->oct < 7) u->oct++; break;
    case B_VOICE: u->voice = (u->voice + 1) % u->voices; break;
    case B_DEMO: u->demo = !u->demo; break;
    case B_LANG: u->en = !u->en; break;
    default: u->quit = 1; break;
    }
}
static void pui_page(pui *u, int page) { if (u->page != page) { u->page = page; u->sel = -1; } }
void pui_down(pui *u, int f, int x, int y)
{
    if (f < 0 || f >= PUI_FINGERS) return;
    if (u->f[f].on) pui_up(u, f);
    for (int i = 0; i < S_END; i++) if (in(place(u, i), x, y)) {
        u->f[f].on = 1; u->f[f].x = (int16_t)x; u->f[f].y = (int16_t)y; u->f[f].what = 0; u->f[f].key = -1;
        if (i >= S_KEYS) { int v; const int k = key_at(u, x, y, &v); u->f[f].what = 2; u->f[f].key = (int16_t)k; play(u, k, v); }
        else if (i == S_STRIP) { u->f[f].what = 3; pui_move(u, f, x, y); }
        else if (i == S_HEAD) { if (x < 136) pui_page(u, x >= PAD_X - 8); }
        else if (i >= S_BTN) press(u, i - S_BTN);
        else if (i >= S_KNOB) {
            const int k = i - S_KNOB;
            u->sel = k; u->f[f].what = 1; u->f[f].id = (int8_t)k;
            if (u->tapid == k + 1 && u->ms - u->tapat < 350) { static const uint8_t first[PK_N] = { 70, 50, 50, 50, 25, 0, 50, 45, 50 }; u->knob[k] = first[k]; u->tapid = 0; }
            else { u->tapid = k + 1; u->tapat = u->ms; }
            u->f[f].v0 = (int16_t)u->knob[k];
        }
        return;
    }
}
void pui_move(pui *u, int f, int x, int y)
{
    if (f < 0 || f >= PUI_FINGERS || !u->f[f].on) return;
    if (u->f[f].what == 1) { const int d = x - u->f[f].x + u->f[f].y - y; if (d > 3 || d < -3 || u->knob[u->f[f].id] != u->f[f].v0) u->knob[u->f[f].id] = lim(u->f[f].v0 + d * 100 / 130, 0, 100); }
    else if (u->f[f].what == 2) {
        int       v;
        const int k = y >= KEYS_Y - 12 ? key_at(u, x, y < KEYS_Y ? KEYS_Y : y, &v) : -1;
        if (k != u->f[f].key) { if (u->f[f].key >= 0) play(u, u->f[f].key, 0); if (k >= 0) play(u, k, v); u->f[f].key = (int16_t)k; }
    } else if (u->f[f].what == 3) u->oct = lim((lim((x - 4) / 6, 0, 51) + 5) / 7 - (x % 42 < 21), 0, 7);
}
void pui_up(pui *u, int f)
{
    if (f < 0 || f >= PUI_FINGERS || !u->f[f].on) return;
    u->f[f].on = 0;
    if (u->f[f].what == 2 && u->f[f].key >= 0) play(u, u->f[f].key, 0);
}
static int key_note(int code)
{
    static const uint8_t k[][2] = { { AG_KEY_Z, 0 }, { AG_KEY_S, 1 }, { AG_KEY_X, 2 }, { AG_KEY_D, 3 }, { AG_KEY_C, 4 }, { AG_KEY_V, 5 }, { AG_KEY_G, 6 }, { AG_KEY_B, 7 }, { AG_KEY_H, 8 }, { AG_KEY_N, 9 }, { AG_KEY_J, 10 }, { AG_KEY_M, 11 }, { AG_KEY_COMMA, 12 },
        { AG_KEY_Q, 12 }, { AG_KEY_2, 13 }, { AG_KEY_W, 14 }, { AG_KEY_3, 15 }, { AG_KEY_E, 16 }, { AG_KEY_R, 17 }, { AG_KEY_5, 18 }, { AG_KEY_T, 19 }, { AG_KEY_6, 20 }, { AG_KEY_Y, 21 }, { AG_KEY_7, 22 }, { AG_KEY_U, 23 }, { AG_KEY_I, 24 }, { AG_KEY_9, 25 }, { AG_KEY_O, 26 }, { AG_KEY_0, 27 }, { AG_KEY_P, 28 } };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) if (k[i][0] == code) return k[i][1];
    return -1;
}
int pui_key(pui *u, int code, int repeat)
{
    if (code == AG_KEY_ESC) return 1;
    if (code == AG_KEY_SPACE) { if (!repeat) press(u, B_PEDAL); return 0; }
    if (code == AG_KEY_PAGEUP) { press(u, B_HIGH); return 0; }
    if (code == AG_KEY_PAGEDOWN) { press(u, B_LOW); return 0; }
    if (code == AG_KEY_F1) { if (!repeat) press(u, B_VOICE); return 0; }
    if (code == AG_KEY_TAB) { if (!repeat) pui_page(u, !u->page); return 0; }
    if (code == AG_KEY_LEFT || code == AG_KEY_RIGHT) { /* from one page into the other */
        const int d = code == AG_KEY_RIGHT ? 1 : PK_N - 1;
        int       k = u->sel < 0 ? (u->page ? PK_PIANO : 0) : (u->sel + d) % PK_N;
        while (k >= u->knobs && k < PK_PIANO) k = (k + d) % PK_N;
        pui_page(u, k >= PK_PIANO);
        u->sel = k;
        return 0;
    }
    if ((code == AG_KEY_UP || code == AG_KEY_DOWN) && u->sel >= 0) { u->knob[u->sel] = lim(u->knob[u->sel] + (code == AG_KEY_UP ? 2 : -2), 0, 100); return 0; }
    const int n = key_note(code);
    if (n >= 0 && code < 256) {
        const int k = 12 * (u->oct + 1) + n;
        if (repeat || u->kbd[code] == k + 1) return 0;
        if (u->kbd[code]) play(u, u->kbd[code] - 1, 0);
        if (k < 128) { u->kbd[code] = (uint8_t)(k + 1); play(u, k, 80); }
    }
    return 0;
}
void pui_keyup(pui *u, int code)
{
    if (code < 0 || code > 255 || !u->kbd[code]) return;
    play(u, u->kbd[code] - 1, 0);
    u->kbd[code] = 0;
}
void pui_tick(pui *u, uint32_t ms) { u->ms = ms; }

void pui_init(pui *u)
{
    uint8_t *z = (uint8_t *)u;
    for (unsigned i = 0; i < sizeof *u; i++) z[i] = 0;
    u->oct = 3; u->sel = -1; u->whole = 1; u->knobs = PK_PIANO; u->voices = 1;
    u->knob[PK_VOLUME] = 70; u->knob[PK_TOUCH] = u->knob[PK_TONE] = u->knob[PK_STRINGS] = 50; u->knob[PK_ROOM] = 25;
    u->knob[PK_FILTER] = u->knob[PK_RELEASE] = 50; u->knob[PK_ATTACK] = 45; /* and no pad */
    /* how far round the ring every point is, 0..250 from lower left over the
     * top to lower right, 255 in the gap below */
    for (int j = 0; j < 32; j++) for (int i = 0; i < 32; i++) {
        const float x = (float)i - 15.5f, y = 15.5f - (float)j, r = wt_sqrt(x * x + y * y), c = r > 0.1f ? y * wt_rcp(r) : 1;
        float       lo = 0, hi = 0.5f;
        for (int k = 0; k < 14; k++) { const float m = 0.5f * (lo + hi); if (wt_sin1(m + 0.25f) > c) lo = m; else hi = m; }
        const float turn = (x < 0 ? -lo : lo) + 0.375f;
        u->ka[j][i] = turn < 0 || turn > 0.75f ? 255 : (uint8_t)(turn * (250 / 0.75f));
        u->kc[j][i] = (uint8_t)(15 * wt_clamp(2.0f - wt_abs(r - 13.2f), 0, 1));
    }
}
