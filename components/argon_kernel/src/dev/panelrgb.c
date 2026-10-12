/*
 * ArgonOS - a parallel-RGB panel, described in BOARD.CFG [panel].
 *
 * Such a panel is two things, and they are separated here: a controller that
 * has to be told how to drive its glass once, at power-up, over a slow 3-wire
 * bus - and a scan-out the chip keeps up for ever, by DMA.  The scan-out is the
 * port's (ag_port_panel_rgb, port/panel.h).  The telling is here, and it is
 * data: which pins, which expander lines, and the controller's commands as hex
 * in the board's own file.  Nothing in the firmware knows what an ST7701 is.
 *
 * WHY IT IS IN THE FIRMWARE AT ALL rather than in a loadable .SYS: on the board
 * this was written for (Waveshare ESP32-S3-Touch-LCD-2.8B) the controller's
 * 3-wire bus is the same two GPIOs as the TF card's CLK and CMD.  The card is
 * mounted at the media stage, before any .SYS is loaded, and after that the
 * pins are the card's.  So the panel is told what it needs at the devices
 * stage, before the card - which is also the vendor's own order.
 *
 *   [panel]
 *   type      = rgb
 *   width     = 480          ; the glass: pixels in one scanned row
 *   height    = 640          ; rows
 *   turn      = 1            ; quarter turns from the picture to the glass
 *   pclk_khz  = 30000
 *   pclk_neg  = no
 *   hsync = 38   vsync = 39   de = 40   pclk = 41   disp = -1
 *   data      = 5 45 48 47 21 14 13 12 11 10 9 46 3 8 18 17
 *   hsync_pulse = 10  hsync_back = 70  hsync_front = 60
 *   vsync_pulse = 10  vsync_back = 20  vsync_front = 20
 *   bounce_rows = 10         ; rows per internal bounce buffer (must divide height)
 *   backlight = 6            ; GPIO, on once the first picture is up
 *   backlight_low = no
 *   ; an I/O expander of the TCA9554 kind: output register 1, direction 3
 *   expander     = 0x20
 *   expander_bus = 0
 *   expander_dir = 0x00      ; written to register 3
 *   expander_out = 0x7F      ; written to register 1, before the direction
 *   ; the controller's 3-wire bus: 9-bit words, D/C first, MSB next
 *   spi_clk  = 2
 *   spi_mosi = 1
 *   cs       = x3            ; xN: expander line N (1-based); a number: a GPIO
 *   reset    = x1
 *   init     = FF 77 01 00 00 13 | EF 08 | ...   ; '|' ends a command,
 *   init     = 11 00 | w200 | ...                ; wN waits N ms
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <argon/cfg.h>
#include <argon/display.h>
#include <argon/ioclaim.h>
#include <argon/loader.h>
#include <argon/log.h>
#include <argon/path.h>
#include <argon/port/io.h>
#include <argon/port/panel.h>
#include <argon/port/task.h>
#include <argon/port/time.h>

#include "core/sysconfig.h"

static void delay_us(uint32_t us)
{
    const int64_t until = ag_port_us() + (int64_t)us;
    while (ag_port_us() < until) {
    }
}

static void delay_ms(uint32_t ms)
{
    ag_port_task_delay(ag_port_ms_to_ticks(ms));
}

typedef struct {
    int     bus;
    int     addr; /* -1: no expander */
    uint8_t out;
} expander_t;

/* A line is a GPIO (>= 0), an expander line (-1..-8 for x1..x8), or none. */
#define LINE_NONE (-100)

static int parse_line(const char *v)
{
    if (v == NULL || v[0] == '\0') {
        return LINE_NONE;
    }
    if (v[0] == 'x' || v[0] == 'X') {
        const int n = atoi(v + 1);
        return (n >= 1 && n <= 8) ? -n : LINE_NONE;
    }
    const int n = atoi(v);
    return (n >= 0 && n < 64) ? n : LINE_NONE;
}

static void exp_write(expander_t *e, uint8_t reg, uint8_t val)
{
    const uint8_t w[2] = {reg, val};
    (void)ag_loader_api()->io->i2c_write(e->bus, (uint8_t)e->addr, w, 2, 50);
}

static void line_set(expander_t *e, int line, int level)
{
    if (line == LINE_NONE) {
        return;
    }
    if (line >= 0) {
        ag_port_gpio_write(line, level);
        return;
    }
    if (e->addr < 0) {
        return;
    }
    const uint8_t bit = (uint8_t)(1u << (-line - 1));
    e->out = level ? (uint8_t)(e->out | bit) : (uint8_t)(e->out & ~bit);
    exp_write(e, 1, e->out);
}

/* One 9-bit word: the D/C bit, then the byte, most significant first. */
static void spi9(int clk, int mosi, int dc, uint8_t b)
{
    const uint16_t v = (uint16_t)((dc ? 0x100u : 0u) | b);
    for (int i = 8; i >= 0; i--) {
        ag_port_gpio_write(clk, 0);
        ag_port_gpio_write(mosi, (v >> i) & 1);
        delay_us(1);
        ag_port_gpio_write(clk, 1);
        delay_us(1);
    }
    ag_port_gpio_write(clk, 0);
}

/*
 * Plays one `init` line.  Returns the number of commands sent, or -1 on a
 * token that is neither a byte nor a wait - said with its line, because a
 * typo in forty commands of hex is otherwise a black screen and nothing else.
 */
static int play_init(const char *text, int clk, int mosi)
{
    int  sent = 0;
    bool in_cmd = false;
    const char *p = text;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (*p == '|') {
            in_cmd = false;
            p++;
            continue;
        }
        if (*p == 'w' || *p == 'W') {
            const long ms = strtol(p + 1, (char **)&p, 10);
            delay_ms((uint32_t)(ms > 0 ? ms : 0));
            in_cmd = false;
            continue;
        }
        char *end = NULL;
        const long b = strtol(p, &end, 16);
        if (end == p || b < 0 || b > 0xFF) {
            return -1;
        }
        p = end;
        spi9(clk, mosi, in_cmd ? 1 : 0, (uint8_t)b);
        if (!in_cmd) {
            sent++;
        }
        in_cmd = true;
    }
    return sent;
}

static int get_pin(const ag_cfg_t *cfg, const char *key)
{
    const int32_t v = ag_cfg_get_int(cfg, key, -1);
    return (v >= 0 && v < 64) ? (int)v : -1;
}

static int16_t s_backlight = -1;
static bool    s_backlight_low;

ag_err_t ag_panel_rgb_setup(uint16_t *pic_w, uint16_t *pic_h)
{
    const ag_cfg_t *cfg = ag_sysconfig();
    const char     *type = ag_cfg_get(cfg, "panel.type", NULL);
    if (type == NULL || ag_path_icmp(type, "rgb") != 0) {
        return -AG_ENODEV;
    }

    ag_port_rgb_panel_t pc;
    memset(&pc, 0, sizeof(pc));
    pc.glass_w = (uint16_t)ag_cfg_get_int(cfg, "panel.width", 0);
    pc.glass_h = (uint16_t)ag_cfg_get_int(cfg, "panel.height", 0);
    pc.turn = (uint8_t)ag_cfg_get_int(cfg, "panel.turn", 0);
    pc.pclk_hz = (uint32_t)ag_cfg_get_int(cfg, "panel.pclk_khz", 16000) * 1000u;
    pc.pclk_neg = ag_cfg_get_bool(cfg, "panel.pclk_neg", false);
    pc.hsync = (int8_t)get_pin(cfg, "panel.hsync");
    pc.vsync = (int8_t)get_pin(cfg, "panel.vsync");
    pc.de = (int8_t)get_pin(cfg, "panel.de");
    pc.pclk = (int8_t)get_pin(cfg, "panel.pclk");
    pc.disp = (int8_t)get_pin(cfg, "panel.disp");
    pc.hsync_pulse = (uint16_t)ag_cfg_get_int(cfg, "panel.hsync_pulse", 10);
    pc.hsync_back = (uint16_t)ag_cfg_get_int(cfg, "panel.hsync_back", 40);
    pc.hsync_front = (uint16_t)ag_cfg_get_int(cfg, "panel.hsync_front", 40);
    pc.vsync_pulse = (uint16_t)ag_cfg_get_int(cfg, "panel.vsync_pulse", 10);
    pc.vsync_back = (uint16_t)ag_cfg_get_int(cfg, "panel.vsync_back", 20);
    pc.vsync_front = (uint16_t)ag_cfg_get_int(cfg, "panel.vsync_front", 20);
    pc.bounce_rows = (uint16_t)ag_cfg_get_int(cfg, "panel.bounce_rows", 0);

    const char *data = ag_cfg_get(cfg, "panel.data", "");
    int         nd = 0;
    for (const char *p = data; *p != '\0' && nd < 16;) {
        char      *end = NULL;
        const long v = strtol(p, &end, 10);
        if (end == p) {
            p++;
            continue;
        }
        pc.data[nd++] = (int8_t)v;
        p = end;
    }
    if (pc.glass_w == 0 || pc.glass_h == 0 || pc.pclk < 0 || nd != 16) {
        ag_log(AG_LOG_WARN, "panel",
               "[panel] type = rgb needs width, height, pclk and 16 data pins "
               "(%d given)", nd);
        return -AG_EINVAL;
    }

    /* The scan-out's pins are the panel's for good. */
    const int8_t fixed[] = {pc.hsync, pc.vsync, pc.de, pc.pclk, pc.disp};
    for (unsigned i = 0; i < sizeof(fixed); i++) {
        if (fixed[i] >= 0) {
            (void)ag_io_reserve(fixed[i], "panel");
        }
    }
    for (int i = 0; i < 16; i++) {
        (void)ag_io_reserve(pc.data[i], "panel");
    }

    /* The expander first: the controller's reset and select may be on it,
     * and so may lines that are not the panel's at all (the card's D3). */
    expander_t ex = {.bus = 0, .addr = -1, .out = 0xFF};
    const int32_t addr = ag_cfg_get_int(cfg, "panel.expander", -1);
    if (addr > 0 && addr < 0x80) {
        ex.addr = (int)addr;
        ex.bus = (int)ag_cfg_get_int(cfg, "panel.expander_bus", 0);
        ex.out = (uint8_t)ag_cfg_get_int(cfg, "panel.expander_out", 0xFF);
        exp_write(&ex, 1, ex.out);
        exp_write(&ex, 3, (uint8_t)ag_cfg_get_int(cfg, "panel.expander_dir", 0));
    }

    const int cs = parse_line(ag_cfg_get(cfg, "panel.cs", NULL));
    const int rst = parse_line(ag_cfg_get(cfg, "panel.reset", NULL));
    const int clk = get_pin(cfg, "panel.spi_clk");
    const int mosi = get_pin(cfg, "panel.spi_mosi");
    if (cs >= 0) {
        (void)ag_port_gpio_config(cs, AG_GPIO_OUT);
        ag_port_gpio_write(cs, 1);
    }
    if (rst >= 0) {
        (void)ag_port_gpio_config(rst, AG_GPIO_OUT);
    }

    if (rst != LINE_NONE) {
        line_set(&ex, rst, 0);
        delay_ms(10);
        line_set(&ex, rst, 1);
        delay_ms(50);
    }

    int cmds = 0;
    if (clk >= 0 && mosi >= 0) {
        /*
         * Borrowed, not claimed: on the board this was written for these are
         * the card's CLK and CMD, and they are given back below in the state
         * the chip came up in.
         */
        (void)ag_port_gpio_config(clk, AG_GPIO_OUT);
        (void)ag_port_gpio_config(mosi, AG_GPIO_OUT);
        ag_port_gpio_write(clk, 0);
        line_set(&ex, cs, 0);
        delay_ms(10);
        size_t      it = 0;
        const char *line;
        while ((line = ag_cfg_next(cfg, "panel.init", &it)) != NULL) {
            const int n = play_init(line, clk, mosi);
            if (n < 0) {
                ag_log(AG_LOG_WARN, "panel", "[panel] init: cannot read '%s'",
                       line);
                break;
            }
            cmds += n;
        }
        line_set(&ex, cs, 1);
        ag_port_gpio_reset(clk);
        ag_port_gpio_reset(mosi);
    }

    if (!ag_port_panel_rgb(&pc)) {
        ag_log(AG_LOG_WARN, "panel", "this port cannot drive an RGB panel");
        return -AG_ENOTSUP;
    }

    s_backlight = (int16_t)get_pin(cfg, "panel.backlight");
    s_backlight_low = ag_cfg_get_bool(cfg, "panel.backlight_low", false);
    if (s_backlight >= 0) {
        (void)ag_io_reserve(s_backlight, "panel");
        (void)ag_port_gpio_config(s_backlight, AG_GPIO_OUT);
        ag_port_gpio_write(s_backlight, s_backlight_low ? 1 : 0); /* off */
    }

    *pic_w = pc.turn ? pc.glass_h : pc.glass_w;
    *pic_h = pc.turn ? pc.glass_w : pc.glass_h;
    ag_log(AG_LOG_INFO, "panel", "RGB %ux%u: %d controller command(s) sent",
           (unsigned)pc.glass_w, (unsigned)pc.glass_h, cmds);
    return AG_OK;
}

void ag_panel_rgb_light(bool on)
{
    if (s_backlight >= 0) {
        ag_port_gpio_write(s_backlight, (on != s_backlight_low) ? 1 : 0);
    }
}
