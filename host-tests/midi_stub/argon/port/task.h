/* ArgonOS port, for host-tests/test_midiout.c: the test is what is behind it.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MIDI_STUB_TASK_H
#define MIDI_STUB_TASK_H
#include <stdint.h>
typedef uint32_t ag_port_ticks_t;
typedef void *ag_port_task_t;
#define AG_PORT_FOREVER UINT32_MAX
#endif
