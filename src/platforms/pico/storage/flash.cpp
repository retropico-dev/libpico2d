//
// Created by cpasjuste on 19/01/24.
//

#include <cstring>
#include <pico/binary_info.h>
#include <pico/multicore.h>
#include <hardware/sync.h>

#include "utility.h"
#include "io.h"

static const uint32_t flash_offset = FLASH_TARGET_OFFSET_FATFS;
static const uint32_t flash_size = PICO_FLASH_SIZE_BYTES - FLASH_TARGET_OFFSET_FATFS;

extern void p2d_display_pause();

extern void p2d_display_resume();

#ifdef PICO_RP2350
extern "C" bool p2d_flash_read_setup(void);     // platform_pico.cpp
#endif

bool p2d::io_flash_init() {
    bi_decl(bi_block_device(
        BINARY_INFO_MAKE_TAG('P', '2'),
        "flash",
        XIP_BASE + flash_offset,
        flash_size,
        nullptr,
        BINARY_INFO_BLOCK_DEV_FLAG_READ | BINARY_INFO_BLOCK_DEV_FLAG_WRITE | BINARY_INFO_BLOCK_DEV_FLAG_PT_NONE))

    return true;
}

uint64_t p2d::io_flash_get_size() {
    return flash_size;
}

void p2d::io_flash_get_size(uint16_t &block_size, uint32_t &num_blocks) {
    block_size = FLASH_SECTOR_SIZE;
    num_blocks = flash_size / FLASH_SECTOR_SIZE;
}

std::string p2d::io_flash_get_size_string() {
    return Utility::parseSize(flash_size);
}

int32_t p2d::io_flash_read(uint32_t sector, uint32_t offset, void *buffer, uint32_t size_bytes) {
    // TODO: XIP_NOCACHE_NOALLOC_BASE ?
    memcpy(buffer, (uint8_t *) XIP_BASE + flash_offset + sector * FLASH_SECTOR_SIZE + offset, size_bytes);
    return (int32_t) size_bytes;
}

int32_t p2d::io_flash_read_sector(uint32_t offset, void *buffer) {
    memcpy(buffer, (uint8_t *) XIP_BASE + offset, FLASH_SECTOR_SIZE);
    return (int32_t) FLASH_SECTOR_SIZE;
}

// https://github.com/raspberrypi/pico-sdk/blob/master/src/rp2_common/pico_btstack/btstack_flash_bank.c
// Flash erase/program stop XIP (code and data in flash) for both cores: the display's core 1 and
// any core 1 started by the application (registered with io_flash_set_core1_pause) are paused
// first, and interrupts are disabled while the flash is busy.
static void (*s_core1_pause)() = nullptr;
static void (*s_core1_resume)() = nullptr;

void p2d::io_flash_set_core1_pause(void (*pause)(), void (*resume)()) {
    s_core1_pause = pause;
    s_core1_resume = resume;
}

// the application's core 1 (registered above) stopped, every queued line sent, then restarted:
// for drawing over a running core (an in-game menu)
void p2d::io_flash_core1_pause() {
    if (s_core1_pause) s_core1_pause();
}

void p2d::io_flash_core1_resume() {
    if (s_core1_resume) s_core1_resume();
}

// erase [erase_offset, erase_offset + erase_size) then program size bytes at program_offset
// (absolute flash offsets; erase_size may be 0, buffer may be null)
static void flash_mutate(uint32_t erase_offset, uint32_t erase_size,
                         uint32_t program_offset, const uint8_t *buffer, uint32_t size) {
    p2d_display_pause();
    if (s_core1_pause) s_core1_pause();
    const auto status = save_and_disable_interrupts();
    if (erase_size) flash_range_erase(erase_offset, erase_size);
    if (buffer && size) {
        if (reinterpret_cast<uintptr_t>(buffer) >= SRAM_BASE) {
            flash_range_program(program_offset, buffer, size);
        } else {
            // the source is in PSRAM (malloc falls back to it) or in flash: not readable while the flash is
            // programmed (same bus). One page at a time through the stack.
            uint8_t __attribute__((aligned(4))) page[FLASH_PAGE_SIZE];
            for (uint32_t i = 0; i < size; i += FLASH_PAGE_SIZE) {
                memcpy(page, buffer + i, FLASH_PAGE_SIZE);
                flash_range_program(program_offset + i, page, FLASH_PAGE_SIZE);
            }
        }
    }
#ifdef PICO_RP2350
    p2d_flash_read_setup();     // the SDK left the boot ROM's read mode
#endif
    restore_interrupts(status);
    if (s_core1_resume) s_core1_resume();
    p2d_display_resume();
}

// pre-erased range (absolute flash offsets): erased and not written since
static uint32_t s_pre_start, s_pre_end;

static bool flash_blank(uint32_t offset, uint32_t size) {
    const auto *p = reinterpret_cast<const volatile uint32_t *>(XIP_NOCACHE_NOALLOC_BASE + offset);
    for (uint32_t i = 0; i < size / 4; i++) if (p[i] != 0xffffffffu) return false;
    return true;
}

void p2d::io_flash_pre_erase(uint32_t sector, uint32_t count,
                             const std::function<void(uint32_t, uint32_t)> &progress) {
    constexpr uint32_t BLOCK = 0x10000;
    const uint32_t start = flash_offset + sector * FLASH_SECTOR_SIZE, end = start + count * FLASH_SECTOR_SIZE;
    s_pre_start = s_pre_end = 0;
    uint32_t blocks = 0, sectors = 0, last = 0;
    for (uint32_t a = start; a < end;) {
        // a whole 64 KB block inside the range: one block erase; the ends: 4 KB sectors
        const uint32_t len = !(a & (BLOCK - 1)) && end - a >= BLOCK ? BLOCK : FLASH_SECTOR_SIZE;
        if (!flash_blank(a, len)) {
            flash_mutate(a, len, 0, nullptr, 0);
            if (len == BLOCK) blocks++;
            else sectors++;
        }
        a += len;
        if (progress && (a - last >= 0x40000 || a >= end)) {
            progress(a - start, end - start);
            last = a;
        }
    }
    printf("io_flash_pre_erase: %lu KB: %lu blocks of 64 KB and %lu sectors of 4 KB erased (the rest was blank)\r\n",
           (unsigned long) ((end - start) >> 10), (unsigned long) blocks, (unsigned long) sectors);
    s_pre_start = start;
    s_pre_end = end;
}

bool p2d::io_flash_erase_block_if_used(uint32_t offset) {
    if (flash_blank(offset, 0x10000)) return false;
    flash_mutate(offset, 0x10000, 0, nullptr, 0);
    return true;
}

void p2d::io_flash_pre_erase_end() {
    s_pre_start = s_pre_end = 0;
}

int32_t p2d::io_flash_write(uint32_t sector, uint32_t offset, const uint8_t *buffer, uint32_t size_bytes) {
    const uint32_t start = flash_offset + sector * FLASH_SECTOR_SIZE + offset;
    if (s_pre_end && start + size_bytes > s_pre_start && start < s_pre_end) {
        if (start >= s_pre_start && start + size_bytes <= s_pre_end) {
            // still erased (the range is only written forwards): program only
            flash_mutate(0, 0, start, buffer, size_bytes);
            s_pre_start = start + size_bytes;
            return (int32_t) size_bytes;
        }
        // written over again, or across the range's end: what it covers is no longer blank
        s_pre_start = start + size_bytes < s_pre_end ? start + size_bytes : s_pre_end;
    }
    // every flash sector starting inside the written range is erased first (a write at a non-zero
    // offset keeps its first, partially written sector as is: the caller erased it)
    const uint32_t erase_start = (start + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
    const uint32_t erase_end = (start + size_bytes + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
    uint32_t erase_size = erase_end > erase_start ? erase_end - erase_start : 0;
    if (erase_size && flash_blank(erase_start, erase_size)) erase_size = 0;     // (free space erased while idle)
    flash_mutate(erase_start, erase_size, start, buffer, size_bytes);
    return (int32_t) size_bytes;
}

void p2d::io_flash_write_sector(uint32_t offset, const uint8_t *buffer) {
    flash_mutate(offset, FLASH_SECTOR_SIZE, offset, buffer, FLASH_SECTOR_SIZE);
}

void p2d::io_flash_erase_sector(uint32_t offset) {
    flash_mutate(offset, FLASH_SECTOR_SIZE, 0, nullptr, 0);
}

void p2d::io_flash_exit() {
}
