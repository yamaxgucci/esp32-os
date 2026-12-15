/*
 * ArgonOS - a private heap for the JavaScript engine (TLSF).
 *
 * Why not malloc: every malloc in a .AXE is a call into the kernel, which
 * takes a lock and walks the system heap.  QuickJS allocates for every
 * object, string and closure, and measured on the 2.8B that path made
 * allocation-heavy scripts twice as slow as the engine's own size-class
 * pages (objects 20k: 1856 ms against 1017 ms).  Those pages, in turn, keep
 * a third of their memory empty after a compile (a page goes back only when
 * every block in it is free).  This heap is both fast and tight: one region
 * taken from the arena once, Two-Level Segregated Fit inside it.
 *
 *  - O(1) malloc and free: a two-level bitmap finds a free list whose blocks
 *    are certainly big enough;
 *  - free blocks merge with their physical neighbours at once, so freed
 *    parser state becomes room for anything;
 *  - 4 bytes of overhead per allocated block, 8-byte alignment.
 *
 * Single-threaded: the engine runs on one task.  No locks.
 *
 * Block layout (32-bit):
 *
 *     [prev_phys][size|flags][payload ...................]
 *                 ^ header    ^ user pointer = header + 4
 *
 * `prev_phys` is meaningful only when the previous block is free, and then
 * it is stored in that free block's last word - so for a used block it costs
 * nothing.  Free blocks keep their list links at the start of the payload.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "jsheap.h"

#include <stdint.h>
#include <string.h>

#define ALIGN 8u
#define SL_LOG2 4u
#define SL_COUNT (1u << SL_LOG2)
#define FL_SHIFT (SL_LOG2 + 3u) /* sizes below 128 share one first level */
#define FL_MAX 30u
#define FL_COUNT (FL_MAX - FL_SHIFT + 1u)
#define SMALL_BLOCK (1u << FL_SHIFT)

#define F_FREE 1u
#define F_PREV_FREE 2u
#define SIZE_MASK (~(size_t)3)

typedef struct block {
    struct block *prev_phys; /* valid only if F_PREV_FREE is set */
    size_t size;             /* payload size | flags              */
    struct block *next_free; /* free blocks only                  */
    struct block *prev_free;
} block_t;

/* The header that precedes a payload: just `size`.  prev_phys lies in the
 * previous block's payload. */
#define HDR_OVERHEAD sizeof(size_t)
#define PAYLOAD_OFFSET (offsetof(block_t, size) + sizeof(size_t))
#define MIN_PAYLOAD (sizeof(block_t) - sizeof(block_t *)) /* links + prev_phys */
#define MAX_REQUEST ((size_t)1 << FL_MAX)

static struct {
    uint32_t fl_bitmap;
    uint32_t sl_bitmap[FL_COUNT];
    block_t *heads[FL_COUNT][SL_COUNT];
    block_t null_block;
    size_t total, used, peak;
    uint8_t *lo, *hi;
} H;

static inline size_t bsize(const block_t *b) { return b->size & SIZE_MASK; }
static inline int is_free(const block_t *b) { return (b->size & F_FREE) != 0; }
static inline int prev_free(const block_t *b) { return (b->size & F_PREV_FREE) != 0; }
static inline void *payload(block_t *b) { return (uint8_t *)b + PAYLOAD_OFFSET; }
static inline block_t *from_payload(const void *p)
{
    return (block_t *)((uint8_t *)p - PAYLOAD_OFFSET);
}
static inline block_t *next_phys(const block_t *b)
{
    return (block_t *)((uint8_t *)b + PAYLOAD_OFFSET + bsize(b) - sizeof(block_t *));
}

static inline int fls32(uint32_t x) { return x ? 31 - __builtin_clz(x) : -1; }
static inline int ffs32(uint32_t x) { return x ? __builtin_ctz(x) : -1; }

static void mapping(size_t size, unsigned *fl, unsigned *sl)
{
    if (size < SMALL_BLOCK) {
        *fl = 0;
        *sl = (unsigned)(size / (SMALL_BLOCK / SL_COUNT));
    } else {
        unsigned f = (unsigned)fls32((uint32_t)size);
        *sl = (unsigned)((size >> (f - SL_LOG2)) ^ SL_COUNT);
        *fl = f - (FL_SHIFT - 1u);
    }
}

/* Round a request up so that every block in the list it maps to fits. */
static void mapping_search(size_t size, unsigned *fl, unsigned *sl)
{
    if (size >= SMALL_BLOCK) {
        size += ((size_t)1 << (fls32((uint32_t)size) - SL_LOG2)) - 1;
    }
    mapping(size, fl, sl);
}

static block_t *find_suitable(unsigned *fl, unsigned *sl)
{
    uint32_t sl_map = H.sl_bitmap[*fl] & (~0u << *sl);
    if (!sl_map) {
        uint32_t fl_map = H.fl_bitmap & (~0u << (*fl + 1u));
        if (!fl_map) {
            return NULL;
        }
        *fl = (unsigned)ffs32(fl_map);
        sl_map = H.sl_bitmap[*fl];
    }
    *sl = (unsigned)ffs32(sl_map);
    return H.heads[*fl][*sl];
}

static void remove_free(block_t *b, unsigned fl, unsigned sl)
{
    block_t *prev = b->prev_free, *next = b->next_free;
    next->prev_free = prev;
    prev->next_free = next;
    if (H.heads[fl][sl] == b) {
        H.heads[fl][sl] = next;
        if (next == &H.null_block) {
            H.sl_bitmap[fl] &= ~(1u << sl);
            if (!H.sl_bitmap[fl]) {
                H.fl_bitmap &= ~(1u << fl);
            }
        }
    }
}

static void insert_free(block_t *b)
{
    unsigned fl, sl;
    mapping(bsize(b), &fl, &sl);
    block_t *cur = H.heads[fl][sl];
    b->next_free = cur;
    b->prev_free = &H.null_block;
    cur->prev_free = b;
    H.heads[fl][sl] = b;
    H.fl_bitmap |= 1u << fl;
    H.sl_bitmap[fl] |= 1u << sl;
}

static void unlink_block(block_t *b)
{
    unsigned fl, sl;
    mapping(bsize(b), &fl, &sl);
    remove_free(b, fl, sl);
}

static void mark_free(block_t *b)
{
    block_t *n = next_phys(b);
    n->prev_phys = b;
    n->size |= F_PREV_FREE;
    b->size |= F_FREE;
}

static void mark_used(block_t *b)
{
    block_t *n = next_phys(b);
    n->size &= ~(size_t)F_PREV_FREE;
    b->size &= ~(size_t)F_FREE;
}

/* Split `b` (free or about to be used) so its payload is `size`; the rest
 * becomes a free block.  Returns the remainder or NULL. */
static block_t *split(block_t *b, size_t size)
{
    size_t have = bsize(b);
    if (have < size + sizeof(block_t)) {
        return NULL;
    }
    block_t *rest = (block_t *)((uint8_t *)payload(b) + size - sizeof(block_t *));
    rest->size = (have - size - HDR_OVERHEAD) | F_FREE;
    b->size = size | (b->size & 3u);
    mark_free(rest);
    return rest;
}

static block_t *merge_prev(block_t *b)
{
    if (prev_free(b)) {
        block_t *p = b->prev_phys;
        unlink_block(p);
        p->size += bsize(b) + HDR_OVERHEAD;
        mark_free(p);
        return p;
    }
    return b;
}

static block_t *merge_next(block_t *b)
{
    block_t *n = next_phys(b);
    if (is_free(n)) {
        unlink_block(n);
        b->size += bsize(n) + HDR_OVERHEAD;
        mark_free(b);
    }
    return b;
}

/*
 * Payload sizes are 8k+4: a block is a 4-byte size word plus its payload, so
 * with every block starting on an 8-byte boundary the next one does too, and
 * every payload (block + 8) stays 8-aligned.  The smallest is 12: two list
 * links and the word that becomes the next block's prev_phys.
 */
static size_t adjust(size_t n)
{
    if (n > MAX_REQUEST) {
        return 0;
    }
    if (n < MIN_PAYLOAD) {
        n = MIN_PAYLOAD;
    }
    return ((n + HDR_OVERHEAD + ALIGN - 1) & ~(size_t)(ALIGN - 1)) - HDR_OVERHEAD;
}

int jsheap_init(void *mem, size_t bytes)
{
    memset(&H, 0, sizeof H);
    H.null_block.next_free = H.null_block.prev_free = &H.null_block;
    for (unsigned i = 0; i < FL_COUNT; i++) {
        for (unsigned j = 0; j < SL_COUNT; j++) {
            H.heads[i][j] = &H.null_block;
        }
    }
    uintptr_t start = ((uintptr_t)mem + ALIGN - 1) & ~(uintptr_t)(ALIGN - 1);
    uintptr_t end = ((uintptr_t)mem + bytes) & ~(uintptr_t)(ALIGN - 1);
    if (end <= start + 4 * sizeof(block_t)) {
        return -1;
    }
    /* The first block starts on the boundary, so its payload (block + 8) is
     * aligned; its prev_phys word is never read (F_PREV_FREE is clear).  The
     * pool ends with the sentinel's prev_phys and size words. */
    block_t *b = (block_t *)start;
    size_t room = end - start - 3 * HDR_OVERHEAD;
    size_t pool = ((room + HDR_OVERHEAD) & ~(size_t)(ALIGN - 1)) - HDR_OVERHEAD;
    b->size = pool | F_FREE;
    insert_free(b);
    /* A zero-sized used sentinel ends the region, so next_phys never runs
     * off the end. */
    block_t *sentinel = next_phys(b);
    sentinel->prev_phys = b;
    sentinel->size = 0 | F_PREV_FREE;
    H.total = pool;
    H.lo = (uint8_t *)start;
    H.hi = (uint8_t *)end;
    return 0;
}

void *jsheap_malloc(size_t n)
{
    size_t size = adjust(n);
    if (size == 0) {
        return NULL;
    }
    unsigned fl, sl;
    mapping_search(size, &fl, &sl);
    if (fl >= FL_COUNT) {
        return NULL;
    }
    block_t *b = find_suitable(&fl, &sl);
    if (b == NULL || b == &H.null_block) {
        return NULL;
    }
    remove_free(b, fl, sl);
    block_t *rest = split(b, size);
    if (rest) {
        insert_free(rest);
    }
    mark_used(b);
    H.used += bsize(b) + HDR_OVERHEAD;
    if (H.used > H.peak) {
        H.peak = H.used;
    }
    return payload(b);
}

void jsheap_free(void *p)
{
    if (p == NULL) {
        return;
    }
    block_t *b = from_payload(p);
    H.used -= bsize(b) + HDR_OVERHEAD;
    mark_free(b);
    b = merge_prev(b);
    b = merge_next(b);
    insert_free(b);
}

size_t jsheap_usable(const void *p)
{
    return p ? bsize(from_payload(p)) : 0;
}

void *jsheap_realloc(void *p, size_t n)
{
    if (p == NULL) {
        return jsheap_malloc(n);
    }
    if (n == 0) {
        jsheap_free(p);
        return NULL;
    }
    size_t size = adjust(n);
    if (size == 0) {
        return NULL;
    }
    block_t *b = from_payload(p);
    size_t cur = bsize(b);
    if (size <= cur) {
        /* Shrink in place; give the tail back if it is worth a block. */
        block_t *rest = split(b, size);
        if (rest) {
            H.used -= cur - size;
            merge_next(rest);
            insert_free(rest);
        }
        return p;
    }
    block_t *nx = next_phys(b);
    if (is_free(nx) && cur + bsize(nx) + HDR_OVERHEAD >= size) {
        /* Grow into the free neighbour. */
        H.used -= cur + HDR_OVERHEAD;
        unlink_block(nx);
        b->size += bsize(nx) + HDR_OVERHEAD;
        mark_used(b);
        block_t *rest = split(b, size);
        if (rest) {
            insert_free(rest);
        }
        H.used += bsize(b) + HDR_OVERHEAD;
        if (H.used > H.peak) {
            H.peak = H.used;
        }
        return p;
    }
    void *q = jsheap_malloc(n);
    if (q == NULL) {
        return NULL;
    }
    memcpy(q, p, cur);
    jsheap_free(p);
    return q;
}

void jsheap_stats(jsheap_stats_t *s)
{
    s->total = H.total;
    s->used = H.used;
    s->peak = H.peak;
    size_t largest = 0, free_bytes = 0;
    for (unsigned i = 0; i < FL_COUNT; i++) {
        for (unsigned j = 0; j < SL_COUNT; j++) {
            for (block_t *b = H.heads[i][j]; b != &H.null_block; b = b->next_free) {
                free_bytes += bsize(b);
                if (bsize(b) > largest) {
                    largest = bsize(b);
                }
            }
        }
    }
    s->free = free_bytes;
    s->largest = largest;
}

void jsheap_reset_peak(void) { H.peak = H.used; }

int jsheap_owns(const void *p)
{
    return (const uint8_t *)p >= H.lo && (const uint8_t *)p < H.hi;
}

size_t jsheap_used(void) { return H.used; }
size_t jsheap_peak(void) { return H.peak; }
