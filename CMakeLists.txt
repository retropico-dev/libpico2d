cmake_minimum_required(VERSION 3.10)
#set(CMAKE_VERBOSE_MAKEFILE ON CACHE BOOL "ON")

# main options
option(BUILD_EXAMPLE "Build example project" OFF)
# pico options
option(PICO_DEBUG_UART "Pico uart debug" OFF)
option(PICO_DEBUG_USB "Pico usb debug" OFF)
option(PICO_PSRAM "Pico psram support (rp2040 spi / rp2350 qspi)" OFF)
option(PICO_DISPLAY_ST7789 "Pico ST7789 display support (pio)" ON)
# display size (DISPLAY_WIDTH / DISPLAY_HEIGHT): 240x240, or 320x240 (an ST7789 240x320 panel used in
# landscape: rotation 90 by default)
set(PICO_DISPLAY_WIDTH "240" CACHE STRING "Display width in pixels (240 or 320)")
set(PICO_DISPLAY_HEIGHT "240" CACHE STRING "Display height in pixels")
if (NOT DEFINED PICO_DISPLAY_ROTATION AND PICO_DISPLAY_WIDTH GREATER PICO_DISPLAY_HEIGHT)
    set(PICO_DISPLAY_ROTATION "90" CACHE STRING "Pico display rotation (0, 90, 180, 270)")
endif ()
set(PICO_DISPLAY_ROTATION "0" CACHE STRING "Pico display rotation (0, 90, 180, 270)")
message(STATUS "pico2d display: ${PICO_DISPLAY_WIDTH}x${PICO_DISPLAY_HEIGHT}, rotation ${PICO_DISPLAY_ROTATION}")
# internal flash layout: the program(s), a raw area at PICO2D_FLASH_OFFSET_CACHE (free for the
# application, may be empty), then the "flash:" FatFs from PICO2D_FLASH_OFFSET_FATFS to the end
# RP2350 system clock (kHz), with or without PSRAM: 360 MHz by default (exact from the 12 MHz crystal;
# flash at 120 MHz, PSRAM divider computed for it)
option(PICO2D_FLASH_FAST_READ "RP2350: flash reads without the command byte (continuous read)" ON)
set(PICO2D_RP2350_SYS_KHZ "360000" CACHE STRING "RP2350 system clock in kHz (default 360000)")
# LCD SPI clock (MHz), at most half the system clock; lower it if the picture is corrupted
set(PICO2D_LCD_MHZ "90" CACHE STRING "LCD SPI clock in MHz (default 90)")
# SD card clock cap in MHz (0: none, the card's speed: 24 MHz, or 40 MHz with high speed at 360 MHz). Reads
# are CRC checked and retried, so a lower cap only avoids retries on marginal wiring (e.g. jumper wires)
set(PICO2D_SD_MAX_MHZ "0" CACHE STRING "SD card clock cap in MHz (0 = no cap)")
# What the board loses between the battery and the voltage it measures (GPIO_PIN_VBAT), in mV, added to the
# reading. Empty: 300 with the rp2040 pinout (the RP2040-Plus measures VSYS, behind a Schottky diode), else 0
set(PICO2D_BATTERY_DROP_MV "" CACHE STRING "Battery voltage lost before the ADC, in mV (default: from the pinout)")
set(PICO2D_FLASH_OFFSET_CACHE "0x500000" CACHE STRING "Flash offset of the raw cache area (default 5 MB)")
set(PICO2D_FLASH_OFFSET_FATFS "0x600000" CACHE STRING "Flash offset of the flash: FatFs, up to the end of the flash (default 6 MB)")

# libpico2d default board is adafruit feather rp2040
if (NOT PLATFORM_LINUX)
    if (NOT PICO_BOARD)
        #set(PICO_BOARD "adafruit_feather_rp2040" CACHE STRING "" FORCE) # v1.0 rev board
        set(PICO_BOARD "waveshare_rp2040_plus_16mb" CACHE STRING "" FORCE) # v1.1 rev board
    endif ()
    if (PICO_PSRAM OR PICO_BOARD STREQUAL "pimoroni_pico_plus2_rp2350")
        # use a custom malloc wrapper
        set(SKIP_PICO_MALLOC 1 CACHE BOOL "" FORCE)
        set(PICO_PSRAM ON CACHE BOOL "" FORCE)
    endif ()

    # use the picotool installed by the VS Code extension (~/.pico-sdk/picotool/<version>/picotool)
    # instead of building one, unless picotool_DIR is set; the newest version is used
    if (NOT picotool_DIR AND NOT DEFINED ENV{picotool_DIR})
        file(GLOB _picotool_cfgs "$ENV{HOME}/.pico-sdk/picotool/*/picotool/picotoolConfig.cmake")
        if (_picotool_cfgs)
            list(SORT _picotool_cfgs COMPARE NATURAL ORDER DESCENDING)
            list(GET _picotool_cfgs 0 _picotool_cfg)
            get_filename_component(_picotool_dir "${_picotool_cfg}" DIRECTORY)
            set(picotool_DIR "${_picotool_dir}" CACHE PATH "picotool cmake package")
            message(STATUS "Using picotool: ${picotool_DIR}")
        endif ()
    endif ()

    # initialize the SDK based on PICO_SDK_PATH
    # note: this must happen before project()
    include(${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/cmake/pico_sdk_import.cmake)

    # for pico_audio_i2s, hardware_sleep
    include(${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/cmake/pico_extras_import.cmake)
else ()
    # TODO: handle linux
    #message(FATAL_ERROR "PICO_SDK_PATH not variable not set: https://github.com/raspberrypi/pico-sdk")
endif ()

project(pico2d-skeleton)

if (PICO_BOARD)
    # initialize the Raspberry Pi Pico SDK
    pico_sdk_init()
else ()
    # i want all executable located at root of build directory
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} CACHE STRING "" FORCE)
endif ()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# TODO: why ?
set(CMAKE_FLAGS_RELEASE_FIX "-fno-move-loop-invariants -fno-devirtualize -fno-devirtualize-speculatively")
set(CMAKE_C_FLAGS_RELEASE "-DNDEBUG -O3 -ffast-math -ffunction-sections -fdata-sections ${CMAKE_FLAGS_RELEASE_FIX}" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-DNDEBUG -O3 -ffast-math -ffunction-sections -fdata-sections ${CMAKE_FLAGS_RELEASE_FIX}" CACHE STRING "" FORCE)

# common source files
file(GLOB PLATFORM_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c*
        ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/*.c*
        ${CMAKE_CURRENT_SOURCE_DIR}/src/utility/*.c*
        ${CMAKE_CURRENT_SOURCE_DIR}/src/compat/*.c*
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fatfs/*.c*
        ${CMAKE_CURRENT_SOURCE_DIR}/external/Adafruit-GFX-Library/Adafruit_GFX.cpp
)
set(PLATFORM_INCLUDES
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/src/utility
        ${CMAKE_CURRENT_SOURCE_DIR}/src/compat
        ${CMAKE_CURRENT_SOURCE_DIR}/src/fatfs
        ${CMAKE_CURRENT_SOURCE_DIR}/src/romfs
        ${CMAKE_CURRENT_SOURCE_DIR}/external/Adafruit-GFX-Library
)

list(APPEND PLATFORM_FLAGS -DPICO_DISPLAY_ROTATION=${PICO_DISPLAY_ROTATION} -DARDUINO=123
        -DDISPLAY_WIDTH=${PICO_DISPLAY_WIDTH} -DDISPLAY_HEIGHT=${PICO_DISPLAY_HEIGHT}
        -DP2D_RP2350_SYS_KHZ=${PICO2D_RP2350_SYS_KHZ}
        -DP2D_FLASH_FAST_READ=$<BOOL:${PICO2D_FLASH_FAST_READ}>
        -DP2D_SD_MAX_MHZ=${PICO2D_SD_MAX_MHZ}
        -DP2D_LCD_MHZ=${PICO2D_LCD_MHZ}
        -DFLASH_TARGET_OFFSET_CACHE=${PICO2D_FLASH_OFFSET_CACHE} -DFLASH_TARGET_OFFSET_FATFS=${PICO2D_FLASH_OFFSET_FATFS})

# tweeny
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/external/tweeny tweeny)
list(APPEND PLATFORM_LIBS tweeny)

# resources (romfs)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CMakeRC.cmake)
list(APPEND PLATFORM_INCLUDES ${CMAKE_BINARY_DIR}/_cmrc/include)
function(target_add_resources target)
    cmrc_add_resource_library(${target}-resources NAMESPACE pico2d ${ARGN})
    target_link_libraries(${target} ${target}-resources)
    target_sources(${target} PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/romfs/romfs.cpp)
endfunction()

# gpio pinout configuration
include(cmake/GpioConfig.cmake)

if (PICO_BOARD)
    file(GLOB TEMP
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/*.c*
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/storage/*.c*
    )
    list(APPEND PLATFORM_SOURCES ${TEMP})
    list(APPEND PLATFORM_INCLUDES
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/misc
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/storage
    )
    list(APPEND PLATFORM_FLAGS
            PARAM_ASSERTIONS_DISABLE_ALL=1
            PICO_ENTER_USB_BOOT_ON_EXIT=1
            PICO_STDIO_ENABLE_CRLF_SUPPORT=0
            PICO_STDIO_DEFAULT_CRLF=0
            PICO_PRINTF_SUPPORT_FLOAT=1
            PICO_PRINTF_SUPPORT_EXPONENTIAL=0
            PICO_PRINTF_SUPPORT_LONG_LONG=1
            PICO_PRINTF_SUPPORT_PTRDIFF_T=0
            PICO_AUDIO_I2S_PIO=1
            PICO_AUDIO_I2S_DMA_IRQ=1
    )
    list(APPEND PLATFORM_LIBS
            -Wl,--print-memory-usage
            pico_stdlib
            pico_multicore
            pico_audio_i2s
            hardware_pio
            hardware_dma
            hardware_flash
            hardware_adc
            #hardware_interp
    )

    # gpio pinout (cmake/GpioConfig.cmake)
    add_pico2d_gpio_definitions(PLATFORM_FLAGS)

    set(_p2d_drop "${PICO2D_BATTERY_DROP_MV}")
    if (_p2d_drop STREQUAL "")
        set(_p2d_drop 0)
        if (PICO2D_PINOUT STREQUAL "rp2040")
            set(_p2d_drop 300)
        endif ()
    endif ()
    message(STATUS "battery drop: ${_p2d_drop} mV")
    list(APPEND PLATFORM_FLAGS -DP2D_BATTERY_DROP_MV=${_p2d_drop})

    message(STATUS "platform: ${PICO_PLATFORM}")
    if (PICO_PLATFORM STREQUAL "rp2040")
        list(APPEND PLATFORM_LIBS hardware_sleep)
    endif ()

    # display driver
    if (PICO_DISPLAY_ST7789)
        file(GLOB TEMP ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/display/st7789/*.c*)
        list(APPEND PLATFORM_SOURCES ${TEMP})
        list(APPEND PLATFORM_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/display/st7789)
    endif ()

    # psram module
    # TODO: rp2350 PIMORONI_PICO_PLUS2_PSRAM_CS_PIN 47
    if (PICO_PSRAM)
        if (PICO_PLATFORM STREQUAL "rp2040")
            message(FATAL_ERROR "TODO: enable rp2040 psram code back")
            add_subdirectory(src/platforms/pico/psram/aps6404)
            list(APPEND PLATFORM_FLAGS -DPICO_PSRAM_RP2040=1)
            list(APPEND PLATFORM_LIBS aps6404)
        else ()
            list(APPEND PLATFORM_SOURCES
                    ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/psram/psram.c
                    ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/psram/malloc-wrapper.c
                    ${CMAKE_CURRENT_SOURCE_DIR}/external/tlsf/tlsf.c
            )
            list(APPEND PLATFORM_INCLUDES
                    ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/psram
                    ${CMAKE_CURRENT_SOURCE_DIR}/external/tlsf/include
            )
            set(PICO_PSRAM_CS 47 CACHE STRING "RP2350 PSRAM chip select GPIO (QMI CS1: 0, 8, 19 or 47)")
            add_gpio_definition(PLATFORM_FLAGS "GPIO_PIN_PSRAM_CS" "${PICO_PSRAM_CS}")
            # the clock is a whole fraction of the system's: 360 MHz gives 90 MHz with 109, 120 MHz with 133
            set(PICO2D_PSRAM_MAX_MHZ 109 CACHE STRING "RP2350 PSRAM clock cap in MHz (109: safe; up to 133 on good boards)")
            list(APPEND PLATFORM_FLAGS -DRP2350_PSRAM_MAX_SCK_HZ=${PICO2D_PSRAM_MAX_MHZ}000000)
        endif ()
    endif ()

    # picoprobe debug
    if (PICO_DEBUG_UART)
        list(APPEND PLATFORM_FLAGS -DPICO_DEBUG_UART)
    elseif (PICO_DEBUG_USB)
        list(APPEND PLATFORM_FLAGS -DPICO_DEBUG_USB)
    endif ()

    # pico2d stuff (custom linker script, ...)
    if (NOT PICO_FLASH_SIZE_BYTES)
        if (PICO_DEFAULT_FLASH_SIZE_BYTES)
            set(PICO_FLASH_SIZE_BYTES ${PICO_DEFAULT_FLASH_SIZE_BYTES})
        else ()
            set(PICO_FLASH_SIZE_BYTES "2 * 1024 * 1024")
            message(WARNING "PICO_FLASH_SIZE_BYTES not set, using defaults (${PICO_FLASH_SIZE_BYTES})")
        endif ()
    endif ()
    function(target_set_pico2d_stuff TARGET)
        # check if custom ld script is passed as optional argument
        set(custom_ld_script "")
        if (ARGN)
            list(GET ARGN 0 custom_ld_script)
        endif ()

        if (PICO_BOARD)
            set(PICO_FLASH_SIZE_BYTES_STRING " ${PICO_FLASH_SIZE_BYTES}")
            if (ARGN)
                set(SRC_LD "${custom_ld_script}")
                configure_file("${SRC_LD}" "${CMAKE_CURRENT_BINARY_DIR}/memmap.ld" COPYONLY)
            else ()
                set(PICO_PSRAM_SIZE_BYTES_STRING " (8 * 1024 * 1024) ")
                if (PICO_PLATFORM STREQUAL "rp2040")
                    set(SRC_LD "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/platforms/pico/misc/memmap_rp2040.ld")
                else () # rp2350
                    if (PICO_PSRAM)
                        set(SRC_LD "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/platforms/pico/misc/memmap_rp2350_psram.ld")
                    else ()
                        set(SRC_LD "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/platforms/pico/misc/memmap_rp2350.ld")
                    endif ()
                endif ()
                configure_file("${SRC_LD}" "${CMAKE_CURRENT_BINARY_DIR}/memmap.ld")
            endif ()

            message(STATUS "${TARGET} ld script: ${SRC_LD}, flash size:${PICO_FLASH_SIZE_BYTES_STRING}")

            # add include path for linker scripts
            target_link_options(${TARGET} PRIVATE "LINKER:-L${CMAKE_CURRENT_BINARY_DIR}")
            pico_set_linker_script(${TARGET} "${CMAKE_CURRENT_BINARY_DIR}/memmap.ld")

            # add dependencies on the 'included' linker script
            # so that the target gets rebuilt on changes
            pico_add_link_depend(${TARGET} "${SRC_LD}")

            # psram
            if (PICO_PSRAM)
                pico_wrap_function(${TARGET} malloc)
                pico_wrap_function(${TARGET} calloc)
                pico_wrap_function(${TARGET} realloc)
                pico_wrap_function(${TARGET} free)
            endif ()

            # debug
            pico_add_uf2_output(${TARGET})
            if (PICO_DEBUG_UART)
                pico_enable_stdio_usb(${TARGET} 0)
                pico_enable_stdio_uart(${TARGET} 1)
            elseif (PICO_DEBUG_USB)
                pico_enable_stdio_usb(${TARGET} 1)
                pico_enable_stdio_uart(${TARGET} 0)
            else ()
                pico_enable_stdio_usb(${TARGET} 0)
                pico_enable_stdio_uart(${TARGET} 0)
            endif ()
        endif ()
    endfunction()
else ()
    file(GLOB_RECURSE TEMP
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/linux/*.c*
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/linux/storage/*.c*
    )
    list(APPEND PLATFORM_SOURCES ${TEMP})
    list(APPEND PLATFORM_INCLUDES
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/linux
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/linux/storage
    )
    # SDL2
    include(FindPkgConfig)
    pkg_search_module(SDL2 REQUIRED sdl2)
    list(APPEND PLATFORM_INCLUDES ${SDL2_INCLUDE_DIRS})
    list(APPEND PLATFORM_FLAGS -DLINUX)
    list(APPEND PLATFORM_LIBS ${SDL2_LIBRARIES})
    function(target_set_pico2d_stuff TARGET)
    endfunction()
endif ()

####################
# skeleton library
####################
add_library(pico2d-skeleton INTERFACE)
target_sources(pico2d-skeleton INTERFACE ${PLATFORM_SOURCES})
target_include_directories(pico2d-skeleton INTERFACE ${PLATFORM_INCLUDES})
target_compile_definitions(pico2d-skeleton INTERFACE ${PLATFORM_FLAGS})
target_link_libraries(pico2d-skeleton INTERFACE ${PLATFORM_LIBS})

if (PICO_BOARD)
    # psram
    if (PICO_PSRAM)
        pico_wrap_function(pico2d-skeleton malloc)
        pico_wrap_function(pico2d-skeleton calloc)
        pico_wrap_function(pico2d-skeleton realloc)
        pico_wrap_function(pico2d-skeleton free)
    endif ()

    # ST7789 pio
    if (PICO_DISPLAY_ST7789)
        pico_generate_pio_header(pico2d-skeleton
                ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/display/st7789/st7789-spi.pio
        )
    endif ()

    # sdcard
    pico_generate_pio_header(pico2d-skeleton
            ${CMAKE_CURRENT_SOURCE_DIR}/src/platforms/pico/storage/spi.pio)
endif ()

####################
# example
####################
if (BUILD_EXAMPLE)
    add_subdirectory(example)
endif ()
