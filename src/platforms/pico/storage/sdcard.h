//
// Created by cpasjuste on 19/01/24.
//

#ifndef PICO2D_SKELETON_SDCARD_H
#define PICO2D_SKELETON_SDCARD_H

namespace p2d {
    bool io_sdcard_init(float spiMhz = 25.0f); // TODO: bump speed on real hardware
    // set the SD clock (after io_sdcard_init, capped by the max below); returns the clock used, in MHz
    float io_sdcard_set_clock(float mhz);

    // the clock in use, in MHz (it goes down by itself when a block keeps failing)
    float io_sdcard_get_clock();

    // SD clock cap (0: none), and CRC errors seen so far (each one retried): for a speed test
    void io_sdcard_set_max_mhz(float mhz);

    uint32_t io_sdcard_crc_errors();

    uint64_t io_sdcard_get_size();

    std::string io_sdcard_get_size_string();

    void io_sdcard_get_size(uint16_t &block_size, uint32_t &num_blocks);

    int32_t io_sdcard_read(uint32_t sector, uint32_t offset, void *buffer, uint32_t size_bytes);

    int32_t io_sdcard_write(uint32_t sector, uint32_t offset, const uint8_t *buffer, uint32_t size_bytes);

    void io_sdcard_exit();
}

#endif //PICO2D_SKELETON_SDCARD_H
