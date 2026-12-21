/*
    Malloc/etc. interrupt locking wrappers

    Copyright (c) 2022 Earle F. Philhower, III <earlephilhower@yahoo.com>

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#ifdef GPIO_PIN_PSRAM_CS

#include <stdio.h>
#include <malloc.h>
#include <hardware/sync.h>
#include <pico/platform.h>

#include "psram.h"

extern void *__real_malloc(size_t size);

extern void *__real_calloc(size_t count, size_t size);

extern void *__real_realloc(void *mem, size_t size);

extern void __real_free(void *mem);

#ifdef GPIO_PIN_PSRAM_CS
extern uint8_t __psram_start__;
extern uint8_t __psram_heap_start__;

static void *__ram_start = (void *) 0x20000000; // TODO - Is there a SDK exposed variable/macro?
#endif

// One lock for both heaps: a hardware spinlock with interrupts disabled, so the
// allocators are safe from both cores and from interrupt handlers (newlib's malloc
// is not locked across cores once pico_malloc is skipped, and TLSF is not locked at all).
#include <stdint.h>
#include <string.h>
#include <hardware/sync/spin_lock.h>

static inline uint32_t heap_lock(void) {
    return spin_lock_blocking(spin_lock_instance(PICO_SPINLOCK_ID_OS2));
}

static inline void heap_unlock(uint32_t save) {
    spin_unlock(spin_lock_instance(PICO_SPINLOCK_ID_OS2), save);
}

static inline int is_psram_ptr(const void *mem) {
    return mem && mem < __ram_start;
}

void *pmalloc(size_t size) {
    const uint32_t save = heap_lock();
    void *rc = __psram_malloc(size);
    heap_unlock(save);
    return rc;
}

void *smalloc(size_t size) {
    const uint32_t save = heap_lock();
    void *rc = __real_malloc(size);
    heap_unlock(save);
    return rc;
}

void *pcalloc(size_t count, size_t size) {
    const uint32_t save = heap_lock();
    void *rc = __psram_calloc(count, size);
    heap_unlock(save);
    return rc;
}

extern char __StackLimit;
extern char __bss_end__;

// SRAM heap headroom, in bytes (may be negative)
static inline long free_heap(void) {
    const long total = &__StackLimit - &__bss_end__;
    return total - (long) mallinfo().uordblks;
}

// keep ~10 KB of SRAM heap for the SDK/newlib; above that, or if SRAM is fragmented, use PSRAM
static inline int use_psram(size_t size) {
    return free_heap() < (long) size + 10 * 1024;
}

void *__wrap_malloc(size_t size) {
    const uint32_t save = heap_lock();
    void *rc = use_psram(size) ? __psram_malloc(size) : NULL;
    if (!rc) rc = __real_malloc(size);
    if (!rc) rc = __psram_malloc(size);
    heap_unlock(save);
    return rc;
}

void *__wrap_calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) return NULL;
    const size_t total = count * size;
    const uint32_t save = heap_lock();
    void *rc = use_psram(total) ? __psram_calloc(1, total) : NULL;
    if (!rc) rc = __real_calloc(1, total);
    if (!rc) rc = __psram_calloc(1, total);
    heap_unlock(save);
    return rc;
}

void *__wrap_realloc(void *mem, size_t size) {
    const uint32_t save = heap_lock();
    void *rc;
    if (is_psram_ptr(mem)) {
        rc = __psram_realloc(mem, size);
    } else {
        rc = __real_realloc(mem, size);
        if (!rc && size) {
            // SRAM full: move the block to PSRAM
            rc = __psram_malloc(size);
            if (rc && mem) {
                const size_t old = malloc_usable_size(mem);
                memcpy(rc, mem, old < size ? old : size);
                __real_free(mem);
            }
        }
    }
    heap_unlock(save);
    return rc;
}

void __wrap_free(void *mem) {
    if (!mem) return;
    const uint32_t save = heap_lock();
    if (is_psram_ptr(mem)) {
        __psram_free(mem);
    } else {
        __real_free(mem);
    }
    heap_unlock(save);
}

#endif
