/*
 * ArgonOS - built-in shell.
 *
 * The shell is part of the kernel image rather than a program on the card, so
 * a board with no readable media still comes up to a prompt and can be
 * inspected.  That is the difference between a system that is degraded and one
 * that is bricked.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_SHELL_H
#define ARGON_SHELL_H

#include <stddef.h>

#include <argon/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Runs the read-eval-print loop on the console.  Does not return. */
void ag_shell_run(void);

/*
 * Start a second shell, bound to a session slot.
 *
 * It has its own working directory, its own line being edited and its own
 * screen, and it lives until the machine does.  There is one keyboard, so
 * only the prompt whose slot is in front reads it; the others sit still
 * with everything they had.
 */
ag_err_t ag_shell_start_in_slot(int slot);

/* The same, starting in a directory rather than at the root. */
ag_err_t ag_shell_start_in_slot_at(int slot, const char *cwd);

/* Executes one command line, as if it had been typed.  Returns the exit code. */
int ag_shell_execute(const char *line);

/*
 * Join a network and remember it in SYSTEM.CFG - what `wifi connect` does,
 * for a front end that is not the shell (NETUSB.AXE's page, through
 * api->usbnet).  `pass` NULL or empty on the network already written down
 * means the key already written down.  -AG_ENOSYS in a build with no radio.
 */
ag_err_t ag_shell_wifi_join(const char *ssid, const char *pass);

/*
 * Runs a shell command script (.bat / .cmd): each non-comment line is fed to
 * ag_shell_execute.  Not a DOS batch interpreter — no IF/GOTO/%1.  Returns the
 * exit code of the last command, or 1 if the file cannot be read.  Nesting is
 * bounded; deeper calls fail rather than blow the stack.
 */
int ag_shell_run_script(const char *path);

const char *ag_shell_cwd(void);

/*
 * Opens `path` through a SYSTEM.CFG [assoc] handler (builtin `edit` or an
 * .AXE).  Returns true when an association ran; false when there is none
 * (caller may fall back to a viewer).  Used by the built-in file manager.
 */
bool ag_shell_open_associated(const char *path);

/*
 * True when the operator pressed Ctrl+C during the command that is running now.
 * A command whose work is bounded need not ask; one that reads until the end of
 * a file has to, because a device has no end - `type d:\zero` would otherwise
 * be a machine that has to be reset.
 */
bool ag_shell_interrupted(void);

/* Clears the flag after a command has handled Ctrl+C (e.g. cancel a copy). */
void ag_shell_clear_interrupted(void);

/* Expects an already canonical absolute path; the caller checks it exists. */
ag_err_t ag_shell_set_cwd(const char *path);

/*
 * Renders a POSIX path the way DOS would have: /sd/apps becomes A:\APPS.
 * Presentation only - the kernel deals exclusively in POSIX paths.
 */
void ag_shell_dos_path(const char *posix_path, char *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* ARGON_SHELL_H */
