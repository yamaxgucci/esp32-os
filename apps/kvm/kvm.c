/*
 * ArgonOS - KVM.AXE: a phone types on the computer this board is plugged into.
 *
 *   run kvm.axe            serve on port 80
 *   run kvm.axe 8080       somewhere else
 *
 * The board is two things at once and neither of them knows about the other.
 * On its OTG port it is a USB keyboard and mouse, which is what /dev/usbhid0
 * is; on its radio it is a web server, which is what this file mostly is.  In
 * between there is one line of text per event and a table that turns it into a
 * HID report (apps/common/kvm).
 *
 * What this buys over any remote desktop is one thing and it is the whole
 * point: the far machine runs nothing.  No agent, no driver, no port open, no
 * account - it sees a keyboard.  So it works at the BIOS, at the boot menu, at
 * the login screen, at a blue screen and at a desktop that has stopped
 * answering, which is the entire list of moments when a remote desktop is what
 * you actually needed and cannot have.
 *
 * What it does not buy, and will not: a picture.  A PC does not send its screen
 * out over USB - there is no such thing as a USB display class, and everything
 * sold as one carries a driver for the far machine.  That is M2's problem and
 * it is solved by different means; see docs/14-usb-kvm.md.
 *
 * The connection is a WebSocket rather than a request per event.  A finger on a
 * trackpad produces something like sixty events a second, and sixty sets of
 * HTTP headers and sixty round trips a second is the difference between a
 * pointer that follows a finger and one that arrives after it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
/* Dongles in the field run the OS they were sold with and take KVM.AXE over
 * the air alone, so this image must load on the oldest of them: 0.76 is what
 * the update path (sys->ota, sys->disk) needs, and everything newer is asked
 * for with AG_HAS.  Built at the header's own minor, a new KVM.AXE refused to
 * load on a 0.76 dongle and took it off the relay (18 Nov 2026). */
#define AG_APP_ABI_MINOR 76u
#include <argon/argon.h>
#include <argon/libc.h>

#include <stdio.h>
#include <string.h>

#include "ag_kvm.h"
#include "ag_vid.h"
#include "ag_kvmws.h"
#include "kvm_page.h"

/* 10 KB of stack: measured, it uses 6.3 KB of 16 (mem /t, 18 Nov 2026), and on
 * the dongle every kilobyte of internal SRAM is one the radios need. */
AG_APP_SIZED("KVM", "1.0", "argon", AG_AXE_NEEDS_NET, 10240u, 0u);

#define KVM_PORT 80u

#define REQ_MAX 1024u  /* an HTTP request that does not fit is not one of ours */
#define WS_RX 4096u    /* frames in flight; an event is a dozen bytes, a
                        * clipboard paste rather more                        */
#define FRAMES_MAX 12  /* reports one line can produce                        */
#define VID_CHUNK 1024u /* one read off the serial pipe                       */

/*
 * How many picture messages may be forwarded before going round the loop
 * again.  There has to be a limit: the far machine can produce tiles faster
 * than anything here consumes them, and a loop that forwarded until the pipe
 * ran dry would stop reading the phone's keystrokes while it did.  Input is
 * the thing that must never wait.
 */
#define VID_BURST 8

/* How long the loop sleeps when nothing at all happened.  Short, because it
 * is also the worst case a keystroke waits before anything looks at it. */
#define IDLE_MS 4u
#define REQ_TIMEOUT_MS 3000u
#define SEND_TIMEOUT_MS 3000u
#define STATUS_MS 1000u

/*
 * How long a picture message may take to reach the phone before the phone is
 * declared gone.  Long, on purpose: see the note above ws_send_ms.
 */
#define VID_SEND_MS 15000u

/*
 * How long a report may wait for the endpoint.  One report per interface per
 * millisecond is what a full-speed interrupt endpoint gives, so a burst of a
 * dozen needs a dozen milliseconds; beyond that something is wrong with the
 * cable rather than busy, and holding the socket while it sorts itself out
 * would make the next event later still.
 */
#define WRITE_BUDGET_MS 250u

typedef struct {
    ag_handle_t dev;  /* /dev/usbhid0                                       */
    ag_handle_t vid;  /* /dev/usbcdc0, or -1 when this build has no pipe    */
    ag_handle_t lfd;  /* the listening socket                               */
    ag_handle_t ws;   /* the phone, or -1                                   */

    uint8_t *rx;    /* WS_RX                                                */
    char    *req;   /* REQ_MAX                                              */
    uint8_t *vbuf;  /* AG_VID_MAX_MSG - the framer's buffer                 */
    uint8_t *vchunk; /* VID_CHUNK                                           */
    void    *mem;

    size_t rx_n;

    ag_vid_rx_t vrx;

    ag_kvm_state_t st;
    uint32_t       lines;
    uint32_t       reports;
    uint32_t       refused;
    uint32_t       tiles;   /* picture messages forwarded to the phone      */

    /* Config the agent sets and the board keeps in /sys/KVMCFG.TXT, so a
     * dongle remembers its network and password across unplugging. */
    char ssid[64];
    char wpass[64];
    char webpass[64]; /* the page's password; empty means the page is open  */
    bool have_cfg;    /* a network has been configured                      */
    bool authed;      /* this phone has given the password (or none is set) */
    bool panel;       /* the board's own screen is ours to draw on          */

    /*
     * Relay (reverse tunnel).  With a public IP nowhere near it, the board
     * cannot be dialled from a phone on the far side of a home router.  So it
     * dials out instead: it opens a connection to a VPS that has a public IP
     * and parks it there, and the relay glues a phone's connection to that
     * parked one.  No port open at home, no always-on machine - just the board
     * calling out, which a home router passes unaided.  Off unless the file
     * C:\KVMRLY.TXT (host, port, secret - one per line) is present; the LAN
     * listener stays up alongside it as a fallback.
     */
    bool        use_relay;
    char        relay_host[80];  /* VPS host NAME - dialled over TLS, verified */
    uint16_t    relay_port;      /* the relay's board port                     */
    char        relay_secret[64];
    char        relay_id[48];    /* this board's public id, or empty = auto    */
    bool        allow_update;    /* the relay may push app/system updates      */
    char        eff_id[48];      /* the id actually in use: relay_id or derived */
    char        node[17];        /* this board, for the relay: C:\KVMNODE.TXT  */
    bool        id_busy;         /* the relay said another board holds our id  */
    ag_handle_t relay;           /* the parked outbound socket, or -1          */
    uint32_t    relay_next_dial; /* backoff: do not redial before this         */
    uint32_t    relay_born;      /* when the parked socket was dialled         */
    char        relay_diag[200]; /* the last dial and how it ended, for /kvmlog */
    uint32_t    relay_dials;

    /* The console bridge (CON_PORT): the machine's serial port, which is the
     * vendor pipe seen by Linux's generic usbserial as /dev/ttyUSB0, joined to
     * one TCP client - and that client may also type on the keyboard. */
    ag_handle_t clfd;            /* the listener                               */
    ag_handle_t con;             /* the client, or -1                          */
    bool        con_auth;        /* it has given the web password              */
    uint8_t     con_in[600];     /* its bytes not yet parsed                   */
    size_t      con_n;

    /* The same bridge over Bluetooth LE, for when there is no network at all:
     * the board's peripheral service 0xFFF0, writes to 0xFFF2, notifications
     * from 0xFFF1.  See ble_service. */
    bool        ble_on;          /* advertising was started                    */
    bool        ble_auth;        /* the connected client gave the password     */
    uint32_t    sess_serial;     /* this bridge session: bytes to the port     */
    bool        ws_con;          /* the page shows the machine's serial console */
    uint32_t    sess_typed;      /* ... and bytes typed on the keyboard        */
    uint32_t    ble_rx;          /* payload bytes taken from the client        */
    uint32_t    ble_acked;       /* ble_rx as last reported to it              */
    uint8_t     ble_out[248];    /* machine output read but not yet notified   */
    uint32_t    ble_out_n;

    /* An agent has spoken on the pipe (every agent says HELLO when it
     * connects).  Until then the pipe may be a serial login on a machine with
     * no agent at all, and the board's own frames would be typed into it. */
    bool        agent;

    /* Bridge bytes for the machine that its port has not taken yet.  While
     * any wait here, neither bridge takes more from its client - TCP's window
     * and the Bluetooth credits hold the sender - so a slow tty loses nothing
     * (video_out gives up after 200 ms, which is right for pictures only). */
    uint8_t     mout[600];
    uint32_t    mout_n;
} kvm_t;

/* The phone went away, for whatever reason; declared here because the picture
 * pump finds out about it as often as the socket loop does. */
static void ws_drop(kvm_t *k, const char *why);
static void machine_discard(kvm_t *k);
static bool machine_queue(kvm_t *k, const uint8_t *data, uint32_t len);
static void session_end(kvm_t *k, const char *chan, const char *why);
static bool bridge_open(const kvm_t *k);

/* Credentials off the pipe; declared here because the picture pump is where a
 * config message is noticed, above where the handler is defined. */
static void kvm_apply_config(kvm_t *k, const uint8_t *p, uint32_t len);

/* ------------------------------------------------------------------------ */
/* Sockets                                                                  */
/* ------------------------------------------------------------------------ */

/*
 * A whole buffer out, or a failure.  The sockets here are non-blocking, so a
 * short send is normal and not an error; what is an error is giving up on half
 * a WebSocket frame, because the far end has no way to resynchronise.
 */
static bool send_all_ms(ag_handle_t s, const void *buf, size_t len,
                        uint32_t ms)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t         off = 0;
    const uint32_t deadline = ag_millis() + ms;

    while (off < len) {
        const int32_t n = ag_net_send(s, p + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n == -AG_EAGAIN) {
            if ((int32_t)(ag_millis() - deadline) >= 0) {
                return false;
            }
            ag_delay(2);
            continue;
        }
        return false;
    }
    return true;
}

static bool send_all(ag_handle_t s, const void *buf, size_t len)
{
    return send_all_ms(s, buf, len, SEND_TIMEOUT_MS);
}

/*
 * A frame out.  The deadline is a parameter because the two kinds of traffic
 * want different patience, and the difference is not a detail.
 *
 * A status line is small and if it will not go the phone is gone.  A picture
 * message is the far machine's screen arriving faster than the phone can draw
 * it, and that is not a failure - it is the flow control working.  The socket
 * fills, this blocks, the board stops reading the cable, the cable's buffer
 * fills, and the agent's own write blocks: back-pressure all the way to the
 * machine producing the pixels, which is exactly where it should end up.
 * Giving up early instead - which this did, with three seconds - drops the
 * phone under load and reconnects it, forever.
 *
 * A frame is never half-sent.  Once the header is out the far end is waiting
 * for exactly that many bytes, so there is no such thing as abandoning the
 * payload and keeping the connection.
 */
static bool ws_send_ms(kvm_t *k, uint8_t opcode, const void *payload,
                       size_t len, uint32_t ms)
{
    uint8_t        hdr[4];
    const uint32_t hn = ag_kvmws_header(hdr, opcode, len);

    if (k->ws < 0 || hn == 0) {
        return false;
    }
    if (!send_all_ms(k->ws, hdr, hn, ms)) {
        return false;
    }
    return len == 0 || send_all_ms(k->ws, payload, len, ms);
}

static bool ws_send(kvm_t *k, uint8_t opcode, const void *payload, size_t len)
{
    return ws_send_ms(k, opcode, payload, len, SEND_TIMEOUT_MS);
}

/* ------------------------------------------------------------------------ */
/* The device                                                               */
/* ------------------------------------------------------------------------ */

static void send_frames(kvm_t *k, const ag_usbhid_frame_t *f, int n)
{
    if (n <= 0) {
        return;
    }

    const uint8_t *p = (const uint8_t *)f;
    const size_t   total = (size_t)n * AG_USBHID_FRAME;
    size_t         off = 0;
    const uint32_t deadline = ag_millis() + WRITE_BUDGET_MS;

    while (off < total) {
        const int32_t w = ag_dev_write(k->dev, p + off, total - off);
        if (w > 0) {
            off += (size_t)w;
            k->reports += (uint32_t)(w / (int32_t)AG_USBHID_FRAME);
            continue;
        }
        if (w == -AG_EAGAIN) {
            if ((int32_t)(ag_millis() - deadline) >= 0) {
                break;
            }
            ag_delay(1);
            continue;
        }
        /*
         * -AG_ENODEV: the cable is out, or the far machine has not enumerated
         * us.  Not worth a message per event - the phone sees it in the status
         * line, which is where a person is already looking.
         */
        break;
    }
    if (off < total) {
        k->refused += (uint32_t)((total - off) / AG_USBHID_FRAME);
    }
}

/* Everything up: sent when the phone goes away, however it goes away. */
static void release_all(kvm_t *k)
{
    ag_usbhid_frame_t f[FRAMES_MAX];
    const int         n = ag_kvm_parse("R", 1, &k->st, f, FRAMES_MAX);
    if (n > 0) {
        send_frames(k, f, n);
    }
}

/* ------------------------------------------------------------------------ */
/* One line from the phone                                                  */
/* ------------------------------------------------------------------------ */

/*
 * "T <text>" is handled here rather than in the parser because it is the one
 * line that produces an unbounded number of reports: a pasted password is two
 * frames per character and there is no buffer worth sizing for the longest
 * thing somebody might paste.  So it is a loop over ag_kvm_type_frames, which
 * stops when the buffer is full and says where it got to.
 */
static void type_text(kvm_t *k, const char *text, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ag_usbhid_frame_t f[FRAMES_MAX];
        size_t            used = 0;
        const int n = ag_kvm_type_frames(&k->st.kbd, text + off, len - off, f,
                                         FRAMES_MAX, &used);
        if (n <= 0 || used == 0) {
            break;
        }
        send_frames(k, f, n);
        off += used;
    }
}

static void handle_line(kvm_t *k, const char *line, size_t len)
{
    k->lines++;

    /* "P <password>": the phone proving it may drive.  The reply tells the
     * page whether to go on or ask again.  A board with no password set is
     * open, and says so.  A session already authed - the relay checked the
     * password on the way in - stays authed whatever is sent here: the page
     * sends what it has stored, possibly nothing, and that must not undo it. */
    if (len >= 1 && line[0] == 'P' && (len == 1 || line[1] == ' ')) {
        const char  *pw = (len >= 2) ? line + 2 : "";
        const size_t pwn = (len >= 2) ? len - 2 : 0;
        const size_t wl = strlen(k->webpass);
        k->authed = k->authed || (wl == 0) ||
                    (pwn == wl && memcmp(pw, k->webpass, wl) == 0);
        (void)ws_send(k, AG_KVMWS_TEXT, k->authed ? "A 1" : "A 0", 3);
        return;
    }
    /* Everything else is control, and control waits for the password. */
    if (!k->authed) {
        return;
    }

    if (len >= 2 && line[0] == 'T' && line[1] == ' ') {
        type_text(k, line + 2, len - 2);
        return;
    }
    /* The machine's serial console on the page - the one way to see a Linux
     * box's output from anywhere, through the relay.  The TCP and Bluetooth
     * bridges, when one is open, keep the port; the page is told so. */
    if (len == 3 && line[0] == 'C' && line[1] == ' ') {
        const bool on = line[2] == '1';
        if (on && bridge_open(k)) {
            (void)ws_send(k, AG_KVMWS_TEXT, "C busy", 6);
            return;
        }
        if (k->ws_con && !on) {
            session_end(k, "web", "console closed");
            machine_discard(k);
        }
        k->ws_con = on;
        (void)ws_send(k, AG_KVMWS_TEXT, on ? "C on" : "C off", on ? 4 : 5);
        return;
    }
    if (len >= 2 && line[0] == 'D' && line[1] == ' ') {
        if (k->ws_con && !bridge_open(k)) {
            if (machine_queue(k, (const uint8_t *)line + 2, (uint32_t)(len - 2))) {
                k->sess_serial += (uint32_t)(len - 2);
            } else {
                (void)ws_send(k, AG_KVMWS_TEXT, "C full", 6);
            }
        }
        return;
    }

    ag_usbhid_frame_t f[FRAMES_MAX];
    const int         n = ag_kvm_parse(line, len, &k->st, f, FRAMES_MAX);
    if (n > 0) {
        send_frames(k, f, n);
    }
}

/* ------------------------------------------------------------------------ */
/* The picture                                                              */
/* ------------------------------------------------------------------------ */

/*
 * Bytes off the serial pipe, messages on to the phone.  Nothing here looks
 * inside a message, and that is the whole design: the far machine compresses,
 * the phone decodes, and this board is a length prefix and a socket.  An ESP32
 * that never touches a pixel needs no frame buffer, no codec and no CPU worth
 * measuring, so the wire is the limit rather than we are.
 *
 * Returns true when it moved something, which is how the main loop knows
 * whether it may sleep.
 */
static bool pump_video(kvm_t *k)
{
    if (k->vid < 0 || (k->con >= 0 && k->con_auth) || k->ble_auth ||
        k->ws_con) {
        return false; /* a bridge or the page console owns the pipe */
    }

    bool moved = false;

    for (int burst = 0; burst < VID_BURST; burst++) {
        /*
         * Drain first, read second, and never read more than there is room
         * for.  The order is the whole of it: a read carries about two
         * messages, so a loop that alternated one read with one message would
         * take in twice what it gave out, fill the buffer, and start throwing
         * away the tail of every read.  That is not a slow picture, it is no
         * picture at all - the framer spends the rest of its life hunting for
         * a header - and it is what this did until the emulator showed a
         * resync counter in the hundreds beside two messages delivered.
         */
        ag_vid_msg_t msg;
        while (ag_vid_rx_next(&k->vrx, &msg)) {
            moved = true;
            k->agent = true;
            if (msg.type == AG_VID_CONFIG) {
                /* Not a picture: the agent is configuring the dongle.  Handle
                 * it here and never forward it on to the phone. */
                kvm_apply_config(k, msg.payload, msg.len);
                continue;
            }
            if (k->ws < 0 || !k->authed) {
                continue; /* no phone, or one that has not given the password */
            }
            if (!ws_send_ms(k, AG_KVMWS_BIN, msg.raw, msg.raw_len,
                            VID_SEND_MS)) {
                ws_drop(k, "the picture could not be sent");
                return moved;
            }
            k->tiles++;
        }

        uint32_t room = ag_vid_rx_room(&k->vrx);
        if (room == 0) {
            break; /* cannot happen after a drain, and not worth trusting */
        }
        if (room > VID_CHUNK) {
            room = VID_CHUNK;
        }
        const int32_t n = ag_dev_read(k->vid, k->vchunk, room);
        if (n <= 0) {
            break; /* -AG_EAGAIN with nothing there, or no cable */
        }
        (void)ag_vid_rx_feed(&k->vrx, k->vchunk, (uint32_t)n);
        moved = true;
    }
    return moved;
}

/* A message from the phone that is not input: clipboard text, or a request for
 * a whole screen.  It goes to the far machine's agent as it stands. */
static void video_out(kvm_t *k, const uint8_t *data, uint32_t len)
{
    if (k->vid < 0 || data == NULL || len == 0) {
        return;
    }
    uint32_t       off = 0;
    const uint32_t deadline = ag_millis() + 200u;

    while (off < len) {
        const int32_t w = ag_dev_write(k->vid, data + off, len - off);
        if (w > 0) {
            off += (uint32_t)w;
            continue;
        }
        if (w == -AG_EAGAIN) {
            if ((int32_t)(ag_millis() - deadline) >= 0) {
                break;
            }
            ag_delay(1);
            continue;
        }
        break; /* nothing at the other end */
    }
}

/* ------------------------------------------------------------------------ */
/* Configuration: the one thing the far machine cannot supply through a      */
/* keyboard, because the keyboard is the board.  The agent sends which Wi-Fi */
/* to join and a password for the page; the board keeps it in a file so an   */
/* unplugged dongle remembers, and joins on its own on the next boot.        */
/* ------------------------------------------------------------------------ */

#define KVM_CFG_PATH "c:\\KVMCFG.TXT"
#define KVM_RELAY_PATH "c:\\KVMRLY.TXT"
#define RELAY_RECYCLE_MS 90000u /* redial an unused parked socket this often,
                                 * to keep the NAT mapping alive and to notice
                                 * a connection the router has quietly dropped */
#define RELAY_RETRY_MS 3000u    /* and do not hammer a VPS that is down        */
#define REQ_NOTREADY ((size_t)-1) /* read_relay_request: no phone yet, keep it */

/* Copy one NUL-separated field out of a bounded buffer, advancing past it. */
static const char *take_field(char *dst, size_t cap, const char *s,
                              uint32_t *rem)
{
    uint32_t i = 0;
    while (i < *rem && s[i] != 0) {
        i++;
    }
    size_t L = (i < cap) ? i : cap - 1;
    memcpy(dst, s, L);
    dst[L] = 0;
    const uint32_t adv = (i < *rem) ? i + 1 : i; /* skip the NUL if present */
    *rem -= adv;
    return s + adv;
}

static void kvm_join(kvm_t *k)
{
    if (k->have_cfg && k->ssid[0] != 0 && ag_wifi_available()) {
        (void)ag_wifi_connect(k->ssid, k->wpass, NULL);
    }
}

static void kvm_read_cfg(kvm_t *k)
{
    const ag_handle_t h = ag_open(KVM_CFG_PATH, AG_O_RDONLY);
    if (h < 0) {
        return;
    }
    char          buf[256];
    const int32_t n = ag_read(h, buf, sizeof(buf) - 1);
    (void)ag_close(h);
    if (n <= 0) {
        return;
    }
    buf[n] = 0;
    /* Four lines: ssid, pass, webpass, and an optional relay id (the label the
     * phone reaches this board by - empty means the relay derives one).  Older
     * files have only the first three; the id then stays empty, which is auto. */
    char        *into[4] = {k->ssid, k->wpass, k->webpass, k->relay_id};
    const size_t cap[4] = {sizeof(k->ssid), sizeof(k->wpass),
                           sizeof(k->webpass), sizeof(k->relay_id)};
    char *p = buf;
    for (int i = 0; i < 4 && p != NULL; i++) {
        char  *nl = strchr(p, '\n');
        size_t L = nl ? (size_t)(nl - p) : strlen(p);
        if (L > 0 && p[L - 1] == '\r') {
            L--;
        }
        if (L >= cap[i]) {
            L = cap[i] - 1;
        }
        memcpy(into[i], p, L);
        into[i][L] = 0;
        p = nl ? nl + 1 : NULL;
    }
    k->have_cfg = (k->ssid[0] != 0);
    k->authed = (k->webpass[0] == 0);
}

static void kvm_write_cfg(kvm_t *k)
{
    const ag_handle_t h =
        ag_open(KVM_CFG_PATH, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) {
        ag_printf("could not save config (%d)\n", (int)h);
        return;
    }
    char      buf[256];
    const int n = snprintf(buf, sizeof(buf), "%s\n%s\n%s\n%s\n", k->ssid,
                           k->wpass, k->webpass, k->relay_id);
    if (n > 0) {
        (void)ag_write(h, buf, (size_t)n);
    }
    (void)ag_close(h);
}

/* C:\KVMRLY.TXT, three lines: VPS host NAME, board port, secret.  Present means
 * "reach me through this relay"; absent means LAN only, as before.  The host is
 * a name, not an address: the board dials it over TLS and the certificate is
 * checked against the name, so a name is what must be written here. */
static void kvm_read_relay(kvm_t *k)
{
    const ag_handle_t h = ag_open(KVM_RELAY_PATH, AG_O_RDONLY);
    if (h < 0) {
        return;
    }
    char          buf[192];
    const int32_t n = ag_read(h, buf, sizeof(buf) - 1);
    (void)ag_close(h);
    if (n <= 0) {
        return;
    }
    buf[n] = 0;

    char         ports[16] = {0};
    char        *into[3] = {k->relay_host, ports, k->relay_secret};
    const size_t cap[3] = {sizeof(k->relay_host), sizeof(ports),
                           sizeof(k->relay_secret)};
    char *p = buf;
    for (int i = 0; i < 3 && p != NULL; i++) {
        char  *nl = strchr(p, '\n');
        size_t L = nl ? (size_t)(nl - p) : strlen(p);
        if (L > 0 && p[L - 1] == '\r') {
            L--;
        }
        if (L >= cap[i]) {
            L = cap[i] - 1;
        }
        memcpy(into[i], p, L);
        into[i][L] = 0;
        p = nl ? nl + 1 : NULL;
    }

    /* An optional fourth line, "update": the owner lets the relay push new
     * software to this board (see handle_update).  Off unless written - a relay
     * shared by several people must not be able to reflash somebody's dongle. */
    if (p != NULL && strncmp(p, "update", 6) == 0) {
        k->allow_update = true;
    }

    long port = 0;
    for (const char *c = ports; *c >= '0' && *c <= '9'; c++) {
        port = port * 10 + (*c - '0');
    }
    if (k->relay_host[0] == 0 || port <= 0 || port > 65535 ||
        k->relay_secret[0] == 0) {
        ag_printf("relay config bad (%s), ignoring it\n", KVM_RELAY_PATH);
        k->relay_secret[0] = 0;
        return;
    }
    k->relay_port = (uint16_t)port;
    k->use_relay = true;
}

static void sha256_hex(const char *msg, char out[65]);

/*
 * The id the phone reaches this board by: the one the owner chose at setup, or,
 * left empty, the one the relay derives from the secret - worked out here the
 * same way (sha256("id:" + secret), first ten hex digits) so the agent can show
 * the right link either way.
 */
static void kvm_eff_id(kvm_t *k)
{
    if (k->relay_id[0] != 0) {
        (void)snprintf(k->eff_id, sizeof(k->eff_id), "%s", k->relay_id);
        return;
    }
    char src[80];
    char hex[65];
    (void)snprintf(src, sizeof(src), "id:%s", k->relay_secret);
    sha256_hex(src, hex);
    hex[10] = '\0';
    (void)snprintf(k->eff_id, sizeof(k->eff_id), "%s", hex);
}

/*
 * Who this board is, to the relay: not the id (anyone may pick any id) and not
 * the secret (every board on a relay shares it), but a token made once, from
 * whatever differs between two boards and two moments, and kept in
 * C:\KVMNODE.TXT so it survives restarts and updates.  The relay uses it to
 * tell "the same board dialling again" from "another board claiming its id" -
 * and a board back from a reboot is still the same board, so it does not
 * collide with the connection it left behind.
 */
#define KVM_NODE_PATH "c:\\KVMNODE.TXT"

static void kvm_node_token(kvm_t *k)
{
    const ag_handle_t h = ag_open(KVM_NODE_PATH, AG_O_RDONLY);
    if (h >= 0) {
        char          t[24] = {0};
        const int32_t n = ag_read(h, t, sizeof(t) - 1);
        (void)ag_close(h);
        if (n >= 16) {
            memcpy(k->node, t, 16);
            k->node[16] = '\0';
            return;
        }
    }
    char     seed[200];
    uint32_t addr = 0;
    (void)ag_net_ifaddr(&addr);
    (void)snprintf(seed, sizeof(seed), "%s|%s|%s|%llu|%lu|%lu",
                   k->relay_secret, k->webpass, k->ssid,
                   (unsigned long long)ag_micros(), (unsigned long)ag_millis(),
                   (unsigned long)addr);
    char hex[65];
    sha256_hex(seed, hex);
    memcpy(k->node, hex, 16);
    k->node[16] = '\0';
    const ag_handle_t w =
        ag_open(KVM_NODE_PATH, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (w >= 0) {
        (void)ag_write(w, k->node, 16);
        (void)ag_close(w);
    }
}

/* The agent sent credentials: remember them, join, and make the page ask for
 * the new password.  A fourth field, when present, is the relay id (empty =
 * automatic); a changed id takes effect at once, by dialling the relay again. */
static void kvm_apply_config(kvm_t *k, const uint8_t *p, uint32_t len)
{
    const char *s = (const char *)p;
    uint32_t    rem = len;
    s = take_field(k->ssid, sizeof(k->ssid), s, &rem);
    s = take_field(k->wpass, sizeof(k->wpass), s, &rem);
    s = take_field(k->webpass, sizeof(k->webpass), s, &rem);
    if (rem > 0) {
        (void)take_field(k->relay_id, sizeof(k->relay_id), s, &rem);
    }

    k->have_cfg = (k->ssid[0] != 0);
    k->authed = (k->webpass[0] == 0);
    kvm_write_cfg(k);
    kvm_eff_id(k);
    k->id_busy = false;
    if (k->relay >= 0) { /* re-announce under the (possibly) new id */
        (void)ag_net_close(k->relay);
        k->relay = -1;
        k->relay_next_dial = ag_millis();
    }
    ag_printf("configured: joining %s, id %s\n", k->ssid, k->eff_id);
    kvm_join(k);
}

/* Tell the agent whether a network is set and, once joined, the address to
 * open on the phone.  The agent shows this to whoever plugged the dongle in. */
static void send_cfg_state(kvm_t *k)
{
    if (k->vid < 0) {
        return;
    }
    uint8_t  buf[AG_VID_HDR + 1 + 16 + 48 + 1 + 64];
    uint32_t addr = 0;
    char     ip[16] = "0.0.0.0";
    const bool ready = ag_net_is_ready();
    if (ready && ag_net_ifaddr(&addr) == AG_OK) {
        (void)snprintf(ip, sizeof(ip), "%u.%u.%u.%u",
                       (unsigned)((addr >> 24) & 0xFFu),
                       (unsigned)((addr >> 16) & 0xFFu),
                       (unsigned)((addr >> 8) & 0xFFu),
                       (unsigned)(addr & 0xFFu));
    }
    const uint8_t state = ready ? AG_VID_CFG_READY
                                : (k->have_cfg ? AG_VID_CFG_JOINING
                                               : AG_VID_CFG_NEED);
    /* state, "ip\0", then (newer agents read it, older ones stop at the NUL)
     * "id\0" and '1' when the relay refused that id as taken by another board. */
    const size_t   iplen = strlen(ip) + 1;
    const char    *id = k->use_relay ? k->eff_id : "";
    const size_t   idlen = strlen(id) + 1;
    /* Then, for a person reading the agent's trace when the dongle will not
     * join: the radio's own account - its state, attempts, last reason. */
    char        why[64] = "";
    ag_wifi_status_t ws;
    if (ag_wifi_status(&ws) == AG_OK) {
        ag_meminfo_t mi;
        ag_meminfo(&mi);
        (void)snprintf(why, sizeof(why), "wifi %u try %u reason %d bt %u sram %uK",
                       (unsigned)ws.state, (unsigned)ws.attempts,
                       (int)ws.last_reason, (unsigned)ag_ble_radio_on(),
                       (unsigned)(mi.fast_free / 1024u));
    }
    const size_t   whylen = strlen(why) + 1;
    const uint32_t plen = 1u + (uint32_t)iplen + (uint32_t)idlen + 1u + (uint32_t)whylen;
    (void)ag_vid_header(buf, AG_VID_CFG_STATE, 0, plen);
    buf[AG_VID_HDR] = state;
    memcpy(buf + AG_VID_HDR + 1, ip, iplen);
    memcpy(buf + AG_VID_HDR + 1 + iplen, id, idlen);
    buf[AG_VID_HDR + 1 + iplen + idlen] = k->id_busy ? '1' : '0';
    memcpy(buf + AG_VID_HDR + 1 + iplen + idlen + 1, why, whylen);
    /* One non-blocking write, no retry: this runs on a timer whether or not an
     * agent is draining the pipe, and the keyboard must not wait behind it.  A
     * dropped state message is picked up by the next tick 700 ms later.  The
     * message is far smaller than one endpoint buffer, so it goes whole or not
     * at all. */
    (void)ag_dev_write(k->vid, buf, AG_VID_HDR + plen);
}

/* ------------------------------------------------------------------------ */
/* The board's own screen                                                   */
/* ------------------------------------------------------------------------ */

/*
 * Paint the dongle's state onto its soldered panel, so it can be read without a
 * phone: the name, the address once it is on the network, and whether it has
 * been set up.  The panel is taken once (acquire suspends the console on it)
 * and redrawn only when a line would change, so it is not fighting the picture
 * for the SPI bus every tick.  A board with no panel - QEMU, a bare module -
 * just skips it.
 */
/* Panel geometry and the rate meter, learnt once the glass is acquired. */
static uint16_t s_pw, s_ph;
static uint32_t s_rate_tiles, s_rate_ms, s_fps;

/* The colour of the one-glance status light: red not set up, amber joining,
 * blue ready and waiting for a phone, green a phone is driving. */
static uint32_t dot_colour(const kvm_t *k, bool ready, bool phone)
{
    if (!k->have_cfg) return 0xFF5040;
    if (!ready)       return 0xFFC640;
    return phone ? 0x40FF80 : 0x33CCFF;
}

/*
 * The stats line - picture frames a second to the phone, and resyncs - redrawn
 * every tick over its own strip so the number moves without the whole card
 * flickering.  Only meaningful while a phone is linked; otherwise the strip is
 * a hint line.
 */
static void screen_stats(kvm_t *k, int16_t y, bool ready, bool phone)
{
    ag_gfx_fill_rect(0, y, s_pw, 18, 0x001018);
    char line[24];
    if (ready && phone) {
        (void)snprintf(line, sizeof(line), "phone %u/s rs %u",
                       (unsigned)s_fps, (unsigned)k->vrx.resyncs);
        ag_gfx_text(4, y, line, 0x9AA5AD, AG_GFX_TRANS);
    } else if (ready) {
        ag_gfx_text(4, y, "waiting phone", 0x9AA5AD, AG_GFX_TRANS);
    } else if (!k->have_cfg) {
        ag_gfx_text(4, y, "run the agent", 0x9AA5AD, AG_GFX_TRANS);
    }
    ag_gfx_flush(0, (uint16_t)y, s_pw, 18);
}

/*
 * A line too long for the glass - the addresses, mostly: the outside link alone
 * is fifty characters and the dongle's panel takes twenty - goes by as a
 * running line, one character every MARQ_MS, in its own strip so nothing else
 * on the card is repainted for it.  A line that fits just stands still.
 */
#define MARQ_MS 220u
static char    s_marq[176];
static size_t  s_marq_len, s_marq_off;
static int16_t s_marq_y = -1;
static bool    s_marq_run;

static void marquee_paint(void)
{
    if (s_marq_y < 0 || s_marq_len == 0) {
        return;
    }
    const size_t cols = s_pw / 8u;
    char         win[64];
    size_t       n = 0;
    if (!s_marq_run) {
        n = s_marq_len < sizeof(win) - 1 ? s_marq_len : sizeof(win) - 1;
        memcpy(win, s_marq, n);
    } else {
        for (; n < cols && n < sizeof(win) - 1; n++) {
            win[n] = s_marq[(s_marq_off + n) % s_marq_len];
        }
    }
    win[n] = '\0';
    ag_gfx_fill_rect(0, s_marq_y, s_pw, 16, 0x001018);
    ag_gfx_text(s_marq_run ? 0 : 4, s_marq_y, win, 0x40FF80, AG_GFX_TRANS);
    ag_gfx_flush(0, (uint16_t)s_marq_y, s_pw, 16);
}

/* Set what the running line says and where; it starts from the beginning. */
static void marquee_set(int16_t y, const char *text)
{
    (void)snprintf(s_marq, sizeof(s_marq), "%s", text);
    s_marq_len = strlen(s_marq);
    s_marq_y = y;
    s_marq_off = 0;
    s_marq_run = (s_marq_len * 8u > (size_t)s_pw - 4u);
    if (s_marq_run && s_marq_len + 4 < sizeof(s_marq)) {
        memcpy(s_marq + s_marq_len, "    ", 5); /* a gap before it repeats */
        s_marq_len += 4;
    }
    marquee_paint();
}

/* Called on its own tick from the main loop. */
static void kvm_marquee(const kvm_t *k)
{
    if (!k->panel || !s_marq_run) {
        return;
    }
    s_marq_off = (s_marq_off + 1u) % s_marq_len;
    marquee_paint();
}

/* The addresses for the running line: on this network, and from anywhere. */
static void kvm_addr_line(const kvm_t *k, const char *ip, char *out, size_t cap)
{
    if (k->use_relay && !k->id_busy && k->eff_id[0] != 0) {
        (void)snprintf(out, cap, "http://%s/   web: https://%s/?id=%s", ip,
                       k->relay_host, k->eff_id);
    } else {
        (void)snprintf(out, cap, "http://%s/", ip);
    }
}

/*
 * The id a phone types on the relay's page, always on the glass: a person at
 * the page who does not remember it looks at the board (20 Nov 2026).  A board
 * with no relay set says so, rather than leaving the line empty and the person
 * wondering where the id went.
 */
static void id_line(const kvm_t *k, char *out, size_t cap, bool small)
{
    if (!k->use_relay || k->eff_id[0] == 0) {
        (void)snprintf(out, cap, small ? "id: no relay" : "id: none - no relay set");
    } else if (k->id_busy) {
        (void)snprintf(out, cap, small ? "id TAKEN: %s" : "id TAKEN by another board: %s",
                       k->eff_id);
    } else {
        (void)snprintf(out, cap, "id %s", k->eff_id);
    }
}

static uint32_t id_colour(const kvm_t *k)
{
    if (!k->use_relay || k->eff_id[0] == 0) {
        return 0x9AA5AD;
    }
    return k->id_busy ? 0xFF5040 : 0xFFFFFF;
}

static void kvm_screen(kvm_t *k)
{
    uint32_t   addr = 0;
    char       ip[16] = "";
    const bool ready = ag_net_is_ready() && ag_net_ifaddr(&addr) == AG_OK;
    const bool phone = (k->ws >= 0);
    if (ready) {
        (void)snprintf(ip, sizeof(ip), "%u.%u.%u.%u",
                       (unsigned)((addr >> 24) & 0xFFu),
                       (unsigned)((addr >> 16) & 0xFFu),
                       (unsigned)((addr >> 8) & 0xFFu),
                       (unsigned)(addr & 0xFFu));
    }

    if (!k->panel) {
        if (g_ag_api->gfx == NULL) {
            return; /* a build with no display at all */
        }
        ag_gfxinfo_t gi;
        if (ag_gfx_acquire(&gi) != AG_OK) {
            return; /* no panel, or something else holds it */
        }
        s_pw = gi.width;
        s_ph = gi.height;
        s_rate_tiles = k->tiles;
        s_rate_ms = ag_millis();
        k->panel = true;
    }

    /* Picture frames a second to the phone, measured across the redraw tick. */
    const uint32_t nowms = ag_millis();
    const uint32_t dt = nowms - s_rate_ms;
    if (dt >= 400u) {
        s_fps = ((k->tiles - s_rate_tiles) * 1000u) / dt;
        s_rate_tiles = k->tiles;
        s_rate_ms = nowms;
    }

    /* The small 160x80 dongle panel gets its own compact card; a larger glass
     * (the S3-CAM's 320x240) keeps the roomier layout.  What would change the
     * static part of the card is tracked so it is redrawn only on a real
     * change; the stats strip repaints every tick on top. */
    const bool  small = (s_pw <= 200u || s_ph <= 120u);
    static char shown[40] = "\x01";
    char        now[40];
    (void)snprintf(now, sizeof(now), "%d|%d|%s|%s|%d", k->have_cfg ? 1 : 0,
                   phone ? 1 : 0, ip, k->eff_id, k->id_busy ? 1 : 0);
    const bool changed = (strcmp(now, shown) != 0);
    if (changed) {
        strncpy(shown, now, sizeof(shown) - 1);
        shown[sizeof(shown) - 1] = 0;
    }

    if (small) {
        const int16_t stats_y = (int16_t)(s_ph - 18);
        if (changed) {
            ag_gfx_clear(0x001018);
            ag_gfx_fill_rect(0, 0, s_pw, 18, 0x12283C);
            ag_gfx_text(3, 1, "ArgonOS KVM", 0x33CCFF, AG_GFX_TRANS);
            ag_gfx_fill_circle((int16_t)(s_pw - 10), 9, 4,
                               dot_colour(k, ready, phone));
            s_marq_y = -1;
            {
                char idl[64];
                id_line(k, idl, sizeof(idl), true);
                ag_gfx_text(4, 20, idl, id_colour(k), AG_GFX_TRANS);
            }
            if (ready) {
                char addr_l[160];
                kvm_addr_line(k, ip, addr_l, sizeof(addr_l));
                ag_gfx_flush(0, 0, s_pw, s_ph);
                marquee_set(40, addr_l);
            } else {
                ag_gfx_text(4, 40, k->have_cfg ? "joining Wi-Fi..."
                                               : "not set up",
                            0xFFC640, AG_GFX_TRANS);
                ag_gfx_flush(0, 0, s_pw, s_ph);
            }
        }
        screen_stats(k, stats_y, ready, phone);
        return;
    }

    /* The roomier card for a large panel. */
    if (!changed) {
        return;
    }
    ag_gfx_clear(0x001018);
    ag_gfx_text(10, 12, "ArgonOS  KVM", 0x33CCFF, AG_GFX_TRANS);
    s_marq_y = -1;
    {
        char idl[64];
        id_line(k, idl, sizeof(idl), false);
        ag_gfx_text(10, 36, idl, id_colour(k), AG_GFX_TRANS);
    }
    if (ready) {
        ag_gfx_text(10, 92, phone ? "phone linked" : "open on the phone",
                    0x9AA5AD, AG_GFX_TRANS);
        ag_gfx_flush(0, 0, s_pw, s_ph);
        char addr_l[160];
        kvm_addr_line(k, ip, addr_l, sizeof(addr_l));
        marquee_set(60, addr_l);
        return;
    } else if (k->have_cfg) {
        ag_gfx_text(10, 44, "joining Wi-Fi...", 0xFFC640, AG_GFX_TRANS);
    } else {
        ag_gfx_text(10, 44, "not set up yet", 0xFFC640, AG_GFX_TRANS);
        ag_gfx_text(10, 68, "run the agent to set me up", 0x9AA5AD, AG_GFX_TRANS);
    }
    ag_gfx_flush(0, 0, s_pw, s_ph);
}

/* ------------------------------------------------------------------------ */
/* HTTP                                                                     */
/* ------------------------------------------------------------------------ */

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/*
 * The value of one header, without a copy.  Header names are case insensitive
 * and browsers do not agree on which case they use, so the comparison is too.
 * `name` is lower case and includes the colon.
 */
static const char *hdr_value(const char *buf, size_t len, const char *name,
                             size_t *out_len)
{
    const size_t nlen = strlen(name);

    for (size_t i = 0; i + nlen <= len; i++) {
        if (i > 0 && buf[i - 1] != '\n') {
            continue;
        }
        size_t j = 0;
        while (j < nlen && lower(buf[i + j]) == name[j]) {
            j++;
        }
        if (j != nlen) {
            continue;
        }
        size_t v = i + nlen;
        while (v < len && (buf[v] == ' ' || buf[v] == '\t')) {
            v++;
        }
        size_t e = v;
        while (e < len && buf[e] != '\r' && buf[e] != '\n') {
            e++;
        }
        *out_len = e - v;
        return buf + v;
    }
    *out_len = 0;
    return NULL;
}

/* Reads until the blank line that ends the headers.  Returns the length, or 0. */
static size_t read_request(ag_handle_t c, char *buf, size_t cap)
{
    size_t         n = 0;
    const uint32_t deadline = ag_millis() + REQ_TIMEOUT_MS;

    while (n + 1 < cap) {
        const int32_t r = ag_net_recv(c, buf + n, cap - 1 - n);
        if (r > 0) {
            n += (size_t)r;
            buf[n] = '\0';
            if (n >= 4 && strstr(buf, "\r\n\r\n") != NULL) {
                return n;
            }
            continue;
        }
        if (r == -AG_EAGAIN) {
            if ((int32_t)(ag_millis() - deadline) >= 0) {
                return 0;
            }
            ag_delay(2);
            continue;
        }
        return 0;
    }
    return 0;
}

/* ------------------------------------------------------------------------ */
/* SHA-256 - small and self-contained, so the board can hand the relay a hash */
/* of its web password instead of the password itself.  Public-domain style. */
/* ------------------------------------------------------------------------ */

static uint32_t sha_ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

typedef struct {
    uint32_t h[8];
    uint8_t  buf[64];
    size_t   blen;
    uint64_t total;
} sha256_t;

static void sha256_block(uint32_t h[8], const uint8_t blk[64])
{
    static const uint32_t K[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
        0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
        0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
        0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
        0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
        0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
        0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
        0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
        0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 =
            sha_ror(w[i - 15], 7) ^ sha_ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 =
            sha_ror(w[i - 2], 17) ^ sha_ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5],
             g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t S1 = sha_ror(e, 6) ^ sha_ror(e, 11) ^ sha_ror(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        const uint32_t S0 = sha_ror(a, 2) ^ sha_ror(a, 13) ^ sha_ror(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256_init(sha256_t *s)
{
    static const uint32_t iv[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                                   0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                                   0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, iv, sizeof(iv));
    s->blen = 0;
    s->total = 0;
}

static void sha256_update(sha256_t *s, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    s->total += n;
    while (n > 0) {
        size_t take = 64u - s->blen;
        if (take > n) {
            take = n;
        }
        memcpy(s->buf + s->blen, p, take);
        s->blen += take;
        p += take;
        n -= take;
        if (s->blen == 64u) {
            sha256_block(s->h, s->buf);
            s->blen = 0;
        }
    }
}

static void sha256_final_hex(sha256_t *s, char out[65])
{
    const uint64_t bits = s->total * 8u;
    const uint8_t  pad = 0x80u;
    const uint8_t  zero = 0;
    sha256_update(s, &pad, 1);
    while (s->blen != 56u) {
        sha256_update(s, &zero, 1);
    }
    uint8_t len[8];
    for (int i = 0; i < 8; i++) {
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    sha256_update(s, len, 8);

    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 4; j++) {
            const uint8_t byte = (uint8_t)(s->h[i] >> (24 - j * 8));
            out[(i * 4 + j) * 2] = hex[byte >> 4];
            out[(i * 4 + j) * 2 + 1] = hex[byte & 0xf];
        }
    }
    out[64] = '\0';
}

static void sha256_hex(const char *msg, char out[65])
{
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, msg, strlen(msg));
    sha256_final_hex(&s, out);
}

/*
 * Keep one connection parked at the relay, ready for the next phone.  Only when
 * no phone is on the line (k->ws < 0): one socket is enough for one phone at a
 * time, and the relay holds a new phone for a few seconds, which covers the gap
 * between serving the page on one socket and the WebSocket arriving on the next.
 * Redial is rate-limited, and a long-parked socket is recycled so a connection
 * the home router dropped in silence does not sit here looking alive.
 *
 * The connection is TLS: the host in KVMRLY.TXT is a name, dialled and verified
 * against the root bundle, so the whole relay leg - the hello with the password
 * hash included - is encrypted.  The hello announces this board's public id (or
 * "-" for the relay to derive one) and a SHA-256 of the web password, so the
 * relay can gate a takeover without the password ever being configured on it.
 */
static void relay_ensure(kvm_t *k)
{
    if (!k->use_relay || k->ws >= 0) {
        return;
    }
    const uint32_t now = ag_millis();
    if (k->relay >= 0 &&
        (int32_t)(now - k->relay_born) >= (int32_t)RELAY_RECYCLE_MS) {
        (void)ag_net_close(k->relay);
        k->relay = -1;
    }
    if (k->relay >= 0) {
        /* A refusal comes at once; a socket still parked after a few seconds
         * means the relay took our id this time. */
        if (k->id_busy && (int32_t)(now - k->relay_born) >= 5000) {
            k->id_busy = false;
            ag_printf("relay: id '%s' accepted\n", k->eff_id);
        }
        return;
    }
    if ((int32_t)(now - k->relay_next_dial) < 0) {
        return;
    }
    /* Taken id: ask again now and then (the other board may leave), not every
     * three seconds. */
    k->relay_next_dial = now + (k->id_busy ? 30000u : RELAY_RETRY_MS);
    if (!k->have_cfg) {
        return; /* no network joined yet - nothing to dial over */
    }
    const ag_handle_t c =
        ag_tls_connect(k->relay_host, k->relay_port, 8000u);
    k->relay_dials++;
    if (c < 0) {
        (void)snprintf(k->relay_diag, sizeof(k->relay_diag),
                       "dial %u at %u ms: TLS to %s:%u failed (%d)",
                       (unsigned)k->relay_dials, (unsigned)now, k->relay_host,
                       (unsigned)k->relay_port, (int)c);
        return;
    }
    (void)ag_net_set_nonblock(c, true);
    char pwhex[65];
    sha256_hex(k->webpass, pwhex);
    const char *id = (k->relay_id[0] != 0) ? k->relay_id : "-";
    char      hello[200];
    const int hn = snprintf(hello, sizeof(hello), "AGKVM1 %s %s %s %s\n",
                            k->relay_secret, id, pwhex, k->node);
    const bool sent = hn > 0 && send_all(c, hello, (size_t)hn);
    /* The shape of what went, never the secret itself. */
    (void)snprintf(k->relay_diag, sizeof(k->relay_diag),
                   "dial %u at %u ms: TLS up, hello %d bytes (secret %u, id %u, "
                   "pw %u, node %u) %s",
                   (unsigned)k->relay_dials, (unsigned)now, hn,
                   (unsigned)strlen(k->relay_secret), (unsigned)strlen(id),
                   (unsigned)strlen(pwhex), (unsigned)strlen(k->node),
                   sent ? "sent" : "NOT sent");
    if (!sent) {
        (void)ag_net_close(c);
        return;
    }
    k->relay = c;
    k->relay_born = now;
}

/*
 * Has the phone's request arrived on the parked socket?  Returns REQ_NOTREADY
 * when nothing is waiting (leave it parked, do not stall the loop), 0 when the
 * link died (caller discards it and redials), or the request length in k->req.
 */
static size_t read_relay_request(kvm_t *k)
{
    int32_t r = ag_net_recv(k->relay, k->req, REQ_MAX - 1);
    if (r == -AG_EAGAIN) {
        return REQ_NOTREADY;
    }
    if (r <= 0) {
        const size_t dl = strlen(k->relay_diag);
        (void)snprintf(k->relay_diag + dl, sizeof(k->relay_diag) - dl,
                       "; closed after %u ms (%d)",
                       (unsigned)(ag_millis() - k->relay_born), (int)r);
        return 0;
    }
    size_t n = (size_t)r;
    k->req[n] = '\0';
    /* The relay refusing our id: another board holds it right now.  Say so to
     * the agent and stop dialling every few seconds (relay_ensure backs off). */
    if (strncmp(k->req, "AGKVM1-IDBUSY", 13) == 0) {
        if (!k->id_busy) {
            ag_printf("relay: id '%s' is taken by another board - choose "
                      "another with the agent's setup\n", k->eff_id);
        }
        k->id_busy = true;
        return 0;
    }
    if (n >= 4 && strstr(k->req, "\r\n\r\n") != NULL) {
        return n;
    }
    const uint32_t deadline = ag_millis() + REQ_TIMEOUT_MS;
    while (n + 1 < REQ_MAX) {
        r = ag_net_recv(k->relay, k->req + n, REQ_MAX - 1 - n);
        if (r > 0) {
            n += (size_t)r;
            k->req[n] = '\0';
            if (strstr(k->req, "\r\n\r\n") != NULL) {
                return n;
            }
            continue;
        }
        if (r == -AG_EAGAIN) {
            if ((int32_t)(ag_millis() - deadline) >= 0) {
                return 0;
            }
            ag_delay(2);
            continue;
        }
        return 0;
    }
    return 0;
}

static void serve_page(ag_handle_t c)
{
    char         head[160];
    const size_t body = sizeof(k_page) - 1u;
    const int    hn = snprintf(head, sizeof(head),
                               "HTTP/1.1 200 OK\r\n"
                               "Content-Type: text/html; charset=utf-8\r\n"
                               "Content-Length: %u\r\n"
                               "Cache-Control: no-store\r\n"
                               "Connection: close\r\n\r\n",
                               (unsigned)body);
    if (hn <= 0) {
        return;
    }
    if (send_all(c, head, (size_t)hn)) {
        (void)send_all(c, k_page, body);
    }
}

static void serve_404(ag_handle_t c)
{
    static const char msg[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
                              "Connection: close\r\n\r\n";
    (void)send_all(c, msg, sizeof(msg) - 1u);
}

/*
 * The system journal, for whoever looks after the dongle.
 * The system journal of this boot, saved by AUTOEXEC.BAT right after it
 * started this program (see k_autoexec): the radios coming up or failing to.
 * The dongle has no console anyone can reach, so this is how it is read:
 * GET /kvmlog with the page's password in an X-KVM-Pass header (or through
 * the relay, which checked it).
 */
static void serve_log(kvm_t *k, ag_handle_t c, size_t n, bool preauth)
{
    size_t      plen = 0;
    const char *pw = hdr_value(k->req, n, "x-kvm-pass:", &plen);
    const bool  ok = preauth || k->webpass[0] == 0 ||
                    (pw != NULL && plen == strlen(k->webpass) &&
                     memcmp(pw, k->webpass, plen) == 0);
    if (!ok) {
        static const char no[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n"
                                 "Connection: close\r\n\r\n";
        (void)send_all(c, no, sizeof(no) - 1u);
        return;
    }
    static const char head[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain; "
                               "charset=utf-8\r\nConnection: close\r\n\r\n";
    if (!send_all(c, head, sizeof(head) - 1u)) {
        return;
    }
    {
        ag_meminfo_t mi;
        ag_meminfo(&mi);
        ag_ble_adv_status_t bs;
        const bool bok = ag_ble_adv_status(&bs) == AG_OK;
        static char live[512];
        const int   ln = snprintf(
            live, sizeof(live),
            "==== now, %u ms after start ====\n"
            "internal free %u, process arena free %u of %u\n"
            "bluetooth: radio %s, advertising %s, client %s\n"
            "relay: %s\n",
            (unsigned)ag_millis(), (unsigned)mi.fast_free,
            (unsigned)mi.arena_free, (unsigned)mi.arena_total,
            ag_ble_radio_on() ? "on" : "off",
            (bok && bs.advertising) ? "yes" : "no",
            (bok && bs.connected) ? "connected" : "none",
            k->relay_diag[0] ? k->relay_diag : "(not dialled)");
        if (ln > 0) {
            (void)send_all(c, live, (size_t)ln);
        }
    }
    static const char *const files[] = {"c:\\KVMLOG1.TXT",
                                        "c:\\KVMMEM.TXT",
                                        "c:\\KVMDIED.TXT"};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        const ag_handle_t h = ag_open(files[i], AG_O_RDONLY);
        if (h < 0) {
            continue;
        }
        char line[64];
        const int ln = snprintf(line, sizeof(line), "==== %s ====\n", files[i]);
        (void)send_all(c, line, (size_t)ln);
        static char buf[1024];
        int32_t     r;
        while ((r = ag_read(h, buf, sizeof(buf))) > 0) {
            if (!send_all(c, buf, (size_t)r)) {
                break;
            }
        }
        (void)ag_close(h);
    }
}

/* ------------------------------------------------------------------------ */

static void ws_drop(kvm_t *k, const char *why)
{
    if (k->ws < 0) {
        return;
    }
    ag_printf("phone gone (%s)\n", why);
    if (k->ws_con) {
        k->ws_con = false;
        session_end(k, "web", why);
        machine_discard(k);
    }
    release_all(k);
    (void)ag_net_close(k->ws);
    k->ws = -1;
    k->rx_n = 0;
}

static void ws_adopt(kvm_t *k, ag_handle_t c, bool preauth)
{
    if (k->ws >= 0) {
        /* One phone at a time, and the newest wins: a page left open on a
         * laptop must not lock out the phone in somebody's hand. */
        ws_drop(k, "replaced");
    }
    k->ws = c;
    k->rx_n = 0;
    /*
     * A fresh phone must give the password - unless the relay already checked it
     * (preauth): it validated the password on the way in and marked the session,
     * so asking again here would be the same password a second time.  A board
     * with no password set is open either way.  LAN connections never carry the
     * mark, so they still ask.
     */
    k->authed = preauth || (k->webpass[0] == 0);
    ag_kvm_reset(&k->st);
    ag_printf("phone connected%s\n", preauth ? " (relay-authed)" : "");
}

/*
 * One request already read into k->req (n bytes), from the LAN or the relay -
 * the two are the same once the bytes are here.  A WebSocket upgrade is adopted
 * (returns true, caller keeps the socket); the page and 404 are served and the
 * caller closes.
 */
static bool handle_http(kvm_t *k, ag_handle_t c, size_t n, bool preauth)
{
    if (n == 0) {
        return false;
    }
    size_t      klen = 0;
    const char *key = hdr_value(k->req, n, "sec-websocket-key:", &klen);
    if (key != NULL && klen > 0 && klen < 64) {
        char accept[AG_KVMWS_ACCEPT_LEN];
        char resp[200];
        if (ag_kvmws_accept_key(key, klen, accept)) {
            const int rn = snprintf(resp, sizeof(resp),
                                    "HTTP/1.1 101 Switching Protocols\r\n"
                                    "Upgrade: websocket\r\n"
                                    "Connection: Upgrade\r\n"
                                    "Sec-WebSocket-Accept: %s\r\n\r\n",
                                    accept);
            if (rn > 0 && send_all(c, resp, (size_t)rn)) {
                ws_adopt(k, c, preauth);
                return true;
            }
        }
    } else if (strncmp(k->req, "GET / ", 6) == 0 ||
               strncmp(k->req, "GET /index.html ", 16) == 0) {
        serve_page(c);
    } else if (strncmp(k->req, "GET /kvmlog ", 12) == 0) {
        serve_log(k, c, n, preauth);
    } else {
        serve_404(c);
    }
    return false;
}

/*
 * An update pushed by the relay down a parked connection, in place of a phone's
 * request:
 *
 *   AGKVM-UPD <app|os|disk> <size> <sha256 hex>\r\n\r\n   then <size> bytes
 *
 * "app" replaces C:\KVM.AXE (written to KVM.NEW, checked, then swapped, the old
 * one kept as KVM.OLD); "os" goes into the spare app slot and is set to boot.
 * Either way the bytes are hashed as they arrive and nothing is installed unless
 * the hash matches.  Only when the owner put "update" in KVMRLY.TXT, and only
 * from the relay - the connection is TLS to a server whose certificate the board
 * checked, so nobody else can feed it.  The answer goes back down the same
 * connection, then the board restarts into what it installed.
 */
#define UPD_IDLE_MS 20000u /* give up when the relay sends nothing this long */

static void upd_reply(ag_handle_t c, const char *msg)
{
    (void)send_all(c, msg, strlen(msg));
}

/*
 * One install, whatever carries the bytes - the relay's TLS connection or the
 * Bluetooth bridge.  upd_begin parses "<app|os|disk> <size> <sha256 hex>" and
 * opens the target, upd_write hashes and stores, upd_finish checks the hash,
 * puts the result in place and words the answer.
 */
typedef struct {
    char        kind[8];
    char        want[65];
    uint32_t    size;
    uint32_t    got;
    bool        is_os, is_app, is_disk;
    bool        ok;
    ag_handle_t f;
    void       *ota;
    sha256_t    s;
} upd_t;

static const char *upd_begin(upd_t *u, const char *p)
{
    memset(u, 0, sizeof(*u));
    u->f = -1;
    size_t i = 0;
    while (*p != '\0' && *p != ' ' && i < sizeof(u->kind) - 1) {
        u->kind[i++] = *p++;
    }
    while (*p == ' ') {
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        u->size = u->size * 10u + (uint32_t)(*p - '0');
        p++;
    }
    while (*p == ' ') {
        p++;
    }
    i = 0;
    while (*p != '\0' && *p != ' ' && *p != '\r' && *p != '\n' && i < 64) {
        u->want[i++] = *p++;
    }
    u->is_os = strcmp(u->kind, "os") == 0;
    u->is_app = strcmp(u->kind, "app") == 0;
    u->is_disk = strcmp(u->kind, "disk") == 0; /* the agent's flash drive */
    if ((!u->is_os && !u->is_app && !u->is_disk) || u->size == 0 ||
        strlen(u->want) != 64) {
        return "UPD BAD request\r\n";
    }
    if (u->is_disk) {
        u->ota = ag_disk_begin(u->size);
        if (u->ota == NULL) {
            return "UPD FAIL no usbdisk partition (or image too big)\r\n";
        }
    } else if (u->is_app) {
        u->f = ag_open("c:\\KVM.NEW", AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
        if (u->f < 0) {
            return "UPD FAIL cannot open c:\\KVM.NEW\r\n";
        }
    } else {
        u->ota = ag_ota_begin(u->size);
        if (u->ota == NULL) {
            return "UPD FAIL no spare app slot (or image too big)\r\n";
        }
    }
    sha256_init(&u->s);
    u->ok = true;
    ag_printf("update: %s, %u bytes\n", u->kind, (unsigned)u->size);
    return NULL;
}

/* Takes at most what is still owed; returns false once anything failed. */
static bool upd_write(upd_t *u, const void *data, size_t len)
{
    if (!u->ok) {
        return false;
    }
    if (len > u->size - u->got) {
        len = u->size - u->got;
    }
    if (len == 0) {
        return true;
    }
    sha256_update(&u->s, data, len);
    if (u->is_disk) {
        u->ok = ag_disk_write(u->ota, data, len) == AG_OK;
    } else if (u->is_app) {
        u->ok = ag_write(u->f, data, len) == (int32_t)len;
    } else {
        u->ok = ag_ota_write(u->ota, data, len) == AG_OK;
    }
    u->got += (uint32_t)len;
    return u->ok;
}

/* ok=false when the carrier died first.  Returns whether it was installed. */
static bool upd_finish(upd_t *u, bool ok, char *msg, size_t msgsz)
{
    char hex[65];
    sha256_final_hex(&u->s, hex);
    ok = ok && u->ok && u->got == u->size && strcmp(hex, u->want) == 0;
    if (u->is_disk) {
        /* Erased and part-written when it failed; the next push rewrites it. */
        const bool whole = (ag_disk_end(u->ota) == AG_OK);
        ok = ok && whole;
    } else if (u->is_app) {
        (void)ag_close(u->f);
        if (ok) {
            (void)ag_unlink("c:\\KVM.OLD");
            (void)ag_rename("c:\\KVM.AXE", "c:\\KVM.OLD");
            if (ag_rename("c:\\KVM.NEW", "c:\\KVM.AXE") != AG_OK) {
                (void)ag_rename("c:\\KVM.OLD", "c:\\KVM.AXE");
                ok = false;
            }
        } else {
            (void)ag_unlink("c:\\KVM.NEW");
        }
    } else if (ok) {
        ok = (ag_ota_end(u->ota, true) == AG_OK);
    } else {
        ag_ota_abort(u->ota);
    }
    (void)snprintf(msg, msgsz, "UPD %s %s %u/%u sha %s\r\n", ok ? "OK" : "FAIL",
                   u->kind, (unsigned)u->got, (unsigned)u->size, hex);
    ag_printf("update: %s\n", ok ? "installed, restarting" : "failed");
    return ok;
}

static void handle_update(kvm_t *k, ag_handle_t c, size_t n)
{
    char *end = strstr(k->req, "\r\n\r\n");
    if (end == NULL) {
        upd_reply(c, "UPD BAD header\r\n");
        return;
    }
    *end = '\0';
    if (!k->allow_update) {
        upd_reply(c, "UPD DENIED (no 'update' line in KVMRLY.TXT)\r\n");
        return;
    }
    static upd_t u;
    const char  *err = upd_begin(&u, k->req + 10); /* past "AGKVM-UPD " */
    if (err != NULL) {
        upd_reply(c, err);
        return;
    }

    static uint8_t buf[2048];
    const char    *body = end + 4;
    const size_t   inreq = n - (size_t)(body - k->req);
    bool           ok = upd_write(&u, body, inreq);
    const uint32_t t0 = ag_millis();
    uint32_t       last = t0;
    int32_t        why = 0; /* what ended the transfer early, for the answer */
    while (ok && u.got < u.size) {
        const int32_t r = ag_net_recv(c, buf, sizeof(buf));
        if (r > 0) {
            ok = upd_write(&u, buf, (size_t)r);
            last = ag_millis();
            continue;
        }
        if (r == -AG_EAGAIN &&
            (int32_t)(ag_millis() - last) < (int32_t)UPD_IDLE_MS) {
            ag_delay(2);
            continue;
        }
        why = r;
        ok = false; /* the link died, or the relay went quiet */
    }

    char msg[200];
    ok = upd_finish(&u, ok, msg, sizeof(msg));
    if (!ok) {
        /* Say why on the answer line itself: it is the one thing the person
         * pushing reads (20 Nov 2026: "UPD FAIL app 0/N" said nothing more). */
        const size_t ml = strlen(msg);
        const size_t cut = (ml >= 2 && msg[ml - 2] == '\r') ? ml - 2 : ml;
        (void)snprintf(msg + cut, sizeof(msg) - cut,
                       " (recv %d after %u ms, %u bytes with the header)\r\n",
                       (int)why, (unsigned)(ag_millis() - t0), (unsigned)inreq);
    }
    upd_reply(c, msg);
    if (ok) {
        ag_delay(500); /* let the answer leave before the radio goes down */
        ag_reboot();
    }
}


/*
 * The console bridge, for a machine with no network: plug the dongle in, type
 * (with --type) a command that gives the vendor pipe to Linux's generic serial
 * driver and starts a login on it -
 *
 *   modprobe usbserial vendor=0x303a product=0x4021
 *   setsid agetty -L 115200 ttyUSB0 vt100 &
 *
 * - and a text console runs both ways between tools/kvmcon.py and the machine.
 * Client to board: the web password and '\n' first, then packets
 * [kind][len lo][len hi][bytes]: 'S' bytes for the serial port, 'K' text to
 * type on the keyboard.  Board to client: what the machine wrote, as it is.
 */
#define CON_PORT 2323

static upd_t s_bupd;
static bool  s_bupd_on;
/* Which bridge started it: 'T' the network one, 'B' Bluetooth.  Each drops
 * only its own - the Bluetooth side, with nobody connected, used to drop the
 * network's update on every pass of the loop, silently (18 Nov 2026: "update:
 * failed" 12 ms after it began, and the client waited for an answer). */
static char  s_bupd_by;

static void bridge_upd_drop(char by)
{
    if (s_bupd_on && s_bupd_by == by) {
        char msg[160];
        (void)upd_finish(&s_bupd, false, msg, sizeof(msg));
        s_bupd_on = false;
    }
}

/* "app|os|disk <size> <sha256>" from a bridge client who gave the password:
 * the same install as the relay's push.  The answer is a line for the client.
 * A dongle whose page is open (no password) takes none this way. */
static const char *bridge_upd_begin(kvm_t *k, char by, const uint8_t *p,
                                    size_t n)
{
    char         hdr[96];
    const size_t hl = (n < sizeof(hdr) - 1u) ? n : sizeof(hdr) - 1u;
    memcpy(hdr, p, hl);
    hdr[hl] = 0;
    if (s_bupd_on) {
        char msg[160];
        (void)upd_finish(&s_bupd, false, msg, sizeof(msg));
        s_bupd_on = false;
    }
    if (k->webpass[0] == 0) {
        return "UPD DENIED (the page has no password)\r\n";
    }
    const char *err = upd_begin(&s_bupd, hdr);
    s_bupd_on = (err == NULL);
    s_bupd_by = by;
    return s_bupd_on ? "UPD GO\r\n" : err;
}

/* Bytes of an update; when it is whole, the answer line and whether to restart. */
static bool bridge_upd_data(char by, const uint8_t *p, size_t n, char *msg,
                            size_t msgsz, bool *restart)
{
    *restart = false;
    if (!s_bupd_on || s_bupd_by != by) {
        return false;
    }
    (void)upd_write(&s_bupd, p, n);
    if (s_bupd.got < s_bupd.size && s_bupd.ok) {
        return false;
    }
    *restart = upd_finish(&s_bupd, true, msg, msgsz);
    s_bupd_on = false;
    return true;
}

/*
 * Throw away whatever a client sent for the machine that the machine has not
 * read: our own buffer and the board's USB queue.  A Linux port with nobody
 * reading it keeps those bytes, and the next program to open it - a login, a
 * root shell - gets them as if typed then (20 Nov 2026, the server's disks
 * were overwritten while a root shell sat on ttyUSB0).  So a client's bytes
 * live only as long as that client.
 */
static void machine_discard(kvm_t *k)
{
    k->mout_n = 0;
    if (k->vid >= 0) {
        (void)ag_dev_ioctl(k->vid, AG_IOC_USBCDC_DISCARD, NULL, 0);
    }
}

/* One line in the board's journal per bridge session: which way it came and
 * how much it sent - never what (a login password crosses this). */
static void session_end(kvm_t *k, const char *chan, const char *why)
{
    ag_printf("bridge session %s ended (%s): %u bytes to the port, %u typed\n",
              chan, why, (unsigned)k->sess_serial, (unsigned)k->sess_typed);
    k->sess_serial = 0;
    k->sess_typed = 0;
}

/* Push what is waiting into the machine's port; true when nothing is left. */
static bool machine_flush(kvm_t *k)
{
    while (k->mout_n > 0) {
        const int32_t w = ag_dev_write(k->vid, k->mout, k->mout_n);
        if (w <= 0) {
            return false;
        }
        memmove(k->mout, k->mout + w, k->mout_n - (uint32_t)w);
        k->mout_n -= (uint32_t)w;
    }
    return true;
}

/* Hand bytes to the machine; only called with nothing waiting. */
static void machine_send(kvm_t *k, const uint8_t *data, uint32_t len)
{
    if (k->vid < 0 || len > sizeof(k->mout)) {
        return;
    }
    memcpy(k->mout, data, len);
    k->mout_n = len;
    (void)machine_flush(k);
}

/* Add to what waits for the machine, as much as fits or nothing; then push.
 * The page sends a line at a time, so a full buffer is a machine not reading
 * its port, and the page is told rather than kept waiting. */
static bool machine_queue(kvm_t *k, const uint8_t *data, uint32_t len)
{
    if (k->vid < 0) {
        return false;
    }
    (void)machine_flush(k);
    if (len > sizeof(k->mout) - k->mout_n) {
        return false;
    }
    memcpy(k->mout + k->mout_n, data, len);
    k->mout_n += len;
    (void)machine_flush(k);
    return true;
}

static bool bridge_open(const kvm_t *k)
{
    return (k->con >= 0 && k->con_auth) || k->ble_auth;
}

/* What the machine wrote, to the page console: 'C' + bytes, a frame at a time. */
static bool ws_console_pump(kvm_t *k)
{
    if (!k->ws_con || k->ws < 0 || !k->authed || k->vid < 0 || bridge_open(k)) {
        return false;
    }
    (void)machine_flush(k);
    uint8_t       buf[1 + 1024];
    const int32_t r = ag_dev_read(k->vid, buf + 1, sizeof(buf) - 1u);
    if (r <= 0) {
        return false;
    }
    buf[0] = 'C';
    if (!ws_send(k, AG_KVMWS_BIN, buf, (size_t)r + 1u)) {
        ws_drop(k, "console send failed");
    }
    return true;
}

static void con_drop(kvm_t *k, const char *why)
{
    if (k->con >= 0) {
        (void)ag_net_close(k->con);
        k->con = -1;
        ag_printf("console bridge closed (%s)\n", why);
        if (k->con_auth) {
            session_end(k, "tcp", why);
        }
    }
    k->con_auth = false;
    k->con_n = 0;
    machine_discard(k);
    bridge_upd_drop('T');
}

static bool con_service(kvm_t *k)
{
    bool moved = false;
    if (k->clfd >= 0) {
        const ag_handle_t c = ag_tcp_accept(k->clfd, 0u);
        if (c >= 0) {
            con_drop(k, "replaced");
            (void)ag_net_set_nonblock(c, true);
            k->con = c;
            k->con_auth = false; /* the password first, always */
            ag_printf("console bridge: client connected\n");
            moved = true;
        }
    }
    if (k->con < 0) {
        return moved;
    }
    const int32_t r = (k->con_n < sizeof(k->con_in))
                          ? ag_net_recv(k->con, k->con_in + k->con_n,
                                        sizeof(k->con_in) - k->con_n)
                          : -AG_EAGAIN; /* full: the window holds the client */
    if (r > 0) {
        k->con_n += (size_t)r;
        moved = true;
    } else if (r != -AG_EAGAIN) {
        con_drop(k, "client gone");
        return true;
    }
    if (!k->con_auth) {
        uint8_t *nl = memchr(k->con_in, '\n', k->con_n);
        if (nl == NULL) {
            if (k->con_n == sizeof(k->con_in)) {
                con_drop(k, "no password");
            }
            return moved;
        }
        const size_t pl = (size_t)(nl - k->con_in);
        /* No password set means no bridge at all: a dongle nobody has
         * configured must not be a root shell for whoever is on its network. */
        const bool   ok = k->webpass[0] != 0 && pl == strlen(k->webpass) &&
                        memcmp(k->con_in, k->webpass, pl) == 0;
        (void)send_all(k->con, ok ? "OK\n" : "DENIED\n", ok ? 3 : 7);
        if (!ok) {
            con_drop(k, "wrong password");
            return true;
        }
        k->con_auth = true;
        k->con_n -= pl + 1;
        memmove(k->con_in, nl + 1, k->con_n);
    }
    /* Whole packets out of what the client sent. */
    size_t off = 0;
    while (k->con_n - off >= 3) {
        const uint8_t *h = k->con_in + off;
        const size_t   len = (size_t)h[1] | ((size_t)h[2] << 8);
        if (len > sizeof(k->con_in) - 3) {
            con_drop(k, "bad packet");
            return true;
        }
        if (k->con_n - off < 3 + len) {
            break;
        }
        if (!machine_flush(k)) {
            break; /* the machine has not taken the last packet yet */
        }
        if (h[0] == 'U' && len > 0) {
            const char *ans = bridge_upd_begin(k, 'T', h + 3, len);
            (void)send_all(k->con, ans, strlen(ans));
        } else if (h[0] == 'u' && len > 0) {
            char msg[160];
            bool restart = false;
            if (bridge_upd_data('T', h + 3, len, msg, sizeof(msg), &restart)) {
                (void)send_all(k->con, msg, strlen(msg));
                if (restart) {
                    ag_delay(800); /* let the answer leave first */
                    ag_reboot();
                }
            }
        } else if (h[0] == 'S' && len > 0) {
            machine_send(k, h + 3, (uint32_t)len);
            k->sess_serial += (uint32_t)len;
        } else if (h[0] == 'K' && len > 0) {
            type_text(k, (const char *)h + 3, len);
            k->sess_typed += (uint32_t)len;
        }
        off += 3 + len;
    }
    if (off > 0) {
        memmove(k->con_in, k->con_in + off, k->con_n - off);
        k->con_n -= off;
    }
    /* What the machine wrote, straight to the client. */
    if (k->vid >= 0) {
        uint8_t       buf[512];
        const int32_t n = ag_dev_read(k->vid, buf, sizeof(buf));
        if (n > 0) {
            if (!send_all(k->con, buf, (size_t)n)) {
                con_drop(k, "client stalled");
            }
            moved = true;
        }
    }
    return moved;
}

/*
 * The console bridge over BLE.  Each write the client makes is one packet,
 * [kind][bytes]: 'P' the web password (answered by notification "O" or "N"),
 * then 'S' bytes for the serial port and 'K' text to type.  Each notification
 * to the client is [kind][bytes]: 'D' what the machine wrote, 'A' and a
 * little-endian u32 - the payload bytes taken so far.  The kernel queues only
 * a kilobyte of writes, so the client keeps at most 512 payload bytes beyond
 * the last 'A' in flight; that is the whole flow control.
 */
static bool ble_note(const void *a, uint32_t an, const void *b, uint32_t bn)
{
    uint8_t pkt[256];
    if (an + bn > sizeof(pkt)) {
        return false;
    }
    memcpy(pkt, a, an);
    if (bn > 0) {
        memcpy(pkt + an, b, bn);
    }
    return ag_ble_adv_notify(pkt, an + bn) == AG_OK;
}

/*
 * The dongle's AUTOEXEC.BAT belongs to this program, and a new KVM.AXE that
 * arrives over the air alone brings its own: at start it compares the file
 * with the text below, and if they differ writes it and restarts once.
 *
 *  - The radios are the system's to raise: bringing Bluetooth up from an
 *    application task is not safe on this chip (it hung the dongle on 18 Nov
 *    2026).  Wi-Fi first, so it takes its internal memory before Bluetooth.
 *  - `run` does not wait for the program (it gets a slot of its own and the
 *    batch goes on), so the line after it saves the journal of the boot - the
 *    radios coming up, or failing to - and where the memory went (`mem`,
 *    `mem /t`, `mem /i`), both of which this program serves at /kvmlog.
 *    Never a second `run` for a restart: that is a second KVM.AXE beside the
 *    first, both on one USB pipe and one port (18 Nov 2026, four of them).
 */
#define KVM_AUTOEXEC "c:\\AUTOEXEC.BAT"

static const char k_autoexec[] =
    "rem Boot straight into the KVM dongle.  Written by KVM.AXE itself.\r\n"
    "wifi on\r\n"
    "bt on\r\n"
    "run c:\\kvm.axe\r\n"
    "log > c:\\KVMLOG1.TXT\r\n"
    "mem > c:\\KVMMEM.TXT\r\n"
    "mem /t >> c:\\KVMMEM.TXT\r\n"
    "mem /i >> c:\\KVMMEM.TXT\r\n";

static bool autoexec_is_ours(void)
{
    static char       buf[sizeof(k_autoexec) + 16];
    int32_t           n = 0;
    const ag_handle_t h = ag_open(KVM_AUTOEXEC, AG_O_RDONLY);
    if (h >= 0) {
        n = ag_read(h, buf, sizeof(buf) - 1);
        (void)ag_close(h);
    }
    return n == (int32_t)(sizeof(k_autoexec) - 1) &&
           memcmp(buf, k_autoexec, (size_t)n) == 0;
}

static void kvm_autoexec(void)
{
    if (autoexec_is_ours()) {
        return;
    }
    const ag_handle_t w =
        ag_open(KVM_AUTOEXEC, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (w < 0) {
        ag_printf("AUTOEXEC.BAT: cannot write it, going on with the old one\n");
        return;
    }
    (void)ag_write(w, k_autoexec, sizeof(k_autoexec) - 1);
    (void)ag_close(w);
    if (!autoexec_is_ours()) {
        ag_printf("AUTOEXEC.BAT: written but reads back different, not restarting\n");
        return; /* a restart would only come back here: no loop */
    }
    ag_printf("AUTOEXEC.BAT: brought up to date, restarting into it\n");
    ag_delay(300);
    ag_reboot();
}


static void ble_upd_drop(void)
{
    bridge_upd_drop('B');
}

static bool ble_service(kvm_t *k)
{
    if (!k->ble_on) {
        k->ble_on = true; /* looked once */
        if (!ag_ble_radio_on()) {
            ag_printf("bluetooth bridge: off (the system has no radio up)\n");
            return false;
        }
        char name[24];
        (void)snprintf(name, sizeof(name), "ARGON-KVM %.6s", k->eff_id);
        if (k->eff_id[0] == 0) {
            (void)snprintf(name, sizeof(name), "ARGON-KVM");
        }
        const ag_err_t e = ag_ble_adv_start(name); /* radio is up: no bring-up */
        ag_printf("bluetooth bridge: %s (%d)\n", e == AG_OK ? name : "off", (int)e);
        return false;
    }
    ag_ble_adv_status_t st;
    if (ag_ble_adv_status(&st) != AG_OK) {
        return false;
    }
    if (!st.connected) {
        if (k->ble_auth) {
            ag_printf("bluetooth bridge: client gone\n");
            session_end(k, "ble", "client gone");
            machine_discard(k);
        }
        k->ble_auth = false;
        ble_upd_drop();
        k->ble_rx = k->ble_acked = 0;
        k->ble_out_n = 0;
        uint8_t junk[256];
        while (ag_ble_adv_recv(junk, sizeof(junk)) > 0) {
        }
        return false;
    }
    bool    moved = false;
    uint8_t pkt[256];
    int32_t n;
    while (machine_flush(k) && (n = ag_ble_adv_recv(pkt, sizeof(pkt))) > 0) {
        moved = true;
        if (pkt[0] == 'P') {
            const size_t pl = (size_t)n - 1u;
            k->ble_auth = k->webpass[0] != 0 && pl == strlen(k->webpass) &&
                          memcmp(pkt + 1, k->webpass, pl) == 0;
            k->ble_rx = k->ble_acked = 0;
            (void)ble_note(k->ble_auth ? "O" : "N", 1, NULL, 0);
            ag_printf("bluetooth bridge: %s\n",
                      k->ble_auth ? "client in" : "wrong password");
            continue;
        }
        if (!k->ble_auth || n < 2) {
            continue;
        }
        k->ble_rx += (uint32_t)n - 1u;
        if (pkt[0] == 'U') {
            const char *ans = bridge_upd_begin(k, 'B', pkt + 1, (size_t)n - 1u);
            (void)ble_note("R", 1, ans, (uint32_t)strlen(ans));
        } else if (pkt[0] == 'u') {
            char msg[160];
            bool restart = false;
            if (bridge_upd_data('B', pkt + 1, (size_t)n - 1u, msg, sizeof(msg),
                                &restart)) {
                (void)ble_note("R", 1, msg, (uint32_t)strlen(msg));
                if (restart) {
                    ag_delay(800); /* let the answer leave first */
                    ag_reboot();
                }
            }
        } else if (pkt[0] == 'S') {
            machine_send(k, pkt + 1, (uint32_t)n - 1u);
            k->sess_serial += (uint32_t)n - 1u;
        } else if (pkt[0] == 'K') {
            type_text(k, (const char *)pkt + 1, (size_t)n - 1u);
            k->sess_typed += (uint32_t)n - 1u;
        }
    }
    if (!k->ble_auth) {
        return moved;
    }
    if (k->ble_rx != k->ble_acked) {
        uint8_t a[5] = {'A', (uint8_t)k->ble_rx, (uint8_t)(k->ble_rx >> 8),
                        (uint8_t)(k->ble_rx >> 16), (uint8_t)(k->ble_rx >> 24)};
        if (ble_note(a, 5, NULL, 0)) {
            k->ble_acked = k->ble_rx;
        }
    }
    /* What the machine wrote: one notification at a time, kept until sent. */
    uint32_t room = ag_ble_adv_mtu();
    if (room < 2u) {
        return moved; /* not subscribed yet */
    }
    room -= 1u;
    if (room > sizeof(k->ble_out)) {
        room = sizeof(k->ble_out);
    }
    if (k->ble_out_n == 0 && k->vid >= 0 && !(k->con >= 0 && k->con_auth)) {
        const int32_t r = ag_dev_read(k->vid, k->ble_out, room);
        if (r > 0) {
            k->ble_out_n = (uint32_t)r;
        }
    }
    if (k->ble_out_n > 0) {
        const uint32_t m = k->ble_out_n < room ? k->ble_out_n : room;
        if (ble_note("D", 1, k->ble_out, m)) {
            memmove(k->ble_out, k->ble_out + m, k->ble_out_n - m);
            k->ble_out_n -= m;
            moved = true;
        }
    }
    return moved;
}

/* Returns true when it read something, so the main loop knows not to sleep. */
static bool ws_service(kvm_t *k)
{
    bool moved = false;

    if (k->ws < 0) {
        return false;
    }

    for (;;) {
        if (k->rx_n < WS_RX) {
            const int32_t r =
                ag_net_recv(k->ws, k->rx + k->rx_n, WS_RX - k->rx_n);
            if (r > 0) {
                k->rx_n += (size_t)r;
                moved = true;
            } else if (r == -AG_EAGAIN) {
                break;
            } else {
                ws_drop(k, "closed");
                return moved;
            }
        }

        /* Take whole frames off the front until what is left is a fragment. */
        size_t off = 0;
        for (;;) {
            ag_kvmws_frame_t f;
            const int32_t used = ag_kvmws_decode(k->rx + off, k->rx_n - off, &f);
            if (used == 0) {
                break;
            }
            if (used < 0) {
                ws_drop(k, "bad frame");
                return moved;
            }
            switch (f.opcode) {
            case AG_KVMWS_TEXT:
                handle_line(k, (const char *)f.payload, f.len);
                break;
            case AG_KVMWS_BIN:
                /*
                 * Not input.  Input is text and goes out as HID, because that
                 * is the half that has to work when nothing runs on the far
                 * machine.  A binary frame is for the agent - clipboard text,
                 * or a request for a whole screen - and travels as it stands.
                 */
                video_out(k, f.payload, f.len);
                break;
            case AG_KVMWS_PING:
                (void)ws_send(k, AG_KVMWS_PONG, f.payload, f.len);
                break;
            case AG_KVMWS_CLOSE:
                (void)ws_send(k, AG_KVMWS_CLOSE, NULL, 0);
                ws_drop(k, "goodbye");
                return moved;
            default:
                break; /* a pong, or something we do not speak */
            }
            off += (size_t)used;
        }
        if (off > 0) {
            memmove(k->rx, k->rx + off, k->rx_n - off);
            k->rx_n -= off;
        } else if (k->rx_n >= WS_RX) {
            /* A frame larger than the buffer cannot arrive: nothing this
             * protocol sends is that big, so the peer is not one of ours. */
            ws_drop(k, "frame too large");
            return moved;
        }
    }
    return moved;
}

static void push_status(kvm_t *k)
{
    ag_usbhid_status_t st;
    ag_usbcdc_status_t vs;
    char               line[96];

    memset(&st, 0, sizeof(st));
    if (ag_dev_ioctl(k->dev, AG_IOC_USBHID_STATUS, &st, sizeof(st)) != AG_OK) {
        st.state = AG_USBHID_OFF;
    }
    memset(&vs, 0, sizeof(vs));
    if (k->vid < 0 ||
        ag_dev_ioctl(k->vid, AG_IOC_USBCDC_STATUS, &vs, sizeof(vs)) != AG_OK) {
        vs.state = AG_USBCDC_OFF;
    }
    const int n = snprintf(line, sizeof(line), "S %u %u %u %u %u %u %u",
                           (unsigned)st.state, (unsigned)k->reports,
                           (unsigned)k->refused, (unsigned)st.leds,
                           (unsigned)vs.state, (unsigned)k->tiles,
                           (unsigned)k->vrx.resyncs);
    if (n > 0) {
        (void)ws_send(k, AG_KVMWS_TEXT, line, (size_t)n);
    }
}

/* ------------------------------------------------------------------------ */

int ag_main(int argc, char **argv)
{
    uint16_t port = KVM_PORT;

    for (int i = 1; i < argc; i++) {
        long p = 0;
        for (const char *c = argv[i]; *c >= '0' && *c <= '9'; c++) {
            p = p * 10 + (*c - '0');
        }
        if (p <= 0 || p > 65535) {
            ag_printf("usage: kvm [port]\n");
            return 1;
        }
        port = (uint16_t)p;
    }

    kvm_t k;
    memset(&k, 0, sizeof(k));
    k.dev = -1;
    k.vid = -1;
    k.lfd = -1;
    k.ws = -1;
    k.relay = -1;
    k.con = -1;
    k.clfd = -1;
    ag_kvm_reset(&k.st);

    k.dev = ag_dev_open("usbhid0");
    if (k.dev < 0) {
        ag_printf("no /dev/usbhid0 (%d)\n", (int)k.dev);
        ag_printf("this image has no USB device stack, or something holds it.\n");
        ag_printf("in the emulator: drv install h:\\usbhidvirt.sys\n");
        return 1;
    }

    /*
     * No network is not a failure any more.  A dongle plugged into a machine
     * it has never seen has not been told a Wi-Fi yet; it waits here with the
     * pipe open, and the agent sends the credentials down it.  Once a network
     * is set the board joins on its own at boot (kvm_read_cfg + kvm_join).
     *
     * The serial pipe is likewise optional: a build without it, or a board
     * with nothing running on the far machine, is a keyboard and a mouse, and
     * that is a whole useful thing on its own.  It is opened before anything
     * network, because it is how an unconfigured dongle is configured.
     */
    k.vid = ag_dev_open("usbcdc0");
    machine_discard(&k); /* nothing from before this program reaches the port */

    k.mem = ag_malloc(WS_RX + REQ_MAX + AG_VID_MAX_MSG + VID_CHUNK);
    if (k.mem == NULL) {
        ag_printf("not enough memory\n");
        (void)ag_dev_close(k.dev);
        return 1;
    }
    k.rx = (uint8_t *)k.mem;
    k.req = (char *)k.mem + WS_RX;
    k.vbuf = (uint8_t *)k.mem + WS_RX + REQ_MAX;
    k.vchunk = k.vbuf + AG_VID_MAX_MSG;
    ag_vid_rx_init(&k.vrx, k.vbuf, AG_VID_MAX_MSG);

    /*
     * Bring the radio stack up ourselves.  With no [wifi] in SYSTEM.CFG the OS
     * never starts it, and then the socket calls below have no stack under them
     * - so a dongle that has not been configured must start it here.  Harmless
     * when the OS already did: start on an started radio just returns.
     */
    if (ag_wifi_available()) {
        (void)ag_wifi_start();
    }

    /* What the agent set last time.  Join now so the page is reachable as soon
     * as the radio associates; if nothing is set, wait for the agent. */
    kvm_read_cfg(&k);
    kvm_read_relay(&k);
    kvm_eff_id(&k);
#ifndef KVM_DIAG_NO_AUTOEXEC
    kvm_autoexec();
#endif
    /* If this program ends - a fault the kernel caught, most likely, since
     * nobody stops a dongle by hand - its slot saves the journal of how, which
     * /kvmlog serves next time, and starts it again (ABI 0.79; an older kernel
     * says -ENOSYS and the dongle stays down as before). */
    if (ag_then("log > c:\\KVMDIED.TXT") == AG_OK) {
        (void)ag_then("run c:\\kvm.axe");
    }
    kvm_node_token(&k);
    kvm_join(&k);

    k.lfd = ag_tcp_listen(port);
    if (k.lfd < 0) {
        ag_printf("port %u is not available (%d)\n", (unsigned)port,
                  (int)k.lfd);
        ag_free(k.mem);
        (void)ag_dev_close(k.dev);
        return 1;
    }
    /* After the radio is up: a listen before it waits on a stack that is not
     * running yet (it hung the dongle at start, 18 Nov 2026). */
    k.clfd = ag_tcp_listen(CON_PORT);

    {
        uint32_t addr = 0;
        char     ip[16] = "0.0.0.0";
        /* Four bytes, most significant first - the kernel's ag_ipv4_str reads
         * it the same way.  Written out here rather than linking netmsg for
         * one line of formatting. */
        if (ag_net_ifaddr(&addr) == AG_OK) {
            (void)snprintf(ip, sizeof(ip), "%u.%u.%u.%u",
                           (unsigned)((addr >> 24) & 0xFFu),
                           (unsigned)((addr >> 16) & 0xFFu),
                           (unsigned)((addr >> 8) & 0xFFu),
                           (unsigned)(addr & 0xFFu));
        }
        ag_printf("keyboard and mouse for the PC on the OTG port\n");
        ag_printf("open http://%s:%u/ on the phone\n", ip, (unsigned)port);
        if (k.use_relay) {
            ag_printf("relay: via %s (TLS) - reachable from anywhere\n",
                      k.relay_host);
        }
        ag_printf("Ctrl+C to stop\n");
    }

    uint32_t next_status = ag_millis();
    uint32_t next_cfg = ag_millis();
    uint32_t next_marq = ag_millis();

    while (!ag_interrupted()) {
        /*
         * Accept without waiting, then do the work, then sleep only if there
         * was none.  Waiting inside accept was fine while the only traffic was
         * a keystroke now and then; with a picture coming down the cable it
         * would cap the whole thing at a few kilobytes a second.
         */
        bool        busy = false;
        ag_handle_t c = -1;
        size_t      n = 0;
        bool        preauth = false;

        /*
         * A connection to handle, from the relay or straight off the LAN.  The
         * relay is tried first: a parked socket that has just been handed a
         * phone should be served before we go looking on the LAN.  Both fill
         * k.req, and from there the two paths are identical.
         */
        if (k.use_relay) {
            relay_ensure(&k);
            if (k.relay >= 0) {
                const size_t rn = read_relay_request(&k);
                if (rn != REQ_NOTREADY) {
                    c = k.relay;
                    k.relay = -1; /* consumed: served and closed, or adopted */
                    n = rn;
                    /*
                     * The relay prepends this line when it has already checked
                     * the password for this session; strip it and remember, so
                     * the WebSocket is adopted already authed (no second ask).
                     */
                    static const char mark[] = "AGKVM-AUTH\r\n";
                    const size_t      mlen = sizeof(mark) - 1;
                    if (n >= mlen && memcmp(k.req, mark, mlen) == 0) {
                        preauth = true;
                        memmove(k.req, k.req + mlen, n - mlen);
                        n -= mlen;
                        k.req[n] = '\0';
                    }
                    /* Not a phone at all: the relay pushing an update. */
                    if (n > 10 && strncmp(k.req, "AGKVM-UPD ", 10) == 0) {
                        handle_update(&k, c, n);
                        (void)ag_net_close(c);
                        c = -1;
                        n = 0;
                    }
                }
            }
        }
        if (c < 0) {
            c = ag_tcp_accept(k.lfd, 0u);
            if (c >= 0) {
                (void)ag_net_set_nonblock(c, true);
                n = read_request(c, k.req, REQ_MAX);
            }
        }
        if (c >= 0) {
            busy = true;
            if (!handle_http(&k, c, n, preauth)) {
                (void)ag_net_close(c);
            }
        }

        busy |= ws_service(&k);
        busy |= ws_console_pump(&k);
        busy |= con_service(&k);
        busy |= ble_service(&k);
        busy |= pump_video(&k);

        if ((int32_t)(ag_millis() - next_status) >= 0) {
            next_status = ag_millis() + STATUS_MS;
            if (k.ws >= 0) {
                push_status(&k);
            }
        }

        /* Keep the agent told whether a network is set and, once joined, the
         * address to open - it is the only screen the person configuring the
         * dongle can read. */
        if ((int32_t)(ag_millis() - next_cfg) >= 0) {
            next_cfg = ag_millis() + 700u;
            if (k.agent && !(k.con >= 0 && k.con_auth) && !k.ble_auth) {
                send_cfg_state(&k);
            }
            kvm_screen(&k);
        }
        if ((int32_t)(ag_millis() - next_marq) >= 0) {
            next_marq = ag_millis() + MARQ_MS;
            kvm_marquee(&k);
        }

        if (!busy) {
            ag_delay(IDLE_MS);
        }
    }

    if (k.panel) {
        ag_gfx_release(); /* hand the glass back to the console */
    }
    ws_drop(&k, "stopping");
    if (k.relay >= 0) {
        (void)ag_net_close(k.relay);
    }
    (void)ag_net_close(k.lfd);
    ag_free(k.mem);
    (void)ag_dev_close(k.dev);
    if (k.vid >= 0) {
        (void)ag_dev_close(k.vid);
    }
    ag_printf("stopped: %u lines, %u reports, %u lost, %u picture messages, "
              "%u resyncs\n",
              (unsigned)k.lines, (unsigned)k.reports, (unsigned)k.refused,
              (unsigned)k.tiles, (unsigned)k.vrx.resyncs);
    return 0;
}
