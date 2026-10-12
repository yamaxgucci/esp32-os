/*
 * ArgonOS port: ESP-IDF - the virtual RGB panel Espressif's QEMU provides.
 *
 * On real hardware there is no such device and open() says so; the driver for a
 * real panel (ST7789, ILI9341, an RGB LCD) goes here beside it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
/*
 * Before the #if, and that is the whole point: nothing else here pulls
 * sdkconfig.h in - panel.h is two standard headers - so without this the
 * option below is simply undefined, the stub compiles, ag_port_panel_open
 * always answers false, and `argon run -Gfx` shows a black window with no
 * error printed anywhere.  camera_hw.c and usb_hw.c include it for the same
 * reason; this file did not.
 */
#include "sdkconfig.h"

#include <argon/port/panel.h>

/*
 * Needed for CONFIG_ARGON_PANEL_QEMU below, and its absence is why the
 * emulator's window was black for as long as it was.
 *
 * An undefined macro in #if is zero, not an error, so without this the whole
 * file compiled down to the "there is no panel here" half and open() answered
 * false without a word.  Everything downstream then behaved correctly and
 * uselessly: the display driver allocated a soft surface, applications drew
 * into it, and QEMU showed its own default 800x600 window with nothing in it.
 *
 * Every other file in this port includes this header.  This one was the
 * exception, and the only visible trace was a window that was the wrong size.
 */
#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if CONFIG_ARGON_PANEL_QEMU

#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_qemu_rgb.h"
#include "esp_log.h"

#include <argon/port/task.h>
#include <argon/port/time.h>

/*
 * QEMU RGB MMIO (see espressif/qemu hw/display/esp_rgb.c).  Do NOT call
 * esp_lcd_rgb_qemu_refresh: it busy-waits on UPDATE_STATUS.ENA, and that bit
 * only clears from QEMU's display thread - a guest spin with no yield deadlocks
 * the emulator and the guest together.  Do not wait on every kick either: that
 * capped gfx at ~32 fps.  Wait only when the new region does not cover the one
 * still in flight.
 */
enum {
    RGB_MMIO_UPDATE_FROM = 0x08u / 4u,
    RGB_MMIO_UPDATE_TO = 0x0cu / 4u,
    RGB_MMIO_UPDATE_CONTENT = 0x10u / 4u,
    RGB_MMIO_UPDATE_STATUS = 0x14u / 4u,
};

#define RGB_MMIO_BASE 0x21000000u

static esp_lcd_panel_handle_t s_panel;
static uint8_t               *s_fb;
static uint16_t               s_w;
static uint16_t               s_h;
static size_t                 s_stride;
static int32_t                s_y0; /* last kicked row range, exclusive y1 */
static int32_t                s_y1;

bool ag_port_panel_open(uint16_t w, uint16_t h, void **fb)
{
    if (fb == NULL || w == 0 || h == 0) {
        return false;
    }
    if (s_panel != NULL) {
        *fb = s_fb;
        return true;
    }

    const esp_lcd_rgb_qemu_config_t cfg = {
        .width = w,
        .height = h,
        .bpp = RGB_QEMU_BPP_16,
    };

    esp_lcd_panel_handle_t panel = NULL;
    const esp_err_t       rc = esp_lcd_new_rgb_qemu(&cfg, &panel);
    if (rc != ESP_OK || panel == NULL) {
        /*
         * Said out loud, because the silent version of this cost an afternoon.
         * The display driver falls back to a soft surface nobody shows, and
         * from the outside that looks exactly like an application that draws
         * nothing: an SDL window at QEMU's own default size, staying black.
         *
         * ESP_ERR_NOT_SUPPORTED here means the emulator did not identify
         * itself - either this is real hardware, or QEMU was started without
         * the machine's `graphics=on` option, which is off by default and is
         * what instantiates the panel at all.
         */
        ESP_LOGW("panel",
                 "no QEMU RGB panel (%s); is the machine started with "
                 "graphics=on?",
                 esp_err_to_name(rc));
        return false;
    }
    (void)esp_lcd_panel_reset(panel);
    (void)esp_lcd_panel_init(panel);

    void *qfb = NULL;
    if (esp_lcd_rgb_qemu_get_frame_buffer(panel, &qfb) != ESP_OK ||
        qfb == NULL) {
        (void)esp_lcd_panel_del(panel);
        return false;
    }

    s_panel = panel;
    s_fb = (uint8_t *)qfb;
    s_w = w;
    s_h = h;
    s_stride = (size_t)w * 2u;
    *fb = qfb;
    return true;
}

static void wait_idle(void)
{
    volatile uint32_t *const rgb = (volatile uint32_t *)RGB_MMIO_BASE;
    const int64_t            deadline = ag_port_us() + 50000; /* 50 ms */
    int                      yields = 0;

    while ((rgb[RGB_MMIO_UPDATE_STATUS] & 1u) != 0) {
        if (ag_port_us() >= deadline) {
            break;
        }
        if (yields < 8) {
            ag_port_task_yield();
            yields++;
        } else {
            ag_port_task_delay(1);
        }
    }
}

void ag_port_panel_present(int32_t y, int32_t h)
{
    if (s_panel == NULL || s_fb == NULL) {
        return;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > (int32_t)s_h) {
        h = (int32_t)s_h - y;
    }
    if (h <= 0) {
        return;
    }

    volatile uint32_t *const rgb = (volatile uint32_t *)RGB_MMIO_BASE;
    /*
     * Replacing an in-flight *larger* blit with a smaller one leaves stale rows
     * in the window (a dirty benchmark on top of the loading banner).  A kick
     * that is the same size or larger may overwrite: dropping a full frame is
     * how ~130 fps full redraw stays possible.
     */
    if ((rgb[RGB_MMIO_UPDATE_STATUS] & 1u) != 0) {
        const bool covers = (y <= s_y0) && ((y + h) >= s_y1);
        if (!covers) {
            wait_idle();
            /*
             * Fifty milliseconds and still busy.  Writing the registers now
             * would replace a request QEMU has not finished, and the rows it
             * had not reached would never be copied at all - a torn frame
             * rather than a dropped one, which stays on the glass until
             * something happens to redraw those rows.  So widen this request
             * to cover what is pending: a wider copy costs pixels, a truncated
             * one costs correctness.
             *
             * Not what caused the desktop shell's first paint to arrive in
             * halves, which was the display owner flushing before its session
             * slot had focus (see gfx_may_present in src/dev/display.c) - but
             * looked exactly like it, and is worth not leaving open.
             */
            if ((rgb[RGB_MMIO_UPDATE_STATUS] & 1u) != 0) {
                if (s_y0 < y) {
                    h += y - s_y0;
                    y = s_y0;
                }
                if (s_y1 > y + h) {
                    h = s_y1 - y;
                }
                if (y + h > (int32_t)s_h) {
                    h = (int32_t)s_h - y;
                }
            }
        }
    }

    /* X in the high half, Y in the low one, per rgb_qemu_dev_t.  Ends are
     * exclusive. */
    rgb[RGB_MMIO_UPDATE_FROM] = (uint32_t)y;
    rgb[RGB_MMIO_UPDATE_TO] = ((uint32_t)s_w << 16) | (uint32_t)(y + h);
    rgb[RGB_MMIO_UPDATE_CONTENT] =
        (uint32_t)(uintptr_t)(s_fb + (size_t)y * s_stride);
    rgb[RGB_MMIO_UPDATE_STATUS] = 1u; /* ENA; QEMU clears asynchronously */
    s_y0 = y;
    s_y1 = y + h;
    ag_port_task_yield();
}

/* The emulator's window is the only panel there is here. */
bool ag_port_panel_rgb(const ag_port_rgb_panel_t *cfg)
{
    (void)cfg;
    return false;
}

bool ag_port_panel_glass(ag_port_glass_t *out)
{
    (void)out;
    return false;
}
int  ag_port_panel_glass_back(void) { return -1; }
void ag_port_panel_glass_show(void) {}
void ag_port_panel_glass_rect(const uint16_t *px, uint32_t stride, int32_t x,
                              int32_t y, int32_t w, int32_t h)
{
    (void)px; (void)stride; (void)x; (void)y; (void)w; (void)h;
}

#elif SOC_LCD_RGB_SUPPORTED /* a real parallel-RGB panel, the S3's LCD_CAM */

#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "esp_private/gdma.h"
#include "hal/dma_types.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/*
 * Two buffers in the panel's own shape, in PSRAM; the picture the system draws
 * into is a third, in its own shape.  present() carries the rows that changed
 * from the picture into whichever of the two is not on the glass - turning
 * them a quarter on the way when the glass is the other way round - and asks
 * for that one; the driver changes over where one frame ends and the next
 * begins, so the glass never shows half of one picture and half of another.
 *
 * Why the picture is not one of the two: turned, it cannot be - the system's
 * drawing, and every application handed `fb`, writes rows of the picture.
 * Measured on the Touch-LCD-2.8B (11 Oct 2026): a whole 640x480 frame turned
 * into PSRAM took 23 ms, exactly a plain linear 600 KB write there.  The PSRAM
 * write speed is the bound either way; the turn is free.
 *
 * THE GLASS IS FED FROM INTERNAL RAM, ten rows at a time ("bounce buffers"),
 * which the driver refills by copying out of the PSRAM buffer in an interrupt.
 * That is how WaveShare's own firmware for this board drives it, and it is not
 * optional.  Fed straight out of PSRAM by DMA, the panel shares one bus with
 * the flash the code runs from, and every wait on it starves the stream: the
 * glass showed bursts of frames shifted by up to half a screen, ~2 a second
 * at an idle prompt at 30 MHz, more under load - counted at the blank by where
 * the DMA stood.  It cost two other detours first: IDF's restart path on this
 * chip only knows buffer 0 without bounce buffers, so two buffers were one.
 * Through bounce buffers all of that is the driver's ordinary, public path.
 * The price is the copy: 14% of the core the panel's interrupt is on (core 0,
 * the system's; applications run on core 1) at 30 MHz / 70 Hz - measured as
 * the laps a register-only loop lost against the same loop before the panel
 * started.  A present of a caret's rows costs ~3.3 ms.
 *
 * The copy into them is by DMA (below), which reads PSRAM past the CPU's
 * cache, so whatever is drawn into a buffer is written back before that
 * buffer is asked for.
 */

/* Rows a bounce buffer holds, unless [panel] bounce_rows says otherwise. */
enum { RGB_BOUNCE_ROWS = 10 };
static uint16_t s_bounce_rows = RGB_BOUNCE_ROWS;

static ag_port_rgb_panel_t    s_rgb_cfg;
static bool                   s_rgb_have_cfg;
static esp_lcd_panel_handle_t s_rgb;
static uint16_t              *s_glass[2];
static uint16_t              *s_pic;
static uint16_t               s_pw;
static uint16_t               s_ph;
static int                    s_shown;  /* which of s_glass[] was asked for last */
static SemaphoreHandle_t      s_rgb_lock; /* present() comes from more than one task */
static SemaphoreHandle_t      s_done;   /* a frame has been copied out */
static volatile uint32_t      s_frames; /* frames copied out so far */
/*
 * The bounce buffers are filled here, not by the driver (no_fb): the frame
 * buffers are ours, and the one a frame is copied from is chosen as the frame
 * begins - s_want, asked for by a switch; s_scan, the one being copied now.
 */
static volatile int           s_want;
static volatile int           s_scan;
static size_t                 s_glass_bytes;
/* The instrument: fills that missed their slot, and how. */
static uint32_t               s_bb_period_us; /* one bounce buffer on the wire */
static volatile uint32_t      s_fills;
static volatile uint32_t      s_fill_late;    /* the copy outlasted the slot */
static volatile uint32_t      s_fill_gap;     /* the interrupt itself came late */
static volatile uint32_t      s_fill_worst_us;
static volatile uint32_t      s_fill_last_us;
static esp_timer_handle_t     s_fill_timer;
/*
 * THE COPY INTO A BOUNCE BUFFER IS DONE BY DMA, a GDMA mem-to-mem pair of our
 * own, not by the CPU in the interrupt.  The CPU copy streams 600 KB a frame
 * through the data cache both cores share, evicting what the game has there,
 * and waits on PSRAM one cache line at a time.  Measured on Fallout's first map
 * at 12 MHz (12 Oct 2026): with the flash in DIO, 1% of fills missed their slot
 * (worst 750 us of 516) and every miss is a frame shifted on the glass; with
 * QIO none did, but the worst copy took 435 us - more than the 387 us slot at
 * 16 MHz, and 28 Hz flickers on fine patterns.
 *
 * NOT esp_async_memcpy: it allocates link lists per request, and a malloc in
 * this interrupt hung the board at boot.  Here the descriptors are statics,
 * rewritten in place - three of them for a fill of ten 480-pixel rows.
 */
enum { RGB_CP_CHUNK = 4032, RGB_CP_DESC = 8 }; /* 4095 rounded down to 64 */
static gdma_channel_handle_t  s_cp_tx;
static gdma_channel_handle_t  s_cp_rx;
static dma_descriptor_t       s_cp_txd[RGB_CP_DESC];
static dma_descriptor_t       s_cp_rxd[RGB_CP_DESC];
static volatile bool          s_cp_busy;
static volatile uint32_t      s_cp_t0;
static volatile uint32_t      s_cp_overrun; /* a fill found the last copy running */
static volatile uint32_t      s_cp_reset;   /* copies given up on and the channel reset */
static uint32_t               s_cp_last;    /* the last receive descriptor of a copy */
/* Write-backs of what the CPU drew, before the glass is fed from it. */
static volatile uint32_t      s_wb_worst_us;

static IRAM_ATTR bool rgb_cp_done(gdma_channel_handle_t ch, gdma_event_data_t *ev,
                                  void *arg)
{
    (void)ch;
    (void)ev;
    (void)arg;
    const uint32_t dt = (uint32_t)esp_timer_get_time() - s_cp_t0;
    if (dt > s_bb_period_us) {
        s_fill_late++;
    }
    if (dt > s_fill_worst_us) {
        s_fill_worst_us = dt;
    }
    return false; /* free is told by the descriptor: rgb_cp_idle */
}

static bool rgb_cp_init(size_t fill_bytes)
{
    if (fill_bytes > (size_t)RGB_CP_CHUNK * RGB_CP_DESC || (fill_bytes % 64) != 0) {
        return false;
    }
    const gdma_channel_alloc_config_t tc = {
        .direction = GDMA_CHANNEL_DIRECTION_TX,
        .flags.reserve_sibling = 1,
    };
    if (gdma_new_ahb_channel(&tc, &s_cp_tx) != ESP_OK) {
        s_cp_tx = NULL;
        return false;
    }
    const gdma_channel_alloc_config_t rc = {
        .direction = GDMA_CHANNEL_DIRECTION_RX,
        .sibling_chan = s_cp_tx,
    };
    esp_err_t e = gdma_new_ahb_channel(&rc, &s_cp_rx);
    if (e == ESP_OK) {
        gdma_trigger_t trig = GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_M2M, 0);
        uint32_t free_ids = 0;
        (void)gdma_get_free_m2m_trig_id_mask(s_cp_tx, &free_ids);
        trig.instance_id = free_ids ? __builtin_ctz(free_ids) : 0;
        e = gdma_connect(s_cp_rx, trig);
        if (e == ESP_OK) {
            e = gdma_connect(s_cp_tx, trig);
        }
    }
    if (e == ESP_OK) {
        const gdma_strategy_config_t st = {
            .owner_check = true,
            .auto_update_desc = true,
            .eof_till_data_popped = true,
        };
        (void)gdma_apply_strategy(s_cp_tx, &st);
        (void)gdma_apply_strategy(s_cp_rx, &st);
        const gdma_transfer_config_t xc = {
            .max_data_burst_size = 64,
            .access_ext_mem = true,
        };
        e = gdma_config_transfer(s_cp_tx, &xc);
        if (e == ESP_OK) {
            e = gdma_config_transfer(s_cp_rx, &xc);
        }
    }
    if (e == ESP_OK) {
        gdma_rx_event_callbacks_t cb = {.on_recv_eof = rgb_cp_done};
        e = gdma_register_rx_event_callbacks(s_cp_rx, &cb, NULL);
    }
    if (e != ESP_OK) {
        ESP_LOGW("panel", "no DMA copier (%s); the CPU copies", esp_err_to_name(e));
        if (s_cp_rx != NULL) {
            (void)gdma_disconnect(s_cp_rx);
            (void)gdma_del_channel(s_cp_rx);
        }
        (void)gdma_disconnect(s_cp_tx);
        (void)gdma_del_channel(s_cp_tx);
        s_cp_tx = s_cp_rx = NULL;
        return false;
    }
    return true;
}

static IRAM_ATTR void rgb_cp_start(void *dst, const void *src, size_t n)
{
    size_t i = 0;
    for (size_t off = 0; off < n; off += RGB_CP_CHUNK, i++) {
        const size_t k = (n - off) < RGB_CP_CHUNK ? (n - off) : RGB_CP_CHUNK;
        const bool last = off + k >= n;
        s_cp_txd[i].dw0.size = k;
        s_cp_txd[i].dw0.length = k;
        s_cp_txd[i].dw0.err_eof = 0;
        s_cp_txd[i].dw0.suc_eof = last;
        s_cp_txd[i].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        s_cp_txd[i].buffer = (uint8_t *)src + off;
        s_cp_txd[i].next = last ? NULL : &s_cp_txd[i + 1];
        s_cp_rxd[i].dw0.size = k;
        s_cp_rxd[i].dw0.length = 0;
        s_cp_rxd[i].dw0.err_eof = 0;
        s_cp_rxd[i].dw0.suc_eof = 0;
        s_cp_rxd[i].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        s_cp_rxd[i].buffer = (uint8_t *)dst + off;
        s_cp_rxd[i].next = last ? NULL : &s_cp_rxd[i + 1];
    }
    s_cp_last = (uint32_t)(i - 1);
    s_cp_busy = true;
    s_cp_t0 = (uint32_t)esp_timer_get_time();
    (void)gdma_start(s_cp_rx, (intptr_t)s_cp_rxd);
    (void)gdma_start(s_cp_tx, (intptr_t)s_cp_txd);
}

/*
 * Whether the copier is free, from the copy itself rather than from its
 * interrupt.  That interrupt is held off with all the others while the flash
 * is written, and once the busy flag waited for one that never came: every
 * fill after it went by hand (12 Oct 2026, the game's first seconds).  The
 * last receive descriptor goes back to the CPU when the copy is done; a copy
 * still running after two slots is given up and the channel reset.
 */
static IRAM_ATTR bool rgb_cp_idle(void)
{
    if (!s_cp_busy) {
        return true;
    }
    if (s_cp_rxd[s_cp_last].dw0.owner == DMA_DESCRIPTOR_BUFFER_OWNER_CPU) {
        s_cp_busy = false;
        return true;
    }
    if ((uint32_t)esp_timer_get_time() - s_cp_t0 > 2u * s_bb_period_us) {
        (void)gdma_stop(s_cp_tx);
        (void)gdma_stop(s_cp_rx);
        (void)gdma_reset(s_cp_tx);
        (void)gdma_reset(s_cp_rx);
        s_cp_reset++;
        s_cp_busy = false;
        return true;
    }
    return false;
}

/*
 * What the CPU drew into a glass buffer, out of the cache into PSRAM, where the
 * copier reads it.  In 16 KB pieces: esp_cache_msync holds a critical section
 * for its whole range.
 */
static void rgb_wb(void *p, size_t n)
{
    const uint32_t t0 = (uint32_t)esp_timer_get_time();
    uint8_t *q = (uint8_t *)p;
    while (n > 0) {
        const size_t k = n < 16384 ? n : 16384;
        (void)esp_cache_msync(q, k, ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                                        ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        q += k;
        n -= k;
    }
    const uint32_t dt = (uint32_t)esp_timer_get_time() - t0;
    if (dt > s_wb_worst_us) {
        s_wb_worst_us = dt;
    }
}
static uint32_t               s_switch_at; /* s_frames when the last switch was asked for */
static bool                   s_switched;
/* Rows of the picture each glass buffer has not had yet (y0 >= y1: none). */
static int32_t                s_stale_y0[2];
static int32_t                s_stale_y1[2];

/*
 * WHICH ROWS GO INTO WHICH BOUNCE BUFFER IS DECIDED HERE, NOT BY THE DRIVER.
 *
 * The driver counts its "buffer sent" interrupts to know which of the two
 * buffers just went out and which rows come next.  Two of those interrupts
 * that arrive while interrupts are held off - a flash write, a long critical
 * section - are one interrupt, and from then on its count is one behind for
 * good: every frame on the glass rotated by ten rows of the glass, ten pixels
 * of the picture sideways, the left edge showing at the right.  Seen on the
 * 2.8B 12 Oct 2026 in Fallout ("FP" of the readout at the right edge), never
 * on a test card on an idle board.  Its own repair at the vertical blank only
 * catches some of the cases.
 *
 * What is certain is how the DMA runs after the restart at every vertical
 * blank (CONFIG_LCD_RGB_RESTART_IN_VSYNC): buffer 0, buffer 1, buffer 0 ...
 * So the n-th interrupt after the blank means buffer n%2 has gone out and must
 * now take block n+2, and at the blank buffer 0 must hold block 0 and buffer 1
 * block 1.  A lost interrupt then costs one frame, not every frame after it.
 */
static uint8_t               *s_bbuf[2];   /* the driver's two bounce buffers */
static volatile int32_t       s_held[2];   /* block each holds, -1 unknown */
static volatile uint32_t      s_since_vs;  /* interrupts since the blank */
static volatile uint32_t      s_vs_us;     /* when the blank was */
static volatile uint32_t      s_resync;    /* blanks that found a buffer wrong */
static volatile uint32_t      s_odd;       /* frames of other than s_blocks buffers */
static volatile uint32_t      s_odd_last;  /* ... how many the last of them had */
static uint32_t               s_blocks;    /* blocks in a frame */

static IRAM_ATTR void rgb_put(int b, uint32_t blk, bool by_hand)
{
    const uint32_t t0 = (uint32_t)esp_timer_get_time();
    const size_t   n = s_glass_bytes / s_blocks;
    if (blk == 0) {
        s_scan = s_want; /* a frame begins: whichever was asked for last */
    }
    const uint8_t *src = (const uint8_t *)s_glass[s_scan] + (size_t)blk * n;
    s_held[b] = (int32_t)blk;
    s_fills++;
    if (!by_hand && s_cp_rx != NULL && rgb_cp_idle()) {
        rgb_cp_start(s_bbuf[b], src, n);
        return;
    }
    if (!by_hand && s_cp_rx != NULL) {
        s_cp_overrun++;
    }
    memcpy(s_bbuf[b], src, n);
    const uint32_t dt = (uint32_t)esp_timer_get_time() - t0;
    if (dt > s_bb_period_us) {
        s_fill_late++;
    }
    if (dt > s_fill_worst_us) {
        s_fill_worst_us = dt;
    }
}

static IRAM_ATTR bool rgb_vsync(esp_lcd_panel_handle_t p,
                                const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    (void)p;
    (void)e;
    (void)ctx;
    BaseType_t woke = pdFALSE;
    s_vs_us = (uint32_t)esp_timer_get_time();
    /* The instrument: a whole frame is s_blocks buffers sent, no more, no
     * fewer.  Anything else was a frame out of place on the glass. */
    if (s_bbuf[1] != NULL && s_since_vs != s_blocks) {
        s_odd++;
        s_odd_last = s_since_vs;
    }
    s_since_vs = 0;
    s_frames++;
    xSemaphoreGiveFromISR(s_done, &woke);
    if (s_bbuf[1] == NULL) {
        return woke == pdTRUE;
    }
    /* The DMA restarts at buffer 0 as this returns, after the back porch. */
    if (s_held[0] != 0 || s_held[1] != 1) {
        s_resync++;
        while (s_cp_rx != NULL && !rgb_cp_idle()) {
        }
        rgb_put(0, 0, true);
        rgb_put(1, 1, true);
    }
    return woke == pdTRUE;
}

static IRAM_ATTR bool rgb_fill(esp_lcd_panel_handle_t p, void *bb, int pos_px,
                               int len_bytes, void *ctx)
{
    (void)p;
    (void)ctx;
    (void)len_bytes;
    const uint32_t t0 = (uint32_t)esp_timer_get_time();

    /* The two prefills when the panel starts: they say which buffer is which. */
    if (s_bbuf[1] == NULL) {
        const int b = pos_px == 0 ? 0 : 1;
        s_bbuf[b] = (uint8_t *)bb;
        rgb_put(b, (uint32_t)b, true);
        return false;
    }
    /* The restart's own prefills, in the same interrupt as rgb_vsync, which
     * has already seen to both buffers. */
    if (t0 - s_vs_us < 200u) {
        return false;
    }
    if (s_fill_last_us != 0 && s_since_vs != 0 &&
        t0 - s_fill_last_us > s_bb_period_us + s_bb_period_us / 2) {
        s_fill_gap++;
    }
    s_fill_last_us = t0;

    const uint32_t k = s_since_vs++;
    const int      b = (int)(k & 1u);
    uint32_t       blk = k + 2u;
    if (blk >= s_blocks) {
        blk -= s_blocks; /* the next frame's first two */
        if (blk > 1u) {
            return false; /* more interrupts than a frame has: wait for the blank */
        }
    }
    rgb_put(b, blk, false);
    return false;
}

static void rgb_fill_stats(void *arg)
{
    (void)arg;
    static uint32_t f0, l0, g0, o0;
    static uint32_t r0, x0;
    const uint32_t f = s_fills, l = s_fill_late, g = s_fill_gap, o = s_cp_overrun;
    const uint32_t r = s_resync, x = s_cp_reset;
    printf("[panel] 5 s: %u fills (%s), %u copies late, %u by hand as the DMA "
           "was busy, %u DMA resets, %u interrupts late, %u frames put back in step, "
           "%u odd frames (last %u), "
           "worst copy %u us of a %u us slot, worst write-back %u us\n",
           (unsigned)(f - f0), s_cp_rx != NULL ? "DMA" : "CPU",
           (unsigned)(l - l0), (unsigned)(o - o0), (unsigned)(x - x0),
           (unsigned)(g - g0), (unsigned)(r - r0), (unsigned)s_odd, (unsigned)s_odd_last,
           (unsigned)s_fill_worst_us, (unsigned)s_bb_period_us,
           (unsigned)s_wb_worst_us);
    f0 = f;
    l0 = l;
    g0 = g;
    o0 = o;
    r0 = r;
    x0 = x;
    s_fill_worst_us = 0;
    s_wb_worst_us = 0;
}

bool ag_port_panel_rgb(const ag_port_rgb_panel_t *cfg)
{
    if (cfg == NULL || cfg->glass_w == 0 || cfg->glass_h == 0 ||
        cfg->turn > 1 || s_rgb != NULL) {
        return false;
    }
    s_bounce_rows = cfg->bounce_rows ? cfg->bounce_rows : RGB_BOUNCE_ROWS;
    if ((cfg->glass_h % s_bounce_rows) != 0) {
        return false; /* the driver wants the frame a whole number of them */
    }
    s_rgb_cfg = *cfg;
    s_rgb_have_cfg = true;
    return true;
}

/* Starts the scan-out, with a picture of w x h when want_pic is set and
 * without one (the application draws into the glass itself) when it is not. */
static bool rgb_start(uint16_t w, uint16_t h, bool want_pic)
{
    if (!s_rgb_have_cfg) {
        return false;
    }
    const ag_port_rgb_panel_t *c = &s_rgb_cfg;
    const uint16_t want_w = c->turn ? c->glass_h : c->glass_w;
    const uint16_t want_h = c->turn ? c->glass_w : c->glass_h;
    if (w != want_w || h != want_h) {
        ESP_LOGW("panel", "the glass shows %ux%u; %ux%u was asked for",
                 (unsigned)want_w, (unsigned)want_h, (unsigned)w, (unsigned)h);
        return false;
    }

    s_done = xSemaphoreCreateBinary();
    s_rgb_lock = xSemaphoreCreateMutex();
    if (s_done == NULL || s_rgb_lock == NULL) {
        return false;
    }

    esp_lcd_rgb_panel_config_t pc = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = c->pclk_hz,
            .h_res = c->glass_w,
            .v_res = c->glass_h,
            .hsync_pulse_width = c->hsync_pulse,
            .hsync_back_porch = c->hsync_back,
            .hsync_front_porch = c->hsync_front,
            .vsync_pulse_width = c->vsync_pulse,
            .vsync_back_porch = c->vsync_back,
            .vsync_front_porch = c->vsync_front,
            .flags.pclk_active_neg = c->pclk_neg,
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        .num_fbs = 0,
        .bounce_buffer_size_px = (size_t)c->glass_w * s_bounce_rows,
        .dma_burst_size = 64,
        .hsync_gpio_num = c->hsync,
        .vsync_gpio_num = c->vsync,
        .de_gpio_num = c->de,
        .pclk_gpio_num = c->pclk,
        .disp_gpio_num = c->disp,
        .flags.no_fb = 1,
    };
    for (int i = 0; i < 16; i++) {
        pc.data_gpio_nums[i] = c->data[i];
    }

    const size_t pic_bytes = want_pic ? (size_t)w * h * sizeof(uint16_t) : 0;
    uint16_t *pic = want_pic
                        ? heap_caps_aligned_calloc(64, 1, pic_bytes, MALLOC_CAP_SPIRAM)
                        : NULL;
    if (want_pic && pic == NULL) {
        ESP_LOGW("panel", "no PSRAM for a %ux%u picture", (unsigned)w,
                 (unsigned)h);
        return false;
    }

    esp_lcd_panel_handle_t panel = NULL;
    esp_err_t rc = esp_lcd_new_rgb_panel(&pc, &panel);
    if (rc == ESP_OK) {
        const esp_lcd_rgb_panel_event_callbacks_t cbs = {
            .on_bounce_empty = rgb_fill,
            .on_vsync = rgb_vsync,
        };
        rc = esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, NULL);
    }
    if (rc == ESP_OK) {
        rc = esp_lcd_panel_reset(panel);
    }
    if (rc == ESP_OK) {
        /* Filled from these as soon as the panel runs: set them first. */
        const size_t gb = (size_t)c->glass_w * c->glass_h * sizeof(uint16_t);
        s_glass[0] = heap_caps_aligned_calloc(64, 1, gb, MALLOC_CAP_SPIRAM);
        s_glass[1] = heap_caps_aligned_calloc(64, 1, gb, MALLOC_CAP_SPIRAM);
        s_glass_bytes = gb;
        s_want = s_scan = 0;
        s_blocks = c->glass_h / s_bounce_rows;
        s_held[0] = s_held[1] = -1;
        const uint32_t htotal = c->glass_w + c->hsync_pulse + c->hsync_back +
                                c->hsync_front;
        s_bb_period_us = (uint32_t)((uint64_t)htotal * s_bounce_rows * 1000000u /
                                    c->pclk_hz);
        if (s_glass[0] == NULL || s_glass[1] == NULL) {
            rc = ESP_ERR_NO_MEM;
        }
        if (rc == ESP_OK && s_cp_rx == NULL) {
            (void)rgb_cp_init((size_t)c->glass_w * s_bounce_rows * sizeof(uint16_t));
        }
    }
    if (rc == ESP_OK) {
        rc = esp_lcd_panel_init(panel);
    }
    if (rc != ESP_OK) {
        ESP_LOGW("panel", "RGB panel did not start (%s)", esp_err_to_name(rc));
        if (panel != NULL) {
            (void)esp_lcd_panel_del(panel);
        }
        heap_caps_free(pic);
        return false;
    }

    s_rgb = panel;
    {
        const esp_timer_create_args_t ta = {.callback = rgb_fill_stats,
                                            .name = "panelfill"};
        if (esp_timer_create(&ta, &s_fill_timer) == ESP_OK) {
            (void)esp_timer_start_periodic(s_fill_timer, 5000000);
        }
    }
    s_pic = pic;
    s_pw = w;
    s_ph = h;
    s_shown = 0;
    s_switched = false;
    s_stale_y0[0] = s_stale_y0[1] = 0;
    s_stale_y1[0] = s_stale_y1[1] = 0;
    ESP_LOGI("panel", "RGB %ux%u glass, %ux%u picture%s, %u Hz pixel clock, "
             "2 x %u KB + %u KB in PSRAM, 2 x %u KB internal",
             (unsigned)c->glass_w, (unsigned)c->glass_h, (unsigned)w,
             (unsigned)h, c->turn ? " turned a quarter" : "",
             (unsigned)c->pclk_hz,
             (unsigned)((size_t)c->glass_w * c->glass_h * 2u / 1024u),
             (unsigned)(pic_bytes / 1024u),
             (unsigned)((size_t)c->glass_w * s_bounce_rows * 2u / 1024u));
    return true;
}

bool ag_port_panel_open(uint16_t w, uint16_t h, void **fb)
{
    if (fb == NULL || w == 0 || h == 0) {
        return false;
    }
    if (s_rgb == NULL && !rgb_start(w, h, true)) {
        return false;
    }
    if (s_pic == NULL) {
        return false; /* started for an application that draws the glass */
    }
    *fb = s_pic;
    return true;
}

/*
 * THE GLASS ITSELF, for a picture drawn straight into the buffer that is not
 * on show (ag_port_panel_glass_*, port/panel.h).  No picture of the system's
 * own then exists at all: 600 KB of PSRAM on the 2.8B, and one pass over PSRAM
 * per frame instead of two.
 */
bool ag_port_panel_glass(ag_port_glass_t *out)
{
    if (out == NULL) {
        return false;
    }
    if (s_rgb == NULL) {
        const ag_port_rgb_panel_t *c = &s_rgb_cfg;
        if (!rgb_start(c->turn ? c->glass_h : c->glass_w,
                       c->turn ? c->glass_w : c->glass_h, false)) {
            return false;
        }
    }
    out->buf[0] = s_glass[0];
    out->buf[1] = s_glass[1];
    out->glass_w = s_rgb_cfg.glass_w;
    out->glass_h = s_rgb_cfg.glass_h;
    out->turn = s_rgb_cfg.turn;
    return true;
}

/* Which buffer may be written: the one not on show, once it is off the glass. */
int ag_port_panel_glass_back(void)
{
    if (s_rgb == NULL) {
        return -1;
    }
    (void)xSemaphoreTake(s_rgb_lock, portMAX_DELAY);
    if (s_switched) {
        const int64_t give_up = esp_timer_get_time() + 100000;
        while (s_scan != s_shown && esp_timer_get_time() < give_up) {
            (void)xSemaphoreTake(s_done, pdMS_TO_TICKS(20));
        }
        s_switched = false;
    }
    const int back = s_shown ^ 1;
    xSemaphoreGive(s_rgb_lock);
    return back;
}

/* Put the back buffer on the glass, between two frames.  Does not wait. */
void ag_port_panel_glass_show(void)
{
    if (s_rgb == NULL) {
        return;
    }
    (void)xSemaphoreTake(s_rgb_lock, portMAX_DELAY);
    const int back = s_shown ^ 1;
    rgb_wb(s_glass[back], s_glass_bytes);
    s_want = back;
    s_switch_at = s_frames;
    s_switched = true;
    s_shown = back;
    xSemaphoreGive(s_rgb_lock);
}

/*
 * A rectangle of picture straight into BOTH buffers - the console's way in
 * when there is no picture: it has no frames to keep apart, and two copies
 * mean the next switch, whoever asks for it, shows the same thing.
 */
void ag_port_panel_glass_rect(const uint16_t *px, uint32_t stride, int32_t x,
                              int32_t y, int32_t w, int32_t h)
{
    if (s_rgb == NULL || px == NULL || w <= 0 || h <= 0) {
        return;
    }
    const int32_t gw = s_rgb_cfg.glass_w;
    const int32_t pw = s_rgb_cfg.turn ? s_rgb_cfg.glass_h : s_rgb_cfg.glass_w;
    const int32_t ph = s_rgb_cfg.turn ? s_rgb_cfg.glass_w : s_rgb_cfg.glass_h;
    if (x < 0 || y < 0 || x + w > pw || y + h > ph) {
        return;
    }
    const uint32_t sp = stride / sizeof(uint16_t);
    (void)xSemaphoreTake(s_rgb_lock, portMAX_DELAY);
    for (int b = 0; b < 2; b++) {
        uint16_t *g = s_glass[b];
        for (int32_t j = 0; j < h; j++) {
            const uint16_t *src = px + (size_t)j * sp;
            if (s_rgb_cfg.turn) {
                uint16_t *d = g + (size_t)x * gw + (gw - 1 - (y + j));
                for (int32_t i = 0; i < w; i++) {
                    d[(size_t)i * gw] = src[i];
                }
            } else {
                memcpy(g + (size_t)(y + j) * gw + x, src,
                       (size_t)w * sizeof(uint16_t));
            }
        }
        /* picture columns x..x+w are glass rows when turned: one run */
        if (s_rgb_cfg.turn) {
            rgb_wb(g + (size_t)x * gw, (size_t)w * gw * sizeof(uint16_t));
        } else {
            rgb_wb(g + (size_t)y * gw, (size_t)h * gw * sizeof(uint16_t));
        }
    }
    xSemaphoreGive(s_rgb_lock);
}

/* Picture rows y0..y1 into glass buffer g. */
static void rgb_carry(uint16_t *g, int32_t y0, int32_t y1)
{
    const int32_t gw = s_rgb_cfg.glass_w;
    if (!s_rgb_cfg.turn) {
        memcpy(g + (size_t)y0 * gw, s_pic + (size_t)y0 * s_pw,
               (size_t)(y1 - y0) * s_pw * sizeof(uint16_t));
        return;
    }
    /*
     * Picture (x, y) -> glass row x, column gw-1-y.  Sixteen picture rows at a
     * time, so each glass row gets one short run of consecutive pixels and the
     * sixteen picture rows being read stay in the cache across the sweep.
     */
    for (int32_t yb = y0; yb < y1; yb += 16) {
        const int32_t n = (y1 - yb) < 16 ? (y1 - yb) : 16;
        const uint16_t *src = s_pic + (size_t)yb * s_pw;
        uint16_t       *dst = g + (gw - 1 - yb);
        for (int32_t x = 0; x < (int32_t)s_pw; x++) {
            const uint16_t *s = src + x;
            uint16_t       *d = dst + (size_t)x * gw;
            for (int32_t k = 0; k < n; k++) {
                d[-k] = s[(size_t)k * s_pw];
            }
        }
    }
}

void ag_port_panel_present(int32_t y, int32_t h)
{
    if (s_rgb == NULL) {
        return;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > (int32_t)s_ph) {
        h = (int32_t)s_ph - y;
    }
    if (h <= 0) {
        return;
    }

    (void)xSemaphoreTake(s_rgb_lock, portMAX_DELAY);
    const int64_t t_in = esp_timer_get_time();

    /*
     * The buffer this writes is the one switched away from last time, so it
     * must be off the glass first.  A tenth of a second without a frame is a
     * panel that has stopped, and waiting longer would only stop the caller.
     */
    if (s_switched) {
        const int64_t give_up = t_in + 100000;
        while (s_scan != s_shown && esp_timer_get_time() < give_up) {
            (void)xSemaphoreTake(s_done, pdMS_TO_TICKS(20));
        }
    }

    const int back = s_shown ^ 1;
    int32_t y0 = y;
    int32_t y1 = y + h;
    if (s_stale_y1[back] > s_stale_y0[back]) {
        y0 = s_stale_y0[back] < y0 ? s_stale_y0[back] : y0;
        y1 = s_stale_y1[back] > y1 ? s_stale_y1[back] : y1;
    }
    rgb_carry(s_glass[back], y0, y1);
    if (s_rgb_cfg.turn) {
        rgb_wb(s_glass[back], s_glass_bytes); /* picture rows cross every glass row */
    } else {
        rgb_wb(s_glass[back] + (size_t)y0 * s_rgb_cfg.glass_w,
               (size_t)(y1 - y0) * s_rgb_cfg.glass_w * sizeof(uint16_t));
    }
    s_stale_y0[back] = s_stale_y1[back] = 0;

    /* The other one now lacks what was just presented. */
    const int other = s_shown;
    if (s_stale_y1[other] > s_stale_y0[other]) {
        s_stale_y0[other] = s_stale_y0[other] < y ? s_stale_y0[other] : y;
        s_stale_y1[other] = s_stale_y1[other] > y + h ? s_stale_y1[other] : y + h;
    } else {
        s_stale_y0[other] = y;
        s_stale_y1[other] = y + h;
    }

    /* A pointer into one of the driver's own buffers is a switch, not a
     * copy: the next frame is copied out of it. */
    s_want = back;
    s_switch_at = s_frames;
    s_switched = true;
    s_shown = back;
    xSemaphoreGive(s_rgb_lock);
}

#else /* !CONFIG_ARGON_PANEL_QEMU - a machine with no emulator behind it */

/*
 * No panel, and the contract has a word for that: open() answers false and the
 * system carries on with a serial console and a soft framebuffer nobody shows.
 * On a board the glass is reached the other way round - a loadable .SYS driving
 * the panel over the SPI primitive, the way c:\st7789.sys does on the
 * ESP32-C6-LCD-1.47 - and that path does not come through here at all.
 */
bool ag_port_panel_open(uint16_t w, uint16_t h, void **fb)
{
    (void)w;
    (void)h;
    (void)fb;
    return false;
}

void ag_port_panel_present(int32_t y, int32_t h)
{
    (void)y;
    (void)h;
}

bool ag_port_panel_rgb(const ag_port_rgb_panel_t *cfg)
{
    (void)cfg;
    return false;
}

bool ag_port_panel_glass(ag_port_glass_t *out)
{
    (void)out;
    return false;
}
int  ag_port_panel_glass_back(void) { return -1; }
void ag_port_panel_glass_show(void) {}
void ag_port_panel_glass_rect(const uint16_t *px, uint32_t stride, int32_t x,
                              int32_t y, int32_t w, int32_t h)
{
    (void)px; (void)stride; (void)x; (void)y; (void)w; (void)h;
}

#endif /* CONFIG_ARGON_PANEL_QEMU */
