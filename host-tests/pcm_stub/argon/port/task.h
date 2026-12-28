/* ArgonOS port, for host-tests/test_pcmmix.c: the test is what is behind it.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PCM_STUB_TASK_H
#define PCM_STUB_TASK_H
#include <stdint.h>
typedef uint32_t ag_port_ticks_t;
typedef void *ag_port_task_t;
#define AG_PORT_FOREVER UINT32_MAX
static inline ag_port_ticks_t ag_port_ms_to_ticks(uint32_t ms) { return ms; }
void ag_port_task_delay(ag_port_ticks_t t);
#endif
