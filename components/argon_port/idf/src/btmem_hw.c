/*
 * ArgonOS port: ESP-IDF - where the NimBLE host's memory comes from.
 *
 * ESP-IDF asks at build time: the host's pools are either all internal or all
 * PSRAM (CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_*), and the PSRAM choice fails
 * outright on a board without it.  Wi-Fi has the better rule -
 * CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP: PSRAM first, internal when there is
 * none or it is full - and this gives the host the same one, decided at each
 * allocation, so no board has to be configured for it.
 *
 * The two allocators are routed here with --wrap (see CMakeLists.txt); the
 * host frees with heap_caps_free, which takes either kind.  IRAM like the
 * originals, which IDF keeps there for callers that run with the cache off.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "sdkconfig.h"

#if CONFIG_BT_NIMBLE_ENABLED

#include <stddef.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"

void *__wrap_nimble_mem_malloc(size_t size);
void *__wrap_nimble_mem_calloc(size_t n, size_t size);

IRAM_ATTR void *__wrap_nimble_mem_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

IRAM_ATTR void *__wrap_nimble_mem_calloc(size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

#endif
