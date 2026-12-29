/*
 * ArgonOS - console subsystem.
 *
 * One virtual text screen, several endpoints watching it.  An endpoint is
 * anything that can carry bytes both ways: UART0, USB CDC, a telnet session,
 * or a local display paired with a keyboard.  Everything that writes to the
 * console writes to the screen; the endpoints catch up on their own schedule.
 *
 * Input from every endpoint is decoded into key events and merged into one
 * queue, so a command typed over telnet is indistinguishable from one typed
 * on a keyboard plugged into the board.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_CONSOLE_H
#define ARGON_CONSOLE_H

#include <stdarg.h>

#include <argon/screen.h>
#include <argon/vtin.h>
#include <argon/vtout.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AG_CON_MAX_ENDPOINTS 4

typedef struct {
    const char *name;
    /* Writes to the transport.  May block briefly; must not block forever. */
    int32_t (*write)(void *ctx, const char *data, size_t len);
    /* Reads whatever is available right now.  Returns 0 when nothing is, and a
     * negative value when the endpoint has gone (a socket whose peer hung up):
     * the console then detaches it and, if `close` is set, calls it.  A
     * transport that never goes away (the UART) just never returns negative. */
    int32_t (*read)(void *ctx, uint8_t *buf, size_t len);
    /* Optional.  Called once when the endpoint is detached (read returned
     * negative, or ag_console_detach), so a socket-backed transport can close
     * its fd and free its slot.  NULL for a transport with nothing to release. */
    void (*close)(void *ctx);
} ag_con_transport_t;

ag_err_t ag_console_init(uint16_t cols, uint16_t rows);

/* Moves the screens and the painter to where [memory] console says; called
 * once the configuration has been read. */
void ag_console_place(void);
bool     ag_console_ready(void);

/*
 * Changes the size of the text screen, keeping what is on it.  The size at
 * boot is a build option (the console is up three stages before a file can be
 * read); this is what a line in SYSTEM.CFG and a newly attached display go
 * through afterwards.  Every endpoint gets a full repaint.
 *
 * -AG_ENODEV before the console exists, -AG_EINVAL outside
 * AG_SCREEN_MAX_COLS/ROWS, -AG_ENOMEM when the new grid does not fit.  The old
 * grid is kept on failure, so a bad size costs nothing.
 */
ag_err_t ag_console_resize(uint16_t cols, uint16_t rows);

/*
 * Show this slot's own screen (AG_SESSION_SYSTEM, or 0..AG_SESSION_SLOTS-1).
 *
 * Each slot keeps what was written to it while somebody was looking at
 * another one; switching used to clear the single screen instead, which is
 * why anything a program printed was gone as soon as you went to look at
 * something else.  The screen is made the first time a slot is shown, and a
 * machine with no memory for one goes on sharing - that is a slower version
 * of the old behaviour, not a broken one.
 */
/*
 * Send THIS task's console output to a slot's own screen, whatever is
 * visible.  A negative slot puts it back on the visible one.
 *
 * For a shell that runs in a slot nobody is looking at: its output belongs
 * to that slot's screen and must not land over the top of what is in front.
 * Only the visible screen is rendered to the terminal, so a bound task's
 * writes wait in their buffer until somebody looks at them.
 *
 * Input is not affected and cannot be: there is one keyboard, and which
 * slot it belongs to is the session's business, not the console's.
 */
ag_err_t ag_console_bind_task(int slot);

/*
 * Hand an event to the prompt living in a slot.
 *
 * A bound task reads only its own queue, so this is the only way anything
 * reaches it - which is the point: the keyboard belongs to whoever is in
 * front, and a window showing somebody else's prompt is how the keys get
 * there.  False when that slot has no prompt of its own, or its queue is
 * full.
 */
bool ag_console_post_to_slot(int slot, const ag_event_t *ev);

/*
 * A GUEST FROM THE WIRE HAS ITS OWN KEYBOARD, AND IT IS NOT THIS BOARD'S.
 *
 * A program another board asked us to run has no user here: its user is at
 * the far end, and its keys arrive down the wire (NP_OP_IN).  It is started
 * in the background with no session slot on purpose - a guest that took this
 * board's keyboard would leave the board's own shell deaf for as long as it
 * lived, and a migrated program never ends.
 *
 * So it reads a queue of its own, named by the process rather than by a slot
 * or a task: nodeproc knows the guest by its pid and nothing else.  While one
 * is named here, that process's reads come from this queue and from nowhere
 * else - a key typed at THIS board goes to the shell, as it should.
 *
 * Called with 0 when the guest is gone; one guest is served at a time.
 */
ag_err_t ag_console_wire_owner(ag_pid_t pid);

/*
 * Hand the guest an event that came down the wire.  False when there is no
 * guest, or its queue is full - in which case the far end will say it again.
 */
bool ag_console_post_to_wire(const ag_event_t *ev);

/* True while this pid is the guest the wire is feeding: it has a keyboard of
 * its own, even though it holds no session slot on this board. */
bool ag_console_wire_owned_by(ag_pid_t pid);

/* A slot's own screen, or NULL when it is sharing the visible one. */
const ag_screen_t *ag_console_screen_of_slot(int slot);

ag_err_t ag_console_use_slot(int slot);

/*
 * Say that the screen already in use belongs to this slot.
 *
 * For the one moment that needs it: the console exists before the slots do,
 * and the boot report is on its screen.  Whoever holds the focus when the
 * slots start has been writing there all along.
 */
ag_err_t ag_console_adopt_slot(int slot);

/* Adds an endpoint.  It starts with a full repaint owed to it. */
ag_err_t ag_console_attach(const ag_con_transport_t *transport, void *ctx);

/* Removes the endpoint whose ctx this is, calling its transport `close`.  Safe
 * to call on a ctx that is not attached (does nothing).  The console also does
 * this itself when an endpoint's read returns negative. */
void ag_console_detach(void *ctx);

/*
 * Sends console output somewhere else until cleared, which is how the shell
 * implements "dir > files.txt".  The console does not know what the sink is,
 * so it does not have to know about the filesystem.
 *
 * Pass NULL to go back to the screen.  One redirection at a time; the shell
 * is the only thing that redirects and it does so around a single command.
 */
typedef int32_t (*ag_con_sink_fn)(void *ctx, const char *data, size_t len);
void ag_console_redirect(ag_con_sink_fn sink, void *ctx);

/* Whether what is written now goes into such a sink and not to a screen: a
 * command that adds a line break for the prompt's sake must not add it to
 * somebody's file. */
bool ag_console_redirected(void);

/*
 * While the shell is editing a line, it installs a redraw callback here.  Log
 * echo uses ag_console_write_log so a background message starts on a fresh row
 * and the callback restores the prompt afterwards.  The callback runs with the
 * console lock held.  Pass NULL to clear.
 */
typedef void (*ag_con_live_fn)(void *ctx);
void ag_console_set_live(ag_con_live_fn fn, void *ctx);

void ag_console_write(const char *buf, size_t len);
/*
 * Write a complete log line.  Unlike ag_console_write, this cooperates with a
 * live edit line so DHCP (and any other async log) does not glue itself to the
 * prompt.
 */
void ag_console_write_log(const char *buf, size_t len);
void ag_console_puts(const char *s);
int  ag_console_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  ag_console_vprintf(const char *fmt, va_list ap);

/* Blocks up to timeout_ms; UINT32_MAX waits forever.  Takes the event. */
bool ag_console_read_event(ag_event_t *ev, uint32_t timeout_ms);

/*
 * Milliseconds since anything arrived from a person - a key, a mouse report, a
 * finger on a panel, a button on a pad.  What the idle timer in
 * src/core/powerctl.c measures, and the only definition of "nobody is using
 * this" the system has: output does not count, because a board printing to
 * nobody is exactly the case worth saving power in.
 */
uint32_t ag_console_idle_ms(void);

/*
 * Push an event into the console input queue (same path as VT decode).
 * Safe for POINTER, WHEEL, and KEY events from drivers.  Returns false if
 * not ready or the queue refused the event.
 */
bool ag_console_inject_event(const ag_event_t *ev);

/*
 * Whether an event is waiting, without taking it - which is the whole point:
 * `if (kbhit()) c = getch();` is the oldest idiom there is, and a look that
 * consumed the event would make it lose the key it just saw.  `ev` may be NULL
 * when only the answer is wanted.
 */
bool ag_console_peek_event(ag_event_t *ev);

/* Returns a character, or < 0 on timeout.  Keys with no character are skipped. */
int32_t ag_console_getch(uint32_t timeout_ms);

/*
 * Reads a line, echoing it, with backspace.  Deliberately minimal: this is for
 * a yes-or-no prompt, not for editing a command - the shell has a proper line
 * editor for that.  Returns the length, or -AG_EKILLED if interrupted.
 */
int32_t ag_console_readline(char *buf, size_t len);

/*
 * Direct screen access for code that draws rather than prints.  Take the lock
 * around a group of operations that must appear at once.
 */
ag_screen_t *ag_console_screen(void);
void         ag_console_lock(void);
void         ag_console_unlock(void);

/*
 * Which task holds the console lock right now, as a FreeRTOS task handle, or
 * NULL.  The supervisor asks before it deletes a task: deleting the holder of
 * this lock leaves it locked forever, which trades a hung application for a
 * hung console - and the console is how anyone would find out.
 */
void *ag_console_lock_holder(void);

/* Pushes pending output to every endpoint now instead of at the next tick. */
void ag_console_sync(void);

/*
 * Default attributes, cursor shown, and every VT endpoint forced to re-emit
 * DECTCEM.  Used after an app exits: loading/hide-cursor otherwise sticks,
 * and a dropped `\e[?25h` is never resent while the endpoint thinks it showed.
 */
void ag_console_restore_tty(void);

/* Throws away input that has arrived but not been read. */
void ag_console_flush_input(void);

/*
 * The console's own task reads the keys above every program and must not PAINT
 * there: a whole screen is tens of milliseconds of a core that somebody makes
 * sound on.  AG_CON_PRIO_PAINT is under them all, where one that makes much
 * sound is put too (budget.h).
 *
 * But a program that never sleeps would then keep the screen still and the keys
 * unread, the ones that stop it among them.  So whoever paints for longer than
 * AG_CON_PAINT_MS is put back above everybody: ag_console_paint_watch, from the
 * supervisor, on the core the console lives on.  And stays there for a while, or
 * every key would wait as long again.  Two synthesizers leave a sixth of that
 * core: a screen of 30 ms takes 250 then, and that is no reason to stop them.
 */
#define AG_CON_PRIO       10u
/* On a board with one core beside the programs: there it is the only place, and
 * one that never sleeps is ordinary. */
#define AG_CON_PRIO_PAINT (ag_sysinfo()->app_core != 0 ? 3u : 5u)
#define AG_CON_PAINT_MS   1500
#define AG_CON_PAINT_HIGH_MS 5000
void ag_console_paint_watch(void);

/*
 * The modifiers of the last key seen.  A terminal reports them with the key and
 * says nothing in between, so this is "what was held when something was last
 * pressed" rather than "what is held now" - the second question has no answer
 * over a serial line, and will have one when a USB keyboard arrives.
 */
uint16_t ag_console_mods(void);

/*
 * Sticky key state for games: KEY_DOWN arms a key for a short time (or until
 * KEY_UP).  Also drains the input queue so a poll loop does not fill it.
 * Terminals rarely send KEY_UP; auto-repeat refreshes the sticky window.
 */
bool ag_console_key_pressed(uint16_t keycode);

/*
 * A look at every input event before it is queued for whoever is reading.
 * Returning true means the event has been dealt with and must not be delivered;
 * the event may also be rewritten in place and let through, which is how Ctrl+C
 * becomes AG_EV_QUIT for the process it was aimed at.
 *
 * The supervisor installs this.  A key that stops a runaway application has to
 * be seen when nobody is reading the keyboard - which is precisely the situation
 * it exists for - so it cannot be handled by whoever happens to call getch.
 */
void ag_console_set_hotkeys(bool (*fn)(ag_event_t *ev));

/*
 * Input events lost to a full queue.  Should be zero: the console reads only
 * what the queue can hold.  Reported so that a regression is visible rather
 * than showing up as mistyped commands.
 */
uint32_t ag_console_dropped_events(void);

#ifdef __cplusplus
}
#endif

#endif /* ARGON_CONSOLE_H */
