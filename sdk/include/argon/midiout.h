/*
 * ArgonOS - /dev/midiout: notes from a program to other programs and to
 * instruments outside.
 *
 * An open is one cord, from this program to one receiver: a program that has
 * /dev/midi open, the USB instrument, the Bluetooth one, or (the default) every
 * program there is but this one.  Write whole events of four bytes - status,
 * d1, d2, 0 - as /dev/midi gives them; they are heard at once, so the writer
 * keeps the time.
 *
 * A cord remembers what it holds down.  Close it, point it elsewhere or let the
 * program die, and the receiver is told to let go.
 *
 * 0xF8 clock, 0xFA start, 0xFB continue and 0xFC stop always go to instruments
 * outside, and to a program that has asked for them (AG_IOC_MIDI_CLOCK on its
 * /dev/midi): the others were written for notes and nothing else.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef ARGON_MIDIOUT_H
#define ARGON_MIDIOUT_H

#include <argon/abi.h>

#define AG_MIDIOUT_ALL     0u          /* every program that listens          */
#define AG_MIDIOUT_OUTSIDE 0x80000000u /* set in the id of what is no program */

typedef struct {
    uint32_t id;       /* a program's pid, or AG_MIDIOUT_OUTSIDE | which     */
    char     name[32]; /* ids do not outlive a restart: remember this one    */
} ag_midiout_to_t;

/* On /dev/midiout. */
#define AG_IOC_MIDIOUT_LIST AG_IOC(AG_DEV_INPUT, 16) /* arg: ag_midiout_to_t[], len: its bytes; returns how many */
#define AG_IOC_MIDIOUT_TO   AG_IOC(AG_DEV_INPUT, 17) /* arg: uint32_t id; -AG_ENODEV: there is none such now     */
/*
 * arg: uint32_t.  1: from now on keyboards are heard by this program only, 0:
 * by everyone again.  For a program that passes on what is played: a receiver
 * would otherwise hear each key twice, from the keyboard and from it.
 */
#define AG_IOC_MIDIOUT_KEYS AG_IOC(AG_DEV_INPUT, 18)

/* On /dev/midi.  arg: uint32_t, 1: give me 0xF8, 0xFA, 0xFB, 0xFC as well. */
#define AG_IOC_MIDI_CLOCK   AG_IOC(AG_DEV_INPUT, 19)

#endif /* ARGON_MIDIOUT_H */
