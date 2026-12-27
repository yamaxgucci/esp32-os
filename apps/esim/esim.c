/*
 * ESIM - a consumer eSIM card (eUICC, GSMA SGP.22) in software, for trying an
 * LPA or an SM-DP+ without buying a card.
 *
 *   esim                    the screen: EID, profiles, enable, disable, delete
 *   esim wire               the same, with the console's cable given to the card
 *                           until the PC (tools/esim/bridge.py) lets it go
 *   esim list | check       profiles; are the stored packages still whole
 *   esim enable N | disable N | delete N
 *   en | ru                 the language of the screen
 *   idle=N                  give the cable back after N seconds of silence
 *
 * IT IS A TEST CARD.  Its certificates are the open ones of SGP.26, no
 * operator's server accepts them, and a profile in it is kept, not run: no
 * telephone gets a network from this.  docs/20-esim.md.
 *
 * The files are in C:\ESIM: IDENT.DAT comes from tools/esim/mkident.py.
 *
 * One thread: a card answers one question at a time, and the screen is drawn
 * when there is none.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
/* the cable is 0.82, the random numbers 0.84: an older kernel says so itself */
#define AG_APP_ABI_MINOR 84u
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>

#include "string.h"

#include "es_ui.h"
#include "eu_test_root.h"
#include "eu_wire.h"

AG_APP_SIZED("ESIM", "1.0", "argon", 0, 8 * 1024, 4 * 1024);

#define DIR "C:\\ESIM"
#if defined(MG_SMALL) || defined(ES_SMALL)
#define BAND 8
#else
#define BAND 48 /* the statics are in external memory: fewer trips to the panel */
#endif

static eu_card_t s_card;
static es_ui_t   s_ui;
static uint16_t  s_band[ES_W * BAND];

/* ---- files ----------------------------------------------------------------- */

static void path(char to[32], const char *name)
{
    ag_strlcpy(to, DIR "\\", 32);
    ag_strlcpy(to + sizeof(DIR), name, 32 - sizeof(DIR));
}

/*
 * A profile comes in pieces of a kilobyte and each is the end of the same
 * file.  Opened and closed for every one of them, littlefs copies the block the
 * file ends in each time; so the file stays open until anything else is asked
 * of the store.  That keeps the order the card counts on: what says that the
 * profile is there is another file, and it is not begun before this one is
 * closed, and well.
 *
 * The same for reading: the metadata of a profile is looked through a few bytes
 * at a time, and opening costs a hundred times what those bytes do.
 */
static ag_handle_t s_file = -1;
static bool        s_reading;
static char        s_name[13];
static bool        s_broken; /* it did not close well: nothing may build on it */

static bool settle(void)
{
    const ag_handle_t h = s_file;
    s_file = -1;
    if (h >= 0 && ag_close(h) != AG_OK) {
        s_broken = true;
    }
    return !s_broken;
}

static int32_t f_size(void *ctx, const char *name)
{
    char      p[32];
    ag_stat_t st;
    (void)ctx;
    if (!settle()) {
        return -1;
    }
    path(p, name);
    return ag_stat(p, &st) == AG_OK ? (int32_t)st.size : -1;
}

static int32_t f_read(void *ctx, const char *name, uint32_t off, void *buf,
                      uint32_t n)
{
    char p[32];
    (void)ctx;
    if (s_file < 0 || !s_reading || strcmp(name, s_name) != 0) {
        if (!settle()) {
            return -1;
        }
        path(p, name);
        s_file = ag_open(p, AG_O_RDONLY);
        if (s_file < 0) {
            return -1;
        }
        s_reading = true;
        ag_strlcpy(s_name, name, sizeof(s_name));
    }
    int32_t got = ag_seek(s_file, off, AG_SEEK_SET) >= 0 ? 0 : -1;
    while (got >= 0 && (uint32_t)got < n) {
        const int32_t k = ag_read(s_file, (uint8_t *)buf + got, n - (uint32_t)got);
        if (k <= 0) {
            break;
        }
        got += k;
    }
    return got;
}

static bool f_write(void *ctx, const char *name, uint32_t off, const void *buf,
                    uint32_t n)
{
    char p[32];
    (void)ctx;
    if (off == 0 || s_file < 0 || s_reading || strcmp(name, s_name) != 0) {
        if (!settle()) {
            return false;
        }
        path(p, name);
        s_file = ag_open(p, AG_O_WRONLY | (off ? AG_O_APPEND
                                               : AG_O_CREATE | AG_O_TRUNC));
        if (s_file < 0) {
            return false;
        }
        s_reading = false;
        ag_strlcpy(s_name, name, sizeof(s_name));
    }
    bool ok = true;
    for (uint32_t done = 0; ok && done < n;) {
        const int32_t k = ag_write(s_file, (const uint8_t *)buf + done, n - done);
        ok = k > 0;
        done += ok ? (uint32_t)k : 0;
    }
    /* Only the packages are long and in pieces. */
    if (!ok || strstr(name, ".UPP") == NULL) {
        ok = settle() && ok;
    }
    return ok;
}

static void f_remove(void *ctx, const char *name)
{
    char p[32];
    (void)ctx;
    (void)settle();
    s_broken = false; /* the card gave the package up */
    path(p, name);
    (void)ag_unlink(p);
}

static uint32_t f_room(void *ctx)
{
    ag_fsinfo_t fs;
    (void)ctx;
    (void)settle();
    if (ag_mountinfo("/sys", &fs) != AG_OK) {
        return 0;
    }
    return fs.free > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)fs.free;
}

/* ---- the cable --------------------------------------------------------------- */

static bool     s_wired;
static uint32_t s_heard; /* when the last whole frame came */
static uint32_t s_asked, s_busy_ms, s_longest_ms, s_drawn_ms; /* where the time goes */

static bool wire_open(void)
{
    /* What was printed must be on its way before the port changes hands. */
    ag_delay(100);
    const ag_err_t e = ag_api()->con->wire_open(0);
    if (e != AG_OK) {
        ag_printf("esim: the cable cannot be had: %s\n", ag_strerror(e));
        return false;
    }
    ag_flush_input(); /* what the PC sent too early came in as keys */
    s_wired = true;
    s_heard = ag_millis();
    return true;
}

static void wire_close(void)
{
    if (s_wired) {
        ag_delay(50); /* the last answer leaves */
        (void)ag_api()->con->wire_close();
        s_wired = false;
    }
}

/* One question from the PC.  Asked again with the same number, it gets the
 * same answer and nothing is done twice: see eu_wire.h.  True for "done". */
static bool answer(const eu_wire_t *rx, uint32_t len)
{
    static uint8_t  frame[EU_WIRE_MAX];
    static uint32_t size;
    static uint8_t  type, seq;
    static uint8_t  reply[EU_REPLY_MAX];
    uint32_t        n = 0;

    if (size == 0 || rx->b[2] != type || rx->b[3] != seq) {
        type = rx->b[2];
        seq = rx->b[3];
        switch (type) {
        case 'H':
            reply[0] = EU_WIRE_VERSION;
            reply[1] = (uint8_t)s_ui.state;
            memcpy(reply + 2, s_card.eid, 16);
            n = 18;
            break;
        case 'R':
            if (s_ui.state == EU_OK) eu_card_reset(&s_card);
            break;
        case 'A':
            if (s_ui.state == EU_OK) {
                n = eu_card_apdu(&s_card, rx->b + 6, len, reply);
            }
            break;
        case 'Q': break;
        default: size = 0; return false;
        }
        size = eu_wire_frame(frame, (uint8_t)(type | 0x20), seq, reply, n);
    }
    (void)ag_api()->con->wire_write(frame, size);
    return type == 'Q';
}

/* Reads for up to `ms`.  1: something was asked and answered; 2: it was the
 * last of it. */
static int wire_turn(uint32_t ms)
{
    static eu_wire_t rx;
    uint8_t          in[64];
    int              did = 0;
    const int32_t    n = ag_api()->con->wire_read(in, sizeof(in), ms);
    for (int32_t i = 0; i < n; i++) {
        uint32_t len;
        if (eu_wire_feed(&rx, in[i], &len) != 0) {
            const uint32_t t = ag_millis();
            did = answer(&rx, len) ? 2 : did | 1;
            s_heard = ag_millis();
            s_asked++;
            s_busy_ms += s_heard - t;
            if (s_heard - t > s_longest_ms) s_longest_ms = s_heard - t;
        }
    }
    return did;
}

/* ---- in words ------------------------------------------------------------------ */

static const char *trouble(int state)
{
    switch (state) {
    case EU_NO_IDENT:
        return "there is no " DIR "\\IDENT.DAT; tools/esim/mkident.py makes it "
               "on a PC";
    case EU_BAD_IDENT:
        return DIR "\\IDENT.DAT is broken; make it again with "
                   "tools/esim/mkident.py";
    case EU_NOT_TEST:
        return "the certificate is not under the SGP.26 test root: this card "
               "takes no other";
    case EU_NO_RANDOM:
        return "no random number generator: it takes firmware with ABI 0.84 or "
               "later";
    default: return "?";
    }
}

static const char *result(int code, bool en)
{
    switch (code) {
    case EU_ST_NOT_FOUND: return en ? "there is no such profile" : "такого профиля нет";
    case EU_ST_WRONG_STATE:
        return en ? "it is in that state already, or enabled"
                  : "профиль не в том состоянии";
    case EU_ST_POLICY:
        return en ? "the profile's own rules forbid it"
                  : "правила самого профиля это запрещают";
    default: return en ? "it could not be written" : "не удалось записать на диск";
    }
}

/* What it takes, for whoever fits it onto a small board. */
static void memory(void)
{
    ag_meminfo_t m;
    ag_meminfo(&m);
    ag_printf("memory: %u KB of the fast kind free,\n%u bytes of the stack never used\n",
              (unsigned)(m.fast_free / 1024), (unsigned)ag_stack_left());
}

static int list(bool check)
{
    int bad = 0, n = 0;
    /* Short lines: the CYD's console has forty columns. */
    ag_printf("EID %s\nA TEST card: no operator takes it.\n", s_ui.eid);
    for (int i = 0; i < s_ui.n; i++) {
        const int s = s_ui.slot[i];
        ag_printf("%d  %s  %s\n   %s (%s)\n   %u bytes", i + 1, s_ui.iccid[i],
                  eu_card_enabled(&s_card) == s ? "ENABLED" : "disabled",
                  s_ui.name[i], s_ui.by[i], (unsigned)s_card.prof[s].size);
        if (check) {
            const bool ok = eu_card_verify(&s_card, s);
            ag_printf(", %s", ok ? "whole" : "DAMAGED");
            bad += !ok;
        }
        ag_printf("\n");
        n++;
    }
    for (int i = 0, k = 0; i <= EU_NOTES; i++) {
        if (i < EU_NOTES) k += s_card.note[i].used;
        else ag_printf("%d profiles, %d notifications for the server\n", n, k);
    }
    if (check) memory();
    return bad ? 1 : 0;
}

/* ---- the screen ------------------------------------------------------------------ */

static void draw(void)
{
    static bool told;
    for (int y = s_ui.y0; y < s_ui.y1; y += BAND) {
        const int h = s_ui.y1 - y < BAND ? s_ui.y1 - y : BAND;
        es_ui_band(&s_ui, s_band, y, h);
        const ag_blit_t b = {.px = s_band, .stride = ES_W * 2, .surf_w = ES_W,
                             .surf_h = ES_H, .x = 0, .y = (uint16_t)y,
                             .w = ES_W, .h = (uint16_t)h};
        const ag_err_t e = ag_gfx_present(&b);
        if (e != AG_OK && !told) {
            ag_printf("esim: the display refused a picture: %s\n", ag_strerror(e));
            told = true;
        }
    }
    s_ui.y0 = s_ui.y1 = 0;
}

static bool loading(void)
{
    return s_card.s.state == EU_S_LOADING && ag_millis() - s_heard < 10000;
}

/* What was pressed.  True: leave. */
static bool obey(int what)
{
    const bool en = s_ui.en;
    int        code = EU_ST_OK;

    switch (what) {
    case ES_QUIT: return true;
    case ES_CABLE:
        if (s_wired) {
            wire_close();
        } else if (!wire_open()) {
            es_ui_say(&s_ui, en ? "The cable cannot be had" : "Кабель занять не удалось");
        }
        s_ui.cable = s_wired;
        es_ui_say(&s_ui, s_wired ? (en ? "The cable is the card's, the console is off it"
                                       : "Кабель отдан карте, консоль с него снята")
                                 : "");
        es_ui_dirty(&s_ui, 0, ES_H);
        return false;
    case ES_ENABLE:
    case ES_DISABLE:
    case ES_DELETE:
        break;
    default: return false;
    }
    if (s_ui.n == 0) {
        return false;
    }
    if (loading()) {
        es_ui_say(&s_ui, en ? "Wait for the download" : "Подождите конца загрузки");
        return false;
    }
    const int slot = s_ui.slot[s_ui.sel];
    code = what == ES_ENABLE    ? eu_card_enable(&s_card, slot)
           : what == ES_DISABLE ? eu_card_disable(&s_card, slot)
                                : eu_card_delete(&s_card, slot);
    es_ui_say(&s_ui, code == EU_ST_OK ? "" : result(code, en));
    return false;
}

static int run(bool wire, uint32_t idle)
{
    ag_gfxinfo_t info;
    bool         screen = AG_HAS(ag_api()->gfx, present) &&
                  ag_gfx_acquire(&info) == AG_OK;
    if (screen && (info.width < ES_W || info.height < ES_H)) {
        ag_gfx_release();
        screen = false;
    }
    if (!screen && !wire) {
        ag_printf("esim: no 320x240 display; `esim list` and `esim wire` do "
                  "without one\n");
        return list(false);
    }
    if (wire) {
        ag_printf("esim: the cable is the card's now,\nuntil the PC is done or "
                  "%u s of silence\n", (unsigned)(idle / 1000));
        if (!wire_open()) {
            return 1;
        }
    }
    s_ui.cable = s_wired;
    es_ui_dirty(&s_ui, 0, ES_H);

    const bool ends = wire; /* asked for from the console: it goes back there */
    uint32_t   seen = s_card.changes;
    bool       quit = false;
    while (!quit) {
        ag_event_t ev;
        ag_heartbeat();
        const int did = s_wired ? wire_turn(20) : 0;
        if (ends && (did == 2 || (s_wired && ag_millis() - s_heard > idle))) {
            break;
        }
        for (uint32_t wait = s_wired ? 0 : 40; ag_poll_event(&ev, wait); wait = 0) {
            int what = ES_NOTHING;
            switch (ev.type) {
            case AG_EV_QUIT: quit = true; break;
            case AG_EV_FOCUS_GAINED:
                if (screen) (void)ag_gfx_acquire(&info);
                es_ui_dirty(&s_ui, 0, ES_H);
                break;
            case AG_EV_KEY_DOWN:
                if (!ev.key.repeat) what = es_ui_key(&s_ui, ev.key.keycode);
                break;
            case AG_EV_POINTER_DOWN: what = es_ui_down(&s_ui, ev.ptr.x, ev.ptr.y); break;
            case AG_EV_POINTER_UP: what = es_ui_up(&s_ui, ev.ptr.x, ev.ptr.y); break;
            default: break;
            }
            quit |= obey(what);
            if (quit) break;
        }
        if (seen != s_card.changes) {
            seen = s_card.changes;
            es_ui_refresh(&s_ui);
        }
        es_ui_progress(&s_ui);
        /* While the PC talks it does not wait for a picture. */
        static int busy;
        busy = did ? busy + 1 : 0;
        if (screen && s_ui.y1 > s_ui.y0 && (busy == 0 || busy > 8)) {
            const uint32_t t = ag_millis();
            draw();
            s_drawn_ms += ag_millis() - t;
            busy = 0;
        }
    }
    wire_close();
    if (screen) ag_gfx_release();
    /* The key that ended it is also a character, and is still down: what it
     * has yet to say is not for the shell. */
    if (!ends) {
        ag_event_t     ev;
        const uint32_t t = ag_millis();
        while (ag_millis() - t < 400) {
            if (ag_poll_event(&ev, 50) && ev.type == AG_EV_KEY_UP) break;
        }
    }
    ag_flush_input();
    if (ends) {
        ag_printf("esim: the console has its cable back\n%u questions took %u ms,\n"
                  "the longest %u ms, the screen %u ms\n",
                  (unsigned)s_asked, (unsigned)s_busy_ms, (unsigned)s_longest_ms,
                  (unsigned)s_drawn_ms);
        memory();
    }
    return 0;
}

/* ---- arguments ----------------------------------------------------------------------- */

static bool same(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        if ((*a | 32) != *b) return false;
    }
    return *a == *b;
}

static int number(const char *a)
{
    int v = 0;
    while (*a >= '0' && *a <= '9' && v < 100000) v = v * 10 + *a++ - '0';
    return *a ? -1 : v;
}

int ag_main(int argc, char **argv)
{
    static const char *const k_do[] = {"list", "check", "enable", "disable", "delete", "wire"};
    int                      what = -1, which = 0;
    uint32_t                 idle = 120000;

    s_ui.en = ag_setting_get_int("english", 0) != 0;
    s_ui.percent = -1;
    for (int i = 1; i < argc; i++) {
        int k = 0;
        if (same(argv[i], "en") || same(argv[i], "ru")) {
            s_ui.en = same(argv[i], "en");
            continue;
        }
        if (strncmp(argv[i], "idle=", 5) == 0 && number(argv[i] + 5) > 0) {
            idle = (uint32_t)number(argv[i] + 5) * 1000u;
            continue;
        }
        while (k < 6 && !same(argv[i], k_do[k])) k++;
        if (k == 6 || what >= 0 ||
            (k >= 2 && k <= 4 && (++i >= argc || (which = number(argv[i])) < 1))) {
            ag_printf("esim [en|ru]                         the screen\n"
                      "esim wire [idle=SEC]                 the card on this cable (bridge.py)\n"
                      "esim list | check | enable N | disable N | delete N\n");
            return 2;
        }
        what = k;
    }

    static const eu_store_t store = {NULL, f_read, f_write, f_size, f_remove, f_room};
    (void)ag_mkdir(DIR);
    eu_random_source(ag_random);
    s_ui.card = &s_card;
    s_ui.state = eu_card_init(&s_card, &store, EU_TEST_ROOT);
    es_ui_refresh(&s_ui);
    if (s_ui.state != EU_OK) {
        ag_printf("esim: %s\n", trouble(s_ui.state));
        if (what >= 0 && what != 5) return 1;
    }
    if (what < 0 || what == 5) {
        return run(what == 5, idle);
    }
    if (what <= 1) {
        return list(what == 1);
    }
    if (which > s_ui.n) {
        ag_printf("esim: %s\n", result(EU_ST_NOT_FOUND, true));
        return 1;
    }
    const int slot = s_ui.slot[which - 1];
    const int code = what == 2   ? eu_card_enable(&s_card, slot)
                     : what == 3 ? eu_card_disable(&s_card, slot)
                                 : eu_card_delete(&s_card, slot);
    if (code != EU_ST_OK) {
        ag_printf("esim: %s\n", result(code, true));
        return 1;
    }
    es_ui_refresh(&s_ui);
    return list(false);
}
