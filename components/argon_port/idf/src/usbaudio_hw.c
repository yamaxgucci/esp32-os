/*
 * ArgonOS port: ESP-IDF - a USB sound card on the OTG port, for playing.
 *
 * The adapter with a headphone socket and a USB plug: USB Audio Class 1, the
 * one every such thing speaks at full speed.  A second client of the host that
 * usb_hw.c brings up, so the card's volume keys (a HID interface) go on being
 * that file's business and a mouse behind the same hub is not disturbed.
 *
 * The card is on its own clock.  It takes a packet every millisecond and either
 * keeps to the bus or says how many frames it wants (the feedback endpoint);
 * both are followed here.  What a program writes goes through the rate changer
 * (uac.c) into a ring, and the writer waits for room in it - so the card is
 * what paces the program, as a converter's DMA does.
 *
 * All of the stream belongs to the task below; a program's thread only fills
 * the ring and asks for the stream to be opened or closed.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_USB_HOST) && CONFIG_ARGON_USB_HOST

#include "soc/soc_caps.h"

#if SOC_USB_OTG_SUPPORTED

#include <stdatomic.h>
#include <string.h>

#include <argon/port/usb.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

#include "uac.h"
#include "usbaudio_hw.h"

static const char *TAG = "usbaudio";

/* The largest packet the host's transmit FIFO takes (hcd_dwc.c).  With the
 * default split it is 128 bytes and 48 kHz stereo needs 192, which is why the
 * boards with a host choose the split for periodic OUT. */
#if CONFIG_USB_HOST_HW_BUFFER_BIAS_PERIODIC_OUT
#define MAX_MPS 600u
#else
#define MAX_MPS 128u
#endif

#define XFERS    4      /* in turn, 8 ms each: this task may be 24 ms late    */
#define PACKETS  8
#define RING     4096u  /* frames at the card's rate; a power of two          */
/* So many before the first is played.  A program that keeps its own time (the
 * mixer's do) never fills the ring: what it starts with is all that stands
 * between it and a gap for as long as it plays.  512 ran dry five times a
 * second under a busy synthesizer (26 Dec 2026), 1536 every few seconds; this
 * is 48 ms. */
#define PRIME    2304u
#define PIECE    128u   /* frames the rate changer makes at a time            */
#define PAUSE_US 300000 /* silence longer than this is a sound that ended     */

static usb_host_client_handle_t s_client;
static TaskHandle_t             s_task;
static volatile bool            s_run;
static ag_port_usbaudio_fn      s_on_change;

/* the card: the task's */
static usb_device_handle_t s_dev;
static uac_out_t           s_card;
static uint16_t            s_vid, s_pid;
static volatile bool       s_present;
static volatile uint8_t           s_new;
static volatile usb_device_handle_t s_gone;

/* the stream: the task's */
static usb_transfer_t *s_out[XFERS], *s_fb;
static int             s_flying;  /* transfers the host has                   */
static bool            s_claimed;
static volatile bool   s_streaming;
static volatile uint32_t s_rate;  /* the card's, 0 = no stream                */
static uint32_t        s_nominal, s_step, s_acc; /* frames a packet, 16.16    */
static bool            s_priming;
static int             s_waits;   /* transfers a short sound has waited for more */
static int64_t volatile s_dry_us;

/* asked of the task: an open (a rate), a close (0), a volume */
static volatile uint32_t s_want;
static volatile bool     s_asked, s_vol_asked;
static SemaphoreHandle_t s_answer, s_room;
static volatile int      s_db = -10;

/* the ring: the writer moves w, the task moves r */
static int16_t         *s_ring;
static _Atomic uint32_t s_w, s_r;

/* the writer's */
static uac_src_t s_src;
static int16_t  *s_h;
static uint32_t  s_src_in, s_src_out;

static int32_t s_have = (int32_t)PRIME * 16; /* sixteenths of a frame in the ring, evened out */
static volatile uint32_t s_frames, s_dry, s_errors, s_skipped, s_feedbacks;

/* ---- requests to the card ------------------------------------------------ */

static volatile bool s_ctrl_done;
static volatile int  s_ctrl_got;

static void ctrl_cb(usb_transfer_t *t)
{
    s_ctrl_got = t->status == USB_TRANSFER_STATUS_COMPLETED ? t->actual_num_bytes - (int)sizeof(usb_setup_packet_t) : -1;
    s_ctrl_done = true;
}

/* On the task only.  Returns the bytes moved, or -1 when the card refused. */
static int ctrl(uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint8_t *data, uint16_t len)
{
    usb_transfer_t *t = NULL;
    if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + 64u, 0, &t) != ESP_OK) {
        return -1;
    }
    usb_setup_packet_t *s = (usb_setup_packet_t *)t->data_buffer;
    uint8_t            *body = t->data_buffer + sizeof(*s);
    s->bmRequestType = type; s->bRequest = req; s->wValue = value; s->wIndex = index; s->wLength = len;
    if (!(type & 0x80u) && len) {
        memcpy(body, data, len);
    }
    t->device_handle = s_dev; t->bEndpointAddress = 0; t->callback = ctrl_cb;
    t->num_bytes = (int)(sizeof(*s) + len);
    s_ctrl_done = false; s_ctrl_got = -1;
    if (usb_host_transfer_submit_control(s_client, t) != ESP_OK) {
        (void)usb_host_transfer_free(t);
        return -1;
    }
    for (int i = 0; i < 50 && !s_ctrl_done; i++) {
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
    }
    if (!s_ctrl_done) {
        ESP_LOGW(TAG, "request %02x/%02x: no answer", type, req);
        return -1; /* the host still has the transfer: it is not ours to free */
    }
    const int got = s_ctrl_got;
    if ((type & 0x80u) && got > 0) {
        memcpy(data, body, (size_t)(got < (int)len ? got : (int)len));
    }
    (void)usb_host_transfer_free(t);
    return got;
}

enum { SET_CUR = 0x01, GET_CUR = 0x81, GET_MIN = 0x82, GET_MAX = 0x83 };
enum { FU_MUTE = 1, FU_VOLUME = 2 };

static int feature(uint8_t req, uint8_t what, uint8_t ch, uint8_t *data, uint16_t len)
{
    return ctrl((req & 0x80u) ? 0xA1 : 0x21, req, (uint16_t)(what << 8 | ch), (uint16_t)(s_card.fu << 8 | s_card.ac_itf), data, len);
}

/* A card may wake up muted, and one at its loudest is in somebody's ears. */
static void set_volume(bool say)
{
    s_vol_asked = false;
    if (s_dev == NULL || s_card.fu == 0u) {
        return;
    }
    for (uint8_t ch = 0; ch < 8u; ch++) {
        uint8_t b[2] = { 0, 0 };
        if (s_card.fu_mute >> ch & 1u) {
            if (feature(SET_CUR, FU_MUTE, ch, b, 1) < 0) { ESP_LOGW(TAG, "channel %u: would not be unmuted", ch); }
        }
        if (s_card.fu_vol >> ch & 1u) {
            int lo = -127 * 256, hi = 0, v = s_db * 256;
            if (feature(GET_MIN, FU_VOLUME, ch, b, 2) == 2) { lo = (int16_t)(b[0] | b[1] << 8); }
            if (feature(GET_MAX, FU_VOLUME, ch, b, 2) == 2) { hi = (int16_t)(b[0] | b[1] << 8); }
            v = v > hi ? hi : v < lo ? lo : v;
            b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8);
            const int rc = feature(SET_CUR, FU_VOLUME, ch, b, 2);
            if (say || rc < 0) ESP_LOGI(TAG, "volume of channel %u: %d dB of %d..%d%s", ch, v / 256, lo / 256, hi / 256, rc < 0 ? ", refused" : "");
        }
    }
}

/* ---- the stream ---------------------------------------------------------- */

static void put(uint8_t **to, const int16_t *f)
{
    uint8_t *p = *to;
    if (s_card.bytes == 2u && s_card.channels == 2u) {
        memcpy(p, f, 4);
        *to = p + 4;
        return;
    }
    for (uint32_t c = 0; c < s_card.channels; c++) {
        const int v = s_card.channels == 1u ? (f[0] + f[1]) / 2 : f[c];
        for (uint32_t k = 2; k < s_card.bytes; k++) { *p++ = 0; }
        *p++ = (uint8_t)v; *p++ = (uint8_t)(v >> 8);
    }
    *to = p;
}

static void fill(usb_transfer_t *t)
{
    static const int16_t none[2];
    const uint32_t       fb = (uint32_t)s_card.channels * s_card.bytes, most = s_card.mps / fb;
    uint32_t             r = atomic_load_explicit(&s_r, memory_order_relaxed);
    uint32_t             have = atomic_load_explicit(&s_w, memory_order_acquire) - r;
    uint8_t             *p = t->data_buffer;

    if (s_priming && have > 0u && (have >= PRIME || ++s_waits > 8)) {
        s_priming = false; /* enough, or all there is going to be */
        s_waits = 0;
    }
    for (int k = 0; k < PACKETS; k++) {
        s_acc += s_step;
        uint32_t n = s_acc >> 16;
        s_acc &= 0xFFFFu;
        n = n > most ? most : n;
        for (uint32_t i = 0; i < n; i++) {
            if (!s_priming && have > 0u) {
                put(&p, &s_ring[(r++ & (RING - 1u)) * 2u]);
                have--;
                s_frames++;
            } else {
                if (!s_priming) { /* ran out: a click, unless the sound has ended */
                    s_priming = true;
                    s_dry_us = esp_timer_get_time();
                }
                put(&p, none);
            }
        }
        t->isoc_packet_desc[k].num_bytes = (int)(n * fb);
    }
    t->num_bytes = (int)(p - t->data_buffer);
    atomic_store_explicit(&s_r, r, memory_order_release);
}

static void out_cb(usb_transfer_t *t)
{
    s_flying--;
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        for (int k = 0; k < PACKETS; k++) {
            s_skipped += t->isoc_packet_desc[k].status != USB_TRANSFER_STATUS_COMPLETED;
        }
    } else if (s_streaming) {
        s_errors++;
    }
    if (!s_streaming) {
        return;
    }
    fill(t);
    if (usb_host_transfer_submit(t) == ESP_OK) {
        s_flying++;
    } else {
        s_errors++;
    }
    (void)xSemaphoreGive(s_room);
}

/* How many frames a millisecond the card wants: 10.14, three bytes. */
static void fb_cb(usb_transfer_t *t)
{
    s_flying--;
    if (!s_streaming) {
        return;
    }
    const uint8_t *p = t->data_buffer;
    for (int k = 0; k < PACKETS; k++, p += s_card.fb_mps) {
        if (t->status == USB_TRANSFER_STATUS_COMPLETED && t->isoc_packet_desc[k].status == USB_TRANSFER_STATUS_COMPLETED &&
            t->isoc_packet_desc[k].actual_num_bytes >= 3) {
            const uint32_t v = ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16) << 2;
            if (v + 65536u > s_nominal && v < s_nominal + 65536u) { /* within a frame of what it should be */
                s_step = v;
                s_feedbacks++;
            }
        }
    }
    if (usb_host_transfer_submit(t) == ESP_OK) {
        s_flying++;
    }
}

/*
 * The buffers sound goes out in, 12 KB of internal memory, are the card's from
 * the moment it is plugged in to the moment it is gone.
 *
 * They were asked for when a stream began, which is after the program that
 * plays has taken its own fast memory: a synthesizer started from a launcher
 * left 12 KB, the stream never began, and it played to nobody with every
 * counter clean (31 Dec 2026).
 */
static bool out_alloc(void)
{
    for (int i = 0; i < XFERS; i++) {
        if (s_out[i] == NULL &&
            usb_host_transfer_alloc((size_t)s_card.mps * PACKETS, PACKETS, &s_out[i]) != ESP_OK) {
            s_out[i] = NULL;
            return false;
        }
    }
    return true;
}

static void out_free(void)
{
    for (int i = 0; i < XFERS; i++) {
        if (s_out[i] != NULL) {
            (void)usb_host_transfer_free(s_out[i]);
            s_out[i] = NULL;
        }
    }
}

static void stream_close(void)
{
    if (!s_claimed) {
        return;
    }
    s_streaming = false;
    s_rate = 0;
    for (int i = 0; i < 10 && s_flying > 0; i++) {
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
    }
    if (s_flying > 0) {
        (void)usb_host_endpoint_halt(s_dev, s_card.ep);
        (void)usb_host_endpoint_flush(s_dev, s_card.ep);
        if (s_card.fb_ep) {
            (void)usb_host_endpoint_halt(s_dev, s_card.fb_ep);
            (void)usb_host_endpoint_flush(s_dev, s_card.fb_ep);
        }
        for (int i = 0; i < 10 && s_flying > 0; i++) {
            (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
        }
    }
    if (s_flying > 0) { /* one the host never gave back stays with it */
        memset(s_out, 0, sizeof(s_out));
    } else if (s_fb != NULL) {
        (void)usb_host_transfer_free(s_fb);
    }
    s_fb = NULL;
    s_flying = 0;
    (void)usb_host_interface_release(s_client, s_dev, s_card.itf);
    s_claimed = false;
    if (s_present) {
        (void)ctrl(0x01, USB_B_REQUEST_SET_INTERFACE, 0, s_card.itf, NULL, 0); /* the setting without sound */
    }
    (void)xSemaphoreGive(s_room);
}

static void stream_open(uint32_t rate)
{
    stream_close();
    if (!s_present || s_dev == NULL) {
        return;
    }
    if (usb_host_interface_claim(s_client, s_dev, s_card.itf, s_card.alt) != ESP_OK) {
        ESP_LOGW(TAG, "interface %u setting %u refused by the host (packets of %u bytes)", s_card.itf, s_card.alt, s_card.mps);
        return;
    }
    s_claimed = true;
    if (ctrl(0x01, USB_B_REQUEST_SET_INTERFACE, s_card.alt, s_card.itf, NULL, 0) < 0) {
        ESP_LOGW(TAG, "the card would not take setting %u", s_card.alt);
        stream_close();
        return;
    }
    if (s_card.rate_ctl) {
        uint8_t b[3] = { (uint8_t)rate, (uint8_t)(rate >> 8), (uint8_t)(rate >> 16) };
        if (ctrl(0x22, SET_CUR, 0x0100, s_card.ep, b, 3) < 0) {
            ESP_LOGW(TAG, "the card would not take %u Hz", (unsigned)rate);
        }
    }
    s_nominal = s_step = (uint32_t)(((uint64_t)rate << 16) / 1000u);
    s_acc = 0;
    s_priming = true;
    s_waits = 0;
    s_dry_us = 0;
    atomic_store(&s_r, atomic_load(&s_w));

    bool ok = out_alloc();
    for (int i = 0; ok && i < XFERS; i++) {
        s_out[i]->device_handle = s_dev; s_out[i]->bEndpointAddress = s_card.ep; s_out[i]->callback = out_cb;
    }
    s_streaming = ok;
    for (int i = 0; ok && i < XFERS; i++) {
        fill(s_out[i]);
        ok = usb_host_transfer_submit(s_out[i]) == ESP_OK;
        s_flying += ok;
    }
    if (!ok) {
        ESP_LOGW(TAG, "the stream would not start (%u bytes of internal memory free)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        stream_close();
        return;
    }
    if (s_card.fb_ep && s_card.fb_mps >= 3u && usb_host_transfer_alloc((size_t)s_card.fb_mps * PACKETS, PACKETS, &s_fb) == ESP_OK) {
        s_fb->device_handle = s_dev; s_fb->bEndpointAddress = s_card.fb_ep; s_fb->callback = fb_cb;
        s_fb->num_bytes = s_card.fb_mps * PACKETS;
        for (int k = 0; k < PACKETS; k++) { s_fb->isoc_packet_desc[k].num_bytes = s_card.fb_mps; }
        s_flying += usb_host_transfer_submit(s_fb) == ESP_OK;
    }
    set_volume(false); /* again: a card may forget it with the empty setting */
    s_rate = rate;
    ESP_LOGI(TAG, "playing at %u Hz%s", (unsigned)rate, s_src_in != s_src_out && !s_src.fast ? ", the rate changed the slow way" : "");
}

/* ---- the card comes and goes --------------------------------------------- */

static void attach(uint8_t addr)
{
    /* the keys of the same card are being set up by usb_hw.c, over the same pipe:
     * one request refused there takes the other's with it */
    vTaskDelay(pdMS_TO_TICKS(300));
    usb_device_handle_t      dev = NULL;
    const usb_device_desc_t *dd = NULL;
    const usb_config_desc_t *cd = NULL;
    if (s_dev != NULL || usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
        return;
    }
    if (usb_host_get_device_descriptor(dev, &dd) != ESP_OK || usb_host_get_active_config_descriptor(dev, &cd) != ESP_OK) {
        (void)usb_host_device_close(s_client, dev);
        return;
    }
    const uac_found_t f = uac_find_out((const uint8_t *)cd, cd->wTotalLength, MAX_MPS, &s_card);
    if (f != UAC_OK) {
        if (f == UAC_CLASS2) {
            ESP_LOGW(TAG, "%04x:%04x speaks audio class 2 only, which is not here", dd->idVendor, dd->idProduct);
        }
        (void)usb_host_device_close(s_client, dev);
        return;
    }
    s_dev = dev;
    s_vid = dd->idVendor; s_pid = dd->idProduct;
    s_frames = s_dry = s_errors = s_skipped = s_feedbacks = 0;
    ESP_LOGI(TAG, "sound card %04x:%04x: interface %u setting %u, ep 0x%02x, %u channels of %u bytes, packets to %u, clock %s",
             s_vid, s_pid, s_card.itf, s_card.alt, s_card.ep, s_card.channels, s_card.bytes, s_card.mps,
             s_card.fb_ep ? "its own, reported" : "the bus's or its own");
    for (uint32_t i = 0; i < s_card.rates; i++) {
        ESP_LOGI(TAG, "  plays %u Hz", (unsigned)s_card.rate[i]);
    }
    if (s_card.rates == 0u) {
        ESP_LOGI(TAG, "  plays %u to %u Hz", (unsigned)s_card.rate_lo, (unsigned)s_card.rate_hi);
    }
    set_volume(true);
    (void)out_alloc(); /* what is not there now is asked for again when a stream begins */
    s_present = true;
    if (s_on_change != NULL) {
        s_on_change(true);
    }
}

static void detach(void)
{
    if (s_dev == NULL) {
        return;
    }
    s_present = false;
    if (s_on_change != NULL) {
        s_on_change(false);
    }
    stream_close();
    out_free();
    (void)usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
    ESP_LOGI(TAG, "sound card %04x:%04x is gone", s_vid, s_pid);
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        s_new = msg->new_dev.address;
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        s_gone = msg->dev_gone.dev_hdl;
    }
}

static void task(void *arg)
{
    (void)arg;
    while (s_run) {
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(200));
        if (s_gone != NULL) {
            if (s_gone == s_dev) { detach(); }
            s_gone = NULL;
        }
        if (s_new != 0u) {
            const uint8_t a = s_new;
            s_new = 0;
            attach(a);
        }
        if (s_vol_asked) {
            set_volume(true);
        }
        if (s_asked) {
            s_asked = false;
            if (s_want) { stream_open(s_want); } else { stream_close(); }
            (void)xSemaphoreGive(s_answer);
        }
    }
    detach();
    s_task = NULL;
    vTaskDelete(NULL);
}

void ag_usbaudio_up(void)
{
    if (s_task != NULL) {
        return;
    }
    if (s_answer == NULL) { s_answer = xSemaphoreCreateBinary(); }
    if (s_room == NULL) { s_room = xSemaphoreCreateBinary(); }
    if (s_ring == NULL) { s_ring = heap_caps_malloc_prefer(RING * 4u, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_8BIT); }
    const usb_host_client_config_t cc = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = { .client_event_callback = client_cb, .callback_arg = NULL },
    };
    if (s_answer == NULL || s_room == NULL || s_ring == NULL || usb_host_client_register(&cc, &s_client) != ESP_OK) {
        ESP_LOGW(TAG, "no room to wait for a sound card");
        return;
    }
    s_run = true;
    s_new = 0; s_gone = NULL;
    /* above the programs: it has to be back within 24 ms, and does little */
    if (xTaskCreate(task, "usb_audio", 4096, NULL, 12, &s_task) != pdPASS) {
        s_task = NULL; s_run = false;
        (void)usb_host_client_deregister(s_client);
        s_client = NULL;
    }
}

void ag_usbaudio_down(void)
{
    if (s_client == NULL) {
        return;
    }
    s_run = false;
    (void)usb_host_client_unblock(s_client);
    for (int i = 0; i < 100 && s_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_task == NULL) {
        (void)usb_host_client_deregister(s_client);
        s_client = NULL;
    }
}

/* ---- the contract -------------------------------------------------------- */

void ag_port_usbaudio_on_change(ag_port_usbaudio_fn fn) { s_on_change = fn; }

void ag_port_usbaudio_volume(int db)
{
    s_db = db;
    s_vol_asked = true;
    if (s_client != NULL) { (void)usb_host_client_unblock(s_client); }
}

static void ask(uint32_t rate)
{
    (void)xSemaphoreTake(s_answer, 0);
    s_want = rate;
    s_asked = true;
    (void)usb_host_client_unblock(s_client);
    (void)xSemaphoreTake(s_answer, pdMS_TO_TICKS(3000));
}

ag_err_t ag_port_usbaudio_open(uint32_t rate)
{
    if (!s_present || s_client == NULL) {
        return -AG_ENODEV;
    }
    const uint32_t card = uac_pick_rate(&s_card, rate);
    if (card == 0u) {
        return -AG_ENOTSUP;
    }
    if (rate != card && (s_src_in != rate || s_src_out != card)) {
        const size_t n = uac_src_need(rate, card) * sizeof(int16_t);
        heap_caps_free(s_h);
        s_src_in = 0;
        /* two or four places are worth fast memory, hundreds are not */
        s_h = heap_caps_aligned_alloc(16, n, n <= 1024u ? MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT : MALLOC_CAP_SPIRAM);
        if (s_h == NULL) { s_h = heap_caps_aligned_alloc(16, n, MALLOC_CAP_8BIT); }
        if (s_h == NULL) {
            return -AG_ENOMEM;
        }
        uac_src_init(&s_src, rate, card, s_h);
    }
    s_src_in = rate; s_src_out = card;
    if (s_rate != card) {
        ask(card);
    }
    return s_rate == card ? AG_OK : -AG_EIO;
}

void ag_port_usbaudio_close(void)
{
    if (s_client == NULL || s_rate == 0u) {
        return;
    }
    for (int i = 0; i < 10 && s_rate != 0u && atomic_load(&s_w) != atomic_load(&s_r); i++) {
        vTaskDelay(pdMS_TO_TICKS(10)); /* the end of the sound is still in the ring */
    }
    ask(0);
}

int32_t ag_port_usbaudio_space(void)
{
    const uint32_t room = RING - (atomic_load(&s_w) - atomic_load(&s_r));
    return s_src_out ? (int32_t)((uint64_t)room * s_src_in / s_src_out) : (int32_t)room;
}

int32_t ag_port_usbaudio_write(const int16_t *pcm, int32_t frames, uint32_t channels)
{
    int32_t       done = 0;
    const int64_t until = esp_timer_get_time() + 200000;
    if (s_dry_us != 0 && s_priming) {
        s_dry += esp_timer_get_time() - s_dry_us < PAUSE_US;
        s_dry_us = 0;
    }
    while (done < frames) {
        if (!s_present || s_rate == 0u) {
            return -AG_ENODEV;
        }
        uint32_t w = atomic_load_explicit(&s_w, memory_order_relaxed);
        if (RING - (w - atomic_load_explicit(&s_r, memory_order_acquire)) < PIECE) {
            if (esp_timer_get_time() > until) {
                break;
            }
            (void)xSemaphoreTake(s_room, pdMS_TO_TICKS(20));
            continue;
        }
        int16_t        tmp[PIECE * 2u];
        const int16_t *in = pcm + (size_t)done * channels;
        uint32_t       took = (uint32_t)(frames - done), made;
        if (s_src_in == s_src_out) {
            took = made = took < PIECE ? took : PIECE;
            for (uint32_t i = 0; i < made; i++) { tmp[i * 2u] = in[i * channels]; tmp[i * 2u + 1u] = in[i * channels + channels - 1u]; }
        } else {
            /* What is in hand is kept at PRIME, by the card's clock.  Looked at
             * over some thirty pieces: a program writes in blows. */
            const int32_t have = (int32_t)(w - atomic_load_explicit(&s_r, memory_order_acquire));
            s_have += (have * 16 - s_have) / 32;
            uac_src_slow(&s_src, s_priming ? 0u : uac_slow_for((uint32_t)s_have / 16u, PRIME));
            made = uac_src_run(&s_src, in, &took, channels, tmp, PIECE);
        }
        for (uint32_t i = 0; i < made; i++, w++) {
            memcpy(&s_ring[(w & (RING - 1u)) * 2u], &tmp[i * 2u], 4);
        }
        atomic_store_explicit(&s_w, w, memory_order_release);
        done += (int32_t)took;
    }
    return done;
}

void ag_port_usbaudio_status(ag_port_usbaudio_status_t *o)
{
    memset(o, 0, sizeof(*o));
    o->present = s_present;
    o->vid = s_vid; o->pid = s_pid;
    o->rate_in = s_src_in; o->rate = s_rate;
    o->asked_mhz = s_rate ? (uint32_t)((uint64_t)s_step * 1000000u >> 16) : 0u;
    o->channels = s_card.channels; o->bytes = s_card.bytes;
    o->frames = s_frames; o->dry = s_dry; o->errors = s_errors; o->skipped = s_skipped;
    o->feedbacks = s_feedbacks;
    o->has_volume = s_card.fu != 0u && s_card.fu_vol != 0u;
    o->db = s_db;
}

#endif /* SOC_USB_OTG_SUPPORTED */

#endif /* CONFIG_ARGON_USB_HOST */
