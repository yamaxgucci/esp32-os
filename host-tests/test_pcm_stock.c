/*
 * ag_pcm_stock.h against a mixer that is reckoned: a program with its own time,
 * and the mixer that takes from its queue, plays on without it and stands still.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>

/* so much of the system as the header wants */
#define AG_PCM_H
typedef int64_t ag_time_t;
typedef struct { uint64_t bytes_sent; uint32_t eagain_events, ring_used, ring_cap; } ag_audio_stats_t;
typedef struct { int fd; char path[32]; uint32_t rate, chunk_us; uint8_t channels, sink; ag_time_t next_due; } ag_pcm_t;
enum { AG_PCM_SINK_DEV = 0, AG_OK = 0, AG_IOC_AUDIO_GETSTATS = 1 };
static ag_audio_stats_t g_st;
typedef int ag_handle_t;
enum { AG_DEV_INPUT = 1 };
#define AG_IOC(a, b) ((a) << 8 | (b))
static int ag_getpid(void) { return 5; }
static int ag_dev_write(int h, const void *p, size_t n) { (void)h; (void)p; return (int)n; }
static int ag_dev_open(const char *p) { (void)p; return 3; }
static int ag_dev_close(int h) { (void)h; return 0; }
static int ag_dev_ioctl(int fd, int cmd, void *arg, size_t n) { (void)fd; (void)cmd; memcpy(arg, &g_st, n); return AG_OK; }
#include "../apps/common/pcm/ag_pcm_stock.h"
#include "../apps/common/pcm/ag_mixwait.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

enum { RATE = 22050, CHUNK = 192, PERIOD = 256, FB = 4 };
static const int32_t TURN = CHUNK * 1000000 / RATE, AHEAD = 3 * (CHUNK * 1000000 / RATE);
static int32_t        ahead_us;
static ag_pcm_t       o;
static ag_pcm_stock_t s;
static int64_t        now, played; /* us; when the mixer takes next */

/* the mixer's time comes: it takes a period, or what there is */
static void mixer(int64_t to)
{
    for (; played <= to; played += PERIOD * 1000000ll / RATE) {
        const uint32_t want = PERIOD * FB, got = g_st.ring_used < want ? g_st.ring_used : want;
        if (got < want) g_st.eagain_events++;
        g_st.ring_used -= got;
        g_st.bytes_sent += want;
    }
}
static void turn(void)
{
    if (now < o.next_due) now = o.next_due;
    mixer(now);
    const int late = now > o.next_due + TURN;
    (void)ag_pcm_stock_before(&o, &s);
    g_st.ring_used += CHUNK * FB;
    (void)ag_pcm_stock_after(&o, &s, ahead_us);
    o.next_due += TURN;
    ag_pcm_stock_pace(&o, &s, ahead_us, late);
}
static void begin(const char *path, uint32_t ready)
{
    memset(&s, 0, sizeof s); memset(&g_st, 0, sizeof g_st); memset(&o, 0, sizeof o);
    strcpy(o.path, path); o.fd = 1; o.rate = RATE; o.chunk_us = (uint32_t)TURN; o.channels = 2;
    g_st.ring_cap = 16384; g_st.ring_used = ready * FB;
    now = 0; played = 1000; ahead_us = ag_pcm_stock_ahead(&s, AHEAD);
}
static uint32_t holes(int turns) { const uint32_t h = s.holes; for (int i = 0; i < turns; i++) turn(); return s.holes - h; }

int main(void)
{
    /* in time and with something ready: nothing happens */
    begin("/dev/pcmmix", 3 * CHUNK);
    CHECK(holes(2000) == 0);
    CHECK(s.owe > -TURN && s.owe <= 0);

    /* nothing ready: what is missing is made up, and then there are no holes */
    begin("/dev/pcmmix", 0);
    (void)holes(200);
    CHECK(s.holes > 0);
    CHECK(holes(2000) == 0);

    /* the time was forgiven after a long wait: the same */
    begin("/dev/pcmmix", 3 * CHUNK);
    (void)holes(100);
    now += 60000; o.next_due = now;
    (void)holes(200);
    CHECK(holes(2000) == 0);

    /* the mixer stood still for 110 ms: what grew is let run out, with no hole */
    begin("/dev/pcmmix", 3 * CHUNK);
    (void)holes(100);
    played += 110000;
    CHECK(holes(40) == 0);
    CHECK(g_st.ring_used / FB > 2400);
    CHECK(holes(600) == 0);
    CHECK(g_st.ring_used / FB < 4 * CHUNK + PERIOD);
    printf("  after a pause of 110 ms the queue is back at %u ms\n", (unsigned)(g_st.ring_used / FB * 1000 / RATE));

    /* a note that was late asks for the same, and never for the last of it */
    begin("/dev/pcmmix", 3 * CHUNK);
    (void)holes(100);
    s.owe = 0; ag_pcm_stock_yield(&o, &s, 1500, 400, AHEAD); CHECK(s.owe == -18000);
    s.owe = 0; ag_pcm_stock_yield(&o, &s, 700, 2000, AHEAD); CHECK(s.owe < 0 && s.owe >= 26000 - 32000);
    s.owe = 0; ag_pcm_stock_yield(&o, &s, 300, 2000, AHEAD); CHECK(s.owe == 0);
    s.owe = 0; ag_pcm_stock_yield(&o, &s, 1500, -5, AHEAD); CHECK(s.owe == 0);

    /* another leads: more is kept ready, and then less again, both without a hole */
    begin("/dev/pcmmix", 3 * CHUNK);
    (void)holes(100);
    const uint32_t low = g_st.ring_used / FB;
    ahead_us = ag_pcm_stock_ahead(&s, 46000);
    CHECK(holes(400) == 0 && g_st.ring_used / FB > low + 200 && s.least > 700);
    ahead_us = ag_pcm_stock_ahead(&s, AHEAD);
    CHECK(holes(800) == 0 && g_st.ring_used / FB < 4 * CHUNK + PERIOD);

    /* another output tells of no queue: not known, and the time is left alone */
    static const char *const other[] = { "/dev/pcm0", "/dev/pcmusb", "/dev/pcmnull", "x", "" };
    for (int i = 0; i < 5; i++) {
        begin(other[i], 0);
        CHECK(ag_pcm_stock_before(&o, &s) == 0 && ag_pcm_stock_after(&o, &s, AHEAD) == -1);
        (void)holes(100);
        CHECK(s.holes == 0 && s.owe == 0 && o.next_due == 100 * (ag_time_t)TURN);
    }
    /* notes with a place, over the turn of the 14 bits and of the count itself */
    static const uint32_t from[] = { 0, 65000, 0xFFFFF000u };
    for (int i = 0; i < 3; i++) {
        static ag_mixwait_t w;
        w.n = 0;
        int      wrong = 0, played_n = 0;
        uint32_t at = from[i], p, e;
        for (int b = 0; b < 400; b++, at += 64) {
            if (b % 5 == 0 && b < 380) { /* sent 1000 frames early */
                uint8_t m[4];
                ag_mixpos_put(m, at + 1000);
                p = ag_mixstamp_place(ag_mixstamp(m), at);
                wrong += p > at + 1000 ? p - at - 1000 > 3 : at + 1000 - p > 3;
                wrong += !ag_mixwait_put(&w, p, at + 64, RATE, (uint32_t)b);
            }
            while (ag_mixwait_get(&w, at + 64, &p, &e)) { wrong += p - at >= 64 || (int)e != played_n * 5; played_n++; }
        }
        CHECK(wrong == 0 && played_n == 76 && w.n == 0);
        CHECK(!ag_mixwait_put(&w, at - 1, at + 64, RATE, 1)); /* its place has gone by */
        CHECK(!ag_mixwait_put(&w, at + 20000, at + 64, RATE, 1)); /* it means something else */
    }
    printf("pcm_stock: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
