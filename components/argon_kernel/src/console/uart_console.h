/*
 * ArgonOS - UART console endpoint (kernel private).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_UART_CONSOLE_H
#define ARGON_UART_CONSOLE_H

#include <argon/abi.h>

/*
 * Installs the UART driver on `port` and registers it as a console endpoint.
 * Pin assignment is left alone, so the port keeps whatever the bootloader and
 * the board pack already configured.
 */
ag_err_t ag_uart_console_attach(int port, int baud);

/*
 * Takes `port` back off the console: the console task stops reading it and
 * stops rendering to it, but the UART driver stays installed, so the caller can
 * go on using ag_port_uart_* on it directly.  This is what the raw serial
 * bridge (`uartbridge`) does to free UART0 - the console is silent afterwards,
 * by design, until a reset.  A no-op if the port was not a console endpoint.
 */
void ag_uart_console_detach(int port);

/*
 * The same port lent to one process as plain bytes, and taken back
 * (ag_con_api_t::wire_open).  Read and write are the owner's alone: -AG_EPERM
 * for anybody else.  proc_ended() is for the process table: whatever way the
 * owner went, the console gets its port back.
 */
ag_err_t ag_uart_wire_open(ag_pid_t pid, uint32_t baud);
int32_t  ag_uart_wire_read(ag_pid_t pid, void *buf, size_t len,
                           uint32_t timeout_ms);
int32_t  ag_uart_wire_write(ag_pid_t pid, const void *buf, size_t len);
ag_err_t ag_uart_wire_close(ag_pid_t pid);
void     ag_uart_wire_proc_ended(ag_pid_t pid);
/* True while `task` is inside the port's driver on the wire's behalf, where
 * deleting it would leave the driver's mutex taken for good. */
bool     ag_uart_wire_task_in_port(const void *task);

#endif /* ARGON_UART_CONSOLE_H */
