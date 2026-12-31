/*
 * GLIDE - a shell that moves: a prototype.
 *
 * A home screen with a clock, the programs on the card, settings and the state
 * of the system.  A card grows into its screen and shrinks back into its
 * place; any motion can be turned round half way.  The engine is mo.h.
 *
 *   glide          arrows, Enter, Esc or Backspace; or a mouse, or a finger
 *   glide demo     walks through the screens by itself until a key, and starts the
 *                  programs that can play by themselves
 *   glide bench    the same scenes measured; the table goes down the cable
 *   glide shots    bench, and pictures of the screens (tools: get.py)
 *
 * What it shows is written in A:\GLIDE.CFG (see the one here); without it, every
 * program found on the card.
 *
 * Esc on the home screen leaves.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#define AG_APP_ABI_MINOR 82u /* the console's cable, for the measurements */
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mo.h"
#include "res.h"

AG_APP_SIZED("GLIDE", "0.1", "argon", AG_AXE_NEEDS_GFX, 8192, 0);

#define W 320.0f
#define H 240.0f

/* ---- colours ------------------------------------------------------------- */

#define C_TOP   0x070A12u
#define C_BOT   0x141C30u
#define C_CARD  0x1A2236u
#define C_DEEP  0x0E1424u
#define C_ROW   0x27314Au
#define C_OFF   0x3C4868u
#define C_TEXT  0xF3F6FCu
#define C_DIM   0x9AA7C2u

static const uint32_t k_accent[6] = {0x4DA3FF, 0x3DDC97, 0xFFB84D, 0xFF6B6B, 0xA78BFA, 0xF472B6};
/* plates of the programs: top and bottom */
static const uint32_t k_plate[8][2] = {
    {0x5CB0FF, 0x2F6FE0}, {0x4FE3A6, 0x1E9E72}, {0xFFC765, 0xE98A24}, {0xFF8585, 0xD94A5C},
    {0xB79DFF, 0x7653DE}, {0xF98AC6, 0xCB4391}, {0x5FDDE8, 0x2296B4}, {0x9FB0D0, 0x5F7196},
};

static uint32_t mix_rgb(uint32_t a, uint32_t b, float t)
{
    const int k = (int)(mo_01(t) * 256);
    uint32_t  o = 0;
    for (int s = 0; s <= 16; s += 8) {
        const int x = (int)(a >> s & 255), y = (int)(b >> s & 255);
        o |= (uint32_t)(x + ((y - x) * k >> 8)) << s;
    }
    return o;
}

/* ---- state --------------------------------------------------------------- */

enum { S_HOME, S_PROGRAMS, S_SETTINGS, S_SYSTEM, S_LAUNCH };
enum { A_NONE, A_BACK, A_OPEN, A_RUN, A_ACCENT, A_TOGGLE, A_HOUR, A_MINUTE, A_DARK, A_NEXT };
enum { T_SLOW, T_METER, T_24H, T_HOME, T_COUNT };

typedef struct { float x, y, w, h; } box_t;

/* A screen over the home screen: grown out of a card by `p`. */
typedef struct {
    int         scr, arg;
    box_t       from;
    float       r, ix, iy, is; /* the corner of the card, its icon and the icon's side */
    mo_spring_t p, scroll;
    float       max;
    int         mode; /* of the scroll: 0 a spring, 1 a finger, 2 thrown, 3 let go this frame */
    uint32_t    focus;
    bool        closing;
} level_t;

static level_t s_l[4]; /* 0 is the home screen */
static int     s_depth;

typedef struct {
    box_t    b;
    float    r;
    uint32_t key; /* action << 16 | argument */
    bool     scrolls;
} item_t;
static item_t s_item[80]; /* what can be touched on the top screen */
static int    s_items;

static bool        s_on[T_COUNT] = {false, false, true, false};
static int         s_acc;
static char        s_self[64]; /* the file this is */
static mo_spring_t s_knob[T_COUNT], s_dot; /* the switches; the ring around the accent */
static float       s_ar, s_ag, s_ab;       /* the accent on its way to another */

static mo_feel_t F_OPEN, F_MOVE, F_RING, F_ROLL, F_PRESS, F_SCROLL, F_BAR;
static float     s_slow = 1;

/* The quick panel, pulled down over whatever there is: 0 away, 1 down. */
#define SHEET 142.0f
static mo_spring_t s_sheet;
static uint32_t    s_sheet_focus; /* what had the focus under it */
static bool        s_script; /* a measurement: nothing is really started */
static bool        s_dark;        /* the light is off until somebody touches something */

static bool     s_exit, s_moving, s_keys; /* s_keys: the last hand was on the keyboard */
static float    s_clock;                  /* seconds of animation */
static uint32_t s_press;
static mo_spring_t s_pressed;
static mo_spring_t s_rx, s_ry, s_rw, s_rh, s_rr; /* the ring of the focus */
static uint32_t s_ring_on; /* the item it is at */
static int      s_ring_lv;

static void feels(void)
{
    const float k = s_slow;
    F_OPEN = mo_feel(0.46f * k, 0.88f, 0.0008f);
    F_MOVE = mo_feel(0.36f * k, 0.80f, 0.002f);
    F_RING = mo_feel(0.30f * k, 0.80f, 0.05f);
    F_ROLL = mo_feel(0.55f * k, 0.78f, 0.002f);
    F_PRESS = mo_feel(0.18f * k, 0.90f, 0.004f);
    F_SCROLL = mo_feel(0.42f * k, 1.0f, 0.05f);
    F_BAR = mo_feel(0.60f * k, 1.0f, 0.001f);
}

static float run(mo_spring_t *s, const mo_feel_t *f)
{
    if (mo_run(s, f)) s_moving = true;
    return s->x;
}

static uint32_t accent(void)
{
    return (uint32_t)s_ar << 16 | (uint32_t)s_ag << 8 | (uint32_t)s_ab;
}

/* ---- what the system says ------------------------------------------------ */

static ag_datetime_t s_now;
static int      s_sec = -1;
static uint32_t s_fast_kb, s_own_kb, s_own_total;
static uint64_t s_card_free, s_card_total;
static ag_sysinfo_t s_sys;
static mo_spring_t s_bar[3], s_secs;

static unsigned sram_kb(void) { return strcmp(s_sys.chip, "esp32") ? 512 : 520; }

typedef struct { char was, now; mo_spring_t q; } digit_t;
static digit_t s_digit[4];

static void digit(int i, char c)
{
    if (s_digit[i].now == c) return;
    s_digit[i].was = s_digit[i].now, s_digit[i].now = c;
    s_digit[i].q = (mo_spring_t){0, 0, 1};
}

static void read_clock(void)
{
    if (ag_api()->time->get_datetime(&s_now) != AG_OK || s_now.year < 2000 || s_now.month < 1) {
        const uint32_t s = ag_millis() / 1000;
        s_now = (ag_datetime_t){2026, 1, 1, (uint8_t)(s / 3600 % 24), (uint8_t)(s / 60 % 60), (uint8_t)(s % 60), 4};
    }
    if (s_now.second == s_sec) return;
    s_sec = s_now.second;
    int h = s_now.hour;
    if (!s_on[T_24H]) h = h % 12 ? h % 12 : 12;
    digit(0, h < 10 && !s_on[T_24H] ? ' ' : (char)('0' + h / 10)), digit(1, (char)('0' + h % 10));
    digit(2, (char)('0' + s_now.minute / 10)), digit(3, (char)('0' + s_now.minute % 10));
    s_secs.to = (float)s_now.second / 59.0f;
    ag_meminfo_t m;
    ag_meminfo(&m);
    s_fast_kb = (uint32_t)(m.fast_free / 1024);
    s_own_total = (uint32_t)(m.arena_total / 1024);
    s_own_kb = (uint32_t)((m.arena_total - m.arena_free) / 1024);
    s_bar[0].to = mo_01((float)s_fast_kb / (float)sram_kb());
    s_bar[1].to = s_own_total ? mo_01((float)s_own_kb / (float)s_own_total) : 0;
    s_bar[2].to = s_card_total ? 1 - (float)((double)s_card_free / (double)s_card_total) : 0;
}

/* The programs: those of GLIDE.CFG, or every .AXE where programs are kept. */
#define PROGRAMS 60
static int s_room = PROGRAMS; /* fewer on a board without PSRAM */
typedef struct {
    char     path[48], name[20], what[34], demo[40]; /* demo: how it plays by itself; empty, it does not */
    uint8_t  icon;
    uint32_t top, bottom; /* of its plate */
} program_t;
static program_t *s_prog;
static int        s_progs;

static void paint_plate(program_t *p, int k) { p->top = k_plate[k & 7][0], p->bottom = k_plate[k & 7][1]; }

static bool has(const char *s, const char *word)
{
    for (; *s; s++) {
        int i = 0;
        while (word[i] && ag_lower(s[i]) == word[i]) i++;
        if (!word[i]) return true;
    }
    return false;
}

static void add_program(const char *dir, const char *file)
{
    if (s_progs >= s_room || !ag_ends_with_i(file, ".axe") || strlen(dir) + strlen(file) >= 48) return;
    if (has(file, "glide") || has(file, "fastput") || has(file, "fastget")) return;
    program_t *p = &s_prog[s_progs];
    snprintf(p->path, sizeof(p->path), "%s%s", dir, file);
    int n = 0;
    for (; file[n] && file[n] != '.' && n < 18; n++) p->name[n] = (char)ag_lower(file[n]);
    if (n && p->name[0] >= 'a' && p->name[0] <= 'z') p->name[0] = (char)(p->name[0] - 32);
    p->name[n] = 0;
    for (int i = 0; i < s_progs; i++)
        if (!strcmp(s_prog[i].name, p->name)) return;
    static const struct { const char *w; uint8_t icon, plate; } K[] = {
        {"quilt", IC_NOTE, 4}, {"morph", IC_NOTE, 6}, {"piano", IC_NOTE, 0}, {"music", IC_NOTE, 5},
        {"dx7", IC_NOTE, 2}, {"synth", IC_NOTE, 4}, {"fm", IC_NOTE, 2}, {"stomp", IC_NOTE, 3},
        {"doom", IC_PAD, 3}, {"fallout", IC_PAD, 2}, {"sms", IC_PAD, 0}, {"halo", IC_WATCH, 0},
        {"browser", IC_GLOBE, 6}, {"http", IC_GLOBE, 1}, {"store", IC_CUBE, 5}, {"desktop", IC_APPS, 1},
        {"flush", IC_CHIP, 7}, {"bench", IC_CHIP, 7}, {"edit", IC_TERM, 1},
    };
    uint32_t h = 0;
    for (const char *c = p->name; *c; c++) h = h * 31 + (uint8_t)*c;
    p->icon = IC_CUBE, paint_plate(p, (int)(h % 8));
    for (size_t i = 0; i < sizeof(K) / sizeof(K[0]); i++)
        if (has(p->name, K[i].w)) { p->icon = K[i].icon, paint_plate(p, K[i].plate); break; }
    s_progs++;
}

/* The next field of a line, without the blanks around it. */
static char *field(char **at)
{
    char *b = *at, *e;
    while (*b == ' ' || *b == '\t') b++;
    for (e = b; *e && *e != '|'; e++) { }
    *at = *e ? e + 1 : e;
    while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    *e = 0;
    return b;
}

static bool read_config(void)
{
    static const char *const COLOUR[8] = {"blue", "mint", "amber", "coral", "violet", "pink", "cyan", "grey"};
    const ag_handle_t h = ag_open("A:\\GLIDE.CFG", AG_O_RDONLY);
    if (h < 0) return false;
    const int32_t size = s_room < PROGRAMS ? 4096 : 8192;
    char *t = ag_malloc((size_t)size);
    const int32_t n = t ? ag_read(h, t, (size_t)size - 1) : 0;
    (void)ag_close(h);
    if (n > 0) t[n] = 0;
    for (char *l = n > 0 ? t : NULL, *next; l && *l && s_progs < s_room; l = next) {
        for (next = l; *next && *next != '\n'; next++) { }
        if (*next) *next++ = 0;
        while (*l == ' ' || *l == '\t') l++;
        if (*l == ';' || *l == '\r' || !*l) continue;
        program_t *p = &s_prog[s_progs];
        memset(p, 0, sizeof(*p));
        ag_strlcpy(p->name, field(&l), sizeof(p->name));
        ag_strlcpy(p->path, field(&l), sizeof(p->path));
        const char *icon = field(&l), *colour = field(&l);
        ag_strlcpy(p->what, field(&l), sizeof(p->what));
        ag_strlcpy(p->demo, field(&l), sizeof(p->demo));
        ag_stat_t st;
        if (!p->name[0] || ag_stat(p->path, &st) != AG_OK) continue;
        p->icon = IC_CUBE;
        for (int i = 0; i < ICONS; i++)
            if (!strcmp(icon, g_icon_name[i])) p->icon = (uint8_t)i;
        int k = 7;
        while (k >= 0 && strcmp(colour, COLOUR[k])) k--;
        if (k >= 0) {
            paint_plate(p, k);
        } else {
            uint32_t v = 0;
            for (const char *c = colour; *c; c++) {
                const char d = ag_lower(*c);
                v = v << 4 | (uint32_t)(d >= 'a' && d <= 'f' ? d - 'a' + 10 : d >= '0' && d <= '9' ? d - '0' : 8);
            }
            p->top = v & 0xFFFFFF, p->bottom = mix_rgb(p->top, 0x101020, 0.32f);
        }
        s_progs++;
    }
    if (t) ag_free(t);
    return s_progs > 0;
}

static void find_programs(void)
{
    static const char *const DIRS[] = {"A:\\", "A:\\APPS\\", "C:\\APPS\\", "C:\\"};
    static ag_dirent_t e;
    s_progs = 0;
    if (read_config()) return;
    for (int d = 0; d < 4; d++) {
        const ag_handle_t h = ag_opendir(DIRS[d]);
        if (h < 0) continue;
        while (ag_readdir(h, &e) == AG_OK && e.name[0]) add_program(DIRS[d], e.name);
        (void)ag_closedir(h);
    }
    for (int i = 1; i < s_progs; i++) /* by name */
        for (int k = i; k > 0 && strcmp(s_prog[k - 1].name, s_prog[k].name) > 0; k--) {
            const program_t t = s_prog[k];
            s_prog[k] = s_prog[k - 1], s_prog[k - 1] = t;
        }
}

/* ---- pieces of a screen -------------------------------------------------- */

#define ID(screen, what, i) ((uint32_t)(screen) << 24 | (uint32_t)(what) << 12 | (uint32_t)(i))
#define KEY(act, arg) ((uint32_t)(act) << 16 | (uint32_t)(uint16_t)(arg))

static bool s_top;   /* the screen being described is the one on top */
static float s_shift; /* how far its content has scrolled */

static void item(uint32_t key, float x, float y, float w, float h, float r, bool scrolls)
{
    if (s_top && s_items < 80)
        s_item[s_items++] = (item_t){{x, y - (scrolls ? s_shift : 0), w, h}, r, key, scrolls};
}

/* What is pressed gives a little: the view for things around cx, cy. */
static mo_view_t press_begin(uint32_t key, float cx, float cy)
{
    const mo_view_t v = mo_view;
    if (key == s_press && s_pressed.x > 0.001f) {
        const float s = 1 - 0.07f * s_pressed.x;
        mo_view.ox += cx * mo_view.s * (1 - s), mo_view.oy += cy * mo_view.s * (1 - s);
        mo_view.s *= s;
    }
    return v;
}

static void plate(uint32_t id, float cx, float cy, float size, int icon, uint32_t top, uint32_t bottom, float a)
{
    mo_grad(id, cx - size / 2, cy - size / 2, size, size, size * 0.29f, top, bottom, a);
    const float side = size * 0.56f;
    mo_icon(id + 1, &g_icon[icon][side * mo_view.s > 34], cx, cy, side, 0xFFFFFF, a);
}

static void cut_view(float x0, float y0, float x1, float y1)
{
    const int a = mo_floor(x0), b = mo_floor(y0), c = mo_ceil(x1), d = mo_ceil(y1);
    if (a > mo_view.x0) mo_view.x0 = (int16_t)a;
    if (b > mo_view.y0) mo_view.y0 = (int16_t)b;
    if (c < mo_view.x1) mo_view.x1 = (int16_t)c;
    if (d < mo_view.y1) mo_view.y1 = (int16_t)d;
}

static const struct { const char *name; int scr, icon, plate; } k_card[3] = {
    {"Programs", S_PROGRAMS, IC_APPS, 0}, {"Settings", S_SETTINGS, IC_GEAR, 4}, {"System", S_SYSTEM, IC_CHIP, 1},
};
#define CARD_X(i) (14.0f + (float)(i) * 100.0f)
#define CARD_Y 158.0f
#define CARD_W 92.0f
#define CARD_H 68.0f

static mo_spring_t s_lone;

static void draw_home(void)
{
    const mo_view_t all = mo_view;
    char b[48];
    snprintf(b, sizeof(b), "%u KB free", (unsigned)s_fast_kb);
    mo_text(ID(0, 1, 0), &f_small, "ArgonOS", 16, 20, C_DIM, 1, 0);
    mo_text(ID(0, 1, 1), &f_small, b, 304, 20, C_DIM, 1, 2);

    static const float DX[4] = {40, 93, 174, 227}; /* in the middle: 40..145, the colon, 174..279 */
    /* an hour of one digit leaves its place, and the rest comes to the middle */
    s_lone.to = s_digit[0].now == ' ' ? -26 : 0;
    mo_view.ox += run(&s_lone, &F_ROLL) * mo_view.s;
    for (int i = 0; i < 4; i++) {
        digit_t *d = &s_digit[i];
        const float q = run(&d->q, &F_ROLL);
        char one[2] = {d->now, 0};
        const mo_view_t v = mo_view;
        if (d->now != ' ') {
            mo_view.oy = v.oy + (1 - q) * 30 * v.s;
            mo_text(ID(0, 2, i * 2 + (d->now & 1)), &f_clock, one, DX[i], 104, C_TEXT, mo_smooth(0.15f, 0.9f, q), 0);
        }
        if (q < 1 && d->was && d->was != ' ' && d->was != d->now) {
            one[0] = d->was;
            mo_view.oy = v.oy - q * 30 * v.s;
            mo_text(ID(0, 3, i), &f_clock, one, DX[i], 104, C_TEXT, 1 - mo_smooth(0, 0.6f, q), 0);
        }
        mo_view = v;
    }
    mo_text(ID(0, 1, 2), &f_clock, ":", 147, 96, accent(), 1, 0);
    mo_view.ox = all.ox;

    static const char *const DAY[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *const MON[12] = {"January", "February", "March", "April", "May", "June", "July",
                                        "August", "September", "October", "November", "December"};
    snprintf(b, sizeof(b), "%s, %u %s", DAY[s_now.weekday % 7], s_now.day, MON[(s_now.month + 11) % 12]);
    mo_text(ID(0, 1, 3), &f_body, b, 160, 129, C_DIM, 1, 1);
    if (!s_on[T_24H]) mo_text(ID(0, 1, 4), &f_body, s_now.hour < 12 ? "AM" : "PM", 312, 104, C_DIM, 1, 2);
    mo_box(ID(0, 1, 5), 18, 141, 284, 3, 1.5f, C_ROW, 1);
    mo_box(ID(0, 1, 6), 18, 141, 3 + 281 * mo_01(run(&s_secs, &F_ROLL)), 3, 1.5f, accent(), 1);

    for (int i = 0; i < 3; i++) {
        const uint32_t key = KEY(A_OPEN, k_card[i].scr);
        const float x = CARD_X(i);
        item(key, x, CARD_Y, CARD_W, CARD_H, 16, false);
        const mo_view_t v = press_begin(key, x + CARD_W / 2, CARD_Y + CARD_H / 2);
        mo_box(ID(0, 4, i * 8), x, CARD_Y, CARD_W, CARD_H, 16, C_CARD, 1);
        plate(ID(0, 4, i * 8 + 1), x + 25, CARD_Y + 25, 30, k_card[i].icon, k_plate[k_card[i].plate][0],
              k_plate[k_card[i].plate][1], 1);
        mo_text(ID(0, 4, i * 8 + 3), &f_body, k_card[i].name, x + 11, CARD_Y + 58, C_TEXT, 1, 0);
        mo_view = v;
    }
}

/* The grid of programs: where the plate of one is. */
#define TILE 48.0f
static float tile_x(int i) { return 48.0f + (float)(i % 4) * 74.7f; }
static float tile_y(int i) { return 80.0f + (float)(i / 4) * 80.0f; }

static void draw_programs(int lv, float p)
{
    level_t *l = &s_l[lv];
    l->max = mo_max(0, tile_y(s_progs - 1) + 56 - H);
    const bool away = s_depth > lv && s_l[lv + 1].scr == S_LAUNCH; /* one of them has left its place */
    const mo_view_t whole = mo_view;
    for (int i = 0; i < s_progs; i++) {
        const uint32_t key = KEY(A_RUN, i);
        const float x = tile_x(i), y = tile_y(i);
        item(key, x - 30, y - 27, 60, 73, 12, true);
        if (y - s_shift < 0 || y - s_shift > H + 60 || (away && s_l[lv + 1].arg == i)) continue;
        /* the rows come up one after another, by the same p: back is the same way round */
        const float at = 0.42f + 0.05f * (float)(i / 4 - (int)(s_shift / 80)) + 0.015f * (float)(i % 4);
        const float q = mo_smooth(at, at + 0.36f, p);
        const mo_view_t v = mo_view;
        mo_view.oy += mo_round((1 - q) * 34) - s_shift;
        mo_view.a *= q;
        (void)press_begin(key, x, y);
        plate(ID(1, 1, i * 4), x, y, TILE, s_prog[i].icon, s_prog[i].top, s_prog[i].bottom, 1);
        char n[20];
        strcpy(n, s_prog[i].name);
        for (size_t k = strlen(n); k > 1 && mo_text_w(&f_small, n) > 70; ) n[--k] = 0;
        mo_text(ID(1, 1, i * 4 + 2), &f_small, n, x, y + 41, C_TEXT, 1, 1);
        mo_view = v;
    }
    if (!s_progs) mo_text(ID(1, 1, 999), &f_body, "No programs on the card", 160, 130, C_DIM, mo_smooth(.4f, .9f, p), 1);
    mo_view = whole;
}

static void toggle(uint32_t id, int which, float x, float y)
{
    const float k = s_knob[which].x;
    mo_box(id, x, y, 42, 24, 12, mix_rgb(C_OFF, accent(), k), 1);
    mo_box(id + 1, x + 3 + 18 * k, y + 3, 18, 18, 9, 0xFFFFFF, 1);
}

static void stepper(uint32_t id, int act, float x, float y, const char *v)
{
    static const int IC[2] = {IC_MINUS, IC_PLUS};
    for (int i = 0; i < 2; i++) {
        const float cx = x + (float)i * 66;
        const uint32_t key = KEY(act, i ? 1 : -1);
        item(key, cx - 14, y - 14, 28, 28, 14, true);
        const mo_view_t s = press_begin(key, cx, y);
        mo_box(id + (uint32_t)i * 2, cx - 13, y - 13, 26, 26, 13, C_OFF, 1);
        mo_icon(id + (uint32_t)i * 2 + 1, &g_icon[IC[i]][0], cx, y, 18, C_TEXT, 1);
        mo_view = s;
    }
    mo_text(id + 4, &f_title, v, x + 33, y + 8, C_TEXT, 1, 1);
}

/* A row of a list, risen into its place by p. */
static mo_view_t row(uint32_t id, int i, float y, float h, float p, const char *name, const char *what)
{
    const mo_view_t v = mo_view;
    const float q = mo_smooth(0.30f + 0.07f * (float)i, 0.75f + 0.07f * (float)i, p);
    mo_view.oy += mo_round((1 - q) * 34) - s_shift;
    mo_view.a *= q;
    mo_box(id, 14, y, 292, h, 14, C_ROW, 1);
    mo_text(id + 1, &f_body, name, 28, what ? y + 21 : y + h / 2 + 5, C_TEXT, 1, 0);
    if (what) mo_text(id + 2, &f_small, what, 28, y + 38, C_DIM, 1, 0);
    return v;
}

static bool s_home_can; /* this system has a home program: a fourth switch */

static void draw_settings(int lv, float p)
{
    const int   n = s_home_can ? 4 : 3;
    const float ty = 108 + (float)n * 56;
    s_l[lv].max = ty + 56 - H + 8;
    char b[8];
    mo_view_t v = row(ID(2, 1, 0), 0, 52, 50, p, "Colour", NULL);
    for (int i = 0; i < 6; i++) {
        const float x = 160 + (float)i * 25.6f;
        const uint32_t key = KEY(A_ACCENT, i);
        item(key, x - 12.8f, 77 - 13, 25.6f, 26, 13, true);
        const mo_view_t s = press_begin(key, x, 77);
        mo_box(ID(2, 2, i), x - 8, 69, 16, 16, 8, k_accent[i], 1);
        mo_view = s;
    }
    const float dx = 160 + s_dot.x * 25.6f;
    mo_ring(ID(2, 2, 9), dx - 12, 65, 24, 24, 12, 2, C_TEXT, 1);
    mo_view = v;

    static const struct { const char *name, *what; int t; } R[4] = {
        {"Slow motion", "Everything four times slower", T_SLOW},
        {"Frame meter", "Time of the worst frame, on top", T_METER},
        {"24-hour clock", "17:30 or 5:30 PM", T_24H},
        {"Home", "Opens by itself, and after programs", T_HOME},
    };
    for (int i = 0; i < n; i++) {
        const float y = 108 + (float)i * 56;
        const uint32_t key = KEY(A_TOGGLE, R[i].t);
        item(key, 14, y, 292, 50, 14, true);
        const mo_view_t o = press_begin(key, 160, y + 25 - s_shift);
        v = row(ID(2, 3, i * 8), i + 1, y, 50, p, R[i].name, R[i].what);
        toggle(ID(2, 3, i * 8 + 3), R[i].t, 252, y + 13);
        mo_view = o;
    }
    v = row(ID(2, 4, 0), n + 1, ty, 50, p, "Time", NULL);
    snprintf(b, sizeof(b), "%02u", s_now.hour);
    stepper(ID(2, 4, 8), A_HOUR, 108, ty + 25, b);
    snprintf(b, sizeof(b), "%02u", s_now.minute);
    stepper(ID(2, 4, 16), A_MINUTE, 217, ty + 25, b);
    mo_view = v;
}

#define GRAPH 56
static uint16_t s_graph[GRAPH]; /* the last frames, us; one a tenth of a second */
static int      s_graph_at;

static void draw_system(int lv, float p)
{
    s_l[lv].max = 52 + 3 * 50 + 92 + 60 + 8 - H;
    char b[64];
    static const char *const N[3] = {"Fast memory", "This program", "Card"};
    for (int i = 0; i < 3; i++) {
        const float y = 52 + (float)i * 50;
        const mo_view_t v = row(ID(3, 1, i * 8), i, y, 44, p, "", NULL);
        if (i == 0) snprintf(b, sizeof(b), "%u of %u KB free", (unsigned)s_fast_kb, sram_kb());
        else if (i == 1) snprintf(b, sizeof(b), "%u of %u KB used", (unsigned)s_own_kb, (unsigned)s_own_total);
        else if (s_card_total) snprintf(b, sizeof(b), "%u of %u MB free", (unsigned)(s_card_free >> 20), (unsigned)(s_card_total >> 20));
        else snprintf(b, sizeof(b), "none");
        mo_text(ID(3, 1, i * 8 + 1), &f_body, N[i], 28, y + 20, C_TEXT, 1, 0);
        mo_text(ID(3, 1, i * 8 + 2), &f_small, b, 292, y + 20, C_DIM, 1, 2);
        mo_box(ID(3, 1, i * 8 + 3), 28, y + 29, 264, 6, 3, C_OFF, 1);
        const float k = mo_01(run(&s_bar[i], &F_BAR)) * mo_smooth(0.45f, 1, p);
        mo_box(ID(3, 1, i * 8 + 4), 28, y + 29, 6 + 258 * k, 6, 3, k_plate[i == 0 ? 0 : i == 1 ? 4 : 1][0], 1);
        mo_view = v;
    }
    mo_view_t v = row(ID(3, 2, 0), 3, 202, 86, p, "", NULL);
    mo_text(ID(3, 2, 1), &f_body, "Frames", 28, 222, C_TEXT, 1, 0);
    mo_text(ID(3, 2, 2), &f_small, "line: 16.7 ms", 292, 222, C_DIM, 1, 2);
    for (int i = 0; i < GRAPH; i++) {
        const float us = (float)s_graph[(s_graph_at + i) % GRAPH], h = mo_min(us / 16667.0f * 36, 46);
        mo_box(ID(3, 3, i), 28 + (float)i * 4.73f, 280 - mo_max(h, 1), 3, mo_max(h, 1), 1,
               us > 16667 ? 0xFF6B6B : accent(), 1);
    }
    mo_box(ID(3, 2, 3), 28, 243, 264, 1, 0, C_DIM, 0.6f);
    mo_view = v;
    v = row(ID(3, 4, 0), 4, 294, 54, p, "", NULL);
    snprintf(b, sizeof(b), "%s %s", s_sys.os_name, s_sys.os_version);
    mo_text(ID(3, 4, 1), &f_body, b, 28, 316, C_TEXT, 1, 0);
    const uint32_t up = ag_millis() / 60000;
    snprintf(b, sizeof(b), "%s, %u MHz, up %u:%02u", s_sys.board, (unsigned)(s_sys.cpu_hz / 1000000), (unsigned)(up / 60),
             (unsigned)(up % 60));
    mo_text(ID(3, 4, 2), &f_small, b, 28, 335, C_DIM, 1, 0);
    mo_view = v;
}

static const char *s_why; /* a program that did not start */

static void draw_launch(int lv, float p)
{
    const level_t *l = &s_l[lv];
    const program_t *g = &s_prog[l->arg];
    const float k = mo_smooth(0, 1, p) * 0.35f + p * 0.65f;
    const float x = mo_mix(l->ix, 160, k), y = mo_mix(l->iy, 98, k), s = mo_mix(l->is, 88, k);
    plate(ID(4, 1, 0), x, y, s, g->icon, g->top, g->bottom, 1);
    const mo_view_t v = mo_view;
    const float q = mo_smooth(0.35f, 0.9f, p);
    mo_view.oy += mo_round((1 - q) * 24), mo_view.a *= q;
    mo_text(ID(4, 1, 2), &f_title, g->name, 160, 176, C_TEXT, 1, 1);
    mo_text(ID(4, 1, 3), &f_small, s_why ? s_why : g->what, 160, 196, C_DIM, 1, 1);
    if (!s_why && !l->closing) {
        s_moving = true;
        for (int i = 0; i < 3; i++) {
            const float w = 0.5f + 0.5f * mo_sin(s_clock * 7 - (float)i * 0.9f);
            mo_box(ID(4, 1, 4 + i), 146 + (float)i * 11, 213 - w * 3, 6, 6, 3, accent(), 0.35f + 0.65f * w);
        }
    }
    mo_view = v;
}

/* ---- the screens one over another ---------------------------------------- */

static const char *const k_title[4] = {"", "Programs", "Settings", "System"};

static void draw_level(int lv)
{
    level_t *l = &s_l[lv];
    const float p = l->p.x, e = mo_min(p, 1);
    const mo_view_t whole = mo_view;
    const box_t b = {mo_mix(l->from.x, 0, p), mo_mix(l->from.y, 0, p), mo_mix(l->from.w, W, p), mo_mix(l->from.h, H, p)};
    const float r = p >= 1 ? 0 : mo_mix(l->r, 6, mo_max(e, 0));
    const uint32_t id = ID(l->scr, 0, 0);
    mo_box(id, b.x, b.y, b.w, b.h, r, l->scr == S_LAUNCH ? C_DEEP : C_CARD, 1);
    cut_view(b.x, b.y, b.x + b.w, b.y + b.h);
    /* By whole pixels.  Between them a thin stroke is sharp in one frame and
     * smeared over two rows in the next: letters tremble as they go by. */
    s_shift = mo_round(l->scroll.x);

    if (l->scr == S_LAUNCH) {
        draw_launch(lv, e);
        mo_view = whole;
        return;
    }
    const mo_view_t in = mo_view;
    cut_view(0, mo_max(b.y, 44 * mo_smooth(0.2f, 1, e)), W, H);
    if (l->scr == S_PROGRAMS) draw_programs(lv, e);
    if (l->scr == S_SETTINGS) draw_settings(lv, e);
    if (l->scr == S_SYSTEM) draw_system(lv, e);
    mo_view = in;

    /* what is on the card goes on being itself: its icon and its name move up into the title */
    const int c = l->scr - 1;
    plate(id + 1, mo_mix(l->ix, 56, p), mo_mix(l->iy, 23, p), mo_mix(l->is, 28, p), k_card[c].icon,
          k_plate[k_card[c].plate][0], k_plate[k_card[c].plate][1], 1);
    const float t = mo_smooth(0.35f, 0.8f, e);
    mo_view.ox += b.x - l->from.x, mo_view.oy += b.y - l->from.y;
    mo_text(id + 3, &f_body, k_title[l->scr], l->from.x + 11, l->from.y + 58, C_TEXT, 1 - mo_smooth(0, 0.3f, e), 0);
    mo_view.ox = in.ox, mo_view.oy = in.oy;
    mo_view.oy += mo_round((1 - t) * 10);
    mo_text(id + 4, &f_title, k_title[l->scr], 78, 31, C_TEXT, t, 0);
    if (l->scr == S_PROGRAMS) {
        char n[16];
        snprintf(n, sizeof(n), "%d", s_progs);
        mo_text(id + 5, &f_body, n, 304, 29, C_DIM, t, 2);
    }
    item(KEY(A_BACK, 0), 6, 7, 32, 32, 16, false);
    const mo_view_t v = press_begin(KEY(A_BACK, 0), 21, 23);
    mo_icon(id + 6, &g_icon[IC_BACK][0], 21, 23, 24, C_TEXT, t);
    mo_view = v;
    mo_view = whole;
}

static int top_level(void)
{
    int i = s_depth;
    while (i > 0 && s_l[i].closing) i--;
    return i;
}

static const item_t *find_item(uint32_t key)
{
    for (int i = 0; i < s_items; i++)
        if (s_item[i].key == key) return &s_item[i];
    return NULL;
}

/*
 * Pulled from the top edge.  Its things take the place of those under it, so a
 * finger and the arrows find only them.
 */
static void draw_sheet(void)
{
    const float x = s_sheet.x;
    if (x <= 0.002f) return;
    const mo_view_t whole = mo_view;
    char b[24];
    s_items = 0, s_top = true, s_shift = 0;
    mo_view.oy += mo_round((x - 1) * SHEET);
    mo_box(ID(5, 0, 0), 6, -60, 308, SHEET + 60, 20, C_ROW, 1);
    snprintf(b, sizeof(b), "%02u:%02u", s_now.hour, s_now.minute);
    mo_text(ID(5, 0, 1), &f_title, b, 24, 30, C_TEXT, 1, 0);
    snprintf(b, sizeof(b), "%u KB free", (unsigned)s_fast_kb);
    mo_text(ID(5, 0, 2), &f_small, b, 296, 28, C_DIM, 1, 2);
    static const struct { const char *name; int icon, t; uint32_t key; } B[4] = {
        {"Screen off", IC_MOON, -1, KEY(A_DARK, 0)}, {"Colour", -1, -1, KEY(A_NEXT, 0)},
        {"Slow", IC_WATCH, T_SLOW, KEY(A_TOGGLE, T_SLOW)}, {"Meter", IC_BARS, T_METER, KEY(A_TOGGLE, T_METER)},
    };
    for (int i = 0; i < 4; i++) {
        const float cx = 52 + (float)i * 72, cy = 73;
        item(B[i].key, cx - 34, cy - 28, 68, 66, 16, false);
        const mo_view_t v = press_begin(B[i].key, cx, cy);
        const float on = B[i].t < 0 ? 0 : s_knob[B[i].t].x;
        mo_box(ID(5, 1, i * 4), cx - 24, cy - 24, 48, 48, 24, B[i].icon < 0 ? accent() : mix_rgb(C_OFF, accent(), on), 1);
        if (B[i].icon >= 0) mo_icon(ID(5, 1, i * 4 + 1), &g_icon[B[i].icon][0], cx, cy, 26, 0xFFFFFF, 1);
        else mo_ring(ID(5, 1, i * 4 + 1), cx - 11, cy - 11, 22, 22, 11, 3, 0xFFFFFF, 1);
        mo_text(ID(5, 1, i * 4 + 2), &f_small, B[i].name, cx, cy + 42, C_TEXT, 1, 1);
        mo_view = v;
    }
    mo_box(ID(5, 0, 3), 140, SHEET - 10, 40, 4, 2, C_DIM, 0.7f);
    mo_view = whole;
}

static void sheet_to(bool down)
{
    level_t *l = &s_l[top_level()];
    if (down && !s_sheet.to) s_sheet_focus = l->focus, l->focus = 0;
    if (!down && s_sheet.to) l->focus = s_sheet_focus;
    s_sheet.to = down;
}

static void draw_all(void)
{
    mo_grad(1, 0, 0, W, H, 0, C_TOP, C_BOT, 1);
    const int top = top_level();
    int from = 0;
    for (int i = 1; i <= s_depth; i++)
        if (s_l[i].p.x >= 1) from = i;
    s_items = 0;
    for (int i = from; i <= s_depth; i++) {
        s_top = i == top;
        if (i) { draw_level(i); continue; }
        /* The home screen stays as it is under what opens.  Stepping back and dimming, it changed everywhere, and
         * the whole glass is a frame's worth of the wire: twice as much to send for something half hidden. */
        draw_home();
    }

    /* Where to pull: down from the top, and up from the bottom, which is home from anywhere. */
    if (s_l[top].scr != S_LAUNCH) {
        mo_box(ID(5, 2, 0), 142, 3, 36, 3, 1.5f, C_DIM, 0.55f);
        if (top) mo_box(ID(5, 2, 1), 124, 234, 72, 3, 1.5f, C_TEXT, 0.55f * mo_01(s_l[top].p.x));
    }
    draw_sheet();

    /* the ring of the focus: goes from one thing to another, and follows what scrolls */
    level_t *l = &s_l[top];
    if (s_keys && l->scr != S_LAUNCH && (top == s_depth) && (!top || l->p.x > 0.9f)) {
        const item_t *f = find_item(l->focus);
        if (!f && s_items) l->focus = s_item[0].key, f = &s_item[0];
        if (f) {
            const float sh = f->scrolls ? mo_round(l->scroll.x) : 0;
            const float x = f->b.x - 3, y = f->b.y - 3 + sh, w = f->b.w + 6, h = f->b.h + 6, r = f->r + 3;
            if (!s_ring_on || s_ring_lv != top)
                mo_set(&s_rx, x + 8), mo_set(&s_ry, y + 8), mo_set(&s_rw, w - 16), mo_set(&s_rh, h - 16), mo_set(&s_rr, r);
            s_ring_on = f->key, s_ring_lv = top;
            s_rx.to = x, s_ry.to = y, s_rw.to = w, s_rh.to = h, s_rr.to = r;
            run(&s_rx, &F_RING), run(&s_ry, &F_RING), run(&s_rw, &F_RING), run(&s_rh, &F_RING), run(&s_rr, &F_RING);
            const mo_view_t v = mo_view;
            if (top && f->scrolls) cut_view(0, 44, W, H);
            mo_ring(2, s_rx.x, s_ry.x - sh, s_rw.x, s_rh.x, s_rr.x, 2.5f, accent(), 1);
            mo_view = v;
        }
    } else {
        s_ring_on = 0;
    }
}

/* ---- going somewhere ----------------------------------------------------- */

static float s_launched; /* when the launch screen was opened, s_clock */

static void open_screen(int scr, int arg)
{
    if (s_depth > top_level()) { /* the one still closing: the same turns round, another is let go */
        level_t *c = &s_l[s_depth];
        if (c->scr == scr && c->arg == arg) {
            c->closing = false, c->p.to = 1;
            s_launched = s_clock;
            return;
        }
        s_depth = top_level();
    }
    if (s_depth >= 2) return;
    const item_t *it = find_item(scr == S_LAUNCH ? KEY(A_RUN, arg) : KEY(A_OPEN, scr));
    level_t *l = &s_l[++s_depth];
    memset(l, 0, sizeof(*l));
    l->scr = scr, l->arg = arg, l->p.to = 1;
    if (scr == S_LAUNCH) {
        const float x = tile_x(arg), y = tile_y(arg) - mo_round(s_l[s_depth - 1].scroll.x);
        l->from = (box_t){x - TILE / 2, y - TILE / 2, TILE, TILE};
        l->r = TILE * 0.29f, l->ix = x, l->iy = y, l->is = TILE;
        s_why = NULL, s_launched = s_clock;
    } else {
        const box_t b = it ? it->b : (box_t){CARD_X(scr - 1), CARD_Y, CARD_W, CARD_H};
        l->from = b, l->r = 16, l->ix = b.x + 25, l->iy = b.y + 25, l->is = 30;
        if (scr == S_SYSTEM) for (int i = 0; i < 3; i++) s_bar[i].x = s_bar[i].to;
    }
}

static void go_back(void)
{
    const int t = top_level();
    if (!t) return;
    s_l[t].closing = true, s_l[t].p.to = 0;
}

/* Everything that is open goes back into what it grew out of. */
static void go_home(void)
{
    for (int i = 1; i <= s_depth; i++) s_l[i].closing = true, s_l[i].p.to = 0;
}

static void show_item(const item_t *f) /* scrolls so that it is seen */
{
    level_t *l = &s_l[top_level()];
    if (!f || !f->scrolls || !top_level()) return;
    const float base = l->mode ? l->scroll.x : l->scroll.to, y = f->b.y + l->scroll.x;
    float to = base;
    if (y - 14 - base < 44) to = y - 14 - 44;
    if (y + f->b.h + 12 - base > H) to = y + f->b.h + 12 - H;
    l->mode = 0, l->scroll.to = mo_max(0, mo_min(to, l->max));
}

static void change_time(int dh, int dm)
{
    s_now.hour = (uint8_t)((s_now.hour + 24 + dh) % 24);
    s_now.minute = (uint8_t)((s_now.minute + 60 + dm) % 60);
    if (ag_api()->time->set_datetime) (void)ag_api()->time->set_datetime(&s_now);
    s_sec = -1;
}

/*
 * The program the system shows by itself is the one named in HOME.CFG (see
 * argon/home.h in the kernel): a file here, beside this one, and nothing else.
 */
static const char *home_file(void)
{
    const bool chip = !strncmp(s_self, "/sys/", 5) || s_self[0] == 'c' || s_self[0] == 'C';
    return chip ? "C:\\HOME.CFG" : "A:\\HOME.CFG";
}

static bool home_is_me(void)
{
    char b[256];
    const ag_handle_t h = ag_open(home_file(), AG_O_RDONLY);
    if (h < 0) return false;
    const int32_t n = ag_read(h, b, sizeof(b) - 1);
    ag_close(h);
    b[n > 0 ? n : 0] = 0;
    return strstr(b, s_self) != NULL;
}

static bool home_set(bool on)
{
    char b[160];
    if (s_script || !s_self[0]) return false;
    if (!on) return ag_unlink(home_file()) == AG_OK;
    const int n = snprintf(b, sizeof(b), "; the program this board shows by itself; delete this file to have none\nprogram = \"%s\"\n", s_self);
    const ag_handle_t h = ag_open(home_file(), AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) return false;
    const bool ok = ag_write(h, b, (size_t)n) == n;
    return ag_close(h) == AG_OK && ok;
}

static void act(uint32_t key)
{
    const int a = (int)(key >> 16), n = (int16_t)(key & 0xFFFF);
    switch (a) {
        case A_BACK: go_back(); break;
        case A_OPEN: open_screen(n, 0); break;
        case A_RUN: open_screen(S_LAUNCH, n); break;
        case A_ACCENT: s_acc = n, s_dot.to = (float)n; break;
        case A_TOGGLE:
            s_on[n] = !s_on[n], s_knob[n].to = s_on[n] ? 1 : 0;
            if (n == T_SLOW) s_slow = s_on[n] ? 4 : 1, feels();
            if (n == T_24H) s_sec = -1;
            if (n == T_HOME && !home_set(s_on[n])) s_on[n] = !s_on[n], s_knob[n].to = s_on[n] ? 1 : 0;
            break;
        case A_HOUR: change_time(n, 0); break;
        case A_MINUTE: change_time(0, n); break;
        case A_DARK: s_dark = true; break;
        case A_NEXT: act(KEY(A_ACCENT, (s_acc + 1) % 6)); break;
        default: break;
    }
}

static void press(uint32_t key) { s_press = key, s_pressed.to = 1; }

/* The nearest thing that way, what is straight ahead before what is aside. */
static void focus_move(int dx, int dy)
{
    level_t *l = &s_l[top_level()];
    const item_t *f = find_item(l->focus), *best = NULL;
    if (!s_keys || !f) {
        s_keys = true;
        if (!f && s_items) l->focus = s_item[0].key, f = &s_item[0];
        show_item(f);
        return;
    }
    const float cx = f->b.x + f->b.w / 2, cy = f->b.y + f->b.h / 2;
    float near = 1e9f;
    for (int i = 0; i < s_items; i++) {
        const box_t *b = &s_item[i].b;
        const float x = b->x + b->w / 2 - cx, y = b->y + b->h / 2 - cy;
        const float along = x * (float)dx + y * (float)dy;
        /* aside: how far the edges are apart, so that a wide row is ahead of everything in it */
        const float side = dx ? mo_max(0, mo_abs(y) - (b->h + f->b.h) / 2 + 4) : mo_max(0, mo_abs(x) - (b->w + f->b.w) / 2 + 4);
        const float tie = dx ? mo_abs(y) : mo_abs(x);
        if (along < 6) continue;
        const float d = along + side * 4 + tie * 0.2f;
        if (d < near) near = d, best = &s_item[i];
    }
    if (best) l->focus = best->key, show_item(best);
}

/* ---- the hand ------------------------------------------------------------ */

/*
 * What the finger is doing.  The edges are for what is the same everywhere:
 * from the left, back; from the bottom, home; from the top, the quick panel.
 * Every one of these moves with the finger and is decided when it lets go.
 */
enum { H_TAP, H_SCROLL, H_BACK, H_NOTHING, H_HOME, H_SHEET, H_UP };
#define EDGE_LEFT   60.0f
#define EDGE_TOP    40.0f /* nothing scrolls there */
#define EDGE_BOTTOM 26.0f /* lists do scroll here, so no more than this */
#define EDGE_WIDE   44.0f /* and where nothing does: cheap glass is worst at its edges */
#define PULL_UP     170.0f

static struct {
    bool     down, seen;
    float    x, y, x0, y0;
    int      what; /* H_... */
    float    base;
    struct { float x, y; uint32_t t; } h[5]; /* the newest first */
    float    left; /* seconds the pointer is shown for */
    uint32_t moved; /* when it last did */
    bool     coast; /* has fallen silent on the way: what it moved goes on without it */
} s_hand;

/* The demonstration's finger goes by the frames, a real one by the clock. */
static bool     s_ghost;
static uint32_t hand_now(void) { return s_ghost ? mo_beat() : mo_now(); }

static void hand_down(float x, float y)
{
    level_t *l = &s_l[top_level()];
    s_keys = false;
    s_hand.down = true, s_hand.what = 0, s_hand.coast = false, s_hand.moved = hand_now();
    s_hand.x = s_hand.x0 = x, s_hand.y = s_hand.y0 = y;
    for (int i = 0; i < 5; i++) s_hand.h[i].x = x, s_hand.h[i].y = y, s_hand.h[i].t = hand_now();
    if (l->mode >= 2 && !s_sheet.to) { l->mode = 1, s_hand.what = 1, s_hand.base = l->scroll.x; return; } /* caught in flight */
    for (int i = s_items - 1; i >= 0; i--) {
        const box_t *b = &s_item[i].b;
        if (s_item[i].scrolls && y < 44) continue;
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) { press(s_item[i].key); return; }
    }
    s_press = 0;
}

static void hand_move(float x, float y)
{
    s_hand.x = x, s_hand.y = y;
    if (!s_hand.down) { s_hand.left = 3; return; }
    s_hand.moved = hand_now();
    if (s_hand.coast) { /* it had not gone: taken hold of again */
        level_t *c = &s_l[top_level()];
        s_hand.coast = false, c->mode = 1, s_hand.base = c->scroll.x, s_hand.y0 = y;
    }
    if (hand_now() - s_hand.h[0].t > 6000) {
        for (int i = 4; i > 0; i--) s_hand.h[i] = s_hand.h[i - 1];
        s_hand.h[0].t = hand_now();
    }
    s_hand.h[0].x = x, s_hand.h[0].y = y;
    const int t = top_level();
    level_t *l = &s_l[t];
    const float dx = x - s_hand.x0, dy = y - s_hand.y0;
    if (s_hand.what == 0 && (mo_abs(dx) > 8 || mo_abs(dy) > 8)) {
        s_pressed.to = 0;
        const bool tall = mo_abs(dy) > mo_abs(dx);
        s_hand.what = H_NOTHING;
        if (s_sheet.to || (tall && dy > 0 && s_hand.y0 < EDGE_TOP && l->scr != S_LAUNCH)) {
            if (tall) s_hand.what = H_SHEET, s_hand.base = mo_01(s_sheet.x);
        } else if (t && tall && dy < 0 && s_hand.y0 >= H - (l->max > 0 ? EDGE_BOTTOM : EDGE_WIDE)) s_hand.what = H_HOME;
        else if (t && dx > mo_abs(dy) && s_hand.x0 < EDGE_LEFT) s_hand.what = H_BACK;
        else if (t && l->scr != S_LAUNCH && tall) s_hand.what = H_SCROLL, s_hand.base = l->scroll.x, l->mode = 1;
        else if (!t && dy < 0 && tall) {
            open_screen(S_PROGRAMS, 0);
            l = &s_l[top_level()];
            if (l->scr == S_PROGRAMS) s_hand.what = H_UP, s_hand.base = mo_01(l->p.x);
        }
        s_hand.x0 = x, s_hand.y0 = y;
    }
    if (s_hand.what == 1) {
        float to = s_hand.base - (y - s_hand.y0);
        if (to < 0) to = to / (1 - to / 90);                                /* past the end it is */
        if (to > l->max) to = l->max + (to - l->max) / (1 + (to - l->max) / 90); /* pulled, not moved */
        mo_set(&l->scroll, to);
    }
    if (s_hand.what == H_BACK) l->p = (mo_spring_t){mo_01(1 - (x - s_hand.x0) / W), 0, 1};
    if (s_hand.what == H_HOME) l->p = (mo_spring_t){mo_01(1 + (y - s_hand.y0) / H), 0, 1};
    if (s_hand.what == H_UP) l->p = (mo_spring_t){mo_01(s_hand.base - (y - s_hand.y0) / PULL_UP), 0, 1};
    if (s_hand.what == H_SHEET) s_sheet.x = mo_01(s_hand.base + (y - s_hand.y0) / SHEET), s_sheet.v = 0;
}

/*
 * A resistive glass cannot tell a finger that is gone from one that presses
 * less for a moment, and XPT2046.SYS waits a quarter of a second before it says
 * so after a movement.  A list that stood still for that long and only then
 * flew off would be felt every time.  So a finger that was quick and is silent
 * for two or three of its reports is taken to have let go; if it comes back,
 * it has the list again.
 */
static void let_go(float vx, float vy)
{
    level_t *l = &s_l[top_level()];
    switch (s_hand.what) {
        case H_BACK:
            l->p.v = -vx / W;
            if (vx > 350 || (vx > -200 && l->p.x < 0.65f)) go_back();
            break;
        case H_HOME:
            l->p.v = vy / H;
            if (vy < -300 || (vy < 200 && l->p.x < 0.7f)) go_home();
            break;
        case H_UP:
            l->p.v = -vy / PULL_UP;
            if (vy > 200 || (vy > -200 && l->p.x < 0.35f)) go_back();
            break;
        case H_SHEET:
            s_sheet.v = vy / SHEET;
            sheet_to(vy > 200 || (vy > -200 && s_sheet.x > 0.5f));
            break;
        default: break;
    }
}

static void hand_silent(void)
{
    if (!s_hand.down || s_hand.coast || s_ghost || hand_now() - s_hand.moved < 45000) return;
    int k = 4;
    while (k > 1 && s_hand.h[0].t - s_hand.h[k].t > 120000) k--;
    const float dt = mo_max((float)(s_hand.moved - s_hand.h[k].t) / 1e6f, 0.004f);
    const float vx = (s_hand.x - s_hand.h[k].x) / dt, vy = (s_hand.y - s_hand.h[k].y) / dt;
    level_t *l = &s_l[top_level()];
    if (s_hand.what == 1 && mo_abs(vy) > 90) s_hand.coast = true, l->mode = 3, l->scroll.v = -vy;
    if (s_hand.what != 1 && (mo_abs(vx) > 250 || mo_abs(vy) > 250)) let_go(vx, vy), s_hand.what = H_NOTHING;
}

static void hand_up(void)
{
    if (!s_hand.down) return;
    s_hand.down = false;
    level_t *l = &s_l[top_level()];
    int k = 4;
    while (k > 1 && hand_now() - s_hand.h[k].t > 120000) k--;
    const float dt = mo_max((float)(hand_now() - s_hand.h[k].t) / 1e6f, 0.001f);
    const float vx = (s_hand.x - s_hand.h[k].x) / dt, vy = (s_hand.y - s_hand.h[k].y) / dt;
    if (s_hand.what == 0 && s_sheet.to && s_hand.y > SHEET) sheet_to(false);
    else if (s_hand.what == 0 && s_press) act(s_press);
    if (s_hand.what == 1 && !s_hand.coast) l->mode = 3, l->scroll.v = -vy;
    let_go(vx, vy);
    s_pressed.to = 0;
}

#define DRAG 45.0f /* px/s that are always lost */
static void scroll_run(level_t *l)
{
    mo_spring_t *s = &l->scroll;
    if (l->mode == 3) { /* the finger has moved it in this frame already */
        l->mode = 2;
        s_moving = true;
    } else if (l->mode == 2) {
        /* Thrown: v' = -2.6 v and a constant drag, so that it comes to a stop
         * instead of creeping for a second a pixel at a time.  Past an end a
         * spring takes it, with its speed. */
        const float dt = (float)mo_steps() * (float)mo_period() / 1e6f, k = mo_exp(-2.6f * dt);
        const float c = s->v < 0 ? -DRAG : DRAG;
        s->x += (s->v + c) * (1 - k) / 2.6f - c * dt;
        s->v = (s->v + c) * k - c;
        s->to = s->x;
        s_moving = true;
        if (s->x < 0 || s->x > l->max || mo_abs(s->v) < 12 || s->v * c < 0) {
            l->mode = 0;
            s->to = mo_max(0, mo_min(mo_round(s->x), l->max));
            if (s->to == s->x) s->v = 0;
        }
    } else if (l->mode == 0) {
        run(s, &F_SCROLL);
    }
}

static bool s_demo;

static void key_down(uint16_t k)
{
    s_demo = false;
    switch (k) {
        case AG_KEY_LEFT: focus_move(-1, 0); break;
        case AG_KEY_RIGHT: focus_move(1, 0); break;
        case AG_KEY_UP: focus_move(0, -1); break;
        case AG_KEY_DOWN: focus_move(0, 1); break;
        case AG_KEY_ENTER:
        case AG_KEY_SPACE: {
            const uint32_t f = s_l[top_level()].focus;
            if (!s_keys || !f) { focus_move(0, 0); break; }
            press(f);
            act(f);
            s_pressed.x = 0.6f, s_pressed.to = 0;
            break;
        }
        case AG_KEY_TAB: s_keys = true, sheet_to(!s_sheet.to); break;
        case AG_KEY_ESC:
        case AG_KEY_BACKSPACE:
            if (s_sheet.to) sheet_to(false);
            else if (top_level()) go_back();
            else if (k == AG_KEY_ESC) s_exit = true;
            break;
        default: break;
    }
}

static void take(const ag_event_t *e)
{
    switch (e->type) {
        case AG_EV_QUIT: s_exit = true; break;
        case AG_EV_KEY_DOWN: key_down(e->key.keycode); break;
        case AG_EV_POINTER_DOWN: s_demo = false; hand_down(e->ptr.x, e->ptr.y); break;
        case AG_EV_POINTER_MOVE: hand_move(e->ptr.x, e->ptr.y); break;
        case AG_EV_POINTER_UP: hand_up(); break;
        case AG_EV_WHEEL: {
            level_t *l = &s_l[top_level()];
            const float base = l->mode ? l->scroll.x : l->scroll.to;
            l->mode = 0, l->scroll.to = mo_max(0, mo_min(base - (float)e->ptr.dy * 40, l->max));
            break;
        }
        case AG_EV_FOCUS_GAINED: {
            ag_gfxinfo_t g;
            (void)ag_gfx_acquire(&g);
            mo_repaint();
            break;
        }
        default: break;
    }
}

/* ---- a program ----------------------------------------------------------- */



/* A finger for the programs that wait for one: chords, broken, on their keyboard. */
static void play_keys(uint32_t ms)
{
    static const uint16_t K[24] = {
        AG_KEY_N, AG_KEY_Q, AG_KEY_E, AG_KEY_Y, AG_KEY_E, AG_KEY_Q, AG_KEY_V, AG_KEY_N, AG_KEY_Q, AG_KEY_R, AG_KEY_Q, AG_KEY_N,
        AG_KEY_Q, AG_KEY_E, AG_KEY_T, AG_KEY_I, AG_KEY_T, AG_KEY_E, AG_KEY_B, AG_KEY_M, AG_KEY_W, AG_KEY_T, AG_KEY_W, AG_KEY_M,
    };
    static uint32_t at;
    static uint16_t held;
    if (ms < 1800) at = 0; /* it is still coming up */
    if (ms < 1800 || ms / 240 == at) return;
    at = ms / 240;
    ag_event_t e = {0};
    if (held) e.type = AG_EV_KEY_UP, e.key.keycode = held, (void)ag_api()->inp->inject(&e);
    held = K[at % 24];
    e.type = AG_EV_KEY_DOWN, e.key.keycode = held;
    (void)ag_api()->inp->inject(&e);
}

/* Keys go to whoever is in front: with another slot there, to its prompt. */
static bool in_front(ag_pid_t pid)
{
    ag_procinfo_t p;
    for (uint32_t i = 0; ag_api()->proc->enumerate(i, &p) == AG_OK; i++)
        if (p.pid == pid) return p.foreground;
    return false;
}

/*
 * Without PSRAM a program wants the memory this one is in, so it runs after
 * GLIDE and not under it (ag_then), and GLIDE again after that, with the
 * switches and the screen as they were: /back:program,scroll,accent,switches,keys,
 * and what it returned.
 */
static bool s_left; /* the program is next */

static bool leave_for(int i)
{
    char line[AG_THEN_LINE];
    int  on = 0;
    for (int k = 0; k < T_COUNT; k++) on |= s_on[k] << k;
    if (!s_self[0]) return false;
    snprintf(line, sizeof(line), "run \"%s\"", s_prog[i].path);
    if (ag_then(line) != AG_OK) return false;
    snprintf(line, sizeof(line), "run \"%s\" /back:%d,%d,%d,%d,%d,%%errorlevel%%", s_self, i, (int)s_l[s_depth - 1].scroll.x, s_acc, on, s_keys);
    (void)ag_then(line); /* no way back is the prompt, which beats nothing */
    s_left = s_exit = true;
    return true;
}

static void come_back(const char *a)
{
    int v[6] = {0};
    for (int i = 0; i < 6; i++) {
        v[i] = atoi(a);
        while (*a && *a != ',') a++;
        if (*a) a++;
    }
    s_acc = v[2] >= 0 && v[2] < 6 ? v[2] : 0, mo_set(&s_dot, (float)s_acc);
    for (int k = 0; k < T_COUNT; k++) s_on[k] = (v[3] >> k & 1) != 0, mo_set(&s_knob[k], s_on[k] ? 1 : 0);
    s_slow = s_on[T_SLOW] ? 4 : 1, feels();
    s_keys = v[4] != 0;
    if (v[0] < 0 || v[0] >= s_progs) return;
    open_screen(S_PROGRAMS, 0);
    mo_set(&s_l[1].p, 1), mo_set(&s_l[1].scroll, (float)v[1]);
    s_l[1].focus = KEY(A_RUN, v[0]);
    open_screen(S_LAUNCH, v[0]);
    mo_set(&s_l[2].p, 1);
    if (v[5] == -AG_EKILLED) v[5] = 0; /* sent home by hand */
    s_why = v[5] < 0 ? ag_strerror(v[5]) : v[5] ? "It stopped with an error" : NULL;
    if (!s_why) go_back();
}

/* Starts it and waits until it is over; true when it was over by itself in time. */
static bool start_program(int i, bool demo)
{
    program_t *g = &s_prog[i];
    char       a[sizeof(g->demo)];
    const char *argv[8] = {g->path};
    int         argc = 1, quit = 0;
    bool        keys = false;
    if (mo_small) {
        if (demo || leave_for(i)) return demo; /* the demonstration passes them by */
    }
    if (demo) {
        ag_strlcpy(a, g->demo, sizeof(a));
        for (char *c = a; *c && argc < 7;) {
            while (*c == ' ') *c++ = 0;
            if (!*c) break;
            if (!strncmp(c, "quit=", 5)) quit = c[5] >= '0' && c[5] <= '9' ? atoi(c + 5) : 0;
            if (!strncmp(c, "keys", 4) && (!c[4] || c[4] == ' ')) keys = true;
            else argv[argc++] = c;
            while (*c && *c != ' ') c++;
        }
    }
    mo_close(); /* the program gets the screen and the fast memory */
    int32_t status = 0;
    const uint32_t t0 = ag_millis();
    const ag_pid_t child = ag_spawn(g->path, argc, argv, AG_SPAWN_FOREGROUND);
    ag_err_t err = child < 0 ? (ag_err_t)child : AG_OK;
    if (child >= 0)
        while ((err = ag_wait(child, &status, keys ? 40 : 200)) == -AG_ETIMEDOUT) {
            const uint32_t ms = ag_millis() - t0;
            if (keys && in_front(child)) play_keys(ms);
            if (ag_interrupted() || (quit && ms > (uint32_t)(quit + 40) * 1000)) (void)ag_kill(child);
        }
    const uint32_t took = ag_millis() - t0;
    if (status == -AG_EKILLED || err == -AG_EKILLED) status = 0, err = AG_OK; /* sent home by hand */
    while (!mo_open() && !s_exit) ag_delay(200);
    ag_flush_input();
    s_why = err != AG_OK ? ag_strerror(err) : status ? "It stopped with an error" : NULL;
    s_launched = s_clock;
    if (!s_why) go_back();
    return !s_why && took > (uint32_t)quit * 1000;
}

/* ---- a frame ------------------------------------------------------------- */

static bool     s_still;
static uint32_t s_meter_us, s_meter_max, s_graph_t, s_graph_max;
static uint64_t s_ui_us;

static void frame(void)
{
    ag_event_t e = {0};
    if (!ag_focused()) {
        mo_pause(true);
        while (!ag_focused() && !s_exit) {
            if (ag_poll_event(&e, 100)) take(&e);
        }
        mo_pause(false);
        mo_repaint();
    }
    if (s_dark && s_sheet.x > 0.002f) sheet_to(false); /* it is not to be there in the morning */
    else if (s_dark) {
        mo_light(false);
        while (s_dark && !s_exit && ag_focused()) {
            if (!ag_poll_event(&e, 500)) continue;
            if (e.type == AG_EV_QUIT) take(&e);
            if (e.type == AG_EV_KEY_DOWN || e.type == AG_EV_POINTER_DOWN) s_dark = false;
        }
        s_dark = false;
        mo_light(true);
        if (e.type == AG_EV_POINTER_DOWN) hand_down(-9, -9), s_hand.what = H_NOTHING, s_press = 0; /* it was for the light */
        mo_pause(false);
        mo_repaint();
    }
    if (s_still && !s_script) {
        /* nothing moves: wait for a hand, or for the next second */
        if (ag_poll_event(&e, 200)) take(&e);
    }
    mo_wait(s_still);
    while (ag_poll_event(&e, 0)) take(&e);
    hand_silent();

    const uint32_t t0 = mo_now();
    const float dt = (float)mo_steps() / 60;
    s_clock += dt / s_slow;
    s_moving = false;
    read_clock();

    for (int i = 1; i <= s_depth; i++) {
        level_t *l = &s_l[i];
        const bool held = s_hand.down && (s_hand.what == H_BACK || s_hand.what == H_HOME || s_hand.what == H_UP);
        if (!held || i != top_level()) run(&l->p, &F_OPEN);
        scroll_run(l);
    }
    if (s_depth && s_l[s_depth].closing && s_l[s_depth].p.x < 0.004f) s_depth--; /* home: it is the card again */
    if (s_depth && s_l[s_depth].scr == S_LAUNCH && !s_l[s_depth].closing && !s_script && s_l[s_depth].p.x > 0.999f) {
        if (!s_why && s_clock - s_launched > 0.55f) (void)start_program(s_l[s_depth].arg, false);
        else if (s_why && s_clock - s_launched > 2.5f) go_back();
    }
    if (!s_hand.down || s_hand.what != H_SHEET) run(&s_sheet, &F_OPEN);
    run(&s_pressed, &F_PRESS);
    for (int i = 0; i < T_COUNT; i++) run(&s_knob[i], &F_MOVE);
    run(&s_dot, &F_MOVE);
    const uint32_t ac = k_accent[s_acc];
    const float k = 1 - mo_exp(-9 * dt / s_slow);
    const float r = (float)(ac >> 16), g = (float)(ac >> 8 & 255), b = (float)(ac & 255);
    if (mo_abs(s_ar - r) + mo_abs(s_ag - g) + mo_abs(s_ab - b) < 3) s_ar = r, s_ag = g, s_ab = b;
    else s_ar += (r - s_ar) * k, s_ag += (g - s_ag) * k, s_ab += (b - s_ab) * k, s_moving = true;

    if (mo_now() - s_graph_t > 100000 && (s_moving || s_graph_max)) {
        s_graph_t = mo_now();
        s_graph[s_graph_at] = (uint16_t)s_graph_max;
        s_graph_at = (s_graph_at + 1) % GRAPH, s_graph_max = 0;
    }

    mo_begin();
    draw_all();
    if (s_on[T_METER]) {
        static char m[20] = "";
        if (mo_now() - s_meter_us > 500000) {
            s_meter_us = mo_now();
            if (s_meter_max) snprintf(m, sizeof(m), "%u.%u ms", (unsigned)(s_meter_max / 1000), (unsigned)(s_meter_max / 100 % 10));
            s_meter_max = 0;
        }
        mo_box(4, 124, 3, 72, 20, 10, 0x000000, 0.7f);
        mo_text(5, &f_small, m, 160, 17, 0xFFFFFF, 1, 1);
    }
    if (s_hand.left > 0 && !s_hand.down) {
        s_hand.left -= dt;
        const float a = mo_min(s_hand.left * 2, 1);
        mo_box(6, s_hand.x - 6, s_hand.y - 6, 12, 12, 6, 0x000000, a * 0.6f);
        mo_box(7, s_hand.x - 4, s_hand.y - 4, 8, 8, 4, 0xFFFFFF, a);
        s_moving = true;
    }
    s_ui_us += mo_now() - t0;
    if (mo_end()) {
        const uint32_t us = mo_stats.last_us;
        if (us > s_meter_max) s_meter_max = us;
        if (us > s_graph_max) s_graph_max = us;
        s_still = false;
    } else {
        s_still = !s_moving && !s_hand.down;
    }
}

/* ---- by itself: the demonstration and the measurement -------------------- */

static void play(uint32_t ms)
{
    const uint32_t end = ag_millis() + ms;
    while (!s_exit && (int32_t)(end - ag_millis()) > 0) frame();
}

/* A finger that is not there: along a line, let go on the move. */
static void swipe(float x0, float y0, float x1, float y1, uint32_t ms)
{
    s_ghost = true;
    const uint32_t t0 = mo_beat();
    hand_down(x0, y0);
    for (;;) {
        const float t = (float)(mo_beat() - t0) / 1000 / (float)ms;
        hand_move(mo_mix(x0, x1, t), mo_mix(y0, y1, t));
        if (t >= 1 || s_exit) break;
        frame();
    }
    hand_up();
    s_ghost = false;
}

typedef struct { uint8_t op; int16_t a; uint16_t ms; } step_t;
enum { O_WAIT, O_OPEN, O_BACK, O_RUN, O_UP, O_DOWN, O_KEY, O_ACCENT, O_TOGGLE, O_MINUTE, O_SHEET, O_HOME };

/* The demonstration is a finger's: what it opens is pressed first. */
static void touch(uint32_t key)
{
    if (!s_demo) return;
    s_keys = false;
    press(key);
    play(110);
    s_pressed.to = 0;
}

/* The next program that can play by itself, really started. */
static void play_one(void)
{
    static int next;
    int i = -1;
    for (int k = 0; k < s_progs && i < 0; k++)
        if (s_prog[(next + k) % s_progs].demo[0]) i = (next + k) % s_progs;
    if (i < 0) return;
    next = i + 1;
    show_item(find_item(KEY(A_RUN, i)));
    play(700);
    if (!s_demo) return;
    touch(KEY(A_RUN, i));
    open_screen(S_LAUNCH, i);
    play(1300);
    /* somebody left it before its time: that is a hand */
    if (s_demo && !start_program(i, true) && !s_why) s_demo = false;
    play(s_why ? 2500 : 700);
    if (s_why) go_back(), play(600);
}

static void go(step_t s)
{
    switch (s.op) {
        case O_OPEN: touch(KEY(A_OPEN, s.a)); open_screen(s.a, 0); break;
        case O_BACK: touch(KEY(A_BACK, 0)); go_back(); break;
        case O_RUN:
            if (s_demo) { play_one(); break; }
            touch(KEY(A_RUN, s.a)); open_screen(S_LAUNCH, s.a); break;
        case O_UP: swipe(160, 190, 160, 190 - (float)s.a, 130); break;
        case O_DOWN: swipe(160, 80, 160, 80 + (float)s.a, 130); break;
        case O_SHEET: if (s.a) swipe(160, 6, 160, 130, 170); else swipe(160, 200, 160, 60, 170); break;
        case O_HOME: swipe(160, 236, 160, 110, 170); break;
        case O_KEY: { const bool d = s_demo; key_down((uint16_t)s.a); s_demo = d; break; }
        case O_ACCENT: touch(KEY(A_ACCENT, s.a)); act(KEY(A_ACCENT, s.a)); break;
        case O_TOGGLE: touch(KEY(A_TOGGLE, s.a)); act(KEY(A_TOGGLE, s.a)); break;
        case O_MINUTE: digit(3, s_digit[3].now == '9' ? '0' : (char)(s_digit[3].now + 1)); break;
        default: break;
    }
    play(s.ms);
}

static void demo(void)
{
    static const step_t K[] = {
        {O_WAIT, 0, 1800}, {O_MINUTE, 0, 1200}, {O_OPEN, S_PROGRAMS, 1300}, {O_UP, 90, 1200}, {O_DOWN, 90, 1100},
        {O_RUN, 0, 0}, {O_RUN, 0, 0}, {O_BACK, 0, 900}, {O_OPEN, S_SETTINGS, 1200}, {O_ACCENT, 3, 700},
        {O_ACCENT, 1, 700}, {O_TOGGLE, T_24H, 600}, {O_TOGGLE, T_24H, 700}, {O_ACCENT, 0, 700}, {O_BACK, 0, 260},
        {O_OPEN, S_SETTINGS, 700}, {O_BACK, 0, 900}, {O_OPEN, S_SYSTEM, 1500}, {O_UP, 80, 1200}, {O_HOME, 0, 1000},
        {O_SHEET, 1, 1200}, {O_ACCENT, 4, 900}, {O_ACCENT, 0, 700}, {O_SHEET, 0, 1100},
    };
    s_script = true; /* it starts programs itself */
    for (size_t i = 0; s_demo && !s_exit; i = (i + 1) % (sizeof(K) / sizeof(K[0]))) go(K[i]);
    s_script = false;
}

#define OUT_MAX 4096
static char *s_out;
static int   s_out_n;
static void out(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    const int n = vsnprintf(s_out + s_out_n, (size_t)(OUT_MAX - s_out_n), f, ap);
    va_end(ap);
    if (n > 0) s_out_n = s_out_n + n < OUT_MAX ? s_out_n + n : OUT_MAX - 1;
}

typedef struct { char name[12]; uint16_t *px; } shot_t;
static shot_t s_shot[12];
static int    s_shots;
static void shot(const char *name)
{
    if (!mo_shadow || s_shots >= 12) return;
    const size_t n = (size_t)(mo_w * mo_h) * 2;
    shot_t *s = &s_shot[s_shots];
    if (!(s->px = ag_malloc(n))) return;
    memcpy(s->px, mo_shadow, n);
    ag_strlcpy(s->name, name, sizeof(s->name));
    s_shots++;
}

static void scene(const char *name, const char *pic, const step_t *k, int n)
{
    play(250);
    mo_stats.reset = true, s_ui_us = 0;
    for (int i = 0; i < n; i++) go(k[i]);
    const mo_stats_t s = mo_stats;
    if (!s.drawn) { out("%-22s nothing drawn\n", name); return; }
    static uint16_t *t;
    const int c = (int)(s.drawn < MO_TIMES ? s.drawn : MO_TIMES);
    if (!t && !(t = mo_get(MO_TIMES * 2))) return;
    memcpy(t, mo_times, (size_t)c * 2);
    for (int g = c / 2; g; g /= 2)
        for (int i = g; i < c; i++)
            for (int j = i - g; j >= 0 && t[j] > t[j + g]; j -= g) { const uint16_t x = t[j]; t[j] = t[j + g], t[j + g] = x; }
    int over = 0;
    for (int i = 0; i < c; i++) over += t[i] > mo_period();
#define MS(x) (unsigned)((x) / 1000), (unsigned)((x) / 100 % 10)
    out("%-22s %4u %4u %4u %4d %3u.%u %3u.%u %3u.%u %3u.%u %3u.%u %2u.%u %2u.%u %3u%% %4u %4u\n", name, (unsigned)s.ticks,
        (unsigned)s.drawn, (unsigned)s.skipped, (unsigned)s.slow, MS(t[c / 2]), MS(t[c * 95 / 100]), MS(t[c - 1]),
        MS(s.draw_us / s.drawn), MS(s.send_us / s.drawn), MS(s.build_us / s.ticks), MS((uint32_t)s_ui_us / s.ticks),
        (unsigned)((uint64_t)s.px * 100 / s.drawn / (uint32_t)(mo_w * mo_h)), (unsigned)s.torn, (unsigned)s.off_us);
    if (pic) shot(pic);
}
#define SCENE(name, pic, ...) do { static const step_t k[] = {__VA_ARGS__}; scene(name, pic, k, sizeof(k) / sizeof(k[0])); } while (0)

static void bench(void)
{
    if (!(s_out = mo_get(OUT_MAX)) || !mo_times) return;
    s_script = true;
    play(600);
    shot("home");
    out("%-22s tick drwn skip slow   med   p95   max  draw  send diff   ui  scr torn  off (ms, us)\n", "scene");
    ag_meminfo_t m;
    ag_meminfo(&m);
    out("a frame of the panel: %u us; free %u KB fast, %u of %u KB of the arena\n", (unsigned)mo_period(),
        (unsigned)(m.fast_free / 1024), (unsigned)(m.arena_free / 1024), (unsigned)(m.arena_total / 1024));
    SCENE("a new minute", NULL, {O_MINUTE, 0, 900}, {O_MINUTE, 0, 900});
    SCENE("home: the ring", "ring", {O_KEY, AG_KEY_RIGHT, 300}, {O_KEY, AG_KEY_RIGHT, 300}, {O_KEY, AG_KEY_RIGHT, 300}, {O_KEY, AG_KEY_LEFT, 500});
    s_keys = false;
    SCENE("home -> programs", "programs", {O_OPEN, S_PROGRAMS, 900});
    SCENE("programs, scrolling", "scrolled", {O_UP, 90, 900}, {O_DOWN, 90, 900}, {O_UP, 110, 900});
    SCENE("programs: the ring", NULL, {O_KEY, AG_KEY_RIGHT, 300}, {O_KEY, AG_KEY_DOWN, 300}, {O_KEY, AG_KEY_RIGHT, 300}, {O_KEY, AG_KEY_UP, 500});
    s_keys = false;
    SCENE("a program opens", "launch", {O_RUN, 5, 700});
    SCENE("  and closes", NULL, {O_BACK, 0, 900});
    SCENE("programs -> home", NULL, {O_BACK, 0, 900});
    SCENE("home -> settings", "settings", {O_OPEN, S_SETTINGS, 900});
    SCENE("switches, colour", NULL, {O_ACCENT, 3, 500}, {O_TOGGLE, T_METER, 500}, {O_TOGGLE, T_METER, 500}, {O_ACCENT, 0, 500});
    SCENE("turned round", "half", {O_BACK, 0, 120}, {O_OPEN, S_SETTINGS, 120}, {O_BACK, 0, 120}, {O_OPEN, S_SETTINGS, 120}, {O_BACK, 0, 150});
    play(700);
    SCENE("home -> system", "system", {O_OPEN, S_SYSTEM, 1100});
    SCENE("system -> home", NULL, {O_BACK, 0, 900});
    SCENE("the panel comes down", "sheet", {O_SHEET, 1, 900});
    SCENE("  and goes", NULL, {O_SHEET, 0, 900});
    SCENE("up: programs", NULL, {O_UP, 120, 900});
    SCENE("home by the edge", NULL, {O_HOME, 0, 900});
    mo_all = true;
    SCENE("whole glass, programs", NULL, {O_OPEN, S_PROGRAMS, 900}, {O_BACK, 0, 900});
    mo_two_cores = false;
    SCENE("  the same, one core", NULL, {O_OPEN, S_PROGRAMS, 900}, {O_BACK, 0, 900});
    mo_two_cores = true, mo_all = false;
    s_script = false;
}

/* The console is forty columns and repaints itself; the cable carries bytes. */
static void put(const void *p, size_t n)
{
    for (const char *c = p; n;) {
        const int32_t k = ag_api()->con->wire_write(c, n < 1024 ? n : 1024);
        if (k <= 0) return;
        c += k, n -= (size_t)k;
    }
}
static void send_results(void)
{
    const ag_con_api_t *con = ag_api()->con;
    ag_print("glide: results ready\n");
    ag_delay(400);
    char c;
    if (!AG_HAS(con, wire_open) || con->wire_open(921600) != AG_OK) return;
    if (con->wire_read(&c, 1, 8000) == 1) {
        const uint32_t head[3] = {0x31444C47u, (uint32_t)s_out_n, (uint32_t)s_shots};
        put(head, sizeof(head)), put(s_out, (size_t)s_out_n);
        for (int i = 0; i < s_shots; i++) put(s_shot[i].name, 12), put(s_shot[i].px, (size_t)(mo_w * mo_h) * 2);
        ag_delay(100);
    }
    (void)con->wire_close();
}

int ag_main(int argc, char **argv)
{
    bool measure = false, pictures = false;
    const char *back = NULL;
    if (argc > 0) ag_strlcpy(s_self, argv[0], sizeof(s_self));
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "bench")) measure = true;
        if (!strcmp(argv[i], "shots")) measure = pictures = true;
        if (!strcmp(argv[i], "nosync")) mo_sync = false;
        if (!strcmp(argv[i], "demo")) s_demo = true;
        if (!strncmp(argv[i], "/back:", 6)) back = argv[i] + 6;
    }
    ag_meminfo_t m;
    ag_meminfo(&m);
    if (m.arena_total < 512 * 1024) s_room = 24;
    s_prog = ag_malloc_caps(sizeof(program_t) * (size_t)s_room, AG_MEM_ZERO);
    if (!s_prog) { ag_print("glide: no memory\n"); return 1; }
    ag_sysinfo_get(&s_sys);
    ag_fsinfo_t fs;
    if (ag_mountinfo("A:", &fs) == AG_OK) s_card_free = fs.free, s_card_total = fs.total;
    find_programs();
    if (!mo_open() || mo_w != 320 || mo_h != 240) {
        ag_print("glide: wants a 320x240 screen and 40 KB of fast memory\n");
        ag_gfx_release();
        return 1;
    }
    if (measure && !mo_times) mo_times = mo_get(MO_TIMES * 2);
    if (pictures) mo_shadow = ag_malloc_caps((size_t)(mo_w * mo_h) * 2, AG_MEM_ZERO);
    mo_font_t *const fonts[4] = {&f_clock, &f_title, &f_body, &f_small};
    for (int i = 0; i < 4; i++) mo_keep_font(fonts[i]);
    for (int i = 0; i < ICONS * 2; i++) mo_keep_mask(&g_icon[i / 2][i % 2]);
    feels();
    s_ar = (float)(k_accent[0] >> 16), s_ag = (float)(k_accent[0] >> 8 & 255), s_ab = (float)(k_accent[0] & 255);
    mo_set(&s_knob[T_24H], 1);
    if (back) come_back(back), s_ar = (float)(k_accent[s_acc] >> 16), s_ag = (float)(k_accent[s_acc] >> 8 & 255), s_ab = (float)(k_accent[s_acc] & 255);
    s_home_can = AG_HAS(ag_api()->proc, keep_edges);
    s_on[T_HOME] = s_home_can && home_is_me(), mo_set(&s_knob[T_HOME], s_on[T_HOME] ? 1 : 0);
    if (measure) bench();
    if (s_demo) demo();
    while (!s_exit && !measure) frame();
    mo_close();
    if (s_left) return 0;
    ag_print("\x1b[?25h");
    if (measure && s_out) send_results();
    return 0;
}
