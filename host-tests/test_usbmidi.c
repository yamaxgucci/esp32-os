/*
 * ArgonOS - a USB MIDI keyboard's life in the port (usbmidi_hw.c, the shipped
 * file), on a host library that follows a script: plugged in, playing, a
 * transfer that fails, pulled out in the middle, the host switched off, no
 * memory at every point there is.  After each, nothing may be left behind.
 *
 * What it cannot say is how a real bus behaves; that takes a keyboard.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#define CONFIG_ARGON_USB_HOST 1

#include <argon/port/midi.h>

/* The task is made to run by the test, on the test's own stack. */
static void (*s_task_fn)(void *);
static bool make_task(void (*fn)(void *));
#define ag_port_task_create(fn, name, stack, arg, prio, core, caps, out) make_task(fn)

#include "../components/argon_port/idf/src/usbmidi_hw.c"

#include "test.h"

int ag_test_failures;
int ag_test_checks;

/* ---- the bus ------------------------------------------------------------- */

struct fake_dev {
    const uint8_t *cfg;
    bool           plugged;
    int            opened;
    uint32_t       claimed; /* by interface */
};
struct fake_client { usb_host_client_event_cb_t cb; };

static const uint8_t k_piano[] = {
    9, 2, 64, 0, 2, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 3, 1, 1, 0,  7, 5, 0x81, 3, 8, 0, 10,
    9, 4, 1, 0, 1, 1, 3, 0, 0,  7, 5, 0x82, 2, 64, 0, 0,  7, 5, 0x02, 2, 64, 0, 0,
    9, 4, 2, 0, 1, 1, 3, 0, 0,  7, 5, 0x83, 2, 64, 0, 0,
};
static const uint8_t k_mouse[] = { 9, 2, 25, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, 3, 1, 2, 0, 7, 5, 0x81, 3, 8, 0, 10 };

static struct fake_dev    s_devs[4]; /* by address; 0 is none */
static struct fake_client s_own, s_main;
static int                s_clients, s_xfers;
static usb_transfer_t    *s_air[8];
static int                s_fail; /* the n-th thing asked for is refused */

static bool refused(void) { return s_fail > 0 && --s_fail == 0; }

static bool make_task(void (*fn)(void *))
{
    if (refused()) { return false; }
    s_task_fn = fn;
    return true;
}
void vTaskDelay(uint32_t t) { (void)t; }

esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out)
{
    if (refused()) { return ESP_FAIL; }
    s_own.cb = c->async.client_event_callback;
    s_clients++;
    *out = &s_own;
    return ESP_OK;
}
esp_err_t usb_host_client_deregister(usb_host_client_handle_t c) { (void)c; s_clients--; return ESP_OK; }
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out)
{
    (void)c;
    if (!s_devs[addr].plugged || refused()) { return ESP_FAIL; }
    s_devs[addr].opened++;
    *out = &s_devs[addr];
    return ESP_OK;
}
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d)
{
    (void)c;
    AG_CHECK(d->claimed == 0u || d->opened > 1);
    d->opened--;
    return ESP_OK;
}
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *o)
{
    static const usb_str_desc_t n = { 10, 3, { 'K', 'e', 0x416, 's' } };
    (void)d;
    if (refused()) { return ESP_FAIL; }
    o->str_desc_product = &n;
    return ESP_OK;
}
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **o)
{
    static const usb_device_desc_t k = { 0x1234, 0x5678 };
    (void)d;
    *o = &k;
    return ESP_OK;
}
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **o)
{
    *o = (const usb_config_desc_t *)(const void *)d->cfg;
    return ESP_OK;
}
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t itf, uint8_t alt)
{
    (void)c;
    AG_CHECK(alt == 0u && !(d->claimed >> itf & 1u));
    if (refused()) { return ESP_FAIL; }
    d->claimed |= 1u << itf;
    return ESP_OK;
}
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t itf)
{
    (void)c;
    AG_CHECK(d->claimed >> itf & 1u);
    d->claimed &= ~(1u << itf);
    return ESP_OK;
}
esp_err_t usb_host_transfer_alloc(size_t n, int iso, usb_transfer_t **out)
{
    (void)iso;
    if (refused()) { return ESP_FAIL; }
    *out = calloc(1, sizeof(usb_transfer_t));
    (*out)->data_buffer = malloc(n);
    s_xfers++;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t *t)
{
    if (t == NULL) { return ESP_OK; }
    for (int i = 0; i < 8; i++) { AG_CHECK(s_air[i] != t); }
    free(t->data_buffer);
    free(t);
    s_xfers--;
    return ESP_OK;
}
esp_err_t usb_host_transfer_submit(usb_transfer_t *t)
{
    if (!t->device_handle->plugged || refused()) { return ESP_FAIL; }
    for (int i = 0; i < 8; i++) {
        if (s_air[i] == NULL) { s_air[i] = t; return ESP_OK; }
    }
    return ESP_FAIL;
}
static void back(uint8_t ep, const struct fake_dev *d, usb_transfer_status_t st, const uint8_t *data, int n)
{
    for (int i = 0; i < 8; i++) {
        usb_transfer_t *t = s_air[i];
        if (t != NULL && t->bEndpointAddress == ep && t->device_handle == d) {
            s_air[i] = NULL;
            t->status = st;
            t->actual_num_bytes = n;
            if (n > 0) { memcpy(t->data_buffer, data, (size_t)n); }
            t->callback(t);
            return;
        }
    }
}
/* As the library: what is flushed comes back at the next event round. */
static struct { struct fake_dev *d; uint8_t ep; } s_flushed[4];
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep) { (void)d; (void)ep; return ESP_OK; }
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep) { (void)d; (void)ep; return ESP_OK; }
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep)
{
    bool any_there = false;
    for (int i = 0; i < 8; i++) {
        any_there = any_there || (s_air[i] != NULL && s_air[i]->device_handle == d && s_air[i]->bEndpointAddress == ep);
    }
    for (int i = 0; i < 4 && any_there; i++) {
        if (s_flushed[i].d == NULL) { s_flushed[i].d = d; s_flushed[i].ep = ep; return ESP_OK; }
    }
    return ESP_OK;
}

static void unplug(uint8_t a)
{
    s_devs[a].plugged = false;
    if (s_devs[a].opened > 0 && s_own.cb != NULL) {
        const usb_host_client_event_msg_t m = { .event = USB_HOST_CLIENT_EVENT_DEV_GONE, .dev_gone = { .dev_hdl = &s_devs[a] } };
        s_own.cb(&m, NULL);
    }
}

/* What the kernel has for it: n packets, taken as the port asks. */
static int s_mine, s_took, s_asked_lost;
static uint32_t more(uint32_t unit, uint8_t *data, uint32_t max)
{
    if (data == NULL) { s_asked_lost++; return 0; }
    uint32_t n = 0;
    AG_CHECK(max == 64u);
    for (; unit == 0u && s_mine > 0 && n + 4u <= max; s_mine--, n += 4u) { data[n] = 9; data[n + 1] = 0x90; data[n + 2] = 60; data[n + 3] = (uint8_t)s_mine; }
    s_took += (int)n;
    return n;
}

static const char *s_script;
static int         s_rounds;
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, uint32_t ticks)
{
    static const uint8_t on[4] = { 0x09, 0x90, 60, 100 }, on2[8] = { 0x19, 0x91, 61, 1, 0x08, 0x80, 60, 0 };
    (void)c;
    (void)ticks;
    if (++s_rounds > 2000) { AG_CHECK(!"it never ends"); exit(1); }
    for (int i = 0; i < 4; i++) {
        if (s_flushed[i].d != NULL) {
            struct fake_dev *d = s_flushed[i].d;
            s_flushed[i].d = NULL;
            back(s_flushed[i].ep, d, d->plugged ? USB_TRANSFER_STATUS_CANCELED : USB_TRANSFER_STATUS_NO_DEVICE, NULL, 0);
            return ESP_OK;
        }
    }
    switch (*s_script != '\0' ? *s_script++ : 'x') {
    case 'n': back(0x82, &s_devs[1], USB_TRANSFER_STATUS_COMPLETED, on, 4); break;
    case 'm': back(0x83, &s_devs[1], USB_TRANSFER_STATUS_COMPLETED, on2, 8); break;
    case 'z': back(0x82, &s_devs[1], USB_TRANSFER_STATUS_COMPLETED, NULL, 0); break;
    case 's': back(0x82, &s_devs[1], USB_TRANSFER_STATUS_STALL, NULL, 0); break;
    case 'w': s_mine += 1; ag_port_usbmidi_send(0); break;
    case 'W': s_mine += 40; ag_port_usbmidi_send(0); ag_port_usbmidi_send(0); break;
    case 'a': back(0x02, &s_devs[1], USB_TRANSFER_STATUS_COMPLETED, NULL, 0); break;
    case 'f': back(0x02, &s_devs[1], USB_TRANSFER_STATUS_STALL, NULL, 0); break;
    case '2': s_devs[2].plugged = true; ag_usbmidi_look(&s_main, 2); break; /* another */
    case '3': s_devs[3].plugged = true; ag_usbmidi_look(&s_main, 3); break; /* one too many */
    case 'r': unplug(1); s_devs[1].plugged = true; ag_usbmidi_look(&s_main, 1); break; /* out and in */
    case 'o': s_run = false; break; /* the host is going */
    case 'x': for (uint8_t a = 1; a < 4u; a++) { unplug(a); } break;
    default: break;
    }
    return ESP_OK;
}

/* ---- what the kernel hears ----------------------------------------------- */

static char s_heard[256];
static void heard(uint32_t unit, ag_port_midi_ev_t ev, const uint8_t *data, uint32_t len)
{
    char w[40];
    if (ev == AG_MIDI_ATTACH) {
        snprintf(w, sizeof(w), "+%u%.*s ", (unsigned)unit, (int)len, (const char *)data);
    } else {
        snprintf(w, sizeof(w), "%c%u%.0u ", ev == AG_MIDI_GONE ? '-' : ev == AG_MIDI_LOST ? '!' : 'd', (unsigned)unit, (unsigned)len);
        if (ev == AG_MIDI_DATA) { snprintf(w, sizeof(w), "d%u:%u ", (unsigned)unit, (unsigned)len); }
    }
    strncat(s_heard, w, sizeof(s_heard) - strlen(s_heard) - 1u);
}

static void clean(void)
{
    AG_CHECK(s_clients == 0 && s_xfers == 0 && !s_up);
    AG_CHECK(s_unit[0] == NULL && s_unit[1] == NULL);
    ag_port_usbmidi_send(0); /* to nobody */
    for (int i = 0; i < 4; i++) { AG_CHECK(s_devs[i].opened == 0 && s_devs[i].claimed == 0u); }
    for (int i = 0; i < 8; i++) { AG_CHECK(s_air[i] == NULL); }
}

static void play(const char *script, const char *want)
{
    s_script = script;
    s_heard[0] = '\0';
    s_rounds = 0;
    s_task_fn = NULL;
    memset(s_flushed, 0, sizeof(s_flushed));
    for (int i = 1; i < 4; i++) { s_devs[i] = (struct fake_dev){ .cfg = k_piano }; }
    s_devs[1].plugged = true;
    ag_usbmidi_look(&s_main, 1);
    if (s_task_fn != NULL) { s_task_fn(NULL); }
    if (want != NULL) {
        AG_CHECK(strcmp(s_heard, want) == 0);
        if (strcmp(s_heard, want) != 0) { printf("  %s: heard \"%s\"\n", script, s_heard); }
    }
    clean();
}

int main(void)
{
    ag_port_usbmidi_on_event(heard);
    ag_port_usbmidi_on_more(more);

    s_devs[1] = (struct fake_dev){ .cfg = k_mouse, .plugged = true };
    ag_usbmidi_look(&s_main, 1);
    AG_CHECK(s_task_fn == NULL && !s_up); /* a mouse makes nothing of this */

    play("nmzn", "+0Ke?s d0:4 d0:8 d0:4 -0 ");       /* played, pulled out     */
    play("nsn", "+0Ke?s d0:4 !0 d0:4 -0 ");          /* a failure in between   */
    play("n2n", "+0Ke?s d0:4 +1Ke?s d0:4 -0 -1 ");   /* two at once            */
    play("23n", "+0Ke?s +1Ke?s d0:4 -0 -1 ");        /* and no third           */
    play("no", "+0Ke?s d0:4 -0 ");                   /* `usb off`              */
    play("nrn", "+0Ke?s d0:4 -0 +0Ke?s d0:4 -0 ");   /* a loose plug           */

    play("wawa", "+0Ke?s -0 ");                      /* played to              */
    AG_CHECK(s_took == 8 && s_mine == 0);
    s_took = 0;
    play("Wana", "+0Ke?s d0:4 -0 ");                 /* more than one packet: 64 bytes, 64, ... */
    AG_CHECK(s_took == 160 && s_mine == 0);
    s_took = 0;
    play("wwwa", "+0Ke?s -0 ");                      /* asked while one flies: the next has the rest */
    AG_CHECK(s_took == 12 && s_mine == 0);
    s_took = 0;
    play("wfwa", "+0Ke?s -0 ");                      /* refused: said so, and goes on */
    AG_CHECK(s_took == 8 && s_mine == 0 && s_asked_lost == 1);
    play("w", "+0Ke?s -0 ");                         /* pulled out while one flies */
    s_mine = 0;

    /* refused at every step in turn, whatever comes of it: nothing stays */
    for (int k = 1; k < 34; k++) {
        s_fail = k;
        play("nwsamWa2nf", NULL);
        s_fail = 0;
        play("n", "+0Ke?s d0:4 -0 "); /* and the next one plays */
    }
    printf("usbmidi: %d checks, %d failed\n", ag_test_checks, ag_test_failures);
    return ag_test_failures != 0;
}
