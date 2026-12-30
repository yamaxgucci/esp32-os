/*
 * PIANO - a grand piano for a 320x240 screen, fingers, keys and MIDI.
 *
 *   piano                         the program
 *   piano demo                    it plays by itself: J. S. Bach, BWV 846
 *   piano heavy                   ten loud notes at once on the pedal, again and again: for a test
 *   piano OUT.WAV sec=20          no screen: the same into a file, and what it cost
 *   piano bench                   no screen: how much of a core it takes here
 *
 *   ahead=N                       milliseconds of sound kept ready (26)
 *   rate=44100 | 22050            the first unless the output wants the other
 *   pcm0 | pcmmix | pcmnull | ... where it sounds
 *   blind                         no screen is looked for, but all is painted: for a test
 *   en | ru, quit=SEC, log=SEC
 *   left=0..7                     begin with so much left out, as when the time is short: for `bench`
 *   slow                          the engine in the memory outside, as when another program has the fast one
 *
 * Threads: one makes sound and owns the engine; the first one listens to MIDI;
 * the third paints and reads the fingers.  What is played goes to the sound
 * through two rings, one for each who plays; how the knobs stand it reads.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifdef PNO_SMALL
#define AG_APP_ABI_MINOR 77u
#endif
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>
#include <string.h>

#include "ag_pcm.h"
#include "ag_pcm_stock.h"
#include "ag_mixwait.h"
#include "piano_ui.h"
#include "pno.h"
#include "wt_math.h"

#ifdef PNO_SMALL /* a chip with no memory outside */
AG_APP_SIZED("PIANO", "1.0", "argon", 0, 8 * 1024, 4 * 1024);
#define BAND 8
#define RATE 22050
#define TONES 200
#define MODES 420
#define SPARE (24u * 1024)
#define get(n) ag_malloc_caps(n, AG_MEM_FAST) /* the arena of a program is 4 KB there */
#else
AG_APP_SIZED("PIANO", "1.0", "argon", 0, 8 * 1024, 256 * 1024);
#define get(n) ag_malloc(n)
#define BAND 16
#define RATE 44100
#define TONES 800
#define MODES 1800
#define SPARE (40u * 1024) /* of the memory inside: the radio, the card and the keyboards live there as well */
#endif
#define AHEAD_MS 26
#define MOST (PNO_B * 2)

extern const uint32_t piano_data[], piano_data_end[];

static pno      *s_p;
static pui      *s_ui;
static ag_pcm_t  s_out;
static int16_t   s_pcm[MOST * 2];
static uint16_t  s_band[PUI_W * BAND] __attribute__((aligned(4)));
static char      s_sink[AG_PATH_MAX];
static uint32_t  s_rate = RATE, s_turn;
static int       s_chunk, s_ahead, s_screen, s_quit, s_blind, s_least; /* s_least: how much is left out, 0 nothing .. 7 */
static volatile int s_run, s_live, s_load, s_soft;
static volatile uint32_t s_low = ~0u, s_high; /* frames the mixer held of ours, the least and the most */
static volatile uint32_t s_worst, s_deepest, s_heard, s_turns, s_sends, s_left;
static ag_gfxinfo_t s_info;
static ag_handle_t  s_midi = -1;

static ag_pcm_stock_t s_stock;

/* ---- what is played ------------------------------------------------------ */

enum { EV_NOTE = 1, EV_PEDAL, EV_QUIET };
#define RING 128
static struct { volatile uint32_t e[RING], wr, rd; } s_ring[2]; /* 0: the screen, 1: MIDI */

static float touch(int v) /* the knob bends the way from key to blow: light keys to the right */
{
    const float bend = wt_exp2((float)(50 - s_ui->knob[PK_TOUCH]) * (1.0f / 50));
    return 127 * wt_exp2(bend * wt_log2((float)v * (1.0f / 127))) * (s_soft ? .75f : 1);
}
static void play(uint32_t e, int in) /* in: at which sample of the block */
{
    const int a = (int)(e >> 8 & 255), b = (int)(e & 255);
    switch (e >> 16) {
    case EV_NOTE: if (b) pno_on(s_p, a, touch(b), in); else pno_off(s_p, a); break;
    case EV_PEDAL: pno_pedal(s_p, (float)(b - 20) * (1.0f / 80)); break; /* what most pedals call half is half */
    case EV_QUIET: pno_quiet(s_p); break;
    default: break;
    }
}
#ifdef PNO_SMALL
#define STAMP(x) (void)(x) /* no mixer on that board, and no memory for a list */
#else
#define STAMP(x) (s_stamp = (x))
static uint16_t     s_stamp;       /* the place of the next message, if it was told */
static uint16_t     s_place[RING]; /* of ring 1: the places that came with the notes */
static ag_mixwait_t s_wait;
#define LED_US 46000              /* ready while another program leads: notes that come early do not hear it, and there are fewer holes */
static uint32_t     s_led;         /* when a note with a place came last, ms */
static int32_t      s_late;        /* of this turn's notes the latest, in frames */
static int within(uint32_t p, uint32_t at) { const int32_t d = (int32_t)(p - at); return d < 0 ? 0 : d * PNO_B / s_chunk; }
#endif
/* What is to sound in the next block, that begins at `at` of the mixer's sound. */
static void take_at(int placed, uint32_t at)
{
#ifdef PNO_SMALL
    (void)placed; (void)at;
#else
    const uint32_t end = at + (uint32_t)s_chunk;
    uint32_t       e, p;
    while (ag_mixwait_get(&s_wait, placed ? end : at + 0x7FFFFFFFu, &p, &e)) play(e, placed ? within(p, at) : 0);
#endif
    for (int k = 0; k < 2; k++) while (s_ring[k].rd != s_ring[k].wr) {
        __sync_synchronize();
        const uint32_t v = s_ring[k].e[s_ring[k].rd % RING];
        int            in = 0;
#ifndef PNO_SMALL
        const uint16_t stamp = k ? s_place[s_ring[k].rd % RING] : 0;
        if (v >> 16 == EV_QUIET) s_wait.n = 0;
        if (stamp && placed) {
            p = ag_mixstamp_place(stamp, at);
            s_led = ag_millis() | 1;
            if (ag_mixwait_put(&s_wait, p, end, s_rate, v)) { __sync_synchronize(); s_ring[k].rd++; continue; }
            if ((int32_t)(at - p) > s_late) s_late = (int32_t)(at - p);
            in = (int32_t)(p - end) < 0 ? within(p, at) : 0;
        }
#endif
        play(v, in);
        __sync_synchronize();
        s_ring[k].rd++;
    }
}
static void take(void) { take_at(0, 0); }
static void send(int ring, int what, int a, int b)
{
    for (int i = 0; s_ring[ring].wr - s_ring[ring].rd >= RING && i < 100; i++) { if (s_live) ag_delay(1); else take(); }
    if (s_ring[ring].wr - s_ring[ring].rd >= RING) return; /* the sound stands still: there is nobody to tell */
    s_ring[ring].e[s_ring[ring].wr % RING] = (uint32_t)(what << 16 | a << 8 | b);
#ifndef PNO_SMALL
    if (ring) { s_place[s_ring[ring].wr % RING] = s_stamp; s_stamp = 0; }
#endif
    __sync_synchronize();
    s_ring[ring].wr++;
}
static void ui_note(void *arg, int key, int vel) { (void)arg; send(0, EV_NOTE, key, vel); }
static void ui_pedal(void *arg, int down) { (void)arg; send(0, EV_PEDAL, 0, down ? 127 : 0); }

/* ---- sound --------------------------------------------------------------- */

static void knobs(void)
{
    const pui *u = s_ui;
    s_p->single = s_least > 1 || (s_least && s_p->nhit > 3);
    if (s_p->voice != u->voice) pno_voice(s_p, u->voice);
    static int16_t at[PK_N + 1]; /* the rest only when somebody has turned something: beside two other programs every turn counts */
    int            same_as = at[PK_N] == s_least + 1;
    for (int i = 0; i < PK_N; i++) if (at[i] != u->knob[i]) { at[i] = (int16_t)u->knob[i]; same_as = 0; }
    if (same_as) return;
    at[PK_N] = (int16_t)(s_least + 1);
    const float v = (float)u->knob[PK_VOLUME] * .01f;
    s_p->gain = v * v * 1.1f;
    s_p->bright = (float)(u->knob[PK_TONE] - 50) * .02f;
    s_p->answer = s_least < 2 ? (float)u->knob[PK_STRINGS] * (float)u->knob[PK_STRINGS] * 4e-4f : 0; /* in the middle as it is, at the end 12 dB more */
    if (s_p->pad) {
        const float l = (float)u->knob[PK_PAD] * .01f;
        s_p->pad->level = l * l * .2f; /* in the middle about as loud as the piano half a second after a blow */
        s_p->pad->cut = (float)u->knob[PK_FILTER] * .01f;
        s_p->pad->attack = .005f * wt_exp2((float)u->knob[PK_ATTACK] * .0964f);  /* 5 ms .. 4 s */
        s_p->pad->release = .05f * wt_exp2((float)u->knob[PK_RELEASE] * .0664f); /* 50 ms .. 5 s */
    }
    s_p->room = s_least < 5 ? (float)u->knob[PK_ROOM] * .01f : 0;
    /* what nobody misses first: the quietest tones, the second of two
     * recordings (in a thick chord, then always), other strings, the room */
    static const float k[8] = { 1e-4f, 2.5e-4f, 6e-4f, 1.2e-3f, 2.5e-3f, 5e-3f, 1e-2f, 2e-2f };
    s_p->least = k[s_least]; s_p->strings = s_least > 1 ? 4 : 16;
}
static void sound_turn(void)
{
    static uint32_t looked, had, own; /* once in half a second: what had been sent, and how often somebody had nothing */
    int32_t         ahead = s_ahead * (int32_t)s_turn;
    static int      mean, calm, rest = 60;
    static uint32_t give = ~0u, turns; /* what handing a turn over costs when nothing is waited for */
    const ag_time_t t = ag_micros();
    uint32_t at = 0, held = 0;
    const int placed = s_stock.on > 0 && ag_mixpos_next(&s_out, &at, &held);
    take_at(placed, at);
#ifndef PNO_SMALL
    /* and for twenty seconds after a hole: somebody else is at it */
    static uint32_t broke, seen;
    if (s_stock.holes != seen) { seen = s_stock.holes; broke = ag_millis() | 1; }
    if (((s_led && ag_millis() - s_led < 3000) || (broke && ag_millis() - broke < 20000)) && ahead < LED_US) ahead = LED_US;
    ahead = ag_pcm_stock_ahead(&s_stock, ahead);
    if (placed) ag_pcm_stock_yield(&s_out, &s_stock, held, s_late, ahead);
    s_late = 0;
#endif
    knobs();
    pno_render(s_p, s_pcm, s_chunk == MOST);
    const uint32_t us = (uint32_t)(ag_micros() - t);
    ag_pcm_mark_render(&s_out, us);
    if (us > s_worst) s_worst = us;
    s_load += ((int)(us * 1600u / s_turn) - s_load) / 32;
    int k = 0;
    for (int i = 0; i < s_chunk * 2; i++) { const int v = s_pcm[i] < 0 ? -s_pcm[i] : s_pcm[i]; if (v > k) k = v; }
    if ((uint32_t)k * 100 / 32767 > s_heard) s_heard = (uint32_t)k * 100 / 32767;
    if (s_out.sink == AG_PCM_SINK_WAV) { (void)ag_pcm_write(&s_out, s_pcm, s_chunk); return; }
    const int32_t late = (int32_t)(ag_micros() - s_out.next_due), behind = late > 0 ? late : 0;
    if ((uint32_t)behind > s_deepest) s_deepest = (uint32_t)behind;
    /* The time is short when more than a block of the output's store is eaten,
     * by whomever: two programs on one core are both late, and one that knows
     * how to do with less must.  A single pause is over by the next look.  To
     * go back is tried later each time it was too soon. */
    calm++;
    if (behind > (int32_t)s_turn + (int32_t)(us / 4) && mean > 12 * 16 && calm > 1) {
        if (s_least < 7) s_least++;
        if (calm < 60 && rest < 900) rest += rest / 2;
        calm = 0;
    } else if (s_least && calm > rest && mean < 50 * 16) { s_least--; calm = 0; }
    else if (!s_least && calm > 2000) rest = 60;
    const int known = ag_pcm_stock_before(&s_out, &s_stock);
    /* The others: whoever is short of time beside a piano is helped by a thinner
     * one.  Short every time is one that rests, and not at all is as it should be. */
    if (known && s_turns % 60 == 0) {
        const int32_t n = (int32_t)(s_stock.wants - had - (s_stock.holes - own)), of = (int32_t)(s_stock.sent - looked) / 256;
        if (s_turns && n > 0 && n * 2 < of && s_least < 5) { s_least++; calm = 0; if (rest < 900) rest += rest / 2; }
        looked = s_stock.sent; had = s_stock.wants; own = s_stock.holes;
    }
    const ag_time_t w = ag_micros();
    (void)ag_pcm_write(&s_out, s_pcm, s_chunk);
    const uint32_t sent = (uint32_t)(ag_micros() - w);
    if (turns < 100) { turns++; if (sent < give) give = sent; }
    mean += ((int)((us + (sent < give ? sent : give)) * 1600u / s_turn) - mean) / 3;
    if (sent > s_sends) s_sends = sent;
    s_turns++;
    /* It had to wait because the output is full, or because another program was
     * at it: then nothing is ready, and to forgive the time would leave it so. */
    const int full = ag_pcm_stock_after(&s_out, &s_stock, ahead);
    if (full >= 0) { if (s_stock.left < s_low) s_low = s_stock.left; if (s_stock.left > s_high) s_high = s_stock.left; }
    if ((full >= 0 ? full : sent > give + s_turn / 2) && ag_micros() > s_out.next_due) s_out.next_due = ag_micros();
    if (behind > ahead + 2 * (int32_t)s_turn) { ag_delay(behind > 60000 ? 30 : (uint32_t)behind / 2000); s_out.next_due = ag_micros(); if (known) s_stock.owe = ahead; return; } /* lost already: not run after */
    const ag_time_t due = s_out.next_due;
    ag_pcm_pace_wait(&s_out);
    if (s_out.next_due > due + s_out.chunk_us && s_out.next_due < due + (ag_time_t)ahead + 4 * s_out.chunk_us) s_out.next_due = due + s_out.chunk_us;
    ag_pcm_stock_pace(&s_out, &s_stock, ahead, behind != 0);
}
static void sound_thread(void *arg)
{
    (void)arg;
    for (int i = 0; i < s_ahead; i++) (void)ag_pcm_write(&s_out, s_pcm, s_chunk); /* silence: so much to be late in */
    ag_pcm_pace_start(&s_out);
    while (s_run) { sound_turn(); if (!(s_turns & 255)) s_left = ag_stack_left(); }
}

/* ---- MIDI ---------------------------------------------------------------- */

static void midi(const uint8_t *m)
{
    const int a = m[1] & 127, b = m[2] & 127;
    if (m[0] == AG_MIXPOS_STATUS) { STAMP(ag_mixstamp(m)); return; }
    if (m[0] == AG_MIXPOS_HELLO) { /* whoever sends such notes asks first */
#ifndef PNO_SMALL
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
    case 0xC0: if (a < s_ui->voices) s_ui->voice = a; break;
    case 0xB0:
        if (a == 7) s_ui->knob[PK_VOLUME] = b * 100 / 127;
        else if (a == 64) send(1, EV_PEDAL, 0, b);
        else if (a == 67) s_soft = b >= 64;
        else if (a == 74) s_ui->knob[PK_TONE] = b * 100 / 127;
        else if (a == 72) s_ui->knob[PK_RELEASE] = b * 100 / 127;
        else if (a == 73) s_ui->knob[PK_ATTACK] = b * 100 / 127;
        else if (a == 89) s_ui->knob[PK_PAD] = b * 100 / 127;
        else if (a == 90) s_ui->knob[PK_FILTER] = b * 100 / 127;
        else if (a == 91) s_ui->knob[PK_ROOM] = b * 100 / 127;
        else if (a == 120 || a == 123) { for (int i = 0; i < 4; i++) s_ui->wire[i] = 0; send(1, EV_QUIET, 0, 0); }
        break;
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
static volatile int s_apart, s_hear, s_hearing; /* the first thread reads the MIDI: it is asked to, it is at it */
#ifdef PNO_SMALL
static void midi_thread(void *arg) { (void)arg; while (s_run) if (!midi_take()) ag_delay(2); }
#endif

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
static void key_up(int code) { for (int i = 0; i < 8; i++) if (s_key[i].code == code) s_key[i].code = 0; pui_keyup(s_ui, code); }
static void present(pui_rect r)
{
    for (int y = r.y; y < r.y + r.h; y += BAND) {
        const pui_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < BAND ? r.y + r.h - y : BAND) };
        pui_band(s_ui, s_band, q);
        const ag_blit_t b = { .px = s_band, .stride = (uint32_t)q.w * 2, .surf_w = PUI_W, .surf_h = PUI_H, .x = (uint16_t)q.x, .y = (uint16_t)q.y, .w = (uint16_t)q.w, .h = (uint16_t)q.h };
        if (!s_blind) (void)ag_gfx_present(&b);
    }
}
static void turn(uint32_t wait)
{
    ag_event_t ev;
    int        mx[PUI_FINGERS], my[PUI_FINGERS];
    for (int i = 0; i < PUI_FINGERS; i++) mx[i] = -1;
    ag_heartbeat();
    for (; !s_quit && ag_poll_event(&ev, wait); wait = 0) {
        const int k = ev.type >= AG_EV_POINTER_DOWN && ev.type <= AG_EV_POINTER_MOVE && ev.ptr.slot < PUI_FINGERS ? ev.ptr.slot : 0;
        if (ev.type == AG_EV_POINTER_UP && mx[k] >= 0) { pui_move(s_ui, k, mx[k], my[k]); mx[k] = -1; }
        switch (ev.type) {
        case AG_EV_QUIT: s_quit = 1; break;
        case AG_EV_FOCUS_GAINED: if (s_screen) (void)ag_gfx_acquire(&s_info); pui_all(s_ui); break;
        case AG_EV_FOCUS_LOST:
            for (int i = 0; i < PUI_FINGERS; i++) pui_up(s_ui, i);
            for (int i = 0; i < 256; i++) pui_keyup(s_ui, i);
            break;
        case AG_EV_KEY_DOWN: key_down(ev.key.keycode); if (pui_key(s_ui, ev.key.keycode, ev.key.repeat)) s_quit = 1; break;
        case AG_EV_KEY_UP: s_ups = 1; key_up(ev.key.keycode); break;
        case AG_EV_POINTER_DOWN: mx[k] = -1; pui_down(s_ui, k, ev.ptr.x, ev.ptr.y); break;
        case AG_EV_POINTER_MOVE: mx[k] = ev.ptr.x; my[k] = ev.ptr.y; break; /* only the last one matters */
        case AG_EV_POINTER_UP: pui_up(s_ui, k); break;
        default: break;
        }
    }
    for (int i = 0; i < PUI_FINGERS; i++) if (mx[i] >= 0) pui_move(s_ui, i, mx[i], my[i]);
    const uint32_t now = ag_millis();
    if (!s_ups) for (int i = 0; i < 8; i++) if (s_key[i].code && now - s_key[i].at > 700) { const int c = s_key[i].code; key_up(c); }
    static uint32_t looked, glanced;
    if (now - looked > 500) { looked = now; s_ui->load = s_load / 16; }
    if (now - glanced > 100) { /* what rings: read while it is written, and a wrong key of it is a wrong colour for a tenth of a second */
        uint32_t r[3] = { 0, 0, 0 };
        glanced = now;
        s_ui->notes = 0;
        for (int i = 0, n = s_p->nt; i < n && i < s_p->tmax; i++) { const int k = s_p->t[i].key - 21; if (k >= 0 && k < 88) r[k >> 5] |= 1u << (k & 31); }
        for (int i = 0; i < PNO_HITS; i++) if (s_p->hit[i].on) { const int k = s_p->hit[i].key - 21; if (k >= 0 && k < 88) r[k >> 5] |= 1u << (k & 31); }
        for (int i = 0; i < 3; i++) { s_ui->rings[i] = r[i]; for (uint32_t x = r[i]; x; x &= x - 1) s_ui->notes++; }
        s_ui->lift = (int)(s_p->lift * 100);
    }
    pui_tick(s_ui, now);
    if (s_ui->quit) s_quit = 1;
    pui_rect r;
    if (s_screen && ag_focused()) { for (int i = 0; i < 4 && pui_take(s_ui, &r); i++) present(r); } /* and the fingers in between */
    else while (pui_take(s_ui, &r)) if (s_blind) present(r);
}

/* ---- a piece ---------------------------------------------------------------- */

#define PIECE_NOTE(key, vel) send(0, EV_NOTE, key, vel)
#define PIECE_PEDAL(at) send(0, EV_PEDAL, 0, at)
#define PIECE_FOOT (s_ui->foot ? 127 : 0)
#include "piano_piece.h"

#ifdef PNO_TIME
extern uint32_t pno_time[8], pno_top[8], pno_low[8];
#endif
/* ---- what it costs --------------------------------------------------------- */

static void heavy(int step) /* a step is 87 ms: a chord of ten every fourth, and the pedal is never let go */
{
    static const uint8_t k[10] = { 21, 33, 40, 45, 61, 64, 69, 73, 76, 81 };
    static int           at = -1;
    if (step == at) return;
    at = step;
    if (step == 0) send(0, EV_PEDAL, 0, 127);
    const int c = step / 4 * 5 % 12, was = (step / 4 + 11) * 5 % 12;
    if (step % 4 == 0) for (int j = 0; j < 10; j++) { if (step) send(0, EV_NOTE, k[j] + was, 0); send(0, EV_NOTE, k[j] + c, 120); }
}
static void line(const char *name, int blocks, void (*each)(int))
{
    uint64_t all = 0;
    uint32_t worst = 0, nt = 0, nm = 0, nh = 0;
    pno_quiet(s_p);
    for (int i = 0; i < 60; i++) pno_render(s_p, s_pcm, s_chunk == MOST);
#ifdef PNO_TIME
    for (int i = 0; i < 8; i++) pno_time[i] = pno_top[i] = 0;
#endif
    for (int i = 0; i < blocks; i++) {
        const ag_time_t t = ag_micros();
        each(i);
        pno_render(s_p, s_pcm, s_chunk == MOST);
        const uint32_t us = (uint32_t)(ag_micros() - t);
        all += us; nt += (uint32_t)s_p->nt; nm += (uint32_t)s_p->nm; nh += (uint32_t)s_p->nhit;
        if (us > worst) worst = us;
        if (i % 32 == 0) { ag_heartbeat(); ag_delay(1); }
    }
    const uint32_t mean = (uint32_t)(all * 1000 / ((uint64_t)blocks * s_turn));
    ag_printf("%-26s %3u.%u%% of a core, worst block %3u%%; tones %u, modes %u, blows %u.%u\n", name, (unsigned)(mean / 10), (unsigned)(mean % 10), (unsigned)(worst * 100 / s_turn), (unsigned)(nt / (uint32_t)blocks), (unsigned)(nm / (uint32_t)blocks), (unsigned)(nh / (uint32_t)blocks), (unsigned)(nh * 10 / (uint32_t)blocks % 10));
#ifdef PNO_TIME /* thousands of turns, mean and most: making room, bloom, answers, tones, transform, blows, room */
    ag_printf(" k:"); for (int i = 0; i < 7; i++) ag_printf(" %u/%u", (unsigned)(pno_time[i] / (uint32_t)blocks / 1000), (unsigned)(pno_top[i] / 1000)); ag_printf(" end\n");
#endif
}
static void b_none(int i) { (void)i; }
static void b_bach(int i) { piece(i * PNO_B * 1000 / PNO_RATE); take(); }
static void b_scale(int i) { if (i == 0) pno_pedal(s_p, 1); if (i % 12 == 0) pno_on(s_p, 33 + i / 12 * 4 % 60, 100, 0); if (i % 12 == 10) pno_off(s_p, 33 + i / 12 * 4 % 60); }
static void b_chords(int i)
{
    static const uint8_t k[10] = { 21, 33, 40, 45, 61, 64, 69, 73, 76, 81 };
    if (i == 0) pno_pedal(s_p, 1);
    if (i % 40 == 0) for (int j = 0; j < 10; j++) pno_on(s_p, k[j] + i / 40 * 5 % 12, 120, 0);
    if (i % 40 == 34) for (int j = 0; j < 10; j++) pno_off(s_p, k[j] + i / 40 * 5 % 12);
}
static void bench(void)
{
    const float room = s_p->room;
    ag_printf("one core, %u Hz, percent of real time, block of %u us\n", (unsigned)s_rate, (unsigned)s_turn);
    s_p->room = 0;
    line("nothing sounds", 200, b_none);
    line("Bach", 1200, b_bach); piece(-1); take();
    line("runs on the pedal", 600, b_scale);
    line("chords of 10 on the pedal", 600, b_chords);
#ifndef PNO_SMALL
    s_p->room = .25f;
    line("nothing, and the room", 200, b_none);
    line("chords, and the room", 600, b_chords);
#endif
    if (s_p->pad) { /* what the pad adds: no piano under it but one blow a chord */
        const int was = s_ui->knob[PK_PAD];
        s_p->room = 0; pno_quiet(s_p); s_ui->knob[PK_PAD] = 60; knobs(); s_p->room = 0;
        line("chords, and the pad", 600, b_chords);
        s_ui->knob[PK_PAD] = was;
    }
    s_p->room = room;
}

/* ---- the program ----------------------------------------------------------- */

static int same(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) { int x = *a, y = *b; if (x >= 'A' && x <= 'Z') x |= 32; if (y >= 'A' && y <= 'Z') y |= 32; if (x != y) return 0; }
    return *a == *b;
}
static int ends(const char *a, const char *e) { const size_t n = strlen(a), k = strlen(e); return n > k && same(a + n - k, e); }
static int value(const char *a, const char *name, int *out)
{
    int v = 0;
    while (*name) if ((*a++ | 32) != *name++) return 0;
    if (*a++ != '=') return 0;
    while (*a >= '0' && *a <= '9' && v < 1000000) v = v * 10 + *a++ - '0';
    *out = v;
    return 1;
}
static void chunk_is(void)
{
    s_chunk = s_rate == PNO_RATE ? PNO_B : MOST;
    ag_pcm_set_chunk(&s_out, (uint32_t)s_chunk); /* or it keeps time for 441 frames and a part of the sound is holes */
}
static int sound_open(int chosen)
{
    for (int i = 0; i < 2; i++) for (int d = 0; d < (chosen ? 1 : 2); d++) {
        const uint32_t rate = i ? RATE == 44100 && s_rate == 44100 ? 22050 : 44100 : s_rate;
#ifdef PNO_SMALL /* the mixer wants 12 KB */
        const char *to = chosen ? s_sink : d ? "pcmmix" : "pcm0";
#else
        const char *to = chosen ? s_sink : d ? "pcm0" : "pcmmix";
#endif
        if (ag_pcm_open(&s_out, to, rate, 2) != 0) continue;
        /* it falls back to nowhere by itself when the output will not have the rate */
        if (same(s_out.path, "/dev/pcmnull") && !(chosen && (same(s_sink, "null") || ends(s_sink, "pcmnull")))) { ag_pcm_close(&s_out); continue; }
        s_rate = rate;
        chunk_is();
        return 1;
    }
    if (ag_pcm_open(&s_out, "pcmnull", s_rate, 2) != 0) return 0; /* no output at all: the screen still works */
    chunk_is();
    return 1;
}
static const char *const k_name[PK_N] = { "volume", "touch", "tone", "strings", "room", "pad", "filter", "attack", "release" };

static int program(int argc, char **argv)
{
    int sec = 20, quit = 0, log = 0, ahead = AHEAD_MS, rate = RATE, lang = -1, voice = -1, chosen = 0, wav = 0, measure = 0, demo = 0, hard = 0, left = 0, slow = 0;
    (void)ag_power_declare(AG_POWER_FIT_FULL_ONLY, "plays music");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (value(a, "sec", &sec) || value(a, "quit", &quit) || value(a, "log", &log) || value(a, "ahead", &ahead) || value(a, "rate", &rate) || value(a, "left", &left)) continue;
        if (same(a, "en") || same(a, "ru")) { lang = same(a, "en"); continue; }
        if (same(a, "warm") || same(a, "bright") || same(a, "clear")) { voice = same(a, "bright") ? 1 : same(a, "clear") ? 2 : 0; continue; }
        if (same(a, "bench")) { measure = 1; continue; }
        if (same(a, "demo")) { demo = 1; continue; }
        if (same(a, "slow")) { slow = 1; continue; }
        if (same(a, "heavy")) { hard = 1; continue; }
        if (same(a, "blind")) { s_blind = 1; continue; }
        if (ends(a, ".wav")) wav = 1;
        else if (!same(a, "null") && (a[0] | 32) != 'p' && a[0] != '/' && !same(a, "mix")) {
            ag_printf("piano [demo] [warm|bright] [en|ru] [ahead=MS] [rate=44100|22050] [pcm0|pcmmix|pcmnull] [quit=SEC] [log=SEC]\n      OUT.WAV [sec=N] | bench\n");
            return 2;
        }
        ag_strlcpy(s_sink, a, sizeof s_sink);
        chosen = 1;
    }
    s_rate = rate > 30000 ? 44100 : 22050;
    const uint32_t bytes = (uint32_t)((const uint8_t *)piano_data_end - (const uint8_t *)piano_data);
    if (!pno_good(piano_data, bytes)) { ag_printf("piano: the instrument is damaged (%u bytes)\n", (unsigned)bytes); return 1; }
    /* the output first: a USB sound card wants its buffers from the same fast memory as the rest */
    if (measure) chunk_is();
    else if (wav) { if (ag_pcm_open(&s_out, s_sink, s_rate, 2) != 0) { ag_printf("piano: cannot open the sound output\n"); return 1; } chunk_is(); }
    else if (!sound_open(chosen)) { ag_printf("piano: cannot open the sound output\n"); return 1; }
    s_turn = (uint32_t)(PNO_B * 1000000ull / PNO_RATE);
    s_ahead = (int)(((uint32_t)ahead * 1000u + s_turn / 2) / s_turn);
    s_ahead = s_ahead < 2 ? 2 : s_ahead > 16 ? 16 : s_ahead;

    /* the engine wants fast memory, as long as enough is left for others */
    ag_meminfo_t have;
    ag_meminfo(&have);
    int fast = !slow && have.fast_free > sizeof *s_p + SPARE;
    s_p = fast ? ag_malloc_caps(sizeof *s_p, AG_MEM_FAST) : NULL;
    if (!s_p) { fast = 0; s_p = get(sizeof *s_p); }
    pno_t    *t = get(sizeof *t * TONES);
    pno_m    *m = get(sizeof *m * MODES);
    pno_c    *c = get(sizeof *c * MODES);
#ifdef PNO_SMALL
    pno_hall *hall = NULL;
#else
    pno_hall *hall = ag_malloc(sizeof *hall);
#endif
    /* its tables are read all the time, a few bytes here and there; the piano plays without it when there is no room */
    ag_meminfo(&have);
    pno_pad  *pad = fast && have.fast_free > sizeof *pad + SPARE ? ag_malloc_caps(sizeof *pad, AG_MEM_FAST) : NULL;
    if (!pad) pad = get(sizeof *pad);
    int code = 1;
    s_ui = get(sizeof *s_ui);
    if (!s_p || !t || !m || !c || !s_ui) { ag_printf("piano: not enough memory: %u + %u + %u + %u bytes are wanted\n", (unsigned)sizeof *s_p, (unsigned)(sizeof *t * TONES), (unsigned)((sizeof *m + sizeof *c) * MODES), (unsigned)sizeof *s_ui); goto free_all; }
    pno_init(s_p, piano_data, t, TONES, m, c, MODES, hall);
    if (pad) { pno_pad_init(pad); s_p->pad = pad; }
    pui_init(s_ui);
#ifdef PNO_SMALL
    s_ui->knobs = PK_ROOM;
#endif
    s_ui->en = lang >= 0 ? lang : ag_setting_get_int("english", 1) != 0;
    for (int i = 0; i < PK_N; i++) s_ui->knob[i] = wt_clampi(ag_setting_get_int(k_name[i], s_ui->knob[i]), 0, 100);
    s_ui->voices = pno_voices(s_p);
    s_ui->voice = wt_clampi(voice >= 0 ? voice : ag_setting_get_int("piano", 0), 0, s_ui->voices - 1);
    const int which = s_ui->voice;
    s_ui->note = ui_note; s_ui->pedal = ui_pedal; s_ui->demo = demo;
    int kept[PK_N];
    for (int i = 0; i < PK_N; i++) kept[i] = s_ui->knob[i];
    const int en = s_ui->en;
    knobs();
    ag_printf("piano: made from the Salamander Grand Piano by Alexander Holm, CC BY 3.0,\n       and the Headroom Piano by Bengt Nilsson, CC BY 4.0; both changed\n");
    ag_printf("piano: engine %u B in %s memory, instrument %u KB, %u Hz\n", (unsigned)sizeof *s_p, fast ? "fast" : "ordinary", (unsigned)(bytes / 1024), (unsigned)s_rate);
    code = 0;
    s_least = left > 7 ? 7 : left;
    if (measure) {
        knobs(); bench(); goto free_all; }
    if (wav) {
        const uint32_t turns = (uint32_t)(sec < 1 ? 1 : sec > 600 ? 600 : sec) * PNO_RATE / PNO_B;
        uint64_t       all = 0;
        for (uint32_t i = 0; i < turns; i++) {
            if (i < turns * 7 / 8) piece((int)((uint64_t)i * PNO_B * 1000 / PNO_RATE)); else if (i == turns * 7 / 8) piece(-1);
            sound_turn(); all += s_out.render_us; ag_heartbeat();
        }
        ag_pcm_close(&s_out);
        ag_printf("piano: %u s; %u%% of real time, worst turn %u%%, loudest %u%%\n", (unsigned)(turns * PNO_B / PNO_RATE), (unsigned)(all * 100 / ((uint64_t)turns * s_turn)), (unsigned)(s_worst * 100 / s_turn), (unsigned)s_heard);
        goto free_all;
    }
    s_screen = !s_blind && ag_gfx_acquire(&s_info) == AG_OK;
    if (s_screen && (s_info.width < PUI_W || s_info.height < PUI_H)) { ag_gfx_release(); s_screen = 0; }
    if (!s_screen) ag_printf("piano: no 320x240 display - it can be played by MIDI and keys, Esc quits\n");
    s_midi = ag_dev_open("/dev/midi");
    if (s_midi < 0) s_midi = ag_dev_open("/dev/midivirt"); /* a system from before /dev/midi */
    s_ui->midi = s_midi >= 0;
    s_run = s_live = 1;
    const ag_thread_t th = ag_thread_create(sound_thread, NULL, "piasound", 5 * 1024, 5, AG_THREAD_SYS_CORE);
    ag_thread_t       wire = 0;
    if (!th) { s_live = 0; ag_printf("piano: no memory for the sound thread\n"); code = 1; goto stop; }
    if (s_midi >= 0 && s_apart) s_hear = 1;
#ifdef PNO_SMALL
    else if (s_midi >= 0) wire = ag_thread_create(midi_thread, NULL, "piamidi", 3 * 1024, 5, AG_THREAD_APP_CORE);
#endif
    ag_printf("piano: sound to %s, %u ms ahead\n", s_out.path, (unsigned)((uint32_t)s_ahead * s_turn / 1000));

    const uint32_t t0 = ag_millis();
    uint32_t       told = t0, had = 0, began = t0;
    int            playing = 0, heard = s_p->voice, changes = 0;
    while (!s_quit) {
        turn(6);
        const uint32_t now = ag_millis();
        if (hard) heavy((int)((now - t0) / 87));
        if (s_ui->demo && !playing) { playing = 1; began = now; }
        if (playing) { if (s_ui->demo) piece((int)(now - began)); else { playing = 0; piece(-1); } }
        if (log && heard != s_p->voice) { heard = s_p->voice; ag_printf("piano: change %d, now piano %d\n", ++changes, heard); } /* what sounds, not what the button says */
        if (log && now - told > (uint32_t)log * 1000u) {
            const uint32_t n = s_turns, gave = (uint32_t)((uint64_t)(n - had) * s_turn / 10 / (now - told));
            had = n; told = now;
            ag_printf("piano: gave %u%% of the time in sound, longest write %u us; load %d%%, worst turn %u%%, %u ms late, notes %d, tones %d, modes %d, left out %d, holes %u, in the mixer %u-%u ms, loudest %u%%, stacks never used %u %u\n", (unsigned)gave, (unsigned)s_sends, s_load / 16, (unsigned)(s_worst * 100 / s_turn), (unsigned)(s_deepest / 1000), s_ui->notes, s_p->nt, s_p->nm, s_least, (unsigned)s_stock.holes, (unsigned)(s_low > s_high ? 0 : s_low * 1000 / s_rate), (unsigned)(s_high * 1000 / s_rate), (unsigned)s_heard, (unsigned)ag_stack_left(), (unsigned)s_left);
#ifdef PNO_TIME
            ag_printf("piano k:"); for (int i = 0; i < 7; i++) { ag_printf(" %u-%u", (unsigned)(pno_low[i] / 1000), (unsigned)(pno_time[i] / 344 / 1000)); pno_time[i] = 0; pno_low[i] = ~0u; } ag_printf(" end\n");
#endif
            s_worst = s_deepest = s_heard = s_sends = 0; s_low = ~0u; s_high = 0;
        }
        if (quit && now - t0 > (uint32_t)quit * 1000u) s_quit = 1;
    }
    send(0, EV_QUIET, 0, 0);
    ag_delay(300); /* it dies away, it is not cut */
    /* only now: a write to flash holds up what plays */
    for (int i = 0; i < PK_N; i++) if (s_ui->knob[i] != kept[i]) { const int k = s_ui->knob[i]; const char v[4] = { (char)(k > 99 ? '1' : k > 9 ? '0' + k / 10 : '0' + k), (char)(k > 99 ? '0' : k > 9 ? '0' + k % 10 : 0), (char)(k > 99 ? '0' : 0), 0 }; (void)ag_setting_set(k_name[i], v); }
    if (s_ui->voice != which) { const char v[2] = { (char)('0' + s_ui->voice), 0 }; (void)ag_setting_set("piano", v); }
    if (s_ui->en != en) (void)ag_setting_set("english", s_ui->en ? "1" : "0");
stop:
    s_run = 0;
    if (th) (void)ag_thread_join(th, 2000);
    if (wire) (void)ag_thread_join(wire, 1000);
    s_hear = 0;
    __sync_synchronize();
    while (s_hearing) ag_delay(1);
    if (s_midi >= 0) (void)ag_dev_close(s_midi);
    ag_pcm_close(&s_out);
    if (s_screen) ag_gfx_release();
free_all:
    ag_free(s_p); ag_free(t); ag_free(m); ag_free(c); ag_free(hall); ag_free(pad); ag_free(s_ui);
    return code;
}
#ifndef PNO_SMALL
/* All but the sound, on a thread of its own below it: a page that is painted
 * beside the sound of another program holds that up (see MORPH).  The first
 * thread reads the MIDI meanwhile. */
static struct { int argc, code; char **argv; volatile int over; } s_main;
static void main_thread(void *arg) { (void)arg; s_main.code = program(s_main.argc, s_main.argv); __sync_synchronize(); s_main.over = 1; }
static int apart(int argc, char **argv)
{
    s_main.argc = argc; s_main.argv = argv;
    s_apart = 1;
    const ag_thread_t t = ag_thread_create(main_thread, NULL, "piamain", 8 * 1024, 3, AG_THREAD_APP_CORE);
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
int ag_main(int argc, char **argv) { return apart(argc, argv); }
