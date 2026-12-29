/*
 * ArgonOS - MIDI as it arrives, and as a program reads it.
 *
 * Three spellings of the same notes: USB's four-byte event packets, Bluetooth's
 * timestamped ones, and the plain bytes of a cable.  Each becomes channel
 * messages here - status, d1, d2 - and a note-on of velocity 0 becomes the
 * note-off it means.  System messages (SysEx, clock, active sensing) are
 * stepped over: nothing above reads them.
 *
 * A source remembers what it is holding, so that a keyboard pulled out in the
 * middle of a chord can be let go of: ag_midi_src_release says the note-offs
 * the keyboard no longer can.
 *
 * Nothing here knows the chip or the kernel; host-tests/test_midi.c.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_DEV_MIDICORE_H
#define ARGON_DEV_MIDICORE_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*ag_midi_sink_fn)(void *ctx, uint8_t status, uint8_t d1,
                                uint8_t d2);

/* A byte stream with running status (a cable, and USB's single-byte packets). */
typedef struct {
    uint8_t status; /* the message being gathered; 0 = none known            */
    uint8_t have;   /* data bytes of it so far                               */
    uint8_t d1;
    bool    skip;   /* inside SysEx, or a system message nobody reads        */
} ag_midi_bytes_t;

typedef struct {
    ag_midi_sink_fn sink;
    void           *ctx;

    uint8_t  held[16][16]; /* a bit a note, by channel                       */
    uint16_t sustain, wheel, bend; /* channels where each is not at rest     */
    uint32_t events;       /* channel messages passed on                     */
    uint32_t bad;          /* packets or messages that made no sense         */

    ag_midi_bytes_t usb[16]; /* by cable                                     */
    struct {
        ag_midi_bytes_t m;
        bool            sysex; /* open across packets                        */
    } ble;
} ag_midi_src_t;

void ag_midi_src_init(ag_midi_src_t *s, ag_midi_sink_fn sink, void *ctx);

/* One finished channel message. */
void ag_midi_src_event(ag_midi_src_t *s, uint8_t status, uint8_t d1,
                       uint8_t d2);

/* What a USB transfer brought: whole four-byte packets, a cut one is dropped. */
void ag_midi_src_usb(ag_midi_src_t *s, const uint8_t *p, uint32_t len);

/* One BLE-MIDI packet, a notification's value. */
void ag_midi_src_ble(ag_midi_src_t *s, const uint8_t *p, uint32_t len);

/* The source is gone, or may have lost bytes: every note it holds goes off,
 * the pedal and the wheels go to rest, and a half-read message is forgotten. */
void ag_midi_src_release(ag_midi_src_t *s);

uint32_t ag_midi_src_held(const ag_midi_src_t *s);

/*
 * What one reader has not read yet.  A reader that stops reading must not come
 * back to a note whose note-off was thrown away, so a full queue is emptied and
 * says "all off" on every channel it has seen, and goes on from there.
 */
#define AG_MIDI_QUEUE 128u

typedef struct {
    uint8_t  ev[AG_MIDI_QUEUE][3];
    uint16_t r, n;
    uint16_t chans; /* channels that have sent anything                      */
    uint32_t lost;
} ag_midi_queue_t;

void ag_midi_queue_put(ag_midi_queue_t *q, uint8_t status, uint8_t d1,
                       uint8_t d2);
/* What was taken out of it never arrived, or it is full: the same emptying. */
void ag_midi_queue_lost(ag_midi_queue_t *q);
/* Fills whole four-byte events (status, d1, d2, 0); returns bytes. */
uint32_t ag_midi_queue_get(ag_midi_queue_t *q, uint8_t *out, uint32_t max);
/* The same for an instrument outside: USB's event packets, and one BLE-MIDI
 * packet of at most `max` bytes, stamped `ms`.  0 when there is nothing. */
uint32_t ag_midi_queue_usb(ag_midi_queue_t *q, uint8_t *out, uint32_t max);
uint32_t ag_midi_queue_ble(ag_midi_queue_t *q, uint8_t *out, uint32_t max,
                           uint32_t ms);

#endif /* ARGON_DEV_MIDICORE_H */
