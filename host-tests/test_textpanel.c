/*
 * The console on a panel without a framebuffer (dev/textpanel.c, #included):
 * what lock is in whose hand while the driver draws.  The registry's stopped
 * every sound on the board for the thirty milliseconds a screen of text takes
 * (29 Dec 2026), and nothing but a test can see that it does not come back.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"
#include "dev/textpanel.c"

int ag_test_checks;
int ag_test_failures;

static int s_reg, s_blit, s_rows, s_wrong, s_order, s_taken;
void ag_dev_lock_hold(void) { s_reg++; }
void ag_dev_lock_release(void) { s_reg--; }
void ag_dev_blit_hold(void) { s_order += s_reg != 0; s_blit++; }
void ag_dev_blit_release(void) { s_blit--; }
void ag_dev_note_call(const char *d, const char *o) { (void)d; (void)o; }
void ag_dev_note_done(void) { }

static void drew(void) { s_rows++; s_wrong += s_reg != 0 || s_blit != 1; }
static ag_err_t info(ag_handle_t h, uint16_t *c, uint16_t *r) { (void)h; *c = 40; *r = 30; return AG_OK; }
static void row(ag_handle_t h, uint16_t y, const ag_textcell_t *c, uint16_t n) { (void)h; (void)y; (void)c; (void)n; drew(); }
static void caret(ag_handle_t h, uint16_t x, uint16_t y, ag_textcell_t c, bool lit) { (void)h; (void)x; (void)y; (void)c; (void)lit; drew(); s_rows--; }
static const ag_display_ops_t k_near = { .size = sizeof(ag_display_ops_t), .text_info = info, .text_row = row, .text_cursor = caret };
static ag_device_t s_dev[2]; /* the panel here, and a neighbour's */

ag_err_t ag_dev_info(uint32_t i, ag_dev_class_t c, ag_devinfo_t *out)
{
    if (c != AG_DEV_DISPLAY || i > 1) { return -AG_ENOENT; }
    AG_CHECK(s_reg == 1); /* looked for under the registry's lock */
    memset(out, 0, sizeof *out);
    strcpy(out->name, i ? "far" : "lcd0");
    return AG_OK;
}
ag_device_t *ag_dev_find(const char *n) { return &s_dev[n[0] == 'f']; }
bool ag_display_acquired(void) { return s_taken; }
static bool s_over; /* the last picture is to stay */
bool ag_display_held_over(const ag_screen_t *screen) { (void)screen; return s_over; }
bool ag_display_size(uint16_t *w, uint16_t *h) { *w = 320; *h = 240; return true; }
const ag_screen_t *ag_console_screen_ro(void) { return NULL; }
ag_screen_t *ag_console_screen(void) { return NULL; }
bool ag_console_inject_event(const ag_event_t *e) { (void)e; return true; }
void ag_input_to_pixels(ag_event_t *e) { (void)e; }
int64_t ag_port_us(void) { return 0; }
void *ag_port_alloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
void ag_port_free(void *p) { free(p); }
void ag_log(ag_log_level_t l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }

int main(void)
{
    ag_screen_t  s;
    const size_t need = ag_screen_memsize(40, 25);
    void        *mem = malloc(need);
    AG_CHECK_INT(ag_screen_init(&s, mem, need, 40, 25), AG_OK);
    s_dev[0].class_ops = &k_near; strcpy(s_dev[0].driver, "spi");
    s_dev[1].class_ops = &k_near; strcpy(s_dev[1].driver, "node");
    ag_textpanel_render(&s);
    AG_CHECK_INT(s_rows, 30);  /* the console's 25 and the glass below them, once, not on the neighbour's */
    AG_CHECK_INT(s_wrong, 0);  /* none of them with the registry in hand */
    ag_screen_clear_dirty(&s);
    s_rows = 0;
    ag_textpanel_render(&s);
    AG_CHECK_INT(s_rows, 0);
    /* one program gives way to another: nothing is painted over the picture,
     * and afterwards the whole of the text is owed, dirty or not */
    s_over = true;
    ag_screen_mark_all_dirty(&s);
    ag_textpanel_render(&s);
    AG_CHECK_INT(s_rows, 0);
    ag_screen_clear_dirty(&s);
    s_over = false;
    ag_textpanel_render(&s);
    AG_CHECK_INT(s_rows, 30);
    s_rows = 0;
    s_taken = 1; ag_textpanel_render(&s); s_taken = 0; /* a program had the glass */
    ag_textpanel_render(&s);
    AG_CHECK_INT(s_rows, 30);
    AG_CHECK_INT(s_wrong, 0);
    AG_CHECK_INT(s_order, 0);  /* the blit lock is never taken inside the registry's */
    AG_CHECK_INT(s_reg | s_blit, 0);
    printf("textpanel: %d checks, %d failed\n", ag_test_checks, ag_test_failures);
    free(mem);
    return ag_test_failures != 0;
}
