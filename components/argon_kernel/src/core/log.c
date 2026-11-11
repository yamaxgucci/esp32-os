/*
 * ArgonOS - logging.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/log.h>

#include <stdio.h>
#include <string.h>

#include <argon/console.h>

#include <argon/port/log.h>
#include <argon/port/time.h>
#include <argon/port/mem.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>

/*
 * 4 KB is roughly two hundred lines: enough to hold a whole boot plus recent
 * history, which is what the journal is for.  It is charged against the
 * kernel's memory budget deliberately - see docs/00-architecture.md section 10.
 *
 * Taken at ag_log_init, in PSRAM where there is some: nothing reads it from an
 * interrupt, and a line is not stored before init anyway (s_ready).  It was
 * static internal RAM until the ESP32-S3's static window ran out (25 Sep 2026,
 * see s_procs in proc.c); on the S3 this is also 4 KB the internal heap gets
 * back, and on a board without PSRAM it is the same internal memory as before.
 */
#define AG_JOURNAL_BYTES 4096
/*
 * And 64 KB - about three thousand lines - when there is external memory to
 * put it in.
 *
 * 4 KB is two hundred lines, which a board that is being measured overwrites
 * in half a minute: on 14 Oct 2026 an app's own status line destroyed four
 * hundred lines of the record of what it was doing wrong, twice, before the
 * evidence could be read.  The small size was never a judgement about what a
 * journal needs - it was the price of internal SRAM on a board that had no
 * other memory.  Where there is PSRAM the journal is already in it, and this
 * costs that board nothing at all; where there is not, nothing changes.
 */
#define AG_JOURNAL_BIG_BYTES (64 * 1024)

static char        *s_storage;
static ag_journal_t s_journal;
static bool         s_echo = true;
static bool         s_ready;

/*
 * One line is several writes to the journal - the head, then the body, then the
 * newline - so without this a task preempted between them has its line spliced
 * into somebody else's.  That was possible on one core already; with an
 * application running on the other one it stops being theoretical.
 *
 * Recursive, because a line is written while it is being echoed to the console,
 * and anything on that path that logs would otherwise deadlock against itself.
 * Taken only when it exists: the first messages of the boot arrive before any
 * allocator has run, and losing those is not an option.
 */
static ag_port_mutex_t s_lock;


/* Who holds this lock now, for the lock watch (dev/devices.c). */
const void *ag_log_lock_holder(void)
{
    return (s_lock != NULL) ? (const void *)ag_port_mutex_holder(s_lock) : NULL;
}

static void log_lock(void)
{
    if (s_lock != NULL) {
        ag_port_mutex_take_recursive(s_lock, AG_PORT_FOREVER);
    }
}

static void log_unlock(void)
{
    if (s_lock != NULL) {
        ag_port_mutex_give_recursive(s_lock);
    }
}

const ag_journal_t *ag_log_journal(void) { return &s_journal; }

void ag_log_clear(void) { ag_journal_clear(&s_journal); }

void ag_log_set_echo(bool on) { s_echo = on; }
bool ag_log_echo(void) { return s_echo; }

/*
 * One incomplete line per live pid.  Four processes is the hard system limit,
 * so a fixed table is enough and needs no allocator.
 */
#define AG_APP_LOG_SLOTS 4
#define AG_APP_LOG_BODY  (AG_JOURNAL_LINE_MAX - 48)

typedef struct {
    ag_pid_t pid;
    size_t   len;
    char     body[AG_APP_LOG_BODY];
} ag_app_log_slot_t;

static ag_app_log_slot_t s_app_slots[AG_APP_LOG_SLOTS];

static ag_app_log_slot_t *app_slot_for(ag_pid_t pid)
{
    ag_app_log_slot_t *free_slot = NULL;
    for (int i = 0; i < AG_APP_LOG_SLOTS; i++) {
        if (s_app_slots[i].pid == pid) {
            return &s_app_slots[i];
        }
        if (s_app_slots[i].len == 0 && free_slot == NULL) {
            free_slot = &s_app_slots[i];
        }
    }
    if (free_slot != NULL) {
        free_slot->pid = pid;
        free_slot->len = 0;
        return free_slot;
    }
    /* Steal the first slot rather than drop the write silently. */
    s_app_slots[0].pid = pid;
    s_app_slots[0].len = 0;
    return &s_app_slots[0];
}

static void app_flush_line(ag_pid_t pid, const char *name, const char *body,
                           size_t body_len)
{
    char line[AG_JOURNAL_LINE_MAX];
    const char *tag = (name != NULL && name[0] != '\0') ? name : "app";
    const uint32_t ms = (uint32_t)(ag_port_us() / 1000);
    int n = snprintf(line, sizeof(line), "I (%u) app/%s:%u: ", (unsigned)ms,
                     tag, (unsigned)pid);
    if (n < 0) {
        n = 0;
    }
    size_t off = ((size_t)n < sizeof(line)) ? (size_t)n : sizeof(line) - 1;
    const size_t room = sizeof(line) - off - 1;
    const size_t take = (body_len < room) ? body_len : room;
    if (take > 0) {
        memcpy(line + off, body, take);
        off += take;
    }
    if (off + 1 < sizeof(line)) {
        line[off++] = '\n';
    }

    ag_journal_write(&s_journal, line, off);
    if (s_echo && ag_console_ready()) {
        ag_console_write_log(line, off);
    }
}

void ag_log_app_write(ag_pid_t pid, const char *name, const char *data,
                      size_t len)
{
    if (!s_ready || data == NULL || len == 0) {
        return;
    }

    log_lock();
    ag_app_log_slot_t *slot = app_slot_for(pid);
    for (size_t i = 0; i < len; i++) {
        const char c = data[i];
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            app_flush_line(pid, name, slot->body, slot->len);
            slot->len = 0;
            continue;
        }
        if (slot->len + 1 >= sizeof(slot->body)) {
            app_flush_line(pid, name, slot->body, slot->len);
            slot->len = 0;
        }
        slot->body[slot->len++] = c;
    }
    log_unlock();
}

/*
 * Where ESP-IDF's log output goes.  Note the order: the journal first, always,
 * and the console only if there is one and it is wanted.  Reversing that is how
 * a message about a failure gets lost in the failure.
 */
static int log_vprintf(const char *fmt, va_list ap)
{
    char      line[AG_JOURNAL_LINE_MAX + 8];
    const int n = vsnprintf(line, sizeof(line), fmt, ap);

    if (n <= 0) {
        return n;
    }
    const size_t len = ((size_t)n < sizeof(line)) ? (size_t)n
                                                  : sizeof(line) - 1;

    log_lock();
    ag_journal_write(&s_journal, line, len);

    if (s_echo && ag_console_ready()) {
        ag_console_write_log(line, len);
    } else if (!ag_console_ready()) {
        /* Before the console exists the raw port is the only way out. */
        (void)fwrite(line, 1, len, stdout);
        (void)fflush(stdout);
    }
    log_unlock();
    return n;
}

/*
 * THE JOURNAL GETS BIGGER ONCE THERE IS SOMEWHERE TO PUT IT.
 *
 * It is created at the log stage, which is third: external memory is not
 * usable yet, so the ring is the small internal one it has always been.  Two
 * hundred lines is half a minute on a board that is being measured, and
 * during that half minute it quietly destroys the evidence - on 14 Oct 2026
 * it threw away the record of what an amplifier was doing wrong four
 * hundred lines deep, twice, and then the one line that said why a setting
 * had not been applied.
 *
 * So once the system is further up and the external heap is real, the ring
 * is reallocated bigger and what it already holds is copied across.  A board
 * without external memory keeps exactly what it had.
 */
ag_err_t ag_log_grow(size_t bytes)
{
    if (s_storage == NULL || bytes <= AG_JOURNAL_BYTES) {
        return -AG_EINVAL;
    }
    char *bigger = ag_port_alloc(bytes, AG_MEM_SLOW | AG_MEM_BYTE);
    if (bigger == NULL) {
        return -AG_ENOMEM;
    }
    log_lock();
    /*
     * The old ring is read out as text and written into the new one, which
     * is the only way that does not have to know how the ring is laid out -
     * and it is a boot-time cost of a few hundred lines.
     */
    ag_journal_t old = s_journal;
    char        *old_storage = s_storage;
    s_storage = bigger;
    (void)ag_journal_init(&s_journal, bigger, bytes);
    {
        ag_journal_iter_t it;
        char              line[AG_JOURNAL_LINE_MAX];
        ag_journal_begin(&old, &it);
        while (ag_journal_next(&old, &it, line, sizeof(line))) {
            ag_journal_write(&s_journal, line, strlen(line));
            ag_journal_write(&s_journal, "\n", 1u);
        }
    }
    log_unlock();
    ag_port_free(old_storage);
    return AG_OK;
}

ag_err_t ag_log_init(void)
{
    if (s_storage == NULL) {
        s_storage = ag_port_alloc(AG_JOURNAL_BYTES, AG_MEM_SLOW | AG_MEM_BYTE);
    }
    if (s_storage == NULL) {
        s_storage = ag_port_alloc(AG_JOURNAL_BYTES, AG_MEM_FAST | AG_MEM_BYTE);
    }
    if (s_storage == NULL) {
        return -AG_ENOMEM;
    }
    const ag_err_t err = ag_journal_init(&s_journal, s_storage,
                                         AG_JOURNAL_BYTES);
    if (err != AG_OK) {
        return err;
    }

    s_lock = ag_port_mutex_new_recursive();
    if (s_lock == NULL) {
        return -AG_ENOMEM;
    }

    s_ready = true;
    ag_port_log_redirect(log_vprintf);
    return AG_OK;
}

/*
 * THE LINE IS BUILT IN THE JOURNAL'S OWN MEMORY, NOT ON THE CALLER'S STACK.
 *
 * It used to be three arrays here - a 48-byte head, a 200-byte body and a
 * 249-byte copy of the two together - which is half a kilobyte of stack
 * charged to WHOEVER LOGS, plus vsnprintf's own frame on top.  Most callers
 * can afford it.  The ones that cannot are exactly the ones that matter: the
 * console task has three kilobytes and spends them rendering text through an
 * SPI panel and polling the input drivers, and a touch driver that reports
 * its tally from inside that poll (XPT2046, once every three seconds, but
 * only in a window where somebody actually touched the glass) tipped it over
 * the end:
 *
 *   ***ERROR*** A stack overflow in task ag_con has been detected.
 *   rst:0xc (SW_CPU_RESET)   W (195) boot: reset: panic
 *
 * That is the CYD rebooting under Maxim's finger while the pedal played on,
 * all afternoon of 11 Nov 2026 - "the UI crashed again, the sound is still
 * there" - and it was never the pedal, the wire or the panel.
 *
 * So the buffer lives here, under the lock this function already holds for
 * the whole of its work.  Half a kilobyte of .bss, paid once, instead of half
 * a kilobyte of stack on the thinnest task that ever writes a line.
 *
 * Two of them, because the lock is recursive: something inside the console
 * echo below may log, and a nested line must not rewrite the one being
 * written out underneath it.  Deeper than that reuses the second, which is a
 * garbled line in a case that is already a bug, rather than a crash.
 */
#define AG_LOG_HEAD_MAX 48u
#define AG_LOG_LINE_BUF (AG_LOG_HEAD_MAX + AG_JOURNAL_LINE_MAX + 1u)

static char     s_line[2][AG_LOG_LINE_BUF];
static unsigned s_depth;

void ag_vlog(ag_log_level_t level, const char *tag, const char *fmt,
             va_list ap)
{
    static const char k_mark[] = {'E', 'W', 'I', 'D', 'V'};

    if (!s_ready) {
        return;
    }

    const char mark = (level < sizeof(k_mark)) ? k_mark[level] : '?';
    const uint32_t ms = (uint32_t)(ag_port_us() / 1000);

    /* One line, whoever else is logging at the same time. */
    log_lock();

    char *const line = s_line[(s_depth == 0u) ? 0 : 1];
    s_depth++;

    /* Same shape as ESP-IDF's own lines, so a mixed journal reads as one thing. */
    const int hn = snprintf(line, AG_LOG_HEAD_MAX, "%c (%u) %s: ", mark,
                            (unsigned)ms, (tag != NULL) ? tag : "argon");
    const size_t hlen = (hn > 0 && (size_t)hn < AG_LOG_HEAD_MAX)
                            ? (size_t)hn
                            : 0u;
    if (hlen > 0u) {
        ag_journal_write(&s_journal, line, hlen);
    }

    char *const body = line + hlen;
    const int   bn = vsnprintf(body, AG_JOURNAL_LINE_MAX, fmt, ap);
    size_t      blen = 0u;
    if (bn > 0) {
        blen = ((size_t)bn < AG_JOURNAL_LINE_MAX) ? (size_t)bn
                                                  : AG_JOURNAL_LINE_MAX - 1u;
        ag_journal_write(&s_journal, body, blen);
        ag_journal_puts(&s_journal, "\n");
    }

    /*
     * Echo as a single write so a live prompt is broken once, not once per
     * fragment of the line.  Head and body are already next to each other.
     */
    if (s_echo && ag_console_ready() && hlen > 0u) {
        size_t off = hlen + blen;
        line[off++] = '\n';
        ag_console_write_log(line, off);
    }
    s_depth--;
    log_unlock();
}

void ag_log(ag_log_level_t level, const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ag_vlog(level, tag, fmt, ap);
    va_end(ap);
}
