/*
 * MORPH - a wavetable synthesizer for a 320x240 screen, fingers, keys and MIDI.
 *
 *   morph                         the program, as it was left
 *   morph NAME.MPH                the same with that sound
 *   morph preset=N                with a sound of the factory, from 1
 *   morph OUT.WAV sec=8 preset=N  no screen: a phrase into a file, and what it cost
 *   morph bench                   no screen: how much of a core voices take here
 *
 *   demo                          play a phrase by itself, over and over
 *   ahead=N                       milliseconds of sound kept ready (23): fewer answer
 *                                 a key sooner, more forgive a slow moment
 *   rate=N                        44100 unless the output wants another
 *   pcm0 | pcmmix | pcmnull | ... where it sounds
 *   pages                         turns them by itself
 *   blind                         the same, and no screen is looked for, but all is painted: for a test
 *   en | ru, quit=SEC, log=SEC
 *
 * Threads: one makes sound and owns the engine, another lends it the second
 * core, a third listens to MIDI.  This one paints, reads fingers and files and
 * makes tables, looking at the fingers between two frames of a table.  What is
 * played goes to the sound thread through two rings, one for each who plays;
 * the numbers of the patch it simply reads (see wt.h).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifdef WT_SMALL /* letting the card go is as old as this */
#define AG_APP_ABI_MINOR 77u
#endif
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>
#include <string.h>

#include "ag_pcm.h"
#include "ag_pcm_stock.h"
#include "ag_mixwait.h"
#include "morph_ui.h"
#include "wt_math.h"

#ifdef WT_SMALL /* a chip with no memory outside: everything comes from the inner kind, and the card may have to give back its 44 KB while the program runs */
AG_APP_SIZED("MORPH", "1.0", "argon", 0, 8 * 1024, 4 * 1024);
#define BAND 8
#define AHEAD_MS 35
#define RATE 22050
#define TEXT_MAX 3072
#define get(n) ag_malloc_caps(n, AG_MEM_FAST)
#define SAMPLE_MOST 6000u
#define MATE_STACK 3072
#define SOUND_STACK 4096
#else
AG_APP_SIZED("MORPH", "1.0", "argon", 0, 8 * 1024, 3 * 1024 * 1024); /* the work has a thread of its own, see apart() */
#define BAND 16
#define AHEAD_MS 23
#define RATE 44100
#define TEXT_MAX 8192
#define get(n) ag_malloc(n)
#define SAMPLE_MOST (512u * 1024)
#define MATE_STACK 4096
#define SOUND_STACK 6144
#endif

#define CHUNK 256 /* frames a turn: 5.8 ms */
#define C_LEAVE 8192 /* free on C: after a file of ours, or other programs cannot keep their settings */

static wt          *s_s;
static mui         *s_ui;
static wt_preset    s_t;
static wt_work     *s_work;
#ifdef WT_SMALL
static wt_expr     *s_exprs; /* it and s_work lie in the line of the echo while a table is made */
#define s_expr (*s_exprs)
#else
static wt_expr      s_expr;
#endif
static wt_table     s_tab[3]; /* two that sound and one to make the next in */
static ag_pcm_t     s_out;
static int16_t      s_pcm[CHUNK * 2];
static uint16_t     s_band[MUI_W * BAND] __attribute__((aligned(4)));
static char         s_sink[AG_PATH_MAX], s_path[AG_PATH_MAX];
#ifdef WT_SMALL
#define s_text ((char *)s_band) /* one thread paints and saves, never both at once */
_Static_assert(sizeof s_band >= TEXT_MAX, "the text of a sound lies in the band");
#else
static char         s_text[TEXT_MAX];
#endif
static uint32_t     s_rate = RATE, s_turn;
static volatile int s_run, s_mate, s_live; /* the sound thread, its helper; s_live: somebody renders */
static int          s_ahead, s_screen, s_quit, s_ejected, s_blind, s_pages;
static volatile int s_need; /* need: tables to be made, a bit each */
static ag_gfxinfo_t s_info;
static ag_sem_t     s_go;
static ag_handle_t  s_midi = -1;

/* what is measured; percent are in sixteenths */
static volatile int      s_load, s_limit = WT_POLY;
static volatile uint32_t s_worst, s_deepest, s_heard, s_turns, s_sends;

static ag_pcm_stock_t s_stock;

/* ---- what is played ------------------------------------------------------ */

enum { EV_NOTE = 1, EV_PEDAL, EV_QUIET, EV_SAMPLE };
#define RING 64
static struct { volatile uint32_t e[RING], wr, rd; } s_ring[2]; /* 0: this thread, 1: MIDI */
static wt_sample    s_next; /* a recording on its way to the engine */
static int16_t     *s_wave;
static char         s_waveof[sizeof s_t.sample];

static void play(uint32_t e)
{
    const int a = (int)(e >> 8 & 255), b = (int)(e & 255);
    switch (e >> 16) {
    case EV_NOTE: if (b) wt_note_on(s_s, a, b); else wt_note_off(s_s, a); break;
    case EV_PEDAL: wt_pedal(s_s, b); break;
    case EV_QUIET: wt_quiet(s_s, b); break;
    case EV_SAMPLE: s_s->sample = s_next; break;
    default: break;
    }
}
#ifdef WT_SMALL
#define STAMP(x) (void)(x) /* no mixer on that board, and no memory for a list */
#else
#define STAMP(x) (s_stamp = (x))
static uint16_t     s_stamp;       /* the place of the next message, if it was told */
static uint16_t     s_place[RING]; /* of ring 1: the places that came with the notes */
static ag_mixwait_t s_wait;
#define LED_US 46000              /* ready while another program leads: notes that come early do not hear it, and there are fewer holes */
static uint32_t     s_led;         /* when a note with a place came last, ms */
static int32_t      s_late;        /* of this turn's notes the latest, in frames */
#define SAID 200
static struct { uint32_t at; int32_t late; uint8_t key; } s_said[SAID]; /* the first notes that had a place: for log= */
static volatile int s_nsaid;
static void said(uint32_t e, uint32_t at, uint32_t place)
{
    if (e >> 16 != EV_NOTE || !(e & 255) || s_nsaid >= SAID) return;
    s_said[s_nsaid].at = at; s_said[s_nsaid].late = (int32_t)(at - place); s_said[s_nsaid].key = (uint8_t)(e >> 8);
    __sync_synchronize();
    s_nsaid++;
}
#endif
/* What is to sound in the next WT_B frames, that begin at `at` of the mixer's sound. */
#ifdef WT_SMALL
static void take(void)
#else
static void take_at(int placed, uint32_t at)
#endif
{
#ifndef WT_SMALL
    uint32_t e, p;
    while (ag_mixwait_get(&s_wait, placed ? at + WT_B : at + 0x7FFFFFFFu, &p, &e)) { if (placed) said(e, at, p); play(e); }
#endif
    for (int k = 0; k < 2; k++) while (s_ring[k].rd != s_ring[k].wr) {
        __sync_synchronize();
        const uint32_t v = s_ring[k].e[s_ring[k].rd % RING];
#ifndef WT_SMALL
        const uint16_t stamp = k ? s_place[s_ring[k].rd % RING] : 0;
        __sync_synchronize();
        s_ring[k].rd++;
        if (v >> 16 == EV_QUIET) s_wait.n = 0;
        if (stamp && placed) {
            p = ag_mixstamp_place(stamp, at);
            s_led = ag_millis() | 1;
            if (ag_mixwait_put(&s_wait, p, at + WT_B, s_rate, v)) continue;
            said(v, at, p);
            if ((int32_t)(at - p) > s_late) s_late = (int32_t)(at - p);
        }
        play(v);
#else
        play(v);
        __sync_synchronize();
        s_ring[k].rd++;
#endif
    }
}
#ifndef WT_SMALL
static void take(void) { take_at(0, 0); }
#endif
static void send(int ring, int what, int a, int b)
{
    for (int i = 0; s_ring[ring].wr - s_ring[ring].rd >= RING && i < 100; i++) { if (s_live) ag_delay(1); else take(); }
    if (s_ring[ring].wr - s_ring[ring].rd >= RING) return; /* the sound stands still: there is nobody to tell */
    s_ring[ring].e[s_ring[ring].wr % RING] = (uint32_t)(what << 16 | a << 8 | b);
#ifndef WT_SMALL
    if (ring) { s_place[s_ring[ring].wr % RING] = s_stamp; s_stamp = 0; }
#endif
    __sync_synchronize();
    s_ring[ring].wr++;
}
static void drained(void) { for (int i = 0; s_ring[0].rd != s_ring[0].wr && i < 300; i++) { if (s_live) ag_delay(1); else take(); } }
static void ui_note(void *arg, int key, int vel) { (void)arg; send(0, EV_NOTE, key, vel); }

/* ---- sound --------------------------------------------------------------- */

static void wake(void *arg) { (void)arg; ag_sem_give(s_go); }
static void rest(void) { ag_delay(1); }
static void mate_thread(void *arg)
{
    (void)arg;
    while (s_mate) if (ag_sem_take(s_go, 100)) wt_help(s_s);
}
static void loudest(void)
{
    int k = 0;
    for (int i = 0; i < CHUNK * 2; i++) { const int v = s_pcm[i] < 0 ? -s_pcm[i] : s_pcm[i]; if (v > k) k = v; }
    const uint32_t p = (uint32_t)k * 100 / 32767;
    if (p > s_heard) s_heard = p;
}
static volatile uint32_t s_low = ~0u, s_high; /* frames the mixer held of ours, the least and the most */
/* What is late is made up out of what the output holds.  Voices go only when
 * that is being spent and it is still getting later, and come back by one. */
static void sound_turn(void)
{
    int32_t         ahead = s_ahead * (int32_t)s_turn;
    static int      calm, mean, turns;
    static int      since = 9999, hold = 100; /* turns since the saws came back, and how long they are to wait */
    static int32_t  owed;           /* how late it was when that was last looked at */
    static uint32_t give = ~0u;     /* what handing a turn over costs when nothing is waited for: a USB card's rate changer */
    const ag_time_t t = ag_micros();
#ifdef WT_SMALL
    take();
    wt_render(s_s, s_pcm, CHUNK);
#else
    uint32_t  at = 0, held = 0;
    const int placed = s_stock.on > 0 && ag_mixpos_next(&s_out, &at, &held);
    for (int i = 0; i < CHUNK; i += WT_B) { take_at(placed, at + (uint32_t)i); wt_render(s_s, s_pcm + 2 * i, WT_B); }
    if (s_led && ag_millis() - s_led < 3000 && ahead < LED_US) ahead = LED_US;
    ahead = ag_pcm_stock_ahead(&s_stock, ahead);
    if (placed) ag_pcm_stock_yield(&s_out, &s_stock, held, s_late, ahead);
    s_late = 0;
#endif
    const uint32_t us = (uint32_t)(ag_micros() - t);
    ag_pcm_mark_render(&s_out, us);
    if (us > s_worst) s_worst = us;
    s_load += ((int)(us * 1600u / s_turn) - s_load) / 32;
    loudest();
    if (s_out.sink == AG_PCM_SINK_WAV) { (void)ag_pcm_write(&s_out, s_pcm, CHUNK); return; }
    const int32_t late = (int32_t)(ag_micros() - s_out.next_due), behind = late > 0 ? late : 0;
    if ((uint32_t)behind > s_deepest) s_deepest = (uint32_t)behind;
    calm++;
    /* what the output holds is some 40 ms, and a voice needs a turn or two to
     * fade: a heavy chord is cut in its first 20 ms or it is heard to break */
    /* and once: what is late already takes a while to be made up, and cut for it
     * again and again a chord of four came down to one note */
    const int worse = behind > owed;
    if (calm % 6 == 0) owed = behind;
    if (behind > (int32_t)s_turn * 2 / 3 && mean > 88 * 16 && calm > 5 && worse) {
        const int saws = (int)wt_max(s_s->p.v[WP_A_ON] ? s_s->p.v[WP_A_UNI] : 0, s_s->p.v[WP_B_ON] ? s_s->p.v[WP_B_UNI] : 0), on = s_s->sounding;
        int       down = 0;
        for (int i = 0; i < WT_VOICES; i++) down += s_s->v[i].st == 1;
        if (down && down < on) s_s->limit = s_limit = down; /* first what was let go of already: the new chord covers it */
        else if (saws > 3 && s_s->thin > 3) {               /* then saws: a chord of thinner notes is still that chord */
            s_s->thin = s_s->thin > 5 && saws > 5 ? 5 : 3;
            hold = since < 700 ? 1700 : 100; since = 9999;  /* tried and could not: not again for ten seconds, or it would be heard to breathe */
        } else {                                            /* and notes last */
            const int fit = on * 80 * 16 / mean;
            s_limit = fit < 1 ? 1 : fit < on ? fit : on > 1 ? on - 1 : 1;
            s_s->limit = s_limit;
        }
        calm = 0; owed = behind;
    } else if (behind < (int32_t)s_turn && mean < 80 * 16 && s_limit < WT_POLY && calm > (mean < 70 * 16 ? 12 : 80)) { s_s->limit = ++s_limit; calm = 0; }
    else if (s_s->thin < WT_UNI && behind < (int32_t)s_turn && mean < 74 * 16 && --hold < 0) { s_s->thin = s_s->thin < 5 ? 5 : WT_UNI; since = 0; hold = 100; }
    if (since < 9999) since++;
    const int       known = ag_pcm_stock_before(&s_out, &s_stock);
    const ag_time_t w = ag_micros();
    (void)ag_pcm_write(&s_out, s_pcm, CHUNK);
    const uint32_t sent = (uint32_t)(ag_micros() - w);
    if (turns < 100) { turns++; if (sent < give) give = sent; }
    mean += ((int)((us + (sent < give ? sent : give)) * 1600u / s_turn) - mean) / 3;
    s_sends = sent > s_sends ? sent : s_sends;
    s_turns++;
    /* It had to wait because the output is full, or because another program was
     * at it: then nothing is ready, and to forgive the time would leave it so. */
    const int full = ag_pcm_stock_after(&s_out, &s_stock, ahead);
    if (full >= 0) { if (s_stock.left < s_low) s_low = s_stock.left; if (s_stock.left > s_high) s_high = s_stock.left; }
    if ((full >= 0 ? full : sent > give + s_turn / 2) && ag_micros() > s_out.next_due) s_out.next_due = ag_micros();
    /* All that was kept ready is spent and more: this sound is broken already.
     * The core is shared with the thread that feeds the screen, so it is let
     * in, and what is lost is not run after. */
    if (behind > ahead + 2 * (int32_t)s_turn) { ag_delay(behind > 60000 ? 30 : (uint32_t)behind / 2000); s_out.next_due = ag_micros(); if (known) s_stock.owe = ahead; return; }
    const ag_time_t due = s_out.next_due;
    ag_pcm_pace_wait(&s_out);
    if (s_out.next_due > due + s_out.chunk_us && s_out.next_due < due + (ag_time_t)ahead + 4 * s_out.chunk_us) s_out.next_due = due + s_out.chunk_us;
    ag_pcm_stock_pace(&s_out, &s_stock, ahead, behind != 0);
}
static volatile uint32_t s_left[2]; /* of the stacks: never used */
static void sound_thread(void *arg)
{
    (void)arg;
    for (int i = 0; i < s_ahead; i++) (void)ag_pcm_write(&s_out, s_pcm, CHUNK); /* silence: so much to be late in */
    ag_pcm_pace_start(&s_out);
    while (s_run) { sound_turn(); if (!(s_turns & 255)) s_left[0] = ag_stack_left(); }
}

/* ---- MIDI ---------------------------------------------------------------- */

static volatile int s_prog = -1; /* a sound asked for by the keyboard */
static void knob_to(int p, int v) { s_s->p.v[p] = (int16_t)(v * 1000 / 127); s_ui->touched = 1; }
static void midi(const uint8_t *m)
{
    const int a = m[1] & 127, b = m[2] & 127;
    if (m[0] == AG_MIXPOS_STATUS) { STAMP(ag_mixstamp(m)); return; }
    if (m[0] == AG_MIXPOS_HELLO) { /* whoever sends such notes asks first */
#ifndef WT_SMALL
        if (s_stock.on > 0) ag_mixpos_answer(m);
#endif
        return;
    }
    switch (m[0] & 0xF0) {
    case 0x80: case 0x90: {
        const int on = (m[0] & 0xF0) == 0x90 && b;
        if (on) s_ui->wire[a >> 5] |= 1u << (a & 31); else s_ui->wire[a >> 5] &= ~(1u << (a & 31));
        send(1, EV_NOTE, a, on ? b : 0);
        break;
    }
    case 0xA0: s_s->touch = (float)b * (1.0f / 127); break;
    case 0xB0:
        if (a == 1) s_s->wheel = (float)b * (1.0f / 127);
        else if (a == 7) knob_to(WP_VOL, b);
        else if (a >= 16 && a < 20) knob_to(WP_M1 + a - 16, b);
        else if (a == 64) send(1, EV_PEDAL, 0, b >= 64);
        else if (a == 71) knob_to(WP_F1_RES, b);
        else if (a == 74) knob_to(WP_F1_CUT, b);
        else if (a == 120 || a == 123) { for (int i = 0; i < 4; i++) s_ui->wire[i] = 0; send(1, EV_QUIET, 0, a == 120); }
        break;
    case 0xC0: s_prog = a; break;
    case 0xD0: s_s->touch = (float)a * (1.0f / 127); break;
    case 0xE0: { const int v = (b << 7 | a) - 8192; s_s->bend = (float)v * (v < 0 ? 1.0f / 8192 : 1.0f / 8191); break; }
    default: break;
    }
}
static int midi_take(void) /* 0: there was nothing */
{
    uint8_t       b[64]; /* four bytes a message, the last of no use */
    const int32_t n = ag_dev_read(s_midi, b, sizeof b);
    for (int32_t i = 0; i + 3 < n; i += 4) if (b[i] & 0x80) { midi(b + i); if (b[i] != AG_MIXPOS_STATUS) STAMP(0); }
    return n > 0;
}
static void midi_thread(void *arg) { (void)arg; while (s_run) if (!midi_take()) ag_delay(2); }
static volatile int s_apart, s_hear, s_hearing; /* the first thread reads the MIDI: it is asked to, it is at it */

/* ---- files --------------------------------------------------------------- */

static int same(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) { int x = *a, y = *b; if (x >= 'A' && x <= 'Z') x |= 32; if (y >= 'A' && y <= 'Z') y |= 32; if (x != y) return 0; }
    return *a == *b;
}
static int ends(const char *a, const char *e) { const size_t n = strlen(a), k = strlen(e); return n > k && same(a + n - k, e); }
static void join(char *to, const char *dir, const char *name, const char *ext) /* to[AG_PATH_MAX] */
{
    ag_strlcpy(to, dir, AG_PATH_MAX);
    const char *const more[3] = { to[strlen(to) - 1] == '\\' ? "" : "\\", name, ext };
    for (int i = 0; i < 3; i++) { const size_t k = strlen(to); ag_strlcpy(to + k, more[i], AG_PATH_MAX - k); }
}
static const char *const k_own[] = { "A:\\MORPH", "C:\\MORPH" };
static const char *const k_waves[] = { "A:\\WAVE", "A:\\WAV", "A:\\MORPH", "A:\\", "C:\\WAVE", "C:\\MORPH", "C:\\" };
static uint8_t s_minein[MUI_FILES], s_wavein[MUI_FILES];

/* names with that ending; the last of `ext` is a dot and three letters */
static int scan(const char *dir, const char *ext, char *names, size_t each, uint8_t *in, int k, int n, int bare)
{
    static ag_dirent_t e;
    const ag_handle_t  h = ag_opendir(dir);
    if (h < 0) return n;
    while (n < MUI_FILES && ag_readdir(h, &e) == AG_OK && e.name[0]) {
        const size_t l = strlen(e.name) - (bare ? 4 : 0);
        if (!ends(e.name, ext) || l >= each) continue;
        int at = n; /* in the order of the alphabet */
        while (at > 0 && in[at - 1] == k && strncmp(names + (size_t)(at - 1) * each, e.name, l) > 0) { memcpy(names + (size_t)at * each, names + (size_t)(at - 1) * each, each); in[at] = in[at - 1]; at--; }
        memcpy(names + (size_t)at * each, e.name, l); names[(size_t)at * each + l] = 0;
        in[at] = (uint8_t)k; n++;
    }
    (void)ag_closedir(h);
    return n;
}
static void list_mine(void) { s_ui->nmine = 0; for (int i = 0; i < 2; i++) s_ui->nmine = scan(k_own[i], ".mph", s_ui->mine[0], sizeof s_ui->mine[0], s_minein, i, s_ui->nmine, 1); }
static void list_waves(void) { s_ui->nfile = 0; for (unsigned i = 0; i < sizeof k_waves / sizeof k_waves[0]; i++) s_ui->nfile = scan(k_waves[i], ".wav", s_ui->file[0], sizeof s_ui->file[0], s_wavein, (int)i, s_ui->nfile, 0); }

static int sound_read(const char *path) /* 1: into s_t */
{
    const ag_handle_t h = ag_open(path, AG_O_RDONLY);
    if (h < 0) return 0;
    const int32_t n = ag_read(h, s_text, TEXT_MAX - 1);
    ag_close(h);
    return n > 0 && wt_preset_read(&s_t, s_text, (int)n);
}
/* Under another name first: a board is switched off when it is, and then there
 * is the old one or the new one, never half. */
static int sound_write(const char *path) /* 1 written, 0 not, -1 no room */
{
    static char new_[AG_PATH_MAX];
    ag_fsinfo_t v;
    s_t.p = s_s->p;
    const int n = wt_preset_write(&s_t, s_text, TEXT_MAX);
    if (!n || strlen(path) + 1 >= sizeof new_) return 0;
    if ((path[0] | 32) != 'a' && strncmp(path, "/sd", 3) != 0 && ag_mountinfo("/sys", &v) == AG_OK && v.free < (uint64_t)n + C_LEAVE) return -1;
    ag_strlcpy(new_, path, sizeof new_);
    new_[strlen(new_) - 1] = '~';
    const ag_handle_t h = ag_open(new_, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) return 0;
    const int wrote = ag_write(h, s_text, (size_t)n) == n, ok = ag_close(h) == AG_OK && wrote;
    if (ok) { (void)ag_unlink(path); if (ag_rename(new_, path) == AG_OK) return 1; }
    (void)ag_unlink(new_);
    return 0;
}
/* as it was left: beside the settings, MORPH.MPH for MORPH.CFG */
static int state_path(void)
{
    if (ag_settings_path(s_path, sizeof s_path) != AG_OK) return 0;
    const size_t k = strlen(s_path);
    if (k < 5 || s_path[k - 4] != '.') return 0;
    ag_strlcpy(s_path + k - 3, "MPH", 4);
    return 1;
}
static int mine_save(void) /* as sound_write */
{
    char   name[20];
    size_t n = 0;
    int    r = 0;
    for (const char *p = s_t.name; *p && n < 16; p++) name[n++] = (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ? *p : '_';
    name[n] = 0;
    for (int i = 0; i < 2 && r <= 0; i++) {
        (void)ag_mkdir(k_own[i]); /* it may be there, and there may be no card: the writing will tell */
        join(s_path, k_own[i], name, ".MPH");
        r = sound_write(s_path);
    }
    return r;
}

/* ---- tables --------------------------------------------------------------- */

static int32_t wav_read(void *arg, uint32_t at, void *to, int32_t n)
{
    const ag_handle_t h = *(ag_handle_t *)arg;
    if (ag_seek(h, at, AG_SEEK_SET) < 0) return 0;
    const int32_t k = ag_read(h, to, (size_t)n);
    return k < 0 ? 0 : k;
}
/* While it plays, tables are made by a thread below the sound and the screen:
 * the sound's helper is on this core as well, and when they shared it evenly
 * a heavy sound broke off for 40 ms.  Whatever the person asks for now is more
 * to them than a table that is not finished: `s_stop`. */
static volatile int s_making, s_stop, s_maker;
static ag_sem_t     s_want;
static wt_source    s_src;                 /* what is typed may change meanwhile */
static const char  *volatile s_word[2];    /* what the maker has to say */
static void say(const char *ru, const char *en) { s_word[1] = en; s_word[0] = ru; }
static int step(void *arg, int done)
{
    const wt_table *t = arg;
    s_ui->busy = 1 + done * 98 / (t->frames ? t->frames : 1);
    if (!s_making) ag_heartbeat();
    return !s_stop && !s_quit;
}
#ifdef WT_SMALL
static int s_share; /* the other oscillator is to have a table after this one */
#endif
static int room(wt_table *t, int frames) /* as many frames as there is memory for */
{
    ag_free(t->d);
    t->d = NULL;
#ifdef WT_SMALL
    /* The screen, the keyboards and the card on its way back want some too.  What is free is not asked for:
     * the answer counts the memory of code, where no byte can be put (27 KB on the CYD). */
    void *const spare = get(6 * 1024);
    if (!spare) { t->frames = 0; return 0; }
#endif
    for (; frames >= 1; frames = frames > 8 ? frames * 3 / 4 : frames - 1) if ((t->d = get(wt_table_bytes(frames))) != NULL) {
#ifdef WT_SMALL
        void *const other = s_share && frames > 1 ? get(wt_table_bytes(frames - 1)) : NULL; /* it has nothing yet, and wants about as much */
        ag_free(other);
        if (s_share && frames > 1 && !other) { ag_free(t->d); t->d = NULL; continue; }
#endif
        break;
    }
#ifdef WT_SMALL
    ag_free(spare);
#endif
    t->frames = t->d ? frames : 0;
    return t->frames;
}
static void made(int o, wt_table *t)
{
    s_s->table[o] = t;
    if (!s_live) { wt_render(s_s, s_pcm, WT_B); return; }
    for (int i = 0; i < 300 && !wt_tables_seen(s_s); i++) ag_delay(1);
}
static void make_table(int o)
{
    wt_table        *t = s_tab;
    int              ok = 0;
    while (t == s_s->table[0] || t == s_s->table[1]) t++;
#ifdef WT_SMALL
    /* No memory for the old and the new at once: the oscillator is silent for a
     * moment.  And two share what there is; one that is off can still bend the
     * other, and one frame is enough for that. */
    const int here = s_s->p.v[WP_A_ON + o * WT_OSCP], there = s_s->p.v[WP_A_ON + !o * WT_OSCP], most = !here ? 1 : there ? WT_FRAMES / 2 : WT_FRAMES;
    for (int i = 0; i < 2; i++) {
        wt_table *old = (wt_table *)s_s->table[i];
        if (old && (i == o || s_need & 1 << i)) { made(i, NULL); ag_free(old->d); old->d = NULL; }
    }
    s_share = !s_s->table[!o] && s_need & 1 << !o && here && there;
    void *lent;
    wt_borrow(s_s, 1);
    for (int i = 0; (lent = wt_borrowed(s_s)) == NULL; i++) {
        if (i > 1000) { wt_borrow(s_s, 0); return; } /* asked again at the next turn */
        if (s_live) ag_delay(1); else wt_render(s_s, s_pcm, WT_B);
    }
    _Static_assert(((sizeof *s_work + 15) & ~15u) + sizeof *s_exprs <= 16384, "the work wants more than the echo has");
    s_work = lent;
    s_exprs = (wt_expr *)(void *)((uint8_t *)lent + ((sizeof *s_work + 15) & ~(size_t)15));
    wt_work_init(s_work);
#else
    const int most = WT_FRAMES;
#endif
    if (s_src.kind == WTS_WAV) {
        ag_handle_t h = ag_open(s_src.text, AG_O_RDONLY);
        wt_wav      f = { .read = wav_read, .arg = &h };
        wt_cut      c;
        if (h < 0) say("нет файла WAV", "the WAV is not there");
        else if (!wt_wav_open(&f)) say("такой WAV не читается", "cannot read this WAV");
        else {
            wt_wav_cut(&f, s_src.size, most, s_work, &c);
            const int n = room(t, c.frames);
            if (n && n < c.frames) { c.step = c.step * (float)(c.frames - 1) * wt_rcp((float)(n > 1 ? n - 1 : 1)); c.frames = n; }
            if (n) ok = wt_table_wav(t, &f, &c, s_work, step, t) ? 1 : -1;
        }
        if (h >= 0) ag_close(h);
    }
    if (!ok) { /* a formula, or in place of a file that is not to be had */
        const int known = wt_expr_parse(&s_expr, s_src.kind == WTS_WAV ? "sin(t)" : s_src.text);
        if (!known) { (void)wt_expr_parse(&s_expr, "sin(t)"); say("формула с ошибкой", "the formula is wrong"); }
        if (room(t, wt_expr_frames(&s_expr, most))) ok = wt_table_expr(t, &s_expr, known && s_src.kind == WTS_PARTIALS, s_work, step, t) ? 1 : -1;
        else say("не хватает памяти", "out of memory");
    }
#ifdef WT_SMALL
    s_work = NULL;
    wt_borrow(s_s, 0);
#endif
    if (ok >= 0) s_need &= ~(1 << o);
    if (ok > 0) made(o, t);
    s_ui->busy = 0;
}
static void sample_load(void)
{
    float   *const x = (float *)(void *)s_band; /* neither is wanted now: this thread paints and saves */
    uint8_t *const tmp = (uint8_t *)s_band + 1024;
    if (!strcmp(s_waveof, s_t.sample)) return;
    s_next = (wt_sample){ 0 };
    send(0, EV_SAMPLE, 0, 0);
    drained(); /* nobody reads the old one now */
    ag_free(s_wave);
    s_wave = NULL;
    ag_strlcpy(s_waveof, s_t.sample, sizeof s_waveof);
    if (!s_waveof[0]) return;
    ag_handle_t h = ag_open(s_waveof, AG_O_RDONLY);
    wt_wav      f = { .read = wav_read, .arg = &h };
    if (h < 0 || !wt_wav_open(&f)) mui_say(s_ui, "такой WAV не читается", "cannot read this WAV");
    else {
        uint32_t n = f.frames < SAMPLE_MOST ? f.frames : SAMPLE_MOST;
        while (n > 1000 && (s_wave = get(n * 2)) == NULL) n = n / 4 * 3;
        if (s_wave) {
            for (uint32_t i = 0; i < n; i += 256) {
                const int k = n - i < 256 ? (int)(n - i) : 256;
                (void)wt_wav_read(&f, i, x, k, tmp, 1024);
                for (int j = 0; j < k; j++) s_wave[i + (uint32_t)j] = (int16_t)(wt_clamp(x[j], -1, 1) * 32700);
                if (i % 16384 == 0) { ag_heartbeat(); s_ui->busy = 1 + (int)(i / (n / 98 + 1)); }
            }
            s_next = (wt_sample){ s_wave, n, (float)f.rate };
            send(0, EV_SAMPLE, 0, 0);
            if (n < f.frames) mui_say(s_ui, "файл длинный: взято начало", "a long file: its beginning is taken");
        } else mui_say(s_ui, "не хватает памяти", "out of memory");
    }
    if (h >= 0) ag_close(h);
    s_ui->busy = 0;
}
static void tell(void) { s_ui->ghostof = NULL; if (s_word[0]) mui_say(s_ui, s_word[0], s_word[1]); s_word[0] = NULL; }
static void maker_thread(void *arg)
{
    (void)arg;
    while (s_maker) if (ag_sem_take(s_want, 100)) { make_table(s_making - 1); __sync_synchronize(); s_making = 0; }
}
/* those that are heard come first */
static void make(void)
{
    if (!s_need || s_making) return;
#ifdef WT_SMALL /* the one that is off first: it takes a frame, the other what is left */
    const int first = s_need != 3 ? s_need >> 1 : s_s->p.v[WP_A_ON] && !s_s->p.v[WP_B_ON];
#else
    const int first = s_need & 1 && (s_s->p.v[WP_A_ON] || !(s_need & 2) || !s_s->p.v[WP_B_ON]) ? 0 : 1;
#endif
    s_src = s_t.osc[first];
    s_stop = 0;
    if (s_maker) { s_making = first + 1; __sync_synchronize(); ag_sem_give(s_want); return; }
    make_table(first);
    tell();
}

/* ---- wishes of the screen ------------------------------------------------- */

static void file_wish(int o, int i)
{
    if (i < 0 || i >= s_ui->nfile) return;
    char *to = o < 2 ? s_t.osc[o].text : s_t.sample;
    join(s_path, k_waves[s_wavein[i]], s_ui->file[i], "");
    if (strlen(s_path) >= sizeof s_t.sample) { mui_say(s_ui, "слишком длинное имя", "the name is too long"); return; }
    ag_strlcpy(to, s_path, sizeof s_t.sample);
    s_ui->touched = 1;
    if (o < 2) { s_t.osc[o].kind = WTS_WAV; s_need |= 1 << o; return; }
    s_s->p.v[WP_NOI_ON] = 1; s_s->p.v[WP_NOI_TYPE] = WN_SAMPLE;
    sample_load();
}
static void opened(void) /* s_t is another sound */
{
    s_s->p = s_t.p;
    s_need = 3;
    s_ui->preset = -1;
    for (int i = 0; i < wt_nfpresets; i++) if (!strcmp(s_t.name, wt_fpresets[i].ru) || !strcmp(s_t.name, wt_fpresets[i].en)) {
        s_ui->preset = i; s_ui->cat = wt_fpresets[i].cat;
        ag_strlcpy(s_t.name, s_ui->en ? wt_fpresets[i].en : wt_fpresets[i].ru, sizeof s_t.name); /* kept in one language, opened in another */
        break;
    }
    sample_load();
    mui_loaded(s_ui);
}
static void wishes(void)
{
    const int w = s_ui->wish, a = s_ui->arg;
    if (s_prog >= 0) { const int p = s_prog; s_prog = -1; mui_preset(s_ui, p); return; }
    s_ui->wish = MW_NONE;
    switch (w) {
    case MW_TABLE:
        if (a >= 100) file_wish(s_ui->wavfor & 1, a - 100);
        else if (a == 2) { s_need = 3; sample_load(); }
        else s_need |= 1 << a;
        break;
    case MW_SAMPLE: file_wish(2, a - 100); break;
    case MW_WAVES: list_waves(); mui_all(s_ui); break;
    case MW_MINE: list_mine(); mui_all(s_ui); break;
    case MW_OPEN:
        if (a < 0 || a >= s_ui->nmine) break;
        join(s_path, k_own[s_minein[a]], s_ui->mine[a], ".MPH");
        if (sound_read(s_path)) { opened(); s_ui->preset = -1; } else mui_say(s_ui, "файл испорчен", "the file is damaged");
        break;
    case MW_KILL:
        if (a < 0 || a >= s_ui->nmine) break;
        join(s_path, k_own[s_minein[a]], s_ui->mine[a], ".MPH");
        if (ag_unlink(s_path) == AG_OK) mui_say(s_ui, "удалено", "deleted"); else mui_say(s_ui, "не удалось удалить", "could not delete");
        list_mine(); mui_all(s_ui);
        break;
    case MW_SAVE: {
        const int r = mine_save();
        if (r > 0) { s_ui->preset = -1; s_ui->touched = 0; mui_say(s_ui, "сохранено", "saved"); }
        else if (r < 0) mui_say(s_ui, "нет места", "no room");
        else mui_say(s_ui, "не удалось сохранить", "could not save");
        break;
    }
    case MW_QUIT: s_quit = 1; break;
    default: break;
    }
}

/* ---- screen and hands ----------------------------------------------------- */

/* A terminal says that a key went down and never that it went up.  Until one
 * has been seen to go up, a note of a key that is not repeated ends by itself. */
static struct { int code; uint32_t at; } s_key[8];
static int s_ups;
static void key_down(int code)
{
    int k = 0;
    for (int i = 0; i < 8; i++) { if (s_key[i].code == code) { k = i; break; } if (!s_key[i].code) k = i; }
    s_key[k].code = code; s_key[k].at = ag_millis();
}
static void key_up(int code) { for (int i = 0; i < 8; i++) if (s_key[i].code == code) s_key[i].code = 0; mui_keyup(s_ui, code); }
static void present(mui_rect r)
{
    for (int y = r.y; y < r.y + r.h; y += BAND) {
        const mui_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < BAND ? r.y + r.h - y : BAND) };
        mui_band(s_ui, s_band, q);
        const ag_blit_t b = { .px = s_band, .stride = (uint32_t)q.w * 2, .surf_w = MUI_W, .surf_h = MUI_H, .x = (uint16_t)q.x, .y = (uint16_t)q.y, .w = (uint16_t)q.w, .h = (uint16_t)q.h };
        if (!s_blind) (void)ag_gfx_present(&b);
    }
}
static void turn(uint32_t wait)
{
    ag_event_t ev;
    int        mx[MUI_FINGERS], my[MUI_FINGERS];
    for (int i = 0; i < MUI_FINGERS; i++) mx[i] = -1;
    ag_heartbeat();
    /* what is asked for is done before the next event is read: a second wish would hide the first */
    for (; !s_quit && !s_ui->wish && ag_poll_event(&ev, wait); wait = 0) {
        const int k = ev.type >= AG_EV_POINTER_DOWN && ev.type <= AG_EV_POINTER_MOVE && ev.ptr.slot < MUI_FINGERS ? ev.ptr.slot : 0;
        if (ev.type == AG_EV_POINTER_UP && mx[k] >= 0) { mui_move(s_ui, k, mx[k], my[k]); mx[k] = -1; }
        switch (ev.type) {
        case AG_EV_QUIT: s_quit = 1; break;
        case AG_EV_FOCUS_GAINED: if (s_screen) (void)ag_gfx_acquire(&s_info); mui_all(s_ui); break;
        case AG_EV_FOCUS_LOST:
            for (int i = 0; i < MUI_FINGERS; i++) mui_up(s_ui, i);
            for (int i = 0; i < 256; i++) mui_keyup(s_ui, i);
            break;
        case AG_EV_KEY_DOWN: key_down(ev.key.keycode); if (mui_key(s_ui, ev.key.keycode, (int)ev.key.unicode, ev.key.repeat)) s_quit = 1; break;
        case AG_EV_KEY_UP: s_ups = 1; key_up(ev.key.keycode); break;
        case AG_EV_POINTER_DOWN: mx[k] = -1; mui_down(s_ui, k, ev.ptr.x, ev.ptr.y); break;
        case AG_EV_POINTER_MOVE: mx[k] = ev.ptr.x; my[k] = ev.ptr.y; break; /* only the last one matters */
        case AG_EV_POINTER_UP: mui_up(s_ui, k); break;
        default: break;
        }
    }
    for (int i = 0; i < MUI_FINGERS; i++) if (mx[i] >= 0) mui_move(s_ui, i, mx[i], my[i]);
    const uint32_t now = ag_millis();
    if (!s_ups) for (int i = 0; i < 8; i++) if (s_key[i].code && now - s_key[i].at > 700) { const int c = s_key[i].code; key_up(c); }
    static uint32_t looked;
    if (now - looked > 500) { looked = now; s_ui->load = s_load / 16; }
    s_ui->voices = s_s->sounding;
    mui_tick(s_ui, now);
    mui_rect r;
    /* a rectangle at a time, and the fingers in between: a key must not wait for a whole page */
    if (s_screen && ag_focused()) { if (mui_take(s_ui, &r)) present(r); }
    else while (mui_take(s_ui, &r)) if (s_blind) present(r);
}

/* ---- a phrase played by itself -------------------------------------------- */

static void phrase(uint32_t ms) /* called with rising time */
{
    static const uint8_t k[4][4] = { { 48, 55, 60, 63 }, { 44, 56, 60, 63 }, { 51, 58, 63, 67 }, { 46, 58, 62, 65 } };
    static int           was = -1;
    const int            one = s_s->p.v[WP_MODE] != 0, len = one ? 400 : 2400, at = (int)(ms / (uint32_t)len), up = (int)(ms % (uint32_t)len) > len * 3 / 4;
    const int            now = at * 2 + up;
    if (now == was) return;
    was = now;
    const uint8_t *c = k[(one ? at / 8 : at) % 4];
    if (up) { if (one) send(0, EV_NOTE, c[(at * 3) % 4] - 12, 0); else for (int i = 0; i < 4; i++) send(0, EV_NOTE, c[i], 0); }
    else if (one) send(0, EV_NOTE, c[(at * 3) % 4] - 12, at % 4 ? 90 : 120);
    else for (int i = 0; i < 4; i++) send(0, EV_NOTE, c[i], 100);
}

/* ---- what it costs --------------------------------------------------------- */

static uint32_t cost(int voices, int blocks) /* thousandths of real time, one core */
{
    wt_quiet(s_s, 1);
    wt_render(s_s, s_pcm, CHUNK); wt_render(s_s, s_pcm, CHUNK);
    for (int i = 0; i < voices; i++) wt_note_on(s_s, 36 + i * 5 % 48, 100);
    for (int i = 0; i < 8; i++) wt_render(s_s, s_pcm, CHUNK); /* the cache fills */
    const ag_time_t t = ag_micros();
    for (int i = 0; i < blocks; i++) wt_render(s_s, s_pcm, CHUNK);
    const uint32_t us = (uint32_t)(ag_micros() - t);
    ag_heartbeat();
    return us / (uint32_t)blocks * 1000u / s_turn;
}
static void line(const char *name)
{
    const int mode = s_s->p.v[WP_MODE], poly = s_s->p.v[WP_POLY];
    s_s->p.v[WP_MODE] = 0; s_s->p.v[WP_POLY] = WT_POLY;
    enum { MANY = WT_POLY < 8 ? WT_POLY : 8 };
    const uint32_t none = cost(0, 100), one = cost(1, 100), many = cost(MANY, 100), each = many > none ? (many - none) / MANY : 1;
    ag_printf("%-24s none %3u.%u%%  one %3u.%u%%  %d %3u.%u%%  a voice %2u.%u%%  fit %u\n", name, (unsigned)(none / 10), (unsigned)(none % 10), (unsigned)(one / 10), (unsigned)(one % 10), MANY, (unsigned)(many / 10), (unsigned)(many % 10),
              (unsigned)(each / 10), (unsigned)(each % 10), (unsigned)(none < 850 && each ? (850 - none) / each : 0));
    s_s->p.v[WP_MODE] = (int16_t)mode; s_s->p.v[WP_POLY] = (int16_t)poly;
}
static void bench(int only) /* 0: everything, half a minute; else the room and this preset */
{
    static const struct { const char *name; int uni, warp, two, filt, lfo; } k[] = { { "a table and a filter", 1, 0, 0, 1, 0 }, { "the same, no filter", 1, 0, 0, 0, 0 }, { "position moves", 1, 0, 0, 1, 1 }, { "two tables, 2 filters", 1, 0, 1, 2, 0 }, { "bent", 1, WW_BENDP, 0, 1, 0 }, { "7 wide", 7, 0, 0, 1, 0 }, { "two, each 7 wide", 7, 0, 1, 1, 0 }, { "a filter and the room", 1, 0, 0, 1, 2 } };
    ag_printf("one core, %u Hz, percent of real time; `fit`: voices in 85%%\n", (unsigned)s_rate);
    for (unsigned i = only ? sizeof k / sizeof k[0] - 1 : 0; i < sizeof k / sizeof k[0]; i++) {
        wt_preset_init(&s_t);
        s_s->p = s_t.p;
        int16_t *v = s_s->p.v;
        s_need = 3; while (s_need) make();
        v[WP_A_UNI] = v[WP_B_UNI] = (int16_t)k[i].uni; v[WP_A_WARP] = (int16_t)k[i].warp; v[WP_A_AMT] = 400;
        v[WP_B_ON] = (int16_t)k[i].two; v[WP_F1_ON] = k[i].filt > 0; v[WP_F2_ON] = k[i].filt > 1; v[WP_E1_SUS] = 1000;
        v[WP_R_ON] = k[i].lfo == 2;
        if (k[i].lfo == 1) s_s->p.slot[0] = (wt_slot){ WS_LFO1, WP_A_POS, 0, WT_BIPOLAR, 60 };
        line(k[i].name);
    }
    for (int i = only ? only - 1 : 0; i < (only ? only : wt_nfpresets); i++) {
        (void)wt_fpreset_get(i, 1, &s_t);
        s_s->p = s_t.p;
        s_need = 3; while (s_need) make();
        line(wt_fpresets[i].en);
    }
}

/* ---- the program ----------------------------------------------------------- */

static int value(const char *a, const char *name, int *out)
{
    int v = 0;
    while (*name) if ((*a++ | 32) != *name++) return 0;
    if (*a++ != '=') return 0;
    while (*a >= '0' && *a <= '9' && v < 1000000) v = v * 10 + *a++ - '0';
    *out = v;
    return 1;
}
static uint32_t patch_sum(void)
{
    uint32_t       h = 2166136261u;
    const uint8_t *p = (const uint8_t *)&s_s->p;
    for (size_t i = 0; i < sizeof s_s->p; i++) h = (h ^ p[i]) * 16777619u;
    for (int o = 0; o < 2; o++) { h = (h ^ s_t.osc[o].kind ^ (uint32_t)s_t.osc[o].size << 4) * 16777619u; for (p = (const uint8_t *)s_t.osc[o].text; *p; p++) h = (h ^ *p) * 16777619u; }
    for (p = (const uint8_t *)s_t.sample; *p; p++) h = (h ^ *p) * 16777619u;
    for (p = (const uint8_t *)s_t.name; *p; p++) h = (h ^ *p) * 16777619u;
    return h;
}
static int sound_open(int chosen)
{
    const uint32_t k[4] = { s_rate, 44100, 22050, 48000 };
    for (int i = 0; i < 4; i++) {
        if (i && k[i] == s_rate) continue;
        for (int d = 0; d < (chosen ? 1 : 2); d++) {
#ifdef WT_SMALL /* the mixer wants 12 KB, and that is the second oscillator */
            const char *to = chosen ? s_sink : d ? "pcmmix" : "pcm0";
#else
            const char *to = chosen ? s_sink : d ? "pcm0" : "pcmmix";
#endif
            if (ag_pcm_open(&s_out, to, k[i], 2) != 0) continue;
            /* it falls back to nowhere by itself when the output will not have the rate */
            if (same(s_out.path, "/dev/pcmnull") && !(chosen && (same(s_sink, "null") || ends(s_sink, "pcmnull")))) { ag_pcm_close(&s_out); continue; }
            s_rate = k[i];
            ag_pcm_set_chunk(&s_out, CHUNK); /* or it keeps time for 441 frames and a third of the sound is holes */
            return 1;
        }
    }
    if (ag_pcm_open(&s_out, "pcmnull", s_rate, 2) != 0) return 0; /* no output at all: the screen still works */
    ag_pcm_set_chunk(&s_out, CHUNK);
    return 1;
}

static int program(int argc, char **argv)
{
    int         sec = 8, quit = 0, log = 0, ahead = AHEAD_MS, rate = RATE, preset = 0, lang = -1, chosen = 0, wav = 0, measure = 0, demo = 0;
    const char *open_ = NULL;
    (void)ag_power_declare(AG_POWER_FIT_FULL_ONLY, "plays music");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (value(a, "sec", &sec) || value(a, "quit", &quit) || value(a, "log", &log) || value(a, "ahead", &ahead) || value(a, "rate", &rate) || value(a, "preset", &preset)) continue;
        if (same(a, "en") || same(a, "ru")) { lang = same(a, "en"); continue; }
        if (same(a, "bench")) { measure = 1; continue; }
        if (same(a, "demo")) { demo = 1; continue; }
        if (same(a, "blind")) { s_blind = s_pages = 1; continue; }
        if (same(a, "pages")) { s_pages = 1; continue; }
        if (ends(a, ".mph")) { open_ = a; continue; }
        if (ends(a, ".wav")) wav = 1;
        else if (!same(a, "null") && (a[0] | 32) != 'p' && a[0] != '/' && !same(a, "mix")) {
            ag_printf("morph [NAME.MPH] [preset=1..%d] [demo] [en|ru] [ahead=MS] [rate=HZ] [pcm0|pcmmix|pcmnull] [quit=SEC] [log=SEC]\n      OUT.WAV [sec=N] [preset=N] | bench\n", wt_nfpresets);
            return 2;
        }
        ag_strlcpy(s_sink, a, sizeof s_sink);
        chosen = 1;
    }
#ifdef WT_SMALL
    const int had_open = open_ && sound_read(open_); /* before the card goes */
    ag_meminfo_t have;
    ag_meminfo(&have);
    /* the program takes up to 190 KB, and up to 45 KB of what is said to be free is of code only */
    if (!wav && have.fast_free < 250 * 1024 && AG_HAS(ag_api()->fs, media) && ag_media(0) == AG_OK) s_ejected = 1;
    if (rate > 24000) rate = RATE; /* its lines are short */
#endif
    s_rate = (uint32_t)(rate < 22050 ? 22050 : rate > 48000 ? 48000 : rate);
    /* the output first: a USB sound card wants its buffers from the same fast memory as the rest */
    if (!measure && !(wav ? ag_pcm_open(&s_out, s_sink, s_rate, 2) == 0 : sound_open(chosen))) { ag_printf("morph: cannot open the sound output\n"); return 1; }
    s_turn = (uint32_t)(CHUNK * 1000000ull / s_rate);
    s_ahead = (int)(((uint32_t)ahead * 1000u + s_turn / 2) / s_turn);
    s_ahead = s_ahead < 2 ? 2 : s_ahead > 24 ? 24 : s_ahead;
    if (!measure && !wav) for (int i = 0; i < s_ahead; i++) (void)ag_pcm_write(&s_out, s_pcm, CHUNK);

    /* The engine and the frames that sound want fast memory.  All of it is not
     * taken: the radio, the card and the keyboards live there as well. */
#ifdef WT_SMALL
    /* The largest first.  The room goes where only code can: that lies idle, 27 KB on the CYD. */
    void *cache[2] = { NULL, NULL }, *slow[WT_SLOWS];
    s_s = get(sizeof *s_s);
    int   idle = 0;
    for (int i = 0; i < WT_SLOWS; i++) {
        slow[i] = i < WT_WORDS ? ag_malloc_caps(wt_slow_size(i), AG_MEM_EXEC) : NULL;
        if (slow[i]) idle += (int)wt_slow_size(i); else slow[i] = get(wt_slow_size(i));
    }
    s_ui = get(sizeof *s_ui);
    const int fast = s_s != NULL;
    if (!slow[0] || !slow[1] || !slow[2] || !slow[3] || !s_s || !s_ui) {
        ag_printf("morph: not enough memory: %u + %u + %u + %u + %u + %u bytes are wanted, had %d %d %d %d %d %d\n", (unsigned)sizeof *s_s, (unsigned)wt_slow_size(0), (unsigned)wt_slow_size(1), (unsigned)wt_slow_size(2), (unsigned)wt_slow_size(3), (unsigned)sizeof *s_ui, s_s != 0, slow[0] != 0, slow[1] != 0, slow[2] != 0, slow[3] != 0, s_ui != 0);
        if (!measure) ag_pcm_close(&s_out);
        for (int i = 0; i < WT_SLOWS; i++) ag_free(slow[i]);
        ag_free(s_s); ag_free(s_ui);
        return 1;
    }
    wt_init(s_s, slow, s_rate);
    const uint32_t kept[2] = { 0, 0 };
    if (!had_open)
#else
    void *cache[2] = { NULL, NULL }, *slow = ag_malloc(wt_slow_size());
    s_s = ag_malloc_caps(sizeof *s_s, AG_MEM_FAST);
    const int fast = s_s != NULL;
    if (!s_s) s_s = ag_malloc(sizeof *s_s);
    s_ui = ag_malloc(sizeof *s_ui);
    s_work = ag_malloc(sizeof *s_work);
    if (!slow || !s_s || !s_ui || !s_work) { ag_printf("morph: not enough memory\n"); if (!measure) ag_pcm_close(&s_out); if (fast) ag_free(s_s); return 1; }
    wt_work_init(s_work);
    wt_init(s_s, slow, s_rate);
    uint32_t kept[2] = { 0, 0 };
    const int lanes = measure || wav ? 1 : 2;
    /* the second core first: the first has the effects, and most voices are not on it */
    for (int k = 0; k < lanes; k++) for (uint32_t i = (uint32_t)(lanes - 1 - k), n = 48; n >= 8 && !cache[i]; n -= 8) {
        ag_meminfo_t m;
        ag_meminfo(&m);
        if (m.fast_free < n * 1024u + 40u * 1024) continue;
        if ((cache[i] = ag_malloc_caps(n * 1024u, AG_MEM_FAST)) != NULL) { kept[i] = n; wt_cache_give(s_s, (int)i, cache[i], n * 1024u); }
    }
#endif
    wt_preset_init(&s_t);
    s_s->p = s_t.p;
    s_s->limit = WT_POLY;
    mui_init(s_ui, s_s, &s_t);
    s_ui->en = lang >= 0 ? lang : ag_setting_get_int("english", 1) != 0;
    s_ui->note = ui_note; s_ui->pcm = s_pcm;
    const int en = s_ui->en;
    ag_strlcpy(s_ui->out, s_out.path, sizeof s_ui->out);

    ag_printf("morph: engine %u B in %s memory, frames %u + %u KB, %u Hz\n", (unsigned)sizeof *s_s, fast ? "fast" : "ordinary", (unsigned)kept[0], (unsigned)kept[1], (unsigned)s_rate);
    int code = 0;
    if (measure) { bench(wt_clampi(preset, 0, wt_nfpresets)); goto free_all; }

#ifdef WT_SMALL
    if (open_ && !had_open) {
#else
    if (open_ && !sound_read(open_)) {
#endif
        ag_printf("morph: cannot read %s\n", open_); open_ = NULL; code = wav; }
    if (preset >= 1 && preset <= wt_nfpresets) (void)wt_fpreset_get(preset - 1, s_ui->en, &s_t);
    else if (!open_ && !wav && (!state_path() || !sound_read(s_path))) (void)wt_fpreset_get(0, s_ui->en, &s_t);
    else if (!open_ && wav) (void)wt_fpreset_get(0, s_ui->en, &s_t);
    opened();

    if (wav) {
        const uint32_t turns = (uint32_t)(sec < 1 ? 1 : sec > 600 ? 600 : sec) * s_rate / CHUNK;
        uint64_t       all = 0;
        while (s_need) make();
        for (uint32_t i = 0; i < turns; i++) { const uint32_t ms = (uint32_t)((uint64_t)i * CHUNK * 1000 / s_rate); if (i < turns * 7 / 8) phrase(ms); else if (i == turns * 7 / 8) send(0, EV_QUIET, 0, 0); sound_turn(); all += s_out.render_us; ag_heartbeat(); }
        ag_pcm_close(&s_out);
        ag_printf("morph: %s, %u s; %u%% of real time, worst turn %u%%, loudest %u%%\n", s_t.name, (unsigned)(turns * CHUNK / s_rate), (unsigned)(all * 100 / ((uint64_t)turns * s_turn)), (unsigned)(s_worst * 100 / s_turn), (unsigned)s_heard);
        goto free_all;
    }

    s_screen = !s_blind && ag_gfx_acquire(&s_info) == AG_OK;
    if (s_screen && (s_info.width < MUI_W || s_info.height < MUI_H)) { ag_gfx_release(); s_screen = 0; }
    if (!s_screen) ag_printf("morph: no 320x240 display - it can be played by MIDI and keys, Esc quits\n");

    s_midi = ag_dev_open("/dev/midi");
    if (s_midi < 0) s_midi = ag_dev_open("/dev/midivirt"); /* a system from before /dev/midi */
    s_ui->midi = s_midi >= 0;
    ag_thread_t th = 0, mate = 0, wire = 0, maker = 0;
    s_run = s_mate = 1;
    s_go = ag_sem_create(0, 1);
    if (s_go) mate = ag_thread_create(mate_thread, NULL, "mormate", MATE_STACK, 5, AG_THREAD_APP_CORE);
#ifndef WT_SMALL /* there the tables are short, and made between two looks at the fingers */
    s_want = ag_sem_create(0, 1);
#endif
    s_maker = 1;
    if (s_want) maker = ag_thread_create(maker_thread, NULL, "mormake", 6 * 1024, 2, AG_THREAD_APP_CORE);
    s_maker = maker != 0;
    s_s->rest = rest;
    if (mate) wt_pair(s_s, wake, NULL);
    s_live = 1;
    th = ag_thread_create(sound_thread, NULL, "morsound", SOUND_STACK, 5, AG_THREAD_SYS_CORE);
    if (!th) { s_live = 0; ag_printf("morph: no memory for the sound thread\n"); code = 1; goto stop; }
    if (s_midi >= 0 && s_apart) s_hear = 1;
    else if (s_midi >= 0) wire = ag_thread_create(midi_thread, NULL, "mormidi", 3 * 1024, 5, AG_THREAD_APP_CORE);
    ag_printf("morph: sound to %s, %u ms ahead, %s\n", s_out.path, (unsigned)((uint32_t)s_ahead * s_turn / 1000), mate ? "two cores" : "one core");

    const uint32_t t0 = ag_millis();
    uint32_t       had = 0, told = t0, looked = t0, changed = t0, begun = t0, sum = patch_sum(), kept_sum = sum;
    int            making = 0;
#ifdef WT_SMALL
    int            was_on = (s_s->p.v[WP_A_ON] != 0) | (s_s->p.v[WP_B_ON] != 0) << 1;
#endif
    while (!s_quit) {
        turn(s_ui->nd || (s_need && !s_making) ? 0 : 6);
#ifdef WT_SMALL
        const int ons = (s_s->p.v[WP_A_ON] != 0) | (s_s->p.v[WP_B_ON] != 0) << 1; /* they share the memory anew */
        if (ons != was_on) { was_on = ons; s_need = 3; }
#endif
        const int asked = s_ui->wish || s_prog >= 0;
        if (s_making) { if (asked) { s_stop = 1; ag_delay(1); } }
        else if (making) { making = 0; tell(); if (!s_need) ag_printf("morph: %s, tables of %d and %d frames\n", s_t.name, s_s->table[0] ? s_s->table[0]->frames : 0, s_s->table[1] ? s_s->table[1]->frames : 0); }
        else if (asked) wishes();
        else if (s_need) { making = 1; make(); }
        const uint32_t now = ag_millis();
        if (demo && !(s_need & 1)) phrase(now - t0);
        if (s_pages && s_ui->page != (int)((now - t0) / 1500 % MP_N)) { s_ui->page = (int)((now - t0) / 1500 % MP_N); mui_all(s_ui); }
        /* As it was left, for a board is switched off, not closed.  A write to flash
         * holds up what plays, so it waits until nothing does. */
        if (now - looked > 1000) {
            looked = now;
            const uint32_t h = patch_sum();
            if (h != sum) { sum = h; changed = now; }
            if (sum != kept_sum && now - changed > 4000 && !s_s->sounding && !s_need && state_path()) { kept_sum = sum; (void)sound_write(s_path); }
        }
        if (log && now - told > (uint32_t)log * 1000u) {
            const uint32_t n = s_turns, gave = (uint32_t)((uint64_t)(n - had) * CHUNK * 100000u / s_rate / (now - told));
            had = n; told = now;
            ag_printf("morph: gave %u%% of the time in sound, longest write %u us; load %d%%, worst turn %u%%, %u ms late, voices %d of %d, loudest %u%%, frames copied %u, not had %u, saws %d, holes %u, in the mixer %u-%u ms\n", (unsigned)gave, (unsigned)s_sends, s_load / 16, (unsigned)(s_worst * 100 / s_turn), (unsigned)(s_deepest / 1000), s_s->sounding, s_limit, (unsigned)s_heard, (unsigned)(s_s->lane[0].cache.copies + s_s->lane[1].cache.copies), (unsigned)(s_s->lane[0].cache.misses + s_s->lane[1].cache.misses), s_s->thin, (unsigned)s_stock.holes, (unsigned)(s_low > s_high ? 0 : s_low * 1000 / s_rate), (unsigned)(s_high * 1000 / s_rate));
            s_worst = s_deepest = s_heard = s_sends = 0; s_low = ~0u; s_high = 0;
#ifndef WT_SMALL
            static int told_n;
            for (; told_n < s_nsaid; told_n++) ag_printf("morph: note %u at %u late %d\n", (unsigned)s_said[told_n].key, (unsigned)s_said[told_n].at, (int)s_said[told_n].late);
#endif
#ifdef WT_SMALL
            unsigned kb = 64; /* tried, not asked: see room() */
            for (void *q; kb; kb--) if ((q = get(kb * 1024u)) != NULL) { ag_free(q); break; }
            ag_printf("morph: %d B in the memory of code, %u KB at once to be had, stacks never used: this one %u, sound %u\n", idle, kb, (unsigned)ag_stack_left(), (unsigned)s_left[0]);
#endif
        }
        if (s_blind && s_need) begun = now; /* an emulator takes its time over a table */
        if (quit && now - begun > (uint32_t)quit * 1000u) s_quit = 1;
    }
    send(0, EV_QUIET, 0, 1);
    drained();
    ag_delay(60);
    if (patch_sum() != kept_sum && state_path() && sound_write(s_path) < 0) ag_printf("morph: C: is full - the sound was not kept\n");
stop:
    s_quit = 1; s_maker = 0;
    if (maker) (void)ag_thread_join(maker, 3000);
    s_run = 0;
    if (th) (void)ag_thread_join(th, 2000);
    s_mate = 0; /* only now: the sound waits for what its helper has begun */
    if (mate) (void)ag_thread_join(mate, 1000);
    if (wire) (void)ag_thread_join(wire, 1000);
    s_hear = 0;
    __sync_synchronize();
    while (s_hearing) ag_delay(1);
    if (s_midi >= 0) (void)ag_dev_close(s_midi);
    ag_pcm_close(&s_out);
    if (s_ui->en != en && lang < 0) (void)ag_setting_set("english", s_ui->en ? "1" : "0");
    if (s_screen) ag_gfx_release();
free_all:
    for (int i = 0; i < 2; i++) if (cache[i]) ag_free(cache[i]);
    if (fast) ag_free(s_s);
#ifdef WT_SMALL
    /* All of it, and before the card is mounted again: its 10 KB would settle in the
     * middle of what is taken here, and stay there when the rest is gone. */
    for (int i = 0; i < WT_SLOWS; i++) ag_free(slow[i]);
    for (unsigned i = 0; i < sizeof s_tab / sizeof s_tab[0]; i++) ag_free(s_tab[i].d);
    ag_free(s_ui);
    ag_free(s_wave);
#endif
    return code;
}
#ifndef WT_SMALL
/* All but the sound, on a thread of its own below it.  Beside it, or above, for
 * who has done little is lifted (budget.h), a page drawn on coming to the front
 * was 30 ms of the core without a pause, and another program's sound is made
 * there (found by QUILT, 29 December 2026).  A process has four threads and no
 * more, so the first one reads the MIDI meanwhile. */
static struct { int argc, code; char **argv; volatile int over; } s_main;
static void main_thread(void *arg) { (void)arg; s_main.code = program(s_main.argc, s_main.argv); __sync_synchronize(); s_main.over = 1; }
static int apart(int argc, char **argv)
{
    s_main.argc = argc; s_main.argv = argv;
    s_apart = 1;
    const ag_thread_t t = ag_thread_create(main_thread, NULL, "mormain", 16 * 1024, 3, AG_THREAD_APP_CORE);
    if (!t) { s_apart = 0; return program(argc, argv); }
    while (!s_main.over) {
        s_hearing = 1;
        __sync_synchronize();
        const int some = s_hear && midi_take();
        __sync_synchronize();
        s_hearing = 0;
        if (!some) ag_delay(s_hear ? 2 : 20);
    }
    (void)ag_thread_join(t, 1000);
    return s_main.code;
}
#else
#define apart program /* one program at a time there, and no memory for a second stack */
#endif
int ag_main(int argc, char **argv)
{
    const int code = apart(argc, argv);
    if (s_ejected) (void)ag_media(1);
    return code;
}
