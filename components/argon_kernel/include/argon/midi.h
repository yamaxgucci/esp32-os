/*
 * ArgonOS - /dev/midi, the one place notes come from (src/dev/midiin.c).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_MIDI_H
#define ARGON_MIDI_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>
#include <argon/port/config.h>

#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN

enum { AG_MIDI_FROM_USB0 = 0, AG_MIDI_FROM_USB1, AG_MIDI_FROM_BLE, AG_MIDI_FROM_VIRT, AG_MIDI_SOURCES };

typedef struct {
    bool     present;
    char     name[32];
    uint32_t events, held, bad;
} ag_midi_info_t;

ag_err_t ag_midi_init(void); /* registers the device; before any USB host    */
void     ag_midi_info(uint32_t source, ag_midi_info_t *out);
uint32_t ag_midi_readers(uint32_t *lost);

/* /dev/midiout, as `midi` in the shell shows it.  False: no such cord. */
#define AG_MIDI_CORDS 12
typedef struct {
    int32_t  pid;
    uint32_t to; /* argon/midiout.h */
    uint32_t events, held;
    bool     keys; /* its program alone hears the keyboards */
} ag_midi_cord_t;
bool ag_midi_cord(uint32_t i, ag_midi_cord_t *out);

/* A note of the shell's own (`midi note`), to every reader. */
void     ag_midi_inject(uint8_t status, uint8_t d1, uint8_t d2);

/* `[midi] keyboard` in SYSTEM.CFG: starts the radio and asks for it, without
 * waiting.  False when none is written there. */
bool     ag_midi_ble_configured(void);
void     ag_midi_ble_boot(void);

#endif

#endif /* ARGON_MIDI_H */
