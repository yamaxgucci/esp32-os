/*
 * ArgonOS port contract - the board as a USB network adapter for a PC.
 *
 * The board plugged into a computer is a wired network card as far as that
 * computer can tell, and the cable behind the card is this board's Wi-Fi
 * station: every Ethernet frame the computer sends goes out on the radio as it
 * is, and every frame the radio receives for the station goes down the USB.
 * The computer takes its address from the network the board joined, the same
 * way a laptop plugged into the router would.  Nothing is installed over there:
 * the device is CDC-NCM, and Windows 10 binds its own UsbNcm driver to it from
 * a Microsoft OS 2.0 descriptor (Windows 11, Linux and macOS bind it by class).
 *
 * Why a wired card and not a Wi-Fi card: USB has no class for a wireless
 * adapter.  Every USB Wi-Fi stick needs a vendor driver; an Ethernet one does
 * not.  So the network is chosen on the board (`wifi scan`, `wifi connect`)
 * and the computer sees only a cable that is plugged in or not.
 *
 * The same cable carries a serial port beside the card, and the console moves
 * onto it for the session: this chip has one internal USB PHY, the
 * USB-Serial-JTAG console wants it and so does the OTG device, and only one can
 * have it.  The kernel moves the console endpoint; the port only provides the
 * bytes.  Opening that port at 1200 baud puts the chip in its ROM download mode
 * - the way to flash a board whose only USB is now a network card, without
 * reaching for the BOOT button.
 *
 * What a port must supply, when AG_PORT_HAS_USBNET is 1:
 *
 *   ag_err_t ag_port_usbnet_start(void)
 *   ag_err_t ag_port_usbnet_stop(void)
 *   ag_err_t ag_port_usbnet_status(ag_usbnet_status_t *out)
 *   int32_t  ag_port_usbnet_con_read(void *buf, uint32_t len)
 *   int32_t  ag_port_usbnet_con_write(const void *buf, uint32_t len)
 *
 * Contract:
 *
 * - start() takes the PHY from the USB-Serial-JTAG console, enumerates the
 *   composite device and from then on bridges the station's frames.  It does
 *   not join a network: the link the computer sees is up exactly while the
 *   station is associated, and follows it.
 * - While the session runs the station belongs to the computer.  Frames that
 *   arrive for it go down the USB and not to this board's own IP stack - the
 *   two would share one MAC address, and a router that hands out one lease per
 *   address would give both the same IP.  stop() gives the frames back.
 * - con_read and con_write never block.  Writes while nobody has the port open
 *   are swallowed and reported as written: a console with no listener is not
 *   an error and must not stall whoever prints.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_USBNET_H
#define ARGON_PORT_USBNET_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/abi.h>

#include <argon/port/impl/usbnet.h>

#if AG_PORT_HAS_USBNET

ag_err_t ag_port_usbnet_start(void);
ag_err_t ag_port_usbnet_stop(void);
ag_err_t ag_port_usbnet_status(ag_usbnet_status_t *out);
int32_t  ag_port_usbnet_con_read(void *buf, uint32_t len);
int32_t  ag_port_usbnet_con_write(const void *buf, uint32_t len);

#endif /* AG_PORT_HAS_USBNET */

#endif /* ARGON_PORT_USBNET_H */
