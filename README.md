# libpico2d

A small C++ 2D / audio / input / storage framework for the **RP2040** and **RP2350**, with a **Linux
(SDL2)** port of the same API for development. It is the base of [RetroPico](https://github.com/retropico-dev/retropico):
its UI and the emulator front-ends are written against it, and run unchanged on the device and on a PC.

- [Features](#features)
- [Quick start](#quick-start)
- [API overview](#api-overview)
- [Storage and flash layout](#storage-and-flash-layout)
- [Hardware and pins](#hardware-and-pins)
- [Build options](#build-options)
- [Debug console and keyboard](#debug-console-and-keyboard)
- [Source layout](#source-layout)

## Features

| | Pico (RP2040 / RP2350) | Linux |
|---|---|---|
| Display | ST7789 SPI LCD driven by PIO + DMA; single or double buffering (core 1 pushes the frame); RGB565 / RGB444 / ARGB444 | SDL2 window |
| Drawing | Adafruit GFX primitives and fonts, surfaces (BMP), widgets (bitmap, rectangle, text), [tweeny](https://github.com/mobius3/tweeny) tweens | same |
| Audio | I2S (MAX98357A type) through pico-extras' audio pool, volume | SDL2 audio queue |
| Input | GPIO buttons (active low, pull-ups), volume keys | keyboard: arrows, keypad 1 / 2 (A / B), 4 / 5 (START / SELECT), keypad + / - (volume) |
| Storage | SD card over SPI (FatFs `sd:`), FatFs on internal flash (`flash:`), read-only resources compiled in (`res:`) | images `sd.img` / `flash.raw` |
| Clocks | overclock at boot: RP2040 280 MHz, RP2350 360 MHz (with or without PSRAM; `PICO2D_RP2350_SYS_KHZ`), at 1.30 V; an application can choose at run time (`p2d_sys_khz()`, `p2d_boot_flags()` in `platform_pico.h`) | - |
| Memory | optional PSRAM heap (RP2040 SPI / RP2350 QSPI): `malloc` is wrapped to use it | - |

## Quick start

```cmake
cmake_minimum_required(VERSION 3.13)
if (NOT PLATFORM_LINUX)
    include(external/libpico2d/src/platforms/pico/cmake/pico_sdk_import.cmake)
endif ()
add_subdirectory(external/libpico2d)
project(hello C CXX ASM)

add_executable(hello main.cpp)
target_link_libraries(hello pico2d-skeleton)
target_set_pico2d_stuff(hello)              # linker script, uf2, pico_sdk bits (no-op on Linux)
target_add_resources(hello romfs/logo.bmp)  # optional: files readable as "res:/romfs/logo.bmp"
```

```cpp
#include "platform.h"
#include "text.h"

using namespace p2d;

int main() {
    Display::Settings ds{
        .displaySize = {240, 240},            // the LCD
        .renderSize = {240, 240},             // the framebuffer
        .renderBounds = {0, 0, 240, 240},     // where it is drawn (scaled if != renderSize)
        .bufferingMode = Display::Buffering::Double,
        .format = Display::Format::RGB565
    };
    auto platform = new P2DPlatform(ds);

    auto text = new Text(10, 10, "Hello RetroPico");
    text->setColor(Display::Color::Red);
    platform->add(text);

    while (platform->loop()) {               // input, update, draw, flip
        if (platform->getInput()->getButtons() & Input::Button::START) break;
    }
    delete platform;
}
```

A complete example (sprites, bitmaps from resources, text) is in [`example/`](example), built with
`-DBUILD_EXAMPLE=ON`.

## API overview

All classes are in the `p2d` namespace. `P2DPlatform` is the platform class of the current target
(Pico or Linux).

- **`Platform`**: owns the display, input and audio, and is the root `Widget`. `loop()` reads the
  input, updates and draws the widget tree, and flips; it returns false to quit.
  `getDisplay()`, `getInput()`, `getAudio()`.
- **`Display`**: an Adafruit GFX canvas. `clear()`, `put(x, y, color)`, `put(buffer, count)` (stream
  pixels into the current window, the fast path used by emulators to "direct draw" lines),
  `drawSurface()`, `drawText()`, `flip()`.
  - Buffering `None`: no framebuffer, draw straight to the LCD (emulators).
  - `Single`: one framebuffer (w * h * bpp bytes).
  - `Double`: two framebuffers, core 1 sends one to the LCD while core 0 draws the other.
- **`Input`**: `getButtons()` returns a bitmask of `Input::Button` (`B1`, `B2`, `START`, `SELECT`, the
  d-pad, `VOL_UP`, `VOL_DOWN`, `QUIT`). The volume keys are handled by the platform.
- **`Audio`**: `setup(rate, samples, channels)`, `play(data, frames)` (signed 16-bit, blocks while the
  output queue is full, which paces the caller), `setVolume()` / `getVolume()`, `setGain()` (level of the source, loud
  peaks are rounded off instead of clipped).
- **`Io`** (static): files and directories on `sd:`, `flash:` and `res:` (`Io::File`, read / write /
  list), copy between devices, and raw flash access (below).
- **Widgets**: `Widget` (position, size, origin, visibility, children), `Rectangle`, `Bitmap`, `Text`;
  `Surface` holds pixels (loaded from a BMP file).

**Hooks** for programs that use core 1 themselves (emulators):

- `io_flash_set_core1_pause(pause, resume)` (`storage/flash.h`): flash erase / program stop XIP, so core 1
  must not run from flash meanwhile. The flash functions call `pause()` before and `resume()` after.
- `st7789_idle` (`display/st7789/st7789.h`): called repeatedly while the LCD driver waits for the previous
  DMA transfer, to do useful work (for example audio synthesis) instead of spinning.

## Storage and flash layout

| Device | Backing | Use |
|---|---|---|
| `sd:` | SD card, FatFs over SPI | roms, saves, BIOS files |
| `flash:` | internal flash from 6 MB to the end (10 MB on a 16 MB chip), FatFs | data that must be memory mapped (XIP), e.g. the rom being played; configuration |
| `res:` | compiled into the program ([CMakeRC](https://github.com/vector-of-bool/cmrc)) | fonts, pictures |

Flash offsets, set with CMake options (defaults in [`src/io.h`](src/io.h)):

| Offset | Option | |
|---|---|---|
| `0x000000` | | program(s), free for the application (RetroPico puts its bootloader, UI and cores there) |
| `0x500000` | `PICO2D_FLASH_OFFSET_CACHE` | raw area up to the FatFs, free for the application (`FLASH_TARGET_OFFSET_CACHE`); may be empty |
| `0x600000` | `PICO2D_FLASH_OFFSET_FATFS` | FatFs `flash:` up to the end of the flash (`FLASH_TARGET_OFFSET_FATFS`) |

A file written to `flash:` with `Io` copy is allocated contiguously (`f_expand`), so it can be read
straight through XIP at `XIP_BASE + FLASH_TARGET_OFFSET_FATFS + sector * 4096`: this is how a 4 MB rom
is used on a chip with 264 KB of RAM. Flash writes erase every 4 KB sector they cover, and pause core 1
and the display while they run.

On Linux the two FatFs devices are disk images in the working directory (`sd.img`, `flash.raw`).

## Hardware and pins

Two default pinouts, picked by `PICO2D_PINOUT` (by default from the chip): `rp2040` (RetroPico board,
Waveshare RP2040-Plus 16 MB) and `rp2350` (RetroPico RP2350 board).

| Function | `rp2040` | `rp2350` |
|---|---|---|
| LCD ST7789 (SPI by PIO) | CLK 5, DIN 4, DC 2, CS 1, RST 3, BL 0 | CLK 10, DIN 11, DC 8, CS 9, RST - (software reset), BL 13 |
| SD card (SPI by PIO) | CLK 22, MOSI 21, MISO 27, CS 26 | CLK 18, MOSI 19, MISO 20, CS 23 |
| Audio I2S | DATA 20, BCLK 18, LRCLK 19 | DATA 24, BCLK 25, LRCLK 26 |
| Buttons | UP 8, DOWN 10, LEFT 9, RIGHT 11, A (B1) 15, B (B2) 14, SELECT 12, START 13, VOL+ 6, VOL- 7 | UP 1, DOWN 2, LEFT 3, RIGHT 4, A (B1) 5, B (B2) 6, SELECT 16, START 15, VOL+ 21, VOL- 22 |
| Power latch (`PWR_HOLD`, driven high at boot) | - | 28 |
| Debug UART TX / RX (`UART_TX` / `UART_RX`, UART0 or 1 from the pins) | 16 / 17 | 0 / - |

Every pin can be changed on the CMake command line with its name, for example
`-DGPIO_PIN_LCD_CLK=10 -DGPIO_PIN_BTN_A=2`; `-1` disables an optional pin (`GPIO_PIN_LCD_RST`,
`GPIO_PIN_BTN_SLEEP`, `GPIO_PIN_PWR_HOLD`, ...). The tables are in
[`cmake/GpioConfig.cmake`](cmake/GpioConfig.cmake) (`add_pico2d_gpio_definitions`, also usable by an
application's own targets, like retropico's bootloader). Changing `PICO2D_PINOUT` in an existing build
directory resets the pins to the new table.

## Build options

| Option | Default | |
|---|---|---|
| `PLATFORM_LINUX` | OFF | build for Linux with SDL2 instead of the pico-sdk |
| `PICO_BOARD` | `waveshare_rp2040_plus_16mb` | pico-sdk board (sets the chip and flash size) |
| `PICO_DISPLAY_ST7789` | ON | ST7789 LCD driver |
| `PICO_DISPLAY_WIDTH` / `PICO_DISPLAY_HEIGHT` | 240 / 240 | LCD size (`DISPLAY_WIDTH` / `DISPLAY_HEIGHT` in the code): 240x240, or 320x240 for a 240x320 panel in landscape |
| `PICO_DISPLAY_ROTATION` | 0 (90 when wider than tall) | 0, 90, 180, 270 |
| `PICO_PSRAM` | OFF | PSRAM heap (`GPIO_PIN_PSRAM_CS`) |
| `PICO2D_FLASH_FAST_READ` | ON | RP2350: flash reads without the command byte ("continuous read"): ~20 % less time per cache miss. Checked at start, a flash without this mode keeps the boot ROM's |
| `PICO2D_PSRAM_MAX_MHZ` | 109 | RP2350: PSRAM clock cap; the clock is a whole fraction of the system clock (at 360 MHz: 90 MHz, or 120 MHz with 133). Test the board before raising it |
| `PICO2D_RP2350_SYS_KHZ` | 360000 | RP2350 system clock in kHz, with or without PSRAM (must be exact from the 12 MHz crystal) |
| `PICO2D_LCD_MHZ` | 90 | LCD SPI clock in MHz, at most half the system clock. The clock used is the system clock divided by a whole number, at or below this one (90 at 360 MHz, 74.4 at 372). Lower it if the picture is corrupted; an application can choose at run time (`p2d_lcd_mhz()`) |
| `PICO2D_SD_MAX_MHZ` | 0 (no cap) | SD card clock cap in MHz. Reads and writes are CRC checked and retried, so this only avoids retries on marginal wiring (e.g. 15 for jumper wires) |
| `PICO2D_BATTERY_DROP_MV` | 300 with the `rp2040` pinout, else 0 | What the board loses between the battery and the voltage it measures, in mV, added to the reading (the Waveshare RP2040-Plus measures VSYS, behind a Schottky diode) |
| `PICO_DEBUG_UART` / `PICO_DEBUG_USB` | OFF | stdio on UART0 or USB |
| `PICO2D_FLASH_OFFSET_CACHE` | `0x500000` | raw flash area (see above) |
| `PICO2D_FLASH_OFFSET_FATFS` | `0x600000` | start of `flash:` |
| `BUILD_EXAMPLE` | OFF | build `example/` |

The pico-sdk is fetched by CMake when `PICO_SDK_PATH` is not set. Release builds use `-O3 -ffast-math`.

`target_set_pico2d_stuff(target [linker_script])` sets up a Pico executable: linker script (the default
one, or a custom one, e.g. to link a program at another flash offset as RetroPico does), uf2 output,
PSRAM `malloc` wrapping.

## Debug console and keyboard

With stdio on USB or a UART (`PICO_DEBUG_USB` / `PICO_DEBUG_UART`), the device reads keys from its
console as well as from the GPIO buttons:

- **A plain terminal** (`tio /dev/ttyACM0`): 1 / 2 = B1 / B2, 4 = SELECT, 5 = START, arrows = d-pad,
  + / - = volume, q = QUIT. A terminal only sends characters, so a key counts as held while its key
  repeat goes on (a tap is a short press).
- **[`tools/pico_debug.py`](tools/pico_debug.py)** `[/dev/ttyACM0]`: a window that shows the device's
  log (no terminal needed), reconnects by itself when the device reboots, and sends the keyboard with
  real presses and releases (holds and combos are exact). It lists the keys: arrows, X / Z (B1 / B2),
  Enter (START), Backspace (SELECT), + / -, Q, as well as the terminal keys above. Needs Tkinter
  (`sudo apt install python3-tk`); close `tio` first, only one program can use the port.

The script sends RS (0x1e) + 4 letters 'a'-'p' (a mask of the buttons held, 4 bits per letter), on
every change and every 100 ms while held; the device lets go of it 300 ms after the last one. Keys
still held when the device reboots (seen as a disconnect on USB, or its boot lines on a probe's UART)
are ignored until released.

## Source layout

```
src/                     portable code: platform, display, input, audio (interfaces), io, widgets, utility
src/fatfs                FatFs
src/romfs                res: device (CMakeRC)
src/platforms/pico       RP2040 / RP2350: ST7789 PIO driver, I2S audio, GPIO input, SD card, flash, PSRAM, clocks
src/platforms/linux      SDL2 implementation of the same interfaces
external/                Adafruit-GFX-Library, tweeny
example/                 sample program
```
