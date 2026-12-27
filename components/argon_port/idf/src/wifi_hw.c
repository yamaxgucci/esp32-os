/*
 * ArgonOS port: ESP-IDF - the radio.
 *
 * Station mode only, and that is not a limitation being apologised for: an
 * access point is a service a machine offers, and this is a machine that
 * joins one so that the network exists at all.  Everything above here sees
 * ag_port_net_* and cannot tell what the interface is made of.
 *
 * The link half of ag_port_net_start lives in net_hw.c and dispatches here
 * when this backend is built.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_NET_WIFI) && CONFIG_ARGON_NET_WIFI

#include <argon/port/net.h>
#include <argon/port/sdr.h>
#include <argon/port/wifi.h>

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if AG_PORT_WIFI_HAS_AP
#include "lwip/inet.h" /* ntohl, for the point's own address in ap_status */
#endif

#include "net_hw.h"

#if defined(CONFIG_ARGON_USB_NET) && CONFIG_ARGON_USB_NET
#include "esp_private/wifi.h" /* the station's frames, raw, for usbnet_hw.c */
#include "esp_wifi_netif.h"
#include "wifi_divert.h"
#define AG_WIFI_DIVERT 1
#else
#define AG_WIFI_DIVERT 0
#endif

/* What the radio is doing, kept here because nothing above wants to know. */
static volatile ag_wifi_state_t s_state = AG_WIFI_OFF;
static char                     s_ssid[AG_WIFI_SSID_MAX + 1];
static char                     s_pass[AG_WIFI_PASS_MAX + 1];
static volatile uint32_t        s_attempts;
static volatile int             s_last_reason;
static volatile bool            s_scanning;
static volatile bool            s_want_join;
/* One particular access point, when the caller named one.  Kept because the
 * retry has to ask for the same thing the first attempt did. */
static uint8_t                  s_bssid[6];
static volatile bool            s_bssid_set;
/* Set while a deliberate change of network or access point is under way, so
 * that the disconnect it starts is not treated as one to recover from. */
static volatile bool            s_switching;
static esp_netif_t             *s_sta_netif;

#if AG_PORT_WIFI_HAS_AP
/*
 * The access point half.  Its netif is made the first time a point is asked
 * for and given back when the last one stops, because it is the netif and its
 * DHCP server that cost the memory - the code is free once the radio is linked.
 */
static esp_netif_t     *s_ap_netif;
static volatile bool    s_ap_on;
static char             s_ap_ssid[AG_WIFI_SSID_MAX + 1];
/*
 * The key as well, which nothing needed until the point had to be put back up
 * without being asked.  Raising it applies the mode; a mode is not a network,
 * and a point restored without its configuration comes back nameless and open
 * or does not come back at all.  Kept in RAM only, like the station's.
 */
static char             s_ap_pass[AG_WIFI_PASS_MAX + 1];
static volatile uint8_t s_ap_channel;
static volatile bool    s_ap_hidden;
static volatile bool    s_ap_secured;
static volatile uint32_t s_ap_clients;
/* Set by the driver's own AP_START/AP_STOP events - see the handler. */
static volatile bool    s_ap_air;
/*
 * When the point was last configured, in microseconds.
 *
 * Not a flag: the driver's stop arrives from the event loop well after
 * set_config has returned, so a flag held across the call is already clear
 * when the event lands - the first build of this answered its own
 * reconfiguration with "nobody asked for that" at every boot.  A second of
 * grace covers the asynchrony without covering a real failure, which happens
 * minutes or hours in.
 */
static volatile int64_t s_ap_touched_us;

/*
 * The mode the one radio must be in for what is wanted right now.  There is a
 * single transceiver, so "station" and "access point" are not two devices to
 * turn on independently - they are one device told to do one thing, the other,
 * or both, and every place that changes what is wanted has to say so here.
 */
static wifi_mode_t desired_mode(void)
{
    if (s_ap_on && s_want_join) {
        return WIFI_MODE_APSTA;
    }
    if (s_ap_on) {
        return WIFI_MODE_AP;
    }
    return WIFI_MODE_STA;
}

/*
 * Set by the board before the point goes up; 0 means the driver's default.
 * See ag_port_wifi_ap_tune in the contract for why an audio board cares.
 */
static int s_ap_beacon_ms;
static int s_ap_tx_qdbm;

void ag_port_wifi_ap_tune(int beacon_ms, int tx_quarter_dbm)
{
    s_ap_beacon_ms = (beacon_ms >= 100 && beacon_ms <= 60000) ? beacon_ms : 0;
    s_ap_tx_qdbm = (tx_quarter_dbm >= 8 && tx_quarter_dbm <= 80)
                       ? tx_quarter_dbm
                       : 0;
}

ag_err_t ag_port_wifi_tx_power_set(int quarter_dbm)
{
    if (quarter_dbm < 8 || quarter_dbm > 80) {
        return -AG_EINVAL;
    }
    const esp_err_t e = esp_wifi_set_max_tx_power((int8_t)quarter_dbm);
    if (e == ESP_ERR_WIFI_NOT_INIT || e == ESP_ERR_WIFI_NOT_STARTED) {
        return -AG_ENODEV;
    }
    return (e == ESP_OK) ? AG_OK : -AG_EIO;
}

ag_err_t ag_port_wifi_tx_power_get(int *quarter_dbm)
{
    if (quarter_dbm == NULL) {
        return -AG_EINVAL;
    }
    int8_t         q = 0;
    const esp_err_t e = esp_wifi_get_max_tx_power(&q);
    if (e == ESP_ERR_WIFI_NOT_INIT || e == ESP_ERR_WIFI_NOT_STARTED) {
        return -AG_ENODEV;
    }
    if (e != ESP_OK) {
        return -AG_EIO;
    }
    *quarter_dbm = (int)q;
    return AG_OK;
}

#if defined(CONFIG_LWIP_IPV4_NAPT) && CONFIG_LWIP_IPV4_NAPT
/* True once the point is translating, so it is not set up twice. */
static bool s_sharing;

/*
 * What the board reaches as a station, its own clients reach through it.
 *
 * A point that hands out addresses and names itself the gateway is promising a
 * way out.  Without this there is none: a phone checks, finds the promise
 * empty, and goes back to its mobile data - and the board's own address stops
 * existing for that phone's browser, which is exactly the fault this was
 * written for.  A laptop, which does not care about the promise, could fetch
 * the page from the same point at the same moment.
 *
 * Two halves, and both are needed.  The translation is what lets a packet from
 * 192.168.4.x leave by the station; the name server is what lets the client
 * ask for a host at all, and a client with a gateway and no resolver looks
 * exactly as broken as one with neither.  The DHCP server has to be stopped to
 * be told, so this runs when the station's address arrives rather than on
 * every packet.
 */
static void share_the_way_out(void)
{
    if (s_ap_netif == NULL || s_sta_netif == NULL || s_sharing) {
        return;
    }
    esp_netif_ip_info_t sta;
    if (esp_netif_get_ip_info(s_sta_netif, &sta) != ESP_OK || sta.ip.addr == 0) {
        return; /* nothing to share yet */
    }

    esp_netif_dns_info_t dns;
    memset(&dns, 0, sizeof(dns));
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
        dns.ip.u_addr.ip4.addr != 0) {
        /* OFFER_DNS, not 1: 1 is OFFER_ROUTER, and asking for the router
         * again leaves the clients with a gateway and no resolver - which is
         * exactly what a phone reads as a network that does not work. */
        uint8_t offer = 0x02;
        (void)esp_netif_dhcps_stop(s_ap_netif);
        (void)esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
        (void)esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                     ESP_NETIF_DOMAIN_NAME_SERVER, &offer,
                                     sizeof(offer));
        (void)esp_netif_dhcps_start(s_ap_netif);
    }

    const esp_err_t err = esp_netif_napt_enable(s_ap_netif);
    if (err != ESP_OK) {
        ESP_LOGW("wifi.ap", "no way out for the point's clients (%d)",
                 (int)err);
        return;
    }
    s_sharing = true;
    ESP_LOGW("wifi.ap", "the point passes traffic on through %u.%u.%u.%u",
             (unsigned)(sta.ip.addr & 0xffu),
             (unsigned)((sta.ip.addr >> 8) & 0xffu),
             (unsigned)((sta.ip.addr >> 16) & 0xffu),
             (unsigned)((sta.ip.addr >> 24) & 0xffu));
}

static void stop_sharing(void)
{
    if (s_sharing && s_ap_netif != NULL) {
        (void)esp_netif_napt_disable(s_ap_netif);
    }
    s_sharing = false;
}
#else
static void share_the_way_out(void) {}
static void stop_sharing(void) {}
#endif

#if AG_WIFI_DIVERT
/*
 * The station's frames lent to a computer at the end of a USB cable
 * (usbnet_hw.c).  While lent, this board's own IP stack hears nothing on the
 * station: the computer uses the station's MAC address as its own, and two
 * stacks behind one address would be one lease from the router for both.
 *
 * The driver keeps one receive callback per interface, and the netif's default
 * handler puts its own back on every association - so the divert is applied
 * again on STA_CONNECTED, from on_wifi_event, which runs after the default
 * handlers (they are registered for that one event, it for any; esp_event
 * calls the specific ones first).
 */
static volatile ag_port_wifi_frame_fn s_divert_frame;
static volatile ag_port_wifi_link_fn  s_divert_link;
static volatile bool                  s_divert_on; /* lent right now      */

static esp_err_t divert_rx(void *buffer, uint16_t len, void *eb)
{
    const ag_port_wifi_frame_fn fn = s_divert_frame;
    if (fn == NULL) {
        /* Given back between the driver's call and this one: the netif's. */
        if (s_sta_netif != NULL) {
            return esp_netif_receive(s_sta_netif, buffer, len, eb);
        }
    } else {
        fn(buffer, len);
    }
    esp_wifi_internal_free_rx_buffer(eb);
    return ESP_OK;
}

static void divert_apply(void)
{
    if (s_divert_frame != NULL) {
        (void)esp_wifi_internal_reg_rxcb(WIFI_IF_STA, divert_rx);
    } else if (s_sta_netif != NULL) {
        (void)esp_wifi_register_if_rxcb(esp_netif_get_io_driver(s_sta_netif),
                                        esp_netif_receive, s_sta_netif);
    }
}

static bool sta_associated(void)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

ag_err_t ag_port_wifi_sta_divert(ag_port_wifi_frame_fn frame,
                                 ag_port_wifi_link_fn link)
{
    if (frame != NULL && (s_state == AG_WIFI_OFF || s_sta_netif == NULL)) {
        return -AG_ENODEV;
    }
    s_divert_link = link;
    s_divert_frame = frame;
    s_divert_on = (frame != NULL);
    if (s_state != AG_WIFI_OFF) {
        divert_apply();
    }
    if (link != NULL) {
        link(s_state != AG_WIFI_OFF && sta_associated());
    }
    return AG_OK;
}

ag_err_t ag_port_wifi_sta_send(const void *frame, uint16_t len)
{
    if (frame == NULL || len < 14u) {
        return -AG_EINVAL;
    }
    if (s_state != AG_WIFI_JOINED) {
        return -AG_ENODEV;
    }
    const int rc = esp_wifi_internal_tx(WIFI_IF_STA, (void *)frame, len);
    if (rc == ESP_OK) {
        return AG_OK;
    }
    return (rc == ESP_ERR_NO_MEM || rc == ESP_ERR_WIFI_TX_DISALLOW)
               ? -AG_EAGAIN
               : -AG_EIO;
}

static void divert_link(bool up)
{
    const ag_port_wifi_link_fn fn = s_divert_link;
    if (fn != NULL) {
        fn(up);
    }
}
#else
static const bool s_divert_on = false;
static void divert_apply(void) {}
static void divert_link(bool up) { (void)up; }
#endif

static void on_sta_got_ip(void *arg, esp_event_base_t base, int32_t id,
                          void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    share_the_way_out();
}

static esp_err_t apply_mode(void) { return esp_wifi_set_mode(desired_mode()); }

/*
 * The point as it was last asked for, applied to the driver again.
 *
 * Used by ap_start and by the recovery in the event handler, so that "put it
 * back" means the same thing in both places - the name, the key, the channel
 * and the rest, not merely a radio mode with nothing behind it.
 */
static esp_err_t apply_ap_config(void)
{
    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));

    const size_t sl = strnlen(s_ap_ssid, sizeof(cfg.ap.ssid));
    memcpy(cfg.ap.ssid, s_ap_ssid, sl);
    cfg.ap.ssid_len = (uint8_t)sl;
    cfg.ap.channel = (s_ap_channel == 0u) ? 1u : s_ap_channel;
    cfg.ap.ssid_hidden = s_ap_hidden ? 1 : 0;
    cfg.ap.max_connection = 4;
    if (s_ap_beacon_ms > 0) {
        cfg.ap.beacon_interval = (uint16_t)s_ap_beacon_ms;
    }

    const size_t pl = strnlen(s_ap_pass, sizeof(cfg.ap.password));
    if (pl > 0u) {
        memcpy(cfg.ap.password, s_ap_pass, pl);
        cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        cfg.ap.authmode = WIFI_AUTH_OPEN;
    }
    return esp_wifi_set_config(WIFI_IF_AP, &cfg);
}
#endif /* AG_PORT_WIFI_HAS_AP */

static ag_wifi_auth_t map_auth(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:            return AG_WIFI_OPEN;
    case WIFI_AUTH_WEP:             return AG_WIFI_WEP;
    case WIFI_AUTH_WPA_PSK:         return AG_WIFI_WPA;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:    return AG_WIFI_WPA2;
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:   return AG_WIFI_WPA3;
    case WIFI_AUTH_WPA2_ENTERPRISE: return AG_WIFI_ENTERPRISE;
    default:                        return AG_WIFI_AUTH_OTHER;
    }
}

/*
 * Retrying is the port's job (see the contract in argon/port/wifi.h), and the
 * retry is immediate rather than backed off: the two reasons an association
 * fails on a board are a wrong key, which no delay will fix and which the
 * reason code names, and an access point that has not finished booting, which
 * a second attempt fixes.  What must not happen is a silent loop, so the count
 * is kept and status() reports it.
 */
static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id,
                          void *data)
{
    (void)arg;
    (void)base;

    switch (id) {
    case WIFI_EVENT_STA_START:
        s_state = s_want_join ? AG_WIFI_JOINING : AG_WIFI_IDLE;
        if (s_want_join) {
            s_attempts++;
            (void)esp_wifi_connect();
        }
        break;

    case WIFI_EVENT_STA_CONNECTED:
        s_state = AG_WIFI_JOINED;
        if (AG_WIFI_DIVERT && s_divert_on) {
            divert_apply(); /* the default handler just took the frames back */
            divert_link(true);
        }
        break;

    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *ev =
            (const wifi_event_sta_disconnected_t *)data;
        if (ev != NULL) {
            s_last_reason = ev->reason;
            /* The one number that says why a join failed - a wrong key, a
             * handshake that timed out (often RF or power), an AP that refused
             * the station - which the text status alone cannot tell apart. */
            ESP_LOGW("wifi.sta", "disconnected, reason %d, rssi %d",
                     (int)ev->reason, (int)ev->rssi);
        }
        ag_port_net_link_down();
        divert_link(false);
        if (s_want_join && !s_scanning && !s_switching) {
            s_state = AG_WIFI_JOINING;
            s_attempts++;
            (void)esp_wifi_connect();
        } else {
            s_state = AG_WIFI_IDLE;
        }
        break;
    }

#if AG_PORT_WIFI_HAS_AP
    /*
     * How many stations are on the point right now, kept by counting the ones
     * that join and leave rather than asking the driver each time status is
     * read.  The count is the one thing about a point that changes without
     * anyone here doing anything, so it is the one thing worth an event.
     */
    /*
     * Whether the point is actually on the air, which is not the same thing as
     * whether one was asked for.  A board insisting `wifi` showed "access point
     * ArgonOS, 192.168.4.1" while no phone in the room could see the network
     * cost most of a day: every record of the point existed - the flag, the
     * netif, the address, the DHCP server - and the only thing missing was the
     * radio, which nothing here was listening to.  The driver says so in an
     * event; now somebody hears it.
     */
    case WIFI_EVENT_AP_START:
        s_ap_air = true;
        ESP_LOGW("wifi.ap", "point on the air");
        break;

    case WIFI_EVENT_AP_STOP:
        s_ap_air = false;
        ESP_LOGW("wifi.ap", "point OFF the air");
        /*
         * If nobody here asked for that, put it back.
         *
         * A point configured in SYSTEM.CFG is the only way to reach this board
         * - there is no other network and no keyboard in the room - so it
         * going down is not a state to report, it is a state to leave.  It has
         * gone down repeatedly with every record of it still reading "up":
         * `wifi` printed the SSID, the channel and the address while no phone
         * could see anything, and only a reset or a by-hand `wifi ap` brought
         * it back.
         *
         * The second of grace is the difference between "it fell over" and "we
         * are in the middle of configuring it": setting the configuration of a
         * running point makes the driver stop and start it, and answering that
         * stop by starting it again would be a loop.
         *
         * This is not the cause - that is still unknown, and the raising/
         * on-the-air lines above are here to find it.  It is the board staying
         * reachable while it is looked for.
         */
        if (s_ap_on &&
            (esp_timer_get_time() - s_ap_touched_us) > 1000000) {
            ESP_LOGW("wifi.ap", "nobody asked for that; raising it again");
            s_ap_touched_us = esp_timer_get_time();
            (void)apply_mode();
            (void)apply_ap_config();
        }
        break;

    case WIFI_EVENT_AP_STACONNECTED:
        s_ap_clients++;
        break;

    case WIFI_EVENT_AP_STADISCONNECTED:
        if (s_ap_clients > 0) {
            s_ap_clients--;
        }
        break;
#endif

    default:
        break;
    }
}

ag_err_t ag_port_wifi_start(void)
{
    if (s_state != AG_WIFI_OFF) {
        return AG_OK;
    }

    if (ag_port_sdr_busy()) {
        return -AG_EBUSY; /* the receiver is listening to the band itself */
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        return -AG_ENOMEM;
    }
    ag_port_net_set_netif(s_sta_netif);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) {
        return -AG_ENOMEM;
    }

    (void)esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                     &on_wifi_event, NULL);
    /*
     * The station's address is what the point has to share, so the point's
     * side of that is set up when it arrives - see share_the_way_out.
     */
    (void)esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     &on_sta_got_ip, NULL);

    /*
     * The calibration data and the last network live in NVS by default.  The
     * first is worth keeping - it saves a second of every start - and the
     * second is not: this system decides what to join from its own config, and
     * a radio that remembers something else joins it before anyone has asked.
     */
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
        return -AG_EIO;
    }
    if (esp_wifi_start() != ESP_OK) {
        return -AG_EIO;
    }
    if (s_ap_tx_qdbm > 0) {
        (void)esp_wifi_set_max_tx_power((int8_t)s_ap_tx_qdbm);
    }

    /* ESP-IDF narrates association at INFO; the kernel prints its own line. */
    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("wifi_init", ESP_LOG_WARN);

    if (s_state == AG_WIFI_OFF) {
        s_state = AG_WIFI_IDLE;
    }
    /* Not inside the test above: the radio's start event may already have
     * moved the state on by now, and the responder was then left off. */
    ag_port_net_mdns_resume();
    return AG_OK;
}

/*
 * Off, and giving the memory back.
 *
 * This is what makes both radios possible on a chip that cannot afford both:
 * linked is cheap, running is not.  esp_wifi_deinit releases the buffers, the
 * task stacks and the driver state - about forty kilobytes - and what is left
 * is the code in flash, which costs no RAM at all.  The netif and the event
 * loop stay: they belong to whatever link is up next, and rebuilding them is
 * where the ordering bugs live.
 */
ag_err_t ag_port_wifi_stop(void)
{
    if (s_state == AG_WIFI_OFF) {
        return AG_OK;
    }
    s_want_join = false;
    s_ssid[0] = '\0';
    s_pass[0] = '\0';
    s_bssid_set = false;

#if AG_PORT_WIFI_HAS_AP
    /* The point goes down with the radio, or its netif would outlive the driver
     * that feeds it - a leak the next `wifi on` cannot undo. */
    s_ap_on = false;
    s_ap_clients = 0;
    s_ap_ssid[0] = '\0';
#endif

    (void)esp_wifi_disconnect();
    ag_port_net_link_down();
    divert_link(false); /* the divert itself stays: it is applied again on the
                         * next association, whatever netif that radio has */
    (void)esp_wifi_stop();
    if (esp_wifi_deinit() != ESP_OK) {
        return -AG_EIO;
    }
    if (s_sta_netif != NULL) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
        ag_port_net_set_netif(NULL);
    }
#if AG_PORT_WIFI_HAS_AP
    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
#endif

    s_state = AG_WIFI_OFF;
    s_attempts = 0;
    s_last_reason = 0;
    ag_port_net_mdns_pause();
    return AG_OK;
}

ag_err_t ag_port_wifi_scan(ag_port_wifi_ap_t *out, uint32_t max,
                           uint32_t *found)
{
    if (s_state == AG_WIFI_OFF) {
        return -AG_ENODEV;
    }
    if (s_scanning) {
        return -AG_EBUSY;
    }

    /*
     * Scanning while an association is in flight makes the radio leave the
     * channel it is trying to associate on, and the attempt fails with a
     * reason code that says nothing about the real cause.  So the attempts
     * are paused for the scan rather than the scan refused: a board retrying
     * a network that is gone retries for ever, and refusing meant it could
     * never be shown another one - the page on the USB wire (NETUSB.AXE)
     * listed no networks at exactly the moment it was opened to pick one
     * (21 Nov 2026).  s_scanning keeps the disconnect handler from
     * reconnecting; the retry resumes after the scan.
     */
    const bool paused = (s_state == AG_WIFI_JOINING);
    s_scanning = true;
    if (paused) {
        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(100)); /* let the attempt end */
    }
    const esp_err_t err = esp_wifi_scan_start(NULL, true); /* blocking */
    if (err != ESP_OK) {
        s_scanning = false;
        if (paused && s_want_join) {
            (void)esp_wifi_connect();
        }
        return -AG_EIO;
    }

    /*
     * How many first, records second, and in that order: fetching the records
     * releases the scan result list, so asking for the count afterwards
     * answers zero.  It looks exactly like a scan that found nothing, on a
     * desk surrounded by access points.
     */
    uint16_t total = 0;
    (void)esp_wifi_scan_get_ap_num(&total);
    if (found != NULL) {
        *found = total;
    }

    uint16_t got = (uint16_t)((max > 0xffffu) ? 0xffffu : max);
    wifi_ap_record_t recs[16];
    if (got > (uint16_t)(sizeof(recs) / sizeof(recs[0]))) {
        got = (uint16_t)(sizeof(recs) / sizeof(recs[0]));
    }
    if (esp_wifi_scan_get_ap_records(&got, recs) != ESP_OK) {
        s_scanning = false;
        if (paused && s_want_join) {
            (void)esp_wifi_connect();
        }
        return -AG_EIO;
    }

    for (uint16_t i = 0; i < got && i < max; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].ssid, recs[i].ssid, AG_WIFI_SSID_MAX);
        out[i].ssid[AG_WIFI_SSID_MAX] = '\0';
        memcpy(out[i].bssid, recs[i].bssid, sizeof(out[i].bssid));
        out[i].rssi = recs[i].rssi;
        out[i].channel = recs[i].primary;
        out[i].auth = map_auth(recs[i].authmode);
    }

    s_scanning = false;
    if (paused && s_want_join) {
        s_state = AG_WIFI_JOINING;
        s_attempts++;
        (void)esp_wifi_connect(); /* the retry, where it left off */
    }
    return AG_OK;
}

ag_err_t ag_port_wifi_connect(const char *ssid, const char *pass,
                              const uint8_t *bssid)
{
    if (s_state == AG_WIFI_OFF) {
        return -AG_ENODEV;
    }
    if (ssid == NULL || ssid[0] == '\0') {
        return -AG_EINVAL;
    }

    /*
     * Let go of the current access point first.
     *
     * The driver refuses outright otherwise - "sta is connected, disconnect
     * before connecting to new ap" - and the refusal is a log line, not an
     * error return, so from up here the command looks as if it worked and the
     * board stays where it was.  That is exactly how the first attempt at
     * pinning to a nearer access point did nothing at all.
     *
     * The disconnect this causes is ours, so the retry in the event handler is
     * held off until the new association has been asked for.
     */
    if (s_state == AG_WIFI_JOINED || s_state == AG_WIFI_JOINING) {
        s_switching = true;
        (void)esp_wifi_disconnect();
    }

#if AG_PORT_WIFI_HAS_AP
    /*
     * A point that is up stays up.  Joining a network while running one means
     * both at once, and the mode has to say so before the station is configured
     * below: ap_start with nothing joined left the radio in AP-only mode, and
     * setting a station config in that mode is setting a station the radio is
     * not in the mode to have.
     */
    if (s_ap_on) {
        (void)esp_wifi_set_mode(WIFI_MODE_APSTA);
    }
#endif

    /*
     * An empty key means "the one you already have", when the network is the
     * same one.  That is what makes it possible to change *which access point*
     * without the key being typed again - and on a board whose screen is in a
     * room with people in it, not typing it again is the point.
     *
     * Safe for an open network: there the radio has no key either, and an empty
     * one is what it keeps.
     */
    const bool same_net = (strcmp(s_ssid, ssid) == 0);
    const bool keep_key = same_net && (pass == NULL || pass[0] == '\0') &&
                          (s_pass[0] != '\0');

    snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
    if (!keep_key) {
        snprintf(s_pass, sizeof(s_pass), "%s", (pass != NULL) ? pass : "");
    }
    s_bssid_set = (bssid != NULL);
    if (bssid != NULL) {
        memcpy(s_bssid, bssid, sizeof(s_bssid));
    }

    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    /*
     * Copied, not printed into: these fields are exactly 32 and 64 bytes and
     * hold no terminator, so a name of the full length is a name and not an
     * overflow.  The struct was zeroed above, which is what ends a shorter one.
     */
    memcpy(cfg.sta.ssid, s_ssid, strnlen(s_ssid, sizeof(cfg.sta.ssid)));
    memcpy(cfg.sta.password, s_pass, strnlen(s_pass, sizeof(cfg.sta.password)));
    /*
     * Any authentication at all, including none.  Pinning a minimum here is a
     * policy decision, and the place for it is the network's own settings: a
     * board that refuses to join the network it was pointed at, without saying
     * why, is worse than one that joins an open network it was told to join.
     */
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    /*
     * Pinned or not.  With bssid_set the driver will associate with that one
     * access point and nothing else - including on every retry, which is the
     * point: a board pinned to the strong box next door must not drift back to
     * the weak one two rooms away the first time the link stutters.
     */
    if (s_bssid_set) {
        cfg.sta.bssid_set = true;
        memcpy(cfg.sta.bssid, s_bssid, sizeof(cfg.sta.bssid));
    }

    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        s_switching = false;
        return -AG_EINVAL;
    }

    s_want_join = true;
    s_attempts = 1;
    s_last_reason = 0;
    s_state = AG_WIFI_JOINING;

    const esp_err_t err = esp_wifi_connect();

    /*
     * The new attempt is in flight, so a disconnect from here on is a real one
     * and the handler may recover from it again.  A late event from the
     * disconnect above finds this clear and retries - which is harmless, since
     * what it retries is the configuration just installed.
     */
    s_switching = false;

    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        s_state = AG_WIFI_IDLE;
        s_want_join = false;
        return -AG_EIO;
    }
    return AG_OK;
}

ag_err_t ag_port_wifi_disconnect(void)
{
    s_bssid_set = false;
    if (s_state == AG_WIFI_OFF) {
        return -AG_ENODEV;
    }
    s_want_join = false;
    s_ssid[0] = '\0';
    s_pass[0] = '\0';
    (void)esp_wifi_disconnect();
    ag_port_net_link_down();
    s_state = AG_WIFI_IDLE;
    return AG_OK;
}

ag_err_t ag_port_wifi_status(ag_port_wifi_status_t *out)
{
    if (out == NULL) {
        return -AG_EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->state = s_state;
    out->attempts = s_attempts;
    out->last_reason = s_last_reason;
    snprintf(out->ssid, sizeof(out->ssid), "%s", s_ssid);
    out->pinned = s_bssid_set;

    if (s_state == AG_WIFI_JOINED) {
        wifi_ap_record_t rec;
        if (esp_wifi_sta_get_ap_info(&rec) == ESP_OK) {
            out->rssi = rec.rssi;
            out->channel = rec.primary;
            /* Which box answered, which is not the same question as which
             * network: two of them can share one name. */
            memcpy(out->bssid, rec.bssid, sizeof(out->bssid));
        }
    } else if (s_bssid_set) {
        memcpy(out->bssid, s_bssid, sizeof(out->bssid));
    }
    return AG_OK;
}

const char *ag_port_wifi_reason(int reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        return "wrong key, or the network refused this station";
    case WIFI_REASON_NO_AP_FOUND:
        return "no access point with that name is in range";
    case WIFI_REASON_ASSOC_LEAVE:
        return "left the network";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "the access point stopped answering";
    case 0:
        return "";
    default:
        return "the radio gave up";
    }
}

#if AG_PORT_WIFI_HAS_AP

/*
 * Turn the point on, or change what it is.
 *
 * Calling it again with a different name or key reconfigures the running point
 * rather than refusing: the netif is already there, the driver takes the new
 * config, and clients reassociate.  That is why the netif is kept between calls
 * and only the config is rewritten.
 */
ag_err_t ag_port_wifi_ap_start(const char *ssid, const char *pass,
                               uint8_t channel, bool hidden)
{
    if (s_state == AG_WIFI_OFF) {
        return -AG_ENODEV;
    }
    if (ssid == NULL || ssid[0] == '\0') {
        return -AG_EINVAL;
    }

    const size_t plen =
        (pass != NULL) ? strnlen(pass, AG_WIFI_PASS_MAX + 1u) : 0u;
    const bool secured = (plen > 0u);
    /*
     * Eight is WPA2's floor and sixty-three its ceiling.  A key of one to seven
     * characters is a mistake, not an open network, and turning it into one
     * silently is how a point meant to be private ends up not being.
     */
    if (secured && (plen < 8u || plen > AG_WIFI_PASS_MAX)) {
        return -AG_EINVAL;
    }

    const bool created_now = (s_ap_netif == NULL);
    if (created_now) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (s_ap_netif == NULL) {
            return -AG_ENOMEM;
        }
    }

    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    /* Copied, not printed: ssid is a fixed field with a separate length and no
     * terminator, exactly as the station side above. */
    const size_t sl = strnlen(ssid, sizeof(cfg.ap.ssid));
    memcpy(cfg.ap.ssid, ssid, sl);
    cfg.ap.ssid_len = (uint8_t)sl;
    cfg.ap.channel = (channel == 0u) ? 1u : channel;
    cfg.ap.ssid_hidden = hidden ? 1 : 0;
    /*
     * Four at once.  Every associated station is a lease and a receive window's
     * worth of memory in flight, and this chip has already been run out of heap
     * by a browser opening six sockets - a point that lets ten devices on is a
     * point that dies when they arrive.  Four is a phone, a laptop and room.
     */
    cfg.ap.max_connection = 4;
    if (secured) {
        memcpy(cfg.ap.password, pass, plen);
        cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    /*
     * Who asks, and how often.
     *
     * Setting the configuration of a point that is already up makes the driver
     * take it down and bring it back - which is the on/OFF/on in the log at
     * every boot - and a second caller therefore interrupts the first one's
     * network.  If the bring-back ever fails, the point stays down with every
     * record of it still saying "up".  That is the shape of the fault being
     * chased, so the callers get written down.
     */
    ESP_LOGW("wifi.ap", "raising %s (was %s)", ssid, s_ap_on ? "up" : "down");

    s_ap_on = true;
    s_ap_touched_us = esp_timer_get_time();
    if (apply_mode() != ESP_OK ||
        esp_wifi_set_config(WIFI_IF_AP, &cfg) != ESP_OK) {
        /* Undo cleanly: a half-started point that reports itself on is worse
         * than one that failed and said so. */
        s_ap_on = false;
        (void)apply_mode();
        if (created_now) {
            esp_netif_destroy_default_wifi(s_ap_netif);
            s_ap_netif = NULL;
        }
        return -AG_EIO;
    }

    /*
     * The transmitter's power, which until now was stored by ap_tune and
     * never applied on this path: only the station start set it, so
     * `ap.txpower` in SYSTEM.CFG did nothing at all for a board that only
     * raises a point.  That is not a small omission here - on the ESP32-A1S
     * the transmitter is audible in the codec's input, and the measured floor
     * runs from peak 416 at 19.5 dBm to 23 at 2, against 16 with the radio
     * off.  The board was being told to be quiet and staying loud.
     *
     * After set_config, because the radio applies it to the interface as it
     * stands.
     */
    if (s_ap_tx_qdbm > 0) {
        (void)esp_wifi_set_max_tx_power((int8_t)s_ap_tx_qdbm);
    }

    /* If the station was already joined when the point came up, its clients
     * can be given the way out at once rather than waiting for an address
     * that has already arrived. */
    share_the_way_out();

    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "%s", ssid);
    snprintf(s_ap_pass, sizeof(s_ap_pass), "%s", secured ? pass : "");
    s_ap_channel = cfg.ap.channel;
    s_ap_hidden = hidden;
    s_ap_secured = secured;
    s_ap_clients = 0;
    s_ap_touched_us = esp_timer_get_time();
    return AG_OK;
}

ag_err_t ag_port_wifi_ap_refresh(void)
{
    if (!s_ap_on) {
        return -AG_ENODEV;
    }
    /*
     * The same two calls ap_start makes, and the same grace window: applying
     * the configuration bounces the point, and the AP_STOP that follows is
     * ours rather than the failure the handler watches for.
     */
    s_ap_touched_us = esp_timer_get_time();
    if (apply_mode() != ESP_OK || apply_ap_config() != ESP_OK) {
        return -AG_EIO;
    }
    s_ap_touched_us = esp_timer_get_time();
    return AG_OK;
}

ag_err_t ag_port_wifi_ap_stop(void)
{
    if (!s_ap_on) {
        return AG_OK;
    }
    s_ap_on = false;
    stop_sharing(); /* before the interface it was translating for goes */
    (void)apply_mode(); /* back to station-only, or station if one is joined */

    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
    s_ap_clients = 0;
    s_ap_ssid[0] = '\0';
    return AG_OK;
}

ag_err_t ag_port_wifi_ap_status(ag_port_wifi_ap_status_t *out)
{
    if (out == NULL) {
        return -AG_EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->on = s_ap_on;
    if (!s_ap_on) {
        return AG_OK;
    }

    snprintf(out->ssid, sizeof(out->ssid), "%s", s_ap_ssid);
    out->hidden = s_ap_hidden;
    out->secured = s_ap_secured;

    /*
     * Asked, not counted.
     *
     * The count used to be kept here by adding on AP_STACONNECTED and
     * subtracting on AP_STADISCONNECTED, on the grounds that it is the one
     * thing about a point that changes by itself.  It drifts: a station that
     * leaves without saying so - a phone walking out of range, which is the
     * normal way a phone leaves - produces no event, and the number stays up
     * for ever.  It read "1 client" three times in one afternoon with nobody
     * connected and nothing in the air, which turned "is anyone on it?" into
     * another thing that needed checking rather than an answer.
     *
     * The driver knows.  The fallback is the old counter, for a port where it
     * does not.
     */
    wifi_sta_list_t sta;
    if (esp_wifi_ap_get_sta_list(&sta) == ESP_OK) {
        out->clients = (uint32_t)sta.num;
        s_ap_clients = out->clients;
    } else {
        out->clients = s_ap_clients;
    }

    /*
     * Say so when the two disagree.  Everything below is what was configured;
     * s_ap_air is what the radio reported.  A point that is recorded up and is
     * not transmitting looks, from every other line this prints, exactly like a
     * working one - so this is the line that makes "the board says it is up and
     * my phone cannot see it" a fact the board itself states.
     */
    if (s_ap_on && !s_ap_air) {
        ESP_LOGW("wifi.ap",
                 "%s is recorded up but the radio is not transmitting",
                 s_ap_ssid);
    }

    /*
     * And the mode the driver is actually in, which is the one thing left that
     * nothing here could see.
     *
     * A point has now gone off the air several times without an AP_STOP event
     * - so there is nothing to catch in the act, and the only way to tell "the
     * radio was switched to station somewhere" from "the radio says AP and
     * transmits nothing" is to ask it when somebody notices.  The two want
     * completely different repairs, and guessing between them has already
     * cost a day.
     */
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) == ESP_OK &&
        mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA) {
        ESP_LOGW("wifi.ap", "the radio is in mode %d, which carries no point",
                 (int)mode);
    }

    /*
     * And the name the driver is actually beaconing, which is not always the
     * one recorded above.
     *
     * The point has gone quiet with no AP_STOP event, the mode still AP and
     * every field here reading correctly - so the remaining suspect is the
     * configuration itself.  Raising the point again applies the *mode*; if
     * the driver's own SSID had been lost by then, it comes up nameless, the
     * event says "on the air", and there is still nothing to join.  Asking the
     * driver what it thinks its name is separates that from a radio that has
     * the right name and is not transmitting it.
     */
    wifi_config_t live;
    memset(&live, 0, sizeof(live));
    if (esp_wifi_get_config(WIFI_IF_AP, &live) == ESP_OK) {
        const char *name = (const char *)live.ap.ssid;
        if (live.ap.ssid_len == 0u && name[0] == '\0') {
            ESP_LOGW("wifi.ap", "the radio is beaconing no name at all");
        } else if (strncmp(name, s_ap_ssid, sizeof(live.ap.ssid)) != 0) {
            ESP_LOGW("wifi.ap", "the radio's name is '%s', not '%s'", name,
                     s_ap_ssid);
        }
    }

    /*
     * The channel it is really on, not the one that was asked for.  With a
     * station associated the driver drags the point onto the station's channel,
     * and asking the driver is the only way to know which that turned out to be.
     */
    uint8_t            primary = s_ap_channel;
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
    if (esp_wifi_get_channel(&primary, &second) == ESP_OK && primary != 0u) {
        out->channel = primary;
    } else {
        out->channel = s_ap_channel;
    }

    if (s_ap_netif != NULL) {
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(s_ap_netif, &ip) == ESP_OK) {
            out->ip = ntohl(ip.ip.addr);
        }
    }
    return AG_OK;
}

#endif /* AG_PORT_WIFI_HAS_AP */

#endif /* CONFIG_ARGON_NET_WIFI */
