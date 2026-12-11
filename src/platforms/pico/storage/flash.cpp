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

// erase [erase_offset, erase_offset + erase_size) then program size bytes at program_offset
// (absolute flash offsets; erase_size may be 0, buffer may be null)
static void flash_mutate(uint32_t erase_offset, uint32_t erase_size,
                         uint32_t program_offset, const uint8_t *buffer, uint32_t size) {
    p2d_display_pause();
    if (s_core1_pause) s_core1_pause();
    const auto status = save_and_disable_interrupts();
    if (erase_size) flash_range_erase(erase_offset, erase_size);
    if (buffer && size) flash_range_program(program_offset, buffer, size);
    restore_interrupts(status);
    if (s_core1_resume) s_core1_resume();
    p2d_display_resume();
}

int32_t p2d::io_flash_write(uint32_t sector, uint32_t offset, const uint8_t *buffer, uint32_t size_bytes) {
    // every flash sector starting inside the written range is erased first (a write at a non-zero
    // offset keeps its first, partially written sector as is: the caller erased it)
    const uint32_t start = flash_offset + sector * FLASH_SECTOR_SIZE + offset;
    const uint32_t erase_start = (start + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
    const uint32_t erase_end = (start + size_bytes + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
    flash_mutate(erase_start, erase_end > erase_start ? erase_end - erase_start : 0,
                 start, buffer, size_bytes);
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
