/*
 * ArgonOS port: ESP-IDF - a BLE-MIDI keyboard, this board being the central.
 *
 * One keyboard, named by ag_port_blemidi_want, and a small machine that keeps
 * it connected: listen for its advertisement, connect, find the one
 * characteristic of the one service (Apple's BLE-MIDI), read it - which is how
 * the standard has a central find out whether it must pair - turn notifications
 * on, and pass them up.  Whatever goes wrong, it says why, waits a little and
 * listens again.
 *
 * All of it runs on NimBLE's own task: the callbacks, and `step`, which the
 * callout runs there.  Everybody else only sets what is wanted and pokes the
 * callout, so nobody ever waits for a keyboard that is switched off.
 *
 * The radio does one thing at a time, and the scans and connections of bt_hw.c
 * go first: they call ag_blemidi_yield around themselves.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#include <argon/port/midi.h>

#if AG_PORT_HAS_BLE_CENTRAL

#include <stdatomic.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"

#include "blemidi_hw.h"

static const char *TAG = "blemidi";

/* 03B80E5A-EDE8-4B33-A751-6CE34EC4C700, 7772E5DB-3868-4112-A1A9-F2669D106BF3 */
static const ble_uuid128_t k_service = BLE_UUID128_INIT(
    0x00, 0xc7, 0xc4, 0x4e, 0xe3, 0x6c, 0x51, 0xa7, 0x33, 0x4b, 0xe8, 0xed, 0x5a, 0x0e, 0xb8, 0x03);
static const ble_uuid128_t k_notes = BLE_UUID128_INIT(
    0xf3, 0x6b, 0x10, 0x9d, 0x66, 0xf2, 0xa9, 0xa1, 0x12, 0x41, 0x68, 0x38, 0xdb, 0xe5, 0x72, 0x77);

#define NONE       BLE_HS_CONN_HANDLE_NONE
#define PACKET     512u
/* Listening: hard for the first half minute, then a fifth of the time, which
 * finds a keyboard within a couple of seconds and leaves Wi-Fi the rest. */
#define EAGER_MS   30000
#define SETUP_MS   20000 /* connected, and still no notes: pairing may be slow */

static ag_port_midi_fn s_fn;

/* What is wanted.  Written under s_mux by whoever asks. */
static portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool          s_wanted;
static ble_addr_t    s_addr;
static char          s_name[AG_BLE_NAME_MAX + 1];
static volatile bool s_new_wish; /* let go of what is there, if anything */

static atomic_int    s_yield;
static volatile bool s_up;
static struct ble_npl_callout s_co;

/* The machine's, on NimBLE's task. */
static volatile ag_blemidi_state_t s_state;
static volatile bool s_connecting;
static bool     s_eager;
static uint16_t s_conn = NONE;
static uint16_t s_val, s_end, s_cccd;
static uint16_t s_changed; /* GATT's "my services have changed", 0 if none     */
static volatile bool s_takes; /* notes as well                          */
static bool     s_paired; /* asked for already on this connection            */
static bool     s_told;   /* the kernel knows of the keyboard                */
static int      s_dropped; /* the reason of the last disconnection           */
static uint8_t *s_packet;
static struct { uint8_t io, ours, theirs; bool set; } s_sm; /* put back after */

static volatile uint32_t s_packets, s_tries, s_interval_us;
static volatile bool     s_encrypted;
static const char *volatile s_why = "";

static int  gap_cb(struct ble_gap_event *ev, void *arg);
static void subscribe(void);

static void say(ag_port_midi_ev_t ev, const uint8_t *data, uint32_t len)
{
    if (s_fn != NULL) {
        s_fn(0, ev, data, len);
    }
}

static void again(uint32_t ms)
{
    (void)ble_npl_callout_reset(&s_co, ble_npl_time_ms_to_ticks32(ms));
}

/* It came to nothing: say so once, and drop the connection if there is one -
 * the disconnection brings the machine round to listening. */
static void failed(const char *why, int code)
{
    s_why = why;
    s_tries++;
    ESP_LOGW(TAG, "%s (%d)", why, code);
    if (s_conn != NONE) {
        s_dropped = -1; /* said already */
        (void)ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
}

/* ---- connected: from the link to the notes ------------------------------- */

static bool wants_pairing(int status)
{
    return status == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN) ||
           status == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHOR) ||
           status == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_ENC) ||
           status == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_KEY_SZ);
}

static void sm_restore(void)
{
    if (s_sm.set) {
        ble_hs_cfg.sm_io_cap = s_sm.io;
        ble_hs_cfg.sm_our_key_dist = s_sm.ours;
        ble_hs_cfg.sm_their_key_dist = s_sm.theirs;
        s_sm.set = false;
    }
}

/* There is nobody to type a number on either side, and both keep the keys.
 * For the whole of the setup, because the keyboard may ask first; the settings
 * are the whole host's, so the text keyboard's come back after it. */
static void sm_ours(void)
{
    s_sm.io = ble_hs_cfg.sm_io_cap;
    s_sm.ours = ble_hs_cfg.sm_our_key_dist;
    s_sm.theirs = ble_hs_cfg.sm_their_key_dist;
    s_sm.set = true;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
}

static void pair(void)
{
    s_paired = true;
    if (s_encrypted) { /* it had asked itself, and that is done by now */
        subscribe();
        return;
    }
    const int rc = ble_gap_security_initiate(s_conn);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        failed("it wants to be paired and pairing would not start", rc);
    }
}

/*
 * A telephone or a computer that plays the keyboard keeps the link when its
 * program is closed: only the service goes, and what was held would sound for
 * ever (27 Dec 2026, Windows).  It says so to whoever asked to be told.  A real
 * keyboard mostly has no such characteristic, and nothing here is an error.
 */
static int changed_cb(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_chr *c, void *arg)
{
    static const uint8_t on[2] = { 2, 0 }; /* indications */
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (e->status == 0) {
        s_changed = c->val_handle;
    } else if (s_changed != 0u) {
        /* the descriptor is the only one it has, and follows the value */
        (void)ble_gattc_write_flat(conn, (uint16_t)(s_changed + 1u), on, sizeof(on), NULL, NULL);
    }
    return 0;
}

static int cccd_cb(uint16_t conn, const struct ble_gatt_error *e, struct ble_gatt_attr *a, void *arg)
{
    (void)a;
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (wants_pairing(e->status) && !s_paired) {
        pair();
    } else if (e->status != 0) {
        failed("it would not turn its notes on", e->status);
    } else {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(conn, &d) == 0) {
            s_interval_us = d.conn_itvl * 1250u;
            s_encrypted = d.sec_state.encrypted;
        }
        ble_npl_callout_stop(&s_co);
        sm_restore();
        s_why = "";
        s_tries = 0;
        s_state = AG_BLEMIDI_OPEN;
        (void)ble_gattc_disc_chrs_by_uuid(conn, 1, 0xffff, BLE_UUID16_DECLARE(0x2a05), changed_cb, NULL);
        ESP_LOGI(TAG, "connected, a packet every %u us at most", (unsigned)s_interval_us);
    }
    return 0;
}

static void subscribe(void)
{
    static const uint8_t on[2] = { 1, 0 };
    if (!s_told) { /* before the first note */
        char name[sizeof(s_name)];
        portENTER_CRITICAL(&s_mux);
        memcpy(name, s_name, sizeof(name));
        portEXIT_CRITICAL(&s_mux);
        s_told = true;
        say(AG_MIDI_ATTACH, (const uint8_t *)name, (uint32_t)strlen(name));
    }
    const int rc = ble_gattc_write_flat(s_conn, s_cccd, on, sizeof(on), cccd_cb, NULL);
    if (rc != 0) {
        failed("the notes could not be asked for", rc);
    }
}

/* Its value is empty and nobody wants it: a refusal is what this is for. */
static int read_cb(uint16_t conn, const struct ble_gatt_error *e, struct ble_gatt_attr *a, void *arg)
{
    (void)a;
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (wants_pairing(e->status) && !s_paired) {
        pair();
    } else {
        subscribe();
    }
    return 0;
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *e, uint16_t val, const struct ble_gatt_dsc *d, void *arg)
{
    (void)val;
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (e->status == 0) {
        if (s_cccd == 0u && ble_uuid_u16(&d->uuid.u) == 0x2902u) {
            s_cccd = d->handle;
        }
    } else if (s_cccd == 0u) {
        failed("its notes cannot be subscribed to", e->status);
    } else if (ble_gattc_read(conn, s_val, read_cb, NULL) != 0) {
        subscribe();
    }
    return 0;
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_chr *c, void *arg)
{
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (e->status == 0) {
        s_val = c->val_handle;
        s_takes = (c->properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP) != 0;
        return 0;
    }
    if (s_val == 0u) {
        failed("it has no notes to give", e->status);
        return 0;
    }
    const int rc = ble_gattc_disc_all_dscs(conn, s_val, s_end, dsc_cb, NULL);
    if (rc != 0) {
        failed("its notes cannot be subscribed to", rc);
    }
    return 0;
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_svc *s, void *arg)
{
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    if (e->status == 0) {
        s_val = s->start_handle; /* until the search is over */
        s_end = s->end_handle;
        return 0;
    }
    const uint16_t start = s_val;
    s_val = 0u;
    const int rc = start == 0u ? e->status : ble_gattc_disc_chrs_by_uuid(conn, start, s_end, &k_notes.u, chr_cb, NULL);
    if (start == 0u) {
        failed("this is not a musical keyboard: it has no BLE-MIDI service", rc);
    } else if (rc != 0) {
        failed("it could not be searched", rc);
    }
    return 0;
}

static int mtu_cb(uint16_t conn, const struct ble_gatt_error *e, uint16_t mtu, void *arg)
{
    (void)e; /* one that will not talk about it keeps the smallest */
    (void)mtu;
    (void)arg;
    if (conn != s_conn) {
        return 0;
    }
    const int rc = ble_gattc_disc_svc_by_uuid(conn, &k_service.u, svc_cb, NULL);
    if (rc != 0) {
        failed("it could not be searched", rc);
    }
    return 0;
}

static void linked(uint16_t conn)
{
    s_conn = conn;
    s_val = s_end = s_cccd = s_changed = 0u;
    s_paired = s_encrypted = s_takes = false;
    s_dropped = 0;
    s_packets = 0u;
    if (s_packet == NULL) {
        s_packet = heap_caps_malloc_prefer(PACKET, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
    }
    if (s_packet == NULL) {
        failed("no memory for it", 0);
        return;
    }
    sm_ours();
    again(SETUP_MS);
    if (ble_gattc_exchange_mtu(conn, mtu_cb, NULL) != 0) {
        (void)mtu_cb(conn, NULL, 0, NULL);
    }
}

static void unlinked(int reason)
{
    if (s_conn == NONE) {
        return;
    }
    s_conn = NONE;
    sm_restore();
    if (s_told) {
        s_told = false;
        say(AG_MIDI_GONE, NULL, 0);
    }
    heap_caps_free(s_packet);
    s_packet = NULL;
    if (s_dropped == 0) {
        if (s_state == AG_BLEMIDI_OPENING) {
            s_tries++;
            s_why = "it hung up";
        }
        ESP_LOGI(TAG, "disconnected (%d)", reason);
    }
    s_state = AG_BLEMIDI_LOOKING;
    s_eager = true;
    if (s_up) {
        /* at once after a break; slower and slower after failures */
        again(s_tries == 0u ? 100u : s_tries < 6u ? 500u << s_tries : 30000u);
    }
}

/* ---- looking for it ------------------------------------------------------ */

/* Is this the one?  By address; or, for a device whose address is private and
 * so has changed since, by name. */
static bool is_it(const struct ble_gap_disc_desc *d)
{
    ble_addr_t a;
    char       name[sizeof(s_name)];
    portENTER_CRITICAL(&s_mux);
    a = s_addr;
    memcpy(name, s_name, sizeof(name));
    portEXIT_CRITICAL(&s_mux);
    if (memcmp(a.val, d->addr.val, 6) == 0) {
        return true;
    }
    const bool changes = (a.type & 1u) != 0u && (a.val[5] & 0xC0u) != 0xC0u;
    if (!changes || name[0] == '\0') {
        return false;
    }
    struct ble_hs_adv_fields f;
    return ble_hs_adv_parse_fields(&f, d->data, d->length_data) == 0 && f.name != NULL &&
           f.name_len == strlen(name) && memcmp(f.name, name, f.name_len) == 0;
}

static void connect_to(const ble_addr_t *peer)
{
    /* Seven and a half to fifteen milliseconds between the times it may speak,
     * and two seconds of silence to be given up on: its held notes sound until
     * then. */
    const struct ble_gap_conn_params p = {
        .scan_itvl = 0x60, .scan_window = 0x60,
        .itvl_min = 6, .itvl_max = 12, .latency = 0, .supervision_timeout = 200,
        .min_ce_len = 0, .max_ce_len = 0,
    };
    uint8_t own = 0;
    int     rc = ble_hs_id_infer_auto(0, &own);
    if (rc == 0) {
        s_connecting = true;
        s_state = AG_BLEMIDI_OPENING;
        rc = ble_gap_connect(own, peer, 6000, &p, gap_cb, NULL);
    }
    if (rc != 0) {
        s_connecting = false;
        s_state = AG_BLEMIDI_LOOKING;
        failed("the connection could not be started", rc);
        again(1000);
    }
}

static int gap_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
        const uint8_t kind = ev->disc.event_type;
        if (s_state != AG_BLEMIDI_LOOKING || !s_wanted || s_new_wish || atomic_load(&s_yield) != 0 ||
            kind == BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND || kind == BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND || !is_it(&ev->disc)) {
            break;
        }
        const ble_addr_t peer = ev->disc.addr;
        (void)ble_gap_disc_cancel();
        connect_to(&peer);
        break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        s_eager = false;
        again(50);
        break;
    case BLE_GAP_EVENT_CONNECT:
        s_connecting = false;
        if (ev->connect.status == 0) {
            linked(ev->connect.conn_handle);
        } else {
            s_state = AG_BLEMIDI_LOOKING;
            if (atomic_load(&s_yield) == 0 && !s_new_wish) {
                failed("it did not answer", ev->connect.status);
            }
            again(500);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        unlinked(ev->disconnect.reason);
        break;
    case BLE_GAP_EVENT_CONN_UPDATE: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->conn_update.conn_handle, &d) == 0) {
            s_interval_us = d.conn_itvl * 1250u;
        }
        break;
    }
    case BLE_GAP_EVENT_ENC_CHANGE:
        s_encrypted = ev->enc_change.status == 0;
        if (s_state != AG_BLEMIDI_OPENING || !s_paired) {
            break; /* it asked for this itself, and nothing waits on it */
        }
        if (ev->enc_change.status == 0) {
            subscribe();
            break;
        }
        {
            /* A key one of the two no longer has: start from nothing next time. */
            struct ble_gap_conn_desc d;
            if (ble_gap_conn_find(ev->enc_change.conn_handle, &d) == 0) {
                (void)ble_store_util_delete_peer(&d.peer_id_addr);
            }
        }
        failed("pairing failed", ev->enc_change.status);
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) {
            (void)ble_store_util_delete_peer(&d.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
        uint16_t n = 0;
        if (s_changed != 0u && ev->notify_rx.attr_handle == s_changed) {
            uint8_t h[4]; /* the first and the last handle of what changed */
            if (os_mbuf_copydata(ev->notify_rx.om, 0, sizeof(h), h) == 0 &&
                (h[0] | h[1] << 8) <= s_val && s_val <= (h[2] | h[3] << 8)) {
                failed("its program was closed", 0);
            }
            break;
        }
        if (ev->notify_rx.attr_handle != s_val || s_packet == NULL) {
            break;
        }
        s_packets++;
        if (ble_hs_mbuf_to_flat(ev->notify_rx.om, s_packet, PACKET, &n) == 0) {
            say(AG_MIDI_DATA, s_packet, n);
        } else {
            say(AG_MIDI_LOST, NULL, 0); /* longer than an attribute can be */
        }
        break;
    }
    default:
        break;
    }
    return 0;
}

/* The callout: does whatever is to be done next. */
static void step(struct ble_npl_event *ev)
{
    (void)ev;
    if (!s_up) {
        return;
    }
    if (s_new_wish) {
        if (s_conn != NONE) {
            s_dropped = -1;
            if (ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM) != 0) {
                unlinked(0);
            }
            again(200); /* the disconnection comes first */
            return;
        }
        if (s_connecting) {
            (void)ble_gap_conn_cancel();
            again(100);
            return;
        }
        if (s_state == AG_BLEMIDI_LOOKING) {
            (void)ble_gap_disc_cancel();
        }
        s_new_wish = false;
        s_eager = true;
        s_tries = 0;
        s_why = "";
        s_state = AG_BLEMIDI_OFF;
    }
    if (!s_wanted) {
        s_state = AG_BLEMIDI_OFF;
        return;
    }
    if (s_conn != NONE) {
        if (s_state == AG_BLEMIDI_OPENING) {
            failed("it took too long", 0);
        }
        return;
    }
    if (s_connecting || atomic_load(&s_yield) != 0) {
        return; /* its end, or yield(false), comes back here */
    }
    if (!ble_hs_synced()) {
        again(100);
        return;
    }
    s_state = AG_BLEMIDI_LOOKING;
    if (ble_gap_disc_active()) {
        again(1000);
        return;
    }
    uint8_t                         own = 0;
    const struct ble_gap_disc_params p = {
        .itvl = 160, .window = s_eager ? 80 : 32, /* 100 ms: 50, or 20 */
        .passive = 0, .filter_duplicates = 1,
    };
    if (ble_hs_id_infer_auto(0, &own) != 0 ||
        ble_gap_disc(own, s_eager ? EAGER_MS : BLE_HS_FOREVER, &p, gap_cb, NULL) != 0) {
        again(1000);
    }
}

/* ---- notes to it --------------------------------------------------------- */

uint32_t ag_port_blemidi_room(void)
{
    const uint16_t conn = s_conn;
    if (s_state != AG_BLEMIDI_OPEN || conn == NONE || !s_takes) {
        return 0u;
    }
    const uint16_t mtu = ble_att_mtu(conn);
    return mtu > 3u ? mtu - 3u : 0u;
}

ag_err_t ag_port_blemidi_send(const uint8_t *data, uint32_t len)
{
    const uint16_t conn = s_conn;
    if (s_state != AG_BLEMIDI_OPEN || conn == NONE || !s_takes) {
        return -AG_ENODEV;
    }
    return ble_gattc_write_no_rsp_flat(conn, s_val, data, (uint16_t)len) == 0 ? AG_OK : -AG_EIO;
}

/* ---- from bt_hw.c -------------------------------------------------------- */

void ag_blemidi_up(void)
{
    if (s_up) {
        return;
    }
    memset(&s_co, 0, sizeof(s_co));
    ble_npl_callout_init(&s_co, nimble_port_get_dflt_eventq(), step, NULL);
    s_state = AG_BLEMIDI_OFF;
    s_connecting = false;
    s_conn = NONE;
    s_eager = true;
    s_tries = 0;
    s_why = "";
    s_up = true;
    if (s_wanted) {
        again(10);
    }
}

void ag_blemidi_down(void)
{
    if (!s_up) {
        return;
    }
    if (s_conn != NONE) { /* politely, so that it advertises again at once */
        s_dropped = -1;
        (void)ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        for (int i = 0; i < 25 && s_conn != NONE; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    s_up = false;
    if (s_connecting) {
        (void)ble_gap_conn_cancel();
    }
    (void)ble_gap_disc_cancel();
    ble_npl_callout_stop(&s_co);
}

/* After the host has stopped: nothing of ours runs any more. */
void ag_blemidi_ended(void)
{
    if (s_co.co != NULL) {
        ble_npl_callout_deinit(&s_co);
        s_co.co = NULL;
    }
    unlinked(0);
    s_state = AG_BLEMIDI_OFF;
}

void ag_blemidi_yield(bool on)
{
    if (!on) {
        if (atomic_fetch_sub(&s_yield, 1) == 1 && s_up && s_wanted) {
            again(50);
        }
        return;
    }
    atomic_fetch_add(&s_yield, 1);
    if (!s_up || !s_wanted) {
        return;
    }
    for (int i = 0; i < 50; i++) { /* a step may be on its way past the check */
        if (s_connecting) {
            (void)ble_gap_conn_cancel();
        } else if (ble_gap_disc_active()) {
            (void)ble_gap_disc_cancel();
        } else if (i > 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* ---- the contract -------------------------------------------------------- */

void ag_port_blemidi_on_event(ag_port_midi_fn fn) { s_fn = fn; }

void ag_port_blemidi_want(const uint8_t addr[6], int addr_type, const char *name)
{
    portENTER_CRITICAL(&s_mux);
    s_wanted = addr != NULL;
    if (addr != NULL) {
        s_addr.type = (uint8_t)addr_type;
        memcpy(s_addr.val, addr, 6);
        memset(s_name, 0, sizeof(s_name));
        for (uint32_t i = 0; name != NULL && name[i] != '\0' && i + 1u < sizeof(s_name); i++) {
            s_name[i] = name[i];
        }
    }
    s_why = "";
    s_tries = 0;
    s_new_wish = true;
    portEXIT_CRITICAL(&s_mux);
    if (s_up) {
        again(0);
    }
}

void ag_port_blemidi_status(ag_port_blemidi_status_t *o)
{
    memset(o, 0, sizeof(*o));
    portENTER_CRITICAL(&s_mux);
    o->wanted = s_wanted;
    memcpy(o->addr, s_addr.val, 6);
    o->addr_type = s_addr.type;
    portEXIT_CRITICAL(&s_mux);
    /* OFF with the radio up is waiting for it: bt_hw.c is connecting something. */
    o->state = s_up && s_wanted && (s_new_wish || s_state == AG_BLEMIDI_OFF) ? AG_BLEMIDI_LOOKING : s_state;
    o->packets = s_packets;
    o->interval_us = s_interval_us;
    o->encrypted = s_encrypted;
    o->output = s_takes;
    o->tries = s_tries;
    o->why = s_why;
}

/* ---- the scan ------------------------------------------------------------ */

typedef struct {
    ag_port_ble_dev_t d;
    bool              midi;
} seen_t;

#define SEEN 24
static seen_t           *s_seen; /* while a scan runs */
static volatile uint32_t s_seen_n;
static volatile bool     s_scan_over;

static int scan_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        s_scan_over = true;
        return 0;
    }
    struct ble_hs_adv_fields f;
    if (ev->type != BLE_GAP_EVENT_DISC || s_scan_over ||
        ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) != 0) {
        return 0;
    }
    bool midi = false;
    for (int i = 0; i < f.num_uuids128; i++) {
        midi = midi || ble_uuid_cmp(&f.uuids128[i].u, &k_service.u) == 0;
    }
    /* The service and the name may come in different packets, in either order,
     * so a named device is kept too, and only ones with the service are shown. */
    seen_t *s = NULL;
    for (uint32_t i = 0; i < s_seen_n && s == NULL; i++) {
        s = memcmp(s_seen[i].d.addr, ev->disc.addr.val, 6) == 0 ? &s_seen[i] : NULL;
    }
    if (s == NULL) {
        if (!midi && f.name_len == 0u) {
            return 0;
        }
        if (s_seen_n < SEEN) {
            s = &s_seen[s_seen_n];
        } else {
            for (uint32_t i = 0; i < SEEN && midi && s == NULL; i++) {
                s = s_seen[i].midi ? NULL : &s_seen[i];
            }
            if (s == NULL) {
                return 0;
            }
        }
        memset(s, 0, sizeof(*s));
        memcpy(s->d.addr, ev->disc.addr.val, 6);
        s->d.addr_type = ev->disc.addr.type;
        s_seen_n += s_seen_n < SEEN;
    }
    s->midi = s->midi || midi;
    s->d.rssi = ev->disc.rssi;
    if (f.name != NULL && f.name_len != 0u) {
        const uint32_t n = f.name_len < AG_BLE_NAME_MAX ? f.name_len : AG_BLE_NAME_MAX;
        memset(s->d.name, 0, sizeof(s->d.name));
        memcpy(s->d.name, f.name, n);
    }
    return 0;
}

ag_err_t ag_port_blemidi_scan(ag_port_ble_dev_t *out, uint32_t max, uint32_t *found, uint32_t seconds)
{
    *found = 0;
    if (!s_up) {
        return -AG_ENODEV;
    }
    if (s_seen != NULL) {
        return -AG_EBUSY;
    }
    for (int i = 0; i < 250 && !ble_hs_synced(); i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    seen_t *mem = heap_caps_calloc_prefer(SEEN, sizeof(seen_t), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
    if (mem == NULL) {
        return -AG_ENOMEM;
    }
    s_seen = mem;
    s_seen_n = 0;
    s_scan_over = false;
    ag_blemidi_yield(true);
    const struct ble_gap_disc_params p = { .itvl = 0, .window = 0, .passive = 0, .filter_duplicates = 0 };
    uint8_t                          own = 0;
    ag_err_t                         err = AG_OK;
    if (ble_hs_id_infer_auto(0, &own) != 0 ||
        ble_gap_disc(own, (int32_t)(seconds * 1000u), &p, scan_cb, NULL) != 0) {
        err = -AG_EBUSY; /* another scan has the radio, or a connection does */
    } else {
        for (uint32_t i = 0; i < seconds * 50u + 50u && !s_scan_over; i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        (void)ble_gap_disc_cancel();
        s_scan_over = true;
        vTaskDelay(pdMS_TO_TICKS(20)); /* the last callback out of the list */
        for (uint32_t i = 0; i < s_seen_n; i++) {
            if (mem[i].midi) {
                if (*found < max) {
                    out[*found] = mem[i].d;
                }
                (*found)++;
            }
        }
    }
    ag_blemidi_yield(false);
    s_seen = NULL;
    heap_caps_free(mem);
    return err;
}

#endif /* AG_PORT_HAS_BLE_CENTRAL */
