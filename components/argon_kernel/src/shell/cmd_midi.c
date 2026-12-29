/*
 * ArgonOS - midi: which musical keyboards play into /dev/midi.
 *
 *   midi                      what is connected, and what it has played
 *   midi scan                 Bluetooth keyboards in range
 *   midi connect <#|addr>     connect to one, and to the same one after a boot
 *   midi forget               neither
 *   midi listen [seconds]     show the notes as they come
 *   midi note <0-127> [vel]   play one, as if a keyboard had
 *
 * A USB keyboard needs none of this: it plays once it is plugged in.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shell/cmd_midi.h"

#include <argon/midi.h>

#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <argon/btinput.h>
#include <argon/console.h>
#include <argon/device.h>
#include <argon/loader.h>
#include <argon/midiout.h>
#include <argon/netmsg.h>
#include <argon/path.h>
#include <argon/port/mem.h>
#include <argon/port/midi.h>
#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/power.h>
#include <argon/shell.h>

static const char *strerr(ag_err_t err)
{
    return ag_loader_api()->sys->strerror(err);
}

#if AG_PORT_HAS_BLE_CENTRAL

#define LIST_MAX 8
static struct {
    uint8_t addr[6];
    int     type;
    char    name[AG_BLE_NAME_MAX + 1];
} s_list[LIST_MAX];
static uint32_t s_list_n;

static bool radio(void)
{
    ag_powerctl_bus_needed();
    const ag_err_t err = ag_port_bt_start();
    if (err != AG_OK) {
        ag_console_printf("midi: the radio would not start: %s\n", strerr(err));
        return false;
    }
    (void)ag_btinput_init();
    return true;
}

static int scan(void)
{
    if (!radio()) {
        return 1;
    }
    ag_port_ble_dev_t *d = ag_port_alloc(sizeof(*d) * LIST_MAX, AG_MEM_BYTE);
    if (d == NULL) {
        ag_console_puts("midi: no memory\n");
        return 1;
    }
    ag_console_puts("looking for musical keyboards, 6 seconds...\n");
    uint32_t       found = 0;
    const ag_err_t err = ag_port_blemidi_scan(d, LIST_MAX, &found, 6);
    if (err != AG_OK) {
        ag_console_printf("midi scan: %s\n", strerr(err));
        ag_port_free(d);
        return 1;
    }
    s_list_n = found < LIST_MAX ? found : LIST_MAX;
    for (uint32_t i = 0; i < s_list_n; i++) {
        char text[18];
        (void)ag_mac_str(d[i].addr, text, sizeof(text));
        ag_console_printf("%3u  %s %4d dBm  %s\n", (unsigned)(i + 1u), text,
                          (int)d[i].rssi, d[i].name[0] != '\0' ? d[i].name : "(no name)");
        memcpy(s_list[i].addr, d[i].addr, 6);
        s_list[i].type = d[i].addr_type;
        memcpy(s_list[i].name, d[i].name, sizeof(s_list[i].name));
    }
    ag_port_free(d);
    if (s_list_n == 0u) {
        ag_console_puts("none.  Is its Bluetooth on, and nothing else connected to it?\n");
    } else {
        ag_console_puts("connect one with: midi connect <number>\n");
    }
    return 0;
}

static int connect_to(int argc, char **argv)
{
    uint8_t     addr[6];
    int         type = 0;
    const char *name = "";
    if (argc < 3) {
        ag_console_puts("usage: midi connect <# from midi scan | address [random]>\n");
        return 1;
    }
    char          *end = NULL;
    const char    *what = argv[2][0] == '#' ? argv[2] + 1 : argv[2];
    const unsigned long n = strtoul(what, &end, 10);
    if (end != what && *end == '\0') {
        if (n == 0ul || n > s_list_n) {
            ag_console_printf("no number %lu in the last midi scan\n", n);
            return 1;
        }
        memcpy(addr, s_list[n - 1u].addr, 6);
        type = s_list[n - 1u].type;
        name = s_list[n - 1u].name;
    } else if (ag_mac_parse(argv[2], addr)) {
        type = argc > 3 && ag_path_icmp(argv[3], "random") == 0;
    } else {
        ag_console_puts("neither a number from midi scan nor an address\n");
        return 1;
    }
    if (!radio()) {
        return 1;
    }
    ag_console_puts("connecting...\n");
    ag_port_blemidi_want(addr, type, name);

    ag_port_blemidi_status_t st;
    const int64_t            until = ag_port_us() + 25000000;
    do {
        ag_port_task_delay(ag_port_ms_to_ticks(100));
        ag_port_blemidi_status(&st);
    } while (st.state != AG_BLEMIDI_OPEN && st.tries < 3u && ag_port_us() < until &&
             !ag_shell_interrupted());
    if (st.state != AG_BLEMIDI_OPEN) {
        ag_port_blemidi_want(NULL, 0, NULL);
        ag_console_printf("midi connect: %s\n", st.why[0] != '\0' ? st.why : "it was not heard");
        return 1;
    }
    ag_console_puts("connected: /dev/midi has its notes\n");

    char text[18], body[112];
    (void)ag_mac_str(addr, text, sizeof(text));
    int k = snprintf(body, sizeof(body), "keyboard = %s\ntype = %d\nname = ", text, type);
    for (const char *p = name; *p != '\0' && k + 2 < (int)sizeof(body); p++) {
        body[k++] = (unsigned char)*p >= 0x20u ? *p : ' ';
    }
    body[k++] = '\n';
    body[k] = '\0';
    const ag_err_t err = ag_shell_cfg_midi(body);
    if (err != AG_OK) {
        ag_console_printf("  not written to SYSTEM.CFG (%s): after a boot, connect again\n", strerr(err));
    } else {
        ag_console_puts("  remembered: the board will look for it by itself from now on\n");
    }
    return 0;
}

static void ble_status(void)
{
    static const char *const k_state[] = { "off", "looking for", "connecting to", "connected to" };
    ag_port_blemidi_status_t st;
    ag_port_blemidi_status(&st);
    if (!st.wanted) {
        ag_console_puts("Bluetooth: no keyboard chosen (midi scan)\n");
        return;
    }
    char text[18];
    (void)ag_mac_str(st.addr, text, sizeof(text));
    if (st.state == AG_BLEMIDI_OFF) {
        ag_console_printf("Bluetooth: %s is chosen, the radio is off (bt on)\n", text);
        return;
    }
    ag_console_printf("Bluetooth: %s %s", k_state[st.state], text);
    if (st.state == AG_BLEMIDI_OPEN) {
        ag_console_printf(", every %u.%02u ms%s, %u packets", (unsigned)(st.interval_us / 1000u),
                          (unsigned)(st.interval_us % 1000u / 10u), st.encrypted ? ", encrypted" : "",
                          (unsigned)st.packets);
    } else if (st.why[0] != '\0') {
        ag_console_printf(" (last time: %s)", st.why);
    }
    ag_console_puts("\n");
}

#endif /* AG_PORT_HAS_BLE_CENTRAL */

static int status(void)
{
    static const char *const k_from[AG_MIDI_SOURCES] = { "USB", "USB", "Bluetooth", "driver" };
    uint32_t                 n = 0, lost = 0;
    for (uint32_t i = 0; i < AG_MIDI_SOURCES; i++) {
        ag_midi_info_t m;
        ag_midi_info(i, &m);
        if (!m.present) {
            continue;
        }
        n++;
        ag_console_printf("%s: %s, %u events, %u notes held", k_from[i],
                          m.name[0] != '\0' ? m.name : "a keyboard", (unsigned)m.events, (unsigned)m.held);
        if (m.bad != 0u) {
            ag_console_printf(", %u not understood", (unsigned)m.bad);
        }
        ag_console_puts("\n");
#if AG_PORT_HAS_USB_HID
        if (i < AG_USBMIDI_UNITS) {
            ag_port_usbmidi_status_t u;
            ag_port_usbmidi_status(i, &u);
            ag_console_printf("  %04x:%04x, %u inputs, %u transfers, %u errors, %u bytes of stack left\n",
                              u.vid, u.pid, (unsigned)u.inputs, (unsigned)u.transfers, (unsigned)u.errors,
                              (unsigned)u.stack_left);
        }
#endif
    }
    if (n == 0u) {
        ag_console_puts("no musical keyboard connected\n");
    }
#if AG_PORT_HAS_BLE_CENTRAL
    ble_status();
#endif
    const uint32_t readers = ag_midi_readers(&lost);
    ag_console_printf("/dev/midi: open %u times", (unsigned)readers);
    if (lost != 0u) {
        ag_console_printf(", %u events thrown away unread", (unsigned)lost);
    }
    ag_console_puts("\n");
    ag_midi_cord_t c;
    for (uint32_t i = 0; i < AG_MIDI_CORDS; i++) {
        if (ag_midi_cord(i, &c)) {
            ag_console_printf("/dev/midiout: program %d plays to ", (int)c.pid);
            if (c.to == AG_MIDIOUT_ALL) {
                ag_console_puts("every program");
            } else if (c.to & AG_MIDIOUT_OUTSIDE) {
                ag_console_puts((c.to & ~AG_MIDIOUT_OUTSIDE) == AG_MIDI_FROM_BLE ? "Bluetooth" : "USB");
            } else {
                ag_console_printf("program %u", (unsigned)c.to);
            }
            ag_console_printf(", %u events, %u notes held%s\n", (unsigned)c.events, (unsigned)c.held,
                              c.keys ? ", and has the keyboards to itself" : "");
        }
    }
    return 0;
}

static void say(const uint8_t *e)
{
    static const char k_note[] = "C C#D D#E F F#G G#A A#B ";
    const unsigned    ch = (e[0] & 15u) + 1u, d1 = e[1], d2 = e[2];
    const char       *nn = &k_note[d1 % 12u * 2u];
    switch (e[0] >> 4) {
    case 0x9: ag_console_printf("ch %2u  note on   %3u %.2s%d  velocity %u\n", ch, d1, nn, (int)(d1 / 12u) - 1, d2); break;
    case 0x8: ag_console_printf("ch %2u  note off  %3u %.2s%d\n", ch, d1, nn, (int)(d1 / 12u) - 1); break;
    case 0xA: ag_console_printf("ch %2u  key pressure %u: %u\n", ch, d1, d2); break;
    case 0xB: ag_console_printf("ch %2u  controller %u = %u\n", ch, d1, d2); break;
    case 0xC: ag_console_printf("ch %2u  program %u\n", ch, d1); break;
    case 0xD: ag_console_printf("ch %2u  pressure %u\n", ch, d1); break;
    default:  ag_console_printf("ch %2u  bend %d\n", ch, (int)(d1 | d2 << 7) - 8192); break;
    }
}

static int listen(unsigned seconds)
{
    void          *session = NULL;
    ag_device_t   *dev = ag_dev_find("midi");
    const ag_err_t err = dev != NULL ? ag_dev_open2(dev, AG_O_RDONLY, &session) : -AG_ENODEV;
    if (err != AG_OK) {
        ag_console_printf("midi: %s\n", strerr(err));
        return 1;
    }
    ag_console_printf("listening for %u seconds, Ctrl+C ends it\n", seconds);
    const int64_t until = ag_port_us() + (int64_t)seconds * 1000000;
    uint32_t      n = 0;
    while (ag_port_us() < until && !ag_shell_interrupted()) {
        uint8_t       b[64];
        const int32_t got = ag_dev_read2(dev, session, b, sizeof(b), 0);
        for (int32_t i = 0; i < got; i += 4, n++) {
            say(&b[i]);
        }
        if (got <= 0) {
            ag_port_task_delay(ag_port_ms_to_ticks(10));
        }
    }
    (void)ag_dev_close2(dev, session);
    ag_console_printf("%u events\n", (unsigned)n);
    return 0;
}

int ag_cmd_midi(int argc, char **argv)
{
    if (argc < 2) {
        return status();
    }
    if (ag_path_icmp(argv[1], "listen") == 0) {
        const int s = argc > 2 ? atoi(argv[2]) : 30;
        return listen(s > 0 && s <= 3600 ? (unsigned)s : 30u);
    }
    if (ag_path_icmp(argv[1], "note") == 0 && argc > 2) {
        const int note = atoi(argv[2]), vel = argc > 3 ? atoi(argv[3]) : 100;
        if (note < 0 || note > 127 || vel < 1 || vel > 127) {
            ag_console_puts("a note is 0..127, a velocity 1..127\n");
            return 1;
        }
        ag_midi_inject(0x90u, (uint8_t)note, (uint8_t)vel);
        ag_port_task_delay(ag_port_ms_to_ticks(300));
        ag_midi_inject(0x80u, (uint8_t)note, 0);
        return 0;
    }
#if AG_PORT_HAS_BLE_CENTRAL
    if (ag_path_icmp(argv[1], "scan") == 0) {
        return scan();
    }
    if (ag_path_icmp(argv[1], "connect") == 0) {
        return connect_to(argc, argv);
    }
    if (ag_path_icmp(argv[1], "forget") == 0) {
        ag_port_blemidi_want(NULL, 0, NULL);
        const ag_err_t err = ag_shell_cfg_midi(NULL);
        ag_console_puts(err == AG_OK ? "forgotten\n" : "let go, but SYSTEM.CFG could not be written\n");
        return err != AG_OK;
    }
    ag_console_puts("usage: midi [scan | connect <#|addr [random]> | forget | listen [seconds] | note <n> [velocity]]\n");
#else
    ag_console_puts("usage: midi [listen [seconds] | note <n> [velocity]]\n");
#endif
    return 1;
}

#endif /* CONFIG_ARGON_MIDI_IN */
