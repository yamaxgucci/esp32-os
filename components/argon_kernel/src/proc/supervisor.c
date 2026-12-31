/*
 * ArgonOS - the supervisor.
 *
 * A high-priority task on the system core whose whole purpose is to still be
 * able to act when the application cannot: to hear the key that stops it, to
 * collect what has finished, and to write down what happened.
 *
 * It is deliberately small.  Everything it does could be done by whoever calls
 * it, except for one thing: being scheduled at all while an application is
 * spinning on the other core.  That is what it is for.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "proc/supervisor.h"

#include <stdio.h>
#include <string.h>

#include "core/sysconfig.h"
#include <argon/cfg.h>
#include <argon/clu.h>
#include <argon/budget.h>
#include <argon/console.h>
#include <argon/journal.h>
#include <argon/kernel.h>
#include <argon/keys.h>
#include <argon/log.h>
#include <argon/port/flash.h>
#include <argon/power.h>
#include <argon/place.h>
#include <argon/proc.h>
#include <argon/home.h>
#include <argon/session.h>
#include <argon/vfs.h>

#include "proc/proc_internal.h"

#include <argon/port/fault.h>
#include <argon/port/mem.h>
#include <argon/port/time.h>
#include <argon/port/wifi.h>
#include <argon/port/task.h>

/*
 * Above the shell and any application, below ESP-IDF's own service tasks (the
 * timer task is 22, Wi-Fi is 23).  High enough to preempt a runaway application
 * immediately; low enough not to interfere with drivers.
 */
#define AG_SUP_PRIORITY 15

/*
 * 6 KB, and the two extra kilobytes were bought on the board.
 *
 * It used to be 4 KB, sized for the deepest thing this task did: writing a
 * crash record, which is a filesystem call with a line buffer on this stack.
 * Then it gained the power tick, which formats a journal line of its own, and
 * on the ESP32 (22 August 2026) the first `power eco` that ended an application
 * finished with
 *
 *     ***ERROR*** A stack overflow in task ag_super has been detected
 *
 * and a reset.  The emulator never showed it: there the same code path runs on
 * the shell's twelve kilobytes, and the tick only ever logged.
 *
 * A supervisor that overflows its own stack while reporting somebody else's
 * failure is a poor joke, so the margin is now watched as well as raised - see
 * AG_SUP_STACK_FLOOR.
 */
#define AG_SUP_STACK 6144

/*
 * Below this much free, say so.  A task whose stack use is creeping up should
 * arrive as a line in the journal rather than as a reset - which is exactly
 * what the last kilobyte of this one cost to find out.
 */
#define AG_SUP_STACK_FLOOR 768

/* Nothing needs doing most of the time; a wake-up also collects zombies. */
#define AG_SUP_TICK_MS 250

/* And while a driver is being charged for its time - see argon/budget.h. */
#define AG_SUP_BUDGET_TICK_MS 50

static ag_port_task_t      s_task;
static volatile bool     s_stop_request;
static volatile bool     s_interrupt_request;
static volatile bool     s_shell_interrupt;
static volatile bool     s_alt_tab_request;
static volatile int      s_focus_slot_request; /* -1 = none, 0..3 = slot */
static volatile ag_pid_t s_kill_request;
static uint32_t          s_stops;

void ag_supervisor_kill_request(ag_pid_t pid)
{
    s_kill_request = pid;
    if (s_task != NULL) {
        ag_port_notify_give(s_task);
    }
}

static volatile bool s_explain_stop;

static void request_soft_interrupt(ag_event_t *ev)
{
    ag_log(AG_LOG_INFO, "supervisor", "stop key: foreground pid %u, slot %d",
           (unsigned)ag_proc_foreground(), ag_session_focused());
    if (ag_proc_foreground() != AG_PID_KERNEL) {
        s_interrupt_request = true;
        if (s_task != NULL) {
            ag_port_notify_give(s_task);
        }
        ev->type = AG_EV_QUIT;
    } else {
        s_shell_interrupt = true;
        /*
         * And if the thing the person is trying to stop is somewhere else.
         *
         * Ctrl+C belongs to the shell in front of you.  With the system shell
         * in front of you and an application in a slot, it cancels the empty
         * line you were not typing and the application carries on - correctly,
         * and completely silently, which is how an evening goes on being spent
         * pressing it.  Deciding here and printing on the supervisor's task,
         * like everything else this function touches.
         */
        if (ag_proc_count() > 0u) {
            s_explain_stop = true;
            if (s_task != NULL) {
                ag_port_notify_give(s_task);
            }
        }
    }
}

/* What is running, where, and the two ways to reach it. */
static void explain_how_to_stop(void)
{
    ag_session_slot_t slots[AG_SESSION_SLOTS];
    ag_session_info(slots);
    bool said = false;
    for (int i = 0; i < AG_SESSION_SLOTS; i++) {
        if (slots[i].pid == AG_PID_KERNEL) {
            continue;
        }
        ag_console_printf(
            "%s (pid %u) is running in slot %d: Alt+%d goes to it, "
            "Ctrl+\\ twice stops it\n",
            slots[i].name[0] ? slots[i].name : "an application",
            (unsigned)slots[i].pid, ag_session_display_number(i),
            ag_session_display_number(i));
        said = true;
    }
    if (!said) {
        ag_console_puts("nothing is running in a slot; Ctrl+\\ twice stops "
                        "the last application\n");
    }
}

/*
 * Runs on the console task, so it decides and returns; the work happens on the
 * supervisor's own task (except session focus, which is safe here).
 */
static bool hotkeys(ag_event_t *ev)
{
    if (ag_home_pointer(ev)) {
        return true;
    }
    if (ev->type != AG_EV_KEY_DOWN) {
        return false;
    }

    const uint16_t mods = ev->key.mods;
    const uint16_t key = ev->key.keycode;

    /*
     * Break-in: Ctrl-Alt-Del (USB HID) or Ctrl+\ (terminal).  Swallowed.
     * First press → system shell; second within 1 s → kill last user app.
     */
    const bool ctrl_alt_del = (mods & AG_MOD_CTRL) && (mods & AG_MOD_ALT) &&
                              key == AG_KEY_DELETE;
    const bool ctrl_backslash = (mods & AG_MOD_CTRL) && !(mods & AG_MOD_ALT) &&
                                key == AG_KEY_BACKSLASH;

    if (ctrl_alt_del || ctrl_backslash) {
        s_stop_request = true;
        if (s_task != NULL) {
            ag_port_notify_give(s_task);
        }
        return true;
    }

    /* Alt+1..4 → user slot; Alt+Tab → cycle user slots.  Sys is Ctrl+\ only. */
    if (mods & AG_MOD_ALT) {
        if (key >= AG_KEY_1 && key <= AG_KEY_4) {
            s_focus_slot_request = (int)(key - AG_KEY_1);
            if (s_task != NULL) {
                ag_port_notify_give(s_task);
            }
            return true;
        }
        if (key == AG_KEY_TAB) {
            s_alt_tab_request = true;
            if (s_task != NULL) {
                ag_port_notify_give(s_task);
            }
            return true;
        }
    }

    /*
     * Soft stop: Ctrl+C (often eaten by the QEMU host) and F12 (reliable guest
     * path under -Gfx).
     */
    if (((mods & AG_MOD_CTRL) && key == AG_KEY_C) || key == AG_KEY_F12) {
        request_soft_interrupt(ev);
        /* F12 is swallowed; Ctrl+C may become AG_EV_QUIT for the app. */
        return key == AG_KEY_F12;
    }

    return false;
}

static void interrupt_foreground(void)
{
    const ag_pid_t fg = ag_proc_foreground();
    if (fg != AG_PID_KERNEL) {
        (void)ag_proc_signal(fg);
    }
}

/*
 * What counts as starving: the largest block the board could still
 * hand out.  Sixteen kilobytes because that is the floor the phone
 * link refuses visitors below, measured by HTTPD.AXE before it -
 * under it the board is reachable in name only.  Free total is the
 * wrong number here and has been before: a board can show seventy
 * kilobytes free and refuse a twenty-five kilobyte image.
 */
#define AG_SUP_STARVED_BYTES (16u * 1024u)

/*
 * The crash record on disk.  Written here rather than where the crash happened:
 * that task may be one instruction from ceasing to exist, or short of stack, and
 * writing to a filesystem is not the thing to attempt in either state.
 *
 * The journal tail goes in with it, because the useful part of a post-mortem is
 * usually not the fault itself but what the application was saying just before.
 */
#define AG_CRASH_PATH "/sys/crash.log"
#define AG_CRASH_KEEP_BYTES (32u * 1024u)
#define AG_CRASH_TAIL_LINES 20

/*
 * True while the record in the crash buffer came from a panic the port kept in
 * RTC memory rather than from a process that this system killed.  The port holds
 * such a record until it is told it has been written down, so that a machine
 * that dies again before the supervisor gets to it does not take the evidence
 * with it (see ag_port_fault_last_panic in argon/port/fault.h).
 */
static bool s_panic_waiting;

/*
 * The record and a journal line, on the heap and only while one is written.
 *
 * On this task's stack they were 776 bytes of a 4 KB budget, and inlined into
 * the loop they were there on every tick and under every call from it - while
 * the open below goes down through the VFS, littlefs and the flash driver.
 * Stopping an application from the keyboard leaves a record, and on the CYD
 * opening /sys/crash.log for it overflowed this stack and rebooted the board,
 * four times out of four (27 Oct 2026).  Not static either: internal SRAM is
 * the memory every board is short of, for a moment that may never come.  The
 * application whose death this records has just been reaped, so its memory is
 * what pays; if even that is not enough the record stays where it is and the
 * next tick tries again.
 */
#define AG_CRASH_RECORD_MAX 512

typedef struct {
    char text[AG_CRASH_RECORD_MAX];
    char line[AG_JOURNAL_LINE_MAX];
} crash_buffers_t;

static void write_crash_record_with(const char *text, char *line,
                                    size_t line_len)
{
    /*
     * Show it on the console, not only in the file.  crash_record itself can no
     * longer do this: it runs on the fault-recovery path where taking the log
     * mutex asserted inside FreeRTOS and reset the board (see proc.c).  The
     * supervisor is a safe context, so the live report happens here instead.
     */
    ag_console_puts("\n--- crash ---\n");
    ag_console_puts(text);

    /*
     * Bounded rather than rotated: a system that crashes often must not fill its
     * own filesystem, and the recent records are the ones anybody reads.
     */
    uint32_t  flags = AG_O_WRONLY | AG_O_CREATE;
    ag_stat_t st;
    if (ag_vfs_stat(AG_CRASH_PATH, NULL, &st) == AG_OK &&
        st.size > AG_CRASH_KEEP_BYTES) {
        flags |= AG_O_TRUNC;
    }

    const ag_handle_t h = ag_vfs_open(AG_CRASH_PATH, NULL, flags);
    if (h < 0) {
        ag_log(AG_LOG_WARN, "supervisor", "no crash record on disk: %s is %d",
               AG_CRASH_PATH, (int)h);
        return;
    }
    (void)ag_vfs_seek(h, 0, AG_SEEK_END);

    (void)ag_vfs_write(h, "\n--- crash ---\n", 15);
    (void)ag_vfs_write(h, text, strlen(text));
    (void)ag_vfs_write(h, "journal:\n", 9);

    const ag_journal_t *journal = ag_log_journal();
    const uint32_t      held = ag_journal_count(journal);
    const uint32_t      skip =
        (held > AG_CRASH_TAIL_LINES) ? (held - AG_CRASH_TAIL_LINES) : 0;

    ag_journal_iter_t it;
    ag_journal_begin(journal, &it);

    uint32_t index = 0;
    while (ag_journal_next(journal, &it, line, line_len)) {
        if (index++ < skip) {
            continue;
        }
        (void)ag_vfs_write(h, "  ", 2);
        (void)ag_vfs_write(h, line, strlen(line));
        (void)ag_vfs_write(h, "\n", 1);
    }

    (void)ag_vfs_sync(h);
    (void)ag_vfs_close(h);

    ag_log(AG_LOG_INFO, "supervisor", "crash record appended to %s",
           AG_CRASH_PATH);

    /*
     * Written down, so the port may forget it - after the close and not before,
     * because the whole point of holding it is that it survives a death between
     * the read and the write.  The early return above (the file could not be
     * opened) leaves it in RTC on purpose: a record that could not be written is
     * reported again next boot rather than dropped because the disk was busy.
     */
    if (s_panic_waiting) {
        s_panic_waiting = false;
        ag_port_fault_panic_reported();
    }
}

static void write_crash_record(void)
{
    if (!ag_proc_crash_record_waiting()) {
        return;
    }
    crash_buffers_t *b = ag_port_alloc(sizeof(*b), AG_MEM_SLOW | AG_MEM_BYTE);
    if (b == NULL) {
        b = ag_port_alloc(sizeof(*b), AG_MEM_FAST | AG_MEM_BYTE);
    }
    if (b == NULL) {
        return;
    }
    if (ag_proc_take_crash_record(b->text, sizeof(b->text))) {
        write_crash_record_with(b->text, b->line, sizeof(b->line));
    }
    ag_port_free(b);
}

void ag_supervisor_poke_isr(void)
{
    ag_port_task_t t = s_task;
    if (t != NULL) {
        ag_port_notify_give_isr(t);
    }
}

/*
 * A change of slot, asked for by a hotkey.
 *
 * On a task of its own (29 Dec 2026).  The pictures of both slots are copied and
 * the whole panel is sent: 32 ms, and done from here, above everything, it was
 * 32 ms without sound - every hole Maxim heard on changing slots, found by
 * noting who had each core every millisecond.  So it is done where the console
 * paints, and like the console it is put above everybody if it is not let work.
 * One at a time; what is asked meanwhile is done after.
 */
static ag_port_task_t   s_switch;
static volatile int64_t s_switch_us; /* since when; 0 nobody is at it */

static void switch_now(void)
{
    if (s_stop_request) {
        s_stop_request = false;
        if (ag_session_enter_system()) {
            s_stops++;
        }
    }
    if (s_alt_tab_request) {
        s_alt_tab_request = false;
        (void)ag_session_alt_tab();
    }
    const int slot = s_focus_slot_request;
    if (slot >= 0) {
        s_focus_slot_request = -1;
        (void)ag_session_focus(slot);
    }
}
static void switch_task(void *arg)
{
    (void)arg;
    switch_now();
    s_switch_us = 0; /* on the supervisor's core and below it: it sees me here or gone */
    if (s_task != NULL) {
        ag_port_notify_give(s_task);
    }
    ag_port_task_delete(NULL);
}
static void switch_service(void)
{
    const int64_t since = s_switch_us;
    if (since != 0) {
        if (ag_port_us() - since > AG_CON_PAINT_MS * 1000) {
            ag_port_task_prio_set(s_switch, AG_CON_PRIO);
        }
        return;
    }
    if (!s_stop_request && !s_alt_tab_request && s_focus_slot_request < 0) {
        return;
    }
    s_switch_us = ag_port_us();
    if (!ag_port_task_create(switch_task, "ag_switch", AG_SUP_STACK, NULL,
                             AG_CON_PRIO_PAINT, 0, 0, &s_switch)) {
        switch_now(); /* no memory for a stack: from here, as it was */
        s_switch_us = 0;
    }
}

static void supervisor_task(void *arg)
{
    (void)arg;

    for (;;) {
        /* Woken by a hotkey, or on the tick to collect what has finished. */
        /*
         * A quarter of a second when there is nothing to police, fifty
         * milliseconds when there is: a budget window is a hundred, and a
         * punishment that arrives after the window it belongs to has closed is
         * no punishment at all.
         */
        ag_port_notify_take(true,
                            ag_port_ms_to_ticks(ag_budget_watching()
                                                    ? AG_SUP_BUDGET_TICK_MS
                                                    : AG_SUP_TICK_MS));

        /*
         * First, because it is the cheapest thing here and the most urgent:
         * a driver that has overrun its budget is holding a core away from an
         * application right now, and the tick that noticed cannot fix it.
         */
        (void)ag_budget_service();

        /*
         * Writes held back while sound was playing go to the chip now.
         *
         * Here rather than in the converter's own close: an erase is tens of
         * milliseconds a sector and the thread that closed the stream has no
         * business waiting for all of them.  This task has nothing it is
         * late for.
         */
        if (!ag_port_flash_guarded() && ag_port_flash_dirty() > 0u) {
            (void)ag_port_flash_flush();
        }

        if (s_interrupt_request) {
            s_interrupt_request = false;
            interrupt_foreground();
        }
        if (s_explain_stop) {
            s_explain_stop = false;
            explain_how_to_stop();
        }
        ag_console_paint_watch();
        switch_service();
        /*
         * A process that asked to be ended from inside itself - a thread that
         * faulted, say.  Its crash record is already written; what is left is the
         * part it could not do for itself.
         */
        const ag_pid_t victim = s_kill_request;
        if (victim != AG_PID_KERNEL) {
            s_kill_request = AG_PID_KERNEL;
            (void)ag_proc_kill(victim, "a thread of it faulted");
        }

        /*
         * The idle timer.  Here rather than on a timer of its own for the same
         * reason as everything else on this tick: this task runs, four times a
         * second, whatever an application is doing to the other core.  It is a
         * comparison of two numbers until something has to change.
         */
        ag_powerctl_tick();

#if AG_PORT_HAS_WIFI && AG_PORT_WIFI_HAS_AP
        /*
         * And the point, once in a long while, when nobody is on it.
         *
         * A board that runs its own access point has gone off the air several
         * times with no event, the right mode, and every field of its status
         * correct - the failure that cannot be detected from in here.  What
         * fixes it is re-issuing the configuration, which takes milliseconds.
         *
         * So: every ten minutes, and only with no station associated, because
         * applying a configuration takes the point down and up again.  A board
         * with somebody connected is a board that is demonstrably working, and
         * this leaves it alone.
         *
         * This is not the cause and does not pretend to be.  It is the board
         * staying reachable while the cause is looked for - the alternative
         * being a board that is fine except that nobody can reach it, which is
         * the same as broken from every chair in the room.
         */
        {
            static int64_t s_ap_checked_us;
            const int64_t  now = ag_port_us();

            if (now - s_ap_checked_us >= 600000000) {
                s_ap_checked_us = now;
                ag_port_wifi_ap_status_t ap;
                if (ag_port_wifi_ap_status(&ap) == AG_OK && ap.on &&
                    ap.clients == 0u) {
                    (void)ag_port_wifi_ap_refresh();
                }
            }

            /*
             * And the state that should now be unreachable, watched anyway.
             *
             * A board with nothing loaded and no memory was the shape of a
             * fault that took an evening: a socket outlived the process that
             * opened it, the far end held the connection and everything queued
             * on it, and the only thing that returned the memory was taking
             * the interface down.  For a while this bounced the access point
             * to get it back, which worked and explained nothing.
             *
             * The cause is fixed - a socket belongs to its process and dies
             * with it, and a peer judged gone is reset rather than closed - so
             * the bounce is gone with it.  A board that quietly repairs itself
             * every two minutes is a board that never tells anybody the next
             * leak of this shape exists.  Said once, and then only again if it
             * gets worse.
             */
            {
                static size_t   s_starved_said;
                static uint64_t s_starved_looked;

                /*
                 * Cheap questions first, and the expensive one hardly ever.
                 *
                 * The largest free block is not a counter: IDF walks every
                 * block in the heap to find it, with interrupts disabled for
                 * the whole walk.  Idle, that is microseconds; with the
                 * picture path allocating and freeing bands as fast as an
                 * application draws, one walk outlasted the interrupt
                 * watchdog and reset the board - three times out of three,
                 * with this line at the top of the backtrace.  A leak watcher
                 * that kills the machine is worse than no leak watcher.
                 *
                 * The report below only ever fires with nothing loaded, so ask
                 * that first; then the free total, which is a real counter;
                 * and only then, and at most every few seconds, walk.
                 */
                const uint64_t now_us = ag_port_us();
                if (ag_proc_count() != 0u ||
                    ag_port_mem_free(AG_MEM_FAST | AG_MEM_BYTE) >
                        AG_SUP_STARVED_BYTES * 4u ||
                    (s_starved_looked != 0ull &&
                     now_us - s_starved_looked < 5000000ull)) {
                    goto starve_done;
                }
                s_starved_looked = now_us;

                const size_t largest =
                    ag_port_mem_largest(AG_MEM_FAST | AG_MEM_BYTE);
                if (largest < AG_SUP_STARVED_BYTES) {
                    if (s_starved_said == 0u || largest + 2048u < s_starved_said) {
                        s_starved_said = largest;
                        ag_log(AG_LOG_WARN, "supervisor",
                               "nothing is loaded and the largest free block "
                               "is %u bytes; `net sockets` says who is holding "
                               "them",
                               (unsigned)largest);
                    }
                } else {
                    s_starved_said = 0u;
                }
            starve_done:;
            }
        }
#endif

        /*
         * How close that came.  Reported once, at the low-water mark, because
         * the interesting event is the margin shrinking and not its value on
         * any particular tick.
         */
        {
            static uint32_t s_stack_reported = 0xffffffffu;
            const uint32_t  left = ag_port_task_stack_unused(NULL);
            if (left < AG_SUP_STACK_FLOOR && left < s_stack_reported) {
                s_stack_reported = left;
                ag_log(AG_LOG_WARN, "supervisor",
                       "%u bytes of stack left of %u; raise AG_SUP_STACK",
                       (unsigned)left, (unsigned)AG_SUP_STACK);
            }
        }

        /*
         * A process that promised to report progress and stopped.  Checked here
         * rather than by a timer, because this task is the one that is certain to
         * be scheduled while an application is spinning on the other core.
         */
        uint32_t       late = 0;
        const ag_pid_t hung = ag_proc_overdue(&late);
        if (hung != AG_PID_KERNEL) {
            char reason[64];
            snprintf(reason, sizeof(reason), "no heartbeat, %u ms past its own "
                                             "deadline",
                     (unsigned)late);
            (void)ag_proc_kill(hung, reason);
        }

        /*
         * Before reaping, because reaping frees the very blocks an overrun
         * damages: an application caught here is killed and named while the
         * evidence and the culprit are both still in memory.
         */
        (void)ag_proc_check_guards();

        (void)ag_proc_reap_finished();

        /* Last, so that the journal tail it writes includes everything above. */
        write_crash_record();
    }
}

uint32_t ag_supervisor_stops(void) { return s_stops; }

bool ag_supervisor_running(void) { return s_task != NULL; }

bool ag_supervisor_interrupted(void) { return s_shell_interrupt; }

void ag_supervisor_clear_interrupt(void) { s_shell_interrupt = false; }

void ag_supervisor_raise_shell_interrupt(void) { s_shell_interrupt = true; }

ag_err_t ag_supervisor_init(void)
{
    if (s_task != NULL) {
        return AG_OK;
    }

    ag_err_t err = ag_proc_init();
    if (err != AG_OK) {
        return err;
    }

    /*
     * The cluster's thread table, which exists on every board whether or not
     * there is a second one: with no link it answers "one node, this one" and
     * runs every thread here, so a program written for the cluster runs
     * unchanged alone.  A failure is not fatal to the system - it costs jobs,
     * not the machine - but it is said out loud.
     */
    const ag_err_t cerr = ag_clu_init();
    if (cerr != AG_OK) {
        ag_log(AG_LOG_WARN, "clu", "no thread table (%d): no cluster jobs",
               (int)cerr);
    }

    ag_session_init();
    s_focus_slot_request = -1;

    /*
     * The tick starts charging here, before the first driver can be loaded:
     * the supervisor is what acts on what it finds, so there is no point
     * accounting for a moment when nobody can be punished.
     */
    ag_budget_init();

    /*
     * Before any application can run: from here on a fault in one costs that
     * application rather than the machine.
     */
    err = ag_port_fault_init(ag_proc_note_fault, ag_proc_fault_exit);
    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, "supervisor",
               "faults will not be caught (%d): an application that faults takes "
               "the system with it",
               (int)err);
    }

    /*
     * And the other half of that: a panic the port could NOT recover, kept
     * across the reboot it caused.  Read here rather than reported where it
     * happened, because where it happened was an exception context on a machine
     * that is no longer running, and here there is a filesystem, a log and a
     * console.  The port answers once; a second boot with no panic hears false.
     *
     * This is the case that matters on a bench nobody is watching: an
     * intermittent fault during a long soak used to leave nothing at all behind.
     */
    {
        ag_port_panic_t panic;
        if (ag_port_fault_last_panic(&panic)) {
            ag_proc_record_panic(&panic);
            /*
             * Held in RTC until write_crash_record has it on disk.  This boot
             * may not live that long - the C3 does not - and the record is the
             * only account of why the last one died.
             */
            s_panic_waiting = true;
        }
    }

    /* [memory] supervisor, `only iram` unless the configuration says
     * otherwise: it writes the crash record, and a stack in PSRAM would make
     * that write depend on the flash relay (flashop_hw.c) a crashed program
     * may have left holding its lock.  [stacks] supervisor, its size. */
    const size_t supervisor_stack =
        ag_cfg_bytes(ag_sysconfig(), "stacks.supervisor", AG_SUP_STACK);
    if (!ag_place_task("supervisor", supervisor_task, "ag_super", supervisor_stack,
                       NULL, AG_SUP_PRIORITY, 0, (void **)&s_task, NULL)) {
        return -AG_ENOMEM;
    }

    ag_console_set_hotkeys(hotkeys);
    return AG_OK;
}
