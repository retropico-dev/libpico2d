//
// Created by cpasjuste on 30/05/23.
//

#include <pico/time.h>
#include <pico/stdlib.h>
#include <pico/bootrom.h>
#include <hardware/vreg.h>
#include <hardware/clocks.h>
#include <hardware/pll.h>
#include <hardware/watchdog.h>
#include "platform.h"
#include "platform_pico.h"
#include "log_line.h"
#include "pinout.h"

#if defined(PICO_RP2350)
#include <hardware/structs/qmi.h>
#include <hardware/sync.h>
#include <hardware/xip_cache.h>

// Flash (QMI window 0) clock = sys clock / divider: raise the divider *before* raising the sys
// clock so the flash stays within ~133 MHz (the boot divider would give 180 MHz at 360 MHz).
//
// RP2350 sys clock: 360 MHz by default (exact from the 12 MHz crystal); the flash runs at
// 360 / 3 = 120 MHz. 384 MHz is exact too (flash at 128 MHz) but crashed randomly on test boards.
// PICO2D_RP2350_SYS_KHZ (CMake), with or without PSRAM. Must be a clock set_sys_clock_khz() can make
// exactly (e.g. 384000, 360000, 300000, 252000).
#ifndef P2D_RP2350_SYS_KHZ
#define P2D_RP2350_SYS_KHZ 360000
#endif

static bool s_flash_no_fast;            // tried, didn't work
static uint32_t s_flash_timing;         // window 0 timing for the current clock (0: the boot one)

static void __no_inline_not_in_flash_func(flash_set_timing_for)(uint32_t sys_khz) {
    uint32_t div = (sys_khz + 133000 - 1) / 133000;
    if (div < 2) div = 2;
    const uint32_t irq = save_and_disable_interrupts();
    uint32_t t = qmi_hw->m[0].timing;
    t &= ~(QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS | QMI_M0_TIMING_MIN_DESELECT_BITS);
    t |= (div << QMI_M0_TIMING_CLKDIV_LSB) | (2u << QMI_M0_TIMING_RXDELAY_LSB);
    // the flash wants 10 ns between two reads; the QMI gives half a flash clock plus this
    const uint32_t gap = (sys_khz + 99999) / 100000, half = (div + 1) / 2;
    if (gap > half) t |= (gap - half) << QMI_M0_TIMING_MIN_DESELECT_LSB;
    qmi_hw->m[0].timing = t;
    s_flash_timing = t;
    __dsb();
    __isb();
    restore_interrupts(irq);
}

/*
 * Flash reads without the command byte ("continuous read", as the SDK's own setup does; it is not used by default on
 * the RP2350). The boot ROM leaves the flash in a mode where each read not following the previous one starts with
 * an 8 clock command: 36 clocks for the 8 bytes of a cache line, 28 without it.
 * The ROM's mode comes back with each erase / program: io_flash_* call this again. Harmless when already done (a
 * program started by a bootloader finds the flash as it left it).
 * What is read is compared before and after: a flash that doesn't know this mode keeps the ROM's one.
 */
extern "C" bool __no_inline_not_in_flash_func(p2d_flash_read_setup)(void) {
    bool fast = false;
    const uint32_t irq = save_and_disable_interrupts();
    if (s_flash_timing) qmi_hw->m[0].timing = s_flash_timing;
#if P2D_FLASH_FAST_READ
    constexpr uint32_t CMD = 0xeb, MODE = 0xa0;
    constexpr uint32_t widths = QMI_M0_RFMT_ADDR_WIDTH_BITS | QMI_M0_RFMT_DATA_WIDTH_BITS;
    constexpr uint32_t quad = QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB
                              | QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB;
    const uint32_t rfmt = qmi_hw->m[0].rfmt, rcmd = qmi_hw->m[0].rcmd;
    const bool is_quad = (rcmd & QMI_M0_RCMD_PREFIX_BITS) == CMD << QMI_M0_RCMD_PREFIX_LSB && (rfmt & widths) == quad;
    if (is_quad && !(rfmt & QMI_M0_RFMT_PREFIX_LEN_BITS)) {
        fast = true;            // already done
    } else if (is_quad && !s_flash_no_fast) {
        // the ROM functions to go back (looked up now: they are found through the boot ROM, not the flash)
        const auto connect = (rom_connect_internal_flash_fn) rom_func_lookup_inline(ROM_FUNC_CONNECT_INTERNAL_FLASH);
        const auto exit_xip = (rom_flash_exit_xip_fn) rom_func_lookup_inline(ROM_FUNC_FLASH_EXIT_XIP);
        const auto flush = (rom_flash_flush_cache_fn) rom_func_lookup_inline(ROM_FUNC_FLASH_FLUSH_CACHE);
        const auto *flash = reinterpret_cast<const volatile uint32_t *>(XIP_NOCACHE_NOALLOC_BASE);
        constexpr uint32_t N = 32, STEP = 4100 / 4;     // words read, all over the first 128 KB
        uint32_t ref[N];
        for (uint32_t i = 0; i < N; i++) ref[i] = flash[(i + 1) * STEP];

        const uint32_t fmt = QMI_M0_RFMT_PREFIX_WIDTH_VALUE_S << QMI_M0_RFMT_PREFIX_WIDTH_LSB
                             | quad
                             | QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB
                             | QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB
                             | QMI_M0_RFMT_SUFFIX_LEN_VALUE_8 << QMI_M0_RFMT_SUFFIX_LEN_LSB
                             | QMI_M0_RFMT_DUMMY_LEN_VALUE_16 << QMI_M0_RFMT_DUMMY_LEN_LSB;
        qmi_hw->m[0].rcmd = CMD << QMI_M0_RCMD_PREFIX_LSB | MODE << QMI_M0_RCMD_SUFFIX_LSB;
        qmi_hw->m[0].rfmt = fmt | QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB;
        __dsb();
        (void) flash[0];        // the last read with a command (not after the previous one: it must be sent)
        qmi_hw->m[0].rfmt = fmt;
        __dsb();
        fast = true;
        for (uint32_t i = 0; i < N; i++) if (flash[(i + 1) * STEP] != ref[i]) fast = false;
        if (!fast) {
            s_flash_no_fast = true;
            xip_cache_clean_all();      // the flush drops what is not written to the PSRAM yet
            // the exit sequence resets both windows: keep the PSRAM's
            const uint32_t t0 = qmi_hw->m[0].timing;
            const uint32_t t1 = qmi_hw->m[1].timing, f1 = qmi_hw->m[1].rfmt, c1 = qmi_hw->m[1].rcmd;
            connect();
            exit_xip();
            flush();
            qmi_hw->m[0].timing = t0;
            qmi_hw->m[0].rcmd = rcmd;
            qmi_hw->m[0].rfmt = rfmt;
            qmi_hw->m[1].timing = t1;
            qmi_hw->m[1].rfmt = f1;
            qmi_hw->m[1].rcmd = c1;
            __dsb();
        }
    }
#endif
    __isb();
    restore_interrupts(irq);
    return fast;
}
#endif

// run-time choices (platform_pico.h): weak, an application overrides them
extern "C" uint32_t __attribute__((weak)) p2d_sys_khz() { return 0; }
extern "C" uint32_t __attribute__((weak)) p2d_boot_flags() { return 0; }

// newer pico-sdk (2.3+) links with -nostartfiles, so crtbegin.o (which defines __dso_handle, needed
// by libstdc++'s static destructors) is gone and its own linker scripts define it instead; programs
// with custom linker scripts (retropico) don't. Weak: a definition from the SDK wins.
extern "C" {
__attribute__((weak)) void *__dso_handle = &__dso_handle;
}

using namespace p2d;

// ??!!
extern bool stdio_usb_connected();

#if defined(PICO_RP2350) && defined(GPIO_PIN_PSRAM_CS)
extern "C" uint8_t __psram_start__;
#endif

PicoPlatform::PicoPlatform(const Display::Settings &displaySettings) : Platform(displaySettings) {
#if PWR_PIN_HOLD > -1
    // keep the board powered (power latch)
    gpio_init(PWR_PIN_HOLD);
    gpio_set_dir(PWR_PIN_HOLD, GPIO_OUT);
    gpio_put(PWR_PIN_HOLD, true);
#endif
    // first thing to do (reboot bootloader on key down)
    p_input = new PicoInput();
    p_input->onUpdate();
    const uint32_t flags = p2d_boot_flags();
    const bool boot_keys = !(flags & P2D_BOOT_NO_KEYS);
    if (boot_keys && p_input->getRawButtons() & Input::Button::DOWN) {
        reset_usb_boot(0, 0);
        while (true) tight_loop_contents();
    }

    // overclock: every clock above the chip's stock one runs at 1.30 V, the stock clock at the default
    // voltage. The application may pick the clock at run time: p2d_sys_khz(), 0 = the default. LEFT
    // held at power-on ignores it (safe mode, after choosing a clock the board can't run).
#if defined(PICO_RP2350)
    uint32_t sys_khz = P2D_RP2350_SYS_KHZ;
    constexpr uint32_t max_khz = 420000;
#else
    uint32_t sys_khz = 280000;
    constexpr uint32_t max_khz = 320000;
#endif
    if (flags & P2D_BOOT_STOCK_CLOCK) {
        sys_khz = SYS_CLK_KHZ;
    } else {
        const uint32_t want = boot_keys && p_input->getRawButtons() & Input::Button::LEFT ? 0 : p2d_sys_khz();
        uint vco, d1, d2;
        if (want >= SYS_CLK_KHZ && want <= max_khz && check_sys_clock_khz(want, &vco, &d1, &d2)) sys_khz = want;
    }
    m_sys_khz = sys_khz;
    // (a watchdog reset keeps the voltage of the previous program: set it for the stock clock too)
    vreg_set_voltage(sys_khz > SYS_CLK_KHZ ? VREG_VOLTAGE_1_30 : VREG_VOLTAGE_DEFAULT);
    if (sys_khz != SYS_CLK_KHZ) {
        busy_wait_at_least_cycles((SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST_DELAY_US * static_cast<uint64_t>(XOSC_HZ)) / 1000000);
#if defined(PICO_RP2350)
#if defined(GPIO_PIN_PSRAM_CS)
        // need to increase the qmi divider before upping sysclk to ensure we keep the output sck w/in legal bounds
        psram_reinit_timing_custom(sys_khz * 1000u);

        // per datasheet, need to do a dummy access and memory barrier before it takes effect
        volatile uint8_t *x = &__psram_start__;
        *x ^= 0xff;
        *x ^= 0xff;
        asm volatile("" ::: "memory");
#endif
        flash_set_timing_for(sys_khz);
#endif
        // set actual clock
        set_sys_clock_khz(sys_khz, true);
        sleep_ms(10);
    }
#if defined(PICO_RP2350)
    const bool flash_fast = p2d_flash_read_setup();
#endif

    // DEBUG
#if defined(PICO_DEBUG_UART) || defined(PICO_DEBUG_USB)
    // initialise USB serial connection for debugging
    log_line_init();
    stdio_init_all();
#if defined(PICO_DEBUG_USB) && !defined(P2D_NO_STDIO_USB)
    // wait for usb serial
    while (!stdio_usb_connected()) { sleep_ms(100); }
#endif
#endif

    printf("\r\nPicoPlatform: %s @ %lu MHz\r\n", PICO_BOARD, clock_get_hz(clk_sys) / 1000000);
#if defined(PICO_RP2350)
    printf("PicoPlatform: flash @ %lu MHz%s\r\n", clock_get_hz(clk_sys) / 1000000
           / ((qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB),
           flash_fast ? ", continuous read" : "");
#endif

#ifdef PICO_PSRAM_RP2040
    PSram::init();
#elif GPIO_PIN_PSRAM_CS
    printf("PicoPlatform: psram size: %i, used: %i, %lu MHz\r\n", __psram_size, __psram_total_used(),
           clock_get_hz(clk_sys) / 1000000
           / ((qmi_hw->m[1].timing & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB));
#endif

    if (!(flags & P2D_BOOT_NO_IO)) Io::init();
    p_battery = new PicoBattery();
    p_audio = new PicoAudio();
    if (displaySettings.bufferingMode == Display::Buffering::None) {
        p_display = new PicoDisplayDirectDraw(displaySettings);
    } else {
        p_display = new PicoDisplay(displaySettings);
    }
}

void PicoPlatform::reboot(uint32_t watchdog_scratch) {
    printf("PicoPlatform::reboot\r\n");

    if (p_display) {
        // clean both screen buffers
        p_display->clear();
        p_display->flip();
        p_display->clear();
        p_display->flip();
    }

    watchdog_hw->scratch[0] = watchdog_scratch;
    watchdog_reboot(0, 0, 50);

    // wait for the reset
    while (true) tight_loop_contents();
}

void PicoPlatform::sleep(const uint32_t ms) {
    sleep_ms(ms);
}

#if defined(PICO_RP2350) && defined(GPIO_PIN_PSRAM_CS)
// The PSRAM's read delay and longest burst are counted in system clocks: the timing for a high clock is wrong at a
// low one. This one is slow but right at both (it is set before the clock changes, and kept until it is back):
// 1/8 of the system clock, read one system clock after the edge, bursts of at most 320 clocks (6.7 us at 48 MHz).
static void __no_inline_not_in_flash_func(psram_slow_timing)(bool slow) {
    static uint32_t normal;
    const uint32_t irq = save_and_disable_interrupts();
    if (slow) {
        normal = qmi_hw->m[1].timing;
        qmi_hw->m[1].timing = (normal & ~(QMI_M1_TIMING_CLKDIV_BITS | QMI_M1_TIMING_RXDELAY_BITS
                                          | QMI_M1_TIMING_MAX_SELECT_BITS))
                              | 8u << QMI_M1_TIMING_CLKDIV_LSB | 2u << QMI_M1_TIMING_RXDELAY_LSB
                              | 5u << QMI_M1_TIMING_MAX_SELECT_LSB;
    } else {
        qmi_hw->m[1].timing = normal;
    }
    __dsb();
    __isb();
    restore_interrupts(irq);
}
#endif

void PicoPlatform::setLowPower(bool on) {
    // at the stock clock (and voltage) the UART runs from the system clock: leave it alone
    if (on == m_low_power || m_sys_khz <= SYS_CLK_KHZ || clock_get_hz(clk_peri) != USB_CLK_HZ) return;
    m_low_power = on;
    if (on) {
#if defined(PICO_RP2350) && defined(GPIO_PIN_PSRAM_CS)
        psram_slow_timing(true);
#endif
        // 48 MHz from the USB PLL, as set_sys_clock_khz() does on its way to a new clock (the flash timing suits
        // both). The peripherals already run from that PLL: the UART and the USB console don't notice.
        clock_configure_undivided(clk_sys, CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLKSRC_CLK_SYS_AUX,
                                  CLOCKS_CLK_SYS_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB, USB_CLK_HZ);
        pll_deinit(pll_sys);
        vreg_set_voltage(VREG_VOLTAGE_DEFAULT);
        printf("PicoPlatform: low power, %lu MHz\r\n", clock_get_hz(clk_sys) / 1000000);
    } else {
        // the voltage first
        vreg_set_voltage(VREG_VOLTAGE_1_30);
        busy_wait_us(SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST_DELAY_US);
        set_sys_clock_khz(m_sys_khz, true);
#if defined(PICO_RP2350) && defined(GPIO_PIN_PSRAM_CS)
        psram_slow_timing(false);
#endif
        printf("PicoPlatform: back to %lu MHz\r\n", clock_get_hz(clk_sys) / 1000000);
    }
}

PicoPlatform::~PicoPlatform() {
    printf("~PicoPlatform()\n");
}
