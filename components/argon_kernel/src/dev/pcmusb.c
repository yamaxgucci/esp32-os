/*
 * ArgonOS - /dev/pcmusb: a USB sound card, while one is plugged in.
 *
 * The device exists exactly as long as the card does, so the mixer - which
 * looks for its output again every period - starts to play into it by itself
 * and goes back to what the board has when the plug is pulled.  Everything
 * about the card is below, in argon/port/usb.h.
 *
 * Like pcm0 it opens the hardware on the first write, not on open(): open() is
 * also how a program asks what the format is.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "argon/audio.h"

#include <string.h>

#include <argon/port/flash.h>
#include <argon/port/usb.h>

#include "argon/device.h"
#include "argon/log.h"

#include "core/sysconfig.h"

#if AG_PORT_HAS_USB_HID

#define TAG "pcmusb"

static ag_device_t    *s_dev;
static ag_audio_fmt_t  s_fmt = { .rate = 44100u, .channels = 2, .bits = 16 };
static bool            s_open;
static uint64_t        s_in, s_out;

/* While it plays the flash is left alone, as with pcm0 (ag_port_flash_guard). */
static void playing(bool on)
{
    if (s_open != on) {
        s_open = on;
        ag_port_flash_guard(on ? 1 : -1);
    }
}

static void hw_close(void)
{
    if (s_open) {
        playing(false);
        ag_port_usbaudio_close();
    }
}

static ag_err_t usb_open(ag_device_t *dev, uint32_t flags)
{
    (void)dev;
    (void)flags;
    s_in = s_out = 0;
    return AG_OK;
}

static ag_err_t usb_close(ag_device_t *dev)
{
    (void)dev;
    hw_close();
    return AG_OK;
}

static ag_err_t usb_ioctl(ag_device_t *dev, uint32_t cmd, void *arg, size_t len)
{
    (void)dev;
    if (cmd == AG_IOC_FLUSH) {
        return AG_OK;
    }
    if (cmd == AG_IOC_RESET) {
        hw_close();
        return AG_OK;
    }
    if (cmd == AG_IOC_AUDIO_GETFMT || cmd == AG_IOC_AUDIO_SETFMT) {
        ag_audio_fmt_t *f = (ag_audio_fmt_t *)arg;
        if (f == NULL || len < sizeof(*f)) {
            return -AG_EINVAL;
        }
        if (cmd == AG_IOC_AUDIO_GETFMT) {
            *f = s_fmt;
            return AG_OK;
        }
        if (f->bits != 16u || f->rate < 8000u || f->rate > 48000u || f->channels < 1u || f->channels > 2u) {
            return -AG_EINVAL;
        }
        if (f->rate != s_fmt.rate) {
            hw_close(); /* and up again on the next write */
        }
        s_fmt = *f;
        return AG_OK;
    }
    if (cmd == AG_IOC_AUDIO_GETSTATS) {
        ag_audio_stats_t *st = (ag_audio_stats_t *)arg;
        const uint32_t    fb = s_fmt.channels * 2u;
        if (st == NULL || len < sizeof(*st)) {
            return -AG_EINVAL;
        }
        memset(st, 0, sizeof(*st));
        st->bytes_in = s_in * fb;
        st->bytes_sent = s_out * fb;
        st->bytes_drop_overflow = (s_in - s_out) * fb;
        st->ring_cap = (uint32_t)ag_port_usbaudio_space() * fb;
        return AG_OK;
    }
    return -AG_ENOTSUP;
}

static int32_t usb_write(ag_device_t *dev, const void *buf, size_t len, uint64_t off)
{
    const size_t fb = s_fmt.channels * 2u, frames = len / fb;
    (void)dev;
    (void)off;
    if (buf == NULL || frames == 0u) {
        return -AG_EINVAL;
    }
    if (!s_open) {
        const ag_err_t err = ag_port_usbaudio_open(s_fmt.rate);
        if (err != AG_OK) {
            return err;
        }
        playing(true);
    }
    const int32_t n = ag_port_usbaudio_write((const int16_t *)buf, (int32_t)frames, s_fmt.channels);
    if (n < 0) {
        playing(false); /* pulled out, or the stream has stopped: try from the start */
        return n;
    }
    s_in += frames;
    s_out += (uint64_t)n;
    return (int32_t)((size_t)n * fb);
}

static const ag_dev_ops_t k_ops = {
    .open = usb_open,
    .close = usb_close,
    .write = usb_write,
    .ioctl = usb_ioctl,
};

static void on_change(bool present)
{
    if (!present) {
        if (s_dev != NULL) {
            (void)ag_dev_revoke(s_dev);
            s_dev = NULL;
        }
        playing(false);
        return;
    }
    const ag_dev_desc_t desc = {
        .name = "pcmusb",
        .driver = "usb",
        .cls = AG_DEV_AUDIO,
        .flags = AG_DEVF_EXCLUSIVE,
        .ops = &k_ops,
        .priv = NULL,
    };
    const ag_err_t err = ag_dev_register(&desc, &s_dev);
    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, TAG, "a sound card, and no place for it (%d)", (int)err);
    } else {
        ag_log(AG_LOG_INFO, TAG, "pcmusb ready");
    }
}

/* Before the host comes up, so that no card can arrive unnoticed. */
ag_err_t ag_pcmusb_init(void)
{
    ag_port_usbaudio_volume((int)ag_cfg_get_int(ag_sysconfig(), "usb.volume", -10));
    ag_port_usbaudio_on_change(on_change);
    return AG_OK;
}

#endif /* AG_PORT_HAS_USB_HID */
