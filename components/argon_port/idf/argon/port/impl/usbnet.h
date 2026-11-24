/*
 * ArgonOS port: ESP-IDF - is there a USB network adapter in this build.
 *
 * A build option, not a chip fact: it needs the OTG peripheral and a radio,
 * and it is off unless a board asks (CONFIG_ARGON_USB_NET).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_IMPL_USBNET_H
#define ARGON_PORT_IMPL_USBNET_H

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if SOC_USB_OTG_SUPPORTED && defined(CONFIG_ARGON_USB_NET) && CONFIG_ARGON_USB_NET && \
    defined(CONFIG_ARGON_NET_WIFI) && CONFIG_ARGON_NET_WIFI
#define AG_PORT_HAS_USBNET 1
#else
#define AG_PORT_HAS_USBNET 0
#endif

#endif /* ARGON_PORT_IMPL_USBNET_H */
