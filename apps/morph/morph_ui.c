/* MORPH - the screen.  See morph_ui.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0 */
#include "morph_ui.h"

#include <argon/keys.h>
#include <stddef.h>

#include "mg_font.h"
#include "wt_math.h"

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
#define BG RGB(13, 17, 23)
#define PANEL RGB(27, 34, 44)
#define EDGE RGB(56, 68, 84)
#define TEXT RGB(232, 236, 240)
#define DIM RGB(140, 152, 168)
#define MINT RGB(70, 214, 168)
#define AMBER RGB(246, 176, 74)
#define LILAC RGB(178, 156, 246)
#define BLUE RGB(96, 160, 255)
#define RED RGB(240, 92, 84)
#define L(ru, enn) (u->en ? (enn) : (ru))
#define SMALL (&mg_font_small)
#define BOLD (&mg_font_bold)
#define R(x, y, w, h) ((mui_rect){ (int16_t)(x), (int16_t)(y), (int16_t)(w), (int16_t)(h) })
#define KEYS_Y 203

typedef struct { uint16_t *px; mui_rect r; } band;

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
static void box(const band *b, mui_rect r, uint16_t c) /* corners taken off */
{
    if (r.h < 6) { fill(b, r.x, r.y, r.w, r.h, c); return; }
    fill(b, r.x + 2, r.y, r.w - 4, 1, c); fill(b, r.x + 1, r.y + 1, r.w - 2, 1, c);
    fill(b, r.x, r.y + 2, r.w, r.h - 4, c);
    fill(b, r.x + 1, r.y + r.h - 2, r.w - 2, 1, c); fill(b, r.x + 2, r.y + r.h - 1, r.w - 4, 1, c);
}
static void frame(const band *b, mui_rect r, uint16_t line, uint16_t in)
{
    box(b, r, line);
    box(b, R(r.x + 1, r.y + 1, r.w - 2, r.h - 2), in);
}
static void disc(const band *b, int cx, int cy, int r, uint16_t c)
{
    for (int j = -r; j <= r; j++) { int i = 0; while ((i + 1) * (i + 1) + j * j <= r * r + r / 2) i++; fill(b, cx - i, cy + j, 2 * i + 1, 1, c); }
}
static const mg_glyph *glyph(const mg_font *f, const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    int cp = *p++;
    if (cp >= 0xE0 && p[0] && p[1]) { cp = (cp & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (cp >= 0xC0 && *p) cp = (cp & 31) << 6 | (*p++ & 63);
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
static int text_to(const band *b, const mg_font *f, int x, int y, int x1, const char *s, uint16_t c)
{
    if (x1 > b->r.x + b->r.w) x1 = b->r.x + b->r.w;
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
                if (t && xx >= 0 && xx < x1 - b->r.x) { uint16_t *o = &b->px[yy * b->r.w + xx]; *o = blend(*o, c, t); }
            }
        }
        x += g->adv;
    }
    return x;
}
static int text(const band *b, const mg_font *f, int x, int y, const char *s, uint16_t c) { return text_to(b, f, x, y, MUI_W, s, c); }
static void center(const band *b, const mg_font *f, mui_rect r, int dy, const char *s, uint16_t c)
{
    const int w = width(f, s);
    text_to(b, f, w <= r.w ? r.x + (r.w - w) / 2 : r.x + 2, r.y + dy, r.x + r.w, s, c);
}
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
static int in(mui_rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static int cull(const band *b, mui_rect r) { return r.x >= b->r.x + b->r.w || r.y >= b->r.y + b->r.h || r.x + r.w <= b->r.x || r.y + r.h <= b->r.y; }
static size_t len(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

/* ---- words --------------------------------------------------------------- */

typedef struct { const char *ru, *en; } word;
#define W(i, t) L((t)[i].ru, (t)[i].en)
static const word k_page[MP_N] = { { "Звук", "Sound" }, { "Осц", "Osc" }, { "Фильтр", "Filter" }, { "Огиб", "Env" }, { "LFO", "LFO" }, { "Матр", "Matrix" }, { "Эфф", "FX" } };
static const word k_osc[WT_OSCP] = { { "вкл", "on" }, { "громк", "level" }, { "пан", "pan" }, { "путь", "route" }, { "октава", "octave" }, { "полут", "semi" }, { "точно", "fine" }, { "форма", "shape" }, { "голоса", "unison" }, { "расстр", "detune" }, { "смесь", "blend" }, { "шир", "width" }, { "фаза", "phase" }, { "случай", "random" }, { "искаж", "warp" }, { "сила", "amount" } };
static const word k_sub[] = { { "вкл", "on" }, { "волна", "wave" }, { "октава", "octave" }, { "громк", "level" }, { "путь", "route" }, { "вкл", "on" }, { "вид", "kind" }, { "громк", "level" }, { "пан", "pan" }, { "путь", "route" }, { "тон", "pitch" }, { "по кл.", "by key" }, { "петля", "loop" }, { "старт", "start" }, { "нота", "root" } };
static const word k_filt[WT_FILTP] = { { "вкл", "on" }, { "тип", "type" }, { "срез", "cutoff" }, { "резон", "reson" }, { "драйв", "drive" }, { "по кл.", "by key" }, { "смесь", "mix" } };
static const word k_env[WT_ENVP] = { { "ждать", "delay" }, { "атака", "attack" }, { "держать", "hold" }, { "спад", "decay" }, { "уровень", "sustain" }, { "затух", "release" } };
static const word k_lfo[WT_LFOP] = { { "скор", "rate" }, { "темп", "sync" }, { "доля", "beats" }, { "режим", "mode" }, { "рост", "rise" }, { "фаза", "phase" } };
static const word k_all[] = { { "громк", "volume" }, { "пан", "pan" }, { "тон", "pitch" }, { "голоса", "voices" }, { "режим", "mode" }, { "глайд", "glide" }, { "питч", "bend" }, { "удар", "touch" }, { "темп", "tempo" } };
static const word k_fx[] = { /* from WP_D_ON on */
    { "вкл", "on" }, { "вид", "kind" }, { "драйв", "drive" }, { "тон", "tone" }, { "смесь", "mix" },
    { "вкл", "on" }, { "скор", "rate" }, { "глуб", "depth" }, { "задерж", "delay" }, { "возвр", "feedb" }, { "смесь", "mix" },
    { "вкл", "on" }, { "скор", "rate" }, { "глуб", "depth" }, { "частота", "freq" }, { "возвр", "feedb" }, { "смесь", "mix" },
    { "вкл", "on" }, { "Гц низ", "low Hz" }, { "дБ низ", "low dB" }, { "Гц верх", "high Hz" }, { "дБ верх", "high dB" },
    { "вкл", "on" }, { "темп", "sync" }, { "доля", "beats" }, { "время", "time" }, { "повтор", "feedb" }, { "ширина", "width" }, { "тон", "tone" }, { "смесь", "mix" },
    { "вкл", "on" }, { "размер", "size" }, { "длина", "decay" }, { "глухо", "damp" }, { "отступ", "pre" }, { "смесь", "mix" },
    { "вкл", "on" }, { "сила", "amount" } };
static const word k_fxname[] = { { "Искажение", "Drive" }, { "Хорус", "Chorus" }, { "Фазер", "Phaser" }, { "Эквал.", "EQ" }, { "Эхо", "Echo" }, { "Зал", "Reverb" }, { "Сжатие", "Comp" } };
static const uint8_t k_fxat[8] = { WP_D_ON, WP_C_ON, WP_H_ON, WP_Q_ON, WP_Y_ON, WP_R_ON, WP_K_ON, WT_NP };

static const word k_route[] = { { "Ф1", "F1" }, { "Ф2", "F2" }, { "1+2", "1+2" }, { "мимо", "past" } };
static const word k_warp[] = { { "нет", "off" }, { "синхр", "sync" }, { "мягк.с", "s.sync" }, { "изг +", "bend+" }, { "изг -", "bend-" }, { "ШИМ", "PWM" }, { "зерк", "mirror" }, { "ЧМ", "FM" }, { "ЧМ саб", "FM sub" }, { "АМ", "AM" }, { "кольц", "ring" } };
static const word k_shape[] = { { "синус", "sine" }, { "треуг", "tri" }, { "пила", "saw" }, { "прямоуг", "square" } };
static const word k_noise[] = { { "белый", "white" }, { "розов", "pink" }, { "бурый", "brown" }, { "треск", "dust" }, { "ступен", "steps" }, { "файл", "file" } };
static const word k_ftype[] = { { "ФНЧ 12", "LP 12" }, { "ФНЧ 24", "LP 24" }, { "ПФ 12", "BP 12" }, { "ПФ 24", "BP 24" }, { "ФВЧ 12", "HP 12" }, { "ФВЧ 24", "HP 24" }, { "вырез", "notch" }, { "пик", "peak" }, { "лестн", "ladder" }, { "греб +", "comb +" }, { "греб -", "comb -" }, { "фазер", "phaser" }, { "голос", "vowel" } };
static const word k_lmode[] = { { "свой", "free" }, { "с нотой", "note" }, { "раз", "once" } };
static const word k_mode[] = { { "аккорд", "poly" }, { "один", "mono" }, { "легато", "legato" } };
static const word k_drive[] = { { "мягко", "soft" }, { "жёстко", "hard" }, { "лампа", "tube" }, { "склад", "fold" }, { "биты", "bits" } };
static const word k_src[WT_NSRC] = { { "нет", "none" }, { "огиб 1", "env 1" }, { "огиб 2", "env 2" }, { "огиб 3", "env 3" }, { "LFO 1", "LFO 1" }, { "LFO 2", "LFO 2" }, { "LFO 3", "LFO 3" }, { "LFO 4", "LFO 4" }, { "удар", "veloc." }, { "нота", "note" }, { "колесо", "wheel" }, { "питч", "bend" }, { "нажим", "touch" }, { "случай", "random" }, { "мак 1", "mac 1" }, { "мак 2", "mac 2" }, { "мак 3", "mac 3" }, { "мак 4", "mac 4" }, { "через 1", "every 2" } };
static const word k_cat[WT_NCAT + 1] = { { "Басы", "Bass" }, { "Соло", "Lead" }, { "Пэды", "Pads" }, { "Клавиши", "Keys" }, { "Эффекты", "Effects" }, { "Мои", "Mine" } };
static const word k_lshape[6] = { { "синус", "sine" }, { "треуг", "tri" }, { "вверх", "up" }, { "вниз", "down" }, { "прям", "square" }, { "жребий", "random" } };
/* groups of numbers, for the list of targets */
static const struct { uint8_t from, to; word w, brief; } k_group[] = {
    { WP_A_ON, WP_B_ON, { "Осц A", "Osc A" }, { "A", "A" } }, { WP_B_ON, WP_SUB_ON, { "Осц B", "Osc B" }, { "B", "B" } }, { WP_SUB_ON, WP_NOI_ON, { "Саб", "Sub" }, { "саб", "sub" } }, { WP_NOI_ON, WP_F1_ON, { "Шум", "Noise" }, { "шум", "noise" } },
    { WP_F1_ON, WP_F2_ON, { "Фильтр 1", "Filter 1" }, { "Ф1", "F1" } }, { WP_F2_ON, WP_PARALLEL, { "Фильтр 2", "Filter 2" }, { "Ф2", "F2" } },
    { WP_E1_DLY, WP_E2_DLY, { "Огиб 1", "Env 1" }, { "о1", "e1" } }, { WP_E2_DLY, WP_E3_DLY, { "Огиб 2", "Env 2" }, { "о2", "e2" } }, { WP_E3_DLY, WP_L1_RATE, { "Огиб 3", "Env 3" }, { "о3", "e3" } },
    { WP_L1_RATE, WP_M1, { "LFO", "LFO" }, { "L", "L" } }, { WP_VOL, WP_D_ON, { "Общее", "Whole" }, { "", "" } },
    { WP_D_ON, WP_C_ON, { "Искажение", "Drive" }, { "иск", "drv" } }, { WP_C_ON, WP_H_ON, { "Хорус", "Chorus" }, { "хор", "cho" } }, { WP_H_ON, WP_Q_ON, { "Фазер", "Phaser" }, { "фаз", "pha" } }, { WP_Q_ON, WP_Y_ON, { "Эквал.", "EQ" }, { "экв", "eq" } }, { WP_Y_ON, WP_R_ON, { "Эхо", "Echo" }, { "эхо", "echo" } }, { WP_R_ON, WT_NP, { "Зал", "Reverb" }, { "зал", "rev" } } };
#define NGROUP ((int)(sizeof k_group / sizeof k_group[0]))

static const char *name_of(const mui *u, int p)
{
    if (p < WP_SUB_ON) return W(p % WT_OSCP, k_osc);
    if (p < WP_F1_ON) return W(p - WP_SUB_ON, k_sub);
    if (p < WP_PARALLEL) return W((p - WP_F1_ON) % WT_FILTP, k_filt);
    if (p == WP_PARALLEL) return L("рядом", "side by");
    if (p < WP_L1_RATE) return W((p - WP_E1_DLY) % WT_ENVP, k_env);
    if (p < WP_M1) return W((p - WP_L1_RATE) % WT_LFOP, k_lfo);
    if (p < WP_VOL) return W(p - WP_M1 + WS_M1, k_src);
    if (p < WP_D_ON) return W(p - WP_VOL, k_all);
    return W(p - WP_D_ON, k_fx);
}
static void full_name(const mui *u, int p, char *o)
{
    for (int g = 0; g < NGROUP; g++) if (p >= k_group[g].from && p < k_group[g].to) {
        o = put(o, L(k_group[g].brief.ru, k_group[g].brief.en));
        if (g == 9) o = num(o, (p - WP_L1_RATE) / WT_LFOP + 1);
        if (g != 10) o = put(o, " ");
        break;
    }
    (void)put(o, name_of(u, p));
}
static int choices(const mui *u, int p, const char **w) /* the words of a number that is a choice; 0 if it is none */
{
    const word *k = NULL;
    int         n = wt_params[p].most + 1;
    if (wt_params[p].kind != WK_ENUM) return 0;
    if (p < WP_SUB_ON) k = p % WT_OSCP == WP_A_WARP ? k_warp : k_route;
    else if (p == WP_SUB_SHAPE) k = k_shape;
    else if (p == WP_NOI_TYPE) k = k_noise;
    else if (p == WP_SUB_ROUTE || p == WP_NOI_ROUTE) k = k_route;
    else if (p == WP_F1_TYPE || p == WP_F2_TYPE) k = k_ftype;
    else if (p == WP_MODE) k = k_mode;
    else if (p == WP_D_TYPE) k = k_drive;
    else if (p < WP_M1 && (p - WP_L1_RATE) % WT_LFOP == WP_L1_MODE - WP_L1_RATE) k = k_lmode;
    for (int i = 0; i < n && w; i++) w[i] = k ? W(i, k) : wt_div_name[i];
    return n;
}
static char *tenths(char *o, float x) /* two figures that say something */
{
    if (x >= 9.95f) return num(o, (int)(x + 0.5f));
    const int v = (int)(x * 10 + 0.5f);
    o = num(o, v / 10); *o++ = '.'; *o++ = (char)('0' + v % 10); *o = 0;
    return o;
}
static void value_of(const mui *u, int p, char *o)
{
    const int   v = u->s->p.v[p];
    const char *w[16];
    switch (wt_params[p].kind) {
    case WK_ENUM: (void)choices(u, p, w); (void)put(o, w[lim(v, 0, wt_params[p].most)]); break;
    case WK_ONOFF: (void)put(o, v ? L("да", "on") : L("нет", "off")); break;
    case WK_PCT: (void)num(o, (v + 5) / 10); break;
    case WK_BI: (void)num(o, v / 10); break;
    case WK_TIME: { const float t = wt_time_s(v); if (t < 0.9995f) o = num(o, (int)(t * 1000 + 0.5f)); else { o = tenths(o, t); (void)put(o, L("с", "s")); } break; }
    case WK_FREQ: { const float f = wt_freq_hz(v); if (f < 999.5f) (void)num(o, (int)(f + 0.5f)); else { o = tenths(o, f * 0.001f); (void)put(o, L("к", "k")); } break; }
    case WK_RATE: { const float f = wt_rate_hz(v); if (f < 0.995f) { *o++ = '.'; const int c = (int)(f * 100 + 0.5f); *o++ = (char)('0' + c / 10); *o++ = (char)('0' + c % 10); *o = 0; } else (void)tenths(o, f); break; }
    case WK_DB: if (v < 0) *o++ = '-'; (void)tenths(o, (float)(v < 0 ? -v : v) * 0.1f); break;
    case WK_NOTE: { static const char *const n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; (void)num(put(o, n[v % 12]), v / 12 - 1); break; }
    default: (void)num(o, v);
    }
}
static uint16_t color_of(int p)
{
    if (p < WP_B_ON) return MINT;
    if (p < WP_SUB_ON) return AMBER;
    if (p < WP_F1_ON) return LILAC;
    if (p >= WP_F2_ON && p < WP_PARALLEL) return AMBER;
    if (p >= WP_E1_DLY && p < WP_L1_RATE) { const int k = (p - WP_E1_DLY) / WT_ENVP; return k == 0 ? MINT : k == 1 ? AMBER : LILAC; }
    if (p >= WP_L1_RATE && p < WP_VOL) return BLUE;
    return MINT;
}

/* ---- what is on the screen ----------------------------------------------- */

enum { I_KNOB = 1, I_TOG, I_ENUM, I_BTN, I_TAB, I_KEYS, I_SCOPE, I_WAVE, I_CURVE, I_ENV, I_LFO, I_LABEL, I_SLOT, I_DEPTH, I_FXROW, I_PICK, I_TYPE, I_TEXT, I_LOOK };
/* buttons */
enum { B_PREV = 1, B_NEXT, B_NAME, B_SAVE, B_NEW, B_OCTM, B_OCTP, B_SETUP, B_SUBTAB, B_TPREV = 12, B_TNEXT, B_TABLES, B_FORMULA, B_WAVES, B_ASSIGN, B_SHAPE, B_STEPS = 24, B_ROWS, B_SRC = 32, B_DST, B_BI, B_VIA,
       B_CLOSE = 40, B_MODE, B_OK, B_LEFT, B_RIGHT, B_BACK, B_CLEAR, B_LANG, B_QUIT, B_CYCLE, B_SAMPLE, B_MORE, B_KILL, B_INFO, B_INFO2, B_INFO3, B_STATE, B_OCT };

static void add(mui *u, int kind, int id, int v, mui_rect r)
{
    if (u->n < (int)(sizeof u->it / sizeof u->it[0])) u->it[u->n++] = (mui_item){ r, (uint8_t)kind, (int16_t)id, (int16_t)v };
}
static void cell(mui *u, int p, mui_rect r)
{
    add(u, wt_params[p].kind == WK_ONOFF ? I_TOG : wt_params[p].kind == WK_ENUM ? I_ENUM : I_KNOB, p, 0, r);
}
static void row(mui *u, const uint8_t *p, int n, int y, int w) { for (int i = 0; i < n; i++) if (p[i] != 255) cell(u, p[i], R(i * w, y, w, 46)); }

static const char k_calc[5][10][7] = { { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" }, { "+", "-", "*", "/", "^", "%", "(", ")", ",", "." }, { "x", "t", "w", "n", "k", "pi", "<", ">", "?", ":" },
    { "sin(", "cos(", "saw(", "tri(", "sqr(", "pulse(", "abs(", "sqrt(", "exp(", "fold(" }, { "rnd(", "mix(", "gauss(", "clamp(", "crush(", "sum(", "noise(", "<|", "<", ">" } };
static const char k_abc[4][11] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM_ <" };

static int grid_cols(int n) { return n <= 4 ? 2 : n <= 9 ? 3 : n <= 16 ? 4 : 5; }
static mui_rect grid(int i, int n)
{
    const int c = grid_cols(n), rows = (n + c - 1) / c, h = lim(152 / rows, 20, 36), w = 316 / c;
    return R(2 + i % c * w, 49 + i / c * h, w - 3, h - 3);
}
static void header(mui *u) { add(u, I_LABEL, 0, 0, R(4, 25, 230, 21)); add(u, I_BTN, B_CLOSE, 0, R(246, 25, 72, 22)); }

static void layout(mui *u)
{
    u->n = 0;
    for (int i = 0; i < MP_N; i++) add(u, I_TAB, i, 0, R(i * MUI_W / MP_N, 0, (i + 1) * MUI_W / MP_N - i * MUI_W / MP_N, 24));
    const int keys = u->over != MO_FORMULA && u->over != MO_NAME;
    if (keys) add(u, I_KEYS, 0, 0, R(0, KEYS_Y, MUI_W, MUI_H - KEYS_Y));
    switch (u->over) {
    case MO_CHOICE: { const int n = choices(u, u->what, NULL); header(u); for (int i = 0; i < n; i++) add(u, I_PICK, i, 0, grid(i, n)); return; }
    case MO_SOURCE: header(u); for (int i = 0; i < WT_NSRC; i++) add(u, I_PICK, i, 0, grid(i, WT_NSRC)); return;
    case MO_GROUP: header(u); for (int i = 0; i < NGROUP; i++) add(u, I_PICK, i, 0, grid(i, NGROUP)); return;
    case MO_TARGET: {
        int n = 0, k = 0;
        header(u);
        for (int p = k_group[u->group].from; p < k_group[u->group].to; p++) n += wt_params[p].full != 0;
        for (int p = k_group[u->group].from; p < k_group[u->group].to; p++) if (wt_params[p].full) add(u, I_PICK, p, 0, grid(k++, n));
        return;
    }
    case MO_TABLES: header(u); for (int i = 0; i < wt_nftables; i++) add(u, I_PICK, i, 0, R(2 + i % 3 * 106, 49 + i / 3 * 19, 104, 18)); return;
    case MO_WAVES:
        header(u);
        add(u, I_BTN, B_CYCLE, 0, R(120, 25, 122, 22));
        for (int i = 0; i < 12 && i + u->from < u->nfile; i++) add(u, I_PICK, i + u->from, 0, R(2 + i % 2 * 158, 49 + i / 2 * 21, 156, 20));
        if (!u->nfile) add(u, I_LABEL, 1, 0, R(8, 80, 304, 60));
        if (u->nfile > 12) add(u, I_BTN, B_MORE, 0, R(100, 178, 120, 22));
        return;
    case MO_PRESETS: {
        int k = 0, n = 0;
        for (int i = 0; i <= WT_NCAT; i++) add(u, I_BTN, B_SUBTAB, i, R(2, 27 + i * 25, 76, 23));
        add(u, I_BTN, B_CLOSE, 0, R(2, 179, 76, 22));
        if (u->cat < WT_NCAT) { for (int i = 0; i < wt_nfpresets; i++) if (wt_fpresets[i].cat == u->cat) { add(u, I_PICK, i, 0, R(82 + k % 2 * 119, 27 + k / 2 * 25, 117, 23)); k++; } }
        else {
            for (int i = u->from; i < u->nmine && n < 12; i++, n++) add(u, I_PICK, i, 0, R(82 + n % 2 * 119, 27 + n / 2 * 25, 117, 23));
            if (!u->nmine) add(u, I_LABEL, 2, 0, R(90, 80, 224, 60));
            if (u->nmine > 12) add(u, I_BTN, B_MORE, 0, R(82, 179, 117, 22));
            if (u->nmine) add(u, I_BTN, B_KILL, 0, R(201, 179, 117, 22));
        }
        return;
    }
    case MO_FORMULA:
        add(u, I_TEXT, 0, 0, R(2, 26, 316, 38));
        add(u, I_LOOK, 0, 0, R(2, 66, 100, 38));
        add(u, I_LABEL, 3, 0, R(104, 66, 214, 18));
        add(u, I_BTN, B_MODE, 0, R(104, 84, 74, 21)); add(u, I_BTN, B_CLOSE, 0, R(180, 84, 66, 21)); add(u, I_BTN, B_OK, 0, R(248, 84, 70, 21));
        for (int i = 0; i < 50; i++) add(u, I_TYPE, i, 0, R(i % 10 * 32, 107 + i / 10 * 26 + (i >= 30 ? 1 : 0), 31, 25));
        return;
    case MO_NAME:
        add(u, I_LABEL, 4, 0, R(4, 27, 312, 20));
        add(u, I_TEXT, 0, 0, R(2, 48, 316, 28));
        add(u, I_BTN, B_CLOSE, 0, R(2, 80, 150, 26)); add(u, I_BTN, B_OK, 0, R(156, 80, 162, 26));
        for (int i = 0; i < 40; i++) add(u, I_TYPE, 100 + i, 0, R(i % 10 * 32, 110 + i / 10 * 32, 31, 30));
        return;
    case MO_SETUP:
        header(u);
        add(u, I_BTN, B_LANG, 0, R(4, 50, 152, 26));
        row(u, (const uint8_t[]){ 255, 255, 255, 255, WP_VEL, WP_BEND, WP_PITCH, WP_PAN }, 8, 50, 40);
        add(u, I_BTN, B_INFO, 0, R(4, 98, 312, 20)); add(u, I_BTN, B_INFO2, 0, R(4, 118, 312, 20)); add(u, I_BTN, B_INFO3, 0, R(4, 138, 312, 20));
        add(u, I_BTN, B_QUIT, 0, R(4, 172, 312, 28));
        return;
    default: break;
    }
    const int tab = u->tab[u->page];
    switch (u->page) {
    case MP_HOME: {
        static const uint8_t m[4] = { WP_M1, WP_M2, WP_M3, WP_M4 }, k[8] = { WP_VOL, WP_POLY, WP_MODE, WP_GLIDE, WP_VEL, WP_BEND, WP_TEMPO, WP_PITCH };
        add(u, I_BTN, B_PREV, 0, R(2, 27, 34, 30)); add(u, I_BTN, B_NAME, 0, R(38, 27, 244, 30)); add(u, I_BTN, B_NEXT, 0, R(284, 27, 34, 30));
        add(u, I_SCOPE, 0, 0, R(2, 60, 154, 68));
        for (int i = 0; i < 4; i++) cell(u, m[i], R(160 + i * 40, 60, 40, 46));
        add(u, I_BTN, B_STATE, 0, R(160, 108, 158, 20));
        row(u, k, 8, 130, 40);
        add(u, I_BTN, B_SAVE, 0, R(2, 178, 72, 23)); add(u, I_BTN, B_NEW, 0, R(76, 178, 62, 23));
        add(u, I_BTN, B_OCTM, 0, R(140, 178, 34, 23)); add(u, I_BTN, B_OCT, 0, R(175, 178, 36, 23)); add(u, I_BTN, B_OCTP, 0, R(212, 178, 34, 23));
        add(u, I_BTN, B_SETUP, 0, R(248, 178, 70, 23));
        break;
    }
    case MP_OSC:
        for (int i = 0; i < 3; i++) add(u, I_BTN, B_SUBTAB, i, R(2 + i * 66, 26, 64, 23));
        if (tab < 2) {
            const int     o = tab * WT_OSCP;
            const uint8_t a[8] = { (uint8_t)(WP_A_POS + o), (uint8_t)(WP_A_WARP + o), (uint8_t)(WP_A_AMT + o), (uint8_t)(WP_A_UNI + o), (uint8_t)(WP_A_DET + o), (uint8_t)(WP_A_BLEND + o), (uint8_t)(WP_A_WIDTH + o), (uint8_t)(WP_A_LEVEL + o) };
            const uint8_t b[8] = { (uint8_t)(WP_A_OCT + o), (uint8_t)(WP_A_SEMI + o), (uint8_t)(WP_A_FINE + o), (uint8_t)(WP_A_PHASE + o), (uint8_t)(WP_A_RAND + o), (uint8_t)(WP_A_PAN + o), (uint8_t)(WP_A_ROUTE + o), 255 };
            add(u, I_WAVE, tab, 0, R(2, 51, 172, 58));
            add(u, I_BTN, B_ASSIGN, 100, R(202, 26, 116, 23));
            add(u, I_BTN, B_TABLES, 0, R(176, 51, 142, 26));
            add(u, I_BTN, B_TPREV, 0, R(176, 79, 28, 30)); add(u, I_BTN, B_TNEXT, 0, R(205, 79, 28, 30)); add(u, I_BTN, B_FORMULA, 0, R(234, 79, 42, 30)); add(u, I_BTN, B_WAVES, 0, R(277, 79, 41, 30));
            row(u, a, 8, 110, 40); row(u, b, 8, 156, 40);
            cell(u, WP_A_ON + o, R(280, 156, 40, 46));
        } else {
            row(u, (const uint8_t[]){ WP_SUB_ON, WP_SUB_SHAPE, WP_SUB_OCT, WP_SUB_LEVEL, WP_SUB_ROUTE }, 5, 54, 40);
            row(u, (const uint8_t[]){ WP_NOI_ON, WP_NOI_TYPE, WP_NOI_LEVEL, WP_NOI_PAN, WP_NOI_ROUTE, WP_NOI_PITCH, WP_NOI_KEY }, 7, 104, 40);
            row(u, (const uint8_t[]){ WP_NOI_LOOP, WP_NOI_START, WP_NOI_ROOT }, 3, 154, 40);
            add(u, I_BTN, B_SAMPLE, 0, R(126, 160, 190, 30));
            add(u, I_LABEL, 5, 0, R(204, 60, 112, 36));
        }
        break;
    case MP_FILT:
        add(u, I_CURVE, 0, 0, R(2, 26, 316, 80));
        for (int f = 0; f < 2; f++) { const int o = f * WT_FILTP; const uint8_t a[8] = { (uint8_t)(WP_F1_ON + o), (uint8_t)(WP_F1_TYPE + o), (uint8_t)(WP_F1_CUT + o), (uint8_t)(WP_F1_RES + o), (uint8_t)(WP_F1_DRIVE + o), (uint8_t)(WP_F1_KEY + o), (uint8_t)(WP_F1_MIX + o), (uint8_t)(f ? 255 : WP_PARALLEL) }; row(u, a, 8, 108 + f * 47, 40); }
        break;
    case MP_ENV:
        for (int i = 0; i < 3; i++) add(u, I_BTN, B_SUBTAB, i, R(2 + i * 58, 26, 56, 23));
        add(u, I_BTN, B_ASSIGN, WS_ENV1 + tab, R(178, 26, 140, 23));
        add(u, I_ENV, tab, 0, R(2, 52, 316, 94));
        for (int i = 0; i < 6; i++) cell(u, WP_E1_DLY + tab * WT_ENVP + i, R(4 + i * 52, 152, 52, 46));
        break;
    case MP_LFO: {
        const int o = WP_L1_RATE + tab * WT_LFOP;
        for (int i = 0; i < 4; i++) add(u, I_BTN, B_SUBTAB, i, R(2 + i * 44, 26, 42, 23));
        add(u, I_BTN, B_ASSIGN, WS_LFO1 + tab, R(178, 26, 140, 23));
        add(u, I_LFO, tab, 0, R(0, 52, 320, 74));
        for (int i = 0; i < 6; i++) add(u, I_BTN, B_SHAPE, i, R(2 + i * 44, 128, 43, 23));
        add(u, I_BTN, B_STEPS, 0, R(267, 128, 51, 23));
        cell(u, o + (u->s->p.v[o + 1] ? 2 : 0), R(2, 154, 60, 46)); cell(u, o + 1, R(64, 154, 60, 46)); cell(u, o + 3, R(128, 154, 60, 46)); cell(u, o + 4, R(192, 154, 60, 46)); cell(u, o + 5, R(256, 154, 60, 46));
        break;
    }
    case MP_MATRIX:
        for (int i = 0; i < 8; i++) {
            const int k = i + 8 * tab, y = 26 + i * 19;
            add(u, I_BTN, B_SRC, k, R(2, y, 60, 18)); add(u, I_BTN, B_DST, k, R(64, y, 98, 18)); add(u, I_DEPTH, k, 0, R(164, y, 78, 18)); add(u, I_BTN, B_BI, k, R(244, y, 24, 18)); add(u, I_BTN, B_VIA, k, R(270, y, 48, 18));
        }
        add(u, I_BTN, B_ROWS, 0, R(2, 180, 157, 21)); add(u, I_BTN, B_ROWS, 1, R(161, 180, 157, 21));
        break;
    default: {
        for (int i = 0; i < 7; i++) add(u, I_FXROW, i, 0, R(2, 26 + i * 25, 106, 24));
        int k = 0;
        for (int p = k_fxat[u->fx] + 1; p < k_fxat[u->fx + 1]; p++) {
            if (p == WP_Y_TIME && u->s->p.v[WP_Y_SYNC]) continue;
            if (p == WP_Y_DIV && !u->s->p.v[WP_Y_SYNC]) continue;
            cell(u, p, R(112 + k % 4 * 52, 36 + k / 4 * 62, 52, 46)); k++;
        }
    }
    }
}

/* ---- pictures that are worked out first ----------------------------------- */

static void ghosts(mui *u, int o)
{
    const wt_table *t = u->s->table[o];
    u->ghostof = t; u->ghosto = o;
    if (!t) return;
    for (int g = 0; g < 7; g++) {
        const int16_t *d = wt_frame(t, t->frames > 1 ? g * (t->frames - 1) / 6 : 0, 3);
        for (int i = 0; i < 80; i++) u->ghost[g][i] = (int8_t)(d[(i << wt_level_lg(3)) / 80] / 1100);
    }
}
static void wave(mui *u, int o)
{
    const wt_table *t = u->s->table[o];
    if (!t) return;
    const float    p = wt_clamp(u->s->pos_now[o], 0, 1) * (float)(t->frames - 1);
    const int      k = lim((int)p, 0, t->frames - 1), k1 = k + 1 < t->frames ? k + 1 : k, f = (int)((p - (float)k) * 256);
    const int16_t *a = wt_frame(t, k, 3), *b = wt_frame(t, k1, 3);
    for (int i = 0; i < 80; i++) { const int q = (i << wt_level_lg(3)) / 80; u->line[i] = (int8_t)((a[q] * (256 - f) + b[q] * f) / 256 / 1100); }
}
static void curves(mui *u)
{
    for (int k = 0; k < 2; k++) {
        const int16_t *v = &u->s->p.v[WP_F1_ON + k * WT_FILTP];
        const float    cut = 20 * wt_exp2(u->s->sounding && v[0] ? u->s->cut_now[k] * 10 : (float)v[2] * 0.01f), mix = (float)v[6] * 0.001f;
        for (int i = 0; i < 156; i++) {
            const float hz = 20 * wt_exp2((float)i * (10.0f / 156)), g = wt_filter_gain(v[1], cut, (float)v[3] * 0.001f, hz, 44100) * mix + 1 - mix;
            const float db = 6.0206f * wt_log2(g + 1e-5f);
            u->curve[k][i] = (uint8_t)lim((int)(24 - db * 1.15f), 0, 78);
        }
    }
}
static void look(mui *u) /* the formula as it is typed */
{
    u->bad = !wt_expr_parse(&u->e, u->text);
    if (u->bad) return;
    const int dear = wt_expr_cost(&u->e) > 3000;
    for (int g = 0; g < 3; g++) {
        float most = 1e-6f;
        u->e.var[WT_VW] = (float)g * 0.5f;
        for (int i = 0; i < 96; i++) {
            float x = 0;
            if (dear && (i & 3)) { u->look[g][i] = u->look[g][i - 1]; continue; }
            if (u->partials) { u->e.var[WT_VN] = (float)(1 + i / 2); u->e.var[WT_VX] = (float)(1 + i / 2) * (1.0f / 512); x = wt_abs(wt_expr_eval(&u->e)); }
            else { u->e.var[WT_VX] = (float)i * (1.0f / 96); u->e.var[WT_VT] = u->e.var[WT_VX] * 6.2831853f; u->e.var[WT_VN] = 1; x = wt_expr_eval(&u->e); }
            u->look[g][i] = x; most = wt_max(most, wt_abs(x));
        }
        const float d = wt_rcp(most);
        for (int i = 0; i < 96; i++) u->look[g][i] *= d;
    }
}

/* ---- painting ------------------------------------------------------------ */

static void button(const band *b, mui_rect r, const char *s, int on, uint16_t c)
{
    frame(b, r, on ? c : EDGE, on ? blend(PANEL, c, 5) : PANEL);
    if (s) center(b, SMALL, R(r.x + 2, r.y, r.w - 4, r.h), (r.h - 18) / 2, s, on ? TEXT : blend(DIM, TEXT, 9));
}
static void arrow(const band *b, mui_rect r, int way) /* 0 left 1 right */
{
    const int x = r.x + r.w / 2, y = r.y + r.h / 2;
    for (int i = 0; i < 6; i++) fill(b, way ? x + 2 - i : x - 3 + i, y - i, 1, 2 * i + 1, TEXT);
}
static int modulated(const mui *u, int p, int *depth)
{
    int n = 0;
    *depth = 0;
    for (int i = 0; i < WT_SLOTS; i++) if (u->s->p.slot[i].src && u->s->p.slot[i].dst == p && u->s->p.slot[i].depth) { *depth += u->s->p.slot[i].depth; n++; }
    return n;
}
static void knob(const mui *u, const band *b, const mui_item *q)
{
    const int      p = q->id, v = u->s->p.v[p], a = wt_params[p].least, z = wt_params[p].most, x = q->r.x + q->r.w / 2 - 16, y = q->r.y;
    const int      at = (v - a) * 250 / (z - a), zero = a < 0 ? -a * 250 / (z - a) : 0, lo = at < zero ? at : zero, hi = at < zero ? zero : at;
    const uint16_t c = color_of(p);
    int            depth, m = modulated(u, p, &depth);
    /* how far the matrix takes it, as much of the ring as of the way;
     * the kinds of 0..1000 are moved by a part of 1000 whatever their own end is */
    const int      whole = wt_params[p].kind == WK_PCT || wt_params[p].kind == WK_BI || wt_params[p].kind == WK_TIME || wt_params[p].kind == WK_FREQ || wt_params[p].kind == WK_RATE ? 1000 : 1;
    const int      span = depth * wt_params[p].full * whole * 5 / 2 / (z - a);
    const int      mlo = lim(span < 0 ? at + span : at, 0, 250), mhi = lim(span < 0 ? at : at + span, 0, 250);
    const uint16_t back = u->sel == p ? blend(BG, c, 3) : BG;
    if (u->sel == p) box(b, R(q->r.x + 1, y, q->r.w - 2, q->r.h), back);
    for (int j = 0; j < 32; j++) {
        const int yy = y + j - b->r.y;
        if (yy < 0 || yy >= b->r.h) continue;
        for (int i = 0; i < 32; i++) {
            const int xx = x + i - b->r.x, an = u->ka[j][i];
            if (xx < 0 || xx >= b->r.w) continue;
            uint16_t *o = &b->px[yy * b->r.w + xx];
            const int in = u->kc[j][i] & 15, out = u->kc[j][i] >> 4;
            if (in && an != 255) *o = blend(*o, an >= lo && an <= hi + 3 ? c : EDGE, in);
            if (m && out && an != 255 && an >= mlo && an <= mhi + 3) *o = blend(*o, BLUE, out);
        }
    }
    char s[24];
    value_of(u, p, s);
    center(b, SMALL, R(q->r.x, y, q->r.w, 32), 7, s, TEXT);
    center(b, SMALL, R(q->r.x - 1, y, q->r.w + 2, 46), 28, name_of(u, p), u->sel == p ? TEXT : DIM);
}
static void paint_wave(const mui *u, const band *b, const mui_item *q)
{
    const uint16_t c = q->id ? AMBER : MINT;
    frame(b, q->r, EDGE, BG);
    if (!u->s->table[q->id]) { center(b, SMALL, q->r, 18, L("таблица считается", "making the table"), DIM); return; }
    /* seven frames going back, the one that sounds over them */
    const int many = u->s->table[q->id]->frames > 1;
    for (int g = many ? 6 : 0; g >= 0; g--) {
        const int8_t *d = u->ghost[g];
        const int     x0 = q->r.x + 4 + g * 4, y0 = q->r.y + 38 - g * 3;
        for (int i = 0; i < 140; i++) { const int k = i * 79 / 139, y1 = y0 - d[k] * 18 / 24, y2 = y0 - d[k + (k < 79)] * 18 / 24; fill(b, x0 + i, y1 < y2 ? y1 : y2, 1, (y1 < y2 ? y2 - y1 : y1 - y2) + 1, blend(BG, c, 3 + (many ? 0 : 8))); }
    }
    if (many) {
        const int g = (int)(wt_clamp(u->s->pos_now[q->id], 0, 1) * 24), x0 = q->r.x + 4 + g, y0 = q->r.y + 38 - g * 3 / 4;
        for (int i = 0; i < 140; i++) { const int k = i * 79 / 139, y1 = y0 - u->line[k] * 18 / 24, y2 = y0 - u->line[k + (k < 79)] * 18 / 24; fill(b, x0 + i, y1 < y2 ? y1 : y2, 1, (y1 < y2 ? y2 - y1 : y1 - y2) + 2, c); }
    }
}
static void line(const band *b, int x0, int y0, int x1, int y1, int t, uint16_t c) /* x0 <= x1 */
{
    if (x1 == x0) { fill(b, x0, y0 < y1 ? y0 : y1, t, (y0 < y1 ? y1 - y0 : y0 - y1) + t, c); return; }
    int was = y0;
    for (int x = x0; x <= x1; x++) { const int y = y0 + (y1 - y0) * (x - x0) / (x1 - x0), a = y < was ? y : was, z = y < was ? was : y; fill(b, x, a, 1, z - a + t, c); was = y; }
}
static void paint_env(const mui *u, const band *b, const mui_item *q)
{
    const int16_t *v = &u->s->p.v[WP_E1_DLY + q->id * WT_ENVP];
    const int      top = q->r.y + 10, low = q->r.y + q->r.h - 8, x0 = q->r.x + 6;
    const uint16_t c = color_of(WP_E1_DLY + q->id * WT_ENVP);
    /* times as they are turned, not as they last: a tenth of a second is still to be seen */
    const int d = v[0] * 45 / 1000, a = v[1] * 62 / 1000, h = v[2] * 45 / 1000, e = v[3] * 62 / 1000, r = v[5] * 62 / 1000, sus = low - (low - top) * v[4] / 1000;
    int       x = x0 + d;
    frame(b, q->r, EDGE, BG);
    for (int i = 1; i < 4; i++) fill(b, q->r.x + 1, low - (low - top) * i / 4, q->r.w - 2, 1, PANEL);
    line(b, x0, low, x, low, 2, c); line(b, x, low, x + a, top, 2, c); x += a; line(b, x, top, x + h, top, 2, c); x += h;
    for (int k = 0; k < 2; k++) { /* down to the level, and at the end to nothing */
        const int w = k ? r : e, from = k ? sus : top, to = k ? low : sus;
        int       was = from;
        for (int i = 0; i <= w; i++) { const int y = to + (int)((float)(from - to) * wt_exp2(-5.6f * (float)i * wt_rcp((float)(w ? w : 1)))); fill(b, x + i, was < y ? was : y, 1, (was < y ? y - was : was - y) + 2, c); was = y; }
        fill(b, x + w, was < to ? was : to, 2, (was < to ? to - was : was - to) + 2, c);
        x += w;
        if (!k) { line(b, x, sus, x + 24, sus, 2, c); x += 24; }
    }
    const int now = (int)(u->s->env_now[q->id] * 100); /* where it is */
    fill(b, q->r.x + q->r.w - 7, low - (low - top) * now / 100, 4, (low - top) * now / 100 + 1, c);
}
static void paint_lfo(const mui *u, const band *b, const mui_item *q)
{
    const wt_shape *h = &u->s->p.shape[q->id];
    const int       top = q->r.y + 5, hi = q->r.h - 11;
    fill(b, q->r.x, q->r.y, q->r.w, q->r.h, PANEL);
    for (int i = 1; i < 8; i++) fill(b, i * 40, q->r.y, 1, q->r.h, i == 4 ? EDGE : BG);
    fill(b, 0, top + hi / 2, MUI_W, 1, EDGE);
    for (int i = 0; i < WT_SHAPE; i++) {
        const int y = top + hi - hi * h->y[i] / 255, n = h->y[(i + 1) & 31], y1 = i == 31 && (n > h->y[i] ? n - h->y[i] : h->y[i] - n) > 127 ? y : top + hi - hi * n / 255;
        if (h->steps) { fill(b, i * 10, y, 10, 2, BLUE); fill(b, i * 10, y + 2, 10, top + hi - y, blend(PANEL, BLUE, 3)); }
        else { for (int k = 0; k < 10; k++) { const int yy = y + (y1 - y) * k / 10; fill(b, i * 10 + k, yy + 2, 1, top + hi - yy, blend(PANEL, BLUE, 3)); } line(b, i * 10, y, i * 10 + 10, y1, 2, BLUE); }
    }
    const float at = u->s->lfo_now[q->id] + (float)u->s->p.v[WP_L1_PHASE + q->id * WT_LFOP] * 0.001f;
    fill(b, (int)((at - wt_floor(at)) * 319), q->r.y, 2, q->r.h, TEXT);
}
static void paint_keys(const mui *u, const band *b, const mui_item *q)
{
    static const uint8_t white[7] = { 0, 2, 4, 5, 7, 9, 11 };
    const int            base = 12 * (u->oct + 1);
#define LIT(k) ((k) >= 0 && (k) < 128 && ((u->down[(k) >> 5] | u->wire[(k) >> 5]) >> ((k) & 31) & 1))
    fill(b, 0, q->r.y, MUI_W, q->r.h, BG);
    for (int i = 0; i < 14; i++) {
        const int x = i * MUI_W / 14, k = base + i / 7 * 12 + white[i % 7];
        fill(b, x, q->r.y, (i + 1) * MUI_W / 14 - x - 1, q->r.h, LIT(k) ? MINT : RGB(222, 226, 230));
        if (i % 7 == 0) { char s[8]; (void)num(put(s, "C"), u->oct + i / 7); center(b, SMALL, R(x, q->r.y, 22, 37), 20, s, RGB(120, 128, 140)); }
    }
    for (int i = 0; i < 14; i++) if (i % 7 != 2 && i % 7 != 6) { const int x = (i + 1) * MUI_W / 14 - 7, k = base + i / 7 * 12 + white[i % 7] + 1; fill(b, x, q->r.y, 13, 20, LIT(k) ? MINT : RGB(24, 28, 34)); }
}
static const char *title(const mui *u, char *s)
{
    switch (u->over) {
    case MO_CHOICE: full_name(u, u->what, s); return s;
    case MO_TABLES: return L("Таблицы", "Tables");
    case MO_WAVES: return u->wavfor < 2 ? L("WAV в таблицу", "WAV to table") : L("WAV в шум", "WAV as noise");
    case MO_SOURCE: return u->what == B_VIA ? L("Умножить ещё на", "Times also") : L("Что управляет", "What moves");
    case MO_GROUP: return L("Чем управлять", "What is moved");
    case MO_TARGET: return W(0, &k_group[u->group].w);
    case MO_SETUP: return L("Настройки", "Settings");
    default: return "";
    }
}
static const char *source_name(const mui *u, int o, char *s)
{
    const wt_source *q = &u->t->osc[o];
    if (q->kind != WTS_WAV) {
        for (int i = 0; i < wt_nftables; i++) if (wt_ftables[i].partials == (q->kind == WTS_PARTIALS)) { const char *a = wt_ftables[i].text, *b = q->text; while (*a && *a == *b) a++, b++; if (!*a && !*b) return L(wt_ftables[i].ru, wt_ftables[i].en); }
        (void)put(s, L("своя формула", "own formula"));
        return s;
    }
    const char *p = q->text, *k = p;
    for (; *p; p++) if (*p == '\\' || *p == '/') k = p + 1;
    return k;
}
static void paint_btn(const mui *u, const band *b, const mui_item *q)
{
    char            s[80];
    const mui_rect  r = q->r;
    const wt_slot  *m = &u->s->p.slot[lim(q->v, 0, WT_SLOTS - 1)];
    const int       two = 1;
    static const char *const an[3] = { "A", "B", "" };
    (void)two;
    switch (q->id) {
    case B_PREV: case B_NEXT: case B_TPREV: case B_TNEXT: button(b, r, 0, 0, MINT); arrow(b, r, q->id == B_NEXT || q->id == B_TNEXT); break;
    case B_NAME: frame(b, r, MINT, PANEL); center(b, BOLD, r, 4, u->t->name, TEXT); break;
    case B_SAVE: button(b, r, L("Сохранить", "Save"), 0, MINT); break;
    case B_NEW: button(b, r, L("Новый", "New"), 0, MINT); break;
    case B_OCTM: button(b, r, 0, 0, MINT); fill(b, r.x + 12, r.y + 11, 10, 2, TEXT); break;
    case B_OCTP: button(b, r, 0, 0, MINT); fill(b, r.x + 12, r.y + 11, 10, 2, TEXT); fill(b, r.x + 16, r.y + 7, 2, 10, TEXT); break;
    case B_OCT: (void)num(put(s, "C"), u->oct); center(b, SMALL, r, 3, s, DIM); break;
    case B_SETUP: button(b, r, L("Настр.", "Setup"), 0, MINT); break;
    case B_STATE:
        if (u->busy) { (void)put(num(put(s, L("считаю таблицу ", "making a table ")), u->busy), " %"); text(b, SMALL, r.x + 2, r.y + 1, s, AMBER); break; }
        (void)put(num(put(num(put(s, L("голосов ", "voices ")), u->voices), L(", ядро ", ", core ")), u->load), " %");
        text(b, SMALL, r.x + 2, r.y + 1, s, u->load > 90 ? RED : DIM);
        break;
    case B_SUBTAB:
        if (u->over == MO_PRESETS) button(b, r, W(q->v, k_cat), u->cat == q->v, MINT);
        else if (u->page == MP_OSC) {
            const uint16_t c = q->v == 0 ? MINT : q->v == 1 ? AMBER : LILAC;
            const int      on = q->v == 2 ? u->s->p.v[WP_SUB_ON] || u->s->p.v[WP_NOI_ON] : u->s->p.v[WP_A_ON + q->v * WT_OSCP];
            button(b, r, q->v < 2 ? an[q->v] : L("саб+шум", "sub+ns"), u->tab[MP_OSC] == q->v, c);
            disc(b, r.x + 6, r.y + 6, 2, on ? c : EDGE);
        } else { (void)num(s, q->v + 1); button(b, r, s, u->tab[u->page] == q->v, u->page == MP_ENV ? color_of(WP_E1_DLY + q->v * WT_ENVP) : BLUE); }
        break;
    case B_TABLES: { const int o = lim(u->tab[MP_OSC], 0, 1); frame(b, r, o ? AMBER : MINT, PANEL); center(b, SMALL, R(r.x + 3, r.y, r.w - 6, r.h), 4, source_name(u, o, s), TEXT); break; }
    case B_FORMULA: button(b, r, "f(x)", 0, MINT); break;
    case B_WAVES: button(b, r, "WAV", 0, MINT); break;
    case B_ASSIGN:
        if (q->v == 100) { /* in place of a hint: what is being done, or how much the table has */
            if (u->busy) { (void)put(num(put(s, L("считаю ", "making ")), u->busy), " %"); center(b, SMALL, r, 3, s, AMBER); }
            else if (u->s->table[lim(u->tab[MP_OSC], 0, 1)]) { (void)num(put(s, L("кадров: ", "frames: ")), u->s->table[lim(u->tab[MP_OSC], 0, 1)]->frames); center(b, SMALL, r, 3, s, DIM); }
        } else button(b, r, u->assign ? L("коснись ручки...", "touch a knob...") : L("дать ручке", "give to a knob"), u->assign != 0, BLUE);
        break;
    case B_SHAPE: button(b, r, W(q->v, k_lshape), 0, BLUE); break;
    case B_STEPS: button(b, r, L("ступени", "steps"), u->s->p.shape[u->tab[MP_LFO]].steps, BLUE); break;
    case B_ROWS: button(b, r, q->v ? "9 - 16" : "1 - 8", u->tab[MP_MATRIX] == q->v, BLUE); break;
    case B_SRC: button(b, r, W(lim(m->src, 0, WT_NSRC - 1), k_src), m->src != 0, BLUE); break;
    case B_VIA: button(b, r, m->via ? W(lim(m->via, 0, WT_NSRC - 1), k_src) : "x 1", m->src && m->via, BLUE); break;
    case B_DST: s[0] = 0; if (m->src) full_name(u, lim(m->dst, 0, WT_NP - 1), s); button(b, r, m->src ? s : "", m->src != 0, MINT); break;
    case B_BI: button(b, r, m->flags & WT_BIPOLAR || m->src == WS_BEND ? "+-" : "+", m->src && (m->flags & WT_BIPOLAR), BLUE); break;
    case B_CLOSE: button(b, r, L("Назад", "Back"), 0, MINT); break;
    case B_MODE: button(b, r, u->partials ? L("спектр a(n)", "partials") : L("волна f(x)", "wave f(x)"), 1, LILAC); break;
    case B_OK: button(b, r, u->over == MO_NAME ? L("Сохранить", "Save") : L("Готово", "Done"), !(u->over == MO_FORMULA && u->bad), MINT); break;
    case B_LANG: button(b, r, "Язык: Русский", 0, MINT); if (u->en) button(b, r, "Language: English", 0, MINT); break;
    case B_QUIT: button(b, r, L("Выйти из программы", "Leave the program"), 0, RED); break;
    case B_CYCLE: { const int c = u->wavfor < 2 ? u->t->osc[u->wavfor].size : -1; if (c < 0) break; if (c) (void)num(put(s, L("кадр ", "cycle ")), c); else (void)put(s, L("кадр: сам", "cycle: auto")); button(b, r, s, c != 0, LILAC); break; }
    case B_SAMPLE: { const char *p = u->t->sample, *k = p; for (; *p; p++) if (*p == '\\' || *p == '/') k = p + 1; button(b, r, u->t->sample[0] ? k : L("выбрать WAV", "choose a WAV"), u->s->p.v[WP_NOI_TYPE] == WN_SAMPLE, LILAC); break; }
    case B_MORE: button(b, r, L("дальше", "more"), 0, MINT); break;
    case B_KILL: button(b, r, u->what == B_KILL ? L("какой удалить?", "delete which?") : L("Удалить", "Delete"), u->what == B_KILL, RED); break;
    case B_INFO: (void)put(put(s, L("Звук идёт в ", "Sound goes to ")), u->out); text(b, SMALL, r.x, r.y, s, DIM); break;
    case B_INFO2: text(b, SMALL, r.x, r.y, u->midi ? L("MIDI подключён: клавиатура или ПК", "MIDI: a keyboard or the PC") : L("MIDI не найден", "No MIDI here"), DIM); break;
    case B_INFO3: (void)put(num(put(s, L("Ядро занято звуком на ", "Sound takes of a core ")), u->load), " %"); text(b, SMALL, r.x, r.y, s, DIM); break;
    default: break;
    }
}
static void paint(mui *u, const band *b, const mui_item *q)
{
    char s[80];
    const mui_rect r = q->r;
    switch (q->kind) {
    case I_KNOB: knob(u, b, q); break;
    case I_TOG: {
        const int      on = u->s->p.v[q->id], x = r.x + r.w / 2 - 14;
        const uint16_t c = color_of(q->id);
        if (u->sel == q->id) box(b, R(r.x + 1, r.y, r.w - 2, r.h), blend(BG, c, 3));
        frame(b, R(x, r.y + 7, 28, 16), on ? c : EDGE, on ? blend(BG, c, 7) : PANEL);
        box(b, R(on ? x + 15 : x + 2, r.y + 9, 11, 12), on ? TEXT : DIM);
        center(b, SMALL, R(r.x - 1, r.y, r.w + 2, 46), 28, name_of(u, q->id), u->sel == q->id ? TEXT : DIM);
        break;
    }
    case I_ENUM:
        value_of(u, q->id, s);
        if (u->sel == q->id) box(b, R(r.x + 1, r.y, r.w - 2, r.h), blend(BG, color_of(q->id), 3));
        frame(b, R(r.x + 1, r.y + 5, r.w - 2, 20), color_of(q->id), PANEL);
        center(b, SMALL, R(r.x + 2, r.y, r.w - 3, 20), 6, s, TEXT);
        center(b, SMALL, R(r.x - 1, r.y, r.w + 2, 46), 28, name_of(u, q->id), DIM);
        break;
    case I_BTN: paint_btn(u, b, q); break;
    case I_TAB: {
        const int on = q->id == u->page;
        fill(b, r.x, r.y, r.w, r.h, on ? BG : PANEL);
        if (on) fill(b, r.x, 0, r.w, 3, MINT);
        center(b, SMALL, r, 4, W(q->id, k_page), on ? TEXT : DIM);
        break;
    }
    case I_KEYS: paint_keys(u, b, q); break;
    case I_SCOPE:
        frame(b, r, EDGE, BG);
        fill(b, r.x + 2, r.y + r.h / 2, r.w - 4, 1, PANEL);
        for (int i = 0; i < 149; i++) { const int a = r.y + r.h / 2 - u->scope[i], z = r.y + r.h / 2 - u->scope[i + 1]; fill(b, r.x + 2 + i, a < z ? a : z, 1, (a < z ? z - a : a - z) + 2, MINT); }
        if (u->say && u->sayto > u->ms) { box(b, R(r.x + 3, r.y + 3, r.w - 6, 20), PANEL); center(b, SMALL, R(r.x + 4, r.y, r.w - 8, 20), 4, u->say, AMBER); }
        break;
    case I_WAVE: paint_wave(u, b, q); break;
    case I_CURVE:
        frame(b, r, EDGE, BG);
        for (int i = 0; i < 3; i++) fill(b, r.x + 2 + (int)((3.32f * (float)i + 2.32f) * 31.2f), r.y + 1, 1, r.h - 2, PANEL); /* 100, 1000, 10000 */
        fill(b, r.x + 2, r.y + 25, r.w - 4, 1, PANEL);
        for (int k = 1; k >= 0; k--) if (u->s->p.v[WP_F1_ON + k * WT_FILTP]) for (int i = 0; i < 155; i++) line(b, r.x + 2 + 2 * i, r.y + u->curve[k][i], r.x + 4 + 2 * i, r.y + u->curve[k][i + 1], 2, k ? AMBER : MINT);
        break;
    case I_ENV: paint_env(u, b, q); break;
    case I_LFO: paint_lfo(u, b, q); break;
    case I_LABEL:
        if (q->id == 0) text_to(b, SMALL, r.x, r.y + 1, u->over == MO_WAVES ? 118 : r.x + r.w, title(u, s), TEXT);
        else if (q->id == 1) { center(b, SMALL, r, 2, L("Нет файлов WAV.", "No WAV files."), TEXT); center(b, SMALL, r, 22, L("Их место - папка A:\\WAVE", "Put them into A:\\WAVE"), DIM); }
        else if (q->id == 2) { center(b, SMALL, r, 2, L("Своих звуков пока нет.", "No sounds of your own yet."), TEXT); center(b, SMALL, r, 22, L("Их сохраняет страница «Звук»", "Save one on the page Sound"), DIM); }
        else if (q->id == 3) text(b, SMALL, r.x + 2, r.y, u->bad ? u->e.error : u->partials ? L("n - номер гармоники, w - место", "n - harmonic, w - place") : L("x: 0..1, t: 0..2pi, w - место", "x: 0..1, t: 0..2pi, w - place"), u->bad ? RED : DIM);
        else if (q->id == 4) text(b, SMALL, r.x + 2, r.y, L("Имя звука", "Name of the sound"), DIM);
        else { text(b, SMALL, r.x, r.y, L("саб - синус", "the sub adds"), DIM); text(b, SMALL, r.x, r.y + 16, L("под басом", "to a bass"), DIM); }
        break;
    case I_DEPTH: {
        const wt_slot *m = &u->s->p.slot[q->id];
        const int      mid = r.x + r.w / 2, w = m->depth * (r.w / 2 - 3) / 100;
        frame(b, r, EDGE, PANEL);
        if (!m->src) break;
        fill(b, w < 0 ? mid + w : mid, r.y + 3, w < 0 ? -w : w, r.h - 6, blend(PANEL, BLUE, 9));
        fill(b, mid, r.y + 2, 1, r.h - 4, DIM);
        (void)num(s, m->depth);
        center(b, SMALL, r, 0, s, TEXT);
        break;
    }
    case I_FXROW: {
        const int on = u->s->p.v[k_fxat[q->id]];
        frame(b, r, u->fx == q->id ? MINT : EDGE, u->fx == q->id ? blend(PANEL, MINT, 4) : PANEL);
        frame(b, R(r.x + 4, r.y + 5, 22, 14), on ? MINT : EDGE, on ? blend(BG, MINT, 7) : BG);
        box(b, R(on ? r.x + 15 : r.x + 6, r.y + 7, 9, 10), on ? TEXT : DIM);
        text_to(b, SMALL, r.x + 31, r.y + 3, r.x + r.w - 2, W(q->id, k_fxname), on ? TEXT : DIM);
        break;
    }
    case I_PICK: {
        const char *w[16];
        const wt_slot *m = &u->s->p.slot[u->slot];
        switch (u->over) {
        case MO_CHOICE: (void)choices(u, u->what, w); button(b, r, w[q->id], u->s->p.v[u->what] == q->id, color_of(u->what)); break;
        case MO_SOURCE: button(b, r, W(q->id, k_src), (u->what == B_VIA ? m->via : m->src) == q->id, BLUE); break;
        case MO_GROUP: button(b, r, W(0, &k_group[q->id].w), m->src && m->dst >= k_group[q->id].from && m->dst < k_group[q->id].to, MINT); break;
        case MO_TARGET: if (u->group == 9) { (void)put(put(num(put(s, "L"), (q->id - WP_L1_RATE) / WT_LFOP + 1), " "), name_of(u, q->id)); button(b, r, s, m->dst == q->id, MINT); } else button(b, r, name_of(u, q->id), m->dst == q->id, MINT); break;
        case MO_TABLES: { const char *a = wt_ftables[q->id].text, *c = u->t->osc[lim(u->tab[MP_OSC], 0, 1)].text; while (*a && *a == *c) a++, c++; button(b, r, L(wt_ftables[q->id].ru, wt_ftables[q->id].en), !*a && !*c, MINT); break; }
        case MO_WAVES: button(b, r, u->file[q->id], 0, MINT); break;
        default: button(b, r, u->cat < WT_NCAT ? L(wt_fpresets[q->id].ru, wt_fpresets[q->id].en) : u->mine[q->id], u->cat < WT_NCAT && u->preset == q->id, MINT);
        }
        break;
    }
    case I_TYPE: {
        const char *k;
        char        c[2] = { 0, 0 };
        if (q->id >= 100) { c[0] = k_abc[(q->id - 100) / 10][(q->id - 100) % 10]; k = c; if (q->id == 139) k = ""; else if (c[0] == ' ') k = "_|"; if (q->id == 138) k = L("проб", "space"); } else k = k_calc[q->id / 10][q->id % 10];
        int n = 0;
        while (k[n] && k[n] != '(') s[n] = k[n], n++;
        if (n == 0 && k[0]) s[n++] = k[0];
        s[n] = 0;
        const int act = q->id == 47 || q->id == 48 || q->id == 49 || q->id == 139;
        button(b, r, act ? 0 : s, 0, MINT);
        if (q->id == 48 || q->id == 49) arrow(b, r, q->id == 49);
        if (q->id == 47 || q->id == 139) { const int x = r.x + 9, y = r.y + r.h / 2; for (int i = 0; i < 6; i++) fill(b, x + i, y - i, 1, 2 * i + 1, RED); fill(b, x + 6, y - 5, 9, 11, RED); }
        break;
    }
    case I_TEXT: {
        frame(b, r, u->over == MO_FORMULA && u->bad ? RED : MINT, PANEL);
        int x = r.x + 5, y = r.y + 1 + (u->over == MO_NAME ? 4 : 0);
        for (int i = 0; ; i++) {
            if (i == u->caret && (u->ms / 400 & 1)) fill(b, x - 1, y + 2, 1, 14, AMBER);
            if (!u->text[i]) break;
            const char c[2] = { u->text[i], 0 };
            const int  w = width(SMALL, c);
            if (x + w > r.x + r.w - 4) { x = r.x + 5; y += 12; if (i == u->caret && (u->ms / 400 & 1)) fill(b, x - 1, y + 2, 1, 14, AMBER); }
            text(b, SMALL, x, y, c, TEXT);
            x += w;
        }
        break;
    }
    case I_LOOK:
        frame(b, r, EDGE, BG);
        if (u->bad) break;
        for (int g = 2; g >= 0; g--) for (int i = 0; i < 95; i++) {
            const uint16_t c = g == 0 ? MINT : g == 1 ? blend(BG, AMBER, 11) : blend(BG, LILAC, 9);
            if (u->partials) { if (i % 2 == 0 && (g == 0 || u->e.uses_w)) { const int h = (int)(u->look[g][i] * 33); fill(b, r.x + 2 + i, r.y + r.h - 2 - h, 1, h, c); } }
            else if (g == 0 || u->e.uses_w) { const int y0 = r.y + r.h / 2 - (int)(u->look[g][i] * 16), y1 = r.y + r.h / 2 - (int)(u->look[g][i + 1] * 16); fill(b, r.x + 2 + i, y0 < y1 ? y0 : y1, 1, (y0 < y1 ? y1 - y0 : y0 - y1) + 1, c); }
        }
        break;
    default: break;
    }
}
void mui_band(mui *u, uint16_t *px, mui_rect r)
{
    const band b = { px, r };
    fill(&b, r.x, r.y, r.w, r.h, BG);
    for (int i = 0; i < u->n; i++) if (!cull(&b, u->it[i].r)) paint(u, &b, &u->it[i]);
    /* what was said, where there is no scope to say it over */
    if (u->say && u->sayto > u->ms && (u->page != MP_HOME || u->over)) { const mui_rect q = R(40, 90, 240, 30); if (!cull(&b, q)) { frame(&b, q, AMBER, PANEL); center(&b, SMALL, q, 6, u->say, AMBER); } }
}

/* ---- what has changed ----------------------------------------------------- */

static uint32_t mix(uint32_t h, uint32_t x) { return (h ^ x) * 16777619u; }
static uint32_t words(uint32_t h, const char *s) { while (*s) h = mix(h, (uint8_t)*s++); return h; }
static uint32_t look_of(mui *u, const mui_item *q)
{
    const wt *s = u->s;
    uint32_t  h = mix(2166136261u, (uint32_t)u->en);
    switch (q->kind) {
    case I_KNOB: { int d; h = mix(mix(h, (uint16_t)s->p.v[q->id]), (uint32_t)(modulated(u, q->id, &d) * 1000)); h = mix(mix(h, (uint32_t)d), u->sel == q->id); break; }
    case I_TOG: case I_ENUM: h = mix(mix(h, (uint16_t)s->p.v[q->id]), u->sel == q->id); break;
    case I_KEYS: for (int i = 0; i < 4; i++) h = mix(h, u->down[i] | u->wire[i]); h = mix(h, (uint32_t)u->oct); break;
    case I_SCOPE: h = mix(h, u->slow); if (u->say && u->sayto > u->ms) h = words(h, u->say); break;
    case I_WAVE: for (int i = 0; i < 80; i += 3) h = mix(h, (uint8_t)u->line[i]); h = mix(mix(h, (uint32_t)(uintptr_t)u->ghostof), (uint32_t)(s->pos_now[q->id] * 32)); break;
    case I_CURVE: h = mix(h, u->curveof); break;
    case I_ENV: for (int i = 0; i < 6; i++) h = mix(h, (uint16_t)s->p.v[WP_E1_DLY + q->id * WT_ENVP + i]); h = mix(h, (uint32_t)(s->env_now[q->id] * 40)); break;
    case I_LFO: for (int i = 0; i < WT_SHAPE; i++) h = mix(h, s->p.shape[q->id].y[i]); h = mix(mix(h, s->p.shape[q->id].steps), (uint32_t)(s->lfo_now[q->id] * 80) + (uint32_t)s->p.v[WP_L1_PHASE + q->id * WT_LFOP] * 1000u); break;
    case I_DEPTH: h = mix(mix(h, (uint8_t)s->p.slot[q->id].depth), s->p.slot[q->id].src); break;
    case I_FXROW: h = mix(mix(h, (uint16_t)s->p.v[k_fxat[q->id]]), u->fx == q->id); break;
    case I_TEXT: h = words(mix(mix(h, (uint32_t)u->caret), u->ms / 400 & 1), u->text); h = mix(h, (uint32_t)u->bad); break;
    case I_LOOK: h = mix(words(h, u->text), (uint32_t)u->partials); break;
    case I_LABEL: if (q->id == 3) h = u->bad ? words(h, u->e.error) : mix(h, (uint32_t)u->partials); break;
    case I_PICK:
        if (u->over == MO_CHOICE) h = mix(h, s->p.v[u->what] == q->id);
        else if (u->over == MO_PRESETS) h = mix(h, u->preset == q->id);
        else if (u->over == MO_TABLES) h = words(h, u->t->osc[lim(u->tab[MP_OSC], 0, 1)].text);
        break;
    case I_BTN: {
        const wt_slot *m = &s->p.slot[lim(q->v, 0, WT_SLOTS - 1)];
        switch (q->id) {
        case B_NAME: h = words(h, u->t->name); break;
        case B_STATE: h = mix(mix(mix(h, (uint32_t)u->voices), (uint32_t)u->load), (uint32_t)u->busy); break;
        case B_INFO3: h = mix(h, (uint32_t)u->load); break;
        case B_OCT: h = mix(h, (uint32_t)u->oct); break;
        case B_SUBTAB: h = mix(mix(h, (uint32_t)u->cat), (uint32_t)u->tab[u->page]); if (u->page == MP_OSC) h = mix(h, (uint32_t)(s->p.v[WP_A_ON] | s->p.v[WP_B_ON] << 1 | s->p.v[WP_SUB_ON] << 2 | s->p.v[WP_NOI_ON] << 3)); break;
        case B_TABLES: h = words(mix(h, u->t->osc[lim(u->tab[MP_OSC], 0, 1)].kind), u->t->osc[lim(u->tab[MP_OSC], 0, 1)].text); break;
        case B_ASSIGN: h = mix(mix(h, (uint32_t)u->assign), (uint32_t)u->busy); if (q->v == 100) h = mix(h, (uint32_t)(uintptr_t)s->table[lim(u->tab[MP_OSC], 0, 1)]); break;
        case B_STEPS: h = mix(h, s->p.shape[u->tab[MP_LFO]].steps); break;
        case B_SRC: case B_DST: case B_BI: case B_VIA: h = mix(mix(mix(mix(h, m->src), m->dst), m->via), m->flags); break;
        case B_MODE: h = mix(h, (uint32_t)u->partials); break;
        case B_OK: h = mix(h, (uint32_t)u->bad); break;
        case B_CYCLE: if (u->wavfor < 2) h = mix(h, (uint16_t)u->t->osc[u->wavfor].size); break;
        case B_SAMPLE: h = mix(words(h, u->t->sample), (uint16_t)s->p.v[WP_NOI_TYPE]); break;
        case B_KILL: h = mix(h, (uint32_t)u->what); break;
        default: break;
        }
        break;
    }
    default: break;
    }
    return h;
}
static void spoil(mui *u, mui_rect r)
{
    for (int i = 0; i < u->nd; i++) { const mui_rect d = u->dirty[i]; if (r.x >= d.x && r.y >= d.y && r.x + r.w <= d.x + d.w && r.y + r.h <= d.y + d.h) return; }
    if (u->nd == (int)(sizeof u->dirty / sizeof u->dirty[0])) { u->nd = 1; u->dirty[0] = R(0, 0, MUI_W, MUI_H); return; }
    u->dirty[u->nd++] = r;
}
void mui_all(mui *u)
{
    layout(u);
    for (int i = 0; i < u->n; i++) u->was[i] = look_of(u, &u->it[i]);
    u->nd = 1; u->dirty[0] = R(0, 0, MUI_W, MUI_H);
}
void mui_say(mui *u, const char *ru, const char *en) { u->say = L(ru, en); u->sayto = u->ms + 2500; mui_all(u); }
static void over(mui *u, int what) { u->over = what; u->from = 0; if (what == MO_NONE) u->what = 0; mui_all(u); }

void mui_tick(mui *u, uint32_t ms)
{
    const wt *s = u->s;
    u->ms = ms;
    if (u->say && u->sayto <= ms) { u->say = NULL; mui_all(u); }
    /* what moves by itself is looked at twelve times a second */
    if (ms - u->slow >= 80) {
        const int o = lim(u->tab[MP_OSC], 0, 1);
        u->slow = ms;
        if (u->page == MP_HOME && !u->over && u->pcm) for (int i = 0; i < 150; i++) u->scope[i] = (int8_t)lim(u->pcm[2 * i] / 700, -31, 31);
        if (u->page == MP_OSC && u->tab[MP_OSC] < 2) { if (u->ghostof != s->table[o] || u->ghosto != o) ghosts(u, o); wave(u, o); }
        if (u->page == MP_FILT) {
            uint32_t h = mix(1, s->sounding ? (uint32_t)(s->cut_now[0] * 200) * 500 + (uint32_t)(s->cut_now[1] * 200) : 0);
            for (int i = WP_F1_ON; i < WP_PARALLEL; i++) h = mix(h, (uint16_t)s->p.v[i]);
            if (h != u->curveof) { u->curveof = h; curves(u); }
        }
    }
    /* typed on a keyboard that never says that a key went up (a terminal) */
    if (u->nd) return;
    const int n = u->n;
    for (int i = 0; i < n; i++) { const uint32_t h = look_of(u, &u->it[i]); if (h != u->was[i]) { u->was[i] = h; mui_rect r = u->it[i].r; r.x = (int16_t)(r.x < 1 ? 0 : r.x - 1); r.w = (int16_t)(r.w + 2); if (r.x + r.w > MUI_W) r.w = (int16_t)(MUI_W - r.x); spoil(u, r); } }
}
int mui_take(mui *u, mui_rect *r)
{
    if (!u->nd) return 0;
    *r = u->dirty[0];
    u->nd--;
    for (int i = 0; i < u->nd; i++) u->dirty[i] = u->dirty[i + 1];
    return 1;
}

/* ---- hands ---------------------------------------------------------------- */

static void lit(mui *u, int k, int on) { if (on) u->down[k >> 5] |= 1u << (k & 31); else u->down[k >> 5] &= ~(1u << (k & 31)); }
static void play(mui *u, int k, int vel)
{
    if (k < 0 || k > 127) return;
    lit(u, k, vel > 0);
    if (u->note) u->note(u->arg_, k, vel);
}
static int key_at(const mui *u, int x, int y, int *vel)
{
    static const uint8_t white[7] = { 0, 2, 4, 5, 7, 9, 11 };
    const int            base = 12 * (u->oct + 1), i = lim(x * 14 / MUI_W, 0, 13);
    *vel = lim(50 + (y - KEYS_Y) * 77 / (MUI_H - KEYS_Y), 50, 127);
    if (y < KEYS_Y + 21) for (int j = i - 1; j <= i; j++) if (j >= 0 && j % 7 != 2 && j % 7 != 6) { const int bx = (j + 1) * MUI_W / 14 - 8; if (x >= bx && x < bx + 15) { *vel = lim(*vel + 40, 1, 127); return base + j / 7 * 12 + white[j % 7] + 1; } }
    return base + i / 7 * 12 + white[i % 7];
}
static void set(mui *u, int p, int v) { u->s->p.v[p] = (int16_t)lim(v, wt_params[p].least, wt_params[p].most); u->touched = 1; }
static void page(mui *u, int p) { u->page = p; u->over = MO_NONE; if (u->sel >= 0) u->sel = -1; mui_all(u); }
static void open_formula(mui *u, int o)
{
    const wt_source *q = &u->t->osc[o];
    const char      *t = q->kind == WTS_WAV ? "sin(t)" : q->text;
    int              n = 0;
    for (; t[n] && n < (int)sizeof u->text - 1; n++) u->text[n] = t[n];
    u->text[n] = 0; u->caret = n; u->partials = q->kind == WTS_PARTIALS;
    look(u);
    over(u, MO_FORMULA);
}
static void use_table(mui *u, int i)
{
    const int  o = lim(u->tab[MP_OSC], 0, 1);
    wt_source *q = &u->t->osc[o];
    int        n = 0;
    i = (i + wt_nftables) % wt_nftables;
    for (; wt_ftables[i].text[n] && n < (int)sizeof q->text - 1; n++) q->text[n] = wt_ftables[i].text[n];
    q->text[n] = 0; q->size = 0; q->kind = wt_ftables[i].partials ? WTS_PARTIALS : WTS_WAVE;
    u->wish = MW_TABLE; u->arg = o; u->touched = 1;
}
static int which_table(const mui *u)
{
    const wt_source *q = &u->t->osc[lim(u->tab[MP_OSC], 0, 1)];
    for (int i = 0; i < wt_nftables; i++) { const char *a = wt_ftables[i].text, *b = q->text; while (*a && *a == *b) a++, b++; if (!*a && !*b) return i; }
    return -1;
}
void mui_loaded(mui *u) { u->sel = -1; u->touched = 0; u->assign = 0; u->ghostof = NULL; mui_all(u); }
static void use_preset(mui *u, int i)
{
    i = (i + wt_nfpresets) % wt_nfpresets;
    if (!wt_fpreset_get(i, u->en, u->t)) return;
    u->preset = i; u->cat = wt_fpresets[i].cat;
    u->s->p = u->t->p;
    u->wish = MW_TABLE; u->arg = 2; /* both */
    mui_loaded(u);
}
void mui_preset(mui *u, int i) { use_preset(u, i); }
static void insert(mui *u, const char *k)
{
    int n = (int)len(u->text), m = (int)len(k);
    const int most = u->over == MO_NAME ? 16 : (int)sizeof u->text - 1;
    if (n + m > most) return;
    for (int i = n; i >= u->caret; i--) u->text[i + m] = u->text[i];
    for (int i = 0; i < m; i++) u->text[u->caret + i] = k[i];
    u->caret += m;
}
static void rub(mui *u)
{
    if (!u->caret) return;
    int m = 1;
    if (u->over == MO_FORMULA && u->text[u->caret - 1] == '(') while (m < u->caret && u->text[u->caret - 1 - m] >= 'a' && u->text[u->caret - 1 - m] <= 'z') m++; /* a function goes whole */
    for (int i = u->caret - m; (u->text[i] = u->text[i + m]) != 0; i++) { }
    u->caret -= m;
}
static void type(mui *u, int id)
{
    if (id >= 100) {
        const char c[2] = { k_abc[(id - 100) / 10][(id - 100) % 10], 0 };
        if (id == 139) rub(u); else insert(u, c);
    } else if (id == 47) rub(u);
    else if (id == 48) { if (u->caret) u->caret--; }
    else if (id == 49) { if (u->text[u->caret]) u->caret++; }
    else insert(u, k_calc[id / 10][id % 10]);
    if (u->over == MO_FORMULA) look(u);
}
static void done(mui *u)
{
    int n = 0;
    if (u->over == MO_FORMULA) {
        const int  o = lim(u->tab[MP_OSC], 0, 1);
        wt_source *q = &u->t->osc[o];
        if (u->bad) return;
        for (; u->text[n]; n++) q->text[n] = u->text[n];
        q->text[n] = 0; q->size = 0; q->kind = u->partials ? WTS_PARTIALS : WTS_WAVE;
        u->wish = MW_TABLE; u->arg = o; u->touched = 1;
    } else {
        while (u->text[n] == ' ') n++;
        if (!u->text[n]) return;
        int k = 0;
        for (; u->text[n] && k < (int)sizeof u->t->name - 1; n++) u->t->name[k++] = u->text[n];
        while (k && u->t->name[k - 1] == ' ') k--;
        u->t->name[k] = 0;
        u->wish = MW_SAVE;
    }
    over(u, MO_NONE);
}
static void press_btn(mui *u, const mui_item *q)
{
    wt      *s = u->s;
    wt_slot *m = &s->p.slot[lim(q->v, 0, WT_SLOTS - 1)];
    switch (q->id) {
    case B_PREV: use_preset(u, u->preset - 1); break;
    case B_NEXT: use_preset(u, u->preset + 1); break;
    case B_NAME: u->wish = MW_MINE; over(u, MO_PRESETS); break;
    case B_SAVE: {
        int n = 0;
        for (const char *p = u->t->name; *p && n < 16; p++) if (*p >= ' ' && *p < 127) u->text[n++] = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
        u->text[n] = 0; u->caret = n;
        over(u, MO_NAME);
        break;
    }
    case B_NEW: wt_preset_init(u->t); s->p = u->t->p; u->wish = MW_TABLE; u->arg = 2; mui_loaded(u); break;
    case B_OCTM: if (u->oct > -1) u->oct--; break;
    case B_OCTP: if (u->oct < 7) u->oct++; break;
    case B_SETUP: over(u, MO_SETUP); break;
    case B_SUBTAB: if (u->over == MO_PRESETS) { u->cat = q->v; u->from = 0; u->what = 0; } else { u->tab[u->page] = q->v; u->sel = -1; u->slow = 0; } mui_all(u); break;
    case B_TPREV: use_table(u, which_table(u) - 1); break;
    case B_TNEXT: use_table(u, which_table(u) + 1); break;
    case B_TABLES: over(u, MO_TABLES); break;
    case B_FORMULA: open_formula(u, lim(u->tab[MP_OSC], 0, 1)); break;
    case B_WAVES: u->wavfor = lim(u->tab[MP_OSC], 0, 1); u->wish = MW_WAVES; over(u, MO_WAVES); break;
    case B_SAMPLE: u->wavfor = 2; u->wish = MW_WAVES; over(u, MO_WAVES); break;
    case B_ASSIGN: if (q->v < 100) u->assign = u->assign ? 0 : q->v; break;
    case B_SHAPE: wt_shape_set(&s->p.shape[u->tab[MP_LFO]], q->v); u->touched = 1; break;
    case B_STEPS: s->p.shape[u->tab[MP_LFO]].steps ^= 1; u->touched = 1; break;
    case B_ROWS: u->tab[MP_MATRIX] = q->v; mui_all(u); break;
    case B_SRC: u->slot = q->v; over(u, MO_SOURCE); u->what = B_SRC; break;
    case B_VIA: if (m->src) { u->slot = q->v; over(u, MO_SOURCE); u->what = B_VIA; } break;
    case B_DST: u->slot = q->v; if (m->src) over(u, MO_GROUP); break;
    case B_BI: m->flags ^= WT_BIPOLAR; u->touched = 1; break;
    case B_CLOSE: over(u, u->over == MO_TARGET ? MO_GROUP : MO_NONE); break;
    case B_MODE: u->partials ^= 1; look(u); break;
    case B_OK: done(u); break;
    case B_LANG: u->en ^= 1; if (u->preset >= 0 && !u->touched) { int n = 0; const char *p = L(wt_fpresets[u->preset].ru, wt_fpresets[u->preset].en); for (; p[n] && n < (int)sizeof u->t->name - 1; n++) u->t->name[n] = p[n]; u->t->name[n] = 0; } mui_all(u); break;
    case B_QUIT: u->wish = MW_QUIT; break;
    case B_CYCLE: { static const int16_t k[6] = { 0, 2048, 1024, 512, 256, 600 }; int i = 0; int16_t *z = &u->t->osc[u->wavfor < 2 ? u->wavfor : 0].size; while (i < 5 && k[i] != *z) i++; *z = k[(i + 1) % 5]; break; }
    case B_MORE: u->from += 12; if (u->from >= (u->over == MO_WAVES ? u->nfile : u->nmine)) u->from = 0; mui_all(u); break;
    case B_KILL: u->what = u->what == B_KILL ? 0 : B_KILL; mui_all(u); break;
    default: break;
    }
}
static void pick(mui *u, int id)
{
    wt_slot *m = &u->s->p.slot[u->slot];
    switch (u->over) {
    case MO_CHOICE: set(u, u->what, id); over(u, MO_NONE); break;
    case MO_SOURCE:
        u->touched = 1;
        if (u->what == B_VIA) { m->via = (uint8_t)id; over(u, MO_NONE); break; }
        if (!m->src && id) { m->depth = 30; m->via = 0; m->flags = 0; m->dst = WP_F1_CUT; m->src = (uint8_t)id; over(u, MO_GROUP); break; } /* a new line: what it moves comes next */
        m->src = (uint8_t)id; over(u, MO_NONE);
        break;
    case MO_GROUP: u->group = id; over(u, MO_TARGET); break;
    case MO_TARGET: m->dst = (uint8_t)id; u->touched = 1; over(u, MO_NONE); break;
    case MO_TABLES: use_table(u, id); over(u, MO_NONE); break;
    case MO_WAVES: u->wish = u->wavfor < 2 ? MW_TABLE : MW_SAMPLE; u->arg = 100 + id; over(u, MO_NONE); break;
    default:
        if (u->cat < WT_NCAT) { use_preset(u, id); over(u, MO_NONE); }
        else { u->wish = u->what == B_KILL ? MW_KILL : MW_OPEN; u->arg = id; if (u->what == B_KILL) { u->what = 0; mui_all(u); } else over(u, MO_NONE); }
    }
}
static void draw(mui *u, int f, int x, int y) /* the shape of an LFO under a finger */
{
    const mui_rect r = u->it[u->f[f].item].r;
    wt_shape      *h = &u->s->p.shape[u->tab[MP_LFO]];
    int a = lim(u->f[f].x / 10, 0, 31), b = lim(x / 10, 0, 31);
    const int  v = lim(255 - (y - r.y - 5) * 255 / (r.h - 11), 0, 255), v0 = h->y[a];
    if (!u->f[f].moved) a = b;
    const int d = b > a ? 1 : -1, n = b > a ? b - a : a - b;
    for (int i = 0; i <= n; i++) h->y[a + i * d] = (uint8_t)(n ? v0 + (v - v0) * i / n : v);
    u->touched = 1;
}
/* a knob is touched while a source waits: a line of the matrix is made, and the finger sets how much */
static int give(mui *u, int p)
{
    if (!wt_params[p].full) { mui_say(u, "это не цель", "this cannot be moved"); return -1; }
    int k = -1;
    for (int i = WT_SLOTS - 1; i >= 0; i--) if (!u->s->p.slot[i].src) k = i;
    for (int i = 0; i < WT_SLOTS; i++) if (u->s->p.slot[i].src == u->assign && u->s->p.slot[i].dst == p) k = i;
    if (k < 0) { mui_say(u, "матрица заполнена", "the matrix is full"); return -1; }
    if (u->s->p.slot[k].src != u->assign) { u->s->p.slot[k] = (wt_slot){ (uint8_t)u->assign, (uint8_t)p, 0, 0, 25 }; }
    u->touched = 1;
    return k;
}
void mui_down(mui *u, int f, int x, int y)
{
    if (f < 0 || f >= MUI_FINGERS) return;
    if (u->f[f].on) mui_up(u, f);
    u->f[f].on = 0; u->f[f].moved = 0; u->f[f].x = u->f[f].x0 = (int16_t)x; u->f[f].y = u->f[f].y0 = (int16_t)y; u->f[f].key = -1; u->f[f].kind = 0;
    for (int i = u->n - 1; i >= 0; i--) if (in(u->it[i].r, x, y)) {
        const mui_item q = u->it[i];
        u->f[f].on = 1; u->f[f].kind = q.kind; u->f[f].id = q.id; u->f[f].item = (int16_t)i;
        switch (q.kind) {
        case I_KEYS: { int v; const int k = key_at(u, x, y, &v); u->f[f].key = k; play(u, k, v); break; }
        case I_KNOB:
            if (u->assign) { const int k = give(u, q.id); u->assign = 0; if (k >= 0) { u->f[f].kind = I_DEPTH; u->f[f].id = (int16_t)k; u->f[f].v0 = u->s->p.slot[k].depth; u->sel = q.id; mui_say(u, "веди палец: насколько", "drag: how much"); } else u->f[f].on = 0; break; }
            u->sel = q.id; u->f[f].v0 = u->s->p.v[q.id];
            if (u->tapid == q.id && u->ms - u->tapat < 350) { set(u, q.id, wt_params[q.id].first); u->f[f].v0 = u->s->p.v[q.id]; u->tapid = -1; } else { u->tapid = q.id; u->tapat = u->ms; }
            break;
        case I_DEPTH: if (!u->s->p.slot[q.id].src) { u->f[f].on = 0; break; } u->f[f].v0 = u->s->p.slot[q.id].depth; if (u->tapid == 1000 + q.id && u->ms - u->tapat < 350) { u->s->p.slot[q.id].depth = 0; u->f[f].v0 = 0; } u->tapid = 1000 + q.id; u->tapat = u->ms; break;
        case I_LFO: draw(u, f, x, y); break;
        default: break;
        }
        return;
    }
}
void mui_move(mui *u, int f, int x, int y)
{
    if (f < 0 || f >= MUI_FINGERS || !u->f[f].on) return;
    const int dx = x - u->f[f].x0, dy = u->f[f].y0 - y;
    if (dx > 5 || dx < -5 || dy > 5 || dy < -5) { if (!u->f[f].moved && u->f[f].kind == I_KNOB) { u->tapid = -1; } u->f[f].moved = 1; }
    switch (u->f[f].kind) {
    case I_KEYS: {
        int       v;
        const int k = y >= KEYS_Y - 12 ? key_at(u, x, y < KEYS_Y ? KEYS_Y : y, &v) : -1;
        if (k != u->f[f].key) { if (u->f[f].key >= 0) play(u, u->f[f].key, 0); if (k >= 0) play(u, k, v); u->f[f].key = k; }
        break;
    }
    case I_KNOB: { /* the whole way in 130 points, up or to the right */
        const int p = u->f[f].id, a = wt_params[p].least, z = wt_params[p].most;
        if (u->f[f].moved) set(u, p, u->f[f].v0 + (dx + dy) * (z - a) / 130);
        break;
    }
    case I_DEPTH: { if (u->f[f].moved) { u->s->p.slot[u->f[f].id].depth = (int8_t)lim(u->f[f].v0 + (dx + dy), -100, 100); u->touched = 1; } break; }
    case I_LFO: if (u->page == MP_LFO && !u->over) draw(u, f, x, y); break;
    default: break;
    }
    u->f[f].x = (int16_t)x; u->f[f].y = (int16_t)y;
}
void mui_up(mui *u, int f)
{
    if (f < 0 || f >= MUI_FINGERS || !u->f[f].on) return;
    u->f[f].on = 0;
    if (u->f[f].key >= 0) { play(u, u->f[f].key, 0); u->f[f].key = -1; return; }
    if (u->f[f].item >= u->n) return;
    const mui_item q = u->it[u->f[f].item];
    if (q.kind != u->f[f].kind || !in(R(q.r.x - 8, q.r.y - 8, q.r.w + 16, q.r.h + 16), u->f[f].x, u->f[f].y)) return; /* it went away: nothing meant */
    switch (q.kind) {
    case I_TAB: page(u, q.id); break;
    case I_BTN: press_btn(u, &q); break;
    case I_PICK: pick(u, q.id); break;
    case I_TYPE: type(u, q.id); break;
    case I_TOG: u->sel = q.id; set(u, q.id, !u->s->p.v[q.id]); if (q.id == WP_Y_SYNC || (q.id < WP_M1 && q.id >= WP_L1_RATE)) mui_all(u); break;
    case I_ENUM: u->sel = q.id; over(u, MO_CHOICE); u->what = q.id; mui_all(u); break;
    case I_FXROW: if (u->f[f].x < q.r.x + 30) set(u, k_fxat[q.id], !u->s->p.v[k_fxat[q.id]]); if (u->fx != q.id) { u->fx = q.id; u->sel = -1; mui_all(u); } break;
    default: break;
    }
}
static int key_note(int code)
{
    static const uint8_t k[][2] = { { AG_KEY_Z, 0 }, { AG_KEY_S, 1 }, { AG_KEY_X, 2 }, { AG_KEY_D, 3 }, { AG_KEY_C, 4 }, { AG_KEY_V, 5 }, { AG_KEY_G, 6 }, { AG_KEY_B, 7 }, { AG_KEY_H, 8 }, { AG_KEY_N, 9 }, { AG_KEY_J, 10 }, { AG_KEY_M, 11 }, { AG_KEY_COMMA, 12 },
        { AG_KEY_Q, 12 }, { AG_KEY_2, 13 }, { AG_KEY_W, 14 }, { AG_KEY_3, 15 }, { AG_KEY_E, 16 }, { AG_KEY_R, 17 }, { AG_KEY_5, 18 }, { AG_KEY_T, 19 }, { AG_KEY_6, 20 }, { AG_KEY_Y, 21 }, { AG_KEY_7, 22 }, { AG_KEY_U, 23 }, { AG_KEY_I, 24 }, { AG_KEY_9, 25 }, { AG_KEY_O, 26 }, { AG_KEY_0, 27 }, { AG_KEY_P, 28 } };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) if (k[i][0] == code) return k[i][1];
    return -1;
}
static void next_knob(mui *u, int d)
{
    int at = -1;
    for (int i = 0; i < u->n; i++) if ((u->it[i].kind == I_KNOB || u->it[i].kind == I_TOG || u->it[i].kind == I_ENUM) && u->it[i].id == u->sel) at = i;
    for (int i = 0; i < u->n; i++) {
        at = at < 0 ? (d > 0 ? 0 : u->n - 1) : (at + d + u->n) % u->n;
        if (u->it[at].kind == I_KNOB || u->it[at].kind == I_TOG || u->it[at].kind == I_ENUM) { u->sel = u->it[at].id; return; }
    }
}
int mui_key(mui *u, int code, int ch, int repeat)
{
    if (u->over == MO_FORMULA || u->over == MO_NAME) {
        if (code == AG_KEY_ENTER || code == AG_KEY_KP_ENTER) done(u);
        else if (code == AG_KEY_ESC) over(u, MO_NONE);
        else if (code == AG_KEY_BACKSPACE) { rub(u); if (u->over == MO_FORMULA) look(u); }
        else if (code == AG_KEY_LEFT) { if (u->caret) u->caret--; }
        else if (code == AG_KEY_RIGHT) { if (u->text[u->caret]) u->caret++; }
        else if (code == AG_KEY_HOME) u->caret = 0;
        else if (code == AG_KEY_END) u->caret = (int)len(u->text);
        else if (ch >= ' ' && ch < 127) { char c[2] = { (char)ch, 0 }; if (u->over == MO_NAME && ch >= 'a' && ch <= 'z') c[0] = (char)(ch - 32); insert(u, c); if (u->over == MO_FORMULA) look(u); }
        return 0;
    }
    if (code == AG_KEY_ESC) { if (u->assign) { u->assign = 0; return 0; } if (u->over) { over(u, MO_NONE); return 0; } if (u->page != MP_HOME) { page(u, MP_HOME); return 0; } return 1; }
    if (code >= AG_KEY_F1 && code < AG_KEY_F1 + MP_N) { page(u, code - AG_KEY_F1); return 0; }
    if (code == AG_KEY_TAB) { page(u, (u->page + 1) % MP_N); return 0; }
    if (code == AG_KEY_PAGEUP) { if (u->oct < 7) u->oct++; return 0; }
    if (code == AG_KEY_PAGEDOWN) { if (u->oct > -1) u->oct--; return 0; }
    if (code == AG_KEY_LEFT || code == AG_KEY_RIGHT) { next_knob(u, code == AG_KEY_RIGHT ? 1 : -1); return 0; }
    if ((code == AG_KEY_UP || code == AG_KEY_DOWN) && u->sel >= 0) {
        const int full = wt_params[u->sel].most - wt_params[u->sel].least, d = full > 100 ? (repeat ? full / 50 : full / 100) : 1;
        set(u, u->sel, u->s->p.v[u->sel] + (code == AG_KEY_UP ? d : -d));
        return 0;
    }
    if (code == AG_KEY_LBRACKET) { use_preset(u, u->preset - 1); return 0; }
    if (code == AG_KEY_RBRACKET) { use_preset(u, u->preset + 1); return 0; }
    const int n = key_note(code);
    if (n >= 0 && code < 256) {
        const int k = 12 * (u->oct + 1) + n;
        if (repeat || u->kbd[code] == k + 1) return 0;
        if (u->kbd[code]) play(u, u->kbd[code] - 1, 0);
        if (k >= 0 && k < 128) { u->kbd[code] = (uint8_t)(k + 1); play(u, k, 100); }
    }
    return 0;
}
void mui_keyup(mui *u, int code)
{
    if (code < 0 || code > 255 || !u->kbd[code]) return;
    play(u, u->kbd[code] - 1, 0);
    u->kbd[code] = 0;
}

void mui_init(mui *u, wt *s, wt_preset *t)
{
    uint8_t *z = (uint8_t *)u;
    for (size_t i = 0; i < sizeof *u; i++) z[i] = 0;
    u->s = s; u->t = t; u->oct = 3; u->sel = -1; u->tapid = -1;
    /* the ring of a knob: how far round every point is, 0..250 from lower left
     * over the top to lower right, 255 in the gap below */
    for (int j = 0; j < 32; j++) for (int i = 0; i < 32; i++) {
        const float x = (float)i - 15.5f, y = 15.5f - (float)j, r = wt_sqrt(x * x + y * y);
        float       lo = 0, hi = 0.5f; /* cos falls from 0 to half a turn: look it up from behind */
        const float c = r > 0.1f ? y * wt_rcp(r) : 1;
        for (int k = 0; k < 14; k++) { const float m = 0.5f * (lo + hi); if (wt_sin1(m + 0.25f) > c) lo = m; else hi = m; }
        const float turn = (x < 0 ? -lo : lo) + 0.375f; /* .75 of a turn is the whole way */
        u->ka[j][i] = turn < 0 || turn > 0.75f ? 255 : (uint8_t)(turn * (250 / 0.75f));
        u->kc[j][i] = (uint8_t)((int)(15 * wt_clamp(2.0f - wt_abs(r - 12.2f), 0, 1)) | (int)(15 * wt_clamp(1.3f - wt_abs(r - 14.9f), 0, 1)) << 4);
    }
    mui_all(u);
}
