/*
 * ArgonOS port contract - raw samples from the radio's own receiver.
 *
 * Not frames (wifimon.h) and not a network: what the converter behind the
 * antenna saw, before any modem looked at it.  The chip records a burst into a
 * bank of memory it owns while recording; there is no stream here, only
 * snapshots with gaps between them.  Receive only.
 *
 * The radio must be off: this starts it by itself, without the network above
 * it, and gives back all the memory it took.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_SDR_H
#define ARGON_PORT_SDR_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

#include "sdkconfig.h"

#if defined(CONFIG_ARGON_SDR) && CONFIG_ARGON_SDR
#define AG_PORT_HAS_SDR 1
#else
#define AG_PORT_HAS_SDR 0
#endif

/* Take the receiver, centred on a Wi-Fi channel (1..13), and give it back.
 * What the errors mean: ag_sdr_api_t (argon/abi.h). */
ag_err_t ag_port_sdr_start(uint8_t channel);
void     ag_port_sdr_stop(void);
/* Whether it is taken: Wi-Fi cannot start then. */
#if AG_PORT_HAS_SDR
bool ag_port_sdr_busy(void);
#else
static inline bool ag_port_sdr_busy(void) { return false; }
#endif

/*
 * Record `n` samples (256..AG_SDR_MAX_SAMPLES) at 80, 40 or 16 million a
 * second.  *out stays valid until the next capture.  *us is how long the
 * recording took by the clock - the check that the rate is what it says.
 * -AG_ETIMEDOUT: the recorder never finished.  -AG_EIO: it finished and the
 * memory was not written exactly from the first word to the last.
 */
ag_err_t ag_port_sdr_capture(uint32_t n, uint32_t msps, const uint32_t **out,
                             uint32_t *us);

#endif /* ARGON_PORT_SDR_H */
