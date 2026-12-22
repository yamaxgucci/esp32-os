/*
 * ArgonOS - UART console endpoint.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "console/uart_console.h"

#include <stdatomic.h>

#include <argon/console.h>
#include <argon/proc.h>

#include <argon/port/task.h>
#include <argon/port/time.h>
#include <argon/port/uart.h>

/*
 * 2 KB rather than 1: this is what absorbs the bytes already in flight when the
 * console sends XOFF, and at 115200 baud a kilobyte is only 89 ms of line.
 */
#define AG_UART_RX_BUFFER 2048

typedef struct {
    int port;
} ag_uart_ctx_t;

static ag_uart_ctx_t s_ports[AG_PORT_UART_PORTS];

static int32_t uart_ep_write(void *ctx, const char *data, size_t len)
{
    const ag_uart_ctx_t *u = (const ag_uart_ctx_t *)ctx;
    return ag_port_uart_write(u->port, data, len);
}

static int32_t uart_ep_read(void *ctx, uint8_t *buf, size_t len)
{
    const ag_uart_ctx_t *u = (const ag_uart_ctx_t *)ctx;
    /* Zero timeout: the console task polls, it does not wait here. */
    const int32_t n = ag_port_uart_read(u->port, buf, len, 0);
    return (n < 0) ? 0 : n;
}

static const ag_con_transport_t k_uart_transport = {
    .name = "uart",
    .write = uart_ep_write,
    .read = uart_ep_read,
};

ag_err_t ag_uart_console_attach(int port, int baud)
{
    if (port < 0 || port >= AG_PORT_UART_PORTS) {
        return -AG_EINVAL;
    }

    const ag_port_uart_cfg_t cfg = {
        .baud = (uint32_t)baud,
        .data_bits = 8,
        .parity = 0,
        .stop_bits = 1,
    };

    const ag_err_t err = ag_port_uart_open(port, &cfg, AG_UART_RX_BUFFER, 0);
    if (err != AG_OK) {
        return err;
    }
    /*
     * Each byte in as it comes.  By default the UART hands bytes over 120 at
     * a time and the last few of a burst only when the line has been idle for
     * ten characters - and the last few are the Enter that ends a line.
     *
     * Espressif's QEMU loses that idle-line interrupt when the host is slow:
     * its timer is one-shot, and if it fires while the interrupt handler is
     * still busy with the previous block, the handler clears it without taking
     * the new bytes.  They then sit in the FIFO until something else arrives.
     * On the test PC once it became a VM (7 Nov 2026, 2.6x slower than the
     * laptop) every `recv` in `argon test -Put` ended that way: 109 bytes in
     * the FIFO (read with gdb), threshold 120, no timeout raised, `END` never
     * seen - and the transfer looked a hundred times slower than it was.  With
     * the FIFO-full interrupt at one byte, which QEMU computes from the FIFO's
     * level rather than from a timer, the same transfer took 4 s.
     *
     * On a board this costs an interrupt per byte while bytes arrive - a few
     * thousand a second during a paste, nothing at a prompt - and a keystroke
     * no longer waits for the line to go quiet.
     */
    (void)ag_port_uart_rx_eager(port);

    s_ports[port].port = port;
    return ag_console_attach(&k_uart_transport, &s_ports[port]);
}

void ag_uart_console_detach(int port)
{
    if (port < 0 || port >= AG_PORT_UART_PORTS) {
        return;
    }
    /* Detach by the same ctx we attached with; the driver is left installed so
     * the caller keeps a working port to read and write directly. */
    ag_console_detach(&s_ports[port]);
}

/*
 * The console's cable, lent.
 *
 * AG_PID_KERNEL is "nobody": the kernel has no use for it.  The owner is a
 * claim, taken with a compare-and-swap, because two programs may ask at once
 * and the port must be detached by exactly one of them.
 */
#define AG_CONSOLE_BAUD 115200

static _Atomic(uint32_t) s_wire_owner = (uint32_t)AG_PID_KERNEL;

/*
 * The task that is inside the port's driver for the wire right now.  The
 * driver takes a mutex of its own for every read and write, and a task deleted
 * holding it leaves a console nobody can type into: a kill waits this out, as
 * it does the console's lock and a device's (holds_kernel_lock).  So the
 * waiting is done outside, and the driver is entered only for bytes that are
 * already there.
 */
static _Atomic(void *) s_wire_task;

bool ag_uart_wire_task_in_port(const void *task)
{
    return task != NULL && atomic_load(&s_wire_task) == task;
}

static int32_t wire_take(void *buf, size_t len)
{
    atomic_store(&s_wire_task, (void *)ag_port_task_self());
    const int32_t n = ag_port_uart_read(AG_PORT_UART_CONSOLE, buf, len, 0);
    atomic_store(&s_wire_task, NULL);
    return n;
}

static bool wire_is(ag_pid_t pid)
{
    return pid != AG_PID_KERNEL && atomic_load(&s_wire_owner) == (uint32_t)pid;
}

ag_err_t ag_uart_wire_open(ag_pid_t pid, uint32_t baud)
{
    if (AG_PORT_UART_CONSOLE < 0) {
        return -AG_ENODEV;
    }
    if (pid == AG_PID_KERNEL) {
        return -AG_EPERM;
    }
    uint32_t nobody = (uint32_t)AG_PID_KERNEL;
    if (!atomic_compare_exchange_strong(&s_wire_owner, &nobody, (uint32_t)pid)) {
        return -AG_EBUSY;
    }

    /* Off the console first: after this nothing draws on the port. */
    ag_uart_console_detach(AG_PORT_UART_CONSOLE);
    (void)ag_port_uart_tx_wait(AG_PORT_UART_CONSOLE, 200);

    if (baud != 0 && baud != AG_CONSOLE_BAUD) {
        const ag_port_uart_cfg_t cfg = {
            .baud = baud, .data_bits = 8, .parity = 0, .stop_bits = 1,
        };
        const ag_err_t err = ag_port_uart_config(AG_PORT_UART_CONSOLE, &cfg);
        if (err != AG_OK) {
            (void)ag_uart_wire_close(pid);
            return err;
        }
    }
    return AG_OK;
}

int32_t ag_uart_wire_read(ag_pid_t pid, void *buf, size_t len,
                          uint32_t timeout_ms)
{
    if (!wire_is(pid)) {
        return -AG_EPERM;
    }
    if (buf == NULL || len == 0) {
        return -AG_EINVAL;
    }
    const int64_t until = ag_port_us() + (int64_t)timeout_ms * 1000;
    for (;;) {
        const int32_t n = wire_take(buf, len);
        if (n != 0) {
            return n;
        }
        if (ag_port_us() >= until) {
            return 0;
        }
        ag_port_task_delay(ag_port_ms_to_ticks(1));
    }
}

int32_t ag_uart_wire_write(ag_pid_t pid, const void *buf, size_t len)
{
    if (!wire_is(pid)) {
        return -AG_EPERM;
    }
    if (buf == NULL || len == 0) {
        return -AG_EINVAL;
    }
    atomic_store(&s_wire_task, (void *)ag_port_task_self());
    const int32_t n = ag_port_uart_write(AG_PORT_UART_CONSOLE, buf, len);
    atomic_store(&s_wire_task, NULL);
    return n;
}

ag_err_t ag_uart_wire_close(ag_pid_t pid)
{
    if (!wire_is(pid)) {
        return -AG_EPERM;
    }
    /* The last answer leaves before the console starts drawing over it, and
     * what is still arriving was not typed by anybody. */
    (void)ag_port_uart_tx_wait(AG_PORT_UART_CONSOLE, 500);
    (void)ag_port_uart_flush(AG_PORT_UART_CONSOLE);
    /* The console before the claim: a second owner must find it attached. */
    const ag_err_t err =
        ag_uart_console_attach(AG_PORT_UART_CONSOLE, AG_CONSOLE_BAUD);
    atomic_store(&s_wire_owner, (uint32_t)AG_PID_KERNEL);
    return err;
}

void ag_uart_wire_proc_ended(ag_pid_t pid)
{
    if (wire_is(pid)) {
        (void)ag_uart_wire_close(pid);
    }
}
