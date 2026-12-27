/*
 * ArgonOS - the `midi` command (kernel private).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_CMD_MIDI_H
#define ARGON_CMD_MIDI_H

#include <argon/abi.h>

int ag_cmd_midi(int argc, char **argv);

/* shell.c: [midi] in SYSTEM.CFG, NULL to take it out. */
ag_err_t ag_shell_cfg_midi(const char *body);

#endif /* ARGON_CMD_MIDI_H */
