/* ArgonOS port, for host-tests/test_midiout.c: the test is what is behind it.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MIDI_STUB_MEM_H
#define MIDI_STUB_MEM_H
#include <stddef.h>
#define AG_MEM_FAST 1u
#define AG_MEM_SLOW 2u
#define AG_MEM_BYTE 4u
void *ag_port_alloc(size_t n, unsigned caps);
void  ag_port_free(void *p);
#endif
