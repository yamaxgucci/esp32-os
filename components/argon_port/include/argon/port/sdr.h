/*
 * ArgonOS port contract - raw samples from the radio's own receiver.
 *
 * Not frames (wifimon.h) and not a network: what the converter behind the
 * antenna saw, before any modem looked at it.  The chip records a burst into a
 * bank of memory it owns while recording; there is no stream here, only
 * snapshots with gaps between them.  Receive only.
 *
 * The radio must be started (ag_port_wifi_start) and is taken away from
 * whatever it was doing.  -AG_ENOSYS in a build without it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_SDR_H
#define ARGON_PORT_SDR_H

#include <stdint.h>

#include <argon/abi.h>

#include "sdkconfig.h"

#if defined(CONFIG_ARGON_SDR) && CONFIG_ARGON_SDR
#define AG_PORT_HAS_SDR 1
#else
#define AG_PORT_HAS_SDR 0
#endif

#define AG_SDR_MAX_SAMPLES 16380u

/* One sample is one word: I in bits 0-9, Q in bits 10-19, both signed. */
static inline int ag_sdr_i(uint32_t w) { return (int)(w << 22) >> 22; }
static inline int ag_sdr_q(uint32_t w) { return (int)(w << 12) >> 22; }

/* Take the receiver, centred on a Wi-Fi channel (1..13), and give it back. */
ag_err_t ag_port_sdr_start(uint8_t channel);
void     ag_port_sdr_stop(void);

/*
 * Record `n` samples (256..AG_SDR_MAX_SAMPLES) at 80, 40 or 16 million a
 * second.  *out stays valid until the next capture.  The memory past the
 * samples is checked for a little way and left alone.  *us is how long the
 * recording took by the clock - the check that the rate is what it says.
 * -AG_ETIMEDOUT: the recorder never finished.  -AG_EIO: it finished and the
 * memory was not written exactly from the first word to the last.
 */
ag_err_t ag_port_sdr_capture(uint32_t n, uint32_t msps, const uint32_t **out,
                             uint32_t *us);

/*
 * The recorder's memory is this build's for good, and a capture of up to
 * AG_SDR_SPARE_AFTER samples leaves most of it untouched: *bytes of it, for
 * the caller to keep things in between captures.  Not during one, and not
 * from another task: the CPU does not have this memory while it records.
 */
#define AG_SDR_SPARE_AFTER 4096u
void *ag_port_sdr_spare(uint32_t *bytes);

#endif /* ARGON_PORT_SDR_H */
