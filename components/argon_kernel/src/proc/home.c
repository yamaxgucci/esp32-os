/*
 * ArgonOS - the home program.  See argon/home.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/home.h>

#include <stdio.h>
#include <string.h>

#include <argon/console.h>
#include <argon/display.h>
#include <argon/edgepull.h>
#include <argon/log.h>
#include <argon/path.h>
#include <argon/proc.h>
#include <argon/recovery.h>
#include <argon/session.h>
#include <argon/vfs.h>
#include <argon/port/mem.h>
#include <argon/port/sys.h>
#include <argon/port/task.h>
#include <argon/port/time.h>

#include "../core/appcfg_text.h"

/* The card first: a launcher that came with a card goes away with it. */
static const char *const k_cfg[2] = {"A:\\HOME.CFG", "C:\\HOME.CFG"};

#define TEXT_MAX 512

/* How long a program that was asked to end has before it is stopped. */
#define QUIT_MS 2000u

static volatile bool s_here;    /* there is one: what the event path may ask */
static bool          s_on_chip; /* it is the one C:\HOME.CFG names            */
static volatile bool s_look;    /* look again whether there is, and where    */
static volatile ag_pid_t s_pid; /* it, while it runs                         */
static volatile bool s_pulled;  /* the edge was pulled                       */
static volatile bool s_on;      /* it comes back by itself                   */
static volatile bool s_want;    /* start it as soon as the slot is empty     */
static volatile int  s_end_slot = -1; /* where a program ended last ...       */
static ag_pid_t      s_end_pid;       /* ... which one ...                     */
static uint32_t      s_end_what;      /* ... and what: its path, as a number   */
static ag_edgepull_t s_edge;
static ag_pid_t      s_quit;    /* asked to end ...                          */
static uint32_t      s_quit_ms; /* ... at                                    */

/*
 * A launcher that takes the board down as it starts would do it for ever, with
 * nobody able to get a word in.  Counted over resets that were not asked for
 * and forgotten once it has lived a while; the prompt after the third.
 */
#define TRIES_MAGIC 0xA60C0E3Eu
#define TRIES_MAX   3u
#define LIVED_MS    10000u
static AG_PORT_NOINIT struct {
    uint32_t magic, tries;
} s_tries;
static uint32_t s_born_ms;

/* A path in four bytes: enough to know the same one again. */
static uint32_t number_of(const char *path)
{
    uint32_t v = 2166136261u;
    for (; *path != '\0'; path++) {
        const char c = *path;
        v = (v ^ (uint8_t)((c >= 'A' && c <= 'Z') ? c + 32 : c)) * 16777619u;
    }
    return v;
}

static uint32_t now_ms(void) { return (uint32_t)(ag_port_us() / 1000); }

/* The file as text, in memory of its own; NULL when there is none. */
static char *slurp(const char *file)
{
    char path[AG_PATH_MAX];
    ag_stat_t st;
    if (ag_path_resolve(file, "/", path, sizeof(path)) != AG_OK ||
        ag_vfs_stat(path, NULL, &st) != AG_OK || (st.attr & AG_A_DIR) != 0) {
        return NULL;
    }
    char *const text = (char *)ag_port_alloc(TEXT_MAX, AG_MEM_BYTE);
    if (text == NULL) {
        return NULL;
    }
    const ag_handle_t h = ag_vfs_open(path, NULL, AG_O_RDONLY);
    const int32_t     n = h >= 0 ? ag_vfs_read(h, text, TEXT_MAX - 1) : -1;
    if (h >= 0) {
        (void)ag_vfs_close(h);
    }
    if (n < 0) {
        ag_port_free(text);
        return NULL;
    }
    text[n] = '\0';
    return text;
}

static bool card_in(void)
{
    ag_mountinfo_t m;
    for (uint32_t i = 0; ag_vfs_mount_info(i, &m) == AG_OK; i++) {
        if (strcmp(m.mount, "/sd") == 0) {
            return true;
        }
    }
    return false;
}

/*
 * The home program: the file, as the filesystem knows it, and what goes after
 * it on the command line.  Read every time, so that installing one and taking
 * it away are a file appearing and a file gone, whoever does it.
 *
 * Not finding it says there is none only while the card is there to look at: a
 * board without PSRAM lets go of its card for the memory a large program wants,
 * and until that program ends the last answer stands.
 */
static bool find(char *path, size_t cap, char *args, size_t args_cap)
{
    bool found = false;
    for (int i = 0; i < 2 && !found; i++) {
        char *const text = slurp(k_cfg[i]);
        if (text == NULL) {
            continue;
        }
        char      value[AG_APPCFG_VALUE_MAX];
        ag_stat_t st;
        if (ag_appcfg_text_get(text, "program", value, sizeof(value)) &&
            value[0] != '\0' &&
            ag_path_resolve(value, "/", path, cap) == AG_OK &&
            ag_vfs_stat(path, NULL, &st) == AG_OK && (st.attr & AG_A_DIR) == 0) {
            found = true;
            s_on_chip = i == 1;
            if (args != NULL &&
                !ag_appcfg_text_get(text, "arguments", args, args_cap)) {
                args[0] = '\0';
            }
        }
        ag_port_free(text);
    }
    if (found || s_on_chip || card_in()) {
        s_here = found;
    }
    return found;
}

/* Where it is running: the slot, or -1. */
static int running(const char *path, ag_pid_t *pid)
{
    for (int slot = 0; slot < AG_SESSION_SLOTS; slot++) {
        ag_pid_t  p[AG_SESSION_DEPTH + 1];
        const int n = ag_session_stack(slot, p);
        for (int i = 0; i < n; i++) {
            char its[AG_PATH_MAX];
            if (ag_proc_path_of(p[i], its, sizeof(its)) == AG_OK &&
                ag_path_icmp(its, path) == 0) {
                *pid = p[i];
                return slot;
            }
        }
    }
    return -1;
}

/* ---- the shell's side ---------------------------------------------------- */

bool ag_home_boot(void)
{
    char path[AG_PATH_MAX];
    if (ag_boot_in_recovery() || !find(path, sizeof(path), NULL, 0)) {
        return false;
    }
    const ag_reset_t why = ag_port_reset_reason();
    if (s_tries.magic != TRIES_MAGIC || why != AG_RESET_OTHER) {
        s_tries.magic = TRIES_MAGIC;
        s_tries.tries = 0;
    }
    if (++s_tries.tries > TRIES_MAX) {
        s_tries.tries = 0;
        ag_console_printf("home: %s not started, the board went down with it "
                          "%u times; `home` starts it\n",
                          path, (unsigned)TRIES_MAX);
        return false;
    }
    s_born_ms = now_ms();
    return s_on = s_want = true;
}

bool ag_home_take(int slot, char *out, size_t cap)
{
    if (slot < 0 || slot >= AG_SESSION_SLOTS) {
        return false;
    }
    char path[AG_PATH_MAX], args[48];
    /*
     * Whoever else ended here, home is what comes after it; home itself ending
     * is somebody leaving it for the prompt.  Lines either left for the slot
     * (ag_then) have been run by now: they go before this is asked.
     */
    if (s_end_slot == slot) {
        s_end_slot = -1;
        /* The slot is empty before the memory is, and before the card is back. */
        ag_proc_state_t st;
        for (int w = 0; w < 150 && ag_proc_state_of(s_end_pid, &st) == AG_OK; w++) {
            ag_port_task_delay(ag_port_ms_to_ticks(20));
        }
        ag_pid_t pid;
        if (s_on && find(path, sizeof(path), NULL, 0)) {
            if (number_of(path) == s_end_what) {
                s_on = false;
            } else if (running(path, &pid) < 0) {
                s_want = true;
            }
        }
    }
    if (!s_want) {
        return false;
    }
    s_want = false;
    if (!find(path, sizeof(path), args, sizeof(args))) {
        s_on = false;
        return false;
    }
    const int n = snprintf(out, cap, "run \"%s\"%s%s", path,
                           args[0] != '\0' ? " " : "", args);
    if (n < 0 || (size_t)n >= cap) {
        s_on = false;
        return false;
    }
    s_on = true;
    return true;
}

void ag_home_failed(void)
{
    s_on = s_want = false; /* its message is on the screen; stay with it */
}

static bool write_cfg(const char *file, const char *program, const char *args)
{
    char      path[AG_PATH_MAX], line[AG_PATH_MAX + 64];
    const int n = snprintf(line, sizeof(line),
                           "; the program this board shows by itself; delete "
                           "this file to have none\nprogram = \"%s\"\n",
                           program);
    if (n < 0 || (size_t)n >= sizeof(line) ||
        ag_path_resolve(file, "/", path, sizeof(path)) != AG_OK) {
        return false;
    }
    const ag_handle_t h =
        ag_vfs_open(path, NULL, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) {
        return false;
    }
    bool ok = ag_vfs_write(h, line, (size_t)n) == n;
    if (ok && args[0] != '\0') {
        const int m = snprintf(line, sizeof(line), "arguments = \"%s\"\n", args);
        ok = m > 0 && ag_vfs_write(h, line, (size_t)m) == m;
    }
    return ag_vfs_close(h) == AG_OK && ok;
}

int ag_home_command(int argc, char **argv)
{
    char path[AG_PATH_MAX], args[48] = "";

    if (argc >= 2 && ag_path_icmp(argv[1], "off") == 0) {
        for (int i = 0; i < 2; i++) {
            if (ag_path_resolve(k_cfg[i], "/", path, sizeof(path)) == AG_OK) {
                (void)ag_vfs_unlink(path, NULL);
            }
        }
        s_on = s_want = s_here = false;
        const bool left = find(path, sizeof(path), NULL, 0);
        ag_console_puts(left ? "home: HOME.CFG could not be deleted\n"
                             : "home: none; the prompt is home\n");
        return left ? 1 : 0;
    }
    if (argc >= 2) {
        ag_stat_t st;
        if (ag_path_resolve(argv[1], ag_session_cwd(ag_session_focused()), path,
                            sizeof(path)) != AG_OK ||
            ag_vfs_stat(path, NULL, &st) != AG_OK || (st.attr & AG_A_DIR) != 0) {
            ag_console_printf("home: no file %s\n", argv[1]);
            return 1;
        }
        size_t at = 0;
        for (int i = 2; i < argc; i++) {
            const int n = snprintf(args + at, sizeof(args) - at, "%s%s",
                                   at ? " " : "", argv[i]);
            if (n < 0 || (at += (size_t)n) >= sizeof(args)) {
                ag_console_puts("home: too many arguments\n");
                return 1;
            }
        }
        /* Beside the program: what goes away with the card goes together. */
        const bool card = strncmp(path, "/sys/", 5) != 0;
        if (!write_cfg(k_cfg[card ? 0 : 1], path, args)) {
            ag_console_printf("home: cannot write %s\n", k_cfg[card ? 0 : 1]);
            return 1;
        }
        ag_console_printf("home: %s, by %s; `home off` takes it away\n", path,
                          k_cfg[card ? 0 : 1]);
        s_here = true;
        return 0;
    }
    if (!find(path, sizeof(path), NULL, 0)) {
        ag_console_puts("home: none.  home <program> [arguments] installs one, "
                        "home off takes it away\n");
        return 1;
    }
    ag_pid_t  pid;
    const int slot = running(path, &pid);
    if (slot >= 0) {
        return ag_session_focus(slot) == AG_OK ? 0 : 1;
    }
    s_want = true;
    return 0;
}

/* ---- the process table's side -------------------------------------------- */

void ag_home_started(void) { s_look = true; }

void ag_home_ended(int slot, ag_pid_t pid, const char *path)
{
    /*
     * The request to end is an event in the one queue there is, and a program
     * that heard of it another way leaves it there: the next would take it for
     * its own.
     */
    if (pid == s_quit) {
        ag_console_flush_input();
    }
    /* With the table locked: noted here, thought about by the prompt. */
    s_look = true;
    s_end_pid = pid;
    s_end_what = number_of(path);
    s_end_slot = slot;
}

/* ---- the finger ---------------------------------------------------------- */

bool ag_home_pointer(ag_event_t *ev)
{
    if (ev->type != AG_EV_POINTER_DOWN && ev->type != AG_EV_POINTER_MOVE &&
        ev->type != AG_EV_POINTER_UP) {
        return false;
    }
    const ag_pid_t front = ag_session_focused_pid();
    if (!s_here || (front != AG_PID_KERNEL && front == s_pid)) {
        s_edge.state = 0; /* nowhere to go, or there already: its own gestures */
        return false;
    }
    const bool was = ag_edgepull_taken(&s_edge);
    uint16_t   w = 0, h = 0;
    if (!ag_display_size(&w, &h)) {
        /* No picture since the start: a pointer is in cells (dev/input.c). */
        const ag_screen_t *const sc = ag_console_screen();
        w = sc != NULL ? sc->cols : 0;
        h = sc != NULL ? sc->rows : 0;
    }
    const bool fired =
        ag_edgepull_feed(&s_edge, ev, now_ms(), w, h,
                         ag_proc_keeps_edges(front));
    if (was) {
        return true; /* the program has had its release already */
    }
    if (!fired) {
        return false;
    }
    s_pulled = true;
    ev->type = AG_EV_POINTER_UP; /* for the program the finger ends here */
    ev->ptr.buttons = 0;
    return false;
}

static void go_home(void)
{
    char path[AG_PATH_MAX];
    const bool     found = find(path, sizeof(path), NULL, 0);
    if (!s_here) {
        return;
    }
    const int      slot = ag_session_focused();
    const ag_pid_t front = ag_session_focused_pid();
    ag_pid_t       home = AG_PID_KERNEL;
    const int      its = found ? running(path, &home) : -1;
    if (its >= 0 && (front == home || its != slot)) {
        (void)ag_session_focus(its); /* what ran in another slot goes on */
        return;
    }
    if (slot < 0 || slot >= AG_SESSION_SLOTS) {
        (void)ag_session_focus(0);
        s_want = its < 0;
        return;
    }
    if (front == AG_PID_KERNEL) {
        s_want = true;
        return;
    }
    if (its < 0) {
        s_on = true; /* the end of this one brings it */
    }
    ag_log(AG_LOG_INFO, "home", "the edge was pulled: pid %u is to end",
           (unsigned)front);
    s_quit = front;
    s_quit_ms = now_ms();
    ag_event_t quit;
    memset(&quit, 0, sizeof(quit));
    quit.type = AG_EV_QUIT;
    (void)ag_proc_signal(front);
    (void)ag_console_inject_event(&quit);
}

bool ag_home_service(void)
{
    if (s_look) {
        char path[AG_PATH_MAX];
        s_look = false;
        ag_pid_t pid = AG_PID_KERNEL;
        if (find(path, sizeof(path), NULL, 0)) {
            (void)running(path, &pid);
        }
        s_pid = pid;
    }
    if (s_pulled) {
        s_pulled = false;
        go_home();
    }
    if (s_quit != AG_PID_KERNEL) {
        ag_proc_state_t st;
        if (ag_proc_state_of(s_quit, &st) != AG_OK || st == AG_PS_ZOMBIE) {
            s_quit = AG_PID_KERNEL;
        } else if (now_ms() - s_quit_ms > QUIT_MS &&
                   ag_proc_kill(s_quit, "sent home, and did not end") != -AG_EBUSY) {
            s_quit = AG_PID_KERNEL;
        }
    }
    if (s_born_ms != 0 && now_ms() - s_born_ms > LIVED_MS) {
        s_born_ms = 0;
        s_tries.tries = 0;
    }
    return s_want;
}
