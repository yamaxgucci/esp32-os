/*
 * ArgonOS - MIDI from USB and Bluetooth: the packets, whole and damaged, what
 * a pulled plug lets go of, and the queue a program reads.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdlib.h>

#include "../components/argon_port/idf/src/usbmidi_desc.h"
#include "dev/midicore.h"

#include "test.h"

static uint8_t  s_got[512][3];
static uint32_t s_n;

static void sink(void *ctx, uint8_t st, uint8_t d1, uint8_t d2)
{
    (void)ctx;
    if (s_n < 512u) {
        s_got[s_n][0] = st; s_got[s_n][1] = d1; s_got[s_n][2] = d2;
    }
    s_n++;
}

static ag_midi_src_t s_src;

static void fresh(void)
{
    s_n = 0;
    ag_midi_src_init(&s_src, sink, NULL);
}

/* Is what came out exactly this list of (status, d1, d2)? */
static bool is(const uint8_t *want, uint32_t bytes)
{
    const bool ok = s_n * 3u == bytes && memcmp(s_got, want, bytes) == 0;
    if (!ok) {
        printf("  got %u:", (unsigned)s_n);
        for (uint32_t i = 0; i < s_n && i < 12u; i++) {
            printf(" %02x-%02x-%02x", s_got[i][0], s_got[i][1], s_got[i][2]);
        }
        printf("\n");
    }
    return ok;
}

#define BLE(...) do { const uint8_t p_[] = {__VA_ARGS__}; ag_midi_src_ble(&s_src, p_, sizeof(p_)); } while (0)
#define USB(...) do { const uint8_t p_[] = {__VA_ARGS__}; ag_midi_src_usb(&s_src, p_, sizeof(p_)); } while (0)
#define IS(...) do { const uint8_t w_[] = {__VA_ARGS__}; AG_CHECK(is(w_, sizeof(w_))); s_n = 0; } while (0)
#define NONE() do { AG_CHECK(s_n == 0u); s_n = 0; } while (0)

static void usb(void)
{
    fresh();
    USB(0x09, 0x90, 60, 100, 0x08, 0x80, 60, 64);
    IS(0x90, 60, 100, 0x80, 60, 64);
    USB(0x39, 0x91, 61, 1, 0xF9, 0x9F, 62, 2); /* other cables */
    IS(0x91, 61, 1, 0x9F, 62, 2);
    USB(0x09, 0x90, 60, 0); /* velocity 0 */
    IS(0x80, 60, 0);
    USB(0x0C, 0xC2, 5, 0x55, 0x0D, 0xD3, 9, 0xFF); /* padding not zero */
    IS(0xC2, 5, 0, 0xD3, 9, 0);
    USB(0x0E, 0xE0, 0, 96, 0x0A, 0xA0, 60, 7, 0x0B, 0xB0, 64, 127);
    IS(0xE0, 0, 96, 0xA0, 60, 7, 0xB0, 64, 127);
    /* SysEx, clock, sensing, common, filler */
    USB(0x04, 0xF0, 0x7E, 0x7F, 0x07, 9, 1, 0xF7, 0x0F, 0xF8, 0, 0, 0x0F, 0xFE, 0, 0,
        0x03, 0xF2, 1, 2, 0x05, 0xF6, 0, 0, 0, 0, 0, 0, 0x01, 1, 2, 3);
    NONE();
    AG_CHECK(s_src.bad == 0u);
    /* damaged: status against its code, a status where data should be, a cut
     * packet - and the next one is whole */
    USB(0x09, 0x80, 60, 1, 0x09, 0x90, 0x90, 1, 0x09, 60, 90, 1, 0x09, 0x90, 60);
    NONE();
    AG_CHECK(s_src.bad == 4u);
    ag_midi_src_usb(&s_src, NULL, 0);
    USB(0x09, 0x90, 1, 1);
    IS(0x90, 1, 1);
    /* an adapter that passes bytes, two cables at once, running status, a
     * clock in the middle, SysEx */
    USB(0x0F, 0x90, 0, 0, 0x1F, 0x81, 0, 0, 0x0F, 60, 0, 0, 0x1F, 10, 0, 0, 0x0F, 0xF8, 0, 0,
        0x0F, 99, 0, 0, 0x1F, 11, 0, 0, 0x0F, 61, 0, 0, 0x0F, 0, 0, 0);
    IS(0x90, 60, 99, 0x81, 10, 11, 0x80, 61, 0);
    USB(0x0F, 0xF0, 0, 0, 0x0F, 1, 0, 0, 0x0F, 2, 0, 0, 0x0F, 0xF7, 0, 0, 0x0F, 60, 0, 0,
        0x0F, 0xC0, 0, 0, 0x0F, 7, 0, 0, 0x0F, 8, 0, 0);
    IS(0xC0, 7, 0, 0xC0, 8, 0);
}

static void ble(void)
{
    fresh();
    BLE(0x80, 0x80, 0x90, 60, 100);
    IS(0x90, 60, 100);
    BLE(0x9A, 0xFF, 0x80, 60, 0); /* the timestamp looks like a reset */
    IS(0x80, 60, 0);
    /* several messages; running status bare and behind a timestamp */
    BLE(0x81, 0x90, 0x90, 60, 1, 61, 2, 0x91, 62, 3, 0x91, 0xB0, 64, 127, 0x92, 0xC1, 5, 6);
    IS(0x90, 60, 1, 0x90, 61, 2, 0x90, 62, 3, 0xB0, 64, 127, 0xC1, 5, 0, 0xC1, 6, 0);
    /* a clock inside running status does not end it */
    BLE(0x81, 0x90, 0x90, 60, 1, 0x91, 0xF8, 0x91, 61, 2);
    IS(0x90, 60, 1, 0x90, 61, 2);
    BLE(0x81, 0x90, 0xFE); /* active sensing alone */
    NONE();
    /* song position between running status messages */
    BLE(0x81, 0x90, 0x90, 60, 1, 0x91, 0xF2, 1, 2, 0x92, 61, 2);
    IS(0x90, 60, 1, 0x90, 61, 2);
    AG_CHECK(s_src.bad == 0u);

    /* SysEx in one packet, with notes on both sides */
    BLE(0x81, 0x90, 0x90, 60, 1, 0x91, 0xF0, 1, 2, 3, 0x92, 0xF7, 0x92, 0x90, 60, 0);
    IS(0x90, 60, 1, 0x80, 60, 0);
    /* over three packets, a clock in the middle, and a note in the last */
    BLE(0x81, 0x90, 0xF0, 0x7D, 1, 2);
    BLE(0x81, 3, 4, 5, 0x91, 0xF8, 6, 7);
    BLE(0x81, 60, 100, 0x92, 0xF7, 0x93, 0x90, 60, 100);
    IS(0x90, 60, 100);
    /* an end with no timestamp */
    BLE(0x81, 0x90, 0xF0, 1, 2);
    BLE(0x81, 3, 0xF7);
    BLE(0x81, 0x90, 0x80, 60, 0);
    IS(0x80, 60, 0);
    /* the end was lost: the next status is not */
    BLE(0x81, 0x90, 0xF0, 1, 2);
    BLE(0x81, 0x90, 0x90, 64, 9);
    IS(0x90, 64, 9);
    AG_CHECK(!s_src.ble.sysex);
    AG_CHECK(s_src.bad == 0u);

    /* damaged */
    ag_midi_src_ble(&s_src, NULL, 0);
    BLE(0x81);
    BLE(0x01, 0x90, 0x90, 60, 1);  /* no header                */
    BLE(0x81, 60, 100, 61);        /* the tail of nothing      */
    NONE();
    BLE(0x81, 0x90);               /* a timestamp and no more  */
    BLE(0x81, 0x90, 0x90);
    BLE(0x81, 0x90, 0x90, 60);     /* cut in the middle        */
    BLE(0x81, 0x90, 0x90, 60, 0x91, 0x90, 61, 5);
    IS(0x90, 61, 5);
    AG_CHECK(s_src.bad >= 6u);
    /* half a message does not join up with the next packet's */
    BLE(0x81, 0x90, 0x90, 60);
    BLE(0x81, 0x90, 62, 7);
    IS(0x90, 62, 7);
}

/* Nothing that comes in may break it, or leave it deaf afterwards. */
static void noise(void)
{
    uint8_t p[40];
    srand(1);
    for (int k = 0; k < 200000; k++) {
        const uint32_t n = (uint32_t)rand() % sizeof(p);
        uint8_t       *cut = malloc(n ? n : 1u); /* for a sanitizer to watch */
        for (uint32_t i = 0; i < n; i++) { cut[i] = (uint8_t)rand(); }
        if (k == 0) { fresh(); }
        s_n = 0;
        if (k & 1) { ag_midi_src_ble(&s_src, cut, n); } else { ag_midi_src_usb(&s_src, cut, n); }
        usbmidi_in_t in[2];
        AG_CHECK(usbmidi_find(cut, n, in, 2) <= 2u);
        free(cut);
        for (uint32_t i = 0; i < s_n; i++) {
            if (s_got[i][0] < 0x80u || s_got[i][0] >= 0xF0u || ((s_got[i][1] | s_got[i][2]) & 0x80u)) {
                AG_CHECK(!"a message that is not one");
            }
        }
    }
    ag_midi_src_release(&s_src);
    AG_CHECK(ag_midi_src_held(&s_src) == 0u);
    s_n = 0;
    BLE(0x81, 0x90, 0x90, 60, 1);
    USB(0x09, 0x90, 61, 1);
    IS(0x90, 60, 1, 0x90, 61, 1);
}

static void unplugged(void)
{
    fresh();
    USB(0x09, 0x90, 60, 1, 0x09, 0x95, 127, 1, 0x09, 0x90, 64, 1, 0x08, 0x80, 64, 0,
        0x0B, 0xB0, 64, 127, 0x0B, 0xB1, 1, 5, 0x0E, 0xE2, 0, 70);
    AG_CHECK(ag_midi_src_held(&s_src) == 2u);
    s_n = 0;
    ag_midi_src_release(&s_src);
    IS(0x80, 60, 0, 0xB0, 64, 0, 0xB1, 1, 0, 0xE2, 0, 64, 0x85, 127, 0);
    ag_midi_src_release(&s_src); /* once is enough */
    NONE();
    /* what was let go of by the keyboard is not said twice */
    USB(0x09, 0x90, 60, 1, 0x0B, 0xB0, 64, 127, 0x0B, 0xB0, 123, 0, 0x0B, 0xB0, 121, 0);
    s_n = 0;
    ag_midi_src_release(&s_src);
    NONE();
    /* and neither SysEx nor half a message outlives the plug */
    BLE(0x81, 0x90, 0xF0, 1);
    USB(0x0F, 0x90, 0, 0, 0x0F, 60, 0, 0);
    ag_midi_src_release(&s_src);
    USB(0x0F, 5, 0, 0);
    BLE(0x81, 5, 6);
    NONE();
}

static void queue(void)
{
    static ag_midi_queue_t q;
    uint8_t                b[AG_MIDI_QUEUE * 4u];
    memset(&q, 0, sizeof(q));
    AG_CHECK(ag_midi_queue_get(&q, b, sizeof(b)) == 0u);
    ag_midi_queue_put(&q, 0x90, 60, 1);
    ag_midi_queue_put(&q, 0x83, 61, 2);
    AG_CHECK(ag_midi_queue_get(&q, b, 3) == 0u);
    AG_CHECK(ag_midi_queue_get(&q, b, 7) == 4u);
    AG_CHECK(b[0] == 0x90 && b[1] == 60 && b[2] == 1 && b[3] == 0);
    AG_CHECK(ag_midi_queue_get(&q, b, sizeof(b)) == 4u && b[0] == 0x83);
    for (uint32_t i = 0; i < AG_MIDI_QUEUE; i++) { ag_midi_queue_put(&q, 0x90, (uint8_t)(i & 127u), 1); }
    AG_CHECK(q.n == AG_MIDI_QUEUE && q.lost == 0u);
    ag_midi_queue_put(&q, 0x80, 5, 0); /* one too many */
    AG_CHECK(q.lost == AG_MIDI_QUEUE);
    AG_CHECK(ag_midi_queue_get(&q, b, sizeof(b)) == 20u); /* channels 0 and 3 */
    static const uint8_t want[] = { 0xB0, 64, 0, 0, 0xB0, 123, 0, 0, 0xB3, 64, 0, 0, 0xB3, 123, 0, 0, 0x80, 5, 0, 0 };
    AG_CHECK(memcmp(b, want, sizeof(want)) == 0);
}

static void descriptors(void)
{
    /* a keyboard with sound, MIDI (1.0, then 2.0 as another setting) and HID */
    static const uint8_t k[] = {
        9, 2, 0, 0, 4, 1, 0, 0x80, 50,
        9, 4, 0, 0, 0, 1, 1, 0, 0,  9, 0x24, 1, 0, 1, 9, 0, 1, 1,
        9, 4, 1, 1, 1, 1, 2, 0, 0,  9, 5, 0x01, 0x09, 0xC0, 0, 1, 0, 0,
        9, 4, 2, 0, 2, 1, 3, 0, 0,  7, 0x24, 1, 0, 1, 7, 0,
        9, 5, 0x02, 2, 64, 0, 0, 0, 0,  5, 0x25, 1, 1, 1,
        9, 5, 0x82, 2, 64, 0, 0, 0, 0,  5, 0x25, 1, 1, 3,
        9, 4, 2, 1, 2, 1, 3, 0, 0,  9, 5, 0x83, 2, 64, 0, 0, 0, 0,
        9, 4, 3, 0, 1, 3, 1, 1, 0,  7, 5, 0x84, 3, 8, 0, 10,
        9, 4, 4, 0, 1, 1, 3, 0, 0,  7, 5, 0x85, 3, 16, 0, 1,
    };
    usbmidi_in_t in[2];
    AG_CHECK(usbmidi_find(k, sizeof(k), in, 2) == 2u);
    AG_CHECK(in[0].itf == 2 && in[0].ep == 0x82 && in[0].mps == 64);
    AG_CHECK(in[1].itf == 4 && in[1].ep == 0x85 && in[1].mps == 16);
    AG_CHECK(usbmidi_find(k, sizeof(k), in, 1) == 1u);
    for (uint32_t n = 0; n < sizeof(k); n++) { /* cut anywhere */
        uint8_t *c = malloc(n ? n : 1u);
        memcpy(c, k, n);
        AG_CHECK(usbmidi_find(c, n, in, 2) <= 2u);
        free(c);
    }
    static const uint8_t loop[] = { 9, 4, 0, 0, 1, 1, 3, 0, 0, 0, 5, 0x81, 2, 64, 0, 0 };
    AG_CHECK(usbmidi_find(loop, sizeof(loop), in, 2) == 0u);
}

void run_midi_tests(void);
void run_midi_tests(void)
{
    usb();
    ble();
    noise();
    unplugged();
    queue();
    descriptors();
}
