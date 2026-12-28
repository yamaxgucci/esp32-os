/* ArgonOS port, for host-tests/test_midiout.c: the test is what is behind it.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MIDI_STUB_SYNC_H
#define MIDI_STUB_SYNC_H
#include <stdbool.h>
#include <argon/port/task.h>
typedef struct midi_stub_mutex *ag_port_mutex_t;
ag_port_mutex_t ag_port_mutex_new(void);
bool ag_port_mutex_take(ag_port_mutex_t m, ag_port_ticks_t t);
bool ag_port_mutex_give(ag_port_mutex_t m);
#endif
