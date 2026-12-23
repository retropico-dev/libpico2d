#include <cstring>
//
// Created by cpasjuste on 19/01/24.
//

// source: https://github.com/32blit/32blit-sdk/blob/master/32blit-pico/storage_sd_spi.cpp

#include <cstdio>
#include <pico/time.h>
#include <pico/binary_info.h>
#include <hardware/pio.h>
#include <hardware/clocks.h>

#include "utility.h"
#include "sdcard.h"
#include "pinout.h"
#include "spi.pio.h"

// ms: a card can stay busy up to 250 ms (SDSC) / 500 ms (SDHC) after a write or a stop command
#define SD_TIMEOUT 500
#define SD_READ_TIMEOUT 100     // data token after a read command (spec: 100 ms)
#define SD_INIT_TIMEOUT 1000    // ACMD41 initialisation (spec: 1 s)

static PIO sd_pio = SD_PIO;
static int sd_sm = SD_SM;
static bool sd_io_initialised = false;

static uint32_t card_size_blocks = 0;
static bool is_hcs = false;

static void spi_write(const uint8_t *buf, size_t len) {
    size_t tx_remain = len, rx_remain = len;
    auto tx_fifo = (io_rw_8 *) &sd_pio->txf[sd_sm];
    auto rx_fifo = (io_rw_8 *) &sd_pio->rxf[sd_sm];

    while (tx_remain || rx_remain) {
        if (tx_remain && !pio_sm_is_tx_fifo_full(sd_pio, sd_sm)) {
            *tx_fifo = *buf++;
            --tx_remain;
        }
        if (rx_remain && !pio_sm_is_rx_fifo_empty(sd_pio, sd_sm)) {
            (void) *rx_fifo;
            --rx_remain;
        }
    }
}

static void spi_read(uint8_t *buf, size_t len) {
    size_t tx_remain = len, rx_remain = len;
    auto tx_fifo = (io_rw_8 *) &sd_pio->txf[sd_sm];
    auto rx_fifo = (io_rw_8 *) &sd_pio->rxf[sd_sm];

    while (tx_remain || rx_remain) {
        if (tx_remain && !pio_sm_is_tx_fifo_full(sd_pio, sd_sm)) {
            *tx_fifo = 0xFF;
            --tx_remain;
        }
        if (rx_remain && !pio_sm_is_rx_fifo_empty(sd_pio, sd_sm)) {
            *buf++ = *rx_fifo;
            --rx_remain;
        }
    }
}

static uint8_t spi_transfer_byte(uint8_t b) {
    while (pio_sm_is_tx_fifo_full(sd_pio, sd_sm));
    *(io_rw_8 *) &sd_pio->txf[sd_sm] = b;

    while (pio_sm_is_rx_fifo_empty(sd_pio, sd_sm));
    return *(io_rw_8 *) &sd_pio->rxf[sd_sm];
}

static bool sd_wait_ready() {
    absolute_time_t timeout_time = make_timeout_time_ms(SD_TIMEOUT);

    while (spi_transfer_byte(0xFF) != 0xFF) {
        if (absolute_time_diff_us(get_absolute_time(), timeout_time) <= 0)
            return false;
    }

    return true;
}

static bool sd_begin() {
    gpio_put(SD_PIN_CS, false);

    // wait for ready
    if (!sd_wait_ready()) {
        gpio_put(SD_PIN_CS, true);
        return false;
    }

    return true;
}

static void sd_end() {
    gpio_put(SD_PIN_CS, true);
    spi_transfer_byte(0xFF);
}

// CRC7 of a command (with the end bit): required once CRC checking is on (CMD59)
static uint8_t crc7(const uint8_t *data, int len) {
    uint8_t crc = 0;
    while (len--) {
        uint8_t d = *data++;
        for (int j = 0; j < 8; j++) {
            crc <<= 1;
            if ((d & 0x80) ^ (crc & 0x80)) crc ^= 0x09;
            d <<= 1;
        }
    }
    return (uint8_t) ((crc << 1) | 1);
}

static void sd_write_command(uint8_t cmd, uint32_t param, uint8_t crc) {
    (void) crc; // always computed (the fixed CMD0/CMD8 values are the same)
    uint8_t buf[]{
        uint8_t(0x40 | cmd),
        uint8_t(param >> 24),
        uint8_t(param >> 16),
        uint8_t(param >> 8),
        uint8_t(param),
        0
    };
    buf[5] = crc7(buf, 5);

    spi_write(buf, sizeof(buf));
}

uint8_t sd_read_response() {
    uint8_t ret;
    int attempt = 0;
    while (((ret = spi_transfer_byte(0xFF)) & 0x80) && (attempt++ < 8));

    return ret;
}

static uint8_t sd_command1(uint8_t cmd, uint32_t param, uint8_t crc = 1) {
    if (!sd_begin())
        return 0xFF;

    sd_write_command(cmd, param, crc);
    uint8_t res = sd_read_response();

    sd_end();
    return res;
}

static uint8_t sd_command3_7(uint8_t cmd, uint32_t param, uint32_t &res_data, uint8_t crc = 1) {
    if (!sd_begin())
        return 0xFF;

    sd_write_command(cmd, param, crc);

    uint8_t res = sd_read_response();

    // no error bits
    if ((res & 0xFE) == 0) {
        spi_read((uint8_t *) &res_data, 4);
        res_data = __builtin_bswap32(res_data);
    }

    sd_end();
    return res;
}

// CRC16-CCITT (poly 0x1021, init 0): the card sends it after every data block, even with CRC checking
// off (CMD59), so received data is always checked and a bad block is read again (marginal wiring:
// jumper wires at a high SD clock flip a bit now and then)
static uint16_t s_crc16_table[256];

static void crc16_init() {
    for (uint32_t i = 0; i < 256; i++) {
        uint16_t c = (uint16_t) (i << 8);
        for (int b = 0; b < 8; b++) c = (uint16_t) (c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
        s_crc16_table[i] = c;
    }
}

static uint16_t crc16(const uint8_t *data, int len) {
    uint16_t crc = 0;
    while (len--) crc = (uint16_t) ((crc << 8) ^ s_crc16_table[((crc >> 8) ^ *data++) & 0xff]);
    return crc;
}

// read/write attempts on a damaged block before giving up
#ifndef P2D_SD_READ_RETRIES
#define P2D_SD_READ_RETRIES 8
#endif

static uint32_t s_sd_div = 1;   // current PIO clock divider (3 cycles per bit)
// MISO is sampled 2 system cycles late (input synchronizer) out of the 3 * divider cycles of a bit: with
// a divider of 1 (only at stock system clocks) that would read the previous bit
#define SD_MIN_DIV 2u
static uint32_t s_crc_errors = 0;

uint32_t p2d::io_sdcard_crc_errors() { return s_crc_errors; }

// SD clock cap in MHz (0: none): PICO2D_SD_MAX_MHZ (CMake), or the application's p2d_sd_max_mhz()
// (weak: a settings menu), or io_sdcard_set_max_mhz() (a speed test)
#ifndef P2D_SD_MAX_MHZ
#define P2D_SD_MAX_MHZ 0
#endif
extern "C" float __attribute__((weak)) p2d_sd_max_mhz() { return 0; }
static float s_sd_max_mhz = -1;
static float sd_max_mhz() {
    if (s_sd_max_mhz < 0) {
        const float app = p2d_sd_max_mhz();
        s_sd_max_mhz = app > 0 ? app : (float) P2D_SD_MAX_MHZ;
    }
    return s_sd_max_mhz;
}

void p2d::io_sdcard_set_max_mhz(float mhz) { s_sd_max_mhz = mhz > 0 ? mhz : 0; }
static uint8_t s_last_r1 = 0;      // diagnostics: the card's last answer to a read command
static bool s_last_timeout = false; // diagnostics: no data start token   // blocks read again after a CRC mismatch

static bool sd_read_block(uint8_t *buffer, int len) {
    // wait for start token
    absolute_time_t timeout_time = make_timeout_time_ms(SD_READ_TIMEOUT);

    s_last_timeout = false;
    uint8_t token;
    while ((token = spi_transfer_byte(0xFF)) != 0xFE) {
        if (absolute_time_diff_us(get_absolute_time(), timeout_time) <= 0) {
            s_last_timeout = true;
            s_last_r1 = token;
            return false;
        }
    }

    spi_read(buffer, len);

    // crc
    uint16_t crc = (uint16_t) (spi_transfer_byte(0xFF) << 8);
    crc |= spi_transfer_byte(0xFF);
    if (crc != crc16(buffer, len)) {
        s_crc_errors++;
        return false;
    }

    return true;
}

static uint8_t sd_command_read_block(uint8_t cmd, uint32_t addr, uint8_t *buffer) {
    if (!sd_begin())
        return 0xFF;

    sd_write_command(cmd, addr, 1);

    uint8_t res = sd_read_response();
    s_last_r1 = res;
    s_last_timeout = false;

    if (res == 0) {
        int len = 512;
        if (cmd == 9 || cmd == 10) // CSD/CID are 16 bytes
            len = 16;
        else if (cmd == 6) // SWITCH
            len = 64;

        if (!sd_read_block(buffer, len)) {
            sd_end();   // release the card (CS) on errors too
            return 0xFF;
        }
    }

    sd_end();

    return res;
}

// CMD12 after a multi block read: skip the stuff byte, take the answer, then wait for the card to be
// free (busy after CMD12). Sent again if the card didn't take it (a damaged command keeps it sending).
static void sd_stop_transmission() {
    for (int i = 0; i < 3; i++) {
        sd_write_command(12, 0, 1); // STOP_TRANSMISSION
        spi_transfer_byte(0xFF);    // stuff byte
        const uint8_t r = sd_read_response();
        if (!(r & 0x80) && !(r & 0x08)) break;  // an answer, without a command CRC error
    }
    sd_wait_ready();
}

static uint8_t sd_command_read_block_multiple(uint8_t cmd, uint32_t addr, uint8_t *buffer, int count, uint32_t &read) {
    if (!sd_begin())
        return 0xFF;

    sd_write_command(cmd, addr, 1);

    uint8_t res = sd_read_response();
    s_last_r1 = res;
    s_last_timeout = false;

    if (res == 0) {
        // likely only used with CMD 18
        const int len = 512;

        while (count--) {
            if (!sd_read_block(buffer, len)) {
                sd_stop_transmission();
                sd_end();
                return 0xFF;
            }

            read += len;
            buffer += len;
        }

        sd_stop_transmission();
    }

    sd_end();

    return res;
}

static uint8_t sd_command_write_block(uint8_t cmd, uint32_t addr, const uint8_t *buffer) {
    if (!sd_begin())
        return 0xFF;

    sd_write_command(cmd, addr, 1);

    uint8_t res = sd_read_response();

    if (res == 0) {
        if (!sd_wait_ready()) {
            sd_end();
            return 0xFF;
        }

        spi_transfer_byte(0xFE); // start token (different for CMD25)

        int len = 512;
        const uint16_t crc = crc16(buffer, len);

        for (int i = 0; i < len; i++)
            spi_transfer_byte(*buffer++);

        // crc: the card checks it (CRC on, CMD59) and answers 0x0B instead of 0x05 if the block got damaged
        spi_transfer_byte((uint8_t) (crc >> 8));
        spi_transfer_byte((uint8_t) crc);

        auto dataRes = spi_transfer_byte(0xFF) & 0x1F;

        // check accepted
        if (dataRes != 0x5) {
            sd_end();
            return 0xFF;
        }

        // wait for not busy (MISO low while the card programs the block), with a timeout
        if (!sd_wait_ready()) {
            sd_end();
            return 0xFF;
        }
    }

    sd_end();
    return res;
}

float p2d::io_sdcard_get_clock() {
    return (float) clock_get_hz(clk_sys) / (3.0f * (float) s_sd_div) / 1e6f;
}

// set the SD clock (after io_sdcard_init); returns the clock really used, in MHz
float p2d::io_sdcard_set_clock(float mhz) {
    if (sd_max_mhz() > 0 && mhz > sd_max_mhz()) mhz = sd_max_mhz();
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    const auto bit_hz = (uint32_t) (mhz * 1000000.0f);
    uint32_t div = (sys_hz + 3 * bit_hz - 1) / (3 * bit_hz);
    if (div < SD_MIN_DIV) div = SD_MIN_DIV;
    pio_sm_set_clkdiv_int_frac(sd_pio, sd_sm, (uint16_t) div, 0);
    pio_sm_restart(sd_pio, sd_sm);
    s_sd_div = div;
    return (float) sys_hz / (3.0f * (float) div) / 1e6f;
}

bool p2d::io_sdcard_init(float spiMhz) {
    crc16_init();
#if GPIO_PIN_SD_CS < 0 || GPIO_PIN_SD_CLK < 0 || GPIO_PIN_SD_MOSI < 0 || GPIO_PIN_SD_MISO < 0
    return false;
#else
    bi_decl(bi_4pins_with_names(SD_PIN_MISO, "SD RX", SD_PIN_MOSI, "SD TX", SD_PIN_CLK, "SD SCK", SD_PIN_CS, "SD CS"));

    // this will be called again if it fails
    if (!sd_io_initialised) {
        uint offset = pio_add_program(sd_pio, &spi_cpha0_program);
        pio_sm_claim(sd_pio, sd_sm);
        //sd_sm = pio_claim_unused_sm(sd_pio, true);

        pio_sm_config c = spi_cpha0_program_get_default_config(offset);

        sm_config_set_out_pins(&c, SD_PIN_MOSI, 1);
        sm_config_set_in_pins(&c, SD_PIN_MISO);
        sm_config_set_sideset_pins(&c, SD_PIN_CLK);

        sm_config_set_out_shift(&c, false, true, 8);
        sm_config_set_in_shift(&c, false, true, 8);

        // MOSI, SCK output are low, MISO is input
        pio_sm_set_pins_with_mask(sd_pio, sd_sm, 0, (1u << SD_PIN_CLK) | (1u << SD_PIN_MOSI));
        pio_sm_set_pindirs_with_mask(sd_pio, sd_sm, (1u << SD_PIN_CLK) | (1u << SD_PIN_MOSI),
                                     (1u << SD_PIN_CLK) | (1u << SD_PIN_MOSI) | (1u << SD_PIN_MISO));
        pio_gpio_init(sd_pio, SD_PIN_MOSI);
        pio_gpio_init(sd_pio, SD_PIN_MISO);
        pio_gpio_init(sd_pio, SD_PIN_CLK);

        gpio_pull_up(SD_PIN_MISO);

        // MISO goes through the input synchronizer: read just before the clock's rising edge (spi.pio)
        hw_clear_bits(&sd_pio->input_sync_bypass, 1u << SD_PIN_MISO);

        pio_sm_init(sd_pio, sd_sm, offset, &c);
        pio_sm_set_enabled(sd_pio, sd_sm, true);

        // CS
        gpio_init(SD_PIN_CS);
        gpio_set_dir(SD_PIN_CS, GPIO_OUT);
        gpio_put(SD_PIN_CS, true);

        sd_io_initialised = true;
    }

    // go slow for init: <= 400 kHz (3 PIO cycles per bit, spi.pio)
    pio_sm_set_clkdiv_int_frac(sd_pio, sd_sm, (uint16_t) ((clock_get_hz(clk_sys) + 3 * 400000 - 1) / (3 * 400000)), 0);

    uint8_t buf[]{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    spi_write(buf, sizeof(buf));

    // send cmd0 (GO_IDLE_STATE). Not through sd_begin(): a card left mid-transfer by a reset
    // (no power cycle) can keep MISO low, so waiting for "ready" would never send the command
    // that resets it. Clock out a few bytes with CS low to let it finish, then send CMD0.
    uint8_t res = 0xFF;
    bool miso_low = false;
    for (int retry = 0; retry < 16 && res != 0x1; retry++) {
        gpio_put(SD_PIN_CS, false);
        miso_low = spi_transfer_byte(0xFF) != 0xFF;
        for (int i = 0; i < 16; i++) spi_transfer_byte(0xFF);
        sd_write_command(0, 0, 0x95);
        res = sd_read_response();
        sd_end();
    }

    if (res != 0x1) {
        printf("io_sdcard_init: CMD0 failed (res %X%s)\r\n", res, miso_low ? ", MISO held low" : "");
        return false;
    }

    // check voltage range / check if SDv2
    bool is_v2 = true;

    uint32_t data;
    res = sd_command3_7(8, 0x1AA, data, 0x87); // SEND_IF_COND

    if (res == 5) {
        // not supported, old card
        is_v2 = false;
    } else if (res != 1) {
        printf("io_sdcard_init: CMD8 failed (res %X)\r\n", res);
        return false;
    } else if (data != 0x1AA) {
        printf("io_sdcard_init: CMD8 returned unexpected %lX!\r\n", data);
        return false;
    }

    // init
    const absolute_time_t init_timeout = make_timeout_time_ms(SD_INIT_TIMEOUT);
    while (res != 0) {
        if (absolute_time_diff_us(get_absolute_time(), init_timeout) <= 0) {
            printf("io_sdcard_init: ACMD41 timeout\r\n");
            return false;
        }
        res = sd_command1(55, 0, 0x65); // APP_CMD

        if (res == 0x1)
            res = sd_command1(41, is_v2 ? 0x40000000 : 0, is_v2 ? 0x77 : 0xE5); // APP_SEND_OP_COND
        else if (res != 0xFF) {
            printf("io_sdcard_init: CMD55 failed (res %X)\r\n", res);
            return false;
        }

        if (res > 1 && res != 0xFF) {
            printf("io_sdcard_init: ACMD41 failed (res %X)\r\n", res);
            return false;
        }
    }

    // defaults, but make sure
    sd_command1(59, 1); // CRC_ON_OFF: on, the card rejects damaged commands and written blocks (retried)
    sd_command1(16, 512); // SET_BLOCKLEN

    // read OCR
    res = sd_command3_7(58, 0, data); // READ_OCR
    if (res != 0) {
        printf("io_sdcard_init: CMD58 failed (res %X)\r\n", res);
        return false;
    }

    is_hcs = false;
    if ((data & 0xC0000000) == 0xC0000000)
        is_hcs = true;

    // read CSD
    uint8_t csd[16];
    res = sd_command_read_block(9, 0, csd); // SEND_CSD

    if (res != 0) {
        printf("io_sdcard_init: CMD9 failed (res %X)\r\n", res);
        return false;
    }

    // v1
    if ((csd[0] >> 6) == 0) {
        int c_size = ((csd[6] & 0x3) << 10) | (csd[7] << 2) | (csd[8] >> 6);
        int c_size_mult = ((csd[9] & 0x3) << 1) | (csd[10] >> 7);
        int readBlLen = csd[5] & 0xF;

        uint32_t num_blocks = uint32_t(c_size + 1) * (2 << (c_size_mult + 1));
        uint32_t size_bytes = num_blocks * (2 << (readBlLen - 1));
        card_size_blocks = size_bytes / 512;
    } else { // v2
        // measured in 512k blocks
        card_size_blocks = (((int32_t(csd[7] & 0x3F) << 16) | (uint32_t(csd[8]) << 8) | csd[9]) + 1) * 1024;
    }

    // attempt high speed (not when the clock is capped at 25 MHz or less: no need, and the card's output
    // timing changes in that mode)
    float target_mhz = spiMhz;
    uint8_t switch_res[64];
    const bool try_hs = sd_max_mhz() <= 0 || sd_max_mhz() > spiMhz;
    if (try_hs && sd_command_read_block(6, 0x80FFFFF1, switch_res) == 0) { // SWITCH
        if ((switch_res[16] & 0xF) == 1)
            target_mhz *= 2; // successful switch, double speed
    }
    if (sd_max_mhz() > 0 && target_mhz > sd_max_mhz()) target_mhz = sd_max_mhz(); // cap (see sd_max_mhz)

    // whole divider (an even clock), rounded up so the card is never clocked faster than asked;
    // 3 PIO cycles per bit (spi.pio)
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    const auto bit_hz = (uint32_t) (target_mhz * 1000000.0f);
    uint32_t div = (sys_hz + 3 * bit_hz - 1) / (3 * bit_hz);
    if (div < SD_MIN_DIV) div = SD_MIN_DIV;
    pio_sm_set_clkdiv_int_frac(sd_pio, sd_sm, (uint16_t) div, 0);
    pio_sm_restart(sd_pio, sd_sm);
    s_sd_div = div;

    printf("Io: detected %s card @ %.1f Mhz\r\n",
           is_v2 ? (is_hcs ? "SDHC" : "SDv2") : "SDv1", (double) sys_hz / (3.0 * div) / 1e6);

    return true;
#endif
}

void p2d::io_sdcard_get_size(uint16_t &block_size, uint32_t &num_blocks) {
    block_size = 512;
    num_blocks = card_size_blocks;
}

uint64_t p2d::io_sdcard_get_size() {
    return (uint64_t) card_size_blocks * 512;
}

std::string p2d::io_sdcard_get_size_string() {
    return p2d::Utility::parseSize((uint64_t) card_size_blocks * 512);
}

// a block that keeps failing (marginal wiring at this speed): one clock step down, then try again,
// down to ~12 MHz. Returns false when already that slow.
static bool sd_slow_down(const char *what, uint32_t sector) {
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    if (sys_hz / (3 * (s_sd_div + 1)) < 12000000) return false;
    s_sd_div++;
    pio_sm_set_clkdiv_int_frac(sd_pio, sd_sm, (uint16_t) s_sd_div, 0);
    pio_sm_restart(sd_pio, sd_sm);
    printf("Io: sdcard %s errors at sector %lu: clock lowered to %.1f Mhz\r\n", what, (unsigned long) sector,
           (double) sys_hz / (3.0 * s_sd_div) / 1e6);
    return true;
}

int32_t p2d::io_sdcard_read(uint32_t sector, uint32_t offset, void *buffer, uint32_t size_bytes) {
    const uint32_t blocks = size_bytes / 512;
    auto *buf = (uint8_t *) buffer;
    uint32_t done = 0;
    int retries = 0;

    // a block with a bad CRC (or a timeout) ends the transfer: go on from that block, a few times
    while (done < blocks) {
        const uint32_t addr = is_hcs ? sector + done : (sector + done) * 512;
        uint32_t read = 0;
        if (blocks - done == 1) {
            if (sd_command_read_block(17, addr, buf + done * 512) == 0) read = 512; // READ_SINGLE_BLOCK
        } else {
            sd_command_read_block_multiple(18, addr, buf + done * 512, (int) (blocks - done), read);
        }
        done += read / 512;
        if (read) retries = 0;      // progress: the retries count failures in a row
        if (done < blocks && ++retries > P2D_SD_READ_RETRIES && sd_slow_down("read", sector + done)) retries = 0;
        if (done < blocks && retries > P2D_SD_READ_RETRIES) {
            printf("io_sdcard_read: sector %lu: read failed after %i retries (%lu crc errors so far, %s 0x%02X)\r\n",
                   (unsigned long) (sector + done), P2D_SD_READ_RETRIES, (unsigned long) s_crc_errors,
                   s_last_timeout ? "no data, last byte" : "answer", s_last_r1);
            break;
        }
    }

    return (int32_t) (done * 512);
}

int32_t p2d::io_sdcard_write(uint32_t sector, uint32_t offset, const uint8_t *buffer, uint32_t size_bytes) {
    if (!is_hcs)
        sector *= 512;

    auto blocks = size_bytes / 512;

    int32_t written = 0;

    // TODO: multi block writes
    while (blocks--) {
        // a block the card rejected (bad CRC) or a failed command: write it again, a few times
        int retries = 0;
        bool ok;
        while (!(ok = sd_command_write_block(24, sector, buffer + written) == 0) // WRITE_SINGLE_BLOCK
               && (++retries <= P2D_SD_READ_RETRIES || (sd_slow_down("write", sector) && !(retries = 0)))) {
            s_crc_errors++;
        }
        if (!ok) {
            printf("io_sdcard_write: sector %lu: write failed after %i retries\r\n", (unsigned long) sector,
                   P2D_SD_READ_RETRIES);
            break;
        }

        written += 512;
        if (!is_hcs)
            sector += 512;
        else
            sector++;
    }

    return written;
}

void p2d::io_sdcard_exit() {
}
