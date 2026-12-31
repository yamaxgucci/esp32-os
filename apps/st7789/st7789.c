/*
 * ArgonOS - ST7789 panel driver (.SYS).
 *
 *   drv install c:\st7789.sys
 *   dev                       -> lcd0  display  ST7789
 *
 * Three panels, all ST7789, and one file: the Waveshare ESP32-C6-LCD-1.47's
 * 1.47 inch 172x320, driven landscape as 320x172; a 2.0 inch 240x320 module
 * soldered to the ESP32-S3-WROOM CAM board's header, driven landscape as
 * 320x240; and the Waveshare ESP32-S3-Touch-LCD-2's own 2 inch 240x320, also
 * driven landscape as 320x240.  The difference between them is the block of
 * constants below and nothing else; -DST7789_BOARD_S3CAM picks the second and
 * -DST7789_BOARD_LCD2 the third, and tools/apps.json builds all three, as
 * ST7789.SYS (RISC-V), ST7789S3.SYS and ST7789LCD2.SYS (xtensa).
 *
 * Written from apps/ili9341/ili9341.c, which it
 * follows closely on purpose - the console path, the window tracking, the
 * scaler and the rules about what a driver may not do are that file's, and
 * copying them wrongly here would be a second set of bugs to find.  What is
 * genuinely different is written down where it happens: the offset, the
 * inversion, the reset pin, and the bus this panel has to share.
 *
 * The first image in this tree built for RISC-V.  A .SYS carries its
 * instruction set in its header, so this one is not interchangeable with
 * ILI9341.SYS even though most of it is the same source.
 *
 * Build:
 *   python tools/gen_font8x8.py
 *   python tools/mkaxe.py --arch riscv32 --gcc riscv32-esp-elf-gcc \
 *       --include sdk/include --include apps/common \
 *       -o build/apps/ST7789.SYS apps/st7789/st7789.c
 *   python tools/mkaxe.py --arch xtensa --gcc xtensa-esp32s3-elf-gcc \
 *       --cflags "-Os -ffunction-sections -fdata-sections -DST7789_BOARD_S3CAM" \
 *       --include sdk/include --include apps/common \
 *       -o build/apps/ST7789S3.SYS apps/st7789/st7789.c
 *   python tools/mkaxe.py --arch xtensa --gcc xtensa-esp32s3-elf-gcc \
 *       --cflags "-Os -ffunction-sections -fdata-sections -DST7789_BOARD_LCD2" \
 *       --include sdk/include --include apps/common \
 *       -o build/apps/ST7789LCD2.SYS apps/st7789/st7789.c
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>
#include <argon/libc.h>

#include "font8x8.h"

/*
 * The T-Dongle-S3's panel is an ST7735S, not an ST7789 - a near relative on the
 * same DCS wire (0x2a/0x2b/0x2c windows, 0x11/0x29/0x36/0x3a), so the whole of
 * this file below the constants and panel_init() serves it unchanged.  It gets
 * its own driver name so `dev` names the controller that is actually on the
 * glass.
 */
#if defined(ST7735_BOARD_DONGLE)
#define LCD_NAME "ST7735"
#else
#define LCD_NAME "ST7789"
#endif

AG_DRV(LCD_NAME, "0.2", "argon");

/*
 * Two boards, one panel controller, and the constants are the whole of the
 * difference.  They are constants rather than settings for the same reason
 * they are in the ILI9341 driver: a driver cannot read BOARD.CFG - api->cfg is
 * NULL - and a wrong guess here drives a pin belonging to something else.
 * Both sets are written down in the board's own BOARD.CFG as well, where a
 * person looking for them will look first.
 *
 * Which set is compiled in is -DST7789_BOARD_S3CAM, from tools/apps.json.  The
 * two images are not interchangeable for a second reason anyway: a .SYS
 * carries its instruction set in its header, and one of these is RISC-V.
 */
#if defined(ST7789_BOARD_S3CAM)

/*
 * A 2.0 inch 240x320 module (020-06PS V2.2, GM1020-06 flex) soldered to the
 * header of the ESP32-S3-WROOM CAM board, driven landscape as 320x240.
 *
 * The bus pins - clock 12, data 11 - are SPI2's IOMUX pins on this part, which
 * is why the panel is not capped at 40 MHz the way the C6's is.  The chip
 * select is FSPICS0, and DC sits on 13, which would have been MISO: this panel
 * answers on its one data line, turned round (see scan_line), so nothing is
 * lost by spending it.
 *
 * The backlight is on 46 and the chip select is not, deliberately.  46 is a
 * strapping pin that must be low through reset and has an internal pull-down;
 * BL on the module is a transistor base, which pulls the same way, whereas its
 * CS may well have a pull-up to VDD - and a pull-up on 46 is a board that
 * boots into download mode.
 *
 * Everything here except 3 and 46 used to be the camera.  See BOARD.CFG.
 */
#define LCD_BUS      2
#define LCD_CS      10
#define LCD_DC      13
#define LCD_RST      3
#define LCD_BL      46
#define LCD_SCAN_S3 1 /* the panel can be asked where its scan is; see scan_line() */
#define LCD_SDA     11
#define LCD_SCK     12

/*
 * Landscape.  MV turns the addressing on its side; MX or MY then says which
 * corner is the origin, so 0x60 (MV|MX) and 0xA0 (MV|MY) are the two
 * landscapes, one the other's 180-degree rotation.  Bit 3 clear is RGB: a
 * picture with the reds and blues exchanged is that bit and nothing else.
 *
 * Which of the two is right is not derivable - it is which end of the flex the
 * module was soldered by - so this is the first guess and the screen settles
 * it.
 */
#define LCD_MADCTL 0x60

#define LCD_W      320
#define LCD_H      240

/*
 * No offset, and that is the easy case: the controller addresses 240x320 and
 * this glass is all of it.  The C6's panel is 172 rows inside those 240 and
 * has to be told where they start.
 */
#define LCD_X_OFF 0
#define LCD_Y_OFF 0

#elif defined(ST7789_BOARD_LCD2)

/*
 * The Waveshare ESP32-S3-Touch-LCD-2's own panel: 2 inch 240x320 IPS on an
 * ST7789T3, driven landscape as 320x240.
 *
 * The control lines are not negotiable and they are not the S3-CAM's: chip
 * select 45, data/command 42, backlight 1, and NO RESET LINE AT ALL.  Both
 * vendor ports say so - the IDF example passes reset_gpio_num = -1
 * (06_lvgl_example/main/main.c) and the Arduino one passes RST -1 to the panel
 * constructor (01_factory/bsp_lv_port.cpp).  The panel therefore comes out of
 * whatever the chip's own reset left in it, and the software reset below is the
 * whole of the reset path - which is why that block in panel_init() is
 * conditional on LCD_RST.
 *
 * 45 is a strapping pin on this chip (the VDD_SPI voltage sampled at reset) and
 * it is the panel's chip select, because that is how WaveShare wired it.  It is
 * also why this driver must never drive the bus pins itself: the port owns the
 * chip select and holds it high except during a transfer.
 *
 * The bus is SPI2 and it is SHARED WITH THE TF CARD: clock 39, data 38 and MISO
 * 40 go to the panel and to the card together, and 45 and 41 tell them apart -
 * the same shape as the C6 block below, and the same note applies.
 *
 * INVERSION: the INVON sent below (cmd 0x21) is required by this panel, and the
 * driver already sends it for every board.  Two independent vendor ports agree
 * for this one: the IDF example calls esp_lcd_panel_invert_color(handle, true),
 * and the Arduino port constructs the panel with the IPS flag set - the
 * constructor argument marked "IPS" in bsp_lv_port.cpp - which Arduino_GFX
 * turns into exactly this command (Arduino_ST7789::invertDisplay:
 * (_ips ^ i) ? INVON : INVOFF, and _ips is true here).
 */
/*
 * SPI3 ON THIS BOARD, and the reason is the other board rather than the panel.
 *
 * The four wires to the neighbour are soldered to GPIO 10-13, which are SPI2's
 * own IOMUX pins.  With the panel on SPI2 the link had to be SPI3, which has no
 * IOMUX pins at all and reaches 10-13 through the GPIO matrix - and the
 * matrix's delay on the SLAVE's MISO output is longer than half a clock above
 * about 20 MHz.  Measured: at 26 MHz the master read its own frames back ("this
 * node is zero, the other is zero"), at 20 MHz with 2 KB blocks the same.  A
 * panel is written and never read, so the matrix costs it nothing that matters:
 * 3 355 KB/s at 40 MHz, measured here, and 40 MHz is the matrix's ceiling for a
 * master, which is why [spi3] asks for no more.
 */
#define LCD_BUS      3
#define LCD_CS      45
#define LCD_DC      42
#define LCD_RST     (-1)
#define LCD_BL       1

/*
 * Landscape, and the same 0x60 the S3-CAM's panel uses.  Unlike that one this
 * is not a first guess: it is what the vendor's own Arduino port writes for
 * rotation 1 on this panel (Arduino_ST7789.cpp: MX | MV | RGB = 0x60), and the
 * IDF example leaves the panel in its own portrait addressing, which is the
 * same orientation a quarter turn round.  Bit 3 clear is RGB; the reds and
 * blues exchanged is that bit and nothing else.
 */
#define LCD_MADCTL 0x60

#define LCD_W      320
#define LCD_H      240

/*
 * No offset, and this is the easy case: the ST7789T3 addresses 240x320 and this
 * glass is all of it - unlike the C6's 172 rows inside the same controller.
 * A wrong offset here is not a shifted picture: the rows past the end of the
 * glass still exist in the controller and come out as a band of noise.
 */
#define LCD_X_OFF 0
#define LCD_Y_OFF 0

#elif defined(ST7735_BOARD_DONGLE)

/*
 * The dongle's 0.96 inch 80x160 colour panel - an ST7735S, driven landscape as
 * 160x80.  The whole board is a USB stick: its only socket is the native OTG,
 * so the KVM firmware takes it for the device port and there is no console -
 * this little screen is the only way to read the dongle's address without the
 * phone, which is exactly why it is worth lighting.
 *
 * Every constant here is lifted verbatim from the configuration that was already
 * proven on this exact board (the DeepSeek esp32-kvm firmware, firmware/main/
 * display.c): the panel is on SPI2 (clock 10, data 11 - set in BOARD.CFG), chip
 * select 12, DC 13, a real reset on 14.  NOT the pins a generic T-Dongle-S3
 * datasheet gives (5/3/4/2/1) - this board is wired its own way, and a wrong
 * guess there is a black screen with a lit backlight, which is exactly what the
 * datasheet pins produced.  Measured, not guessed.
 *
 * No backlight pin: on this board the light is hardwired on, and the working
 * firmware drives no GPIO for it.  LCD_BL = -1 tells the code below to leave it
 * alone (the same way LCD_RST = -1 means "no reset line").
 */
#define LCD_BUS      2
#define LCD_CS      12
#define LCD_DC      13
#define LCD_RST     14
#define LCD_BL      (-1)

/*
 * Landscape (rotation 3, connector on the left), BGR order, from display.c:
 * MADCTL = MX | MV | BGR = 0x40 | 0x20 | 0x08.  The init below sets this after
 * a first pass at 0xC8, exactly as the proven firmware does.
 */
#define LCD_MADCTL 0x68

#define LCD_W      160
#define LCD_H       80

/*
 * The greentab 160x80 offset, landscape: column 1, row 26 (display.c
 * LCD_COLSTART/LCD_ROWSTART).  Added to every window the same way that firmware
 * adds it.
 */
#define LCD_X_OFF  1
#define LCD_Y_OFF 26

#else /* the Waveshare ESP32-C6-LCD-1.47 */

/*
 * The board this was written on.
 *
 * The chip select is the whole of what separates this panel from the SD card:
 * both are on SPI2, both share clock and data, and only 14 and 4 tell them
 * apart.  The port keeps one SPI device per chip select with a clock of its
 * own, so nothing here has to know the card exists - but it is why this driver
 * must never drive the bus pins itself.
 */
#define LCD_BUS      2
#define LCD_CS      14
#define LCD_DC      15
#define LCD_RST     21
#define LCD_BL      22

/*
 * Landscape, and which way up.
 *
 * MV turns the addressing on its side; MX or MY then decides which corner is
 * the origin, which is to say which end of the board the first row is at.
 * 0x60 is MV|MX and 0xA0 is MV|MY - the two landscapes, one the other's
 * 180-degree rotation.
 *
 * 0x60 reads the right way up with the USB socket on the right, which is the
 * board held as a phone is held in landscape and is what this was checked on.
 * 0xA0 is the same screen for somebody who puts the cable out the other side;
 * it is the only line to change, because the offset below is the same either
 * way - the 172 rows sit centred in the controller's 240 (34 above, 34 below),
 * so mirroring the axis does not move them.
 *
 * Bit 3 is left clear: this panel is RGB, not BGR.  A picture with the reds
 * and blues exchanged is that bit and nothing else.
 */
#define LCD_MADCTL 0x60

#define LCD_W      320
#define LCD_H      172

/*
 * Where the glass is inside the controller.
 *
 * The ST7789 addresses 240x320 whatever is attached to it; this panel is 172
 * wide, centred, so the short axis starts 34 in.  Landscape puts the short
 * axis on the rows, which is why the offset is on Y here and would be on X in
 * portrait.  Getting this wrong does not look like an offset - it looks like a
 * screen with a band of noise down one side and everything shifted, because
 * the rows past the end still exist in memory and are simply not lit.
 */
#define LCD_X_OFF 0
#define LCD_Y_OFF 34

#endif /* board variants */

/*
 * Which level lights the backlight.  Every panel here drives it from a plain
 * output through a transistor that pulls the same way - a high turns it on -
 * except the T-Dongle-S3, where GPIO 38 is active low (LilyGo wire it through
 * a PNP; their own LEDC config marks it inverted).  Writing 1 there turns the
 * light OFF, which is a dark panel that has in every other way come up right.
 */
#define LCD_BL_ON  1
#define LCD_BL_OFF 0

/*
 * Some boards drive no backlight GPIO at all (the dongle's is hardwired on);
 * LCD_BL = -1 means "there is none", and every write to it becomes nothing,
 * the same convention LCD_RST uses for a missing reset line.
 */
#if LCD_BL >= 0
#define LCD_BL_SET(v) io->gpio_write(LCD_BL, (v))
#else
#define LCD_BL_SET(v) ((void)0)
#endif

#define CELL_W AG_FONT8X8_W
#define CELL_H AG_FONT8X8_H
#define COLS   (LCD_W / CELL_W) /* 40 */
#define ROWS   (LCD_H / CELL_H) /* 30 on the S3 panel; 21 on the C6, four spare */

/* One row of text, as pixels.  The only buffer this driver has. */
static uint16_t s_row[LCD_W * CELL_H];

static const ag_io_api_t *io;
static bool               s_up;

/*
 * Pictures at 1:1 out of two bands of internal memory the DMA engine reads as
 * it is (io->spi_write_start, ABI 0.73): one band on the wire while the next
 * is filled.  s_row cannot be that: a driver's statics are in PSRAM on the
 * S3, the port copied every band out of it with the processor, and the
 * S3-CAM's Mega Drive sent a row in 190 us of which 64 are the wire's at
 * 80 MHz (5 Nov 2026).  NULL - no such memory, or a kernel without the call -
 * and pictures go through s_row as before.
 */
#define BAND_PX  ((size_t)LCD_W * CELL_H)
#define STRIP_PX ((size_t)LCD_H * 16u) /* the port takes 8192 bytes in a write */
static uint16_t *s_band;      /* two bands of s_band_px */
static size_t    s_band_px;   /* BAND_PX, or STRIP_PX while a program sends along the scan */
static bool      s_band_out;  /* a write out of s_band may be on the wire */
/* The two calls, taken once with AG_GET: past this image's ABI baseline. */
static ag_err_t (*s_wstart)(int bus, int cs, const void *tx, size_t len);
static ag_err_t (*s_wwait)(int bus);

/* Whatever was queued out of s_band has gone. */
static void settle(void)
{
    if (s_band_out) {
        (void)s_wwait(LCD_BUS);
        s_band_out = false;
    }
}

/* Two bands of so many pixels; the ones there are stay when there is no room. */
static bool bands(size_t px)
{
    if (px == s_band_px) {
        return true;
    }
    uint16_t *const p = (uint16_t *)ag_malloc_caps(2u * px * sizeof(uint16_t),
                                                   AG_MEM_FAST | AG_MEM_DMA);
    if (p == NULL) {
        return false;
    }
    settle();
    if (s_band != NULL) {
        ag_free(s_band);
    }
    s_band = p;
    s_band_px = px;
    return true;
}

/* ---- the wire ---------------------------------------------------------- */

/*
 * D/C, written only when it changes.  Any gpio_write waits for every write
 * queued on the bus, so setting the line to what it already was made each band
 * wait for the one before it: two bands of memory, and never two at work.
 */
static int s_dc = -1;

static void dc(int level)
{
    if (s_dc != level) {
        io->gpio_write(LCD_DC, level);
        s_dc = level;
    }
}

static void cmd(uint8_t c)
{
    settle(); /* a queued write goes out with D/C as it is */
    dc(0);
    (void)io->spi_xfer(LCD_BUS, LCD_CS, &c, NULL, 1);
}

/*
 * How much the port will take in one transfer, found by asking.  See the note
 * in ili9341.c: the limit is not published, so this starts optimistic and
 * halves on the first refusal, and the number matters because a transfer costs
 * about seventy microseconds of setup whatever its size.
 */
static size_t s_chunk = 4096;

static void data(const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    settle();
    dc(1);
    while (len > 0) {
        const size_t chunk = (len > s_chunk) ? s_chunk : len;
        const ag_err_t err = io->spi_xfer(LCD_BUS, LCD_CS, p, NULL, chunk);
        if (err == -AG_EINVAL && s_chunk > 64u) {
            /* Too large for this port; halve and try the same bytes again. */
            s_chunk /= 2u;
            continue;
        }
        if (err != AG_OK) {
            return;
        }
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
 * The last window set, and where writing has got to inside it.  Same idea as
 * the ILI9341 driver: the controller wraps to the next row by itself, so a
 * rectangle continuing exactly where the last one stopped needs no new window,
 * and a frame arriving as bands then costs one window instead of eighteen.
 */
static uint16_t s_win_x0, s_win_x1, s_win_y1;
static uint16_t s_win_next; /* the row the controller will write next */
static bool     s_win_live;

static void window_forget(void) { s_win_live = false; }

/*
 * Which way the controller counts.  As the picture lies, along its rows; or
 * with MV turned off, down its columns, each to the right of the last - the
 * way this glass is refreshed, being a portrait panel on its side.  The two
 * address the same pixels: only the order they arrive in differs.
 */
static bool s_strips; /* a program asked for it (AG_IOC_DISPLAY_SCAN) */
static bool s_down;   /* the controller counts down columns now */

static void order(bool down)
{
    if (s_down != down) {
        const uint8_t m = down ? (uint8_t)(LCD_MADCTL & ~0x20) : (uint8_t)LCD_MADCTL;
        cmd_data(0x36, &m, 1);
        s_down = down;
    }
}

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    order(false);
    const uint16_t cx0 = (uint16_t)(x0 + LCD_X_OFF);
    const uint16_t cx1 = (uint16_t)(x1 + LCD_X_OFF);
    const uint16_t cy0 = (uint16_t)(y0 + LCD_Y_OFF);
    const uint16_t cy1 = (uint16_t)(y1 + LCD_Y_OFF);
    const uint8_t  ca[4] = {(uint8_t)(cx0 >> 8), (uint8_t)cx0,
                            (uint8_t)(cx1 >> 8), (uint8_t)cx1};
    const uint8_t  pa[4] = {(uint8_t)(cy0 >> 8), (uint8_t)cy0,
                            (uint8_t)(cy1 >> 8), (uint8_t)cy1};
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
    if (s_win_live && !s_down && x0 == s_win_x0 && x1 == s_win_x1 && y0 == s_win_next &&
        y1 <= s_win_y1) {
        return;
    }
    /*
     * Open down to the bottom of the glass, not to the end of this rectangle:
     * a picture that arrives as bands then continues in the same window.
     * Closed at y1 it never could - each band filled its window, and the next
     * one paid five short transfers for a new one.
     */
    (void)y1;
    window(x0, y0, x1, LCD_H - 1);
}

/*
 * The same for columns x0.. of rows y0..y1, open to the right edge.  The
 * s_win_ numbers then mean the other axis: x0/x1 the rows, next/y1 the columns.
 */
static void window_down(uint16_t x0, uint16_t y0, uint16_t y1)
{
    if (s_win_live && s_down && y0 == s_win_x0 && y1 == s_win_x1 && x0 == s_win_next) {
        return;
    }
    order(true);
    const uint16_t a = (uint16_t)(y0 + LCD_Y_OFF), b = (uint16_t)(y1 + LCD_Y_OFF);
    const uint16_t c = (uint16_t)(x0 + LCD_X_OFF), d = (uint16_t)(LCD_W - 1 + LCD_X_OFF);
    const uint8_t  ca[4] = {(uint8_t)(a >> 8), (uint8_t)a, (uint8_t)(b >> 8), (uint8_t)b};
    const uint8_t  pa[4] = {(uint8_t)(c >> 8), (uint8_t)c, (uint8_t)(d >> 8), (uint8_t)d};
    cmd_data(0x2a, ca, sizeof(ca));
    cmd_data(0x2b, pa, sizeof(pa));
    cmd(0x2c);
    s_win_x0 = y0;
    s_win_x1 = y1;
    s_win_y1 = LCD_W - 1;
    s_win_next = x0;
    s_win_live = true;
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

/* ---- where the panel is ------------------------------------------------- */

#if defined(LCD_SCAN_S3)
/*
 * GSCAN (0x45), by hand.  The panel answers on the line it is written by, and
 * the port's SPI has no half-duplex read, so for some ninety microseconds the
 * three pins are plain GPIO: the command, the data line let go, sixteen bits
 * back after one empty clock.  Then the pins are the SPI's again, registers
 * put back as they were.  Nothing of the ABI does this; the addresses are the
 * ESP32-S3's, and so is this block.
 *
 * The answer is the line at the time of the LAST question, not of this one:
 * whoever wants to know now asks twice.  It is 0 for the fifteen lines or so between two
 * refreshes.  Measured on the S3-CAM, 31 Dec 2026: 16.8 ms a refresh -
 * 59.5 Hz, where FRCTRL2 0x0f promises 60.
 */
#define SCAN_LINES (320 + 24) /* the glass, and the porches of PORCTRL */
#define REG(a)     (*(volatile uint32_t *)(uintptr_t)(a))
#define G_SET      REG(0x60004008u)
#define G_CLR      REG(0x6000400Cu)
#define G_EN       REG(0x60004020u)
#define G_ENSET    REG(0x60004024u)
#define G_ENCLR    REG(0x60004028u)
#define G_IN       REG(0x6000403Cu)
#define G_SEL(n)   REG(0x60004554u + 4u * (n))
#define G_MUX(n)   REG(0x60009004u + 4u * (n))
#define BIT_CS     (1u << LCD_CS)
#define BIT_SCK    (1u << LCD_SCK)
#define BIT_SDA    (1u << LCD_SDA)

static void beat(int n)
{
    for (volatile int i = 0; i < n; i++) {
    }
}

static uint16_t scan_line(void)
{
    static const uint8_t pin[3] = {LCD_CS, LCD_SDA, LCD_SCK};
    const uint8_t        c = 0x45;
    uint32_t             mux[3], sel[3], v = 0;

    settle();
    dc(0);
    const uint32_t en = G_EN;
    G_SET = BIT_CS;
    G_CLR = BIT_SCK | BIT_SDA;
    G_ENSET = BIT_CS | BIT_SCK | BIT_SDA;
    for (int i = 0; i < 3; i++) {
        mux[i] = G_MUX(pin[i]);
        sel[i] = G_SEL(pin[i]);
        G_SEL(pin[i]) = 256u | 1u << 10; /* the GPIO register, enabled by it */
        G_MUX(pin[i]) = (mux[i] & ~(7u << 12)) | 1u << 12 | 1u << 9;
    }
    beat(4);
    G_CLR = BIT_CS;
    beat(4);
    for (int i = 7; i >= 0; i--) {
        if ((c >> i) & 1) {
            G_SET = BIT_SDA;
        } else {
            G_CLR = BIT_SDA;
        }
        beat(2);
        G_SET = BIT_SCK;
        beat(2);
        if (i == 0) {
            G_ENCLR = BIT_SDA; /* its turn */
        }
        G_CLR = BIT_SCK;
    }
    dc(1);
    for (int i = 0; i < 17; i++) {
        beat(3);
        G_SET = BIT_SCK;
        beat(1);
        v = v << 1 | ((G_IN >> LCD_SDA) & 1u);
        beat(2);
        G_CLR = BIT_SCK;
    }
    beat(3);
    G_SET = BIT_CS;
    for (int i = 0; i < 3; i++) {
        G_MUX(pin[i]) = mux[i];
        G_SEL(pin[i]) = sel[i];
    }
    if (!(en & BIT_CS)) {
        G_ENCLR = BIT_CS;
    }
    if (!(en & BIT_SCK)) {
        G_ENCLR = BIT_SCK;
    }
    if (en & BIT_SDA) {
        G_ENSET = BIT_SDA;
    }
    window_forget(); /* a command ends the write that was going on */
    v &= 0xffffu;
    return (uint16_t)(v < SCAN_LINES ? v : 0u);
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
     * sends, but sending a whole row here would blank the rest of the line the
     * caret is standing on.  The character underneath comes with the call, so
     * the caret can invert it instead of covering it.
     */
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
 * A surface the kernel owns, put on glass that is a different size (ABI 0.30).
 *
 * The default here is 160x86 - half of 320x172 - because 110 KB of framebuffer
 * out of this chip's 240 is more than the radio can spare.  At that size the
 * scale is exactly two and the picture covers the glass edge to edge with no
 * margin at all.  The arithmetic below is the ILI9341 driver's and handles any
 * other size the board is configured for, at the largest exact ratio that fits.
 */
static uint16_t s_surf_w, s_surf_h;

/*
 * The picture's size on the glass, as a ratio rather than a whole number: at a
 * whole number a 160x144 source on a 320x172 panel would only fit at 1:1, a
 * small picture in the middle of a screen it nearly fills.  The ratio that fits
 * is chosen per axis by cross-multiplying, and the same one is used for both so
 * a circle stays a circle.  Nearest neighbour at an exact ratio: no pixel is
 * averaged with its neighbours, so nothing is blurred.
 */
static uint32_t s_num = 1, s_den = 1; /* the scale, num/den */
static uint16_t s_out_w, s_out_h;     /* the picture on the glass */
static uint16_t s_off_x, s_off_y;     /* where it starts */

/*
 * Which source column each output column comes from.  Worked out once per
 * surface rather than per pixel: a divide per entry against a divide per pixel.
 */
static uint16_t s_colmap[LCD_W];

static void clear_panel(void)
{
    for (size_t i = 0; i < sizeof(s_row) / sizeof(s_row[0]); i++) {
        s_row[i] = 0;
    }
    window(0, 0, LCD_W - 1, LCD_H - 1);
    /*
     * The buffer is eight rows tall and the panel is 172, which is not a
     * multiple of eight: the last band would run four rows past the bottom of
     * the window and the controller would wrap them onto the top.  So the
     * whole bands go first and the remainder goes as its own short transfer.
     */
    for (uint16_t band = 0; band < LCD_H / CELL_H; band++) {
        data(s_row, sizeof(s_row));
    }
    if ((LCD_H % CELL_H) != 0) {
        data(s_row, (size_t)(LCD_H % CELL_H) * LCD_W * sizeof(uint16_t));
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
     * deadlocks the board.
     */
    clear_panel();
}

/* Kept between calls: the band the last call left on the wire is not the one
 * to fill now. */
static unsigned s_half;

static void send_band(const uint16_t *band, size_t len)
{
    settle(); /* the other band is ours again */
    if (s_wstart(LCD_BUS, LCD_CS, band, len) == AG_OK) {
        s_band_out = true;
    } else {
        data(band, len);
    }
    s_half ^= 1u;
}

static void lcd_blit_rect(ag_handle_t h, const ag_blit_t *b)
{
    (void)h;
    if (!s_up || b == NULL || b->px == NULL || b->w == 0 || b->h == 0) {
        return;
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
     * meet exactly: the end of one is the start of the next, so a frame
     * arriving as a run of bands covers every row once and none twice.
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

    /* Along the scan: columns one after another, bytes swapped. */
    if (s_strips && s_band != NULL && s_num == s_den && ox0 == x &&
        oy0 == y && ow == w && oy1 - oy0 == hgt && (hgt & 1u) == 0u &&
        (b->stride & 1u) == 0u) {
        const uint16_t per = (uint16_t)(s_band_px / hgt);
        const size_t   step = b->stride / 2u;
        window_down((uint16_t)(s_off_x + ox0), (uint16_t)(s_off_y + oy0),
                    (uint16_t)(s_off_y + oy1 - 1));
        dc(1);
        for (uint16_t i = 0; i < ow;) {
            const uint16_t  n = (uint16_t)((ow - i < per) ? ow - i : per);
            uint16_t *const band = s_band + s_half * s_band_px;
            uint32_t       *out = (uint32_t *)(void *)band;
            for (uint16_t c = 0; c < n; c++) {
                const uint16_t *in = (const uint16_t *)b->px + i + c;
                for (uint16_t r = 0; r < hgt; r = (uint16_t)(r + 2u)) {
                    const uint32_t v = in[0] | (uint32_t)in[step] << 16;
                    in += 2u * step;
                    *out++ = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
                }
            }
            send_band(band, (size_t)n * hgt * sizeof(uint16_t));
            window_advance(n);
            i = (uint16_t)(i + n);
        }
        return;
    }

    window_for((uint16_t)(s_off_x + ox0), (uint16_t)(s_off_y + oy0),
               (uint16_t)(s_off_x + ox1 - 1), (uint16_t)(s_off_y + oy1 - 1));

    /*
     * 1:1 from word-aligned rows: the bytes swapped two pixels at a time into
     * one band of s_band while the other is on the wire.  Returns with the
     * last band still going; whoever touches the bus next settles.
     */
    if (s_band != NULL && s_num == s_den && ox0 == x && (ow & 1u) == 0u &&
        ((uintptr_t)b->px & 3u) == 0u && (b->stride & 3u) == 0u) {
        const uint16_t per = (uint16_t)(BAND_PX / ow);
        dc(1);
        for (uint16_t j = oy0; j < oy1;) {
            const uint16_t n = (uint16_t)((oy1 - j < per) ? oy1 - j : per);
            uint16_t *const band = s_band + s_half * s_band_px;
            uint32_t *out = (uint32_t *)(void *)band;
            for (uint16_t r = 0; r < n; r++) {
                const uint32_t *in = (const uint32_t *)(const void *)(
                    (const uint8_t *)b->px + (size_t)(j + r - y) * b->stride);
                for (uint16_t i = 0; i < ow / 2u; i++) {
                    const uint32_t v = in[i];
                    *out++ = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
                }
            }
            send_band(band, (size_t)n * ow * sizeof(uint16_t));
            window_advance(n);
            j = (uint16_t)(j + n);
        }
        return;
    }

    /* Output rows that fit the row buffer at this width; never zero. */
    uint16_t cap = (uint16_t)((sizeof(s_row) / sizeof(s_row[0])) / ow);
    if (cap == 0) {
        cap = 1;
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
            data(s_row, (size_t)held * ow * sizeof(uint16_t));
            window_advance(held);
            held = 0;
        }
        uint16_t *out = &s_row[(size_t)held * ow];
        for (uint16_t i = 0; i < ow; i++) {
            out[i] = swap16(in[s_colmap[ox0 + i] - x]);
        }
        held++;
    }

    if (held != 0) {
        data(s_row, (size_t)held * ow * sizeof(uint16_t));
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
 * The backlight here is a transistor on a plain output, not a PWM channel, so
 * any percentage above zero is "on".  The controller is put to sleep as well as
 * darkened: that is the larger half of the saving, because a panel left
 * scanning keeps its charge pumps and its oscillator running for a picture
 * nobody can see.  Waking it costs the datasheet's 120 ms and a cleared screen.
 */
static ag_err_t lcd_ioctl(ag_device_t *dev, uint32_t code, void *arg,
                          size_t arglen)
{
    (void)dev;

#if defined(LCD_SCAN_S3)
    if (code == AG_IOC_DISPLAY_SCAN) {
        ag_scan_t *const s = (ag_scan_t *)arg;
        if (s == NULL || arglen < sizeof(*s)) {
            return -AG_EINVAL;
        }
        if (!s_up || s_band == NULL) {
            return -AG_ENODEV;
        }
        const bool strips = (s->flags & AG_SCAN_STRIPS) != 0u;
        if (strips != s_strips) {
            /* fewer and longer writes: each costs some tens of us beside its bytes */
            (void)bands(strips ? STRIP_PX : BAND_PX);
            /*
             * And a refresh a little longer: a whole glass at 80 MHz takes
             * 16.4 ms with its overheads and up to 17.4 with the drawing, and
             * the panel's own is 16.8.  0x10 is 17.4 (57.5 Hz) - every picture
             * in time rather than most of them; 0x0f again afterwards.
             */
            const uint8_t rate = strips ? 0x10 : 0x0f;
            cmd_data(0xc6, &rate, 1);
            s_strips = strips;
        }
        (void)scan_line(); /* the answer is the line of the question before */
        s->line = scan_line();
        s->lines = SCAN_LINES;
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
        LCD_BL_SET(LCD_BL_OFF);
        cmd(0x28); /* display off */
        cmd(0x10); /* sleep in    */
        return AG_OK;
    }

    cmd(0x11); /* sleep out */
    ag_api()->time->delay_ms(120);
    clear_panel();
    cmd(0x29); /* display on */
    LCD_BL_SET(LCD_BL_ON);
    return AG_OK;
}

static const ag_dev_ops_t k_dev_ops = {
    .ioctl = lcd_ioctl,
};

/* ---- bring-up ---------------------------------------------------------- */

static bool panel_init(void)
{
    /*
     * The ST7789's own defaults are usable and most of this is the datasheet's
     * recommended set rather than anything discovered here.  The three lines
     * that are not optional are marked.
     */
#if !defined(ST7735_BOARD_DONGLE)
    static const uint8_t porctrl[] = {0x0c, 0x0c, 0x00, 0x33, 0x33};
    static const uint8_t gctrl[]   = {0x35};
    static const uint8_t vcoms[]   = {0x19};
    static const uint8_t lcmctrl[] = {0x2c};
    static const uint8_t vdvvrhen[] = {0x01};
    static const uint8_t vrhs[]    = {0x12};
    static const uint8_t vdvs[]    = {0x20};
    static const uint8_t frctrl2[] = {0x0f};
    static const uint8_t pwctrl1[] = {0xa4, 0xa1};
    static const uint8_t pvgamctrl[] = {0xd0, 0x04, 0x0d, 0x11, 0x13, 0x2b,
                                        0x3f, 0x54, 0x4c, 0x18, 0x0d, 0x0b,
                                        0x1f, 0x23};
    static const uint8_t nvgamctrl[] = {0xd0, 0x04, 0x0c, 0x11, 0x13, 0x2c,
                                        0x3f, 0x44, 0x51, 0x2f, 0x1f, 0x1f,
                                        0x20, 0x23};
#endif /* !ST7735_BOARD_DONGLE */
    static const uint8_t madctl[]  = {LCD_MADCTL};
#if defined(ST7735_BOARD_DONGLE)
    static const uint8_t pixfmt[]  = {0x05}; /* ST7735: 0x05 is 16 bits, not 0x55 */
#else
    static const uint8_t pixfmt[]  = {0x55}; /* 16 bits, and this one matters */
#endif
#if defined(ST7735_BOARD_DONGLE)
    /*
     * The ST7735R power/frame-rate/gamma set, copied byte for byte from the
     * firmware already proven on this board (DeepSeek esp32-kvm display.c).  The
     * generic "green tab" defaults showed as noise there; these are the ones
     * that came up clean, so they are not to be "simplified".
     */
    static const uint8_t frmctr12[] = {0x01, 0x2c, 0x2d};             /* B1 and B2 */
    static const uint8_t frmctr3[]  = {0x01, 0x2c, 0x2d, 0x01, 0x2c, 0x2d};
    static const uint8_t invctr[]   = {0x07};
    static const uint8_t pwctr1[]   = {0xa2, 0x02, 0x84};
    static const uint8_t pwctr2[]   = {0xc5};
    static const uint8_t pwctr3[]   = {0x0a, 0x00};
    static const uint8_t pwctr4[]   = {0x8a, 0x2a};
    static const uint8_t pwctr5[]   = {0x8a, 0xee};
    static const uint8_t vmctr1[]   = {0x0e};
    static const uint8_t caset_i[]  = {0x00, 0x02, 0x00, 0x81};
    static const uint8_t raset_i[]  = {0x00, 0x01, 0x00, 0xa0};
    static const uint8_t madctl0[]  = {0xc8}; /* first pass: MY|MX|BGR */
    static const uint8_t gmp[] = {0x02, 0x1c, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2d,
                                  0x29, 0x25, 0x2b, 0x39, 0x00, 0x01, 0x03, 0x10};
    static const uint8_t gmn[] = {0x03, 0x1d, 0x07, 0x06, 0x2e, 0x2c, 0x29, 0x2d,
                                  0x2e, 0x2e, 0x37, 0x3f, 0x00, 0x00, 0x02, 0x10};
#endif

    if (io->gpio_config(LCD_DC, AG_GPIO_OUT) != AG_OK) {
        return false;
    }
#if LCD_BL >= 0
    if (io->gpio_config(LCD_BL, AG_GPIO_OUT) != AG_OK) {
        return false;
    }
#endif
#if LCD_RST >= 0
    if (io->gpio_config(LCD_RST, AG_GPIO_OUT) != AG_OK) {
        return false;
    }
#endif

    /* Dark until there is something of ours to show. */
    LCD_BL_SET(LCD_BL_OFF);

    /*
     * A real reset line, which the ILI9341 board did not have.  Worth using:
     * the panel comes out of it in a known state whatever the last firmware
     * left in its registers, and this board ships with a factory demo that
     * leaves plenty.
     *
     * Only where the board has one.  The ESP32-S3-Touch-LCD-2 does not: both
     * vendor ports pass -1 for the reset pin, so the panel's only reset is the
     * software one two lines down (0x01), which clears the controller's
     * registers whatever they were and is what the vendor's own bring-up does
     * with reset_gpio_num = -1.
     */
#if LCD_RST >= 0
    io->gpio_write(LCD_RST, 1);
    ag_api()->time->delay_ms(10);
    io->gpio_write(LCD_RST, 0);
    ag_api()->time->delay_ms(10);
    io->gpio_write(LCD_RST, 1);
    ag_api()->time->delay_ms(120);
#endif

    cmd(0x01); /* software reset as well, for the registers RST does not clear */
    ag_api()->time->delay_ms(150);

    cmd(0x11); /* sleep out - nothing below this takes effect without it */
    ag_api()->time->delay_ms(120);

#if defined(ST7735_BOARD_DONGLE)
    /*
     * The ST7735R bring-up, in the exact order the proven firmware uses: frame
     * rate, then the power and VCOM registers (these are what a black panel with
     * a lit backlight is missing - the charge pumps stay off on the controller's
     * defaults), then a first MADCTL/COLMOD pass, the window, INVON, the final
     * rotation MADCTL, and the gamma tables.  Do not reorder or drop these.
     */
    cmd_data(0xb1, frmctr12, sizeof(frmctr12));
    cmd_data(0xb2, frmctr12, sizeof(frmctr12));
    cmd_data(0xb3, frmctr3, sizeof(frmctr3));
    cmd_data(0xb4, invctr, sizeof(invctr));
    cmd_data(0xc0, pwctr1, sizeof(pwctr1));
    cmd_data(0xc1, pwctr2, sizeof(pwctr2));
    cmd_data(0xc2, pwctr3, sizeof(pwctr3));
    cmd_data(0xc3, pwctr4, sizeof(pwctr4));
    cmd_data(0xc4, pwctr5, sizeof(pwctr5));
    cmd_data(0xc5, vmctr1, sizeof(vmctr1));
    cmd(0x20); /* INVOFF - the proven sequence turns it off here, on below */
    cmd_data(0x36, madctl0, sizeof(madctl0)); /* first pass: MY|MX|BGR */
    cmd_data(0x3a, pixfmt, sizeof(pixfmt));   /* COLMOD 0x05 */
    cmd_data(0x2a, caset_i, sizeof(caset_i));
    cmd_data(0x2b, raset_i, sizeof(raset_i));
    cmd(0x21); /* INVON - this panel is inverted */
    cmd_data(0x36, madctl, sizeof(madctl));   /* final rotation: 0x68 */
    cmd_data(0xe0, gmp, sizeof(gmp));
    cmd_data(0xe1, gmn, sizeof(gmn));
    cmd(0x13); /* NORON */
    ag_api()->time->delay_ms(10);
    cmd(0x29); /* display on */
    ag_api()->time->delay_ms(100);
#else
    cmd_data(0x36, madctl, sizeof(madctl));
    cmd_data(0x3a, pixfmt, sizeof(pixfmt));

    cmd_data(0xb2, porctrl, sizeof(porctrl));
    cmd_data(0xb7, gctrl, sizeof(gctrl));
    cmd_data(0xbb, vcoms, sizeof(vcoms));
    cmd_data(0xc0, lcmctrl, sizeof(lcmctrl));
    cmd_data(0xc2, vdvvrhen, sizeof(vdvvrhen));
    cmd_data(0xc3, vrhs, sizeof(vrhs));
    cmd_data(0xc4, vdvs, sizeof(vdvs));
    cmd_data(0xc6, frctrl2, sizeof(frctrl2));
    cmd_data(0xd0, pwctrl1, sizeof(pwctrl1));
    cmd_data(0xe0, pvgamctrl, sizeof(pvgamctrl));
    cmd_data(0xe1, nvgamctrl, sizeof(nvgamctrl));

    /*
     * Inversion on, and it is not a preference.  This is a normally-black IPS
     * panel wired the way every 172x320 module of this size is: without INVON
     * every colour comes out as its complement - white text on a white screen,
     * which reads as a backlight that came on over nothing.
     */
    cmd(0x21);
    cmd(0x13); /* normal display mode (no partial, no idle) */

    cmd(0x29); /* display on */
    ag_api()->time->delay_ms(20);
#endif

    /*
     * Black, everywhere, before the backlight comes on: whatever the panel was
     * showing is not ours and must not be handed to the user as if it were.
     * On this board that is exactly the case - what is in the controller's
     * memory at this moment is the factory demo, or the noise it powered up
     * with.
     */
    clear_panel();

    LCD_BL_SET(LCD_BL_ON);
    return true;
}

ag_err_t ag_driver_init(void)
{
    io = ag_api()->io;
    if (io == NULL || !AG_HAS(io, spi_xfer)) {
        return -AG_ENOTSUP;
    }

#ifdef LCD_KHZ
    if (AG_HAS(io, spi_config)) {
        ag_printf(LCD_NAME ": spi_config %d kHz: %d\n", LCD_KHZ,
                  (int)io->spi_config(LCD_BUS, LCD_CS, LCD_KHZ));
    }
#endif
    if (!panel_init()) {
        /* The usual cause is a pin somebody else holds; say which. */
        return -AG_EBUSY;
    }
    s_up = true;
    s_wstart = AG_GET(io, spi_write_start);
    s_wwait = AG_GET(io, spi_write_wait);
    if (s_wstart != NULL && s_wwait != NULL) {
        (void)bands(BAND_PX);
    }

    const ag_dev_add_t desc = {
        .name = "lcd0",
        .driver = LCD_NAME,
        .cls = AG_DEV_DISPLAY,
        .ops = &k_dev_ops,
        .class_ops = &k_display_ops,
        .priv = NULL,
    };
    const ag_err_t err = ag_dev_add(&desc);
    if (err != AG_OK) {
        LCD_BL_SET(LCD_BL_OFF);
        s_up = false;
        return err;
    }

    ag_printf(LCD_NAME ": %dx%d, %dx%d cells, backlight %d\n", LCD_W, LCD_H,
              COLS, ROWS, LCD_BL);
    return AG_OK;
}
