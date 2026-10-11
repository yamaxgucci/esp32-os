/*
 * ArgonOS port contract - a screen the machine can actually show.
 *
 * ArgonOS draws into a framebuffer of its own and knows nothing about panels:
 * the font, the blitter, the dirty rectangles, the double buffering and the
 * text console on top of them are all in src/dev/display.c and src/dev/draw.c,
 * and none of it is here.  What is here is the last step - putting rows on
 * something a person can look at.
 *
 * What a port must supply:
 *
 *   bool ag_port_panel_open(uint16_t w, uint16_t h, void **fb)
 *   void ag_port_panel_present(int32_t y, int32_t h)
 *
 * open() answers false when this machine has no panel, which is the common
 * case: the system runs perfectly well with a serial console and a soft
 * framebuffer nobody displays, and `gfxdump` writes that framebuffer to a file.
 *
 * On success *fb is RGB565, w*h*2 bytes, tightly packed, and it belongs to the
 * port - the caller draws into it and never frees it.  Handing back the panel's
 * own memory is the point: it means presenting is a register write rather than
 * a copy of the whole screen.
 *
 * present() shows rows y .. y+h.  Rows, not rectangles, and that is not a
 * simplification - it is the contract.  A partial-width region is not
 * contiguous in a framebuffer, and a panel that is handed a pointer plus a
 * width and a height reads w*h pixels straight from it: the top-left corner of
 * the frame gets painted into the region, which looks like console text
 * reappearing in the middle of the screen in diagonal bands.  Presenting whole
 * rows costs nothing on the caller's side, because the copy it paid for was
 * already narrow.
 *
 * present() must not block waiting for the panel.  A guest that spins on a
 * status bit belonging to something that only moves when the guest yields is a
 * deadlock, and the emulator is exactly that shape.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_PANEL_H
#define ARGON_PORT_PANEL_H

#include <stdbool.h>
#include <stdint.h>

bool ag_port_panel_open(uint16_t w, uint16_t h, void **fb);
void ag_port_panel_present(int32_t y, int32_t h);

/*
 * A parallel-RGB panel on real hardware, described before open() (optional).
 *
 * Such a panel has no memory of its own: the chip streams every pixel to it,
 * sixty-odd times a second, by DMA out of a frame buffer.  So "the panel's own
 * memory" that open() hands back exists here too - but the glass need not be
 * the shape of the picture.  `turn` is the quarter turns from the picture the
 * system draws to the glass; with one, the picture's (x, y) lands on glass row
 * x, column glass_w-1-y, and open() is asked for glass_h x glass_w.
 *
 * Whatever the controller needs said to it before it shows anything - the
 * ST7701's forty-odd commands over a 3-wire bus - is the caller's business and
 * is done before this; the port only scans.  The backlight is the caller's too.
 *
 * TWO frame buffers sit behind it, in slow memory, and the glass is switched
 * from one to the other only between frames: what is on the glass is always a
 * whole picture, never half of the old one and half of the new.  The cost is
 * that present() may wait - for at most two refreshes - until the switch it
 * asked for last time has happened, because until then the buffer it would
 * write into is the one on the glass.  That wait is on an interrupt, not on a
 * guest spinning, so the deadlock the note above is about cannot happen here.
 *
 * Answers false when this port has no such hardware.
 */
typedef struct {
    uint16_t glass_w; /* pixels across one scanned row               */
    uint16_t glass_h; /* rows                                        */
    uint8_t  turn;    /* 0 or 1 quarter turn, picture to glass       */
    uint32_t pclk_hz;
    bool     pclk_neg; /* data sampled on the falling edge            */
    int8_t   hsync, vsync, de, pclk, disp; /* -1 when not wired      */
    int8_t   data[16];                     /* D0..D15, blue low      */
    uint16_t hsync_pulse, hsync_back, hsync_front;
    uint16_t vsync_pulse, vsync_back, vsync_front;
} ag_port_rgb_panel_t;

bool ag_port_panel_rgb(const ag_port_rgb_panel_t *cfg);

#endif /* ARGON_PORT_PANEL_H */
