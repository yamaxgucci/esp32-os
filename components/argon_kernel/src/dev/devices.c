/*
 * ArgonOS - the devices the system itself provides.
 *
 * Three of them, and they are the three DOS had for the same reasons: a sink
 * that swallows output, a source that produces nothing but zeros, and the
 * console as a file so that `copy d:\con t:\notes.txt` needs no new code.
 * Everything else comes from a driver - built into the image, like the card
 * reader in storage.c, or loaded later as a .SYS module.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dev/devices.h"

#include <string.h>

#include <argon/codepage.h>
#include <argon/console.h>
#include <argon/devfs.h>
#include <argon/device.h>
#include <argon/audio.h>
#include <argon/camera.h>
#include <argon/display.h>
#include <argon/input.h>
#include <argon/keys.h>
#include <argon/log.h>
#include <argon/power.h>
#include <argon/netmsg.h>
#include <argon/net.h>
#include <argon/vfs.h>

#include <stdio.h>

#include <argon/btinput.h>
#include <argon/midi.h>
#include <argon/usbinput.h>
#include <argon/usbhid.h>
#include <argon/port/bt.h>
#include <argon/port/fault.h>
#include <argon/port/mem.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/port/usb.h>
#include <argon/port/usbdev.h>
#include <argon/port/net.h>
#include <argon/port/wifi.h>

#include "core/sysconfig.h"
#include "dev/io.h"
#include "fs/storage.h"

static ag_port_mutex_t s_dev_mutex;

/*
 * A second lock, held only across a display blit that blocks - a picture going
 * out over a wire, hundreds of milliseconds at a time.
 *
 * The registry lock cannot be held across that, because it is the one lock
 * every device shares: audio writes take it, the console takes it, and a blit
 * that holds it for a third of a second stops the sound and the log for a
 * third of a second - a whole second core wedged against the first when the
 * blit runs on its own thread.  So the blit lets the registry lock go before
 * it writes (display.c) and takes this one instead.
 *
 * It still has to answer the pin layer's one question - "is this the system
 * writing, or whoever called in?" - because the io claim on the UART pins is
 * held by the system and a write that looks like it came from the application
 * is refused, which once put a whole frame into a single character cell.  So
 * ag_dev_in_driver reports true for the holder of either lock.  Recursive, and
 * separate, so two of the wire's own writes serialise here without ever
 * touching the traffic on the registry lock.
 */
static ag_port_mutex_t s_blit_mutex;

void ag_dev_blit_hold(void)
{
    if (s_blit_mutex != NULL) {
        ag_port_mutex_take_recursive(s_blit_mutex, AG_PORT_FOREVER);
    }
}

void ag_dev_blit_release(void)
{
    if (s_blit_mutex != NULL) {
        ag_port_mutex_give_recursive(s_blit_mutex);
    }
}

/*
 * And one lock per device, held across a call into that device's driver in
 * place of the registry lock.
 *
 * The registry lock is one lock for the whole machine, and a driver call is not
 * always short: a converter plays sound in real time, so a write to it returns
 * when the hardware has room and not before - on this board, ten milliseconds
 * at a time, continuously.  Held across that, the registry lock stopped anybody
 * even *looking* at the registry, and a frame flush looks at it to find the
 * display drivers.  Measured: 18 microseconds of work, 161 milliseconds of
 * waiting, and two thirds of Fallout's frame.
 *
 * The same lock is what froze a board in this branch, from the other side: a
 * mixer reaching for a converter on the NEXT BOARD held it across a round trip
 * over the wire, and every task here that wanted any device - the console
 * included - waited behind it.  See docs/plans/cluster.md.
 *
 * A pool rather than one each, because they are made and given back as devices
 * come and go and a card being pulled should not lose a mutex.  A slot handed
 * back keeps its mutex for whoever takes the slot next; nothing is freed, and
 * there is a bound on how many can exist because there is a bound on devices.
 */
static ag_port_mutex_t s_io[AG_DEV_MAX];
static bool            s_io_taken[AG_DEV_MAX];

static void *dev_call_open(void *ctx)
{
    (void)ctx;
    for (int i = 0; i < AG_DEV_MAX; i++) {
        if (s_io_taken[i]) {
            continue;
        }
        if (s_io[i] == NULL) {
            s_io[i] = ag_port_mutex_new_recursive();
            if (s_io[i] == NULL) {
                return NULL; /* the registry lock is held instead */
            }
        }
        s_io_taken[i] = true;
        return s_io[i];
    }
    return NULL;
}

static void dev_call_close(void *ctx, void *iolock)
{
    (void)ctx;
    for (int i = 0; i < AG_DEV_MAX; i++) {
        if (s_io[i] == iolock) {
            s_io_taken[i] = false;
            return;
        }
    }
}

static void dev_call_hold(void *ctx, void *iolock)
{
    (void)ctx;
    ag_port_mutex_take_recursive((ag_port_mutex_t)iolock, AG_PORT_FOREVER);
}

static void dev_call_release(void *ctx, void *iolock)
{
    (void)ctx;
    ag_port_mutex_give_recursive((ag_port_mutex_t)iolock);
}

/*
 * Recursive, because a device operation is entitled to ask the registry about
 * itself, and because the shell reads the registry from inside a listing it is
 * already walking.
 */
/*
 * Who holds the registry, since when, and inside which driver call.
 *
 * Written by the holder, read by a timer that takes no lock (see
 * ag_dev_lockwatch): a torn read there costs a wrong number in a report, never
 * anything worse, and the alternative - a lock around the record - would put
 * the watch behind the thing it watches.  The depth is one counter and not one
 * per task because a recursive mutex has one holder: whoever else calls
 * dev_lock is asleep inside the take until that holder is gone.
 */
static volatile ag_port_task_t s_hold_task;
static volatile int64_t        s_hold_since;
static volatile uint32_t       s_hold_depth;
static const char *volatile    s_note_dev;
static const char *volatile    s_note_op;

static void dev_lock(void *ctx)
{
    (void)ctx;
    ag_port_mutex_take_recursive(s_dev_mutex, AG_PORT_FOREVER);
    if (s_hold_depth++ == 0u) {
        s_hold_task = ag_port_task_self();
        s_hold_since = ag_port_us();
    }
}

static void dev_unlock(void *ctx)
{
    (void)ctx;
    if (s_hold_depth != 0u && --s_hold_depth == 0u) {
        s_hold_task = NULL;
        s_hold_since = 0;
        s_note_dev = NULL;
        s_note_op = NULL;
    }
    ag_port_mutex_give_recursive(s_dev_mutex);
}

static ag_port_mutex_t s_count_mutex;

static void dev_count_lock(void *ctx)
{
    (void)ctx;
    (void)ag_port_mutex_take(s_count_mutex, AG_PORT_FOREVER);
}

static void dev_count_unlock(void *ctx)
{
    (void)ctx;
    (void)ag_port_mutex_give(s_count_mutex);
}

void ag_dev_note_call(const char *dev, const char *op)
{
    s_note_dev = dev;
    s_note_op = op;
}

void ag_dev_note_done(void)
{
    s_note_dev = NULL;
    s_note_op = NULL;
}

/*
 * Runs on the port's timer, holding nothing.  Two seconds is an order of
 * magnitude past the longest honest hold on this system (a whole-panel flush,
 * tens of milliseconds); anything longer is a driver that has stopped, and
 * this is the one voice left to say whose.
 */
#define AG_LOCKWATCH_AFTER_US 2000000ll

/*
 * AND EVERY DEVICE'S OWN LOCK.  A read or a write holds that one and lets the
 * registry go, so a driver that stops inside a write was invisible to the
 * watch above: a Zero that answered nothing at all, and not a word from here
 * (26 Sep 2026).  Seen held by the same task three watches running - three
 * seconds - it is said, once per spell.
 */
static const void *console_holder(void)
{
    return ag_console_lock_holder(); /* argon/console.h */
}

static void io_lockwatch(void)
{
    static ag_port_task_t last[AG_DEV_MAX];
    static uint8_t        runs[AG_DEV_MAX];
    for (int i = 0; i < AG_DEV_MAX; i++) {
        const ag_port_task_t who =
            (s_io[i] != NULL) ? ag_port_mutex_holder(s_io[i]) : NULL;
        if (who == NULL || who != last[i]) {
            last[i] = who;
            runs[i] = 0;
            continue;
        }
        if (runs[i] < 255u) {
            runs[i]++;
        }
        if (runs[i] == 3u || runs[i] == 30u) {
            ag_port_raw_print("\n[lockwatch] a device's own lock (slot %d) held "
                              "%u s by '%s'\n",
                              i, (unsigned)runs[i], ag_port_task_name(who));
        }
    }
    /* and the two every task ends up waiting on when one of them stops */
    const void *(*const other[2])(void) = {console_holder,
                                           ag_log_lock_holder};
    static const char *const other_name[2] = {"console", "journal"};
    static const void       *other_last[2];
    static uint8_t           other_runs[2];
    for (int k = 0; k < 2; k++) {
        const void *who = other[k]();
        if (who == NULL || who != other_last[k]) {
            other_last[k] = who;
            other_runs[k] = 0;
            continue;
        }
        if (other_runs[k] < 255u) {
            other_runs[k]++;
        }
        if (other_runs[k] == 3u || other_runs[k] == 30u) {
            ag_port_raw_print("\n[lockwatch] the %s lock held %u s by '%s'\n",
                              other_name[k], (unsigned)other_runs[k],
                              ag_port_task_name((ag_port_task_t)(uintptr_t)who));
        }
    }
}

void ag_dev_lockwatch(void)
{
    static int64_t said_at;

    io_lockwatch();
    const ag_port_task_t who = s_hold_task;
    const int64_t        since = s_hold_since;
    if (who == NULL || since == 0) {
        said_at = 0;
        return;
    }
    const int64_t now = ag_port_us();
    if (now - since < AG_LOCKWATCH_AFTER_US) {
        return;
    }
    if (said_at != 0 && now - said_at < AG_LOCKWATCH_AFTER_US) {
        return;
    }
    said_at = now;

    const char *dev = s_note_dev;
    const char *op = s_note_op;
    ag_port_raw_print("\n[lockwatch] device registry held %u ms by '%s'%s%s%s%s\n",
                      (unsigned)((now - since) / 1000ll),
                      ag_port_task_name(who),
                      (dev != NULL) ? " inside " : "",
                      (dev != NULL) ? dev : "",
                      (op != NULL) ? "." : "",
                      (op != NULL) ? op : "");
}

/*
 * Is this task inside the registry - and therefore, in practice, inside a
 * driver?
 *
 * The registry is held across every call into a loadable module's class vtable,
 * and it is held for nothing else that lasts (see ag_dev_lock_hold in the
 * header).  So "this task holds it" is the same question as "the code running
 * here belongs to the system rather than to whoever called in", and that is the
 * question the pin claims need answered - see caller() in src/dev/io.c.
 *
 * Ownership of a recursive mutex is per task, so no state has to be invented
 * for this and nothing has to be reset on a fault.
 */
bool ag_dev_in_driver(void)
{
    return ag_dev_task_in_driver(ag_port_task_self());
}

/* The same question about another task: may it be deleted where it stands? */
bool ag_dev_task_in_driver(const void *self)
{
    if (s_dev_mutex != NULL && ag_port_mutex_holder(s_dev_mutex) == self) {
        return true;
    }
    if (s_blit_mutex != NULL && ag_port_mutex_holder(s_blit_mutex) == self) {
        return true;
    }
    /*
     * And the device's own lock, which is what a read or a write holds now that
     * the registry lock is let go for the length of the call.  Leaving this out
     * would answer "the application is writing" for every driver in the system,
     * and a write that looks like the application's is refused by the pin
     * claims - which once put a whole frame into a single character cell.
     */
    for (int i = 0; i < AG_DEV_MAX; i++) {
        if (s_io[i] != NULL && ag_port_mutex_holder(s_io[i]) == self) {
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------------- */
/* null - everything written to it is gone, and there is nothing to read   */
/* ---------------------------------------------------------------------- */

static int32_t null_read(ag_device_t *dev, void *buf, size_t len, uint64_t off)
{
    (void)dev;
    (void)buf;
    (void)len;
    (void)off;
    return 0; /* end of file, immediately and always */
}

static int32_t null_write(ag_device_t *dev, const void *buf, size_t len,
                          uint64_t off)
{
    (void)dev;
    (void)buf;
    (void)off;
    return (int32_t)len; /* accepted, and forgotten */
}

static const ag_dev_ops_t k_null_ops = {
    .read = null_read,
    .write = null_write,
};

/* ---------------------------------------------------------------------- */
/* zero - an endless supply of nothing, for wiping and for measuring       */
/* ---------------------------------------------------------------------- */

static int32_t zero_read(ag_device_t *dev, void *buf, size_t len, uint64_t off)
{
    (void)dev;
    (void)off;
    memset(buf, 0, len);
    return (int32_t)len;
}

static const ag_dev_ops_t k_zero_ops = {
    .read = zero_read,
    .write = null_write,
};

/* ---------------------------------------------------------------------- */
/* con - the console, as a file                                            */
/* ---------------------------------------------------------------------- */

static int32_t con_write(ag_device_t *dev, const void *buf, size_t len,
                         uint64_t off)
{
    (void)dev;
    (void)off;
    ag_console_write((const char *)buf, len);
    return (int32_t)len;
}

/*
 * Reads a line, echoing it, and treats Ctrl+Z as the end of the input - which
 * is what DOS did and what anyone typing `copy d:\con t:\notes.txt` expects.
 * Returning 0 is the end of file the copy is waiting for.
 *
 * Events rather than characters, because Ctrl+Z is not a character: the input
 * layer reports control codes as the key that was pressed, with no character at
 * all, so a reader that only asks for characters can never see the one thing it
 * has to see.  That cost an evening of `copy` never ending.
 *
 * This blocks until the line is typed, and it blocks with the filesystem lock
 * held, so a background process reading a file waits for the operator.  Said
 * out loud in docs/05-status.md rather than hidden: the fix is for the VFS to
 * let go of its lock around a backend transfer, which is the same fix the
 * console renderer needs and is not this change.
 */
static int32_t con_read(ag_device_t *dev, void *buf, size_t len, uint64_t off)
{
    (void)dev;
    (void)off;

    char  *out = (char *)buf;
    size_t n = 0;

    while (n < len) {
        ag_event_t ev;
        if (!ag_console_read_event(&ev, UINT32_MAX)) {
            return (n > 0) ? (int32_t)n : -AG_EIO;
        }
        /* Being asked to stop ends the input, with whatever arrived so far. */
        if (ev.type == AG_EV_QUIT) {
            break;
        }
        if (ev.type != AG_EV_KEY_DOWN) {
            continue;
        }

        /* Ctrl+Z, the end of typed input since CP/M. */
        if ((ev.key.mods & AG_MOD_CTRL) && ev.key.keycode == AG_KEY_Z) {
            break;
        }
        if (ev.key.unicode == 0) {
            continue; /* a key with nothing to put in the file */
        }
        if (ev.key.unicode == '\r' || ev.key.unicode == '\n') {
            ag_console_puts("\r\n");
            out[n++] = '\n';
            break;
        }
        if (ev.key.unicode == 0x08) {
            if (n > 0) {
                n--;
                ag_console_puts("\b \b");
            }
            continue;
        }

        /* A byte in the active code page, for the same reason getch gives one:
         * what goes into a file is bytes, and the page says which. */
        const int32_t byte = ag_cp_from_unicode(ag_cp_active(),
                                                ev.key.unicode);
        if (byte < 0) {
            continue;
        }
        const char ch = (char)byte;
        out[n++] = ch;
        ag_console_write(&ch, 1);
    }
    return (int32_t)n;
}

static const ag_dev_ops_t k_con_ops = {
    .read = con_read,
    .write = con_write,
};

/* ---------------------------------------------------------------------- */

static void register_builtin(const char *name, ag_dev_class_t cls,
                             const ag_dev_ops_t *ops, uint32_t flags)
{
    const ag_dev_desc_t desc = {
        .name = name,
        .driver = "builtin",
        .cls = cls,
        .flags = flags,
        .ops = ops,
    };

    const ag_err_t err = ag_dev_register(&desc, NULL);
    if (err != AG_OK) {
        ag_log(AG_LOG_ERROR, "dev", "cannot register '%s': %d", name,
               (int)err);
    }
}

ag_err_t ag_devices_init(void)
{
    if (s_dev_mutex == NULL) {
        s_dev_mutex = ag_port_mutex_new_recursive();
        if (s_dev_mutex == NULL) {
            return -AG_ENOMEM;
        }
    }
    if (s_count_mutex == NULL) {
        s_count_mutex = ag_port_mutex_new();
        if (s_count_mutex == NULL) {
            return -AG_ENOMEM;
        }
    }
    if (s_blit_mutex == NULL) {
        s_blit_mutex = ag_port_mutex_new_recursive();
        if (s_blit_mutex == NULL) {
            return -AG_ENOMEM;
        }
    }

    const ag_dev_lock_t lock = {
        .lock = dev_lock,
        .unlock = dev_unlock,
        .call_open = dev_call_open,
        .call_close = dev_call_close,
        .call_hold = dev_call_hold,
        .call_release = dev_call_release,
        .count_lock = dev_count_lock,
        .count_unlock = dev_count_unlock,
        .ctx = NULL,
    };
    ag_err_t err = ag_dev_init(&lock);
    if (err != AG_OK) {
        return err;
    }

    /* The watch on that lock: see ag_dev_lockwatch.  Not fatal if the port
     * cannot give a timer; the board is then as it was. */
    (void)ag_port_lockwatch_start(ag_dev_lockwatch, 1000u);

    ag_devfs_reset();
    /* Volatile: a driver loading adds a device the VFS was not told about. */
    err = ag_vfs_mount("/dev", ag_devfs_ops(), NULL, AG_MOUNT_VOLATILE);
    if (err != AG_OK) {
        return err;
    }

    register_builtin("null", AG_DEV_CHAR, &k_null_ops, 0);
    register_builtin("zero", AG_DEV_CHAR, &k_zero_ops, 0);
    register_builtin("con", AG_DEV_CHAR, &k_con_ops, 0);

    /*
     * Pins and buses.  No bus is touched here - ag_io_init only writes down
     * which pins the system is already using, so that nothing can take them.
     * A bus comes up the first time somebody uses it.
     */
    err = ag_io_init();
    if (err != AG_OK) {
        return err;
    }
    ag_io_register_devices();

    /* Whatever storage found while mounting: the flash partition, and later
     * the card, which registers itself when it is mounted. */
    ag_storage_register_devices();

    /* Soft RGB565 framebuffer (or later a panel driver).  BOARD.CFG sizes it. */
    err = ag_display_init();
    if (err != AG_OK) {
        return err;
    }

    /* PCM out: I2S when BOARD.CFG pins are set, else discard stub. */
    err = ag_audio_init();
    if (err != AG_OK) {
        return err;
    }

    /* /dev/cam0 when the image carries the camera (CAMERA_BUILTIN) and
     * BOARD.CFG wires one.  A no-op on every other build - there the sensor
     * .SYS registers its own /dev/cam0 - so this call is unconditional. */
    err = ag_camera_init();
    if (err != AG_OK) {
        return err;
    }

    /* Pad layer and /dev/joy0.  HostFS PADPUSH is one source into it. */
    err = ag_input_init();
    if (err != AG_OK) {
        return err;
    }

#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN
    /* Before the radio and the USB host, so that no keyboard comes unnoticed. */
    err = ag_midi_init();
    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, "midi", "no /dev/midi (%d)", (int)err);
    }
#endif

#if !CONFIG_ARGON_HEAP_TWOEND
    /* Here, where they always were - see ag_devices_start_radios. */
    (void)ag_devices_start_radios();
#endif

#if AG_PORT_HAS_USB_HID
    /*
     * The wired keyboard.  Unlike the radio, there is nothing to name and no
     * pairing: USB announces a device when it is plugged in, so the host is
     * simply brought up and left waiting.  Started at boot when the image has
     * it compiled in - a keyboard is basic input, and a board that built the
     * host in wants it usable at the prompt without a command first.  Opt-out
     * with [usb] host = 0 in SYSTEM.CFG for a board that would rather not spend
     * the two tasks until asked (`usb on`).
     */
    if (ag_cfg_get_int(ag_sysconfig(), "usb.host", 1) != 0) {
        (void)ag_pcmusb_init();
        const ag_err_t uerr = ag_port_usb_start();
        if (uerr != AG_OK) {
            ag_log(AG_LOG_WARN, "usb", "host did not start (%d)", (int)uerr);
        } else {
            (void)ag_usbinput_init();
            ag_log(AG_LOG_INFO, "usb", "host up, waiting for a keyboard");
        }
    }
#endif

#if AG_PORT_HAS_USB_DEVICE
    /*
     * The other direction: this board as a keyboard and a mouse for the machine
     * its OTG port is plugged into.  /dev/usbhid0 is registered whether or not
     * the gadget runs - an application that opens it on a board with the cable
     * out gets -AG_ENODEV from the write, which is a better answer than a
     * missing device, because the cable is the thing that changes.
     *
     * The gadget itself is attached at boot for the same reason the host is
     * started at boot: enumeration takes a moment and a driver install on the
     * far machine takes longer, and both are better spent before somebody is
     * waiting to type.  Opt out with [usb] device = 0 in SYSTEM.CFG.
     */
    (void)ag_usbhid_init();
#if AG_PORT_HAS_USB_CDC
    /*
     * The serial pipe on the same cable, for the program on the far machine
     * that sends its screen back.  Registered unconditionally beside the
     * keyboard: nothing has to be running over there for the device to exist,
     * and a read simply says -AG_ENODEV until something does.
     */
    (void)ag_usbcdc_init();
#endif
    if (ag_cfg_get_int(ag_sysconfig(), "usb.device", 1) != 0) {
        const ag_err_t derr = ag_port_usbdev_start();
        if (derr != AG_OK) {
            ag_log(AG_LOG_WARN, "usbhid", "gadget did not start (%d)",
                   (int)derr);
        } else {
            ag_log(AG_LOG_INFO, "usbhid",
                   "attached as a keyboard and mouse");
        }
    }
#endif

    ag_log(AG_LOG_INFO, "dev", "%u devices", (unsigned)ag_dev_count());
    return AG_OK;
}

#if AG_PORT_HAS_BT
/*
 * The keyboard `[bt] keyboard` names, opened on a task of its own.  Opening
 * waits for the connection - thirty seconds when the keyboard is switched off
 * or out of range - and until 27 Dec 2026 every such boot sat them out.
 */
static uint8_t s_bt_addr[6];
static int     s_bt_type;

static void bt_open_task(void *arg)
{
    (void)arg;
    const ag_err_t err = ag_port_bt_open(s_bt_addr, s_bt_type);
    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, "bt", "the keyboard did not answer (%d)", (int)err);
    }
    ag_port_task_delete(NULL);
}

static void bt_open_later(const uint8_t addr[6], int type)
{
    memcpy(s_bt_addr, addr, sizeof(s_bt_addr));
    s_bt_type = type;
    if (!ag_port_task_create(bt_open_task, "bt_open", 6144, NULL, 5,
                             AG_PORT_ANY_CORE, 0, NULL)) {
        ag_log(AG_LOG_WARN, "bt", "no memory to look for the keyboard");
    }
}
#endif

/*
 * The radios: Wi-Fi with its name on the network, and Bluetooth.  A boot
 * stage of their own, after the supervisor, and the reason is memory.  A
 * radio is the one thing here that comes and goes - `wifi off` gives back
 * some 70 KB - and everything started after it at boot stays for good:
 * started in the devices stage, the radio's blocks went first and the
 * card's, the drivers', the supervisor's and the shell's were laid down
 * around them, so switching it off left holes walled in by blocks that
 * never go (tools/heapwho.py, the CYD, 29 Oct 2026).  Started last, what
 * it takes is one stretch, and it comes back as one: after `wifi off` the
 * largest free piece there went from 80 KB to 93.
 *
 * Only with the two-ended heap (CONFIG_ARGON_HEAP_TWOEND), which is what
 * makes the order pay - on its own, moving the radio only shuffled the
 * holes - and which only the CYD has been measured with.  Everywhere else
 * the radios still start in the devices stage, before the drivers in
 * SYSTEM.CFG load: a driver that expects a radio already up (PHONE.SYS on
 * BLE) has not been tried the other way round.
 */
ag_err_t ag_devices_start_radios(void)
{
    ag_err_t err = AG_OK;

    /*
     * Networking is optional and non-fatal: OpenEth only exists under QEMU.
     * api->net is still present when the build enables it; ready() stays
     * false until DHCP succeeds.
     */
    /*
     * A radio is started because something asked for it, not because the chip
     * has one.
     *
     * On a part with this much memory that is the difference between a machine
     * that works and one that has 11 KB free: Wi-Fi costs about 70 KB while it
     * runs and Bluetooth about 110, and a board told to do neither should pay
     * for neither.  Both are in the image either way - code in flash is free -
     * and `wifi on` / `bt on` start them later at the same price.
     */
#if AG_PORT_HAS_WIFI
    const char *ssid = ag_cfg_get(ag_sysconfig(), "wifi.ssid", NULL);
    const bool  want_sta = (ssid != NULL && ssid[0] != '\0');
#if AG_PORT_WIFI_HAS_AP
    /* A board can be told to offer a network without joining one, so the point
     * is reason enough to start the radio even when no [wifi] is configured. */
    const char *ap_ssid = ag_cfg_get(ag_sysconfig(), "ap.ssid", NULL);
    const bool  want_ap = (ap_ssid != NULL && ap_ssid[0] != '\0');
#else
    const bool want_ap = false;
#endif
    const bool  want_net = want_sta || want_ap;
#else
    const bool want_net = true; /* a cable has nothing to configure */
#endif

#if CONFIG_ARGON_HEAP_TWOEND
    /*
     * The radios come and go - `wifi off` gives back what they take now - so
     * their part of the boot is not placed with the boot's long-lived blocks.
     * Turned back on below, after Bluetooth.
     */
    ag_port_mem_keep(false);
#endif
#if AG_PORT_WIFI_HAS_AP /* where the power is kept, and ap_tune exists */
    /*
     * The transmitter's power before the radio first speaks, not only when a
     * point goes up.  `wifi power` keeps it in [ap] txpower, and only the
     * point's branch below read it back - so a board told to join a network
     * at boot joined it at the driver's full 19.5 dBm.  On the S3-Zero behind
     * a USB hub that is a brownout at the first association and a reboot
     * loop with no console (21 Nov 2026); the board that asked for 11 dBm had
     * asked for exactly this not to happen.  The station start applies it.
     */
    ag_port_wifi_ap_tune(ag_cfg_get_int(ag_sysconfig(), "ap.beacon_ms", 0),
                         ag_cfg_get_int(ag_sysconfig(), "ap.txpower", 0));
#endif
    if (want_net) {
        err = ag_net_init();
        if (err != AG_OK && err != -AG_ENOSYS) {
            ag_log(AG_LOG_WARN, "dev", "net init failed (%d)", (int)err);
        }
        /*
         * A name on the network, so a phone opens http://argon.local:8765/
         * rather than the address DHCP gave the board.  `argon` unless [net]
         * hostname says otherwise; not fatal, and a build without mDNS just
         * does without the name.
         */
        if (err == AG_OK &&
            ag_cfg_get_bool(ag_sysconfig(), "net.mdns", true)) {
            /*
             * `[net] mdns = no` for a board too tight for it.  The mDNS
             * responder costs a task and its buffers - on a part with no PSRAM
             * that can be the kilobytes the supervisor stage then fails to get
             * (stage 'supervisor' failed with -12).  A board that cannot spare
             * them reaches the network by address instead of by name.
             */
            const char *host =
                ag_cfg_get(ag_sysconfig(), "net.hostname", "argon");
            /* not placed with what stays: it goes with the radio now
             * (ag_port_net_mdns_pause) */
            const ag_err_t merr = ag_port_net_mdns(host);
            if (merr == AG_OK) {
                ag_log(AG_LOG_INFO, "net", "mdns: %s.local", host);
            } else if (merr != -AG_ENOSYS) {
                ag_log(AG_LOG_WARN, "net", "mdns failed (%d)", (int)merr);
            }
        }
    }

#if AG_PORT_HAS_WIFI
    /*
     * The radio is on and joined to nothing; this is where it is told what to
     * join.  Configuration was read two stages ago, so a board that has been
     * told once comes up on its network without anyone attaching a console to
     * it - which is the whole point of a board with a radio.
     *
     * Not fatal, and not waited for: association takes seconds and DHCP takes
     * longer than boot does.  `wifi` says how it went.
     */
    if (want_sta && err == AG_OK) {
        const char *pass = ag_cfg_get(ag_sysconfig(), "wifi.pass", "");

        /*
         * An access point, when the configuration names one.  A board told to
         * use a particular box has to keep using it across a power cut, or the
         * telling was pointless: the radio's own choice is what was being
         * overridden.
         */
        uint8_t     bssid[6];
        const char *pinned = ag_cfg_get(ag_sysconfig(), "wifi.bssid", NULL);
        const bool  have_pin = (pinned != NULL) && ag_mac_parse(pinned, bssid);

        const ag_err_t werr =
            ag_port_wifi_connect(ssid, pass, have_pin ? bssid : NULL);
        if (werr == AG_OK) {
            ag_log(AG_LOG_INFO, "wifi", "joining %s%s", ssid,
                   have_pin ? " (pinned)" : "");
        } else {
            ag_log(AG_LOG_WARN, "wifi", "%s: %d", ssid, (int)werr);
        }
    }
#endif

#if AG_PORT_WIFI_HAS_AP
    /*
     * The point the board offers, when [ap] names one.  Same rule as the
     * network it joins: configured once, up at every boot with no console
     * attached - which is what a fixed-name point is for.
     */
    if (want_ap && err == AG_OK) {
        const char *ap_pass = ag_cfg_get(ag_sysconfig(), "ap.pass", "");
        const char *ap_ch = ag_cfg_get(ag_sysconfig(), "ap.channel", "0");
        const char *ap_hid = ag_cfg_get(ag_sysconfig(), "ap.hidden", "0");

        unsigned channel = 0;
        for (const char *p = ap_ch; p != NULL && *p >= '0' && *p <= '9'; p++) {
            channel = channel * 10u + (unsigned)(*p - '0');
        }
        const bool hidden = (ap_hid != NULL && ap_hid[0] == '1');

        /*
         * How loudly and how often, before it goes up.
         *
         * On a board whose audio input can hear the transmitter these are not
         * radio settings but audio ones; see ag_port_wifi_ap_tune.  Absent,
         * they are zero and the driver keeps its own defaults, so no board
         * that works today changes.
         */
        ag_port_wifi_ap_tune(ag_cfg_get_int(ag_sysconfig(), "ap.beacon_ms", 0),
                             ag_cfg_get_int(ag_sysconfig(), "ap.txpower", 0));

        const ag_err_t aerr = ag_port_wifi_ap_start(
            ap_ssid, ap_pass, (uint8_t)(channel > 13u ? 0u : channel), hidden);
        if (aerr == AG_OK) {
            ag_log(AG_LOG_INFO, "wifi", "access point %s", ap_ssid);
        } else {
            ag_log(AG_LOG_WARN, "wifi", "ap %s: %d", ap_ssid, (int)aerr);
        }
    }
#endif

#if AG_PORT_HAS_BT
    /*
     * The same rule, and the same reason: started because a keyboard was named,
     * not because the chip has a radio.  This is the only way a board with this
     * chip can have a keyboard at all - there is no USB on it - and it costs
     * about a third of a second of boot and a hundred kilobytes while it runs.
     */
    const char *kbd = ag_cfg_get(ag_sysconfig(), "bt.keyboard", NULL);
#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN
    const bool  midi_kbd = ag_midi_ble_configured();
#else
    const bool  midi_kbd = false;
#endif
    if (kbd != NULL && kbd[0] != '\0') {
        ag_powerctl_bus_needed();
        const ag_err_t bterr = ag_port_bt_start();
        if (bterr != AG_OK) {
            ag_log(AG_LOG_WARN, "bt", "radio did not start (%d)", (int)bterr);
        } else {
            (void)ag_btinput_init();

            unsigned b[6];
            if (sscanf(kbd, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3],
                       &b[4], &b[5]) == 6) {
                uint8_t addr[6];
                for (int i = 0; i < 6; i++) {
                    addr[i] = (uint8_t)b[i];
                }
                const int type =
                    (int)ag_cfg_get_int(ag_sysconfig(), "bt.type", 0);
                bt_open_later(addr, type);
                ag_log(AG_LOG_INFO, "bt", "looking for %s", kbd);
            } else {
                ag_log(AG_LOG_WARN, "bt", "bt.keyboard is not an address: %s",
                       kbd);
            }
        }
    } else if (ag_cfg_get_bool(ag_sysconfig(), "bt.on", false)) {
        /*
         * The radio with nothing named to attach: `[bt] on = yes` is `bt on`
         * at boot.  For a board that is reached over BLE rather than one that
         * reaches out - PHONE.SYS serves a phone on it, and a driver does not
         * raise the radio itself any more than it joins a Wi-Fi network.
         */
        ag_powerctl_bus_needed();
        const ag_err_t bterr = ag_port_bt_start();
        if (bterr != AG_OK) {
            ag_log(AG_LOG_WARN, "bt", "radio did not start (%d)", (int)bterr);
        } else {
            (void)ag_btinput_init();
            ag_log(AG_LOG_INFO, "bt", "radio on ([bt] on)");
        }
    } else if (ag_cfg_get_bool(ag_sysconfig(), "bt.release", false) &&
               !midi_kbd) {
        /*
         * A board that will not use Bluetooth can have the controller's memory
         * back - about sixty-four kilobytes it reserves whether or not anything
         * uses it.  On a part with no PSRAM (the CYD) that is the difference
         * between station Wi-Fi plus the phone server fitting and a driver
         * failing to load with -12.  Opt-in, because after this the radio cannot
         * be started until reset - a board that might want `bt on` leaves it out.
         */
        ag_port_bt_mem_release();
        ag_log(AG_LOG_INFO, "bt", "controller memory released ([bt] release)");
    }
#if defined(CONFIG_ARGON_MIDI_IN) && CONFIG_ARGON_MIDI_IN
    if (midi_kbd) {
        ag_midi_ble_boot();
    }
#endif
#endif
#if CONFIG_ARGON_HEAP_TWOEND
    ag_port_mem_keep(true);
#endif
    return AG_OK;
}
