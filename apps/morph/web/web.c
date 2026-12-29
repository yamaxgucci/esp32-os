/*
 * MORPH in a page - the same engine and the same screen, and around them a
 * browser in place of a board.  See build.py.
 *
 * The page asks for sound and for the picture; it keeps the files.  There is
 * one thread, so while a table is made the sound is asked for in between
 * (js_pump).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <stddef.h>
#include <string.h>

#include "morph_ui.h"
#include "wt_math.h"

#define OUT(name) __attribute__((export_name(name)))
__attribute__((import_module("js"), import_name("pump"))) void js_pump(void);

#define TEXT_MAX 8192
#define BLOCK 1024
#define WAVS 40
#define ARENA (48u * 1024 * 1024)

static wt        s;
static mui       u;
static wt_preset t;
static wt_work   work;
static wt_expr   expr;
static wt_table  tab[3];
static int16_t   frames[3][WT_FRAMES * WT_FRAME_PTS], pcm[BLOCK * 2], scope[150 * 2 + 640], wave[512 * 1024];
static uint8_t   slow[1536 * 1024] __attribute__((aligned(16))), fast[96 * 1024] __attribute__((aligned(16)));
static uint16_t  band[MUI_W * MUI_H];
static uint32_t  glass[MUI_W * MUI_H];
static int       need, making, stop, demo;
static uint32_t  now, t0, rate_ = 44100;
static struct { char name[20]; char text[TEXT_MAX]; } own[MUI_FILES];
static int       owns, own_new;
static struct { char name[32]; uint32_t at, n; } wav[WAVS];
static int       wavs;
static uint8_t   arena[ARENA];
static uint32_t  used;
static char      text[TEXT_MAX];

/* ---- what a freestanding program must bring itself ----------------------- */

void *memcpy(void *a, const void *b, size_t n) { uint8_t *p = a; const uint8_t *q = b; while (n--) *p++ = *q++; return a; }
void *memmove(void *a, const void *b, size_t n) { uint8_t *p = a; const uint8_t *q = b; if (p < q) while (n--) *p++ = *q++; else while (n--) p[n] = q[n]; return a; }
void *memset(void *a, int c, size_t n) { uint8_t *p = a; while (n--) *p++ = (uint8_t)c; return a; }
int memcmp(const void *a, const void *b, size_t n) { const uint8_t *p = a, *q = b; for (; n--; p++, q++) if (*p != *q) return *p - *q; return 0; }
size_t strlen(const char *a) { size_t n = 0; while (a[n]) n++; return n; }
static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static void copy(char *to, const char *from, size_t most) { size_t i = 0; for (; from[i] && i < most - 1; i++) to[i] = from[i]; to[i] = 0; }

/* ---- sound ---------------------------------------------------------------- */

static void note(void *a, int key, int vel) { (void)a; if (vel) wt_note_on(&s, key, vel); else wt_note_off(&s, key); }
static void phrase(uint32_t ms)
{
    static const uint8_t k[4][4] = { { 48, 55, 60, 63 }, { 44, 56, 60, 63 }, { 51, 58, 63, 67 }, { 46, 58, 62, 65 } };
    static int           was = -1, on, held[4], n;
    const int            one = s.p.v[WP_MODE] != 0, len = one ? 400 : 2400, at = (int)(ms / (uint32_t)len), up = (int)(ms % (uint32_t)len) > len * 3 / 4, step = at * 2 + up;
    if (step == was && demo == on) return;
    was = step; on = demo;
    for (int i = 0; i < n; i++) wt_note_off(&s, held[i]);
    n = 0;
    if (!demo || up) return;
    const uint8_t *c = k[(one ? at / 8 : at) % 4];
    if (one) held[n++] = c[(at * 3) % 4] - 12; else for (int i = 0; i < 4; i++) held[n++] = c[i];
    for (int i = 0; i < n; i++) wt_note_on(&s, held[i], one ? (at % 4 ? 90 : 120) : 100);
}
OUT("render") int16_t *web_render(int n) /* a multiple of 64, up to BLOCK */
{
    static uint32_t played;
    phrase((uint32_t)((uint64_t)played * 1000 / rate_));
    played += (uint32_t)n;
    wt_render(&s, pcm, n);
    if (n >= 256) memcpy(scope, pcm, 256 * 4);
    return pcm;
}

/* ---- tables and recordings ------------------------------------------------- */

static int32_t wav_read(void *arg, uint32_t at, void *to, int32_t n)
{
    const int i = *(int *)arg;
    if (at >= wav[i].n) return 0;
    if ((uint32_t)n > wav[i].n - at) n = (int32_t)(wav[i].n - at);
    memcpy(to, arena + wav[i].at + at, (size_t)n);
    return n;
}
static int wav_find(const char *name) { for (int i = 0; i < wavs; i++) if (same(wav[i].name, name)) return i; return -1; }
static int step(void *arg, int done)
{
    const wt_table *q = arg;
    u.busy = 1 + done * 98 / (q->frames ? q->frames : 1);
    js_pump();
    return !stop;
}
static void make(int o)
{
    wt_table       *q = tab;
    const wt_source r = t.osc[o];
    int             ok = 0;
    while (q == s.table[0] || q == s.table[1]) q++;
    q->d = frames[q - tab];
    if (r.kind == WTS_WAV) {
        int    i = wav_find(r.text);
        wt_wav f = { .read = wav_read, .arg = &i };
        wt_cut c;
        if (i < 0) mui_say(&u, "нет файла WAV", "the WAV is not there");
        else if (!wt_wav_open(&f)) mui_say(&u, "такой WAV не читается", "cannot read this WAV");
        else { wt_wav_cut(&f, r.size, WT_FRAMES, &work, &c); q->frames = c.frames; ok = wt_table_wav(q, &f, &c, &work, step, q); }
    }
    if (!ok) {
        const int known = r.kind != WTS_WAV && wt_expr_parse(&expr, r.text);
        if (!known) { (void)wt_expr_parse(&expr, "sin(t)"); if (r.kind != WTS_WAV) mui_say(&u, "формула с ошибкой", "the formula is wrong"); }
        q->frames = wt_expr_frames(&expr, WT_FRAMES);
        ok = wt_table_expr(q, &expr, known && r.kind == WTS_PARTIALS, &work, step, q);
    }
    if (ok) s.table[o] = q;
    u.busy = 0; u.ghostof = NULL;
}
static void sample(void)
{
    static float   x[256];
    static uint8_t tmp[1024];
    int            i = wav_find(t.sample);
    wt_wav         f = { .read = wav_read, .arg = &i };
    s.sample = (wt_sample){ 0 };
    if (!t.sample[0]) return;
    if (i < 0 || !wt_wav_open(&f)) { mui_say(&u, "нет файла WAV", "the WAV is not there"); return; }
    const uint32_t n = f.frames < sizeof wave / 2 ? f.frames : sizeof wave / 2;
    for (uint32_t at = 0; at < n; at += 256) {
        const int k = n - at < 256 ? (int)(n - at) : 256;
        (void)wt_wav_read(&f, at, x, k, tmp, sizeof tmp);
        for (int j = 0; j < k; j++) wave[at + (uint32_t)j] = (int16_t)(wt_clamp(x[j], -1, 1) * 32700);
    }
    s.sample = (wt_sample){ wave, n, (float)f.rate };
}
/* where the page puts a file: then web_wav_done.  0: no room */
OUT("wav_room") uint8_t *web_wav_room(uint32_t n) { return wavs < WAVS && n <= ARENA - used ? arena + used : 0; }
OUT("wav_done") int web_wav_done(uint32_t n) /* the name is in text_at() */
{
    int    i = wavs;
    wt_wav f = { .read = wav_read, .arg = &i };
    wav[i].at = used; wav[i].n = n;
    copy(wav[i].name, text, sizeof wav[i].name);
    if (!wt_wav_open(&f)) return 0;
    const int old = wav_find(wav[i].name);
    if (old >= 0) wav[old].name[0] = 0;
    wavs++; used += n + 15 & ~15u;
    return 1;
}

/* ---- wishes of the screen --------------------------------------------------- */

static void list_wavs(void)
{
    u.nfile = 0;
    for (int i = 0; i < wavs; i++) if (wav[i].name[0]) copy(u.file[u.nfile++], wav[i].name, sizeof u.file[0]);
    if (!u.nfile) mui_say(&u, "перетащи WAV на страницу", "drop a WAV on the page");
}
static void list_own(void) { u.nmine = owns; for (int i = 0; i < owns; i++) copy(u.mine[i], own[i].name, sizeof u.mine[0]); }
static void opened(void)
{
    s.p = t.p; need = 3; u.preset = -1;
    for (int i = 0; i < wt_nfpresets; i++) if (same(t.name, wt_fpresets[i].ru) || same(t.name, wt_fpresets[i].en)) { u.preset = i; u.cat = wt_fpresets[i].cat; }
    sample();
    mui_loaded(&u);
}
static void save(void)
{
    int i = 0;
    while (i < owns && !same(own[i].name, t.name)) i++;
    t.p = s.p;
    if (i == MUI_FILES || !wt_preset_write(&t, own[i].text, TEXT_MAX)) { mui_say(&u, "нет места", "no room"); return; }
    copy(own[i].name, t.name, sizeof own[i].name);
    if (i == owns) owns++;
    own_new = 1; u.preset = -1; u.touched = 0;
    mui_say(&u, "сохранено в браузере", "saved in the browser");
}
static void wishes(void)
{
    const int w = u.wish, a = u.arg;
    u.wish = MW_NONE;
    switch (w) {
    case MW_TABLE:
        if (a >= 100) { const int o = u.wavfor & 1; if (a - 100 < u.nfile) { copy(t.osc[o].text, u.file[a - 100], sizeof t.osc[o].text); t.osc[o].kind = WTS_WAV; t.osc[o].size = 0; need |= 1 << o; u.touched = 1; } }
        else if (a == 2) { need = 3; sample(); }
        else need |= 1 << a;
        break;
    case MW_SAMPLE: if (a - 100 < u.nfile) { copy(t.sample, u.file[a - 100], sizeof t.sample); s.p.v[WP_NOI_ON] = 1; s.p.v[WP_NOI_TYPE] = WN_SAMPLE; u.touched = 1; sample(); } break;
    case MW_WAVES: list_wavs(); mui_all(&u); break;
    case MW_MINE: list_own(); mui_all(&u); break;
    case MW_OPEN: if (a >= 0 && a < owns && wt_preset_read(&t, own[a].text, (int)strlen(own[a].text))) { opened(); u.preset = -1; } break;
    case MW_KILL: if (a >= 0 && a < owns) { for (int i = a; i + 1 < owns; i++) own[i] = own[i + 1]; owns--; own_new = 1; mui_say(&u, "удалено", "deleted"); list_own(); mui_all(&u); } break;
    case MW_SAVE: save(); break;
    case MW_QUIT: mui_say(&u, "это страница: закрой вкладку", "this is a page: close the tab"); break;
    default: break;
    }
}

/* ---- the page ---------------------------------------------------------------- */

OUT("text_at") char *web_text(void) { return text; }
OUT("init") int web_init(uint32_t rate, int en)
{
    if (wt_slow_size() > sizeof slow) return 0;
    rate_ = rate;
    wt_work_init(&work);
    wt_init(&s, slow, rate);
    wt_cache_give(&s, 0, fast, sizeof fast);
    s.limit = WT_POLY;
    wt_preset_init(&t);
    mui_init(&u, &s, &t);
    u.en = en; u.note = note; u.pcm = scope;
    copy(u.out, en ? "the browser" : "браузер", sizeof u.out);
    (void)wt_fpreset_get(0, en, &t);
    opened();
    return 1;
}
OUT("frame") int web_frame(uint32_t ms) /* 1: the picture has changed */
{
    mui_rect r;
    int      any = 0;
    if (making) return 0;
    now = ms;
    if (!t0) t0 = ms;
    if (u.wish) wishes();
    if (need && wt_tables_seen(&s)) {
        const int o = need & 1 && (s.p.v[WP_A_ON] || !(need & 2) || !s.p.v[WP_B_ON]) ? 0 : 1;
        need &= ~(1 << o);
        making = 1; make(o); making = 0;
    }
    u.voices = s.sounding;
    mui_tick(&u, ms);
    while (mui_take(&u, &r)) {
        mui_band(&u, band, r);
        for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) {
            const uint32_t c = band[y * r.w + x];
            glass[(r.y + y) * MUI_W + r.x + x] = 0xFF000000u | (c & 31) * 255 / 31 << 16 | (c >> 5 & 63) * 255 / 63 << 8 | (c >> 11) * 255 / 31;
        }
        any = 1;
    }
    return any;
}
OUT("glass") uint32_t *web_glass(void) { return glass; }
OUT("load") void web_load(int percent) { u.load = percent; }
OUT("down") void web_down(int f, int x, int y) { mui_down(&u, f, x, y); }
OUT("move") void web_move(int f, int x, int y) { mui_move(&u, f, x, y); }
OUT("up") void web_up(int f) { mui_up(&u, f); }
OUT("key") void web_key(int code, int ch, int repeat) { (void)mui_key(&u, code, ch, repeat); }
OUT("keyup") void web_keyup(int code) { mui_keyup(&u, code); }
OUT("demo") void web_demo(int on) { demo = on; }
OUT("has_midi") void web_has_midi(int on) { u.midi = on; mui_all(&u); }
OUT("midi") void web_midi(int st, int a, int b)
{
    a &= 127; b &= 127;
    switch (st & 0xF0) {
    case 0x80: case 0x90: {
        const int on = (st & 0xF0) == 0x90 && b;
        if (on) u.wire[a >> 5] |= 1u << (a & 31); else u.wire[a >> 5] &= ~(1u << (a & 31));
        note(NULL, a, on ? b : 0);
        break;
    }
    case 0xB0:
        if (a == 1) s.wheel = (float)b * (1.0f / 127);
        else if (a == 7 || (a >= 16 && a < 20) || a == 71 || a == 74) { s.p.v[a == 7 ? WP_VOL : a == 71 ? WP_F1_RES : a == 74 ? WP_F1_CUT : WP_M1 + a - 16] = (int16_t)(b * 1000 / 127); u.touched = 1; }
        else if (a == 64) wt_pedal(&s, b >= 64);
        else if (a == 120 || a == 123) { for (int i = 0; i < 4; i++) u.wire[i] = 0; wt_quiet(&s, a == 120); }
        break;
    case 0xC0: mui_preset(&u, a); break;
    case 0xA0: s.touch = (float)b * (1.0f / 127); break;
    case 0xD0: s.touch = (float)a * (1.0f / 127); break;
    case 0xE0: s.bend = (float)((b << 7 | a) - 8192) * (1.0f / 8192); break;
    default: break;
    }
}
/* a sound as text: the one on the screen, and those that were saved */
OUT("sound_get") int web_sound_get(void) { t.p = s.p; return wt_preset_write(&t, text, TEXT_MAX); }
OUT("sound_put") int web_sound_put(int n) { if (!wt_preset_read(&t, text, n)) return 0; opened(); return 1; }
OUT("own_changed") int web_own_changed(void) { const int n = own_new; own_new = 0; return n; }
OUT("own_count") int web_own_count(void) { return owns; }
OUT("own_get") char *web_own_get(int i) { return own[i].text; }
OUT("own_put") void web_own_put(int n)
{
    static wt_preset q;
    if (owns >= MUI_FILES || n >= TEXT_MAX || !wt_preset_read(&q, text, n)) return;
    copy(own[owns].name, q.name, sizeof own[0].name);
    memcpy(own[owns].text, text, (size_t)n); own[owns++].text[n] = 0;
}
