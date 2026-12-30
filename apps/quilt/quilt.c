/*
 * QUILT - songs made of scenes, for a 320x240 screen and larger.
 *
 *   quilt                         the program, with the song as it was left
 *   quilt NAME.QLT | NAME.MID     the same with that song
 *   quilt demo=N                  with one of the examples, from 1
 *   quilt OUT.WAV [demo=N]        no screen: the song into a file, and what it cost
 *   quilt check [NAME.QLT]        no screen: that song, or every example, written, read back, compared
 *
 *   play, from=N                  begin at once, with that scene
 *   ahead=N                       milliseconds of sound kept ready (23)
 *   rate=N                        44100 unless the output wants another
 *   pcm0 | pcmmix | pcmnull | ... where it sounds; pcm0 is needed to record from an input
 *   blind                         no screen is looked for: for a test
 *   all                           MIDI tracks play every program, whomever they name
 *   en | ru, quit=SEC, log=SEC
 *
 * Threads: one makes sound and owns the engine, another lends it the second
 * core, a third passes MIDI both ways and keeps its time, a fourth reads the
 * card.  This one paints, reads fingers, edits the song and does everything
 * else that takes its time.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <argon/argon.h>
#include <argon/keys.h>
#include <argon/libc.h>
#include <argon/midiout.h>
#include <stdio.h>
#include <string.h>

#include "ag_pcm.h"
#include "ag_mixpos.h"
#include "dw.h"
#include "ql_ui.h"

/* The arena: the song and a place to read another into 0.7 MB, echo and
 * effects 0.3, recordings of the factory as they are wanted 0.8, what the card
 * is read ahead into 0.2 a track; the rest is for the person's own. */
AG_APP_SIZED("QUILT", "1.1", "argon", 0, 16 * 1024, 2560 * 1024);

#define BAND 16
#define RING (16 * 1024) /* frames read ahead: a third of a second */
#define HEADS 12
#define OPEN 6
#define TMP 8192
#define C_LEAVE 8192 /* free on C: after a file of ours, or other programs cannot keep their settings */
#define FENCE() __sync_synchronize()

static dw          *s_d;
static dw_song     *s_s;
static dw_undo     *s_un;
static qui         *s_ui;
static ag_pcm_t     s_out;
static int16_t      s_pcm[DW_CHUNK * 2];
static uint16_t    *s_band;
static char         s_sink[AG_PATH_MAX], s_path[AG_PATH_MAX], s_new[AG_PATH_MAX];
static uint32_t     s_rate = DW_RATE, s_turn;
static volatile int s_run, s_sing, s_live, s_hold, s_held, s_diskheld = 1;
static int          s_ahead, s_screen, s_quit, s_blind, s_nocord, s_all, s_tour;
/* `tour`: a finger put to page after page by itself, and how long each took from the touch in the queue to all of it on the screen */
static struct { ag_time_t asked, next; uint32_t n, sum, worst; int want; } s_page;
static ag_gfxinfo_t s_info;
static ag_sem_t     s_go;
static ag_mutex_t   s_lock, s_wirelock;

static volatile int      s_load; /* sixteenths of a percent */
static volatile uint32_t s_worst, s_deepest, s_heard, s_turns, s_sends, s_gaps;

/* ---- sound --------------------------------------------------------------- */

static void lock(void *arg, int on) { (void)arg; if (on) (void)ag_mutex_lock(s_lock, 1000); else ag_mutex_unlock(s_lock); }
static void wake(void *arg) { (void)arg; ag_sem_give(s_go); }
static void rest(void) { ag_delay(1); }
static uint32_t cycles(void) { return (uint32_t)ag_cycles(); }

/* When a frame of the song is made, in microseconds: what the MIDI goes by.
 * The turns come unevenly, so each moves the clock by a part of its error. */
static struct { volatile uint32_t seq; uint32_t frame; uint64_t us; } s_clock;
static uint32_t s_perus; /* microseconds a frame, 8.24 */
static void clock_turn(uint32_t frame, ag_time_t now)
{
    int64_t us = (int64_t)s_clock.us + (int64_t)(((uint64_t)(frame - s_clock.frame) * s_perus) >> 24);
    const int64_t err = (int64_t)now - us;
    us += err > 20000 || err < -20000 ? err : err / 32;
    s_clock.seq++; FENCE();
    s_clock.frame = frame; s_clock.us = (uint64_t)us;
    FENCE(); s_clock.seq++;
}
static int64_t clock_of(uint32_t frame)
{
    for (;;) {
        const uint32_t q = s_clock.seq; FENCE();
        const uint32_t f = s_clock.frame; const uint64_t us = s_clock.us; FENCE();
        if (!(q & 1) && q == s_clock.seq) { const int32_t n = (int32_t)(frame - f); return (int64_t)us + (((int64_t)n * (int64_t)s_perus) >> 24); }
    }
}

/* What comes in, for a recording: the sound thread puts, the card's takes. */
#define INRING (64 * 1024)
static struct { volatile int on, bad; int16_t *ring; volatile uint32_t wr, rd; ag_handle_t h; int tr, sc, at; char path[DW_PATH]; } s_in = { .h = -1 };
static void input_turn(void)
{
    static int16_t in[DW_CHUNK * 2];
    const int32_t  n = ag_pcm_read(&s_out, in, DW_CHUNK);
    if (n < 0) { s_in.bad = 1; s_in.on = 0; return; }
    for (int32_t i = 0; i < n; i++) if (s_in.wr - s_in.rd < INRING) { s_in.ring[s_in.wr % INRING] = (int16_t)((in[2 * i] + in[2 * i + 1]) / 2); FENCE(); s_in.wr++; }
}

/* Where in the mixer's sound the frames of the song are, for the notes given to
 * other programs (ag_mixpos.h), and what is kept ready there. */
static int               s_mixed;      /* the output is the mixer, which tells */
static volatile uint32_t s_place;      /* the place of a frame less its number */
static volatile int      s_placed, s_leads; /* the place is known; notes go to a program: it has to be let hear of them in time */
static volatile int32_t  s_holds;      /* of ours in it after a turn, us, evened out */
static volatile int32_t  s_push;       /* kept ready beyond what was at first, us; less than 0: so much was lost and is not made up yet */
static volatile uint32_t s_holes, s_low = ~0u, s_high; /* pieces of silence the mixer put in for us; frames of ours in it, least and most */
static int32_t           s_leadus = 75000; /* kept in the ring when a program is led: what it keeps itself (46 ms), its block, its looking for notes */
#define PUSH_US 90000  /* and no more than this for it: a key played here is heard later by as much */
/* `notes`: which notes were given away and the places they were meant for. */
static struct { uint32_t at; uint8_t key; } s_given[256];
static volatile uint32_t s_nnote;
static int               s_notes;

/* To do without something before the sound breaks, ours or another's.  Beside other
 * programs a turn that has always been in time may wait for its core for four:
 * so it is looked at what is left in the mixer, not at how long a turn takes,
 * and at how often anybody there had nothing.  A quarter of a second at a time. */
static int thin_wait = 40; /* so many looks without a reason before one thing is given back: more every time that was too soon */
static void thin_look(uint32_t left, uint32_t dry)
{
    static uint32_t least = ~0u, had, back;
    static int      n, calm;
    if (left < least) least = left;
    if (++n < 22) return;
    const uint32_t want = (uint32_t)(s_ahead * (int32_t)s_turn + (s_push > 0 ? s_push : 0)) / 1000u * s_rate / 1000u;
    const int      bad = (had && dry != had) || least < want * 2 / 5;
    had = dry; n = 0; least = ~0u; back++;
    if (bad) {
        if (s_d->thin < 4) s_d->thin++;
        if (back < 40 && thin_wait < 480) thin_wait += thin_wait / 2;
        calm = 0;
    } else if (++calm > thin_wait && s_d->thin) { s_d->thin--; calm = 0; back = 0; }
}

static volatile uint32_t s_looked; /* when all there was to paint was last painted */
/* What is late is made up out of what the output holds.  Voices go only when
 * that is being spent and it is still getting later, and come back by one. */
static void sound_turn(void)
{
    static int      calm, mean, turns, roof = 88, sure; /* how full a turn may be, in percent: less after every gap, for another program comes in blows */
    static uint32_t gave;       /* when the screen was last let in */
    static uint32_t give = ~0u; /* what handing a turn over costs when nothing is waited for */
    static uint32_t left, gone; /* of ours in the mixer after the last turn, and the place then */
    static int      mild;       /* the first, evened out, in sixteenths */
    uint32_t        at = 0, held = 0;
    if (s_mixed && ag_mixpos_next(&s_out, &at, &held)) {
        /* What has left the mixer and was not ours was silence in our place. */
        const int32_t hole = (int32_t)(at - gone);
        if (s_placed && hole > 0 && hole < (int32_t)s_rate) { s_holes++; s_push -= (int32_t)((uint32_t)hole * 1000u / s_rate * 1000u); }
        s_place = at - s_d->frame; FENCE();
        s_placed = 1;
    }
    const ag_time_t t = ag_micros();
    if (s_hold) { s_held = 1; memset(s_pcm, 0, sizeof s_pcm); } /* the song is being changed for another */
    else { s_held = 0; clock_turn(s_d->frame, t); dw_render(s_d, s_pcm); }
    const uint32_t us = (uint32_t)(ag_micros() - t);
    ag_pcm_mark_render(&s_out, us);
    if (us > s_worst) s_worst = us;
    s_load += ((int)(us * 1600u / s_turn) - s_load) / 32;
    int k = 0;
    for (int i = 0; i < DW_CHUNK * 2; i++) { const int v = s_pcm[i] < 0 ? -s_pcm[i] : s_pcm[i]; if (v > k) k = v; }
    if ((uint32_t)k * 100 / 32767 > s_heard) s_heard = (uint32_t)k * 100 / 32767;
    const int32_t late = (int32_t)(ag_micros() - s_out.next_due), behind = late > 0 ? late : 0;
    if ((uint32_t)behind > s_deepest) s_deepest = (uint32_t)behind;
    calm++;
    if (++sure > 4000 && roof < 88) { roof += 4; sure = 0; } /* some twenty seconds without one */
    if ((behind > (int32_t)s_turn * 2 / 3 || roof < 88) && mean > roof * 16 && calm > 5) {
        const int on = s_d->sounding, fit = on * (roof - 8) * 16 / mean;
        s_d->limit = fit < 2 ? 2 : fit < on ? fit : on > 2 ? on - 1 : 2;
        calm = 0;
    } else if (behind < (int32_t)s_turn && mean < (roof - 8) * 16 && s_d->limit < DW_VOICES - DW_SPARE && calm > 80) { s_d->limit++; calm = 0; }
    const ag_time_t w = ag_micros();
    if (s_in.on) input_turn();
    (void)ag_pcm_write(&s_out, s_pcm, DW_CHUNK);
    const uint32_t sent = (uint32_t)(ag_micros() - w);
    if (turns < 100) { turns++; if (sent < give) give = sent; }
    mean += ((int)((us + (sent < give ? sent : give)) * 1600u / s_turn) - mean) / 3;
    s_sends = sent > s_sends ? sent : s_sends;
    s_turns++;
    /* It had to wait.  An output that is full forgives the time; in the mixer it
     * may have been another program that was waited for, and then nothing is
     * ready, and to forgive would leave it so. */
    int full = sent > give + s_turn / 2;
    if (s_placed && ag_mixpos_next(&s_out, &gone, &left)) {
        full = left > 8192 / 4; /* half the ring */
        if (left < s_low) s_low = left;
        if (left > s_high) s_high = left;
        mild += ((int)left * 16 - mild) / 8;
        s_holds = (int32_t)((uint32_t)mild * 62500u / s_rate);
        ag_audio_stats_t st;
        if (s_placed && ag_dev_ioctl(s_out.fd, AG_IOC_AUDIO_GETSTATS, &st, sizeof st) == AG_OK) thin_look(left, st.eagain_events);
    }
    if (full && ag_micros() > s_out.next_due) s_out.next_due = ag_micros();
    const int32_t keep = s_ahead * (int32_t)s_turn + (s_push > 0 ? s_push : 0);
    /* All that was kept ready is spent: this sound is broken already.  The core
     * is let go of for a moment, and what is lost is not run after. */
    if (behind > keep) { if (s_placed) s_push = -s_ahead * (int32_t)s_turn; s_gaps++; sure = 0; if (roof > 60) roof -= 7; ag_delay(behind > 60000 ? 30 : (uint32_t)behind / 2000); s_out.next_due = ag_micros(); return; }
    /* Late as it is, and the screen has stood still behind it: it could not even be
     * stopped.  It is painted below the sound, and a sound that is too much for its
     * core leaves it nothing. */
    if (behind > keep / 2 && ag_millis() - s_looked > 150 && ag_millis() - gave > 100) { ag_delay(25); gave = ag_millis(); s_out.next_due = ag_micros(); s_gaps++; return; }
    const ag_time_t due = s_out.next_due;
    ag_pcm_pace_wait(&s_out);
    if (s_out.next_due > due + s_out.chunk_us && s_out.next_due < due + (ag_time_t)(s_ahead + 4) * s_out.chunk_us) s_out.next_due = due + s_out.chunk_us;
    /* What was lost is made up, an eighth of a turn at a time.  A program that is
     * led must hear of its notes before their place comes, so our ring is kept
     * fuller than it would be, for as long as that is so. */
    if (!s_placed || behind) return;
    const int32_t step = (int32_t)s_turn / 8, floor = -s_ahead * (int32_t)s_turn, had = s_holds; /* us */
    if (s_push < floor) s_push = floor;
    const int dir = s_push < 0 ? 1 : !s_leads ? (s_push >= step ? -1 : 0) : had < s_leadus ? s_push < PUSH_US : had > s_leadus + 30000 && s_push >= step ? -1 : 0;
    s_out.next_due -= dir * step; s_push += dir * step;
    s_d->late = (uint32_t)((s_ahead + 1) * DW_CHUNK) + (s_push > 0 ? (uint32_t)s_push / 1000u * s_rate / 1000u : 0);
}
/* Two threads, one a core: one makes the sound, the other helps it, and they
 * can change places between two turns.  The sound goes to the applications'
 * core at once: the screen is painted there, but below it, and on the system's
 * core another program that plays has its own.  With MORPH beside it that core
 * was at 90 ms of every 100, the other at 20, and a line printed to a console
 * was enough for a gap (S3-CAM, 29 Dec 2026).  Whoever finds gaps moves across. */
static struct { ag_thread_t th[2]; volatile int at, want; } s_play; /* 0 the system's core, 1 the applications' */
static void sound_thread(void *arg)
{
    static const int16_t none[DW_CHUNK * 2];
    const int            me = (int)(intptr_t)arg;
    if (me == s_play.at) {
        for (int i = 0; i < s_ahead; i++) (void)ag_pcm_write(&s_out, none, DW_CHUNK); /* so much to be late in */
        ag_pcm_pace_start(&s_out);
    }
    while (s_sing) {
        if (s_play.at != me) { if (ag_sem_take(s_go, 100) && s_play.at != me) dw_help(s_d); }
        else if (s_play.want != me && s_play.th[!me]) { s_play.at = s_play.want; FENCE(); ag_sem_give(s_go); }
        else sound_turn();
    }
}
static int sound_begin(uint32_t *two)
{
    s_sing = 1; s_live = 1;
    s_play.at = s_play.want = 1;
    if (s_go) s_play.th[0] = ag_thread_create(sound_thread, (void *)0, "qltmate", 6144, 5, AG_THREAD_SYS_CORE);
    if (s_play.th[0] && two) dw_pair(s_d, wake, NULL, rest, two);
    s_play.th[1] = ag_thread_create(sound_thread, (void *)1, "qltsound", 6144, 5, AG_THREAD_APP_CORE);
    if (!s_play.th[1]) s_live = 0;
    return s_play.th[1] != 0;
}
static void sound_end(void)
{
    s_sing = 0;
    for (int i = 0; i < 2; i++) if (s_play.th[i]) (void)ag_thread_join(s_play.th[i], 2000);
    s_live = 0;
}
static void sound_place(uint32_t now) /* from time to time */
{
    static uint32_t from, had, moved;
    static int      few;
    if (now - from < 500) return;
    from = now;
    const uint32_t n = s_gaps - had;
    had = s_gaps;
    few = n > 2 ? 2 : n ? few + 1 : 0;
    if (few < 2 || !s_play.th[0] || (moved && now - moved < 20000)) return; /* not a chance blow */
    moved = now; few = 0;
    s_play.want = !s_play.want;
    ag_printf("quilt: %u gaps in half a second, the sound goes to core %d\n", (unsigned)n, s_play.want);
}
/* the engine and the card's files to this thread alone, and back */
static void hold(int on)
{
    s_hold = on;
    for (int i = 0; s_live && i < 200 && s_held != on; i++) ag_delay(1);
    for (int i = 0; s_live && i < (on ? 3000 : 50) && s_diskheld != on; i++) ag_delay(1); /* it may be in the middle of a long reading */
}

/* ---- MIDI ---------------------------------------------------------------- */

static ag_handle_t s_midi = -1, s_cord[DW_TRACKS];
static uint32_t    s_to[DW_TRACKS]; /* whom each cord goes to */
static volatile uint8_t s_ready[DW_TRACKS];
static ag_midiout_to_t s_who[8];
static int         s_nwho;
static volatile uint32_t s_wired, s_wirelate; /* events given out; the latest of them, us */

static volatile uint8_t s_knows[DW_TRACKS]; /* who plays that track holds a note for its place (ag_mixpos.h) */
static uint8_t          s_asked[DW_TRACKS]; /* so many times */
static void heard(const uint8_t *m)
{
    if (m[0] == AG_MIXPOS_HELLO) { /* an answer: from whom */
        for (int i = 0; i < DW_TRACKS; i++) if (s_ready[i] && (s_to[i] == AG_MIDIOUT_ALL || (s_to[i] & 16383) == (uint32_t)(m[1] << 7 | m[2]))) s_knows[i] = 1;
        return;
    }
    const int t = s_d->live, a = m[1] & 127, b = m[2] & 127;
    switch (m[0] & 0xF0) {
    case 0x80: (void)dw_send(s_d, 1, DC_NOTE, t, a, 0); break;
    case 0x90: (void)dw_send(s_d, 1, DC_NOTE, t, a, b); break;
    case 0xE0: (void)dw_send(s_d, 1, DC_BEND, t, b, a); break;
    case 0xB0:
        if (a == 1) (void)dw_send(s_d, 1, DC_WHEEL, t, b, 0);
        else if (a == 64) (void)dw_send(s_d, 1, DC_PEDAL, t, b >= 64, 0);
        else if (a == 120 || a == 123) (void)dw_send(s_d, 1, a == 120 ? DC_CUT : DC_QUIET, 0, 0, 0);
        else if (a == 74 || a == 71 || a == 7) { /* the three knobs a keyboard is likely to have */
            const int p = a == 74 ? DP_CUT : a == 71 ? DP_RES : DP_VOL;
            if (dw_pinfo_of(s_s->tr[t].kind, p)) { s_s->tr[t].p[p] = (uint8_t)b; (void)dw_send(s_d, 1, DC_KNOB, t, p, b); s_ui->rev++; }
        }
        break;
    default: break;
    }
}
static volatile int s_wire, s_wiring; /* the program's first thread is wanted here; it is here */
static int          s_first;           /* it is free for that: ag_main */
static void midi_thread(void *arg)
{
    static struct { int64_t due; dw_midi m; } wait[128];
    int     n = 0;
    uint8_t b[64];
    (void)arg;
    while (s_run) {
        const int32_t got = s_midi >= 0 ? ag_dev_read(s_midi, b, sizeof b) : 0;
        for (int32_t i = 0; i + 3 < got; i += 4) if (b[i] & 0x80) heard(b + i);
        dw_midi m;
        while (n < 128 && dw_midi_get(s_d, &m)) {
            int64_t due = clock_of(m.frame);
            if (m.tr < DW_TRACKS) due += s_s->tr[m.tr].delay * 1000;
            wait[n].due = due; wait[n++].m = m;
        }
        if (n) {
            const int64_t now = (int64_t)ag_micros();
            int           left = 0;
            /* A program that knows no places plays a note behind what it has ready
             * itself, some 29 ms: so much before ours it is to have it. */
            const int64_t later = s_placed && s_holds > 29000 ? s_holds - 29000 : 0;
            (void)ag_mutex_lock(s_wirelock, 1000);
            for (int i = 0; i < n; i++) {
                /* an instrument outside hears it at once, what sounds here lies in the output for a while first */
                const int     t = wait[i].m.tr, all = t >= DW_TRACKS;
                const int     out = !all && (s_to[t] & AG_MIDIOUT_OUTSIDE);
                /* notes and the pedal are held for their place; a knob turns when it comes */
                const int     st = wait[i].m.st & 0xF0, held = st == 0x80 || st == 0x90 || (st == 0xB0 && (wait[i].m.d1 == 64 || wait[i].m.d1 == 120 || wait[i].m.d1 == 123));
                const int     soon = !all && !out && held && s_placed && s_knows[t];
                const int64_t due = wait[i].due + (out ? (int64_t)((uint32_t)s_ahead * s_turn) + (s_push > 0 ? s_push : 0) : all || soon ? 0 : later);
                if (due > now) { wait[left++] = wait[i]; continue; }
                const uint8_t e[4] = { wait[i].m.st, wait[i].m.d1, wait[i].m.d2, 0 };
                if ((uint32_t)(now - due) > s_wirelate && now - due < 1000000) s_wirelate = (uint32_t)(now - due);
                if (!all) {
                    if (!s_ready[t]) continue;
                    s_wired++;
                    if (!soon) { (void)ag_dev_write(s_cord[t], e, 4); continue; }
                    /* and the place in the sound it is meant for */
                    const uint32_t at = s_place + wait[i].m.frame + s_s->tr[t].delay * s_rate / 1000u;
                    uint8_t        two[8];
                    ag_mixpos_put(two, at);
                    memcpy(two + 4, e, 4);
                    (void)ag_dev_write(s_cord[t], two, 8);
                    if (s_notes && (e[0] & 0xF0) == 0x90 && e[2]) { s_given[s_nnote % 256].at = at; s_given[s_nnote % 256].key = e[1]; s_nnote++; }
                    continue;
                }
                for (int k = 0; k < DW_TRACKS; k++) if (s_ready[k]) { /* the clock: once to each */
                    int had = 0;
                    for (int j = 0; j < k; j++) had |= s_ready[j] && s_to[j] == s_to[k];
                    if (!had) (void)ag_dev_write(s_cord[k], e, 4);
                }
            }
            ag_mutex_unlock(s_wirelock);
            n = left;
        }
        ag_delay(1);
    }
}
static void who_plays(void)
{
    ag_handle_t h = -1;
    s_nwho = 0;
    for (int t = 0; t < DW_TRACKS && h < 0; t++) h = s_cord[t];
    const int own = h < 0;
    if (own && (h = ag_dev_open("/dev/midiout")) < 0) { s_nocord = 1; return; }
    const int32_t n = ag_dev_ioctl(h, AG_IOC_MIDIOUT_LIST, s_who, sizeof s_who);
    s_nwho = n > 0 ? (int)n : 0;
    if (own) (void)ag_dev_close(h);
}
static int alike(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) { if (a[i] != b[i]) return 0; if (!a[i]) break; } return 1; }
/* A cord for every MIDI track, to whom it names.  Programs come and go. */
static void cords(void)
{
    int any = 0;
    for (int t = 0; t < DW_TRACKS; t++) any |= (t < s_s->ntr && s_s->tr[t].kind == DK_MIDI) || s_cord[t] >= 0;
    if (!any || s_nocord) { s_leads = 0; return; }
    who_plays();
    for (int t = 0; t < DW_TRACKS; t++) {
        const int want = t < s_s->ntr && s_s->tr[t].kind == DK_MIDI;
        if (!want) {
            if (s_cord[t] < 0) continue;
            (void)ag_mutex_lock(s_wirelock, 1000);
            s_ready[t] = 0; (void)ag_dev_close(s_cord[t]); s_cord[t] = -1;
            ag_mutex_unlock(s_wirelock);
            continue;
        }
        if (s_cord[t] < 0) { s_cord[t] = ag_dev_open("/dev/midiout"); s_to[t] = ~0u; if (s_cord[t] < 0) continue; }
        uint32_t    id = AG_MIDIOUT_ALL;
        const char *name = s_s->tr[t].out;
        int         found = !name[0] || s_all;
        for (int i = 0; i < s_nwho && !found; i++) if (alike(s_who[i].name, name, (int)sizeof s_s->tr[t].out - 1)) { id = s_who[i].id; found = 1; }
        if (!found) {
            /* a silent track says why, once a start of the song */
            static int told;
            if (!s_d->playing) told = 0;
            else if (!(told >> t & 1) && s_d->t[t].clip != DW_NONE) {
                char a[64], b[64];
                told |= 1 << t;
                snprintf(a, sizeof a, "%s не запущен", name); snprintf(b, sizeof b, "%s is not running", name);
                qui_say(s_ui, a, b);
            }
            s_ready[t] = 0; s_to[t] = ~0u;
            continue;
        }
        if (id == s_to[t] && s_ready[t]) { if (!s_knows[t] && s_mixed && !(id & AG_MIDIOUT_OUTSIDE) && s_asked[t] < 40) { s_asked[t]++; ag_mixpos_ask(s_cord[t]); } continue; }
        if (ag_dev_ioctl(s_cord[t], AG_IOC_MIDIOUT_TO, &id, sizeof id) < 0) { s_ready[t] = 0; continue; }
        s_to[t] = id; s_knows[t] = 0; s_asked[t] = 0; s_ready[t] = 1;
        (void)dw_send(s_d, 0, DC_TELL, t, 0, 0); /* it does not know the sound and the volume yet */
    }
    int leads = 0;
    for (int t = 0; t < DW_TRACKS; t++) leads |= s_ready[t] && s_knows[t];
    s_leads = leads && s_d->playing;
}
static void keyboards(int on) /* mine alone while I am in front: I pass them on */
{
    static ag_handle_t h = -1;
    uint32_t           v = 1;
    if (on && h < 0) { h = ag_dev_open("/dev/midiout"); if (h >= 0) (void)ag_dev_ioctl(h, AG_IOC_MIDIOUT_KEYS, &v, sizeof v); }
    if (!on && h >= 0) { (void)ag_dev_close(h); h = -1; }
}

/* ---- files, small things -------------------------------------------------- */

static int low(int c) { return c >= 'A' && c <= 'Z' ? c | 32 : c; }
static int same(const char *a, const char *b) { for (; *a && *b; a++, b++) if (low(*a) != low(*b)) return 0; return *a == *b; }
static int ends(const char *a, const char *e) { const size_t n = strlen(a), k = strlen(e); return n > k && same(a + n - k, e); }
static void join(char *to, const char *a, const char *b, const char *c) /* to[AG_PATH_MAX] */
{
    const char *const p[3] = { a, b, c };
    size_t            n = 0;
    for (int i = 0; i < 3; i++) for (const char *q = p[i]; *q && n + 1 < AG_PATH_MAX; q++) to[n++] = *q;
    to[n] = 0;
}
static const char *const k_dir[2] = { "A:\\QUILT\\", "C:\\QUILT\\" };
static volatile int s_refusal; /* what the card said the last time it gave nothing */
static int32_t from_file(void *arg, uint32_t at, void *to, int32_t n)
{
    const ag_handle_t h = *(ag_handle_t *)arg;
    const int32_t p = (int32_t)ag_seek(h, at, AG_SEEK_SET);
    if (p < 0) { s_refusal = p; return 0; }
    const int32_t k = ag_read(h, to, (size_t)n);
    if (k <= 0) s_refusal = k;
    return k < 0 ? 0 : k;
}
typedef struct { ag_handle_t h; int n, bad; uint32_t all; uint8_t b[1024]; } sink;
static void flush(sink *k) { if (k->n && !k->bad && ag_write(k->h, k->b, (size_t)k->n) != k->n) k->bad = 1; k->n = 0; }
static int to_file(void *arg, const void *b, int n)
{
    sink *k = arg;
    for (const uint8_t *p = b; n > 0; n--) { k->b[k->n++] = *p++; k->all++; if (k->n == (int)sizeof k->b) flush(k); }
    return !k->bad;
}
static uint32_t size_of(const char *path) { ag_stat_t st; return ag_stat(path, &st) == AG_OK ? (uint32_t)st.size : 0; }

/* ---- what the card's thread does ------------------------------------------- */

static struct { ag_handle_t h; dw_wav w; char path[DW_PATH]; uint32_t used; } s_f[DW_FILES];
static dw_head      s_head[HEADS];
static dw_stream   *s_st[DW_TRACKS]; /* two for each audio track */
static volatile int s_filesgen;      /* raised when the song has changed */
static uint8_t     *s_tmp;
static uint32_t     s_use;
static volatile uint32_t s_slowest; /* one reading of the card, us */
static volatile uint32_t s_refused; /* readings the card gave nothing for */

static int file_open(int i)
{
    if (s_f[i].h >= 0) { s_f[i].used = ++s_use; return 1; }
    int n = 0, old = -1;
    for (int k = 0; k < DW_FILES; k++) if (s_f[k].h >= 0) { n++; if (old < 0 || s_f[k].used < s_f[old].used) old = k; }
    if (n >= OPEN) { (void)ag_close(s_f[old].h); s_f[old].h = -1; }
    s_f[i].h = ag_open(s_f[i].path, AG_O_RDONLY);
    s_f[i].used = ++s_use;
    if (s_f[i].h < 0) { s_refused++; s_refusal = (int)s_f[i].h; }
    return s_f[i].h >= 0;
}
static int32_t file_read(int i, uint32_t from, int16_t *to, int32_t n, int sides)
{
    if (!file_open(i)) return 0;
    const dw_src    f = { from_file, &s_f[i].h };
    const ag_time_t t = ag_micros();
    const int32_t   k = dw_wav_read(&s_f[i].w, &f, from, to, n, sides, s_tmp, TMP);
    const uint32_t  us = (uint32_t)(ag_micros() - t);
    if (us > s_slowest) s_slowest = us;
    /* A file that has failed once fails ever after, the card being well again or not: opened anew. */
    if (k <= 0 && from < s_f[i].w.frames) { s_refused++; (void)ag_close(s_f[i].h); s_f[i].h = -1; }
    return k;
}
static void head_free(int i) /* when nobody plays it any more */
{
    s_head[i].ok = 0;
    for (int k = 0; s_live && k < 1000; k++) {
        int busy = 0;
        for (int t = 0; t < DW_TRACKS; t++) for (int p = 0; p < 2; p++) busy |= s_d->t[t].pl[p].on && s_d->t[t].pl[p].head == &s_head[i];
        if (!busy && k > 20) break; /* twenty: one that has just been looked up */
        ag_delay(1);
    }
    ag_free(s_head[i].d);
    s_head[i].d = NULL; s_head[i].n = 0;
}
/* The files the song names, and the beginning of every piece of them that it
 * plays: a card needs a moment, a beat does not wait. */
static void files_look(void)
{
    static struct { uint32_t from; uint8_t file; } want[HEADS];
    int n = 0;
    for (int i = 0; i < DW_FILES; i++) {
        char p[DW_PATH];
        lock(NULL, 1); memcpy(p, s_s->file[i], sizeof p); lock(NULL, 0);
        if (!strcmp(p, s_f[i].path)) continue;
        s_d->fstep[i] = 0;
        for (int k = 0; k < HEADS; k++) if (s_head[k].d && s_head[k].file == i) head_free(k);
        if (s_f[i].h >= 0) { (void)ag_close(s_f[i].h); s_f[i].h = -1; }
        memcpy(s_f[i].path, p, sizeof p);
        if (!p[0] || !file_open(i)) continue;
        const dw_src f = { from_file, &s_f[i].h };
        if (!dw_wav_open(&s_f[i].w, &f) || !s_f[i].w.rate) continue;
        s_d->fend[i] = s_f[i].w.frames; s_d->fch[i] = s_f[i].w.ch > 1 ? 2 : 1;
        FENCE();
        s_d->fstep[i] = (uint32_t)(((uint64_t)s_f[i].w.rate << 16) / s_rate);
    }
    lock(NULL, 1);
    for (int k = 0; k < s_s->nsc; k++) for (int t = 0; t < s_s->ntr; t++) if (s_s->tr[t].kind == DK_AUDIO) {
        const int      sc = (s_d->scene + k) % s_s->nsc, c = s_s->cell[sc][t]; /* what is to be heard soonest comes first */
        const dw_clip *q = c < DW_CLIPS ? &s_s->clip[c] : NULL;
        for (int i = 0; q && i < q->nreg && n < HEADS; i++) {
            int had = !s_d->fstep[q->reg[i].file & (DW_FILES - 1)];
            for (int j = 0; j < n; j++) had |= want[j].file == q->reg[i].file && want[j].from == q->reg[i].from;
            if (!had) { want[n].file = q->reg[i].file; want[n++].from = q->reg[i].from; }
        }
    }
    lock(NULL, 0);
    uint8_t wanted[HEADS] = { 0 };
    for (int j = 0; j < n; j++) for (int i = 0; i < HEADS; i++) if (s_head[i].ok && s_head[i].file == want[j].file && s_head[i].from == want[j].from) { wanted[i] = 1; want[j].file = 255; }
    for (int j = 0; j < n; j++) if (want[j].file != 255) {
        int i = 0;
        while (i < HEADS && wanted[i]) i++;
        if (i == HEADS) break;
        if (s_head[i].d) head_free(i);
        const int f = want[j].file, ch = s_d->fch[f];
        s_head[i].d = ag_malloc((size_t)DW_HEAD * (size_t)ch * 2);
        if (!s_head[i].d) break; /* these begin when the card has answered, and it is counted */
        s_head[i].file = (uint8_t)f; s_head[i].from = want[j].from;
        uint32_t k = 0;
        while (k < DW_HEAD) { const int32_t g = file_read(f, want[j].from + k, s_head[i].d + k * (uint32_t)ch, (int32_t)(DW_HEAD - k > 2048 ? 2048 : DW_HEAD - k), ch); if (g <= 0) break; k += (uint32_t)g; }
        s_head[i].n = k;
        FENCE();
        s_head[i].ok = k > 1;
        wanted[i] = 1;
    }
}
static int streams_turn(void) /* one reading for each that wants one */
{
    int did = 0;
    for (int t = 0; t < DW_TRACKS; t++) for (int k = 0; k < 2 && s_st[t]; k++) {
        uint32_t file, from, n;
        int16_t *to;
        if (!dw_stream_wants(&s_st[t][k], &file, &from, &n, &to)) continue;
        if (file >= DW_FILES || !s_d->fstep[file] || from >= s_d->fend[file]) continue;
        const int32_t g = file_read((int)file, from, to, (int32_t)n, 2);
        if (g > 0) { dw_stream_got(&s_st[t][k], (uint32_t)g); did = 1; }
    }
    return did;
}
static void input_write(int all)
{
    while (s_in.h >= 0 && s_in.wr - s_in.rd >= (all ? 1u : 4096u)) {
        const uint32_t at = s_in.rd % INRING, n = s_in.wr - s_in.rd, k = n < INRING - at ? n : INRING - at, w = k > 4096 ? 4096 : k;
        if (ag_write(s_in.h, s_in.ring + at, w * 2) != (int32_t)(w * 2)) { s_in.bad = 1; s_in.on = 0; }
        FENCE();
        s_in.rd += w;
    }
}
static void disk_thread(void *arg)
{
    int seen = -1, scene = 0;
    (void)arg;
    while (s_run) {
        s_diskheld = s_hold;
        if (s_diskheld) { ag_delay(2); continue; }
        if (seen != s_filesgen || scene != s_d->scene) { seen = s_filesgen; scene = s_d->scene; files_look(); }
        const int did = streams_turn();
        input_write(0);
        if (!did) ag_delay(4);
    }
    s_diskheld = 1;
}

/* ---- instruments ------------------------------------------------------------ */

typedef struct { dw_inst in; int16_t *mem[DW_ZONES]; int n; } own_inst;
static struct { dw_inst *in; int16_t *mem; } s_fac[DW_FACTORY];
static own_inst *s_own[DW_TRACKS];
static char      s_inst[DW_TRACKS][DW_PATH]; /* what each track has now */

static void inst_free(own_inst *o, int t)
{
    if (!o) return;
    for (int k = 0; s_live && k < 1500; k++) { /* until its last note is over */
        int busy = 0;
        for (int i = 0; i < DW_VOICES; i++) busy |= s_d->v[i].on && s_d->v[i].tr == t && s_d->v[i].zn >= o->in.z && s_d->v[i].zn < o->in.z + DW_ZONES;
        if (!busy && k > 15) break;
        if (k == 300) (void)dw_send(s_d, 0, DC_CUT, 0, 0, 0);
        ag_delay(1);
    }
    for (int i = 0; i < o->n; i++) ag_free(o->mem[i]);
    ag_free(o);
}
static struct { own_inst *o; char dir[AG_PATH_MAX]; char name[DW_ZONES][DW_PATH * 2]; int of[DW_ZONES]; uint32_t frames[DW_ZONES], rate[DW_ZONES]; int bad, big; } *s_build;
static int sample(const char *path, uint32_t *frames, uint32_t *rate) /* into memory, one side; its number */
{
    own_inst *o = s_build->o;
    for (int i = 0; i < o->n; i++) if (!strcmp(s_build->name[i], path)) { *frames = s_build->frames[i]; *rate = s_build->rate[i]; return i; }
    ag_handle_t h = ag_open(path, AG_O_RDONLY);
    if (h < 0) return -1;
    const dw_src f = { from_file, &h };
    dw_wav       w;
    int          r = -1;
    if (dw_wav_open(&w, &f) && w.frames > 1 && o->n < DW_ZONES) {
        int16_t *m = ag_malloc((size_t)w.frames * 2);
        if (!m) s_build->big = 1;
        else {
            uint32_t k = 0;
            static uint8_t tmp[2048];
            while (k < w.frames) { const int32_t g = dw_wav_read(&w, &f, k, m + k, (int32_t)(w.frames - k > 1024 ? 1024 : w.frames - k), 1, tmp, sizeof tmp); if (g <= 0) break; k += (uint32_t)g; }
            r = o->n++;
            o->mem[r] = m; s_build->frames[r] = *frames = k; s_build->rate[r] = *rate = w.rate;
            ag_strlcpy(s_build->name[r], path, sizeof s_build->name[r]);
        }
    }
    (void)ag_close(h);
    return r;
}
static float pow2_12(float x) /* 2 to the x / 12; no division, no libm */
{
    float r = 1;
    while (x >= 12) { r *= 2; x -= 12; }
    while (x < 0) { r *= .5f; x += 12; }
    while (x >= 1) { r *= 1.0594631f; x -= 1; }
    return r * (1 + x * (.0577623f + x * .0016682f));
}
static void one_region(void *arg, const dw_sfz *z)
{
    dw_inst *in = &s_build->o->in;
    (void)arg;
    if (in->n >= DW_ZONES || !z->sample[0]) return;
    uint32_t frames = 0, rate = 1;
    join(s_new, s_build->dir, z->sample, "");
    const int m = sample(s_new, &frames, &rate);
    if (m < 0) { s_build->bad++; return; }
    dw_zone *o = &in->z[in->n];
    memset(o, 0, sizeof *o);
    const uint32_t off = z->offset > 0 && (uint32_t)z->offset < frames ? (uint32_t)z->offset : 0, end = z->end > 0 && (uint32_t)z->end < frames ? (uint32_t)z->end + 1 : frames;
    o->d = s_build->o->mem[m] + off; o->n = end > off ? end - off : 0;
    if (z->loop && z->l1 > z->l0 && (uint32_t)z->l1 < end && (uint32_t)z->l0 >= off) { o->flags |= DZ_LOOP; o->l0 = (uint32_t)z->l0 - off; o->l1 = (uint32_t)z->l1 + 1 - off; }
    if (z->once) o->flags |= DZ_ONCE;
    o->ratio = (float)rate * s_d->per * pow2_12((float)z->transpose + (float)z->tune * .01f);
    o->gain = pow2_12(z->volume * 1.9931569f); /* six decibels are an octave of loudness */
    o->pan = z->pan * .01f;
    o->lo = (uint8_t)(z->lo & 127); o->hi = (uint8_t)(z->hi & 127); o->vlo = (uint8_t)(z->vlo & 127); o->vhi = (uint8_t)(z->vhi & 127); o->root = (uint8_t)(z->root & 127);
    o->group = (uint8_t)z->group; o->off_by = (uint8_t)z->off_by;
    o->rel = z->release > 0 ? (uint16_t)(z->release > 60 ? 60000 : z->release * 1000) : 0;
    if (o->n > 1) in->n++;
}
static own_inst *inst_read(const char *path)
{
    own_inst *o = ag_malloc(sizeof *o);
    s_build = ag_malloc(sizeof *s_build);
    if (!o || !s_build) { ag_free(o); ag_free(s_build); s_build = NULL; qui_say(s_ui, "не хватает памяти", "out of memory"); return NULL; }
    memset(o, 0, sizeof *o); memset(s_build, 0, sizeof *s_build);
    s_build->o = o;
    if (ends(path, ".wav")) {
        dw_sfz z = { .lo = 0, .hi = 127, .vlo = 0, .vhi = 127, .root = 60 };
        ag_strlcpy(z.sample, path, sizeof z.sample);
        one_region(NULL, &z);
    } else {
        ag_strlcpy(s_build->dir, path, sizeof s_build->dir);
        size_t n = strlen(s_build->dir);
        while (n && s_build->dir[n - 1] != '\\' && s_build->dir[n - 1] != '/') n--;
        s_build->dir[n] = 0;
        ag_handle_t  h = ag_open(path, AG_O_RDONLY);
        const dw_src f = { from_file, &h };
        if (h >= 0) { (void)dw_sfz_read(&f, one_region, NULL); (void)ag_close(h); }
    }
    const int bad = s_build->bad, big = s_build->big;
    ag_free(s_build); s_build = NULL;
    if (big) qui_say(s_ui, "инструмент не помещается", "the instrument does not fit");
    else if (bad) qui_say(s_ui, "не все записи нашлись", "some recordings are missing");
    if (!o->in.n) { inst_free(o, DW_TRACKS); return NULL; }
    return o;
}
/* What the tracks name, into the engine.  1: something was done. */
static int instruments(void)
{
    for (int t = 0; t < DW_TRACKS; t++) {
        const char *want = t < s_s->ntr && s_s->tr[t].kind == DK_PCM ? s_s->tr[t].inst : "";
        if (!strcmp(want, s_inst[t])) continue;
        own_inst *old = s_own[t], *o = NULL;
        const dw_inst *in = NULL;
        ag_strlcpy(s_inst[t], want, sizeof s_inst[t]);
        s_d->t[t].inst = NULL; s_own[t] = NULL;
        inst_free(old, t);
        if (want[0] == '*') {
            const int w = want[1] >= '0' && want[1] < '0' + DW_FACTORY ? want[1] - '0' : 0;
            if (!s_fac[w].in) {
                s_fac[w].in = ag_malloc(sizeof(dw_inst));
                s_fac[w].mem = ag_malloc((size_t)dw_factory_frames(w) * 2);
                if (s_fac[w].in && s_fac[w].mem) dw_factory_make(w, s_fac[w].in, s_fac[w].mem, s_rate);
                else { ag_free(s_fac[w].in); ag_free(s_fac[w].mem); s_fac[w].in = NULL; s_fac[w].mem = NULL; qui_say(s_ui, "не хватает памяти", "out of memory"); }
            }
            in = s_fac[w].in;
        } else if (want[0] && (o = inst_read(want)) != NULL) { in = &o->in; s_own[t] = o; }
        FENCE();
        s_d->t[t].inst = in;
        return 1;
    }
    return 0;
}
/* A place to read ahead into, for the tracks that play audio. */
static void streams(void)
{
    for (int t = 0; t < s_s->ntr; t++) if (s_s->tr[t].kind == DK_AUDIO && !s_st[t]) {
        dw_stream *q = ag_malloc_caps(sizeof(dw_stream) * 2, AG_MEM_FAST);
        int16_t   *r = ag_malloc(RING * 4 * 2);
        if (!q) q = ag_malloc(sizeof(dw_stream) * 2);
        if (!q || !r) { ag_free(q); ag_free(r); qui_say(s_ui, "не хватает памяти", "out of memory"); return; }
        memset(q, 0, sizeof(dw_stream) * 2);
        for (int k = 0; k < 2; k++) { q[k].ring = r + k * RING * 2; q[k].cap = RING; }
        FENCE();
        s_st[t] = q;
        s_d->t[t].st[0] = &q[0]; s_d->t[t].st[1] = &q[1];
    }
}

/* ---- songs in files ----------------------------------------------------------- */


/* Under another name first: a board is switched off when it is, and then there
 * is the old one or the new one, never half.  1 written, 0 not, -1 no room. */
static int song_write(const char *path)
{
    static sink k;
    ag_fsinfo_t v;
    const int   flash = low(path[0]) == 'c';
    if (strlen(path) + 1 >= sizeof s_new) return 0;
    if (flash && ag_mountinfo("/sys", &v) == AG_OK && v.free < 64 * 1024 + C_LEAVE) return -1;
    ag_strlcpy(s_new, path, sizeof s_new);
    s_new[strlen(s_new) - 1] = '~';
    memset(&k, 0, sizeof k);
    k.h = ag_open(s_new, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (k.h < 0) return 0;
    const dw_sink to = { to_file, &k };
    int           ok = dw_song_write(s_s, &to);
    flush(&k);
    if (k.bad) ok = 0;
    if (ag_close(k.h) != AG_OK) ok = 0;
    if (ok) { (void)ag_unlink(path); if (ag_rename(s_new, path) == AG_OK) return 1; }
    (void)ag_unlink(s_new);
    return 0;
}
static void taken(void) /* the song is another one: the engine is held */
{
    dw_forget(s_d);
    s_d->click = 0;
    s_filesgen++;
}
static uint32_t sum_of(const char *path) /* FNV of a whole file; 0 no such */
{
    static uint8_t b[1024];
    uint32_t       x = 2166136261u;
    int32_t        n;
    const ag_handle_t h = ag_open(path, AG_O_RDONLY);
    if (h < 0) return 0;
    while ((n = ag_read(h, b, sizeof b)) > 0) for (int32_t i = 0; i < n; i++) x = (x ^ b[i]) * 16777619u;
    (void)ag_close(h);
    return x ? x : 1;
}
/* The file this song was read from or written to, and what was in it then: that
 * one may be written over, another never - a new song is called NEW like the
 * one before it, and there may be another card in the slot by now. */
typedef struct { char path[AG_PATH_MAX], name[sizeof ((dw_song *)0)->name]; uint32_t sum; } own_file;
static own_file s_home;
static void own(const char *path) { ag_strlcpy(s_home.path, path, sizeof s_home.path); memcpy(s_home.name, s_s->name, sizeof s_home.name); s_home.sum = sum_of(path); }
static void put_song(const dw_song *from) { s_home.path[0] = 0; hold(1); lock(NULL, 1); memcpy(s_s, from, sizeof *s_s); taken(); lock(NULL, 0); hold(0); }
static int song_read(const char *path) /* 1 read, 0 no such or not ours, -1 spoiled */
{
    dw_song    *n = ag_malloc(sizeof *n);
    int         r = 0;
    ag_handle_t h = ag_open(path, AG_O_RDONLY);
    if (h < 0) { /* the switch was turned between two names */
        ag_strlcpy(s_new, path, sizeof s_new);
        s_new[strlen(s_new) - 1] = '~';
        if (ag_rename(s_new, path) == AG_OK) h = ag_open(path, AG_O_RDONLY);
    }
    const dw_src f = { from_file, &h };
    if (n && h >= 0) { r = dw_song_read(n, &f); if (r > 0) put_song(n); }
    else if (h >= 0) qui_say(s_ui, "не хватает памяти", "out of memory");
    if (h >= 0) (void)ag_close(h);
    ag_free(n);
    return r;
}
static void air(void) /* the recording that the first example plays, if it is not on the card yet */
{
    static int16_t b[512];
    if (size_of(DW_DEMO_WAV) > 1000) return;
    (void)ag_mkdir("A:\\QUILT");
    const ag_handle_t h = ag_open(DW_DEMO_WAV, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) return; /* no card: the track is silent, and says so */
    uint8_t  w[44];
    uint32_t n = 0, k;
    int      ok = ag_write(h, w, 44) == 44;
    while (ok && (k = dw_demo_wav(b, n, 512)) > 0) { ok = ag_write(h, b, k * 2) == (int32_t)(k * 2); n += k; }
    dw_wav_head(w, n, 22050, 1);
    ok = ok && ag_seek(h, 0, AG_SEEK_SET) >= 0 && ag_write(h, w, 44) == 44;
    if (ag_close(h) != AG_OK || !ok) (void)ag_unlink(DW_DEMO_WAV);
}
static void demo(int i)
{
    dw_song *n = ag_malloc(sizeof *n);
    if (!n) { qui_say(s_ui, "не хватает памяти", "out of memory"); return; }
    air();
    dw_demo(n, i);
    for (int t = 0; t < n->ntr && s_ui && s_ui->en; t++) if (n->tr[t].preset < dw_npresets) ag_strlcpy(n->tr[t].name, dw_presets[n->tr[t].preset].en, DW_NAME);
    put_song(n);
    ag_free(n);
   
}
static void plain_name(char *to) /* the song's name as a file may be called: eight letters */
{
    size_t n = 0;
    for (const char *p = s_s->name; *p && n < 8; p++) if (!n && *p == '_') continue; /* those are the program's own */ else if ((*p >= '0' && *p <= '9') || (low(*p) >= 'a' && low(*p) <= 'z') || *p == '-' || *p == '_') to[n++] = (char)(low(*p) == *p && *p >= 'a' ? *p - 32 : *p); else if (*p == ' ' && n) to[n++] = '_';
    if (!n) to[n++] = 'S';
    to[n] = 0;
}
static int quiet_now(void) { return !s_d->playing && !s_d->sounding; }
/* A name that no file has: NEW, NEW2, NEW3.  0 when there is none. */
static int free_name(char *to, const char *dir, const char *ext)
{
    char n[12], x[20];
    plain_name(n);
    for (int i = 1; i < 1000; i++) {
        ag_stat_t st;
        n[i < 2 ? 8 : i < 10 ? 7 : i < 100 ? 6 : 5] = 0; /* no "%.*s": this snprintf has none */
        if (i < 2) snprintf(x, sizeof x, "%s%s", n, ext); else snprintf(x, sizeof x, "%s%d%s", n, i, ext);
        join(to, dir, x, "");
        const ag_err_t e = ag_stat(to, &st);
        if (e == -AG_ENOENT) return 1;
        if (e != AG_OK) return 0; /* not known, so not free */
    }
    return 0;
}
static void show_path(const char *ru, const char *en, const char *path)
{
    char a[64], b[64];
    snprintf(a, sizeof a, "%s %s", ru, path); snprintf(b, sizeof b, "%s %s", en, path);
    qui_say(s_ui, a, b);
}
/* The song as it was left, and beside it whose it is: the second is believed
 * only when it was written about this very first. */
static const char *s_last = "A:\\QUILT\\_LAST.QLT", *s_lastown = "A:\\QUILT\\_LAST.OWN";
static struct { uint32_t magic, last; own_file own; } s_note;
static void last_write(void)
{
    (void)ag_mkdir("A:\\QUILT");
    if (song_write(s_last) <= 0) return;
    memset(&s_note, 0, sizeof s_note);
    s_note.magic = 0x314e574f; s_note.last = sum_of(s_last); s_note.own = s_home;
    const ag_handle_t h = ag_open(s_lastown, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) return;
    (void)ag_write(h, &s_note, sizeof s_note);
    (void)ag_close(h);
}
static int save(void)
{
    int r = 0;
    /* over its own file while the song keeps its name; a new name is a new file */
    if (s_home.path[0] && !strcmp(s_home.name, s_s->name) && sum_of(s_home.path) == s_home.sum && (low(s_home.path[0]) != 'c' || quiet_now())) {
        ag_strlcpy(s_path, s_home.path, sizeof s_path);
        r = song_write(s_path);
    }
    for (int i = 0; i < 2 && r <= 0; i++) {
        /* flash cannot be written without holding both cores up */
        if (i && !quiet_now()) { qui_say(s_ui, "карты нет; на C: - когда тихо", "no card; to C: only in silence"); return 0; }
        ag_strlcpy(s_path, k_dir[i], sizeof s_path);
        s_path[strlen(s_path) - 1] = 0;
        (void)ag_mkdir(s_path);
        r = free_name(s_path, k_dir[i], ".QLT") ? song_write(s_path) : 0;
    }
    if (r > 0) { s_ui->kept = s_ui->rev; own(s_path); show_path("сохранено:", "saved:", s_path); last_write(); /* whose it is has changed */ }
    else if (r < 0) qui_say(s_ui, "нет места", "no room");
    else qui_say(s_ui, "не удалось сохранить", "could not save");
    return r > 0;
}
static int last_read(int *unsaved)
{
    if (song_read(s_last) <= 0) return 0;
    const uint32_t    sum = sum_of(s_last);
    const ag_handle_t h = ag_open(s_lastown, AG_O_RDONLY);
    if (h >= 0) {
        if (ag_read(h, &s_note, sizeof s_note) == (int32_t)sizeof s_note && s_note.magic == 0x314e574f && s_note.last == sum) { s_home = s_note.own; s_home.path[sizeof s_home.path - 1] = 0; s_home.name[sizeof s_home.name - 1] = 0; }
        (void)ag_close(h);
    }
    *unsaved = !s_home.path[0] || s_home.sum != sum;
    return 1;
}

/* names with one of those endings, whole paths, in order */
static void scan(const char *const *dirs, int nd, const char *e1, const char *e2)
{
    static ag_dirent_t e;
    qui *u = s_ui;
    u->nfile = 0;
    for (int d = 0; d < nd; d++) {
        char p[DW_PATH];
        ag_strlcpy(p, dirs[d], sizeof p);
        if (strlen(p) > 3) p[strlen(p) - 1] = 0;
        const ag_handle_t h = ag_opendir(p);
        if (h < 0) continue;
        const int first = u->nfile;
        while (u->nfile < Q_FILES && ag_readdir(h, &e) == AG_OK && e.name[0]) {
            if ((!ends(e.name, e1) && !(e2 && ends(e.name, e2))) || strlen(dirs[d]) + strlen(e.name) >= DW_PATH || e.name[0] == '_') continue;
            join(s_path, dirs[d], e.name, "");
            int at = u->nfile++;
            while (at > first && strcmp(u->file[at - 1], s_path) > 0) { memcpy(u->file[at], u->file[at - 1], DW_PATH); at--; }
            ag_strlcpy(u->file[at], s_path, DW_PATH);
        }
        (void)ag_closedir(h);
    }
}

/* ---- the song into a WAV ---------------------------------------------------------- */

static int streams_ready(void) /* faster than time, so the card is waited for */
{
    for (int t = 0; t < DW_TRACKS; t++) for (int p = 0; p < 2; p++) {
        const dw_player *q = &s_d->t[t].pl[p];
        const dw_stream *x = s_d->t[t].st[p];
        if (!q->on || !x || !x->gen) continue;
        const uint32_t step = s_d->fstep[q->file & (DW_FILES - 1)], end = s_d->fend[q->file & (DW_FILES - 1)], far = q->pos + (DW_CHUNK * 2 * step >> 16) + 4;
        if (q->head && far < q->head->from + q->head->n) continue;
        if (x->have != x->gen || (x->filled < far && x->filled < end)) return 0;
    }
    return 1;
}
static void turn(uint32_t wait);
static int mixdown(const char *path) /* 1 done, 0 not, -1 stopped by the person */
{
    static sink k;
    uint8_t     w[44];
    int         r = 1;
    uint32_t    bars = 0, frames = 0, tail = 0;
    uint64_t    busy = 0;
    const int   loop = s_s->loop;
    static char half[AG_PATH_MAX]; /* until it is whole: what was there stays when this is stopped */
    ag_strlcpy(half, path, sizeof half);
    half[strlen(half) - 1] = '~';
    memset(&k, 0, sizeof k);
    k.h = ag_open(half, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (k.h < 0) return 0;
    for (int i = 0; i < s_s->nsc; i++) if (!dw_scene_empty(s_s, i)) bars += (uint32_t)(dw_scene_len(s_s, i) * s_s->sc[i].rep);
    const uint32_t all = (uint32_t)((uint64_t)bars * 600 * s_rate / (DW_PPQ * (uint32_t)s_s->tempo)) + s_rate * 3;
    hold(1); /* the card's thread stands still as well: it is all done here */
    dw_forget(s_d);
    s_d->thin = 0; s_d->rmix = 1; s_d->limit = DW_VOICES - DW_SPARE; /* a file is made of all there is, however long it takes */
    s_s->loop = 0;
    memset(w, 0, sizeof w);
    (void)to_file(&k, w, 44);
    files_look();
    (void)dw_send(s_d, 0, DC_PLAY, 0, 1, 0);
    for (int n = 0; ; n++) {
        for (int i = 0; i < 400 && !streams_ready(); i++) if (!streams_turn()) break;
        const ag_time_t t = ag_micros();
        dw_render(s_d, s_pcm);
        busy += (uint64_t)(ag_micros() - t);
        dw_midi m;
        while (dw_midi_get(s_d, &m)) { }
        while (streams_turn()) { }
        if (!to_file(&k, s_pcm, sizeof s_pcm)) { r = 0; break; }
        frames += DW_CHUNK;
        if (!s_d->playing && n > 2 && ++tail > s_rate * 3 / DW_CHUNK) break;
        if (!(n & 31)) {
            ag_heartbeat();
            s_ui->busy = 1 + (int)((uint64_t)frames * 98 / (all ? all : 1));
            if (s_ui->busy > 99) s_ui->busy = 99;
            if (s_screen) turn(0);
            if (s_ui->wish || s_quit || s_ui->f[0].on) { s_ui->wish = QW_NONE; r = -1; break; }
        }
    }
    flush(&k);
    if (k.bad) r = 0;
    dw_wav_head(w, frames, s_rate, 2);
    if (ag_seek(k.h, 0, AG_SEEK_SET) < 0 || ag_write(k.h, w, 44) != 44) r = 0;
    if (ag_close(k.h) != AG_OK) r = 0;
    if (r > 0) { (void)ag_unlink(path); if (ag_rename(half, path) != AG_OK) r = 0; }
    if (r <= 0) (void)ag_unlink(half);
    s_s->loop = (uint8_t)loop;
    s_ui->busy = 0;
    const uint32_t starved = s_d->starved;
    dw_forget(s_d); s_d->starved = 0;
    hold(0);
    if (r > 0) ag_printf("quilt: %s, %u s, %u%% of real time on one core, %u frames missing\n", path, (unsigned)(frames / s_rate), (unsigned)(busy * 100 / ((uint64_t)frames * 1000000 / s_rate)), (unsigned)starved);
    return r;
}

/* ---- from an input --------------------------------------------------------------------- */

static void input_stop(void)
{
    if (s_in.h < 0) return;
    s_in.on = 0;
    s_d->rec = 0;
    for (int i = 0; i < 200 && s_in.wr != s_in.rd; i++) { if (s_in.wr - s_in.rd < 4096) break; ag_delay(5); }
    ag_delay(20);
    const ag_handle_t h = s_in.h;
    input_write(1);
    const uint32_t frames = s_in.wr;
    s_in.h = -1;
    uint8_t w[44];
    dw_wav_head(w, frames, s_rate, 1);
    int ok = !s_in.bad && ag_seek(h, 0, AG_SEEK_SET) >= 0 && ag_write(h, w, 44) == 44;
    if (ag_close(h) != AG_OK || frames < s_rate / 10) ok = 0;
    if (!ok) { (void)ag_unlink(s_in.path); qui_say(s_ui, "записать не удалось", "nothing was recorded"); return; }
    const int c = s_s->cell[s_in.sc][s_in.tr];
    if (c < DW_CLIPS && s_s->clip[c].nreg < DW_REGS) {
        dw_clip *q = &s_s->clip[c];
        dw_mark(s_un, s_s, c);
        lock(NULL, 1);
        const int f = dw_file_of(s_s, s_in.path);
        int       i = q->nreg;
        while (i > 0 && q->reg[i - 1].at > s_in.at) { q->reg[i] = q->reg[i - 1]; i--; }
        /* what was heard while playing lay in the output for a while */
        if (f >= 0) { q->reg[i] = (dw_region){ (uint16_t)s_in.at, 0, (uint32_t)(s_ahead + 1) * DW_CHUNK, (uint8_t)f, 100, 0, 0 }; q->nreg++; }
        lock(NULL, 0);
        s_ui->rev++;
        qui_say(s_ui, "записано", "recorded");
    }
}
static void input_start(void)
{
    if (s_in.h >= 0) { input_stop(); return; }
    int16_t probe[2];
    if (!same(s_out.path, "/dev/pcm0") || ag_pcm_read(&s_out, probe, 1) < 0) { qui_say(s_ui, "здесь нет входа (см. pcm0)", "no input here (see pcm0)"); return; }
    if (!s_in.ring) s_in.ring = ag_malloc(INRING * 2);
    if (!s_in.ring) { qui_say(s_ui, "не хватает памяти", "out of memory"); return; }
    for (int i = 1; i < 1000; i++) { snprintf(s_in.path, sizeof s_in.path, "A:\\QUILT\\REC%03d.WAV", i); if (!size_of(s_in.path)) break; }
    (void)ag_mkdir("A:\\QUILT");
    s_in.h = ag_open(s_in.path, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    uint8_t w[44] = { 0 };
    if (s_in.h < 0 || ag_write(s_in.h, w, 44) != 44) { if (s_in.h >= 0) (void)ag_close(s_in.h); s_in.h = -1; qui_say(s_ui, "нужна карта", "a card is needed"); return; }
    s_in.wr = s_in.rd = 0; s_in.bad = 0; s_in.tr = s_ui->tr; s_in.sc = s_d->playing ? s_d->scene : s_ui->sc;
    const int c = s_s->cell[s_in.sc][s_in.tr], len = c < DW_CLIPS ? s_s->clip[c].len : 1;
    s_in.at = s_d->playing ? ((int)s_d->tick - (int)s_d->t[s_in.tr].base) % len : 0;
    if (s_in.at < 0) s_in.at = 0;
    if (!s_d->playing) (void)dw_send(s_d, 0, DC_PLAY, s_in.sc, 0, 0);
    s_in.on = 1;
    s_d->rec = 1; /* the lamp */
}

/* ---- what the screen asks for ------------------------------------------------------------ */

static void add_wav(const char *path)
{
    const int c = s_s->cell[s_ui->sc][s_ui->tr];
    if (c >= DW_CLIPS) return;
    dw_clip *q = &s_s->clip[c];
    if (q->nreg >= DW_REGS) { qui_say(s_ui, "в клипе уже восемь кусков", "the clip has eight pieces already"); return; }
    dw_mark(s_un, s_s, c);
    int at = 0;
    if (q->nreg) { const dw_region *l = &q->reg[q->nreg - 1]; at = l->at + (l->len ? l->len : dw_bar(s_s)); }
    if (at >= q->len) at = q->nreg ? q->reg[q->nreg - 1].at + DW_PPQ : 0;
    if (at >= q->len) { qui_say(s_ui, "нет места: сделай клип длиннее", "no place: make the clip longer"); return; }
    lock(NULL, 1);
    const int f = dw_file_of(s_s, path);
    if (f >= 0) { q->reg[q->nreg] = (dw_region){ (uint16_t)at, 0, 0, (uint8_t)f, 100, 0, 0 }; s_ui->reg = q->nreg++; }
    lock(NULL, 0);
    s_ui->rev++;
}
static int mid_read(const char *path)
{
    dw_song     *q = ag_malloc(sizeof *q);
    ag_handle_t  h = ag_open(path, AG_O_RDONLY);
    const dw_src f = { from_file, &h };
    dw_smf_told  t;
    const int    ok = q && h >= 0 && dw_smf_read(q, &f, size_of(path), &t);
    if (ok) {
        char x[64], y[64];
        put_song(q); qui_opened(s_ui); s_ui->rev++;
        snprintf(x, sizeof x, t.lost ? "нот %d, не поместилось %d" : "нот %d", t.notes, t.lost); snprintf(y, sizeof y, t.lost ? "%d notes, %d did not fit" : "%d notes", t.notes, t.lost);
        qui_say(s_ui, x, y);
    }
    if (h >= 0) (void)ag_close(h);
    ag_free(q);
    return ok;
}
static void new_song(void) { dw_song *q = ag_malloc(sizeof *q); if (!q) return; dw_song_new(q); put_song(q); ag_free(q); qui_opened(s_ui); }
static void wishes(void)
{
    static const char *const songs[] = { "A:\\QUILT\\", "C:\\QUILT\\" }, *const mids[] = { "A:\\QUILT\\", "A:\\MIDI\\", "A:\\MID\\", "A:\\", "C:\\QUILT\\" },
        *const wavs[] = { "A:\\QUILT\\", "A:\\WAV\\", "A:\\WAVE\\", "A:\\SAMPLES\\", "A:\\" }, *const insts[] = { "A:\\QUILT\\", "A:\\SFZ\\", "A:\\WAV\\", "A:\\WAVE\\", "A:\\SAMPLES\\", "A:\\" };
    qui      *u = s_ui;
    const int w = u->wish, a = u->arg;
    u->wish = QW_NONE;
    switch (w) {
    case QW_LIST:
        if (a == QO_OPEN) scan(songs, 2, ".qlt", NULL);
        else if (a == QO_MID) scan(mids, 5, ".mid", ".midi");
        else if (a == QO_WAV) scan(wavs, 5, ".wav", NULL);
        else if (a == QO_INST) scan(insts, 6, ".sfz", ".wav");
        else { who_plays(); u->nout = 0; for (int i = 0; i < s_nwho && i < 8; i++) ag_strlcpy(u->out[u->nout++], s_who[i].name, sizeof u->out[0]); if (s_nocord) qui_say(u, "система без вывода MIDI", "this system has no MIDI out"); }
        break;
    case QW_OPEN: {
        ag_strlcpy(s_path, u->file[a], sizeof s_path);
        const int r = song_read(s_path);
        if (r > 0) { own(s_path); qui_opened(u); } else if (r < 0) qui_say(u, "файл испорчен", "the file is spoiled"); else qui_say(u, "не удалось открыть", "could not open");
        break;
    }
    case QW_SAVE: u->arg = 0; if (save()) { if (a == QW_QUIT) s_quit = 1; else if (a == QW_NEW) new_song(); } break;
    case QW_NEW: new_song(); break;
    case QW_DEMO: demo(a); qui_opened(u); break;
    case QW_MIDOUT: {
        static sink k;
        (void)ag_mkdir("A:\\QUILT");
        if (!free_name(s_path, k_dir[0], ".MID")) { qui_say(u, "нужна карта", "a card is needed"); break; }
        memset(&k, 0, sizeof k);
        k.h = ag_open(s_path, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
        if (k.h < 0) { qui_say(u, "нужна карта", "a card is needed"); break; }
        const dw_sink to = { to_file, &k };
        int           ok = dw_smf_write(s_s, &to);
        flush(&k);
        if (ag_close(k.h) != AG_OK || k.bad) ok = 0;
        if (ok) show_path("записан", "written:", s_path); else { (void)ag_unlink(s_path); qui_say(u, "не удалось записать", "could not write"); }
        break;
    }
    case QW_MIDIN:
        if (!mid_read(u->file[a])) qui_say(u, "такой .MID не читается", "cannot read this .MID");
        break;
    case QW_WAVOUT: {
        (void)ag_mkdir("A:\\QUILT");
        if (!free_name(s_path, k_dir[0], ".WAV")) { qui_say(u, "нужна карта", "a card is needed"); break; }
        const int r = mixdown(s_path);
        if (r > 0) show_path("записан", "written:", s_path); else if (r < 0) qui_say(u, "остановлено", "stopped"); else qui_say(u, "карта полна или её нет", "the card is full or not there");
        break;
    }
    case QW_WAV: add_wav(u->file[a]); break;
    case QW_INST: ag_strlcpy(s_s->tr[u->tr].inst, u->file[a], DW_PATH); s_s->tr[u->tr].preset = 255; { const char *p = u->file[a], *b = p; for (; *p; p++) if (*p == '\\') b = p + 1; ag_strlcpy(s_s->tr[u->tr].name, b, DW_NAME); } u->rev++; break;
    case QW_OUT: s_s->tr[u->tr].out[0] = 0; if (a > 0 && a <= u->nout) ag_strlcpy(s_s->tr[u->tr].out, u->out[a - 1], sizeof s_s->tr[0].out); u->rev++; cords(); break;
    case QW_AUREC: input_start(); break;
    case QW_QUIT: s_quit = 1; break;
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
static void key_up(int code) { for (int i = 0; i < 8; i++) if (s_key[i].code == code) s_key[i].code = 0; qui_keyup(s_ui, code); }
static void present(q_rect r)
{
    for (int y = r.y; y < r.y + r.h; y += BAND) {
        const q_rect q = { r.x, (int16_t)y, r.w, (int16_t)(r.y + r.h - y < BAND ? r.y + r.h - y : BAND) };
        qui_band(s_ui, s_band, q);
        const ag_blit_t b = { .px = s_band, .stride = (uint32_t)q.w * 2, .surf_w = (uint16_t)s_ui->w, .surf_h = (uint16_t)s_ui->h, .x = (uint16_t)q.x, .y = (uint16_t)q.y, .w = (uint16_t)q.w, .h = (uint16_t)q.h };
        if (!s_blind) (void)ag_gfx_present(&b);
    }
}
static void turn(uint32_t wait)
{
    ag_event_t ev;
    int        mx[Q_FINGERS], my[Q_FINGERS];
    for (int i = 0; i < Q_FINGERS; i++) mx[i] = -1;
    ag_heartbeat();
    for (; !s_quit && !s_ui->wish && ag_poll_event(&ev, wait); wait = 0) {
        const int k = ev.type >= AG_EV_POINTER_DOWN && ev.type <= AG_EV_POINTER_MOVE && ev.ptr.slot < Q_FINGERS ? ev.ptr.slot : 0;
        if (ev.type == AG_EV_POINTER_UP && mx[k] >= 0) { qui_move(s_ui, k, mx[k], my[k]); mx[k] = -1; }
        switch (ev.type) {
        case AG_EV_QUIT: s_quit = 1; break;
        case AG_EV_FOCUS_GAINED: if (s_screen) (void)ag_gfx_acquire(&s_info); qui_all(s_ui); keyboards(1); break;
        case AG_EV_FOCUS_LOST:
            for (int i = 0; i < Q_FINGERS; i++) qui_up(s_ui, i);
            for (int i = 0; i < 256; i++) qui_keyup(s_ui, i);
            keyboards(0);
            break;
        case AG_EV_KEY_DOWN: key_down(ev.key.keycode); if (qui_key(s_ui, ev.key.keycode, (int)ev.key.unicode, (ev.key.mods & AG_MOD_CTRL) != 0, ev.key.repeat)) s_quit = 1; break;
        case AG_EV_KEY_UP: s_ups = 1; key_up(ev.key.keycode); break;
        case AG_EV_POINTER_DOWN: mx[k] = -1; qui_down(s_ui, k, ev.ptr.x, ev.ptr.y); break;
        case AG_EV_POINTER_MOVE: mx[k] = ev.ptr.x; my[k] = ev.ptr.y; break; /* only the last one matters */
        case AG_EV_POINTER_UP: qui_up(s_ui, k); break;
        default: break;
        }
    }
    for (int i = 0; i < Q_FINGERS; i++) if (mx[i] >= 0) qui_move(s_ui, i, mx[i], my[i]);
    const uint32_t now = ag_millis();
    if (!s_ups) for (int i = 0; i < 8; i++) if (s_key[i].code && now - s_key[i].at > 700) { const int c = s_key[i].code; key_up(c); }
    static uint32_t looked;
    if (now - looked > 500) { looked = now; s_ui->load = s_load / 16; s_ui->gaps = s_gaps + s_d->starved / DW_CHUNK; }
    qui_tick(s_ui, now);
    q_rect r;
    /* a rectangle at a time, and the fingers in between: a key must not wait for a whole page */
    if (s_screen && ag_focused()) { if (qui_take(s_ui, &r)) present(r); }
    else while (qui_take(s_ui, &r)) if (s_blind) present(r);
    if (!s_ui->nd) s_looked = ag_millis();
    if (s_page.asked && s_ui->page == s_page.want && !s_ui->nd) {
        const uint32_t us = (uint32_t)(ag_micros() - s_page.asked);
        s_page.asked = 0; s_page.n++; s_page.sum += us;
        if (us > s_page.worst) s_page.worst = us;
    }
}

/* ---- every example written and read back ------------------------------------------------- */

static int check_one(const char *path) /* a song of the card: read, written, the same bytes */
{
    const int      r = song_read(path), w = r > 0 ? song_write("A:\\QUILT\\_CHECK.QLT") : 0;
    const uint32_t a = sum_of(path), b = sum_of("A:\\QUILT\\_CHECK.QLT");
    const int      ok = r == 1 && w == 1 && a && a == b;
    int            notes = 0;
    for (int c = 0; c < DW_CLIPS; c++) notes += s_s->clip[c].n;
    ag_printf("quilt: %s: %s, %d scenes, %d tracks, %d notes, %u bytes, read %d, %s\n", path, s_s->name, s_s->nsc, s_s->ntr, notes, (unsigned)size_of(path), r, ok ? "the same bytes when written again" : "DIFFERENT");
    (void)ag_unlink("A:\\QUILT\\_CHECK.QLT");
    return !ok;
}
/* Two songs of one name are two files; a song goes over its own and over no other. */
static int check_names(void)
{
    static char p[6][AG_PATH_MAX];
    int         bad = 0, n = 0;
    s_last = "A:\\QUILT\\_CHECK.QLT"; s_lastown = "A:\\QUILT\\_CHECK.OWN"; /* not what the person left */
    #define SAVED(i) (save() ? (ag_strlcpy(p[i], s_home.path, sizeof p[i]), n = (i) + 1) : (bad |= 1))
    #define CALLED(x) ag_strlcpy(s_s->name, x, sizeof s_s->name)
    #define SURE(x) do { if (!(x)) { bad |= 2; ag_printf("quilt: names: not so: %s\n", #x); } } while (0)
    new_song(); CALLED("QTSTNAMES"); s_s->tempo = 1000; SAVED(0);
    const uint32_t first = sum_of(p[0]);
    new_song(); CALLED("QTSTNAMES"); s_s->tempo = 1100; SAVED(1);
    SURE(ends(p[0], "\\qtstname.qlt") && ends(p[1], "\\qtstnam2.qlt") && sum_of(p[0]) == first);              /* the same name */
    const uint32_t second = sum_of(p[1]);
    s_s->tempo = 1110; SAVED(2);
    SURE(same(p[1], p[2]) && sum_of(p[1]) != second);              /* again: over itself */
    const uint32_t third = sum_of(p[1]);
    CALLED("QTSTNAMED"); SAVED(2);
    SURE(!same(p[2], p[1]) && !same(p[2], p[0]) && sum_of(p[1]) == third && sum_of(p[0]) == first); /* eight letters alike, and renamed */
    SURE(song_read(p[0]) > 0); own(p[0]);
    s_s->tempo = 1200; SAVED(3);
    SURE(same(p[3], p[0]) && sum_of(p[0]) != first);               /* opened: goes back to where it is from */
    int unsaved = 9;
    new_song();
    SURE(last_read(&unsaved) && same(s_home.path, p[0]) && !unsaved); /* and after the board was switched off */
    s_s->tempo = 1210; (void)song_write(s_last);
    SURE(last_read(&unsaved) && !s_home.path[0] && unsaved);        /* a note about another song is not believed */
    SURE(song_read(p[0]) > 0); own(p[0]);
    s_s->tempo = 1300; (void)song_write(p[0]);                     /* somebody else's hand, or another card */
    const uint32_t other = sum_of(p[0]);
    s_s->tempo = 1400; SAVED(3);
    SURE(!same(p[3], p[0]) && sum_of(p[0]) == other);
    CALLED("ПЕСНЯ"); SURE(free_name(p[4], k_dir[0], ".QLT")); CALLED("_LAST"); SURE(free_name(p[5], k_dir[0], ".QLT") && !same(p[5], s_last));
    CALLED("QTSTNAMES");                                           /* a sound of the song, stopped half way or not, leaves the one before */
    SURE(free_name(p[4], k_dir[0], ".WAV"));
    const ag_handle_t h = ag_open(p[4], AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h >= 0) { (void)ag_write(h, "RIFF", 4); (void)ag_close(h); }
    const uint32_t mix = sum_of(p[4]);
    SURE(free_name(p[5], k_dir[0], ".WAV") && !same(p[5], p[4]));
    s_quit = 1; const int stopped = mixdown(p[4]); s_quit = 0;
    SURE(stopped == -1 && sum_of(p[4]) == mix);
    (void)ag_unlink(p[4]); (void)ag_unlink(s_last); (void)ag_unlink(s_lastown);
    for (int i = 0; i < 4 && i < n; i++) (void)ag_unlink(p[i]);
    ag_printf("quilt: names %s\n", bad ? "FAILED" : "ok");
    return bad;
}
static int check(void)
{
    dw_song *n = ag_malloc(sizeof *n);
    int      bad = 0;
    if (!n) { ag_printf("quilt: not enough memory\n"); return 1; }
    air();
    (void)ag_mkdir("A:\\QUILT");
    for (int i = 0; i < DW_DEMOS; i++) {
        dw_demo(s_s, i);
        const int   w = song_write("A:\\QUILT\\_CHECK.QLT");
        ag_handle_t h = ag_open("A:\\QUILT\\_CHECK.QLT", AG_O_RDONLY);
        const dw_src f = { from_file, &h };
        const int   r = h >= 0 ? dw_song_read(n, &f) : 0;
        if (h >= 0) (void)ag_close(h);
        int differ = memcmp(n->tr, s_s->tr, sizeof n->tr[0] * s_s->ntr) != 0 || memcmp(n->g, s_s->g, sizeof n->g) != 0 || n->tempo != s_s->tempo || n->swing != s_s->swing || n->nsc != s_s->nsc;
        for (int c = 0; c < s_s->nsc; c++) for (int t = 0; t < s_s->ntr; t++) {
            const int a = s_s->cell[c][t], b = n->cell[c][t];
            if ((a >= DW_CLIPS) != (b >= DW_CLIPS)) { differ = 1; continue; }
            if (a >= DW_CLIPS) continue;
            const dw_clip *x = &s_s->clip[a], *y = &n->clip[b];
            differ |= x->n != y->n || x->len != y->len || x->nreg != y->nreg || memcmp(x->note, y->note, sizeof(dw_note) * x->n) != 0 || memcmp(x->reg, y->reg, sizeof(dw_region) * x->nreg) != 0;
        }
        ag_printf("quilt: %s: written %d, %u bytes, read %d, %s\n", dw_demo_en[i], w, (unsigned)size_of("A:\\QUILT\\_CHECK.QLT"), r, w == 1 && r == 1 && !differ ? "the same" : "DIFFERENT");
        bad |= w != 1 || r != 1 || differ;
        ag_heartbeat();
    }
    (void)ag_unlink("A:\\QUILT\\_CHECK.QLT");
    ag_free(n);
    bad |= check_names();
    ag_printf("quilt: check %s\n", bad ? "FAILED" : "ok");
    return bad;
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
static int sound_open(int chosen)
{
    const uint32_t k[4] = { s_rate, 44100, 22050, 48000 };
    for (int i = 0; i < 4; i++) {
        if (i && k[i] == s_rate) continue;
        for (int o = 0; o < (chosen ? 1 : 2); o++) {
            const char *to = chosen ? s_sink : o ? "pcm0" : "pcmmix";
            if (ag_pcm_open(&s_out, to, k[i], 2) != 0) continue;
            /* it falls back to nowhere by itself when the output will not have the rate */
            if (same(s_out.path, "/dev/pcmnull") && !(chosen && (same(s_sink, "null") || ends(s_sink, "pcmnull")))) { ag_pcm_close(&s_out); continue; }
            s_rate = k[i];
            ag_pcm_set_chunk(&s_out, DW_CHUNK); /* or it keeps time for 441 frames and a third of the sound is holes */
            return 1;
        }
    }
    if (ag_pcm_open(&s_out, "pcmnull", s_rate, 2) != 0) return 0;
    ag_pcm_set_chunk(&s_out, DW_CHUNK);
    return 1;
}
static int program(int argc, char **argv)
{
    int         quit = 0, log = 0, ahead = 23, lead = 75, rate = DW_RATE, example = 0, lang = -1, chosen = 0, wav = 0, checks = 0, begin = 0, from = 1, code = 0;
    const char *open_ = NULL;
    (void)ag_power_declare(AG_POWER_FIT_FULL_ONLY, "plays music");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (value(a, "quit", &quit) || value(a, "log", &log) || value(a, "ahead", &ahead) || value(a, "lead", &lead) || value(a, "rate", &rate) || value(a, "demo", &example)) continue;
        if (value(a, "from", &from)) { begin = 1; continue; }
        if (same(a, "en") || same(a, "ru")) { lang = same(a, "en"); continue; }
        if (same(a, "check")) { checks = 1; continue; }
        if (same(a, "play")) { begin = 1; continue; }
        if (same(a, "all")) { s_all = 1; continue; }
        if (same(a, "blind")) { s_blind = 1; continue; }
        if (same(a, "tour")) { s_tour = 1; continue; }
        if (same(a, "notes")) { s_notes = 1; continue; }
        if (ends(a, ".qlt") || ends(a, ".mid")) { open_ = a; continue; }
        if (ends(a, ".wav")) wav = 1;
        else if (!same(a, "null") && (a[0] | 32) != 'p' && a[0] != '/' && !same(a, "mix")) {
            ag_printf("quilt [NAME.QLT | NAME.MID | demo=1..%d] [play] [en|ru] [ahead=MS] [rate=HZ] [pcm0|pcmmix|pcmnull] [quit=SEC] [log=SEC]\n      OUT.WAV [NAME.QLT | demo=N] | check [NAME.QLT]\n", DW_DEMOS);
            return 2;
        }
        ag_strlcpy(s_sink, a, sizeof s_sink);
        chosen = 1;
    }
    s_rate = (uint32_t)(rate < 22050 ? 22050 : rate > 48000 ? 48000 : rate);
    const int mute = wav || checks;
    s_leadus = (lead < 23 ? 23 : lead > 90 ? 90 : lead) * 1000;
    /* the output first: a USB sound card wants its buffers from the same fast memory as the rest */
    if (!mute && !sound_open(chosen)) { ag_printf("quilt: cannot open the sound output\n"); return 1; }
    s_turn = (uint32_t)(DW_CHUNK * 1000000ull / s_rate);
    s_perus = (uint32_t)((1000000ull << 24) / s_rate);
    s_ahead = (int)(((uint32_t)ahead * 1000u + s_turn / 2) / s_turn);
    s_ahead = s_ahead < 2 ? 2 : s_ahead > 24 ? 24 : s_ahead;

    for (int i = 0; i < DW_FILES; i++) s_f[i].h = -1;
    for (int i = 0; i < DW_TRACKS; i++) s_cord[i] = -1;
    s_lock = ag_mutex_create(); s_wirelock = ag_mutex_create();
    s_d = ag_malloc_caps(sizeof *s_d, AG_MEM_FAST);
    const int fast = s_d != NULL;
    if (!s_d) s_d = ag_malloc(sizeof *s_d);
    uint32_t *two = ag_malloc_caps(8, AG_MEM_FAST);
    void *room = ag_malloc_caps(dw_room_size(), AG_MEM_FAST);
    const int near = room != NULL;
    if (!room) room = ag_malloc(dw_room_size());
    s_tmp = ag_malloc_caps(TMP, AG_MEM_FAST);
    if (!s_tmp) s_tmp = ag_malloc(TMP);
    void *slow = ag_malloc(dw_slow_size(s_rate));
    s_s = ag_malloc(sizeof *s_s); s_un = ag_malloc(sizeof *s_un); s_ui = ag_malloc(sizeof *s_ui);
    if (!s_lock || !s_wirelock || !s_d || !room || !s_tmp || !slow || !s_s || !s_un || !s_ui) { ag_printf("quilt: not enough memory\n"); if (!mute) ag_pcm_close(&s_out); return 1; }
    memset(s_un, 0, sizeof *s_un);
    dw_song_new(s_s);
    dw_init(s_d, s_s, s_rate, slow, room);
    s_d->lock = lock;
    s_d->now = cycles;
    s_d->head = s_head; s_d->nhead = HEADS;
    s_d->late = (s_ahead + 1) * DW_CHUNK;
    ag_printf("quilt: engine %u B in %s memory, room %u in %s, song %u, echo and effects %u, %u Hz\n", (unsigned)sizeof *s_d, fast ? "fast" : "ordinary", (unsigned)dw_room_size(), near ? "fast" : "ordinary", (unsigned)sizeof *s_s, (unsigned)dw_slow_size(s_rate), (unsigned)s_rate);
    int w = 320, h = 240;
    s_screen = !s_blind && !mute && ag_gfx_acquire(&s_info) == AG_OK;
    if (s_screen && (s_info.width < 320 || s_info.height < 240)) { ag_gfx_release(); s_screen = 0; }
    if (s_screen) { w = s_info.width > 800 ? 800 : s_info.width; h = s_info.height > 600 ? 600 : s_info.height; }
    else if (!mute && !s_blind) ag_printf("quilt: no 320x240 display - it plays, Esc quits\n");
    qui_init(s_ui, s_d, s_un, w, h);
    s_band = ag_malloc_caps((size_t)w * BAND * 2, AG_MEM_FAST);
    if (!s_band) s_band = ag_malloc((size_t)w * BAND * 2);
    if (!s_band) { ag_printf("quilt: not enough memory\n"); if (!mute) ag_pcm_close(&s_out); return 1; }
    s_ui->en = lang >= 0 ? lang : ag_setting_get_int("english", 0) != 0;
    const int en = s_ui->en;
    if (checks) return open_ ? check_one(open_) : check();

    int had = 0, unsaved = 0;
    if (open_) { had = ends(open_, ".mid") ? mid_read(open_) : song_read(open_) > 0; if (had && !ends(open_, ".mid")) own(open_); if (!had) { ag_printf("quilt: cannot read %s\n", open_); code = wav; } }
    else if (!example && !wav) had = last_read(&unsaved);
    if (!had) demo(example >= 1 && example <= DW_DEMOS ? example - 1 : 0);
    qui_opened(s_ui);
    if (unsaved) s_ui->kept = s_ui->rev - 1; /* it says so, and is asked about */
    if (wav) {
        streams(); while (instruments()) ag_heartbeat();
        return code || mixdown(s_sink) != 1;
    }

    s_midi = ag_dev_open("/dev/midi");
    ag_thread_t wire = 0, disk = 0;
    for (const char *q = s_out.path; *q; q++) if (!strncmp(q, "pcmmix", 6)) s_mixed = 1;
    s_run = 1;
    s_go = ag_sem_create(0, 1);
    streams(); while (instruments()) ag_heartbeat();
    clock_turn(0, ag_micros());
    if (!sound_begin(two)) { ag_printf("quilt: no memory for the sound thread\n"); code = 1; goto stop; }
    if (s_first) s_wire = 1; else wire = ag_thread_create(midi_thread, NULL, "qltmidi", 4096, 5, AG_THREAD_APP_CORE);
    if (!s_first && !wire) ag_printf("quilt: the MIDI thread did not start\n");
    /* On the system's core: the applications' has the sound and the screen. */
    disk = ag_thread_create(disk_thread, NULL, "qltdisk", 6144, 3, AG_THREAD_SYS_CORE);
    if (!disk) ag_printf("quilt: the card's thread did not start: no audio tracks\n");
    cords();
    keyboards(1);
    ag_printf("quilt: %s, sound to %s, %u ms ahead, %s; MIDI in %s, out %s\n", s_s->name, s_out.path, (unsigned)((uint32_t)s_ahead * s_turn / 1000), s_play.th[0] && two ? "two cores" : "one core", s_midi >= 0 ? "yes" : "no", s_nocord ? "no" : "yes");

    const uint32_t t0 = ag_millis();
    uint32_t       turns = 0, told = t0, looked = t0, changed = t0, rev = s_ui->rev, last = rev;
    int            wait = 0;
    if (begin) wait = 1;
    while (!s_quit) {
        turn(s_ui->nd ? 0 : 6);
        if (s_ui->wish) wishes();
        static const uint8_t grid[] = { 96, 48, 32, 24, 16, 12, 1 };
        if (dw_rec_take(s_d, s_un, grid[s_ui->grid])) s_ui->rev++;
        if (s_in.h >= 0 && !s_in.on) input_stop();
        if (s_in.h >= 0 && !s_d->playing) input_stop();
        const uint32_t now = ag_millis();
        if (s_ui->rev != rev) { rev = s_ui->rev; changed = now; s_filesgen++; }
        streams();
        (void)instruments();
        if (wait && now - t0 > 700) { wait = 0; (void)dw_send(s_d, 0, DC_PLAY, from > 0 && from <= s_s->nsc ? from - 1 : 0, 1, 0); } /* the card has had a moment */
        if (now - looked > 500) {
            looked = now;
            sound_place(now);
            cords();
            /* As it was left, for a board is switched off, not closed: on the card, when it has been let be for a while. */
            if (rev != last && now - changed > 4000 && !s_d->playing) { last = rev; last_write(); }
        }
        if (log && now - told > (uint32_t)log * 1000u) {
            const uint32_t n = s_turns, gave = (uint32_t)((uint64_t)(n - turns) * DW_CHUNK * 100000u / s_rate / (now - told));
            turns = n; told = now;
            ag_printf("quilt: gave %u%% of the time in sound, gaps %u, card late %u; load %d%%, worst turn %u%%, %u ms late, longest write %u us, card read %u us, voices %d of %d, not had %u, loudest %u%%, scene %d, midi %u, late %u us\n", (unsigned)gave, (unsigned)s_gaps, (unsigned)s_d->starved, s_load / 16, (unsigned)(s_worst * 100 / s_turn), (unsigned)(s_deepest / 1000), (unsigned)s_sends, (unsigned)s_slowest, s_d->sounding, s_d->limit, (unsigned)s_d->dropped, (unsigned)s_heard, s_d->scene + 1, (unsigned)s_wired, (unsigned)s_wirelate);
            if (s_placed) ag_printf("quilt: holes %u, in the mixer %u-%u ms, %d ms more than at first, left out %d\n", (unsigned)s_holes, (unsigned)(s_low == ~0u ? 0 : s_low * 1000 / s_rate), (unsigned)(s_high * 1000 / s_rate), (int)(s_push / 1000), s_d->thin);
            s_low = ~0u; s_high = 0;
            const uint32_t *w = s_d->spent, *c = s_d->cost;
            #define PM(x) ((unsigned)((x) / (s_turn * 240 / 1000))) /* thousandths of a turn, at 240 MHz */
            ag_printf("quilt: of a turn, 1/1000: notes %u, tracks %u, waiting %u, after %u; each track %u %u %u %u %u %u %u %u\n", PM(w[0]), PM(w[1]), PM(w[2]), PM(w[3]), PM(c[0]), PM(c[1]), PM(c[2]), PM(c[3]), PM(c[4]), PM(c[5]), PM(c[6]), PM(c[7]));
            if (s_refused) ag_printf("quilt: the card gave nothing %u times, the last said %d\n", (unsigned)s_refused, s_refusal);
            if (s_page.n) ag_printf("quilt: %u pages, on the screen in %u ms, %u at worst\n", (unsigned)s_page.n, (unsigned)(s_page.sum / s_page.n / 1000), (unsigned)(s_page.worst / 1000));
            s_page.n = s_page.sum = s_page.worst = 0;
            s_worst = s_deepest = s_heard = s_sends = s_slowest = s_wirelate = 0;
        }
        if (s_tour && s_screen && ag_focused() && !s_page.asked && ag_micros() > s_page.next) {
            ag_event_t e = { .type = AG_EV_POINTER_DOWN };
            s_page.want = (s_ui->page + 1) % QP_N;
            e.ptr.x = (int16_t)((2 * s_page.want + 1) * s_ui->w / (2 * QP_N)); e.ptr.y = (int16_t)(s_ui->h - 14);
            s_page.asked = ag_micros(); s_page.next = s_page.asked + 700000;
            (void)ag_inject_event(&e);
            e.type = AG_EV_POINTER_UP;
            (void)ag_inject_event(&e);
        }
        if (s_blind) { const int p = (int)((now - t0) / 1500 % QP_N); if (p != s_ui->page) s_ui->page = p; }
        if (quit && now - t0 > (uint32_t)quit * 1000u) s_quit = 1;
    }
    if (s_in.h >= 0) input_stop();
    (void)dw_send(s_d, 0, DC_STOP, 0, 0, 0);
    (void)dw_send(s_d, 0, DC_CUT, 0, 0, 0);
    ag_delay(80);
    if (rev != last || s_ui->rev != rev) { last_write(); }
    for (uint32_t i = s_nnote > 90 ? s_nnote - 90 : 0; s_notes && i < s_nnote; i++) ag_printf("QN%u_%u;%s", s_given[i % 256].key, (unsigned)s_given[i % 256].at, i % 6 == 5 || i + 1 == s_nnote ? "\n" : " ");
stop:
    s_run = 0; s_wire = 0;
    sound_end();
    if (wire) (void)ag_thread_join(wire, 1000);
    FENCE();
    for (int i = 0; i < 500 && s_wiring; i++) ag_delay(2);
    if (disk) (void)ag_thread_join(disk, 3000);
    keyboards(0);
    for (int i = 0; i < DW_TRACKS; i++) if (s_cord[i] >= 0) (void)ag_dev_close(s_cord[i]);
    for (int i = 0; i < DW_FILES; i++) if (s_f[i].h >= 0) (void)ag_close(s_f[i].h);
    if (s_midi >= 0) (void)ag_dev_close(s_midi);
    ag_pcm_close(&s_out);
    if (s_ui->en != en && lang < 0) (void)ag_setting_set("english", s_ui->en ? "1" : "0");
    if (s_screen) ag_gfx_release();
    return code;
}

/* All but the sound, on a thread of its own below it.  Beside it, or above, for
 * who has done little is lifted (budget.h), a page drawn on coming to the front
 * was 30 ms of the core without a pause, and there sound is made too: mine, or
 * another program's (29 Dec 2026). */
/* One step below and no more.  Files are opened for a new scene here, and at 3,
 * beside MORPH, that came too late: the audio track lost half a million frames in
 * a minute, and a page took 109 ms instead of 61 (S3-CAM, 29 Dec 2026). */
static struct { int argc, code; char **argv; } s_main;
static void main_thread(void *arg) { (void)arg; s_main.code = program(s_main.argc, s_main.argv); }
int ag_main(int argc, char **argv)
{
    s_main.argc = argc; s_main.argv = argv;
    s_first = 1;
    const ag_thread_t t = ag_thread_create(main_thread, NULL, "qltmain", 16 * 1024, 4, AG_THREAD_APP_CORE);
    if (!t) { s_first = 0; return program(argc, argv); }
    /* A program may have four threads beside its first (AG_THREAD_MAX_PER_PROC),
     * and they are two for the sound, the card's and qltmain: MIDI is read here. */
    while (ag_thread_join(t, 50) != AG_OK) {
        ag_heartbeat();
        s_wiring = 1;
        FENCE();
        if (s_wire) midi_thread(NULL);
        FENCE();
        s_wiring = 0;
    }
    return s_main.code;
}
