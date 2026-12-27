/*
 * ESIM - the screen.  See es_ui.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "es_ui.h"

#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>

#include "stdio.h"

#include "mg_font.h"

#define RGB(r, g, b) \
    (uint16_t)((((r)&0xF8) << 8) | (((g)&0xFC) << 3) | ((b) >> 3))
#define BG RGB(14, 15, 20)
#define PANEL RGB(34, 36, 46)
#define PICKED RGB(50, 56, 78)
#define EDGE RGB(74, 78, 98)
#define TEXT RGB(236, 234, 226)
#define DIM RGB(156, 158, 170)
#define FAINT RGB(92, 94, 106)
#define GOLD RGB(232, 178, 72)
#define GREEN RGB(96, 208, 120)
#define RED RGB(236, 96, 84)

#define L(ru, enn) (u->en ? (enn) : (ru))

/* the layout */
#define NOTE_Y 44
#define NOTE_H 20
#define LIST_Y 66
#define ROW_H 34
#define ROWS 4
#define BTN_Y 206
#define BTN_H 32

typedef struct {
    uint16_t *px;
    int       y, h;
} band_t;

typedef struct {
    int16_t x, y, w, h;
} rect_t;

static void fill(const band_t *b, int x, int y, int w, int h, uint16_t c)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (x1 > ES_W) x1 = ES_W;
    if (y < b->y) y = b->y;
    if (y1 > b->y + b->h) y1 = b->y + b->h;
    for (int j = y; j < y1; j++) {
        uint16_t *q = b->px + (j - b->y) * ES_W;
        for (int i = x; i < x1; i++) q[i] = c;
    }
}

static void box(const band_t *b, rect_t r, uint16_t c) /* rounded corners */
{
    static const uint8_t in[4] = {4, 2, 1, 1};
    for (int i = 0; i < 4; i++) {
        fill(b, r.x + in[i], r.y + i, r.w - 2 * in[i], 1, c);
        fill(b, r.x + in[i], r.y + r.h - 1 - i, r.w - 2 * in[i], 1, c);
    }
    fill(b, r.x, r.y + 4, r.w, r.h - 8, c);
}

static uint16_t blend(uint16_t a, uint16_t b, int t) /* t 0..15 towards b */
{
    const int r = (a >> 11) + (((b >> 11) - (a >> 11)) * t) / 15;
    const int g = (a >> 5 & 63) + (((b >> 5 & 63) - (a >> 5 & 63)) * t) / 15;
    const int l = (a & 31) + (((b & 31) - (a & 31)) * t) / 15;
    return (uint16_t)(r << 11 | g << 5 | l);
}

/* The next character.  The names come out of a file somebody else made: a
 * sequence that is not UTF-8 is one byte, and the end of the text is the end. */
static int next(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    int            cp = *p++;
    const int      more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
    if (more) {
        int v = cp & (0x3F >> more), i = 0;
        while (i < more && (p[i] & 0xC0) == 0x80) v = v << 6 | (p[i++] & 63);
        if (i == more) {
            cp = v;
            p += more;
        } else {
            cp = '?';
        }
    }
    *s = (const char *)p;
    return cp;
}

static mg_glyph glyph(const mg_font *f, int cp)
{
    int      lo = 0, hi = f->n - 1;
    mg_glyph out;
#define CP(i)                                   \
    (mg_far((const uint8_t *)&f->tab[i]) |      \
     mg_far((const uint8_t *)&f->tab[i] + 1) << 8)
    while (lo < hi) {
        const int m = (lo + hi) / 2;
        if (CP(m) < cp) lo = m + 1;
        else hi = m;
    }
    if (CP(lo) != cp) {
        lo = '?' - ' ';
    }
    for (unsigned i = 0; i < sizeof(out); i++) {
        ((uint8_t *)&out)[i] = (uint8_t)mg_far((const uint8_t *)&f->tab[lo] + i);
    }
    return out;
}

static int width(const mg_font *f, const char *s)
{
    int w = 0;
    while (*s) w += glyph(f, next(&s)).adv;
    return w;
}

static int put(const band_t *b, const mg_font *f, int x, int y, int cp,
               uint16_t c)
{
    const mg_glyph g = glyph(f, cp);
    const uint8_t *q = f->bits + g.off;
    const int      st = (g.w + 1) / 2;
    for (int j = 0; j < g.h; j++, q += st) {
        const int yy = y + g.y + j - b->y;
        if (yy < 0 || yy >= b->h) continue;
        for (int i = 0; i < g.w; i++) {
            const int xx = x + g.x + i;
            const int t = mg_far(q + (i >> 1)) >> (i & 1 ? 4 : 0) & 15;
            if (t && xx >= 0 && xx < ES_W) {
                uint16_t *o = &b->px[yy * ES_W + xx];
                *o = blend(*o, c, t);
            }
        }
    }
    return x + g.adv;
}

/* Text no wider than `room`; what does not fit ends in dots. */
static void text(const band_t *b, const mg_font *f, int x, int y, int room,
                 const char *s, uint16_t c)
{
    if (y >= b->y + b->h || y + f->height <= b->y) return;
    const int dots = 3 * glyph(f, '.').adv;
    const int end = width(f, s) <= room ? ES_W * 4 : x + room - dots;
    while (*s) {
        const int cp = next(&s);
        if (x + glyph(f, cp).adv > end) {
            for (int i = 0; i < 3; i++) x = put(b, f, x, y, '.', c);
            return;
        }
        x = put(b, f, x, y, cp, c);
    }
}

static void center(const band_t *b, const mg_font *f, rect_t r, const char *s,
                   uint16_t c)
{
    const int w = width(f, s);
    const int x = w < r.w - 6 ? r.x + (r.w - w) / 2 : r.x + 3;
    text(b, f, x, r.y + (r.h - f->height) / 2, r.w - 6, s, c);
}

/* ---- what there is to press ---------------------------------------------- */

enum { B_NONE, B_ACT, B_DEL, B_CABLE, B_QUIT, B_YES, B_NO, B_PAGE, B_ROW };

static const rect_t k_btn[] = {
    [B_ACT] = {4, BTN_Y, 92, BTN_H},     [B_DEL] = {100, BTN_Y, 72, BTN_H},
    [B_CABLE] = {176, BTN_Y, 72, BTN_H}, [B_QUIT] = {252, BTN_Y, 64, BTN_H},
    [B_YES] = {40, 156, 112, 34},        [B_NO] = {168, 156, 112, 34},
    [B_PAGE] = {252, 2, 64, 22},
};

static bool inside(rect_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static int hit(const es_ui_t *u, int x, int y)
{
    if (u->ask) {
        return inside(k_btn[B_YES], x, y)  ? B_YES
               : inside(k_btn[B_NO], x, y) ? B_NO
                                           : B_NONE;
    }
    for (int i = B_ACT; i <= B_QUIT; i++) {
        if (inside(k_btn[i], x, y)) return i;
    }
    if (u->n > ROWS && inside((rect_t){244, 0, 76, 28}, x, y)) return B_PAGE;
    if (y >= LIST_Y && y < LIST_Y + ROWS * ROW_H) {
        const int i = u->page * ROWS + (y - LIST_Y) / ROW_H;
        if (i < u->n) return B_ROW + i;
    }
    return B_NONE;
}

static bool enabled(const es_ui_t *u, int i)
{
    return i < u->n && eu_card_enabled(u->card) == u->slot[i];
}

/* ---- what changed --------------------------------------------------------- */

void es_ui_dirty(es_ui_t *u, int y0, int y1)
{
    if (u->y1 <= u->y0) {
        u->y0 = (int16_t)y0;
        u->y1 = (int16_t)y1;
        return;
    }
    if (y0 < u->y0) u->y0 = (int16_t)y0;
    if (y1 > u->y1) u->y1 = (int16_t)y1;
}

void es_ui_refresh(es_ui_t *u)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 16; i++) {
        u->eid[2 * i] = hex[u->card->eid[i] >> 4];
        u->eid[2 * i + 1] = hex[u->card->eid[i] & 15];
    }
    u->eid[32] = 0;
    u->n = 0;
    for (int s = 0; u->state == EU_OK && s < EU_PROFILES; s++) {
        if (!u->card->prof[s].used) continue;
        const int i = u->n++;
        u->slot[i] = (uint8_t)s;
        eu_iccid_text(u->card->prof[s].iccid, u->iccid[i]);
        eu_card_text(u->card, s, 0x91, u->by[i], sizeof(u->by[i]));
        if (u->card->k.nick[s][0]) {
            ag_strlcpy(u->name[i], u->card->k.nick[s], sizeof(u->name[i]));
        } else {
            eu_card_text(u->card, s, 0x92, u->name[i], sizeof(u->name[i]));
        }
    }
    if (u->sel >= u->n) u->sel = u->n ? u->n - 1 : 0;
    u->page = u->sel / ROWS;
    u->ask = 0; /* what it asked about may be gone */
    es_ui_dirty(u, 0, ES_H);
}

void es_ui_say(es_ui_t *u, const char *what)
{
    ag_strlcpy(u->say, what, sizeof(u->say));
    es_ui_dirty(u, NOTE_Y, NOTE_Y + NOTE_H);
}

void es_ui_progress(es_ui_t *u)
{
    const eu_session_t *s = &u->card->s;
    int                 p = -1;
    if (u->state == EU_OK && s->state == EU_S_LOADING) {
        p = s->whole ? (int)((uint64_t)(s->whole - s->left) * 100 / s->whole) : 0;
    }
    if (p != u->percent) {
        u->percent = p;
        es_ui_dirty(u, NOTE_Y, NOTE_Y + NOTE_H);
    }
}

/* ---- the picture ---------------------------------------------------------- */

static void button(const es_ui_t *u, const band_t *b, int which, const char *s,
                   uint16_t c, bool on)
{
    const rect_t r = k_btn[which];
    box(b, r, u->down == which ? c : EDGE);
    box(b, (rect_t){(int16_t)(r.x + 1), (int16_t)(r.y + 1), (int16_t)(r.w - 2),
                    (int16_t)(r.h - 2)},
        u->down == which ? EDGE : PANEL);
    center(b, &mg_font_small, r, s, on ? c : FAINT);
}

static void rows(const es_ui_t *u, const band_t *b)
{
    for (int k = 0; k < ROWS; k++) {
        const int i = u->page * ROWS + k, y = LIST_Y + k * ROW_H;
        if (i >= u->n) break;
        const bool on = enabled(u, i);
        box(b, (rect_t){4, (int16_t)y, 312, ROW_H - 2},
            i == u->sel ? PICKED : PANEL);
        fill(b, 10, y + 8, 4, ROW_H - 18, on ? GREEN : FAINT);
        text(b, &mg_font_bold, 22, y - 1, on ? 196 : 286,
             u->name[i][0] ? u->name[i] : L("(без имени)", "(no name)"), TEXT);
        if (on) {
            const char *s = L("включён", "enabled");
            text(b, &mg_font_small, 308 - width(&mg_font_small, s), y + 1, 90, s,
                 GREEN);
        }
        text(b, &mg_font_small, 22, y + 15, 134, u->by[i], DIM);
        text(b, &mg_font_small, 308 - width(&mg_font_small, u->iccid[i]), y + 15,
             150, u->iccid[i], DIM);
    }
}

static void trouble(const es_ui_t *u, const band_t *b)
{
    static const char *const ru[][2] = {
        [EU_NO_IDENT] = {"Нет файла C:\\ESIM\\IDENT.DAT",
                         "Его делает на ПК tools\\esim\\mkident.py"},
        [EU_BAD_IDENT] = {"C:\\ESIM\\IDENT.DAT повреждён",
                          "Сделайте его заново: tools\\esim\\mkident.py"},
        [EU_NOT_TEST] = {"Сертификат не тестовый",
                         "Годятся только открытые сертификаты SGP.26"},
        [EU_NO_RANDOM] = {"Нет генератора случайных чисел",
                          "Нужна прошивка с ABI 0.84 или новее"},
    };
    static const char *const en[][2] = {
        [EU_NO_IDENT] = {"There is no C:\\ESIM\\IDENT.DAT",
                         "tools\\esim\\mkident.py makes it on a PC"},
        [EU_BAD_IDENT] = {"C:\\ESIM\\IDENT.DAT is broken",
                          "Make it again: tools\\esim\\mkident.py"},
        [EU_NOT_TEST] = {"Not a test certificate",
                         "Only the open SGP.26 ones will do"},
        [EU_NO_RANDOM] = {"No random number generator",
                          "It takes firmware with ABI 0.84 or later"},
    };
    const char *const *t = u->en ? en[u->state] : ru[u->state];
    center(b, &mg_font_bold, (rect_t){0, 100, ES_W, 24}, t[0], RED);
    center(b, &mg_font_small, (rect_t){0, 128, ES_W, 20}, t[1], DIM);
}

static void question(const es_ui_t *u, const band_t *b)
{
    const bool del = u->ask == ES_DELETE;
    box(b, (rect_t){20, 72, 280, 128}, EDGE);
    box(b, (rect_t){22, 74, 276, 124}, BG);
    center(b, &mg_font_bold, (rect_t){24, 82, 272, 22},
           del ? L("Удалить профиль?", "Delete this profile?")
               : L("Выключить профиль?", "Disable this profile?"),
           del ? RED : GOLD);
    center(b, &mg_font_small, (rect_t){24, 106, 272, 18}, u->name[u->sel], TEXT);
    center(b, &mg_font_small, (rect_t){24, 126, 272, 18},
           del ? L("Вернуть его можно только новой загрузкой",
                   "Only another download brings it back")
               : L("Не останется ни одного включённого",
                   "None will be left enabled"),
           DIM);
    button(u, b, B_YES, del ? L("Удалить", "Delete") : L("Выключить", "Disable"),
           del ? RED : GOLD, true);
    button(u, b, B_NO, L("Отмена", "Cancel"), TEXT, true);
}

void es_ui_band(const es_ui_t *u, uint16_t *px, int y, int h)
{
    const band_t b = {px, y, h};
    char         t[48];

    fill(&b, 0, y, ES_W, h, BG);
    text(&b, &mg_font_bold, 8, 3, 236,
         L("Тестовая карта eSIM", "Test eSIM card"), GOLD);
    if (u->n > ROWS) {
        snprintf(t, sizeof(t), "%s %d/%d", L("стр.", "page"), u->page + 1,
                    (u->n + ROWS - 1) / ROWS);
        button(u, &b, B_PAGE, t, TEXT, true);
    }
    if (u->state == EU_OK) {
        snprintf(t, sizeof(t), "EID %s", u->eid);
        text(&b, &mg_font_small, 8, 25, 304, t, DIM);
    }
    if (u->percent >= 0) {
        fill(&b, 8, NOTE_Y + 15, 304, 3, PANEL);
        fill(&b, 8, NOTE_Y + 15, 304 * u->percent / 100, 3, GREEN);
        snprintf(t, sizeof(t), "%s %d %%",
                    L("Загрузка профиля", "Downloading a profile"), u->percent);
        text(&b, &mg_font_small, 8, NOTE_Y - 2, 304, t, GREEN);
    } else {
        text(&b, &mg_font_small, 8, NOTE_Y, 304,
             u->say[0] ? u->say
                       : L("Не настоящая: в сети операторов не работает",
                           "Not a real one: no operator's network takes it"),
             u->say[0] ? TEXT : RED);
    }
    if (u->state != EU_OK) {
        trouble(u, &b);
    } else if (u->n == 0) {
        center(&b, &mg_font_bold, (rect_t){0, 106, ES_W, 22},
               L("Профилей пока нет", "No profiles yet"), TEXT);
        center(&b, &mg_font_small, (rect_t){0, 130, ES_W, 18},
               L("Загрузка идёт с ПК: tools\\esim\\bridge.py",
                 "They come from a PC: tools\\esim\\bridge.py"),
               DIM);
    } else {
        rows(u, &b);
    }
    button(u, &b, B_ACT, enabled(u, u->sel) ? L("Выключить", "Disable")
                                            : L("Включить", "Enable"),
           TEXT, u->n > 0);
    button(u, &b, B_DEL, L("Удалить", "Delete"), RED,
           u->n > 0 && !enabled(u, u->sel));
    button(u, &b, B_CABLE, L("Кабель", "Cable"), u->cable ? GREEN : TEXT, true);
    button(u, &b, B_QUIT, L("Выход", "Quit"), TEXT, true);
    if (u->ask) question(u, &b);
}

/* ---- hands ----------------------------------------------------------------- */

static int ask(es_ui_t *u, int what)
{
    u->ask = what;
    es_ui_dirty(u, 0, ES_H);
    return ES_NOTHING;
}

static int act(es_ui_t *u, int which)
{
    switch (which) {
    case B_ACT:
        if (u->n == 0) return ES_NOTHING;
        return enabled(u, u->sel) ? ask(u, ES_DISABLE) : ES_ENABLE;
    case B_DEL:
        if (u->n == 0) return ES_NOTHING;
        if (enabled(u, u->sel)) {
            es_ui_say(u, L("Включённый не удалить: сначала выключите",
                           "It is enabled: disable it first"));
            return ES_NOTHING;
        }
        return ask(u, ES_DELETE);
    case B_CABLE: return ES_CABLE;
    case B_QUIT: return ES_QUIT;
    case B_YES: {
        const int what = u->ask;
        (void)ask(u, 0);
        return what;
    }
    case B_NO: return ask(u, 0);
    case B_PAGE:
        u->page = (u->page + 1) * ROWS < u->n ? u->page + 1 : 0;
        u->sel = u->page * ROWS;
        break;
    default:
        if (which >= B_ROW) u->sel = which - B_ROW;
        break;
    }
    es_ui_dirty(u, 0, ES_H);
    return ES_NOTHING;
}

int es_ui_down(es_ui_t *u, int x, int y)
{
    u->down = hit(u, x, y);
    if (u->down != B_NONE) es_ui_dirty(u, 0, ES_H);
    return ES_NOTHING;
}

int es_ui_up(es_ui_t *u, int x, int y)
{
    const int was = u->down;
    u->down = B_NONE;
    if (was == B_NONE) return ES_NOTHING;
    es_ui_dirty(u, 0, ES_H);
    return hit(u, x, y) == was ? act(u, was) : ES_NOTHING;
}

int es_ui_key(es_ui_t *u, int key)
{
    if (u->ask) {
        return key == AG_KEY_ENTER || key == AG_KEY_Y ? act(u, B_YES)
               : key == AG_KEY_ESC || key == AG_KEY_N ? act(u, B_NO)
                                                      : ES_NOTHING;
    }
    switch (key) {
    case AG_KEY_UP:
    case AG_KEY_DOWN: {
        const int to = u->sel + (key == AG_KEY_UP ? -1 : 1);
        if (to >= 0 && to < u->n) {
            u->sel = to;
            u->page = to / ROWS;
            es_ui_dirty(u, 0, ES_H);
        }
        return ES_NOTHING;
    }
    case AG_KEY_ENTER: return act(u, B_ACT);
    case AG_KEY_DELETE: return act(u, B_DEL);
    case AG_KEY_C: return ES_CABLE;
    case AG_KEY_Q:
    case AG_KEY_ESC: return ES_QUIT;
    default: return ES_NOTHING;
    }
}
