/*
 * ArgonOS - convenience header for application and driver authors.
 *
 * Everything here is a static inline wrapper over the syscall table, so the
 * generated code is a single indirect call with no extra frame.  Include this
 * instead of <argon/abi.h> when writing an application.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef ARGON_ARGON_H
#define ARGON_ARGON_H

/*
 * The oldest ABI minor the image runs on, which is what its header says and
 * what the loader checks it against (a kernel refuses a newer minor, loads any
 * older one).  By default the baseline (AG_ABI_BASELINE in abi.h, 0.63), NOT
 * the SDK's own minor: a rebuild must not by itself shut out every board that
 * is a version behind.  Anything appended after the baseline is reached
 * through AG_HAS/AG_GET - the wrappers below all do - and naming it directly
 * is a compile error that says which minor to raise this to.  A program that
 * cannot work without such a call says so here, before this header:
 *
 *     #define AG_APP_ABI_MINOR 77u   // MD: needs fs->media
 *
 * and firmware older than that refuses it by version instead of running it.
 */
#ifndef AG_APP_ABI_MINOR
#define AG_APP_ABI_MINOR AG_ABI_BASELINE
#endif

#include <argon/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the two objects AG_APP defines have to be declared with in C++.
 *
 * Both are found by name: mkaxe looks up __ag_app_header to read the metadata
 * and g_ag_api to tell the loader which word to write the syscall table into.
 * A C++ definition at namespace scope would be mangled, and the const one
 * would also be given internal linkage by the language - so both would come
 * out as something like _ZL15__ag_app_header, the tool would find neither, and
 * an image would be built with an empty name and no stack or heap request.
 * That failed quietly, once, which is why this exists.
 *
 * The macro is used inside AG_APP_SIZED rather than wrapping the header,
 * because the macro expands at the application's file scope, where this block
 * has long since closed.
 */
#ifdef __cplusplus
#define AG_LINKAGE extern "C"
#else
#define AG_LINKAGE
#endif

/*
 * Declares the application image header and the API pointer slot.  Put this
 * once at file scope in the application's main translation unit:
 *
 *     AG_APP("HELLO", "1.0", "you", 0);
 *     int ag_main(int argc, char **argv) { ag_print("hi\n"); return 0; }
 *
 * Zero for the stack and the heap means "whatever the system gives" - which is
 * the right answer for almost everything, and the reason this is the short form.
 */
#define AG_APP(app_name, app_version, app_author, app_flags)                 \
    AG_APP_SIZED(app_name, app_version, app_author, app_flags, 0, 0)

/*
 * Declares a loadable .SYS driver.  Same header as an application, with the
 * AG_AXE_DRIVER flag set so the loader calls ag_driver_init instead of ag_main.
 *
 *     AG_DRV("ECHO", "1.0", "you");
 *     ag_err_t ag_driver_init(void) { ...; return AG_OK; }
 */
#define AG_DRV(drv_name, drv_version, drv_author)                            \
    AG_APP((drv_name), (drv_version), (drv_author), AG_AXE_DRIVER)

/*
 * The same, for an application that knows how much stack or arena its own work
 * needs.  Both in bytes, either may be 0 to take the default.
 *
 *     AG_APP_SIZED("DEEP", "1.0", "you", 0, 32 * 1024, 4 * 1024 * 1024);
 *
 * Asking is not the same as taking the default: a size named here is required,
 * and the application is refused at startup if it cannot be had.  A default the
 * system cannot meet is quietly reduced instead.  So name a size when running
 * with less would fail anyway, and stay silent otherwise.
 *
 * The stack is clamped to 2..64 KB and comes out of internal SRAM for as long as
 * the process lives; the arena comes from extended memory.
 */
/* AG_APP_ABI_MINOR: see the top of this header. */

#define AG_APP_SIZED(app_name, app_version, app_author, app_flags,           \
                     app_stack, app_heap)                                    \
    AG_LINKAGE const ag_api_t *g_ag_api = NULL;                              \
    AG_LINKAGE __attribute__((used, section(".ag_header")))                  \
    const ag_app_header_t __ag_app_header = {                                \
        .magic = AG_AXE_MAGIC,                                               \
        .abi_major = AG_ABI_MAJOR,                                           \
        .abi_minor = AG_APP_ABI_MINOR,                                       \
        .flags = (app_flags),                                                \
        .stack_size = (app_stack),                                           \
        .heap_size = (app_heap),                                             \
        .name = (app_name),                                                  \
        .version = (app_version),                                            \
        .author = (app_author),                                              \
    }

/*
 * Keeps one constant in the code part of the image, which is internal SRAM.
 *
 * Constants normally travel with the data, in PSRAM: a font or a bitmap is read,
 * never executed, and the code arena is tens of kilobytes while PSRAM is
 * megabytes.  Use this for the exception - a small table read in a tight loop,
 * where the read latency matters more than the space it takes from the arena:
 *
 *     AG_HOT_RODATA const uint8_t k_gamma[256] = { ... };
 *
 * Word-aligned and word-wide only, on the chips whose code part is instruction
 * RAM (ESP32, ESP32-S3).  That memory is the same SRAM seen through two buses,
 * and the address the image is linked at is the instruction-bus one: it answers
 * 32-bit accesses and raises a load/store error for a byte or halfword one, so
 * `k_gamma[3]` compiled to an `l8ui` ends the program.  Measured on an S3 on
 * 22 Oct 2026 - a word read of the same address returned the right four bytes,
 * the byte read faulted.  A table read a byte at a time - most fonts and
 * bitmaps - belongs in the data part, which is PSRAM; this is for the small
 * word-wise exception, and the program reads it with `((const uint32_t *)k)[i]`.
 *
 * It says nothing in a built-in build: that code is already inside the kernel
 * image, which has its own linker script and no .hot_rodata in it, and a section
 * nobody places is a section the linker puts wherever it likes.
 */
#ifdef AG_BUILTIN
#define AG_HOT_RODATA
#else
#define AG_HOT_RODATA __attribute__((used, section(".hot_rodata")))
#endif

/*
 * Keeps one function in the arena when the rest of the image goes to flash.
 *
 * An image that outgrows the code arena does not fail to load.  It relocates
 * into flash and runs, and on the ESP32-A1S that was measured at half the
 * speed - 168% of an audio block against 79% - with no sign of it except one
 * line at load time.  Most of an image is not why it is slow: of STOMP's 53 KB
 * the twenty largest functions are all the command line, the model build and
 * the curve baking, which run once.
 *
 * So mark the loop, not the program:
 *
 *     AG_HOT void mix_block(float *dst, const float *src, size_t n) { ... }
 *
 * Everything unmarked is cold and is executed from flash.  That is the right
 * default because the cold set is the larger one, and because a function
 * nobody has measured has no business in the arena.
 *
 * The literals go with it.  On Xtensa an address is fetched with l32r from a
 * pool that must sit within 256 KB behind the instruction, and the compiler
 * puts the pool in a section named after this one - .hot.literal beside
 * .hot.text - so the two stay together whatever the linker does with the rest.
 *
 * Calls across the seam cost nothing to write: applications are compiled
 * -mlongcalls (Xtensa) or with absolute addressing (RISC-V), so a call already
 * goes through an address the loader relocates, and the two parts may be
 * anywhere.  They cost a flash read on the way in, which is why this marks a
 * loop and not one function inside it.
 *
 * Says nothing in a built-in build, for the same reason AG_HOT_RODATA does not.
 */
#if defined(AG_BUILTIN) || !defined(__GNUC__)
/*
 * Nothing in a built-in build, for the reason AG_HOT_RODATA gives, and nothing
 * under a compiler that is not GNU C: the DSP sources this marks are also
 * built for the host test suite, where the compiler may be MSVC and where
 * there is no arena and no flash to be divided between.
 */
#define AG_HOT
#else
#define AG_HOT __attribute__((section(".hot.text")))
#endif

/* ---- sys ---------------------------------------------------------------- */

static inline void ag_exit(int code) { g_ag_api->sys->exit(code); }
static inline void ag_panic(const char *m) { g_ag_api->sys->panic(m); }
static inline void ag_sysinfo_get(ag_sysinfo_t *o) { g_ag_api->sys->info(o); }
static inline const char *ag_strerror(ag_err_t e)
{
    return g_ag_api->sys->strerror(e);
}
static inline void ag_heartbeat(void) { g_ag_api->sys->heartbeat(); }

/* ABI 0.19: register .SYS teardown during ag_driver_init (close TCP, etc.). */
static inline void ag_module_on_unload(void (*fn)(void))
{
    if (AG_HAS(g_ag_api->sys, module_on_unload)) {
        g_ag_api->sys->module_on_unload(fn);
    }
}

/*
 * ABI 0.48: a task that belongs to this module, from ag_driver_init only.
 *
 * For the work a driver cannot do on the caller's thread - a wire that takes
 * milliseconds, a socket that has to be accepted, a sensor that has to be read
 * on a clock.  Tell it to stop from the ag_module_on_unload hook and let it
 * return; unload waits for it, and a task that does not return keeps the image
 * loaded rather than being executed out of freed memory.
 */
static inline bool ag_module_task(void (*fn)(void *), void *arg,
                                  const char *name, uint32_t stack,
                                  int priority, uint32_t flags)
{
    if (!AG_HAS(g_ag_api->sys, module_task)) {
        return false;
    }
    return g_ag_api->sys->module_task(fn, arg, name, stack, priority, flags);
}

#define ag_log(lvl, tag, ...) (g_ag_api->sys->log((lvl), (tag), __VA_ARGS__))

/*
 * True while a converter is clocking frames out.  Anything that was about to
 * touch the flash should ask: reading it stops both cores for as long as the
 * read takes.  See the note on audio_live in abi.h.
 */
static inline bool ag_audio_live(void)
{
    bool (*live)(void) = AG_GET(g_ag_api->sys, audio_live);
    return live != NULL && live();
}

/* ---- memory ------------------------------------------------------------- */

static inline void *ag_malloc(size_t n) { return g_ag_api->mem->alloc(n); }
static inline void *ag_malloc_caps(size_t n, uint32_t caps)
{
    return g_ag_api->mem->alloc_caps(n, caps);
}
static inline void *ag_realloc(void *p, size_t n)
{
    return g_ag_api->mem->realloc(p, n);
}
static inline void ag_free(void *p) { g_ag_api->mem->free(p); }
static inline void ag_meminfo(ag_meminfo_t *o) { g_ag_api->mem->info(o); }

/* ---- console ------------------------------------------------------------ */

static inline int32_t ag_print(const char *s) { return g_ag_api->con->puts(s); }
static inline int32_t ag_getch(void) { return g_ag_api->con->getch(); }
static inline int32_t ag_kbhit(void) { return g_ag_api->con->kbhit(); }
static inline void ag_cls(void) { g_ag_api->con->cls(); }
static inline void ag_gotoxy(uint16_t x, uint16_t y)
{
    g_ag_api->con->gotoxy(x, y);
}
static inline void ag_color(uint8_t fg, uint8_t bg)
{
    g_ag_api->con->set_attr(AG_ATTR(fg, bg));
}
static inline int32_t ag_readline(char *b, size_t n)
{
    return g_ag_api->con->readline(b, n);
}
static inline void ag_cursor(bool visible) { g_ag_api->con->set_cursor(visible); }
static inline void ag_coninfo(ag_coninfo_t *o) { g_ag_api->con->info(o); }

/*
 * Straight into a cell of the screen, without moving the cursor and without any
 * chance of scrolling - which is what drawing a frame or a panel needs, and why
 * writing to the bottom right corner with ag_print is a mistake.
 */
static inline void ag_poke(uint16_t x, uint16_t y, char ch, uint8_t attr)
{
    g_ag_api->con->poke(x, y, ch, attr);
}
static inline void ag_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           char ch, uint8_t attr)
{
    g_ag_api->con->fill(x, y, w, h, ch, attr);
}

#define ag_printf(...) (g_ag_api->con->printf(__VA_ARGS__))

/*
 * The code page the screen's bytes are in: 437, 866 or 1251.  Ask before drawing
 * anything above ASCII - the byte for a Cyrillic letter is not the same in 866 as
 * in 1251, and 1251 has no box drawing at all.
 */
/*
 * The console's own cells, for an application that draws the console itself.
 * `max` is how many cells `cells` holds; the answer is how many were written.
 */
/*
 * A row of the screen belonging to another session slot (ABI 0.45).
 *
 * For a window drawing somebody else's prompt: that slot's screen is
 * nowhere on the glass while this program holds it.
 */
static inline int32_t ag_con_peek_row_slot(int slot, uint16_t row,
                                           ag_textcell_t *cells, uint16_t max)
{
    if (!AG_HAS(g_ag_api->con, peek_row_slot) ||
        g_ag_api->con->peek_row_slot == NULL) {
        return -AG_ENOTSUP;
    }
    return g_ag_api->con->peek_row_slot(slot, row, cells, max);
}

/* Where the cursor is on another slot's screen (ABI 0.46). */
static inline bool ag_con_cursor_slot(int slot, uint16_t *x, uint16_t *y)
{
    if (!AG_HAS(g_ag_api->con, cursor_of_slot) ||
        g_ag_api->con->cursor_of_slot == NULL) {
        return false;
    }
    return g_ag_api->con->cursor_of_slot(slot, x, y) == 0;
}

/* Hand a key to the prompt living in a slot (ABI 0.45). */
static inline bool ag_post_to_slot(int slot, const ag_event_t *e)
{
    if (!AG_HAS(g_ag_api->inp, post_to_slot) ||
        g_ag_api->inp->post_to_slot == NULL) {
        return false;
    }
    return g_ag_api->inp->post_to_slot(slot, e);
}

/* Give a slot a shell of its own; negative slot means any free one. */
static inline int32_t ag_prompt_in_slot(int slot, const char *cwd)
{
    if (!AG_HAS(g_ag_api->sys, prompt_in_slot) ||
        g_ag_api->sys->prompt_in_slot == NULL) {
        return -AG_ENOTSUP;
    }
    return g_ag_api->sys->prompt_in_slot(slot, cwd);
}

static inline int32_t ag_con_peek_row(uint16_t row, ag_textcell_t *cells,
                                      uint16_t max)
{
    if (!AG_HAS(g_ag_api->con, peek_row) || g_ag_api->con->peek_row == NULL) {
        return -AG_ENOTSUP;
    }
    return g_ag_api->con->peek_row(row, cells, max);
}

static inline uint16_t ag_codepage(void) { return g_ag_api->con->codepage(); }
static inline ag_err_t ag_set_codepage(uint16_t number)
{
    return g_ag_api->con->set_codepage(number);
}

/* ---- files -------------------------------------------------------------- */

static inline ag_handle_t ag_open(const char *p, uint32_t f)
{
    return g_ag_api->fs->open(p, f);
}
static inline ag_err_t ag_close(ag_handle_t h) { return g_ag_api->fs->close(h); }
static inline int32_t ag_read(ag_handle_t h, void *b, size_t n)
{
    return g_ag_api->fs->read(h, b, n);
}
static inline int32_t ag_write(ag_handle_t h, const void *b, size_t n)
{
    return g_ag_api->fs->write(h, b, n);
}
static inline int64_t ag_seek(ag_handle_t h, int64_t off, int whence)
{
    return g_ag_api->fs->seek(h, off, whence);
}
/*
 * A file at an address, read only (ABI 0.32).  Ask with
 * AG_HAS(ag_api()->fs, map) first: an older kernel has no such entry.
 */
static inline ag_err_t ag_map(const char *p, const void **out, uint64_t *len)
{
    return g_ag_api->fs->map(p, out, len);
}

/* The card let go (false) or mounted again (true); -AG_ENOSYS before 0.77. */
static inline ag_err_t ag_media(bool present)
{
    ag_err_t (*media)(bool) = AG_GET(g_ag_api->fs, media);
    return media != NULL ? media(present) : -AG_ENOSYS;
}

static inline ag_err_t ag_unmap(const void *p)
{
    return g_ag_api->fs->unmap(p);
}

static inline ag_err_t ag_stat(const char *p, ag_stat_t *o)
{
    return g_ag_api->fs->stat(p, o);
}
static inline ag_err_t ag_sync(ag_handle_t h) { return g_ag_api->fs->sync(h); }
static inline ag_err_t ag_unlink(const char *p)
{
    return g_ag_api->fs->unlink(p);
}
static inline ag_err_t ag_rename(const char *from, const char *to)
{
    return g_ag_api->fs->rename(from, to);
}
static inline ag_err_t ag_mkdir(const char *p) { return g_ag_api->fs->mkdir(p); }
static inline ag_err_t ag_rmdir(const char *p) { return g_ag_api->fs->rmdir(p); }

static inline ag_handle_t ag_opendir(const char *p)
{
    return g_ag_api->fs->opendir(p);
}
static inline ag_err_t ag_readdir(ag_handle_t h, ag_dirent_t *e)
{
    return g_ag_api->fs->readdir(h, e);
}
static inline ag_err_t ag_closedir(ag_handle_t h)
{
    return g_ag_api->fs->closedir(h);
}

static inline ag_err_t ag_getcwd(char *b, size_t n)
{
    return g_ag_api->fs->getcwd(b, n);
}
static inline ag_err_t ag_chdir(const char *p) { return g_ag_api->fs->chdir(p); }
static inline ag_err_t ag_mountinfo(const char *mount, ag_fsinfo_t *o)
{
    return g_ag_api->fs->mountinfo(mount, o);
}

/* ---- devices ------------------------------------------------------------ */

/*
 * A device handle is a file handle: ag_read, ag_write, ag_seek and ag_close all
 * work on it, and so does opening "D:\\sd0" with ag_open.  What this adds is
 * opening by bare name, asking what exists, and the two things a file has no
 * room for - ioctl and the class vtable.
 */
static inline ag_err_t ag_dev_enumerate(uint32_t index, ag_dev_class_t filter,
                                        ag_devinfo_t *o)
{
    return g_ag_api->dev->enumerate(index, filter, o);
}
static inline ag_handle_t ag_dev_open(const char *name)
{
    return g_ag_api->dev->open(name);
}
static inline ag_err_t ag_dev_close(ag_handle_t h)
{
    return g_ag_api->dev->close(h);
}
static inline int32_t ag_dev_read(ag_handle_t h, void *buf, size_t len)
{
    return g_ag_api->dev->read(h, buf, len);
}
static inline int32_t ag_dev_write(ag_handle_t h, const void *buf, size_t len)
{
    return g_ag_api->dev->write(h, buf, len);
}
static inline ag_err_t ag_dev_ioctl(ag_handle_t h, uint32_t cmd, void *arg,
                                    size_t arglen)
{
    return g_ag_api->dev->ioctl(h, cmd, arg, arglen);
}
static inline const void *ag_dev_ops(ag_handle_t h)
{
    return g_ag_api->dev->ops(h);
}

/*
 * Publish a device from ag_driver_init.  Outside that call the system refuses:
 * an ordinary application is not a driver.  The module that is loading becomes
 * the owner, so unloading it takes the device with it.
 */
static inline ag_err_t ag_dev_add(const ag_dev_add_t *desc)
{
    return g_ag_api->dev->add(desc);
}
static inline ag_err_t ag_dev_remove(const char *name)
{
    return g_ag_api->dev->remove(name);
}
static inline void *ag_dev_priv(ag_device_t *dev)
{
    return g_ag_api->dev->get_priv(dev);
}

/*
 * Which bus and address matched when this .SYS was loaded by probe.  NULL for
 * an ordinary `drv load`, and NULL outside ag_driver_init.
 */
static inline const ag_probe_hint_t *ag_probe_hint(void)
{
    return g_ag_api->dev->probe_hint();
}

/* ---- hardware, directly ------------------------------------------------- */

/*
 * Full trust: drive a pin, talk to a chip on a bus, no driver's permission
 * needed.  What is not allowed is taking what something else is using -
 * gpio_config answers -AG_EACCES for a pin the system needs and -AG_EBUSY for
 * one another process holds.  Reading any pin is always allowed.
 *
 * Everything a process takes comes back when it ends, interrupt handlers
 * included.
 */
static inline ag_err_t ag_gpio_config(int pin, int mode)
{
    return g_ag_api->io->gpio_config(pin, mode);
}
static inline void ag_gpio_write(int pin, int level)
{
    g_ag_api->io->gpio_write(pin, level);
}
static inline int ag_gpio_read(int pin) { return g_ag_api->io->gpio_read(pin); }

static inline ag_err_t ag_gpio_isr(int pin, int edge, ag_isr_fn fn, void *arg)
{
    return g_ag_api->io->gpio_isr(pin, edge, fn, arg);
}
static inline ag_err_t ag_gpio_isr_clear(int pin)
{
    return g_ag_api->io->gpio_isr_clear(pin);
}

/* AG_OK: something is there.  -AG_ENOENT: nothing at that address.
 * -AG_ENODEV: no such bus - it is not described in BOARD.CFG. */
static inline ag_err_t ag_i2c_probe(int bus, uint8_t addr)
{
    return g_ag_api->io->i2c_probe(bus, addr);
}
static inline ag_err_t ag_i2c_write(int bus, uint8_t addr, const void *buf,
                                    size_t len, uint32_t timeout_ms)
{
    return g_ag_api->io->i2c_write(bus, addr, buf, len, timeout_ms);
}
static inline ag_err_t ag_i2c_read(int bus, uint8_t addr, void *buf, size_t len,
                                   uint32_t timeout_ms)
{
    return g_ag_api->io->i2c_read(bus, addr, buf, len, timeout_ms);
}
/* Write then read without letting go of the bus - how a register is read. */
static inline ag_err_t ag_i2c_wrrd(int bus, uint8_t addr, const void *wbuf,
                                   size_t wlen, void *rbuf, size_t rlen,
                                   uint32_t timeout_ms)
{
    return g_ag_api->io->i2c_wrrd(bus, addr, wbuf, wlen, rbuf, rlen,
                                  timeout_ms);
}

/* Writes and reads back to back under repeated STARTs (see i2c_steps in
 * abi.h); -AG_ENOSYS before 0.78. */
static inline ag_err_t ag_i2c_steps(int bus, uint8_t addr,
                                    const ag_i2c_step_t *steps, size_t n,
                                    uint32_t timeout_ms)
{
    ag_err_t (*fn)(int, uint8_t, const ag_i2c_step_t *, size_t, uint32_t) =
        AG_GET(g_ag_api->io, i2c_steps);
    return fn != NULL ? fn(bus, addr, steps, n, timeout_ms) : -AG_ENOSYS;
}

/* cs < 0 leaves the chip select to the caller.  At most 1024 bytes at a time. */
static inline ag_err_t ag_spi_xfer(int bus, int cs, const void *tx, void *rx,
                                   size_t len)
{
    return g_ag_api->io->spi_xfer(bus, cs, tx, rx, len);
}

static inline int32_t ag_uart_write(int port, const void *buf, size_t len)
{
    return g_ag_api->io->uart_write(port, buf, len);
}
static inline int32_t ag_uart_read(int port, void *buf, size_t len,
                                   uint32_t timeout_ms)
{
    return g_ag_api->io->uart_read(port, buf, len, timeout_ms);
}

static inline ag_err_t ag_pwm_config(int pin, uint32_t freq_hz, uint8_t bits)
{
    return g_ag_api->io->pwm_config(pin, freq_hz, bits);
}
static inline ag_err_t ag_pwm_set(int pin, uint32_t duty)
{
    return g_ag_api->io->pwm_set(pin, duty);
}

/* ---- processes ---------------------------------------------------------- */

/* Runs another application and waits for it; returns its exit code. */
static inline int32_t ag_exec(const char *path, int argc, const char **argv)
{
    return g_ag_api->proc->exec(path, argc, argv);
}
/* A command line for this slot to run after this process ends (see then in
 * abi.h); -AG_ENOSYS before 0.79. */
static inline ag_err_t ag_then(const char *cmdline)
{
    ag_err_t (*then)(const char *) = AG_GET(g_ag_api->proc, then);
    return then != NULL ? then(cmdline) : -AG_ENOSYS;
}
/* The edges of the glass are this program's own (see keep_edges in abi.h);
 * nothing before 0.85, where nobody else took them. */
static inline void ag_keep_edges(bool keep)
{
    void (*fn)(bool) = AG_GET(g_ag_api->proc, keep_edges);
    if (fn != NULL) {
        fn(keep);
    }
}
static inline ag_pid_t ag_spawn(const char *path, int argc, const char **argv,
                                uint32_t flags)
{
    return g_ag_api->proc->spawn(path, argc, argv, flags);
}
static inline ag_err_t ag_wait(ag_pid_t pid, int32_t *code, uint32_t timeout_ms)
{
    return g_ag_api->proc->wait(pid, code, timeout_ms);
}
static inline ag_err_t ag_kill(ag_pid_t pid) { return g_ag_api->proc->kill(pid); }
static inline ag_pid_t ag_getpid(void) { return g_ag_api->proc->self(); }

/*
 * True once when the system has asked this process to stop.  Check it in long
 * loops: an application that does can be asked to stop and tidy up, one that
 * does not has to be killed.
 */
static inline bool ag_interrupted(void)
{
    return g_ag_api->proc->interrupted();
}

/* ---- moving to another board, by consent (ABI 0.53) -------------------- */
/*
 * See AG_AXE_CAN_MIGRATE in abi.h for the promise these implement, and
 * apps/migrant/migrant.c for the whole shape in twenty lines.  Each answers
 * safely on a kernel older than 0.53: nothing is wanted, nothing can be saved,
 * and restore says "a fresh start".
 */
static inline bool ag_migrate_wanted(void)
{
    if (!AG_HAS(g_ag_api->proc, migrate_wanted)) {
        return false;
    }
    return g_ag_api->proc->migrate_wanted();
}
static inline ag_err_t ag_migrate_save(const void *state, uint32_t len)
{
    if (!AG_HAS(g_ag_api->proc, migrate_save)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->proc->migrate_save(state, len);
}
static inline int32_t ag_migrate_restore(void *out, uint32_t cap)
{
    if (!AG_HAS(g_ag_api->proc, migrate_restore)) {
        return 0;
    }
    return g_ag_api->proc->migrate_restore(out, cap);
}

/*
 * True while this process's session slot has keyboard/display focus.
 * Outside focus, stop flush/swap and heavy redraw; sleep or yield until
 * AG_EV_FOCUS_GAINED (or this returns true again).
 */
static inline bool ag_focused(void)
{
    return g_ag_api->proc->focused != NULL && g_ag_api->proc->focused();
}

/*
 * Promises to call ag_heartbeat() at least every `ms`; the system stops this
 * process if it does not.  0 disarms.  Only arm it if the promise is true - a
 * long wait for input counts as not reporting.
 */
static inline void ag_watchdog(uint32_t ms) { g_ag_api->proc->watchdog(ms); }

/* ---- threads ------------------------------------------------------------ */

/*
 * Threads belong to the process: whatever it has not tidied up is stopped when
 * it ends.  They are FreeRTOS tasks, so they are preemptive and they cost a
 * stack out of internal memory - the scarce kind.  Four per process.
 */
static inline ag_thread_t ag_thread_create(void (*fn)(void *), void *arg,
                                           const char *name, size_t stack,
                                           int priority, uint32_t flags)
{
    return g_ag_api->task->create(fn, arg, name, stack, priority, flags);
}
static inline ag_err_t ag_thread_join(ag_thread_t t, uint32_t timeout_ms)
{
    return g_ag_api->task->join(t, timeout_ms);
}
static inline void ag_thread_exit(void) { g_ag_api->task->exit(); }
static inline void ag_yield(void) { g_ag_api->task->yield(); }

static inline ag_mutex_t ag_mutex_create(void)
{
    return g_ag_api->task->mutex_create();
}
static inline void ag_mutex_delete(ag_mutex_t m)
{
    g_ag_api->task->mutex_delete(m);
}
static inline bool ag_mutex_lock(ag_mutex_t m, uint32_t timeout_ms)
{
    return g_ag_api->task->mutex_lock(m, timeout_ms);
}
static inline void ag_mutex_unlock(ag_mutex_t m)
{
    g_ag_api->task->mutex_unlock(m);
}

static inline ag_sem_t ag_sem_create(uint32_t initial, uint32_t max)
{
    return g_ag_api->task->sem_create(initial, max);
}
static inline void ag_sem_delete(ag_sem_t s) { g_ag_api->task->sem_delete(s); }
static inline bool ag_sem_take(ag_sem_t s, uint32_t timeout_ms)
{
    return g_ag_api->task->sem_take(s, timeout_ms);
}
static inline void ag_sem_give(ag_sem_t s) { g_ag_api->task->sem_give(s); }

static inline ag_queue_t ag_queue_create(uint32_t items, size_t item_size)
{
    return g_ag_api->task->queue_create(items, item_size);
}
static inline void ag_queue_delete(ag_queue_t q)
{
    g_ag_api->task->queue_delete(q);
}
static inline bool ag_queue_send(ag_queue_t q, const void *item,
                                 uint32_t timeout_ms)
{
    return g_ag_api->task->queue_send(q, item, timeout_ms);
}
static inline bool ag_queue_recv(ag_queue_t q, void *item, uint32_t timeout_ms)
{
    return g_ag_api->task->queue_recv(q, item, timeout_ms);
}

/* ---- time --------------------------------------------------------------- */

static inline ag_time_t ag_micros(void) { return g_ag_api->time->us(); }
/*
 * CPU cycles of the core this runs on, 32-bit and wrapping every ~18 s at
 * 240 MHz.  Use it for inner loops that a microsecond is too coarse to see;
 * measure differences and keep the window short.
 */
static inline uint64_t ag_cycles(void) { return g_ag_api->time->cycles(); }
static inline uint32_t ag_millis(void) { return g_ag_api->time->ms(); }
static inline void ag_delay(uint32_t ms) { g_ag_api->time->delay_ms(ms); }
static inline void ag_delay_us(uint32_t us) { g_ag_api->time->delay_us(us); }

/* ---- input -------------------------------------------------------------- */

/*
 * Whole events, which is what an application that draws its own screen needs:
 * arrow and function keys have no character, so ag_getch cannot report them.
 * timeout_ms: 0 polls, UINT32_MAX waits.
 */
static inline bool ag_poll_event(ag_event_t *e, uint32_t timeout_ms)
{
    return g_ag_api->inp->poll(e, timeout_ms);
}
static inline void ag_flush_input(void) { g_ag_api->inp->flush(); }
static inline uint16_t ag_mods(void) { return g_ag_api->inp->mods(); }

/* ABI 0.18: inject POINTER/KEY/… into the same queue as ag_poll_event. */
static inline bool ag_inject_event(const ag_event_t *e)
{
    if (g_ag_api->inp == NULL || !AG_HAS(g_ag_api->inp, inject)) {
        return false;
    }
    return g_ag_api->inp->inject(e);
}

/* ---- graphics ----------------------------------------------------------- */

static inline ag_err_t ag_gfx_acquire(ag_gfxinfo_t *o)
{
    return g_ag_api->gfx->acquire(o);
}
/*
 * Put pixels the caller owns on the panel.  See gfx->present in abi.h; use
 * AG_HAS(ag_api()->gfx, present) before calling, because a kernel older than
 * ABI 0.31 has no such entry.
 */
static inline ag_err_t ag_gfx_present(const ag_blit_t *b)
{
    return g_ag_api->gfx->present(b);
}

static inline void ag_gfx_release(void) { g_ag_api->gfx->release(); }
static inline void ag_gfx_flush(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    g_ag_api->gfx->flush(x, y, w, h);
}
static inline void ag_gfx_swap(void) { g_ag_api->gfx->swap(); }
static inline void ag_gfx_clear(uint32_t color)
{
    g_ag_api->gfx->clear(color);
}
static inline void ag_gfx_fill_rect(int16_t x, int16_t y, uint16_t w, uint16_t h,
                                    uint32_t color)
{
    g_ag_api->gfx->fill_rect(x, y, w, h, color);
}
static inline void ag_gfx_blit(int16_t x, int16_t y, uint16_t w, uint16_t h,
                               const void *src, uint32_t src_stride,
                               ag_pixfmt_t src_fmt)
{
    g_ag_api->gfx->blit(x, y, w, h, src, src_stride, src_fmt);
}
static inline int32_t ag_gfx_text(int16_t x, int16_t y, const char *s,
                                  uint32_t fg, uint32_t bg)
{
    /* bg = AG_GFX_TRANS: draw fg bits only (no glyph boxes). */
    return g_ag_api->gfx->text(x, y, s, fg, bg);
}
static inline void ag_gfx_pixel(int16_t x, int16_t y, uint32_t color)
{
    g_ag_api->gfx->pixel(x, y, color);
}
static inline void ag_gfx_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                               uint32_t color)
{
    g_ag_api->gfx->line(x0, y0, x1, y1, color);
}
static inline void ag_gfx_circle(int16_t cx, int16_t cy, uint16_t r,
                                 uint32_t color)
{
    g_ag_api->gfx->circle(cx, cy, r, color);
}
static inline void ag_gfx_fill_circle(int16_t cx, int16_t cy, uint16_t r,
                                      uint32_t color)
{
    g_ag_api->gfx->fill_circle(cx, cy, r, color);
}
static inline void ag_gfx_poly_begin(void) { g_ag_api->gfx->poly_begin(); }
static inline ag_err_t ag_gfx_poly_vertex(int16_t x, int16_t y)
{
    return g_ag_api->gfx->poly_vertex(x, y);
}
static inline void ag_gfx_poly_fill(uint32_t color)
{
    g_ag_api->gfx->poly_fill(color);
}
static inline void ag_gfx_poly_stroke(uint32_t color)
{
    g_ag_api->gfx->poly_stroke(color);
}
static inline void ag_gfx_fill_convex(const ag_point_t *pts, int32_t n,
                                      uint32_t color)
{
    g_ag_api->gfx->fill_convex(pts, n, color);
}
static inline void ag_gfx_stroke_convex(const ag_point_t *pts, int32_t n,
                                        uint32_t color)
{
    g_ag_api->gfx->stroke_convex(pts, n, color);
}
static inline void ag_gfx_clip(int16_t x, int16_t y, uint16_t w, uint16_t h)
{
    g_ag_api->gfx->clip(x, y, w, h);
}
static inline void ag_gfx_clip_reset(void) { g_ag_api->gfx->clip_reset(); }
static inline void ag_gfx_stroke_rect(int16_t x, int16_t y, uint16_t w,
                                      uint16_t h, uint32_t color)
{
    g_ag_api->gfx->stroke_rect(x, y, w, h, color);
}
static inline void ag_gfx_fill_round_rect(int16_t x, int16_t y, uint16_t w,
                                          uint16_t h, uint16_t r,
                                          uint32_t color)
{
    g_ag_api->gfx->fill_round_rect(x, y, w, h, r, color);
}
static inline void ag_gfx_blit_key(int16_t x, int16_t y, uint16_t w, uint16_t h,
                                   const void *src, uint32_t src_stride,
                                   ag_pixfmt_t src_fmt, uint32_t key_rgb)
{
    g_ag_api->gfx->blit_key(x, y, w, h, src, src_stride, src_fmt, key_rgb);
}
static inline void ag_gfx_blit_bind(const void *src, uint32_t src_stride)
{
    g_ag_api->gfx->blit_bind(src, src_stride);
}
static inline void ag_gfx_blit_copy(int16_t x, int16_t y, uint16_t w,
                                    uint16_t h)
{
    g_ag_api->gfx->blit_copy(x, y, w, h);
}
static inline void ag_gfx_blit_keyed(int16_t x, int16_t y, uint16_t w,
                                     uint16_t h, uint32_t key_rgb)
{
    g_ag_api->gfx->blit_keyed(x, y, w, h, key_rgb);
}
static inline int32_t ag_gfx_text_fit(int16_t x, int16_t y, uint16_t w,
                                      const char *s, uint32_t fg, uint32_t bg)
{
    return g_ag_api->gfx->text_fit(x, y, w, s, fg, bg);
}
static inline void ag_gfx_blit_src_rect(int16_t sx, int16_t sy, uint16_t sw,
                                        uint16_t sh)
{
    g_ag_api->gfx->blit_src_rect(sx, sy, sw, sh);
}
static inline void ag_gfx_blit_scaled(int16_t dx, int16_t dy, uint16_t dw,
                                      uint16_t dh)
{
    g_ag_api->gfx->blit_scaled(dx, dy, dw, dh);
}
static inline void ag_gfx_blit_tiled(int16_t dx, int16_t dy, uint16_t dw,
                                     uint16_t dh)
{
    g_ag_api->gfx->blit_tiled(dx, dy, dw, dh);
}
static inline void ag_gfx_poly_uv(int16_t u, int16_t v)
{
    g_ag_api->gfx->poly_uv(u, v);
}
static inline void ag_gfx_poly_fill_tex(void)
{
    g_ag_api->gfx->poly_fill_tex();
}

/* ---- audio helpers (ABI 0.14+; built-in pcmnull) ------------------------- */

static inline int ag_audio_present(void)
{
    return g_ag_api->audio != NULL && g_ag_api->audio->present != NULL &&
           g_ag_api->audio->present();
}
static inline int ag_audio_is_hw(void)
{
    return g_ag_api->audio != NULL && g_ag_api->audio->is_hw != NULL &&
           g_ag_api->audio->is_hw();
}
static inline ag_err_t ag_audio_open(const ag_audio_fmt_t *fmt)
{
    if (g_ag_api->audio == NULL || g_ag_api->audio->open == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->audio->open(fmt);
}
static inline void ag_audio_close(void)
{
    if (g_ag_api->audio != NULL && g_ag_api->audio->close != NULL) {
        g_ag_api->audio->close();
    }
}
static inline int32_t ag_audio_write(const int16_t *pcm, int32_t frames)
{
    if (g_ag_api->audio == NULL || g_ag_api->audio->write == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->audio->write(pcm, frames);
}
static inline int32_t ag_audio_space(void)
{
    if (g_ag_api->audio == NULL || g_ag_api->audio->space == NULL) {
        return 0;
    }
    return g_ag_api->audio->space();
}

/* ---- BLE helpers (ABI 0.34) --------------------------------------------- */

/* True when this build can be a BLE-MIDI device (api->ble present). */
/*
 * Note for applications on the ESP32: scan/connect/adv_raw use the radio
 * but do not raise it - bring BLE up first (the shell's `bt on`, or
 * [bt] in SYSTEM.CFG), exactly as Wi-Fi wants `wifi on` first.  Off, they
 * answer -AG_ENODEV rather than trying an app-context bring-up the chip
 * does not survive.  The peripheral (adv_start / midi) still raises it.
 */
static inline bool ag_ble_available(void) { return g_ag_api->ble != NULL; }

/* Advertise as a BLE-MIDI device; the radio is started if it was not. */
static inline ag_err_t ag_ble_midi_advertise(const char *name)
{
    if (g_ag_api->ble == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->midi_advertise(name);
}
/* One MIDI message: 0x90|ch note vel (on), 0x80|ch note vel (off). */
static inline ag_err_t ag_ble_midi_send(uint8_t status, uint8_t d1, uint8_t d2)
{
    if (g_ag_api->ble == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->midi_send(status, d1, d2);
}
/* True once a phone/PC is connected and listening for notes. */
static inline bool ag_ble_midi_ready(void)
{
    return g_ag_api->ble != NULL && g_ag_api->ble->midi_ready();
}
static inline ag_err_t ag_ble_adv_stop(void)
{
    if (g_ag_api->ble == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_stop();
}

/* ---- BLE general: peripheral (ABI 0.38) --------------------------------- */

/*
 * The board as a plain device a phone or PC reads and writes.  Present only
 * when the build has the BLE peripheral; probe with AG_HAS(ag_api()->ble,
 * adv_start) or just check the return for -AG_ENOSYS.  adv_start advertises
 * connectably and forever, starting the radio if it was off; adv_set_read sets
 * the value clients read, adv_last_write returns the most recent write, and
 * adv_status reports whether anyone is connected and how many writes arrived.
 */
static inline ag_err_t ag_ble_adv_start(const char *name)
{
    if (!AG_HAS(g_ag_api->ble, adv_start)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_start(name);
}
static inline void ag_ble_adv_set_read(const void *data, uint32_t len)
{
    if (AG_HAS(g_ag_api->ble, adv_set_read)) {
        g_ag_api->ble->adv_set_read(data, len);
    }
}
static inline int32_t ag_ble_adv_last_write(uint8_t *out, uint32_t max)
{
    if (!AG_HAS(g_ag_api->ble, adv_last_write)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_last_write(out, max);
}
static inline ag_err_t ag_ble_adv_status(ag_ble_adv_status_t *out)
{
    if (!AG_HAS(g_ag_api->ble, adv_status)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_status(out);
}

/* Push bytes to the connected client as a GATT notification (board->phone,
 * ABI 0.52).  One packet (<= the ATT MTU, ~180 bytes usable); chunk anything
 * larger.  -AG_ENODEV until a client is connected, -AG_ENOSYS on an older
 * kernel or a build with no BLE peripheral. */
static inline ag_err_t ag_ble_adv_notify(const void *data, uint32_t len)
{
    if (!AG_HAS(g_ag_api->ble, adv_notify)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_notify(data, len);
}

/* The oldest write a client made, in order (ABI 0.64): its length, 0 when none
 * is waiting.  -AG_ENOSYS on an older kernel or without the peripheral. */
static inline int32_t ag_ble_adv_recv(uint8_t *out, uint32_t max)
{
    int32_t (*fn)(uint8_t *, uint32_t) = AG_GET(g_ag_api->ble, adv_recv);
    return fn != NULL ? fn(out, max) : -AG_ENOSYS;
}

/* Bytes one ag_ble_adv_notify carries to the client there now (ABI 0.64); 0
 * with nobody connected and subscribed, or on a kernel that cannot say. */
static inline uint32_t ag_ble_adv_mtu(void)
{
    uint32_t (*fn)(void) = AG_GET(g_ag_api->ble, adv_mtu);
    return fn != NULL ? fn() : 0u;
}

/* Whether the system has the Bluetooth radio up (ABI 0.64).  False on a kernel
 * that cannot say - a driver then leaves the radio alone, which is right. */
static inline bool ag_ble_radio_on(void)
{
    bool (*fn)(void) = AG_GET(g_ag_api->ble, radio_on);
    return fn != NULL && fn();
}

/* ---- BLE general: observer + GATT client (ABI 0.38) --------------------- */

/*
 * Observe what is in range, then connect to one device and read or write any
 * characteristic.  Present only when the build has the BLE central; the same
 * AG_HAS / -AG_ENOSYS rule applies.  One radio, so one at a time: scan is
 * -AG_EBUSY while connected and connect is -AG_EBUSY while scanning.  scan
 * blocks for `seconds` (0 = a sensible default) and fills up to `max` devices,
 * writing how many to *found.  After connect, discover() fills the service and
 * characteristic tables read by services()/chars(); a characteristic's handle
 * is what read()/write() take.
 */
static inline ag_err_t ag_ble_scan(ag_ble_dev_t *out, uint32_t max,
                                   uint32_t *found, uint32_t seconds)
{
    if (!AG_HAS(g_ag_api->ble, scan)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->scan(out, max, found, seconds);
}
static inline ag_err_t ag_ble_connect(const uint8_t addr[6], int addr_type,
                                      uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->ble, connect)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->connect(addr, addr_type, timeout_ms);
}
static inline ag_err_t ag_ble_disconnect(void)
{
    if (!AG_HAS(g_ag_api->ble, disconnect)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->disconnect();
}
static inline bool ag_ble_connected(void)
{
    return AG_HAS(g_ag_api->ble, connected) && g_ag_api->ble->connected();
}
static inline ag_err_t ag_ble_discover(uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->ble, discover)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->discover(timeout_ms);
}
static inline uint32_t ag_ble_services(ag_ble_svc_t *out, uint32_t max)
{
    if (!AG_HAS(g_ag_api->ble, services)) {
        return 0;
    }
    return g_ag_api->ble->services(out, max);
}
static inline uint32_t ag_ble_chars(ag_ble_chr_t *out, uint32_t max)
{
    if (!AG_HAS(g_ag_api->ble, chars)) {
        return 0;
    }
    return g_ag_api->ble->chars(out, max);
}
static inline int32_t ag_ble_read(uint16_t handle, uint8_t *out, uint32_t max,
                                  uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->ble, read)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->read(handle, out, max, timeout_ms);
}
static inline ag_err_t ag_ble_write(uint16_t handle, const void *data,
                                    uint32_t len, bool with_response,
                                    uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->ble, write)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->write(handle, data, len, with_response, timeout_ms);
}
static inline ag_err_t ag_ble_adv_raw(const uint8_t addr[6], const void *data,
                                      uint32_t len)
{
    if (!AG_HAS(g_ag_api->ble, adv_raw)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->ble->adv_raw(addr, data, len);
}

/* ---- input helpers ------------------------------------------------------ */

static inline bool ag_key(uint16_t keycode)
{
    if (g_ag_api->inp == NULL || g_ag_api->inp->key_pressed == NULL) {
        return false;
    }
    return g_ag_api->inp->key_pressed(keycode);
}
/*
 * Live pad byte from the input layer (HostFS PADPUSH today):
 * 0=pad0, 1=pad1, 2=sys, 3=pad0hi, 4=pad1hi.  0 if the snapshot is stale.
 */
static inline uint32_t ag_pad(int which)
{
    if (g_ag_api->inp == NULL || g_ag_api->inp->pad == NULL) {
        return 0;
    }
    return g_ag_api->inp->pad(which);
}
/* Level button on pad 0 (AG_BTN_*). Prefers live pad; else sticky key_pressed. */
static inline int32_t ag_btn(int id)
{
    if (g_ag_api->inp == NULL || g_ag_api->inp->btn == NULL) {
        return 0;
    }
    return g_ag_api->inp->btn(id);
}
/* Level button on pad 0 or 1 (ABI 0.11). */
static inline int32_t ag_btnp(int pad, int id)
{
    if (g_ag_api->inp == NULL) {
        return 0;
    }
    if (g_ag_api->inp->btnp != NULL) {
        return g_ag_api->inp->btnp(pad, id);
    }
    /* Older kernels: only pad 0 via btn(). */
    return (pad == 0 && g_ag_api->inp->btn != NULL) ? g_ag_api->inp->btn(id)
                                                    : 0;
}

/* ---- net (ABI 0.12, resolve 0.33; NULL without networking) ------------- */

static inline bool ag_net_is_ready(void)
{
    return g_ag_api->net != NULL && g_ag_api->net->ready != NULL &&
           g_ag_api->net->ready();
}

static inline ag_err_t ag_net_wait_ready(uint32_t timeout_ms)
{
    if (g_ag_api->net == NULL || g_ag_api->net->wait_ready == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->wait_ready(timeout_ms);
}

static inline ag_err_t ag_net_ifaddr(uint32_t *addr_out)
{
    if (g_ag_api->net == NULL || g_ag_api->net->ifaddr == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->ifaddr(addr_out);
}

static inline ag_handle_t ag_tcp_listen(uint16_t port)
{
    if (g_ag_api->net == NULL || g_ag_api->net->tcp_listen == NULL) {
        return (ag_handle_t)(-AG_ENOSYS);
    }
    return g_ag_api->net->tcp_listen(port);
}

static inline ag_handle_t ag_tcp_accept(ag_handle_t listen, uint32_t timeout_ms)
{
    if (g_ag_api->net == NULL || g_ag_api->net->tcp_accept == NULL) {
        return (ag_handle_t)(-AG_ENOSYS);
    }
    return g_ag_api->net->tcp_accept(listen, timeout_ms);
}

static inline ag_handle_t ag_tcp_connect(uint32_t addr, uint16_t port,
                                         uint32_t timeout_ms)
{
    if (g_ag_api->net == NULL || g_ag_api->net->tcp_connect == NULL) {
        return (ag_handle_t)(-AG_ENOSYS);
    }
    return g_ag_api->net->tcp_connect(addr, port, timeout_ms);
}

static inline int32_t ag_net_send(ag_handle_t sock, const void *buf, size_t len)
{
    if (g_ag_api->net == NULL || g_ag_api->net->send == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->send(sock, buf, len);
}

static inline int32_t ag_net_recv(ag_handle_t sock, void *buf, size_t len)
{
    if (g_ag_api->net == NULL || g_ag_api->net->recv == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->recv(sock, buf, len);
}

static inline ag_err_t ag_net_close(ag_handle_t sock)
{
    if (g_ag_api->net == NULL || g_ag_api->net->close == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->close(sock);
}

/*
 * Throw a connection away instead of closing it (ABI 0.50).
 *
 * `ag_net_close` promises TCP will deliver what is queued, and against a peer
 * that has stopped reading that promise is kept for ever - the connection, its
 * queue and every buffer on it are held until something takes the interface
 * down.  This resets it: the far end is told, the queue goes, the memory comes
 * back now.
 *
 * Only for a peer already judged gone.  -AG_ENOSYS on a kernel older than the
 * call, so a caller that wants either may fall back to close.
 */
/*
 * Bytes of stack this task has never used (ABI 0.51), or 0 on a kernel that
 * does not offer it - so a caller that must have an answer treats 0 as "do not
 * risk it" or as "cannot tell", whichever is safe for what it was about to do.
 */
static inline uint32_t ag_stack_left(void)
{
    const ag_task_api_t *t = g_ag_api->task;
    if (t == NULL || !AG_HAS(t, stack_left)) {
        return 0u;
    }
    return t->stack_left();
}

static inline ag_err_t ag_net_reset(ag_handle_t sock)
{
    if (g_ag_api->net == NULL || !AG_HAS(g_ag_api->net, reset)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->reset(sock);
}

static inline ag_err_t ag_net_set_nonblock(ag_handle_t sock, bool on)
{
    if (g_ag_api->net == NULL || g_ag_api->net->set_nonblock == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->set_nonblock(sock, on);
}

/*
 * A name into a host-order address (ABI 0.33).  A dotted quad is answered
 * without asking anybody, so this is also how one is read.  Blocks for as long
 * as the resolver takes - seconds, when a server is slow.
 */
static inline ag_err_t ag_net_resolve(const char *host, uint32_t *addr_out)
{
    if (g_ag_api->net == NULL || g_ag_api->net->resolve == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->net->resolve(host, addr_out);
}

/*
 * ABI 0.74: a TLS connection to host:port, handed back as an ordinary handle -
 * ag_net_send/recv/close/set_nonblock/reset all work on it.  By host NAME, so
 * the certificate can be checked against it.  -AG_ENOSYS on a system whose net
 * table predates this slot or whose build has no TLS; a negative handle on any
 * connect/handshake/certificate failure.
 */
static inline ag_handle_t ag_tls_connect(const char *host, uint16_t port,
                                         uint32_t timeout_ms)
{
    ag_handle_t (*fn)(const char *, uint16_t, uint32_t) =
        AG_GET(g_ag_api->net, tls_connect);
    return fn != NULL ? fn(host, port, timeout_ms) : (ag_handle_t)(-AG_ENOSYS);
}

/* ABI 0.75: restart the board (does not return when the system has it). */
static inline void ag_reboot(void)
{
    void (*fn)(void) = AG_GET(g_ag_api->sys, reboot);
    if (fn != NULL) {
        fn();
    }
}

/* ABI 0.75: a system image fed piece by piece into the spare app slot. */
static inline void *ag_ota_begin(uint32_t size)
{
    void *(*fn)(uint32_t) = AG_GET(g_ag_api->sys, ota_begin);
    return fn != NULL ? fn(size) : NULL;
}
static inline ag_err_t ag_ota_write(void *h, const void *buf, size_t len)
{
    ag_err_t (*fn)(void *, const void *, size_t) =
        AG_GET(g_ag_api->sys, ota_write);
    return fn != NULL ? fn(h, buf, len) : -AG_ENOSYS;
}
static inline ag_err_t ag_ota_end(void *h, bool activate)
{
    ag_err_t (*fn)(void *, bool) = AG_GET(g_ag_api->sys, ota_end);
    return fn != NULL ? fn(h, activate) : -AG_ENOSYS;
}
static inline void ag_ota_abort(void *h)
{
    void (*fn)(void *) = AG_GET(g_ag_api->sys, ota_abort);
    if (fn != NULL) {
        fn(h);
    }
}

/* ABI 0.76: rewrite the "usbdisk" partition from an image fed piece by piece. */
static inline void *ag_disk_begin(uint32_t size)
{
    void *(*fn)(uint32_t) = AG_GET(g_ag_api->sys, disk_begin);
    return fn != NULL ? fn(size) : NULL;
}
static inline ag_err_t ag_disk_write(void *h, const void *buf, size_t len)
{
    ag_err_t (*fn)(void *, const void *, size_t) =
        AG_GET(g_ag_api->sys, disk_write);
    return fn != NULL ? fn(h, buf, len) : -AG_ENOSYS;
}
static inline ag_err_t ag_disk_end(void *h)
{
    ag_err_t (*fn)(void *) = AG_GET(g_ag_api->sys, disk_end);
    return fn != NULL ? fn(h) : -AG_ENOSYS;
}

/* ---- power helpers (ABI 0.35+) ------------------------------------------ */

/*
 * Once round the loop is enough, and cheaper than it looks: this is a copy of a
 * small structure out of the kernel, with no lock and no work behind it.
 *
 * The pattern it is for:
 *
 *   ag_power_status_t p;
 *   if (ag_power_status(&p) == AG_OK && p.pending != p.mode) {
 *       if (p.pending_cpu_max_mhz < needed_mhz) {
 *           ag_power_answer(AG_POWER_UNFIT, "22 kHz tract");
 *       } else {
 *           ag_power_answer(AG_POWER_OK, NULL);
 *       }
 *   }
 *
 * On an automatic transition (p.cause == AG_POWER_AUTO) not answering costs
 * nothing: it is advisory, and an application that knows nothing about power
 * modes goes on exactly as it does now.
 *
 * On one a person typed (AG_POWER_USER) not answering is fatal - the process is
 * ended when the grace period runs out.  That is the trade the system makes on
 * purpose: an application left running at a third of its clock fails quietly,
 * and quietly is the one way it must not fail.  A program that has nothing to
 * decide says so once with ag_power_declare(AG_POWER_FIT_ANY, ...) and never
 * thinks about it again.
 */
static inline ag_err_t ag_power_status(ag_power_status_t *out)
{
    if (g_ag_api->power == NULL || g_ag_api->power->status == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->power->status(out);
}

/* AG_POWER_OK, AG_POWER_PARKED, or AG_POWER_HOLD with a reason to print. */
static inline ag_err_t ag_power_answer(ag_power_answer_t answer,
                                      const char *why)
{
    if (g_ag_api->power == NULL || g_ag_api->power->answer == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->power->answer(answer, why);
}

/*
 * Said once instead of answered every time, for the two kinds of program that
 * never poll: AG_POWER_FIT_ANY for one that plainly does not care, and
 * AG_POWER_FIT_FULL_ONLY for one that plainly does - a realtime path, which is
 * then left alone by the idle timer and ended by a person's command rather than
 * left to misbehave.  Goes when this process does.
 */
static inline ag_err_t ag_power_declare(ag_power_fitness_t fitness,
                                       const char *why)
{
    if (g_ag_api->power == NULL || g_ag_api->power->declare == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->power->declare(fitness, why);
}

/* ---- Wi-Fi monitor / raw injection (ABI 0.38) --------------------------- */

/*
 * The radio on no network: capture every frame on a channel, and inject frames
 * of the application's own making.  api->wifimon is NULL unless the build set
 * CONFIG_ARGON_NET_WIFI_MON (off by default) - ask ag_wifimon_available() first,
 * or read -AG_ENOSYS back.  start() enters promiscuous mode (a joined station
 * leaves its network); recv() waits up to timeout_ms (0 polls) for one frame,
 * returning its byte count or -AG_EAGAIN, and fills `meta` with rssi/channel and
 * the frame's real length; tx_raw() puts a complete 802.11 frame (no FCS) on the
 * current channel.
 */
static inline bool ag_wifimon_available(void)
{
    return g_ag_api->wifimon != NULL;
}
static inline ag_err_t ag_wifimon_start(void)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->start();
}
static inline ag_err_t ag_wifimon_stop(void)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->stop();
}
static inline ag_err_t ag_wifimon_channel(uint8_t primary)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->channel(primary);
}
static inline uint8_t ag_wifimon_channel_get(void)
{
    return (g_ag_api->wifimon == NULL) ? 0 : g_ag_api->wifimon->channel_get();
}
static inline ag_err_t ag_wifimon_filter(uint32_t mask)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->filter(mask);
}
static inline int32_t ag_wifimon_recv(void *buf, uint32_t max,
                                      ag_wifimon_frame_t *meta,
                                      uint32_t timeout_ms)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->recv(buf, max, meta, timeout_ms);
}
static inline ag_err_t ag_wifimon_tx(const void *frame, uint32_t len)
{
    if (g_ag_api->wifimon == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifimon->tx_raw(frame, len);
}
static inline void ag_wifimon_counters(uint32_t out[AG_WIFIMON_C_N])
{
    if (g_ag_api->wifimon != NULL) {
        g_ag_api->wifimon->counters(out);
    }
}
static inline uint32_t ag_wifimon_dropped(void)
{
    return (g_ag_api->wifimon == NULL) ? 0 : g_ag_api->wifimon->dropped();
}

/* ---- Wi-Fi station / access point / ESP-NOW (ABI 0.39) ------------------ */

/*
 * The radio as a network: find the networks in reach and join one, offer one of
 * the board's own, or throw datagrams at another board.  api->wifi is NULL on a
 * board with no radio (QEMU) - ask ag_wifi_available() first, or read -AG_ENOSYS
 * back.  The access-point and ESP-NOW calls are further gated by their own build
 * options: probe one with AG_HAS(ag_api()->wifi, ap_start) before relying on it,
 * or take the -AG_ENOSYS these wrappers return when the slot is NULL.  Raising
 * the radio costs a large contiguous slice of internal RAM, so a Wi-Fi tool is
 * usually run after `wifi on` has already raised it (see the ABI note).
 */
static inline bool ag_wifi_available(void) { return g_ag_api->wifi != NULL; }

static inline ag_err_t ag_wifi_start(void)
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->start();
}
static inline ag_err_t ag_wifi_stop(void)
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->stop();
}
static inline ag_err_t ag_wifi_scan(ag_wifi_ap_t *out, uint32_t max,
                                    uint32_t *found)
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->scan(out, max, found);
}
static inline ag_err_t ag_wifi_connect(const char *ssid, const char *pass,
                                       const uint8_t bssid[6])
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->connect(ssid, pass, bssid);
}
static inline ag_err_t ag_wifi_disconnect(void)
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->disconnect();
}
static inline ag_err_t ag_wifi_status(ag_wifi_status_t *out)
{
    if (g_ag_api->wifi == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->status(out);
}
static inline ag_err_t ag_wifi_ap_start(const char *ssid, const char *pass,
                                        uint8_t channel, bool hidden)
{
    if (!AG_HAS(g_ag_api->wifi, ap_start)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->ap_start(ssid, pass, channel, hidden);
}
static inline ag_err_t ag_wifi_ap_stop(void)
{
    if (!AG_HAS(g_ag_api->wifi, ap_stop)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->ap_stop();
}
static inline ag_err_t ag_wifi_ap_status(ag_wifi_ap_status_t *out)
{
    if (!AG_HAS(g_ag_api->wifi, ap_status)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->ap_status(out);
}
static inline ag_err_t ag_wifi_espnow_start(void)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_start)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_start();
}
static inline ag_err_t ag_wifi_espnow_stop(void)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_stop)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_stop();
}
static inline ag_err_t ag_wifi_espnow_self(uint8_t out[6])
{
    if (!AG_HAS(g_ag_api->wifi, espnow_self)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_self(out);
}
static inline ag_err_t ag_wifi_espnow_peer_add(const uint8_t mac[6],
                                               uint8_t channel,
                                               const uint8_t *key)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_peer_add)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_peer_add(mac, channel, key);
}
static inline ag_err_t ag_wifi_espnow_peer_del(const uint8_t mac[6])
{
    if (!AG_HAS(g_ag_api->wifi, espnow_peer_del)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_peer_del(mac);
}
static inline ag_err_t ag_wifi_espnow_send(const uint8_t mac[6],
                                           const void *data, uint32_t len)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_send)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_send(mac, data, len);
}
static inline int32_t ag_wifi_espnow_recv(uint8_t mac[6], void *buf,
                                          uint32_t max, uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_recv)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->wifi->espnow_recv(mac, buf, max, timeout_ms);
}
static inline uint32_t ag_wifi_espnow_dropped(void)
{
    if (!AG_HAS(g_ag_api->wifi, espnow_dropped)) {
        return 0;
    }
    return g_ag_api->wifi->espnow_dropped();
}

/* ------------------------------------------------------------------------ */
/* Threads of one job, across the nodes (ABI 0.52)                          */
/* ------------------------------------------------------------------------ */
/*
 * The shape of a program that uses these, whole:
 *
 *     static void grind(ag_clu_tid_t self, const void *arg, uint32_t len);
 *     static const ag_clu_entry_t k_entries[] = { { "grind", grind } };
 *
 *     int ag_main(int argc, char **argv)
 *     {
 *         if (ag_clu_start(k_entries, 1)) {
 *             return 0;   // this copy was a worker; it has done its share
 *         }
 *         ag_clu_node_t n[4];
 *         const int32_t nodes = ag_clu_nodes(n, 4);
 *         for (int32_t i = 0; i < nodes; i++) {
 *             for (uint8_t c = 0; c < n[i].cores; c++) {
 *                 ag_clu_spawn(i, "grind", &job, sizeof(job));
 *             }
 *         }
 *         ...collect with ag_clu_recv()...
 *     }
 *
 * Every one of these answers -AG_ENOSYS on a kernel older than 0.52 rather than
 * calling through a NULL table, so a program may use them and still start on an
 * older system - where nodes() reports one node and nothing spreads anywhere.
 */
static inline int32_t ag_clu_nodes(ag_clu_node_t *out, uint32_t max)
{
    if (!AG_HAS(g_ag_api->clu, nodes)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->nodes(out, max);
}
static inline bool ag_clu_start(const ag_clu_entry_t *tab, uint32_t n)
{
    if (!AG_HAS(g_ag_api->clu, start)) {
        return false;
    }
    return g_ag_api->clu->start(tab, n);
}
static inline ag_clu_tid_t ag_clu_spawn(int32_t node, const char *entry,
                                        const void *arg, uint32_t len)
{
    if (!AG_HAS(g_ag_api->clu, spawn)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->spawn(node, entry, arg, len);
}
static inline ag_err_t ag_clu_send(ag_clu_tid_t dst, const void *buf,
                                   uint32_t len, uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->clu, send)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->send(dst, buf, len, timeout_ms);
}
static inline int32_t ag_clu_recv(ag_clu_tid_t *from, void *buf, uint32_t cap,
                                  uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->clu, recv)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->recv(from, buf, cap, timeout_ms);
}
static inline ag_err_t ag_clu_join(ag_clu_tid_t t, uint32_t timeout_ms)
{
    if (!AG_HAS(g_ag_api->clu, join)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->join(t, timeout_ms);
}
static inline ag_clu_tid_t ag_clu_self(void)
{
    if (!AG_HAS(g_ag_api->clu, self)) {
        return -AG_ENOSYS;
    }
    return g_ag_api->clu->self();
}
static inline void ag_clu_done(void)
{
    if (AG_HAS(g_ag_api->clu, done)) {
        g_ag_api->clu->done();
    }
}

/* ---- the board as a USB device (ABI 0.55+) ------------------------------ */

/*
 * The card reader, on demand.  api->usbd is NULL unless the build has
 * CONFIG_ARGON_USB_MSC (off by default) - probe before calling, or read
 * -AG_ENOSYS back.  start() takes the USB port away from the console and
 * becomes a mass-storage device whose callbacks are the application's own
 * (see ag_usbd_msc_cbs_t); stop() tears it down and restores the console.
 * The console is unreachable from its USB port for the whole session, so the
 * application must end it on a host eject or a timeout, never a typed command.
 */
static inline bool ag_usbd_available(void) { return g_ag_api->usbd != NULL; }
static inline ag_err_t ag_usbd_start(const ag_usbd_msc_cbs_t *cbs)
{
    if (g_ag_api->usbd == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->usbd->start(cbs);
}
static inline ag_err_t ag_usbd_stop(void)
{
    if (g_ag_api->usbd == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->usbd->stop();
}
static inline ag_err_t ag_usbd_status(ag_usbd_status_t *out)
{
    if (g_ag_api->usbd == NULL || g_ag_api->usbd->status == NULL) {
        return -AG_ENOSYS;
    }
    return g_ag_api->usbd->status(out);
}

/* ---- the board as a USB network card (ABI 0.80+) ------------------------ */

/*
 * api->usbnet is NULL unless the build has CONFIG_ARGON_USB_NET, and absent
 * from a kernel older than 0.80 - both read as -AG_ENOSYS here.  start() moves
 * the console onto the device's own serial port (a new COM port on the
 * computer), so the shell survives the session and `netusb off` can end it.
 */
static inline const ag_usbnet_api_t *ag_usbnet__api(void)
{
    return AG__QUIET(AG__HAS(g_ag_api, usbnet) ? g_ag_api->usbnet : NULL);
}
static inline bool ag_usbnet_available(void) { return ag_usbnet__api() != NULL; }
static inline ag_err_t ag_usbnet_start(void)
{
    const ag_usbnet_api_t *u = ag_usbnet__api();
    return (u == NULL) ? -AG_ENOSYS : u->start();
}
static inline ag_err_t ag_usbnet_stop(void)
{
    const ag_usbnet_api_t *u = ag_usbnet__api();
    return (u == NULL) ? -AG_ENOSYS : u->stop();
}
static inline ag_err_t ag_usbnet_status(ag_usbnet_status_t *out)
{
    const ag_usbnet_api_t *u = ag_usbnet__api();
    return (u == NULL) ? -AG_ENOSYS : u->status(out);
}
/* Join a network and remember it, as `wifi connect` does. */
static inline ag_err_t ag_usbnet_join(const char *ssid, const char *pass)
{
    const ag_usbnet_api_t *u = ag_usbnet__api();
    return (u == NULL || u->join == NULL) ? -AG_ENOSYS : u->join(ssid, pass);
}

/* ---- crypto (ABI 0.71) --------------------------------------------------- */
/*
 * Ed25519 (RFC 8032) and SHA-256/SHA-512 (FIPS 180-4), done by the kernel.
 *
 * An image cannot carry its own: Monocypher is 46 KB of C and an image has
 * 64 KB of code for everything it does.  The shop used to keep a copy - 11 KB
 * of its 39 KB - to check three signatures, and this is the same maths, once,
 * for every program that needs it.
 *
 * The state is yours, so a hash can go over a file in chunks:
 *
 *     ag_sha512_t ctx;
 *     ag_sha512_init(&ctx);
 *     while (read(chunk)) { ag_sha512_update(&ctx, chunk, n); }
 *     ag_sha512_final(&ctx, digest);
 *
 * A build with CONFIG_ARGON_ENABLE_CRYPTO=n has no table at all, so probe with
 * ag_crypto_ready() and say so rather than computing with nothing.
 */
static inline const ag_crypto_api_t *ag__crypto(void)
{
    return AG_GET(g_ag_api, crypto);
}
static inline bool ag_crypto_ready(void)
{
    const ag_crypto_api_t *c = ag__crypto();
    return c != NULL && AG_HAS(c, ed25519_verify);
}

static inline void ag_sha256_init(ag_sha256_t *c)
{
    ag__crypto()->sha256_init(c);
}
static inline void ag_sha256_update(ag_sha256_t *c, const void *data,
                                    size_t len)
{
    ag__crypto()->sha256_update(c, data, len);
}
static inline void ag_sha256_final(ag_sha256_t *c, uint8_t out[32])
{
    ag__crypto()->sha256_final(c, out);
}
static inline void ag_sha256(const void *data, size_t len, uint8_t out[32])
{
    ag_sha256_t c;
    ag_sha256_init(&c);
    ag_sha256_update(&c, data, len);
    ag_sha256_final(&c, out);
}

static inline void ag_sha512_init(ag_sha512_t *c)
{
    ag__crypto()->sha512_init(c);
}
static inline void ag_sha512_update(ag_sha512_t *c, const void *data,
                                    size_t len)
{
    ag__crypto()->sha512_update(c, data, len);
}
static inline void ag_sha512_final(ag_sha512_t *c, uint8_t out[64])
{
    ag__crypto()->sha512_final(c, out);
}
static inline void ag_sha512(const void *data, size_t len, uint8_t out[64])
{
    ag_sha512_t c;
    ag_sha512_init(&c);
    ag_sha512_update(&c, data, len);
    ag_sha512_final(&c, out);
}

/* True when `sig` is `pub`'s signature over the len bytes at `msg`. */
static inline bool ag_ed25519_verify(const uint8_t sig[64], const void *msg,
                                     size_t len, const uint8_t pub[32])
{
    return ag__crypto()->ed25519_verify(sig, msg, len, pub);
}

/* ABI 0.84: `len` random bytes fit to make a key of.  False: this kernel has
 * no such call, and a program that needs a key must say so and stop. */
#if !defined(AG_APP_ABI_MINOR) || AG_APP_ABI_MINOR >= 84
static inline bool ag_random(void *buf, size_t len)
{
    const ag_crypto_api_t *c = ag__crypto();
    if (c == NULL || !AG_HAS(c, random)) {
        return false;
    }
    c->random(buf, len);
    return true;
}
#endif

/* ---- settings of this application (ABI 0.71) ----------------------------- */
/*
 * What this program must remember between runs, in `C:\CFG\<APP>.CFG` - one
 * file per program, named from the program's own name, so no program can name
 * another's and every program's settings are where a person would look.
 *
 * The format is the system's: `key = value`, comments with `;`.  A write
 * rewrites the file through a temporary, so a power cut leaves the old settings
 * rather than half of the new ones.
 *
 *     char dir[AG_PATH_MAX];
 *     if (ag_setting_get("install.dir", dir, sizeof(dir)) != AG_OK) {
 *         ag_strlcpy(dir, "C:\\APPS", sizeof(dir));
 *         (void)ag_setting_set("install.dir", dir);
 *     }
 */
static inline bool ag_settings_ready(void)
{
    return AG_HAS(g_ag_api->cfg, app_get) && AG_HAS(g_ag_api->cfg, app_set);
}

static inline ag_err_t ag_setting_get(const char *key, char *buf, size_t len)
{
    ag_err_t (*fn)(const char *, char *, size_t) =
        AG_GET(g_ag_api->cfg, app_get);
    return fn != NULL ? fn(key, buf, len) : -AG_ENOTSUP;
}

static inline int32_t ag_setting_get_int(const char *key, int32_t def)
{
    int32_t (*fn)(const char *, int32_t) = AG_GET(g_ag_api->cfg, app_get_int);
    return fn != NULL ? fn(key, def) : def;
}

static inline ag_err_t ag_setting_set(const char *key, const char *value)
{
    ag_err_t (*fn)(const char *, const char *) = AG_GET(g_ag_api->cfg, app_set);
    return fn != NULL ? fn(key, value) : -AG_ENOTSUP;
}

/* Where those settings are, for a message a person can act on. */
static inline ag_err_t ag_settings_path(char *buf, size_t len)
{
    ag_err_t (*fn)(char *, size_t) = AG_GET(g_ag_api->cfg, app_path);
    return fn != NULL ? fn(buf, len) : -AG_ENOTSUP;
}

#ifdef __cplusplus
}
#endif

#endif /* ARGON_ARGON_H */
