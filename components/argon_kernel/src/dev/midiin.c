/*
 * ArgonOS - /dev/midi: what a musical keyboard plays, wherever it is plugged.
 *
 * One device, there from the boot on, that every source runs into: USB
 * keyboards, a Bluetooth one, and MIDIVIRT.SYS when it is loaded.  A program
 * opens it once and need not know which there are, or when they come.
 *
 * read() never waits: whole events of four bytes (status, d1, d2, 0), the shape
 * /dev/midivirt has always had, and 0 when there is nothing new.  Everyone who
 * has it open gets every event, each from a queue of its own.  A keyboard that
 * goes away lets go of its notes first (midicore.h).
 *
 * A source's memory is taken when it comes and given back when it goes, a
 * reader's while the device is open.  What is here for good is a mutex and a
 * few pointers.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/midi.h>

#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN

#include <stdio.h>
#include <string.h>

#include <argon/btinput.h>
#include <argon/device.h>
#include <argon/log.h>
#include <argon/netmsg.h>
#include <argon/port/mem.h>
#include <argon/port/midi.h>
#include <argon/port/sync.h>
#include <argon/power.h>

#include "core/sysconfig.h"
#include "dev/midicore.h"

#define TAG     "midi"
#define READERS 4

typedef struct {
    ag_midi_src_t src;
    char          name[32];
} source_t;

/* All of it under s_lock: the port's tasks write, a program's thread reads. */
static ag_port_mutex_t  s_lock;
static source_t        *s_from[AG_MIDI_SOURCES];
static ag_midi_queue_t *s_reader[READERS];

/* MIDIVIRT's device, held while anyone has ours open.  Only touched from our
 * device's own calls, which the registry makes one at a time. */
static ag_device_t *s_virt;
static uint32_t     s_virt_gen;

static void lock(void) { (void)ag_port_mutex_take(s_lock, AG_PORT_FOREVER); }
static void unlock(void) { (void)ag_port_mutex_give(s_lock); }

static void *get(size_t n)
{
    void *p = ag_port_alloc(n, AG_MEM_SLOW | AG_MEM_BYTE);
    if (p == NULL) {
        p = ag_port_alloc(n, AG_MEM_FAST | AG_MEM_BYTE);
    }
    if (p != NULL) {
        memset(p, 0, n);
    }
    return p;
}

static void to_readers(void *ctx, uint8_t status, uint8_t d1, uint8_t d2)
{
    (void)ctx;
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] != NULL) {
            ag_midi_queue_put(s_reader[i], status, d1, d2);
        }
    }
}

/* ---- sources ------------------------------------------------------------- */

static void came(uint32_t who, const char *name, uint32_t len)
{
    source_t *n = get(sizeof(*n));
    if (n == NULL) {
        ag_log(AG_LOG_WARN, TAG, "a keyboard, and no memory for it");
        return;
    }
    ag_midi_src_init(&n->src, to_readers, NULL);
    len = len < sizeof(n->name) ? len : sizeof(n->name) - 1u;
    memcpy(n->name, name, len);
    lock();
    source_t *old = s_from[who];
    if (old != NULL) {
        ag_midi_src_release(&old->src);
    }
    s_from[who] = n;
    unlock();
    ag_port_free(old);
    ag_log(AG_LOG_INFO, TAG, "%s plays", n->name[0] != '\0' ? n->name : "a keyboard");
}

static void went(uint32_t who)
{
    lock();
    source_t *n = s_from[who];
    uint32_t  held = 0;
    if (n != NULL) {
        held = ag_midi_src_held(&n->src);
        ag_midi_src_release(&n->src);
        s_from[who] = NULL;
    }
    unlock();
    if (n != NULL) {
        ag_log(AG_LOG_INFO, TAG, "%s is gone after %u events, %u notes let go of",
               n->name[0] != '\0' ? n->name : "the keyboard",
               (unsigned)n->src.events, (unsigned)held);
        ag_port_free(n);
    }
}

#if AG_PORT_HAS_USB_HID || AG_PORT_HAS_BLE_CENTRAL
static void port_event(uint32_t who, ag_port_midi_ev_t ev, const uint8_t *data,
                       uint32_t len)
{
    if (ev == AG_MIDI_ATTACH) {
        came(who, (const char *)data, len);
        return;
    }
    if (ev == AG_MIDI_GONE) {
        went(who);
        return;
    }
    lock();
    source_t *n = s_from[who];
    if (n != NULL) {
        if (ev == AG_MIDI_LOST) {
            ag_midi_src_release(&n->src);
        } else if (who == AG_MIDI_FROM_BLE) {
            ag_midi_src_ble(&n->src, data, len);
        } else {
            ag_midi_src_usb(&n->src, data, len);
        }
    }
    unlock();
}
#endif

#if AG_PORT_HAS_USB_HID
static void usb_event(uint32_t unit, ag_port_midi_ev_t ev, const uint8_t *data,
                      uint32_t len)
{
    if (unit < AG_USBMIDI_UNITS) {
        port_event(AG_MIDI_FROM_USB0 + unit, ev, data, len);
    }
}
#endif

#if AG_PORT_HAS_BLE_CENTRAL
static void ble_event(uint32_t unit, ag_port_midi_ev_t ev, const uint8_t *data,
                      uint32_t len)
{
    (void)unit;
    port_event(AG_MIDI_FROM_BLE, ev, data, len);
}
#endif

void ag_midi_inject(uint8_t status, uint8_t d1, uint8_t d2)
{
    lock();
    to_readers(NULL, status, d1, d2);
    unlock();
}

/* ---- /dev/midivirt, for as long as somebody listens ---------------------- */

static void virt_close(void)
{
    if (s_virt != NULL) {
        (void)ag_dev_close(s_virt);
        s_virt = NULL;
        went(AG_MIDI_FROM_VIRT);
    }
}

static void virt_open(void)
{
    const uint32_t gen = ag_dev_generation();
    if (s_virt != NULL || gen == s_virt_gen) {
        return; /* looked already, and nothing has come since */
    }
    s_virt_gen = gen;
    ag_device_t *d = ag_dev_find("midivirt");
    if (d != NULL && ag_dev_open(d, AG_O_RDWR) == AG_OK) {
        s_virt = d;
        came(AG_MIDI_FROM_VIRT, "midivirt", 8u);
    }
}

/* It takes its bytes off the network inside read(), so a reader of ours is what
 * makes it do so, as a reader of its own did. */
static void virt_pump(void)
{
    uint8_t b[64];
    virt_open();
    while (s_virt != NULL) {
        const int32_t n = ag_dev_read(s_virt, b, sizeof(b), 0);
        if (n < 0) {
            virt_close(); /* unloaded */
            return;
        }
        lock();
        for (int32_t i = 0; i + 4 <= n && s_from[AG_MIDI_FROM_VIRT] != NULL; i += 4) {
            ag_midi_src_event(&s_from[AG_MIDI_FROM_VIRT]->src, b[i], b[i + 1], b[i + 2]);
        }
        unlock();
        if (n < (int32_t)sizeof(b)) {
            return;
        }
    }
}

/* ---- the device ---------------------------------------------------------- */

static ag_err_t midi_open(ag_device_t *dev, uint32_t flags, void **session)
{
    (void)dev;
    (void)flags;
    ag_midi_queue_t *q = get(sizeof(*q));
    if (q == NULL) {
        return -AG_ENOMEM;
    }
    lock();
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] == NULL) {
            s_reader[i] = q;
            unlock();
            s_virt_gen = ag_dev_generation() - 1u; /* look at once */
            virt_open();
            *session = q;
            return AG_OK;
        }
    }
    unlock();
    ag_port_free(q);
    return -AG_EBUSY;
}

static ag_err_t midi_close(ag_device_t *dev, void *session)
{
    (void)dev;
    bool last = true;
    lock();
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] == session) {
            s_reader[i] = NULL;
        }
        last = last && s_reader[i] == NULL;
    }
    unlock();
    ag_port_free(session);
    if (last) {
        virt_close();
    }
    return AG_OK;
}

static int32_t midi_read(ag_device_t *dev, void *session, void *buf, size_t len,
                         uint64_t off)
{
    (void)dev;
    (void)off;
    if (buf == NULL) {
        return -AG_EINVAL;
    }
    virt_pump();
    lock();
    const uint32_t n = ag_midi_queue_get(session, buf, (uint32_t)len);
    unlock();
    return (int32_t)n;
}

/* Raw bytes back the way MIDIVIRT's reader could send them (the latency probe
 * of tools/midikbd.py).  A real keyboard is not written to. */
static int32_t midi_write(ag_device_t *dev, void *session, const void *buf,
                          size_t len, uint64_t off)
{
    (void)dev;
    (void)session;
    (void)off;
    return s_virt != NULL ? ag_dev_write(s_virt, buf, len, 0) : -AG_ENOTSUP;
}

static ag_err_t midi_ioctl(ag_device_t *dev, void *session, uint32_t cmd,
                           void *arg, size_t len)
{
    (void)dev;
    (void)arg;
    (void)len;
    if (cmd != AG_IOC_FLUSH && cmd != AG_IOC_RESET) {
        return -AG_ENOTSUP;
    }
    lock();
    ((ag_midi_queue_t *)session)->n = 0;
    unlock();
    return AG_OK;
}

static const ag_dev_ops_t k_ops = {
    .open_session = midi_open,
    .close_session = midi_close,
    .read_session = midi_read,
    .write_session = midi_write,
    .ioctl_session = midi_ioctl,
};

ag_err_t ag_midi_init(void)
{
    s_lock = ag_port_mutex_new();
    if (s_lock == NULL) {
        return -AG_ENOMEM;
    }
#if AG_PORT_HAS_USB_HID
    ag_port_usbmidi_on_event(usb_event);
#endif
#if AG_PORT_HAS_BLE_CENTRAL
    ag_port_blemidi_on_event(ble_event);
#endif
    const ag_dev_desc_t desc = {
        .name = "midi",
        .driver = "builtin",
        .cls = AG_DEV_INPUT,
        .ops = &k_ops,
    };
    return ag_dev_register(&desc, NULL);
}

void ag_midi_info(uint32_t source, ag_midi_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (source >= AG_MIDI_SOURCES) {
        return;
    }
    lock();
    const source_t *n = s_from[source];
    if (n != NULL) {
        out->present = true;
        memcpy(out->name, n->name, sizeof(out->name));
        out->events = n->src.events;
        out->bad = n->src.bad;
        out->held = ag_midi_src_held(&n->src);
    }
    unlock();
}

uint32_t ag_midi_readers(uint32_t *lost)
{
    uint32_t n = 0;
    *lost = 0;
    lock();
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] != NULL) {
            n++;
            *lost += s_reader[i]->lost;
        }
    }
    unlock();
    return n;
}

/* ---- the Bluetooth keyboard this board is meant to have ------------------ */

bool ag_midi_ble_configured(void)
{
#if AG_PORT_HAS_BLE_CENTRAL
    const char *a = ag_cfg_get(ag_sysconfig(), "midi.keyboard", NULL);
    return a != NULL && a[0] != '\0';
#else
    return false;
#endif
}

void ag_midi_ble_boot(void)
{
#if AG_PORT_HAS_BLE_CENTRAL
    uint8_t     addr[6];
    const char *a = ag_cfg_get(ag_sysconfig(), "midi.keyboard", "");
    if (!ag_mac_parse(a, addr)) {
        ag_log(AG_LOG_WARN, TAG, "[midi] keyboard is not an address: %s", a);
        return;
    }
    ag_port_blemidi_want(addr, (int)ag_cfg_get_int(ag_sysconfig(), "midi.type", 0),
                         ag_cfg_get(ag_sysconfig(), "midi.name", ""));
    ag_powerctl_bus_needed();
    const ag_err_t err = ag_port_bt_start();
    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, TAG, "the radio did not start (%d)", (int)err);
        return;
    }
    (void)ag_btinput_init();
    ag_log(AG_LOG_INFO, TAG, "looking for %s", a);
#endif
}

#endif /* CONFIG_ARGON_MIDI_IN */
