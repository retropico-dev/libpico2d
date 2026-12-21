//
// Created by cpasjuste on 19/01/24.
//

#ifndef PICO2D_SKELETON_FLASH_H
#define PICO2D_SKELETON_FLASH_H

#include <functional>
#include <cstdio>
#include <string>
#include <hardware/flash.h>

namespace p2d {
    bool io_flash_init();

    uint64_t io_flash_get_size();

    void io_flash_get_size(uint16_t &block_size, uint32_t &num_blocks);

    std::string io_flash_get_size_string();

    int32_t io_flash_read(uint32_t sector, uint32_t offset, void *buffer, uint32_t size_bytes);

    // read anywhere in flash
    int32_t io_flash_read_sector(uint32_t offset, void *buffer);

    int32_t io_flash_write(uint32_t sector, uint32_t offset, const uint8_t *buffer, uint32_t size_bytes);

    // Big sequential writes (a rom copied to flash:): erases count filesystem sectors from sector
    // up front, 64 KB blocks where they fit (far faster than 4 KB sectors), skipping what is
    // already blank. Writes then going forward through that range are only programmed, until
    // io_flash_pre_erase_end(). progress(done, total) in bytes, may be empty.
    void io_flash_pre_erase(uint32_t sector, uint32_t count,
                            const std::function<void(uint32_t, uint32_t)> &progress);

    void io_flash_pre_erase_end();

    // erases the 64 KB block at this absolute flash offset unless it is blank: true when erased
    bool io_flash_erase_block_if_used(uint32_t offset);

    // write a sector (4096 bytes) anywhere in flash
    void io_flash_write_sector(uint32_t offset, const uint8_t *buffer);

    void io_flash_erase_sector(uint32_t offset);

    // an application running its own code on core 1 registers how to stop / restart it: flash
    // writes (saves, FatFs "flash:" device) call them around erase/program, as XIP is unavailable
    void io_flash_set_core1_pause(void (*pause)(), void (*resume)());

    // call the registered core 1 pause / resume (an in-game menu drawing over the picture)
    void io_flash_core1_pause();

    void io_flash_core1_resume();

    void io_flash_exit();
}

#endif //PICO2D_SKELETON_FLASH_H
