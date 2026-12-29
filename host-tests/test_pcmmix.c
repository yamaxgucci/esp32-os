/*
 * /dev/pcmmix (dev/pcmmix.c as it ships, #included) under programs that write
 * each in its own way: by a clock with more or less in hand, in small pieces and
 * large, without any clock, once and gone.
 *
 * Every program is a thread, one of them runs at a time and time is a number:
 * it goes on only when all of them sleep, so a run is the same every time.  The
 * device's lock is here too, for what a program does with it in its hand is
 * half of what there is to see.  Each program's samples are a constant of its
 * own, so what comes out says who was in it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"
#ifdef PCMMIX_C
#include PCMMIX_C
#else
#include "dev/pcmmix.c"
#endif


int ag_test_checks;
int ag_test_failures;

/* ---- threads that take turns, and time ---------------------------------------- */

enum { MOST = 5, PROGS_MAX = 4 };
typedef struct {
    pthread_t      th;
    pthread_cond_t go;
    int            live, wants; /* 1 the lock */
    int64_t        at;          /* when it wakes */
} task_t;
static task_t          s_t[MOST];
static pthread_mutex_t s_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_end = PTHREAD_COND_INITIALIZER;
static int             s_cur = -1, s_owner = -1;
static int64_t         s_now, s_until;

static void next(void) /* the turn to whoever is first; s_m held */
{
    int k = -1;
    for (int i = 0; i < MOST; i++) {
        if (!s_t[i].live || (s_t[i].wants && s_owner >= 0)) { continue; }
        if (k < 0 || s_t[i].at < s_t[k].at) { k = i; }
    }
    s_cur = k;
    if (k < 0) { pthread_cond_signal(&s_end); return; }
    if (s_t[k].at > s_now) { s_now = s_t[k].at; }
    pthread_cond_signal(&s_t[k].go);
}
static void sleep_us(int64_t us)
{
    const int me = s_cur;
    if (me < 0) { s_now += us; return; } /* before the threads and after them */
    pthread_mutex_lock(&s_m);
    s_t[me].at = s_now + us;
    next();
    while (s_cur != me) { pthread_cond_wait(&s_t[me].go, &s_m); }
    pthread_mutex_unlock(&s_m);
}
static void take(void)
{
    const int me = s_cur;
    if (me < 0) { return; }
    pthread_mutex_lock(&s_m);
    s_t[me].wants = 1; s_t[me].at = s_now;
    next();
    while (s_cur != me) { pthread_cond_wait(&s_t[me].go, &s_m); }
    s_t[me].wants = 0;
    s_owner = me;
    pthread_mutex_unlock(&s_m);
}
static void give(void) { if (s_cur >= 0) { s_owner = -1; } }

int64_t ag_port_us(void) { return s_now; }
static int64_t s_heldat[PROGS_MAX]; /* the next time it is kept from the processor */
static int     s_held[PROGS_MAX];   /* and for how many ms, inside the mixer; 0 never */
void ag_port_task_delay(ag_port_ticks_t t)
{
    int64_t us = (int64_t)t * 1000;
    if (s_cur >= 0 && s_cur < PROGS_MAX && s_held[s_cur] && s_now >= s_heldat[s_cur]) { us += s_held[s_cur] * 1000; s_heldat[s_cur] = s_now + 400000; }
    sleep_us(us);
}
void   *ag_port_alloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
void    ag_port_free(void *p) { free(p); }
void    ag_dev_call_let_go(ag_device_t *dev) { (void)dev; give(); }
void    ag_dev_call_again(ag_device_t *dev) { (void)dev; take(); }

/* ---- the sink: a converter with so many frames in hand -------------------------- */

enum { PROGS = 4 };
static const int k_mark[PROGS] = { 1, 10, 100, 1000 };
static struct { int cap; int64_t empty; int refuses; long out, dry; long heard[PROGS]; int began; } s_k;
static ag_device_t s_sink;
static const uint32_t k_rate = 44100;
static uint32_t s_sinkrate = 44100; /* its clock is its own, never quite the programs' */
static long s_alone;                 /* periods with one program in them */

static int32_t sink_write(const int16_t *p, size_t len)
{
    const long n = (long)(len / 4);
    if (s_k.refuses) { return -AG_EIO; }
    if (s_k.empty < s_now) { s_k.dry += s_k.began; s_k.empty = s_now; }
    s_k.began = 1;
    const int64_t over = s_k.empty - s_now + (n - s_k.cap) * 1000000ll / s_sinkrate;
    if (over > 0) { sleep_us(over); }
    s_k.empty += n * 1000000ll / s_sinkrate;
    s_alone += s_now > 1500000 && n > 0 && (p[0] == 1 || p[0] == 10);
    s_k.out += n;
    for (long i = 0; i < n; i++) { for (int k = 0; k < PROGS; k++) { s_k.heard[k] += p[2 * i] / k_mark[k] % 10 != 0; } }
    return (int32_t)len;
}
ag_device_t *ag_dev_default(ag_dev_class_t cls, const char *const *prefer) { (void)cls; (void)prefer; return &s_sink; }
int  ag_dev_default_group(ag_dev_class_t cls, ag_device_t **out, int max) { (void)cls; (void)out; (void)max; return 0; }
ag_err_t ag_dev_open(ag_device_t *d, uint32_t f) { (void)d; (void)f; return AG_OK; }
ag_err_t ag_dev_close(ag_device_t *d) { (void)d; return AG_OK; }
static int s_tells; /* the sink says how much room it has, as pcmusb and pcm0 do */
ag_err_t ag_dev_ioctl(ag_device_t *d, uint32_t c, void *a, size_t n)
{
    (void)d; (void)n;
    if (c != AG_IOC_AUDIO_GETSTATS) { return AG_OK; }
    const int64_t in = s_k.empty > s_now ? (s_k.empty - s_now) * s_sinkrate / 1000000 : 0;
    memset(a, 0, sizeof(ag_audio_stats_t));
    if (s_tells) { ((ag_audio_stats_t *)a)->ring_cap = (uint32_t)(in < s_k.cap ? s_k.cap - in : 0) * 4u; }
    return AG_OK;
}
int32_t  ag_dev_write(ag_device_t *d, const void *b, size_t n, uint64_t o) { (void)d; (void)o; return sink_write(b, n); }
ag_err_t ag_dev_register(const ag_dev_desc_t *d, ag_device_t **o) { static ag_device_t mix; (void)d; *o = &mix; return AG_OK; }
ag_err_t ag_dev_on_revoke(void (*fn)(ag_device_t *)) { (void)fn; return AG_OK; }
const ag_board_t *ag_board(void) { static ag_board_t b; return &b; }
void ag_log(ag_log_level_t l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }

/* ---- programs ------------------------------------------------------------------- */

typedef struct {
    int     piece;   /* frames a write */
    int     lead;    /* ms kept in hand; -1: no clock at all, as fast as it is taken */
    int     work;    /* us to make a piece */
    int     from;    /* ms */
    int     pieces;  /* so many and closed; 0 to the end */
    int     killed;  /* ms: it ends without a word in the middle of what it does; 0 no */
    long    wrote;
    int64_t longest, over; /* the longest write; when it was closed */
    int64_t late;    /* behind its own clock at the end: us more than after the first half second */
    int64_t base;
} prog_t;
static prog_t s_p[PROGS];

static void *program(void *arg)
{
    const int      me = (int)(intptr_t)arg;
    prog_t        *p = &s_p[me];
    void          *h = NULL;
    static int16_t b[PROGS][8192 * 2];
    pthread_mutex_lock(&s_m);
    while (s_cur != me) { pthread_cond_wait(&s_t[me].go, &s_m); }
    pthread_mutex_unlock(&s_m);
    ag_audio_fmt_t f = { .rate = k_rate, .channels = 2, .bits = 16 };
    take();
    AG_CHECK_INT(mix_open_session(s_dev, 0, &h), AG_OK);
    AG_CHECK_INT(mix_ioctl_session(s_dev, h, AG_IOC_AUDIO_SETFMT, &f, sizeof f), AG_OK);
    give();
    for (int i = 0; i < p->piece * 2; i++) { b[me][i] = (int16_t)k_mark[me]; }
    const int64_t t0 = s_now;
    for (int n = 0; s_now < s_until && (!p->pieces || n < p->pieces) && (!p->killed || s_now < p->killed * 1000ll); n++) {
        sleep_us(p->work);
        const int64_t t = s_now;
        int           done = 0;
        while (done < p->piece) { /* as pcmplay does: the rest again */
            take();
            const int32_t w = mix_write_session(s_dev, h, b[me] + done * 2, (size_t)(p->piece - done) * 4, 0);
            give();
            if (w < 0) { AG_CHECK_INT(w, 0); break; }
            done += w / 4;
            if (!w) { sleep_us(2000); }
        }
        p->wrote += done;
        if (s_now - t > p->longest) { p->longest = s_now - t; }
        if (p->lead >= 0) {
            const int64_t due = t0 + p->wrote * 1000000ll / k_rate - p->lead * 1000ll;
            if (s_now - t0 < 500000) { p->base = s_now - due; }
            p->late = s_now - due - p->base;
            if (due > s_now) { sleep_us(due - s_now); }
        }
    }
    take();
    AG_CHECK_INT(mix_close_session(s_dev, h), AG_OK);
    give();
    p->over = s_now;
    pthread_mutex_lock(&s_m);
    s_t[me].live = 0;
    next();
    pthread_mutex_unlock(&s_m);
    return NULL;
}
static void run(const char *name, int n, int sink, int ms)
{
    memset(&s_k, 0, sizeof s_k);
    s_k.cap = sink;
    s_alone = 0;
    s_holes = 0;
    AG_CHECK_INT(ag_pcmmix_init(), AG_OK);
    s_now = 1000000; s_until = s_now + ms * 1000ll;
    const int64_t t0 = s_now;
    s_owner = -1;
    for (int i = 0; i < n; i++) {
        s_p[i].wrote = 0; s_p[i].longest = 0; s_p[i].late = 0;
        if (s_p[i].killed) { s_p[i].killed += 1000; }
        s_t[i] = (task_t){ .live = 1, .at = s_now + s_p[i].from * 1000 + i * 777 };
        pthread_cond_init(&s_t[i].go, NULL);
    }
    for (int i = 0; i < n; i++) { pthread_create(&s_t[i].th, NULL, program, (void *)(intptr_t)i); }
    pthread_mutex_lock(&s_m);
    next();
    while (s_cur >= 0) { pthread_cond_wait(&s_end, &s_m); }
    pthread_mutex_unlock(&s_m);
    for (int i = 0; i < n; i++) { pthread_join(s_t[i].th, NULL); }
    printf("  %-34s sink %4d: out %5.1f%% of the time, dry %ld, holes %u;", name, sink, (double)s_k.out * 1e8 / k_rate / (double)(s_now - t0), s_k.dry, (unsigned)ag_pcmmix_holes());
    for (int i = 0; i < n; i++) { printf("  %d: heard %5.1f%%, write %d ms, later by %d us from %d", i, 100.0 * (double)s_k.heard[i] / (double)s_p[i].wrote, (int)(s_p[i].longest / 1000), (int)s_p[i].late, (int)s_p[i].base); }
    printf("\n");
    int left = 0;
    for (int i = 0; i < PCMMIX_CLIENTS; i++) { left += s_st->clients[i].used; free(s_st->clients[i].ring); }
    AG_CHECK_INT(left, 0); /* nobody's place is held after the last has gone */
    AG_CHECK(!s_st->sink_held);
    free(s_st->mix_scratch); free(s_st);
}
/* all that was written was heard, but for what may lie in the ring at the end */
static void whole(int i, int short_of) { AG_CHECK(s_p[i].wrote - s_k.heard[i] <= short_of); }

#define P(...) (prog_t){ __VA_ARGS__ }
#define QUILT P(.piece = 256, .lead = 23, .work = 3000)
#define MORPH P(.piece = 256, .lead = 23, .work = 2500)
#define PCMPLAY P(.piece = 1024, .lead = 100, .work = 2000)
#define TONE P(.piece = 512, .lead = -1, .work = 700)

int main(void)
{
    static const int k_sink[] = { 1024, 4096 };
    for (int k = 0; k < 4; k++) {
        const int c = k_sink[k & 1];
        s_tells = k > 1;
        if (!(k & 1)) { printf("the sink %s how full it is\n", s_tells ? "tells" : "does not tell"); }
        /* one alone, each kind: never worse than without a mixer */
        s_p[0] = QUILT; run("music", 1, c, 5000); whole(0, 300); AG_CHECK_INT(s_k.dry, 0);
        s_p[0] = PCMPLAY; run("a player, 100 ms in hand", 1, c, 5000); whole(0, 300); AG_CHECK_INT(s_k.dry, 0);
        s_p[0] = TONE; run("no clock", 1, c, 5000); whole(0, 300); AG_CHECK_INT(s_k.dry, 0);
        AG_CHECK(s_p[0].wrote < (long)k_rate * 53 / 10); /* held to the converter's time */

        s_p[0] = QUILT; s_p[1] = MORPH; run("music + music", 2, c, 5000); whole(0, 1300); whole(1, 1300); AG_CHECK(s_k.dry <= 1);
        s_p[0] = QUILT; s_p[1] = PCMPLAY; run("music + a player", 2, c, 5000); whole(0, 1300); whole(1, 4096); AG_CHECK(s_k.dry <= 1); AG_CHECK(s_p[0].late < 12000);
        s_p[0] = QUILT; s_p[1] = TONE; run("music + no clock", 2, c, 5000); whole(0, 1300); whole(1, 4096); AG_CHECK(s_k.dry <= 1); AG_CHECK(s_p[0].late < 12000);
        AG_CHECK(s_p[1].wrote < (long)k_rate * 53 / 10);
        s_p[0] = TONE; s_p[1] = TONE; run("no clock + no clock", 2, c, 5000); whole(0, 4096); whole(1, 4096); AG_CHECK_INT(s_k.dry, 0);
        s_p[0] = QUILT; s_p[1] = PCMPLAY; s_p[2] = TONE; run("all three", 3, c, 5000); whole(0, 1300); whole(1, 4096); whole(2, 4096); AG_CHECK(s_k.dry <= 1);

        /* a converter faster and slower than the programs' clock: together all the same */
        for (int d = -200; d <= 200; d += 400) {
            s_sinkrate = (uint32_t)(44100 + d);
            s_p[0] = QUILT; s_p[1] = MORPH; run(d < 0 ? "music + music, a slow converter" : "music + music, a fast converter", 2, c, 10000); whole(0, 2600); whole(1, 2600);
            AG_CHECK(s_alone <= 40); /* of 1700 */
            if (d < 0) { AG_CHECK(s_k.dry <= 1); } /* the fast one asks for more than anybody makes */
        }
        s_sinkrate = 44100;

        /* one that cannot keep up (7 ms of work for 5.8 ms of sound) spoils its own sound and nobody else's */
        s_p[0] = QUILT; s_p[1] = P(.piece = 256, .lead = 23, .work = 7000); run("music + a slow one", 2, c, 5000); whole(0, 1300); AG_CHECK(ag_pcmmix_holes() > 20); /* its own, and told */ AG_CHECK(s_k.dry <= 2); AG_CHECK(s_k.out > (long)k_rate * 49 / 10); AG_CHECK(s_p[0].late < 12000); AG_CHECK(s_k.heard[1] > (long)k_rate * 39 / 10);
        s_p[0] = PCMPLAY; s_p[1] = P(.piece = 256, .lead = 23, .work = 7000); run("a player + a slow one", 2, c, 5000); whole(0, 4096); AG_CHECK(s_k.dry <= 2); AG_CHECK(s_k.out > (long)k_rate * 49 / 10); AG_CHECK(s_k.heard[1] > (long)k_rate * 39 / 10);

        /* the one that feeds the sink is kept from the processor in the middle of it: the other feeds */
        s_held[1] = 98; s_heldat[1] = 1500000;
        s_p[0] = QUILT; s_p[1] = TONE; run("music + one kept waiting", 2, c, 5000); whole(0, 1300); AG_CHECK(s_k.dry <= 1); AG_CHECK(s_p[0].late < 12000);
        s_held[1] = 0;

        /* short ones beside the music: heard whole though they close at once, and the music does not stumble */
        s_p[0] = QUILT; s_p[1] = P(.piece = 512, .lead = -1, .from = 1003, .pieces = 4); run("music + a beep of 46 ms", 2, c, 3000); whole(0, 1300); whole(1, 0); AG_CHECK_INT(s_k.dry, 0);
        s_p[0] = QUILT; s_p[1] = P(.piece = 8192, .lead = -1, .from = 1003, .pieces = 1); run("music + 186 ms in one write", 2, c, 3000); whole(0, 1300); whole(1, 0); AG_CHECK_INT(s_k.dry, 0);
        s_p[0] = QUILT; s_p[1] = P(.piece = 100, .lead = -1, .from = 1003, .pieces = 1); run("music + a click of 2 ms", 2, c, 3000); whole(0, 1300); whole(1, 0); AG_CHECK_INT(s_k.dry, 0);
        /* the music goes and the other stays; and it is gone in the middle of the sound */
        s_p[0] = P(.piece = 256, .lead = 23, .work = 3000, .killed = 1500); s_p[1] = PCMPLAY; run("the music ends, a player stays", 2, c, 3000); whole(1, 4096); AG_CHECK(s_k.dry <= 1);
        /* one that writes and then does something else for a while, four times */
        s_p[0] = QUILT; s_p[1] = P(.piece = 2048, .lead = 0, .work = 400000, .pieces = 6); run("music + now and then", 2, c, 3000); whole(0, 1300); whole(1, 0); AG_CHECK(s_k.dry <= 1);
    }
    printf("pcmmix: %d checks, %d failed\n", ag_test_checks, ag_test_failures);
    return ag_test_failures != 0;
}
