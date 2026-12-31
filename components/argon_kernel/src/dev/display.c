/*
 * ArgonOS - soft local display: RGB565 front + optional back buffer.
 *
 * Front is what QEMU / fb0 / the console present.  While graphics is acquired
 * and a back buffer exists, apps draw there; flush/swap copy to front and kick
 * the QEMU RGB window.  Full-frame kicks do not wait on ENA (dropping a frame
 * is fine).  A smaller kick waits so it cannot replace an in-flight full blit
 * and leave the SDL window half-painted.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/display.h>

#include <stdio.h>
#include <string.h>

#include <argon/board.h>
#include <argon/console.h>
#include <argon/device.h>
#include <argon/draw.h>
#include <argon/log.h>
#include <argon/noderdev.h>
#include <argon/path.h>
#include <argon/proc.h>
#include <argon/session.h>
#include <argon/vfs.h>

#include "dev/font8x16.h"
#include <argon/port/mem.h>
#include <argon/port/panel.h>
#include <argon/port/time.h>

#include <argon/port/task.h>

/* Match the text console: 80×25 cells at 8×16 px. */
#define AG_DISPLAY_DEFAULT_W 640
#define AG_DISPLAY_DEFAULT_H 400
/* How many display drivers one present can fan out to.  Two is already
 * generous - a panel and a remote screen - and the list is walked under the
 * device lock and then blitted without it (see driver_present_blit). */
#define AG_DISPLAY_MAX       4
#define AG_DISPLAY_MAX_W     800
#define AG_DISPLAY_MAX_H     480

/* CGA / BIOS text colours as RGB565. */
static const uint16_t k_cga565[16] = {
    0x0000, /* black        */
    0x0015, /* blue         */
    0x0540, /* green        */
    0x0555, /* cyan         */
    0xA800, /* red          */
    0xA815, /* magenta      */
    0xAAA0, /* brown        */
    0xAD55, /* light grey   */
    0x52AA, /* dark grey    */
    0x52BF, /* light blue   */
    0x57EA, /* light green  */
    0x57FF, /* light cyan   */
    0xFAAA, /* light red    */
    0xFABF, /* light magenta*/
    0xFFE0, /* yellow       */
    0xFFFF, /* white        */
};

static uint16_t *s_front; /* presented: QEMU FB or owned PSRAM          */
static uint16_t *s_back;  /* draw target while acquired; NULL = single */
static uint16_t *s_draw;  /* s_back while acquired with DB, else front */

/*
 * No surface of our own: the panel is driven by a loadable driver and every
 * application brings its own pixels (gfx->present, ABI 0.31).
 *
 * [display] driver = panel.  For a machine where a shared framebuffer is a
 * luxury rather than a given - 320x240 in RGB565 is 150 KB and this board has
 * 320 KB of SRAM in total - and where the applications that want the screen
 * want it in their own shape anyway.
 *
 * s_front stays NULL.  The soft primitives used to draw nothing here; since
 * 8 Oct 2026 they are written into a list and played back a strip at a time
 * on flush, straight to the drivers (br_render), so an application made of
 * rectangles and text has a picture with no frame anywhere on the board.
 */
static bool s_surfaceless;
/* Said once per acquire; see the surfaceless branch of gfx_flush. */
static bool s_warned_surfaceless;
static bool s_shim_seen; /* the caller has handed over pixels at least once */
static uint16_t *s_snap;  /* last released graphics frame, for gfxdump */
static uint16_t  s_w;
static uint16_t  s_h;
static uint32_t  s_stride; /* bytes per row */
static bool      s_ready;
static bool      s_acquired;
/*
 * TRUE WHILE A NEIGHBOUR IS DRAWING ON THIS GLASS.
 *
 * Not the same thing as acquired: nothing on THIS board has taken the screen,
 * the pixels arrive over a wire (noderdev's glass_lend).  But the console
 * does not know that, so it went on blitting its text over a picture it had
 * never heard of - and on the board in front of Maxim the pedal's panel was
 * replaced by a console the moment anything printed a line (11 Nov 2026).
 * The text keeps scrolling in memory and goes out of the serial port; it
 * simply stops being painted over somebody else's picture.
 */
static bool      s_lent;
/*
 * Whose turn comes with their focus: those the screen was taken from by force,
 * and those who asked for it from a slot nobody is looking at.  Several, since
 * two graphical programs in two slots are two of them; one was remembered
 * here, and the first of the two was refused its screen on the way back.
 */
#define AG_WAITING_MAX 6
static ag_pid_t  s_waiting[AG_WAITING_MAX]; /* AG_PID_KERNEL: a free place */
/*
 * WHOSE PICTURE IS NOT IN OUR MEMORY.
 *
 * A program that hands its own pixels over (gfx_present) goes past the
 * framebuffer, which goes on holding what was there before it: the console.
 * Showing "the last frame" from there when it let go put a screen of old text
 * on the glass for as long as the next program took to load (31 Dec 2026).
 * Its last picture is on the glass already, and nowhere else.
 */
static bool      s_direct;                       /* the owner's */
static bool      s_waiting_direct[AG_WAITING_MAX]; /* and of those who wait */
/*
 * THE LAST PICTURE STAYS while one graphical program gives way to another.
 *
 * Between a launcher letting go of the glass and its program taking it - an
 * image being loaded, seconds of it - and again on the way back, the screen
 * was nobody's, and the console painted itself there: a flash of text at each
 * end of every program (31 Dec 2026).  So text waits while the slot still has
 * a program in it, unless one has printed something and then waits for a key,
 * or has not taken the screen for AG_OVER_TEXT_US: that is a text program, and
 * it is to be read.
 */
#define AG_OVER_TEXT_US 2000000ll
static volatile bool s_over;
static int           s_over_slot;
static uint32_t      s_over_gen;     /* the console's text as it was; 0, not looked at yet */
static int64_t       s_over_text_us; /* since when there is something new to read; 0, nothing */
/* its image is still being read, which is seconds: what is printed meanwhile
 * is not its own, and is not counted */
static volatile ag_pid_t s_over_loading = AG_PID_KERNEL;
static ag_pid_t  s_owner = AG_PID_KERNEL;
static bool      s_have_snap;
static bool      s_front_owned; /* false when front is QEMU's dedicated FB */
static uint32_t  s_console_gen;
static int16_t   s_caret_col = -1; /* last inverted console cell, or -1 */
static int16_t   s_caret_row = -1;


static ag_device_t *s_dev;
static bool      s_panel; /* false when this machine has no panel     */
static bool      s_screen_on = true; /* ag_display_power                  */

static size_t fb_bytes(void)
{
    return (size_t)s_stride * (size_t)s_h;
}

/* ---------------------------------------------------------------------- */

/*
 * Present rows y .. y+h of the framebuffer.
 *
 * Rows, not rectangles, and that is the whole point: a panel is handed a
 * *tightly packed* bitmap of exactly the region being updated, and a
 * framebuffer is only tightly packed when the region spans full rows.  For
 * anything narrower the panel reads w*h pixels straight from the pointer and
 * paints the top-left corner of the frame into the region - which is not
 * theoretical, it looked like console text reappearing in the middle of the
 * screen in diagonal bands.
 *
 * A caller that touched a narrow rectangle therefore still gets its rows
 * presented whole.  The extra columns cost nothing on this side: they are read
 * by the panel, while the copy the guest pays for stays narrow.
 */
/*
 * The other kind of panel: one that has no framebuffer and is driven by a
 * loadable module (ABI 0.30, ag_display_ops_t::blit_rect).
 *
 * Only while an application holds the display.  The rest of the time such a
 * panel is showing the console, which reaches it as characters by a different
 * road entirely (src/dev/textpanel.c) - pushing this surface at it as well
 * would be two things drawing the same glass, and the smaller one would win
 * every tenth of a second.
 *
 * The device is looked up rather than remembered for the reason textpanel.c
 * gives: the driver is loadable and a remembered pointer outlives it by
 * exactly one frame.
 */
/* The display drivers that take rectangles, one entry per table; see the
 * walk in driver_present_blit for why it is locked and the calls are not. */
static unsigned collect_drivers_walk(const ag_display_ops_t *ops[AG_DISPLAY_MAX]);

/*
 * The walk below, kept and handed out again while the registry has not
 * changed.
 *
 * Walked on every present, it was the dearest part of one: by index, each
 * index a scan of the whole table with the names copied out, then the device
 * found again by name - 90 to 150 us of every call on the CYD while MD's
 * drawer sent its rows two at a time, more than the panel driver spent on the
 * bits (30 Oct 2026).  The registry says when it changes (ag_dev_generation),
 * and nothing but a change can make the answer different.
 */
static unsigned collect_drivers(const ag_display_ops_t *ops[AG_DISPLAY_MAX])
{
    static const ag_display_ops_t *s_ops[AG_DISPLAY_MAX];
    static unsigned                s_n;
    static volatile uint32_t       s_gen;
    static volatile bool           s_have;

    /*
     * Unchanged since the list was made: the list, without the lock.  The
     * registry's lock is a recursive mutex and taking and giving it was 3400
     * cycles of every call - more than the rest of the kernel's part of a
     * present (30 Oct 2026).  It bought nothing a reader here can use: the
     * lock is let go before any driver is called, so a registration landing
     * just after this read is one the locked version would have missed too.
     * The list is written before s_have and s_gen under the lock below, so a
     * matching generation here is a whole list.
     */
    if (s_have && ag_dev_generation() == s_gen) {
        const unsigned n = s_n;
        for (unsigned k = 0; k < n; k++) {
            ops[k] = s_ops[k];
        }
        return n;
    }

    /* Under the registry's lock, which is the lock a registration takes:
     * the generation cannot move between reading it and using the list. */
    ag_dev_lock_hold();
    const uint32_t gen = ag_dev_generation();
    if (!s_have || gen != s_gen) {
        s_n = collect_drivers_walk(s_ops);
        __sync_synchronize(); /* the list before what says it is whole */
        s_gen = gen;
        s_have = true;
    }
    const unsigned n = s_n;
    for (unsigned k = 0; k < n; k++) {
        ops[k] = s_ops[k];
    }
    ag_dev_lock_release();
    return n;
}

static unsigned collect_drivers_walk(const ag_display_ops_t *ops[AG_DISPLAY_MAX])
{
    unsigned n = 0;

    ag_dev_lock_hold();
    for (uint32_t i = 0; n < AG_DISPLAY_MAX; i++) {
        ag_devinfo_t info;
        if (ag_dev_info(i, AG_DEV_DISPLAY, &info) != AG_OK) {
            break;
        }
        ag_device_t *dev = ag_dev_find(info.name);
        if (dev == NULL || dev->class_ops == NULL) {
            continue;
        }
        const ag_display_ops_t *o = (const ag_display_ops_t *)dev->class_ops;
        if (!AG_HAS(o, blit_rect) || o->blit_rect == NULL) {
            continue;
        }
        /*
         * ONE TABLE, ONE SCREEN.  blit_rect is called with a zero handle, so
         * a table several devices share cannot tell them apart and draws
         * wherever it draws - the neighbours' screens do (noderdev.c
         * pick_display).  Called once per device, a C3 with two neighbours
         * sent every band to the CYD twice.
         */
        bool seen = false;
        for (unsigned k = 0; k < n; k++) {
            seen = seen || (ops[k] == o);
        }
        if (seen) {
            continue;
        }
        ops[n++] = o;
    }
    ag_dev_lock_release();
    return n;
}

/*
 * Hand one rectangle of pixels to whichever display driver can show them.
 *
 * The registry is held across the call because the vtable lives in a loadable
 * module's arena, and holding it is also what tells the io layer that the pins
 * being written belong to the system rather than to whoever called in - see
 * caller() in src/dev/io.c, which is where a whole frame once went into a single
 * character cell for want of exactly this.
 */
static void driver_present_blit(const ag_blit_t *b)
{
    if (b == NULL || b->px == NULL || b->w == 0 || b->h == 0) {
        return;
    }

    /*
     * Find the display drivers under the lock, then let go of it before the
     * blit - because the blit blocks, and this lock is the whole machine's.
     *
     * A display at the end of a wire takes hundreds of milliseconds to hand a
     * full screen over, and blit_rect sits in that write the whole time.  The
     * device lock is one lock over every device: audio writes take it, the
     * console takes it, everything does.  Held across the blit, it stops the
     * game writing a sound and stops the kernel printing a line for as long as
     * the picture is going out - and with the sender on its own core that is a
     * second core wedged against the first, which is exactly how the board
     * went silent with everything alive and nothing running.
     *
     * The lock is here to walk the device registry safely, and that is all it
     * is needed for.  The pointers it finds stay good afterwards: a display
     * driver is loaded for the length of a session and is not pulled out from
     * under a blit.  So the walk is locked and the writes are not.
     */
    const ag_display_ops_t *ops[AG_DISPLAY_MAX];
    const unsigned n = collect_drivers(ops);

    /* The blit lock, not the registry lock: it carries the same "system is
     * writing" signal to the pin layer but is not the lock audio and the
     * console are waiting on.
     *
     * There is no ag_dev_note_call around these calls, and main had one here
     * before the merge of 23 September 2026.  The note names whoever is
     * holding the REGISTRY when the lock watchdog fires, and it is cleared
     * when that lock is let go - which now happens a few lines above, before
     * any driver is called.  A note here would name a driver in a report
     * about a lock this code is no longer holding. */
    ag_dev_blit_hold();
    for (unsigned k = 0; k < n; k++) {
        ops[k]->blit_rect(0, b);
    }
    ag_dev_blit_release();
}

/*
 * Tell every display driver that an application has taken the screen or let
 * it go (ABI 0.68, ag_display_ops_t::held).  Walked the same way as a blit,
 * and called without the registry held for the same reason.
 */
static void drivers_held(bool held)
{
    /* A surfaceless screen decides by this alone whether to send a picture
     * or the console's text, so when a panel stays text this is the line
     * that says whether it was ever told otherwise. */
    ag_log(AG_LOG_INFO, "display", "screen %s",
           held ? "held by an application" : "let go");
    const ag_display_ops_t *ops[AG_DISPLAY_MAX];
    const unsigned n = collect_drivers(ops);
    for (unsigned k = 0; k < n; k++) {
        if (AG_HAS(ops[k], held) && ops[k]->held != NULL) {
            ops[k]->held(0, held);
        }
    }
}

/*
 * The panel's own size, for a system that has no surface of its own to size.
 *
 * THE DRIVER IS ASKED WITH THE REGISTRY'S LOCK LET GO, like every other call
 * out of this file (collect_drivers says why).  This one asked while holding
 * it, and on a board whose only screen is a NEIGHBOUR'S the question goes out
 * on the wire: the answer comes back on the link's reader, the reader's next
 * frame is the neighbour's device list, registering that list wants the same
 * lock - and the reader stops behind a lock held by the task waiting for the
 * reader.  The wait ends as a timeout, `info` is taken for "this screen
 * cannot say its size", acquire answers -ENODEV, and a program told it has no
 * display draws its knobs as text.  That is exactly what the amplifier did on
 * the Audio Kit with the CYD's glass one wire away (11 Nov 2026).
 */
static bool panel_size(uint16_t *w, uint16_t *h)
{
    const ag_display_ops_t *ops[AG_DISPLAY_MAX];
    const unsigned          n = collect_drivers(ops);

    for (unsigned k = 0; k < n; k++) {
        if (!AG_HAS(ops[k], info) || ops[k]->info == NULL) {
            continue;
        }
        ag_gfxinfo_t gi;
        if (ops[k]->info(0, &gi) != AG_OK || gi.width == 0 || gi.height == 0) {
            continue;
        }
        *w = gi.width;
        *h = gi.height;
        return true;
    }
    return false;
}

static void driver_present_rect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (s_front == NULL || !s_acquired || w <= 0 || h <= 0) {
        return;
    }
    /* The rectangle's own origin, not the framebuffer's - see ag_blit_t. */
    const ag_blit_t b = {
        .px = (const uint8_t *)s_front + (size_t)y * s_stride +
              (size_t)x * sizeof(uint16_t),
        .stride = s_stride,
        .surf_w = s_w,
        .surf_h = s_h,
        .x = (uint16_t)x,
        .y = (uint16_t)y,
        .w = (uint16_t)w,
        .h = (uint16_t)h,
    };
    driver_present_blit(&b);
}

static void panel_present_rect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (s_front == NULL || s_w == 0 || s_h == 0) {
        return;
    }
    /*
     * One choke point for both paths - the panel this port opened and the
     * driver that takes rectangles - so that "the screen is off" is one test
     * rather than one per caller.  Drawing carries on into the framebuffer;
     * only sending it anywhere stops.
     */
    if (!s_screen_on) {
        return;
    }
    if (s_panel) {
        ag_port_panel_present(y, h);
    }
    driver_present_rect(x, y, w, h);
}

static void panel_present_rows(int32_t y, int32_t h)
{
    panel_present_rect(0, y, (int32_t)s_w, h);
}

static void panel_present(void) { panel_present_rows(0, (int32_t)s_h); }

/*
 * Copy draw → front within a rectangle, then present the rows it touched.
 * An empty rectangle after clipping still presents: callers use flush as the
 * "show what I drew" signal, and the QEMU window needs the kick regardless.
 *
 * The rectangle is what makes an emulator affordable: a 320x224 frame is 140 KB
 * to copy against 500 KB for a full 640x400 frame, and this copy is CPU, not
 * DMA.  Only the copy narrows, though - see panel_present_rows for why the
 * presented region cannot.
 */
static void present_rect_to_front(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (s_front == NULL || s_draw == NULL) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > (int32_t)s_w) {
        w = (int32_t)s_w - x;
    }
    if (y + h > (int32_t)s_h) {
        h = (int32_t)s_h - y;
    }
    if (w <= 0 || h <= 0) {
        panel_present();
        return;
    }

    if (s_draw != s_front) {
        if (x == 0 && w == (int32_t)s_w) {
            /* Whole rows are one contiguous run. */
            const size_t off = (size_t)y * s_stride;
            memcpy((uint8_t *)s_front + off, (const uint8_t *)s_draw + off,
                   (size_t)h * s_stride);
        } else {
            const size_t row_bytes = (size_t)w * sizeof(uint16_t);
            for (int32_t row = 0; row < h; row++) {
                const size_t off =
                    (size_t)(y + row) * s_stride + (size_t)x * sizeof(uint16_t);
                memcpy((uint8_t *)s_front + off, (const uint8_t *)s_draw + off,
                       row_bytes);
            }
        }
    }
    panel_present_rect(x, y, w, h);
}

/* Copy draw → front (full frame). No-op when drawing already targets front. */
static void present_draw_to_front(void)
{
    if (s_front == NULL || s_draw == NULL) {
        return;
    }
    if (s_draw != s_front) {
        memcpy(s_front, s_draw, fb_bytes());
    }
    panel_present();
}

/* On success, *out_fb is the panel's own RGB565 buffer (do not free). */
static bool panel_try_attach(uint16_t w, uint16_t h, uint16_t **out_fb)
{
    void *fb = NULL;
    if (!ag_port_panel_open(w, h, &fb)) {
        return false;
    }
    s_panel = true;
    *out_fb = (uint16_t *)fb;
    return true;
}

#define AG_POLY_MAX_VERTS 32

static ag_point_t s_poly[AG_POLY_MAX_VERTS];
static int16_t    s_poly_u[AG_POLY_MAX_VERTS];
static int16_t    s_poly_v[AG_POLY_MAX_VERTS];
static uint8_t    s_poly_uv_on[AG_POLY_MAX_VERTS];
static int        s_poly_n;
static bool       s_poly_active;
static int16_t    s_uv_u;
static int16_t    s_uv_v;
static bool       s_uv_pending;

/* Stateful RGB565 blit (ABI 0.17) — for Argon CC's 6-arg call limit. */
static const void *s_blit_src;
static uint32_t    s_blit_stride;
static int16_t     s_blit_sx;
static int16_t     s_blit_sy;
static uint16_t    s_blit_sw;
static uint16_t    s_blit_sh;

/* Soft-draw clip (ABI 0.16).  Zero size means "whole framebuffer". */
static int16_t  s_clip_x;
static int16_t  s_clip_y;
static uint16_t s_clip_w;
static uint16_t s_clip_h;

static uint16_t rgb_to_565(uint32_t color)
{
    return ag_draw_rgb_to_565(color);
}

static ag_draw_surf_t draw_surf(void)
{
    ag_draw_surf_t s = {
        .pix = s_draw,
        .w = s_w,
        .h = s_h,
        .clip_x = s_clip_x,
        .clip_y = s_clip_y,
        .clip_w = s_clip_w,
        .clip_h = s_clip_h,
    };
    return s;
}

static void fill_rect_raw(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w <= 0 || h <= 0 || s_draw == NULL) {
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_fill_rect(&s, x, y, w, h, c);
}

static void draw_glyph(int32_t x, int32_t y, uint8_t ch, uint16_t fg, uint16_t bg)
{
    ag_draw_surf_t s = draw_surf();
    ag_draw_glyph8x16(&s, x, y, ag_font8x16[ch], fg, bg, 0);
}

/* ---------------------------------------------------------------------- */
/* Drawing with no surface: a list, played back a few rows at a time       */
/* ---------------------------------------------------------------------- */
/*
 * On a display with no framebuffer (`[display] driver = panel`) the soft
 * primitives used to draw into nothing: every one of them refused a NULL
 * surface, so an application made of rectangles and text - the amplifier's
 * panel, the desktop - showed nothing at all on a board that could not spare
 * the 150 KB a 320x240 frame costs.  Only an application that rendered into
 * its own memory and handed it over (gfx->present) had a picture.
 *
 * Now the primitives are written down instead, and `flush` plays them back
 * over the rectangle it names, a strip of a few rows at a time, each strip
 * handed to the display drivers the moment it is drawn.  No frame exists
 * anywhere on the board: the screen at the other end is what assembles one -
 * the phone's page keeps every band on its canvas, a panel keeps its own GRAM.
 * What this costs is the list (a few kilobytes) and one strip.
 *
 * It relies on what flush has always meant: "this rectangle is what I drew".
 * A pixel inside it that nothing in the list paints goes out black, because
 * there is no older picture here to take it from.  An application that fills
 * the background of what it redraws - every one in the tree does, it is how
 * dirty rectangles are drawn - never sees that.
 *
 * Played back in order, so overlaps stack exactly as they would have in a
 * framebuffer, and each operation keeps the clip that was in force when it was
 * made.  A blit keeps its source POINTER, not the pixels: the source has to
 * be alive until the flush, which an application that draws a frame and then
 * flushes it is.  The list is emptied by every flush.
 */
enum {
    BR_FILL = 1,
    BR_STROKE_RECT,
    BR_RRECT,
    BR_PIXEL,
    BR_LINE,
    BR_CIRCLE,
    BR_FCIRCLE,
    BR_CONVEX_FILL,
    BR_CONVEX_STROKE,
    BR_TEXT,
    BR_BLIT,
    BR_ARGB,
    BR_SCALED,
    BR_TILED,
    BR_TEX,
};

typedef struct {
    uint8_t     op;
    uint8_t     pad;
    uint16_t    size; /* of this record with its tail, a multiple of 4 */
    int16_t     bx, by, bw, bh; /* what it can touch, inside its clip      */
    int16_t     cx, cy;         /* the clip it was made under              */
    uint16_t    cw, ch;
    int32_t     a[10];
    const void *src;
    /* then the tail: points, vertices or a string */
} br_rec_t;

#define BR_LIST_BYTES   8192u
#define BR_LIST_MIN     2048u
#define BR_STRIP_BYTES  4096u
#define BR_TEXT_MAX     160u

static uint8_t  *s_br_list;
static uint32_t  s_br_cap;
static uint32_t  s_br_len;
static uint16_t *s_br_strip;
static uint16_t  s_br_rows;
static uint32_t  s_br_lost;   /* operations that did not fit, this list  */
static bool      s_br_moaned;

/*
 * MADE ON THE FIRST PRIMITIVE, NOT AT ACQUIRE (28 Oct 2026).  The strip and the
 * list are 12 KB, and an application that hands over finished pixels with
 * gfx->present never draws a primitive: on the CYD that was the Mega Drive,
 * which needed those 12 KB for the rows it sends.  So acquire only says the
 * list may be made, and the first primitive makes it - once per acquire, so a
 * board without the memory says so once and draws nothing, as before.
 */
static bool s_br_pending;
static void br_take(void);

/* The list exists: flush and swap have something to render. */
static bool br_live(void) { return s_surfaceless && s_br_list != NULL; }

/* A primitive is about to be recorded: the list, made now if it is not yet. */
static bool br_on(void)
{
    if (s_surfaceless && s_br_list == NULL && s_br_pending) {
        s_br_pending = false;
        br_take();
    }
    return br_live();
}

static void br_free(void)
{
    if (s_br_list != NULL) {
        ag_port_free(s_br_list);
    }
    if (s_br_strip != NULL) {
        ag_port_free(s_br_strip);
    }
    s_br_list = NULL;
    s_br_strip = NULL;
    s_br_cap = 0;
    s_br_len = 0;
}

/*
 * INTERNAL MEMORY FIRST FOR BOTH, AND EXTERNAL ONLY IF THERE IS NO CHOICE.
 *
 * These two - a four-kilobyte strip and an eight-kilobyte list - are not
 * storage, they are the drawing's working set: every strip is cleared,
 * written over by every primitive that touches it, and read out again, by a
 * painter that runs continuously while anything on the screen moves.  In
 * external RAM that is a stream through the cache the two cores share, and
 * the other core pays for it.
 *
 * Measured on the pedal, 11 Nov 2026, with the per-sample clock (`gaps`):
 * with the panel drawn, ONE SAMPLE A SECOND took 273-448 us where an
 * ordinary one takes 20 - a core stopped dead, not arithmetic grown dearer -
 * and that was the late block Maxim heard as a crackle.  The same amplifier
 * with `noscreen` went sixty seconds without a single late block, and so did
 * one with the wire flooded by `link ping` and no picture: not the wire, not
 * the link tasks, not flash.  The drawing.
 *
 * Twelve kilobytes of internal memory is a real price on a small board,
 * which is why it was the other way round.  It is the right price: a board
 * with no internal memory to spare still draws, one strip slower, and a
 * board that has it stops interrupting whatever else it is doing.
 */
static void *br_alloc(size_t bytes)
{
    void *p = ag_port_alloc(bytes, AG_MEM_FAST | AG_MEM_BYTE);
    if (p == NULL) {
        p = ag_port_alloc(bytes, AG_MEM_SLOW | AG_MEM_BYTE);
    }
    return p;
}

/*
 * Taken at the first acquire and kept.
 *
 * They used to be given back at every release, and that is a race this layer
 * cannot win: the releasing is done by whoever takes the screen away - the
 * session's task - and the writing by the owner's painting thread on the
 * other core, so leaving a slot freed the list under a painter that was
 * inside it.  The record it was holding became an offset from NULL and the
 * application was killed for writing to address zero.  Sometimes.  Which is
 * why a slot came back on one switch and not the next.
 *
 * Twelve kilobytes, cut from the screen's width, which does not change while
 * the machine runs: what is kept always fits whoever takes the screen next.
 */
static void br_take(void)
{
    if (s_br_list != NULL && s_br_strip != NULL) {
        s_br_len = 0;
        s_br_lost = 0;
        s_br_moaned = false;
        return; /* already there, and the right size */
    }
    br_free();
    if (s_w == 0 || s_h == 0) {
        return;
    }
    uint32_t rows = BR_STRIP_BYTES / ((uint32_t)s_w * sizeof(uint16_t));
    if (rows == 0) {
        rows = 1;
    }
    if (rows > 16u) {
        rows = 16u;
    }
    s_br_strip = (uint16_t *)br_alloc((size_t)s_w * rows * sizeof(uint16_t));
    uint32_t cap = BR_LIST_BYTES;
    while (s_br_strip != NULL && s_br_list == NULL && cap >= BR_LIST_MIN) {
        s_br_list = (uint8_t *)br_alloc(cap);
        if (s_br_list == NULL) {
            cap /= 2u;
        }
    }
    if (s_br_strip == NULL || s_br_list == NULL) {
        ag_log(AG_LOG_WARN, "display",
               "no memory to draw without a surface (%u-byte strip, a "
               "%u-byte list); primitives will draw nothing",
               (unsigned)((uint32_t)s_w * rows * 2u), (unsigned)BR_LIST_MIN);
        br_free();
        return;
    }
    s_br_rows = (uint16_t)rows;
    s_br_cap = cap;
    s_br_len = 0;
    s_br_lost = 0;
    s_br_moaned = false;
}

/* Intersect [x,x+w) x [y,y+h) with the surface and the current clip, into the
 * record.  False when nothing of it can show. */
static bool br_bound(br_rec_t *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
    int32_t x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    int32_t cx0 = 0, cy0 = 0, cx1 = (int32_t)s_w, cy1 = (int32_t)s_h;
    if (s_clip_w != 0 && s_clip_h != 0) {
        if (s_clip_x > cx0) {
            cx0 = s_clip_x;
        }
        if (s_clip_y > cy0) {
            cy0 = s_clip_y;
        }
        if ((int32_t)s_clip_x + (int32_t)s_clip_w < cx1) {
            cx1 = (int32_t)s_clip_x + (int32_t)s_clip_w;
        }
        if ((int32_t)s_clip_y + (int32_t)s_clip_h < cy1) {
            cy1 = (int32_t)s_clip_y + (int32_t)s_clip_h;
        }
    }
    if (cx1 <= cx0 || cy1 <= cy0) {
        return false;
    }
    r->cx = (int16_t)cx0;
    r->cy = (int16_t)cy0;
    r->cw = (uint16_t)(cx1 - cx0);
    r->ch = (uint16_t)(cy1 - cy0);
    if (x0 < cx0) {
        x0 = cx0;
    }
    if (y0 < cy0) {
        y0 = cy0;
    }
    if (x1 > cx1) {
        x1 = cx1;
    }
    if (y1 > cy1) {
        y1 = cy1;
    }
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    r->bx = (int16_t)x0;
    r->by = (int16_t)y0;
    r->bw = (int16_t)(x1 - x0);
    r->bh = (int16_t)(y1 - y0);
    return true;
}

/*
 * Room for one record with `tail` bytes after it, or NULL.  A full list is
 * not a reason to draw early - there is no rectangle to draw it over yet - so
 * the operation is dropped and counted, and the flush says so once.
 */
static br_rec_t *br_new(uint8_t op, uint32_t tail)
{
    const uint32_t size = ((uint32_t)sizeof(br_rec_t) + tail + 3u) & ~3u;
    if (s_br_len + size > s_br_cap) {
        s_br_lost++;
        return NULL;
    }
    br_rec_t *r = (br_rec_t *)(void *)(s_br_list + s_br_len);
    memset(r, 0, sizeof(*r));
    r->op = op;
    r->size = (uint16_t)size;
    return r;
}

static void br_commit(br_rec_t *r) { s_br_len += r->size; }

/* The common case: an operation with only numbers, bounded by a box. */
static void br_add(uint8_t op, int32_t bx, int32_t by, int32_t bw, int32_t bh,
                   const int32_t *a, int n, const void *src)
{
    br_rec_t *r = br_new(op, 0);
    if (r == NULL) {
        return;
    }
    if (!br_bound(r, bx, by, bw, bh)) {
        return; /* not committed: it cannot show */
    }
    for (int i = 0; i < n && i < 10; i++) {
        r->a[i] = a[i];
    }
    r->src = src;
    br_commit(r);
}

static void br_add_points(uint8_t op, const ag_point_t *pts, int n,
                          uint16_t c565)
{
    if (pts == NULL || n < 2 || n > AG_POLY_MAX_VERTS) {
        return;
    }
    int32_t x0 = pts[0].x, y0 = pts[0].y, x1 = pts[0].x, y1 = pts[0].y;
    for (int i = 1; i < n; i++) {
        x0 = (pts[i].x < x0) ? pts[i].x : x0;
        y0 = (pts[i].y < y0) ? pts[i].y : y0;
        x1 = (pts[i].x > x1) ? pts[i].x : x1;
        y1 = (pts[i].y > y1) ? pts[i].y : y1;
    }
    br_rec_t *r = br_new(op, (uint32_t)n * sizeof(ag_point_t));
    if (r == NULL || !br_bound(r, x0, y0, x1 - x0 + 1, y1 - y0 + 1)) {
        return;
    }
    r->a[0] = n;
    r->a[1] = c565;
    memcpy(r + 1, pts, (size_t)n * sizeof(ag_point_t));
    br_commit(r);
}

/* What ag_draw_text8x16 would cover, and the advance it would return, without
 * drawing: the same call on a surface with no pixels. */
static int32_t br_add_text(int32_t x, int32_t y, const char *str, uint16_t fg,
                           uint16_t bg, int trans, int32_t max_w)
{
    ag_draw_surf_t none = {0};
    const int32_t adv = ag_draw_text8x16(&none, x, y, ag_font8x16, str, fg, bg,
                                         trans, max_w);
    uint32_t len = (uint32_t)strlen(str);
    if (len > BR_TEXT_MAX) {
        len = BR_TEXT_MAX;
    }
    int32_t lines = 1, widest = 0, cur = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (str[i] == '\n') {
            if (max_w >= 0) {
                break;
            }
            lines++;
            cur = 0;
            continue;
        }
        cur += 8;
        widest = (cur > widest) ? cur : widest;
    }
    if (max_w >= 0 && widest > max_w) {
        widest = max_w;
    }
    br_rec_t *r = br_new(BR_TEXT, len + 1u);
    if (r != NULL && br_bound(r, x, y, widest, lines * 16)) {
        r->a[0] = x;
        r->a[1] = y;
        r->a[2] = fg;
        r->a[3] = bg;
        r->a[4] = trans;
        r->a[5] = max_w;
        memcpy(r + 1, str, len);
        ((char *)(r + 1))[len] = '\0';
        br_commit(r);
    }
    return adv;
}

static void br_play(const br_rec_t *r, ag_draw_surf_t *s)
{
    const int32_t *a = r->a;
    switch (r->op) {
    case BR_FILL:
        ag_draw_fill_rect(s, a[0], a[1], a[2], a[3], (uint16_t)a[4]);
        break;
    case BR_STROKE_RECT:
        ag_draw_stroke_rect(s, a[0], a[1], a[2], a[3], (uint16_t)a[4]);
        break;
    case BR_RRECT:
        ag_draw_fill_round_rect(s, a[0], a[1], a[2], a[3], a[4], (uint16_t)a[5]);
        break;
    case BR_PIXEL:
        ag_draw_pixel(s, a[0], a[1], (uint16_t)a[2]);
        break;
    case BR_LINE:
        ag_draw_line(s, a[0], a[1], a[2], a[3], (uint16_t)a[4]);
        break;
    case BR_CIRCLE:
        ag_draw_circle(s, a[0], a[1], a[2], (uint16_t)a[3]);
        break;
    case BR_FCIRCLE:
        ag_draw_fill_circle(s, a[0], a[1], a[2], (uint16_t)a[3]);
        break;
    case BR_CONVEX_FILL:
        ag_draw_fill_convex(s, (const ag_point_t *)(const void *)(r + 1),
                            (int)a[0], (uint16_t)a[1]);
        break;
    case BR_CONVEX_STROKE:
        ag_draw_stroke_convex(s, (const ag_point_t *)(const void *)(r + 1),
                              (int)a[0], (uint16_t)a[1]);
        break;
    case BR_TEXT:
        (void)ag_draw_text8x16(s, a[0], a[1], ag_font8x16,
                               (const char *)(const void *)(r + 1),
                               (uint16_t)a[2], (uint16_t)a[3], (int)a[4], a[5]);
        break;
    case BR_BLIT:
        ag_draw_blit(s, a[0], a[1], a[2], a[3], r->src, (uint32_t)a[4], (int)a[5],
                     (int)a[6], (uint16_t)a[7]);
        break;
    case BR_ARGB:
        ag_draw_blit_argb8888(s, a[0], a[1], a[2], a[3], r->src,
                              (uint32_t)a[4]);
        break;
    case BR_SCALED:
        ag_draw_blit_scaled(s, a[0], a[1], a[2], a[3], r->src, (uint32_t)a[4],
                            a[5], a[6], a[7], a[8]);
        break;
    case BR_TILED:
        ag_draw_blit_tiled(s, a[0], a[1], a[2], a[3], r->src, (uint32_t)a[4],
                           a[5], a[6], a[7], a[8]);
        break;
    case BR_TEX:
        ag_draw_fill_convex_tex(s,
                                (const ag_draw_texvert_t *)(const void *)(r + 1),
                                (int)a[0], r->src, (uint32_t)a[1], a[2], a[3],
                                a[4], a[5]);
        break;
    default:
        break;
    }
}

/*
 * Play the list back over one rectangle, a strip at a time, and hand each
 * strip to the drivers.  The strip is the only picture memory there is.
 */
static void br_render(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > (int32_t)s_w) {
        w = (int32_t)s_w - x;
    }
    if (y + h > (int32_t)s_h) {
        h = (int32_t)s_h - y;
    }
    if (w <= 0 || h <= 0 || !s_screen_on) {
        return;
    }
    for (int32_t y0 = y; y0 < y + h; y0 += s_br_rows) {
        int32_t n = (int32_t)s_br_rows;
        if (y0 + n > y + h) {
            n = y + h - y0;
        }
        for (int32_t r = 0; r < n; r++) {
            memset(s_br_strip + (size_t)r * s_w + x, 0,
                   (size_t)w * sizeof(uint16_t));
        }
        ag_draw_surf_t surf = {
            .pix = s_br_strip,
            .w = s_w,
            .h = s_h,
            .row0 = (uint16_t)y0,
            .rows = (uint16_t)n,
        };
        for (uint32_t at = 0; at < s_br_len;) {
            const br_rec_t *rec = (const br_rec_t *)(const void *)(s_br_list + at);
            at += rec->size;
            /* Skip what cannot touch this strip of this rectangle. */
            if (rec->bx >= x + w || rec->bx + rec->bw <= x || rec->by >= y0 + n ||
                rec->by + rec->bh <= y0) {
                continue;
            }
            /* Its own clip, narrowed to the strip and the rectangle - never
             * empty here, since the box above lies inside that clip. */
            int32_t cx0 = (rec->cx > x) ? rec->cx : x;
            int32_t cy0 = (rec->cy > y0) ? rec->cy : y0;
            int32_t cx1 = rec->cx + (int32_t)rec->cw;
            int32_t cy1 = rec->cy + (int32_t)rec->ch;
            cx1 = (cx1 < x + w) ? cx1 : x + w;
            cy1 = (cy1 < y0 + n) ? cy1 : y0 + n;
            if (cx1 <= cx0 || cy1 <= cy0) {
                continue;
            }
            surf.clip_x = (int16_t)cx0;
            surf.clip_y = (int16_t)cy0;
            surf.clip_w = (uint16_t)(cx1 - cx0);
            surf.clip_h = (uint16_t)(cy1 - cy0);
            br_play(rec, &surf);
        }
        const ag_blit_t b = {
            .px = s_br_strip + x,
            .stride = (uint32_t)s_w * sizeof(uint16_t),
            .surf_w = s_w,
            .surf_h = s_h,
            .x = (uint16_t)x,
            .y = (uint16_t)y0,
            .w = (uint16_t)w,
            .h = (uint16_t)n,
        };
        driver_present_blit(&b);
    }
}

/* Flush: draw what the list says over the rectangle, and start a new list. */
static void br_flush(int32_t x, int32_t y, int32_t w, int32_t h)
{
    if (w <= 0 || h <= 0) {
        x = 0;
        y = 0;
        w = (int32_t)s_w;
        h = (int32_t)s_h;
    }
    if (s_br_len != 0) {
        br_render(x, y, w, h);
    }
    if (s_br_lost != 0 && !s_br_moaned) {
        s_br_moaned = true;
        ag_log(AG_LOG_WARN, "display",
               "%u drawing operations did not fit the %u-byte list and were "
               "not drawn; flush more often",
               (unsigned)s_br_lost, (unsigned)s_br_cap);
    }
    s_br_len = 0;
    s_br_lost = 0;
}

/* ---------------------------------------------------------------------- */
/* Device ops: raw RGB565 framebuffer as a byte stream                     */
/* ---------------------------------------------------------------------- */

static int32_t fb_read(ag_device_t *dev, void *buf, size_t len, uint64_t off)
{
    (void)dev;
    if (s_front == NULL || buf == NULL) {
        return -AG_EINVAL;
    }
    const uint64_t total = (uint64_t)s_stride * s_h;
    if (off >= total) {
        return 0;
    }
    if (off + len > total) {
        len = (size_t)(total - off);
    }
    memcpy(buf, (const uint8_t *)s_front + (size_t)off, len);
    return (int32_t)len;
}

static int32_t fb_write(ag_device_t *dev, const void *buf, size_t len,
                        uint64_t off)
{
    (void)dev;
    if (s_front == NULL || buf == NULL) {
        return -AG_EINVAL;
    }
    const uint64_t total = (uint64_t)s_stride * s_h;
    if (off >= total) {
        return -AG_EINVAL;
    }
    if (off + len > total) {
        len = (size_t)(total - off);
    }
    memcpy((uint8_t *)s_front + (size_t)off, buf, len);
    return (int32_t)len;
}

static uint64_t fb_size(ag_device_t *dev)
{
    (void)dev;
    return (uint64_t)s_stride * s_h;
}

static const ag_dev_ops_t k_fb_ops = {
    .read = fb_read,
    .write = fb_write,
    .size = fb_size,
};

/* ---------------------------------------------------------------------- */
/* A surfaceless panel that is really a framebuffer - for the emulator     */
/* ---------------------------------------------------------------------- */
/*
 * Why this shim exists.
 *
 * `[display] driver = panel` means "no system surface; the application brings
 * its own pixels and hands them over as rectangles".  On a board that is
 * literally true: the panel is a loadable .SYS with a blit_rect, and nothing
 * here holds a frame.  Under QEMU it is not: the emulated screen is a
 * framebuffer this port is handed a pointer to, and there is no driver that
 * takes rectangles at all.  So surfaceless mode in the emulator had no panel,
 * acquire answered -AG_ENODEV, and the whole path was untestable without
 * hardware.
 *
 * That gap is not academic - it is exactly where a bug lived.  The stride
 * check in gfx_present refused every band narrower than the screen, and the
 * only machine that could have noticed was a board with a touchscreen and a
 * person in front of it.  A frame-backed panel presented as a rectangle-taking
 * device closes it: the same code path, the same present, in an emulator that
 * can be photographed.
 */
static uint16_t *s_shim_fb;
/* The shim's frames go straight to an RGB panel's two buffers, no picture. */
static bool      s_shim_glass;
static uint16_t  s_shim_w, s_shim_h;

/*
 * Rows written since the emulator was last told, and when it was told.
 *
 * One kick per frame rather than one per strip, and the difference is
 * measured: a drag step in band mode cost 339 ms under the emulator against
 * 22 ms on a real panel, which is six strips each paying the port's fifty
 * millisecond wait for the previous one to finish (see wait_idle in
 * components/argon_port/idf/src/panel_hw.c).  The rows are the same rows
 * either way; only the number of requests changes.
 *
 * Coalescing cannot be unconditional, because an application need not ever
 * say "frame done": it may present and present and never flush.  So a kick
 * also goes out when the pending rows have been waiting longer than a frame
 * is worth, which bounds the delay for a caller that says nothing and costs
 * nothing for one that does.
 */
/*
 * How the deferral decides, and why not by a clock.
 *
 * The first attempt held the rows for twelve milliseconds since the last
 * kick - which never held anything, because a kick itself waits up to fifty
 * for the emulator, so the threshold was always already past.  Time cannot
 * measure "is a frame still being assembled" when the measurement includes
 * the waiting.
 *
 * What answers it is the caller.  An application that says "frame done" once
 * is trusted to keep saying it, and until it does its strips are held; one
 * that has never said it gets a kick per strip, exactly as before.  The
 * safety net is for an application that says it once and then stops.
 */
#define AG_SHIM_SAFETY_US 200000
static int32_t  s_shim_y0 = -1;
static int32_t  s_shim_y1 = -1;
static uint64_t s_shim_pending_us;
static bool     s_shim_trusted;

static void shim_kick(void)
{
    if (s_shim_y0 < 0 || s_shim_y1 <= s_shim_y0) {
        return;
    }
    const int32_t y = s_shim_y0;
    const int32_t h = s_shim_y1 - s_shim_y0;
    s_shim_y0 = -1;
    s_shim_y1 = -1;
    if (s_screen_on) {
        ag_port_panel_present(y, h);
    }
}

static ag_err_t shim_info(ag_handle_t h, ag_gfxinfo_t *out)
{
    (void)h;
    if (out == NULL || (s_shim_fb == NULL && !s_shim_glass)) {
        return -AG_ENODEV;
    }
    out->width = s_shim_w;
    out->height = s_shim_h;
    out->fmt = AG_PIX_RGB565;
    out->stride = (uint32_t)s_shim_w * sizeof(uint16_t);
    out->fb = NULL; /* not for drawing into: hand rectangles over */
    out->double_buf = false;
    out->direct = true;
    return AG_OK;
}

static void shim_blit_rect(ag_handle_t h, const ag_blit_t *b)
{
    (void)h;
    if (b == NULL || b->px == NULL || (s_shim_fb == NULL && !s_shim_glass)) {
        return;
    }
    if (b->x >= s_shim_w || b->y >= s_shim_h) {
        return;
    }
    uint16_t w = b->w;
    uint16_t hgt = b->h;
    if (w > (uint16_t)(s_shim_w - b->x)) {
        w = (uint16_t)(s_shim_w - b->x);
    }
    if (hgt > (uint16_t)(s_shim_h - b->y)) {
        hgt = (uint16_t)(s_shim_h - b->y);
    }
    if (w == 0 || hgt == 0) {
        return;
    }
    if (s_shim_glass) {
        /* Straight into both buffers of the glass; nothing to kick. */
        if (s_screen_on) {
            ag_port_panel_glass_rect((const uint16_t *)b->px, b->stride, b->x,
                                     b->y, w, hgt);
        }
        return;
    }
    /*
     * The stride is the rectangle's, not the picture's - which is the whole
     * point of ag_blit_t and the thing this shim has to get right, because a
     * band renderer hands over a tight buffer.
     */
    for (uint16_t row = 0; row < hgt; row++) {
        const uint16_t *src =
            (const uint16_t *)(const void *)((const uint8_t *)b->px +
                                             (size_t)row * b->stride);
        uint16_t *dst = s_shim_fb + (size_t)(b->y + row) * s_shim_w + b->x;
        for (uint16_t i = 0; i < w; i++) {
            dst[i] = src[i];
        }
    }
    /* Pending, not sent - see the note above shim_kick. */
    const int32_t y0 = (int32_t)b->y;
    const int32_t y1 = y0 + (int32_t)hgt;
    if (s_shim_y0 < 0) {
        s_shim_pending_us = ag_port_us();
        s_shim_y0 = y0;
    } else if (y0 < s_shim_y0) {
        s_shim_y0 = y0;
    }
    if (y1 > s_shim_y1) {
        s_shim_y1 = y1;
    }
    if (!s_shim_trusted ||
        ag_port_us() - s_shim_pending_us >= AG_SHIM_SAFETY_US) {
        shim_kick();
    }
}

static const ag_display_ops_t k_shim_class_ops = {
    .size = sizeof(ag_display_ops_t),
    .info = shim_info,
    .blit_rect = shim_blit_rect,
};

/*
 * THE CONSOLE ON THE GLASS.  With no system surface the console is drawn by
 * textpanel.c, and textpanel draws only on a display that takes text rows -
 * the glass device took rectangles and nothing else, so from ab22582 on the
 * 2.8B showed no console at all: a black screen with the backlight on and the
 * shell answering on USB (found 13 Oct 2026, when the board was first started
 * without an application).  A row of cells is painted into one strip of
 * pixels and handed to both glass buffers, as a rectangle would be.
 */
static uint16_t *s_glass_row; /* one text row: s_shim_w x 16 pixels */

static ag_err_t glass_text_info(ag_handle_t h, uint16_t *cols, uint16_t *rows)
{
    (void)h;
    if (cols == NULL || rows == NULL || !s_shim_glass) {
        return -AG_EINVAL;
    }
    *cols = (uint16_t)(s_shim_w / AG_FONT8X16_W);
    *rows = (uint16_t)(s_shim_h / AG_FONT8X16_H);
    return AG_OK;
}

static bool glass_row_ready(void)
{
    if (s_glass_row == NULL) {
        s_glass_row = (uint16_t *)ag_port_alloc(
            (size_t)s_shim_w * AG_FONT8X16_H * sizeof(uint16_t),
            AG_MEM_SLOW | AG_MEM_BYTE);
    }
    return s_glass_row != NULL;
}

static void glass_cell(uint16_t x, ag_textcell_t c, bool invert)
{
    ag_draw_surf_t s = {
        .pix = s_glass_row,
        .w = s_shim_w,
        .h = AG_FONT8X16_H,
    };
    uint16_t fg = k_cga565[c.attr & 0x0Fu];
    uint16_t bg = k_cga565[(c.attr >> 4) & 0x0Fu];
    if (invert) {
        const uint16_t t = fg;
        fg = bg;
        bg = t;
    }
    ag_draw_glyph8x16(&s, (int32_t)x, 0, ag_font8x16[c.ch], fg, bg, 0);
}

static void glass_text_row(ag_handle_t h, uint16_t row, const ag_textcell_t *cells,
                           uint16_t count)
{
    (void)h;
    const uint16_t cols = (uint16_t)(s_shim_w / AG_FONT8X16_W);
    if (!s_shim_glass || !s_screen_on || cells == NULL ||
        row >= s_shim_h / AG_FONT8X16_H || !glass_row_ready()) {
        return;
    }
    for (uint16_t c = 0; c < cols; c++) {
        /* Past the end of the console's own width: blank, not stale. */
        const ag_textcell_t blank = {.ch = ' ', .attr = 0x07u};
        glass_cell((uint16_t)(c * AG_FONT8X16_W), c < count ? cells[c] : blank,
                   false);
    }
    ag_port_panel_glass_rect(s_glass_row, (uint32_t)s_shim_w * sizeof(uint16_t), 0,
                             (int32_t)row * AG_FONT8X16_H, s_shim_w, AG_FONT8X16_H);
}

static void glass_text_cursor(ag_handle_t h, uint16_t col, uint16_t row,
                              ag_textcell_t under, bool visible)
{
    (void)h;
    if (!s_shim_glass || !s_screen_on || col >= s_shim_w / AG_FONT8X16_W ||
        row >= s_shim_h / AG_FONT8X16_H || !glass_row_ready()) {
        return;
    }
    /* The cell under the caret, inverted while it is lit. */
    glass_cell(0, under, visible);
    ag_port_panel_glass_rect(s_glass_row, (uint32_t)s_shim_w * sizeof(uint16_t),
                             (int32_t)col * AG_FONT8X16_W,
                             (int32_t)row * AG_FONT8X16_H, AG_FONT8X16_W,
                             AG_FONT8X16_H);
}

static const ag_display_ops_t k_glass_class_ops = {
    .size = sizeof(ag_display_ops_t),
    .info = shim_info,
    .text_info = glass_text_info,
    .text_row = glass_text_row,
    .text_cursor = glass_text_cursor,
    .blit_rect = shim_blit_rect,
};

/*
 * A device needs byte ops as well as class ops - the registry refuses one
 * without them - and for a screen the honest answer to "how big are you" is
 * the frame it stands for.  Reading and writing it as bytes is fb0's job on
 * machines that have an fb0; here there is deliberately no surface to expose.
 */
static uint64_t shim_bytes(ag_device_t *dev)
{
    (void)dev;
    return (uint64_t)s_shim_w * (uint64_t)s_shim_h * sizeof(uint16_t);
}

static const ag_dev_ops_t k_shim_ops = {
    .size = shim_bytes,
};

static ag_err_t gfx_acquire(ag_gfxinfo_t *out);
static void     gfx_release(void);
static void     gfx_flush(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
static void     gfx_swap(void);

/* ---------------------------------------------------------------------- */
/* display class_ops (dev->ops)                                            */
/* ---------------------------------------------------------------------- */

static ag_err_t disp_info(ag_handle_t h, ag_gfxinfo_t *out)
{
    (void)h;
    if (!s_ready || out == NULL) {
        return -AG_ENODEV;
    }
    out->width = s_w;
    out->height = s_h;
    out->fmt = AG_PIX_RGB565;
    out->stride = s_stride;
    out->fb = NULL;
    out->double_buf = (s_back != NULL);
    out->direct = (s_back == NULL);
    return AG_OK;
}

static ag_err_t disp_acquire(ag_handle_t h, ag_gfxinfo_t *out)
{
    (void)h;
    return gfx_acquire(out);
}

static void disp_release(ag_handle_t h)
{
    (void)h;
    gfx_release();
}

static void disp_flush(ag_handle_t h, uint16_t x, uint16_t y, uint16_t w,
                       uint16_t hgt)
{
    (void)h;
    gfx_flush(x, y, w, hgt);
}

static void disp_swap(ag_handle_t h)
{
    (void)h;
    gfx_swap();
}

static const ag_display_ops_t k_fb_class_ops = {
    .size = sizeof(ag_display_ops_t),
    .info = disp_info,
    .acquire = disp_acquire,
    .release = disp_release,
    .flush = disp_flush,
    .swap = disp_swap,
};

/* ---------------------------------------------------------------------- */
/* gfx API                                                                 */
/* ---------------------------------------------------------------------- */

/*
 * May this caller put pixels on the panel?
 *
 * Whoever holds the display may, and that is the important clause.  The
 * focused-slot test below it is a safety net against an application in a
 * background slot painting over the foreground - which cannot happen to the
 * holder, because moving focus away force-releases the display from under it
 * (see ag_session_focus in src/proc/session.c).  So an owner is by
 * construction the process entitled to draw.
 *
 * Testing focus *instead* of ownership cost a long hunt.  A process is adopted
 * into its slot a little after it starts running, and in that window it can
 * acquire the display, draw a whole screen and flush it, and every flush is
 * dropped without a word: acquire said yes, the drawing calls said nothing,
 * and the panel kept showing the console.  Whether it happened at all depended
 * on how long the first paint took - the desktop shell lost the race on a
 * 320x240 surface every single time and won it on 640x400, which is as
 * confusing a symptom as this system has produced.
 */
static bool gfx_may_present(void)
{
    /*
     * ARGON: and say so when the answer is no.
     *
     * Both refusals here are silent and both look identical from outside: the
     * game draws at its usual frame rate, its own counters say it flushed, and
     * the picture on the panel never changes again.  On 7 September 2026 that
     * cost an afternoon - the display driver at the end of the wire was
     * reporting "0 offers" while Fallout reported 36 frames a second, and
     * there was nothing anywhere to say which of the two was lying.  Neither
     * was: the flush was being dropped in between.
     *
     * Rate limited to one line every two seconds, because the caller is a
     * game's present and the whole point is not to cost it anything.
     */
    static uint64_t said_us;
    static uint32_t dropped;

    bool           ok = true;
    const ag_pid_t me = ag_proc_self();

    if (!s_acquired) {
        ok = false;
    } else if (me == AG_PID_KERNEL || me == s_owner) {
        /* The holder is entitled to draw; see the note above this
         * function for what testing focus INSTEAD of ownership cost. */
        ok = true;
    } else {
        /* Safety net: ignore flush/swap from a background session slot. */
        ok = (me == ag_session_focused_pid()); /* asked only here: it costs */
    }

    if (!ok) {
        dropped++;
        const uint64_t now = (uint64_t)ag_port_us();
        if (said_us == 0ull || (now - said_us) >= 2000000ull) {
            said_us = now;
            ag_log(AG_LOG_WARN, "display",
                   "%u flushes dropped: acquired %u, asking pid %u, owner "
                   "pid %u, focused pid %u",
                   (unsigned)dropped, (unsigned)s_acquired, (unsigned)me,
                   (unsigned)s_owner, (unsigned)ag_session_focused_pid());
            dropped = 0;
        }
    }
    return ok;
}

static bool waiting_find(ag_pid_t pid, ag_pid_t put)
{
    for (int i = 0; i < AG_WAITING_MAX; i++) {
        if (s_waiting[i] == pid) {
            s_waiting[i] = put;
            return true;
        }
    }
    return false;
}

static bool waiting_add(ag_pid_t pid, bool direct)
{
    if (pid == AG_PID_KERNEL) {
        return true;
    }
    if (!waiting_find(pid, pid) && !waiting_find(AG_PID_KERNEL, pid)) {
        return false;
    }
    for (int i = 0; i < AG_WAITING_MAX; i++) {
        if (s_waiting[i] == pid) {
            s_waiting_direct[i] = direct;
        }
    }
    return true;
}

static ag_err_t gfx_acquire(ag_gfxinfo_t *out)
{
    if (!s_ready) {
        return -AG_ENODEV;
    }
    /*
     * From a slot nobody is looking at: yes, but not yet.
     *
     * A launcher whose program ended while another slot was in front took the
     * screen from under that slot.  It is told the size, its flushes are
     * dropped as those of any program that has lost the screen, and the
     * screen comes to it with the focus (ag_display_focus_back).
     *
     * One that draws in our memory by itself has the pointer it would have
     * had, as a program does whose screen was taken by force; it is asked not
     * to draw without the focus (ag_focused), and the drawing calls here do
     * nothing until then.
     */
    const ag_pid_t self = ag_proc_self();
    if (self != AG_PID_KERNEL && !(s_acquired && s_owner == self)) {
        const int slot = ag_session_slot_of(self);
        if (slot >= 0 && slot != ag_session_focused()) {
            if (s_surfaceless) {
                uint16_t bw = 0, bh = 0;
                if (!panel_size(&bw, &bh)) {
                    return -AG_ENODEV;
                }
                s_w = bw;
                s_h = bh;
                s_stride = (uint32_t)bw * sizeof(uint16_t);
            }
            if (!waiting_add(self, true)) { /* there is no picture of its to show */
                return -AG_EBUSY;
            }
            ag_log(AG_LOG_INFO, "display",
                   "pid %u will have the screen with its focus", (unsigned)self);
            const ag_err_t err = disp_info(0, out);
            if (out != NULL) {
                out->fb = s_back != NULL ? s_back : s_front;
            }
            return out != NULL ? err : AG_OK;
        }
    }
    if (s_acquired) {
        /*
         * Unless it is already yours.
         *
         * An application re-acquires when it hears that the focus came back,
         * which is the right thing to do and what the event is for - and the
         * session has just handed it the screen, so the honest answer is yes.
         * Saying -AG_EBUSY to the owner made the one safe habit look like a
         * failure and left applications guessing whether they could draw.
         */
        if (s_owner != AG_PID_KERNEL && s_owner == ag_proc_self()) {
            return disp_info(0, out);
        }
        return -AG_EBUSY;
    }

    if (s_surfaceless) {
        /*
         * The size is the panel's, and it is asked for here rather than at boot
         * because at boot the driver that knows it has not been loaded yet.
         */
        uint16_t pw = 0, ph = 0;
        if (!panel_size(&pw, &ph)) {
            return -AG_ENODEV;
        }
        s_w = pw;
        s_h = ph;
        s_stride = (uint32_t)pw * sizeof(uint16_t);
        s_acquired = true;
        s_owner = ag_proc_self();
        s_direct = false;
        ag_noderdev_screen_taken();
        s_draw = NULL;
        s_warned_surfaceless = false;
        s_shim_seen = false;
        s_clip_x = 0;
        s_clip_y = 0;
        s_clip_w = 0;
        s_clip_h = 0;
        /* The primitives draw through a list: kept if an earlier owner had it
         * made (freeing it here is the race br_take describes), made on the
         * first primitive otherwise (br_on) - so an application that only
         * presents finished pixels never pays its 12 KB. */
        if (s_br_list != NULL) {
            br_take();
        } else {
            s_br_pending = true;
        }
        if (out != NULL) {
            out->width = pw;
            out->height = ph;
            out->fmt = AG_PIX_RGB565;
            out->stride = s_stride;
            out->fb = NULL; /* there is none: use gfx->present */
            out->double_buf = false;
            out->direct = true;
        }
        drivers_held(true);
        return AG_OK;
    }

    if (s_front == NULL) {
        return -AG_ENODEV;
    }
    s_acquired = true;
    s_owner = ag_proc_self();
    s_direct = false;
    ag_noderdev_screen_taken();
    s_caret_col = -1;
    s_clip_x = 0;
    s_clip_y = 0;
    s_clip_w = 0;
    s_clip_h = 0;
    if (s_back != NULL) {
        /* Start the back buffer from the last presented frame. */
        memcpy(s_back, s_front, fb_bytes());
        s_draw = s_back;
    } else {
        s_draw = s_front;
    }
    if (out != NULL) {
        out->width = s_w;
        out->height = s_h;
        out->fmt = AG_PIX_RGB565;
        out->stride = s_stride;
        out->fb = s_draw;
        out->double_buf = (s_back != NULL);
        out->direct = (s_back == NULL);
    }
    drivers_held(true);
    return AG_OK;
}

static bool s_taking; /* it is ag_display_force_release */
static void let_go(void)
{
    if (!s_acquired) {
        return;
    }
    /* a neighbour's screen showing this one has its glass back once the
     * last frame has reached it (noderdev.c, THE GLASS) */
    ag_noderdev_screen_done();
    /*
     * Who lost the glass, and to whom.  A release is invisible from outside
     * and there are four roads into it, three of them force_release from the
     * session; when an application is still running but its flushes have
     * silently stopped reaching the panel, this line is the difference between
     * knowing and guessing.
     */
    ag_log(AG_LOG_INFO, "display", "release: owner pid %u, by pid %u",
           (unsigned)s_owner, (unsigned)ag_proc_self());
    if (!s_taking) {
        /* before the screen is anybody's, or the console is there first */
        s_over_slot = ag_session_focused();
        s_over_gen = 0;
        s_over_text_us = 0;
        s_over = s_owner != AG_PID_KERNEL;
    }
    if (s_surfaceless) {
        shim_kick(); /* whatever was still pending is this app's last frame */
        /* The band list stays: see br_take.  Freeing it here is freeing it
         * under the owner's painting thread, which is a fault at address
         * zero and a dead application. */
        s_br_len = 0;
        s_br_pending = false;
        s_acquired = false;
        s_owner = AG_PID_KERNEL;
        drivers_held(false);
        /* The panel still has the application's last frame on it; the console
         * takes it back the same way it does after a framebuffer app. */
        s_console_gen = 0;
        if (ag_console_ready()) {
            ag_console_lock();
            ag_screen_mark_all_dirty(ag_console_screen());
            ag_console_unlock();
        }
        return;
    }
    /* Show the last drawn frame and keep a snapshot for gfxdump / Alt-Tab.
     * Taken away, it is not shown: whoever takes the panel paints all of it
     * next, and a whole panel is thirty milliseconds. */
    if (s_direct) {
        /* it is on the glass, and not here */
    } else if (!s_taking) {
        present_draw_to_front();
    } else if (s_draw != NULL && s_front != NULL && s_draw != s_front) {
        memcpy(s_front, s_draw, fb_bytes());
    }
    if (s_snap != NULL && s_front != NULL) {
        memcpy(s_snap, s_front, fb_bytes());
        s_have_snap = true;
    }
    s_draw = s_front;
    s_acquired = false;
    s_owner = AG_PID_KERNEL;
    drivers_held(false);
    s_caret_col = -1;
    s_console_gen = 0; /* force a full console redraw on the next tick */
    if (ag_console_ready()) {
        ag_console_lock();
        ag_screen_mark_all_dirty(ag_console_screen());
        ag_console_unlock();
    }
}

static void gfx_flush(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    if (!gfx_may_present()) {
        return;
    }
    /*
     * With no surface there is nothing to copy, and flush means the one thing
     * it can mean: the frame the caller has been handing over in pieces is
     * finished, so show it.  A caller that never says this is not punished -
     * see shim_kick - but one that does gets its whole frame in one request.
     */
    if (s_surfaceless) {
        if (br_live()) {
            br_flush((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
            s_shim_seen = true; /* the primitives did draw, so no warning */
        }
        /*
         * And if nothing was ever handed over, say so.
         *
         * A flush with no surface and no pixels presented is an application
         * that drew into the soft primitives, every one of which returned
         * quietly because there is nowhere to draw.  It then reports success
         * and shows a blank screen, which is the most expensive way for a
         * system to be wrong.  Once per acquire; an application that knows
         * what it is doing never sees it.
         */
        if (!s_shim_seen && !s_warned_surfaceless) {
            s_warned_surfaceless = true;
            ag_log(AG_LOG_WARN, "display",
                   "this display has no surface of its own, so drawing into "
                   "it did nothing; hand pixels over with gfx->present "
                   "(ag_gfxinfo_t.fb is NULL and says so)");
        }
        s_shim_trusted = true;
        shim_kick();
        return;
    }
    s_direct = false;
    if (w == 0 || h == 0) {
        present_draw_to_front();
        return;
    }
    present_rect_to_front((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h);
}

static void gfx_swap(void)
{
    if (!gfx_may_present()) {
        return;
    }
    if (s_surfaceless) {
        if (br_live()) {
            br_flush(0, 0, 0, 0);
            s_shim_seen = true;
        }
        shim_kick();
        return;
    }
    s_direct = false;
    present_draw_to_front();
}

/*
 * The caller's own pixels (ABI 0.31).
 *
 * Nothing is copied and nothing is kept: the rectangle goes to the panel and
 * this returns when it has been sent.  There is no system surface involved even
 * when one exists, which is the whole point - an application whose picture is a
 * different shape from the system's should not have to pay for both.
 *
 * Clipped to the surface the caller declares, because a rectangle outside it is
 * a mistake in the caller and a panel full of somebody else's memory here.
 */
static ag_err_t gfx_present(const ag_blit_t *in)
{
    if (in == NULL || in->px == NULL || in->surf_w == 0 || in->surf_h == 0) {
        return -AG_EINVAL;
    }
    if (!gfx_may_present()) {
        return -AG_EPERM;
    }
    s_shim_seen = true; /* pixels were handed over; see gfx_flush */
    s_direct = true;

    ag_blit_t b = *in;
    if (b.x >= b.surf_w || b.y >= b.surf_h) {
        return -AG_EINVAL;
    }
    if (b.w == 0 || b.w > (uint16_t)(b.surf_w - b.x)) {
        b.w = (uint16_t)(b.surf_w - b.x);
    }
    if (b.h == 0 || b.h > (uint16_t)(b.surf_h - b.y)) {
        b.h = (uint16_t)(b.surf_h - b.y);
    }
    /*
     * The stride belongs to the RECTANGLE, not to the picture.
     *
     * This used to demand `surf_w` rows, which quietly required the caller to
     * hold a surface-wide buffer - the one thing ag_blit_t's own contract
     * promises it will not ask for, in as many words: "a renderer that
     * produces sixteen rows at a time ... has no such corner to point at".
     * A band renderer hands over a tight buffer of exactly `w` pixels a row,
     * and every such call was refused with -AG_EINVAL.
     *
     * What that looked like, because it is worth recognising again: the
     * desktop shell on a surfaceless panel drew its whole screen correctly
     * (one full-width band after another, which passed) and then never
     * changed anything narrower again.  Selecting an icon did nothing, a menu
     * highlighted its title but dropped no list - the repaints happened, cost
     * their milliseconds, and were thrown away at this line.
     */
    if (b.stride < (uint32_t)b.w * sizeof(uint16_t)) {
        return -AG_EINVAL;
    }

    driver_present_blit(&b);
    return AG_OK;
}

/*
 * Clear the draw surface (and the front buffer in memory when double-buffered)
 * so a later partial flush does not leave console trash in the margins.
 *
 * Do NOT call panel_present() here: apps that clear→draw→flush every frame
 * (GRAIN, AMP, …) would flash a blank frame between clear and flush.  The next
 * flush/swap is what pushes pixels to the host display.
 */
static void gfx_clear(uint32_t color)
{
    if (br_on()) {
        const int32_t a[5] = {0, 0, (int32_t)s_w, (int32_t)s_h,
                              rgb_to_565(color)};
        br_add(BR_FILL, 0, 0, (int32_t)s_w, (int32_t)s_h, a, 5, NULL);
        return;
    }
    if (s_draw == NULL) {
        return;
    }
    const uint16_t c = rgb_to_565(color);
    fill_rect_raw(0, 0, (int32_t)s_w, (int32_t)s_h, c);
    if (s_front != NULL && s_front != s_draw) {
        const size_t pixels = (size_t)s_w * s_h;
        for (size_t i = 0; i < pixels; i++) {
            s_front[i] = c;
        }
    }
}

static void gfx_fill_rect(int16_t x, int16_t y, uint16_t w, uint16_t h,
                          uint32_t color)
{
    if (br_on()) {
        const int32_t a[5] = {x, y, w, h, rgb_to_565(color)};
        br_add(BR_FILL, x, y, w, h, a, 5, NULL);
        return;
    }
    fill_rect_raw(x, y, (int32_t)w, (int32_t)h, rgb_to_565(color));
}

static void gfx_blit(int16_t x, int16_t y, uint16_t w, uint16_t h,
                     const void *src, uint32_t src_stride, ag_pixfmt_t src_fmt)
{
    if (br_on() && src != NULL && w != 0 && h != 0) {
        if (src_fmt == AG_PIX_ARGB8888) {
            const int32_t a[5] = {x, y, w, h, (int32_t)src_stride};
            br_add(BR_ARGB, x, y, w, h, a, 5, src);
        } else if (src_fmt == AG_PIX_RGB565 || src_fmt == AG_PIX_RGB565_BE) {
            const int32_t a[8] = {x, y, w, h, (int32_t)src_stride,
                                  src_fmt == AG_PIX_RGB565_BE, 0, 0};
            br_add(BR_BLIT, x, y, w, h, a, 8, src);
        }
        return;
    }
    if (s_draw == NULL || src == NULL || w == 0 || h == 0) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    if (src_fmt == AG_PIX_ARGB8888) {
        ag_draw_blit_argb8888(&surf, x, y, (int32_t)w, (int32_t)h, src,
                              src_stride);
        return;
    }
    if (src_fmt != AG_PIX_RGB565 && src_fmt != AG_PIX_RGB565_BE) {
        return; /* remaining formats unused on the soft RGB565 path */
    }
    ag_draw_blit(&surf, x, y, (int32_t)w, (int32_t)h, src, src_stride,
                 src_fmt == AG_PIX_RGB565_BE, 0, 0);
}

static void gfx_blit_key(int16_t x, int16_t y, uint16_t w, uint16_t h,
                         const void *src, uint32_t src_stride,
                         ag_pixfmt_t src_fmt, uint32_t key_rgb)
{
    if (br_on() && src != NULL && w != 0 && h != 0) {
        if (src_fmt == AG_PIX_RGB565 || src_fmt == AG_PIX_RGB565_BE) {
            const int32_t a[8] = {x, y, w, h, (int32_t)src_stride,
                                  src_fmt == AG_PIX_RGB565_BE, 1,
                                  rgb_to_565(key_rgb)};
            br_add(BR_BLIT, x, y, w, h, a, 8, src);
        }
        return;
    }
    if (s_draw == NULL || src == NULL || w == 0 || h == 0) {
        return;
    }
    if (src_fmt != AG_PIX_RGB565 && src_fmt != AG_PIX_RGB565_BE) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    ag_draw_blit(&surf, x, y, (int32_t)w, (int32_t)h, src, src_stride,
                 src_fmt == AG_PIX_RGB565_BE, 1, rgb_to_565(key_rgb));
}

static void gfx_blit_bind(const void *src, uint32_t src_stride)
{
    s_blit_src = src;
    s_blit_stride = src_stride;
}

static void gfx_blit_src_rect(int16_t sx, int16_t sy, uint16_t sw, uint16_t sh)
{
    s_blit_sx = sx;
    s_blit_sy = sy;
    s_blit_sw = sw;
    s_blit_sh = sh;
}

static void gfx_blit_scaled(int16_t dx, int16_t dy, uint16_t dw, uint16_t dh)
{
    if (br_on()) {
        if (s_blit_src != NULL && dw != 0 && dh != 0 && s_blit_sw != 0 &&
            s_blit_sh != 0) {
            const int32_t a[9] = {dx, dy, dw, dh, (int32_t)s_blit_stride,
                                  s_blit_sx, s_blit_sy, s_blit_sw, s_blit_sh};
            br_add(BR_SCALED, dx, dy, dw, dh, a, 9, s_blit_src);
        }
        return;
    }
    if (s_draw == NULL || s_blit_src == NULL || dw == 0 || dh == 0 ||
        s_blit_sw == 0 || s_blit_sh == 0) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    ag_draw_blit_scaled(&surf, dx, dy, (int32_t)dw, (int32_t)dh, s_blit_src,
                        s_blit_stride, s_blit_sx, s_blit_sy, (int32_t)s_blit_sw,
                        (int32_t)s_blit_sh);
}

static void gfx_blit_tiled(int16_t dx, int16_t dy, uint16_t dw, uint16_t dh)
{
    if (br_on()) {
        if (s_blit_src != NULL && dw != 0 && dh != 0 && s_blit_sw != 0 &&
            s_blit_sh != 0) {
            const int32_t a[9] = {dx, dy, dw, dh, (int32_t)s_blit_stride,
                                  s_blit_sx, s_blit_sy, s_blit_sw, s_blit_sh};
            br_add(BR_TILED, dx, dy, dw, dh, a, 9, s_blit_src);
        }
        return;
    }
    if (s_draw == NULL || s_blit_src == NULL || dw == 0 || dh == 0 ||
        s_blit_sw == 0 || s_blit_sh == 0) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    ag_draw_blit_tiled(&surf, dx, dy, (int32_t)dw, (int32_t)dh, s_blit_src,
                       s_blit_stride, s_blit_sx, s_blit_sy, (int32_t)s_blit_sw,
                       (int32_t)s_blit_sh);
}

static void gfx_blit_copy(int16_t x, int16_t y, uint16_t w, uint16_t h)
{
    if (br_on()) {
        if (s_blit_src != NULL && w != 0 && h != 0) {
            const int32_t a[8] = {x, y, w, h, (int32_t)s_blit_stride, 0, 0, 0};
            br_add(BR_BLIT, x, y, w, h, a, 8, s_blit_src);
        }
        return;
    }
    if (s_draw == NULL || s_blit_src == NULL || w == 0 || h == 0) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    ag_draw_blit(&surf, x, y, (int32_t)w, (int32_t)h, s_blit_src, s_blit_stride,
                 0, 0, 0);
}

static void gfx_blit_keyed(int16_t x, int16_t y, uint16_t w, uint16_t h,
                           uint32_t key_rgb)
{
    if (br_on()) {
        if (s_blit_src != NULL && w != 0 && h != 0) {
            const int32_t a[8] = {x, y, w, h, (int32_t)s_blit_stride, 0, 1,
                                  rgb_to_565(key_rgb)};
            br_add(BR_BLIT, x, y, w, h, a, 8, s_blit_src);
        }
        return;
    }
    if (s_draw == NULL || s_blit_src == NULL || w == 0 || h == 0) {
        return;
    }
    ag_draw_surf_t surf = draw_surf();
    ag_draw_blit(&surf, x, y, (int32_t)w, (int32_t)h, s_blit_src, s_blit_stride,
                 0, 1, rgb_to_565(key_rgb));
}

static int32_t gfx_text(int16_t x, int16_t y, const char *s, uint32_t fg,
                        uint32_t bg)
{
    if (s == NULL) {
        return 0;
    }
    const uint16_t fgc = rgb_to_565(fg);
    const int trans = (bg == AG_GFX_TRANS);
    const uint16_t bgc = trans ? 0 : rgb_to_565(bg);
    if (br_on()) {
        return br_add_text(x, y, s, fgc, bgc, trans, -1);
    }
    if (s_draw == NULL) {
        return 0;
    }
    ag_draw_surf_t surf = draw_surf();
    return ag_draw_text8x16(&surf, x, y, ag_font8x16, s, fgc, bgc, trans, -1);
}

static int32_t gfx_text_fit(int16_t x, int16_t y, uint16_t w, const char *s,
                            uint32_t fg, uint32_t bg)
{
    if (s == NULL) {
        return 0;
    }
    const uint16_t fgc = rgb_to_565(fg);
    const int trans = (bg == AG_GFX_TRANS);
    const uint16_t bgc = trans ? 0 : rgb_to_565(bg);
    if (br_on()) {
        return br_add_text(x, y, s, fgc, bgc, trans, (int32_t)w);
    }
    if (s_draw == NULL) {
        return 0;
    }
    ag_draw_surf_t surf = draw_surf();
    return ag_draw_text8x16(&surf, x, y, ag_font8x16, s, fgc, bgc, trans,
                            (int32_t)w);
}

static void gfx_backlight(uint8_t percent)
{
    (void)percent; /* soft display has no backlight */
}

void ag_display_power(bool on)
{
    if (on == s_screen_on) {
        return;
    }
    s_screen_on = on;
    if (on) {
        /* The whole frame, because nothing recorded what was missed. */
        panel_present();
    }
}

bool ag_display_powered(void) { return s_screen_on; }

static void gfx_pixel(int16_t x, int16_t y, uint32_t color)
{
    if (br_on()) {
        const int32_t a[3] = {x, y, rgb_to_565(color)};
        br_add(BR_PIXEL, x, y, 1, 1, a, 3, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_pixel(&s, x, y, rgb_to_565(color));
}

static void gfx_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                     uint32_t color)
{
    if (br_on()) {
        const int32_t a[5] = {x0, y0, x1, y1, rgb_to_565(color)};
        const int32_t lx = (x0 < x1) ? x0 : x1;
        const int32_t ly = (y0 < y1) ? y0 : y1;
        br_add(BR_LINE, lx, ly, ((x0 < x1) ? x1 - x0 : x0 - x1) + 1,
               ((y0 < y1) ? y1 - y0 : y0 - y1) + 1, a, 5, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_line(&s, x0, y0, x1, y1, rgb_to_565(color));
}

static void gfx_circle(int16_t cx, int16_t cy, uint16_t r, uint32_t color)
{
    if (br_on()) {
        const int32_t a[4] = {cx, cy, r, rgb_to_565(color)};
        br_add(BR_CIRCLE, cx - r, cy - r, 2 * r + 1, 2 * r + 1, a, 4, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_circle(&s, cx, cy, (int32_t)r, rgb_to_565(color));
}

static void gfx_fill_circle(int16_t cx, int16_t cy, uint16_t r, uint32_t color)
{
    if (br_on()) {
        const int32_t a[4] = {cx, cy, r, rgb_to_565(color)};
        br_add(BR_FCIRCLE, cx - r, cy - r, 2 * r + 1, 2 * r + 1, a, 4, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_fill_circle(&s, cx, cy, (int32_t)r, rgb_to_565(color));
}

static void gfx_poly_begin(void)
{
    s_poly_n = 0;
    s_poly_active = true;
    s_uv_pending = false;
}

static void gfx_poly_uv(int16_t u, int16_t v)
{
    s_uv_u = u;
    s_uv_v = v;
    s_uv_pending = true;
}

static ag_err_t gfx_poly_vertex(int16_t x, int16_t y)
{
    if (!s_poly_active) {
        return -AG_EINVAL;
    }
    if (s_poly_n >= AG_POLY_MAX_VERTS) {
        return -AG_ENOMEM;
    }
    s_poly[s_poly_n].x = x;
    s_poly[s_poly_n].y = y;
    if (s_uv_pending) {
        s_poly_u[s_poly_n] = s_uv_u;
        s_poly_v[s_poly_n] = s_uv_v;
        s_poly_uv_on[s_poly_n] = 1;
        s_uv_pending = false;
    } else {
        s_poly_u[s_poly_n] = 0;
        s_poly_v[s_poly_n] = 0;
        s_poly_uv_on[s_poly_n] = 0;
    }
    s_poly_n++;
    return AG_OK;
}

static void gfx_poly_fill(uint32_t color)
{
    if (!s_poly_active || s_poly_n < 3) {
        return;
    }
    if (br_on()) {
        br_add_points(BR_CONVEX_FILL, s_poly, s_poly_n, rgb_to_565(color));
        s_poly_active = false;
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_fill_convex(&s, s_poly, s_poly_n, rgb_to_565(color));
    s_poly_active = false;
}

static void gfx_poly_stroke(uint32_t color)
{
    if (!s_poly_active || s_poly_n < 2) {
        return;
    }
    if (br_on()) {
        br_add_points(BR_CONVEX_STROKE, s_poly, s_poly_n, rgb_to_565(color));
        s_poly_active = false;
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_stroke_convex(&s, s_poly, s_poly_n, rgb_to_565(color));
    s_poly_active = false;
}

static void gfx_poly_fill_tex(void)
{
    ag_draw_texvert_t verts[AG_POLY_MAX_VERTS];
    int i;
    int any_uv = 0;
    if (!s_poly_active || s_poly_n < 3 || (s_draw == NULL && !br_on()) ||
        s_blit_src == NULL ||
        s_blit_sw == 0 || s_blit_sh == 0) {
        s_poly_active = false;
        return;
    }
    for (i = 0; i < s_poly_n; i++) {
        if (s_poly_uv_on[i]) {
            any_uv = 1;
            break;
        }
    }
    if (!any_uv) {
        int32_t minx = s_poly[0].x;
        int32_t maxx = s_poly[0].x;
        int32_t miny = s_poly[0].y;
        int32_t maxy = s_poly[0].y;
        for (i = 1; i < s_poly_n; i++) {
            if (s_poly[i].x < minx) {
                minx = s_poly[i].x;
            }
            if (s_poly[i].x > maxx) {
                maxx = s_poly[i].x;
            }
            if (s_poly[i].y < miny) {
                miny = s_poly[i].y;
            }
            if (s_poly[i].y > maxy) {
                maxy = s_poly[i].y;
            }
        }
        for (i = 0; i < s_poly_n; i++) {
            verts[i].x = s_poly[i].x;
            verts[i].y = s_poly[i].y;
            if (maxx == minx) {
                verts[i].u = s_blit_sx;
            } else {
                verts[i].u = (int16_t)(s_blit_sx + (int32_t)(s_poly[i].x - minx) *
                                                       (int32_t)(s_blit_sw - 1) /
                                                       (maxx - minx));
            }
            if (maxy == miny) {
                verts[i].v = s_blit_sy;
            } else {
                verts[i].v = (int16_t)(s_blit_sy + (int32_t)(s_poly[i].y - miny) *
                                                       (int32_t)(s_blit_sh - 1) /
                                                       (maxy - miny));
            }
        }
    } else {
        for (i = 0; i < s_poly_n; i++) {
            verts[i].x = s_poly[i].x;
            verts[i].y = s_poly[i].y;
            verts[i].u = s_poly_u[i];
            verts[i].v = s_poly_v[i];
        }
    }
    if (br_on()) {
        int32_t x0 = verts[0].x, y0 = verts[0].y, x1 = verts[0].x, y1 = verts[0].y;
        for (i = 1; i < s_poly_n; i++) {
            x0 = (verts[i].x < x0) ? verts[i].x : x0;
            y0 = (verts[i].y < y0) ? verts[i].y : y0;
            x1 = (verts[i].x > x1) ? verts[i].x : x1;
            y1 = (verts[i].y > y1) ? verts[i].y : y1;
        }
        br_rec_t *r = br_new(BR_TEX, (uint32_t)s_poly_n * sizeof(verts[0]));
        if (r != NULL && br_bound(r, x0, y0, x1 - x0 + 1, y1 - y0 + 1)) {
            r->a[0] = s_poly_n;
            r->a[1] = (int32_t)s_blit_stride;
            r->a[2] = s_blit_sx;
            r->a[3] = s_blit_sy;
            r->a[4] = s_blit_sw;
            r->a[5] = s_blit_sh;
            r->src = s_blit_src;
            memcpy(r + 1, verts, (size_t)s_poly_n * sizeof(verts[0]));
            br_commit(r);
        }
    } else {
        ag_draw_surf_t s = draw_surf();
        ag_draw_fill_convex_tex(&s, verts, s_poly_n, s_blit_src, s_blit_stride,
                                s_blit_sx, s_blit_sy, (int32_t)s_blit_sw,
                                (int32_t)s_blit_sh);
    }
    s_poly_active = false;
}

static void gfx_fill_convex(const ag_point_t *pts, int32_t n, uint32_t color)
{
    if (pts == NULL || n < 3) {
        return;
    }
    if (br_on()) {
        br_add_points(BR_CONVEX_FILL, pts, (int)n, rgb_to_565(color));
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_fill_convex(&s, pts, (int)n, rgb_to_565(color));
}

static void gfx_stroke_convex(const ag_point_t *pts, int32_t n, uint32_t color)
{
    if (pts == NULL || n < 2) {
        return;
    }
    if (br_on()) {
        br_add_points(BR_CONVEX_STROKE, pts, (int)n, rgb_to_565(color));
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_stroke_convex(&s, pts, (int)n, rgb_to_565(color));
}

static void gfx_clip(int16_t x, int16_t y, uint16_t w, uint16_t h)
{
    s_clip_x = x;
    s_clip_y = y;
    s_clip_w = w;
    s_clip_h = h;
}

static void gfx_clip_reset(void)
{
    s_clip_x = 0;
    s_clip_y = 0;
    s_clip_w = 0;
    s_clip_h = 0;
}

static void gfx_stroke_rect(int16_t x, int16_t y, uint16_t w, uint16_t h,
                            uint32_t color)
{
    if (br_on()) {
        const int32_t a[5] = {x, y, w, h, rgb_to_565(color)};
        br_add(BR_STROKE_RECT, x, y, w, h, a, 5, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_stroke_rect(&s, x, y, (int32_t)w, (int32_t)h, rgb_to_565(color));
}

static void gfx_fill_round_rect(int16_t x, int16_t y, uint16_t w, uint16_t h,
                                uint16_t r, uint32_t color)
{
    if (br_on()) {
        const int32_t a[6] = {x, y, w, h, r, rgb_to_565(color)};
        br_add(BR_RRECT, x, y, w, h, a, 6, NULL);
        return;
    }
    ag_draw_surf_t s = draw_surf();
    ag_draw_fill_round_rect(&s, x, y, (int32_t)w, (int32_t)h, (int32_t)r,
                            rgb_to_565(color));
}

static ag_err_t gfx_glass(ag_glass_t *out)
{
    if (out == NULL) {
        return -AG_EINVAL;
    }
    if (!s_shim_glass) {
        return -AG_ENODEV;
    }
    if (!gfx_may_present()) {
        return -AG_EPERM;
    }
    ag_port_glass_t g;
    if (!ag_port_panel_glass(&g)) {
        return -AG_ENODEV;
    }
    out->buf[0] = g.buf[0];
    out->buf[1] = g.buf[1];
    out->glass_w = g.glass_w;
    out->glass_h = g.glass_h;
    out->turn = g.turn;
    return AG_OK;
}

static int32_t gfx_glass_back(void)
{
    if (!s_shim_glass || !gfx_may_present()) {
        return -AG_EPERM;
    }
    return (int32_t)ag_port_panel_glass_back();
}

static void gfx_glass_show(void)
{
    if (s_shim_glass && s_screen_on && gfx_may_present()) {
        ag_port_panel_glass_show();
    }
}

const ag_gfx_api_t ag_gfx_api_table = {
    .size = sizeof(ag_gfx_api_t),
    .acquire = gfx_acquire,
    .release = gfx_release,
    .flush = gfx_flush,
    .present = gfx_present,
    .swap = gfx_swap,
    .clear = gfx_clear,
    .fill_rect = gfx_fill_rect,
    .blit = gfx_blit,
    .text = gfx_text,
    .backlight = gfx_backlight,
    .pixel = gfx_pixel,
    .line = gfx_line,
    .circle = gfx_circle,
    .fill_circle = gfx_fill_circle,
    .poly_begin = gfx_poly_begin,
    .poly_vertex = gfx_poly_vertex,
    .poly_fill = gfx_poly_fill,
    .poly_stroke = gfx_poly_stroke,
    .fill_convex = gfx_fill_convex,
    .stroke_convex = gfx_stroke_convex,
    .clip = gfx_clip,
    .clip_reset = gfx_clip_reset,
    .stroke_rect = gfx_stroke_rect,
    .fill_round_rect = gfx_fill_round_rect,
    .blit_key = gfx_blit_key,
    .blit_bind = gfx_blit_bind,
    .blit_copy = gfx_blit_copy,
    .blit_keyed = gfx_blit_keyed,
    .text_fit = gfx_text_fit,
    .blit_src_rect = gfx_blit_src_rect,
    .blit_scaled = gfx_blit_scaled,
    .blit_tiled = gfx_blit_tiled,
    .poly_uv = gfx_poly_uv,
    .poly_fill_tex = gfx_poly_fill_tex,
    .glass = gfx_glass,
    .glass_back = gfx_glass_back,
    .glass_show = gfx_glass_show,
};

/* ---------------------------------------------------------------------- */

bool ag_display_ready(void) { return s_ready; }

bool ag_display_size(uint16_t *w, uint16_t *h)
{
    if (s_w == 0 || s_h == 0) {
        return false;
    }
    if (w != NULL) {
        *w = s_w;
    }
    if (h != NULL) {
        *h = s_h;
    }
    return true;
}

bool ag_display_acquired(void) { return s_acquired; }

void ag_display_lend(bool lent)
{
    if (s_lent == lent) {
        return;
    }
    s_lent = lent;
    /* Coming back, the console has to be told to paint all of itself: what is
       on the glass is a neighbour's picture, not the text we last drew. */
    if (!lent) {
        s_console_gen = 0;
    }
}

ag_pid_t ag_display_owner(void) { return s_owner; }

static void gfx_release(void)
{
    const ag_pid_t self = ag_proc_self();
    if (self != AG_PID_KERNEL) {
        (void)waiting_find(self, AG_PID_KERNEL);
        if (self != s_owner) {
            return; /* not its own: it is somebody else's by now */
        }
    }
    let_go();
}

static uint32_t text_gen(const ag_screen_t *screen)
{
    return screen->generation != 0 ? screen->generation : 1;
}

void ag_display_loading(ag_pid_t pid, bool on)
{
    if (on) {
        s_over_gen = 0;
        s_over_text_us = 0;
        s_over_loading = pid;
    } else if (s_over_loading == pid) {
        /*
         * What it prints is counted from here, before its first instruction.
         * Left to the painter's next pass, a program that said all it had to
         * say at once was taken for the screen as it had been, and its text
         * was never shown (31 Dec 2026).
         */
        s_over_gen = text_gen(ag_console_screen());
        s_over_loading = AG_PID_KERNEL;
    }
}

void ag_display_text_wanted(void)
{
    if (!s_over || s_acquired || s_over_gen == 0) {
        return;
    }
    const ag_pid_t self = ag_proc_self();
    if (self != AG_PID_KERNEL && self == ag_session_focused_pid() &&
        text_gen(ag_console_screen()) != s_over_gen) {
        s_over = false;
    }
}

void ag_display_proc_ended(ag_pid_t pid)
{
    if (pid == AG_PID_KERNEL) {
        return;
    }
    (void)waiting_find(pid, AG_PID_KERNEL);
    ag_display_loading(pid, false);
    if (s_acquired && s_owner == pid) {
        let_go();
    }
}

bool ag_display_held_over(const ag_screen_t *screen)
{
    if (!s_over) {
        return false;
    }
    if (s_acquired || ag_session_focused() != s_over_slot) {
        s_over = false;
        return false;
    }
    if (ag_session_focused_pid() == AG_PID_KERNEL) {
        /* An empty slot, and yet not the end: a launcher on a board without
         * PSRAM is gone before its program comes (proc->then). */
        s_over = ag_session_then_waits(s_over_slot);
        return s_over;
    }
    if (s_over_loading != AG_PID_KERNEL &&
        s_over_loading == ag_session_focused_pid()) {
        return true;
    }
    const uint32_t gen = text_gen(screen);
    if (s_over_gen == 0) {
        s_over_gen = gen;
    }
    if (s_over_text_us == 0) {
        if (gen != s_over_gen) {
            s_over_text_us = ag_port_us();
        }
    } else if (ag_port_us() - s_over_text_us > AG_OVER_TEXT_US) {
        s_over = false;
        return false;
    }
    return true;
}

void ag_display_force_release(void)
{
    /* whoever's context this runs in - Ctrl+\ is read inside the owner's own
     * poll for input - it is taken, not let go */
    const ag_pid_t owner = s_acquired ? s_owner : AG_PID_KERNEL;
    const bool     direct = s_direct;
    s_taking = true;
    let_go();
    s_taking = false;
    (void)waiting_add(owner, direct);
}

void ag_display_focus_back(ag_pid_t pid)
{
    bool direct = false;
    for (int i = 0; i < AG_WAITING_MAX; i++) {
        direct = direct || (s_waiting[i] == pid && s_waiting_direct[i]);
    }
    if (!s_ready || s_acquired || pid == AG_PID_KERNEL ||
        !waiting_find(pid, AG_PID_KERNEL)) {
        /*
         * Every one of these is a slot that cannot be returned to, and all
         * four look the same from outside: the application runs on and the
         * panel never changes.  Said once per switch, which is where the
         * question is asked.
         */
        ag_log(AG_LOG_INFO, "display",
               "focus_back refused for pid %u: ready %d, acquired %d (owner "
               "pid %u)",
               (unsigned)pid, (int)s_ready, (int)s_acquired,
               (unsigned)s_owner);
        return;
    }
    s_acquired = true;
    s_owner = pid;
    s_direct = direct;
    ag_noderdev_screen_taken();
    /*
     * And the drivers, because this is an acquire in all but name.
     *
     * A surfaceless screen decides what to send by this and nothing else: it
     * was told the screen had been let go when the slot was left, and never
     * told it had been taken again.  So the application owned a screen that
     * went on sending the console's text, and the slot could be left and not
     * returned to - the fault Maxim found with a browser, where Alt+2, 3 and
     * 4 switched and Alt+1 did nothing at all.
     */
    drivers_held(true);
    ag_log(AG_LOG_INFO, "display", "pid %u has the screen back",
           (unsigned)pid);
    if (s_surfaceless) {
        return; /* its next present is the picture */
    }
    /* the frame it had, and the buffer it was given to draw in */
    if (s_have_snap && s_snap != NULL && s_front != NULL) {
        memcpy(s_front, s_snap, fb_bytes());
    }
    if (s_back != NULL) {
        memcpy(s_back, s_front, fb_bytes());
        s_draw = s_back;
    } else {
        s_draw = s_front;
    }
    if (direct) {
        return; /* it is drawing its picture anew, and there is none here */
    }
    /* In strips: a program that has its own to send waits for the blit lock, and
     * who holds it for a whole panel is lifted to that program's priority, on the
     * core where sound is made. */
    for (int32_t y = 0; y < (int32_t)s_h; y += 16) {
        panel_present_rows(y, (int32_t)s_h - y < 16 ? (int32_t)s_h - y : 16);
    }
}

void ag_display_show_overlay(const char *label)
{
    if (!s_ready || s_front == NULL) {
        return;
    }
    if (s_have_snap && s_snap != NULL) {
        memcpy(s_front, s_snap, fb_bytes());
    }
    if (label != NULL && label[0] != '\0') {
        /* Dark bar + label at top of the soft framebuffer. */
        fill_rect_raw(0, 0, (int32_t)s_w, 20, 0x1082);
        const uint16_t fg = 0xFFFF;
        const uint16_t bg = 0x1082;
        int32_t cx = 8;
        for (const char *p = label; *p != '\0' && cx + 8 < (int32_t)s_w; p++) {
            draw_glyph(cx, 2, (uint8_t)*p, fg, bg);
            cx += 8;
        }
    }
    s_draw = s_front;
    panel_present();
}

bool ag_display_text_cells(uint16_t *cols, uint16_t *rows)
{
    uint16_t w = 0, h = 0;
    if (!ag_display_size(&w, &h)) {
        return false;
    }
    if (cols != NULL) {
        *cols = (uint16_t)(w / AG_FONT8X16_W);
    }
    if (rows != NULL) {
        *rows = (uint16_t)(h / AG_FONT8X16_H);
    }
    return true;
}

static void paint_console_cell(const ag_screen_t *screen, uint16_t col,
                               uint16_t row, bool invert)
{
    const uint16_t max_cols = (uint16_t)(s_w / AG_FONT8X16_W);
    const uint16_t max_rows = (uint16_t)(s_h / AG_FONT8X16_H);
    if (col >= screen->cols || row >= screen->rows || col >= max_cols ||
        row >= max_rows) {
        return;
    }
    const ag_cell_t cell = ag_screen_at(screen, col, row);
    uint8_t fg = (uint8_t)(cell.attr & 0x0Fu);
    uint8_t bg = (uint8_t)((cell.attr >> 4) & 0x0Fu);
    if (invert) {
        const uint8_t t = fg;
        fg = bg;
        bg = t;
    }
    draw_glyph((int32_t)col * AG_FONT8X16_W, (int32_t)row * AG_FONT8X16_H,
               (uint8_t)cell.ch, k_cga565[fg], k_cga565[bg]);
}

/*
 * Forget what is believed to be on the console.
 *
 * The framebuffer console sends only what changed since the generation it
 * last drew, which is right until the screen underneath is replaced by a
 * different one - a slot switch - and then "what changed" is a comparison
 * against somebody else's picture.
 */
void ag_display_console_dirty(void) { s_console_gen = 0; }

void ag_display_render_console(const ag_screen_t *screen)
{
    if (!s_ready || s_acquired || s_lent || s_front == NULL ||
        screen == NULL || ag_display_held_over(screen)) {
        return;
    }

    /*
     * A scroll is a full repaint here, which is exactly what it cost before
     * this existed - the saving is for the renderers that talk over a wire.
     *
     * The screen's dirty set moves with the picture now, so repainting only
     * the dirty rows without moving the pixels as well would leave the old
     * text on the glass.  Moving them is a memmove of the framebuffer and
     * worth doing; it is left for the next hand, because this path costs no
     * bytes on any wire and the flush to the panel that follows is unchanged
     * either way.
     */
    const bool full = (s_console_gen == 0) || ag_screen_scrolled(screen) > 0u;
    const bool dirty = full || ag_screen_any_dirty(screen);
    const bool want_caret = screen->cursor_visible;
    const bool lit =
        want_caret &&
        (((uint64_t)ag_port_us() / 530000ull) % 2ull == 0ull);

    if (!dirty && !want_caret && s_caret_col < 0) {
        return;
    }

    const uint16_t cols = screen->cols;
    const uint16_t rows = screen->rows;
    const uint16_t max_cols = (uint16_t)(s_w / AG_FONT8X16_W);
    const uint16_t max_rows = (uint16_t)(s_h / AG_FONT8X16_H);
    const uint16_t draw_cols = cols < max_cols ? cols : max_cols;
    const uint16_t draw_rows = rows < max_rows ? rows : max_rows;

    /* The pixel rows repainted, so that only they are presented: a whole
     * 640x480 present on a turned RGB panel is ~25 ms of PSRAM writing, and
     * a prompt that prints one line does not need it. */
    int32_t painted0 = -1;
    int32_t painted1 = -1;
    if (dirty) {
        for (uint16_t row = 0; row < draw_rows; row++) {
            if (!full && !ag_screen_row_dirty(screen, row)) {
                continue;
            }
            for (uint16_t col = 0; col < draw_cols; col++) {
                paint_console_cell(screen, col, row, false);
            }
            if (painted0 < 0) {
                painted0 = (int32_t)row * AG_FONT8X16_H;
            }
            painted1 = ((int32_t)row + 1) * AG_FONT8X16_H;
        }
        s_console_gen = screen->generation != 0 ? screen->generation : 1;
    }

    int32_t carety0 = -1;
    int32_t carety1 = -1;
    if (s_caret_col >= 0 &&
        (!lit || s_caret_col != (int16_t)screen->cur_x ||
         s_caret_row != (int16_t)screen->cur_y)) {
        paint_console_cell(screen, (uint16_t)s_caret_col, (uint16_t)s_caret_row,
                           false);
        carety0 = (int32_t)s_caret_row * AG_FONT8X16_H;
        carety1 = carety0 + AG_FONT8X16_H;
        s_caret_col = -1;
    }
    /*
     * Only when the lit caret is not already on the glass where it belongs:
     * it has just come on, it has moved, or its row was repainted under it.
     * This used to repaint and present the caret's row on every console tick
     * for as long as it was lit - measured on the Touch-LCD-2.8B, ~18 strips
     * a second at an idle prompt, each one a full present.
     */
    const bool caret_shown = s_caret_col == (int16_t)screen->cur_x &&
                             s_caret_row == (int16_t)screen->cur_y;
    if (lit && (dirty || !caret_shown)) {
        paint_console_cell(screen, screen->cur_x, screen->cur_y, true);
        const int32_t y = (int32_t)screen->cur_y * AG_FONT8X16_H;
        if (carety0 < 0 || y < carety0) {
            carety0 = y;
        }
        if (y + AG_FONT8X16_H > carety1) {
            carety1 = y + AG_FONT8X16_H;
        }
        s_caret_col = (int16_t)screen->cur_x;
        s_caret_row = (int16_t)screen->cur_y;
    }

    if (full) {
        panel_present();
        return;
    }
    if (painted0 >= 0) {
        if (carety0 < 0 || painted0 < carety0) {
            carety0 = painted0;
        }
        if (painted1 > carety1) {
            carety1 = painted1;
        }
    }
    if (carety0 >= 0) {
        panel_present_rows(carety0, carety1 - carety0);
    }
}

ag_err_t ag_display_dump_ppm(const char *path, const char *cwd, bool live)
{
    if (!s_ready || s_front == NULL || path == NULL) {
        return -AG_ENODEV;
    }

    /*
     * Prefer the last graphics snapshot when text has already been painted
     * back over the live buffer - that is the usual case right after `run`.
     */
    const uint16_t *src = s_front;
    if (!live && !s_acquired && s_have_snap && s_snap != NULL) {
        src = s_snap;
    }

    const ag_handle_t h =
        ag_vfs_open(path, cwd, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) {
        return (ag_err_t)h;
    }

    char header[64];
    const int hdr_len =
        snprintf(header, sizeof(header), "P6\n%u %u\n255\n", (unsigned)s_w,
                 (unsigned)s_h);
    if (hdr_len <= 0 ||
        ag_vfs_write(h, header, (size_t)hdr_len) != (int32_t)hdr_len) {
        ag_vfs_close(h);
        return -AG_EIO;
    }

    /* Convert RGB565 → RGB888 in small chunks so we do not need another fb. */
    uint8_t chunk[96]; /* 32 pixels */
    size_t  fill = 0;
    const uint32_t pixels = (uint32_t)s_w * (uint32_t)s_h;
    for (uint32_t i = 0; i < pixels; i++) {
        const uint16_t c = src[i];
        const uint8_t  r = (uint8_t)(((c >> 11) & 0x1Fu) * 255u / 31u);
        const uint8_t  g = (uint8_t)(((c >> 5) & 0x3Fu) * 255u / 63u);
        const uint8_t  b = (uint8_t)((c & 0x1Fu) * 255u / 31u);
        chunk[fill++] = r;
        chunk[fill++] = g;
        chunk[fill++] = b;
        if (fill == sizeof(chunk)) {
            if (ag_vfs_write(h, chunk, fill) != (int32_t)fill) {
                ag_vfs_close(h);
                return -AG_EIO;
            }
            fill = 0;
        }
    }
    if (fill > 0) {
        if (ag_vfs_write(h, chunk, fill) != (int32_t)fill) {
            ag_vfs_close(h);
            return -AG_EIO;
        }
    }

    ag_vfs_close(h);
    return AG_OK;
}

/*
 * What has to be left over after the framebuffers.
 *
 * Enough for the shell, a process arena and a driver or two - which on the
 * boards where this matters is most of what is there.  On a machine with room
 * to spare the test always passes and nothing changes.
 */
#define AG_DISPLAY_SPARE (48u * 1024u)

ag_err_t ag_display_init(void)
{
    const ag_board_t *board = ag_board();
    const char       *driver = board->display.driver;

    if (driver[0] == '\0' || ag_path_icmp(driver, "none") == 0) {
        ag_log(AG_LOG_INFO, "display", "disabled (display.driver=none)");
        return AG_OK;
    }

    uint16_t w = board->display.width;
    uint16_t h = board->display.height;
    if (w == 0) {
        w = AG_DISPLAY_DEFAULT_W;
    }
    if (h == 0) {
        h = AG_DISPLAY_DEFAULT_H;
    }
    if (w > AG_DISPLAY_MAX_W) {
        w = AG_DISPLAY_MAX_W;
    }
    if (h > AG_DISPLAY_MAX_H) {
        h = AG_DISPLAY_MAX_H;
    }

    /*
     * No surface at all, and the panel driver does the showing.  Nothing is
     * allocated: fb0 would be a display device with no display in it.
     *
     * One thing IS registered, and only where it applies - see the shim
     * above: under QEMU the screen is a framebuffer this port owns rather
     * than a driver that takes rectangles, and without a rectangle-taking
     * device there is nothing for a surfaceless application to present to.
     * On real hardware ag_port_panel_open fails and the panel .SYS is the
     * device, which is the arrangement this mode was written for.
     */
    if (ag_path_icmp(driver, "panel") == 0) {
        s_surfaceless = true;
        s_ready = true;

        /*
         * A panel the chip scans out of two buffers of its own (BOARD.CFG
         * [panel] type = rgb), and no system picture at all: the console
         * reaches the glass a strip at a time through panel0, and an
         * application that wants every pixel draws straight into the buffer
         * not on show (gfx->glass).  On the Touch-LCD-2.8B that is the 600 KB
         * a picture would cost, at 640x480.
         */
        uint16_t gw = 0;
        uint16_t gh = 0;
        ag_port_glass_t glass;
        if (ag_panel_rgb_setup(&gw, &gh) == AG_OK && ag_port_panel_glass(&glass)) {
            s_shim_glass = true;
            s_shim_w = gw;
            s_shim_h = gh;
            const ag_dev_desc_t gdesc = {
                .name = "panel0",
                .driver = "rgbglass",
                .cls = AG_DEV_DISPLAY,
                .flags = 0,
                .ops = &k_shim_ops,
                .class_ops = &k_glass_class_ops,
                .priv = NULL,
            };
            if (ag_dev_register(&gdesc, &s_dev) == AG_OK) {
                ag_panel_rgb_light(true);
                ag_log(AG_LOG_INFO, "display",
                       "no system surface; %ux%u RGB glass, panel0 takes "
                       "rectangles, applications may draw the glass",
                       (unsigned)gw, (unsigned)gh);
                return AG_OK;
            }
            s_shim_glass = false;
        }

        void *fb = NULL;
        if (ag_port_panel_open(w, h, &fb) && fb != NULL) {
            s_shim_fb = (uint16_t *)fb;
            s_shim_w = w;
            s_shim_h = h;
            const ag_dev_desc_t desc = {
                .name = "panel0",
                .driver = "fbpanel",
                .cls = AG_DEV_DISPLAY,
                .flags = 0,
                .ops = &k_shim_ops,
                .class_ops = &k_shim_class_ops,
                .priv = fb,
            };
            if (ag_dev_register(&desc, &s_dev) == AG_OK) {
                ag_log(AG_LOG_INFO, "display",
                       "no system surface; %ux%u panel0 takes rectangles",
                       (unsigned)w, (unsigned)h);
                return AG_OK;
            }
            s_shim_fb = NULL;
        }

        ag_log(AG_LOG_INFO, "display",
               "no system surface; applications bring their own (present)");
        return AG_OK;
    }

    /* Soft is the only backend without a board; unknown names fall back to it. */
    if (ag_path_icmp(driver, "soft") != 0) {
        ag_log(AG_LOG_WARN, "display",
               "driver '%s' not built in; using soft framebuffer", driver);
    }

    /*
     * A panel the chip scans out of memory (BOARD.CFG [panel] type = rgb) has
     * its picture in the port, like QEMU's window: told about here, attached
     * just below.  Its size is the glass's, whatever [display] says.
     */
    uint16_t   rgb_w = 0;
    uint16_t   rgb_h = 0;
    const bool rgb = ag_panel_rgb_setup(&rgb_w, &rgb_h) == AG_OK;
    if (rgb && (rgb_w != w || rgb_h != h)) {
        ag_log(AG_LOG_WARN, "display",
               "[display] %ux%u, but the panel shows %ux%u: using the panel's",
               (unsigned)w, (unsigned)h, (unsigned)rgb_w, (unsigned)rgb_h);
        w = rgb_w;
        h = rgb_h;
    }

    const size_t bytes = (size_t)w * (size_t)h * sizeof(uint16_t);
    uint16_t *front = NULL;
    bool      owned = false;

    /* Prefer QEMU's dedicated FB so flush/refresh stays address-valid. */
    if (!panel_try_attach(w, h, &front)) {
        front = (uint16_t *)ag_port_alloc(
            bytes, AG_MEM_SLOW | AG_MEM_BYTE);
        if (front == NULL) {
            front = (uint16_t *)ag_port_alloc(
                bytes, AG_MEM_FAST | AG_MEM_BYTE);
        }
        if (front == NULL) {
            /*
             * No room for a frame is not no graphics.
             *
             * This used to fail the whole devices stage with -12, which is why
             * the Audio Kit had to be told `driver = none` and had no picture
             * at all.  With no surface the primitives are played back a strip
             * at a time straight to whichever display driver there is (the
             * band renderer, br_render) - the same as `driver = panel`, chosen
             * here because the memory chose it.
             */
            ag_log(AG_LOG_WARN, "display",
                   "no memory for a %ux%u framebuffer (%u KB); drawing without "
                   "one, a strip at a time, to the display drivers",
                   (unsigned)w, (unsigned)h, (unsigned)(bytes / 1024u));
            s_surfaceless = true;
            s_ready = true;
            return AG_OK;
        }
        owned = true;
    }

    /*
     * Back buffer and snapshot are each another whole framebuffer.
     *
     * All three or one, and the decision is made once: on a board where a
     * single surface is already a third of the free heap, taking three of them
     * does not merely leave the application short - it leaves the *system*
     * short, and the way that shows up is the SD card failing to mount two
     * boot stages later with a memory error nobody would connect to graphics.
     * Measured on the 2.4 inch ESP32 board: 160x120 is 37 KB, three of those
     * is 112, and the card needs what is left.
     *
     * Everything below copes with having only the front buffer: no back means
     * single-buffered - which for a panel driven over SPI is what it was
     * anyway, since the pixels are pushed rather than pointed at - and no
     * snapshot means gfxdump reads the live surface.
     */
    uint16_t *back = NULL;
    uint16_t *snap = NULL;

    if (ag_port_mem_free(AG_MEM_FAST | AG_MEM_BYTE) >=
        2u * bytes + AG_DISPLAY_SPARE) {
        back = (uint16_t *)ag_port_alloc(bytes, AG_MEM_SLOW | AG_MEM_BYTE);
        if (back == NULL) {
            back = (uint16_t *)ag_port_alloc(bytes, AG_MEM_FAST | AG_MEM_BYTE);
        }
        snap = (uint16_t *)ag_port_alloc(bytes, AG_MEM_SLOW | AG_MEM_BYTE);
        if (snap == NULL) {
            snap = (uint16_t *)ag_port_alloc(bytes, AG_MEM_FAST | AG_MEM_BYTE);
        }
    }

    memset(front, 0, bytes);
    if (back != NULL) {
        memset(back, 0, bytes);
    }
    s_front = front;
    s_back = back;
    s_draw = front;
    ag_noderdev_stable_surface(front, w, h);
    s_front_owned = owned;
    s_snap = snap;
    s_w = w;
    s_h = h;
    s_stride = (uint32_t)w * sizeof(uint16_t);
    s_acquired = false;
    s_have_snap = false;
    s_console_gen = 0;

    const ag_dev_desc_t desc = {
        .name = "fb0",
        .driver = "soft",
        .cls = AG_DEV_DISPLAY,
        .flags = 0,
        .ops = &k_fb_ops,
        .class_ops = &k_fb_class_ops,
        .priv = front,
    };
    const ag_err_t err = ag_dev_register(&desc, &s_dev);
    if (err != AG_OK) {
        if (owned) {
            ag_port_free(front);
        }
        if (back != NULL) {
            ag_port_free(back);
        }
        if (snap != NULL) {
            ag_port_free(snap);
        }
        ag_noderdev_stable_surface(NULL, 0, 0);
        s_front = NULL;
        s_back = NULL;
        s_draw = NULL;
        s_snap = NULL;
        return err;
    }

    s_ready = true;
    if (s_panel) {
        ag_log(AG_LOG_INFO, "display",
               "soft %ux%u RGB565 (%u KB)%s as fb0 + %s",
               (unsigned)w, (unsigned)h, (unsigned)(bytes / 1024u),
               back != NULL ? " + back" : "",
               rgb ? "RGB panel" : "QEMU RGB window");
        panel_present();
        if (rgb) {
            /* Lit only now, so the first thing on the glass is a picture
             * rather than whatever the controller woke up with. */
            ag_panel_rgb_light(true);
        }
    } else {
        ag_log(AG_LOG_INFO, "display", "soft %ux%u RGB565 (%u KB)%s as fb0",
               (unsigned)w, (unsigned)h, (unsigned)(bytes / 1024u),
               back != NULL ? " + back" : "");
    }
    return AG_OK;
}
