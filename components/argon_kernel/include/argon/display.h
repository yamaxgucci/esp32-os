/*
 * ArgonOS - local display (soft framebuffer for QEMU; panel drivers later).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_DISPLAY_H
#define ARGON_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>
#include <argon/screen.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Allocates the soft RGB565 framebuffer (PSRAM), registers `fb0`, and wires
 * the gfx ABI.  Size comes from BOARD.CFG `[display]`; default 640x400 soft
 * (80×25 text cells at 8×16).
 * Under Espressif QEMU, also attaches the virtual RGB panel so `gfx_flush`
 * and console blits appear in an SDL window (`argon run -Gfx`).
 * A driver of `none` or a zero size skips the device (headless).
 */
ag_err_t ag_display_init(void);

/*
 * A parallel-RGB panel described by BOARD.CFG [panel] (src/dev/panelrgb.c):
 * tells its controller what it needs and hands the scan-out to the port.
 * -AG_ENODEV when the board has no such section.  On success *w x *h is the
 * picture the glass shows, which the soft surface must match.
 */
ag_err_t ag_panel_rgb_setup(uint16_t *w, uint16_t *h);
/* The backlight [panel] names, if it names one. */
void ag_panel_rgb_light(bool on);

bool ag_display_ready(void);

/*
 * The surface, in pixels.  False when there is none - a headless board, or one
 * whose [display] says `none`.
 *
 * Here because a pointer has to be clamped to something (src/dev/hidptr.c) and
 * asking gfx->acquire for the size would take the display away from whoever
 * has it.  Reporting the size is not owning it.
 */
bool ag_display_size(uint16_t *w, uint16_t *h);

/*
 * The same surface counted in character cells - what the framebuffer console
 * can actually show, at the cell size this module draws with.  False when
 * there is no surface.
 *
 * Here rather than computed by the caller because the cell size belongs to
 * whoever draws the glyphs, and it is not the same everywhere: the
 * framebuffer console uses 8x16, a panel driver with text ops uses 8x8.  A
 * caller that divides by its own guess gets a console half of which is off
 * the glass, which is the bug this exists to stop.
 */
bool ag_display_text_cells(uint16_t *cols, uint16_t *rows);

/* True while an application holds the framebuffer (text blit is suspended). */
bool ag_display_acquired(void);

/*
 * The glass is a neighbour's for now, or is this board's again.  The console
 * keeps its text and its serial output and stops painting it on the screen:
 * a picture arriving over a wire has no pid here to acquire with, and without
 * this the console blits over it.
 */
void ag_display_lend(bool lent);

/* Pid that called acquire, or AG_PID_KERNEL when free. */
ag_pid_t ag_display_owner(void);

/*
 * Force-release graphics (focus lost / break-in).  Keeps the snapshot for
 * Alt-Tab preview.  Safe when not acquired.
 */
void ag_display_force_release(void);

/*
 * The focus came back to `pid`: if the screen was taken from it by force
 * (not let go by itself), it has it again, showing the frame it had.  An
 * application acquires once and draws for ever; without this, one that
 * had its slot switched away and back drew into a screen it no longer
 * held, every flush dropped, and the glass kept the shell (30 Sep 2026:
 * Fallout after Ctrl+\ and Alt+1).
 */
void ag_display_focus_back(ag_pid_t pid);

/* A process's image is being read, or is there (ag_display_held_over). */
void ag_display_loading(ag_pid_t pid, bool on);

/*
 * The calling process is about to wait for input.  One that has printed
 * something and has not taken the screen is a text program: its text is shown
 * now, whatever picture was being kept (ag_display_held_over).
 */
void ag_display_text_wanted(void);

/* A process is over: the screen if it had it, and its place in the queue. */
void ag_display_proc_ended(ag_pid_t pid);

/*
 * Nobody has the screen, and its last picture is to stay: one graphical
 * program is giving way to another.  Asked by whoever paints the console, on
 * every pass; what it did not paint it owes in full.
 */
bool ag_display_held_over(const ag_screen_t *screen);

/* Present the last snap with a one-line label (Alt-Tab overlay). */
void ag_display_show_overlay(const char *label);

/*
 * The screen, off.  Nothing is sent to the panel while it is off - a dark
 * panel that is still being written to costs the bus traffic and the copy for
 * a picture nobody can see - and the soft backlight, where a machine has one,
 * goes with it.  Turning it back on repaints in full: the console clears what
 * changed at the end of every tick, so the rows missed while it was off are
 * not recoverable and are not worth remembering.
 *
 * The panel's own light is not here.  It is on a pin that belongs to a
 * loadable driver, and it is reached with AG_IOC_DISPLAY_BACKLIGHT; see
 * src/core/powerctl.c, which calls both.
 */
void ag_display_power(bool on);
bool ag_display_powered(void);

/* The gfx subtable wired into ag_api_t.  acquire fails until init succeeds. */
extern const ag_gfx_api_t ag_gfx_api_table;

/*
 * When the soft display is local and not acquired, blit the virtual text
 * screen into the framebuffer.  Called from the console tick.
 */
void ag_display_render_console(const ag_screen_t *screen);

/* Throw away what this believes is already on the console: the screen it was
 * comparing against has been swapped for another slot's. */
void ag_display_console_dirty(void);

/*
 * Write a framebuffer as a binary PPM (P6) to `path`.
 * `cwd` is for a relative path (same convention as ag_vfs_open).
 * When `live` is false, prefer the last released graphics snapshot if one
 * exists - that is what `gfxdump` after `run` wants.  When true, dump the
 * live soft buffer (text console after a blit, or the acquired frame).
 */
ag_err_t ag_display_dump_ppm(const char *path, const char *cwd, bool live);

#ifdef __cplusplus
}
#endif

#endif /* ARGON_DISPLAY_H */
