/*
 * ArgonOS - ILI9341 panel driver (.SYS).
 *
 *   drv install a:\ili9341.sys
 *   dev                       -> lcd0  display  ILI9341
 *
 * What it is for: the console, on the screen soldered to the board, with no
 * host attached.  It owns the panel from the moment it is loaded until it is
 * unloaded - the pins, the backlight and the initialisation - which is the
 * difference between a driver and the bring-up program that came before it
 * (apps/lcd).  That program drew a perfect frame and then exited, and exiting
 * gave the backlight pin back, and the screen went dark a millisecond later.
 *
 * There is no framebuffer here, and that is the design rather than a
 * shortcut: 320x240 in RGB565 is 150 KB, this chip has no PSRAM, and the
 * largest single block of memory free after boot is about a hundred.  So the
 * kernel sends the console as characters (ag_display_ops_t text_row, ABI 0.27)
 * and this turns one row of them into pixels at a time, in a buffer of 5 KB.
 * A row costs one window command and 320x8 pixels over SPI - about two
 * milliseconds - and only rows that changed are sent at all.
 *
 * Build:
 *   python tools/gen_font8x8.py
 *   python tools/mkaxe.py --arch xtensa --gcc xtensa-esp32-elf-gcc \
 *       --include sdk/include --include apps/common \
 *       -o build/apps/ILI9341.SYS apps/ili9341/ili9341.c
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>
#include <argon/libc.h>

#include "font8x8.h"

AG_DRV("ILI9341", "0.5", "argon");

/*
 * The board this was written on: an ESP32-2432S024, whose panel is on SPI2
 * with the pins in BOARD.CFG and whose control lines are these.  They are
 * constants because a driver cannot read BOARD.CFG - api->cfg is NULL - and
 * because a wrong guess here drives a pin that belongs to something else.
 * A board pack is the place this belongs when there is one; see
 * docs/03-board-config.md.
 *
 * Both numbers were found by looking rather than by reading: the 2.8 inch
 * board of the same family has its backlight on 21 and calls itself 240x320.
 */
#define LCD_BUS      2
#define LCD_CS      15
/*
 * This panel's own clock, said out loud.
 *
 * It used to say nothing and inherit the bus default, which on the CYD is
 * eighty megahertz - and these wires also carry the touch controller, which
 * answers at two.  At eighty the picture came out with single wrong pixels
 * scattered through it whenever a stylus was moving, and nothing anywhere
 * reported a fault, because SPI does not check what it carried.  It looked
 * for all the world like a repaint bug in the shell, and two days of the
 * shell's code were innocent.
 *
 * Forty is what the driver's own comments always assumed it was running at,
 * and what these boards are usually driven at.  A driver that shares a bus
 * states its speed - the touch driver always did.
 *
 * `spi_khz` in [display] of SYSTEM.CFG overrides it, read when the driver
 * loads.  A picture that changes every frame (MD32 on this board) is held to
 * the wire - its drawing core waits on the panel half the time - so 80000 is
 * there for whoever wants twice the rows and will watch for wrong pixels.
 * Anything outside 1-80 MHz is refused back to forty: the ESP32's SPI goes no
 * faster, and a typo should not take the console away.
 */
#define LCD_KHZ      40000
#define LCD_KHZ_MAX  80000
/*
 * And with nothing said in SYSTEM.CFG the panel is asked (31 Dec 2026): noise
 * is written into it at eighty while it is still dark, and read back.  Not one
 * pixel wrong and it is eighty, anything else and it is forty.  Measured on
 * this board: four pictures of the whole glass, 1.4 million pixels, none
 * wrong, with the touch controller being asked all the while.
 */
#define LCD_DC       2
#define LCD_BL      27
#define LCD_MADCTL 0x40 /* landscape, and no BGR bit: this panel is RGB */
#define LCD_W      320
#define LCD_H      240

#define CELL_W AG_FONT8X8_W
#define CELL_H AG_FONT8X8_H
#define COLS   (LCD_W / CELL_W) /* 40 */
#define ROWS   (LCD_H / CELL_H) /* 30 */

/*
 * One row of text, as pixels.  The only buffer this driver has.
 *
 * A picture uses it as two halves: one goes out on the wire while the next
 * rows are copied into the other (see send_half).  Word-aligned because the
 * DMA engine reads it in place.
 */
static uint16_t s_row[LCD_W * CELL_H] __attribute__((aligned(4)));
#define HALF_PX (sizeof(s_row) / sizeof(s_row[0]) / 2u)

static const ag_io_api_t *io;
static bool               s_up;

/*
 * Pixels written by queueing rather than waiting (io->spi_write_start, ABI
 * 0.73), and whether a write out of s_row may still be on the wire.
 *
 * On the CYD's Mega Drive the core that draws the picture also sends it, and
 * sent synchronously half of every second went on sending: of a two-row send
 * at 80 MHz the bits are 128 us and the call took 200-250, the core spinning
 * in the port's polling loop for all of the wire (30 Oct 2026).  Queued, the
 * bits go out while the caller draws the next rows.
 *
 * False on a kernel without the call, and after the first refusal - s_row in
 * memory the DMA engine cannot read, wherever the loader put it.
 */
static bool s_async;
static bool s_out;
/* The two calls, taken once with AG_GET: past this image's ABI baseline. */
static ag_err_t (*s_wstart)(int bus, int cs, const void *tx, size_t len);
static ag_err_t (*s_wwait)(int bus);

/* s_row is ours again: whatever was queued out of it has gone. */
static void settle(void)
{
    if (s_out) {
        (void)s_wwait(LCD_BUS);
        s_out = false;
    }
}

/*
 * The D/C line as last set, -1 before the first.  Every pin change waits for
 * the bus's queued writes (they are sent with the line as it is), so a toggle
 * that changes nothing - the line going to data for every band of a picture
 * that is all data - would undo the queueing; it costs a lock and a pin layer
 * besides, some 60 us a call on the CYD.
 */
static int s_dc = -1;

static void dc(int level)
{
    if (s_dc != level) {
        settle();
        io->gpio_write(LCD_DC, level);
        s_dc = level;
    }
}

/* ---- the wire ---------------------------------------------------------- */

static void cmd(uint8_t c)
{
    dc(0);
    (void)io->spi_xfer(LCD_BUS, LCD_CS, &c, NULL, 1);
}

/*
 * How much the port will take in one transfer, found by asking.
 *
 * There is a limit - the SPI layer copies through a bounce buffer of its own -
 * and the ABI does not publish it, so this starts optimistic and halves on the
 * first refusal.  The number matters more than it looks: a transfer costs about
 * seventy microseconds of setup whatever its size, and a frame of 160x144 sent
 * as three hundred and twenty byte rows is two hundred and sixteen of those,
 * which is sixteen milliseconds of a thirty-two millisecond frame spent on
 * overhead rather than on pixels.
 */
static size_t s_chunk = 4096;

/* Transfers this driver gave up on; nothing else can see them happen. */
static uint32_t s_drops;

static void data(const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    unsigned       tries = 0;
    dc(1);
    /*
     * Out of the row buffer, queued like a picture's rows - the console's
     * text as well.  Through spi_xfer a 5 KB row is a long write, and a long
     * write is the port's 8 KB staging buffer: made by the first line of text
     * after boot, given back when memory is reshaped, and made again by the
     * next line printed - the CYD's Mega Drive found it there, taken between
     * its own start and its machine's memory (30 Oct 2026).  From s_row it
     * needs no copy and no buffer at all.  Whoever writes s_row next settles
     * first.
     */
    if (s_async && p >= (const uint8_t *)s_row &&
        p + len <= (const uint8_t *)s_row + sizeof(s_row) &&
        ((uintptr_t)p & 3u) == 0u) {
        settle();
        if (s_wstart(LCD_BUS, LCD_CS, p, len) == AG_OK) {
            s_out = true;
            return;
        }
    }
    while (len > 0) {
        const size_t chunk = (len > s_chunk) ? s_chunk : len;
        const ag_err_t err = io->spi_xfer(LCD_BUS, LCD_CS, p, NULL, chunk);
        if (err == -AG_EINVAL && s_chunk > 64u) {
            /* Too large for this port; halve and try the same bytes again. */
            s_chunk /= 2u;
            continue;
        }
        if (err != AG_OK) {
            /*
             * Never walk away from a half-written rectangle.
             *
             * Silently returning here leaves the rest of the band unwritten,
             * and what stays on the glass is whatever was there before - the
             * pointer where it used to be, a strip of the window that moved.
             * It looks exactly like a repaint that never happened, because
             * that is what it is, and the next thing to paint over it wipes
             * the evidence.  The bus is shared with the touch controller, so
             * a refusal here is a transient, and a transient is worth
             * retrying rather than dropping.
             */
            if (++tries <= 3) {
                continue;
            }
            s_drops++;
            return;
        }
        tries = 0;
        p += chunk;
        len -= chunk;
    }
}

static void cmd_data(uint8_t c, const void *buf, size_t len)
{
    cmd(c);
    if (len != 0) {
        data(buf, len);
    }
}

/*
 * The last window set, and where writing has got to inside it.
 *
 * The controller walks its own window and wraps to the next row by itself, so a
 * rectangle that continues exactly where the previous one stopped needs no new
 * window at all.  A frame arriving as eighteen bands then costs one window
 * instead of eighteen, and a window is five transfers - three commands and two
 * pairs of coordinates - which came to nearly seven milliseconds a frame.
 *
 * Anything that breaks the sequence (a different column range, a jump, the
 * console's text path, a wipe) sets a window and the tracking starts again.
 */
static uint16_t s_win_x0, s_win_x1, s_win_y1;
static uint16_t s_win_next; /* the row the controller will write next */
static bool     s_win_live;

static void window_forget(void) { s_win_live = false; }

/*
 * Which way the controller counts: along rows, as everything here writes, or
 * down columns, which is the way this glass is refreshed.  The two address the
 * same pixels: only the order they arrive in differs.  The same as in
 * ST7789.SYS.
 */
static bool s_strips; /* a program asked for it (AG_IOC_DISPLAY_SCAN) */
static bool s_down;   /* the controller counts down columns now */

/*
 * For columns, two bands of sixteen: a piece of a picture is then one write,
 * and whoever draws has the core back while it is on the wire.  Fifteen
 * kilobytes, so they are the program's that asked for columns and are there
 * only as long as it wants them: taken inside its ioctl they are its memory,
 * and go with it if it goes (lcd_close).  Without them, halves of s_row.
 */
#define BAND_PX (LCD_H * 16u)
static uint16_t *s_band;

static void order(bool down)
{
    if (s_down != down) {
        const uint8_t m = down ? (uint8_t)(LCD_MADCTL ^ 0x20) : (uint8_t)LCD_MADCTL;
        cmd_data(0x36, &m, 1);
        s_down = down;
    }
}

/*
 * The same for columns x0.. of rows y0..y1, open to the right edge.  The
 * s_win_ numbers then mean the other axis: x0/x1 the rows, next/y1 the columns.
 */
static void window_down(uint16_t x0, uint16_t y0, uint16_t y1)
{
    if (s_win_live && s_down && y0 == s_win_x0 && y1 == s_win_x1 &&
        x0 == s_win_next) {
        return;
    }
    order(true);
    const uint8_t ca[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0,
                           (uint8_t)(y1 >> 8), (uint8_t)y1};
    const uint8_t pa[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0,
                           (uint8_t)((LCD_W - 1) >> 8), (uint8_t)(LCD_W - 1)};
    cmd_data(0x2a, ca, sizeof(ca));
    cmd_data(0x2b, pa, sizeof(pa));
    cmd(0x2c);
    s_win_x0 = y0;
    s_win_x1 = y1;
    s_win_y1 = LCD_W - 1;
    s_win_next = x0;
    s_win_live = true;
}

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    order(false);
    const uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0,
                           (uint8_t)(x1 >> 8), (uint8_t)x1};
    const uint8_t pa[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0,
                           (uint8_t)(y1 >> 8), (uint8_t)y1};
    cmd_data(0x2a, ca, sizeof(ca));
    cmd_data(0x2b, pa, sizeof(pa));
    cmd(0x2c);

    s_win_x0 = x0;
    s_win_x1 = x1;
    s_win_y1 = y1;
    s_win_next = y0;
    s_win_live = true;
}

/*
 * A window for rows y0..y1 of columns x0..x1, unless the controller is already
 * pointing exactly there.
 */
static void window_for(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    if (s_win_live && !s_down && x0 == s_win_x0 && x1 == s_win_x1 &&
        y0 == s_win_next && y1 <= s_win_y1) {
        return;
    }
    /*
     * Opened down to the bottom of the glass, not to y1: the controller stops
     * where the data stops, and the next band - which starts at y1 + 1 more
     * often than not - then finds the window already there.  Sized to the
     * band, it was full after every band, and a picture sent a row at a time
     * (the CYD's Mega Drive, which has memory for no more) paid five transfers
     * of setup for every row: 224 windows a frame.
     */
    (void)y1;
    window(x0, y0, x1, LCD_H - 1);
}

/* Rows just written, so the next call can tell whether it continues them. */
static void window_advance(uint16_t rows)
{
    if (!s_win_live) {
        return;
    }
    s_win_next = (uint16_t)(s_win_next + rows);
    if (s_win_next > s_win_y1) {
        s_win_live = false; /* the window is full; the next write must set one */
    }
}

/* ---- asking the panel --------------------------------------------------- */

#if defined(LCD_ESP32)
/*
 * The panel answers on MISO, at a few megahertz where it is written at eighty.
 * To change the clock through the ABI is to make the port's device anew, 140 us
 * each way; for the few bytes of an answer the clock register of SPI2 is
 * changed under it instead, and put back.  The port writes that register only
 * when the bus goes over to another chip - so the panel is spoken to first, and
 * an answer during which the touch had the bus is seen by the register and is
 * no answer.
 */
#define SPI2_CLOCK (*(volatile uint32_t *)(uintptr_t)0x3FF64018u)
#define CLOCK_READ (19u << 12 | 9u << 6 | 19u) /* 80 MHz / 20 */

static bool ask(uint8_t *b, size_t n)
{
    settle();
    window_forget(); /* a command ends the write that was going on */
    cmd(0x00);
    const uint32_t was = SPI2_CLOCK;
    SPI2_CLOCK = CLOCK_READ;
    const ag_err_t err = io->spi_xfer(LCD_BUS, LCD_CS, b, b, n);
    if (SPI2_CLOCK != CLOCK_READ) {
        return false;
    }
    SPI2_CLOCK = was;
    return err == AG_OK;
}

/*
 * GSCAN: the line being shown, at the time of the LAST question; 0 between two
 * refreshes.  An empty clock comes before the sixteen bits.
 */
static uint16_t scan_line(void)
{
    uint8_t b[4] __attribute__((aligned(4))) = {0x45, 0, 0, 0};
    if (!ask(b, sizeof(b))) {
        return 0;
    }
    const uint16_t v = (uint16_t)((uint32_t)(b[1] << 8 | b[2]) << 1 | b[3] >> 7);
    return v < 400u ? v : 0u;
}

/*
 * How many lines a refresh has, with those that are not on the glass: from how
 * long a line takes and how long it is until the same line comes again.  0 is a
 * panel that does not tell.  Forty milliseconds, and only once.
 */
static uint16_t s_lines;
static bool     s_lines_known;

static void count_lines(void)
{
    const ag_time_api_t *const tm = ag_api()->time;
    uint32_t t0 = 0, t1 = 0, a = 0, b = 0;
    int32_t  l0 = 0, l1 = 0, before = 0;
    int      wraps = 0;
    s_lines_known = true;
    (void)scan_line();
    const uint32_t from = (uint32_t)tm->us();
    for (uint32_t now = from; now - from < 60000u; now = (uint32_t)tm->us()) {
        const int32_t l = scan_line();
        if (l == 0) {
            continue;
        }
        if (l < before) {
            wraps++;
        }
        before = l;
        if (wraps == 1 && l0 == 0 && l > 20) {
            l0 = l;
            t0 = now;
        } else if (wraps == 1 && l < 300) {
            l1 = l;
            t1 = now;
        } else if (wraps == 2 && l > 20) {
            a = now;
            b = (uint32_t)l;
            break;
        }
    }
    if (b == 0u || l1 - l0 < 100) {
        return;
    }
    /* t0 at l0, t1 at l1, and a at b one refresh later */
    const uint32_t line = (t1 - t0) * 64u / (uint32_t)(l1 - l0);
    const int32_t  n = (int32_t)((a - t0) * 64u / line) - ((int32_t)b - l0);
    if (n >= 320 && n < 400) {
        s_lines = (uint16_t)n;
    }
}

/* Noise written at this speed and read back; at the bring-up, in the dark. */
static bool good_at_this_speed(void)
{
    enum { ROWS_OF = 8, ONCE = 32 };
    uint8_t  b[4 + ONCE * 3 + 4] __attribute__((aligned(4)));
    uint32_t s = 0x2545f491u;
    for (size_t i = 0; i < sizeof(s_row) / sizeof(s_row[0]); i++) {
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;
        s_row[i] = (uint16_t)(s >> 9);
    }
    window(0, 0, LCD_W - 1, LCD_H - 1);
    data(s_row, sizeof(s_row));
    for (uint16_t y = 0; y < ROWS_OF; y++) {
        for (uint16_t x = 0; x < LCD_W; x = (uint16_t)(x + ONCE)) {
            window(x, y, (uint16_t)(x + ONCE - 1), y);
            memset(b, 0, sizeof(b));
            b[0] = 0x2e;
            if (!ask(b, 2u + ONCE * 3u)) {
                return false;
            }
            for (int i = 0; i < ONCE; i++) { /* red, green, blue, high bits first */
                const uint8_t *p = &b[2 + i * 3];
                const uint16_t v = (uint16_t)((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3);
                const uint16_t w = s_row[y * LCD_W + x + i];
                if (v != (uint16_t)(w << 8 | w >> 8)) {
                    return false;
                }
            }
        }
    }
    return true;
}
#endif

/* ---- colour ------------------------------------------------------------ */

/*
 * The sixteen CGA colours, RGB565 with the bytes already in the order the
 * panel reads them (high first).  The console's attribute byte is a background
 * nibble and a foreground nibble, and has been since 1981.
 */
static uint16_t swap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

static const uint16_t k_cga[16] = {
    0x0000, 0x0015, 0x0540, 0x0555, 0xa800, 0xa815, 0xaaa0, 0xad55,
    0x5295, 0x529f, 0x57ea, 0x57ff, 0xfa95, 0xfa9f, 0xffea, 0xffff,
};

/* ---- glyphs ------------------------------------------------------------ */

static void paint_cell_into_row(uint16_t col, uint8_t ch, uint8_t attr,
                                bool invert)
{
    uint8_t fg = (uint8_t)(attr & 0x0fu);
    uint8_t bg = (uint8_t)((attr >> 4) & 0x0fu);
    if (invert) {
        const uint8_t t = fg;
        fg = bg;
        bg = t;
    }
    const uint16_t fgc = swap16(k_cga[fg]);
    const uint16_t bgc = swap16(k_cga[bg]);
    const uint8_t *glyph = k_font8x8[ch];
    const uint32_t x0 = (uint32_t)col * CELL_W;

    for (uint32_t y = 0; y < CELL_H; y++) {
        const uint8_t bits = glyph[y];
        uint16_t     *out = &s_row[y * LCD_W + x0];
        for (uint32_t x = 0; x < CELL_W; x++) {
            /* Bit 0 is the leftmost pixel, as in the font this came from. */
            out[x] = (bits & (1u << x)) ? fgc : bgc;
        }
    }
}

static void push_row(uint16_t row)
{
    const uint16_t y0 = (uint16_t)(row * CELL_H);
    if (y0 + CELL_H > LCD_H) {
        return;
    }
    window(0, y0, LCD_W - 1, (uint16_t)(y0 + CELL_H - 1));
    data(s_row, sizeof(s_row));
    /* The console has moved the controller; a following blit must set its own
     * window rather than assume it is still where it left off. */
    window_forget();
}

/* ---- the class vtable -------------------------------------------------- */

static ag_err_t lcd_info(ag_handle_t h, ag_gfxinfo_t *out)
{
    (void)h;
    if (out == NULL) {
        return -AG_EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->width = LCD_W;
    out->height = LCD_H;
    out->fmt = AG_PIX_RGB565;
    out->stride = LCD_W * 2u;
    out->fb = NULL; /* there is none, and that is the point */
    return AG_OK;
}

static ag_err_t lcd_text_info(ag_handle_t h, uint16_t *cols, uint16_t *rows)
{
    (void)h;
    if (cols != NULL) {
        *cols = COLS;
    }
    if (rows != NULL) {
        *rows = ROWS;
    }
    return AG_OK;
}

static void lcd_text_row(ag_handle_t h, uint16_t row,
                         const ag_textcell_t *cells, uint16_t count)
{
    (void)h;
    if (!s_up || cells == NULL || row >= ROWS) {
        return;
    }
    if (count > COLS) {
        count = COLS;
    }
    settle();
    for (uint16_t x = 0; x < count; x++) {
        paint_cell_into_row(x, cells[x].ch, cells[x].attr, false);
    }
    /* Past the end of the console's own width: blank, not stale. */
    for (uint16_t x = count; x < COLS; x++) {
        paint_cell_into_row(x, ' ', 0x07u, false);
    }
    push_row(row);
}

/*
 * The caret is drawn as an inverted cell rather than an underline: the cell is
 * already the unit this driver sends, so a block costs one row of pixels and a
 * line under the character would cost the same and be one pixel tall on a
 * screen this size.
 */
static void lcd_text_cursor(ag_handle_t h, uint16_t col, uint16_t row,
                            ag_textcell_t under, bool visible)
{
    (void)h;
    if (!s_up || col >= COLS || row >= ROWS) {
        return;
    }
    /*
     * One cell, into a one-cell window: the row buffer is what this driver
     * sends, but sending a whole row here would blank the rest of the line
     * the caret is standing on.  The character underneath comes with the
     * call, so the caret can invert it instead of covering it.
     */
    settle();
    paint_cell_into_row(0, under.ch, under.attr, visible);

    const uint16_t x0 = (uint16_t)(col * CELL_W);
    const uint16_t y0 = (uint16_t)(row * CELL_H);
    window(x0, y0, (uint16_t)(x0 + CELL_W - 1), (uint16_t)(y0 + CELL_H - 1));
    for (uint32_t y = 0; y < CELL_H; y++) {
        data(&s_row[y * LCD_W], CELL_W * sizeof(uint16_t));
    }
    window_forget();
}


/* ---- pixels ------------------------------------------------------------ */

/*
 * A surface the kernel owns, put on glass that is bigger than it (ABI 0.30).
 *
 * This board has 320x240 in front of it and about sixty kilobytes it can hand
 * out in one piece; a framebuffer of that size is a hundred and fifty.  So the
 * surface is smaller than the panel and something has to decide what to do
 * with the difference.  Here: scale it by the largest whole number that still
 * fits and centre what is left, which for the 160x120 the system asks for is
 * exactly two and no margin at all.
 *
 * Nearest neighbour at an exact ratio - see s_num below for why a whole number
 * turned out not to be enough.
 */
static uint16_t s_surf_w, s_surf_h;

/*
 * The picture's size on the glass, as a ratio rather than a whole number.
 *
 * Whole numbers were the first answer and they are not enough.  A Game Boy is
 * 160x144 and this panel is 320x240: twice over is 320x288, which is taller than
 * the glass, so the only whole number that fits is one - a small picture in the
 * middle of a large screen, using a fifth of it.
 *
 * The ratio that fits is 240/144, five thirds, and it is exact: five output rows
 * for every three source rows, chosen per row by integer arithmetic.  That is
 * nearest neighbour, not interpolation - no pixel is averaged with its
 * neighbours, so nothing is blurred and nothing has to be computed twice.  What
 * it costs is that rows come in a repeating pattern of two, two, one rather than
 * all being the same height, which at this size is not visible and at any size
 * is what every console upscaler has always done.
 *
 * The same ratio is used for both axes, so a circle stays a circle.  Filling the
 * screen edge to edge would mean two across and five thirds down, and a picture
 * a fifth wider than it is meant to be; twenty-seven pixels of margin either
 * side is the better trade.
 */
static uint32_t s_num = 1, s_den = 1; /* the scale, num/den */
static uint16_t s_out_w, s_out_h;     /* the picture on the glass */
static uint16_t s_off_x, s_off_y;     /* where it starts */

/*
 * Which source column each output column comes from.
 *
 * Worked out once per surface rather than per pixel: the map is a divide per
 * entry and the inner loop is a lookup, where doing it directly would be a
 * divide per pixel - some eighty thousand a frame.
 */
static uint16_t s_colmap[LCD_W];

static void clear_panel(void)
{
    settle();
    for (size_t i = 0; i < sizeof(s_row) / sizeof(s_row[0]); i++) {
        s_row[i] = 0;
    }
    window(0, 0, LCD_W - 1, LCD_H - 1);
    for (uint16_t band = 0; band < LCD_H / CELL_H; band++) {
        data(s_row, sizeof(s_row));
    }
    window_forget();
}

/* Works out the placement, and wipes the glass when it has changed. */
static void fit_surface(uint16_t w, uint16_t h)
{
    if (w == s_surf_w && h == s_surf_h) {
        return;
    }
    if (w == 0 || h == 0) {
        return;
    }

    s_surf_w = w;
    s_surf_h = h;

    /*
     * The larger scale that still fits, as an exact ratio: whichever of
     * LCD_W/w and LCD_H/h is the smaller.  Compared by cross-multiplying so
     * there is no division and no rounding in the comparison itself.
     */
    if ((uint32_t)LCD_W * h <= (uint32_t)LCD_H * w) {
        s_num = LCD_W;
        s_den = w;
    } else {
        s_num = LCD_H;
        s_den = h;
    }

    s_out_w = (uint16_t)(((uint32_t)w * s_num) / s_den);
    s_out_h = (uint16_t)(((uint32_t)h * s_num) / s_den);
    if (s_out_w > LCD_W) {
        s_out_w = LCD_W;
    }
    if (s_out_h > LCD_H) {
        s_out_h = LCD_H;
    }
    s_off_x = (uint16_t)((LCD_W - s_out_w) / 2u);
    s_off_y = (uint16_t)((LCD_H - s_out_h) / 2u);

    for (uint16_t i = 0; i < s_out_w; i++) {
        uint32_t c = ((uint32_t)i * s_den) / s_num;
        if (c >= w) {
            c = w - 1u;
        }
        s_colmap[i] = (uint16_t)c;
    }

    /*
     * The margins are ours and they still have the console on them.
     *
     * Nothing is printed here, and that is a rule rather than a preference:
     * see the note on blit_rect in argon/abi.h.  A print from inside this call
     * deadlocks the board, and it took a run that stopped between "text" and
     * "flushed" to find out.
     */
    clear_panel();
}

/*
 * Rows in half `half` of s_row out, queued: the previous half's write is
 * waited for first, so at most one is ever out and the half the caller fills
 * next is never the one on the wire.  The caller returns with this one still
 * going - which is the point: the next rows are being drawn meanwhile.
 */
static void send_px(const uint16_t *px, size_t bytes)
{
    dc(1);
    settle();
    const ag_err_t err = s_wstart(LCD_BUS, LCD_CS, px, bytes);
    if (err == AG_OK) {
        s_out = true;
        return;
    }
    if (err == -AG_EINVAL) {
        s_async = false; /* not memory the engine can read: never again */
        ag_log(AG_LOG_WARN, "ILI9341", "row buffer at %p cannot be sent "
                                       "queued; sending it as before",
               (const void *)px);
    }
    data(px, bytes);
}

static void send_half(unsigned half, size_t bytes)
{
    send_px(&s_row[half * HALF_PX], bytes);
}

/*
 * One source row into the row buffer at `out`, scaled and in the panel's byte
 * order.  At one to one - a picture as wide as the glass, which is what MD is -
 * the map is the identity and the swap goes two pixels to a word.
 */
static void copy_row(uint16_t *out, const uint16_t *in, uint16_t ox0,
                     uint16_t ow, uint16_t x)
{
    if (s_num == s_den && (((uintptr_t)in | (uintptr_t)out) & 3u) == 0u &&
        (ow & 1u) == 0u) {
        const uint32_t *src = (const uint32_t *)(const void *)in;
        uint32_t       *dst = (uint32_t *)(void *)out;
        /*
         * The mask in a register the compiler cannot see into.  Spelled with
         * constants it recognised a byte swap and a rotate, and called
         * libgcc's __bswapsi2 for every word with six registers spilled round
         * the call: 6421 cycles a row, 40 a word, measured with interrupts
         * off (30 Oct 2026) - for what is five instructions.
         */
        uint32_t m = 0x00ff00ffu;
        __asm__("" : "+r"(m));
        for (uint16_t i = 0; i < ow / 2u; i++) {
            const uint32_t v = src[i];
            dst[i] = ((v >> 8) & m) | ((v & m) << 8);
        }
        return;
    }
    for (uint16_t i = 0; i < ow; i++) {
        out[i] = swap16(in[s_colmap[ox0 + i] - x]);
    }
}

/*
 * Columns of a picture one after another, in the panel's byte order.  Two at a
 * time where they lie in one word: half the reads, and a word of each written.
 */
__attribute__((optimize("O3"))) static void copy_columns(uint16_t *to, const uint16_t *in,
                                                         size_t step, unsigned n, unsigned hgt)
{
    uint32_t *out = (uint32_t *)(void *)to;
    uint32_t  m = 0x00ff00ffu; /* see copy_row */
    __asm__("" : "+r"(m));
    unsigned c = 0;
    if (((uintptr_t)in & 3u) == 0u) {
        const size_t words = step / 2u, down = hgt / 2u;
        for (; c + 2u <= n; c += 2u, out += 2u * down) {
            const uint32_t *p = (const uint32_t *)(const void *)(in + c);
            uint32_t       *a = out, *b = out + down;
            for (unsigned r = down; r != 0u; r--) {
                uint32_t u = p[0], v = p[words];
                p += 2u * words;
                u = ((u & m) << 8) | ((u >> 8) & m);
                v = ((v & m) << 8) | ((v >> 8) & m);
                *a++ = (u & 0xffffu) | v << 16;
                *b++ = u >> 16 | (v >> 16) << 16;
            }
        }
    }
    for (; c < n; c++) {
        const uint16_t *p = in + c;
        for (unsigned r = 0; r < hgt; r += 2u) {
            const uint32_t v = p[0] | (uint32_t)p[step] << 16;
            p += 2u * step;
            *out++ = ((v & m) << 8) | ((v >> 8) & m);
        }
    }
}

static void lcd_blit_rect(ag_handle_t h, const ag_blit_t *b)
{
    (void)h;
    if (!s_up || b == NULL || b->px == NULL || b->w == 0 || b->h == 0) {
        return;
    }
    /*
     * Said once, on the kernel's log rather than the console: the console is
     * what this driver draws, and printing into it from here is the deadlock
     * the note in abi.h warns about.  The kernel log goes out of the serial
     * port and touches nothing on the glass.
     */
    static bool s_told;
    if (s_drops != 0u && !s_told) {
        s_told = true;
        ag_log(AG_LOG_WARN, "ILI9341", "gave up on %u transfer(s): the glass "
                                       "is missing pixels somebody drew",
               (unsigned)s_drops);
    }
    fit_surface(b->surf_w, b->surf_h);
    if (s_out_w == 0 || s_out_h == 0) {
        return;
    }

    const uint16_t x = b->x, y = b->y, w = b->w, hgt = b->h;
    if (x >= s_surf_w || y >= s_surf_h) {
        return;
    }

    /*
     * The rectangle in output rows and columns.
     *
     * Floor division at both ends, which is what makes consecutive rectangles
     * meet exactly: the end of one is the start of the next, so a frame arriving
     * as a run of bands covers every row once and none twice.
     */
    const uint16_t ox0 = (uint16_t)(((uint32_t)x * s_num) / s_den);
    const uint16_t oy0 = (uint16_t)(((uint32_t)y * s_num) / s_den);
    uint16_t       ox1 = (uint16_t)((((uint32_t)x + w) * s_num) / s_den);
    uint16_t       oy1 = (uint16_t)((((uint32_t)y + hgt) * s_num) / s_den);
    if (ox1 > s_out_w) {
        ox1 = s_out_w;
    }
    if (oy1 > s_out_h) {
        oy1 = s_out_h;
    }
    if (ox1 <= ox0 || oy1 <= oy0) {
        return;
    }
    const uint16_t ow = (uint16_t)(ox1 - ox0);

    static unsigned s_half; /* the half the next rows go into */

    /* Along the scan: columns one after another, bytes swapped. */
    if (s_strips && s_async && s_num == s_den && ox0 == x && oy0 == y &&
        ow == w && oy1 - oy0 == hgt && (hgt & 1u) == 0u &&
        (b->stride & 3u) == 0u) {
        uint16_t *const buf = s_band != NULL ? s_band : s_row;
        const size_t    room = s_band != NULL ? BAND_PX : HALF_PX;
        const uint16_t  per = (uint16_t)(room / hgt);
        const size_t   step = b->stride / 2u;
        window_down((uint16_t)(s_off_x + ox0), (uint16_t)(s_off_y + oy0),
                    (uint16_t)(s_off_y + oy1 - 1));
        for (uint16_t i = 0; i < ow;) {
            const uint16_t n = (uint16_t)((ow - i < per) ? ow - i : per);
            uint16_t *const to = &buf[s_half * room];
            copy_columns(to, (const uint16_t *)b->px + i, step, n, hgt);
            send_px(to, (size_t)n * hgt * sizeof(uint16_t));
            s_half ^= 1u;
            window_advance(n);
            i = (uint16_t)(i + n);
        }
        return;
    }

    window_for((uint16_t)(s_off_x + ox0), (uint16_t)(s_off_y + oy0),
               (uint16_t)(s_off_x + ox1 - 1), (uint16_t)(s_off_y + oy1 - 1));

    /*
     * Output rows that fit the buffer at this width - half of it when the
     * writes are queued - and never zero.  Queued, the rows go into the half
     * that is not on the wire; synchronous, the whole buffer is free once
     * data() returns.
     */
    const bool async = s_async && ow <= HALF_PX;
    uint16_t   cap = (uint16_t)((async ? HALF_PX
                                       : sizeof(s_row) / sizeof(s_row[0])) / ow);
    if (cap == 0) {
        cap = 1;
    }
    if (!async) {
        settle();
    }

    const uint8_t *const src = (const uint8_t *)b->px;
    uint16_t             held = 0;

    for (uint16_t j = oy0; j < oy1; j++) {
        /* Which source row this output row draws from, and where it is in the
         * rectangle we were handed. */
        uint32_t srow = ((uint32_t)j * s_den) / s_num;
        if (srow < y) {
            srow = y;
        }
        if (srow >= (uint32_t)y + hgt) {
            srow = (uint32_t)y + hgt - 1u;
        }
        const uint16_t *in = (const uint16_t *)(const void *)
            (src + (size_t)(srow - y) * b->stride);

        if (held == cap) {
            if (async) {
                send_half(s_half, (size_t)held * ow * sizeof(uint16_t));
                s_half ^= 1u;
            } else {
                data(s_row, (size_t)held * ow * sizeof(uint16_t));
            }
            window_advance(held);
            held = 0;
        }
        uint16_t *out = &s_row[(async ? s_half * HALF_PX : 0u) +
                               (size_t)held * ow];
        copy_row(out, in, ox0, ow, x);
        held++;
    }

    if (held != 0) {
        if (async) {
            send_half(s_half, (size_t)held * ow * sizeof(uint16_t));
            s_half ^= 1u;
        } else {
            data(s_row, (size_t)held * ow * sizeof(uint16_t));
        }
        window_advance(held);
    }
}

static const ag_display_ops_t k_display_ops = {
    .size = sizeof(ag_display_ops_t),
    .info = lcd_info,
    .acquire = NULL, /* no surface to hand out */
    .release = NULL,
    .flush = NULL,
    .swap = NULL,
    .text_info = lcd_text_info,
    .text_row = lcd_text_row,
    .text_cursor = lcd_text_cursor,
    .blit_rect = lcd_blit_rect,
};

/*
 * The panel is not a stream of bytes, so read and write are absent: `type
 * d:\lcd0` says so rather than doing something.  The one ioctl is the light.
 *
 * On this board the backlight is a transistor on a plain output, not a PWM
 * channel, so any percentage above zero is "on".  A board of this family with
 * the light on a channel of its own would set a duty here instead, and the
 * kernel does not need to know which it is.
 *
 * The controller is put to sleep as well as darkened.  That is the larger half
 * of the saving: the light is off either way, but a panel left scanning keeps
 * its charge pumps and its oscillator running for a picture nobody can see.
 * Waking it costs the datasheet's 120 ms and a cleared screen, because what is
 * in its memory by then is a week old as far as the console is concerned.
 */
static ag_err_t lcd_ioctl(ag_device_t *dev, uint32_t code, void *arg,
                          size_t arglen)
{
    (void)dev;

#if defined(LCD_ESP32)
    if (code == AG_IOC_DISPLAY_SCAN) {
        ag_scan_t *const s = (ag_scan_t *)arg;
        if (s == NULL || arglen < sizeof(*s)) {
            return -AG_EINVAL;
        }
        if (!s_up) {
            return -AG_ENODEV;
        }
        if (!s_lines_known) {
            count_lines();
        }
        if (s_lines == 0u) {
            return -AG_ENOTSUP;
        }
        const bool strips = (s->flags & AG_SCAN_STRIPS) != 0u;
        if (strips != s_strips) {
            settle();
            if (s_band != NULL) {
                ag_free(s_band);
            }
            s_band = strips ? ag_malloc_caps(2u * BAND_PX * sizeof(uint16_t),
                                             AG_MEM_FAST | AG_MEM_DMA)
                            : NULL;
            s_strips = strips;
        }
        (void)scan_line(); /* the answer is the line of the question before */
        s->line = scan_line();
        s->lines = s_lines;
        s->along = 1;
        return AG_OK;
    }
#endif
    if (code != AG_IOC_DISPLAY_BACKLIGHT) {
        return -AG_ENOTSUP;
    }
    if (arg == NULL || arglen < sizeof(uint8_t)) {
        return -AG_EINVAL;
    }
    if (!s_up) {
        return -AG_ENODEV;
    }

    const uint8_t percent = *(const uint8_t *)arg;
    if (percent == 0u) {
        io->gpio_write(LCD_BL, 0);
        cmd(0x28); /* display off */
        cmd(0x10); /* sleep in    */
        return AG_OK;
    }

    cmd(0x11); /* sleep out */
    ag_api()->time->delay_ms(120);
    clear_panel();
    cmd(0x29); /* display on */
    io->gpio_write(LCD_BL, 1);
    return AG_OK;
}

/* A program that ends without saying so: its bands went with it. */
static ag_err_t lcd_close(ag_device_t *dev)
{
    (void)dev;
#if defined(LCD_ESP32)
    settle();
    s_band = NULL;
    s_strips = false;
#endif
    return AG_OK;
}

static const ag_dev_ops_t k_dev_ops = {
    .close = lcd_close,
    .ioctl = lcd_ioctl,
};

/* ---- bring-up ---------------------------------------------------------- */

static bool s_try; /* nobody named a speed: see whether the highest is good */

static bool panel_init(void)
{
    static const uint8_t pwctr1[] = {0x23};
    static const uint8_t pwctr2[] = {0x10};
    static const uint8_t vmctr1[] = {0x3e, 0x28};
    static const uint8_t vmctr2[] = {0x86};
    static const uint8_t pixfmt[] = {0x55};
    static const uint8_t frmctr[] = {0x00, 0x18};
    static const uint8_t dfunctr[] = {0x08, 0x82, 0x27};
    static const uint8_t madctl[] = {LCD_MADCTL};
    /* Whole panel scrolls, from row zero: undo what the last firmware set. */
    static const uint8_t vscrdef[] = {0x00, 0x00, 0x01, 0x40, 0x00, 0x00};
    static const uint8_t vscrsadd[] = {0x00, 0x00};

    if (io->gpio_config(LCD_DC, AG_GPIO_OUT) != AG_OK ||
        io->gpio_config(LCD_BL, AG_GPIO_OUT) != AG_OK) {
        return false;
    }

    cmd(0x01);
    ag_api()->time->delay_ms(150);

    cmd_data(0xc0, pwctr1, sizeof(pwctr1));
    cmd_data(0xc1, pwctr2, sizeof(pwctr2));
    cmd_data(0xc5, vmctr1, sizeof(vmctr1));
    cmd_data(0xc7, vmctr2, sizeof(vmctr2));
    cmd_data(0x36, madctl, sizeof(madctl));
    cmd_data(0x3a, pixfmt, sizeof(pixfmt));
    cmd_data(0xb1, frmctr, sizeof(frmctr));
    cmd_data(0xb6, dfunctr, sizeof(dfunctr));
    cmd(0x13);
    cmd(0x20);
    cmd_data(0x33, vscrdef, sizeof(vscrdef));
    cmd_data(0x37, vscrsadd, sizeof(vscrsadd));

    cmd(0x11);
    ag_api()->time->delay_ms(120);
    cmd(0x29);
    ag_api()->time->delay_ms(20);

#if defined(LCD_ESP32)
    if (s_try && !good_at_this_speed()) {
        (void)io->spi_config(LCD_BUS, LCD_CS, LCD_KHZ);
        s_try = false;
    }
#endif

    /* Black, everywhere, before the backlight comes on: whatever the panel
     * was showing is not ours and must not be handed to the user as if it
     * were. */
    clear_panel();

    io->gpio_write(LCD_BL, 1);
    return true;
}

ag_err_t ag_driver_init(void)
{
    io = ag_api()->io;
    if (io == NULL || !AG_HAS(io, spi_xfer)) {
        return -AG_ENOTSUP;
    }
    if (AG_HAS(io, spi_config)) {
        const ag_cfg_api_t *cfg = ag_api()->cfg;
        int32_t khz = (cfg != NULL) ? cfg->get_int("display.spi_khz", 0)
                                    : 0;
#if defined(LCD_ESP32)
        s_try = khz == 0;
#endif
        if (khz == 0) {
            khz = s_try ? LCD_KHZ_MAX : LCD_KHZ;
        }
        if (khz < 1000 || khz > LCD_KHZ_MAX) {
            ag_printf("ILI9341: spi_khz %d is not 1000-%d; using %d\n",
                      (int)khz, LCD_KHZ_MAX, LCD_KHZ);
            khz = LCD_KHZ;
        }
        const ag_err_t clk = io->spi_config(LCD_BUS, LCD_CS, (uint32_t)khz);
        if (clk != AG_OK) {
            ag_printf("ILI9341: spi%d cs %d at %d kHz: %s\n", LCD_BUS,
                      LCD_CS, (int)khz, ag_strerror(clk));
            return clk;
        }
        if (khz != LCD_KHZ && !s_try) {
            ag_printf("ILI9341: panel at %d kHz (display.spi_khz)\n", (int)khz);
        }
    }

    /* before the first wipe: through spi_xfer it would make the port's
     * staging buffer, and that is then held for good */
    s_wstart = AG_GET(io, spi_write_start);
    s_wwait = AG_GET(io, spi_write_wait);
    s_async = s_wstart != NULL && s_wwait != NULL;
    if (!panel_init()) {
        /* The usual cause is a pin somebody else holds; say which. */
        return -AG_EBUSY;
    }
    s_up = true;

    const ag_dev_add_t desc = {
        .name = "lcd0",
        .driver = "ILI9341",
        .cls = AG_DEV_DISPLAY,
        .ops = &k_dev_ops,
        .class_ops = &k_display_ops,
        .priv = NULL,
    };
    const ag_err_t err = ag_dev_add(&desc);
    if (err != AG_OK) {
        io->gpio_write(LCD_BL, 0);
        s_up = false;
        return err;
    }

    ag_printf("ILI9341: %dx%d, %dx%d cells, backlight %d%s\n", LCD_W, LCD_H,
              COLS, ROWS, LCD_BL, s_try ? ", 80 MHz read back clean" : "");
    return AG_OK;
}
