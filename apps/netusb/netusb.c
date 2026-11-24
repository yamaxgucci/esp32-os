/*
 * ArgonOS - the board as a Wi-Fi adapter for a PC, over USB.
 *
 *   netusb            start (or, when running, show how it is doing)
 *   netusb off        stop, and give the console back to its own USB port
 *   netusb status     how it is doing
 *   netusb watch      the same, once a second, until a key
 *
 * Plugged into a computer, the board is a wired network card over there, and
 * the card's cable is this board's Wi-Fi: the computer gets its address from
 * the network the board joined, as if it were plugged into that router.  No
 * driver is installed on the computer - Windows 10 and 11, Linux and macOS
 * have it.  It is wired, not wireless, because USB has no class for a wireless
 * adapter: every Wi-Fi stick needs its vendor's driver, an Ethernet one does
 * not.
 *
 * So the network is chosen on the board, two ways:
 *
 *   http://192.168.7.1     a page, from the computer's browser - the board's
 *                          own address on the USB side, there whether or not
 *                          any network is joined (served by this program,
 *                          started again in the background as `netusb serve`)
 *   wifi scan / wifi connect <#n | name> [password]   the console
 *
 * Both remember the network in SYSTEM.CFG.
 *
 * On a board whose only USB is its console (the S3-Zero), the console moves
 * onto a serial port of the same device - "ArgonOS console", a new COM port on
 * the computer - for as long as the adapter runs.  Open that port at 1200 baud
 * and the board restarts into its download mode, to be flashed without its
 * BOOT button.
 *
 * Policy only, all of it here: whether to raise the radio, what to tell the
 * person, what the page says.  The frames go between the radio and the USB
 * inside the port (usbnet_hw.c), because copying each one through an
 * application would cost the speed the cable has.
 *
 * No libc: the page is assembled by the few helpers below.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
/* Nothing here works without api->usbnet: firmware older than 0.80 refuses
 * the image by version, and the shop offers it only to boards that have it,
 * instead of it installing and saying "no USB network card". */
#define AG_APP_ABI_MINOR 80u
#include <argon/argon.h>

AG_APP("NETUSB", "1.2", "argon", 0);

/* ---- small string work ---------------------------------------------------- */

static uint32_t slen(const char *s)
{
    uint32_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static bool same(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static bool starts(const char *s, const char *prefix)
{
    while (*prefix != '\0') {
        if (*s++ != *prefix++) {
            return false;
        }
    }
    return true;
}

/* ---- the console side ------------------------------------------------------ */

static void print_mac(const uint8_t m[6])
{
    ag_printf("%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4],
              m[5]);
}

/* The network as the computer will find it - the part a person can act on. */
static void print_network(void)
{
    ag_wifi_status_t w;
    if (!ag_wifi_available() || ag_wifi_status(&w) != AG_OK) {
        ag_print("  network    no radio in this firmware\n");
        return;
    }
    switch (w.state) {
    case AG_WIFI_ST_OFF:
        ag_print("  network    radio off - `wifi on`\n");
        break;
    case AG_WIFI_ST_IDLE:
        ag_print("  network    none joined.  http://192.168.7.1 from the "
                 "computer, or `wifi scan`,\n"
                 "             then `wifi connect <#n|name> [password]`\n");
        break;
    case AG_WIFI_ST_JOINING:
        ag_printf("  network    joining \"%s\" (attempt %u", w.ssid,
                  (unsigned)w.attempts);
        if (w.last_reason != 0) {
            ag_printf(", last refusal %d", (int)w.last_reason);
        }
        ag_print(")\n");
        if (w.attempts > 3) {
            ag_print("             a board that will not join may be shouting: "
                     "`wifi power 11` (the S3-Zero's\n"
                     "             antenna cannot associate at full power)\n");
        }
        break;
    default:
        ag_printf("  network    \"%s\", %d dBm, channel %u\n", w.ssid,
                  (int)w.rssi, (unsigned)w.channel);
        break;
    }
}

static void print_status(void)
{
    ag_usbnet_status_t s;
    if (ag_usbnet_status(&s) != AG_OK) {
        ag_print("netusb: cannot read the adapter's state\n");
        return;
    }
    if (!s.up) {
        ag_print("netusb: off\n");
        print_network();
        return;
    }
    ag_print("netusb: on, adapter ");
    print_mac(s.mac);
    if (s.page_ip[0] != 0) {
        ag_printf(", page http://%u.%u.%u.%u", s.page_ip[0], s.page_ip[1],
                  s.page_ip[2], s.page_ip[3]);
    }
    ag_print("\n");
    if (!s.host) {
        ag_print("  computer   none yet - is the cable in a computer?\n");
    } else {
        ag_printf("  computer   configured; adapter %s; console port %s\n",
                  s.card ? "on" : "OFF (disabled over there?)",
                  s.console ? "open" : "closed");
    }
    print_network();
    ag_printf("  to air     %u frames, %u refused\n", (unsigned)s.to_air,
              (unsigned)s.to_air_drop);
    ag_printf("  to USB     %u frames, %u dropped", (unsigned)s.to_usb,
              (unsigned)s.to_usb_drop);
    if (s.bad_blocks != 0) {
        ag_printf("; %u blocks did not parse", (unsigned)s.bad_blocks);
    }
    ag_print("\n");
    ag_printf("  USB in     %u blocks sent, %u refused, %u waiting, %s%s; "
              "adapter switched %u times\n",
              (unsigned)s.in_blocks, (unsigned)s.in_refused,
              (unsigned)s.in_waiting, s.in_busy ? "one out" : "none out",
              s.in_busy != s.in_ep_busy ? " (the stack disagrees)" : "",
              (unsigned)s.alt_sets);
}

/* ---- the page --------------------------------------------------------------- */

#define PAGE_PORT 80
#define REQ_MAX 2048
#define OUT_MAX 1024
#define SLICE_MS 20
#define SCAN_MAX 24

static char         s_req[REQ_MAX + 1];
static char         s_out[OUT_MAX];
static uint32_t     s_out_len;
static ag_handle_t  s_fd = -1;
static ag_err_t     s_send_err;
static ag_wifi_ap_t s_aps[SCAN_MAX];
static char         s_ssid[33];
static char         s_pass[65];
static char         s_other[33];
static bool         s_join_due;

static ag_err_t send_all(const void *buf, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t       start = ag_millis();
    while (len > 0) {
        const int32_t w = ag_net_send(s_fd, p, len);
        if (w > 0) {
            p += w;
            len -= (uint32_t)w;
            start = ag_millis();
            continue;
        }
        if (w == -AG_EAGAIN && ag_millis() - start < 5000u) {
            ag_delay(SLICE_MS);
            continue;
        }
        return (w == 0 || w == -AG_EAGAIN) ? -AG_EIO : (ag_err_t)w;
    }
    return AG_OK;
}

static void out_flush(void)
{
    if (s_out_len > 0 && s_send_err == AG_OK) {
        s_send_err = send_all(s_out, s_out_len);
    }
    s_out_len = 0;
}

static void out_raw(const char *s, uint32_t n)
{
    while (n > 0) {
        if (s_out_len == OUT_MAX) {
            out_flush();
        }
        uint32_t k = OUT_MAX - s_out_len;
        if (k > n) {
            k = n;
        }
        for (uint32_t i = 0; i < k; i++) {
            s_out[s_out_len + i] = s[i];
        }
        s_out_len += k;
        s += k;
        n -= k;
    }
}

static void out(const char *s) { out_raw(s, slen(s)); }

static void out_int(int32_t v)
{
    char     d[12];
    uint32_t n = 0;
    uint32_t u = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
    do {
        d[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u != 0 && n < sizeof(d));
    if (v < 0) {
        out("&minus;"); /* a real minus, not a hyphen */
    }
    while (n > 0) {
        out_raw(&d[--n], 1);
    }
}

/* Text into HTML, attribute-safe. */
static void out_esc(const char *s)
{
    for (; *s != '\0'; s++) {
        switch (*s) {
        case '&':  out("&amp;"); break;
        case '<':  out("&lt;"); break;
        case '>':  out("&gt;"); break;
        case '"':  out("&quot;"); break;
        case '\'': out("&#39;"); break;
        default:   out_raw(s, 1); break;
        }
    }
}

static const char k_head[] =
    "HTTP/1.0 200 OK\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n\r\n"
    "<!doctype html><html lang=ru><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>ArgonOS Wi-Fi</title><style>"
    ":root{--bg:#f5f6f8;--card:#fff;--fg:#1d2330;--mute:#6b7280;--line:#e3e6ec;"
    "--acc:#2563eb;--ok:#15803d;--warn:#b45309}"
    "@media(prefers-color-scheme:dark){:root{--bg:#14171d;--card:#1d222b;"
    "--fg:#e6e9ef;--mute:#9aa3b2;--line:#2c333f;--acc:#60a5fa;--ok:#4ade80;"
    "--warn:#fbbf24}}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);"
    "font:16px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif}"
    "main{max-width:520px;margin:0 auto;padding:24px 16px}"
    "h1{font-size:22px;margin:0 0 4px}.sub{color:var(--mute);margin:0 0 20px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:12px;"
    "padding:16px;margin-bottom:16px}"
    ".state b{font-weight:600}.ok{color:var(--ok)}.warn{color:var(--warn)}"
    ".net{display:flex;align-items:center;gap:10px;padding:10px 4px;"
    "border-bottom:1px solid var(--line);cursor:pointer}"
    ".net:last-child{border-bottom:0}.net span{flex:1;overflow:hidden;"
    "text-overflow:ellipsis;white-space:nowrap}.net small{color:var(--mute);"
    "white-space:nowrap}"
    "input[type=password],input[type=text]{width:100%;padding:10px 12px;"
    "margin-top:10px;border:1px solid var(--line);border-radius:8px;"
    "background:var(--bg);color:var(--fg);font:inherit}"
    "button{margin-top:14px;width:100%;padding:12px;border:0;border-radius:8px;"
    "background:var(--acc);color:#fff;font:inherit;font-weight:600;cursor:pointer}"
    "a{color:var(--acc)}.hint{color:var(--mute);font-size:14px}"
    "</style></head><body><main>"
    "<h1>Wi-Fi-адаптер ArgonOS</h1>"
    "<p class=sub>Компьютер видит плату как проводную сетевую карту. "
    "Сеть Wi-Fi выбирается здесь и запоминается на плате.</p>";

static const char k_tail[] = "</main></body></html>";

static void out_state(void)
{
    ag_wifi_status_t w;
    out("<div class='card state'>");
    if (!ag_wifi_available() || ag_wifi_status(&w) != AG_OK) {
        out("<span class=warn>В этой прошивке нет радио.</span>");
    } else if (w.state == AG_WIFI_ST_JOINED) {
        out("<span class=ok>&#9679;</span> Подключено к <b>");
        out_esc(w.ssid);
        out("</b>, ");
        out_int(w.rssi);
        out(" дБм, канал ");
        out_int(w.channel);
    } else if (w.state == AG_WIFI_ST_JOINING) {
        out("<span class=warn>&#9679;</span> Подключаюсь к <b>");
        out_esc(w.ssid);
        out("</b>&hellip; попытка ");
        out_int((int32_t)w.attempts);
        if (w.attempts > 2) {
            out("<br><span class=hint>Не получается? Проверьте пароль. "
                "Если плата S3-Zero: в консоли <code>wifi power 11</code>.</span>");
        }
    } else {
        out("<span class=warn>&#9679;</span> Ни к какой сети не подключено. "
            "Выберите сеть ниже.");
    }
    out("</div>");
}

static const char *auth_word(uint8_t a)
{
    return (a == AG_WIFI_SEC_OPEN) ? "открытая" : "&#128274;";
}

static void page_main(void)
{
    out(k_head);
    out_state();

    /* `found` is how many the radio heard, which can be more than it copied:
     * the rest of the table must not still hold the previous scan. */
    for (uint32_t i = 0; i < SCAN_MAX; i++) {
        s_aps[i].ssid[0] = '\0';
    }
    uint32_t found = 0;
    const ag_err_t serr = ag_wifi_scan(s_aps, SCAN_MAX, &found);
    if (found > SCAN_MAX) {
        found = SCAN_MAX;
    }
    /* Strongest first (indices, not structs: no memcpy without libc); one
     * line per name, since a mesh is one network. */
    uint8_t ord[SCAN_MAX];
    for (uint32_t i = 0; i < found; i++) {
        ord[i] = (uint8_t)i;
    }
    for (uint32_t i = 1; i < found; i++) {
        for (uint32_t j = i;
             j > 0 && s_aps[ord[j]].rssi > s_aps[ord[j - 1]].rssi; j--) {
            const uint8_t t = ord[j];
            ord[j] = ord[j - 1];
            ord[j - 1] = t;
        }
    }

    out("<form class=card method=post action=/join>");
    uint32_t shown = 0;
    if (serr == AG_OK) {
        for (uint32_t k = 0; k < found; k++) {
            const uint32_t i = ord[k];
            if (s_aps[i].ssid[0] == '\0') {
                continue;
            }
            bool dup = false;
            for (uint32_t j = 0; j < k && !dup; j++) {
                dup = same(s_aps[i].ssid, s_aps[ord[j]].ssid);
            }
            if (dup) {
                continue;
            }
            out("<label class=net><input type=radio name=ssid value=\"");
            out_esc(s_aps[i].ssid);
            out(shown == 0 ? "\" checked><span>" : "\"><span>");
            out_esc(s_aps[i].ssid);
            out("</span><small>");
            out_int(s_aps[i].rssi);
            out(" дБм &middot; ");
            out(auth_word(s_aps[i].auth));
            out("</small></label>");
            shown++;
        }
    }
    if (shown == 0) {
        out("<p class=hint>Сетей не нашлось");
        if (serr != AG_OK) {
            out(" (поиск не удался)");
        }
        out(". Можно ввести имя вручную.</p>");
    }
    out("<input type=text name=other maxlength=32 autocomplete=off "
        "placeholder='или имя скрытой сети'>"
        "<input type=password name=pass maxlength=64 "
        "placeholder='Пароль (пусто &mdash; сохранённый на плате)'>"
        "<button>Подключиться</button></form>"
        "<p><a href=/>Обновить список</a></p>"
        "<p class=hint>После подключения связь с компьютером на пару секунд "
        "прервётся: плата &laquo;переподключит кабель&raquo;, и компьютер "
        "получит адрес уже от роутера. Эта страница остаётся по адресу "
        "<b>192.168.7.1</b>.</p>");
    out(k_tail);
}

static void page_joining(const char *ssid, ag_err_t err)
{
    out("HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n");
    /* k_head without its status line: skip up to the blank line. */
    const char *h = k_head;
    while (*h != '\0' && !starts(h, "\r\n\r\n")) {
        h++;
    }
    if (*h != '\0') {
        h += 4;
    }
    out(h);
    if (err == AG_OK) {
        /* Back to the main page once the cable has come back. */
        out("<meta http-equiv=refresh content='8;url=/'>");
    }
    out("<div class='card state'>");
    if (err == AG_OK) {
        out("Подключаюсь к <b>");
        out_esc(ssid);
        out("</b>&hellip;<br><span class=hint>Через несколько секунд страница "
            "обновится сама.</span>");
    } else {
        out("<span class=warn>Не удалось начать подключение к <b>");
        out_esc(ssid);
        out("</b> (ошибка ");
        out_int(err);
        out(").</span>");
    }
    out("</div><p><a href=/>Назад</a></p>");
    out(k_tail);
}

static void page_status(int code, const char *text)
{
    out("HTTP/1.0 ");
    out_int(code);
    out(" ");
    out(text);
    out("\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\n\r\n");
    out(text);
    out("\n");
}

/* One field of an application/x-www-form-urlencoded body, decoded. */
static void form_field(const char *body, const char *name, char *dst,
                       uint32_t cap)
{
    const uint32_t nl = slen(name);
    dst[0] = '\0';
    const char *p = body;
    while (*p != '\0') {
        if (starts(p, name) && p[nl] == '=') {
            p += nl + 1;
            uint32_t n = 0;
            while (*p != '\0' && *p != '&' && n + 1 < cap) {
                char c = *p++;
                if (c == '+') {
                    c = ' ';
                } else if (c == '%' && p[0] != '\0' && p[1] != '\0') {
                    int v = 0;
                    for (int k = 0; k < 2; k++) {
                        const char h = *p++;
                        v = v * 16 + ((h >= '0' && h <= '9')   ? h - '0'
                                      : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                                      : (h >= 'A' && h <= 'F') ? h - 'A' + 10
                                                               : 0);
                    }
                    c = (char)v;
                }
                dst[n++] = c;
            }
            dst[n] = '\0';
            return;
        }
        while (*p != '\0' && *p != '&') {
            p++;
        }
        if (*p == '&') {
            p++;
        }
    }
}

/* Read the request: header, and a body as long as Content-Length says. */
static int32_t read_request(void)
{
    uint32_t have = 0;
    uint32_t start = ag_millis();
    int32_t  body_at = -1;
    uint32_t want = 0;
    for (;;) {
        if (body_at >= 0 && have >= (uint32_t)body_at + want) {
            break;
        }
        if (have >= REQ_MAX) {
            break;
        }
        const int32_t n = ag_net_recv(s_fd, s_req + have, REQ_MAX - have);
        if (n > 0) {
            have += (uint32_t)n;
            s_req[have] = '\0';
            start = ag_millis();
            if (body_at < 0) {
                for (uint32_t i = 0; i + 3 < have; i++) {
                    if (starts(s_req + i, "\r\n\r\n")) {
                        body_at = (int32_t)(i + 4);
                        break;
                    }
                }
                if (body_at >= 0) {
                    /* Content-Length, case as browsers send it. */
                    for (int32_t i = 0; i < body_at; i++) {
                        if (starts(s_req + i, "Content-Length:") ||
                            starts(s_req + i, "content-length:")) {
                            const char *v = s_req + i + 15;
                            while (*v == ' ') {
                                v++;
                            }
                            want = 0;
                            while (*v >= '0' && *v <= '9') {
                                want = want * 10u + (uint32_t)(*v++ - '0');
                            }
                            break;
                        }
                    }
                }
            }
            continue;
        }
        if (n == 0) {
            break;
        }
        if (n == -AG_EAGAIN && ag_millis() - start < 3000u) {
            ag_delay(SLICE_MS);
            continue;
        }
        return -1;
    }
    s_req[have] = '\0';
    return body_at;
}

static void handle(void)
{
    s_out_len = 0;
    s_send_err = AG_OK;
    const int32_t body_at = read_request();
    if (body_at < 0) {
        return;
    }
    if (starts(s_req, "GET / ") || starts(s_req, "GET /? ") ||
        starts(s_req, "GET /index")) {
        page_main();
    } else if (starts(s_req, "POST /join")) {
        const char *body = s_req + body_at;
        form_field(body, "ssid", s_ssid, sizeof(s_ssid));
        form_field(body, "other", s_other, sizeof(s_other));
        form_field(body, "pass", s_pass, sizeof(s_pass));
        const char *name = (s_other[0] != '\0') ? s_other : s_ssid;
        if (name[0] == '\0') {
            page_status(400, "Bad Request");
        } else {
            /*
             * The answer first, the join after the connection has closed: a
             * join drops the station, the board pulls the adapter's cable,
             * and an answer still on its way is lost with it - the browser
             * saw nothing at all (21 Nov 2026).
             */
            if (name == s_other) {
                for (uint32_t i = 0; i < sizeof(s_ssid); i++) {
                    s_ssid[i] = s_other[i];
                }
            }
            page_joining(s_ssid, AG_OK);
            s_join_due = true;
        }
    } else if (starts(s_req, "GET /favicon")) {
        page_status(404, "Not Found");
    } else {
        page_status(404, "Not Found");
    }
    out_flush();
}

/* `netusb serve`: the page, until the adapter stops. */
static int serve(void)
{
    const ag_handle_t ls = ag_tcp_listen(PAGE_PORT);
    if (ls < 0) {
        ag_log(AG_LOG_WARN, "netusb", "page: cannot listen on %d (%d)",
               PAGE_PORT, (int)ls);
        return 1;
    }
    ag_log(AG_LOG_INFO, "netusb", "page at http://192.168.7.1");
    for (;;) {
        ag_usbnet_status_t st;
        if (ag_interrupted() || ag_usbnet_status(&st) != AG_OK || !st.up) {
            break;
        }
        const ag_handle_t c = ag_tcp_accept(ls, 500);
        if (c < 0) {
            continue;
        }
        s_fd = c;
        (void)ag_net_set_nonblock(c, true);
        handle();
        (void)ag_net_close(c);
        s_fd = -1;
        if (s_join_due) {
            s_join_due = false;
            ag_delay(300); /* the answer's last segments, out of the door */
            const ag_err_t err = ag_usbnet_join(s_ssid, s_pass);
            if (err != AG_OK) {
                ag_log(AG_LOG_WARN, "netusb", "page: join %s: %d", s_ssid,
                       (int)err);
            }
            for (uint32_t i = 0; i < sizeof(s_pass); i++) {
                s_pass[i] = '\0'; /* not left lying in memory */
            }
        }
    }
    (void)ag_net_close(ls);
    return 0;
}

/* ---- commands ---------------------------------------------------------------- */

static int start(const char *self)
{
    ag_usbnet_status_t s;
    if (ag_usbnet_status(&s) == AG_OK && s.up) {
        print_status();
        return 0;
    }

    ag_wifi_status_t w;
    if (ag_wifi_available() && ag_wifi_status(&w) == AG_OK &&
        w.state == AG_WIFI_ST_OFF) {
        const ag_err_t err = ag_wifi_start();
        if (err != AG_OK) {
            ag_printf("netusb: the radio will not start (%s)\n",
                      ag_strerror(err));
            return 1;
        }
    }

    ag_print("netusb: this board becomes a network card for the computer it is "
             "plugged into.\n");
    ag_print("  The network is chosen at http://192.168.7.1 from that computer, "
             "or here.\n");
    ag_print("  The console moves to the card's own serial port: a new COM "
             "port called\n");
    ag_print("  \"ArgonOS console\" (USB 303A:4030).  Reopen the terminal there; "
             "`netusb off`\n");
    ag_print("  brings it back here.  Opening that port at 1200 baud restarts "
             "the board\n");
    ag_print("  into its download mode.\n");
    print_network();
    ag_delay(300); /* let the lines above leave by the port that is going */

    const ag_err_t err = ag_usbnet_start();
    if (err != AG_OK) {
        ag_printf("netusb: cannot start (%s)%s\n", ag_strerror(err),
                  err == -AG_ENOSYS ? " - this firmware has no USB network "
                                      "card (CONFIG_ARGON_USB_NET)"
                                    : "");
        return 1;
    }

    /* The page, in the background: this slot's console is the person's. */
    const char *args[2] = {self, "serve"};
    ag_pid_t    pid = ag_spawn(self, 2, args,
                               AG_SPAWN_BACKGROUND | AG_SPAWN_NO_CONSOLE |
                                   AG_SPAWN_NO_SESSION);
    if (pid < 0 && !same(self, "c:\\netusb.axe")) {
        args[0] = "c:\\netusb.axe";
        pid = ag_spawn(args[0], 2, args,
                       AG_SPAWN_BACKGROUND | AG_SPAWN_NO_CONSOLE |
                           AG_SPAWN_NO_SESSION);
    }
    if (pid < 0) {
        ag_printf("netusb: on, but the page did not start (%s)\n",
                  ag_strerror(pid));
    } else {
        ag_print("netusb: on.  Page: http://192.168.7.1   `netusb` shows how "
                 "it is doing.\n");
    }
    return 0;
}

static int stop(void)
{
    const ag_err_t err = ag_usbnet_stop();
    if (err != AG_OK) {
        ag_printf("netusb: stop: %s\n", ag_strerror(err));
        return 1;
    }
    ag_print("netusb: off; the console is on its own USB port again.\n");
    return 0;
}

static int watch(void)
{
    ag_print("netusb: once a second; any key stops.\n");
    while (!ag_kbhit()) {
        print_status();
        for (int i = 0; i < 10 && !ag_kbhit(); i++) {
            ag_delay(100);
        }
    }
    (void)ag_getch();
    return 0;
}

int ag_main(int argc, char **argv)
{
    if (!ag_usbnet_available()) {
        ag_print("netusb: this firmware has no USB network card "
                 "(CONFIG_ARGON_USB_NET is off)\n");
        return 1;
    }
    const char *self = (argc > 0 && argv[0] != NULL && argv[0][0] != '\0')
                           ? argv[0]
                           : "c:\\netusb.axe";
    if (argc < 2 || same(argv[1], "on")) {
        return start(self);
    }
    if (same(argv[1], "serve")) {
        return serve();
    }
    if (same(argv[1], "off")) {
        return stop();
    }
    if (same(argv[1], "status")) {
        print_status();
        return 0;
    }
    if (same(argv[1], "watch")) {
        return watch();
    }
    ag_print("usage: netusb [on | off | status | watch]\n");
    return 1;
}
