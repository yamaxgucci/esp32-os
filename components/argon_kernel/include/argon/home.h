/*
 * ArgonOS - the home program: what a slot shows when nothing else is in it.
 *
 * A launcher is installed by one small file and is otherwise a program like
 * any other.  HOME.CFG on the card, or else on C:, says which:
 *
 *     program = A:\GLIDE.AXE
 *
 * With it that program starts after AUTOEXEC, comes back when another ends,
 * and is where a pull up from the bottom edge leads out of any program.  No
 * file, no such program, or no card: none of this happens, and the slot shows
 * its prompt.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_HOME_H
#define ARGON_HOME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <argon/abi.h>

/* From the shell. */
bool ag_home_boot(void);                             /* it is to start: before AUTOEXEC */
bool ag_home_take(int slot, char *out, size_t cap);  /* a line to run in slot  */
void ag_home_failed(void);                           /* that line did not run  */
int  ag_home_command(int argc, char **argv);         /* `home`                 */

/* From the console's event path: true when the event goes no further. */
bool ag_home_pointer(ag_event_t *ev);

/*
 * What the finger asked for, and looking whether there is a home program.
 * From the prompt, every time round: it idles while a program is in front, and
 * it has the stack for a filesystem, which the supervisor has not (a CYD went
 * down on that, 31 Dec 2026).  True when home waits for the slot.
 */
bool ag_home_service(void);

/* From the process table. */
void ag_home_started(void);
void ag_home_ended(int slot, ag_pid_t pid, const char *path);

#endif /* ARGON_HOME_H */
