/*
 * ArgonOS - /dev/midi and /dev/midiout between programs (midiin.c, the shipped
 * file): who hears what, who does not hear himself, who has the keyboards, and
 * that nothing goes on sounding when a program dies or a cable is pulled.
 * And the mixer's gate (pcmmix_gate.h) for two programs that sound together.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#define CONFIG_ARGON_MIDI_IN 1

#include "../components/argon_kernel/src/dev/midiin.c"
#include "../components/argon_kernel/src/dev/pcmmix_gate.h"

#include <stdarg.h>
#include <stdlib.h>

#include "test.h"

int ag_test_failures;
int ag_test_checks;

/* ---- the kernel around it ------------------------------------------------ */

static int      s_blocks, s_locked;
static ag_pid_t s_me;
static ag_dev_ops_t s_ops[2];

void *ag_port_alloc(size_t n, unsigned caps) { (void)caps; s_blocks++; return malloc(n); }
void  ag_port_free(void *p) { if (p != NULL) { s_blocks--; } free(p); }
ag_port_mutex_t ag_port_mutex_new(void) { static int m; return (ag_port_mutex_t)(void *)&m; }
bool ag_port_mutex_take(ag_port_mutex_t m, uint32_t t) { (void)m; (void)t; AG_CHECK(s_locked == 0); s_locked++; return true; }
bool ag_port_mutex_give(ag_port_mutex_t m) { (void)m; s_locked--; return true; }
int64_t  ag_port_us(void) { return 5000000; }
void     ag_log(ag_log_level_t l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
uint32_t ag_dev_generation(void) { return 1; }
ag_device_t *ag_dev_find(const char *n) { (void)n; return NULL; }
ag_err_t ag_dev_open(ag_device_t *d, uint32_t f) { (void)d; (void)f; return -1; }
ag_err_t ag_dev_close(ag_device_t *d) { (void)d; return 0; }
int32_t  ag_dev_read(ag_device_t *d, void *b, size_t n, uint64_t o) { (void)d; (void)b; (void)n; (void)o; return -1; }
int32_t  ag_dev_write(ag_device_t *d, const void *b, size_t n, uint64_t o) { (void)d; (void)b; (void)n; (void)o; return -1; }
ag_err_t ag_dev_register(const ag_dev_desc_t *d, ag_device_t **o) { (void)o; s_ops[strcmp(d->name, "midiout") == 0] = *d->ops; return AG_OK; }
ag_pid_t ag_proc_self(void) { return s_me; }
ag_err_t ag_proc_info(uint32_t i, ag_procinfo_t *o)
{
    memset(o, 0, sizeof(*o));
    if (i > 2u) { return -AG_ENOENT; }
    AG_CHECK(s_locked == 0);
    o->pid = (ag_pid_t)(10u + i);
    snprintf(o->name, sizeof(o->name), "prog%u", (unsigned)i);
    return AG_OK;
}
const ag_cfg_t *ag_sysconfig(void) { return NULL; }
const char *ag_cfg_get(const ag_cfg_t *c, const char *k, const char *d) { (void)c; (void)k; return d; }
int32_t ag_cfg_get_int(const ag_cfg_t *c, const char *k, int32_t d) { (void)c; (void)k; return d; }
bool ag_mac_parse(const char *t, uint8_t a[6]) { (void)t; (void)a; return false; }
void ag_powerctl_bus_needed(void) {}
ag_err_t ag_port_bt_start(void) { return AG_OK; }
ag_err_t ag_btinput_init(void) { return AG_OK; }

/* ---- the port ------------------------------------------------------------- */

static ag_port_midi_fn      s_usb, s_ble;
static ag_port_midi_more_fn s_ask;
static uint8_t  s_wire[4096];
static uint32_t s_wired, s_room, s_usb_waits, s_ble_fails;
static bool     s_ble_open;
void ag_port_usbmidi_on_event(ag_port_midi_fn f) { s_usb = f; }
void ag_port_usbmidi_on_more(ag_port_midi_more_fn f) { s_ask = f; }
void ag_port_usbmidi_status(uint32_t u, ag_port_usbmidi_status_t *o) { memset(o, 0, sizeof(*o)); o->present = o->output = u == 0; }
void ag_port_usbmidi_send(uint32_t u)
{
    AG_CHECK(s_locked == 0);
    if (s_usb_waits) { return; } /* a transfer is in the air */
    for (uint32_t n; (n = s_ask(u, s_wire + s_wired, 64)) != 0u;) { s_wired += n; }
}
void ag_port_blemidi_on_event(ag_port_midi_fn f) { s_ble = f; }
void ag_port_blemidi_want(const uint8_t a[6], int t, const char *n) { (void)a; (void)t; (void)n; }
void ag_port_blemidi_status(ag_port_blemidi_status_t *o) { memset(o, 0, sizeof(*o)); o->state = s_ble_open ? AG_BLEMIDI_OPEN : AG_BLEMIDI_OFF; o->output = s_ble_open; }
uint32_t ag_port_blemidi_room(void) { return s_room; }
static ag_midi_src_t s_far; /* what stands at the end of the radio */
ag_err_t ag_port_blemidi_send(const uint8_t *d, uint32_t n)
{
    AG_CHECK(s_locked == 0 && n <= s_room);
    if (s_ble_fails) { s_ble_fails--; return -AG_EIO; }
    ag_midi_src_ble(&s_far, d, n);
    return AG_OK;
}

/* ---- programs ------------------------------------------------------------- */

static void *in_(ag_pid_t p) { void *s = NULL; s_me = p; AG_CHECK_INT(s_ops[0].open_session(NULL, 0, &s), 0); return s; }
static void *out_(ag_pid_t p) { void *s = NULL; s_me = p; AG_CHECK_INT(s_ops[1].open_session(NULL, 0, &s), 0); return s; }
static void shut(int k, void *s) { s_me = 0; AG_CHECK_INT(s_ops[k].close_session(NULL, s), 0); } /* by whoever buries it */
static int ctl(int k, void *s, uint32_t cmd, uint32_t v) { return s_ops[k].ioctl_session(NULL, s, cmd, &v, sizeof(v)); }
static int play(void *s, uint8_t a, uint8_t b, uint8_t c) { const uint8_t e[4] = { a, b, c, 0 }; return s_ops[1].write_session(NULL, s, e, 4, 0); }
static char s_text[2048];
static const char *hear(void *s)
{
    uint8_t b[512];
    s_text[0] = '\0';
    for (int32_t n; (n = s_ops[0].read_session(NULL, s, b, sizeof(b), 0)) > 0;) {
        for (int32_t i = 0; i < n; i += 4) { snprintf(s_text + strlen(s_text), sizeof(s_text) - strlen(s_text), "%02X.%d.%d ", b[i], b[i + 1], b[i + 2]); }
    }
    return s_text;
}
static void key(uint8_t a, uint8_t b, uint8_t c) { const uint8_t e[4] = { (uint8_t)(a >> 4), a, b, c }; s_usb(0, AG_MIDI_DATA, e, 4); }

static void programs(void)
{
    void *morph = in_(11), *seq_in = in_(10), *seq = out_(10), *other = in_(12);
    /* everybody but himself */
    AG_CHECK_INT(play(seq, 0x90, 60, 100), 4);
    AG_CHECK_STR(hear(morph), "90.60.100 ");
    AG_CHECK_STR(hear(other), "90.60.100 ");
    AG_CHECK_STR(hear(seq_in), "");
    /* one of them; the other lets go of what it was given */
    ag_midiout_to_t to[8];
    AG_CHECK_INT(s_ops[1].ioctl_session(NULL, seq, AG_IOC_MIDIOUT_LIST, to, sizeof(to)), 2);
    AG_CHECK(to[0].id == 11 && strcmp(to[0].name, "prog1") == 0 && to[1].id == 12);
    AG_CHECK_INT(s_ops[1].ioctl_session(NULL, seq, AG_IOC_MIDIOUT_LIST, to, sizeof(to[0])), 1);
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, 11), 0);
    AG_CHECK_STR(hear(other), "80.60.0 "); AG_CHECK_STR(hear(morph), "80.60.0 ");
    AG_CHECK_INT(play(seq, 0x91, 61, 90), 4); AG_CHECK_INT(play(seq, 0xB1, 64, 127), 4); AG_CHECK_INT(play(seq, 0xC1, 5, 0), 4);
    AG_CHECK_STR(hear(other), ""); AG_CHECK_STR(hear(morph), "91.61.90 B1.64.127 C1.5.0 ");
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, 99), -AG_ENODEV);
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, 10), -AG_ENODEV); /* himself */
    AG_CHECK_STR(hear(morph), "");
    /* the clock, for those who asked */
    AG_CHECK_INT(play(seq, 0xF8, 0, 0), 4); AG_CHECK_STR(hear(morph), "");
    AG_CHECK_INT(ctl(0, morph, AG_IOC_MIDI_CLOCK, 1), 0);
    AG_CHECK_INT(play(seq, 0xFA, 0, 0), 4); AG_CHECK_INT(play(seq, 0xF0, 1, 2), 4); AG_CHECK_INT(play(seq, 0xF8, 0, 0), 4);
    AG_CHECK_STR(hear(morph), "FA.0.0 F8.0.0 ");
    AG_CHECK_INT(s_ops[1].write_session(NULL, seq, "abc", 3, 0), -AG_EINVAL);
    /* the source dies in the middle of a chord */
    shut(1, seq);
    AG_CHECK_STR(hear(morph), "81.61.0 B1.64.0 ");
    /* the receiver goes, and another comes in its place */
    seq = out_(10);
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, 11), 0);
    AG_CHECK_INT(play(seq, 0x90, 40, 1), 4);
    shut(0, morph);
    AG_CHECK_INT(play(seq, 0x90, 41, 1), -AG_ENODEV);
    morph = in_(11);
    AG_CHECK_INT(play(seq, 0x90, 42, 1), 4);
    AG_CHECK_STR(hear(morph), "90.42.1 ");
    shut(1, seq); AG_CHECK_STR(hear(morph), "80.42.0 ");
    shut(0, morph); shut(0, seq_in); shut(0, other);
    AG_CHECK_INT(s_blocks, 0);
}

static void keyboards(void)
{
    s_usb(0, AG_MIDI_ATTACH, (const uint8_t *)"Piano", 5);
    void *morph = in_(11), *seq_in = in_(10), *seq = out_(10), *seq2 = out_(12);
    key(0x90, 60, 80);
    AG_CHECK_STR(hear(morph), "90.60.80 "); AG_CHECK_STR(hear(seq_in), "90.60.80 ");
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_KEYS, 1), 0);
    AG_CHECK_STR(hear(morph), "80.60.0 "); (void)hear(seq_in);
    AG_CHECK_INT(ctl(1, seq2, AG_IOC_MIDIOUT_KEYS, 1), -AG_EBUSY);
    key(0x80, 60, 0); key(0x90, 62, 80);
    AG_CHECK_STR(hear(morph), ""); AG_CHECK_STR(hear(seq_in), "80.60.0 90.62.80 ");
    ag_midi_inject(0x90, 1, 1); AG_CHECK_STR(hear(morph), ""); (void)hear(seq_in);
    AG_CHECK_INT(play(seq, 0x90, 62, 80), 4); AG_CHECK_STR(hear(morph), "90.62.80 "); /* passed on, once */
    shut(1, seq); /* it dies: everybody has the keyboard again, nothing hangs */
    AG_CHECK_STR(hear(morph), "80.62.0 "); AG_CHECK_STR(hear(seq_in), "80.62.0 ");
    key(0x80, 62, 0); key(0x90, 64, 9);
    AG_CHECK_STR(hear(morph), "80.62.0 90.64.9 ");
    s_usb(0, AG_MIDI_GONE, NULL, 0);
    shut(1, seq2); shut(0, morph); shut(0, seq_in);
    AG_CHECK_INT(s_blocks, 0);
}

static char s_away[4096];
static void away(void *c, uint8_t a, uint8_t b, uint8_t d) { (void)c; snprintf(s_away + strlen(s_away), sizeof(s_away) - strlen(s_away), "%02X.%d.%d ", a, b, d); }

static void instruments(void)
{
    s_usb(0, AG_MIDI_ATTACH, (const uint8_t *)"Synth", 5);
    void           *seq = out_(10);
    ag_midiout_to_t to[8];
    AG_CHECK_INT(s_ops[1].ioctl_session(NULL, seq, AG_IOC_MIDIOUT_LIST, to, sizeof(to)), 1);
    AG_CHECK(to[0].id == (AG_MIDIOUT_OUTSIDE | AG_MIDI_FROM_USB0) && strcmp(to[0].name, "Synth") == 0);
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, AG_MIDIOUT_OUTSIDE | AG_MIDI_FROM_BLE), -AG_ENODEV);
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, to[0].id), 0);
    AG_CHECK_INT(play(seq, 0x92, 60, 100), 4); AG_CHECK_INT(play(seq, 0xF8, 0, 0), 4); AG_CHECK_INT(play(seq, 0xC2, 7, 0), 4);
    static const uint8_t want[12] = { 9, 0x92, 60, 100, 0xF, 0xF8, 0, 0, 0xC, 0xC2, 7, 0 };
    AG_CHECK(s_wired == 12u && memcmp(s_wire, want, 12) == 0);
    /* a slow one: what does not fit is not left hanging */
    s_wired = 0; s_usb_waits = 1;
    for (int i = 0; i < 300; i++) { (void)play(seq, 0x92, (uint8_t)(i % 128), 1); }
    s_usb_waits = 0;
    s_away[0] = '\0';
    ag_midi_src_init(&s_far, away, NULL);
    (void)play(seq, 0xB2, 7, 1);
    ag_midi_src_usb(&s_far, s_wire, s_wired);
    AG_CHECK(strncmp(s_away, "B2.64.0 B2.123.0 ", 17) == 0 && strstr(s_away, "B2.7.1 ") != NULL && s_far.bad == 0u);
    s_wired = 0;
    (void)s_ask(0, NULL, 0); ag_port_usbmidi_send(0); /* a transfer that failed */
    AG_CHECK(s_wired == 8u && s_wire[2] == 64 && s_wire[6] == 123);
    /* it is pulled out, and put back: another cord, the same place */
    (void)play(seq, 0x92, 50, 1);
    s_usb(0, AG_MIDI_GONE, NULL, 0);
    AG_CHECK_INT(play(seq, 0x92, 51, 1), -AG_ENODEV);
    s_usb(0, AG_MIDI_ATTACH, (const uint8_t *)"Synth", 5);
    s_wired = 0;
    AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, to[0].id), 0);
    AG_CHECK_INT(play(seq, 0x92, 52, 1), 4);
    shut(1, seq);
    AG_CHECK(s_wired == 8u && s_wire[4] == 8 && s_wire[5] == 0x82 && s_wire[6] == 52);
    s_usb(0, AG_MIDI_GONE, NULL, 0);
    AG_CHECK_INT(s_blocks, 0);

    /* Bluetooth, packets of the smallest link and of a wide one */
    for (s_room = 20; s_room <= 244u; s_room += 224u) {
        s_ble_open = true;
        s_ble(0, AG_MIDI_ATTACH, (const uint8_t *)"Air", 3);
        seq = out_(10);
        AG_CHECK_INT(ctl(1, seq, AG_IOC_MIDIOUT_TO, AG_MIDIOUT_OUTSIDE | AG_MIDI_FROM_BLE), 0);
        s_away[0] = '\0';
        ag_midi_src_init(&s_far, away, NULL);
        uint8_t e[40];
        char    all[600] = "";
        for (int i = 0; i < 10; i++) { const uint8_t v[4] = { i % 3 == 2 ? 0xC0 : 0x90, (uint8_t)(30 + i), i % 3 == 2 ? 0 : (uint8_t)(1 + i), 0 }; memcpy(e + 4 * i, v, 4); snprintf(all + strlen(all), 40, "%02X.%d.%d ", v[0], v[1], v[2]); }
        AG_CHECK_INT(s_ops[1].write_session(NULL, seq, e, sizeof(e), 0), 40);
        AG_CHECK_STR(s_away, all); AG_CHECK_INT(s_far.bad, 0);
        (void)play(seq, 0xF8, 0, 0); (void)play(seq, 0x90, 1, 1);
        AG_CHECK(strstr(s_away, "90.1.1 ") != NULL && s_far.bad == 0u);
        s_away[0] = '\0'; s_ble_fails = 1;
        (void)play(seq, 0x80, 1, 0); (void)play(seq, 0x90, 2, 2);
        AG_CHECK_STR(s_away, "B0.64.0 B0.123.0 90.2.2 ");
        shut(1, seq);
        s_ble(0, AG_MIDI_GONE, NULL, 0);
        s_ble_open = false;
    }
    AG_CHECK_INT(s_blocks, 0);
}

/* ---- the mixer's gate ------------------------------------------------------ */

/* Two or three programs that write by a clock of their own, a sink that takes a
 * period every 5.8 ms and holds 4: how many periods came out one-sided, and how
 * often the sink ran dry. */
static void mixer(void)
{
    static const struct { int n, piece[3], stop; } k[] = {
        { 2, { 1, 1 }, 0 }, { 2, { 1, 2 }, 0 }, { 2, { 1, 4 }, 0 }, { 3, { 1, 1, 3 }, 0 }, { 2, { 1, 1 }, 1 },
    };
    const int64_t per = 5805;
    for (unsigned c = 0; c < sizeof(k) / sizeof(k[0]); c++) {
        uint32_t have[3] = { 0 }, seed = 7;
        int64_t  due[3] = { -4 * per, 1500 - 4 * per, 3100 - 4 * per } /* each keeps 23 ms in hand */, wrote[3] = { -1000000, -1000000, -1000000 }, sink = 0;
        int      out = 0, half = 0, late_half = 0, dry = 0;
        for (int64_t t = 0; t < 4000000; t += 100) {
            for (int i = 0; i < k[c].n; i++) {
                if (k[c].stop && i == 1 && t > 1000000) { continue; }
                /* a program is never on the dot */
                if (t < due[i] + (int64_t)(seed >> 16 & 1023u)) { continue; }
                seed = seed * 1103515245u + 12345u;
                due[i] += per * k[c].piece[i];
                have[i] += (uint32_t)k[c].piece[i];
                wrote[i] = t;
                for (;;) {
                    int64_t q[3];
                    for (int j = 0; j < k[c].n; j++) { q[j] = t - wrote[j]; }
                    if (ag_mix_gate(have, q, (uint32_t)k[c].n, per, sink - t) != AG_MIX_GO) { break; }
                    int with = 0;
                    for (int j = 0; j < k[c].n; j++) { if (have[j]) { have[j]--; with++; } }
                    out++;
                    if (with < k[c].n) { half++; late_half += t > 500000; }
                    if (sink < t) { dry += out > 8; sink = t; }
                    sink += per;
                }
            }
        }
        AG_CHECK(out > 680 && out < 695); /* four seconds, not eight */
        if (!k[c].stop) { AG_CHECK_INT(late_half, 0); }
        AG_CHECK(dry <= (k[c].stop ? 1 : k[c].piece[1] + 1));
        if (late_half > 0 && !k[c].stop) { printf("  mixer %u: %d out, %d half, %d dry\n", c, out, half, dry); }
    }
}

int main(void)
{
    AG_CHECK_INT(ag_midi_init(), 0);
    programs();
    keyboards();
    instruments();
    mixer();
    printf("midiout: %d checks, %d failed\n", ag_test_checks, ag_test_failures);
    return ag_test_failures != 0;
}
