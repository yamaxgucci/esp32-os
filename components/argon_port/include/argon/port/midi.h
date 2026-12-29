/*
 * ArgonOS port contract - a musical keyboard, by USB or by Bluetooth.
 *
 * The port finds the keyboard, keeps the link and hands up what it sends as it
 * was sent; src/dev/midiin.c reads the packets and gives programs /dev/midi.
 *
 * Every callback comes on the port's own task, one at a time for a source, and
 * must be short: ATTACH (data: the name, not terminated), then DATA (a USB
 * transfer's bytes, or one BLE-MIDI packet), LOST when bytes may have been
 * missed on the way, and GONE.
 *
 * USB, when AG_PORT_HAS_USB_HID is 1: nothing to call - the host in
 * argon/port/usb.h sees the plug.  Two keyboards at most, a unit each, and a
 * task that lives while one is plugged in.
 *
 * Bluetooth, when AG_PORT_HAS_BLE_CENTRAL is 1.  want() names the keyboard and
 * returns at once: from then on the port looks for it, connects, pairs if it is
 * asked to, and looks again when it goes away - nobody waits for it, the boot
 * included.  want(NULL) lets go.  It needs the radio (ag_port_bt_start) and
 * remembers the wish while the radio is off.  It makes way for every scan and
 * connection argon/port/bt.h and ble.h are asked for.  `name` finds a device
 * whose private address has changed since; NULL or "" does without.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_MIDI_H
#define ARGON_PORT_MIDI_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

#include <argon/port/ble.h>
#include <argon/port/usb.h>

typedef enum {
    AG_MIDI_ATTACH,
    AG_MIDI_DATA,
    AG_MIDI_LOST,
    AG_MIDI_GONE,
} ag_port_midi_ev_t;

typedef void (*ag_port_midi_fn)(uint32_t unit, ag_port_midi_ev_t ev,
                                const uint8_t *data, uint32_t len);

#if AG_PORT_HAS_USB_HID

#define AG_USBMIDI_UNITS 2

typedef struct {
    bool     present;
    uint16_t vid, pid;
    uint32_t inputs;    /* interfaces with notes, each an endpoint           */
    bool     output;    /* it takes notes as well                            */
    uint32_t transfers, errors;
    uint32_t stack_left; /* of the task, bytes                               */
} ag_port_usbmidi_status_t;

void ag_port_usbmidi_on_event(ag_port_midi_fn fn);
void ag_port_usbmidi_status(uint32_t unit, ag_port_usbmidi_status_t *out);

/*
 * Notes to it.  send() says there are some and returns at once; the port asks
 * for them through `fn` - inside send() or later on its own task - as USB's
 * four-byte packets, at most `max` bytes, until it is given none.  Asked with
 * no `data`: what it was given last never arrived.
 */
typedef uint32_t (*ag_port_midi_more_fn)(uint32_t unit, uint8_t *data, uint32_t max);
void ag_port_usbmidi_on_more(ag_port_midi_more_fn fn);
void ag_port_usbmidi_send(uint32_t unit);

#endif

#if AG_PORT_HAS_BLE_CENTRAL

typedef enum {
    AG_BLEMIDI_OFF = 0, /* nobody asked for, or the radio is off             */
    AG_BLEMIDI_LOOKING,
    AG_BLEMIDI_OPENING, /* connecting, pairing, finding where the notes are  */
    AG_BLEMIDI_OPEN,
} ag_blemidi_state_t;

typedef struct {
    ag_blemidi_state_t state;
    bool        wanted;
    uint8_t     addr[6];
    int         addr_type;
    uint32_t    packets;
    uint32_t    interval_us; /* the link's: the longest a note waits for air */
    bool        encrypted;
    bool        output;      /* it takes notes as well                       */
    uint32_t    tries;       /* connections that came to nothing             */
    const char *why;         /* the last one's reason, "" for none           */
} ag_port_blemidi_status_t;

void     ag_port_blemidi_on_event(ag_port_midi_fn fn);
void     ag_port_blemidi_want(const uint8_t addr[6], int addr_type,
                              const char *name);
void     ag_port_blemidi_status(ag_port_blemidi_status_t *out);
/* Notes to it: the most bytes one packet may have now (0: nobody there to take
 * them), and one BLE-MIDI packet, written without waiting for an answer. */
uint32_t ag_port_blemidi_room(void);
ag_err_t ag_port_blemidi_send(const uint8_t *data, uint32_t len);
/* As ag_port_ble_scan, but only what offers the BLE-MIDI service. */
ag_err_t ag_port_blemidi_scan(ag_port_ble_dev_t *out, uint32_t max,
                              uint32_t *found, uint32_t seconds);

#endif

#endif /* ARGON_PORT_MIDI_H */
