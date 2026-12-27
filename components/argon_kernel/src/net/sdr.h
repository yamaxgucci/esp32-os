/*
 * ArgonOS - the radio's raw samples, lent to one process (kernel private).
 *
 * The port (argon/port/sdr.h) records; this says whose the receiver is and
 * takes it back when that process is gone, however it went: it holds 32 KB
 * and the whole radio.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_NET_SDR_H
#define ARGON_NET_SDR_H

#include <argon/abi.h>
#include <argon/port/sdr.h>

#if AG_PORT_HAS_SDR
extern const ag_sdr_api_t ag_sdr_api_table;
void ag_sdr_proc_ended(ag_pid_t pid);
#else
static inline void ag_sdr_proc_ended(ag_pid_t pid) { (void)pid; }
#endif

#endif /* ARGON_NET_SDR_H */
