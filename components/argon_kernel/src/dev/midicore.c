/*
 * ArgonOS - MIDI as it arrives, and as a program reads it.  See midicore.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "midicore.h"

#include <string.h>

/* Data bytes of a channel message. */
static uint8_t data_of(uint8_t status)
{
    const uint8_t hi = status & 0xF0u;
    return (hi == 0xC0u || hi == 0xD0u) ? 1u : 2u;
}

void ag_midi_src_init(ag_midi_src_t *s, ag_midi_sink_fn sink, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->sink = sink;
    s->ctx = ctx;
}

static void mark(uint16_t *set, uint8_t ch, bool on)
{
    *set = on ? (uint16_t)(*set | 1u << ch) : (uint16_t)(*set & ~(1u << ch));
}

void ag_midi_src_event(ag_midi_src_t *s, uint8_t status, uint8_t d1, uint8_t d2)
{
    if (status < 0x80u || status >= 0xF0u || ((d1 | d2) & 0x80u)) {
        s->bad++;
        return;
    }
    const uint8_t ch = status & 0x0Fu;
    uint8_t       hi = status & 0xF0u;
    if (hi == 0x90u && d2 == 0u) {
        hi = 0x80u;
        status = (uint8_t)(hi | ch);
    }
    switch (hi) {
    case 0x80u: s->held[ch][d1 >> 3] &= (uint8_t)~(1u << (d1 & 7u)); break;
    case 0x90u: s->held[ch][d1 >> 3] |= (uint8_t)(1u << (d1 & 7u)); break;
    case 0xB0u:
        if (d1 == 64u) {
            mark(&s->sustain, ch, d2 >= 64u);
        } else if (d1 == 1u) {
            mark(&s->wheel, ch, d2 != 0u);
        } else if (d1 == 121u) { /* reset all controllers */
            mark(&s->sustain, ch, false);
            mark(&s->wheel, ch, false);
            mark(&s->bend, ch, false);
        } else if (d1 == 120u || d1 >= 123u) { /* all sound, all notes off */
            memset(s->held[ch], 0, sizeof(s->held[ch]));
        }
        break;
    case 0xC0u:
    case 0xD0u: d2 = 0u; break;
    case 0xE0u: mark(&s->bend, ch, d1 != 0u || d2 != 64u); break;
    default: break;
    }
    s->events++;
    s->sink(s->ctx, status, d1, d2);
}

/* One data byte of the message being gathered; running status stays. */
static void data_byte(ag_midi_src_t *s, ag_midi_bytes_t *m, uint8_t b)
{
    if (m->skip) {
        return;
    }
    if (m->status == 0u) {
        s->bad++;
        return;
    }
    if (m->have == 0u && data_of(m->status) == 2u) {
        m->d1 = b;
        m->have = 1u;
        return;
    }
    if (m->have == 0u) {
        ag_midi_src_event(s, m->status, b, 0u);
    } else {
        ag_midi_src_event(s, m->status, m->d1, b);
    }
    m->have = 0u;
}

static void channel_status(ag_midi_bytes_t *m, uint8_t b)
{
    m->status = b;
    m->have = 0u;
    m->skip = false;
}

static void byte(ag_midi_src_t *s, ag_midi_bytes_t *m, uint8_t b)
{
    if (b >= 0xF8u) {
        return; /* real time: may stand anywhere, changes nothing */
    }
    if (b >= 0xF0u) { /* SysEx or common: its data is not ours, and running
                       * status does not survive it */
        m->status = 0u;
        m->have = 0u;
        m->skip = b != 0xF7u;
        return;
    }
    if (b & 0x80u) {
        channel_status(m, b);
        return;
    }
    data_byte(s, m, b);
}

void ag_midi_src_usb(ag_midi_src_t *s, const uint8_t *p, uint32_t len)
{
    if (len & 3u) {
        s->bad++;
    }
    for (; len >= 4u; len -= 4u, p += 4) {
        const uint8_t cin = p[0] & 0x0Fu;
        if (cin >= 0x8u && cin <= 0xEu) {
            if (p[1] >> 4 != cin) {
                s->bad++;
                continue;
            }
            /* the third byte of a two-byte message is padding, whatever it is */
            ag_midi_src_event(s, p[1], p[2], data_of(p[1]) == 2u ? p[3] : 0u);
        } else if (cin == 0xFu) {
            /* A byte by itself: a clock, or an adapter that passes its cable
             * on without looking.  Read as the cable it is. */
            byte(s, &s->usb[p[0] >> 4], p[1]);
        }
        /* 0 is what some fill the rest of a packet with, 1 is reserved, 2..7
         * are system common and SysEx */
    }
}

/*
 * BLE-MIDI 1.0: a header byte, then messages, each behind a timestamp byte.
 * A byte with the top bit set is a timestamp unless one has just been read, and
 * then it is a status.  A message may leave out its status, and then its
 * timestamp too.  SysEx runs on into the next packets, whose data then follows
 * the header at once; its end has a timestamp as well.
 *
 * The timestamps themselves are not kept: a note is played when it arrives.
 */
void ag_midi_src_ble(ag_midi_src_t *s, const uint8_t *p, uint32_t len)
{
    ag_midi_bytes_t *m = &s->ble.m;
    if (len < 2u || !(p[0] & 0x80u)) {
        s->bad++;
        return;
    }
    m->have = 0u; /* only SysEx crosses from packet to packet */
    m->skip = s->ble.sysex;
    bool stamp = false, open = false; /* open: something here may go on bare */
    for (uint32_t i = 1; i < len; i++) {
        const uint8_t b = p[i];
        if ((b & 0x80u) && !stamp) {
            if (b == 0xF7u && s->ble.sysex && i + 1u == len) {
                s->ble.sysex = m->skip = false; /* an end with no timestamp */
                break;
            }
            if (m->have != 0u) { /* a message cut short */
                m->have = 0u;
                s->bad++;
            }
            stamp = true;
            continue;
        }
        if (b & 0x80u) {
            stamp = false;
            if (b >= 0xF8u) {
                continue;
            }
            s->ble.sysex = b == 0xF0u;
            if (b >= 0xF0u) { /* unlike a cable, running status outlives it */
                m->skip = b != 0xF7u;
                m->have = 0u;
            } else {
                channel_status(m, b);
            }
            open = true;
            continue;
        }
        /*
         * Data.  Behind a timestamp it is running status, which ends any
         * system message before it; the status is let to come from an earlier
         * packet, which the standard does not do and costs nothing.  With no
         * timestamp and nothing before it in the packet it is the rest of
         * something whose start was never heard.
         */
        if (stamp && !s->ble.sysex) {
            m->skip = false;
            open = true;
        }
        stamp = false;
        if (!open && !s->ble.sysex) {
            s->bad++;
            continue;
        }
        data_byte(s, m, b);
    }
    if (m->have != 0u) {
        m->have = 0u;
        s->bad++;
    }
}

void ag_midi_src_release(ag_midi_src_t *s)
{
    for (uint8_t ch = 0; ch < 16u; ch++) {
        const uint8_t cc = (uint8_t)(0xB0u | ch);
        for (uint8_t n = 0; n < 128u; n++) {
            if (s->held[ch][n >> 3] >> (n & 7u) & 1u) {
                s->sink(s->ctx, (uint8_t)(0x80u | ch), n, 0u);
            }
        }
        if (s->sustain >> ch & 1u) { s->sink(s->ctx, cc, 64u, 0u); }
        if (s->wheel >> ch & 1u) { s->sink(s->ctx, cc, 1u, 0u); }
        if (s->bend >> ch & 1u) { s->sink(s->ctx, (uint8_t)(0xE0u | ch), 0u, 64u); }
    }
    memset(s->held, 0, sizeof(s->held));
    s->sustain = s->wheel = s->bend = 0u;
    memset(s->usb, 0, sizeof(s->usb));
    memset(&s->ble, 0, sizeof(s->ble));
}

uint32_t ag_midi_src_held(const ag_midi_src_t *s)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < sizeof(s->held); i++) {
        for (uint8_t b = s->held[i / 16u][i % 16u]; b; b &= (uint8_t)(b - 1u)) {
            n++;
        }
    }
    return n;
}

static void put(ag_midi_queue_t *q, uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t *e = q->ev[(q->r + q->n++) % AG_MIDI_QUEUE];
    e[0] = status; e[1] = d1; e[2] = d2;
}

void ag_midi_queue_lost(ag_midi_queue_t *q)
{
    q->lost += q->n;
    q->n = 0;
    for (uint8_t ch = 0; ch < 16u; ch++) {
        if (q->chans >> ch & 1u) {
            put(q, (uint8_t)(0xB0u | ch), 64u, 0u);
            put(q, (uint8_t)(0xB0u | ch), 123u, 0u);
        }
    }
}

void ag_midi_queue_put(ag_midi_queue_t *q, uint8_t status, uint8_t d1,
                       uint8_t d2)
{
    if (q->n == AG_MIDI_QUEUE) {
        ag_midi_queue_lost(q);
    }
    if (status < 0xF0u) {
        q->chans |= (uint16_t)(1u << (status & 0x0Fu));
    }
    put(q, status, d1, d2);
}

uint32_t ag_midi_queue_get(ag_midi_queue_t *q, uint8_t *out, uint32_t max)
{
    uint32_t got = 0;
    for (; q->n > 0u && got + 4u <= max; got += 4u, q->n--) {
        memcpy(out + got, q->ev[q->r], 3);
        out[got + 3u] = 0u;
        q->r = (uint16_t)((q->r + 1u) % AG_MIDI_QUEUE);
    }
    return got;
}

uint32_t ag_midi_queue_usb(ag_midi_queue_t *q, uint8_t *out, uint32_t max)
{
    uint32_t got = 0;
    uint8_t  e[4];
    while (got + 4u <= max && ag_midi_queue_get(q, e, 4u) != 0u) {
        out[got] = (uint8_t)(e[0] >> 4); /* cable 0; 0xF is a byte by itself */
        out[got + 1u] = e[0];
        out[got + 2u] = e[1];
        out[got + 3u] = e[2];
        got += 4u;
    }
    return got;
}

uint32_t ag_midi_queue_ble(ag_midi_queue_t *q, uint8_t *out, uint32_t max,
                           uint32_t ms)
{
    uint32_t got = 0;
    if (q->n == 0u || max < 5u) {
        return 0u;
    }
    out[got++] = (uint8_t)(0x80u | (ms >> 7 & 0x3Fu));
    while (q->n > 0u) {
        const uint8_t *e = q->ev[q->r];
        const uint32_t n = e[0] >= 0xF0u ? 0u : data_of(e[0]);
        if (got + 2u + n > max) {
            break;
        }
        out[got++] = (uint8_t)(0x80u | (ms & 0x7Fu));
        memcpy(out + got, e, n + 1u);
        got += n + 1u;
        q->r = (uint16_t)((q->r + 1u) % AG_MIDI_QUEUE);
        q->n--;
    }
    return got;
}
