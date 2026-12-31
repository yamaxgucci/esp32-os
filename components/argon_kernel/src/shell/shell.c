/*
 * ArgonOS - built-in shell.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/memshape.h>
#include <argon/shell.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <argon/audio.h>
#include <argon/board.h>
#include <argon/cmdline.h>
#include <argon/devdefault.h>
#include <argon/codepage.h>
#include <argon/budget.h>
#include <argon/console.h>
#include <argon/textpanel.h>
#include <argon/home.h>
#include <argon/session.h>
#include <argon/display.h>
#include <argon/device.h>
#include <argon/ioclaim.h>
#include <argon/kernel.h>
#include <argon/lineedit.h>
#include <argon/migrate.h>
#include <argon/loader.h>
#include <argon/log.h>
#include <argon/module.h>
#include <argon/netmsg.h>
#include <argon/path.h>
#include <argon/place.h>
#include <argon/probe.h>
#include <argon/power.h>
#include <argon/proc.h>
#include <argon/recovery.h>
#include <argon/shell_path.h>
#include <argon/vfs.h>

#include <argon/battery.h>
#include <argon/btinput.h>
#include <argon/midi.h>
#include <argon/usbinput.h>
#include <sys/time.h>
#include <time.h>

#include <argon/net.h>
#include <argon/ssh.h>
#include "console/telnet_console.h"
#include "console/uart_console.h"
#include <argon/port/uart.h>
#include <argon/port/bt.h>
#include <argon/port/ble.h>
#include <argon/port/usb.h>
#include <argon/port/io.h>
#include <argon/hidptr.h>
#include <argon/port/mem.h>
#include <argon/netprov.h>
#include <argon/port/net.h>
#include <argon/port/sntp.h>
#include <argon/port/wifi.h>
#include <argon/port/sys.h>
#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/port/place.h>

#include "core/place_bss.h"

#include "boot/platform.h"
#include "core/sysconfig.h"
#include "proc/supervisor.h"
#include "shell/cmd_fs.h"
#include "net/espnow.h"
#include "net/wifimon.h"
#include <argon/linkprov.h>
#include <argon/nodeproc.h>
#include <argon/nodedev.h>
#include <argon/nodedrv.h>
#include <argon/nodename.h>
#include <argon/noderdev.h>
#include <argon/nodeps.h>

#include "shell/cmd_link.h"
#include "shell/cmd_midi.h"
#include "shell/cmd_net.h"
#include "shell/cmd_power.h"
#include "shell/cmd_sdr.h"
#include "shell/cmd_unzip.h"
#include <argon/port/sdr.h>

typedef struct {
    const char *name;
    const char *usage;
    const char *help;
    int (*fn)(int argc, char **argv);
} ag_command_t;

int ag_edit_main(int argc, char **argv);

/*
 * What belongs to ONE prompt, as against the machine it runs on.
 *
 * There was one prompt for as long as there was one shell, and this was
 * four file-scope variables.  A second shell - a prompt in a window, with
 * its own slot and its own directory - makes them four variables per
 * instance instead, and the difference between the two kinds of state is
 * the whole content of this struct: a working directory and a line being
 * edited belong to a prompt, while the device registry, the journal and
 * SYSTEM.CFG belong to the machine and stay where they are.
 *
 * `slot` is the session this prompt serves, or AG_SESSION_FOLLOW for the
 * original one, which serves whichever slot is focused - that is what the
 * system shell has always done and it is not a special case to be removed.
 */
#define AG_SESSION_FOLLOW (-1)

/* Where this prompt starts on its own screen; the line editor draws from it. */
typedef struct {
    uint16_t row;
    uint16_t col0;
} prompt_pos_t;

typedef struct {
    char          cwd[AG_PATH_MAX];
    ag_lineedit_t line;
    int           last_status;
    int           script_depth;
    char          prompt[AG_PATH_MAX + 16];
    prompt_pos_t  pos;
    int           slot;
} shell_ctx_t;

/*
 * The first prompt's context: 3 KB, in PSRAM where there is some (8 Oct
 * 2026).  PSRAM statics start as zeroes, not as an initialiser, so the two
 * fields that are not zero are set the first time anybody asks for it.
 */
static shell_ctx_t s_ctx0 AG_KERNEL_STATIC;
static volatile bool s_ctx0_ready;

static shell_ctx_t *ctx0(void)
{
    if (!s_ctx0_ready) {
        s_ctx0.cwd[0] = '/';
        s_ctx0.cwd[1] = '\0';
        s_ctx0.slot = AG_SESSION_FOLLOW;
        s_ctx0_ready = true;
    }
    return &s_ctx0;
}

/*
 * Which prompt is speaking, keyed by task.
 *
 * The alternative was to pass a context pointer through five thousand
 * lines of command implementations, most of which have nothing to do with
 * a prompt.  Keyed by task, the four names below go on meaning exactly
 * what they meant - "this prompt's directory" - and resolve to the right
 * one without a single call site changing.
 */
static struct {
    ag_port_task_t task;
    shell_ctx_t   *ctx;
} s_ctxs[AG_SESSION_SLOTS];

static shell_ctx_t *sh(void)
{
    const ag_port_task_t me = ag_port_task_self();

    for (unsigned i = 0; i < sizeof(s_ctxs) / sizeof(s_ctxs[0]); i++) {
        if (s_ctxs[i].task == me && s_ctxs[i].ctx != NULL) {
            return s_ctxs[i].ctx;
        }
    }
    return ctx0();
}

#define s_cwd          (sh()->cwd)
#define s_line         (sh()->line)
#define s_last_status  (sh()->last_status)
#define s_script_depth (sh()->script_depth)
#define s_prompt       (sh()->prompt)
#define s_prompt_pos   (sh()->pos)

/* Which slot this prompt belongs to; defined below. */
static int my_slot(void);

#define AG_SHELL_SCRIPT_MAX_DEPTH 8

/* Defined below; used by run/call before the body. */
int ag_shell_run_script(const char *path);

/* ---------------------------------------------------------------------- */
/* Presentation                                                           */
/* ---------------------------------------------------------------------- */

static const struct {
    const char *mount;
    char        letter;
} k_drives[] = {
    {"/sd", 'A'},
    {"/sys", 'C'},
    {"/tmp", 'T'},
    {"/dev", 'D'},
    {"/host", 'H'},
    /* The other node's card, when one is mounted.  A letter like any other:
     * that is the whole point of doing it as a filesystem. */
    {"/node", 'N'},
};

void ag_shell_dos_path(const char *posix_path, char *out, size_t n)
{
    if (out == NULL || n == 0) {
        return;
    }
    if (posix_path == NULL) {
        posix_path = "/";
    }

    for (size_t i = 0; i < sizeof(k_drives) / sizeof(k_drives[0]); i++) {
        const char  *mount = k_drives[i].mount;
        const size_t len = strlen(mount);

        if (strncmp(posix_path, mount, len) != 0) {
            continue;
        }
        if (posix_path[len] != '\0' && posix_path[len] != '/') {
            continue;
        }

        size_t w = 0;
        if (w + 4 < n) {
            out[w++] = k_drives[i].letter;
            out[w++] = ':';
            out[w++] = '\\';
        }
        const char *tail = posix_path + len + (posix_path[len] == '/' ? 1 : 0);
        for (const char *p = tail; *p != '\0' && w + 1 < n; p++) {
            out[w++] = (*p == '/') ? '\\' : *p;
        }
        out[w] = '\0';
        return;
    }

    snprintf(out, n, "%s", posix_path);
}

static void build_prompt(char *out, size_t n)
{
    char path[AG_PATH_MAX];
    ag_shell_dos_path(s_cwd, path, sizeof(path));
    if (ag_session_is_system()) {
        snprintf(out, n, "(sys) %s>", path);
    } else {
        snprintf(out, n, "(%d) %s>", ag_session_display_number(ag_session_focused()),
                 path);
    }
}

ag_err_t ag_shell_set_cwd(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return -AG_EINVAL;
    }
    if (strlen(path) >= sizeof(s_cwd)) {
        return -AG_ERANGE;
    }
    strcpy(s_cwd, path);
    (void)ag_session_set_cwd(my_slot(), path);
    return AG_OK;
}

/*
 * Which session slot this prompt's directory belongs to.
 *
 * The original prompt serves whoever is in front and follows the
 * focus; a prompt of its own belongs to one slot and must not be
 * dragged about by somebody else's Alt+digit.
 */
static int my_slot(void)
{
    const shell_ctx_t *c = sh();

    return (c->slot == AG_SESSION_FOLLOW) ? ag_session_focused()
                                          : c->slot;
}

static void sync_cwd_from_session(void)
{
    const char *cwd = ag_session_cwd(my_slot());
    if (cwd != NULL && cwd[0] == '/') {
        strncpy(s_cwd, cwd, sizeof(s_cwd) - 1);
        s_cwd[sizeof(s_cwd) - 1] = '\0';
    }
}

/*
 * Where the shell starts.  Preferring removable media matches the habit of
 * booting off the floppy, and falls back through internal storage to the RAM
 * disk so that there is always somewhere to be.
 */
static void pick_initial_cwd(void)
{
    static const char *const candidates[] = {"/sd", "/sys", "/tmp"};

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        ag_stat_t st;
        if (ag_vfs_stat(candidates[i], NULL, &st) == AG_OK &&
            (st.attr & AG_A_DIR)) {
            ag_shell_set_cwd(candidates[i]);
            for (int s = 0; s < AG_SESSION_SLOTS; s++) {
                (void)ag_session_set_cwd(s, s_cwd);
            }
            return;
        }
    }
    ag_shell_set_cwd("/");
    for (int s = 0; s < AG_SESSION_SLOTS; s++) {
        (void)ag_session_set_cwd(s, s_cwd);
    }
}

/* ---------------------------------------------------------------------- */
/* Line rendering                                                         */
/* ---------------------------------------------------------------------- */

/* prompt_pos_t and both of these now live in shell_ctx_t, above. */

/* Caller holds the console lock. */
static void redraw_line_locked(const ag_lineedit_t *le, const prompt_pos_t *pos)
{
    ag_screen_t *sc = ag_console_screen();

    const uint16_t avail =
        (sc->cols > pos->col0 + 1) ? (uint16_t)(sc->cols - pos->col0) : 1;

    /*
     * A byte is a character is a column, because the line editor holds code page
     * bytes - the same bytes the screen holds.  A line longer than the screen
     * scrolls horizontally rather than wrapping; wrapping would move the prompt
     * row and lose track of where to redraw.
     */
    const uint16_t offset = (le->cursor >= avail)
                                ? (uint16_t)(le->cursor - avail + 1)
                                : 0;
    const uint16_t shown =
        ((uint16_t)(le->len - offset) < avail) ? (uint16_t)(le->len - offset)
                                              : avail;

    ag_screen_gotoxy(sc, pos->col0, pos->row);
    ag_screen_write(sc, le->buf + offset, shown);
    for (uint16_t x = shown; x < avail; x++) {
        ag_screen_putc_raw(sc, ' ');
    }

    ag_screen_gotoxy(sc, (uint16_t)(pos->col0 + le->cursor - offset), pos->row);
}

static void redraw_line(const ag_lineedit_t *le, const prompt_pos_t *pos)
{
    ag_console_lock();
    redraw_line_locked(le, pos);
    ag_console_unlock();
}

/*
 * Log echo calls this with the console lock held after printing a background
 * message over the edit row.  Re-paint the prompt and whatever has been typed.
 */
static void live_restore(void *ctx)
{
    (void)ctx;
    ag_screen_t *sc = ag_console_screen();
    ag_screen_puts(sc, s_prompt);
    s_prompt_pos.row = sc->cur_y;
    s_prompt_pos.col0 = sc->cur_x;
    redraw_line_locked(&s_line, &s_prompt_pos);
}

/* ---------------------------------------------------------------------- */
/* Commands                                                               */
/* ---------------------------------------------------------------------- */

/* Defined after the table it walks. */
static int cmd_help(int argc, char **argv);

static bool narrow_screen(void);

/*
 * The cell, as far as the board can tell: measured volts, the charge read
 * off a lithium-ion curve, and charging inferred from a USB host on the
 * socket.  See [battery] in BOARD.CFG and dev/battery.c.
 */
static int cmd_battery(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    ag_battery_t b;
    const ag_err_t err = ag_battery_read(&b);
    if (err == -AG_ENODEV) {
        ag_console_puts("no battery on this board ([battery] in BOARD.CFG)\n");
        return 1;
    }
    if (err != AG_OK) {
        ag_console_printf("battery: %s\n", ag_loader_api()->sys->strerror(err));
        return 1;
    }
    static const char *const k_state[] = {
        "cannot tell (no USB host to judge by)",
        "on battery, discharging",
        "on USB, charging",
        "on USB - and what is measured is the charger's voltage, which is "
        "the same with a full cell, a dead one or none; unplug for the cell's",
    };
    ag_console_printf("voltage   %d.%02d V (pin %d: %d mV%s)\n", (int)(b.mv / 1000),
                      (int)((b.mv % 1000) / 10), b.pin, (int)b.pin_mv,
                      b.calibrated ? "" : ", uncalibrated");
    if (b.state == AG_BATTERY_FULL) {
        ag_console_puts("charge    not known on the charger: it holds the line at "
                        "full voltage whatever the cell is doing\n");
    } else {
        ag_console_printf("charge    about %u%%%s\n", (unsigned)b.pct,
                          b.state == AG_BATTERY_CHARGING
                              ? " (reads high on the charger)"
                              : "");
    }
    ag_console_printf("power     %s\n", k_state[b.state]);
    if (b.capacity_mah != 0u) {
        ag_console_printf("capacity  %u mAh, about %u mAh left\n",
                          (unsigned)b.capacity_mah,
                          (unsigned)(b.capacity_mah * b.pct / 100u));
    } else {
        ag_console_puts("capacity  not known: no fuel gauge on the board; "
                        "set [battery] capacity_mah\n");
    }
    return 0;
}

static int cmd_ver(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    const ag_sysinfo_t  *si = ag_sysinfo();
    const ag_platform_t *pl = ag_platform();

    ag_console_printf("%s %s (%s)\n", si->os_name, si->os_version, si->build);
    if (narrow_screen()) {
        ag_console_printf("%s rev %u, %ux%u MHz, %s\n", si->chip,
                          (unsigned)pl->chip_revision, (unsigned)si->cpu_cores,
                          (unsigned)(si->cpu_hz / 1000000u), si->profile);
        ag_console_printf("%s, ABI %u.%u, app core %u\n", ag_board()->name,
                          si->abi_major, si->abi_minor, si->app_core);
    } else {
        ag_console_printf("%s rev %u, %u cores at %u MHz, profile %s\n",
                          si->chip, (unsigned)pl->chip_revision,
                          (unsigned)si->cpu_cores,
                          (unsigned)(si->cpu_hz / 1000000u), si->profile);
        /* The board name comes from the board layer: that is where it is
         * decided. */
        ag_console_printf("board %s, ABI %u.%u, application core %u\n",
                          ag_board()->name, si->abi_major, si->abi_minor,
                          si->app_core);
    }
    if (ag_sysconfig_sources()[0] != '\0') {
        ag_console_printf("configured by %s\n", ag_sysconfig_sources());
    }
    return 0;
}

/*
 * Is this a narrow screen?
 *
 * The console is eighty columns unless the board's own display cannot hold
 * eighty: 320 pixels across at 8 pixels a cell is forty.  A table laid out for
 * eighty does not become a narrower table there - it becomes every line split
 * in two, with the tail of each one starting the next, which is harder to read
 * than no table at all.  So the commands that print lists ask.
 */
static bool narrow_screen(void)
{
    const ag_screen_t *s = ag_console_screen();
    return s == NULL || s->cols < 60;
}

/*
 * `mem /t`: the tasks, and their stacks - most of what a task costs, and the
 * part of "used by the system" no other list names.  Largest first.
 */
static int mem_tasks(void)
{
    enum { MAX_TASKS = 48 };
    ag_port_task_info_t *t =
        ag_port_alloc(sizeof(*t) * MAX_TASKS, AG_MEM_BYTE);
    if (t == NULL) {
        ag_console_puts("mem: no memory for the list\n");
        return 1;
    }
    uint32_t n = ag_port_task_list(t, MAX_TASKS);
    const uint32_t all = n;
    if (n > MAX_TASKS) {
        n = MAX_TASKS;
    }
    for (uint32_t i = 1; i < n; i++) { /* a few dozen: insertion is enough */
        const ag_port_task_info_t x = t[i];
        uint32_t k = i;
        while (k > 0 && t[k - 1].stack_bytes < x.stack_bytes) {
            t[k] = t[k - 1];
            k--;
        }
        t[k] = x;
    }
    /*
     * Where each stack lives, too (8 Oct 2026): a stack in PSRAM costs the
     * internal memory nothing, and without the column the list read as if
     * every kilobyte in it came out of the 512.
     */
    uint32_t sum = 0, unused = 0, internal = 0;
    ag_console_puts(" task             stack unused prio in\n");
    for (uint32_t i = 0; i < n; i++) {
        ag_console_printf(" %-15s %6u %6u %4u %s\n", t[i].name,
                          (unsigned)t[i].stack_bytes,
                          (unsigned)t[i].stack_unused, t[i].prio,
                          t[i].stack_slow ? "ext" : "int");
        sum += t[i].stack_bytes;
        unused += t[i].stack_unused;
        if (!t[i].stack_slow) {
            internal += t[i].stack_bytes;
        }
    }
    ag_console_printf("  %u tasks, %u KB of stacks (%u KB internal), %u KB of "
                      "it never used\n",
                      (unsigned)all, (unsigned)(sum / 1024),
                      (unsigned)(internal / 1024), (unsigned)(unused / 1024));
    ag_port_free(t);
    return 0;
}

/*
 * `cpu [secs]`: who spends the processor, per core, sampled on the tick.
 * The question "is it the wire or the board" needs this answer first: a
 * board whose link tasks never get to run looks exactly like a slow wire.
 */
#include <argon/port/flash.h>

extern uint32_t g_ag_tick_max[2];
extern uint32_t g_ag_tick_over[2];
extern uint32_t g_ag_tick_n[2];
extern uint64_t g_ag_tick_cycles[2];

/*
 * What the system tick costs, per core, since the last time this was asked.
 *
 * It is here rather than in a report of its own because it answers the same
 * question as `cpu`: where the core went.  `cpu` counts whole ticks and so
 * cannot see the tick itself, which is the one piece of work every task on
 * the board pays for and none of them can refuse.
 */
static int cmd_tick(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (int core = 0; core < 2; core++) {
        const uint32_t n = g_ag_tick_n[core];
        if (n == 0u) {
            continue;
        }
        ag_console_printf("core %d: %u ticks, mean %u us, worst %u us, "
                          "%u over 30 us\n",
                          core, (unsigned)n,
                          (unsigned)((g_ag_tick_cycles[core] / n) / 240u),
                          (unsigned)(g_ag_tick_max[core] / 240u),
                          (unsigned)g_ag_tick_over[core]);
        g_ag_tick_max[core] = 0;
        g_ag_tick_over[core] = 0;
        g_ag_tick_n[core] = 0;
        g_ag_tick_cycles[core] = 0;
    }
    return 0;
}

/*
 * WHAT THE FLASH HAS BEEN ASKED TO DO WHILE SOUND WAS PLAYING.
 *
 * Reading or writing this flash switches the cache off for the whole chip,
 * so an audio application loses frames over somebody else's file.  The
 * converter raises a guard while it is clocking frames (see the port's
 * flash.h); this reports what that guard has seen, and switches refusal on.
 */
static int cmd_flash(int argc, char **argv)
{
    if (argc > 1 && ag_path_icmp(argv[1], "strict") == 0) {
        const bool on = (argc <= 2) || ag_path_icmp(argv[2], "off") != 0;
        ag_port_flash_strict(on);
        ag_console_printf("flash: %s while sound plays\n",
                          on ? "refused" : "allowed, and counted");
        return 0;
    }
    if (argc > 1) {
        ag_console_puts("usage: flash [strict|hold [on|off]] | sync\n");
        return 1;
    }
    {
        uint32_t       mb = 0;
        const uint32_t mr = ag_port_flash_mirror_reads(&mb);
        ag_console_printf("flash: C: %s; %u reads answered from RAM, "
                          "%u KB\n",
                          (mr > 0u || ag_port_flash_mirrored())
                              ? "mirrored in RAM"
                          : ag_port_flash_mapped()
                              ? "mapped - reads stop nobody"
                              : "NOT mirrored - reads go to the chip",
                          (unsigned)mr, (unsigned)(mb / 1024u));
    }
    {
        const char    *who = NULL;
        const uint32_t n = ag_port_flash_violations(&who);
        ag_console_printf("flash: sound %s, %s\n",
                          ag_port_flash_guarded() ? "playing" : "stopped",
                          ag_port_flash_is_strict() ? "strict"
                                                    : "watching only");
        if (ag_port_flash_dirty() > 0u) {
            ag_console_printf("  %u sectors are in memory and not yet "
                              "on the chip; they go when the sound "
                              "stops\n",
                              (unsigned)ag_port_flash_dirty());
        }
        if (n == 0u) {
            ag_console_puts("  nothing has touched it while sound played\n");
        } else {
            ag_console_printf("  %u operations while sound played, last "
                              "from '%s'\n", (unsigned)n, who);
        }
    }
    return 0;
}

static int cmd_cpu(int argc, char **argv)
{
    enum { MAX_TASKS = 48 };
    const uint32_t secs = (argc > 1) ? (uint32_t)atoi(argv[1]) : 3u;
    /*
     * THE TASKS BEFORE AS WELL AS AFTER (29 Sep 2026).  The list was taken
     * when the sampling ended, and a task that spent the processor and then
     * ended - a request's worker, a file's server - was "(ended)", a name
     * that said nothing.  The list before names it; one made and gone
     * inside the window is still unnamed, and says so.  A second list is
     * the first thing given up when memory is short.
     */
    ag_port_task_info_t *t =
        ag_port_alloc(sizeof(*t) * MAX_TASKS * 2u, AG_MEM_BYTE);
    uint32_t before = 0;
    if (t == NULL) {
        t = ag_port_alloc(sizeof(*t) * MAX_TASKS, AG_MEM_BYTE);
    } else {
        before = ag_port_task_names(t + MAX_TASKS, MAX_TASKS);
        if (before > MAX_TASKS) {
            before = MAX_TASKS;
        }
    }
    if (t == NULL) {
        ag_console_puts("cpu: no memory for the list\n");
        return 1;
    }
    ag_cpu_sample(true);
    ag_port_task_delay(ag_port_ms_to_ticks(((secs == 0u) ? 1u : secs) * 1000u));
    ag_cpu_sample(false);
    uint32_t n = ag_port_task_names(t, MAX_TASKS);
    if (n > MAX_TASKS) {
        n = MAX_TASKS;
    }
    for (int core = 0; core < 2; core++) {
        uint32_t       lost = 0;
        const uint32_t total = ag_cpu_sampled_total(core, &lost);
        if (total == 0u) {
            continue;
        }
        ag_console_printf("core %d: %u ticks%s\n", core, (unsigned)total,
                          (lost != 0u) ? " (some not placed)" : "");
        /* largest first, a few dozen at most: pick the next largest each time */
        uint32_t done_mask[2] = {0u, 0u};
        for (;;) {
            uint32_t best = 0, best_i = 0;
            bool     any = false;
            ag_port_task_t task = NULL, best_task = NULL;
            uint32_t ticks = 0;
            for (uint32_t i = 0; i < 64u && ag_cpu_sampled(core, i, &task, &ticks);
                 i++) {
                if ((done_mask[i / 32u] & (1u << (i % 32u))) == 0u &&
                    (!any || ticks > best)) {
                    best = ticks;
                    best_i = i;
                    best_task = task;
                    any = true;
                }
            }
            if (!any) {
                break;
            }
            done_mask[best_i / 32u] |= 1u << (best_i % 32u);
            const char *name = "(came and went)";
            const char *gone = "";
            unsigned    prio = 0;
            bool        found = false;
            for (uint32_t k = 0; k < n; k++) {
                if (t[k].task == best_task) {
                    name = t[k].name;
                    prio = t[k].prio;
                    found = true;
                }
            }
            for (uint32_t k = 0; !found && k < before; k++) {
                if (t[MAX_TASKS + k].task == best_task) {
                    name = t[MAX_TASKS + k].name;
                    prio = t[MAX_TASKS + k].prio;
                    gone = " (ended)";
                    found = true;
                }
            }
            const uint32_t tenths = (uint32_t)((uint64_t)best * 1000u / total);
            if (tenths == 0u) {
                continue;
            }
            ag_console_printf("  %3u.%u%%  %-16s prio %u%s\n",
                              (unsigned)(tenths / 10u),
                              (unsigned)(tenths % 10u), name, prio, gone);
        }
    }
    ag_port_free(t);
    return 0;
}

static void mem_place_line(const char *line, void *ctx)
{
    (void)ctx;
    ag_console_puts(line);
}

/*
 * mem /x: extended memory in address order.
 *
 * `mem` says the largest block is smaller than what is free, and stops there.
 * On 8 Oct 2026 that gap was 102 KB on the S3-CAM under REMDISP, and it was
 * exactly what kept Fallout's 6000 KB arena from starting next to its own
 * 1651 KB of data - with 7654 KB free.  The question is what sits in the
 * middle, and only a walk answers it.
 *
 * Blocks of MEM_MAP_BIG and over get a line each; the small ones between two
 * big ones are one line, counted.  The walk only records: printing allocates,
 * and the heap must not change under it.
 */
#define MEM_MAP_BIG   (16u * 1024u)
#define MEM_MAP_LINES 64

typedef struct {
    uintptr_t addr;
    size_t    used, free_bytes;
    unsigned  count;
    bool      big;
} mem_map_line_t;

typedef struct {
    mem_map_line_t line[MEM_MAP_LINES];
    unsigned       n;
    bool           cut;
} mem_map_t;

static void mem_map_block(void *ctx, const void *addr, size_t bytes, int used)
{
    mem_map_t *m = (mem_map_t *)ctx;
    const bool big = bytes >= MEM_MAP_BIG;
    mem_map_line_t *last = (m->n > 0) ? &m->line[m->n - 1] : NULL;

    if (!big && last != NULL && !last->big) {
        last->count++;
        if (used) {
            last->used += bytes;
        } else {
            last->free_bytes += bytes;
        }
        return;
    }
    if (m->n == MEM_MAP_LINES) {
        m->cut = true;
        return;
    }
    mem_map_line_t *l = &m->line[m->n++];
    l->addr = (uintptr_t)addr;
    l->used = used ? bytes : 0;
    l->free_bytes = used ? 0 : bytes;
    l->count = 1;
    l->big = big;
}

static int mem_map(void)
{
    static mem_map_t m AG_KERNEL_STATIC;   /* 1.5 KB: not on the shell's stack */
    memset(&m, 0, sizeof(m));
    ag_port_mem_walk(AG_MEM_SLOW, mem_map_block, &m);
    if (m.n == 0) {
        ag_console_puts("  extended memory: none, or this port cannot walk it\n");
        return 0;
    }
    ag_console_puts("  address      used KB   free KB\n");
    for (unsigned i = 0; i < m.n; i++) {
        const mem_map_line_t *l = &m.line[i];
        if (l->big) {
            ag_console_printf("  %08x  %8u  %8u\n", (unsigned)l->addr,
                              (unsigned)(l->used / 1024),
                              (unsigned)(l->free_bytes / 1024));
        } else {
            ag_console_printf("  %08x  %8u  %8u   %u small blocks\n",
                              (unsigned)l->addr, (unsigned)(l->used / 1024),
                              (unsigned)(l->free_bytes / 1024), l->count);
        }
    }
    if (m.cut) {
        ag_console_printf("  (more: only the first %u lines kept)\n",
                          (unsigned)MEM_MAP_LINES);
    }
    return 0;
}

/*
 * mem /i: internal memory in address order - what cuts it into pieces.
 *
 * On the CYD 112 KB were free and a 13 KB arena was refused (29 Oct 2026):
 * the largest block is decided by what sits between the free ones, often a
 * few bytes someone took and kept.  Every free block of MEM_GAP_MIN or more
 * gets a line; the used blocks between two of them are one line, with their
 * count, and the address of the smallest - the cheapest wall to move.  A
 * jump in the addresses is a new region of the heap, and starts a line too.
 */
#define MEM_GAP_MIN    1024u
#define MEM_IMAP_LINES 96

typedef struct {
    uintptr_t addr;        /* first block of the line */
    uintptr_t small;       /* used: its smallest block */
    uint32_t  bytes;
    uint32_t  small_bytes;
    uint16_t  count;
    uint8_t   used;
    uint8_t   region;      /* starts a region of the heap */
} mem_imap_line_t;

typedef struct {
    mem_imap_line_t line[MEM_IMAP_LINES];
    unsigned        n;
    uintptr_t       next;  /* where a block following the last would start */
    uint32_t        lost;  /* small free blocks, not worth a line */
    bool            cut;
} mem_imap_t;

static void mem_imap_block(void *ctx, const void *addr, size_t bytes, int used)
{
    mem_imap_t *m = (mem_imap_t *)ctx;
    const uintptr_t a = (uintptr_t)addr;
    const bool region = m->n == 0 || a < m->next || a > m->next + 64u;
    m->next = a + bytes;
    if (!used && bytes < MEM_GAP_MIN) {
        m->lost += (uint32_t)bytes;    /* counted, and part of the wall */
        used = 1;
    }
    mem_imap_line_t *last = (m->n > 0) ? &m->line[m->n - 1] : NULL;
    if (used && !region && last != NULL && last->used) {
        last->count++;
        last->bytes += (uint32_t)bytes;
        if (bytes < last->small_bytes) {
            last->small = a;
            last->small_bytes = (uint32_t)bytes;
        }
        return;
    }
    if (m->n == MEM_IMAP_LINES) {
        m->cut = true;
        return;
    }
    mem_imap_line_t *l = &m->line[m->n++];
    l->addr = a;
    l->small = a;
    l->bytes = (uint32_t)bytes;
    l->small_bytes = (uint32_t)bytes;
    l->count = 1;
    l->used = (uint8_t)(used != 0);
    l->region = (uint8_t)region;
}

#if CONFIG_ARGON_HEAP_WHO
/*
 * mem who: who holds each block of the heap, and who held the last ones given
 * back (diagnostic build only).  One line a record, in hex, for
 * tools/heapwho.py to lay over `mem /i`:
 *   L <ptr> <size> <seq> 0 <task> <pc>...       held
 *   G <ptr> <size> <seq> <gone> <task> <pc>...  given back
 *   M <seq> <name>                              a mark
 * `seq` is the order of allocation.  `mem who mark <word>` names the moment,
 * between the steps of a session.
 */
static void mem_who_line(char kind, const ag_port_heap_rec_t *r)
{
    ag_console_printf("%c %08x %x %x %x %08x", kind, (unsigned)r->ptr,
                      (unsigned)r->size, (unsigned)r->seq, (unsigned)r->gone,
                      (unsigned)r->task);
    for (int k = 0; k < AG_PORT_HEAP_PCS; k++) {
        ag_console_printf(" %08x", (unsigned)r->pc[k]);
    }
    ag_console_puts("\n");
}

static int mem_who(int argc, char **argv)
{
    if (argc >= 1 && strcmp(argv[0], "mark") == 0) {
        ag_port_heap_who_mark(argc >= 2 ? argv[1] : "mark");
        return 0;
    }
    ag_port_heap_rec_t r;
    uint32_t lost = 0;
    const uint32_t seq = ag_port_heap_who_seq(&lost);
    ag_console_printf("S %x lost %u\n", (unsigned)seq, (unsigned)lost);
    for (uint32_t i = 0; ag_port_heap_who_get(2, i, &r); i++) {
        ag_console_printf("M %x %08x\n", (unsigned)r.seq, (unsigned)r.task);
    }
    for (uint32_t i = 0; ag_port_heap_who_get(0, i, &r); i++) {
        if (r.ptr != 0) {
            mem_who_line('L', &r);
        }
    }
    for (uint32_t i = 0; ag_port_heap_who_get(1, i, &r); i++) {
        if (r.ptr != 0) {
            mem_who_line('G', &r);
        }
    }
    ag_console_puts("E\n");
    return 0;
}
#endif

static int mem_imap(void)
{
    /* taken for the walk, not kept: a static would cost the CYD its 2 KB for
     * good.  It shows in the map as one used block of its size. */
    mem_imap_t *mp = (mem_imap_t *)ag_port_alloc(sizeof(*mp),
                                                AG_MEM_FAST | AG_MEM_BYTE);
    if (mp == NULL) {
        ag_console_puts("mem: no room for the map\n");
        return 1;
    }
    const mem_imap_t *const mm = mp;
    memset(mp, 0, sizeof(*mp));
    ag_port_mem_walk(AG_MEM_FAST, mem_imap_block, mp);
    ag_console_printf("address  free   used  blocks (map: %u)\n",
                      (unsigned)sizeof(*mp));
    for (unsigned i = 0; i < mm->n; i++) {
        const mem_imap_line_t *l = &mm->line[i];
        if (l->region) {
            ag_console_puts("--\n");
        }
        if (!l->used) {
            ag_console_printf("%08x %5uK\n", (unsigned)l->addr,
                              (unsigned)(l->bytes / 1024u));
        } else if (l->count == 1) {
            ag_console_printf("%08x      %6u\n", (unsigned)l->addr,
                              (unsigned)l->bytes);
        } else {
            ag_console_printf("%08x      %6u %u, least %u @%08x\n",
                              (unsigned)l->addr, (unsigned)l->bytes,
                              (unsigned)l->count, (unsigned)l->small_bytes,
                              (unsigned)l->small);
        }
    }
    ag_console_printf("free in pieces under %uK: %u\n",
                      (unsigned)(MEM_GAP_MIN / 1024u), (unsigned)mm->lost);
    if (mm->cut) {
        ag_console_printf("(only the first %u lines)\n",
                          (unsigned)MEM_IMAP_LINES);
    }
    ag_port_free(mp);
    return 0;
}

static int cmd_mem(int argc, char **argv)
{
    if (argc > 1 && (strcmp(argv[1], "/x") == 0 ||
                     strcmp(argv[1], "map") == 0)) {
        return mem_map();
    }
    if (argc > 1 && strcmp(argv[1], "/i") == 0) {
        return mem_imap();
    }
    /* `mem compact`: every buffer that can be made again elsewhere, now */
    if (argc > 1 && strcmp(argv[1], "compact") == 0) {
        const size_t before = ag_port_mem_largest(AG_MEM_FAST | AG_MEM_BYTE);
        (void)ag_mem_reshape("mem compact");
        const size_t after = ag_port_mem_largest(AG_MEM_FAST | AG_MEM_BYTE);
        ag_console_printf("largest free %u -> %u KB\n",
                          (unsigned)(before / 1024u), (unsigned)(after / 1024u));
        return 0;
    }
#if CONFIG_ARGON_HEAP_WHO
    if (argc > 1 && strcmp(argv[1], "who") == 0) {
        return mem_who(argc - 2, argv + 2);
    }
#endif
    if (argc > 1 && (strcmp(argv[1], "/t") == 0 ||
                     strcmp(argv[1], "tasks") == 0)) {
        return mem_tasks();
    }
    /* `mem /p`: where each piece of [memory] was asked to go and where it
     * went (argon/place.h). */
    if (argc > 1 && (strcmp(argv[1], "/p") == 0 ||
                     strcmp(argv[1], "place") == 0)) {
        ag_place_report(mem_place_line, NULL);
        return 0;
    }

    const size_t int_free = ag_port_mem_free(AG_MEM_FAST);
    const size_t int_total = ag_port_mem_total(AG_MEM_FAST);
    const size_t int_block = ag_port_mem_largest(AG_MEM_FAST);
    const size_t psram_free = ag_port_mem_free(AG_MEM_SLOW);
    const size_t psram_total = ag_port_mem_total(AG_MEM_SLOW);
    /*
     * Extended memory has a largest block too, and leaving it out cost an
     * evening.  An application that asks for a size gets one contiguous
     * block or it does not start, so `free` is not the number that decides
     * anything - Fallout 2 was refused six megabytes three times with this
     * command reporting more than six free, and the arithmetic to explain
     * the gap was guesswork every time because the figure that settles it
     * was the one not printed.  It is the same call as the other two rows.
     */
    const size_t psram_block = ag_port_mem_largest(AG_MEM_SLOW);

    /*
     * And the same question asked the way an image asks it.
     *
     * "Internal" counts everything the chip has of its own, including memory
     * that can only be reached a word at a time.  An application's data, an
     * emulator's video memory, a filename - all of that is bytes, and on the
     * original ESP32 the two numbers are not the same at all: a board can show
     * seventy kilobytes free and refuse a twenty-five kilobyte image, which is
     * exactly what happened here and cost an afternoon of looking at the wrong
     * figure.
     */
    const size_t byte_free = ag_port_mem_free(AG_MEM_FAST | AG_MEM_BYTE);
    const size_t byte_total = ag_port_mem_total(AG_MEM_FAST | AG_MEM_BYTE);
    const size_t byte_block = ag_port_mem_largest(AG_MEM_FAST | AG_MEM_BYTE);

    if (narrow_screen()) {
        ag_console_printf("           total    free largest\n");
        ag_console_printf("internal %5uK  %5uK  %5uK\n",
                          (unsigned)(int_total / 1024),
                          (unsigned)(int_free / 1024),
                          (unsigned)(int_block / 1024));
        ag_console_printf("bytes    %5uK  %5uK  %5uK\n",
                          (unsigned)(byte_total / 1024),
                          (unsigned)(byte_free / 1024),
                          (unsigned)(byte_block / 1024));
        if (psram_total > 0) {
            ag_console_printf("extended %5uK  %5uK  %5uK\n",
                              (unsigned)(psram_total / 1024),
                              (unsigned)(psram_free / 1024),
                              (unsigned)(psram_block / 1024));
        } else {
            ag_console_puts("extended  none\n");
        }
    } else {
        ag_console_printf("                 total        free     largest\n");
        ag_console_printf("  internal  %8u KB  %8u KB  %8u KB\n",
                          (unsigned)(int_total / 1024),
                          (unsigned)(int_free / 1024),
                          (unsigned)(int_block / 1024));
        ag_console_printf("  bytes     %8u KB  %8u KB  %8u KB\n",
                          (unsigned)(byte_total / 1024),
                          (unsigned)(byte_free / 1024),
                          (unsigned)(byte_block / 1024));
        if (psram_total > 0) {
            ag_console_printf("  extended  %8u KB  %8u KB  %8u KB\n",
                              (unsigned)(psram_total / 1024),
                              (unsigned)(psram_free / 1024),
                              (unsigned)(psram_block / 1024));
        } else {
            ag_console_puts("  extended         none\n");
        }
    }
    ag_console_printf("\n  %u KB used by the system\n",
                      (unsigned)((int_total - int_free) / 1024));
#if CONFIG_ARGON_HEAP_TWOEND
    ag_port_twoend_info_t te;
    if (ag_port_twoend(&te)) {
        ag_console_printf(narrow_screen()
                              ? "  two-ended, <=%u B on top:\n"
                                "  %uK of %uK free (least %uK)\n"
                              : "  two-ended heap, blocks of %u B or less on top: "
                                "%u KB of %u KB free (least %u KB)\n",
                          (unsigned)te.small_max, (unsigned)(te.free / 1024u),
                          (unsigned)(te.total / 1024u),
                          (unsigned)(te.low / 1024u));
        for (uint32_t i = 0; i < te.arenas && i < 8u; i++) {
            ag_console_printf("  arena %08x-%08x %uK\n", (unsigned)te.lo[i],
                              (unsigned)te.hi[i],
                              (unsigned)((te.hi[i] - te.lo[i]) / 1024u));
        }
    }
#endif
#if CONFIG_ARGON_SMALL_ZONE_KB > 0
    /* counted as used above: one block of the heap, run as a heap of its own */
    ag_port_zone_info_t z;
    if (ag_port_small_zone(&z)) {
        ag_console_printf(narrow_screen()
                              ? "  small<=%u: %uK of %uK free\n"
                                "  (least %uK, %u blocks, %u spilled, "
                                "%u lent)\n"
                              : "  blocks of %u B or less: %u KB of %u KB "
                                "free (least %u KB), %u held, %u spilled, "
                                "%u lent\n",
                          (unsigned)z.max, (unsigned)(z.free / 1024u),
                          (unsigned)(z.total / 1024u),
                          (unsigned)(z.low / 1024u), (unsigned)z.blocks,
                          (unsigned)z.spilled, (unsigned)z.lent);
    }
#endif

    /*
     * The arena is the honest answer to "how much executable memory is there":
     * asking the port for AG_MEM_EXEC reports zero on this chip, because the
     * layer below gives none of that memory to the heap - which is exactly why
     * the arena is reserved at link time.
     */
    ag_console_printf(narrow_screen()
                          ? "  %uK code arena (%s)\n"
                          : "  %u KB reserved for application code (%s)\n",
                      (unsigned)(ag_loader_arena_size() / 1024),
                      ag_loader_arena_busy() ? "in use" : "free");

    /* Silent when it is zero, which is the only acceptable value. */
    const uint32_t dropped = ag_console_dropped_events();
    if (dropped != 0) {
        ag_console_printf("  WARNING: %u console input events lost\n",
                          (unsigned)dropped);
    }
    return 0;
}

/* Case-insensitive compare of the first `len` bytes against a whole word. */
static bool word_is(const char *a, size_t len, const char *lit)
{
    for (size_t i = 0; i < len; i++) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c + 32);
        }
        if (lit[i] == 0 || c != lit[i]) {
            return false;
        }
    }
    return lit[len] == 0;
}

/*
 * mode - the size of the text screen, the way DOS spelled it.
 *
 *     mode                       what it is now
 *     mode con cols=40 lines=25  change it
 *
 * The change is not written anywhere: `[console] cols/rows` in SYSTEM.CFG is
 * what survives a reset.  This is for trying a size on the display that is
 * actually plugged in before committing to it, which is exactly the case where
 * guessing from a datasheet goes wrong.
 */
static int cmd_mode(int argc, char **argv)
{
    ag_console_lock();
    const ag_screen_t *scr = ag_console_screen();
    uint16_t cols = scr->cols, rows = scr->rows;
    ag_console_unlock();

    if (argc < 2) {
        ag_console_printf("con: cols=%u lines=%u\n", (unsigned)cols,
                          (unsigned)rows);
        /* What `auto` would pick, and where it would have got it from. */
        uint16_t pcols = 0, prows = 0;
        if (ag_textpanel_geometry(&pcols, &prows) == AG_OK) {
            ag_console_printf("panel: %ux%u cells\n", (unsigned)pcols,
                              (unsigned)prows);
        } else if (ag_display_text_cells(&pcols, &prows)) {
            uint16_t w = 0, h = 0;
            (void)ag_display_size(&w, &h);
            ag_console_printf("screen: %ux%u px = %ux%u cells\n", (unsigned)w,
                              (unsigned)h, (unsigned)pcols, (unsigned)prows);
        }
        return 0;
    }

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        /* "con" and "con:" are the device this command has always addressed. */
        if (word_is(a, strlen(a), "con") || word_is(a, strlen(a), "con:")) {
            continue;
        }

        const char *eq = strchr(a, '=');
        if (eq == NULL) {
            ag_console_printf("mode: don't understand '%s'\n", a);
            return 1;
        }

        const int    n    = atoi(eq + 1);
        const size_t klen = (size_t)(eq - a);
        if (word_is(a, klen, "cols")) {
            cols = (uint16_t)n;
        } else if (word_is(a, klen, "lines") || word_is(a, klen, "rows")) {
            rows = (uint16_t)n;
        } else {
            ag_console_printf("mode: no such setting '%.*s'\n", (int)klen, a);
            return 1;
        }
        if (n < 1) {
            ag_console_printf("mode: %s must be at least 1\n", a);
            return 1;
        }
    }

    const ag_err_t err = ag_console_resize(cols, rows);
    if (err != AG_OK) {
        ag_console_printf("mode: %ux%u refused (%d); at most %ux%u, and it "
                          "has to fit in memory\n",
                          (unsigned)cols, (unsigned)rows, (int)err,
                          (unsigned)AG_SCREEN_MAX_COLS,
                          (unsigned)AG_SCREEN_MAX_ROWS);
        return 1;
    }
    ag_console_printf("con: cols=%u lines=%u\n", (unsigned)cols,
                      (unsigned)rows);
    return 0;
}

static int cmd_cls(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    ag_console_lock();
    ag_screen_cls(ag_console_screen());
    ag_console_unlock();
    return 0;
}

static int cmd_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        ag_console_puts(argv[i]);
        if (i + 1 < argc) {
            ag_console_puts(" ");
        }
    }
    ag_console_puts("\n");
    return 0;
}

static int cmd_boot(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "recovery") == 0) {
        const ag_err_t err = ag_boot_recovery_set_marker(true);
        if (err != AG_OK) {
            ag_console_printf("boot recovery: %d\n", (int)err);
            return 1;
        }
        ag_console_puts("next boot will skip modules (marker "
                        AG_BOOT_SAFE_PATH ")\n");
        return 0;
    }
    if (argc >= 2 && ag_path_icmp(argv[1], "normal") == 0) {
        const ag_err_t err = ag_boot_recovery_set_marker(false);
        if (err != AG_OK) {
            ag_console_printf("boot normal: %d\n", (int)err);
            return 1;
        }
        ag_console_puts("recovery marker cleared; modules load on next boot\n");
        return 0;
    }

    /*
     * EVERY stage, named by the enum it belongs to, and both halves of that are
     * the fix for a fault that made this command unrunable.
     *
     * It was a plain list of twelve strings for a thirteen-value AG_STAGE_COUNT,
     * and an array with fewer initialisers than its size is not an error in C:
     * the rest is zero.  So `power` was missing, every stage from there down
     * printed its neighbour's name, and the last one - AG_STAGE_SHELL, the
     * thirteenth - was a NULL handed to `printf("  %-11s ok ...")`.  In this
     * newlib that goes straight to `strlen(NULL)`: a Load access fault, from the
     * one command whose whole job is to say what happened at boot.  It took the
     * board down every time anybody asked it why the board had gone down.
     *
     * Designated initialisers with the kernel's own AG_STAGE_* names are what
     * make the order right by construction, and the assertion is what makes a
     * stage added to kernel.h a build error here rather than a NULL at run time
     * - which is the part that would otherwise happen again, because nothing in
     * this file tells you how many stages there are.
     */
    static const char *const k_stage_names[] = {
        [AG_STAGE_PLATFORM]   = "platform",
        [AG_STAGE_MEMORY]     = "memory",
        [AG_STAGE_LOG]        = "log",
        [AG_STAGE_BOARD]      = "board",
        [AG_STAGE_CONSOLE]    = "console",
        [AG_STAGE_STORAGE]    = "storage",
        [AG_STAGE_CONFIG]     = "config",
        [AG_STAGE_POWER]      = "power",
        [AG_STAGE_DEVICES]    = "devices",
        [AG_STAGE_MEDIA]      = "media",
        [AG_STAGE_MODULES]    = "modules",
        [AG_STAGE_SUPERVISOR] = "supervisor",
        [AG_STAGE_RADIO]      = "radio",
        [AG_STAGE_SHELL]      = "shell",
    };

    _Static_assert(sizeof(k_stage_names) / sizeof(k_stage_names[0]) ==
                       AG_STAGE_COUNT,
                   "every AG_STAGE_* needs a name in k_stage_names");

    const ag_boot_report_t *r = ag_boot_report();

    ag_console_printf("boot took %u us%s\n\n", (unsigned)r->boot_us,
                      r->degraded ? "  (degraded)" : "");
    /* internal memory, as `mem` counts "used by the system": what the chip's
     * layer held before the first stage, what each stage kept, what now */
    ag_console_printf("  %-11s            %9s  %+7d B\n", "before", "",
                      (int)r->entry_used);
    for (int i = 0; i < AG_STAGE_COUNT; i++) {
        if (r->stage_result[i] == -AG_ENOSYS) {
            ag_console_printf("  %-11s not implemented yet\n",
                              k_stage_names[i]);
        } else if (r->stage_result[i] == AG_OK) {
            ag_console_printf("  %-11s ok         %6u us  %+7d B\n",
                              k_stage_names[i], (unsigned)r->stage_us[i],
                              (int)r->stage_mem[i]);
        } else {
            ag_console_printf("  %-11s FAILED     err %d\n", k_stage_names[i],
                              (int)r->stage_result[i]);
        }
    }

    ag_console_printf("  %-11s            %9s  %7u B\n", "in use now", "",
                      (unsigned)(ag_port_mem_total(AG_MEM_FAST) -
                                 ag_port_mem_free(AG_MEM_FAST)));

    ag_console_printf("\nrecovery: %s",
                      ag_boot_in_recovery() ? "ACTIVE" : "off");
    if (ag_boot_in_recovery()) {
        ag_console_printf(" (%s)", ag_boot_recovery_reason());
    }
    ag_console_printf(", unclean streak %u, marker %s\n",
                      ag_boot_recovery_attempts(),
                      ag_boot_recovery_marker_present() ? "yes" : "no");
    ag_console_puts("  boot recovery  — set marker for next boot\n");
    ag_console_puts("  boot normal    — clear marker\n");
    return 0;
}

#if AG_PORT_HAS_BT || AG_PORT_HAS_USB_HID
/*
 * Where the pointer is, and how much has arrived.
 *
 * The whole reason this is a command: a pointing device proves itself only by
 * its events, the events happen while a hand is on it, and on a machine whose
 * screen is at the other end of a wire there is nobody watching. Catching the
 * moment is the wrong instrument. A count that can be asked for afterwards is
 * the right one - the same shape as `bt` saying how many reports a keyboard has
 * sent.
 *
 * `reports` counts what a device sent, `events` what became an event for
 * somebody to read. They differ when a report says nothing changed, and the
 * difference between "the device is silent" and "the device talks and nothing
 * listens" is exactly what one wants to know first.
 */
static int cmd_ptr(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    int32_t  x = 0, y = 0;
    uint8_t  buttons = 0;
    uint32_t reports = 0, events = 0;
    ag_hidptr_stats(&x, &y, &buttons, &reports, &events);

    uint16_t sw = 0, sh = 0;
    const bool have = ag_display_size(&sw, &sh);

    ag_console_printf("pointer at %d,%d", (int)x, (int)y);
    if (have) {
        ag_console_printf(" of %ux%u", (unsigned)sw, (unsigned)sh);
    }
    ag_console_printf("  buttons %s%s%s\n",
                      (buttons & 1u) ? "L" : "-",
                      (buttons & 2u) ? "R" : "-",
                      (buttons & 4u) ? "M" : "-");
    ag_console_printf("%u reports, %u events\n", (unsigned)reports,
                      (unsigned)events);
    if (reports == 0) {
        ag_console_puts("nothing has reported: check `log` for what attached\n");
    }
    return 0;
}

/* Defined further down with the other SYSTEM.CFG writers. */
static ag_err_t cfg_replace_section(const char *section, const char *body);

/*
 * `mouse speed N`: how far the pointer goes, in per cent, now and after the
 * next boot.  The file is what makes it last - a setting that is gone after a
 * reset is a setting nobody trusts - so it is written at once, the [mouse]
 * section replaced and the rest of SYSTEM.CFG left as it stands.
 */
static int cmd_mouse(int argc, char **argv)
{
    if (argc >= 3 && ag_path_icmp(argv[1], "speed") == 0) {
        char *end = NULL;
        const long want = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0') {
            ag_console_puts("usage: mouse speed <10..1000>  (per cent)\n");
            return 1;
        }
        const int32_t got = ag_hidptr_set_speed((int32_t)want);
        char body[32];
        snprintf(body, sizeof(body), "speed = %d\n", (int)got);
        const ag_err_t err = cfg_replace_section("mouse", body);
        ag_console_printf("mouse speed %d%%%s\n", (int)got,
                          (err == AG_OK) ? ", saved to SYSTEM.CFG"
                                         : ", NOT saved (SYSTEM.CFG not written)");
        return (err == AG_OK) ? 0 : 1;
    }
    if (argc >= 2) {
        ag_console_puts("usage: mouse [speed <10..1000>]\n");
        return 1;
    }
    ag_console_printf("mouse speed %d%%\n", (int)ag_hidptr_speed());
    return 0;
}
#endif

static int cmd_uptime(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    const uint64_t us = (uint64_t)ag_port_us();
    const uint32_t total_s = (uint32_t)(us / 1000000u);

    ag_console_printf("up %u:%02u:%02u.%03u\n", (unsigned)(total_s / 3600u),
                      (unsigned)((total_s / 60u) % 60u),
                      (unsigned)(total_s % 60u),
                      (unsigned)((us / 1000u) % 1000u));
    return 0;
}

/*
 * `date set 2026-09-11 14:30[:00]`, UTC, the same clock `date` prints.
 *
 * There is no battery under this clock on any board we have, so this is
 * lost at every power cut and has to be typed again - which is exactly why
 * it has to exist.  Until now the only way to set the time at all was
 * `date sync` over the network, and on the CYD bringing the radio up
 * damages its SYSTEM.CFG, so that board could not have a clock.
 */
static int date_set(int argc, char **argv)
{
    int n[6] = { 0, 0, 0, 0, 0, 0 };

    if (argc < 4) {
        ag_console_puts("date set YYYY-MM-DD HH:MM[:SS]   (UTC)\n");
        return 1;
    }

    /*
     * Parsed by hand rather than with sscanf: nothing else in the shell
     * needs it, and pulling the scanning half of the C library into the
     * firmware to read six integers is not a trade worth making on a part
     * whose image is counted in kilobytes.
     */
    int got = 0;
    for (int a = 2; a <= 3; a++) {
        const char *c = argv[a];
        while (*c != '\0' && got < 6) {
            if (*c < '0' || *c > '9') {
                c++;
                continue;
            }
            int v = 0;
            while (*c >= '0' && *c <= '9') {
                v = v * 10 + (*c - '0');
                c++;
            }
            n[got++] = v;
        }
    }
    if (got < 5) {
        ag_console_puts("date set YYYY-MM-DD HH:MM[:SS]   (UTC)\n");
        return 1;
    }

    const int y = n[0], mo = n[1], d = n[2];
    const int h = n[3], mi = n[4], sec = n[5];
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 ||
        mi > 59 || sec > 60) {
        ag_console_puts("date set: that is not a date and time\n");
        return 1;
    }

    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = sec;
    tm.tm_isdst = 0;

    /* No timezone is set on the board, so mktime's "local" is UTC. */
    const time_t t = mktime(&tm);
    if (t == (time_t)-1) {
        ag_console_puts("date set: that is not a date and time\n");
        return 1;
    }

    struct timeval tv;
    tv.tv_sec = t;
    tv.tv_usec = 0;
    if (settimeofday(&tv, NULL) != 0) {
        ag_console_puts("date set: the clock refused it\n");
        return 1;
    }
    return 0;
}

/*
 * `prompt 2` - another shell, in the slot named, with its own directory.
 *
 * Not a new kind of thing: the slots have always been described as "a
 * shell per slot, plus an application", and until now the one shell moved
 * between them as the focus did.  This gives a slot a prompt that stays
 * there - which is what a window on the desktop will show.
 */
static int cmd_prompt(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("prompt <slot> [dir]   (slot 2..4)\n");
        return 1;
    }
    const int slot = atoi(argv[1]) - 1;
    const ag_err_t err =
        ag_shell_start_in_slot_at(slot, (argc > 2) ? argv[2] : NULL);
    if (err == -AG_EEXIST) {
        ag_console_printf("slot %s already has its own prompt\n", argv[1]);
        return 1;
    }
    if (err != AG_OK) {
        ag_console_printf("prompt: %s\n",
                          ag_loader_api()->sys->strerror(err));
        return 1;
    }
    ag_console_printf("slot %s has its own prompt now; Alt+%s to see it\n",
                      argv[1], argv[1]);
    return 0;
}

static int cmd_date(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "set") == 0) {
        const int err = date_set(argc, argv);
        if (err != 0) {
            return err;
        }
    } else if (argc >= 2 && ag_path_icmp(argv[1], "sync") == 0) {
#if AG_PORT_HAS_SNTP
        const char *server = (argc >= 3) ? argv[2] : NULL;
        ag_console_puts("syncing time...\n");
        const ag_err_t err = ag_port_sntp_sync(server, 10000);
        if (err != AG_OK) {
            ag_console_printf("date sync: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
#else
        ag_console_puts("no SNTP in this build\n");
        return 1;
#endif
    }

    /* Show the wall clock.  UTC: there is no timezone database on the board,
     * and a wrong offset is worse than an honest one. */
    const time_t now = time(NULL);
    struct tm    tm;
    if (gmtime_r(&now, &tm) == NULL) {
        ag_console_puts("date: clock unreadable\n");
        return 1;
    }
    ag_console_printf("%04d-%02d-%02d %02d:%02d:%02d UTC\n", tm.tm_year + 1900,
                      tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
                      tm.tm_sec);
    /* Before a sync the clock is seconds since 1970 plus uptime, i.e. still in
     * 1970 - say so rather than let a 1970 date look like a bug. */
    if (tm.tm_year + 1900 < 2000) {
        ag_console_puts("(clock not set - `date set` by hand, or `date sync`"
                        " from the network)\n");
    }
    return 0;
}

#if defined(CONFIG_ARGON_NET_TELNET) && CONFIG_ARGON_NET_TELNET
static int cmd_telnet(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "on") == 0) {
        const uint16_t port = (argc >= 3) ? (uint16_t)atoi(argv[2]) : 0;
        const ag_err_t err = ag_telnet_start(port);
        if (err != AG_OK) {
            ag_console_printf("telnet on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_printf("telnet listening on port %u\n",
                          (unsigned)ag_telnet_port());
        return 0;
    }
    if (argc >= 2 && ag_path_icmp(argv[1], "off") == 0) {
        ag_telnet_stop();
        ag_console_puts("telnet off\n");
        return 0;
    }
    if (ag_telnet_running()) {
        ag_console_printf("telnet on, port %u\n", (unsigned)ag_telnet_port());
    } else {
        ag_console_puts("telnet off ('telnet on' to open the console on :23)\n");
    }
    return 0;
}
#endif /* CONFIG_ARGON_NET_TELNET */

#if defined(CONFIG_ARGON_NET_SSH) && CONFIG_ARGON_NET_SSH
/* Defined further down with the other SYSTEM.CFG writers; `ssh user` persists
 * the login through it. */
static ag_err_t cfg_replace_section(const char *section, const char *body);

static int cmd_ssh(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "on") == 0) {
        const uint16_t port = (argc >= 3) ? (uint16_t)atoi(argv[2]) : 0;
        const ag_err_t err = ag_ssh_start(port);
        if (err != AG_OK) {
            ag_console_printf("ssh on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_printf("ssh listening on port %u\n",
                          (unsigned)ag_ssh_port());
        return 0;
    }
    if (argc >= 2 && ag_path_icmp(argv[1], "off") == 0) {
        ag_ssh_stop();
        ag_console_puts("ssh off\n");
        return 0;
    }
    if (argc >= 2 && ag_path_icmp(argv[1], "user") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: ssh user <name> [password]\n");
            return 1;
        }
        const char *name = argv[2];
        const char *pass = (argc >= 4) ? argv[3] : "";
        const bool  usable = ag_ssh_set_cred(name, pass);
        /* Persist for next boot; the live value above already took effect. */
        char body[128];
        snprintf(body, sizeof(body), "user = %s\npass = %s\n", name, pass);
        const ag_err_t cerr = cfg_replace_section("ssh", body);
        if (cerr != AG_OK) {
            ag_console_printf("ssh user: set for now, but not saved (%s)\n",
                              ag_loader_api()->sys->strerror(cerr));
        }
        if (usable) {
            ag_console_printf("ssh login: %s (password set)\n", name);
        } else {
            ag_console_printf("ssh login: %s (no password - logins refused)\n",
                              name);
        }
        return 0;
    }
    if (ag_ssh_running()) {
        ag_console_printf("ssh on, port %u%s\n", (unsigned)ag_ssh_port(),
                          ag_ssh_have_login() ? "" : " (no login set)");
    } else {
        ag_console_puts("ssh off ('ssh on' to open the server on :22)\n");
    }
    return 0;
}
#endif /* CONFIG_ARGON_NET_SSH */

static int cmd_color(int argc, char **argv)
{
    if (argc != 3) {
        ag_console_puts("usage: color <fg> <bg>, values 0-15\n");
        return 1;
    }

    const int fg = atoi(argv[1]);
    const int bg = atoi(argv[2]);
    if (fg < 0 || fg > 15 || bg < 0 || bg > 15) {
        ag_console_puts("colour values are 0 to 15\n");
        return 1;
    }

    ag_console_lock();
    ag_screen_set_attr(ag_console_screen(),
                       AG_ATTR((uint8_t)fg, (uint8_t)bg));
    ag_console_unlock();
    return 0;
}

static void print_load_error(const char *path, ag_err_t err)
{
    /*
     * The loader's own words - see ag_loader_why().
     *
     * This used to be a table right here, which meant the shell's `run`
     * explained itself in a sentence and every other path printed a bare
     * number: a board refused an image built for the other instruction set
     * and what reached the screen was "returned -45", which is correct,
     * useless, and indistinguishable from a program that chose to return -45.
     * A second copy of a user-facing table is a second copy to drift.
     */
    ag_console_printf("%s: %s\n", path, ag_loader_why(err));
}

static const char *shell_path_env(void)
{
    const ag_cfg_t *cfg = ag_sysconfig();
    if (cfg == NULL) {
        return NULL;
    }
    return ag_cfg_get(cfg, "shell.path", NULL);
}

/*
 * AUTOEXEC with a home program installed (argon/home.h): that is what the
 * board shows, so whatever AUTOEXEC would have put on the screen is left out
 * - a file manager, a desktop - and is there again when home is taken away.
 * `run /b` is not on the screen and runs.
 */
static bool s_boot_home;

static bool home_instead(const char *what)
{
    if (s_boot_home) {
        ag_console_printf("AUTOEXEC: %s not started, there is a home program\n",
                          what);
    }
    return s_boot_home;
}

/*
 * Spawn into the focused user slot.  `path` is the resolved image; argv[0]
 * should be that path (or the name the user typed — loader uses `path`).
 */
static int spawn_in_slot(const char *path, int argc, char **argv,
                         bool detach_only, bool system_core)
{
    if (!detach_only && home_instead(path)) {
        return 0;
    }
    if (ag_session_is_system()) {
        ag_console_puts("run: use a user slot (Alt+1..4)\n");
        return 1;
    }

    /*
     * Pin the target slot before spawn: Alt+N can race on the console task and
     * would otherwise bind the new app into whichever slot is focused at the
     * moment bind runs.
     */
    const int target_slot = ag_session_focused();

    ag_pid_t       pid = 0;
    const ag_err_t err = ag_proc_spawn(
        path, argc, argv,
        (uint32_t)AG_SPAWN_BACKGROUND | (uint32_t)AG_SPAWN_NO_SESSION |
            (system_core ? (uint32_t)AG_SPAWN_SYSTEM_CORE : 0u),
        &pid);
    if (err != AG_OK) {
        print_load_error(path, err);
        return 1;
    }

    char name[32] = "app";
    for (uint32_t i = 0;; i++) {
        ag_procinfo_t info;
        if (ag_proc_info(i, &info) != AG_OK) {
            break;
        }
        if (info.pid == pid) {
            memcpy(name, info.name, sizeof(name) - 1);
            name[sizeof(name) - 1] = '\0';
            break;
        }
    }

    /*
     * WHERE IT GOES, and the whole difference /b makes.
     *
     * A slot has one program, and the keyboard belongs to whoever holds the
     * slot.  So binding a background program into the slot the shell is sitting
     * in takes the keyboard away from the shell: the prompt is still drawn and
     * still redrawn, and not one character typed at it is ever seen again -
     * they go to a program that is not reading them.  That is not a background
     * program, it is a foreground program with an invisible grip on the console.
     *
     * It cost a whole test run to see, because the symptom is that a command
     * "did not arrive" rather than that the shell is deaf.
     *
     * So /b looks for any OTHER free slot and leaves this one alone.  Its
     * output still reaches the journal and the log echo, which is where the
     * output of something running in the background belongs.
     */
    bool placed = false;
    if (detach_only) {
        for (int i = 0; i < AG_SESSION_SLOTS; i++) {
            if (i == target_slot) {
                continue;
            }
            if (ag_session_bind_to(pid, name, i) == AG_OK) {
                placed = true;
                break;
            }
        }
        if (!placed) {
            /* Every other slot is taken.  Say so rather than quietly stealing
             * the keyboard - the user can free a slot and try again. */
            ag_console_puts("run /b: no free slot; it shares this one and the "
                            "prompt will not answer until it ends\n");
        }
    }
    if (!placed && ag_session_bind_to(pid, name, target_slot) != AG_OK) {
        /* Target slot already has an app — keep whatever free slot spawn used. */
        (void)ag_session_bind(pid, name);
    }

    const int slot = ag_session_slot_of(pid);

    /*
     * Focus the new app only if the user stayed on the launch slot.  Alt+N
     * during a long load must not yank them back from another slot.
     *
     * Before the line that announces it, and that order is load-bearing.  An
     * application that starts printing at once fills the console, and the
     * announcement then waits its turn - measured at eight seconds on the CYD
     * with an application printing twelve thousand characters a second.  With
     * the focus taken after it, those eight seconds are a running application
     * in a focused slot with no foreground process, so Ctrl+C reaches nothing
     * and the board looks like it is ignoring the keyboard.  It was.
     */
    if (!detach_only && slot >= 0 && ag_session_focused() == target_slot) {
        (void)ag_session_focus(slot);
    }

    ag_console_printf("started pid %u in slot %d (loading)\n", (unsigned)pid,
                      slot >= 0 ? ag_session_display_number(slot) : -1);
    return 0;
}

static int launch_resolved(const char *path, int argc, char **argv,
                           bool detach_only, bool system_core)
{
    if (ag_shell_is_script(path)) {
        if (argc > 1) {
            ag_console_puts("script: arguments are ignored\n");
        }
        return ag_shell_run_script(path);
    }
    return spawn_in_slot(path, argc, argv, detach_only, system_core);
}

static int cmd_run(int argc, char **argv)
{
    bool detach_only = false;
    bool system_core = false;
    int  first = 1;

    /*
     * Switches, in any order, before the file.
     *
     * An application runs on the application core, away from the console and
     * the shells, so that one which never yields cannot take the prompt with
     * it.  /s puts it on the system core instead, which is an escape hatch
     * rather than an optimisation: measured on the ESP32-A1S, the same take
     * through the valve emulator runs 1756 us a block on the application core
     * and 1832 on the system core, so the safe side is also the fast one.
     * (A first measurement said the opposite, loudly.  It was taken in a slot
     * still carrying the wreckage of a wedged application, and repeating it
     * from a fresh boot each time reversed it.  Measure twice here.)
     *
     * What /s costs is the thing this default was introduced for: a program
     * on the system core that stops yielding takes every shell with it, and
     * the board has to be reset.
     */
    while (argc > first) {
        if (ag_path_icmp(argv[first], "/b") == 0) {
            detach_only = true;
            first++;
        } else if (ag_path_icmp(argv[first], "/s") == 0) {
            system_core = true;
            first++;
        } else {
            break;
        }
    }
    if (argc <= first) {
        ag_console_puts("usage: run [/b] <file> [arguments]\n");
        ag_console_puts("  starts in the current user slot (or a free one)\n");
        ag_console_puts("  /b  same, without switching focus to the app\n");
        ag_console_puts("  /s  on the system core: faster on this board, but\n");
        ag_console_puts("      a program that stops yielding takes the shell\n");
        ag_console_puts("  .bat/.cmd run as shell scripts (line by line)\n");
        ag_console_puts("  Alt+1..4 / fg <slot|pid>; Ctrl+\\ = system shell\n");
        return 1;
    }

    char resolved[AG_PATH_MAX];
    const ag_err_t rerr =
        ag_shell_resolve_cmd(argv[first], s_cwd, shell_path_env(), resolved,
                             sizeof(resolved));
    if (rerr != AG_OK) {
        /*
         * Not here.  If there is another node, ask it - and say so.
         *
         * This is the placement rule at its simplest and, it turns out, its
         * most honest: the plan says move the process to the data, and the
         * first datum a program needs is its own image.  A file that is on the
         * other node IS the statement that the program belongs there, and it
         * needs no manifest, no policy table and no names.
         *
         * The manifest was the intended source of this decision, and it still
         * is for the harder half - "this program wants a sound card" cannot be
         * read off a directory.  But it has a constraint nobody had noticed:
         * to decide by manifest you must READ the manifest, which means
         * reading the file, which means the file has to be reachable from the
         * node deciding.  With one card per node it is not.  So the easy half
         * is done by where the file is, and the hard half waits for the
         * filesystem to cross the wire.
         *
         * Only for "no such file": a file that is here and will not load is a
         * broken file, and running it somewhere else would turn one clear
         * error into two confusing ones.
         */
        if (rerr == -AG_ENOENT && !detach_only && ag_linkprov_bound()) {
            char line[AG_PATH_MAX + 64];
            size_t at = 0;
            for (int i = first; i < argc; i++) {
                const size_t n = strlen(argv[i]);
                if (at + n + 2u >= sizeof(line)) {
                    at = 0;
                    break;
                }
                if (at > 0) {
                    line[at++] = ' ';
                }
                memcpy(line + at, argv[i], n);
                at += n;
            }
            if (at > 0) {
                line[at] = '\0';
                ag_console_printf("not here; running it on %s\n",
                                  ag_linkprov_active());
                int32_t        code = 0;
                const ag_err_t err = ag_nodeproc_run(line, 60000u, &code);
                if (err == AG_OK) {
                    if (code < 0) {
                        ag_console_printf("did not run there either: %d\n",
                                          (int)code);
                        return 1;
                    }
                    /*
                     * SAID, and in the same words a run that stayed here is
                     * said in.  This printed nothing at all on success, so a
                     * run that crossed the wire ended in silence: the program's
                     * output arrived and then the prompt came back, with no way
                     * to tell a program that finished from one still running
                     * over there.  `link run` has always reported this - the
                     * two ways of asking for the same thing answered
                     * differently.
                     *
                     * It cost more than tidiness.  The harness waits for
                     * "returned " to know a `run` is over (tools\qemu-boot.ps1)
                     * and there was no such line, so every remote run in a
                     * scripted scenario burned the whole command timeout -
                     * seven minutes in xclutest - and the node it had been
                     * talking to reached the end of its own script and exited
                     * while it waited.  Anything asked after that got no answer
                     * at all, which is where "a node serves exactly one remote
                     * run per session" came from.  There was no such rule.
                     */
                    ag_console_printf("returned %d from %s\n", (int)code,
                                      ag_linkprov_active());
                    return (code == 0) ? 0 : 1;
                }
                /* Fall through to the local error: a neighbour that could not
                 * run it does not change what is wrong here. */
                ag_console_printf("  (the other node: %d)\n", (int)err);
            }
        }
        print_load_error(argv[first], rerr);
        return 1;
    }
    /*
     * The file is here.  The other half of placement: can this node do what the
     * program says it needs, and if not, can the neighbour?
     *
     * The program moves and the FILE DOES NOT, which is the whole difficulty
     * and the reason this waited for a filesystem over the wire: the far node
     * has to read an image off this node's card.  It does that through its own
     * view of us - `/node` there is this node's root - so the path sent over is
     * the local one with that prefix.
     */
    if (!detach_only && ag_linkprov_bound()) {
        ag_axe_header_t h;
        if (ag_loader_peek(resolved, NULL, &h) == AG_OK) {
            const uint32_t unmet = ag_proc_unmet_needs(h.flags);
            /*
             * A screen this node HAS but has already given away.
             *
             * Not an unmet need - the hardware is here and the loader would
             * start the program quite happily, by taking the glass from
             * whatever is on it.  That is the DOS answer and it is the wrong
             * one for a system with two boards: the model Maxim asked for is a
             * second monitor, where a new application opens on a screen nobody
             * is using rather than on top of the one being watched.
             *
             * So this is a reason to look next door even when nothing is
             * missing, and the neighbour answers the same question about its
             * own glass before accepting.
             */
            const bool glass_taken =
                (h.flags & AG_AXE_NEEDS_GFX) != 0 &&
                ag_display_owner() != AG_PID_KERNEL;
            if (unmet != 0 || glass_taken) {
                /*
                 * WHICH NEIGHBOUR.  The one `link use` last named was the only
                 * one asked, so on the C3 between the Zero and the CYD a
                 * program that needs a screen went to the Zero's framebuffer in
                 * memory - 1 490 frames a second drawn where nobody could see -
                 * with the CYD's panel one wire away (26 Sep 2026).  Asked of
                 * the neighbour whose device fits (noderdev knows which screen
                 * is a panel), then the selection is given back as it was.
                 */
                const int32_t  was_wire = ag_linkprov_current();
                const uint16_t was_target = ag_linkprov_target();
                const int32_t  best = ag_noderdev_wire_for(h.flags);
                bool           moved = false;
                if (best >= 0 && best != was_wire &&
                    ag_linkprov_select(best) == AG_OK) {
                    const char *peer = ag_node_peer_name_at(best);
                    ag_linkprov_set_target(peer != NULL ? ag_node_hash(peer)
                                                        : 0u);
                    moved = true;
                }
                int rc = -1;
                const int32_t there = ag_nodedev_can(h.flags, 8000u);
                if (there == 1) {
                    char line[AG_PATH_MAX + 64];
                    int  at = snprintf(line, sizeof(line), "%s%s",
                                       AG_NODEDRV_MOUNT, resolved);
                    for (int i = first + 1; i < argc && at > 0; i++) {
                        at += snprintf(line + at, sizeof(line) - (size_t)at,
                                       " %s", argv[i]);
                    }
                    if (at > 0 && (size_t)at < sizeof(line)) {
                        /*
                         * Which reason, in the words of the reason.  "This
                         * screen is busy" and "this board has no screen" lead
                         * to the same place and are different facts, and an
                         * operator who is told the wrong one goes looking for
                         * hardware that is sitting in front of them.
                         */
                        /*
                         * And in the journal, not only on the screen.
                         *
                         * "Where did my program go" is a question asked after
                         * the fact, by somebody who was not watching - and the
                         * console is twenty-five lines that an application may
                         * own by then.  A placement decision that exists only
                         * as a line that has scrolled away is a decision nobody
                         * can audit.
                         */
                        ag_log(AG_LOG_INFO, "proc",
                               "%s placed on %s (%s)", resolved,
                               ag_linkprov_active(),
                               (unmet == 0) ? "this screen is busy"
                                            : "this node cannot");
                        if (unmet == 0) {
                            ag_console_printf(
                                "this screen is busy; running it on %s\n",
                                ag_linkprov_active());
                        } else {
                            ag_console_printf(
                                "needs %s; running it on %s\n",
                                ((unmet & AG_AXE_NEEDS_GFX) != 0) ? "a display"
                                : ((unmet & AG_AXE_NEEDS_NET) != 0)
                                    ? "networking"
                                    : "audio",
                                ag_linkprov_active());
                        }
                        int32_t        code = 0;
                        const ag_err_t err = ag_nodeproc_run(line, 120000u,
                                                             &code);
                        if (err == AG_OK) {
                            if (code < 0) {
                                ag_console_printf(
                                    "did not run there either: %d\n",
                                    (int)code);
                                rc = 1;
                                goto placed;
                            }
                            /* The same sentence as the other placement path
                             * above, for the same reason. */
                            ag_console_printf("returned %d from %s\n",
                                              (int)code,
                                              ag_linkprov_active());
                            rc = (code == 0) ? 0 : 1;
                            goto placed;
                        }
                        ag_console_printf("  (the other node: %d)\n",
                                          (int)err);
                    }
                }
                /*
                 * A neighbour that said no, or did not answer, changes nothing:
                 * start it here and let the loader give its own clear refusal.
                 * Guessing on its behalf would replace one true message with a
                 * different one.
                 */
            placed:
                if (moved) {
                    (void)ag_linkprov_select(was_wire);
                    ag_linkprov_set_target(was_target);
                }
                if (rc >= 0) {
                    return rc;
                }
            }
        }
    }

    argv[first] = resolved;
    return launch_resolved(resolved, argc - first, &argv[first], detach_only,
                           system_core);
}

static int cmd_call(int argc, char **argv)
{
    if (argc != 2) {
        ag_console_puts("usage: call <script.bat|.cmd>\n");
        ag_console_puts("  runs a shell command script (same as typing its name)\n");
        return 1;
    }
    char resolved[AG_PATH_MAX];
    const ag_err_t err =
        ag_shell_resolve_cmd(argv[1], s_cwd, shell_path_env(), resolved,
                             sizeof(resolved));
    if (err != AG_OK) {
        ag_console_printf("%s: not found\n", argv[1]);
        return 1;
    }
    if (!ag_shell_is_script(resolved)) {
        ag_console_puts("call: not a .bat/.cmd script\n");
        return 1;
    }
    return ag_shell_run_script(resolved);
}

/*
 * Move a running program to the other board.
 *
 * Everything this prints is about CONSENT, because that is what migration is
 * here.  A program that never promised is refused by name rather than by a
 * number; one that was asked and simply ended without handing anything over
 * has DECLINED, and that is a legitimate answer which has to be said plainly -
 * it is also gone, and an operator who is not told would look for it on the
 * other board.
 */
static int cmd_migrate(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("usage: migrate <pid>\n");
        ag_console_puts("  asks it to move to the other node; it must have "
                        "said it can\n");
        return 1;
    }
    const ag_pid_t pid = (ag_pid_t)atoi(argv[1]);
    if (pid <= 0) {
        ag_console_printf("migrate: %s is not a pid\n", argv[1]);
        return 1;
    }

    const ag_err_t e = ag_migrate_away(pid, 15000u);
    switch (e) {
    case AG_OK:
        ag_console_printf("pid %d is now on %s\n", (int)pid,
                          ag_linkprov_active());
        return 0;
    case -AG_ENOTSUP:
        ag_console_printf("pid %d never said it could move\n", (int)pid);
        return 1;
    case -AG_ENODEV:
        ag_console_puts("no link bound; there is nowhere to move it to\n");
        return 1;
    case -AG_EAGAIN:
        ag_console_printf("pid %d ended without saving: it declined, and it "
                          "is gone\n", (int)pid);
        return 1;
    case -AG_ETIMEDOUT:
        ag_console_printf("pid %d did not answer; it is still here\n",
                          (int)pid);
        return 1;
    default:
        ag_console_printf("migrate %d: %d\n", (int)pid, (int)e);
        return 1;
    }
}

static int cmd_log(int argc, char **argv)
{
    uint32_t want = UINT32_MAX;

    for (int i = 1; i < argc; i++) {
        if (ag_path_icmp(argv[i], "clear") == 0) {
            ag_log_clear();
            ag_console_puts("journal cleared\n");
            return 0;
        }
        if (ag_path_icmp(argv[i], "-n") == 0 && i + 1 < argc) {
            const int n = atoi(argv[++i]);
            if (n > 0) {
                want = (uint32_t)n;
            }
        }
    }

    const ag_journal_t *j = ag_log_journal();
    const uint32_t      held = ag_journal_count(j);
    const uint32_t      skip = (want < held) ? (held - want) : 0;

    ag_journal_iter_t it;
    ag_journal_begin(j, &it);

    char     line[AG_JOURNAL_LINE_MAX];
    uint32_t index = 0;
    while (ag_journal_next(j, &it, line, sizeof(line))) {
        if (index++ < skip) {
            continue;
        }
        ag_console_printf("%s\n", line);
    }

    const uint32_t lost = ag_journal_lost(j);
    ag_console_printf("\n%u lines held in %u KB",
                      (unsigned)held, (unsigned)(j->size / 1024u));
    if (lost > 0) {
        ag_console_printf(", %u older lines already overwritten",
                          (unsigned)lost);
    }
    ag_console_puts("\n");
    return 0;
}

/*
 * The screen holds bytes; this says what they mean.  Changing the page does not
 * rewrite what is already on the screen - the same as changing the font on a PC -
 * so the sensible time to do it is before printing the text it is meant for.
 */
static int cmd_chcp(int argc, char **argv)
{
    if (argc < 2) {
        const ag_cp_t now = ag_cp_active();
        ag_console_printf("active code page: %u  (%s)\n",
                          (unsigned)ag_cp_number(now), ag_cp_title(now));
        for (int i = 0; i < AG_CP_COUNT; i++) {
            if ((ag_cp_t)i != now) {
                ag_console_printf("  %u  %s\n",
                                  (unsigned)ag_cp_number((ag_cp_t)i),
                                  ag_cp_title((ag_cp_t)i));
            }
        }
        return 0;
    }

    ag_cp_t chosen;
    if (!ag_cp_from_number((uint16_t)atoi(argv[1]), &chosen)) {
        ag_console_printf("%s: no such code page\n", argv[1]);
        return 1;
    }

    ag_cp_set_active(chosen);

    /* Every row has to be sent again: the same bytes now mean other characters. */
    ag_console_lock();
    ag_screen_mark_all_dirty(ag_console_screen());
    ag_console_unlock();

    ag_console_printf("active code page: %u\n", (unsigned)ag_cp_number(chosen));
    return 0;
}

static int cmd_errorlevel(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    ag_console_printf("%d\n", s_last_status);
    return 0;
}

static int cmd_reboot(int argc, char **argv)
{
    /*
     * `reboot /download` comes back up as the chip's OWN ROM LOADER, so that
     * something on the other end of a wire can flash this board - see
     * docs/user/06-flashing-a-coprocessor.md.  It is the software half of the
     * classic strap-and-reset dance, and it exists because on the boards this
     * matters for the reset line is not brought out at all.
     *
     * A switch on `reboot` rather than a command of its own, because it IS a
     * restart and a person looking for how to restart differently will look
     * here.  What comes back is not this system, which is why it says so and
     * why it says the price out loud.
     */
    if (argc >= 2 && (ag_path_icmp(argv[1], "/download") == 0 ||
                      ag_path_icmp(argv[1], "/d") == 0)) {
        if (!ag_port_download_boot_capable()) {
            /*
             * Said as the WIRING it implies, not as "unsupported".  The answer
             * to this on an ESP32 is two wires and a flasher that drives them,
             * which the person holding the board can act on; "not supported"
             * is a dead end they would have to go and research.
             */
            ag_console_puts(
                "this part has no software download boot: hold its boot pin "
                "low\n  and pulse its reset line instead (ESPFLASH.AXE "
                "-r <gpio0> <rst>)\n");
            return 1;
        }
        /*
         * THE PRICE, BEFORE THE FACT.  The bit lives in the RTC domain, a
         * software reset does not clear it, and nothing in the ROM or in
         * ESP-IDF clears it either.  A board sent here is a loader until it
         * loses power - so anybody typing this on a board they cannot reach
         * the plug of should know that before they press return, not after.
         */
        ag_console_puts(
            "restarting as the ROM loader; it stays one until the power is "
            "cut\n");
        ag_console_sync();
        ag_port_download_boot();
        /* Only reached if the port declined after all. */
        ag_console_puts("it did not go\n");
        return 1;
    }
    (void)argc;
    (void)argv;

    ag_console_puts("restarting...\n");
    ag_console_sync();
    ag_port_restart();
    return 0;
}

static int cmd_ps(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    ag_console_puts(
        "  pid  name              state        prio    memory\n");

    uint32_t shown = 0;
    for (uint32_t i = 0;; i++) {
        ag_procinfo_t info;
        if (ag_proc_info(i, &info) != AG_OK) {
            break;
        }
        ag_console_printf("  %-4u %-17s %-12s %-7s %5u KB%s\n",
                          (unsigned)info.pid, info.name,
                          ag_proc_state_name(info.state),
                          ag_proc_prio_name((ag_proc_prio_t)info.priority),
                          (unsigned)(info.mem_used / 1024u),
                          info.foreground ? "  (foreground)" : "");
        shown++;
    }

    /*
     * And the other node, in the same table.  One `ps` for the system was asked
     * for in the same breath as one `dev`, and for the same reason: how many
     * boards there are is not the operator's problem.
     */
    if (ag_linkprov_bound()) {
        ag_procinfo_t far_info[8];
        const int32_t n = ag_nodeps_list(far_info, 8, 5000u);
        const char   *peer = ag_node_peer_name();
        if (n < 0) {
            /*
             * Said, not swallowed.  A neighbour that has stopped answering is
             * news; an empty space where its processes were is not, and a `ps`
             * that shows nothing for a board that has gone quiet is a `ps` that
             * lies about the system.
             */
            ag_console_printf("  (%s did not answer: %d)\n",
                              (peer != NULL) ? peer : "the other node", (int)n);
        } else {
            for (int32_t i = 0; i < n; i++) {
                char qualified[40];
                snprintf(qualified, sizeof(qualified), "%s.%u",
                         (peer != NULL) ? peer : "there",
                         (unsigned)far_info[i].pid);
                ag_console_printf(
                    "  %-4s %-17s %-12s %-7s %5u KB%s\n", qualified,
                    far_info[i].name, ag_proc_state_name(far_info[i].state),
                    ag_proc_prio_name((ag_proc_prio_t)far_info[i].priority),
                    (unsigned)(far_info[i].mem_used / 1024u),
                    far_info[i].foreground ? "  (foreground there)" : "");
                shown++;
            }
        }
    }

    if (shown == 0) {
        ag_console_puts("  no applications loaded\n");
    }

    /*
     * And the driver tasks that run above applications, with what they spent
     * of their budget in the window that just closed.  They are not processes
     * and have no pid, but they are the only things on this machine that can
     * starve one, so this is where a person looks when an application is slow
     * for no reason it can see.
     */
    for (uint32_t i = 0;; i++) {
        const char *name = NULL;
        uint32_t    used = 0, budget = 0;
        int         standing = 0;
        if (!ag_budget_report(i, &name, &used, &budget, &standing)) {
            break;
        }
        if (i == 0) {
            ag_console_puts("  tasks on a budget, per 100 ms window:\n");
        }
        ag_console_printf("  %-17s used %3u ms of %3u%s\n", name,
                          (unsigned)used, (unsigned)budget,
                          (standing < 0)   ? "  (held down)"
                          : (standing > 0) ? "  (raised: light)"
                                           : "");
    }

    return 0;
}

/* Bytes, kilobytes or megabytes, whichever makes the number readable. */
static void human_size(uint64_t bytes, char *out, size_t len)
{
    if (bytes == 0) {
        snprintf(out, len, "%s", "-");
    } else if (bytes < 1024u) {
        snprintf(out, len, "%u B", (unsigned)bytes);
    } else if (bytes < 1024u * 1024u) {
        snprintf(out, len, "%u KB", (unsigned)(bytes / 1024u));
    } else {
        snprintf(out, len, "%u MB", (unsigned)(bytes / (1024u * 1024u)));
    }
}

static void dev_flag_text(uint32_t flags, char *out, size_t len)
{
    out[0] = '\0';
    const struct {
        uint32_t    bit;
        const char *text;
    } names[] = {
        {AG_DEVF_EXCLUSIVE, "exclusive"},
        {AG_DEVF_READONLY, "read-only"},
        {AG_DEVF_HOTPLUG, "removable"},
        {AG_DEVF_DMA, "dma"},
        {AG_DEVF_BUSY, "open"},
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if ((flags & names[i].bit) == 0) {
            continue;
        }
        if (out[0] != '\0') {
            strncat(out, " ", len - strlen(out) - 1);
        }
        strncat(out, names[i].text, len - strlen(out) - 1);
    }
}

/*
 * What is registered, and what one device is.  The listing is the answer to
 * "what does this board have", which on a system whose whole point is being
 * brought up on an unknown board is the first question anybody asks.
 */
/*
 * `dev default [class [name|auto]]` - which device a class uses when a
 * program names none: where sound comes out, which screen a program draws on.
 * The names are the ones `dev` lists; a neighbour's devices are in that list
 * like this board's own, and nothing here asks which wire one is on.
 */
static const struct {
    const char    *word;
    ag_dev_class_t cls;
} k_default_classes[] = {
    {"audio", AG_DEV_AUDIO},
    {"display", AG_DEV_DISPLAY},
    {"net", AG_DEV_NET},
    {"input", AG_DEV_INPUT},
};

static int cmd_dev_default(int argc, char **argv)
{
    const size_t n = sizeof(k_default_classes) / sizeof(k_default_classes[0]);
    if (argc < 3) {
        for (size_t i = 0; i < n; i++) {
            const char *c = ag_dev_default_chosen(k_default_classes[i].cls);
            ag_console_printf("%-8s %s\n", k_default_classes[i].word,
                              (c != NULL) ? c : "auto");
        }
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (ag_path_icmp(argv[2], k_default_classes[i].word) != 0) {
            continue;
        }
        const ag_dev_class_t cls = k_default_classes[i].cls;
        if (argc < 4) {
            const char *c = ag_dev_default_chosen(cls);
            ag_console_printf("%s\n", (c != NULL) ? c : "auto");
            return 0;
        }
        const bool automatic = ag_path_icmp(argv[3], "auto") == 0;
        const ag_err_t err = ag_dev_default_choose(cls, automatic ? NULL : argv[3]);
        if (err != AG_OK) {
            ag_console_printf("dev default: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        if (automatic) {
            ag_console_printf("%s: back to the best there is\n", argv[2]);
        } else if (strchr(argv[3], '+') != NULL) {
            ag_device_t *g[8];
            const int    n = ag_dev_default_group(cls, g, 8);
            ag_console_printf("%s: all of %s - %d of them here now\n", argv[2],
                              argv[3], n);
        } else if (ag_dev_find(argv[3]) == NULL) {
            ag_console_printf("%s: %s is not in the list (yet); nothing until it "
                              "is\n", argv[2], argv[3]);
        } else {
            ag_console_printf("%s: %s\n", argv[2], argv[3]);
        }
        return 0;
    }
    ag_console_puts("usage: dev default [audio|display|net|input [name|auto]]\n");
    return 1;
}

static int cmd_dev(int argc, char **argv)
{
    if (argc > 1 && ag_path_icmp(argv[1], "default") == 0) {
        return cmd_dev_default(argc, argv);
    }
    if (argc > 1) {
        ag_device_t *dev = ag_dev_find(argv[1]);
        if (dev == NULL) {
            ag_console_printf("%s: no such device\n", argv[1]);
            return 1;
        }

        char size[16];
        char flags[64];
        human_size(ag_dev_size(dev), size, sizeof(size));
        dev_flag_text(dev->flags | (dev->open_count ? AG_DEVF_BUSY : 0), flags,
                      sizeof(flags));

        ag_console_printf("name    %s\n", dev->name);
        ag_console_printf("class   %s\n", ag_dev_class_name(dev->cls));
        ag_console_printf("driver  %s\n", dev->driver);
        ag_console_printf("size    %s\n", size);
        ag_console_printf("open    %u\n", (unsigned)dev->open_count);
        ag_console_printf("flags   %s\n", (flags[0] != '\0') ? flags : "-");
        ag_console_printf("path    d:\\%s\n", dev->name);

        ag_geometry_t geo;
        if (ag_dev_ioctl(dev, AG_IOC_GEOMETRY, &geo, sizeof(geo)) == AG_OK) {
            ag_console_printf("sectors %u of %u bytes\n",
                              (unsigned)geo.sectors, (unsigned)geo.sector_size);
        }
        return 0;
    }

    const bool narrow = narrow_screen();

    ag_console_puts(narrow ? "name     class    driver\n"
                           : "name      class     driver      size       flags\n");

    uint32_t shown = 0;
    for (uint32_t i = 0;; i++) {
        ag_devinfo_t info;
        if (ag_dev_info(i, AG_DEV_ANY, &info) != AG_OK) {
            break;
        }

        if (narrow) {
            /* Size and flags are one `dev <name>` away, and that fits. */
            ag_console_printf("%-8s %-8s %s\n", info.name,
                              ag_dev_class_name(info.cls), info.driver);
            shown++;
            continue;
        }

        char size[16];
        char flags[64];
        human_size(ag_dev_size(ag_dev_find(info.name)), size, sizeof(size));
        dev_flag_text(info.flags, flags, sizeof(flags));

        ag_console_printf("%-9s %-9s %-11s %-10s %s\n", info.name,
                          ag_dev_class_name(info.cls), info.driver, size,
                          flags);
        shown++;
    }

    if (shown == 0) {
        ag_console_puts("no devices\n");
    }

    /*
     * And the other node's, under a rule of its own.
     *
     * Asked for rather than cached: a cache would be a second answer to "what
     * is there", and the moment the two disagree the operator believes the
     * stale one.  It costs one message and one answer, and `dev` is not a hot
     * path.
     *
     * Marked rather than renamed.  `n2.pcm0` is the decided form and it needs
     * node names, which are what a THIRD board makes necessary - with two,
     * "the other one" is unambiguous and a prefix would be ceremony.
     */
    if (ag_linkprov_bound()) {
        ag_devinfo_t far_dev[12];
        const int32_t n =
            ag_nodedev_list(far_dev, (uint32_t)(sizeof(far_dev) /
                                                sizeof(far_dev[0])), 3000);
        if (n < 0) {
            /* Said, not swallowed: a neighbour that has stopped answering is
             * news, and an empty space where its devices were is not. */
            ag_console_printf("\nthe other node did not answer (%d)\n", (int)n);
        } else {
            /*
             * By name once it has given one.  "The other node" is enough for
             * two boards and stops being enough at three - and a name is the
             * only form of this that can be typed into a config file.
             */
            const char *peer = ag_node_peer_name();
            if (peer != NULL) {
                ag_console_printf("\non %s, over %s:\n", peer,
                                  ag_linkprov_active());
            } else {
                ag_console_printf("\non the other node, over %s:\n",
                                  ag_linkprov_active());
            }
            if (n == 0) {
                ag_console_puts("  nothing\n");
            }
            for (int32_t i = 0; i < n; i++) {
                ag_console_printf(narrow ? "  %-8s %-8s %s\n"
                                         : "  %-9s %-9s %s\n",
                                  far_dev[i].name,
                                  ag_dev_class_name(far_dev[i].cls),
                                  far_dev[i].driver);
            }
        }
    }
    return 0;
}

#define DRV_CFG_PATH     "/sys/SYSTEM.CFG"
/* Lowercase: LittleFS is case-sensitive; c:\drv\… resolves to /sys/drv/… */
#define DRV_DIR_PATH     "/sys/drv"
#define DRV_COPY_CHUNK   4096
#define CFG_TMP_PATH     "/sys/SYSTEM.NEW"
#define CFG_BAK_PATH     "/sys/SYSTEM.OLD"

/*
 * Whether this line of SYSTEM.CFG is `device = <dos_path>` inside [modules],
 * keeping track of which section the walk is in.  `cut` is a piece of a line
 * longer than the reader's buffer: neither a header nor a device line.
 */
static bool cfg_is_device_line(bool *in_modules, const char *line, size_t len,
                               bool cut, const char *dos_path)
{
    char  buf[192];
    char *s;
    char *eq;

    if (cut) {
        return false;
    }
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1u;
    }
    memcpy(buf, line, len);
    buf[len] = '\0';

    s = buf;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    if (*s == ';' || *s == '#' || *s == '\0') {
        return false;
    }
    if (*s == '[') {
        char *end = strchr(s, ']');
        if (end != NULL) {
            *end = '\0';
            *in_modules = (ag_path_icmp(s + 1, "modules") == 0);
        } else {
            *in_modules = false;
        }
        return false;
    }
    if (!*in_modules) {
        return false;
    }
    eq = strchr(s, '=');
    if (eq == NULL) {
        return false;
    }
    char *key = s;
    /*
     * Where the value starts, taken before anything moves.  It used to be
     * computed as eq + 1 *after* the loop below had walked eq backwards over
     * the spaces in front of the '=', so for the one spelling this file is
     * actually written in - `device = path`, with spaces - it pointed at the
     * byte that had just been set to nul.  Every value read as empty, no line
     * ever matched, and `drv install` of a driver that was already installed
     * added it again: SYSTEM.CFG grew a second copy of the same module and
     * loaded it twice on every boot.
     */
    char *val = eq + 1;

    *eq = '\0';
    while (eq > key && (eq[-1] == ' ' || eq[-1] == '\t')) {
        eq--;
        *eq = '\0';
    }
    while (*val == ' ' || *val == '\t') {
        val++;
    }
    return ag_path_icmp(key, "device") == 0 && ag_path_icmp(val, dos_path) == 0;
}

/* Writes all of `n` bytes, or why not. */
static ag_err_t cfg_write_all(ag_handle_t h, const char *text, size_t n)
{
    size_t off = 0;
    while (off < n) {
        const int32_t w = ag_vfs_write(h, text + off, n - off);
        if (w <= 0) {
            return (w < 0) ? (ag_err_t)w : -AG_ENOSPC;
        }
        off += (size_t)w;
    }
    return AG_OK;
}

/* One line of SYSTEM.CFG, without its newline; see cfg_each_line. */
typedef ag_err_t (*cfg_line_fn)(void *ctx, const char *line, size_t len,
                                bool cut, bool more);

/*
 * Every line of an open file, in order, through `fn`; carriage returns are
 * dropped.  A line longer than the buffer goes through in pieces with `cut`
 * set, so nothing that long is taken for a header, and `more` on every piece
 * but its last, so a copy puts the newline back only where there was one.
 *
 * This is the only way this file reads SYSTEM.CFG.  `drv install` used to read
 * the whole of it into four kilobytes, and the CYD's SYSTEM.CFG is more than
 * that - mostly comments - so on the board where the shop puts the Sega pad's
 * driver, the step that installs it said
 *
 *     SYSTEM.CFG: -28
 *
 * and the driver never loaded at boot.  `wifi connect` had had the same
 * ceiling, and the same message, and had been moved to a line at a time; the
 * driver's two functions were left reading the whole file.
 */
static ag_err_t cfg_each_line(ag_handle_t in, cfg_line_fn fn, void *ctx)
{
    char     line[256];
    size_t   len = 0;
    bool     cut = false;
    ag_err_t err = AG_OK;

    for (;;) {
        char          chunk[128];
        const int32_t n = ag_vfs_read(in, chunk, sizeof(chunk));
        if (n < 0) {
            return (ag_err_t)n;
        }
        if (n == 0) {
            break;
        }
        for (int32_t i = 0; i < n && err == AG_OK; i++) {
            const char c = chunk[i];
            if (c == '\r') {
                continue; /* the file is written back with plain newlines */
            }
            if (c != '\n') {
                if (len + 1u >= sizeof(line)) {
                    err = fn(ctx, line, len, true, true);
                    len = 0;
                    cut = true;
                }
                if (err == AG_OK) {
                    line[len++] = c;
                }
                continue;
            }
            err = fn(ctx, line, len, cut, false);
            len = 0;
            cut = false;
        }
        if (err != AG_OK) {
            return err;
        }
    }
    if (len > 0) { /* a last line with no newline after it */
        err = fn(ctx, line, len, cut, false);
    }
    return err;
}

/* A fresh SYSTEM.NEW to write the replacement into. */
static ag_handle_t cfg_begin(void)
{
    /* A leftover from a write that did not finish - this one or an older one. */
    (void)ag_vfs_unlink(CFG_TMP_PATH, NULL);
    return ag_vfs_open(CFG_TMP_PATH, NULL,
                       AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
}

/*
 * Closes SYSTEM.NEW and, when everything before went right (`err`), puts it in
 * SYSTEM.CFG's place; otherwise throws it away and SYSTEM.CFG is as it was.
 */
static ag_err_t cfg_commit(ag_handle_t out, ag_err_t err)
{
    const ag_err_t cerr = ag_vfs_close(out);
    if (err == AG_OK) {
        err = cerr;
    }
    if (err != AG_OK) {
        (void)ag_vfs_unlink(CFG_TMP_PATH, NULL);
        return err;
    }

    /*
     * The old file becomes the backup for as long as it takes the new one to
     * take its name, and is deleted only once that worked.  Two renames rather
     * than an unlink and a rename, because a board that loses its file loses
     * everything it was told - the network it joins, the drivers it loads.
     */
    (void)ag_vfs_unlink(CFG_BAK_PATH, NULL);
    if (ag_vfs_rename(DRV_CFG_PATH, CFG_BAK_PATH, NULL) == AG_OK) {
        err = ag_vfs_rename(CFG_TMP_PATH, DRV_CFG_PATH, NULL);
        if (err == AG_OK) {
            (void)ag_vfs_unlink(CFG_BAK_PATH, NULL);
        } else {
            (void)ag_vfs_rename(CFG_BAK_PATH, DRV_CFG_PATH, NULL);
            (void)ag_vfs_unlink(CFG_TMP_PATH, NULL);
        }
        return err;
    }
    /* No rename on this filesystem: replace it in place, as it used to. */
    (void)ag_vfs_unlink(DRV_CFG_PATH, NULL);
    err = ag_vfs_rename(CFG_TMP_PATH, DRV_CFG_PATH, NULL);
    if (err != AG_OK) {
        (void)ag_vfs_unlink(CFG_TMP_PATH, NULL);
    }
    return err;
}

/*
 * A radio the prompt can drive.  Not the same as a radio on this chip since ABI
 * 0.48: `net use <dev>` binds one on a wire, and `wifi scan` has to work at
 * this board's prompt or the operator is back to knowing which box holds which
 * chip - which is the whole thing an external radio exists to avoid.  Every
 * station call below goes through ag_netprov_wifi_*, which answers -AG_ENODEV
 * while there is no radio anywhere.
 *
 * The access point and ESP-NOW halves keep the narrower gate: they need this
 * chip's own radio, because RLINK carries the station half and no more.
 */
#define ARGON_SHELL_HAS_WIFI (AG_PORT_HAS_WIFI || AG_HAS_NET)

#if ARGON_SHELL_HAS_WIFI || AG_PORT_HAS_BT || AG_PORT_HAS_USB_HID || \
    (defined(CONFIG_ARGON_NET_SSH) && CONFIG_ARGON_NET_SSH)

/* Case-insensitive compare of a fixed length; the section name in the file may
 * be in any case and there is no such helper in argon/path.h. */
static int ag_path_icmpn_local(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return (int)((unsigned char)ca) - (int)((unsigned char)cb);
        }
    }
    return 0;
}

/* One hex digit, or -1.  Bluetooth addresses arrive as text. */
static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/*
 * Replace one section of SYSTEM.CFG, or remove it when `body` is NULL.
 *
 * Rewritten rather than appended to, unlike [modules]: a second `device =`
 * line is another module to load, and a second `ssid =` line is a
 * contradiction about the same thing.  Sections other than the named one are
 * copied through untouched, including the ones this system does not know
 * about - a config file is not only ours to keep.
 */
/*
 * Rewrites one section of SYSTEM.CFG, keeping the rest as it stands.
 *
 * Line by line, into a temporary file, which is then renamed over the original.
 * It used to read the whole file into four kilobytes of heap and write the
 * result from a second four, and that put a ceiling on a file which is
 * documentation as much as configuration: the CYD's SYSTEM.CFG is 5.4 KB of
 * comments around a dozen settings, and what `wifi connect` said there was
 *
 *     SYSTEM.CFG: -28 (joining anyway)
 *
 * - the board could not remember its own network, because of a buffer size.  It
 * also truncated the file before writing the replacement, so a failure part-way
 * lost the configuration instead of leaving it as it was.
 *
 * Streaming costs no memory beyond one line, and the rename is what makes a
 * half-written file invisible: either the old file is there or the new one is.
 * (The four kilobyte heap buffers were themselves a fix, and stay in the
 * story: as stack arrays they were eight kilobytes in a twelve kilobyte task,
 * and `wifi connect` overflowed it - a board that restarts when a password is
 * typed.  A line at a time answers both.)
 */
/* Whether this line opens any section at all. */
static bool cfg_line_starts_section(const char *line, size_t len)
{
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    return i < len && line[i] == '[';
}

/* Whether this line opens `section` - the header this write replaces. */
static bool cfg_line_is_section(const char *line, size_t len,
                                const char *section, size_t seclen)
{
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    if (i >= len || line[i] != '[') {
        return false;
    }
    const char *close = (const char *)memchr(line + i, ']', len - i);
    return close != NULL && (size_t)(close - (line + i)) == seclen + 1u &&
           ag_path_icmpn_local(line + i + 1u, section, seclen) == 0;
}

static ag_err_t cfg_emit_section(ag_handle_t out, const char *section,
                                 const char *body)
{
    if (body == NULL || body[0] == '\0') {
        return AG_OK; /* nothing to add, and an empty header is noise */
    }
    char head[64];
    const int n = snprintf(head, sizeof(head), "\n[%s]\n", section);
    if (n <= 0 || (size_t)n >= sizeof(head)) {
        return -AG_EINVAL;
    }
    ag_err_t err = cfg_write_all(out, head, (size_t)n);
    if (err == AG_OK) {
        err = cfg_write_all(out, body, strlen(body));
    }
    return err;
}

/* What the copy of the file is doing, from one line to the next. */
typedef struct {
    ag_handle_t out;
    const char *section;
    size_t      seclen;
    const char *body;
    bool        drop;    /* inside the section being replaced */
    bool        written; /* the new section has been written        */
} cfg_rw_t;

/*
 * One complete line, newline included on the way out.  `cut` says the line was
 * longer than the buffer, so it cannot be a section header - it goes through as
 * it is, in as many pieces as it takes, and nothing is dropped.
 */
static ag_err_t cfg_rw_line(void *ctx, const char *line, size_t len, bool cut,
                           bool more)
{
    cfg_rw_t *rw = (cfg_rw_t *)ctx;
    const bool header = !cut && cfg_line_starts_section(line, len);
    if (header && cfg_line_is_section(line, len, rw->section, rw->seclen)) {
        rw->drop = true;
        if (!rw->written) {
            const ag_err_t err =
                cfg_emit_section(rw->out, rw->section, rw->body);
            if (err != AG_OK) {
                return err;
            }
            rw->written = true;
        }
        return AG_OK;
    }
    if (header) {
        rw->drop = false; /* the section being replaced ended here */
    }
    if (rw->drop) {
        return AG_OK;
    }
    ag_err_t err = cfg_write_all(rw->out, line, len);
    if (err == AG_OK && !more) {
        err = cfg_write_all(rw->out, "\n", 1);
    }
    return err;
}

static ag_err_t cfg_replace_section(const char *section, const char *body)
{
    const ag_handle_t out = cfg_begin();
    if (out < 0) {
        return (ag_err_t)out;
    }
    cfg_rw_t rw = {.out = out, .section = section, .seclen = strlen(section),
                   .body = body};
    ag_err_t err = AG_OK;

    const ag_handle_t in = ag_vfs_open(DRV_CFG_PATH, NULL, AG_O_RDONLY);
    if (in >= 0) {
        err = cfg_each_line(in, cfg_rw_line, &rw);
        (void)ag_vfs_close(in);
    }
    if (err == AG_OK && !rw.written) {
        err = cfg_emit_section(out, section, body); /* a section that was absent */
    }
    return cfg_commit(out, err);
}

#if AG_PORT_HAS_BLE_CENTRAL
/* The Bluetooth musical keyboard (cmd_midi.c); NULL forgets it. */
ag_err_t ag_shell_cfg_midi(const char *body)
{
    return cfg_replace_section("midi", body);
}
#endif
#endif /* ARGON_SHELL_HAS_WIFI || AG_PORT_HAS_BT || AG_PORT_HAS_USB_HID || CONFIG_ARGON_NET_SSH */

#if ARGON_SHELL_HAS_WIFI
static ag_err_t cfg_ensure_wifi(const char *ssid, const char *pass,
                                const uint8_t *bssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return cfg_replace_section("wifi", NULL);
    }

    /*
     * The access point is written down when one was named, because a board that
     * has to be told again after every power cut has not been told.  Absent
     * means what it has always meant: join the network, whichever box answers.
     */
    char pinned[32] = ""; /* "bssid = aa:bb:cc:dd:ee:ff\n" and a terminator */
    if (bssid != NULL) {
        char text[18];
        if (ag_mac_str(bssid, text, sizeof(text)) > 0) {
            snprintf(pinned, sizeof(pinned), "bssid = %s\n", text);
        }
    }

    char body[200];
    snprintf(body, sizeof(body), "ssid = %s\npass = %s\n%s", ssid,
             (pass != NULL) ? pass : "", pinned);
    return cfg_replace_section("wifi", body);
}

/*
 * The key written down for `ssid`, read from SYSTEM.CFG itself - not from the
 * configuration in memory, which is the file as it was at boot.  A `wifi
 * connect` since then has rewritten the file and not the memory, so asking the
 * memory "the key for the network already written down" answered with the
 * network of the boot: on 21 Nov 2026 a join with no key, from the page on the
 * USB wire, found the boot's network under the old name, joined with an empty
 * key and wrote the empty key back over the real one.  True and the key in
 * `out` when the file names this network.
 */
typedef struct {
    bool   in_wifi;
    char   ssid[33];
    char   pass[65];
} wifi_saved_t;

static void cfg_value(const char *line, size_t len, const char *key,
                      char *out, size_t cap)
{
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    const size_t kl = strlen(key);
    if (len - i < kl || strncmp(line + i, key, kl) != 0) {
        return;
    }
    i += kl;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    if (i >= len || line[i] != '=') {
        return;
    }
    i++;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) {
        i++;
    }
    size_t end = len;
    while (end > i && (line[end - 1] == ' ' || line[end - 1] == '\t')) {
        end--;
    }
    size_t n = end - i;
    if (n + 1u > cap) {
        n = cap - 1u;
    }
    memcpy(out, line + i, n);
    out[n] = '\0';
}

static ag_err_t wifi_saved_line(void *ctx, const char *line, size_t len,
                                bool cut, bool more)
{
    (void)more;
    wifi_saved_t *w = (wifi_saved_t *)ctx;
    if (cut) {
        return AG_OK;
    }
    if (cfg_line_starts_section(line, len)) {
        w->in_wifi = cfg_line_is_section(line, len, "wifi", 4);
        return AG_OK;
    }
    if (w->in_wifi) {
        cfg_value(line, len, "ssid", w->ssid, sizeof(w->ssid));
        cfg_value(line, len, "pass", w->pass, sizeof(w->pass));
    }
    return AG_OK;
}

static bool wifi_saved_key(const char *ssid, char *out, size_t cap)
{
    wifi_saved_t w;
    memset(&w, 0, sizeof(w));
    const ag_handle_t in = ag_vfs_open(DRV_CFG_PATH, NULL, AG_O_RDONLY);
    if (in < 0) {
        return false;
    }
    (void)cfg_each_line(in, wifi_saved_line, &w);
    (void)ag_vfs_close(in);
    if (w.ssid[0] == '\0' || ag_path_icmp(w.ssid, ssid) != 0) {
        memset(&w, 0, sizeof(w));
        return false;
    }
    snprintf(out, cap, "%s", w.pass);
    memset(&w, 0, sizeof(w));
    return true;
}

ag_err_t ag_shell_wifi_join(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32u ||
        (pass != NULL && strlen(pass) > 64u)) {
        return -AG_EINVAL;
    }
    /* The same rule as `wifi connect` with no key: the one written down,
     * and only for the network it was written down for. */
    static char saved[65];
    if (pass == NULL || pass[0] == '\0') {
        pass = wifi_saved_key(ssid, saved, sizeof(saved)) ? saved : "";
    }
    const ag_err_t err = ag_netprov_wifi_connect(ssid, pass, NULL);
    if (err != AG_OK) {
        return err;
    }
    const ag_err_t cerr = cfg_ensure_wifi(ssid, pass, NULL);
    if (cerr != AG_OK) {
        ag_log(AG_LOG_WARN, "wifi", "SYSTEM.CFG: %d (joining anyway)",
               (int)cerr);
    }
    ag_log(AG_LOG_INFO, "wifi", "joining %s", ssid);
    return AG_OK;
}
#else
ag_err_t ag_shell_wifi_join(const char *ssid, const char *pass)
{
    (void)ssid;
    (void)pass;
    return -AG_ENOSYS;
}
#endif

#if AG_PORT_WIFI_HAS_AP
/*
 * The point's own section, [ap], kept apart from [wifi] on purpose: the two are
 * written independently - a board can be told to run a point without touching
 * the network it joins, and the reverse - and cfg_replace_section rewrites a
 * whole section at a time.  One section for both would mean each write had to
 * carry the other's keys or lose them.
 */
static ag_err_t cfg_ensure_ap(const char *ssid, const char *pass,
                              unsigned channel, bool hidden)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return cfg_replace_section("ap", NULL);
    }
    char body[200];
    snprintf(body, sizeof(body),
             "ssid = %s\npass = %s\nchannel = %u\nhidden = %d\n", ssid,
             (pass != NULL) ? pass : "", channel, hidden ? 1 : 0);
    return cfg_replace_section("ap", body);
}
#endif

#if AG_PORT_HAS_BT
static ag_err_t cfg_ensure_bt(const char *addr, int addr_type)
{
    if (addr == NULL || addr[0] == '\0') {
        return cfg_replace_section("bt", NULL);
    }
    char body[96];
    snprintf(body, sizeof(body), "keyboard = %s\ntype = %d\n", addr,
             addr_type);
    return cfg_replace_section("bt", body);
}
#endif

/* What a pass over SYSTEM.CFG for one driver line is doing. */
typedef struct {
    const char *dos_path;
    ag_handle_t out;        /* the copy being written, or -1 for a look */
    bool        in_modules;
    bool        found;
} cfg_dev_t;

/* Copies every line but the driver's own, and notes whether it was there. */
static ag_err_t cfg_dev_line(void *ctx, const char *line, size_t len, bool cut,
                             bool more)
{
    cfg_dev_t *d = (cfg_dev_t *)ctx;
    if (cfg_is_device_line(&d->in_modules, line, len, cut, d->dos_path)) {
        d->found = true;
        return AG_OK;
    }
    if (d->out < 0) {
        return AG_OK;
    }
    ag_err_t err = cfg_write_all(d->out, line, len);
    if (err == AG_OK && !more) {
        err = cfg_write_all(d->out, "\n", 1);
    }
    return err;
}

/* Whether SYSTEM.CFG already loads `dos_path`. */
static ag_err_t cfg_has_device(const char *dos_path, bool *found)
{
    cfg_dev_t         d = {.dos_path = dos_path, .out = -1};
    const ag_handle_t in = ag_vfs_open(DRV_CFG_PATH, NULL, AG_O_RDONLY);
    *found = false;
    if (in < 0) {
        return (in == -AG_ENOENT) ? AG_OK : (ag_err_t)in;
    }
    const ag_err_t err = cfg_each_line(in, cfg_dev_line, &d);
    (void)ag_vfs_close(in);
    *found = d.found;
    return err;
}

/*
 * SYSTEM.CFG with `dos_path`'s line taken out (`add` false) or put in once at
 * the end (`add` true), through SYSTEM.NEW and a rename.  Nothing is written
 * when there is nothing to change.
 */
static ag_err_t cfg_set_device(const char *dos_path, bool add)
{
    bool     found;
    ag_err_t err = cfg_has_device(dos_path, &found);
    if (err != AG_OK) {
        return err;
    }
    if (found == add) {
        return AG_OK;
    }

    const ag_handle_t out = cfg_begin();
    if (out < 0) {
        return (ag_err_t)out;
    }
    cfg_dev_t         d = {.dos_path = dos_path, .out = out};
    const ag_handle_t in = ag_vfs_open(DRV_CFG_PATH, NULL, AG_O_RDONLY);
    if (in >= 0) {
        err = cfg_each_line(in, cfg_dev_line, &d);
        (void)ag_vfs_close(in);
    }
    if (err == AG_OK && add) {
        /* Its own [modules] block is fine: ag_cfg_next walks every device=. */
        char      line[192];
        const int n = snprintf(line, sizeof(line), "[modules]\ndevice = %s\n",
                               dos_path);
        err = (n > 0 && (size_t)n < sizeof(line))
                  ? cfg_write_all(out, line, (size_t)n)
                  : -AG_EINVAL;
    }
    return cfg_commit(out, err);
}

static ag_err_t cfg_ensure_device(const char *dos_path)
{
    return cfg_set_device(dos_path, true);
}

static ag_err_t cfg_remove_device(const char *dos_path)
{
    return cfg_set_device(dos_path, false);
}

static ag_err_t drv_copy_file(const char *src_abs, const char *dst_abs)
{
    ag_handle_t    in;
    ag_handle_t    out;
    int32_t        n;

    in = ag_vfs_open(src_abs, NULL, AG_O_RDONLY);
    if (in < 0) {
        return (ag_err_t)in;
    }
    out = ag_vfs_open(dst_abs, NULL, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (out < 0) {
        ag_vfs_close(in);
        return (ag_err_t)out;
    }

    /* Heap, not static .bss: internal SRAM on the S3 is too tight to reserve a
     * copy buffer permanently (see loader.c's arena).  PSRAM, then internal. */
    uint8_t *chunk = ag_port_alloc(DRV_COPY_CHUNK, AG_MEM_SLOW | AG_MEM_BYTE);
    if (chunk == NULL) {
        chunk = ag_port_alloc(DRV_COPY_CHUNK, AG_MEM_FAST | AG_MEM_BYTE);
    }
    if (chunk == NULL) {
        ag_vfs_close(in);
        ag_vfs_close(out);
        return -AG_ENOMEM;
    }

    /* DRV_COPY_CHUNK, not sizeof(chunk): the buffer is on the heap, so sizeof
     * is four.  See the same fix in cmd_fs.c's copy for what that costs. */
    while ((n = ag_vfs_read(in, chunk, DRV_COPY_CHUNK)) > 0) {
        size_t left = (size_t)n;
        size_t off = 0;
        while (left > 0) {
            const int32_t w = ag_vfs_write(out, chunk + off, left);
            if (w < 0) {
                ag_vfs_close(in);
                ag_vfs_close(out);
                ag_port_free(chunk);
                return (ag_err_t)w;
            }
            if (w == 0) {
                ag_vfs_close(in);
                ag_vfs_close(out);
                ag_port_free(chunk);
                return -AG_ENOSPC;
            }
            off += (size_t)w;
            left -= (size_t)w;
        }
    }
    ag_vfs_close(in);
    ag_vfs_close(out);
    ag_port_free(chunk);
    return (n < 0) ? (ag_err_t)n : AG_OK;
}

static int drv_install_one(const char *spec)
{
    char        src_res[AG_PATH_MAX];
    char        drv_dir[AG_PATH_MAX];
    char        dst_abs[AG_PATH_MAX];
    char        dos_path[64];
    const char *base;
    ag_err_t    err;
    ag_stat_t   st;

    err = ag_path_resolve(spec, s_cwd, src_res, sizeof(src_res));
    if (err != AG_OK) {
        ag_console_printf("%s: %d\n", spec, (int)err);
        return 1;
    }
    base = ag_path_basename(src_res);
    if (base == NULL || base[0] == '\0') {
        ag_console_puts("drv install: bad name\n");
        return 1;
    }
    if (ag_vfs_stat(src_res, NULL, &st) != AG_OK) {
        ag_console_printf("%s: file not found\n", spec);
        if (strncmp(src_res, "/sd", 3) == 0 &&
            ag_vfs_stat("/sd", NULL, &st) != AG_OK) {
            ag_console_puts("A: is not mounted (argon run -Sd)\n");
        }
        return 1;
    }

    /* Empty leftover only.  A populated C:\DRV cannot be rmdir'd. */
    (void)ag_vfs_rmdir("/sys/DRV", NULL);
    if (ag_vfs_realpath(DRV_DIR_PATH, NULL, drv_dir, sizeof(drv_dir)) !=
        AG_OK) {
        err = ag_vfs_mkdir(DRV_DIR_PATH, NULL);
        if (err != AG_OK && err != -AG_EEXIST) {
            ag_console_printf("mkdir %s: %d\n", DRV_DIR_PATH, (int)err);
            return 1;
        }
        snprintf(drv_dir, sizeof(drv_dir), "%s", DRV_DIR_PATH);
    }
    err = ag_path_join(drv_dir, base, dst_abs, sizeof(dst_abs));
    if (err != AG_OK) {
        ag_console_printf("drv install: %d\n", (int)err);
        return 1;
    }

    err = drv_copy_file(src_res, dst_abs);
    if (err != AG_OK) {
        if (err == -AG_ENOENT) {
            ag_console_printf("copy: cannot create %s\n", dst_abs);
        } else {
            ag_console_printf("copy: %d\n", (int)err);
        }
        return 1;
    }

    snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s", base);
    err = cfg_ensure_device(dos_path);
    if (err != AG_OK) {
        ag_console_printf("SYSTEM.CFG: %d\n", (int)err);
        return 1;
    }

    err = ag_module_load(dst_abs, NULL);
    if (err != AG_OK) {
        print_load_error(dst_abs, err);
        return 1;
    }
    ag_console_printf("installed %s (loaded; autoload on boot)\n", dos_path);
    return 0;
}

static int cmd_drv_install(int argc, char **argv)
{
    int failed = 0;
    int i;

    if (argc < 3) {
        ag_console_puts("usage: drv install <file.sys> [file.sys ...]\n");
        return 1;
    }
    for (i = 2; i < argc; i++) {
        if (drv_install_one(argv[i]) != 0) {
            failed++;
        }
    }
    return failed ? 1 : 0;
}

static int cmd_drv_uninstall(int argc, char **argv)
{
    char        dst_abs[AG_PATH_MAX];
    char        dos_path[64];
    const char *name;
    ag_err_t    err;
    int         i;

    if (argc != 3) {
        ag_console_puts("usage: drv uninstall <name|file.sys>\n");
        return 1;
    }
    name = ag_path_basename(argv[2]);
    if (name == NULL || name[0] == '\0') {
        name = argv[2];
    }

    /* Unload by module header name when possible; also try basename. */
    err = ag_module_unload(argv[2]);
    if (err == -AG_ENOENT) {
        for (i = 0;; i++) {
            ag_modinfo_t info;
            if (ag_module_info((uint32_t)i, &info) != AG_OK) {
                break;
            }
            if (ag_path_icmp(info.name, argv[2]) == 0 ||
                ag_path_icmp(ag_path_basename(info.path), name) == 0) {
                err = ag_module_unload(info.name);
                break;
            }
        }
    }
    if (err != AG_OK && err != -AG_ENOENT) {
        ag_console_printf("unload: %d\n", (int)err);
        return 1;
    }

    snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s", name);
    if (ag_path_ext(name) == NULL) {
        /* Header name like PCMVIRT → file pcmvirt.sys is unknown; try .sys */
        snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s.sys", name);
    }
    (void)cfg_remove_device(dos_path);

    /* Also remove exact basename form if user passed file.sys */
    if (ag_path_ext(name) != NULL) {
        snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s", name);
        (void)cfg_remove_device(dos_path);
        err = ag_path_join(DRV_DIR_PATH, name, dst_abs, sizeof(dst_abs));
        if (err == AG_OK) {
            (void)ag_vfs_unlink(dst_abs, NULL);
        }
    } else {
        char lower[40];
        size_t k;
        for (k = 0; name[k] && k + 1u < sizeof(lower); k++) {
            char c = name[k];
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
            lower[k] = c;
        }
        lower[k] = '\0';
        snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s.sys", lower);
        (void)cfg_remove_device(dos_path);
        err = ag_path_join(DRV_DIR_PATH, lower, dst_abs, sizeof(dst_abs));
        if (err == AG_OK) {
            size_t n = strlen(dst_abs);
            if (n + 4u < sizeof(dst_abs)) {
                memcpy(dst_abs + n, ".sys", 5);
                (void)ag_vfs_unlink(dst_abs, NULL);
            }
        }
        /* Uppercase .SYS variant from install basename */
        snprintf(dst_abs, sizeof(dst_abs), "%s/%s.SYS", DRV_DIR_PATH, name);
        (void)ag_vfs_unlink(dst_abs, NULL);
        snprintf(dos_path, sizeof(dos_path), "c:\\drv\\%s.SYS", name);
        (void)cfg_remove_device(dos_path);
    }

    ag_console_printf("uninstalled %s\n", argv[2]);
    return 0;
}

/*
 * Loadable .SYS modules.  `dev` shows what they registered; this shows the
 * modules themselves, and is how one is brought in or taken out by hand.
 */
static int cmd_drv(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "load") == 0) {
        if (argc != 3) {
            ag_console_puts("usage: drv load <file>\n");
            return 1;
        }
        const ag_err_t err = ag_module_load(argv[2], s_cwd);
        if (err != AG_OK) {
            print_load_error(argv[2], err);
            return 1;
        }
        ag_console_printf("loaded %s\n", argv[2]);
        return 0;
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "unload") == 0) {
        if (argc != 3) {
            ag_console_puts("usage: drv unload <name>\n");
            return 1;
        }
        const ag_err_t err = ag_module_unload(argv[2]);
        if (err == -AG_ENOENT) {
            ag_console_printf("%s: not loaded\n", argv[2]);
            return 1;
        }
        if (err == -AG_EBUSY) {
            /* A module with a task of its own that did not stop when it was
             * told to.  The image is deliberately left loaded: unmapping code
             * a task is still inside is a fault that names the wrong culprit. */
            ag_console_printf("%s: a task of its own has not stopped; "
                              "still loaded\n",
                              argv[2]);
            return 1;
        }
        if (err != AG_OK) {
            ag_console_printf("%s: %d\n", argv[2], (int)err);
            return 1;
        }
        ag_console_printf("unloaded %s\n", argv[2]);
        return 0;
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "install") == 0) {
        return cmd_drv_install(argc, argv);
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "uninstall") == 0) {
        return cmd_drv_uninstall(argc, argv);
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "probe") == 0) {
        if (argc != 2) {
            ag_console_puts("usage: drv probe\n");
            ag_console_puts(
                "  load modules listed under [modules] probe= in SYSTEM.CFG\n");
            ag_console_puts(
                "  for chips that answer on I2C (see docs/sdk/05-drivers.md)\n");
            return 1;
        }
        uint32_t       loaded = 0;
        uint32_t       missed = 0;
        const ag_err_t err = ag_probe_run(&loaded, &missed);
        if (err != AG_OK) {
            ag_console_printf("probe: %d\n", (int)err);
            return 1;
        }
        ag_console_printf("probe: %u loaded, %u absent\n", (unsigned)loaded,
                          (unsigned)missed);
        return 0;
    }

    if (argc > 1) {
        ag_console_puts(
            "usage: drv [load|unload|install|uninstall|probe] ...\n");
        return 1;
    }

    ag_console_puts("name      version  code       data       held       path\n");

    uint32_t shown = 0;
    for (uint32_t i = 0;; i++) {
        ag_modinfo_t info;
        if (ag_module_info(i, &info) != AG_OK) {
            break;
        }

        char code[16];
        char data[16];
        char held[16];
        human_size(info.code_bytes, code, sizeof(code));
        human_size(info.data_bytes, data, sizeof(data));
        /* what loading and starting it took from internal memory */
        human_size(info.held_bytes > 0 ? (size_t)info.held_bytes : 0u, held,
                   sizeof(held));

        ag_console_printf("%-9s %-8s %-10s %-10s %-10s %s\n", info.name,
                          info.version, code, data, held, info.path);
        shown++;
    }

    if (shown == 0) {
        ag_console_puts("no modules loaded\n");
    }
    return 0;
}

/* ---------------------------------------------------------------------- */

static const char *pin_state_name(ag_pin_state_t state)
{
    switch (state) {
    case AG_PIN_RESERVED: return "system";
    case AG_PIN_HELD:     return "held";
    case AG_PIN_FREE:
    default:              return "free";
    }
}

static void io_show_pin(int pin)
{
    ag_pin_info_t info;
    if (ag_io_pin_info(pin, &info) != AG_OK) {
        ag_console_printf("no pin %d on this chip\n", pin);
        return;
    }

    const ag_io_api_t *io = ag_loader_api()->io;
    ag_console_printf("%4d  %-8s %-6s %-12s %5d%s\n", pin,
                      pin_state_name(info.state),
                      (info.state == AG_PIN_HELD && info.owner != AG_PID_KERNEL)
                          ? "app"
                          : (info.state == AG_PIN_FREE ? "-" : "system"),
                      (info.why[0] != '\0') ? info.why : "-",
                      (int)io->gpio_read(pin), info.isr ? "  isr" : "");
}

/*
 * The pin map, and the one tool that makes an unknown board tractable: a scan
 * of an I2C bus.  Both belong in the shell rather than in an application,
 * because the moment you need them is before anything has been copied onto the
 * board - see docs/user/02-board-setup.md.
 */
#if ARGON_SHELL_HAS_WIFI

/*
 * The ABI's numbering, not the port's.  What arrives here may have been read
 * off the air by a chip at the far end of a wire, which has no port types of
 * ours at all; the two enums carry the same numbers on purpose, and ag_rlink.h
 * says why renumbering either alone mislabels every network.
 */
static const char *wifi_auth_name(uint8_t a)
{
    switch (a) {
    case AG_WIFI_SEC_OPEN:       return "open";
    case AG_WIFI_SEC_WEP:        return "WEP";
    case AG_WIFI_SEC_WPA:        return "WPA";
    case AG_WIFI_SEC_WPA2:       return "WPA2";
    case AG_WIFI_SEC_WPA3:       return "WPA3";
    case AG_WIFI_SEC_ENTERPRISE: return "802.1X";
    default:                     return "?";
    }
}

static const char *wifi_state_name(uint8_t s)
{
    switch (s) {
    case AG_WIFI_ST_OFF:     return "off";
    case AG_WIFI_ST_IDLE:    return "on, not joined";
    case AG_WIFI_ST_JOINING: return "joining";
    default:                 return "joined";
    }
}

static int wifi_status(void)
{
    ag_wifi_status_t st;
    const ag_err_t   err = ag_netprov_wifi_status(&st);
    if (err == -AG_ENODEV) {
        ag_console_puts("no radio: none on this board and none bound\n");
        ag_console_puts("  `dev` for what is here, `net use <dev>` to bind one "
                        "on a wire\n");
        return 1;
    }
    if (err != AG_OK) {
        ag_console_printf("wifi: %s\n", ag_loader_api()->sys->strerror(err));
        return 1;
    }

    /*
     * Which radio answered.  Silent for the built-in one, because saying "via
     * builtin" at every prompt is noise; named otherwise, because that is the
     * one fact about this board the numbers below cannot show.
     */
    if (!ag_netprov_is_builtin()) {
        ag_console_printf("radio on %s\n", ag_netprov_active());
    }

    ag_console_printf("radio %s\n", wifi_state_name(st.state));
    if (st.ssid[0] != '\0') {
        ag_console_printf("ssid %s", st.ssid);
        if (st.state == AG_WIFI_ST_JOINED) {
            ag_console_printf(", %d dBm, channel %u", (int)st.rssi,
                              (unsigned)st.channel);
        }
        ag_console_puts("\n");
    }

    /*
     * Which access point, printed whenever there is one to print.  With two
     * boxes answering to one name - and that is the usual arrangement in a flat
     * - "joined" says nothing about whether the link is any good, and this is
     * the line that does.
     */
    static const uint8_t k_no_ap[6] = {0};
    if (memcmp(st.bssid, k_no_ap, sizeof(k_no_ap)) != 0) {
        char text[18];
        (void)ag_mac_str(st.bssid, text, sizeof(text));
        ag_console_printf("access point %s%s\n", text,
                          st.pinned ? " (pinned)" : "");
    } else if (st.pinned) {
        ag_console_puts("pinned to an access point that has not answered\n");
    }
    if (st.state != AG_WIFI_ST_JOINED && st.last_reason != 0) {
#if AG_PORT_HAS_WIFI
        /*
         * The names live in this chip's own radio driver.  A remote radio's
         * codes are the same numbers - both ends are IDF - so the table still
         * fits; a build without the driver prints the number, which is worse
         * than a name and much better than nothing.
         */
        ag_console_printf("last failure: %s\n",
                          ag_port_wifi_reason((int)st.last_reason));
#else
        ag_console_printf("last failure: reason %d\n", (int)st.last_reason);
#endif
    }
    if (st.attempts > 1u) {
        ag_console_printf("%u attempts\n", (unsigned)st.attempts);
    }

    uint32_t addr = 0;
    if (ag_net_ready() && ag_netprov_ifaddr(&addr) == AG_OK) {
        ag_console_printf("address %u.%u.%u.%u\n", (unsigned)(addr >> 24),
                          (unsigned)((addr >> 16) & 0xffu),
                          (unsigned)((addr >> 8) & 0xffu),
                          (unsigned)(addr & 0xffu));
    } else if (st.state == AG_WIFI_ST_JOINED) {
        ag_console_puts("no address yet (DHCP)\n");
    }

#if AG_PORT_WIFI_HAS_AP
    /*
     * The other direction, when the board is offering a network as well as (or
     * instead of) using one.  Its address is fixed and does not come from DHCP,
     * so the line above says nothing about it - this is the one that does.
     */
    ag_port_wifi_ap_status_t ap;
    if (ag_port_wifi_ap_status(&ap) == AG_OK && ap.on) {
        ag_console_printf("access point \"%s\"%s%s, channel %u\n", ap.ssid,
                          ap.secured ? "" : " (open)",
                          ap.hidden ? " (hidden)" : "", (unsigned)ap.channel);
        ag_console_printf("  at %u.%u.%u.%u, %u client%s\n",
                          (unsigned)(ap.ip >> 24),
                          (unsigned)((ap.ip >> 16) & 0xffu),
                          (unsigned)((ap.ip >> 8) & 0xffu),
                          (unsigned)(ap.ip & 0xffu), (unsigned)ap.clients,
                          (ap.clients == 1u) ? "" : "s");
    }
#endif
    return 0;
}

/*
 * What the last scan found, so that connecting can name a number.
 *
 * An SSID can be thirty-two characters and often is; typing one to join a
 * network one has just been shown is work the machine should be doing.  So the
 * names are kept and `wifi connect #3` means the third line of the last scan.
 *
 * On the heap, asked for the first time anything scans.  Sixteen names is half a
 * kilobyte, and half a kilobyte of static data is more than the S3 firmware has
 * left in its data segment - which is the fourth time on this branch that
 * reserving memory for a possibility turned out to be the expensive way to do
 * it.  A machine that never scans pays two pointers.
 */
#define WIFI_SCAN_MAX 16

static char   (*s_scan_names)[AG_WIFI_SSID_MAX + 1];
static uint8_t (*s_scan_bssid)[6];
static uint32_t s_scan_count;

static int wifi_scan(void)
{
    ag_wifi_ap_t aps[WIFI_SCAN_MAX];
    uint32_t     found = 0;

    ag_console_puts("scanning...\n");
    const ag_err_t err = ag_netprov_wifi_scan(aps, WIFI_SCAN_MAX, &found);
    if (err == -AG_ENODEV) {
        ag_console_puts("no radio: none on this board and none bound\n");
        ag_console_puts("  `dev` for what is here, `net use <dev>` to bind one "
                        "on a wire\n");
        return 1;
    }
    if (err == -AG_EBUSY) {
        /*
         * The radio cannot scan and associate at once, and a board that has
         * been told a network it cannot join retries for ever - so "busy" is
         * the answer every time, which reads as a broken command.  Say which
         * of the two it is and what stops it.
         */
        ag_wifi_status_t st;
        if (ag_netprov_wifi_status(&st) == AG_OK && st.ssid[0] != '\0') {
            ag_console_printf("busy joining %s\n", st.ssid);
        } else {
            ag_console_puts("the radio is busy\n");
        }
        ag_console_puts("  `wifi` for the reason, `wifi forget` to stop and "
                        "scan\n");
        return 1;
    }
    if (err != AG_OK) {
        ag_console_printf("scan: %s\n", ag_loader_api()->sys->strerror(err));
        return 1;
    }

    const uint32_t shown = (found < WIFI_SCAN_MAX) ? found : WIFI_SCAN_MAX;

    if (s_scan_names == NULL && shown != 0u) {
        s_scan_names = ag_port_alloc(
            (size_t)WIFI_SCAN_MAX * (AG_WIFI_SSID_MAX + 1u),
            AG_MEM_FAST | AG_MEM_BYTE);
    }
    if (s_scan_bssid == NULL && shown != 0u) {
        s_scan_bssid = ag_port_alloc((size_t)WIFI_SCAN_MAX * 6u,
                                     AG_MEM_FAST | AG_MEM_BYTE);
    }
    s_scan_count = 0;

    const bool narrow = narrow_screen();
    ag_console_puts(narrow ? "  # ssid            ch  dBm auth\n"
                           : "  # ssid                             ch   dBm  auth\n");

    for (uint32_t i = 0; i < shown; i++) {
        const char *name = aps[i].ssid[0] != '\0' ? aps[i].ssid : "(hidden)";

        /*
         * Two lines with one name is not a fault and it is the usual case: an
         * access point with two radios, or two access points serving the same
         * network.  You join the network and the chip picks whichever it hears
         * best, so either number does the same thing - but showing the tail of
         * the hardware address for those lines says *why* there are two, which
         * is the part that otherwise looks like a bug.
         */
        bool dup = false;
        for (uint32_t j = 0; j < shown && !dup; j++) {
            if (j != i && ag_path_icmp(aps[j].ssid, aps[i].ssid) == 0) {
                dup = true;
            }
        }

        ag_console_printf(narrow ? "%3u %-15s %2u %4d %s"
                                 : "%3u %-32s %2u  %4d  %s",
                          (unsigned)(i + 1u), name,
                          (unsigned)aps[i].channel, (int)aps[i].rssi,
                          wifi_auth_name(aps[i].auth));
        if (dup) {
            ag_console_printf(" %02x%02x%02x", (unsigned)aps[i].bssid[3],
                              (unsigned)aps[i].bssid[4],
                              (unsigned)aps[i].bssid[5]);
        }
        ag_console_puts("\n");

        if (s_scan_names != NULL) {
            snprintf(s_scan_names[i], AG_WIFI_SSID_MAX + 1u, "%.32s", aps[i].ssid);
            s_scan_count = i + 1u;
        }
        if (s_scan_bssid != NULL) {
            memcpy(s_scan_bssid[i], aps[i].bssid, 6u);
        }
    }

    if (found > shown) {
        ag_console_printf("%u more not shown\n", (unsigned)(found - shown));
    } else if (found == 0) {
        ag_console_puts("nothing in range\n");
    } else {
        ag_console_puts("join one with: wifi connect #<number> [password]\n");
    }
    return 0;
}

/*
 * "#3", or "3", into the name the third line of the last scan carried.
 *
 * Returns the argument unchanged when it is not a number, so a name that happens
 * to start with a digit still works.
 */
/*
 * A name, and which line of the last scan it came from (0 when the caller
 * typed a name rather than a number - there is then no one access point to
 * speak of, only a network).
 */
static const char *wifi_named_line(const char *arg, uint32_t *line_out)
{
    if (line_out != NULL) {
        *line_out = 0;
    }
    const char *digits = (arg[0] == '#') ? arg + 1 : arg;
    if (digits[0] < '1' || digits[0] > '9') {
        return arg;
    }
    for (const char *p = digits; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return arg; /* "5GHz-Guest" is a name, not a number */
        }
    }

    const uint32_t n = (uint32_t)atoi(digits);
    if (s_scan_names == NULL || n == 0u || n > s_scan_count) {
        ag_console_printf("no #%u in the last scan; run `wifi scan` first\n",
                          (unsigned)n);
        return NULL;
    }
    ag_console_printf("#%u is \"%s\"\n", (unsigned)n, s_scan_names[n - 1u]);
    if (line_out != NULL) {
        *line_out = n;
    }
    return s_scan_names[n - 1u];
}

static int cmd_wifi(int argc, char **argv)
{
    if (argc < 2) {
        return wifi_status();
    }

    /*
     * On and off mean started and stopped, not associated and disassociated.
     * The distinction matters on this chip more than the wording suggests:
     * a stopped radio gives back about seventy kilobytes, which is the
     * difference between a board that can run an application and one that
     * cannot.  Both radios are in every image; only one usually runs.
     */
    if (ag_path_icmp(argv[1], "on") == 0) {
        /*
         * The memory arithmetic below is about THIS chip's radio.  A radio at
         * the far end of a wire costs this board nothing to switch on, and
         * printing "took 0 KB" about it would be a measurement of the wrong
         * board - so the whole report is skipped when it is not ours.
         */
        const bool   ours = ag_netprov_is_builtin();
        const size_t before = ours ? ag_port_mem_free(AG_MEM_FAST) : 0u;

        const ag_err_t err = ag_netprov_wifi_start();
        if (err == -AG_ENODEV) {
            ag_console_puts("no radio: none on this board and none bound\n");
            ag_console_puts("  `dev` for what is here, `net use <dev>` to bind "
                            "one on a wire\n");
            return 1;
        }
        if (err != AG_OK) {
            ag_console_printf("wifi on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }

        /*
         * What it cost and what is left, every time.
         *
         * The radio takes about seventy kilobytes to start and more again to
         * associate and take a lease, and the parts of that which fail do not
         * fail politely: an allocation refused inside the Wi-Fi stack or lwIP
         * ends in abort(), which on this chip is a reset.  From the outside that
         * looks like the board restarting when a password is typed - a password
         * problem, and it is not one.
         *
         * So the numbers are printed rather than left to be guessed, and a
         * margin too thin to associate in says so before anyone tries.
         */
        if (ours) {
            const size_t after = ag_port_mem_free(AG_MEM_FAST);
            ag_console_printf("radio on: took %u KB, %u KB free\n",
                              (unsigned)((before - after) / 1024u),
                              (unsigned)(after / 1024u));
            if (after < 24u * 1024u) {
                ag_console_puts(
                    "  that is thin: association and DHCP want ~16 KB more.\n"
                    "  if the board resets while joining, this is why - stop "
                    "what\n"
                    "  else is running, or use a build with less in it.\n");
            }
        } else {
            ag_console_printf("radio on %s\n", ag_netprov_active());
        }

        const char *ssid = ag_cfg_get(ag_sysconfig(), "wifi.ssid", NULL);
        if (ssid != NULL && ssid[0] != '\0') {
            /* Including the access point, if one was pinned: `wifi on` has to
             * mean the same thing as a boot with the same configuration. */
            uint8_t     bssid[6];
            const char *pinned = ag_cfg_get(ag_sysconfig(), "wifi.bssid", NULL);
            const bool  have_pin =
                (pinned != NULL) && ag_mac_parse(pinned, bssid);

            (void)ag_netprov_wifi_connect(
                ssid, ag_cfg_get(ag_sysconfig(), "wifi.pass", ""),
                have_pin ? bssid : NULL);
            ag_console_printf("joining %s%s\n", ssid,
                              have_pin ? " (pinned)" : "");
        }
        return 0;
    }

    if (ag_path_icmp(argv[1], "scan") == 0) {
        return wifi_scan();
    }

    if (ag_path_icmp(argv[1], "connect") == 0) {
        if (argc < 3) {
            ag_console_puts(
                "usage: wifi connect <#number|ssid> [password] [/ap]\n");
            ag_console_puts("  #number is a line from the last `wifi scan`\n");
            ag_console_puts("  /ap  join that access point and no other\n");
            ag_console_puts("  no password: the one in SYSTEM.CFG, if the "
                            "network is the same\n");
            ag_console_puts("  the network is remembered in SYSTEM.CFG, in "
                            "clear text\n");
            return 1;
        }

        /*
         * /ap pins the association to one access point.
         *
         * The default is the network, and that is the right default: a name
         * with two boxes behind it is one network, and letting the radio take
         * whichever is better is the whole point of that arrangement.  But
         * "better" is the radio's opinion, and on this desk it chose the box
         * two rooms away at -77 dBm over the one next door at -42 - so there
         * has to be a way to say which, and it has to be a way that survives a
         * power cut.  It only means anything with a scan line: a bare name says
         * nothing about which box answers to it.
         */
        bool want_pin = false;
        int  positional = 0;
        const char *args[2] = {NULL, NULL};
        for (int i = 2; i < argc; i++) {
            if (ag_path_icmp(argv[i], "/ap") == 0) {
                want_pin = true;
            } else if (positional < 2) {
                args[positional++] = argv[i];
            }
        }
        if (args[0] == NULL) {
            ag_console_puts("wifi connect: which network?\n");
            return 1;
        }

        uint32_t    line = 0;
        const char *ssid = wifi_named_line(args[0], &line);
        if (ssid == NULL) {
            return 1;
        }

        const uint8_t *bssid = NULL;
        if (want_pin) {
            if (line == 0u || s_scan_bssid == NULL) {
                ag_console_puts("/ap needs a #number from `wifi scan`: a name "
                                "alone does not\n  say which access point\n");
                return 1;
            }
            bssid = s_scan_bssid[line - 1u];
        }

        /*
         * No password given means the one already written down, and only when
         * the network is the same one.  That is not a shortcut for typing: it
         * is how the access point can be changed without the key being said
         * out loud again, on a screen, in a room with people in it.
         */
        const char *pass = args[1];
        static char saved[65];
        if (pass == NULL) {
            /* From the file, not the boot's copy in memory: see
             * wifi_saved_key. */
            if (wifi_saved_key(ssid, saved, sizeof(saved))) {
                pass = saved;
                ag_console_puts("using the key in SYSTEM.CFG\n");
            } else {
                pass = "";
            }
        }

        const ag_err_t err = ag_netprov_wifi_connect(ssid, pass, bssid);
        if (err != AG_OK) {
            ag_console_printf("wifi connect: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        /*
         * Written down as well as attempted, because a board that has to be
         * told its network again after every power cut is a board that has to
         * have a keyboard attached to it.  Clear text, and said out loud
         * above: the flash of a device somebody can pick up is not a secret.
         */
        const ag_err_t cerr = cfg_ensure_wifi(ssid, pass, bssid);
        if (cerr != AG_OK) {
            ag_console_printf("SYSTEM.CFG: %d (joining anyway)\n", (int)cerr);
        }
        if (bssid != NULL) {
            char text[18];
            (void)ag_mac_str(bssid, text, sizeof(text));
            ag_console_printf("joining %s at %s...\n", ssid, text);
        } else {
            ag_console_printf("joining %s...\n", ssid);
        }
        return 0;
    }

    if (ag_path_icmp(argv[1], "ap") == 0) {
#if !AG_PORT_WIFI_HAS_AP
        ag_console_puts("this build has no access point "
                        "(ARGON_NET_WIFI_AP is off)\n");
        return 1;
#else
        /* Bare `wifi ap` is a question, answered by the same status the radio
         * gives to `wifi`. */
        if (argc < 3) {
            return wifi_status();
        }

        if (ag_path_icmp(argv[2], "off") == 0) {
            const ag_err_t err = ag_port_wifi_ap_stop();
            if (err != AG_OK) {
                ag_console_printf("wifi ap off: %s\n",
                                  ag_loader_api()->sys->strerror(err));
                return 1;
            }
            (void)cfg_ensure_ap(NULL, NULL, 0, false);
            ag_console_puts("access point off\n");
            return 0;
        }

        /*
         * wifi ap <ssid> [pass] [/ch N] [/hidden].  No key is an open point,
         * and the port refuses one to seven characters rather than making a
         * short key into an open network nobody meant.
         */
        const char *ssid = NULL;
        const char *pass = NULL;
        unsigned    channel = 0;
        bool        hidden = false;
        int         positional = 0;
        for (int i = 2; i < argc; i++) {
            if (ag_path_icmp(argv[i], "/hidden") == 0) {
                hidden = true;
            } else if (ag_path_icmp(argv[i], "/ch") == 0 && i + 1 < argc) {
                channel = (unsigned)atoi(argv[++i]);
            } else if (positional == 0) {
                ssid = argv[i];
                positional++;
            } else if (positional == 1) {
                pass = argv[i];
                positional++;
            }
        }
        if (ssid == NULL) {
            ag_console_puts(
                "usage: wifi ap <ssid> [password] [/ch 1..13] [/hidden]\n");
            ag_console_puts("  no password: an open network, said so here\n");
            ag_console_puts("  wifi ap off: stop offering one\n");
            return 1;
        }
        if (channel > 13u) {
            ag_console_puts("channel is 1 to 13\n");
            return 1;
        }

        /*
         * The point needs the radio, so bring it up if it is not - the same
         * bring-up and the same accounting as `wifi on`, because starting a
         * point is one of the two things that first spends the radio's memory.
         */
        ag_port_wifi_status_t st;
        if (ag_port_wifi_status(&st) != AG_OK || st.state == AG_WIFI_OFF) {
            const size_t   before = ag_port_mem_free(AG_MEM_FAST);
            const ag_err_t nerr = ag_net_init();
            if (nerr != AG_OK) {
                ag_console_printf("wifi ap: %s\n",
                                  ag_loader_api()->sys->strerror(nerr));
                return 1;
            }
            const size_t after = ag_port_mem_free(AG_MEM_FAST);
            ag_console_printf("radio on: took %u KB, %u KB free\n",
                              (unsigned)((before - after) / 1024u),
                              (unsigned)(after / 1024u));
        }

        ag_powerctl_bus_needed();
        const ag_err_t err =
            ag_port_wifi_ap_start(ssid, pass, (uint8_t)channel, hidden);
        if (err == -AG_EINVAL && pass != NULL && pass[0] != '\0') {
            ag_console_puts(
                "a key is 8 to 63 characters; a shorter one is refused, so an\n"
                "  open point is never started by mistake\n");
            return 1;
        }
        if (err != AG_OK) {
            ag_console_printf("wifi ap: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }

        /* Written down so a board offers the same point after a power cut
         * without a console attached - the whole point of a fixed name. */
        (void)cfg_ensure_ap(ssid, pass, channel, hidden);

        ag_port_wifi_ap_status_t ap;
        if (ag_port_wifi_ap_status(&ap) == AG_OK && ap.on) {
            ag_console_printf("access point \"%s\"%s up on channel %u\n",
                              ap.ssid, ap.secured ? "" : " (open)",
                              (unsigned)ap.channel);
            ag_console_printf(
                "  join it and open  http://%u.%u.%u.%u/  - try  httpd 80 a:\\\n",
                (unsigned)(ap.ip >> 24), (unsigned)((ap.ip >> 16) & 0xffu),
                (unsigned)((ap.ip >> 8) & 0xffu), (unsigned)(ap.ip & 0xffu));
        } else {
            ag_console_puts("access point up\n");
        }
        return 0;
#endif /* AG_PORT_WIFI_HAS_AP */
    }

#if AG_PORT_WIFI_HAS_AP
    /*
     * QUIET FOR A WHILE, THEN BACK BY ITSELF.
     *
     * On the ESP32-A1S the point costs the audio input more than twenty
     * decibels of noise floor and is heard as a knock at the beacon rate, so a
     * board that is both controlled from a phone and played through wants the
     * radio off exactly while somebody is playing - and nobody can turn it
     * back on from a phone that has just been disconnected.
     *
     * So the command does both halves.  It runs on the shell's own task, which
     * keeps running when the console it was typed on goes away with the
     * network, and it puts the point back from SYSTEM.CFG afterwards.  A reset
     * does the same thing if it goes wrong.
     */
    /*
     * The transmitter's power, in dBm, on the radio as it stands.
     *
     * This is an audio command on this board.  The transmitter's current is
     * measurable in the codec's analogue input - the loopback reads a floor of
     * peak 455 with the point up against 16 with the radio off - and it is
     * heard as a click on every packet, one per key pressed on the phone that
     * is driving the pedal.  Turning it down is the one thing that can be
     * tried without a soldering iron and without taking the radio away, and
     * trying it used to mean raising the point again, which drops the client
     * and twice left the board not answering its console at all.
     */
    if (ag_path_icmp(argv[1], "power") == 0) {
        int now = 0;
        if (argc < 3) {
            const ag_err_t rerr = ag_port_wifi_tx_power_get(&now);
            if (rerr != AG_OK) {
                ag_console_printf("wifi power: %s\n",
                                  ag_loader_api()->sys->strerror(rerr));
                return 1;
            }
            ag_console_printf("transmitter at %d.%d dBm (%d quarter-dBm)\n",
                              now / 4, (now % 4) * 25, now);
            return 0;
        }

        int want = 0;
        for (const char *c = argv[2]; *c >= '0' && *c <= '9'; c++) {
            want = want * 10 + (*c - '0');
        }
        /* Given in dBm, because that is how a radio is spoken about; the
         * driver counts in quarters. */
        if (want < 2 || want > 20) {
            ag_console_puts("wifi power: 2 to 20 dBm\n");
            return 1;
        }
        const ag_err_t serr = ag_port_wifi_tx_power_set(want * 4);
        if (serr != AG_OK) {
            ag_console_printf("wifi power: %s\n",
                              ag_loader_api()->sys->strerror(serr));
            return 1;
        }
        if (ag_port_wifi_tx_power_get(&now) == AG_OK) {
            ag_console_printf("transmitter at %d.%d dBm (asked %d)\n",
                              now / 4, (now % 4) * 25, want);
        }

        /*
         * And keep it, because a setting that has to be typed again after
         * every boot is a setting that will be forgotten on the boot that
         * matters.  The whole [ap] section is rewritten from what is in
         * effect now - the six keys below are all of them.
         */
        char body[256];
        const char *p_ssid = ag_cfg_get(ag_sysconfig(), "ap.ssid", "");
        const char *p_pass = ag_cfg_get(ag_sysconfig(), "ap.pass", "");
        const int   p_chan = ag_cfg_get_int(ag_sysconfig(), "ap.channel", 0);
        const int   p_hide = ag_cfg_get_int(ag_sysconfig(), "ap.hidden", 0);
        const int   p_beac = ag_cfg_get_int(ag_sysconfig(), "ap.beacon_ms", 0);
        int         n = snprintf(body, sizeof(body), "ssid = %s\n", p_ssid);
        if (p_pass[0] != '\0') {
            n += snprintf(body + n, sizeof(body) - (size_t)n,
                          "pass = %s\n", p_pass);
        }
        if (p_chan > 0) {
            n += snprintf(body + n, sizeof(body) - (size_t)n,
                          "channel = %d\n", p_chan);
        }
        if (p_hide != 0) {
            n += snprintf(body + n, sizeof(body) - (size_t)n, "hidden = 1\n");
        }
        if (p_beac > 0) {
            n += snprintf(body + n, sizeof(body) - (size_t)n,
                          "beacon_ms = %d\n", p_beac);
        }
        (void)snprintf(body + n, sizeof(body) - (size_t)n,
                       "txpower = %d\n", want * 4);
        const ag_err_t cerr = cfg_replace_section("ap", body);
        if (cerr != AG_OK) {
            ag_console_printf("set for now, but not saved (%s)\n",
                              ag_loader_api()->sys->strerror(cerr));
        }
        return 0;
    }

    if (ag_path_icmp(argv[1], "quiet") == 0) {
        uint32_t secs = 60;
        if (argc > 2) {
            uint32_t v = 0;
            for (const char *c = argv[2]; *c >= '0' && *c <= '9'; c++) {
                v = v * 10u + (uint32_t)(*c - '0');
            }
            if (v >= 1u && v <= 3600u) {
                secs = v;
            }
        }
        ag_console_printf("radio off for %u s; this console goes with it\n",
                          (unsigned)secs);
        (void)ag_port_wifi_stop();
        ag_port_task_delay(ag_port_ms_to_ticks(secs * 1000u));

        const ag_err_t rerr = ag_net_init();
        if (rerr != AG_OK) {
            ag_console_printf("radio back: %d\n", (int)rerr);
            return 1;
        }
        const char *q_ssid = ag_cfg_get(ag_sysconfig(), "ap.ssid", NULL);
        if (q_ssid != NULL && q_ssid[0] != '\0') {
            ag_port_wifi_ap_tune(
                ag_cfg_get_int(ag_sysconfig(), "ap.beacon_ms", 0),
                ag_cfg_get_int(ag_sysconfig(), "ap.txpower", 0));
            (void)ag_port_wifi_ap_start(
                q_ssid, ag_cfg_get(ag_sysconfig(), "ap.pass", ""), 0, false);
            ag_console_printf("access point %s again\n", q_ssid);
        }
        return 0;
    }
#endif /* AG_PORT_WIFI_HAS_AP */

    if (ag_path_icmp(argv[1], "off") == 0) {
        /* As with `on`: the kilobytes are this chip's, so only count them when
         * the radio being stopped is this chip's. */
        const bool   ours = ag_netprov_is_builtin();
        const size_t before = ours ? ag_port_mem_free(AG_MEM_FAST) : 0u;
        const ag_err_t err = ag_netprov_wifi_stop();
        if (err == -AG_ENODEV) {
            ag_console_puts("no radio to stop\n");
            return 1;
        }
        if (ours) {
            const size_t after = ag_port_mem_free(AG_MEM_FAST);
            ag_console_printf("radio off, %u KB back\n",
                              (unsigned)((after - before) / 1024u));
            /* the radio's memory is back: buffers made while it held the
             * rest can move into it (argon/memshape.h) */
            (void)ag_mem_reshape("wifi off");
        } else {
            ag_console_printf("radio off on %s\n", ag_netprov_active());
        }
        return 0;
    }

    if (ag_path_icmp(argv[1], "forget") == 0) {
        (void)ag_netprov_wifi_disconnect();
        const ag_err_t cerr = cfg_ensure_wifi(NULL, NULL, NULL);
        if (cerr != AG_OK) {
            ag_console_printf("SYSTEM.CFG: %d\n", (int)cerr);
        }
        /*
         * Said out loud, because it is not obvious and it costs something: the
         * key goes too, and the next `wifi connect` needs it typed again.  A
         * scan does not need this command - the radio can scan perfectly well
         * once it is joined, and only refuses while an attempt is in flight.
         */
        ag_console_puts("forgotten - the network, the key and the access "
                        "point\n");
        return 0;
    }

    ag_console_puts(
        "usage: wifi [on | off | scan | connect <ssid> [pass] | forget"
#if AG_PORT_WIFI_HAS_AP
        "\n             | ap <ssid> [pass] [/ch N] [/hidden] | ap off"
#endif
        "]\n");
    return 1;
}

#endif /* ARGON_SHELL_HAS_WIFI */

#if AG_PORT_HAS_ESPNOW

/* "bcast"/"all"/ff:ff:ff:ff:ff:ff -> broadcast; else parse aa:bb:cc:dd:ee:ff. */
static bool espnow_parse_mac(const char *s, uint8_t out[6])
{
    if (ag_path_icmp(s, "bcast") == 0 || ag_path_icmp(s, "all") == 0) {
        memset(out, 0xff, 6);
        return true;
    }
    return ag_mac_parse(s, out);
}

static void espnow_print_payload(const uint8_t *data, uint32_t len)
{
    /* Text when it is text, so a message reads as one; a dot for the bytes that
     * are not, so binary is visible without a hex dump nobody asked for. */
    for (uint32_t i = 0; i < len; i++) {
        const uint8_t c = data[i];
        ag_console_printf("%c", (c >= 0x20 && c < 0x7f) ? (char)c : '.');
    }
}

static int espnow_status(void)
{
    if (!ag_espnow_running()) {
        ag_console_puts("espnow off\n");
        return 0;
    }
    ag_console_puts("espnow on\n");

    uint8_t mac[6];
    if (ag_espnow_self(mac) == AG_OK) {
        char text[18];
        (void)ag_mac_str(mac, text, sizeof(text));
        ag_console_printf("self %s\n", text);
    }
    const uint32_t dropped = ag_espnow_dropped();
    if (dropped > 0u) {
        ag_console_printf("%u datagram%s dropped (queue was full)\n",
                          (unsigned)dropped, (dropped == 1u) ? "" : "s");
    }
    return 0;
}

static int cmd_espnow(int argc, char **argv)
{
    /*
     * Anything that may put a radio on the air first makes sure the
     * peripheral bus is where a radio needs it.  A no-op unless the
     * clock has been taken below that - which only [power] crystal = 1
     * allows - and a hang is not the way to learn about a config key.
     */
    ag_powerctl_bus_needed();

    if (argc < 2) {
        return espnow_status();
    }

    if (ag_path_icmp(argv[1], "on") == 0) {
        /* The radio first, if it is not up - same bring-up and accounting as
         * `wifi on`, because ESP-NOW rides the same transceiver. */
        if (!ag_espnow_running()) {
            ag_port_wifi_status_t st;
            if (ag_port_wifi_status(&st) != AG_OK || st.state == AG_WIFI_OFF) {
                const size_t   before = ag_port_mem_free(AG_MEM_FAST);
                const ag_err_t nerr = ag_net_init();
                if (nerr != AG_OK) {
                    ag_console_printf("espnow on: %s\n",
                                      ag_loader_api()->sys->strerror(nerr));
                    return 1;
                }
                const size_t after = ag_port_mem_free(AG_MEM_FAST);
                ag_console_printf("radio on: took %u KB, %u KB free\n",
                                  (unsigned)((before - after) / 1024u),
                                  (unsigned)(after / 1024u));
            }
        }
        const ag_err_t err = ag_espnow_start();
        if (err != AG_OK) {
            ag_console_printf("espnow on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        return espnow_status();
    }

    if (ag_path_icmp(argv[1], "off") == 0) {
        ag_espnow_stop();
        ag_console_puts("espnow off\n");
        return 0;
    }

    if (!ag_espnow_running()) {
        ag_console_puts("espnow is off - `espnow on` first\n");
        return 1;
    }

    if (ag_path_icmp(argv[1], "peer") == 0) {
        if (argc >= 4 && ag_path_icmp(argv[2], "del") == 0) {
            uint8_t mac[6];
            if (!ag_mac_parse(argv[3], mac)) {
                ag_console_puts("that is not a hardware address\n");
                return 1;
            }
            const ag_err_t err = ag_espnow_peer_del(mac);
            ag_console_puts((err == AG_OK) ? "peer removed\n"
                                           : "no such peer\n");
            return (err == AG_OK) ? 0 : 1;
        }
        if (argc < 3) {
            ag_console_puts("usage: espnow peer <mac> [channel] [key]\n");
            ag_console_puts("       espnow peer del <mac>\n");
            ag_console_puts("  channel 0 = the one the radio is on now\n");
            ag_console_puts("  key: a shared secret, up to 16 chars, both "
                            "boards the same\n");
            return 1;
        }
        uint8_t mac[6];
        if (!ag_mac_parse(argv[2], mac)) {
            ag_console_puts("that is not a hardware address\n");
            return 1;
        }
        const unsigned channel = (argc > 3) ? (unsigned)atoi(argv[3]) : 0u;
        if (channel > 13u) {
            ag_console_puts("channel is 0 (current) or 1..13\n");
            return 1;
        }
        uint8_t        key[AG_ESPNOW_KEY];
        const uint8_t *keyp = NULL;
        if (argc > 4) {
            memset(key, 0, sizeof(key));
            const size_t kl = strlen(argv[4]);
            memcpy(key, argv[4], (kl < AG_ESPNOW_KEY) ? kl : AG_ESPNOW_KEY);
            keyp = key;
        }
        const ag_err_t err = ag_espnow_peer_add(mac, (uint8_t)channel, keyp);
        if (err != AG_OK) {
            ag_console_printf("espnow peer: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_puts((keyp != NULL) ? "peer added (encrypted)\n"
                                       : "peer added\n");
        return 0;
    }

    if (ag_path_icmp(argv[1], "send") == 0) {
        if (argc < 4) {
            ag_console_puts("usage: espnow send <mac|bcast> <text...>\n");
            return 1;
        }
        uint8_t mac[6];
        if (!espnow_parse_mac(argv[2], mac)) {
            ag_console_puts("that is not a hardware address (or `bcast`)\n");
            return 1;
        }
        /* The rest of the line, joined with spaces, is the message. */
        char   msg[AG_ESPNOW_MAX];
        size_t n = 0;
        for (int i = 3; i < argc && n < AG_ESPNOW_MAX; i++) {
            if (i > 3 && n < AG_ESPNOW_MAX) {
                msg[n++] = ' ';
            }
            const size_t room = (size_t)AG_ESPNOW_MAX - n;
            const size_t al = strlen(argv[i]);
            const size_t take = (al < room) ? al : room;
            memcpy(msg + n, argv[i], take);
            n += take;
        }
        const ag_err_t err = ag_espnow_send(mac, msg, (uint32_t)n);
        if (err != AG_OK) {
            ag_console_printf("espnow send: %s\n",
                              ag_loader_api()->sys->strerror(err));
            if (err == -AG_ENOENT) {
                ag_console_puts("  add it first: espnow peer <mac> [channel]\n");
            }
            return 1;
        }
        ag_console_printf("sent %u bytes\n", (unsigned)n);
        return 0;
    }

    if (ag_path_icmp(argv[1], "listen") == 0) {
        const unsigned secs = (argc > 2) ? (unsigned)atoi(argv[2]) : 0u;
        const int64_t  deadline =
            (secs > 0u) ? (ag_port_us() + (int64_t)secs * 1000000) : 0;
        ag_console_puts("listening (Ctrl+C to stop)...\n");

        uint8_t  mac[6];
        uint8_t  buf[AG_ESPNOW_MAX];
        uint32_t len = 0;
        for (;;) {
            if (ag_shell_interrupted()) {
                ag_console_puts("^C\n");
                break;
            }
            while (ag_espnow_recv(mac, buf, sizeof(buf), &len)) {
                char text[18];
                (void)ag_mac_str(mac, text, sizeof(text));
                ag_console_printf("%s (%u): ", text, (unsigned)len);
                espnow_print_payload(buf, len);
                ag_console_puts("\n");
            }
            if (secs > 0u && ag_port_us() > deadline) {
                break;
            }
            ag_port_task_delay(ag_port_ms_to_ticks(50));
        }
        return 0;
    }

    ag_console_puts("usage: espnow [on | off | peer <mac> [ch] [key] | "
                    "peer del <mac>\n"
                    "              | send <mac|bcast> <text> | listen [secs]]\n");
    return 1;
}

#endif /* AG_PORT_HAS_ESPNOW */

#if AG_PORT_HAS_WIFIMON

/* ---------------------------------------------------------------------- */
/* mon - monitor mode and raw injection                                   */
/* ---------------------------------------------------------------------- */

#define MON_APS  32
#define MON_STAS 32

typedef struct {
    uint8_t  bssid[6];
    char     ssid[33];
    uint8_t  channel;
    int8_t   rssi;
    uint32_t count;
} mon_ap_t;

typedef struct {
    uint8_t  mac[6];
    int8_t   rssi;
    uint32_t count;
} mon_sta_t;

/* Radio up and promiscuous on, shared by every mon subcommand that captures or
 * injects.  Injection wants promiscuous too, so it goes through here as well. */
static int mon_ensure_on(void)
{
    if (!ag_wifimon_running()) {
        ag_port_wifi_status_t st;
        if (ag_port_wifi_status(&st) != AG_OK || st.state == AG_WIFI_OFF) {
            const size_t   before = ag_port_mem_free(AG_MEM_FAST);
            const ag_err_t nerr = ag_net_init();
            if (nerr != AG_OK) {
                ag_console_printf("mon: %s\n",
                                  ag_loader_api()->sys->strerror(nerr));
                return -1;
            }
            const size_t after = ag_port_mem_free(AG_MEM_FAST);
            ag_console_printf("radio on: took %u KB, %u KB free\n",
                              (unsigned)((before - after) / 1024u),
                              (unsigned)(after / 1024u));
        }
        const ag_err_t err = ag_wifimon_start();
        if (err != AG_OK) {
            ag_console_printf("mon: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return -1;
        }
    }
    return 0;
}

static int mon_status(void)
{
    if (!ag_wifimon_running()) {
        ag_console_puts("monitor off\n");
        return 0;
    }
    uint32_t c[AG_WIFIMON_C_N];
    ag_wifimon_counters(c);
    ag_console_printf("monitor on, channel %u\n",
                      (unsigned)ag_wifimon_channel_get());
    ag_console_printf("frames %u  (mgmt %u, ctrl %u, data %u, misc %u)\n",
                      (unsigned)c[AG_WIFIMON_C_TOTAL],
                      (unsigned)c[AG_WIFIMON_C_MGMT],
                      (unsigned)c[AG_WIFIMON_C_CTRL],
                      (unsigned)c[AG_WIFIMON_C_DATA],
                      (unsigned)c[AG_WIFIMON_C_MISC]);
    const uint32_t d = ag_wifimon_dropped();
    if (d > 0u) {
        ag_console_printf("%u dropped (ring was full)\n", (unsigned)d);
    }
    return 0;
}

/* Find or add; returns 1 when the entry is new (so the caller prints it). */
static int mon_ap_seen(mon_ap_t *aps, int *n, const uint8_t bssid[6],
                       const char *ssid, uint8_t ch, int8_t rssi)
{
    for (int i = 0; i < *n; i++) {
        if (memcmp(aps[i].bssid, bssid, 6) == 0) {
            aps[i].rssi = rssi;
            aps[i].channel = ch;
            aps[i].count++;
            if (aps[i].ssid[0] == '\0' && ssid[0] != '\0') {
                snprintf(aps[i].ssid, sizeof(aps[i].ssid), "%s", ssid);
            }
            return 0;
        }
    }
    if (*n >= MON_APS) {
        return 0;
    }
    memcpy(aps[*n].bssid, bssid, 6);
    snprintf(aps[*n].ssid, sizeof(aps[*n].ssid), "%s", ssid);
    aps[*n].channel = ch;
    aps[*n].rssi = rssi;
    aps[*n].count = 1;
    (*n)++;
    return 1;
}

static int mon_sta_seen(mon_sta_t *stas, int *n, const uint8_t mac[6],
                        int8_t rssi)
{
    for (int i = 0; i < *n; i++) {
        if (memcmp(stas[i].mac, mac, 6) == 0) {
            stas[i].rssi = rssi;
            stas[i].count++;
            return 0;
        }
    }
    if (*n >= MON_STAS) {
        return 0;
    }
    memcpy(stas[*n].mac, mac, 6);
    stas[*n].rssi = rssi;
    stas[*n].count = 1;
    (*n)++;
    return 1;
}

/* Pull what an 802.11 frame tells us about who is on the air, and print the
 * ones we had not seen before. */
static void mon_parse(mon_ap_t *aps, int *nap, mon_sta_t *stas, int *nsta,
                      const uint8_t *f, uint32_t len, int8_t rssi, uint8_t ch)
{
    if (len < 1u) {
        return;
    }
    const unsigned ftype = (f[0] >> 2) & 0x3u;
    const unsigned sub = (f[0] >> 4) & 0xfu;

    if (ftype == 0u && len >= 24u) { /* management */
        const uint8_t *addr2 = f + 10;
        const uint8_t *bssid = f + 16;
        if (sub == 8u || sub == 5u) { /* beacon or probe response */
            char ssid[33] = "";
            if (len >= 38u && f[36] == 0u) {
                unsigned sl = f[37];
                if (sl > 32u) {
                    sl = 32u;
                }
                if (38u + sl <= len) {
                    memcpy(ssid, f + 38, sl);
                    ssid[sl] = '\0';
                }
            }
            if (mon_ap_seen(aps, nap, bssid, ssid, ch, rssi)) {
                char text[18];
                (void)ag_mac_str(bssid, text, sizeof(text));
                ag_console_printf("AP  %s ch%2u %4d dBm  \"%s\"\n", text,
                                  (unsigned)ch, (int)rssi,
                                  ssid[0] ? ssid : "(hidden)");
            }
        } else { /* probe request, auth, assoc: addr2 is a station */
            if (mon_sta_seen(stas, nsta, addr2, rssi)) {
                char text[18];
                (void)ag_mac_str(addr2, text, sizeof(text));
                ag_console_printf("sta %s      %4d dBm\n", text, (int)rssi);
            }
        }
    } else if (ftype == 2u && len >= 16u) { /* data */
        /* Only when this board's transmitter is a station (ToDS, not FromDS)
         * is addr2 a station rather than the access point. */
        const bool to_ds = (f[1] & 0x01u) != 0u;
        const bool from_ds = (f[1] & 0x02u) != 0u;
        if (to_ds && !from_ds) {
            const uint8_t *addr2 = f + 10;
            if (mon_sta_seen(stas, nsta, addr2, rssi)) {
                char text[18];
                (void)ag_mac_str(addr2, text, sizeof(text));
                ag_console_printf("sta %s      %4d dBm\n", text, (int)rssi);
            }
        }
    }
}

/* mon watch / mon hop: the live view.  hop_ms == 0 means stay on one channel. */
static int mon_watch(unsigned secs, unsigned hop_ms)
{
    if (mon_ensure_on() != 0) {
        return 1;
    }

    mon_ap_t  *aps = ag_port_alloc(sizeof(mon_ap_t) * MON_APS,
                                   AG_MEM_FAST | AG_MEM_BYTE);
    mon_sta_t *stas = ag_port_alloc(sizeof(mon_sta_t) * MON_STAS,
                                    AG_MEM_FAST | AG_MEM_BYTE);
    if (aps == NULL || stas == NULL) {
        ag_port_free(aps);
        ag_port_free(stas);
        ag_console_puts("mon: no memory for the tables\n");
        return 1;
    }
    int nap = 0;
    int nsta = 0;

    if (hop_ms > 0u) {
        ag_console_puts("hopping channels 1..13 (Ctrl+C to stop)...\n");
    } else {
        ag_console_printf("watching channel %u (Ctrl+C to stop)...\n",
                          (unsigned)ag_wifimon_channel_get());
    }

    const int64_t deadline =
        (secs > 0u) ? (ag_port_us() + (int64_t)secs * 1000000) : 0;
    uint8_t  channel = (hop_ms > 0u) ? 1u : ag_wifimon_channel_get();
    int64_t  next_hop = ag_port_us() + (int64_t)hop_ms * 1000;
    if (hop_ms > 0u) {
        (void)ag_wifimon_channel(channel);
    }

    uint8_t  buf[AG_WIFIMON_SNAP];
    int8_t   rssi = 0;
    uint8_t  ch = 0;
    uint32_t full = 0;
    uint32_t copied = 0;
    for (;;) {
        if (ag_shell_interrupted()) {
            ag_console_puts("^C\n");
            break;
        }
        while (ag_wifimon_drain(&rssi, &ch, &full, buf, sizeof(buf), &copied)) {
            mon_parse(aps, &nap, stas, &nsta, buf, copied, rssi, ch);
        }
        if (hop_ms > 0u && ag_port_us() >= next_hop) {
            channel = (channel >= 13u) ? 1u : (uint8_t)(channel + 1u);
            (void)ag_wifimon_channel(channel);
            next_hop = ag_port_us() + (int64_t)hop_ms * 1000;
        }
        if (secs > 0u && ag_port_us() > deadline) {
            break;
        }
        ag_port_task_delay(ag_port_ms_to_ticks(30));
    }

    ag_console_printf("%d access point%s, %d station%s seen\n", nap,
                      (nap == 1) ? "" : "s", nsta, (nsta == 1) ? "" : "s");
    ag_port_free(aps);
    ag_port_free(stas);
    return 0;
}

static int mon_hex(const char *s, uint8_t *out, uint32_t cap, uint32_t *outlen)
{
    uint32_t n = 0;
    while (*s != '\0') {
        if (*s == ' ' || *s == ':' || *s == '-') {
            s++;
            continue;
        }
        const int hi = hex_digit(*s);
        const int lo = (s[1] != '\0') ? hex_digit(s[1]) : -1;
        if (hi < 0 || lo < 0) {
            return -1;
        }
        if (n >= cap) {
            return -1;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    *outlen = n;
    return 0;
}

/* Injection frame builders.  These are the frames a person means when they say
 * "deauth" or "beacon"; the port neither knows nor cares what they are, so the
 * knowledge lives here, in the place a command was typed. */
static uint32_t mon_build_deauth(uint8_t *b, const uint8_t dest[6],
                                 const uint8_t bssid[6])
{
    uint32_t n = 0;
    b[n++] = 0xc0; /* frame control: type mgmt, subtype deauthentication */
    b[n++] = 0x00;
    b[n++] = 0x00; /* duration */
    b[n++] = 0x00;
    memcpy(b + n, dest, 6);  n += 6; /* addr1: the one being kicked off   */
    memcpy(b + n, bssid, 6); n += 6; /* addr2: from the access point       */
    memcpy(b + n, bssid, 6); n += 6; /* addr3: bssid                       */
    b[n++] = 0x00; /* sequence control */
    b[n++] = 0x00;
    b[n++] = 0x07; /* reason 7: class-3 frame from a nonassociated station */
    b[n++] = 0x00;
    return n;
}

static uint32_t mon_build_beacon(uint8_t *b, const char *ssid, uint8_t channel)
{
    uint32_t     n = 0;
    const size_t sl = strlen(ssid);
    const uint8_t slen = (sl > 32u) ? 32u : (uint8_t)sl;

    b[n++] = 0x80; /* frame control: type mgmt, subtype beacon */
    b[n++] = 0x00;
    b[n++] = 0x00; /* duration */
    b[n++] = 0x00;
    memset(b + n, 0xff, 6); n += 6; /* addr1: broadcast                    */
    /* addr2/addr3: a locally-administered address derived from the name, so
     * two different names do not collide and none impersonates real hardware. */
    uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
    for (size_t i = 0; i < sl; i++) {
        bssid[3 + (i % 3u)] ^= (uint8_t)ssid[i];
    }
    memcpy(b + n, bssid, 6); n += 6;
    memcpy(b + n, bssid, 6); n += 6;
    b[n++] = 0x00; /* sequence control */
    b[n++] = 0x00;

    /* fixed parameters: timestamp (8), beacon interval (2), capabilities (2) */
    memset(b + n, 0, 8); n += 8;
    b[n++] = 0x64; b[n++] = 0x00;      /* 100 TU */
    b[n++] = 0x01; b[n++] = 0x04;      /* ESS, short-slot */

    b[n++] = 0x00; b[n++] = slen;      /* tag 0: SSID */
    memcpy(b + n, ssid, slen); n += slen;

    b[n++] = 0x01; b[n++] = 0x04;      /* tag 1: supported rates */
    b[n++] = 0x82; b[n++] = 0x84; b[n++] = 0x8b; b[n++] = 0x96;

    b[n++] = 0x03; b[n++] = 0x01; b[n++] = channel; /* tag 3: DS (channel) */
    return n;
}

static int cmd_mon(int argc, char **argv)
{
    ag_powerctl_bus_needed();

    if (argc < 2) {
        return mon_status();
    }

    if (ag_path_icmp(argv[1], "off") == 0) {
        ag_wifimon_stop();
        ag_console_puts("monitor off\n");
        return 0;
    }

    if (ag_path_icmp(argv[1], "on") == 0) {
        if (mon_ensure_on() != 0) {
            return 1;
        }
        if (argc > 2) {
            const unsigned ch = (unsigned)atoi(argv[2]);
            if (ch < 1u || ch > 14u) {
                ag_console_puts("channel is 1..14\n");
                return 1;
            }
            (void)ag_wifimon_channel((uint8_t)ch);
        }
        return mon_status();
    }

    if (ag_path_icmp(argv[1], "channel") == 0) {
        if (argc < 3 || mon_ensure_on() != 0) {
            if (argc < 3) {
                ag_console_puts("usage: mon channel <1..14>\n");
            }
            return 1;
        }
        const unsigned ch = (unsigned)atoi(argv[2]);
        if (ch < 1u || ch > 14u) {
            ag_console_puts("channel is 1..14\n");
            return 1;
        }
        const ag_err_t err = ag_wifimon_channel((uint8_t)ch);
        ag_console_printf(err == AG_OK ? "channel %u\n" : "channel: failed\n",
                          ch);
        return (err == AG_OK) ? 0 : 1;
    }

    if (ag_path_icmp(argv[1], "filter") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: mon filter <all|mgmt|ctrl|data>...\n");
            return 1;
        }
        uint32_t mask = 0;
        for (int i = 2; i < argc; i++) {
            if (ag_path_icmp(argv[i], "all") == 0) {
                mask |= AG_WIFIMON_ALL;
            } else if (ag_path_icmp(argv[i], "mgmt") == 0) {
                mask |= AG_WIFIMON_MGMT;
            } else if (ag_path_icmp(argv[i], "ctrl") == 0) {
                mask |= AG_WIFIMON_CTRL;
            } else if (ag_path_icmp(argv[i], "data") == 0) {
                mask |= AG_WIFIMON_DATA;
            }
        }
        if (mon_ensure_on() != 0) {
            return 1;
        }
        return (ag_wifimon_filter(mask) == AG_OK) ? 0 : 1;
    }

    if (ag_path_icmp(argv[1], "watch") == 0) {
        const unsigned secs = (argc > 2) ? (unsigned)atoi(argv[2]) : 0u;
        return mon_watch(secs, 0u);
    }

    if (ag_path_icmp(argv[1], "hop") == 0) {
        const unsigned ms = (argc > 2) ? (unsigned)atoi(argv[2]) : 250u;
        return mon_watch(0u, (ms < 50u) ? 50u : ms);
    }

    if (ag_path_icmp(argv[1], "tx") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: mon tx <hex>   (a whole 802.11 frame, no "
                            "FCS)\n");
            return 1;
        }
        uint8_t *buf = ag_port_alloc(AG_WIFIMON_TX_MAX, AG_MEM_FAST | AG_MEM_BYTE);
        if (buf == NULL) {
            ag_console_puts("mon tx: no memory\n");
            return 1;
        }
        uint32_t len = 0;
        if (mon_hex(argv[2], buf, AG_WIFIMON_TX_MAX, &len) != 0 || len == 0u) {
            ag_console_puts("that is not hex, or it is too long\n");
            ag_port_free(buf);
            return 1;
        }
        int rc = 1;
        if (mon_ensure_on() == 0) {
            const ag_err_t err = ag_wifimon_tx(buf, len);
            if (err == AG_OK) {
                ag_console_printf("injected %u bytes\n", (unsigned)len);
                rc = 0;
            } else {
                ag_console_printf("mon tx: %s\n",
                                  ag_loader_api()->sys->strerror(err));
            }
        }
        ag_port_free(buf);
        return rc;
    }

    if (ag_path_icmp(argv[1], "deauth") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: mon deauth <ap-bssid> [station|bcast] "
                            "[count]\n");
            return 1;
        }
        uint8_t bssid[6];
        if (!ag_mac_parse(argv[2], bssid)) {
            ag_console_puts("that is not a hardware address\n");
            return 1;
        }
        uint8_t dest[6];
        memset(dest, 0xff, 6); /* broadcast: every client of that AP */
        if (argc > 3 && ag_path_icmp(argv[3], "bcast") != 0) {
            if (!ag_mac_parse(argv[3], dest)) {
                ag_console_puts("that is not a station address (or `bcast`)\n");
                return 1;
            }
        }
        const int argn = (argc > 4) ? atoi(argv[4]) : 5;
        const unsigned count = (argn < 1) ? 1u : (unsigned)argn;
        if (mon_ensure_on() != 0) {
            return 1;
        }
        uint8_t  frame[26];
        const uint32_t flen = mon_build_deauth(frame, dest, bssid);
        unsigned sent = 0;
        for (unsigned i = 0; i < count; i++) {
            if (ag_wifimon_tx(frame, flen) == AG_OK) {
                sent++;
            }
        }
        ag_console_printf("sent %u deauth frame%s\n", sent,
                          (sent == 1u) ? "" : "s");
        return (sent > 0u) ? 0 : 1;
    }

    if (ag_path_icmp(argv[1], "beacon") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: mon beacon <ssid> [count]\n");
            return 1;
        }
        const int argn = (argc > 3) ? atoi(argv[3]) : 1;
        const unsigned count = (argn < 1) ? 1u : (unsigned)argn;
        if (mon_ensure_on() != 0) {
            return 1;
        }
        uint8_t        frame[128];
        const uint32_t flen = mon_build_beacon(frame, argv[2],
                                               ag_wifimon_channel_get());
        unsigned sent = 0;
        for (unsigned i = 0; i < count; i++) {
            if (ag_wifimon_tx(frame, flen) == AG_OK) {
                sent++;
            }
        }
        ag_console_printf("sent %u beacon%s for \"%s\"\n", sent,
                          (sent == 1u) ? "" : "s", argv[2]);
        return (sent > 0u) ? 0 : 1;
    }

    ag_console_puts(
        "usage: mon [on [ch] | off | channel <n> | filter <types>\n"
        "           | watch [secs] | hop [ms]\n"
        "           | tx <hex> | deauth <bssid> [sta|bcast] [n] | beacon "
        "<ssid> [n]]\n");
    return 1;
}

#endif /* AG_PORT_HAS_WIFIMON */

#if AG_PORT_HAS_BT

static void bt_print_addr(const uint8_t a[6])
{
    ag_console_printf("%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3],
                      a[4], a[5]);
}

static bool bt_parse_addr(const char *s, uint8_t out[6])
{
    int n = 0;
    for (; *s != '\0' && n < 6; s++) {
        int hi, lo;
        if (*s == ':' || *s == '-') {
            continue;
        }
        hi = hex_digit(*s);
        lo = (s[1] != '\0') ? hex_digit(s[1]) : -1;
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        s++;
    }
    return n == 6;
}

/* The scan list is kept so that `bt open 3` can mean the third line of it. */
static ag_port_bt_dev_t s_bt_seen[8];
static uint32_t         s_bt_seen_n;

static int cmd_bt(int argc, char **argv)
{
    ag_port_bt_status_t st;

    if (argc < 2) {
        if (ag_port_bt_status(&st) != AG_OK) {
            ag_console_puts("bt: no radio in this build\n");
            return 1;
        }
        switch (st.state) {
        case AG_BT_OFF:      ag_console_puts("radio off\n"); break;
        case AG_BT_SCANNING: ag_console_puts("scanning\n"); break;
        case AG_BT_OPENING:  ag_console_puts("connecting\n"); break;
        case AG_BT_OPEN:
            ag_console_printf("%s connected, %u reports\n",
                              st.name[0] != '\0' ? st.name : "device",
                              (unsigned)st.reports);
            ag_console_puts("  ");
            bt_print_addr(st.addr);
            ag_console_puts("\n");
            break;
        default: ag_console_puts("radio on, nothing paired\n"); break;
        }
        return 0;
    }

    if (ag_path_icmp(argv[1], "on") == 0) {
        ag_powerctl_bus_needed();
        const ag_err_t err = ag_port_bt_start();
        if (err != AG_OK) {
            ag_console_printf("bt on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        (void)ag_btinput_init();
        ag_console_puts("radio on\n");
        return 0;
    }

    if (ag_path_icmp(argv[1], "off") == 0) {
        const size_t before = ag_port_mem_free(AG_MEM_FAST);
        (void)ag_port_bt_stop();
        const size_t after = ag_port_mem_free(AG_MEM_FAST);
        ag_console_printf("radio off, %u KB back\n",
                          (unsigned)((after - before) / 1024u));
        (void)ag_mem_reshape("bt off");
        return 0;
    }

    if (ag_path_icmp(argv[1], "scan") == 0) {
        uint32_t found = 0;
        if (ag_port_bt_status(&st) == AG_OK && st.state == AG_BT_OFF) {
            /* Starting it here rather than refusing: `bt scan` on a board with
             * the radio off is a request for the radio, not a mistake. */
            ag_powerctl_bus_needed();
            const ag_err_t serr = ag_port_bt_start();
            if (serr != AG_OK) {
                ag_console_printf("bt: %s\n",
                                  ag_loader_api()->sys->strerror(serr));
                return 1;
            }
            (void)ag_btinput_init();
        }
        ag_console_puts("scanning...\n");
        const ag_err_t err = ag_port_bt_scan(s_bt_seen, 8, &found, 5);
        if (err != AG_OK) {
            ag_console_printf("bt scan: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        s_bt_seen_n = (found < 8u) ? found : 8u;
        if (s_bt_seen_n == 0) {
            ag_console_puts("nothing advertising\n");
            return 0;
        }

        /*
         * Keyboards first, then by signal.  What a person is looking for in
         * this list is the thing they are holding, and it is the strongest
         * one that says it is a keyboard.
         */
        for (uint32_t i = 1; i < s_bt_seen_n; i++) {
            const ag_port_bt_dev_t key = s_bt_seen[i];
            uint32_t               j = i;
            while (j > 0) {
                const ag_port_bt_dev_t *prev = &s_bt_seen[j - 1];
                const bool better = (key.hid && !prev->hid) ||
                                    (key.hid == prev->hid &&
                                     key.rssi > prev->rssi);
                if (!better) {
                    break;
                }
                s_bt_seen[j] = *prev;
                j--;
            }
            s_bt_seen[j] = key;
        }
        ag_console_puts("  # name              dBm what\n");
        for (uint32_t i = 0; i < s_bt_seen_n; i++) {
            /*
             * Most of what a scan hears is nameless on purpose - beacons, and
             * phones that only say who they are while their Bluetooth screen
             * is open.  The address is then the only handle there is, and a
             * line saying "(no name)" eight times is not a list.
             */
            char label[AG_BT_NAME_MAX + 1];
            if (s_bt_seen[i].name[0] != '\0') {
                /* Copied rather than printed: the compiler cannot see that
                 * the source is the same size and terminated, and a warning
                 * that cannot be proved wrong is a warning worth avoiding. */
                memcpy(label, s_bt_seen[i].name, sizeof(label) - 1u);
                label[sizeof(label) - 1u] = '\0';
            } else {
                const uint8_t *a = s_bt_seen[i].addr;
                snprintf(label, sizeof(label), "%02x:%02x:%02x:%02x:%02x:%02x",
                         a[0], a[1], a[2], a[3], a[4], a[5]);
            }
            /*
             * Address types 1 and 3 are random - which is to say private.
             * Phones, laptops and watches rotate theirs every few minutes so
             * that they cannot be followed around, and each new one looks like
             * a new device to anybody listening, including this.  That is why
             * a scan finds more things than a person can see in the room, and
             * why the same thing can be on the list twice.
             */
            const bool rnd = (s_bt_seen[i].addr_type & 1) != 0;
            /*
             * Say which kind, because pairing a keyboard and a mouse is the
             * normal case and a list that calls both "keyboard" makes the
             * person guess.  "input" is a device whose service list gave it
             * away without an appearance to say more.
             */
            const char *what = rnd ? "private" : "";
            if (s_bt_seen[i].hid) {
                switch (s_bt_seen[i].usage) {
                case AG_BT_USAGE_KEYBOARD: what = "keyboard"; break;
                case AG_BT_USAGE_MOUSE:    what = "mouse";    break;
                default:                   what = "input";    break;
                }
            }
            ag_console_printf("  %u %-17s %4d %s\n", (unsigned)(i + 1), label,
                              (int)s_bt_seen[i].rssi, what);
        }
        if (found > s_bt_seen_n) {
            ag_console_printf("%u more heard, not shown\n",
                              (unsigned)(found - s_bt_seen_n));
        }
        ag_console_puts("bt open <#>  to pair with one\n");
        return 0;
    }

    if (ag_path_icmp(argv[1], "open") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: bt open <# from scan | address>\n");
            return 1;
        }
        uint8_t addr[6];
        int     type = 0;

        const int idx = atoi(argv[2]);
        if (idx >= 1 && (uint32_t)idx <= s_bt_seen_n) {
            memcpy(addr, s_bt_seen[idx - 1].addr, sizeof(addr));
            type = s_bt_seen[idx - 1].addr_type;
        } else if (!bt_parse_addr(argv[2], addr)) {
            ag_console_puts("bt open: not a number from the last scan, and "
                            "not an address\n");
            return 1;
        }

        const ag_err_t err = ag_port_bt_open(addr, type);
        if (err != AG_OK) {
            ag_console_printf("bt open: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_puts("connecting; `bt` says when it is up\n");
        /*
         * Remembered here rather than after the connection succeeds, because
         * what is being remembered is the intent: this is the keyboard this
         * board is meant to have, and the boot after next should look for it
         * whether or not it answered today.
         */
        char text[32];
        snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", addr[0],
                 addr[1], addr[2], addr[3], addr[4], addr[5]);
        (void)cfg_ensure_bt(text, type);
        return 0;
    }

    if (ag_path_icmp(argv[1], "close") == 0) {
        (void)ag_port_bt_close();
        ag_console_puts("closed\n");
        return 0;
    }

    if (ag_path_icmp(argv[1], "open") != 0 &&
        ag_path_icmp(argv[1], "forget") != 0) {
        ag_console_puts(
            "usage: bt [on | off | scan | open <#|addr> | close | forget]\n");
        return 1;
    }

    if (ag_path_icmp(argv[1], "forget") == 0) {
        (void)ag_port_bt_close();
        (void)cfg_ensure_bt(NULL, 0);
        ag_console_puts("forgotten\n");
        return 0;
    }

    ag_console_puts("usage: bt [scan | open <#|addr> | close | forget]\n");
    return 1;
}

#if AG_PORT_HAS_BLE_CENTRAL || AG_PORT_HAS_BLE_PERIPH

/*
 * `ble`: the board as a BLE central (scan / connect / read / write) and as a
 * peripheral (advertise a small GATT server).  `bt` is the keyboard; this is
 * everything else - what is out there, and being something others reach.
 */

/* Bring the radio up if it is off - `ble` with it off is a request for it. */
static ag_err_t ble_ensure_radio(void)
{
    ag_port_bt_status_t st;
    if (ag_port_bt_status(&st) == AG_OK && st.state == AG_BT_OFF) {
        return ag_port_bt_start();
    }
    return AG_OK;
}

#if AG_PORT_HAS_BLE_CENTRAL
/* The last scan is kept so `ble connect #3` can mean its third line, the same
 * convenience `wifi connect #3` has. */
#define BLE_LIST_MAX 16
static struct {
    uint8_t addr[6];
    int     addr_type;
    char    name[AG_BLE_NAME_MAX + 1];
} s_ble_list[BLE_LIST_MAX];
static uint32_t s_ble_list_n;

static void ble_props_str(uint8_t p, char *out, size_t n)
{
    /* R read, W write, w write-without-response, N notify, I indicate. */
    size_t k = 0;
    if ((p & AG_BLE_PROP_READ) && k + 1u < n) out[k++] = 'R';
    if ((p & AG_BLE_PROP_WRITE) && k + 1u < n) out[k++] = 'W';
    if ((p & AG_BLE_PROP_WNORSP) && k + 1u < n) out[k++] = 'w';
    if ((p & AG_BLE_PROP_NOTIFY) && k + 1u < n) out[k++] = 'N';
    if ((p & AG_BLE_PROP_INDIC) && k + 1u < n) out[k++] = 'I';
    out[k] = '\0';
}

static int ble_scan(void)
{
    const ag_err_t rerr = ble_ensure_radio();
    if (rerr != AG_OK) {
        ag_console_printf("ble: %s\n", ag_loader_api()->sys->strerror(rerr));
        return 1;
    }

    ag_port_ble_dev_t *devs = ag_port_alloc(
        sizeof(ag_port_ble_dev_t) * BLE_LIST_MAX, AG_MEM_FAST | AG_MEM_BYTE);
    if (devs == NULL) {
        ag_console_puts("ble: no memory\n");
        return 1;
    }

    ag_console_puts("scanning...\n");
    uint32_t       found = 0;
    const ag_err_t err = ag_port_ble_scan(devs, BLE_LIST_MAX, &found, 5);
    if (err != AG_OK) {
        ag_console_printf("ble scan: %s\n",
                          ag_loader_api()->sys->strerror(err));
        ag_port_free(devs);
        return 1;
    }

    const uint32_t shown = (found < BLE_LIST_MAX) ? found : BLE_LIST_MAX;
    if (shown == 0u) {
        ag_console_puts("nothing advertising\n");
        s_ble_list_n = 0;
        ag_port_free(devs);
        return 0;
    }

    ag_console_puts("  #  address            dBm  conn  name / info\n");
    s_ble_list_n = 0;
    for (uint32_t i = 0; i < shown; i++) {
        const ag_port_ble_dev_t *d = &devs[i];
        char                     text[18];
        (void)ag_mac_str(d->addr, text, sizeof(text));
        ag_console_printf("%3u  %s %4d   %s   %s", (unsigned)(i + 1u), text,
                          (int)d->rssi, d->connectable ? "y" : "n",
                          (d->name[0] != '\0') ? d->name : "(no name)");
        if (d->appearance != 0u) {
            ag_console_printf(" [look %04x]", (unsigned)d->appearance);
        }
        if (d->company != 0xffffu) {
            ag_console_printf(" [mfr %04x]", (unsigned)d->company);
        }
        for (uint8_t k = 0; k < d->n_uuids; k++) {
            ag_console_printf(" %04x", (unsigned)d->uuids[k]);
        }
        ag_console_puts("\n");

        memcpy(s_ble_list[i].addr, d->addr, 6);
        s_ble_list[i].addr_type = d->addr_type;
        snprintf(s_ble_list[i].name, sizeof(s_ble_list[i].name), "%s", d->name);
        s_ble_list_n = i + 1u;
    }
    if (found > shown) {
        ag_console_printf("%u more not shown\n", (unsigned)(found - shown));
    }
    ag_console_puts("connect one with: ble connect #<number>\n");
    ag_port_free(devs);
    return 0;
}

/* Discover services and characteristics of the open device and print them as a
 * tree - each characteristic under the service whose handle range holds it. */
static int ble_discover_print(void)
{
    const ag_err_t derr = ag_port_ble_discover(8000);
    if (derr != AG_OK) {
        ag_console_printf("discover: %s\n",
                          ag_loader_api()->sys->strerror(derr));
        return 1;
    }

    ag_ble_svc_t *svcs = ag_port_alloc(sizeof(ag_ble_svc_t) * 12u,
                                       AG_MEM_FAST | AG_MEM_BYTE);
    ag_ble_chr_t *chrs = ag_port_alloc(sizeof(ag_ble_chr_t) * 24u,
                                       AG_MEM_FAST | AG_MEM_BYTE);
    if (svcs == NULL || chrs == NULL) {
        ag_port_free(svcs);
        ag_port_free(chrs);
        ag_console_puts("ble: no memory\n");
        return 1;
    }

    const uint32_t nsvc = ag_port_ble_services(svcs, 12u);
    const uint32_t nchr = ag_port_ble_chars(chrs, 24u);
    const uint32_t nsvc_shown = (nsvc < 12u) ? nsvc : 12u;
    const uint32_t nchr_shown = (nchr < 24u) ? nchr : 24u;

    for (uint32_t i = 0; i < nsvc_shown; i++) {
        ag_console_printf("service %s  [%04x-%04x]\n", svcs[i].uuid,
                          (unsigned)svcs[i].start, (unsigned)svcs[i].end);
        for (uint32_t j = 0; j < nchr_shown; j++) {
            if (chrs[j].handle < svcs[i].start ||
                chrs[j].handle > svcs[i].end) {
                continue;
            }
            char props[8];
            ble_props_str(chrs[j].props, props, sizeof(props));
            ag_console_printf("  char %s  handle %04x  %s\n", chrs[j].uuid,
                              (unsigned)chrs[j].handle, props);
        }
    }
    ag_console_puts("read/write with: ble read <handle> | ble write <handle> "
                    "<text>\n");
    ag_port_free(svcs);
    ag_port_free(chrs);
    return 0;
}

static void ble_print_value(const uint8_t *v, uint32_t n)
{
    ag_console_printf("%u bytes:", (unsigned)n);
    for (uint32_t i = 0; i < n; i++) {
        ag_console_printf(" %02x", (unsigned)v[i]);
    }
    ag_console_puts("  \"");
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t c = v[i];
        ag_console_printf("%c", (c >= 0x20 && c < 0x7f) ? (char)c : '.');
    }
    ag_console_puts("\"\n");
}
#endif /* AG_PORT_HAS_BLE_CENTRAL (helpers) */

static int cmd_ble(int argc, char **argv)
{
    ag_powerctl_bus_needed();

#if AG_PORT_HAS_BLE_PERIPH
    if (argc >= 2 && ag_path_icmp(argv[1], "adv") == 0) {
        if (ble_ensure_radio() != AG_OK) {
            ag_console_puts("ble: the radio would not start\n");
            return 1;
        }
        if (argc >= 3 && ag_path_icmp(argv[2], "off") == 0) {
            (void)ag_port_ble_adv_stop();
            ag_console_puts("advertising off\n");
            return 0;
        }
        if (argc >= 3) {
            const ag_err_t err = ag_port_ble_adv_start(argv[2]);
            if (err != AG_OK) {
                ag_console_printf("ble adv: %s\n",
                                  ag_loader_api()->sys->strerror(err));
                if (err == -AG_EIO) {
                    ag_console_puts("  name may be too long for a 31-byte "
                                    "advert; try shorter\n");
                }
                return 1;
            }
            ag_console_printf(
                "advertising as \"%s\" (service fff0: read fff1, write fff2)\n",
                argv[2]);
            ag_console_puts("  connect from a phone/PC; `ble adv` shows what "
                            "was written\n");
            return 0;
        }
        /* bare `ble adv`: status, and the last thing a client wrote. */
        ag_port_ble_adv_status_t ast;
        if (ag_port_ble_adv_status(&ast) != AG_OK || !ast.advertising) {
            ag_console_puts("not advertising - `ble adv <name>` to start\n");
            return 0;
        }
        ag_console_printf("advertising%s, %u write%s received\n",
                          ast.connected ? ", a client is connected" : "",
                          (unsigned)ast.writes, (ast.writes == 1u) ? "" : "s");
        if (ast.writes > 0u) {
            uint8_t       buf[128];
            const int32_t n = ag_port_ble_adv_last_write(buf, sizeof(buf));
            if (n > 0) {
                ag_console_printf("last write, %d bytes: \"", (int)n);
                for (int32_t i = 0; i < n; i++) {
                    const uint8_t c = buf[i];
                    ag_console_printf("%c",
                                      (c >= 0x20 && c < 0x7f) ? (char)c : '.');
                }
                ag_console_puts("\"\n");
            }
        }
        return 0;
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "midi") == 0) {
        if (ble_ensure_radio() != AG_OK) {
            ag_console_puts("ble: the radio would not start\n");
            return 1;
        }
        if (argc >= 3 && ag_path_icmp(argv[2], "note") == 0) {
            if (argc < 4) {
                ag_console_puts("usage: ble midi note <0-127> [velocity]\n");
                return 1;
            }
            const int note = atoi(argv[3]);
            const int vel = (argc > 4) ? atoi(argv[4]) : 100;
            if (note < 0 || note > 127) {
                ag_console_puts("note is 0..127\n");
                return 1;
            }
            const ag_err_t e =
                ag_port_ble_midi_send(0x90u, (uint8_t)note, (uint8_t)vel);
            if (e != AG_OK) {
                ag_console_printf("ble midi note: %s\n",
                                  ag_loader_api()->sys->strerror(e));
                ag_console_puts("  is a MIDI app connected and listening?\n");
                return 1;
            }
            ag_port_task_delay(ag_port_ms_to_ticks(300));
            (void)ag_port_ble_midi_send(0x80u, (uint8_t)note, 0);
            ag_console_printf("played note %d\n", note);
            return 0;
        }
        /* `ble midi [name]`: advertise as a MIDI device. */
        const char    *nm = (argc >= 3) ? argv[2] : "ArgMIDI";
        const ag_err_t e = ag_port_ble_midi_advertise(nm);
        if (e != AG_OK) {
            ag_console_printf("ble midi: %s\n",
                              ag_loader_api()->sys->strerror(e));
            return 1;
        }
        ag_console_printf("advertising as MIDI device \"%s\"\n", nm);
        ag_console_puts("  connect a MIDI app; `ble midi note <0-127>` tests "
                        "it\n");
        return 0;
    }
#endif /* AG_PORT_HAS_BLE_PERIPH */

#if AG_PORT_HAS_BLE_CENTRAL
    if (argc < 2 || ag_path_icmp(argv[1], "scan") == 0) {
        return ble_scan();
    }

    if (ag_path_icmp(argv[1], "connect") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: ble connect <#number|addr> [random]\n");
            ag_console_puts("  #number is a line from the last `ble scan`\n");
            return 1;
        }
        if (ble_ensure_radio() != AG_OK) {
            ag_console_puts("ble: the radio would not start\n");
            return 1;
        }

        uint8_t     addr[6];
        int         addr_type = 0;
        const char *a = argv[2];
        const char *digits = (a[0] == '#') ? a + 1 : a;
        bool        numeric = (digits[0] >= '1' && digits[0] <= '9');
        for (const char *p = digits; numeric && *p != '\0'; p++) {
            if (*p < '0' || *p > '9') {
                numeric = false;
            }
        }
        if (numeric) {
            const uint32_t nfld = (uint32_t)atoi(digits);
            if (s_ble_list_n == 0u || nfld == 0u || nfld > s_ble_list_n) {
                ag_console_printf(
                    "no #%u in the last scan; run `ble scan` first\n",
                    (unsigned)nfld);
                return 1;
            }
            memcpy(addr, s_ble_list[nfld - 1u].addr, 6);
            addr_type = s_ble_list[nfld - 1u].addr_type;
        } else if (!bt_parse_addr(argv[2], addr)) {
            ag_console_puts("that is not a hardware address (or a #number)\n");
            return 1;
        } else if (argc > 3 && ag_path_icmp(argv[3], "random") == 0) {
            addr_type = 1; /* BLE random address, what phones usually use */
        }

        ag_console_puts("connecting...\n");
        const ag_err_t err = ag_port_ble_connect(addr, addr_type, 10000);
        if (err != AG_OK) {
            ag_console_printf("ble connect: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_puts("connected\n");
        return ble_discover_print();
    }

    if (ag_path_icmp(argv[1], "disconnect") == 0) {
        (void)ag_port_ble_disconnect();
        ag_console_puts("disconnected\n");
        return 0;
    }

    if (!ag_port_ble_connected()) {
        ag_console_puts("not connected - `ble connect <#|addr>` first\n");
        return 1;
    }

    if (ag_path_icmp(argv[1], "services") == 0) {
        return ble_discover_print();
    }

    if (ag_path_icmp(argv[1], "read") == 0) {
        if (argc < 3) {
            ag_console_puts("usage: ble read <handle>   (e.g. 0x002a)\n");
            return 1;
        }
        const unsigned long h = strtoul(argv[2], NULL, 0);
        if (h == 0ul || h > 0xfffful) {
            ag_console_puts("handle is 0x0001..0xffff (see `ble services`)\n");
            return 1;
        }
        uint8_t       buf[AG_BLE_VAL_MAX];
        const int32_t n = ag_port_ble_read((uint16_t)h, buf, sizeof(buf), 5000);
        if (n < 0) {
            ag_console_printf("ble read: %s\n",
                              ag_loader_api()->sys->strerror((ag_err_t)n));
            return 1;
        }
        ble_print_value(buf, (uint32_t)n);
        return 0;
    }

    if (ag_path_icmp(argv[1], "write") == 0) {
        if (argc < 4) {
            ag_console_puts("usage: ble write <handle> <text...>\n");
            return 1;
        }
        const unsigned long h = strtoul(argv[2], NULL, 0);
        if (h == 0ul || h > 0xfffful) {
            ag_console_puts("handle is 0x0001..0xffff (see `ble services`)\n");
            return 1;
        }
        char   msg[AG_BLE_VAL_MAX];
        size_t m = 0;
        for (int i = 3; i < argc && m < sizeof(msg); i++) {
            if (i > 3 && m < sizeof(msg)) {
                msg[m++] = ' ';
            }
            const size_t room = sizeof(msg) - m;
            const size_t al = strlen(argv[i]);
            const size_t take = (al < room) ? al : room;
            memcpy(msg + m, argv[i], take);
            m += take;
        }
        const ag_err_t err =
            ag_port_ble_write((uint16_t)h, msg, (uint32_t)m, true, 5000);
        if (err != AG_OK) {
            ag_console_printf("ble write: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_printf("wrote %u bytes\n", (unsigned)m);
        return 0;
    }

    ag_console_puts("usage: ble [scan | connect <#|addr> [random] | services | "
                    "read <handle> | write <handle> <text> | disconnect"
#if AG_PORT_HAS_BLE_PERIPH
                    " | adv <name> | adv off | midi [name] | midi note <n>"
#endif
                    "]\n");
    return 1;
#else  /* peripheral-only build: no central verbs */
    (void)argc;
    (void)argv;
    ag_console_puts(
        "usage: ble [adv <name> | adv off | midi [name] | midi note <n>]\n");
    return 1;
#endif /* AG_PORT_HAS_BLE_CENTRAL */
}

#endif /* AG_PORT_HAS_BLE_CENTRAL || AG_PORT_HAS_BLE_PERIPH */

#endif /* AG_PORT_HAS_BT */

#if AG_PORT_HAS_USB_HID
/* The sound card, when there is one: what it plays and how well. */
static void usb_sound(void)
{
    ag_port_usbaudio_status_t a;
    ag_port_usbaudio_status(&a);
    if (!a.present) {
        return;
    }
    ag_console_printf("sound card %04x:%04x, %u channels of %u bits, ",
                      a.vid, a.pid, (unsigned)a.channels,
                      (unsigned)a.bytes * 8u);
    if (a.rate != 0u) {
        ag_console_printf("playing %u Hz at %u Hz\n", (unsigned)a.rate_in,
                          (unsigned)a.rate);
    } else {
        ag_console_puts("silent\n");
    }
    ag_console_printf("  %u frames, ran dry %u times, %u errors, "
                      "%u packets missed\n", (unsigned)a.frames,
                      (unsigned)a.dry, (unsigned)a.errors,
                      (unsigned)a.skipped);
    ag_console_printf("  programs late to the mixer: %u\n",
                      (unsigned)ag_pcmmix_holes());
    if (a.feedbacks != 0u) {
        ag_console_printf("  its clock: %u.%03u Hz (%u reports)\n",
                          (unsigned)(a.asked_mhz / 1000u),
                          (unsigned)(a.asked_mhz % 1000u),
                          (unsigned)a.feedbacks);
    }
    if (a.has_volume) {
        ag_console_printf("  volume %d dB (usb volume <dB>)\n", a.db);
    }
}

static int cmd_usb(int argc, char **argv)
{
    ag_port_usb_status_t st;

    if (argc >= 3 && ag_path_icmp(argv[1], "volume") == 0) {
        const int db = atoi(argv[2]);
        if (db < -100 || db > 0) {
            ag_console_puts("usage: usb volume <-100..0 dB>\n");
            return 1;
        }
        ag_port_usbaudio_volume(db);
        return 0;
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "off") == 0) {
        const size_t before = ag_port_mem_free(AG_MEM_FAST);
        const ag_err_t off = ag_port_usb_stop();
        if (off != AG_OK) {
            ag_console_printf("usb off: %s\n",
                              ag_loader_api()->sys->strerror(off));
            return 1;
        }
        ag_usbinput_off();
        const size_t after = ag_port_mem_free(AG_MEM_FAST);
        ag_console_printf("usb host off, %u KB back\n",
                          (unsigned)((after - before) / 1024u));
        return 0;
    }

    if (argc >= 2 && ag_path_icmp(argv[1], "on") == 0) {
        const ag_err_t err = ag_port_usb_start();
        if (err != AG_OK) {
            ag_console_printf("usb on: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        (void)ag_usbinput_init();
        ag_console_puts("usb host up\n");
        return 0;
    }

    if (ag_port_usb_status(&st) != AG_OK) {
        ag_console_puts("usb: no host in this build\n");
        return 1;
    }
    switch (st.state) {
    case AG_USB_OFF:
        ag_console_puts("host off\n");
        break;
    case AG_USB_IDLE:
        ag_console_puts("host up, no keyboard or mouse\n");
        break;
    case AG_USB_OPEN:
        /*
         * ARGON: what it is, not "keyboard" for anything that opened - and one
         * line per HID interface, with the endpoint's last transfer status.
         *
         * "keyboard 046d:c542, 249 reports" was the whole of it, and every word
         * was misleading at once: the device was a mouse, the count had been
         * frozen for ten minutes, and the endpoint had been halted since.
         */
        ag_console_printf("device %04x:%04x, %u reports total, %u loops, "
                          "quiet for %u ms, prodded %u times\n",
                          st.vid, st.pid, (unsigned)st.reports,
                          (unsigned)st.loops, (unsigned)st.silent_ms,
                          (unsigned)st.prods);
        for (uint32_t i = 0; i < st.pipes; i++) {
            const char *what = "hid";
            if (st.pipe[i].usage == AG_USB_USAGE_KEYBOARD) {
                what = "keyboard";
            } else if (st.pipe[i].usage == AG_USB_USAGE_MOUSE) {
                what = "mouse";
            }
            ag_console_printf("  %-8s interface %u ep 0x%02x: %s",
                              what, (unsigned)st.pipe[i].itf,
                              (unsigned)st.pipe[i].ep,
                              (st.pipe[i].last != NULL) ? st.pipe[i].last
                                                        : "?");
            if (st.pipe[i].errors != 0u) {
                ag_console_printf(", cleared %u time(s)",
                                  (unsigned)st.pipe[i].errors);
            }
            if (st.pipe[i].dead) {
                ag_console_puts(", NOT ANSWERING");
            }
            ag_console_puts("\n");
        }
        break;
    default:
        break;
    }
    usb_sound();
    return 0;
}
#endif /* AG_PORT_HAS_USB_HID */

static int cmd_io(int argc, char **argv)
{
    const ag_io_api_t *io = ag_loader_api()->io;
    if (io == NULL) {
        ag_console_puts("this build has no direct hardware access\n");
        return 1;
    }

    /*
     * A free-running clock on a pin.  It exists for one job that comes up on
     * every new board with a camera: an image sensor's SCCB (an I2C bus by
     * another name) stays mute until its master clock is running, so scanning
     * for it with `io i2c` first needs `io xclk` on the sensor's XCLK pin.  A
     * sensor that answers only once the clock is on is a sensor that is wired
     * and alive; one that stays silent with the clock on is a pinout or a
     * conflict, which on this module usually means the camera shares a line
     * with the octal PSRAM (GPIO 33..37) and cannot work with 8 MB fitted.
     */
    if (argc >= 3 && ag_path_icmp(argv[1], "xclk") == 0) {
        const int      pin = atoi(argv[2]);
        const uint32_t hz = (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 10)
                                       : 20000000u;
        if (io->pwm_config == NULL || io->pwm_set == NULL) {
            ag_console_puts("this build has no PWM\n");
            return 1;
        }
        /* Two bits of resolution: at 80 MHz that reaches 20 MHz, which is what
         * an OV sensor wants, and the duty is half of the four counts. */
        ag_err_t err = io->pwm_config(pin, hz, 2);
        if (err == AG_OK) {
            err = io->pwm_set(pin, 2);
        }
        if (err != AG_OK) {
            ag_console_printf("xclk: %s\n",
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_printf("xclk %u Hz on pin %d\n", (unsigned)hz, pin);
        return 0;
    }

    if (argc >= 3 && ag_path_icmp(argv[1], "i2c") == 0) {
        const int bus = atoi(argv[2]);
        ag_console_printf("scanning i2c%d...\n", bus);

        uint32_t found = 0;
        for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
            const ag_err_t err = io->i2c_probe(bus, addr);
            if (err == AG_OK) {
                ag_console_printf("  0x%02x answers\n", (unsigned)addr);
                found++;
            } else if (err != -AG_ENOENT) {
                /* Not "nothing at this address" but "no such bus" or "the bus
                 * is not working": say so once and stop, rather than printing
                 * a hundred and twelve identical lines. */
                ag_console_printf("  i2c%d: %s\n", bus,
                                  ag_loader_api()->sys->strerror(err));
                return 1;
            }
        }
        ag_console_printf("%u device(s)\n", (unsigned)found);
        return 0;
    }
    /*
     * Raw bytes on a SPI bus, in hexadecimal.
     *
     * During bring-up the chip on the wires has no driver yet, and the first
     * question anyone asks it is its identifier - a byte out, a byte back.
     * Writing a driver to find out whether the chip is there at all is the
     * wrong order of work; this is the same tool `io i2c` is, the bus before
     * anything that understands what is on it.
     *
     * It is also the only way to drive a device whose protocol is a shape
     * rather than a register.  The addressable LED soldered to a development
     * board wants pulses a few hundred nanoseconds long, which no shell can
     * bit-bang; as three bits of SPI per bit of its own it is nine bytes and
     * no timing problem at all.
     *
     * Both directions move at once, because that is what SPI is, so what came
     * back is printed.  All 0xff is a bus with nobody on it, and seeing that
     * should not cost a driver.
     */
    if (argc >= 4 && ag_path_icmp(argv[1], "spi") == 0) {
        const int bus = atoi(argv[2]);
        uint8_t   tx[64];
        uint8_t   rx[64];
        size_t    n = 0;
        int       first = 3;
        int       cs = -1;

        /*
         * ARGON: and with a chip select, if one is named - `io spi 2 cs41 ...`
         *
         * Without it this reaches only a device that answers with no select at
         * all, which in practice means nothing on a shared bus.  The question
         * that comes up on every new board is the opposite one: there are four
         * wires and a guess at which pin selects the card, and the cheapest
         * possible test is to assert that pin and see whether anything at all
         * comes back other than 0xff.
         *
         * 400 kHz, because the one device anybody probes this way is an SD
         * card and that is the speed a card's own initialisation runs at; a
         * panel at 80 MHz on the same bus is a different device with a clock
         * of its own, which is what the per-chip-select configuration is for.
         */
        if (argc >= 5 && (argv[3][0] == 'c' || argv[3][0] == 'C')
                && (argv[3][1] == 's' || argv[3][1] == 'S')) {
            cs = atoi(argv[3] + 2);
            first = 4;
            if (io->spi_config != NULL) {
                const ag_err_t cfg = io->spi_config(bus, cs, 400);

                if (cfg != AG_OK) {
                    ag_console_printf("spi%d cs %d: %s\n", bus, cs,
                                      ag_loader_api()->sys->strerror(cfg));
                    return 1;
                }
            }
        }

        for (int i = first; i < argc; i++) {
            if (n >= sizeof(tx)) {
                ag_console_printf("io spi: at most %u bytes\n",
                                  (unsigned)sizeof(tx));
                return 1;
            }
            tx[n++] = (uint8_t)strtoul(argv[i], NULL, 16);
        }

        const ag_err_t err = io->spi_xfer(bus, cs, tx, rx, n);
        if (err != AG_OK) {
            ag_console_printf("spi%d: %s\n", bus,
                              ag_loader_api()->sys->strerror(err));
            return 1;
        }
        ag_console_printf("spi%d: %u bytes, back:", bus, (unsigned)n);
        for (size_t k = 0; k < n; k++) {
            ag_console_printf(" %02x", (unsigned)rx[k]);
        }
        ag_console_puts("\n");
        return 0;
    }


    /*
     * Analogue input.  A separate word rather than a mode of `io <pin>`,
     * because what is asked for is a channel and not a pin: which pin a
     * channel measures is the chip's business, and the two numbers are the
     * same only by accident and only on some parts.  Without an argument it
     * reads every channel the chip has, which is what somebody looking for
     * where a sensor is actually wired wants.
     */
    if (argc >= 2 && ag_path_icmp(argv[1], "adc") == 0) {
        if (!AG_HAS(io, adc_read)) {
            ag_console_puts("this build has no analogue input "
                            "(CONFIG_ARGON_ENABLE_ADC)\n");
            return 1;
        }
        const int first = (argc >= 3) ? atoi(argv[2]) : 0;
        const int last = (argc >= 3) ? first : AG_PORT_ADC_CHANNELS - 1;

        for (int ch = first; ch <= last; ch++) {
            const int32_t raw = io->adc_read(ch);
            if (raw == -AG_ENOTSUP) {
                if (argc >= 3) {
                    ag_console_printf("adc %d: no pin on this chip\n", ch);
                }
                continue; /* in a sweep, a channel that goes nowhere is noise */
            }
            if (raw < 0) {
                ag_console_printf("adc %d: %s\n", ch,
                                  ag_loader_api()->sys->strerror((ag_err_t)raw));
                continue;
            }
            ag_console_printf("adc %d (pin %d): %d\n", ch,
                              AG_PORT_ADC_GPIO(ch), (int)raw);
        }
        return 0;
    }

    if (argc >= 2) {
        const int pin = atoi(argv[1]);

        if (argc >= 3) {
            ag_err_t err = AG_OK;
            if (ag_path_icmp(argv[2], "in") == 0) {
                err = io->gpio_config(pin, AG_GPIO_IN);
            } else if (ag_path_icmp(argv[2], "up") == 0) {
                err = io->gpio_config(pin, AG_GPIO_IN_PULLUP);
            } else if (ag_path_icmp(argv[2], "down") == 0) {
                err = io->gpio_config(pin, AG_GPIO_IN_PULLDOWN);
            } else if (ag_path_icmp(argv[2], "out") == 0) {
                err = io->gpio_config(pin, AG_GPIO_OUT);
            } else if (ag_path_icmp(argv[2], "0") == 0 ||
                       ag_path_icmp(argv[2], "1") == 0) {
                io->gpio_write(pin, argv[2][0] - '0');
            } else {
                ag_console_puts("usage: io <pin> [in|up|down|out|0|1]\n");
                return 1;
            }
            if (err != AG_OK) {
                ag_console_printf("pin %d: %s\n", pin,
                                  ag_loader_api()->sys->strerror(err));
                return 1;
            }
        }

        ag_console_puts(" pin  state    owner  what         level\n");
        io_show_pin(pin);
        return 0;
    }

    ag_console_puts(" pin  state    owner  what         level\n");

    uint32_t   shown = 0;
    const int  pins = ag_io_pin_count();
    for (int pin = 0; pin < pins; pin++) {
        ag_pin_info_t info;
        if (ag_io_pin_info(pin, &info) != AG_OK ||
            info.state == AG_PIN_FREE) {
            continue;
        }
        io_show_pin(pin);
        shown++;
    }

    /* The free ones are not listed - there are forty of them and they all say
     * the same thing - but the count is what tells you there is room. */
    ag_console_printf("%u of %d pins free\n", (unsigned)(pins - shown), pins);

    /*
     * And what was refused.  A dropped write leaves no other trace anywhere in
     * the system: the API returns nothing, the pin does not move, and whatever
     * was being driven simply misbehaves.  This line is where that becomes
     * visible.
     */
    int      bad_pin = -1;
    ag_pid_t bad_pid = 0;
    const uint32_t refused = ag_io_refused(&bad_pin, &bad_pid);
    if (refused != 0) {
        ag_console_printf("%u write%s refused - last pin %d by pid %u "
                          "(not its claim)\n",
                          (unsigned)refused, (refused == 1u) ? "" : "s",
                          bad_pin, (unsigned)bad_pid);
    }
    return 0;
}

/*
 * The file manager lives in the kernel image (same sources as apps/fm) but runs
 * as a real process in the current session slot so Alt+N leaves it alive.
 */
int ag_fm_main(int argc, char **argv);

static int cmd_fm(int argc, char **argv)
{
    if (home_instead("fm")) {
        return 0;
    }
    if (ag_session_is_system()) {
        ag_console_puts("fm: use a user slot (Alt+1..4)\n");
        return 1;
    }

    const int target_slot = ag_session_focused();

    /* Already have FM in this slot — just focus it. */
    {
        ag_session_slot_t slots[AG_SESSION_SLOTS];
        ag_session_info(slots);
        if (slots[target_slot].pid != AG_PID_KERNEL &&
            ag_path_icmp(slots[target_slot].name, "FM") == 0) {
            (void)ag_session_focus(target_slot);
            return 0;
        }
    }

    ag_pid_t       pid = 0;
    /*
     * Panels need ~100 KB + viewer/copy headroom — not the 1 MB default heap.
     * Stack 8 KB is enough for FM; smaller stacks still prefer scarce SRAM.
     */
    const ag_err_t err = ag_proc_spawn_builtin(
        "FM", ag_fm_main, argc, argv,
        (uint32_t)AG_SPAWN_BACKGROUND | (uint32_t)AG_SPAWN_NO_SESSION,
        /*
         * The default arena rather than a quarter of a megabyte.  A fixed
         * request is a refusal to start on any machine that does not have it,
         * and this board has 93 KB free in total: `fm` answered "asked for a
         * 256 KB arena; there is none".  The panels now take what they are
         * given and show fewer names when that is less.
         */
        8u * 1024u, 0u, &pid);
    if (err != AG_OK) {
        ag_console_printf("fm: could not start (%d)\n", (int)err);
        return 1;
    }

    if (ag_session_bind_to(pid, "FM", target_slot) != AG_OK) {
        (void)ag_session_bind(pid, "FM");
    }

    const int slot = ag_session_slot_of(pid);
    /* Journal only — printing here races the FM screen and paints over it. */
    ag_log(AG_LOG_INFO, "shell", "fm pid %u in slot %d", (unsigned)pid,
           slot >= 0 ? ag_session_display_number(slot) : -1);

    if (slot >= 0 && ag_session_focused() == target_slot) {
        (void)ag_session_focus(slot);
    }
    return 0;
}

static ag_pid_t resolve_slot_or_pid(const char *arg)
{
    const int n = atoi(arg);
    if (n >= 1 && n <= AG_SESSION_SLOTS) {
        ag_session_slot_t slots[AG_SESSION_SLOTS];
        ag_session_info(slots);
        return slots[n - 1].pid;
    }
    return (ag_pid_t)n;
}

static int cmd_prio(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        ag_console_puts("usage: prio <slot|pid> [low|normal|high]\n");
        return 1;
    }

    const ag_pid_t pid = resolve_slot_or_pid(argv[1]);
    if (pid == AG_PID_KERNEL) {
        ag_console_puts("no process in that slot\n");
        return 1;
    }

    if (argc == 2) {
        ag_proc_prio_t cur;
        if (ag_proc_get_priority(pid, &cur) != AG_OK) {
            ag_console_printf("pid %u not found\n", (unsigned)pid);
            return 1;
        }
        ag_console_printf("pid %u priority %s\n", (unsigned)pid,
                          ag_proc_prio_name(cur));
        return 0;
    }

    ag_proc_prio_t want = AG_PRIO_NORMAL;
    if (ag_path_icmp(argv[2], "low") == 0) {
        want = AG_PRIO_LOW;
    } else if (ag_path_icmp(argv[2], "normal") == 0) {
        want = AG_PRIO_NORMAL;
    } else if (ag_path_icmp(argv[2], "high") == 0) {
        want = AG_PRIO_HIGH;
    } else {
        ag_console_puts("priority must be low, normal, or high\n");
        return 1;
    }

    const ag_err_t err = ag_proc_set_priority(pid, want);
    if (err != AG_OK) {
        ag_console_printf("could not set priority: %d\n", (int)err);
        return 1;
    }
    ag_console_printf("pid %u priority %s\n", (unsigned)pid,
                      ag_proc_prio_name(want));
    return 0;
}

static int cmd_edit(int argc, char **argv)
{
    return ag_edit_main(argc, argv);
}

static int cmd_gfxdump(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("usage: gfxdump [/live] <file.ppm>\n");
        return 1;
    }
    if (!ag_display_ready()) {
        ag_console_puts("no display\n");
        return 1;
    }

    int argi = 1;
    bool live = false;
    if (ag_path_icmp(argv[1], "/live") == 0) {
        live = true;
        argi++;
    }
    if (argi >= argc) {
        ag_console_puts("usage: gfxdump [/live] <file.ppm>\n");
        return 1;
    }

    /* /live: paint the text console onto the soft fb, then dump that buffer. */
    if (live && !ag_display_acquired() && ag_console_ready()) {
        ag_console_lock();
        ag_screen_mark_all_dirty(ag_console_screen());
        ag_display_render_console(ag_console_screen());
        ag_console_unlock();
    }

    const ag_err_t err = ag_display_dump_ppm(argv[argi], ag_shell_cwd(), live);
    if (err != AG_OK) {
        ag_console_printf("gfxdump: %d\n", (int)err);
        return 1;
    }
    ag_console_printf("wrote %s\n", argv[argi]);
    return 0;
}

static int cmd_kill(int argc, char **argv)
{
    if (argc != 2) {
        ag_console_puts("usage: kill <pid>\n");
        return 1;
    }

    /*
     * `kill n2.7` stops it on the other node.  The same spelling `ps` prints,
     * which is the whole point of printing it that way: what an operator reads
     * off the screen has to be what they can type back.
     */
    char     node[AG_NODE_NAME_MAX];
    ag_pid_t parsed = 0;
    if (ag_nodeps_split(argv[1], node, sizeof(node), &parsed)) {
        const char *peer = ag_node_peer_name();
        if (peer == NULL || strcmp(peer, node) != 0) {
            ag_console_printf("no node called %s is here\n", node);
            return 1;
        }
        const ag_err_t rerr = ag_nodeps_kill(parsed, 5000u);
        if (rerr != AG_OK) {
            ag_console_printf("%s.%u: %d\n", node, (unsigned)parsed,
                              (int)rerr);
            return 1;
        }
        ag_console_printf("%s.%u stopped\n", node, (unsigned)parsed);
        return 0;
    }

    const ag_pid_t pid = (ag_pid_t)atoi(argv[1]);
    if (pid <= 0) {
        ag_console_puts("pid must be a number above zero\n");
        return 1;
    }

    const ag_err_t err = ag_proc_kill(pid, "killed from the shell");
    switch (-err) {
    case AG_OK:
        ag_console_printf("pid %u stopped\n", (unsigned)pid);
        return 0;
    case AG_ENOENT:
        ag_console_printf("no process with pid %u\n", (unsigned)pid);
        return 1;
    case AG_EBUSY:
        /* The journal has the detail; the prompt gets the decision. */
        ag_console_puts("it is inside the system and cannot be stopped "
                        "safely; see log\n");
        return 1;
    default:
        ag_console_printf("could not stop pid %u: %d\n", (unsigned)pid,
                          (int)err);
        return 1;
    }
}

static int cmd_slots(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    ag_session_slot_t slots[AG_SESSION_SLOTS];
    ag_session_info(slots);
    const int focused = ag_session_focused();

    ag_console_puts("  slot  pid   prio     name      directory\n");
    ag_console_printf("  sys%s  -     -        system\n",
                      focused == AG_SESSION_SYSTEM ? "*" : " ");
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        const int shown = ag_session_display_number(i);
        if (slots[i].pid == AG_PID_KERNEL) {
            /*
             * And where that shell is standing.  Two prompts are only
             * worth having if they can be in two places, so the
             * listing that names them says which place each is in -
             * the one thing about a second prompt that cannot be seen
             * from the screen of the first.
             */
            char        dos[AG_PATH_MAX];
            const char *at = ag_session_cwd(i);
            if (at != NULL) {
                ag_shell_dos_path(at, dos, sizeof(dos));
                at = dos;
            }
            ag_console_printf("  %d%s   -     -        shell     %s\n", shown,
                              focused == i ? "*" : " ",
                              (at != NULL) ? at : "/");
        } else {
            ag_proc_prio_t pr = AG_PRIO_NORMAL;
            (void)ag_proc_get_priority(slots[i].pid, &pr);
            ag_console_printf("  %d%s   %-4u  %-7s  %s\n", shown,
                              focused == i ? "*" : " ",
                              (unsigned)slots[i].pid, ag_proc_prio_name(pr),
                              slots[i].name[0] ? slots[i].name : "?");
        }
    }
    return 0;
}

static int cmd_fg(int argc, char **argv)
{
    if (argc != 2) {
        ag_console_printf("usage: fg <slot|pid>   (slot is 1..4)\n");
        return 1;
    }

    if (ag_path_icmp(argv[1], "sys") == 0) {
        ag_console_puts("fg: system shell is Ctrl+\\ only\n");
        return 1;
    }

    const int n = atoi(argv[1]);

    /* 1..4 → display slot number */
    if (n >= 1 && n <= AG_SESSION_SLOTS) {
        (void)ag_session_focus(n - 1);
        return 0;
    }

    const ag_pid_t pid = (ag_pid_t)n;
    const int      slot = ag_session_slot_of(pid);
    if (slot < 0) {
        ag_console_printf("no process with pid %u\n", (unsigned)pid);
        return 1;
    }
    (void)ag_session_focus(slot);
    return 0;
}

/*
 * A tone, for finding out whether this machine can make a sound at all.
 *
 * /dev/pcm0 exists only where the port has an output (argon/port/audio.h), so
 * on a board with nothing wired up this says so, rather than playing into a
 * sink that discards it - which is the whole question being asked.
 */

/*
 * A sine without a table and without floating point.
 *
 * Phase runs 0..65535 over one turn and the curve is the parabola 4x(1-|x|),
 * which follows a sine to within about four percent.  That is a distortion
 * floor near -25 dB, and what it feeds is an eight-bit converter whose own
 * floor is -48 dB and a speaker the size of a coin.
 */
static int16_t beep_sine(uint16_t phase)
{
    const int32_t t = (int32_t)phase - 32768;
    const int32_t a = (t < 0) ? -t : t;
    const int32_t y = (t * (32768 - a)) >> 13;
    return (int16_t)(y > 32767 ? 32767 : y);
}

static int cmd_beep(int argc, char **argv)
{
    unsigned hz = 880u;
    unsigned ms = 300u;

    if (argc > 1) {
        hz = (unsigned)strtoul(argv[1], NULL, 10);
    }
    if (argc > 2) {
        ms = (unsigned)strtoul(argv[2], NULL, 10);
    }
    if (hz < 30u || hz > 8000u || ms == 0u || ms > 10000u) {
        ag_console_printf("usage: beep [hz 30..8000] [ms 1..10000]\n");
        return 1;
    }

    ag_device_t *dev = ag_dev_find("pcm0");
    if (dev == NULL) {
        ag_console_printf(
            "no sound output on this machine (/dev/pcm0 is absent)\n");
        return 1;
    }

    ag_err_t err = ag_dev_open(dev, AG_O_WRONLY);
    if (err != AG_OK) {
        ag_console_printf("pcm0: %d\n", (int)err);
        return 1;
    }

    const uint32_t rate = 22050u;
    ag_audio_fmt_t fmt = {rate, 1u, 16u};
    err = ag_dev_ioctl(dev, AG_IOC_AUDIO_SETFMT, &fmt, sizeof(fmt));
    if (err != AG_OK) {
        (void)ag_dev_close(dev);
        ag_console_printf("pcm0 setfmt: %d\n", (int)err);
        return 1;
    }

    const uint32_t total = (rate * ms) / 1000u;
    /* Phase advances by a whole turn every rate/hz samples, and a turn is
     * 65536, so this is the step per sample. */
    const uint16_t step = (uint16_t)(((uint64_t)hz << 16) / rate);
    /* Five milliseconds of fade at each end, or a tenth of the tone if it is
     * shorter than that: without it the start and the stop are clicks of
     * their own and the tone is not what is being heard. */
    uint32_t ramp = rate / 200u;
    if (ramp > total / 10u) {
        ramp = total / 10u;
    }

    int16_t  buf[128];
    uint16_t phase = 0;
    uint32_t sent = 0;

    while (sent < total) {
        uint32_t n = total - sent;
        if (n > (uint32_t)(sizeof(buf) / sizeof(buf[0]))) {
            n = (uint32_t)(sizeof(buf) / sizeof(buf[0]));
        }
        for (uint32_t i = 0; i < n; i++) {
            const int32_t  v = beep_sine(phase);
            const uint32_t at = sent + i;
            int32_t        gain = 192; /* of 256: room under the rails */

            phase = (uint16_t)(phase + step);
            if (ramp != 0u) {
                if (at < ramp) {
                    gain = (int32_t)((192u * at) / ramp);
                } else if (at + ramp > total) {
                    gain = (int32_t)((192u * (total - at)) / ramp);
                }
            }
            buf[i] = (int16_t)((v * gain) >> 8);
        }
        /*
         * A sink may take less than it is offered - that is how it says "wait"
         * without stopping the machine that asked - so what was accepted is
         * what counts.  This used to advance by the whole buffer whatever came
         * back, which silently shortened the tone, and treated a zero as an
         * error, which ended it.  Both showed up the day /dev/pcm0 stopped
         * blocking.
         */
        uint32_t at = 0;
        while (at < n) {
            const int32_t wrote = ag_dev_write(
                dev, buf + at, (size_t)(n - at) * sizeof(int16_t), 0);
            if (wrote < 0) {
                ag_console_printf("pcm0 write: %d\n", (int)wrote);
                sent = total;
                break;
            }
            if (wrote == 0) {
                ag_port_task_delay(ag_port_ms_to_ticks(5));
                continue;
            }
            at += (uint32_t)wrote / sizeof(int16_t);
        }
        sent += n;
    }

    (void)ag_dev_close(dev);
    ag_console_printf("%u Hz for %u ms on /dev/pcm0\n", hz, ms);
    return 0;
}

/*
 * Raw serial bridge: hand UART0 (the console) straight to another UART, byte
 * for byte, until the board is reset.  The board becomes a transparent USB-UART
 * for a chip wired to that other port - esptool (or anything) on the PC then
 * talks to that chip through the board.
 *
 * The console dies the instant this starts: UART0 stops being a console and
 * becomes a wire, so nothing the system prints can corrupt the stream.  That is
 * the whole point, and it is why the only way out is a reset.  It is entered
 * deliberately, and it never returns.
 *
 * esptool's DTR/RTS auto-reset toggles THIS board (that is how the CYD itself is
 * flashed), not the far chip - so on the PC use `--before no_reset --after
 * no_reset` and put the far chip into download mode yourself.
 */
static int cmd_uartbridge(int argc, char **argv)
{
    if (argc < 2) {
        ag_console_puts("usage: uartbridge <port> [baud]\n");
        ag_console_puts("  bridges UART0 (the console) <-> uart<port>, raw, "
                        "until reset\n");
        ag_console_puts("  the console goes silent while it runs - that is "
                        "expected\n");
        return 1;
    }

    const int      port = atoi(argv[1]);
    const uint32_t baud =
        (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 10) : 115200u;

    if (port <= 0 || port >= AG_PORT_UART_PORTS ||
        port == AG_PORT_UART_CONSOLE) {
        ag_console_printf("uartbridge: <port> must be another UART, not %d "
                          "(the console)\n", AG_PORT_UART_CONSOLE);
        return 1;
    }
    if (baud == 0) {
        ag_console_puts("uartbridge: baud must be non-zero\n");
        return 1;
    }

    const ag_board_uart_t *cfg = &ag_board()->uart[port];
    if (cfg->tx < 0 && cfg->rx < 0) {
        ag_console_printf("uartbridge: uart%d has no pins; set [uart%d] tx/rx "
                          "in C:\\BOARD.CFG\n", port, port);
        return 1;
    }

    const ag_port_uart_cfg_t ucfg = {
        .baud = baud, .data_bits = 8, .parity = 0, .stop_bits = 1,
    };
    ag_err_t err = ag_port_uart_open(port, &ucfg, 8192, 2048);
    if (err != AG_OK) {
        ag_console_printf("uartbridge: uart%d would not open (%d)\n", port,
                          (int)err);
        return 1;
    }
    (void)ag_port_uart_pins(port, cfg->tx, cfg->rx);

    ag_console_printf("bridge: UART0 <-> uart%d at %u baud. The console is a "
                      "wire now; reset to exit.\n", port, (unsigned)baud);
    ag_console_printf("PC: esptool --port <this COM> --baud %u --before "
                      "no_reset --after no_reset ...\n", (unsigned)baud);
    ag_console_sync();

    /* UART0 stops being a console and becomes a plain port we drive directly.
     * The driver stays installed, so reads and writes on it keep working. */
    ag_uart_console_detach(AG_PORT_UART_CONSOLE);
    (void)ag_port_uart_flush(AG_PORT_UART_CONSOLE);
    if (baud != 115200u) {
        (void)ag_port_uart_config(AG_PORT_UART_CONSOLE, &ucfg);
    }

    /*
     * Copy both ways, forever.  The short read timeouts block (and so yield the
     * CPU), which keeps the watchdog fed and the rest of the system running;
     * 256 bytes is far more than a 2 ms window holds at these rates, so nothing
     * is dropped for want of buffer here.
     */
    static uint8_t from_pc[256] AG_KERNEL_STATIC;
    static uint8_t from_chip[256] AG_KERNEL_STATIC;
    for (;;) {
        const int32_t n =
            ag_port_uart_read(AG_PORT_UART_CONSOLE, from_pc, sizeof(from_pc), 2);
        if (n > 0) {
            (void)ag_port_uart_write(port, from_pc, (size_t)n);
        }
        const int32_t m =
            ag_port_uart_read(port, from_chip, sizeof(from_chip), 2);
        if (m > 0) {
            (void)ag_port_uart_write(AG_PORT_UART_CONSOLE, from_chip, (size_t)m);
        }
    }
    /* not reached */
}

/*
 * The data guards, and the hardware watch on the next one.
 *
 * Every loaded application has sixteen bytes of pattern past its data and the
 * supervisor checks them on its tick; that part is not optional and has no
 * switch.  `guard watch` arms a CPU watchpoint on the guard of the next
 * application to start, so that the write is caught at the instruction rather
 * than noticed a tick later - at the price of the board, because a watchpoint
 * hit is a debug exception and that path reboots.  Off by default, said
 * plainly when armed.
 */
static int cmd_guard(int argc, char **argv)
{
    if (argc >= 2 && ag_path_icmp(argv[1], "watch") == 0) {
        const bool on = (argc < 3) || ag_path_icmp(argv[2], "off") != 0;
        ag_proc_guard_watch(on);
        ag_console_printf(on ? "the next application to start gets a hardware watch on "
                       "its data guard.\n"
                       "a write past it will stop the board and print the "
                       "instruction that did it.\n"
                     : "hardware watch off; the guards are still checked every "
                       "tick.\n");
        return 0;
    }
    if (argc >= 2) {
        ag_console_printf("usage: guard [watch [off]]\n");
        return 1;
    }

    ag_console_printf("data guards: %u bytes past every application's data, checked "
              "on the supervisor tick\n", (unsigned)AG_APP_GUARD_BYTES);
    ag_console_printf("hardware watch: %s\n",
              ag_proc_guard_watching() ? "armed for the next application"
                                       : "off ('guard watch' arms it)");
    return 0;
}

static const ag_command_t k_commands[] = {
    {"help", "", "list these commands", cmd_help},
    {"ver", "", "version and hardware", cmd_ver},
    {"battery", "", "the battery: volts, charge, charging", cmd_battery},
    {"mem", "[/t|/p|/x|/i|compact]", "memory usage; /t: every task and its stack; /p: [memory] placement; /x: extended memory block by block; /i: what cuts internal memory up; compact: buffers that can move, moved", cmd_mem},
    {"cpu", "[secs]", "who spends the processor, per core", cmd_cpu},
    {"flash", "[strict [on|off]]", "flash traffic while sound plays", cmd_flash},
    {"tick", "", "what the system tick itself costs", cmd_tick},
    {"guard", "[watch [off]]", "application data guards", cmd_guard},
    {"boot", "[recovery|normal]", "boot report; set/clear recovery marker",
     cmd_boot},
    {"log", "[-n N|clear]", "system journal", cmd_log},
#if AG_PORT_HAS_BT || AG_PORT_HAS_USB_HID
    {"ptr", "", "where the pointer is, and how much it has said", cmd_ptr},
    {"mouse", "[speed N]", "pointer speed in per cent, kept in SYSTEM.CFG", cmd_mouse},
#endif
    {"uptime", "", "time since reset", cmd_uptime},
    {"date", "[set D T | sync [srv]]", "show the clock, or set it", cmd_date},
    {"prompt", "<slot>", "give a slot a shell of its own", cmd_prompt},
    {"cls", "", "clear the screen", cmd_cls},
    {"echo", "<text>", "print text", cmd_echo},
    {"color", "<fg> <bg>", "set text colours", cmd_color},
    {"chcp", "[437|866|1251]", "screen code page", cmd_chcp},
    {"mode", "[con cols=N lines=N]", "text screen size", cmd_mode},
    {"fm", "[left] [right]", "file manager, two panels", cmd_fm},
    {"edit", "[file]", "create or edit a text file", cmd_edit},
    {"gfxdump", "[/live] <file.ppm>", "save framebuffer as PPM", cmd_gfxdump},
    {"dev", "[name | default [class [name|auto]]]",
     "list devices, describe one, or choose a class's default", cmd_dev},
    {"drv", "[load|unload|install|uninstall|probe]",
     "modules: list, load, install to C:, unload, I2C probe", cmd_drv},
    {"io", "[pin [mode]] | i2c <bus> | spi <bus> <hex...> | xclk <pin> [hz] | adc [ch]",
     "pins and buses", cmd_io},
    {"uartbridge", "<port> [baud]",
     "console <-> another UART, raw, until reset (flash a wired chip from the PC)",
     cmd_uartbridge},
    {"beep", "[hz] [ms]", "a tone on /dev/pcm0", cmd_beep},
    {"power", "[full|eco|doze|screen on|off|auto on|off]",
     "the clock, the screen, and what applications make of it", ag_cmd_power},
#if ARGON_SHELL_HAS_WIFI
    {"wifi", "[on|off|scan|connect <#n|ssid> [pass]|ap <ssid> [pass]|power <dBm>|forget]",
     "the radio", cmd_wifi},
#endif
#if AG_PORT_HAS_ESPNOW
    {"espnow", "[on|off|peer <mac> [ch]|send <mac|bcast> <text>|listen]",
     "board-to-board, no access point", cmd_espnow},
#endif
#if AG_PORT_HAS_SDR
    {"sdr", "[channel] [shots] [80|40|16]", "the spectrum the receiver hears, as numbers",
     ag_cmd_sdr},
#endif
#if AG_PORT_HAS_WIFIMON
    {"mon", "[on|off|watch|hop|channel <n>|tx <hex>|deauth <bssid>|beacon]",
     "watch the air and inject frames", cmd_mon},
#endif
    /* The wire to another node of this system.  Not gated on networking:
     * a link is not a network, and a board with no radio and no stack still
     * has a neighbour if one is wired to it. */
    {"link", "[use <dev>|none | run | get | mount [N:] | ping [n]]",
     "the wire to another node of this system", ag_cmd_link},
#if AG_HAS_NET
    {"net", "[wait|resolve <name>|sockets]",
     "address, waiting, names into addresses, and what the stack holds",
     ag_cmd_net},
    {"wget", "<url> [file]", "fetch a file over http or ftp",
     ag_cmd_wget},
    {"ftp", "<host> [user] [pass]", "file transfer session", ag_cmd_ftp},
#if defined(CONFIG_ARGON_NET_MQTT) && CONFIG_ARGON_NET_MQTT
    {"mqtt", "pub|sub <host> <topic> [msg] [/tls]", "MQTT publish/subscribe",
     ag_cmd_mqtt},
#endif
#if defined(CONFIG_ARGON_NET_MODBUS) && CONFIG_ARGON_NET_MODBUS
    {"modbus", "read|write <host>… | rtu <uart> <baud> …", "Modbus master (TCP+RTU)",
     ag_cmd_modbus},
#endif
#if defined(CONFIG_ARGON_NET_OTA) && CONFIG_ARGON_NET_OTA
    {"ota", "[<url> [/reboot]]", "update firmware over the network", ag_cmd_ota},
#endif
#if defined(CONFIG_ARGON_CAN) && CONFIG_ARGON_CAN
    {"can", "send|recv <tx> <rx> <kbps> …", "CAN (TWAI) bus", ag_cmd_can},
#endif
#if defined(CONFIG_ARGON_ONEWIRE) && CONFIG_ARGON_ONEWIRE
    {"onewire", "temp|rom <gpio>", "1-Wire / DS18B20", ag_cmd_onewire},
#endif
#if defined(CONFIG_ARGON_RMT) && CONFIG_ARGON_RMT
    {"rmt", "ws2812 <gpio> <RRGGBB>…", "WS2812 LEDs via RMT", ag_cmd_rmt},
#endif
#if defined(CONFIG_ARGON_MCPWM) && CONFIG_ARGON_MCPWM
    {"mcpwm", "start <a> <b> <hz> <duty%> [dead_ns] | stop", "complementary PWM",
     ag_cmd_mcpwm},
#endif
    /* httpd is a loadable app now (HTTPD.AXE), not a built-in - run it by name. */
#if defined(CONFIG_ARGON_NET_TELNET) && CONFIG_ARGON_NET_TELNET
    {"telnet", "[on [port]|off]", "the console over TCP :23", cmd_telnet},
#endif
#if defined(CONFIG_ARGON_NET_SSH) && CONFIG_ARGON_NET_SSH
    {"ssh", "[on [port]|off|user <name> [pass]]",
     "encrypted console on TCP :22", cmd_ssh},
#endif
#endif
#if AG_PORT_HAS_USB_HID
    {"usb", "[on|off|volume <dB>]", "usb keyboard, mouse, sound card", cmd_usb},
#endif
#if AG_PORT_HAS_BT
    {"bt", "[on|off|scan|open <#|addr>|close|forget]", "bluetooth input", cmd_bt},
#endif
#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN
#if AG_PORT_HAS_BLE_CENTRAL
    {"midi", "[scan|connect <#|addr>|forget|listen|note <n>]",
     "musical keyboards", ag_cmd_midi},
#else
    {"midi", "[listen|note <n>]", "musical keyboards", ag_cmd_midi},
#endif
#endif
#if AG_PORT_HAS_BLE_CENTRAL || AG_PORT_HAS_BLE_PERIPH
    {"ble", "[scan|connect|services|read|write|disconnect|adv <name>]",
     "scan, talk to, or be a BLE device", cmd_ble},
#endif
    {"ps", "", "list running applications", cmd_ps},
    {"prio", "<slot|pid> [low|normal|high]", "show or set process priority",
     cmd_prio},
    {"slots", "", "list session slots (* = focused)", cmd_slots},
    {"kill", "<pid|node.pid>", "stop an application, here or on the other node", cmd_kill},
    {"migrate", "<pid>", "move a running program to the other node", cmd_migrate},
    {"home", "[<program> [arguments]|off]",
     "the program the board shows by itself: go, install, take away",
     ag_home_command},
    {"fg", "<slot|pid>", "focus a session slot (or pid's slot)", cmd_fg},
    {"dir", "[path]", "list a directory", ag_cmd_dir},
    {"cd", "[path]", "change directory", ag_cmd_cd},
    {"type", "<file>", "print a file", ag_cmd_type},
    {"copy", "<src> <dst>", "copy a file", ag_cmd_copy},
    {"del", "<pattern>", "delete files", ag_cmd_del},
    {"md", "<path>", "make a directory", ag_cmd_mkdir},
    {"rd", "<path>", "remove a directory", ag_cmd_rmdir},
    {"ren", "<old> <new>", "rename a file", ag_cmd_rename},
    {"mount", "[a:]", "list drives, or mount the card again", ag_cmd_mount},
    {"eject", "", "release the card so it can be taken out", ag_cmd_eject},
    {"format", "<drive> [/y]", "make a fresh filesystem", ag_cmd_format},
    {"hexdump", "<file>", "dump a file as bytes", ag_cmd_hexdump},
    {"recv", "<file>", "receive a file as hex", ag_cmd_recv},
    {"unzip", "<zip> [dest]", "list or extract a zip archive", ag_cmd_unzip},
    {"run", "[/b] <file> [args]", "run an application or .bat script", cmd_run},
    {"call", "<script.bat>", "run a shell command script", cmd_call},
    {"errorlevel", "", "exit code of the last command", cmd_errorlevel},
    {"reboot", "[/download]", "restart the board (/download: as the ROM loader)",
     cmd_reboot},
    {NULL, NULL, NULL, NULL},
};

static int cmd_help(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    ag_console_puts("ArgonOS built-in commands:\n\n");
    for (int i = 0; k_commands[i].name != NULL; i++) {
        ag_console_printf("  %-11s %-12s %s\n", k_commands[i].name,
                          k_commands[i].usage, k_commands[i].help);
    }
    ag_console_puts(
        "\nLine editing: arrows, Home, End, Ctrl+A/E/U/K/W; history with up "
        "and down.\n"
        "Output can be sent to a file:  dir > files.txt   or   ver >> log.txt\n");
    return 0;
}

/* ---------------------------------------------------------------------- */

const char *ag_shell_cwd(void) { return s_cwd; }

bool ag_shell_interrupted(void) { return ag_supervisor_interrupted(); }

void ag_shell_clear_interrupted(void) { ag_supervisor_clear_interrupt(); }

/* Output redirection: the sink the console writes through for "dir > file". */
static int32_t file_sink(void *ctx, const char *data, size_t len)
{
    const ag_handle_t h = (ag_handle_t)(intptr_t)ctx;
    return ag_vfs_write(h, data, len);
}

/*
 * Finds "> file" or ">> file" at the end of the argument list, opens the
 * target and shortens argc so the command never sees it.  Returns the new
 * argc, or a negative error.
 */
static int take_redirection(int argc, char **argv, ag_handle_t *out)
{
    *out = AG_INVALID_HANDLE;

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '>') {
            continue;
        }

        const bool  append = argv[i][1] == '>';
        const char *target = argv[i] + (append ? 2 : 1);

        if (*target == '\0') {
            if (i + 1 >= argc) {
                ag_console_puts("syntax error: expected a file after >\n");
                return -AG_EINVAL;
            }
            target = argv[i + 1];
        }

        const uint32_t flags = AG_O_WRONLY | AG_O_CREATE |
                               (append ? AG_O_APPEND : AG_O_TRUNC);
        const ag_handle_t h = ag_vfs_open(target, s_cwd, flags);
        if (h < 0) {
            ag_console_printf("cannot write %s\n", target);
            return h;
        }

        *out = h;
        return i; /* everything from here on was redirection */
    }
    return argc;
}

int ag_shell_execute(const char *line)
{
    char  work[AG_LINE_MAX];
    char *argv[AG_ARGV_MAX];

    if (line == NULL) {
        return 0;
    }
    strncpy(work, line, sizeof(work) - 1);
    work[sizeof(work) - 1] = '\0';

    int argc = ag_cmdline_split(work, argv, AG_ARGV_MAX);
    if (argc == 0) {
        return 0;
    }
    /*
     * A line that fills every slot has probably lost its tail, and a lost
     * tail is invisible: the command runs, and the options that were dropped
     * simply look as though they do nothing.  Say so.
     */
    if (argc == AG_ARGV_MAX) {
        ag_console_printf("warning: command line cut at %d words; the rest "
                          "was dropped\n", AG_ARGV_MAX);
    }

    ag_handle_t redirect = AG_INVALID_HANDLE;
    const int   trimmed = take_redirection(argc, argv, &redirect);
    if (trimmed < 0) {
        return 1;
    }
    argc = trimmed;

    int status = 127;
    bool found = false;

    /* This command's own answer to "was I interrupted", not the last one's. */
    ag_supervisor_clear_interrupt();

    /*
     * While a command runs, show journal lines on the console (module load,
     * probe, etc.).  Echo stays off at the live prompt so async noise does
     * not fight the edit line.
     */
    ag_log_set_echo(true);

    if (redirect >= 0) {
        ag_console_redirect(file_sink, (void *)(intptr_t)redirect);
    }

    /*
     * A bare drive specification changes drive, the way it did in DOS.  Unlike
     * DOS we do not remember a separate directory per drive: "A:" goes to the
     * root of A, which is what someone typing it after a reboot expects.
     */
    if (argv[0][0] != '\0' && argv[0][1] == ':' && argv[0][2] == '\0') {
        char verb[3] = "cd";
        char *cd_argv[2] = {verb, argv[0]};
        status = ag_cmd_cd(2, cd_argv);
        found = true;
    }

    for (int i = 0; !found && k_commands[i].name != NULL; i++) {
        if (ag_path_icmp(argv[0], k_commands[i].name) == 0) {
            status = k_commands[i].fn(argc, argv);
            found = true;
        }
    }

    char resolved[AG_PATH_MAX];
    if (!found) {
        const ag_err_t rerr =
            ag_shell_resolve_cmd(argv[0], s_cwd, shell_path_env(), resolved,
                                 sizeof(resolved));
        if (rerr == AG_OK) {
            argv[0] = resolved;
            status = launch_resolved(resolved, argc, argv, false, false);
            found = true;
        }
    }

    if (!found && ag_shell_open_associated(argv[0])) {
        status = 0;
        found = true;
    }

    if (redirect >= 0) {
        ag_console_redirect(NULL, NULL);
        ag_vfs_close(redirect);
    }

    /*
     * The Ctrl+C that stopped the command is still in the queue, along with
     * anything else typed while it was scrolling.  Those keys were aimed at the
     * command, not at the next prompt - a terminal drops them for the same
     * reason, and leaving them would mean the prompt comes back with a line
     * somebody typed at something else.
     */
    if (ag_supervisor_interrupted()) {
        ag_console_flush_input();
    }

    if (!found) {
        /* The message every DOS user knows. */
        ag_console_printf("Bad command or file name: %s\n", argv[0]);
    }

    ag_log_set_echo(false);
    return status;
}

bool ag_shell_open_associated(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return false;
    }

    char abs[AG_PATH_MAX];
    if (ag_path_resolve(path, s_cwd, abs, sizeof(abs)) != AG_OK) {
        return false;
    }

    const ag_cfg_t *cfg = ag_sysconfig();
    const char *handler = ag_shell_assoc_lookup(cfg, abs);
    if (handler == NULL || handler[0] == '\0') {
        return false;
    }

    if (ag_path_icmp(handler, "edit") == 0) {
        char *eargv[2] = {(char *)"edit", abs};
        (void)ag_edit_main(2, eargv);
        return true;
    }

    char prog[AG_PATH_MAX];
    if (ag_shell_resolve_cmd(handler, s_cwd, shell_path_env(), prog,
                             sizeof(prog)) != AG_OK) {
        ag_console_printf("assoc: cannot find handler '%s'\n", handler);
        return true; /* association existed; failed to run it */
    }

    char *pargv[2] = {prog, abs};
    (void)spawn_in_slot(prog, 2, pargv, false, false);
    return true;
}

int ag_shell_run_script(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return 1;
    }

    char abs[AG_PATH_MAX];
    if (ag_path_resolve(path, s_cwd, abs, sizeof(abs)) != AG_OK) {
        ag_console_printf("%s: bad path\n", path);
        return 1;
    }

    if (s_script_depth >= AG_SHELL_SCRIPT_MAX_DEPTH) {
        ag_console_printf("%s: script nesting too deep\n", abs);
        return 1;
    }

    ag_stat_t st;
    if (ag_vfs_stat(abs, NULL, &st) != AG_OK || (st.attr & AG_A_DIR) != 0) {
        ag_console_printf("%s: not found\n", abs);
        return 1;
    }

    const ag_handle_t h = ag_vfs_open(abs, NULL, AG_O_RDONLY);
    if (h < 0) {
        ag_console_printf("%s: open failed (%d)\n", abs, (int)h);
        return 1;
    }

    s_script_depth++;
    int status = 0;

    char    line[AG_LINE_MAX];
    size_t  len = 0;
    char    ch;
    int32_t n;
    while ((n = ag_vfs_read(h, &ch, 1)) == 1) {
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            line[len] = '\0';
            if (!ag_shell_autoexec_skip_line(line)) {
                status = ag_shell_execute(line);
                if (ag_shell_interrupted()) {
                    break;
                }
            }
            len = 0;
            continue;
        }
        if (len + 1 < sizeof(line)) {
            line[len++] = ch;
        }
    }
    if (len > 0 && !ag_shell_interrupted()) {
        line[len] = '\0';
        if (!ag_shell_autoexec_skip_line(line)) {
            status = ag_shell_execute(line);
        }
    }
    ag_vfs_close(h);
    s_script_depth--;
    return status;
}

static void run_autoexec(void)
{
    if (ag_boot_in_recovery()) {
        return;
    }

    const ag_cfg_t *cfg = ag_sysconfig();
    const char *configured =
        (cfg != NULL) ? ag_cfg_get(cfg, "shell.autoexec", NULL) : NULL;

    char path[AG_PATH_MAX];
    if (configured != NULL && configured[0] != '\0') {
        if (ag_path_resolve(configured, s_cwd, path, sizeof(path)) != AG_OK) {
            ag_log(AG_LOG_WARN, "shell", "autoexec: bad path '%s'", configured);
            return;
        }
    } else {
        strncpy(path, "/sys/AUTOEXEC.BAT", sizeof(path) - 1);
        path[sizeof(path) - 1] = '\0';
    }

    ag_stat_t st;
    if (ag_vfs_stat(path, NULL, &st) != AG_OK || (st.attr & AG_A_DIR) != 0) {
        return;
    }

    ag_console_printf("AUTOEXEC: %s\n", path);
    const int status = ag_shell_run_script(path);
    if (status != 0) {
        ag_log(AG_LOG_WARN, "shell", "autoexec finished with %d", status);
    }
}

static void show_prompt(void)
{
    build_prompt(s_prompt, sizeof(s_prompt));

    ag_console_lock();
    ag_screen_t *sc = ag_console_screen();
    /* Start the prompt on a fresh line so output never runs into it. */
    if (sc->cur_x != 0) {
        ag_screen_puts(sc, "\n");
    }
    ag_screen_puts(sc, s_prompt);
    s_prompt_pos.row = sc->cur_y;
    s_prompt_pos.col0 = sc->cur_x;
    /* Armed under the same lock so a log cannot land between paint and live. */
    ag_console_set_live(live_restore, NULL);
    ag_console_unlock();
}

/* One prompt, for ever; defined at the bottom, beside the boot entry. */
static void prompt_loop(void);

/* The prompts that belong to one slot each; see ag_shell_start_in_slot. */
static shell_ctx_t *s_ctx[AG_SESSION_SLOTS];

/*
 * Is the slot this prompt serves the one in front?
 *
 * Always true for the original prompt, which serves whichever slot is
 * focused - that is what the system shell has always done.
 */
/*
 * May this prompt read keys now?
 *
 * The original shell follows the focus: there is one keyboard, and it may
 * only read when its slot is the one in front.  A prompt started in a slot
 * of its own is different, and this is what a window on the desktop needs:
 * it is never in front - the desktop is - and its keys do not come from the
 * keyboard at all.  They are put into its queue by whoever IS in front,
 * with ag_console_post_to_slot, and nobody else will ever take them out.
 *
 * It waited for a focus it could not be given, so sixteen keys typed into
 * the desktop's prompt window sat in the queue and the shell above them
 * spun at fifty milliseconds a turn, for ever.
 */
static bool my_slot_is_focused(void);

static bool may_read_keys(void)
{
    if (sh()->slot != AG_SESSION_FOLLOW) {
        return true; /* its own slot, its own queue, its own screen */
    }
    return ag_session_shell_owns_keyboard() && my_slot_is_focused();
}

static bool my_slot_is_focused(void)
{
    const shell_ctx_t *c = sh();
    const int          f = ag_session_focused();

    if (c->slot != AG_SESSION_FOLLOW) {
        return c->slot == f;
    }

    /*
     * The original prompt follows the focus - and stands aside for a slot
     * that has a prompt of its own.
     *
     * There is one keyboard and one queue, so two prompts that both
     * believe they are in front do not take turns: they take a character
     * each.  `cd c:\\drv` typed at a slot with its own prompt arrived
     * there as `c c:\\drv`, the 'd' having gone to the other one.
     */
    return !(f >= 0 && f < AG_SESSION_SLOTS && s_ctx[f] != NULL);
}

/*
 * The extra prompts, allocated when one is asked for.
 *
 * Statically these were 2560 bytes of DRAM this image does not have - a
 * working directory, a line editor and a prompt string each, times every
 * slot, for a feature most boots never use.  A second prompt is optional
 * and now costs nothing until somebody asks for one.
 */
static void shell_instance(void *arg)
{
    const int    slot = (int)(intptr_t)arg;
    shell_ctx_t *c = s_ctx[slot];

    /* Register before anything prints: sh() has to find this task. */
    for (unsigned i = 0; i < sizeof(s_ctxs) / sizeof(s_ctxs[0]); i++) {
        if (s_ctxs[i].ctx == NULL) {
            s_ctxs[i].task = ag_port_task_self();
            s_ctxs[i].ctx = c;
            break;
        }
    }

    (void)ag_console_bind_task(slot);
    ag_lineedit_init(&c->line);
    prompt_loop();
}

ag_err_t ag_shell_start_in_slot_at(int slot, const char *cwd)
{
    if (slot < 0 || slot >= AG_SESSION_SLOTS) {
        return -AG_EINVAL;
    }
    if (s_ctx[slot] != NULL) {
        return -AG_EEXIST; /* this slot already has a prompt of its own */
    }

    shell_ctx_t *c =
        (shell_ctx_t *)ag_port_alloc(sizeof(*c), AG_MEM_BYTE);
    if (c == NULL) {
        return -AG_ENOMEM;
    }
    memset(c, 0, sizeof(*c));
    /*
     * Where it starts.  A prompt that opens in the directory being
     * worked in is worth a line of code: the alternative is that every
     * window begins at the root and the first thing anybody types is a
     * cd.
     */
    if (cwd == NULL || cwd[0] == '\0' ||
        ag_path_resolve(cwd, "/", c->cwd, sizeof(c->cwd)) != AG_OK) {
        strcpy(c->cwd, "/");
    }
    c->slot = slot;
    /*
     * And told to the session, which is where a slot's directory
     * actually lives - the context is a working copy that the prompt
     * loop reads back from there every time round.  Setting only the
     * copy loses it before the first prompt is drawn.
     */
    (void)ag_session_set_cwd(slot, c->cwd);
    s_ctx[slot] = c;

    /*
     * Its own stack, and not a small one: the commands this prompt can run
     * are the same ones the first can, and `cp`, `zip` and `wifi` all hold
     * kilobytes of locals.  The figure is the one the system shell's own
     * task was given.
     */
    ag_port_task_t t;
    if (!ag_port_task_create(shell_instance, "shell2", 8192,
                             (void *)(intptr_t)slot, 5, 0, 0, &t)) {
        ag_port_free(c);
        s_ctx[slot] = NULL;
        return -AG_ENOMEM;
    }
    ag_log(AG_LOG_INFO, "shell", "a second prompt in slot %d", slot + 1);
    return AG_OK;
}

ag_err_t ag_shell_start_in_slot(int slot)
{
    return ag_shell_start_in_slot_at(slot, NULL);
}

void ag_shell_run(void)
{
    ag_lineedit_init(&s_line);
    pick_initial_cwd();

    /*
     * Boot already echoed to the screen.  At the live prompt, system messages
     * stay in the journal only — pcmvirt stats and friends must not break the
     * edit line (`log` still shows them).  ag_shell_execute turns echo back
     * on for the duration of each command so install/load progress is visible.
     */
    ag_log_set_echo(false);

    if (ag_boot_in_recovery()) {
        ag_console_printf(
            "\nRECOVERY: modules skipped (%s). Use 'boot normal' then reboot "
            "when the board is healthy.\n",
            ag_boot_recovery_reason());
    }

    /* Streak clears once a prompt is reachable — not when AUTOEXEC finishes. */
    ag_boot_recovery_shell_ok();

    s_boot_home = ag_home_boot();
    run_autoexec();
    s_boot_home = false;

    ag_console_puts("\nType 'help' for a list of commands.\n");
    ag_console_puts(
        "Alt+1..4 / Alt+Tab = user slots; Ctrl+\\ = system shell "
        "(again = kill last app).\n");

    prompt_loop();
}

/*
 * One prompt, for as long as the machine runs.
 *
 * Split out of ag_shell_run because that function is the BOOT entry: it
 * replays AUTOEXEC, prints the banner and clears the recovery streak, and
 * a second prompt calling it did all three again - which read on the
 * transcript as the machine having restarted.
 */
static void prompt_loop(void)
{
    for (;;) {
        /*
         * App in the focused slot owns the keyboard; shell waits.
         *
         * A prompt bound to a slot waits for ITS slot to be the focused
         * one as well.  There is one keyboard: two prompts may both be
         * alive, with their own directories and their own screens, and
         * only the one in front reads it.
         */
        while (!may_read_keys()) {
            if (sh()->slot == AG_SESSION_FOLLOW) {
                (void)ag_home_service();
            }
            ag_port_task_delay(ag_port_ms_to_ticks(50));
        }

        sync_cwd_from_session();
        ag_shell_clear_interrupted();

        /*
         * What a program left for this slot to run after it (proc->then,
         * ABI 0.79): the file manager on a board without PSRAM leaves "run
         * MD" and itself, and goes - its 44 KB were the Mega Drive's video
         * memory.  Run as if typed, one at a time, each when the one before
         * has given the slot back.
         */
        {
            const int slot = (sh()->slot == AG_SESSION_FOLLOW)
                                 ? ag_session_focused()
                                 : sh()->slot;
            char then[AG_THEN_LINE];
            if (ag_session_take_then(slot, then, sizeof(then))) {
                s_last_status = ag_shell_execute(then);
                ag_session_then_started(slot, (int)s_last_status);
                ag_log(AG_LOG_INFO, "shell", "slot %d ran '%s' (then) -> %d",
                       ag_session_display_number(slot), then,
                       (int)s_last_status);
                continue;
            }
            /* And with nothing left to run, the home program (argon/home.h). */
            if (sh()->slot == AG_SESSION_FOLLOW &&
                ag_home_take(slot, then, sizeof(then))) {
                s_last_status = ag_shell_execute(then);
                if (s_last_status != 0) {
                    ag_home_failed();
                }
                continue;
            }
        }

        ag_lineedit_reset(&s_line);
        show_prompt();
        redraw_line(&s_line, &s_prompt_pos);

        bool done = false;
        while (!done) {
            if (!may_read_keys()) {
                ag_console_lock();
                ag_console_set_live(NULL, NULL);
                ag_console_unlock();
                break;
            }

            if (sh()->slot == AG_SESSION_FOLLOW && ag_home_service() &&
                !ag_session_is_system()) {
                ag_console_lock();
                ag_console_set_live(NULL, NULL);
                ag_console_unlock();
                break; /* the edge was pulled over the prompt */
            }

            ag_event_t ev;
            if (!ag_console_read_event(&ev, 50)) {
                continue;
            }
            if (ev.type == AG_EV_QUIT) {
                /* Session switch injected this — redraw prompt for new slot. */
                ag_console_lock();
                ag_console_set_live(NULL, NULL);
                ag_console_unlock();
                done = true;
                break;
            }

            switch (ag_lineedit_key(&s_line, &ev)) {
            case AG_LINE_CHANGED:
                redraw_line(&s_line, &s_prompt_pos);
                break;

            case AG_LINE_DONE:
                ag_console_lock();
                ag_console_set_live(NULL, NULL);
                ag_screen_puts(ag_console_screen(), "\n");
                ag_console_unlock();
                if (s_line.len > 0) {
                    ag_lineedit_remember(&s_line, s_line.buf);
                    s_last_status = ag_shell_execute(s_line.buf);
                    if (sh()->slot != AG_SESSION_FOLLOW) {
                        /*
                         * One line per command, because a prompt in a slot
                         * of its own is out of sight: what it prints goes to
                         * that slot's screen, and that screen lives behind
                         * somebody's window.  A refusal would otherwise be
                         * invisible and look exactly like a key that never
                         * arrived - which is precisely how it looked while
                         * this was being found.
                         */
                        ag_log(AG_LOG_INFO, "shell", "slot %d ran '%s' -> %d",
                               sh()->slot, s_line.buf, (int)s_last_status);
                    }
                }
                done = true;
                break;

            case AG_LINE_CANCEL:
                ag_console_lock();
                ag_console_set_live(NULL, NULL);
                ag_screen_puts(ag_console_screen(), "^C\n");
                ag_console_unlock();
                done = true;
                break;

            case AG_LINE_EOF:
            case AG_LINE_COMPLETE:
            case AG_LINE_IDLE:
            default:
                break;
            }
        }
    }
}
