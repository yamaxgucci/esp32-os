/*
 * ArgonOS port: ESP-IDF - the board as a USB network card whose cable is Wi-Fi.
 *
 * One composite device on the OTG port, two functions:
 *
 *   interfaces 0,1   CDC-ACM   the console, a COM port on the computer
 *   interfaces 2,3   CDC-NCM   a wired network adapter
 *
 * and between the adapter and the radio, nothing: each Ethernet frame the
 * computer sends goes out as the station, each frame the station receives goes
 * down the USB.  The computer asks the router for its address itself.
 *
 * TinyUSB driven bare - the port owns the PHY, the task and every descriptor,
 * esp_tinyusb only lends its tusb_config.h (classes chosen in sdkconfig, see
 * the port's CMakeLists) - and the NCM function is a class driver of our own
 * (usbd_app_driver_get_cb) rather than TinyUSB's ncm_device.c.  Three things were measured on the prototype that
 * TinyUSB's driver and the stock example do not handle, and each one is answered
 * here where it belongs:
 *
 * 1. Windows 10 has UsbNcm.sys but does not bind it by class - the line that
 *    would is commented out in usbncm.inf - only to compatible ID "WINNCM".
 *    So the device answers a Microsoft OS 2.0 descriptor set naming the NCM
 *    function WINNCM (bcdUSB 2.1, a BOS).  Windows 11 binds by class anyway.
 *
 * 2. Windows sends no zero-length packet after a transfer block whose length is
 *    a multiple of the 64-byte packet.  A receiver that asks for "up to N bytes
 *    and stop at a short packet" then waits forever on such a block and glues
 *    it to the next one: frames of 1439-1442 and 1503-1506 bytes were lost and
 *    every TCP upload stalled at 64 KB.  So a block is received in two steps -
 *    one packet, which holds the block header, and then exactly the rest of the
 *    length that header states - and nothing depends on a short packet.  The
 *    other direction pads a block whose length would be a multiple of 64.
 *
 * 3. (The radio's.)  The S3-Zero's ceramic antenna cannot associate at the
 *    default 19.5 dBm.  That is `wifi power`, not this file.
 *
 * The console moves here for the session (see the kernel's api_usbnet_start):
 * this chip has one USB PHY and the USB-Serial-JTAG console loses it.  Opening
 * the console's port at 1200 baud restarts the chip into ROM download mode on
 * USB-Serial-JTAG - the board is flashed without its BOOT button.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sdkconfig.h"

#if defined(CONFIG_ARGON_USB_NET) && CONFIG_ARGON_USB_NET

#include "soc/soc_caps.h"

#if SOC_USB_OTG_SUPPORTED

#include <string.h>

#include <argon/port/usbnet.h>

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_private/usb_phy.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/usb_serial_jtag_reg.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "dhcpserver/dhcpserver.h"

#include "wifi_divert.h"

static const char *TAG = "usbnet";

#define RHPORT 0

/* The console's buffers when it goes back to USB-Serial-JTAG (uart_console.c). */
#define JTAG_RX 2048
#define JTAG_TX 256

/* ------------------------------------------------------------------------ */
/* Descriptors                                                              */
/* ------------------------------------------------------------------------ */

#define ITF_CDC     0 /* + 1: data                                          */
#define ITF_NCM     2 /* + 1: data                                          */
#define ITF_COUNT   4

/* Four IN endpoints, which is every one the S3's OTG core has for functions
 * (five, EP0 being the fifth): CDC notify + data, NCM notify + data. */
#define EP_CDC_NOTIF 0x81
#define EP_CDC_OUT   0x02
#define EP_CDC_IN    0x82
#define EP_NCM_NOTIF 0x83
#define EP_NCM_OUT   0x04
#define EP_NCM_IN    0x84
#define EP_SIZE      64 /* full speed */

enum {
    STR_LANG = 0,
    STR_MANUF,
    STR_PRODUCT,
    STR_SERIAL,
    STR_CDC,
    STR_NCM,
    STR_MAC,
};

/*
 * A new product ID, not the prototype's 0x4003: Windows remembers per VID/PID
 * which driver it bound and how the interfaces were laid out, and a device that
 * changes either under a known ID is one it keeps half-configured.
 */
#define USBNET_VID 0x303A
#define USBNET_PID 0x4030

static const tusb_desc_device_t k_dev = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210, /* 2.1: the host then reads the BOS (see below)       */
    .bDeviceClass = TUSB_CLASS_MISC, /* two functions, each behind an IAD  */
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USBNET_VID,
    .idProduct = USBNET_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUF,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

/* CDC-NCM, written out: TinyUSB's macro for it lives behind its own NCM
 * driver's configuration, which this build does not compile. */
#define NCM_CAPS 0x21 /* SetEthernetPacketFilter; 8-byte NTB input size    */
#define NCM_DESC_LEN (8 + 9 + 5 + 5 + 13 + 6 + 7 + 9 + 9 + 7 + 7)
#define NCM_NOTIF_SIZE 16
#define CFG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + NCM_DESC_LEN)

static const uint8_t k_cfg[] = {
    /* 250 x 2 mA: the radio peaks near 300 mA, and a port that is told less
     * may refuse a device that then draws it. */
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CFG_LEN, 0x80, 250),

    TUD_CDC_DESCRIPTOR(ITF_CDC, STR_CDC, EP_CDC_NOTIF, 8, EP_CDC_OUT,
                       EP_CDC_IN, EP_SIZE),

    /* Interface association: the two NCM interfaces are one function. */
    8, TUSB_DESC_INTERFACE_ASSOCIATION, ITF_NCM, 2, TUSB_CLASS_CDC, 0x0D, 0, 0,
    /* Communication interface, NCM subclass, one notification endpoint. */
    9, TUSB_DESC_INTERFACE, ITF_NCM, 0, 1, TUSB_CLASS_CDC, 0x0D, 0, STR_NCM,
    /* CDC header 1.10 */
    5, TUSB_DESC_CS_INTERFACE, 0x00, U16_TO_U8S_LE(0x0110),
    /* Union: control ITF_NCM, data ITF_NCM + 1 */
    5, TUSB_DESC_CS_INTERFACE, 0x06, ITF_NCM, ITF_NCM + 1,
    /* Ethernet networking: MAC string, no statistics, 1514-byte frames, no
     * multicast filters, no power filters. */
    13, TUSB_DESC_CS_INTERFACE, 0x0F, STR_MAC, 0, 0, 0, 0,
    U16_TO_U8S_LE(1514), U16_TO_U8S_LE(0), 0,
    /* NCM 1.00 */
    6, TUSB_DESC_CS_INTERFACE, 0x1A, U16_TO_U8S_LE(0x0100), NCM_CAPS,
    7, TUSB_DESC_ENDPOINT, EP_NCM_NOTIF, TUSB_XFER_INTERRUPT,
    U16_TO_U8S_LE(NCM_NOTIF_SIZE), 50,
    /* Data interface: alternate 0 has no endpoints (adapter off), 1 has the
     * bulk pair (adapter on) - the host switches between them. */
    9, TUSB_DESC_INTERFACE, ITF_NCM + 1, 0, 0, TUSB_CLASS_CDC_DATA, 0, 0x01, 0,
    9, TUSB_DESC_INTERFACE, ITF_NCM + 1, 1, 2, TUSB_CLASS_CDC_DATA, 0, 0x01, 0,
    7, TUSB_DESC_ENDPOINT, EP_NCM_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(EP_SIZE), 0,
    7, TUSB_DESC_ENDPOINT, EP_NCM_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(EP_SIZE), 0,
};
_Static_assert(sizeof(k_cfg) == CFG_LEN, "configuration descriptor length");

/*
 * Microsoft OS 2.0: the NCM function, from its first interface, is compatible
 * ID "WINNCM" - the one string usbncm.inf on Windows 10 matches.
 */
#define VENDOR_REQ_MS 0x01
#define MS_OS_20_LEN (10 + 8 + 8 + 20)
#define BOS_LEN (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)

static const uint8_t k_bos[] = {
    TUD_BOS_DESCRIPTOR(BOS_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_LEN, VENDOR_REQ_MS),
};

static const uint8_t k_msos20[MS_OS_20_LEN] = {
    U16_TO_U8S_LE(10), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_LEN),
    U16_TO_U8S_LE(8), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_LEN - 10),
    U16_TO_U8S_LE(8), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    ITF_NCM, 0, U16_TO_U8S_LE(MS_OS_20_LEN - 10 - 8),
    U16_TO_U8S_LE(20), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'N', 'C', 'M', 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
};

static uint8_t s_mac[6];
static char    s_mac_str[13];

uint8_t const *tud_descriptor_device_cb(void) { return (uint8_t const *)&k_dev; }

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return k_cfg;
}

uint8_t const *tud_descriptor_bos_cb(void) { return k_bos; }

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *req)
{
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    if (req->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
        req->bRequest == VENDOR_REQ_MS && req->wIndex == 7) {
        return tud_control_xfer(rhport, req, (void *)(uintptr_t)k_msos20,
                                MS_OS_20_LEN);
    }
    return false;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t s_buf[32];
    const char     *s;

    switch (index) {
    case STR_LANG:
        s_buf[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4u);
        s_buf[1] = 0x0409;
        return s_buf;
    case STR_MANUF:   s = "ArgonOS"; break;
    case STR_PRODUCT: s = "ArgonOS Wi-Fi adapter"; break;
    case STR_SERIAL:  s = s_mac_str; break; /* one board, one instance      */
    case STR_CDC:     s = "ArgonOS console"; break;
    case STR_NCM:     s = "ArgonOS network"; break;
    case STR_MAC:     s = s_mac_str; break; /* what the adapter calls itself */
    default:          return NULL;
    }
    size_t n = strlen(s);
    if (n > 31u) {
        n = 31u;
    }
    s_buf[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2u * (uint16_t)n + 2u));
    for (size_t i = 0; i < n; i++) {
        s_buf[1 + i] = (uint16_t)(unsigned char)s[i];
    }
    return s_buf;
}

/* ------------------------------------------------------------------------ */
/* State                                                                    */
/* ------------------------------------------------------------------------ */

static volatile bool s_up;
static volatile bool s_host;       /* configured                             */
static volatile bool s_link;       /* station associated                     */
static volatile bool s_cable_out;  /* told the computer the cable is out     */
static esp_timer_handle_t s_bounce_timer;
static volatile bool s_dl_req;     /* 1200 baud: restart into download mode  */
static volatile uint32_t s_to_air, s_to_air_drop, s_to_usb, s_to_usb_drop;
static volatile uint32_t s_bad;
static volatile uint32_t s_in_blocks, s_in_refused;
static volatile uint8_t  s_alt_sets;

static usb_phy_handle_t s_phy;
static TaskHandle_t     s_task;
static volatile bool    s_run;
static bool             s_jtag_was_up;

/* ------------------------------------------------------------------------ */
/* NCM: transfer blocks                                                     */
/* ------------------------------------------------------------------------ */

#define NTH16_SIG 0x484D434Eu /* "NCMH" */
#define NDP16_SIG 0x304D434Eu /* "NCM0": no CRC                              */
#define NDP16_SIG1 0x314D434Eu /* "NCM1": with CRC - never asked for, read   */

/*
 * Block sizes.  Out (computer -> board) is what the host may send in one
 * block; in (board -> computer) is what this side packs, cut further to what
 * the host said it takes.  Both well above a frame, so several frames travel
 * as one transfer - full speed is 12 Mbit/s and per-transfer cost is real.
 */
#define NTB_OUT_MAX 6400u
#define NTB_IN_MAX  6400u
#define NTB_OUT_DGRAMS 6u  /* the host's limit per block; 6 measured best   */
#define NTB_IN_DGRAMS  8u
#define IN_BUFS  4
#define OUT_BUFS 2

#define ALIGN4(x) (((x) + 3u) & ~3u)

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* NTB parameters, CDC-NCM 1.0 table 6-3.  The divisors are 4, not 1: a
 * Windows update in September 2026 (KB5124008) began rejecting 1 with Code 10,
 * as TinyUSB's own driver notes. */
static const uint8_t k_ntb_params[28] = {
    U16_TO_U8S_LE(28),          /* wLength                                  */
    U16_TO_U8S_LE(0x0001),      /* NTB-16 only                              */
    U32_TO_U8S_LE(NTB_IN_MAX),  /* dwNtbInMaxSize                           */
    U16_TO_U8S_LE(4),           /* wNdpInDivisor                            */
    U16_TO_U8S_LE(0),           /* wNdpInPayloadRemainder                   */
    U16_TO_U8S_LE(4),           /* wNdpInAlignment                          */
    U16_TO_U8S_LE(0),           /* reserved                                 */
    U32_TO_U8S_LE(NTB_OUT_MAX), /* dwNtbOutMaxSize                          */
    U16_TO_U8S_LE(4),           /* wNdpOutDivisor                           */
    U16_TO_U8S_LE(0),           /* wNdpOutPayloadRemainder                  */
    U16_TO_U8S_LE(4),           /* wNdpOutAlignment                         */
    U16_TO_U8S_LE(NTB_OUT_DGRAMS), /* wNtbOutMaxDatagrams                   */
};

static struct {
    uint8_t itf;          /* the communication interface                     */
    uint8_t alt;          /* data interface alternate: 1 = adapter on        */
    uint8_t ep_notif, ep_in, ep_out;
    uint8_t notif_state;  /* 0 idle, 1 speed due, 2 connection due           */
    bool    notif_busy;
    uint32_t in_max;      /* block size the host takes                       */
    uint16_t in_max_dg;
    uint8_t  in_size_req[8]; /* SET_NTB_INPUT_SIZE data stage lands here     */
} s_ncm;

/* Endpoint buffers must be DMA-reachable internal RAM. */
static uint8_t *s_in[IN_BUFS];
static uint8_t *s_out[OUT_BUFS];
static DRAM_ATTR TU_ATTR_ALIGNED(4) uint8_t s_notif[16];

/*
 * Board -> computer.  A ring of blocks: `head` is the oldest finished block
 * (on the wire while `in_busy`), `nfin` finished blocks follow it, and the
 * block after them is being filled.  Frames arrive on the radio's task and
 * are copied in under `s_in_lock`; the USB task sends.  A frame that finds the
 * ring full is dropped - the computer's TCP sends it again, which costs less
 * than the radio's task waiting for USB.
 *
 * Full speed carries about 0.9 MB/s and a server sends faster, so during a
 * download some frames are always dropped here: measured 4-6 %, all of them
 * "ring full", at 850-900 KB/s - with six blocks no fewer than with three.
 * That is TCP finding the narrowest link, not a fault; more blocks would buy
 * latency and nothing else, so there are four (21 Nov 2026).
 */
static SemaphoreHandle_t s_in_lock;
static uint8_t  s_in_head, s_in_nfin;
static bool     s_in_busy;
static uint16_t s_fill_len;              /* bytes used, header included      */
static uint8_t  s_fill_cnt;              /* datagrams in the fill block      */
static uint16_t s_fill_off[NTB_IN_DGRAMS];
static uint16_t s_fill_dlen[NTB_IN_DGRAMS];
static uint16_t s_in_seq;
static uint16_t s_in_len[IN_BUFS];
static volatile bool s_kick_queued;

/* Computer -> board: the two-step receive (see the top of the file). */
static uint8_t  s_out_cur;
static uint16_t s_out_got;               /* 0 = first step in flight         */

static uint8_t fill_index(void) { return (uint8_t)((s_in_head + s_in_nfin) % IN_BUFS); }

static void fill_reset(void)
{
    s_fill_len = 12; /* NTH16 */
    s_fill_cnt = 0;
}

/* Close the fill block: its NDP after the datagrams, the header in front. */
static void fill_finish(void)
{
    uint8_t *b = s_in[fill_index()];
    uint16_t ndp = (uint16_t)ALIGN4(s_fill_len);
    const uint16_t ndp_len = (uint16_t)(8u + 4u * (s_fill_cnt + 1u));
    memset(b + s_fill_len, 0, ndp - s_fill_len);
    wr32(b + ndp, NDP16_SIG);
    wr16(b + ndp + 4, ndp_len);
    wr16(b + ndp + 6, 0);
    for (uint8_t i = 0; i < s_fill_cnt; i++) {
        wr16(b + ndp + 8 + 4u * i, s_fill_off[i]);
        wr16(b + ndp + 10 + 4u * i, s_fill_dlen[i]);
    }
    wr32(b + ndp + 8 + 4u * s_fill_cnt, 0); /* the terminating entry        */
    uint16_t total = (uint16_t)(ndp + ndp_len);
    /* Never a multiple of the packet size: such a transfer ends only with a
     * zero-length packet, and the far end must not have to wait for one. */
    if ((total % EP_SIZE) == 0) {
        memset(b + total, 0, 4);
        total += 4;
    }
    wr32(b + 0, NTH16_SIG);
    wr16(b + 4, 12);
    wr16(b + 6, s_in_seq++);
    wr16(b + 8, total);
    wr16(b + 10, ndp);
    s_in_len[fill_index()] = total;
    s_in_nfin++;
    fill_reset();
}

/* Bytes the fill block needs for one more datagram of `len`, NDP included. */
static uint32_t fill_need(uint16_t len)
{
    return ALIGN4(s_fill_len) + len + 3u /* NDP alignment */ +
           8u + 4u * (s_fill_cnt + 2u) + 4u /* padding */;
}

/* Start the next transfer if the endpoint is free.  USB task only. */
static void in_kick_locked(void)
{
    if (s_in_busy || s_ncm.alt != 1 || !tud_ready()) {
        return;
    }
    if (s_in_nfin == 0 && s_fill_cnt > 0) {
        fill_finish(); /* nothing queued: send what is there, now */
    }
    if (s_in_nfin == 0) {
        return;
    }
    if (usbd_edpt_xfer(RHPORT, s_ncm.ep_in, s_in[s_in_head],
                       s_in_len[s_in_head], false)) {
        s_in_busy = true;
        s_in_blocks++;
    } else {
        s_in_refused++;
    }
}

static void in_kick_deferred(void *param)
{
    (void)param;
    s_kick_queued = false;
    if (xSemaphoreTake(s_in_lock, portMAX_DELAY) == pdTRUE) {
        in_kick_locked();
        xSemaphoreGive(s_in_lock);
    }
}

/*
 * One frame towards the computer, copied into the fill block.  From the radio's
 * task (on_air_frame) and from lwIP's (page_tx, the board's own page).
 */
static bool in_append(const void *frame, uint16_t len)
{
    if (!s_up || s_ncm.alt != 1 || len < 14u || len > 1514u) {
        return false;
    }
    if (xSemaphoreTake(s_in_lock, pdMS_TO_TICKS(5)) != pdTRUE) {
        return false;
    }
    if (s_fill_cnt >= s_ncm.in_max_dg ||
        (s_fill_cnt > 0 && fill_need(len) > s_ncm.in_max)) {
        if (s_in_nfin < IN_BUFS - 1) {
            fill_finish(); /* the next block in the ring takes it */
        }
    }
    bool kept = false;
    if (s_in_nfin < IN_BUFS && s_fill_cnt < s_ncm.in_max_dg &&
        fill_need(len) <= s_ncm.in_max) {
        uint8_t       *b = s_in[fill_index()];
        const uint16_t at = (uint16_t)ALIGN4(s_fill_len);
        memset(b + s_fill_len, 0, at - s_fill_len);
        memcpy(b + at, frame, len);
        s_fill_off[s_fill_cnt] = at;
        s_fill_dlen[s_fill_cnt] = len;
        s_fill_cnt++;
        s_fill_len = (uint16_t)(at + len);
        kept = true;
    }
    const bool kick = !s_in_busy && !s_kick_queued;
    if (kick) {
        s_kick_queued = true;
    }
    xSemaphoreGive(s_in_lock);
    if (kick) {
        usbd_defer_func(in_kick_deferred, NULL, false);
    }
    return kept;
}


/* ---- notifications: speed, then whether the cable is in ---------------- */

static void notif_next(void)
{
    if (s_ncm.notif_busy || s_ncm.alt != 1 || s_ncm.notif_state == 0) {
        return;
    }
    memset(s_notif, 0, sizeof(s_notif));
    s_notif[0] = 0xA1; /* class, interface, device-to-host */
    wr16(s_notif + 4, s_ncm.itf);
    uint16_t n;
    if (s_ncm.notif_state == 1) {
        s_notif[1] = 0x2A; /* CONNECTION_SPEED_CHANGE */
        wr16(s_notif + 6, 8);
        wr32(s_notif + 8, 12000000u);
        wr32(s_notif + 12, 12000000u);
        n = 16;
        s_ncm.notif_state = 2;
    } else {
        s_notif[1] = 0x00; /* NETWORK_CONNECTION */
        wr16(s_notif + 2, s_cable_out ? 0 : 1);
        n = 8;
        s_ncm.notif_state = 0;
    }
    if (usbd_edpt_xfer(RHPORT, s_ncm.ep_notif, s_notif, n, false)) {
        s_ncm.notif_busy = true;
    }
}

static void link_deferred(void *param)
{
    (void)param;
    s_ncm.notif_state = 1;
    notif_next();
}

/*
 * The cable is "in" for the whole session - the board's own page has to be
 * reachable before any network is chosen, that is when it is needed most.
 * When the network changes, the cable is pulled out for a moment and put back:
 * a computer asks for a new address on every "cable in", and that is how it
 * goes from the board's 192.168.7.x to the router's address and back without
 * anyone touching it.
 */
static void bounce_back(void *arg)
{
    (void)arg;
    s_cable_out = false;
    if (s_up) {
        usbd_defer_func(link_deferred, NULL, false);
    }
}

static void on_air_link(bool up)
{
    if (s_link == up) {
        return;
    }
    s_link = up;
    ESP_LOGW(TAG, "network %s", up ? "joined" : "lost");
    if (s_up && s_bounce_timer != NULL) {
        s_cable_out = true;
        usbd_defer_func(link_deferred, NULL, false);
        (void)esp_timer_stop(s_bounce_timer);
        (void)esp_timer_start_once(s_bounce_timer, 1500 * 1000);
    }
}

/* ---- the board's own address on the wire -------------------------------- */
/*
 * 192.168.7.1 is the board itself, on the USB side only, whatever the radio is
 * doing - that is where NETUSB.AXE serves the page that chooses the network.
 *
 * A small netif of its own behind lwIP, and three rules for what the computer
 * sends:
 *   - anything IPv4 addressed to 192.168.7.1 is the board's, whatever MAC it
 *     was sent to: a computer with the router's address reaches 7.1 through its
 *     gateway, so the frame is addressed to the router and is caught by IP;
 *   - an ARP question about 192.168.7.1 is the board's;
 *   - while no network is joined, DHCP is the board's too: it hands out
 *     192.168.7.2-20, with no router, so the page opens before anything else
 *     works.  Once joined, DHCP goes to the router as everything else does.
 * Everything else goes on the air, as before.
 *
 * A computer whose own address is elsewhere (the router's subnet) would be
 * answered through lwIP's default route - the station - so its address is
 * rewritten to 192.168.7.254 on the way in and back on the way out, checksums
 * and all.  And the netif answers every ARP question it asks itself with the
 * computer's MAC: the only thing on this wire is that computer.
 */
static const uint8_t k_page_ip[4] = {192, 168, 7, 1};
static const uint8_t k_peer_ip[4] = {192, 168, 7, 254};

typedef struct {
    esp_netif_driver_base_t base;
} page_driver_t;

static esp_netif_t   *s_pnetif;
static page_driver_t  s_pdrv;
static uint8_t        s_page_mac[6];
static uint8_t        s_pc_ip[4];   /* the computer's real address           */
static volatile bool  s_pc_mapped;  /* ... and it is not on 192.168.7.x      */
static uint8_t        s_tx_copy[1514]; /* lwIP's thread only                 */

static bool in_page_net(const uint8_t *ip)
{
    return ip[0] == 192 && ip[1] == 168 && ip[2] == 7;
}

/* RFC 1624: a ones'-complement checksum after one 32-bit field changed. */
static void csum_fix(uint8_t *sum, const uint8_t *from, const uint8_t *to)
{
    uint32_t s = (uint16_t)~(((uint32_t)sum[0] << 8) | sum[1]);
    s += (uint16_t)~(((uint32_t)from[0] << 8) | from[1]);
    s += (uint16_t)~(((uint32_t)from[2] << 8) | from[3]);
    s += ((uint32_t)to[0] << 8) | to[1];
    s += ((uint32_t)to[2] << 8) | to[3];
    while (s >> 16) {
        s = (s & 0xFFFFu) + (s >> 16);
    }
    s = ~s & 0xFFFFu;
    sum[0] = (uint8_t)(s >> 8);
    sum[1] = (uint8_t)s;
}

/* An IPv4 address in an Ethernet frame replaced: 12 source, 16 destination. */
static void ip_rewrite(uint8_t *f, uint16_t len, unsigned field,
                       const uint8_t *to)
{
    uint8_t       *ip = f + 14;
    const unsigned ihl = (ip[0] & 15u) * 4u;
    uint8_t        old[4];
    memcpy(old, ip + field, 4);
    memcpy(ip + field, to, 4);
    csum_fix(ip + 10, old, to);
    if (((ip[6] & 0x1Fu) | ip[7]) != 0) {
        return; /* a later fragment carries no transport header */
    }
    uint8_t *l4 = ip + ihl;
    if (ip[9] == 6 && len >= 14u + ihl + 18u) {
        csum_fix(l4 + 16, old, to);
    } else if (ip[9] == 17 && len >= 14u + ihl + 8u && (l4[6] | l4[7]) != 0) {
        csum_fix(l4 + 6, old, to);
        if ((l4[6] | l4[7]) == 0) {
            l4[6] = l4[7] = 0xFF; /* zero means "no checksum" in UDP */
        }
    }
}

static void page_free(void *h, void *buffer)
{
    (void)h;
    free(buffer);
}

/* A frame from the computer: the board's (true) or the air's (false). */
static bool page_take(const uint8_t *f, uint16_t len)
{
    esp_netif_t *const nif = s_pnetif;
    if (nif == NULL || len < 42u) {
        return false;
    }
    const uint16_t type = (uint16_t)((f[12] << 8) | f[13]);
    bool           mine = false;
    if (type == 0x0806) {
        mine = memcmp(f + 38, k_page_ip, 4) == 0;
    } else if (type == 0x0800) {
        const uint8_t *ip = f + 14;
        const unsigned ihl = (ip[0] & 15u) * 4u;
        if (memcmp(ip + 16, k_page_ip, 4) == 0) {
            mine = true;
        } else if (!s_link && ip[9] == 17 && len >= 14u + ihl + 4u &&
                   ip[ihl + 2] == 0 && ip[ihl + 3] == 67) {
            mine = true; /* DHCP while no network is joined */
        }
    }
    if (!mine) {
        return false;
    }
    uint8_t *c = malloc(len);
    if (c == NULL) {
        return true; /* the board's, and dropped */
    }
    memcpy(c, f, len);
    memcpy(c, s_page_mac, 6);
    if (type == 0x0800) {
        const uint8_t *src = c + 26;
        const bool     none = (src[0] | src[1] | src[2] | src[3]) == 0;
        if (!none && !in_page_net(src)) {
            memcpy(s_pc_ip, src, 4);
            s_pc_mapped = true;
            ip_rewrite(c, len, 12, k_peer_ip);
        }
    }
    (void)esp_netif_receive(nif, c, len, c); /* frees c itself on failure */
    return true;
}

/* A frame from the board's own netif, towards the computer.  lwIP's thread. */
static esp_err_t page_tx(void *h, void *buffer, size_t len)
{
    (void)h;
    const uint8_t *f = (const uint8_t *)buffer;
    if (len < 42u || len > sizeof(s_tx_copy) || s_pnetif == NULL) {
        return ESP_OK;
    }
    const uint16_t type = (uint16_t)((f[12] << 8) | f[13]);
    if (type == 0x0806 && f[20] == 0 && f[21] == 1) {
        /* The netif asks who has an address: the computer, always. */
        uint8_t *r = malloc(42);
        if (r != NULL) {
            static const uint8_t hdr[8] = {0, 1, 8, 0, 6, 4, 0, 2};
            memcpy(r, s_page_mac, 6);
            memcpy(r + 6, s_mac, 6);
            r[12] = 0x08;
            r[13] = 0x06;
            memcpy(r + 14, hdr, 8);
            memcpy(r + 22, s_mac, 6);
            memcpy(r + 28, f + 38, 4);
            memcpy(r + 32, f + 22, 6);
            memcpy(r + 38, f + 28, 4);
            (void)esp_netif_receive(s_pnetif, r, 42, r);
        }
        return ESP_OK;
    }
    /* A copy: lwIP keeps its own buffer for a retransmission. */
    memcpy(s_tx_copy, f, len);
    if (type == 0x0800 && s_pc_mapped &&
        memcmp(s_tx_copy + 30, k_peer_ip, 4) == 0) {
        ip_rewrite(s_tx_copy, (uint16_t)len, 16, s_pc_ip);
    }
    if ((s_tx_copy[0] & 1u) == 0) {
        memcpy(s_tx_copy, s_mac, 6); /* unicast: the computer's own MAC */
    }
    if (in_append(s_tx_copy, (uint16_t)len)) {
        s_to_usb++;
    } else {
        s_to_usb_drop++;
    }
    return ESP_OK;
}

static esp_err_t page_post_attach(esp_netif_t *netif, void *args)
{
    page_driver_t *d = (page_driver_t *)args;
    d->base.netif = netif;
    const esp_netif_driver_ifconfig_t ifc = {
        .handle = d,
        .transmit = page_tx,
        .driver_free_rx_buffer = page_free,
    };
    return esp_netif_set_driver_config(netif, &ifc);
}

static void page_start(void)
{
    memcpy(s_page_mac, s_mac, 6);
    s_page_mac[0] |= 0x02; /* locally administered */
    s_page_mac[5] ^= 0x01;
    s_pc_mapped = false;

    esp_netif_ip_info_t ip;
    memset(&ip, 0, sizeof(ip));
    ip.ip.addr = ESP_IP4TOADDR(192, 168, 7, 1);
    ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    esp_netif_inherent_config_t base = {
        .flags = (esp_netif_flags_t)(ESP_NETIF_DHCP_SERVER |
                                     ESP_NETIF_FLAG_AUTOUP),
        .ip_info = &ip,
        .if_key = "USBNET",
        .if_desc = "usbnet",
        .route_prio = 1, /* never the way out: the station is */
    };
    memcpy(base.mac, s_page_mac, 6);
    const esp_netif_config_t cfg = {
        .base = &base,
        .driver = NULL,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    s_pnetif = esp_netif_new(&cfg);
    if (s_pnetif == NULL) {
        ESP_LOGW(TAG, "no netif for the page: 192.168.7.1 will not answer");
        return;
    }
    s_pdrv.base.post_attach = page_post_attach;
    if (esp_netif_attach(s_pnetif, &s_pdrv) != ESP_OK) {
        esp_netif_destroy(s_pnetif);
        s_pnetif = NULL;
        return;
    }
    dhcps_lease_t lease = {.enable = true};
    lease.start_ip.addr = ESP_IP4TOADDR(192, 168, 7, 2);
    lease.end_ip.addr = ESP_IP4TOADDR(192, 168, 7, 20);
    uint8_t  no_router = 0;
    uint32_t minutes = 1; /* short: the router's address replaces it soon */
    (void)esp_netif_dhcps_option(s_pnetif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_REQUESTED_IP_ADDRESS, &lease,
                                 sizeof(lease));
    (void)esp_netif_dhcps_option(s_pnetif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_ROUTER_SOLICITATION_ADDRESS,
                                 &no_router, sizeof(no_router));
    (void)esp_netif_dhcps_option(s_pnetif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_IP_ADDRESS_LEASE_TIME, &minutes,
                                 sizeof(minutes));
    esp_netif_action_start(s_pnetif, NULL, 0, NULL);
    esp_netif_action_connected(s_pnetif, NULL, 0, NULL);
}

static void page_stop(void)
{
    esp_netif_t *const nif = s_pnetif;
    s_pnetif = NULL;
    if (nif != NULL) {
        esp_netif_action_stop(nif, NULL, 0, NULL);
        esp_netif_destroy(nif);
    }
    s_pc_mapped = false;
}

/*
 * The router's DHCP answer, with one route added on its way down the USB.
 *
 * A computer that has a network of its own besides this adapter - a laptop
 * with its own Wi-Fi - sends 192.168.7.1 to whichever default gateway Windows
 * ranks first, and that was the laptop's Wi-Fi: the page never saw the request
 * (21 Nov 2026, Find-NetRoute said so).  A route for 192.168.7.0/24 through
 * the router *on this adapter* is longer than any default and wins on every
 * computer; the frame then reaches the board addressed to the router and
 * page_take catches it by IP.  Option 121 (RFC 3442) is how DHCP says it, and
 * a client that takes 121 ignores option 3, so the default route goes in too.
 * A router that already sends 121 is left alone.
 */
static uint8_t s_rx_copy[1514]; /* the radio's task only */

static uint16_t dhcp_add_route(uint8_t *f, uint16_t len)
{
    uint8_t       *ip = f + 14;
    const unsigned ihl = (ip[0] & 15u) * 4u;
    uint8_t       *udp = ip + ihl;
    uint8_t       *bootp = udp + 8;
    const unsigned head = 14u + ihl + 8u + 240u; /* BOOTP + magic cookie */
    if (len < head + 3u || bootp[236] != 99 || bootp[237] != 130 ||
        bootp[238] != 83 || bootp[239] != 99) {
        return len;
    }
    const uint8_t *router = NULL;
    int            type = 0;
    unsigned       end = 0;
    for (unsigned o = head; o < len;) {
        const uint8_t code = f[o];
        if (code == 0) {
            o++;
            continue;
        }
        if (code == 255) {
            end = o;
            break;
        }
        if (o + 1u >= len || o + 2u + f[o + 1] > len) {
            return len;
        }
        const uint8_t n = f[o + 1];
        if (code == 53 && n == 1) {
            type = f[o + 2];
        } else if (code == 3 && n >= 4) {
            router = f + o + 2;
        } else if (code == 121) {
            return len; /* the router has its own routes: leave them */
        }
        o += 2u + n;
    }
    if (end == 0 || router == NULL || (type != 2 && type != 5)) {
        return len; /* only an OFFER or an ACK that names a router */
    }
    const uint8_t gw[4] = {router[0], router[1], router[2], router[3]};
    /* 121: 0.0.0.0/0 via gw, then 192.168.7.0/24 via gw. */
    const uint8_t opt[] = {121, 13, 0, gw[0], gw[1], gw[2], gw[3],
                           24, 192, 168, 7, gw[0], gw[1], gw[2], gw[3], 255};
    unsigned newlen = end + sizeof(opt);
    if (newlen > sizeof(s_rx_copy)) {
        return len;
    }
    for (unsigned i = 0; i < sizeof(opt); i++) {
        f[end + i] = opt[i];
    }
    if (newlen < len) {
        for (unsigned i = newlen; i < len; i++) {
            f[i] = 0; /* keep the old length: padding, as before */
        }
        newlen = len;
    }
    const unsigned payload = newlen - 14u - ihl - 8u;
    udp[4] = (uint8_t)((payload + 8u) >> 8);
    udp[5] = (uint8_t)(payload + 8u);
    udp[6] = udp[7] = 0; /* "no checksum": allowed for UDP over IPv4 */
    const unsigned total = ihl + 8u + payload;
    ip[2] = (uint8_t)(total >> 8);
    ip[3] = (uint8_t)total;
    ip[10] = ip[11] = 0;
    uint32_t sum = 0;
    for (unsigned i = 0; i < ihl; i += 2) {
        sum += ((uint32_t)ip[i] << 8) | ip[i + 1];
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    sum = ~sum & 0xFFFFu;
    ip[10] = (uint8_t)(sum >> 8);
    ip[11] = (uint8_t)sum;
    return (uint16_t)newlen;
}

/* A frame from the radio.  The radio's task: copy it and go. */
static void on_air_frame(const void *frame, uint16_t len)
{
    const uint8_t *f = (const uint8_t *)frame;
    /* IPv4, UDP from port 67 to port 68: a DHCP server answering. */
    if (s_pnetif != NULL && len >= 14u + 20u + 8u + 240u && len <= 1514u &&
        f[12] == 0x08 && f[13] == 0x00 && f[23] == 17) {
        const unsigned ihl = (f[14] & 15u) * 4u;
        const uint8_t *udp = f + 14 + ihl;
        if (udp[0] == 0 && udp[1] == 67 && udp[2] == 0 && udp[3] == 68) {
            for (unsigned i = 0; i < len; i++) {
                s_rx_copy[i] = f[i];
            }
            const uint16_t n = dhcp_add_route(s_rx_copy, len);
            if (in_append(s_rx_copy, n)) {
                s_to_usb++;
            } else {
                s_to_usb_drop++;
            }
            return;
        }
    }
    if (in_append(frame, len)) {
        s_to_usb++;
    } else {
        s_to_usb_drop++;
    }
}

/* ---- computer -> board ------------------------------------------------- */

static void out_arm(void)
{
    s_out_got = 0;
    if (!usbd_edpt_xfer(RHPORT, s_ncm.ep_out, s_out[s_out_cur], EP_SIZE,
                        false)) {
        ESP_LOGW(TAG, "cannot arm the adapter's OUT endpoint");
    }
}

/* Every datagram of one block onto the air.  False when the block is bad. */
static bool out_block(const uint8_t *b, uint32_t got)
{
    if (got < 12u || rd32(b) != NTH16_SIG || rd16(b + 4) != 12u) {
        return false;
    }
    const uint32_t blen = rd16(b + 8);
    if (blen > got || blen < 12u) {
        return false;
    }
    uint32_t ndp = rd16(b + 10);
    for (int hops = 0; ndp != 0 && hops < 4; hops++) {
        if (ndp + 8u > blen) {
            return false;
        }
        const uint32_t sig = rd32(b + ndp);
        const uint32_t nlen = rd16(b + ndp + 4);
        if ((sig != NDP16_SIG && sig != NDP16_SIG1) || nlen < 16u ||
            ndp + nlen > blen) {
            return false;
        }
        for (uint32_t e = ndp + 8u; e + 4u <= ndp + nlen; e += 4u) {
            const uint32_t at = rd16(b + e);
            const uint32_t len = rd16(b + e + 2);
            if (at == 0 || len == 0) {
                break;
            }
            if (at + len > blen || len < 14u || len > 1514u) {
                s_to_air_drop++;
                continue;
            }
            if (page_take(b + at, (uint16_t)len)) {
                continue; /* the board's own page, not the air's */
            }
            if (ag_port_wifi_sta_send(b + at, (uint16_t)len) == AG_OK) {
                s_to_air++;
            } else {
                s_to_air_drop++;
            }
        }
        ndp = rd16(b + ndp + 6);
    }
    return true;
}

static void out_done(uint32_t xferred)
{
    uint8_t *b = s_out[s_out_cur];

    if (s_out_got == 0) {
        if (xferred == 0) {
            out_arm(); /* a zero-length packet on its own: nothing */
            return;
        }
        if (xferred == EP_SIZE) {
            /* A full first packet: the header says how much more there is.
             * Ask for exactly that, so no short packet is ever needed. */
            uint32_t bl = (rd32(b) == NTH16_SIG) ? rd16(b + 8) : 0u;
            uint32_t want = 0;
            if (bl > EP_SIZE && bl <= NTB_OUT_MAX) {
                want = bl - EP_SIZE;
            } else if (bl == 0 && rd32(b) == NTH16_SIG) {
                want = NTB_OUT_MAX - EP_SIZE; /* "ends with a short packet" */
            }
            if (want > 0) {
                s_out_got = EP_SIZE;
                if (usbd_edpt_xfer(RHPORT, s_ncm.ep_out, b + EP_SIZE,
                                   (uint16_t)want, false)) {
                    return;
                }
                s_out_got = 0;
            }
        }
    } else {
        xferred += s_out_got;
    }

    /* Receive the next block into the other buffer before sending this one
     * on, so the host is not held while the radio takes the frames. */
    const uint8_t done = s_out_cur;
    s_out_cur = (uint8_t)((s_out_cur + 1u) % OUT_BUFS);
    out_arm();
    if (!out_block(s_out[done], xferred)) {
        s_bad++;
    }
}

/* ---- the class driver ---------------------------------------------------- */

static void ncm_init(void)
{
    memset(&s_ncm, 0, sizeof(s_ncm));
    s_ncm.in_max = NTB_IN_MAX;
    s_ncm.in_max_dg = NTB_IN_DGRAMS;
}

static bool ncm_deinit(void) { return true; }

static void ncm_reset(uint8_t rhport)
{
    (void)rhport;
    if (s_in_lock != NULL && xSemaphoreTake(s_in_lock, portMAX_DELAY) == pdTRUE) {
        s_in_busy = false;
        s_in_head = 0;
        s_in_nfin = 0;
        fill_reset();
        ncm_init();
        xSemaphoreGive(s_in_lock);
    } else {
        ncm_init();
    }
}

static uint16_t ncm_open(uint8_t rhport, tusb_desc_interface_t const *itf,
                         uint16_t max_len)
{
    if (itf->bInterfaceClass != TUSB_CLASS_CDC || itf->bInterfaceSubClass != 0x0D) {
        return 0; /* the CDC-ACM console: TinyUSB's own driver takes it */
    }
    s_ncm.itf = itf->bInterfaceNumber;

    uint16_t       len = sizeof(tusb_desc_interface_t);
    uint8_t const *p = tu_desc_next(itf);
    while (tu_desc_type(p) == TUSB_DESC_CS_INTERFACE && len <= max_len) {
        len += tu_desc_len(p);
        p = tu_desc_next(p);
    }
    TU_ASSERT(tu_desc_type(p) == TUSB_DESC_ENDPOINT, 0);
    TU_ASSERT(usbd_edpt_open(rhport, (tusb_desc_endpoint_t const *)p), 0);
    s_ncm.ep_notif = ((tusb_desc_endpoint_t const *)p)->bEndpointAddress;
    len += tu_desc_len(p);
    p = tu_desc_next(p);

    while (tu_desc_type(p) == TUSB_DESC_INTERFACE && len <= max_len) {
        TU_ASSERT(((tusb_desc_interface_t const *)p)->bInterfaceClass ==
                      TUSB_CLASS_CDC_DATA, 0);
        len += tu_desc_len(p);
        p = tu_desc_next(p);
    }
    TU_ASSERT(tu_desc_type(p) == TUSB_DESC_ENDPOINT, 0);
    TU_ASSERT(usbd_open_edpt_pair(rhport, p, 2, TUSB_XFER_BULK, &s_ncm.ep_out,
                                  &s_ncm.ep_in), 0);
    len += 2u * sizeof(tusb_desc_endpoint_t);
    return len;
}

static bool ncm_control(uint8_t rhport, uint8_t stage,
                        tusb_control_request_t const *req)
{
    if (req->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD) {
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        if (req->wIndex != s_ncm.itf + 1u) {
            return false;
        }
        if (req->bRequest == TUSB_REQ_GET_INTERFACE) {
            return tud_control_xfer(rhport, req, &s_ncm.alt, 1);
        }
        if (req->bRequest == TUSB_REQ_SET_INTERFACE && req->wValue < 2) {
            s_ncm.alt = (uint8_t)req->wValue;
            s_alt_sets++;
            tud_control_status(rhport, req);
            if (s_ncm.alt == 1) {
                ESP_LOGW(TAG, "the computer switched the adapter on");
                /*
                 * An adapter switched off and on again may have left a
                 * transfer of ours that the host never finished; the stack
                 * knows whether the endpoint is still taken, and our own flags
                 * follow it rather than waiting for a completion that will not
                 * come.
                 */
                if (!usbd_edpt_busy(rhport, s_ncm.ep_out)) {
                    s_out_cur = 0;
                    out_arm();
                }
                if (s_ncm.notif_busy && !usbd_edpt_busy(rhport, s_ncm.ep_notif)) {
                    s_ncm.notif_busy = false;
                }
                if (xSemaphoreTake(s_in_lock, portMAX_DELAY) == pdTRUE) {
                    if (s_in_busy && !usbd_edpt_busy(rhport, s_ncm.ep_in)) {
                        s_in_busy = false;
                        s_in_head = (uint8_t)((s_in_head + 1u) % IN_BUFS);
                        s_in_nfin--;
                    }
                    xSemaphoreGive(s_in_lock);
                }
                s_ncm.notif_state = 1;
                notif_next();
                in_kick_deferred(NULL);
            }
            return true;
        }
        return false;
    }

    if (req->bmRequestType_bit.type != TUSB_REQ_TYPE_CLASS ||
        req->wIndex != s_ncm.itf) {
        return false;
    }
    switch (req->bRequest) {
    case 0x80: /* GET_NTB_PARAMETERS */
        if (stage == CONTROL_STAGE_SETUP) {
            return tud_control_xfer(rhport, req, (void *)(uintptr_t)k_ntb_params,
                                    sizeof(k_ntb_params));
        }
        return true;
    case 0x43: /* SET_ETHERNET_PACKET_FILTER - everything passes anyway */
        if (stage == CONTROL_STAGE_SETUP) {
            return tud_control_status(rhport, req);
        }
        return true;
    case 0x83: /* GET_NTB_FORMAT: always NTB-16 */
        if (stage == CONTROL_STAGE_SETUP) {
            static const uint8_t fmt[2] = {0, 0};
            return tud_control_xfer(rhport, req, (void *)(uintptr_t)fmt, 2);
        }
        return true;
    case 0x84: /* SET_NTB_FORMAT */
        if (stage == CONTROL_STAGE_SETUP) {
            return (req->wValue == 0) && tud_control_status(rhport, req);
        }
        return true;
    case 0x85: { /* GET_NTB_INPUT_SIZE */
        if (stage != CONTROL_STAGE_SETUP) {
            return true;
        }
        static uint8_t cur[8];
        wr32(cur, s_ncm.in_max);
        wr16(cur + 4, s_ncm.in_max_dg);
        wr16(cur + 6, 0);
        return tud_control_xfer(rhport, req, cur, req->wLength >= 8 ? 8 : 4);
    }
    case 0x86: /* SET_NTB_INPUT_SIZE */
        if (stage == CONTROL_STAGE_SETUP) {
            if (req->wLength != 4 && req->wLength != 8) {
                return false;
            }
            memset(s_ncm.in_size_req, 0, sizeof(s_ncm.in_size_req));
            return tud_control_xfer(rhport, req, s_ncm.in_size_req, req->wLength);
        }
        if (stage == CONTROL_STAGE_DATA) {
            const uint32_t want = rd32(s_ncm.in_size_req);
            if (want < 2048u || want > 65535u) {
                return false;
            }
            const uint16_t dg = (req->wLength == 8) ? rd16(s_ncm.in_size_req + 4) : 0;
            if (xSemaphoreTake(s_in_lock, portMAX_DELAY) == pdTRUE) {
                s_ncm.in_max = (want < NTB_IN_MAX) ? want : NTB_IN_MAX;
                s_ncm.in_max_dg = (dg == 0 || dg > NTB_IN_DGRAMS) ? NTB_IN_DGRAMS : dg;
                xSemaphoreGive(s_in_lock);
            }
            ESP_LOGW(TAG, "the computer takes blocks of %u bytes, %u frames",
                     (unsigned)want, (unsigned)dg);
        }
        return true;
    default:
        return false;
    }
}

static bool ncm_xfer(uint8_t rhport, uint8_t ep, xfer_result_t result,
                     uint32_t xferred)
{
    (void)rhport;
    if (ep == s_ncm.ep_out) {
        if (result != XFER_RESULT_SUCCESS) {
            s_bad++;
            out_arm();
            return true;
        }
        out_done(xferred);
    } else if (ep == s_ncm.ep_in) {
        if (xSemaphoreTake(s_in_lock, portMAX_DELAY) == pdTRUE) {
            if (s_in_busy) {
                s_in_busy = false;
                s_in_head = (uint8_t)((s_in_head + 1u) % IN_BUFS);
                s_in_nfin--;
            }
            in_kick_locked();
            xSemaphoreGive(s_in_lock);
        }
    } else if (ep == s_ncm.ep_notif) {
        s_ncm.notif_busy = false;
        notif_next();
    }
    return true;
}

static const usbd_class_driver_t k_ncm_driver = {
    .name = "NCM",
    .init = ncm_init,
    .deinit = ncm_deinit,
    .reset = ncm_reset,
    .open = ncm_open,
    .control_xfer_cb = ncm_control,
    .xfer_cb = ncm_xfer,
    .xfer_isr = NULL,
    .sof = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *count)
{
    *count = 1;
    return &k_ncm_driver;
}

void tud_mount_cb(void)
{
    s_host = true;
    ESP_LOGW(TAG, "a computer configured the adapter");
}

void tud_umount_cb(void)
{
    s_host = false;
    s_ncm.alt = 0;
}

/* ---- the console's serial port ------------------------------------------ */

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding)
{
    (void)itf;
    /* The Arduino convention: a port opened at 1200 baud asks for the
     * bootloader.  Done from the USB task's loop, not here. */
    if (coding->bit_rate == 1200) {
        s_dl_req = true;
    }
}

int32_t ag_port_usbnet_con_read(void *buf, uint32_t len)
{
    if (!s_up || buf == NULL || len == 0 || !tud_cdc_n_available(0)) {
        return 0;
    }
    return (int32_t)tud_cdc_n_read(0, buf, len);
}

int32_t ag_port_usbnet_con_write(const void *buf, uint32_t len)
{
    if (buf == NULL) {
        return -AG_EINVAL;
    }
    if (!s_up || !tud_ready()) {
        return (int32_t)len; /* no computer: swallowed, not stalled */
    }
    /* Written whether or not the far program raised DTR - plenty of tools do
     * not - but waited for only when it did: with DTR down TinyUSB lets the
     * FIFO overwrite its oldest bytes, so a port nobody reads never stalls. */
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t       done = 0;
    /* A line logged from the USB task itself must not wait for the FIFO to
     * drain: only that task drains it. */
    const int max_waits = (xTaskGetCurrentTaskHandle() == s_task) ? 0 : 50;
    for (int waits = 0; done < len; ) {
        const uint32_t n = tud_cdc_n_write(0, p + done, len - done);
        done += n;
        (void)tud_cdc_n_write_flush(0);
        if (done < len) {
            if (!tud_cdc_n_connected(0) || waits >= max_waits) {
                return (int32_t)len; /* the rest is lost, as on a UART */
            }
            vTaskDelay(1);
            waits++;
        }
    }
    return (int32_t)done;
}

/* ---- download mode -------------------------------------------------------- */

/*
 * Restart into the ROM's download mode on USB-Serial-JTAG.  The order matters,
 * and each step was found by a board that vanished without it: the host must
 * see this device leave (else Windows keeps a dead instance and the download
 * port never appears), and the PHY must be handed back to USB-Serial-JTAG,
 * because the ROM brings up its download port on whatever the PHY selects.
 */
static void restart_into_download(void)
{
    ESP_LOGW(TAG, "1200 baud: restarting into download mode");
    tud_disconnect();
    vTaskDelay(pdMS_TO_TICKS(300));
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG,
                        RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL |
                            RTC_CNTL_USB_PAD_ENABLE);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_PHY_SEL);
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

/* ---- the USB task ------------------------------------------------------- */

static void usb_task(void *arg)
{
    (void)arg;
    while (s_run) {
        tud_task_ext(50, false);
        if (s_dl_req) {
            restart_into_download();
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ---- the contract ----------------------------------------------------------- */

static void reinstall_jtag(void)
{
    usb_serial_jtag_driver_config_t jc = {
        .rx_buffer_size = JTAG_RX,
        .tx_buffer_size = JTAG_TX,
    };
    (void)usb_serial_jtag_driver_install(&jc);
    s_jtag_was_up = false;
}

static void free_buffers(void)
{
    for (int i = 0; i < IN_BUFS; i++) {
        heap_caps_free(s_in[i]);
        s_in[i] = NULL;
    }
    for (int i = 0; i < OUT_BUFS; i++) {
        heap_caps_free(s_out[i]);
        s_out[i] = NULL;
    }
}

static bool alloc_buffers(void)
{
    const uint32_t caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    for (int i = 0; i < IN_BUFS; i++) {
        s_in[i] = heap_caps_malloc(NTB_IN_MAX + 8u, caps);
        if (s_in[i] == NULL) {
            return false;
        }
    }
    for (int i = 0; i < OUT_BUFS; i++) {
        s_out[i] = heap_caps_malloc(NTB_OUT_MAX, caps);
        if (s_out[i] == NULL) {
            return false;
        }
    }
    return true;
}

ag_err_t ag_port_usbnet_start(void)
{
    if (s_up) {
        return -AG_EBUSY;
    }
    if (esp_wifi_get_mac(WIFI_IF_STA, s_mac) != ESP_OK) {
        return -AG_ENODEV; /* the radio is off: `wifi on` first */
    }
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 6; i++) {
        s_mac_str[2 * i] = hex[s_mac[i] >> 4];
        s_mac_str[2 * i + 1] = hex[s_mac[i] & 15];
    }
    s_mac_str[12] = '\0';

    if (s_in_lock == NULL) {
        s_in_lock = xSemaphoreCreateMutex();
        if (s_in_lock == NULL) {
            return -AG_ENOMEM;
        }
    }
    if (!alloc_buffers()) {
        free_buffers();
        return -AG_ENOMEM;
    }
    s_in_head = 0;
    s_in_nfin = 0;
    s_in_busy = false;
    s_kick_queued = false;
    fill_reset();
    s_to_air = s_to_air_drop = s_to_usb = s_to_usb_drop = s_bad = 0;
    s_in_blocks = s_in_refused = 0;
    s_alt_sets = 0;
    s_host = false;
    s_dl_req = false;

    /* The PHY from the console, exactly as usbd_hw.c does it. */
    s_jtag_was_up = usb_serial_jtag_is_driver_installed();
    if (s_jtag_was_up) {
        (void)usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
        (void)usb_serial_jtag_driver_uninstall();
    }
    usb_phy_status_t st = USB_PHY_STATUS_FREE;
    if (usb_phy_get_phy_status(USB_PHY_TARGET_INT, &st) == ESP_OK &&
        st != USB_PHY_STATUS_FREE) {
        reinstall_jtag();
        free_buffers();
        return -AG_EBUSY;
    }
    const usb_phy_config_t phy = {
        .controller = USB_PHY_CTRL_OTG,
        .target = USB_PHY_TARGET_INT,
        .otg_mode = USB_OTG_MODE_DEVICE,
    };
    if (usb_new_phy(&phy, &s_phy) != ESP_OK) {
        reinstall_jtag();
        free_buffers();
        return -AG_EIO;
    }
    /* The two-argument form: esp_tinyusb's config names no RHPORT0 mode,
     * because esp_tinyusb says it at run time the same way. */
    const tusb_rhport_init_t rh = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_FULL,
    };
    if (!tusb_init(RHPORT, &rh)) {
        (void)usb_del_phy(s_phy);
        s_phy = NULL;
        reinstall_jtag();
        free_buffers();
        return -AG_EIO;
    }

    s_up = true;
    s_run = true;
    /* Above the radio's own tasks it is not; beside the console's, it is. */
    if (xTaskCreatePinnedToCore(usb_task, "usbnet", 4096, NULL, 6, &s_task,
                                tskNO_AFFINITY) != pdPASS) {
        s_up = false;
        s_run = false;
        (void)tusb_deinit(RHPORT);
        (void)usb_del_phy(s_phy);
        s_phy = NULL;
        reinstall_jtag();
        free_buffers();
        return -AG_ENOMEM;
    }

    /* The station's frames are the computer's from here on.  The link
     * callback answers once with the state as it is - before the bounce timer
     * exists, so the session does not open by pulling its own cable. */
    s_link = false;
    s_cable_out = false;
    if (ag_port_wifi_sta_divert(on_air_frame, on_air_link) != AG_OK) {
        (void)ag_port_usbnet_stop();
        return -AG_ENODEV;
    }
    if (s_bounce_timer == NULL) {
        const esp_timer_create_args_t ta = {
            .callback = bounce_back,
            .name = "usbnet.cable",
        };
        (void)esp_timer_create(&ta, &s_bounce_timer);
    }
    page_start();
    ESP_LOGW(TAG, "up: adapter %s, the board at 192.168.7.1", s_mac_str);
    return AG_OK;
}

ag_err_t ag_port_usbnet_stop(void)
{
    if (!s_up) {
        return AG_OK;
    }
    /* Frames back to this board first, so nothing lands in a dying buffer. */
    (void)ag_port_wifi_sta_divert(NULL, NULL);
    s_up = false;
    s_run = false;
    for (int i = 0; i < 25 && s_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    (void)tusb_deinit(RHPORT);
    if (s_phy != NULL) {
        (void)usb_del_phy(s_phy);
        s_phy = NULL;
    }
    if (s_bounce_timer != NULL) {
        (void)esp_timer_stop(s_bounce_timer);
    }
    page_stop();
    s_host = false;
    s_link = false;
    s_cable_out = false;
    s_ncm.alt = 0;
    /* Under the lock: lwIP's thread may be on its way into in_append. */
    if (xSemaphoreTake(s_in_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        free_buffers();
        xSemaphoreGive(s_in_lock);
    }
    if (s_jtag_was_up) {
        reinstall_jtag();
    }
    return AG_OK;
}

ag_err_t ag_port_usbnet_status(ag_usbnet_status_t *out)
{
    if (out == NULL) {
        return -AG_EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->up = s_up;
    out->host = s_up && s_host;
    out->card = s_up && s_ncm.alt == 1;
    out->link = s_link;
    out->console = s_up && tud_cdc_n_connected(0);
    memcpy(out->mac, s_mac, sizeof(out->mac));
    out->to_air = s_to_air;
    out->to_air_drop = s_to_air_drop;
    out->to_usb = s_to_usb;
    out->to_usb_drop = s_to_usb_drop;
    out->bad_blocks = s_bad;
    out->in_blocks = s_in_blocks;
    out->in_refused = s_in_refused;
    out->in_waiting = s_in_nfin;
    out->in_busy = s_in_busy;
    out->in_ep_busy = s_up && s_ncm.ep_in != 0 && usbd_edpt_busy(RHPORT, s_ncm.ep_in);
    out->alt_sets = s_alt_sets;
    if (s_up && s_pnetif != NULL) {
        memcpy(out->page_ip, k_page_ip, 4);
    }
    return AG_OK;
}

#endif /* SOC_USB_OTG_SUPPORTED */

#endif /* CONFIG_ARGON_USB_NET */
