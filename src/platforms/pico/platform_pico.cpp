//
// Created by cpasjuste on 30/05/23.
//

#include <pico/time.h>
#include <pico/stdlib.h>
#include <pico/bootrom.h>
#include <hardware/vreg.h>
#include <hardware/clocks.h>
#include <hardware/watchdog.h>
#include "platform.h"
#include "platform_pico.h"
#include "pinout.h"

#if defined(PICO_RP2350)
#include <hardware/structs/qmi.h>
#include <hardware/sync.h>

// Flash (QMI window 0) clock = sys clock / divider: raise the divider *before* raising the sys
// clock so the flash stays within ~133 MHz (the boot divider would give 192 MHz at 384 MHz).
//
// RP2350 sys clock: 384 MHz = 12 MHz crystal * 128 (VCO 1536 MHz) / 4 / 1, exact; the flash runs at
// 384 / 3 = 128 MHz. (399 MHz was exact too, but with its VCO at 1596 of 1600 MHz and the flash at
// 133 MHz, both at their limit.)
// PICO2D_RP2350_SYS_KHZ (CMake), with or without PSRAM. Must be a clock set_sys_clock_khz() can make
// exactly (e.g. 384000, 360000, 300000, 252000).
#ifndef P2D_RP2350_SYS_KHZ
#define P2D_RP2350_SYS_KHZ 384000
#endif
static void __no_inline_not_in_flash_func(flash_set_timing_for)(uint32_t sys_khz) {
    uint32_t div = (sys_khz + 133000 - 1) / 133000;
    if (div < 2) div = 2;
    const uint32_t irq = save_and_disable_interrupts();
    uint32_t t = qmi_hw->m[0].timing;
    t &= ~(QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
    t |= (div << QMI_M0_TIMING_CLKDIV_LSB) | (2u << QMI_M0_TIMING_RXDELAY_LSB);
    qmi_hw->m[0].timing = t;
    __dsb();
    __isb();
    restore_interrupts(irq);
}
#endif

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
    if (p_input->getRawButtons() & Input::Button::DOWN) {
        reset_usb_boot(0, 0);
        while (true) tight_loop_contents();
    }

    // overclock
#if defined(PICO_RP2350)
#if defined(GPIO_PIN_PSRAM_CS)
#if P2D_RP2350_SYS_KHZ > 360000
        vreg_disable_voltage_limit();
        vreg_set_voltage(VREG_VOLTAGE_1_50);
#else
        vreg_set_voltage(VREG_VOLTAGE_1_30);
#endif
    busy_wait_at_least_cycles((SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST_DELAY_US * static_cast<uint64_t>(XOSC_HZ)) / 1000000);

    // need to increase the qmi divider before upping sysclk to ensure we keep the output sck w/in legal bounds
    psram_reinit_timing_custom(P2D_RP2350_SYS_KHZ * 1000u);

    // per datasheet, need to do a dummy access and memory barrier before it takes effect
    volatile uint8_t *x = &__psram_start__;
    *x ^= 0xff;
    *x ^= 0xff;
    asm volatile("" ::: "memory");

    // set actual clock
    flash_set_timing_for(P2D_RP2350_SYS_KHZ);
    set_sys_clock_khz(P2D_RP2350_SYS_KHZ, true);
    sleep_ms(10);
#else
    vreg_set_voltage(VREG_VOLTAGE_1_30);
    busy_wait_at_least_cycles((SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST_DELAY_US * static_cast<uint64_t>(XOSC_HZ)) / 1000000);
    // set actual clock
    flash_set_timing_for(P2D_RP2350_SYS_KHZ);
    set_sys_clock_khz(P2D_RP2350_SYS_KHZ, true);
    sleep_ms(10);
#endif
#else
    // TODO
    vreg_set_voltage(VREG_VOLTAGE_1_20);     // 280 MHz
    busy_wait_at_least_cycles((SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST_DELAY_US * static_cast<uint64_t>(XOSC_HZ)) / 1000000);
    set_sys_clock_khz(280000, false);
    sleep_ms(2);
#endif

    // DEBUG
#if defined(PICO_DEBUG_UART) || defined(PICO_DEBUG_USB)
    // initialise USB serial connection for debugging
    stdio_init_all();
#ifdef PICO_DEBUG_USB
    // wait for usb serial
    while (!stdio_usb_connected()) { sleep_ms(100); }
#endif
#endif

    printf("\r\nPicoPlatform: %s @ %lu MHz\r\n", PICO_BOARD, clock_get_hz(clk_sys) / 1000000);

#ifdef PICO_PSRAM_RP2040
    PSram::init();
#elif GPIO_PIN_PSRAM_CS
    printf("PicoPlatform: psram size: %i, used: %i\r\n", __psram_size, __psram_total_used());
#endif

    Io::init();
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

PicoPlatform::~PicoPlatform() {
    printf("~PicoPlatform()\n");
}
