//
// Created by cpasjuste on 30/05/23.
//

#ifndef P2D_PLATFORM_PICO_H
#define P2D_PLATFORM_PICO_H

#include <pico.h>
#include <pico/multicore.h>
#include "pico_display.h"
#include "pico_display_direct.h"
#include "input_pico.h"
#include "audio_pico.h"
#include "pico_battery.h"

#ifdef GPIO_PIN_PSRAM_CS
#include "psram.h"
#endif

#define in_ram __not_in_flash_func

// Run-time choices an application can make by defining these functions (libpico2d has weak defaults,
// returning 0). They are called at power-on, before any file system is mounted.
#define P2D_BOOT_STOCK_CLOCK 1u     // no overclock: the chip's stock clock and voltage
#define P2D_BOOT_NO_KEYS 2u         // no power-on shortcuts (DOWN: USB BOOTSEL, LEFT: default clock)
#define P2D_BOOT_NO_IO 4u           // don't mount the file systems (call Io::init() later if needed)
extern "C" uint32_t p2d_boot_flags();

// system clock in kHz (0: the default)
extern "C" uint32_t p2d_sys_khz();

// LCD SPI clock cap in MHz (0: the one given to the display, PICO2D_LCD_MHZ by default)
extern "C" float p2d_lcd_mhz();

#ifdef PICO_RP2350
// flash timing for the clock and command-less reads (at start, and after anything that used the SDK's flash functions:
// they leave the slower boot mode; io_flash_* do it). true: command-less
extern "C" bool p2d_flash_read_setup(void);
#endif

namespace p2d {
    class PicoPlatform : public Platform {
    public:
        explicit PicoPlatform(const Display::Settings &displaySettings);

        ~PicoPlatform() override;

        void reboot(uint32_t watchdog_scratch = 0) override;

        void sleep(uint32_t ms) override;

        void setLowPower(bool on) override;

    private:
        uint32_t m_sys_khz = 0;     // the clock chosen at start
        bool m_low_power = false;
    };
}

#endif //P2D_PLATFORM_PICO_H
