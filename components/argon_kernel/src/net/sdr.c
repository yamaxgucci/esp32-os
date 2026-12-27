/*
 * ArgonOS - the radio's raw samples for applications (ABI 0.83).  See sdr.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "net/sdr.h"

#if AG_PORT_HAS_SDR

#include <stdbool.h>

#include <argon/power.h>
#include <argon/proc.h>

static volatile bool     s_held;
static volatile ag_pid_t s_owner;

static bool mine(void) { return s_held && s_owner == ag_proc_self(); }

static ag_err_t sdr_start(uint8_t channel)
{
    if (s_held) {
        return -AG_EBUSY;
    }
    ag_powerctl_bus_needed();
    /* named first: killed halfway through, it is still given back */
    s_owner = ag_proc_self();
    s_held = true;
    const ag_err_t err = ag_port_sdr_start(channel);
    if (err != AG_OK) {
        s_held = false;
    }
    return err;
}

static void sdr_stop(void)
{
    if (mine()) {
        ag_port_sdr_stop();
        s_held = false;
    }
}

static ag_err_t sdr_capture(uint32_t n, uint32_t msps, const uint32_t **iq)
{
    if (iq == NULL) {
        return -AG_EINVAL;
    }
    return mine() ? ag_port_sdr_capture(n, msps, iq, NULL) : -AG_EPERM;
}

void ag_sdr_proc_ended(ag_pid_t pid)
{
    if (s_held && s_owner == pid) {
        ag_port_sdr_stop();
        s_held = false;
    }
}

const ag_sdr_api_t ag_sdr_api_table = {
    .size = sizeof(ag_sdr_api_t),
    .start = sdr_start,
    .stop = sdr_stop,
    .capture = sdr_capture,
};

#endif /* AG_PORT_HAS_SDR */
