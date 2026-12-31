/*
 * ArgonOS - console subsystem.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/sysconfig.h"
#include <argon/cfg.h>
#include <argon/kernel.h>
#include <argon/proc.h>
#include <argon/console.h>
#include <argon/input.h>

#include <stdio.h>
#include <string.h>

#include <argon/codepage.h>
#include <argon/display.h>
#include <argon/log.h>
#include <argon/session.h>
#include <argon/textpanel.h>

#include <argon/port/mem.h>
#include <argon/port/time.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>
#include <argon/port/place.h>

#include "core/place_bss.h"

#include <argon/place.h>

/*
 * A lone ESC only becomes the Escape key once nothing follows it.  30 ms is
 * long enough that a real escape sequence has arrived even over a slow link,
 * and short enough that pressing Escape feels immediate.
 */
#define AG_CON_ESC_IDLE_MS 30

#define AG_CON_TICK_MS 10

/*
 * Deep enough for a pasted command line to arrive in one burst.  It is not the
 * real defence against overflow - that is the backpressure in pump_endpoint -
 * but it keeps the common case from ever touching it.
 */
#define AG_CON_EVENT_QUEUE 64
#define AG_CON_READ_CHUNK 64

/*
 * How many times a tick will go round reading before it goes back to rendering.
 * 16 chunks is a kilobyte a tick, comfortably above the line rate; the loop
 * stops early the moment the ports are empty, which is nearly always.
 */
#define AG_CON_DRAIN_ROUNDS 16

typedef struct {
    const ag_con_transport_t *transport;
    void                     *ctx;
    ag_vtout_t                out;
    ag_vtin_t                 in;
    uint32_t                  last_byte_ms;
    bool                      used;
    bool                      paused; /* XOFF has been sent to this endpoint */
} ag_con_endpoint_t;

/*
 * Flow control on the input side.
 *
 * The queue and the backpressure in pump_endpoint stop the console from losing
 * events, but they cannot stop a sender: bytes keep arriving, the port's own
 * buffer fills, and the driver drops what does not fit.  For someone typing that
 * is invisible.  For a file arriving through the recv command it is a file that
 * is quietly wrong, which is the worst of the possible outcomes - measured, at
 * 11 KB into a 12 KB transfer.
 *
 * XOFF and XON are what a serial line has for exactly this, they cost two bytes,
 * and every terminal understands them.  The port's buffer absorbs whatever was
 * already in flight when the sender is told to stop.
 */
#define AG_CON_XOFF 0x13
#define AG_CON_XON 0x11

/*
 * One screen per slot, and why the console owns them rather than the slots.
 *
 * A slot switch used to clear the screen, because there was one screen: the
 * only way to stop slot 2 reading like the tail of slot 1 was to wipe it.
 * So everything a program said was gone the moment you looked at something
 * else - and on this machine "something else" is usually the graphical shell,
 * which is where you go to run the next thing.
 *
 * Everything above reaches the screen through ag_console_screen(), all
 * thirty-odd call sites, so making that answer with the focused slot's screen
 * is the whole of the change.  They live here and not in the session module
 * for two reasons: a resize has to reshape every one of them, and the console
 * is what a screen is FOR - a slot is a stack of processes and does not
 * otherwise care what a cell is.
 *
 * Lazily: index 0 is the system's and exists from boot; a user slot gets its
 * own the first time it is looked at, so a machine that never leaves slot 1
 * pays for one.
 */
#define CON_SCREENS (AG_SESSION_SLOTS + 1)

static ag_screen_t        s_screens[CON_SCREENS];
static bool               s_screen_up[CON_SCREENS];
static int                s_active; /* index into s_screens */

#define s_screen (s_screens[s_active])

/*
 * Tasks that write to a screen of their own rather than to the visible one.
 *
 * The console has always been one place: whoever called wrote where the
 * person was looking.  That is right for everything that exists today and
 * wrong for the one thing that does not - a second shell, running in a slot
 * nobody is looking at, whose output belongs to that slot's screen and must
 * not appear over the top of whatever is in front.
 *
 * Keyed by task rather than by session, because that is the question being
 * answered: not "whose slot is this" but "who is speaking".  Four entries
 * because there are four user slots, and a task that never registers gets
 * today's answer, which is why nothing else in the system has to change.
 *
 * The wire falls out of it for free.  Only the visible screen is rendered to
 * the terminal, so a write to a hidden one stays in its buffer until
 * somebody looks - which is exactly what a background prompt should do.
 */
#define CON_BINDS AG_SESSION_SLOTS

static struct {
    ag_port_task_t  task;
    int             index;
    /*
     * And where its keys come from.
     *
     * Output was the easy half: a bound task writes to its own screen and
     * the visible one is unaffected.  Input is the half that decides
     * whether a prompt can live in a window at all - there is one
     * keyboard, it belongs to whoever is in front, and a prompt behind a
     * desktop would otherwise never read a character.  So a bound task
     * reads from a queue of its own, and whoever is in front puts things
     * there on its behalf.
     */
    ag_port_queue_t q;
} s_bind[CON_BINDS];

/* Deep enough for a held key to arrive faster than a prompt reads it. */
#define CON_SLOT_QUEUE 16
static ag_con_endpoint_t  s_endpoints[AG_CON_MAX_ENDPOINTS];
static ag_port_mutex_t         s_lock;
static ag_port_queue_t s_events;

/* The guest served over the wire: its pid, and the queue its keys land in. */
static ag_pid_t          s_wire_pid;
static ag_port_queue_t   s_wire_q;
/* The painter's stack. */
#define AG_CON_STACK 3072u

static ag_port_task_t       s_task;
static ag_place_kind_t      s_task_kind;     /* where its stack is          */
static uint32_t             s_task_bytes;    /* and how much was asked for  */
static volatile bool        s_painter_stop;  /* asked to end, for a move    */
static volatile bool        s_painter_gone;  /* and it has                  */
static bool               s_ready;
static ag_con_sink_fn     s_redirect;
static void              *s_redirect_ctx;
static ag_con_live_fn     s_live;
static void              *s_live_ctx;
static uint32_t           s_dropped_events;
static uint16_t           s_mods;
static bool (*s_hotkeys)(ag_event_t *ev);

/* HID usage page 0x07 keycodes fit in a byte; sticky TTL covers auto-repeat. */
#define AG_KEY_STICKY_MS 150u
static uint8_t  s_key_down[32];
static uint32_t s_key_stamp[256] AG_KERNEL_STATIC;

/* ---------------------------------------------------------------------- */

static uint32_t now_ms(void) { return (uint32_t)(ag_port_us() / 1000); }

void ag_console_lock(void)
{
    if (s_lock != NULL) {
        ag_port_mutex_take_recursive(s_lock, AG_PORT_FOREVER);
    }
}

void ag_console_unlock(void)
{
    if (s_lock != NULL) {
        ag_port_mutex_give_recursive(s_lock);
    }
}

void ag_console_set_hotkeys(bool (*fn)(ag_event_t *ev)) { s_hotkeys = fn; }

void *ag_console_lock_holder(void)
{
    if (s_lock == NULL) {
        return NULL;
    }
    return (void *)ag_port_mutex_holder(s_lock);
}

/* AG_SESSION_SYSTEM is index 0; user slots 0..3 are 1..4.  Defined below. */
static int screen_index(int slot);

static ag_screen_t *write_screen(void);

/*
 * The screen this caller writes to, which is not always the visible one.
 *
 * Same rule as every other write: a task bound to a slot gets that slot's
 * screen, and everyone else gets what is on the glass.  It used to return
 * the visible screen flatly, and that is what made a prompt window empty -
 * ag_console_puts went to the slot's own screen while the shell's prompt
 * and its line, which are drawn through this, went onto the screen the
 * desktop was sitting on top of.  The window looked at the slot, nothing
 * had ever been written there, and the prompt was invisible on both.
 *
 * Drivers and the session layer have no bind, so they still get the glass.
 */
ag_screen_t *ag_console_screen(void) { return write_screen(); }

/*
 * The screen belonging to a slot, or NULL when that slot has never had one
 * of its own - in which case it is sharing the visible screen and there is
 * nothing separate to look at.
 */
const ag_screen_t *ag_console_screen_of_slot(int slot)
{
    const int want = screen_index(slot);

    if (want < 0 || !s_screen_up[want]) {
        return NULL;
    }
    return &s_screens[want];
}

/*
 * A screen's cells, where [memory] console says (argon/place.h).  Eighty by
 * twenty-five is 8 KB per slot, held for the life of the board - on a headless
 * S3-Zero nobody ever looks at, PSRAM is the place for it.  Only tasks read it
 * - the painter, the prompt, a program's output - never an interrupt or a
 * flash write.
 */
static void *screen_alloc(size_t need) { return ag_place_alloc("console", need); }

/*
 * Give a slot its own screen if it has not got one, at the size the console
 * is now.
 *
 * Out of memory is not a failure worth stopping a slot switch for: the
 * slots share the one screen again, which is what they all did until the
 * per-slot screens existed.
 */
static ag_err_t ensure_screen(int want)
{
    if (s_screen_up[want]) {
        return AG_OK;
    }

    const size_t need = ag_screen_memsize(s_screens[s_active].cols,
                                          s_screens[s_active].rows);
    void        *mem = screen_alloc(need);
    if (mem == NULL) {
        ag_log(AG_LOG_WARN, "console", "no memory for screen %d; sharing",
               want);
        return -AG_ENOMEM;
    }
    if (ag_screen_init(&s_screens[want], mem, need, s_screens[s_active].cols,
                       s_screens[s_active].rows) != AG_OK) {
        ag_place_free("console", mem);
        return -AG_ENOMEM;
    }
    s_screen_up[want] = true;
    return AG_OK;
}

/* The bound entry of the CALLING task, or NULL when it has none. */
static int bind_of_self(void)
{
    const ag_port_task_t me = ag_port_task_self();

    for (int i = 0; i < CON_BINDS; i++) {
        if (s_bind[i].task == me) {
            return i;
        }
    }
    return -1;
}

/* The screen the CALLING task writes to: its own, or the visible one. */
static ag_screen_t *write_screen(void)
{
    const int b = bind_of_self();

    return (b >= 0) ? &s_screens[s_bind[b].index] : &s_screens[s_active];
}

/* AG_SESSION_SYSTEM is index 0; user slots 0..3 are 1..4. */
static int screen_index(int slot)
{
    if (slot == AG_SESSION_SYSTEM) {
        return 0;
    }
    if (slot < 0 || slot >= AG_SESSION_SLOTS) {
        return -1;
    }
    return slot + 1;
}

ag_err_t ag_console_adopt_slot(int slot)
{
    const int want = screen_index(slot);
    if (!s_ready || want < 0) {
        return -AG_EINVAL;
    }
    ag_console_lock();
    if (want != s_active) {
        /*
         * The screen that exists changes hands; nothing is allocated and
         * nothing is drawn.
         *
         * The console comes up long before there are slots and its screen
         * is the one the boot report is written on.  Whoever is focused
         * when the slots appear has been writing to that screen all along,
         * so it is theirs - and saying otherwise is not a bookkeeping
         * detail: going back to that slot would then make it a screen it
         * had never used, which is to say a blank one, with the boot report
         * filed under a slot nobody had been looking at.
         */
        s_screens[want] = s_screens[s_active];
        s_screen_up[want] = true;
        s_screen_up[s_active] = false;
        memset(&s_screens[s_active], 0, sizeof(s_screens[s_active]));
        s_active = want;
    }
    ag_console_unlock();
    return AG_OK;
}

ag_err_t ag_console_bind_task(int slot)
{
    const ag_port_task_t me = ag_port_task_self();

    ag_console_lock();
    /* Unbind first, so a second call replaces rather than duplicates. */
    for (int i = 0; i < CON_BINDS; i++) {
        if (s_bind[i].task == me) {
            s_bind[i].task = NULL;
        }
    }
    if (slot < 0) {
        ag_console_unlock();
        return AG_OK;
    }

    const int want = screen_index(slot);
    if (want < 0) {
        ag_console_unlock();
        return -AG_EINVAL;
    }
    /* The screen has to exist before anything writes to it. */
    if (ensure_screen(want) != AG_OK) {
        ag_console_unlock();
        return -AG_ENOMEM;
    }

    for (int i = 0; i < CON_BINDS; i++) {
        if (s_bind[i].task == NULL) {
            if (s_bind[i].q == NULL) {
                s_bind[i].q = ag_port_queue_new(CON_SLOT_QUEUE,
                                                   sizeof(ag_event_t));
                if (s_bind[i].q == NULL) {
                    ag_console_unlock();
                    return -AG_ENOMEM;
                }
            }
            s_bind[i].task = me;
            s_bind[i].index = want;
            ag_console_unlock();
            return AG_OK;
        }
    }
    ag_console_unlock();
    return -AG_ENOSPC;
}

ag_err_t ag_console_use_slot(int slot)
{
    const int want = screen_index(slot);
    if (!s_ready || want < 0) {
        return -AG_EINVAL;
    }

    ag_console_lock();
    if (want == s_active) {
        ag_console_unlock();
        return AG_OK;
    }

    if (ensure_screen(want) != AG_OK) {
        ag_console_unlock();
        return -AG_ENOMEM;
    }

    s_active = want;

    /*
     * Everything that draws the console holds a picture of what is on it and
     * sends only what changed, so a switch has to say that all of it did -
     * to the panel, to the framebuffer, and to every terminal on the far end
     * of a wire.
     */
    ag_screen_mark_all_dirty(&s_screens[s_active]);
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        ag_con_endpoint_t *ep = &s_endpoints[i];
        if (ep->used) {
            ag_vtout_mark_all(&ep->out);
        }
    }
    ag_display_console_dirty();
    ag_textpanel_owe_full();
    ag_console_unlock();
    return AG_OK;
}

bool ag_console_ready(void) { return s_ready; }

/* ---------------------------------------------------------------------- */
/* Output                                                                 */
/* ---------------------------------------------------------------------- */

static void sink_to_transport(void *ctx, const char *data, size_t len)
{
    ag_con_endpoint_t *ep = (ag_con_endpoint_t *)ctx;
    if (ep->transport->write != NULL) {
        ep->transport->write(ep->ctx, data, len);
    }
}

static volatile int64_t s_paint_us; /* since when the console's task is low; 0 it is not */
static volatile int64_t s_high_us;  /* until when it paints from above */
static void painting(bool low) /* the console's task alone */
{
    if (low && ag_port_us() >= s_high_us) {
        s_paint_us = ag_port_us();
        ag_port_task_prio_set(NULL, AG_CON_PRIO_PAINT);
    } else if (s_paint_us != 0) {
        ag_port_task_prio_set(NULL, AG_CON_PRIO);
        s_paint_us = 0;
    }
}
void ag_console_paint_watch(void)
{
    const int64_t since = s_paint_us;
    if (s_task != NULL && since != 0 && ag_port_us() - since > AG_CON_PAINT_MS * 1000) {
        s_high_us = ag_port_us() + AG_CON_PAINT_HIGH_MS * 1000ll;
        ag_port_task_prio_set(s_task, AG_CON_PRIO);
    }
}

/* Caller holds the lock. */
static void render_all(void)
{
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        ag_con_endpoint_t *ep = &s_endpoints[i];
        if (!ep->used) {
            continue;
        }
        ag_vtout_take_dirty(&ep->out, &s_screen);
        ag_vtout_flush(&ep->out, &s_screen, sink_to_transport, ep);
    }
    /* Soft (or panel) local fb, while graphics mode has not taken it over. */
    ag_display_render_console(&s_screen);
    /* A panel with no framebuffer takes the same screen as characters. */
    ag_textpanel_render(&s_screen);
    ag_inputpoll_tick();
    ag_screen_clear_dirty(&s_screen);
}

void ag_console_redirect(ag_con_sink_fn sink, void *ctx)
{
    ag_console_lock();
    s_redirect = sink;
    s_redirect_ctx = ctx;
    ag_console_unlock();
}

bool ag_console_redirected(void)
{
    ag_con_sink_fn fn = NULL;
    void          *ctx = NULL;
    ag_console_lock();
    const bool to_file = !ag_proc_out_sink(&fn, &ctx) && s_redirect != NULL;
    ag_console_unlock();
    return to_file;
}

void ag_console_set_live(ag_con_live_fn fn, void *ctx)
{
    ag_console_lock();
    s_live = fn;
    s_live_ctx = ctx;
    ag_console_unlock();
}

/*
 * Where this write goes, and the order of the two questions is the point.
 *
 * A PROCESS'S OWN SINK COMES FIRST.  A node running a program for another node
 * gives that program a sink of its own, so the guest's output - and the
 * loader's lines about it - go down the wire while the board's own shell keeps
 * its screen.  The global redirect below cannot do that: it catches every
 * writer on the board, which for a guest that never ends (a migrated program)
 * means the board never speaks to its own user again.  It did exactly that.
 *
 * The global one stays for what it was written for: the shell redirecting a
 * single command it is itself waiting for, `dir > files.txt`.
 */
static bool sink_for_this_write(ag_con_sink_fn *fn, void **ctx)
{
    if (ag_proc_out_sink(fn, ctx)) {
        return true;
    }
    if (s_redirect != NULL) {
        *fn = s_redirect;
        *ctx = s_redirect_ctx;
        return true;
    }
    return false;
}

void ag_console_write(const char *buf, size_t len)
{
    if (!s_ready || buf == NULL) {
        return;
    }

    ag_console_lock();
    ag_con_sink_fn sink = NULL;
    void          *sink_ctx = NULL;
    if (sink_for_this_write(&sink, &sink_ctx)) {
        sink(sink_ctx, buf, len);
    } else {
        ag_screen_write(write_screen(), buf, len);
    }
    ag_console_unlock();
}

/*
 * A journal line's copy on the console, which waits for the console at most
 * AG_CON_LOG_WAIT_MS and is dropped after that - the journal has the line
 * already, written first.  It waited for ever, and the console's own task
 * holds the console's lock while it paints a row, and a panel's row goes out
 * on a bus under the I/O lock: anything that logged while holding the I/O lock
 * (io.c bringing a bus up, "i2c0 up on ...") waited for the painter, which
 * waited for it.  The CYD hung at boot that way, at SEGAPAD's load, now and
 * then - whenever the painter was mid-row at that moment (9 Nov 2026).
 */
#define AG_CON_LOG_WAIT_MS 100u
static uint32_t s_log_dropped;

void ag_console_write_log(const char *buf, size_t len)
{
    if (!s_ready || buf == NULL || len == 0) {
        return;
    }

    if (s_lock != NULL &&
        !ag_port_mutex_take_recursive(s_lock,
                                      ag_port_ms_to_ticks(AG_CON_LOG_WAIT_MS))) {
        s_log_dropped++;
        return;
    }
    /*
     * A process's own sink takes its journal lines too - the loader's lines
     * about a guest belong with the guest.  `command > file` does not: the
     * file is the command's output, and the journal is not its output.  A
     * line the flash driver logs once a second landed in the middle of
     * `type a > b` and the copy was not a copy (26 Dec 2026).  It goes to the
     * screen, where it would have gone without the `>`.
     */
    ag_con_sink_fn sink = NULL;
    void          *sink_ctx = NULL;
    if (ag_proc_out_sink(&sink, &sink_ctx)) {
        sink(sink_ctx, buf, len);
    } else if (s_live != NULL) {
        /*
         * The prompt leaves the cursor mid-line.  Break away, print the
         * message, then hand the row back to whoever is editing.
         */
        ag_screen_t *sc = write_screen();
        if (sc->cur_x != 0) {
            ag_screen_puts(sc, "\n");
        }
        ag_screen_write(sc, buf, len);
        if (buf[len - 1] != '\n') {
            ag_screen_puts(sc, "\n");
        }
        s_live(s_live_ctx);
    } else {
        ag_screen_write(write_screen(), buf, len);
    }
    ag_console_unlock();
}

void ag_console_puts(const char *s)
{
    if (s != NULL) {
        ag_console_write(s, strlen(s));
    }
}

int ag_console_vprintf(const char *fmt, va_list ap)
{
    char      buf[256];
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);

    if (n <= 0) {
        return n;
    }
    /* vsnprintf reports what it would have written; only what fit is real. */
    const size_t len = ((size_t)n < sizeof(buf)) ? (size_t)n : sizeof(buf) - 1;
    ag_console_write(buf, len);
    return n;
}

int ag_console_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = ag_console_vprintf(fmt, ap);
    va_end(ap);
    return n;
}

uint32_t ag_console_dropped_events(void) { return s_dropped_events; }

void ag_console_sync(void)
{
    if (!s_ready) {
        return;
    }
    ag_console_lock();
    render_all();
    ag_console_unlock();
}

void ag_console_restore_tty(void)
{
    if (!s_ready) {
        return;
    }
    ag_console_lock();
    ag_screen_set_attr(&s_screen, AG_ATTR_DEFAULT);
    ag_screen_set_cursor(&s_screen, true);
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        if (s_endpoints[i].used) {
            /* Next flush emits ?25h even if we already thought it was shown. */
            s_endpoints[i].out.cursor_visible = false;
        }
    }
    ag_console_unlock();
}

/* ---------------------------------------------------------------------- */
/* Input                                                                  */
/* ---------------------------------------------------------------------- */

/* When something last arrived from a person.  Zero at boot means "at boot",
 * which is the right answer: the machine has been idle since it started. */
static uint32_t s_last_input_ms;

static void publish(const ag_event_t *ev)
{
    ag_event_t stamped = *ev;
    stamped.ts = (ag_time_t)ag_port_us();

    /*
     * Somebody is there.  Recorded before the hotkey filter below, because
     * Ctrl+C and Ctrl+\ are somebody being there as much as any other key -
     * and this is the one clock the idle timer in src/core/powerctl.c has.
     *
     * Every kind of input arrives through here, including what a touchscreen
     * driver and a pad injects, which is why it is one line rather than one per
     * source.
     */
    s_last_input_ms = now_ms();

    /*
     * The supervisor gets first look.  It must be quick - this runs on the
     * console task, and a console that is busy is a console that stops reading
     * input - so it notes what to do and does it on its own task.
     */
    if (s_hotkeys != NULL && s_hotkeys(&stamped)) {
        return;
    }

    if (stamped.type == AG_EV_KEY_DOWN) {
        s_mods = stamped.key.mods;
        if (stamped.key.keycode < 256u) {
            const uint16_t k = stamped.key.keycode;
            s_key_down[k >> 3] |= (uint8_t)(1u << (k & 7u));
            s_key_stamp[k] = now_ms();
        }
    } else if (stamped.type == AG_EV_KEY_UP) {
        if (stamped.key.keycode < 256u) {
            const uint16_t k = stamped.key.keycode;
            s_key_down[k >> 3] &= (uint8_t)~(1u << (k & 7u));
        }
    }

    /*
     * Dropping the newest, not the oldest.  Losing the head of a burst
     * silently rewrites what the user typed - "delete foo" arriving as
     * "lete foo" is a different command, and could have been a worse one.
     * Losing the tail leaves a visibly truncated line that can be fixed.
     *
     * This should not happen: pump_endpoint only reads what the queue can
     * hold.  The counter exists so that if it ever does, it is visible.
     */
    if (!ag_port_queue_send(s_events, &stamped, 0)) {
        s_dropped_events++;
    }
}

/* Tells the sender to stop while the queue is filling, and to go on once it has
 * drained.  Two thresholds rather than one, so a queue hovering at the limit does
 * not turn into a stream of XOFF and XON. */
static void update_flow(ag_con_endpoint_t *ep, uint32_t space)
{
    if (ep->transport->write == NULL) {
        return;
    }

    if (!ep->paused && space <= AG_CON_EVENT_QUEUE / 2) {
        const char stop = AG_CON_XOFF;
        ep->transport->write(ep->ctx, &stop, 1);
        ep->paused = true;
    } else if (ep->paused && space >= (AG_CON_EVENT_QUEUE * 3) / 4) {
        const char go = AG_CON_XON;
        ep->transport->write(ep->ctx, &go, 1);
        ep->paused = false;
    }
}

/*
 * Release an endpoint: call its transport `close` (to shut a socket) and free
 * the slot.  Under the console lock so it does not race attach or the render.
 * The close hook is called after the slot is marked free, so a transport that
 * frees its own ctx in close cannot have the console touch it again.
 */
static void detach_endpoint(ag_con_endpoint_t *ep)
{
    ag_console_lock();
    if (!ep->used) {
        ag_console_unlock();
        return;
    }
    const ag_con_transport_t *t = ep->transport;
    void                     *ctx = ep->ctx;
    memset(ep, 0, sizeof(*ep)); /* clears `used` */
    ag_console_unlock();

    if (t->close != NULL) {
        t->close(ctx);
    }
}

/* Returns how many bytes were taken from the port, so the caller knows whether
 * there is more to do before it goes back to sleep. */
static int32_t pump_endpoint(ag_con_endpoint_t *ep)
{
    uint8_t chunk[AG_CON_READ_CHUNK];

    if (ep->transport->read == NULL) {
        return 0;
    }

    /*
     * Backpressure: never read more bytes than the event queue can accept,
     * since one byte can produce one event.  What is not read stays in the
     * transport's own buffer, which is where it is safe - and the sender is told
     * to stop before that buffer is the only thing holding the line.
     */
    const uint32_t space = ag_port_queue_space(s_events);
    update_flow(ep, space);
    if (space == 0) {
        return 0;
    }
    size_t want = sizeof(chunk);
    if ((size_t)space < want) {
        want = (size_t)space;
    }

    const int32_t n = ep->transport->read(ep->ctx, chunk, want);
    if (n < 0) {
        /* The endpoint has gone (a telnet client hung up).  Detach it here, on
         * the console task, so no other task races the endpoint array. */
        detach_endpoint(ep);
        return 0;
    }
    for (int32_t i = 0; i < n; i++) {
        ag_event_t ev;
        if (ag_vtin_feed(&ep->in, chunk[i], &ev)) {
            /* The decoder counts in cells because the terminal does; above
             * here a pointer is measured in pixels (ABI 0.42). */
            ag_input_to_pixels(&ev);
            publish(&ev);
        }
    }

    if (n > 0) {
        ep->last_byte_ms = now_ms();
    } else if (ag_vtin_busy(&ep->in) &&
               (now_ms() - ep->last_byte_ms) >= AG_CON_ESC_IDLE_MS) {
        ag_event_t ev;
        if (ag_vtin_idle(&ep->in, &ev)) {
            publish(&ev);
        }
    }
    return n;
}

void ag_console_flush_input(void)
{
    if (!s_ready) {
        return;
    }
    ag_event_t drop;
    while (ag_port_queue_recv(s_events, &drop, 0)) {
    }
    memset(s_key_down, 0, sizeof(s_key_down));
}

uint16_t ag_console_mods(void) { return s_mods; }

bool ag_console_inject_event(const ag_event_t *ev)
{
    if (!s_ready || ev == NULL || s_events == NULL) {
        return false;
    }
    if (ev->type == AG_EV_NONE) {
        return false;
    }
    /*
     * False when there is no room, rather than an event dropped inside
     * publish() with true said all the same.  A driver with a queue of its own
     * keeps the event and offers it again: keys pasted on the phone into the
     * pad stand-in's keyboard came down faster than the shell ran the lines
     * they made, and the start of every line after the first was gone (CYD,
     * 7 Nov 2026).  Two slots, so a press is never let in without room for
     * its release.
     */
    if (ag_port_queue_space(s_events) < 2u) {
        return false;
    }
    publish(ev);
    return true;
}

uint32_t ag_console_idle_ms(void)
{
    return (uint32_t)(now_ms() - s_last_input_ms);
}

bool ag_console_read_event(ag_event_t *ev, uint32_t timeout_ms)
{
    if (!s_ready || ev == NULL) {
        return false;
    }
    const ag_port_ticks_t ticks = (timeout_ms == UINT32_MAX)
                                 ? AG_PORT_FOREVER
                                 : ag_port_ms_to_ticks(timeout_ms);

    /*
     * A bound task reads its own queue and nothing else - not even when
     * its slot is the one in front.  Two readers of one queue do not take
     * turns, they take a character each, and that is a bug you can type.
     * Whoever is in front feeds it with ag_console_post_to_slot.
     */
    const int b = bind_of_self();
    if (b >= 0) {
        return ag_port_queue_recv(s_bind[b].q, ev, ticks);
    }
    /*
     * A guest from the wire reads what the wire brought it and nothing else.
     * Not the board's own queue: the keyboard here belongs to whoever is in
     * front at this end, and the guest's user is at the other.
     */
    if (s_wire_pid != 0 && s_wire_q != NULL && ag_proc_self() == s_wire_pid) {
        return ag_port_queue_recv(s_wire_q, ev, ticks);
    }
    if (ticks != 0) {
        ag_display_text_wanted();
    }
    return ag_port_queue_recv(s_events, ev, ticks);
}

ag_err_t ag_console_wire_owner(ag_pid_t pid)
{
    if (!s_ready) {
        return -AG_ENODEV;
    }
    ag_console_lock();
    if (pid != 0 && s_wire_q == NULL) {
        s_wire_q = ag_port_queue_new(CON_SLOT_QUEUE, sizeof(ag_event_t));
        if (s_wire_q == NULL) {
            ag_console_unlock();
            return -AG_ENOMEM;
        }
    }
    if (pid == 0 && s_wire_q != NULL) {
        /* Nothing of the last guest's is left for the next one to read. */
        ag_event_t drop;
        while (ag_port_queue_recv(s_wire_q, &drop, 0)) {
        }
    }
    s_wire_pid = pid;
    ag_console_unlock();
    return AG_OK;
}

bool ag_console_wire_owned_by(ag_pid_t pid)
{
    return pid != 0 && pid == s_wire_pid;
}

bool ag_console_post_to_wire(const ag_event_t *ev)
{
    if (!s_ready || ev == NULL || s_wire_pid == 0 || s_wire_q == NULL) {
        return false;
    }
    if (ev->type == AG_EV_NONE) {
        return false;
    }
    return ag_port_queue_send(s_wire_q, ev, 0);
}

bool ag_console_post_to_slot(int slot, const ag_event_t *ev)
{
    if (!s_ready || ev == NULL) {
        return false;
    }

    const int want = screen_index(slot);
    for (int i = 0; i < CON_BINDS; i++) {
        if (s_bind[i].task != NULL && s_bind[i].index == want &&
            s_bind[i].q != NULL) {
            return ag_port_queue_send(s_bind[i].q, ev, 0);
        }
    }
    return false; /* nothing is listening there */
}

bool ag_console_key_pressed(uint16_t keycode)
{
    if (!s_ready || keycode >= 256u) {
        return false;
    }
    /* Drain so a game poll loop does not fill the queue; sticky already set
     * in publish() for each KEY_DOWN. */
    ag_event_t drop;
    while (ag_console_read_event(&drop, 0)) {
    }
    const uint32_t now = now_ms();
    if ((s_key_down[keycode >> 3] & (uint8_t)(1u << (keycode & 7u))) == 0) {
        return false;
    }
    if ((now - s_key_stamp[keycode]) > AG_KEY_STICKY_MS) {
        s_key_down[keycode >> 3] &= (uint8_t)~(1u << (keycode & 7u));
        return false;
    }
    return true;
}

bool ag_console_peek_event(ag_event_t *ev)
{
    if (!s_ready) {
        return false;
    }

    /* A caller that only wants the answer still needs somewhere for the copy. */
    ag_event_t scratch;
    return ag_port_queue_peek(s_events, (ev != NULL) ? ev : &scratch, 0);
}

int32_t ag_console_getch(uint32_t timeout_ms)
{
    const uint32_t deadline = now_ms() + timeout_ms;

    for (;;) {
        ag_event_t ev;
        const uint32_t remaining =
            (timeout_ms == UINT32_MAX)
                ? UINT32_MAX
                : ((now_ms() < deadline) ? (deadline - now_ms()) : 0);

        if (!ag_console_read_event(&ev, remaining)) {
            return -1;
        }
        /*
         * Being asked to stop is an answer to "give me a key": a read that went
         * on waiting would be exactly the hang the request is trying to end.
         */
        if (ev.type == AG_EV_QUIT) {
            return -AG_EKILLED;
        }
        /*
         * A byte in the active code page, not a code point: this is what an
         * application puts on the screen or into a file, and both are bytes.
         * A character the page cannot represent is not delivered at all - it
         * would have to become either a wrong byte or two bytes behaving as two
         * characters, and both are worse than nothing arriving.
         */
        if (ev.type == AG_EV_KEY_DOWN && ev.key.unicode != 0) {
            const int32_t byte =
                ag_cp_from_unicode(ag_cp_active(), ev.key.unicode);
            if (byte >= 0) {
                return byte;
            }
        }
        if (timeout_ms != UINT32_MAX && now_ms() >= deadline) {
            return -1;
        }
    }
}

int32_t ag_console_readline(char *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return -AG_EINVAL;
    }

    size_t n = 0;
    buf[0] = '\0';

    for (;;) {
        ag_event_t ev;
        if (!ag_console_read_event(&ev, UINT32_MAX)) {
            continue;
        }
        if (ev.type == AG_EV_QUIT) {
            return -AG_EKILLED;
        }
        if (ev.type != AG_EV_KEY_DOWN) {
            continue;
        }

        if (ev.key.mods & AG_MOD_CTRL) {
            if (ev.key.keycode == AG_KEY_C) {
                return -AG_EKILLED;
            }
            continue;
        }

        if (ev.key.keycode == AG_KEY_ENTER) {
            break;
        }
        if (ev.key.keycode == AG_KEY_BACKSPACE) {
            if (n > 0) {
                n--;
                ag_console_puts("\b \b");
            }
            continue;
        }

        /* Plain ASCII only; a confirmation prompt has no use for more. */
        if (ev.key.unicode >= 0x20 && ev.key.unicode < 0x7f && n + 1 < len) {
            buf[n++] = (char)ev.key.unicode;
            ag_console_write(&buf[n - 1], 1);
        }
    }

    buf[n] = '\0';
    return (int32_t)n;
}

/* ---------------------------------------------------------------------- */

static void console_task(void *arg)
{
    (void)arg;

    for (;;) {
        /*
         * Read until the ports are empty rather than one chunk a tick.  One chunk
         * a tick is 64 bytes every 10 ms - 6.4 KB a second, which is *below* the
         * line rate at 115200 baud: a burst then overran the port's buffer and
         * lost bytes, which showed up as a file arriving through recv with a hole
         * in it.  Bounded so that a stuck endpoint cannot keep this task from
         * rendering, and it stops as soon as there is nothing left, so an idle
         * console costs exactly what it did before.
         */
        for (int round = 0; round < AG_CON_DRAIN_ROUNDS; round++) {
            int32_t taken = 0;
            for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
                if (s_endpoints[i].used) {
                    taken += pump_endpoint(&s_endpoints[i]);
                }
            }
            if (taken <= 0) {
                break;
            }
        }

        /*
         * Unconditional: a flush with nothing pending emits nothing, and the
         * cursor can move without any cell changing.
         */
        painting(true);
        ag_console_lock();
        render_all();
        ag_console_unlock();
        painting(false);

        ag_port_task_delay(ag_port_ms_to_ticks(AG_CON_TICK_MS));

        /* Asked to make way for a painter whose stack is elsewhere
         * (ag_console_place): end here, between two paints, holding nothing. */
        if (s_painter_stop) {
            s_painter_gone = true;
            ag_port_task_delete(NULL);
        }
    }
}

ag_err_t ag_console_init(uint16_t cols, uint16_t rows)
{
    if (s_ready) {
        return AG_OK;
    }

    const size_t need = ag_screen_memsize(cols, rows);
    void *mem = screen_alloc(need);
    if (mem == NULL) {
        return -AG_ENOMEM;
    }

    s_active = 0;
    const ag_err_t err = ag_screen_init(&s_screens[0], mem, need, cols, rows);
    s_screen_up[0] = (err == AG_OK);
    if (err != AG_OK) {
        ag_place_free("console", mem);
        return err;
    }

    s_lock = ag_port_mutex_new_recursive();
    s_events = ag_port_queue_new(AG_CON_EVENT_QUEUE, sizeof(ag_event_t));
    if (s_lock == NULL || s_events == NULL) {
        ag_place_free("console", mem);
        return -AG_ENOMEM;
    }

    s_ready = true;

    /*
     * The console task lives on the system core: the application core is
     * meant to stay free for the application.  Its stack goes to PSRAM where
     * there is some (8 Oct 2026): it paints text, and nothing it does wants
     * internal memory held for the life of the board.
     *
     * [stacks] console cannot be in force yet - this runs in the console
     * stage, three stages before any file is read - so the size asked for is
     * the default and ag_console_place() asks again afterwards.
     */
    const size_t stack =
        ag_cfg_bytes(ag_sysconfig(), "stacks.console", AG_CON_STACK);
    if (!ag_place_task("console", console_task, "ag_con", stack, NULL, AG_CON_PRIO, 0,
                       (void **)&s_task, &s_task_kind)) {
        s_ready = false;
        ag_place_free("console", mem);
        return -AG_ENOMEM;
    }
    s_task_bytes = (uint32_t)stack;

    return AG_OK;
}

/*
 * After the configuration is read (ag_place_configure), the console moves to
 * where [memory] console says and takes the stack [stacks] console asks for -
 * it was made in the console stage, before any file could be read, by the
 * default.  The screens are copied under the lock; the painter is asked to end
 * between two paints and a new one is started with its stack in the new place,
 * never two at once (two painters hung the CYD's console once, 29 Sep 2026).
 *
 * A size is the one thing here that is worth a restart on its own: a stack is
 * handed out for the life of the task, and a board with a small heap has no
 * other way to get the unused part of it back than a line in a file.
 */
void ag_console_place(void)
{
    if (!s_ready) {
        return;
    }
    const ag_place_kind_t want = ag_place_first("console");
    const size_t stack =
        ag_cfg_bytes(ag_sysconfig(), "stacks.console", AG_CON_STACK);

    ag_console_lock();
    for (int i = 0; i < CON_SCREENS; i++) {
        if (!s_screen_up[i]) {
            continue;
        }
        ag_screen_t *const s = &s_screens[i];
        void *const        old = (void *)s->dirty; /* the block's start */
        const bool old_slow = ag_port_ptr_is_slow(old);
        if ((want == AG_PLACE_PSRAM) == old_slow) {
            continue;
        }
        const size_t need = ag_screen_memsize(s->cols, s->rows);
        uint8_t *const nm = (uint8_t *)ag_place_alloc("console", need);
        if (nm == NULL) {
            continue;
        }
        if (ag_port_ptr_is_slow(nm) == old_slow) {
            ag_place_free("console", nm); /* nothing better to be had */
            continue;
        }
        memcpy(nm, old, need);
        s->cells = (ag_cell_t *)(nm + ((uint8_t *)s->cells - (uint8_t *)old));
        s->dirty = (uint32_t *)nm;
        ag_place_free("console", old);
    }
    ag_console_unlock();

    const bool move = (want != s_task_kind && want != AG_PLACE_NONE);
    const bool resize = ((uint32_t)stack != s_task_bytes);
    if (!move && !resize) {
        return;
    }
    s_painter_gone = false;
    s_painter_stop = true;
    for (int waited = 0; !s_painter_gone && waited < 100; waited++) {
        ag_port_task_delay(ag_port_ms_to_ticks(5));
    }
    s_painter_stop = false;
    if (!s_painter_gone) {
        ag_log(AG_LOG_WARN, "console", "the painter did not stop; it stays");
        return;
    }
    if (ag_place_task("console", console_task, "ag_con", stack, NULL, AG_CON_PRIO, 0,
                      (void **)&s_task, &s_task_kind)) {
        s_task_bytes = (uint32_t)stack;
        return;
    }
    /*
     * No painter at all is worse than a stack that is too big, so the size
     * it had is the second attempt: `mem /t` will show the old one and the
     * journal says why.
     */
    if (resize && ag_place_task("console", console_task, "ag_con",
                                s_task_bytes, NULL, AG_CON_PRIO, 0, (void **)&s_task,
                                &s_task_kind)) {
        ag_log(AG_LOG_WARN, "console",
               "no room for %u bytes of stack; the old size stays",
               (unsigned)stack);
        return;
    }
    ag_log(AG_LOG_ERROR, "console", "no room for a new painter");
    return;
}

/*
 * A new grid, with the old picture carried over.
 *
 * The size the console starts at is a build option because the console exists
 * three stages before anything has read a file off the flash.  This is how it
 * changes afterwards, once SYSTEM.CFG can be read and the panel has said how
 * much glass it has - so a board that gets a different display plugged into it
 * is a line in a file, not a rebuild.
 *
 * The overlap is copied rather than cleared, because the boot report is on
 * that screen and it is the one screenful most worth keeping.  When the new
 * grid is shorter, the rows copied are the ones ending at the cursor: that is
 * what a terminal does when its window is dragged smaller, and it keeps the
 * newest output rather than the oldest.
 */
ag_err_t ag_console_resize(uint16_t cols, uint16_t rows)
{
    if (!s_ready) {
        return -AG_ENODEV;
    }
    if (cols == 0 || rows == 0 || cols > AG_SCREEN_MAX_COLS ||
        rows > AG_SCREEN_MAX_ROWS) {
        return -AG_EINVAL;
    }
    if (cols == s_screen.cols && rows == s_screen.rows) {
        return AG_OK;
    }

    ag_console_lock();

    /*
     * Every screen that exists, not only the one being looked at: a slot
     * left at eighty columns while the console moved to forty would come
     * back the next time it was focused and hand the panel a picture of the
     * wrong shape.  The one on view keeps its content (that is what
     * recreate is for); the others are of no interest to anybody yet, so
     * they are simply remade at the new size.
     */
    void *old = NULL;
    for (int i = 0; i < CON_SCREENS; i++) {
        if (!s_screen_up[i] && i != s_active) {
            continue;
        }
        const size_t need = ag_screen_memsize(cols, rows);
        void *mem = screen_alloc(need);
        if (mem == NULL) {
            ag_console_unlock();
            return -AG_ENOMEM;
        }
        ag_screen_t    next;
        const ag_err_t err = ag_screen_recreate(&next, mem, need, cols, rows,
                                                &s_screens[i]);
        if (err != AG_OK) {
            ag_console_unlock();
            ag_place_free("console", mem);
            return err;
        }
        void *was = s_screens[i].dirty;
        s_screens[i] = next;
        s_screen_up[i] = true;
        if (i == s_active) {
            old = was;
        } else {
            ag_place_free("console", was);
        }
    }

    /*
     * Every endpoint is told the whole terminal again, not just the rows: a
     * VT100 showing eighty columns has to be cleared, or the right-hand half
     * of the old picture stays there for ever with nothing ever writing to it.
     */
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        ag_con_endpoint_t *ep = &s_endpoints[i];
        if (!ep->used) {
            continue;
        }
        ag_vtout_init(&ep->out);
        ag_vtout_hello(&ep->out, sink_to_transport, ep);
        ag_vtout_mark_all(&ep->out);
    }

    ag_console_unlock();
    ag_place_free("console", old);
    return AG_OK;
}

ag_err_t ag_console_attach(const ag_con_transport_t *transport, void *ctx)
{
    if (transport == NULL) {
        return -AG_EINVAL;
    }

    ag_console_lock();
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        ag_con_endpoint_t *ep = &s_endpoints[i];
        if (ep->used) {
            continue;
        }

        memset(ep, 0, sizeof(*ep));
        ep->transport = transport;
        ep->ctx = ctx;
        ag_vtin_init(&ep->in);
        ag_vtout_init(&ep->out);
        ag_vtout_hello(&ep->out, sink_to_transport, ep);
        ep->last_byte_ms = now_ms();
        ep->used = true;

        ag_console_unlock();
        return AG_OK;
    }
    ag_console_unlock();

    return -AG_ENFILE;
}

void ag_console_detach(void *ctx)
{
    ag_con_endpoint_t *found = NULL;

    ag_console_lock();
    for (int i = 0; i < AG_CON_MAX_ENDPOINTS; i++) {
        if (s_endpoints[i].used && s_endpoints[i].ctx == ctx) {
            found = &s_endpoints[i];
            break;
        }
    }
    ag_console_unlock();

    /* detach_endpoint re-locks and re-checks `used`, so a concurrent detach of
     * the same endpoint is harmless. */
    if (found != NULL) {
        detach_endpoint(found);
    }
}
