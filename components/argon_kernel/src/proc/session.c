/*
 * ArgonOS - session slots (per-slot shell + optional app) and system shell.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/home.h>
#include <argon/session.h>

#include <stdio.h>
#include <string.h>

#include <argon/console.h>
#include <argon/display.h>
#include <argon/log.h>
#include <argon/proc.h>
#include <argon/screen.h>

#include "proc/supervisor.h"

#include <argon/port/mem.h>
#include <argon/port/time.h>
#include <argon/port/task.h>

/*
 * How long the second Ctrl+backslash has to arrive in.
 *
 * A second, until it was measured against the case it exists for.  An
 * application that will not stop is usually one that is also printing,
 * and the console was carrying eleven lines a second of it - each line
 * repainting the screen, so nine kilobytes a second on a line that
 * holds eleven.  Keystrokes queue behind that.  Two presses eight
 * hundred milliseconds apart were seen more than a second apart, the
 * second counted as another first, and the board printed its offer
 * again instead of taking it - which from a chair is the board
 * ignoring you twice.
 *
 * Three seconds.  The cost is that two separate visits to the system
 * shell within three seconds stop an application; the board says
 * whose name it is about to take before it takes it, which is the
 * other half of this change.
 */
#define AG_BREAKIN_DOUBLE_US 3000000ll

/*
 * A slot is a stack, not a process.
 *
 * `pid` is whoever is on top - the one with the keyboard, the console and the
 * screen - and AG_PID_KERNEL means the slot's own shell.  `under[]` holds the
 * ones it was started from, deepest first, each waiting to be top again.
 *
 * It has to be a stack because of what a process starting a process means:
 * the console and the keyboard belong to the top of this slot, so a child has
 * to be able to take them from its parent without taking a slot of its own -
 * and give them straight back.  A child sent to some other free slot instead
 * is a child with the screen and no keyboard, which is what this was before.
 */
typedef struct {
    ag_pid_t pid;
    char     name[32];
    ag_pid_t under[AG_SESSION_DEPTH];
    char     under_name[AG_SESSION_DEPTH][32];
    uint8_t  nunder;
    char     cwd[AG_PATH_MAX];
} slot_t;

/* cwd[] is large; keep the table out of scarce internal DRAM. */
static slot_t  *s_slots;
static slot_t  *s_sys;
static int      s_focused = 0; /* boot: user slot 1 (index 0) */
static int      s_last_user_slot = 0;
static ag_pid_t s_last_user = AG_PID_KERNEL;
static int64_t  s_last_breakin_us;

/* Both ends of a focus change have to hear about it; defined below. */
static void notify_focus(ag_pid_t prev_pid, ag_pid_t next_pid);

static void cwd_set_default(char *cwd, size_t n)
{
    strncpy(cwd, "/", n - 1);
    cwd[n - 1] = '\0';
}

static bool is_user_slot(int slot)
{
    return slot >= 0 && slot < AG_SESSION_SLOTS;
}

static ag_pid_t slot_pid(int slot)
{
    if (slot == AG_SESSION_SYSTEM) {
        return AG_PID_KERNEL;
    }
    if (!is_user_slot(slot) || s_slots == NULL) {
        return AG_PID_KERNEL;
    }
    return s_slots[slot].pid;
}

void ag_session_init(void)
{
    if (s_slots == NULL) {
        s_slots = (slot_t *)ag_port_calloc(
            AG_SESSION_SLOTS, sizeof(slot_t),
            AG_MEM_SLOW | AG_MEM_BYTE);
    }
    if (s_sys == NULL) {
        s_sys = (slot_t *)ag_port_calloc(1, sizeof(slot_t),
                                           AG_MEM_SLOW | AG_MEM_BYTE);
    }
    if (s_slots == NULL || s_sys == NULL) {
        /* Last resort: internal DRAM (boot must not proceed half-init). */
        if (s_slots == NULL) {
            s_slots = (slot_t *)ag_port_calloc(
                AG_SESSION_SLOTS, sizeof(slot_t),
                AG_MEM_FAST | AG_MEM_BYTE);
        }
        if (s_sys == NULL) {
            s_sys = (slot_t *)ag_port_calloc(
                1, sizeof(slot_t), AG_MEM_FAST | AG_MEM_BYTE);
        }
    }
    if (s_slots == NULL || s_sys == NULL) {
        ag_log(AG_LOG_ERROR, "session", "no memory for session slots");
        abort();
    }

    memset(s_slots, 0, AG_SESSION_SLOTS * sizeof(slot_t));
    memset(s_sys, 0, sizeof(*s_sys));
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        cwd_set_default(s_slots[i].cwd, sizeof(s_slots[i].cwd));
    }
    cwd_set_default(s_sys->cwd, sizeof(s_sys->cwd));
    strncpy(s_sys->name, "system", sizeof(s_sys->name) - 1);

    s_focused = 0;
    s_last_user_slot = 0;
    s_last_user = AG_PID_KERNEL;
    s_last_breakin_us = 0;
    /*
     * The screen the console already has is this slot's.
     *
     * Everything printed since power-on - the boot report, what the drivers
     * had to say - was written by whoever holds the focus now, and that is
     * slot 1.  Without this the console goes on believing that screen is the
     * system's, and the first return to slot 1 hands it a blank one.
     */
    if (ag_console_ready()) {
        (void)ag_console_adopt_slot(s_focused);
    }
    (void)ag_proc_set_foreground(AG_PID_KERNEL);
}

int ag_session_focused(void) { return s_focused; }

bool ag_session_is_system(void) { return s_focused == AG_SESSION_SYSTEM; }

int ag_session_display_number(int slot)
{
    if (!is_user_slot(slot)) {
        return 0;
    }
    return slot + 1;
}

ag_pid_t ag_session_focused_pid(void) { return slot_pid(s_focused); }

bool ag_session_shell_owns_keyboard(void)
{
    if (s_focused == AG_SESSION_SYSTEM) {
        return true;
    }
    return is_user_slot(s_focused) && s_slots[s_focused].pid == AG_PID_KERNEL;
}

int ag_session_slot_of(ag_pid_t pid)
{
    if (pid == AG_PID_KERNEL) {
        return -1;
    }
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        if (s_slots[i].pid == pid) {
            return i;
        }
    }
    return -1;
}

/*
 * proc->then (ABI 0.79): command lines a slot's prompt runs once the process
 * that left them has ended.  Each is allocated while it waits and freed when
 * taken, so a board that never uses them pays nothing, and one that does pays
 * a line's bytes - the CYD has a couple of kilobytes to spare while the Mega
 * Drive runs, and the file manager's line to start itself again waits there
 * all that time.
 */
typedef struct {
    int8_t   slot;
    ag_pid_t owner; /* who left it: run only once that one is all gone */
    char    *line;
} then_t;
static then_t s_then[AG_THEN_MAX];
static volatile int s_then_run = -1; /* the slot whose line the prompt is starting now */

bool ag_session_then_waits(int slot)
{
    if (s_then_run == slot) {
        return true;
    }
    for (unsigned i = 0; i < AG_THEN_MAX; i++) {
        if (s_then[i].line != NULL && s_then[i].slot == slot) {
            return true;
        }
    }
    return false;
}

static int32_t s_ended[AG_SESSION_SLOTS]; /* what the last program of each slot returned */

void ag_session_then_started(int slot, int status)
{
    s_then_run = -1;
    if (status != 0 && is_user_slot(slot)) {
        s_ended[slot] = status; /* it never became a program */
    }
}

void ag_session_ended(ag_pid_t pid, int32_t code)
{
    const int slot = ag_session_slot_of(pid);
    if (is_user_slot(slot)) {
        s_ended[slot] = code;
    }
}

ag_err_t ag_session_then(ag_pid_t pid, const char *cmdline)
{
    if (cmdline == NULL || cmdline[0] == '\0') {
        return -AG_EINVAL;
    }
    const size_t len = strlen(cmdline);
    if (len >= AG_THEN_LINE) {
        return -AG_ERANGE;
    }
    const int slot = ag_session_slot_of(pid);
    if (slot < 0 || !is_user_slot(slot)) {
        return -AG_ENOENT;
    }
    for (unsigned i = 0; i < AG_THEN_MAX; i++) {
        if (s_then[i].line == NULL) {
            char *copy = (char *)ag_port_alloc(len + 1u, AG_MEM_BYTE);
            if (copy == NULL) {
                return -AG_ENOMEM;
            }
            memcpy(copy, cmdline, len + 1u);
            s_then[i].slot = (int8_t)slot;
            s_then[i].owner = pid;
            s_then[i].line = copy;
            ag_log(AG_LOG_INFO, "session", "slot %d then: %s",
                   ag_session_display_number(slot), copy);
            return AG_OK;
        }
    }
    return -AG_ENOSPC;
}

bool ag_session_take_then(int slot, char *out, size_t cap)
{
    for (unsigned i = 0; i < AG_THEN_MAX; i++) {
        if (s_then[i].line != NULL && s_then[i].slot == slot) {
            /*
             * The slot is given back before the process's memory is (reap in
             * proc.c: unbind, then the image and the arena), and what runs
             * next is here because it needs that memory - so it waits for the
             * process to be gone altogether, a few milliseconds.
             */
            ag_proc_state_t st;
            for (int w = 0; w < 150 && s_then[i].owner != AG_PID_KERNEL &&
                            ag_proc_state_of(s_then[i].owner, &st) == AG_OK;
                 w++) {
                ag_port_task_delay(ag_port_ms_to_ticks(20));
            }
            const char *const line = s_then[i].line;
            const char *const code = strstr(line, "%errorlevel%");
            if (code != NULL) {
                snprintf(out, cap, "%.*s%d%s", (int)(code - line), line,
                         (int)s_ended[slot], code + 12);
            } else {
                snprintf(out, cap, "%s", line);
            }
            s_then_run = slot; /* before the line goes: there is no moment between */
            ag_port_free(s_then[i].line);
            s_then[i].line = NULL;
            /* the rest keep their order: the next one waits behind it */
            for (unsigned j = i; j + 1u < AG_THEN_MAX; j++) {
                s_then[j] = s_then[j + 1u];
            }
            s_then[AG_THEN_MAX - 1u].line = NULL;
            return true;
        }
    }
    return false;
}

const char *ag_session_cwd(int slot)
{
    if (slot == AG_SESSION_SYSTEM) {
        return (s_sys != NULL) ? s_sys->cwd : "/";
    }
    if (!is_user_slot(slot) || s_slots == NULL) {
        return "/";
    }
    return s_slots[slot].cwd;
}

ag_err_t ag_session_set_cwd(int slot, const char *absolute_path)
{
    char  *cwd;
    size_t cap;

    if (absolute_path == NULL || absolute_path[0] != '/' || s_slots == NULL ||
        s_sys == NULL) {
        return -AG_EINVAL;
    }
    if (slot == AG_SESSION_SYSTEM) {
        cwd = s_sys->cwd;
        cap = sizeof(s_sys->cwd);
    } else if (is_user_slot(slot)) {
        cwd = s_slots[slot].cwd;
        cap = sizeof(s_slots[slot].cwd);
    } else {
        return -AG_EINVAL;
    }
    if (strlen(absolute_path) >= cap) {
        return -AG_ERANGE;
    }
    strcpy(cwd, absolute_path);
    return AG_OK;
}

/* Drops one buried entry, closing the gap it leaves. */
static void remove_buried(slot_t *sl, int at)
{
    for (int j = at; j + 1 < (int)sl->nunder; j++) {
        sl->under[j] = sl->under[j + 1];
        memcpy(sl->under_name[j], sl->under_name[j + 1],
               sizeof(sl->under_name[j]));
    }
    sl->nunder--;
}

/*
 * Forget `pid` everywhere, top or buried.  A pid appearing twice would be a
 * bug elsewhere, so this keeps looking rather than stopping at the first.
 */
static void clear_pid_from_slots(ag_pid_t pid)
{
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        slot_t *sl = &s_slots[i];
        for (int j = (int)sl->nunder - 1; j >= 0; j--) {
            if (sl->under[j] == pid) {
                remove_buried(sl, j);
            }
        }
        if (sl->pid == pid) {
            sl->pid = AG_PID_KERNEL;
            sl->name[0] = '\0';
        }
    }
}

ag_err_t ag_session_bind_to(ag_pid_t pid, const char *name, int slot)
{
    if (pid == AG_PID_KERNEL || !is_user_slot(slot)) {
        return -AG_EINVAL;
    }
    if (s_slots[slot].pid != AG_PID_KERNEL && s_slots[slot].pid != pid) {
        return -AG_EBUSY;
    }
    clear_pid_from_slots(pid);
    s_slots[slot].pid = pid;
    ag_home_started();
    memset(s_slots[slot].name, 0, sizeof(s_slots[slot].name));
    if (name != NULL) {
        strncpy(s_slots[slot].name, name, sizeof(s_slots[slot].name) - 1);
    }
    return AG_OK;
}

ag_err_t ag_session_push_to(ag_pid_t pid, const char *name, int slot)
{
    if (pid == AG_PID_KERNEL || !is_user_slot(slot) || s_slots == NULL) {
        return -AG_EINVAL;
    }

    slot_t *sl = &s_slots[slot];
    if (sl->pid == pid) {
        return AG_OK; /* already the top of exactly this slot */
    }
    if (sl->pid == AG_PID_KERNEL) {
        return ag_session_bind_to(pid, name, slot); /* nothing to push over */
    }
    if (sl->nunder >= AG_SESSION_DEPTH) {
        return -AG_ENFILE;
    }

    /* It may be sitting in another slot; it must not be in two at once. */
    clear_pid_from_slots(pid);

    ag_home_started();
    sl->under[sl->nunder] = sl->pid;
    memcpy(sl->under_name[sl->nunder], sl->name, sizeof(sl->name));
    sl->nunder++;

    const ag_pid_t was = sl->pid;
    sl->pid = pid;
    memset(sl->name, 0, sizeof(sl->name));
    if (name != NULL) {
        strncpy(sl->name, name, sizeof(sl->name) - 1);
    }
    ag_log(AG_LOG_INFO, "session", "push pid %u over %u in slot %d (depth %u)",
           (unsigned)pid, (unsigned)was, ag_session_display_number(slot),
           (unsigned)sl->nunder + 1u);

    /*
     * The focus did not move between slots, but it did move between processes,
     * and both of them have to hear about it: the parent stops drawing, the
     * child learns it may start.
     */
    if (s_focused == slot) {
        notify_focus(was, pid);
        s_last_user = pid;
        s_last_user_slot = slot;
    }
    return AG_OK;
}

int ag_session_stack(int slot, ag_pid_t out[AG_SESSION_DEPTH])
{
    if (!is_user_slot(slot) || s_slots == NULL || out == NULL) {
        return 0;
    }
    const slot_t *sl = &s_slots[slot];
    int           n = 0;
    for (int i = 0; i < (int)sl->nunder && n < AG_SESSION_DEPTH; i++) {
        out[n++] = sl->under[i];
    }
    if (sl->pid != AG_PID_KERNEL && n < AG_SESSION_DEPTH) {
        out[n++] = sl->pid;
    }
    return n;
}

ag_err_t ag_session_bind(ag_pid_t pid, const char *name)
{
    if (pid == AG_PID_KERNEL) {
        return -AG_EINVAL;
    }
    if (ag_session_slot_of(pid) >= 0) {
        return AG_OK;
    }
    /* Prefer the focused free user slot so spawners match where the user typed. */
    if (is_user_slot(s_focused) && s_slots[s_focused].pid == AG_PID_KERNEL) {
        return ag_session_bind_to(pid, name, s_focused);
    }
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        if (s_slots[i].pid == AG_PID_KERNEL) {
            return ag_session_bind_to(pid, name, i);
        }
    }
    return -AG_ENFILE;
}

void ag_session_unbind(ag_pid_t pid)
{
    if (pid == AG_PID_KERNEL || s_slots == NULL) {
        return;
    }

    /*
     * Buried, not top: a parent that died while its child is still running.
     * Take it out of the stack and leave the top alone - the child still owns
     * the screen, and pulling it out from under would be a worse answer than
     * letting it finish.
     */
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        slot_t *sl = &s_slots[i];
        if (sl->pid == pid) {
            continue;
        }
        for (int j = (int)sl->nunder - 1; j >= 0; j--) {
            if (sl->under[j] == pid) {
                ag_log(AG_LOG_INFO, "session",
                       "unbind pid %u from under slot %d (child still on top)",
                       (unsigned)pid, ag_session_display_number(i));
                remove_buried(sl, j);
            }
        }
    }

    const int slot = ag_session_slot_of(pid);
    if (slot < 0) {
        return;
    }

    slot_t *sl = &s_slots[slot];
    ag_log(AG_LOG_INFO, "session", "unbind pid %u from slot %d (was %s)",
           (unsigned)pid, ag_session_display_number(slot),
           sl->name[0] ? sl->name : "?");

    /* Pop: whoever started it becomes the top again. */
    ag_pid_t next = AG_PID_KERNEL;
    if (sl->nunder > 0u) {
        sl->nunder--;
        next = sl->under[sl->nunder];
        memcpy(sl->name, sl->under_name[sl->nunder], sizeof(sl->name));
        sl->under[sl->nunder] = AG_PID_KERNEL;
    } else {
        sl->name[0] = '\0';
    }
    sl->pid = next;

    if (s_last_user == pid) {
        s_last_user = next;
    }

    if (s_focused != slot) {
        return;
    }

    if (next == AG_PID_KERNEL) {
        /* Back to the slot's own shell, exactly as before. */
        (void)ag_proc_set_foreground(AG_PID_KERNEL);
        ag_supervisor_raise_shell_interrupt();
        return;
    }

    /*
     * Back to the parent, which is the whole point of the stack: it is told it
     * has the focus again so it repaints, and it becomes foreground so its
     * console writes reach the screen rather than the journal.
     */
    ag_log(AG_LOG_INFO, "session", "slot %d back to pid %u (%s)",
           ag_session_display_number(slot), (unsigned)next,
           sl->name[0] ? sl->name : "?");
    (void)ag_proc_set_foreground(next);
    notify_focus(pid, next);
    s_last_user = next;
    s_last_user_slot = slot;
}

static void notify_focus(ag_pid_t prev_pid, ag_pid_t next_pid)
{
    if (prev_pid != AG_PID_KERNEL && prev_pid != next_pid) {
        ag_proc_post_focus_event(prev_pid, false);
    }
    if (next_pid != AG_PID_KERNEL && next_pid != prev_pid) {
        ag_proc_post_focus_event(next_pid, true);
    }
}

static void enter_shell_view(int slot)
{
    if (slot == AG_SESSION_SYSTEM) {
        ag_log(AG_LOG_INFO, "session", "enter_shell_view sys (inject QUIT)");
    } else {
        ag_log(AG_LOG_INFO, "session", "enter_shell_view slot %d (inject QUIT)",
               ag_session_display_number(slot));
    }

    if (ag_display_acquired()) {
        ag_display_force_release();
    }

    if (ag_console_ready()) {
        /*
         * The slot's own screen, and NOT cleared.
         *
         * Clearing was how one screen was made to serve four slots: without
         * it, slot 2 read as the tail of slot 1.  Each has its own now, so
         * what is on this one is what it had when it was last looked at -
         * which is the whole reason for going back to a slot.
         */
        (void)ag_console_use_slot(slot);
        ag_console_lock();
        ag_screen_set_attr(ag_console_screen(), AG_ATTR_DEFAULT);
        ag_screen_set_cursor(ag_console_screen(), true);
        ag_console_unlock();
        if (slot == AG_SESSION_SYSTEM) {
            ag_console_puts("system shell\n");
        } else {
            ag_console_printf("slot %d\n", ag_session_display_number(slot));
        }
    }

    ag_supervisor_raise_shell_interrupt();
    {
        ag_event_t quit = {0};
        quit.type = AG_EV_QUIT;
        (void)ag_console_inject_event(&quit);
    }
}

/*
 * Bound AXE still reading its image: the process owns the slot (so Alt+N can
 * return here) but cannot paint yet.  Without this, focus looks like a hang.
 */
static void enter_loading_view(int slot, ag_pid_t pid)
{
    const char *name = s_slots[slot].name[0] ? s_slots[slot].name : "app";

    /*
     * Unless it is already painting.
     *
     * "Loading" is a state of the loader, not of the application: a process is
     * adopted into its slot a little after it starts running, and a small .AXE
     * on a fast panel can acquire the display and put a whole frame on the
     * glass inside that window.  Entering the loading view then took the
     * screen away from a running application - `display: release: owner pid 1,
     * by pid 0` - and nothing ever gave it back: every later flush was dropped
     * without a word, no input reached it, and what a person saw was a console
     * over the top of one frozen frame.  Reported as "the shell loaded and
     * seems to have crashed", which is exactly what it looks like.
     *
     * The view exists to say "this app cannot paint yet".  An app that has
     * already painted needs nothing said for it.
     */
    if (ag_display_acquired() && ag_display_owner() == pid) {
        ag_log(AG_LOG_INFO, "session",
               "loading view skipped: pid %u already owns the display",
               (unsigned)pid);
        return;
    }

    ag_log(AG_LOG_INFO, "session", "enter_loading_view slot %d pid %u (%s)",
           ag_session_display_number(slot), (unsigned)pid, name);

    /*
     * Asked again, and about the owner rather than about the lock.
     *
     * The check above cannot be the only one: ag_log goes out of a UART at
     * 115200 baud and the line above costs a couple of hundred milliseconds,
     * which is long enough for the application to acquire the display in
     * between.  That is not a theoretical window - it is the one this ran into
     * on the CYD, where the check said "free", the log went out, and the
     * release then took the glass from a process that had already painted.
     *
     * Whose it is decides, and never this process's own.
     */
    if (ag_display_acquired() && ag_display_owner() != pid) {
        ag_display_force_release();
    }

    if (ag_console_ready()) {
        /*
         * This one IS cleared, on the slot's own screen: "please wait" is
         * about what is happening now, and what was there belonged to
         * whatever ran in this slot before.
         */
        (void)ag_console_use_slot(slot);
        ag_console_lock();
        ag_screen_cls(ag_console_screen());
        ag_screen_set_attr(ag_console_screen(), AG_ATTR_DEFAULT);
        ag_screen_set_cursor(ag_console_screen(), true);
        ag_console_unlock();
        ag_console_printf("slot %d - loading %s (pid %u)\n",
                          ag_session_display_number(slot), name, (unsigned)pid);
        ag_console_puts("please wait; Alt+1..4 switches slots\n");
    }
}

static bool proc_is_loading(ag_pid_t pid)
{
    ag_proc_state_t st;
    return pid != AG_PID_KERNEL && ag_proc_state_of(pid, &st) == AG_OK &&
           st == AG_PS_LOADING;
}

ag_err_t ag_session_focus(int slot)
{
    if (slot != AG_SESSION_SYSTEM && !is_user_slot(slot)) {
        return -AG_EINVAL;
    }

    const ag_pid_t prev_pid = ag_session_focused_pid();
    const int      prev_slot = s_focused;
    const ag_pid_t next_pid = slot_pid(slot);

    /*
     * What is in the slot being asked for, before anything is done about it.
     * A slot whose process has gone shows pid 0 here, and that alone is the
     * difference between "it will not come back" and "there is nothing to
     * come back to".
     */
    ag_log(AG_LOG_INFO, "session", "focus asked: slot %d holds pid %u (from "
           "slot %d, pid %u)",
           ag_session_display_number(slot), (unsigned)next_pid,
           ag_session_display_number(prev_slot), (unsigned)prev_pid);

    /*
     * Same user slot after bind_to(app): index unchanged but the occupant went
     * from shell → process.  Still need foreground + FOCUS_GAINED.
     */
    if (slot == prev_slot) {
        if (is_user_slot(slot) && next_pid != AG_PID_KERNEL &&
            ag_proc_foreground() != next_pid) {
            (void)ag_proc_set_foreground(next_pid);
            s_last_user = next_pid;
            if (ag_console_ready()) {
                ag_console_flush_input();
            }
            notify_focus(AG_PID_KERNEL, next_pid);
            if (proc_is_loading(next_pid)) {
                enter_loading_view(slot, next_pid);
            }
            ag_log(AG_LOG_INFO, "session", "adopt pid %u in slot %d",
                   (unsigned)next_pid, ag_session_display_number(slot));
        }
        return AG_OK;
    }

    if (ag_display_acquired() && ag_display_owner() != next_pid) {
        ag_display_force_release();
    }

    if (is_user_slot(prev_slot)) {
        s_last_user_slot = prev_slot;
    }

    s_focused = slot;
    if (is_user_slot(slot)) {
        s_last_user_slot = slot;
    }
    if (next_pid != AG_PID_KERNEL) {
        s_last_user = next_pid;
    }

    (void)ag_proc_set_foreground(next_pid);

    /* Drop shell QUIT/keys so the app does not treat them as its own exit. */
    if (next_pid != AG_PID_KERNEL && ag_console_ready()) {
        ag_console_flush_input();
    }

    /*
     * The screen first, and the news afterwards.
     *
     * An application that paints on its own thread redraws the moment it
     * hears FOCUS_GAINED - on the other core, immediately - and if the screen
     * is still nobody's at that moment every one of those flushes is dropped.
     * Nothing is dirty afterwards, so nothing is drawn again: the application
     * runs on, believing it has painted, into a panel that never changes.  A
     * framebuffer panel hides it, because the kernel restores its own
     * snapshot; a surfaceless one has no snapshot, and the slot simply cannot
     * be returned to.
     */
    if (next_pid != AG_PID_KERNEL && !proc_is_loading(next_pid)) {
        ag_display_focus_back(next_pid); /* its screen, if it was taken */
    }

    notify_focus(prev_pid, next_pid);

    if (next_pid == AG_PID_KERNEL) {
        enter_shell_view(slot);
    } else if (proc_is_loading(next_pid)) {
        enter_loading_view(slot, next_pid);
    }
    /* Ready apps own the screen — no console banner over them. */

    ag_log(AG_LOG_INFO, "session", "focus %d -> %d (pid %u)", prev_slot, slot,
           (unsigned)next_pid);
    return AG_OK;
}

bool ag_session_enter_system(void)
{
    const int64_t now = ag_port_us();
    const bool second =
        (s_focused == AG_SESSION_SYSTEM) && (s_last_breakin_us != 0) &&
        (now - s_last_breakin_us) < AG_BREAKIN_DOUBLE_US &&
        (s_last_user != AG_PID_KERNEL);

    s_last_breakin_us = now;

    if (second) {
        const ag_pid_t victim = s_last_user;
        ag_console_printf("\nstopping pid %u...\n", (unsigned)victim);
        const ag_err_t err = ag_proc_kill(victim, "stopped from the keyboard");
        if (err == AG_OK) {
            ag_console_printf("pid %u stopped\n", (unsigned)victim);
            return true;
        }
        if (err == -AG_EBUSY) {
            ag_console_puts("busy (kernel I/O); cancelling — try again\n");
            (void)ag_proc_signal(victim);
            return false;
        }
        if (err != -AG_ENOENT) {
            ag_console_printf("could not stop pid %u: %d\n", (unsigned)victim,
                              (int)err);
        }
        return false;
    }

    if (ag_session_focused_pid() != AG_PID_KERNEL) {
        s_last_user = ag_session_focused_pid();
    } else if (ag_proc_foreground() != AG_PID_KERNEL) {
        s_last_user = ag_proc_foreground();
    }

    (void)ag_session_focus(AG_SESSION_SYSTEM);
    /*
     * And say what the second press will do, by name.
     *
     * "kill last app" is only useful to somebody who already knows which
     * one that is.  The evening this changed, an application was left
     * spinning because Ctrl+C at this prompt does nothing to it - Ctrl+C
     * belongs to the shell in front of you, and that is not the shell it
     * is running in - and the only line on the screen said "last app"
     * without saying that there was one, which one, or that this was the
     * way to stop it.  Three facts for one printf.
     */
    if (s_last_user != AG_PID_KERNEL) {
        const char *name = (s_slots != NULL && is_user_slot(s_last_user_slot) &&
                            s_slots[s_last_user_slot].name[0] != '\0')
                               ? s_slots[s_last_user_slot].name
                               : "the last application";
        ag_console_printf("Ctrl+\\ again = stop %s (pid %u)\n", name,
                          (unsigned)s_last_user);
    } else {
        ag_console_puts("Ctrl+\\ again = stop the last application "
                        "(none is running)\n");
    }
    return false;
}

ag_err_t ag_session_alt_tab(void)
{
    int next;
    if (s_focused == AG_SESSION_SYSTEM) {
        next = is_user_slot(s_last_user_slot) ? s_last_user_slot : 0;
    } else {
        next = (s_focused + 1) % AG_SESSION_SLOTS;
    }

    char label[64];
    if (s_slots[next].pid == AG_PID_KERNEL) {
        snprintf(label, sizeof(label), "Alt+Tab: (%d) shell",
                 ag_session_display_number(next));
    } else {
        snprintf(label, sizeof(label), "Alt+Tab: (%d) %s",
                 ag_session_display_number(next),
                 s_slots[next].name[0] ? s_slots[next].name : "app");
    }
    ag_display_show_overlay(label);
    ag_port_task_delay(ag_port_ms_to_ticks(350));

    return ag_session_focus(next);
}

void ag_session_info(ag_session_slot_t out[AG_SESSION_SLOTS])
{
    if (out == NULL) {
        return;
    }
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        out[i].pid = s_slots[i].pid;
        memcpy(out[i].name, s_slots[i].name, sizeof(out[i].name));
        memcpy(out[i].cwd, s_slots[i].cwd, sizeof(out[i].cwd));
    }
}
