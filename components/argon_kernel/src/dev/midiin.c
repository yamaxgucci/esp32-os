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
 * /dev/midiout is the way in for a program (argon/midiout.h): what it writes
 * goes to the readers here, or out to the instrument at the end of a USB cable
 * or of the Bluetooth link.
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
#include <argon/midiout.h>
#include <argon/netmsg.h>
#include <argon/port/mem.h>
#include <argon/port/midi.h>
#include <argon/port/sync.h>
#include <argon/port/time.h>
#include <argon/power.h>
#include <argon/proc.h>

#include "core/sysconfig.h"
#include "dev/midicore.h"

#define TAG     "midi"
#define READERS 6
#define CORDS   AG_MIDI_CORDS

typedef struct {
    ag_midi_src_t src;
    char          name[32];
    ag_midi_queue_t *out; /* on its way to it, once a program has asked for it */
} source_t;

typedef struct {
    ag_midi_queue_t q;
    ag_pid_t        pid;
    bool            clock;
} reader_t;

typedef struct {
    ag_midi_src_t src;
    ag_pid_t      pid;
    uint32_t      to;
} cord_t;

/* All of it under s_lock: the port's tasks write, a program's thread reads. */
static ag_port_mutex_t  s_lock;
static source_t        *s_from[AG_MIDI_SOURCES];
static reader_t        *s_reader[READERS];
static cord_t          *s_cord[CORDS];
static cord_t          *s_keys; /* whose program alone hears the keyboards */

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

/* What a keyboard plays. */
static void to_readers(void *ctx, uint8_t status, uint8_t d1, uint8_t d2)
{
    (void)ctx;
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] != NULL && (s_keys == NULL || s_reader[i]->pid == s_keys->pid)) {
            ag_midi_queue_put(&s_reader[i]->q, status, d1, d2);
        }
    }
}

/* ---- cords --------------------------------------------------------------- */

static source_t *outside(uint32_t to)
{
    const uint32_t who = to & ~AG_MIDIOUT_OUTSIDE;
    return (to & AG_MIDIOUT_OUTSIDE) && who < AG_MIDI_SOURCES ? s_from[who] : NULL;
}

static bool hears(const cord_t *c, const reader_t *r)
{
    return r != NULL && r->pid != c->pid && (c->to == AG_MIDIOUT_ALL || c->to == (uint32_t)r->pid);
}

static void from_cord(void *ctx, uint8_t status, uint8_t d1, uint8_t d2)
{
    const cord_t *c = ctx;
    if (c->to & AG_MIDIOUT_OUTSIDE) {
        source_t *n = outside(c->to);
        if (n != NULL && n->out != NULL) {
            ag_midi_queue_put(n->out, status, d1, d2);
        }
        return;
    }
    for (int i = 0; i < READERS; i++) {
        if (hears(c, s_reader[i]) && (status < 0xF0u || s_reader[i]->clock)) {
            ag_midi_queue_put(&s_reader[i]->q, status, d1, d2);
        }
    }
}

static bool has_out(uint32_t who)
{
#if AG_PORT_HAS_USB_HID
    if (who < AG_MIDI_FROM_USB0 + AG_USBMIDI_UNITS) {
        ag_port_usbmidi_status_t st;
        ag_port_usbmidi_status(who, &st);
        return st.present && st.output;
    }
#endif
#if AG_PORT_HAS_BLE_CENTRAL
    if (who == AG_MIDI_FROM_BLE) {
        ag_port_blemidi_status_t st;
        ag_port_blemidi_status(&st);
        return st.state == AG_BLEMIDI_OPEN && st.output;
    }
#endif
    (void)who;
    return false;
}

#if AG_PORT_HAS_USB_HID
/* The port has room for more: on its task, or inside send(). */
static uint32_t usb_more(uint32_t unit, uint8_t *data, uint32_t max)
{
    lock();
    const source_t *n = s_from[AG_MIDI_FROM_USB0 + unit];
    uint32_t        got = 0;
    if (n != NULL && n->out != NULL && data == NULL) {
        ag_midi_queue_lost(n->out);
    } else if (n != NULL && n->out != NULL) {
        got = ag_midi_queue_usb(n->out, data, max);
    }
    unlock();
    return got;
}
#endif

/* Without the lock: the port may call back. */
static void send(uint32_t to)
{
    const uint32_t who = to & ~AG_MIDIOUT_OUTSIDE;
    if (!(to & AG_MIDIOUT_OUTSIDE)) {
        return;
    }
#if AG_PORT_HAS_USB_HID
    if (who < AG_MIDI_FROM_USB0 + AG_USBMIDI_UNITS) {
        ag_port_usbmidi_send(who - AG_MIDI_FROM_USB0);
    }
#endif
#if AG_PORT_HAS_BLE_CENTRAL
    if (who == AG_MIDI_FROM_BLE) {
        for (;;) {
            uint8_t        b[64];
            const uint32_t room = ag_port_blemidi_room();
            lock();
            source_t      *n = s_from[who];
            const uint32_t got = room != 0u && n != NULL && n->out != NULL
                                     ? ag_midi_queue_ble(n->out, b, room < sizeof(b) ? room : sizeof(b),
                                                         (uint32_t)(ag_port_us() / 1000))
                                     : 0u;
            unlock();
            if (got == 0u) {
                break;
            }
            if (ag_port_blemidi_send(b, got) != AG_OK) {
                /* Lost, maybe with a note-off in it: the next one that gets
                 * through begins with "all off". */
                lock();
                n = s_from[who];
                if (n != NULL && n->out != NULL) {
                    ag_midi_queue_lost(n->out);
                }
                unlock();
                break;
            }
        }
    }
#endif
    (void)who;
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
    if (old != NULL) {
        ag_port_free(old->out);
    }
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
        for (int i = 0; i < CORDS; i++) { /* nobody left to let go */
            if (s_cord[i] != NULL && s_cord[i]->to == (AG_MIDIOUT_OUTSIDE | who)) {
                ag_midi_src_release(&s_cord[i]->src);
            }
        }
    }
    unlock();
    if (n != NULL) {
        ag_log(AG_LOG_INFO, TAG, "%s is gone after %u events, %u notes let go of",
               n->name[0] != '\0' ? n->name : "the keyboard",
               (unsigned)n->src.events, (unsigned)held);
        ag_port_free(n->out);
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
    reader_t *q = get(sizeof(*q));
    if (q == NULL) {
        return -AG_ENOMEM;
    }
    q->pid = ag_proc_self();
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
    const uint32_t n = ag_midi_queue_get(&((reader_t *)session)->q, buf, (uint32_t)len);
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
    if (cmd == AG_IOC_MIDI_CLOCK) {
        if (arg == NULL || len < sizeof(uint32_t)) {
            return -AG_EINVAL;
        }
        ((reader_t *)session)->clock = *(const uint32_t *)arg != 0u;
        return AG_OK;
    }
    if (cmd != AG_IOC_FLUSH && cmd != AG_IOC_RESET) {
        return -AG_ENOTSUP;
    }
    lock();
    ((reader_t *)session)->q.n = 0;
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

/* ---- /dev/midiout -------------------------------------------------------- */

static ag_err_t out_open(ag_device_t *dev, uint32_t flags, void **session)
{
    (void)dev;
    (void)flags;
    cord_t *c = get(sizeof(*c));
    if (c == NULL) {
        return -AG_ENOMEM;
    }
    ag_midi_src_init(&c->src, from_cord, c);
    c->pid = ag_proc_self();
    lock();
    int i = 0;
    while (i < CORDS && s_cord[i] != NULL) {
        i++;
    }
    if (i < CORDS) {
        s_cord[i] = c;
    }
    unlock();
    if (i == CORDS) {
        ag_port_free(c);
        return -AG_EBUSY;
    }
    *session = c;
    return AG_OK;
}

/* Whose the keyboards are.  Whatever they hold is let go of where it was heard
 * until now, for its note-off will be heard somewhere else.  Locked. */
static void keys_to(cord_t *c)
{
    if (s_keys == c) {
        return;
    }
    for (int i = 0; i < AG_MIDI_SOURCES; i++) {
        if (s_from[i] != NULL) {
            ag_midi_src_release(&s_from[i]->src);
        }
    }
    s_keys = c;
}

/* The kernel's own close too, when the program has died: this is what lets go
 * of its notes. */
static ag_err_t out_close(ag_device_t *dev, void *session)
{
    (void)dev;
    cord_t *c = session;
    lock();
    ag_midi_src_release(&c->src);
    if (s_keys == c) {
        keys_to(NULL);
    }
    for (int i = 0; i < CORDS; i++) {
        if (s_cord[i] == c) {
            s_cord[i] = NULL;
        }
    }
    unlock();
    send(c->to);
    ag_port_free(c);
    return AG_OK;
}

static bool there(const cord_t *c, uint32_t to)
{
    if (to == AG_MIDIOUT_ALL) {
        return true;
    }
    if (to & AG_MIDIOUT_OUTSIDE) {
        return outside(to) != NULL;
    }
    for (int i = 0; i < READERS; i++) {
        if (s_reader[i] != NULL && s_reader[i]->pid != c->pid && (uint32_t)s_reader[i]->pid == to) {
            return true;
        }
    }
    return false;
}

static int32_t out_write(ag_device_t *dev, void *session, const void *buf,
                         size_t len, uint64_t off)
{
    (void)dev;
    (void)off;
    cord_t        *c = session;
    const uint8_t *e = buf;
    if (buf == NULL || (len & 3u) != 0u) {
        return -AG_EINVAL;
    }
    lock();
    const bool ok = there(c, c->to);
    if (!ok) {
        ag_midi_src_release(&c->src); /* to nobody: only the memory of it */
    }
    for (size_t i = 0; ok && i < len; i += 4u, e += 4) {
        if (e[0] == 0xF8u || e[0] == 0xFAu || e[0] == 0xFBu || e[0] == 0xFCu) {
            from_cord(c, e[0], 0u, 0u);
        } else {
            ag_midi_src_event(&c->src, e[0], e[1], e[2]);
        }
    }
    unlock();
    if (!ok) {
        return -AG_ENODEV;
    }
    send(c->to);
    return (int32_t)len;
}

static uint32_t list(const cord_t *c, ag_midiout_to_t *o, uint32_t max)
{
    uint32_t n = 0;
    lock();
    for (int i = 0; i < READERS && n < max; i++) {
        bool twice = s_reader[i] == NULL || s_reader[i]->pid == c->pid;
        for (uint32_t k = 0; k < n && !twice; k++) {
            twice = o[k].id == (uint32_t)s_reader[i]->pid;
        }
        if (!twice) {
            memset(&o[n], 0, sizeof(o[n]));
            o[n++].id = (uint32_t)s_reader[i]->pid;
        }
    }
    unlock();
    for (uint32_t k = 0; k < n; k++) { /* the process table has a lock of its own */
        ag_procinfo_t p;
        for (uint32_t i = 0; ag_proc_info(i, &p) == AG_OK; i++) {
            if ((uint32_t)p.pid == o[k].id) {
                (void)snprintf(o[k].name, sizeof(o[k].name), "%.31s", p.name);
            }
        }
        if (o[k].name[0] == '\0') {
            memcpy(o[k].name, "shell", 6);
        }
    }
    for (uint32_t who = 0; who < AG_MIDI_SOURCES && n < max; who++) {
        if (!has_out(who)) {
            continue;
        }
        lock();
        if (s_from[who] != NULL) {
            o[n].id = AG_MIDIOUT_OUTSIDE | who;
            memcpy(o[n].name, s_from[who]->name, sizeof(o[n].name));
            n++;
        }
        unlock();
    }
    return n;
}

static ag_err_t point(cord_t *c, uint32_t to)
{
    ag_midi_queue_t *q = NULL;
    if (to & AG_MIDIOUT_OUTSIDE) {
        if (!has_out(to & ~AG_MIDIOUT_OUTSIDE)) {
            return -AG_ENODEV;
        }
        q = get(sizeof(*q));
        if (q == NULL) {
            return -AG_ENOMEM;
        }
    }
    const uint32_t was = c->to;
    lock();
    const bool ok = there(c, to);
    if (ok) {
        ag_midi_src_release(&c->src);
        c->to = to;
        source_t *n = outside(to);
        if (n != NULL && n->out == NULL) {
            n->out = q;
            q = NULL;
        }
    }
    unlock();
    ag_port_free(q);
    send(was);
    return ok ? AG_OK : -AG_ENODEV;
}

static ag_err_t out_ioctl(ag_device_t *dev, void *session, uint32_t cmd,
                          void *arg, size_t len)
{
    (void)dev;
    cord_t *c = session;
    if (cmd == AG_IOC_RESET || cmd == AG_IOC_FLUSH) {
        lock();
        ag_midi_src_release(&c->src);
        unlock();
        send(c->to);
        return AG_OK;
    }
    if (arg == NULL || len < sizeof(uint32_t)) {
        return -AG_EINVAL;
    }
    switch (cmd) {
    case AG_IOC_MIDIOUT_LIST:
        return (ag_err_t)list(c, arg, (uint32_t)(len / sizeof(ag_midiout_to_t)));
    case AG_IOC_MIDIOUT_TO:
        return point(c, *(const uint32_t *)arg);
    case AG_IOC_MIDIOUT_KEYS: {
        const bool on = *(const uint32_t *)arg != 0u;
        lock();
        const bool taken = s_keys != NULL && s_keys != c;
        if (!taken) {
            keys_to(on ? c : NULL);
        }
        unlock();
        return taken && on ? -AG_EBUSY : AG_OK;
    }
    default:
        return -AG_ENOTSUP;
    }
}

static const ag_dev_ops_t k_out_ops = {
    .open_session = out_open,
    .close_session = out_close,
    .write_session = out_write,
    .ioctl_session = out_ioctl,
};

bool ag_midi_cord(uint32_t i, ag_midi_cord_t *o)
{
    memset(o, 0, sizeof(*o));
    lock();
    const cord_t *c = i < CORDS ? s_cord[i] : NULL;
    if (c != NULL) {
        o->pid = c->pid;
        o->to = c->to;
        o->events = c->src.events;
        o->held = ag_midi_src_held(&c->src);
        o->keys = s_keys == c;
    }
    unlock();
    return c != NULL;
}

ag_err_t ag_midi_init(void)
{
    s_lock = ag_port_mutex_new();
    if (s_lock == NULL) {
        return -AG_ENOMEM;
    }
#if AG_PORT_HAS_USB_HID
    ag_port_usbmidi_on_event(usb_event);
    ag_port_usbmidi_on_more(usb_more);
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
    const ag_dev_desc_t out = {
        .name = "midiout",
        .driver = "builtin",
        .cls = AG_DEV_INPUT,
        .ops = &k_out_ops,
    };
    const ag_err_t err = ag_dev_register(&desc, NULL);
    return err != AG_OK ? err : ag_dev_register(&out, NULL);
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
            *lost += s_reader[i]->q.lost;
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
