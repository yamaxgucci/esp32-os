/*
 * ArgonOS port: ESP-IDF - musical keyboards on the USB host.
 *
 * A client of the host beside usb_hw.c's (keyboards, mice) and usbaudio_hw.c's
 * (sound cards), so a device that is two of those things is shared: each claims
 * its own interfaces of it.  Unlike the other two this one is not there until
 * it is needed: usb_hw.c shows every new device to ag_usbmidi_look, and the
 * task and the client come up for the first that has MIDI and leave with the
 * last.  A board nobody plugs a keyboard into pays a few pointers.
 *
 * MIDI asks nothing of the device: no requests, the interface as it woke up
 * (usbmidi_desc.c).  One transfer per input waits in the host until there is
 * something to say; the task takes it, passes the bytes up and asks again.
 *
 * The other way there is one transfer a device.  Whoever has a note submits it
 * from his own thread, and its callback goes on for as long as there is more.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_USB_HOST) && CONFIG_ARGON_USB_HOST

#include "soc/soc_caps.h"

#if SOC_USB_OTG_SUPPORTED

#include <string.h>

#include <argon/port/midi.h>
#include <argon/port/task.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "usbmidi_desc.h"
#include "usbmidi_hw.h"

static const char *TAG = "usbmidi";

#define INPUTS 2
#define STACK  3072u

typedef struct {
    usbmidi_in_t    at;
    usb_transfer_t *t;
    bool            claimed, flying;
    bool            recover; /* it failed: the endpoint is halted           */
} input_t;

typedef struct {
    uint8_t         ep;
    uint16_t        mps;
    usb_transfer_t *t;
    bool            flying, more; /* under s_mux; more: asked while it flew */
    bool            recover;
} output_t;

typedef struct {
    usb_device_handle_t dev;
    uint16_t            vid, pid;
    uint32_t            inputs, transfers, errors;
    input_t             in[INPUTS];
    output_t            out;
    bool                gone; /* set under s_mux                            */
} unit_t;

static ag_port_midi_fn      s_fn;
static ag_port_midi_more_fn s_more;

/* Shared with usb_hw's task: under s_mux. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t      s_new[AG_USBMIDI_UNITS]; /* addresses to open            */
static volatile bool s_up; /* the task is there, or about to be            */
static volatile bool s_run;

/* The task's.  status() reads a unit under s_mux. */
static TaskHandle_t             s_task;
static usb_host_client_handle_t s_client;
static unit_t                  *s_unit[AG_USBMIDI_UNITS];

static void say(uint32_t u, ag_port_midi_ev_t ev, const uint8_t *data, uint32_t len)
{
    if (s_fn != NULL) {
        s_fn(u, ev, data, len);
    }
}

static uint32_t index_of(const unit_t *n)
{
    return n == s_unit[0] ? 0u : 1u;
}

static void in_cb(usb_transfer_t *t)
{
    unit_t  *n = t->context;
    input_t *in = n->in[0].t == t ? &n->in[0] : &n->in[1];
    in->flying = false;
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        n->transfers++;
        if (t->actual_num_bytes > 0) {
            say(index_of(n), AG_MIDI_DATA, t->data_buffer, (uint32_t)t->actual_num_bytes);
        }
        if (s_run && !n->gone) {
            in->flying = usb_host_transfer_submit(t) == ESP_OK;
            in->recover = !in->flying;
        }
    } else if (t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED) {
        in->recover = true;
    }
}

/* Fills the transfer and lets it go, or lands it when there is nothing.  By
 * whoever holds `flying`. */
static void out_fly(unit_t *n)
{
    output_t *o = &n->out;
    for (;;) {
        const uint32_t len = s_more != NULL && !n->gone ? s_more(index_of(n), o->t->data_buffer, o->mps) : 0u;
        if (len != 0u) {
            o->t->num_bytes = (int)len;
            if (usb_host_transfer_submit(o->t) == ESP_OK) {
                return;
            }
            o->recover = true;
        }
        portENTER_CRITICAL(&s_mux);
        const bool again = o->more && len == 0u;
        o->more = false;
        o->flying = again;
        portEXIT_CRITICAL(&s_mux);
        if (!again) {
            return;
        }
    }
}

static void out_cb(usb_transfer_t *t)
{
    unit_t *n = t->context;
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
        portENTER_CRITICAL(&s_mux);
        n->out.recover = t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED;
        n->out.flying = n->out.more = false;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    n->transfers++;
    out_fly(n);
}

void ag_port_usbmidi_send(uint32_t u)
{
    if (u >= AG_USBMIDI_UNITS) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    unit_t *n = s_unit[u];
    bool    mine = n != NULL && n->out.t != NULL && !n->gone && !n->out.recover;
    if (mine && n->out.flying) {
        n->out.more = true;
        mine = false;
    } else if (mine) {
        n->out.flying = true; /* from here on unit_close waits for us */
    }
    portEXIT_CRITICAL(&s_mux);
    if (mine) {
        out_fly(n);
    }
}

/* A transfer that failed left its endpoint halted, and maybe a note-off on it. */
static void recover(unit_t *n, input_t *in)
{
    in->recover = false;
    n->errors++;
    say(index_of(n), AG_MIDI_LOST, NULL, 0);
    (void)usb_host_endpoint_halt(n->dev, in->at.ep);
    (void)usb_host_endpoint_flush(n->dev, in->at.ep);
    (void)usb_host_endpoint_clear(n->dev, in->at.ep);
    const esp_err_t err = usb_host_transfer_submit(in->t);
    in->flying = err == ESP_OK;
    ESP_LOGW(TAG, "input 0x%02x failed (%d), %s", in->at.ep, (int)in->t->status,
             err == ESP_OK ? "started again" : "and will not start again: unplug it and put it back");
}

static void out_recover(unit_t *n)
{
    n->errors++;
    (void)usb_host_endpoint_halt(n->dev, n->out.ep);
    (void)usb_host_endpoint_flush(n->dev, n->out.ep);
    (void)usb_host_endpoint_clear(n->dev, n->out.ep);
    if (s_more != NULL) {
        (void)s_more(index_of(n), NULL, 0u);
    }
    n->out.recover = false;
    ag_port_usbmidi_send(index_of(n));
}

static void unit_close(uint32_t u)
{
    unit_t *n = s_unit[u];
    bool    out = true;
    portENTER_CRITICAL(&s_mux);
    n->gone = true;
    portEXIT_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < n->inputs; i++) {
        if (n->in[i].flying) {
            (void)usb_host_endpoint_halt(n->dev, n->in[i].at.ep);
            (void)usb_host_endpoint_flush(n->dev, n->in[i].at.ep);
        }
    }
    if (n->out.flying) {
        (void)usb_host_endpoint_halt(n->dev, n->out.ep);
        (void)usb_host_endpoint_flush(n->dev, n->out.ep);
    }
    for (int k = 0; k < 15; k++) { /* what was in the air comes back first */
        out = n->out.flying;
        for (uint32_t i = 0; i < n->inputs; i++) {
            out = out || n->in[i].flying;
        }
        if (!out) {
            break;
        }
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
    }
    for (uint32_t i = 0; i < n->inputs; i++) {
        if (n->in[i].t != NULL && !n->in[i].flying) {
            (void)usb_host_transfer_free(n->in[i].t);
        }
        if (n->in[i].claimed) {
            (void)usb_host_interface_release(s_client, n->dev, n->in[i].at.itf);
        }
    }
    if (n->out.t != NULL && !n->out.flying) {
        (void)usb_host_transfer_free(n->out.t);
    }
    (void)usb_host_device_close(s_client, n->dev);
    say(u, AG_MIDI_GONE, NULL, 0);
    ESP_LOGI(TAG, "%04x:%04x is gone after %u transfers, %u errors", n->vid, n->pid,
             (unsigned)n->transfers, (unsigned)n->errors);
    portENTER_CRITICAL(&s_mux);
    s_unit[u] = NULL;
    portEXIT_CRITICAL(&s_mux);
    if (!out) {
        heap_caps_free(n); /* else a transfer still points at it */
    }
}

static const usb_config_desc_t *config_of(usb_device_handle_t dev)
{
    const usb_config_desc_t *cd = NULL;
    return usb_host_get_active_config_descriptor(dev, &cd) == ESP_OK ? cd : NULL;
}

static void unit_open(uint8_t addr)
{
    uint32_t u = 0;
    while (u < AG_USBMIDI_UNITS && s_unit[u] != NULL) {
        u++;
    }
    usb_device_handle_t dev = NULL;
    if (u == AG_USBMIDI_UNITS || usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
        ESP_LOGW(TAG, "address %u: %s", addr, u == AG_USBMIDI_UNITS ? "two keyboards are the most" : "gone already");
        return;
    }
    unit_t                  *n = heap_caps_calloc(1, sizeof(*n), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const usb_config_desc_t *cd = config_of(dev);
    const usb_device_desc_t *dd = NULL;
    usbmidi_in_t             at[INPUTS];
    const uint32_t           found = cd != NULL ? usbmidi_find((const uint8_t *)cd, cd->wTotalLength, at, INPUTS) : 0u;
    if (n == NULL || found == 0u || usb_host_get_device_descriptor(dev, &dd) != ESP_OK) {
        heap_caps_free(n);
        (void)usb_host_device_close(s_client, dev);
        ESP_LOGW(TAG, "address %u: not opened (%u bytes of internal memory free)", addr,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return;
    }
    n->dev = dev;
    n->vid = dd->idVendor;
    n->pid = dd->idProduct;

    char              name[32] = "";
    uint32_t          len = 0;
    usb_device_info_t info;
    if (usb_host_device_info(dev, &info) == ESP_OK && info.str_desc_product != NULL &&
        info.str_desc_product->bLength > 2u) {
        const uint32_t max = (info.str_desc_product->bLength - 2u) / 2u;
        for (; len < max && len + 1u < sizeof(name); len++) {
            const uint16_t c = info.str_desc_product->wData[len];
            name[len] = c >= 0x20u && c < 0x7Fu ? (char)c : '?';
        }
    }
    portENTER_CRITICAL(&s_mux);
    s_unit[u] = n;
    portEXIT_CRITICAL(&s_mux);
    say(u, AG_MIDI_ATTACH, (const uint8_t *)name, len); /* before the first note */

    for (uint32_t i = 0; i < found; i++) {
        input_t *in = &n->in[n->inputs];
        in->at = at[i];
        esp_err_t err = usb_host_interface_claim(s_client, dev, at[i].itf, 0);
        in->claimed = err == ESP_OK;
        if (err == ESP_OK && at[i].ep_out != 0u && n->out.t == NULL) {
            usb_transfer_t *t = NULL;
            const uint16_t  mps = at[i].mps_out > 64u ? 64u : (uint16_t)(at[i].mps_out & ~3u);
            if (usb_host_transfer_alloc(mps, 0, &t) == ESP_OK) {
                t->device_handle = dev;
                t->bEndpointAddress = at[i].ep_out;
                t->callback = out_cb;
                t->context = n;
                n->out.ep = at[i].ep_out;
                n->out.mps = mps;
                portENTER_CRITICAL(&s_mux);
                n->out.t = t;
                portEXIT_CRITICAL(&s_mux);
                ESP_LOGI(TAG, "%s takes notes too: output 0x%02x", name, at[i].ep_out);
            }
        }
        if (err == ESP_OK && at[i].ep == 0u) {
            n->inputs++; /* an instrument with no keys: nothing to wait for */
            continue;
        }
        if (err == ESP_OK) {
            err = usb_host_transfer_alloc(at[i].mps, 0, &in->t);
        }
        if (err == ESP_OK) {
            in->t->device_handle = dev;
            in->t->bEndpointAddress = at[i].ep;
            in->t->callback = in_cb;
            in->t->context = n;
            in->t->num_bytes = at[i].mps; /* a short packet ends it */
            in->flying = true;            /* its callback may beat the return */
            err = usb_host_transfer_submit(in->t);
        }
        if (err == ESP_OK) {
            n->inputs++;
            ESP_LOGI(TAG, "%04x:%04x %s: interface %u, input 0x%02x, packets of %u", n->vid, n->pid, name,
                     at[i].itf, at[i].ep, at[i].mps);
            continue;
        }
        ESP_LOGW(TAG, "interface %u would not start (%s)", at[i].itf, esp_err_to_name(err));
        (void)usb_host_transfer_free(in->t);
        in->t = NULL;
        if (in->claimed && n->out.ep == at[i].ep_out && n->out.t != NULL) {
            n->inputs++; /* it can still be played to */
            continue;
        }
        if (in->claimed) {
            (void)usb_host_interface_release(s_client, dev, at[i].itf);
        }
        memset(in, 0, sizeof(*in));
    }
    if (n->inputs == 0u) {
        unit_close(u);
    }
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event != USB_HOST_CLIENT_EVENT_DEV_GONE) {
        return; /* a new device is shown to us by usb_hw.c */
    }
    for (uint32_t u = 0; u < AG_USBMIDI_UNITS; u++) {
        if (s_unit[u] != NULL && s_unit[u]->dev == msg->dev_gone.dev_hdl) {
            portENTER_CRITICAL(&s_mux);
            s_unit[u]->gone = true;
            portEXIT_CRITICAL(&s_mux);
        }
    }
}

static bool any(void)
{
    return s_unit[0] != NULL || s_unit[1] != NULL;
}

static void serve(void)
{
    do {
        for (uint32_t i = 0; i < AG_USBMIDI_UNITS; i++) {
            portENTER_CRITICAL(&s_mux);
            const uint8_t addr = s_new[i];
            s_new[i] = 0u;
            portEXIT_CRITICAL(&s_mux);
            if (addr != 0u) {
                unit_open(addr);
            }
        }
        if (any()) {
            (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(200));
        }
        for (uint32_t u = 0; u < AG_USBMIDI_UNITS; u++) {
            unit_t *n = s_unit[u];
            if (n != NULL && (n->gone || !s_run)) {
                unit_close(u);
                continue;
            }
            for (uint32_t i = 0; n != NULL && i < n->inputs; i++) {
                if (n->in[i].recover) {
                    recover(n, &n->in[i]);
                }
            }
            if (n != NULL && n->out.recover) {
                out_recover(n);
            }
        }
    } while (any());
}

static void task(void *arg)
{
    (void)arg;
    const usb_host_client_config_t cc = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = { .client_event_callback = client_cb, .callback_arg = NULL },
    };
    s_task = xTaskGetCurrentTaskHandle();
    for (;;) {
        if (usb_host_client_register(&cc, &s_client) == ESP_OK) {
            serve();
            (void)usb_host_client_deregister(s_client);
        } else {
            ESP_LOGW(TAG, "no memory for the keyboard");
            portENTER_CRITICAL(&s_mux);
            memset(s_new, 0, sizeof(s_new));
            portEXIT_CRITICAL(&s_mux);
        }
        portENTER_CRITICAL(&s_mux);
        const bool more = s_run && (s_new[0] != 0u || s_new[1] != 0u);
        if (!more) {
            s_up = false; /* from here on look() makes another */
        }
        portEXIT_CRITICAL(&s_mux);
        if (!more) {
            break;
        }
    }
    vTaskDelete(NULL);
}

void ag_usbmidi_look(usb_host_client_handle_t client, uint8_t addr)
{
    usb_device_handle_t dev = NULL;
    usbmidi_in_t        at[1];
    if (s_fn == NULL || usb_host_device_open(client, addr, &dev) != ESP_OK) {
        return;
    }
    const usb_config_desc_t *cd = config_of(dev);
    const bool               midi = cd != NULL && usbmidi_find((const uint8_t *)cd, cd->wTotalLength, at, 1) != 0u;
    (void)usb_host_device_close(client, dev);
    if (!midi) {
        return;
    }
    s_run = true;
    portENTER_CRITICAL(&s_mux);
    s_new[s_new[0] != 0u] = addr;
    const bool start = !s_up;
    s_up = true;
    portEXIT_CRITICAL(&s_mux);
    if (!start) {
        return; /* it looks again within 200 ms */
    }
    /* Above the programs, as the sound card's: it does little, and a note is
     * late by as long as it waits.  Its stack is internal if there is room; the
     * task never touches the flash, so PSRAM does as well. */
    if (!ag_port_task_create(task, "usb_midi", STACK, NULL, 12, AG_PORT_ANY_CORE, 0, NULL) &&
        !ag_port_task_create(task, "usb_midi", STACK, NULL, 12, AG_PORT_ANY_CORE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, NULL)) {
        ESP_LOGW(TAG, "no memory for the keyboard's task");
        s_new[0] = s_new[1] = 0u;
        s_up = false;
    }
}

void ag_usbmidi_down(void)
{
    s_run = false;
    for (int i = 0; i < 150 && s_up; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void ag_port_usbmidi_on_event(ag_port_midi_fn fn) { s_fn = fn; }
void ag_port_usbmidi_on_more(ag_port_midi_more_fn fn) { s_more = fn; }

void ag_port_usbmidi_status(uint32_t u, ag_port_usbmidi_status_t *o)
{
    memset(o, 0, sizeof(*o));
    if (u >= AG_USBMIDI_UNITS) {
        return;
    }
    TaskHandle_t t = NULL;
    portENTER_CRITICAL(&s_mux);
    const unit_t *n = s_unit[u];
    if (n != NULL) {
        o->present = true;
        o->vid = n->vid; o->pid = n->pid;
        o->inputs = n->inputs;
        o->output = n->out.t != NULL && !n->gone;
        o->transfers = n->transfers;
        o->errors = n->errors;
        t = s_task;
    }
    portEXIT_CRITICAL(&s_mux);
    if (t != NULL) {
        o->stack_left = uxTaskGetStackHighWaterMark(t);
    }
}

#endif /* SOC_USB_OTG_SUPPORTED */

#endif /* CONFIG_ARGON_USB_HOST */
