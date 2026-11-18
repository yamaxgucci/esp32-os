/*
 * ArgonOS port: ESP-IDF - a code arena that lives in PSRAM, mapped into both
 * the data and the instruction bus so the loader can write it and the
 * processor can run it.
 *
 * The contract and the reason are in argon/port/execmem.h.  What is here is the
 * ESP32-S3 mechanics: the external-memory MMU maps 64 KB pages, PSRAM can carry
 * MMU_MEM_CAP_EXEC, and the same physical page reached through the data window
 * is writable.  So one PSRAM allocation, its physical address handed to
 * esp_mmu_map as a second (executable) view, gives the two aliases the loader
 * needs.
 *
 * A build without PSRAM, or a chip whose PSRAM does not reach the instruction
 * bus, compiles the stub at the bottom and answers -AG_ENOTSUP, and the loader
 * keeps its internal-SRAM arena.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <argon/port/execmem.h>
#include <argon/port/flash.h>

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if defined(CONFIG_SPIRAM) && defined(SOC_MMU_PAGE_SIZE)
#define AG_EXECMEM_HAVE 1
#endif

#if defined(CONFIG_SPIRAM)

#include <string.h>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mmu_map.h"
#include "soc/soc_caps.h"

#define TAG "execmem"

/* The external-memory MMU maps in pages this big; a mapping must be a whole
 * number of them and start on one. */
#ifndef CONFIG_MMU_PAGE_SIZE
#define AG_MMU_PAGE 0x10000u
#else
#define AG_MMU_PAGE CONFIG_MMU_PAGE_SIZE
#endif

/*
 * The writable allocation behind one mapping, kept so unmap can both return the
 * instruction-window view to the MMU and free the PSRAM.  One is enough: the
 * arena maps once for the life of the system.
 */
static void *s_writable_base;

static size_t align_up(size_t v, size_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

static ag_err_t execmem_map_here(size_t bytes, void **exec, void **writable,
                                 ag_port_map_t *out);

typedef struct {
    size_t         bytes;
    void         **exec;
    void         **writable;
    ag_port_map_t *out;
    ag_err_t       result;
} map_req_t;

static void map_call(void *arg)
{
    map_req_t *r = (map_req_t *)arg;
    r->result = execmem_map_here(r->bytes, r->exec, r->writable, r->out);
}

/*
 * On an internal stack (18 Nov 2026).  esp_mmu_map rewrites the MMU with the
 * cache off, and the first program to load makes this arena - from its own
 * task, whose stack is in PSRAM when internal SRAM was short.  With the cache
 * off that stack cannot be reached: on the KVM dongle and the S3-CAM the load
 * stopped right here ("loading" for good, the console with it), found with
 * markers printed straight to the UART.  Same door as mapping flash.
 */
ag_err_t ag_port_execmem_map(size_t bytes, void **exec, void **writable,
                             ag_port_map_t *out)
{
    map_req_t r = {bytes, exec, writable, out, -AG_EIO};
    if (!ag_port_flash_run_internal(map_call, &r)) {
        map_call(&r);
    }
    return r.result;
}

static ag_err_t execmem_map_here(size_t bytes, void **exec, void **writable,
                                 ag_port_map_t *out)
{
    if (exec == NULL || writable == NULL || out == NULL || bytes == 0) {
        return -AG_EINVAL;
    }

    const size_t size = align_up(bytes, AG_MMU_PAGE);

    /*
     * A page-aligned PSRAM block.  The data window is a linear map, so a
     * 64 KB-aligned virtual address is a 64 KB-aligned physical one, which is
     * what esp_mmu_map needs for the executable view.
     */
    void *w = heap_caps_aligned_alloc(AG_MMU_PAGE, size, MALLOC_CAP_SPIRAM);
    if (w == NULL) {
        ESP_LOGW(TAG, "no %u KB of PSRAM for the code arena",
                 (unsigned)(size / 1024u));
        return -AG_ENOMEM;
    }

    esp_paddr_t   paddr = 0;
    mmu_target_t  target = MMU_TARGET_PSRAM0;
    esp_err_t     err = esp_mmu_vaddr_to_paddr(w, &paddr, &target);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "vaddr_to_paddr: %s", esp_err_to_name(err));
        heap_caps_free(w);
        return -AG_EIO;
    }

    void *x = NULL;
    err = esp_mmu_map(paddr, size, MMU_TARGET_PSRAM0,
                      MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ,
                      ESP_MMU_MMAP_FLAG_PADDR_SHARED, &x);
    if (err != ESP_OK) {
        /* The physical page is already mapped writable; PADDR_SHARED is meant
         * to allow a second view of it, but say so plainly if it is refused. */
        ESP_LOGW(TAG, "mmu_map exec: %s", esp_err_to_name(err));
        heap_caps_free(w);
        return -AG_ENOTSUP;
    }

    s_writable_base = w;
    *writable = w;
    *exec = x;
    *out = (ag_port_map_t)(uintptr_t)x;
    ESP_LOGI(TAG, "code arena in PSRAM: %u KB, write %p exec %p",
             (unsigned)(size / 1024u), w, x);
    return AG_OK;
}

static void unmap_call(void *arg)
{
    (void)esp_mmu_unmap(arg);
}

void ag_port_execmem_unmap(ag_port_map_t h)
{
    if (h != 0) {
        /* MMU work, so on an internal stack - see ag_port_execmem_map. */
        if (!ag_port_flash_run_internal(unmap_call, (void *)(uintptr_t)h)) {
            unmap_call((void *)(uintptr_t)h);
        }
    }
    if (s_writable_base != NULL) {
        heap_caps_free(s_writable_base);
        s_writable_base = NULL;
    }
}

#else /* no PSRAM: nothing to map */

ag_err_t ag_port_execmem_map(size_t bytes, void **exec, void **writable,
                             ag_port_map_t *out)
{
    (void)bytes;
    (void)exec;
    (void)writable;
    (void)out;
    return -AG_ENOTSUP;
}

void ag_port_execmem_unmap(ag_port_map_t h) { (void)h; }

#endif /* CONFIG_SPIRAM */

/*
 * Making written code fetchable.  The loader calls this for every image it
 * places in memory, wherever that is, and this decides whether there is any
 * work: there is for PSRAM (behind the cache on every chip), and for internal
 * memory only where the L1 caches stand in front of it too - the P4, whose L2
 * memory is reached through them, data and instruction separately.  The S3's,
 * the ESP32's and the C6's SRAM have no cache before them, and esp_cache_msync
 * would refuse such an address with an error in the log.
 */
#if defined(CONFIG_SPIRAM) || SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
#include "esp_cache.h"
#include "esp_memory_utils.h"
#if SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
#include "freertos/FreeRTOS.h"
#include "hal/cache_ll.h"

static portMUX_TYPE s_icache_lock = portMUX_INITIALIZER_UNLOCKED;
#endif

typedef struct {
    void  *writable;
    size_t bytes;
} sync_req_t;

static void execmem_sync_here(void *arg);

/*
 * Run where the stack is internal (18 Nov 2026).  The write-back below holds
 * the cache's way to PSRAM while it works, and a caller whose own stack is in
 * PSRAM - a program's task, loading itself, when internal SRAM was short -
 * then waits on its next push for something only it can finish: on the KVM
 * dongle the task spun at 100% inside ag_loader_load and never ran.  Same door
 * as mapping (ag_port_flash_run_internal), which calls straight through when
 * the stack is internal already.
 */
void ag_port_execmem_sync(void *writable, size_t bytes)
{
    if (writable == NULL || bytes == 0) {
        return;
    }
    sync_req_t r = {writable, bytes};
    if (!ag_port_flash_run_internal(execmem_sync_here, &r)) {
        execmem_sync_here(&r);
    }
}

static void execmem_sync_here(void *arg)
{
    const sync_req_t *r = (const sync_req_t *)arg;
    void *const       writable = r->writable;
    const size_t      bytes = r->bytes;
#if !SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
    if (!esp_ptr_external_ram(writable)) {
        return;
    }
#endif
    /*
     * Two steps, and both matter.  The bytes were written through the data
     * cache, so push them out of it (C2M); then the instruction cache may hold
     * the old contents of these addresses - on the P4 the arena is one block
     * that every program is loaded into in turn - so drop those lines.
     *
     * The second step is not esp_cache_msync.  It was, as INVALIDATE|TYPE_INST,
     * and IDF refuses that combination ("C2M direction doesn't support
     * instruction type", seen on the Stamp-P4 on 28 Oct 2026) - so the
     * instruction cache was never dropped on any chip, the S3's PSRAM arena
     * included, and a stale line went unnoticed only because nothing had
     * happened to hold one.  C2M|INVALIDATE would drop the instruction lines
     * but the data lines with them, and the range is not cache-line aligned: a
     * neighbour's byte written by the other core between the two steps would be
     * lost.  So the instruction cache alone, level 1, every core's.  On the P4
     * a miss there is filled from L2 memory, or for PSRAM from the L2 cache,
     * which is what the first step wrote into.
     *
     * The P4 only.  The S3's cache_ll_invalidate_addr ignores the type and
     * drops data lines too (Cache_Invalidate_Addr), which is the race above;
     * and its PSRAM arena runs through a second mapping, so the lines to drop
     * are at the executable alias, an address this contract does not carry.
     * The S3 keeps what it has always effectively had: the write-back alone.
     */
    (void)esp_cache_msync(writable, bytes,
                          ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                          ESP_CACHE_MSYNC_FLAG_UNALIGNED);
#if SOC_CACHE_INTERNAL_MEM_VIA_L1CACHE
    portENTER_CRITICAL_SAFE(&s_icache_lock);
    cache_ll_invalidate_addr(1, CACHE_TYPE_INSTRUCTION, CACHE_LL_ID_ALL,
                             (uint32_t)(uintptr_t)writable, (uint32_t)bytes);
    portEXIT_CRITICAL_SAFE(&s_icache_lock);
#endif
}
#else
void ag_port_execmem_sync(void *writable, size_t bytes)
{
    (void)writable;
    (void)bytes;
}
#endif

/*
 * CODE FROM THE INTERNAL HEAP (9 Oct 2026).
 *
 * On the S3 instruction RAM and data RAM are one SRAM seen through two buses,
 * and with memory protection off IDF's heap hands out a block of it as code:
 * heap_caps_malloc(MALLOC_CAP_EXEC) returns the instruction-bus address, and
 * heap_caps_free takes it back.  The loader used to reserve a fixed arena at
 * link time for this, held whether a program ran or not; this is the same
 * memory asked for when a program loads and given back when it ends.
 *
 * MALLOC_CAP_RETENTION is there to exclude RTC fast memory, which also says
 * EXEC but sits on a slow bus: of the regions that can execute, only the
 * D/IRAM carries it.  The block is over-allocated by 16 because the heap's
 * EXEC path returns a word past the start (it keeps the data-bus address
 * there), and the loader wants code 16-aligned.
 *
 * The loader writes through the data-bus alias of the block and the code runs
 * through the instruction-bus one.  Writing through the instruction bus works
 * too - the link-time arena has always been filled that way - but stores there
 * are half the speed: 40 KB took 400-460 us against 215 us through the data
 * bus, measured on the S3-Zero (9 Oct 2026).
 */
#if CONFIG_IDF_TARGET_ESP32S3 && !CONFIG_ESP_SYSTEM_MEMPROT_FEATURE
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"

void *ag_port_execmem_alloc(size_t bytes, void **writable, void **raw)
{
    *writable = NULL;
    *raw = NULL;
    void *p = heap_caps_malloc(bytes + 16u, MALLOC_CAP_EXEC | MALLOC_CAP_RETENTION);
    if (p == NULL) {
        return NULL;
    }
    if (!esp_ptr_in_diram_iram(p)) {
        heap_caps_free(p);
        return NULL;
    }
    *raw = p;
    void *const exec = (void *)(((uintptr_t)p + 15u) & ~(uintptr_t)15u);
    *writable = esp_ptr_diram_iram_to_dram(exec);
    return exec;
}

void ag_port_execmem_free(void *raw) { heap_caps_free(raw); }

bool ag_port_execmem_from_data(void) { return true; }

#elif CONFIG_IDF_TARGET_ESP32
/*
 * The original ESP32 (9 Oct 2026, the CYD): what IDF leaves of the 128 KB of
 * instruction RAM goes to the heap as its own region - 66 KB on the CYD,
 * "heap_init: At 4008F770 len 00010890 (66 KiB): IRAM" - which nothing but
 * code can use: it takes 32-bit accesses only.  So a program's code can run
 * from there instead of from flash, and it costs no data memory at all.
 *
 * Only that region.  The D/IRAM above it also says EXEC, but it is data RAM
 * seen backwards through the instruction bus, and on this board data RAM is
 * what everything else is short of.  Written through the address it runs from,
 * in 32-bit words, as the link-time arena in the same memory always was.
 */
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"

void *ag_port_execmem_alloc(size_t bytes, void **writable, void **raw)
{
    *writable = NULL;
    *raw = NULL;
    void *p = heap_caps_malloc(bytes + 16u, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT);
    if (p == NULL) {
        return NULL;
    }
    if (!esp_ptr_in_iram(p) || esp_ptr_in_diram_iram(p)) {
        heap_caps_free(p);
        return NULL;
    }
    *raw = p;
    void *const exec = (void *)(((uintptr_t)p + 15u) & ~(uintptr_t)15u);
    *writable = exec;
    return exec;
}

void ag_port_execmem_free(void *raw) { heap_caps_free(raw); }

bool ag_port_execmem_from_data(void) { return false; }

#else /* other chips: not tried, so not offered */

void *ag_port_execmem_alloc(size_t bytes, void **writable, void **raw)
{
    (void)bytes;
    *writable = NULL;
    *raw = NULL;
    return NULL;
}

void ag_port_execmem_free(void *raw) { (void)raw; }

bool ag_port_execmem_from_data(void) { return true; }

#endif
