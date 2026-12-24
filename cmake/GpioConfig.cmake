function(add_gpio_definition flags gpio_name gpio_pin)
    if (NOT gpio_name)
        message(FATAL_ERROR "GPIO NAME not specified")
    endif ()

    # Check if the GPIO was defined via command line first
    if (DEFINED ${gpio_name})
        # Use the command line value instead
        list(APPEND ${flags} "-D${gpio_name}=${${gpio_name}}")
        message(STATUS "${gpio_name} => ${${gpio_name}}")
        # a preset's value only while it is still the cached one (not replaced by a -D since)
        if (NOT "${_P2D_PRESET_${gpio_name}}" STREQUAL "${${gpio_name}}")
            unset(_P2D_PRESET_${gpio_name} CACHE)
        endif ()
    else ()
        # No command line value, use the provided pin
        if (NOT DEFINED gpio_pin)  # Changed from "if (NOT gpio_pin)"
            message(FATAL_ERROR "GPIO PIN not specified")
        endif ()

        # Set the cache variable for future cmake runs
        set(${gpio_name} "${gpio_pin}" CACHE STRING "${gpio_name}")
        set(_P2D_PRESET_${gpio_name} "${gpio_pin}" CACHE INTERNAL "")   # came from the pinout preset
        list(APPEND ${flags} "-D${gpio_name}=${gpio_pin}")
        message(STATUS "${gpio_name} => ${gpio_pin}")
    endif ()

    # Propagate changes to parent scope
    set(${flags} "${${flags}}" PARENT_SCOPE)
endfunction()

# Default pinouts. PICO2D_PINOUT picks the table ("rp2040": retropico RP2040 board, "rp2350": retropico
# RP2350 board), by default from PICO_PLATFORM. Every pin can still be set alone with -DGPIO_PIN_<NAME>=<gpio>,
# -1 = not connected.
function(add_pico2d_gpio_definitions flags)
    set(_p2d_pins_rp2040
            LCD_CLK 5 LCD_DIN 4 LCD_DC 2 LCD_CS 1 LCD_RST 3 LCD_BL 0
            SD_CS 26 SD_CLK 22 SD_MOSI 21 SD_MISO 27
            AUDIO_DATA 20 AUDIO_CLOCK 18 AUDIO_LRC 19
            BTN_VOL_UP 6 BTN_VOL_DOWN 7 BTN_UP 8 BTN_LEFT 9 BTN_DOWN 10 BTN_RIGHT 11
            BTN_SELECT 12 BTN_START 13 BTN_A 15 BTN_B 14 BTN_SLEEP -1 PWR_HOLD -1 VBAT 29 VBUS 24
            UART_TX 16 UART_RX 17)
    set(_p2d_pins_rp2350
            LCD_CLK 10 LCD_DIN 11 LCD_DC 8 LCD_CS 9 LCD_RST -1 LCD_BL 13
            SD_CS 23 SD_CLK 18 SD_MOSI 19 SD_MISO 20
            AUDIO_DATA 24 AUDIO_CLOCK 25 AUDIO_LRC 26
            BTN_VOL_UP 21 BTN_VOL_DOWN 22 BTN_UP 1 BTN_LEFT 3 BTN_DOWN 2 BTN_RIGHT 4
            BTN_SELECT 16 BTN_START 15 BTN_A 5 BTN_B 6 BTN_SLEEP -1 PWR_HOLD 28 VBAT 29 VBUS -1
            UART_TX 0 UART_RX -1)

    if (NOT PICO2D_PINOUT)
        if (PICO_PLATFORM MATCHES "^rp2350")
            set(PICO2D_PINOUT "rp2350" CACHE STRING "Default gpio pinout: rp2040 or rp2350")
        else ()
            set(PICO2D_PINOUT "rp2040" CACHE STRING "Default gpio pinout: rp2040 or rp2350")
        endif ()
    endif ()
    if (NOT DEFINED _p2d_pins_${PICO2D_PINOUT})
        message(FATAL_ERROR "PICO2D_PINOUT: unknown pinout '${PICO2D_PINOUT}' (rp2040 or rp2350)")
    endif ()
    message(STATUS "pico2d pinout: ${PICO2D_PINOUT}")
    set(_list ${_p2d_pins_${PICO2D_PINOUT}})
    list(LENGTH _list _n)
    math(EXPR _last "${_n} - 1")
    # another pinout was used in this build directory: forget the pins its preset set (never one given
    # with -D: those are kept, a new build directory included)
    if (NOT "${_P2D_PINOUT_APPLIED}" STREQUAL "${PICO2D_PINOUT}")
        foreach (_i RANGE 0 ${_last} 2)
            list(GET _list ${_i} _name)
            if (DEFINED _P2D_PRESET_GPIO_PIN_${_name}
                    AND "${_P2D_PRESET_GPIO_PIN_${_name}}" STREQUAL "${GPIO_PIN_${_name}}")
                unset(GPIO_PIN_${_name} CACHE)
            endif ()
            unset(_P2D_PRESET_GPIO_PIN_${_name} CACHE)
        endforeach ()
        set(_P2D_PINOUT_APPLIED "${PICO2D_PINOUT}" CACHE INTERNAL "")
    endif ()
    foreach (_i RANGE 0 ${_last} 2)
        math(EXPR _j "${_i} + 1")
        list(GET _list ${_i} _name)
        list(GET _list ${_j} _pin)
        add_gpio_definition(${flags} "GPIO_PIN_${_name}" "${_pin}")
    endforeach ()
    # debug uart (PICO_DEBUG_UART): GPIO_PIN_UART_TX / GPIO_PIN_UART_RX (-1 = none). The UART instance follows
    # from the pins: TX on a pin = 0 mod 4, RX on a pin = 1 mod 4; UART0 on GP0-3, 12-19, 28-29, UART1 on
    # GP4-11, 20-27 (+ 32 on the RP2350B, same pattern)
    set(_uart -1)
    foreach (_dir TX RX)
        set(_pin ${GPIO_PIN_UART_${_dir}})
        if (_pin GREATER -1)
            math(EXPR _mod "${_pin} % 4")
            math(EXPR _inst "((${_pin} % 32 + 4) / 8) % 2")
            if ((_dir STREQUAL "TX" AND NOT _mod EQUAL 0) OR (_dir STREQUAL "RX" AND NOT _mod EQUAL 1))
                message(FATAL_ERROR "GPIO_PIN_UART_${_dir}=${_pin}: not a UART ${_dir} pin "
                        "(TX: GP0/4/8/12/16/20/24/28, RX: GP1/5/9/13/17/21/25/29)")
            endif ()
            if (_uart GREATER -1 AND NOT _uart EQUAL _inst)
                message(FATAL_ERROR "GPIO_PIN_UART_TX=${GPIO_PIN_UART_TX} and GPIO_PIN_UART_RX=${GPIO_PIN_UART_RX} "
                        "belong to different UARTs")
            endif ()
            set(_uart ${_inst})
        endif ()
    endforeach ()
    if (_uart GREATER -1)
        message(STATUS "debug uart: UART${_uart}")
        list(APPEND ${flags} -DPICO_DEFAULT_UART=${_uart})
    endif ()
    list(APPEND ${flags} -DPICO_DEFAULT_UART_TX_PIN=${GPIO_PIN_UART_TX} -DPICO_DEFAULT_UART_RX_PIN=${GPIO_PIN_UART_RX})
    set(${flags} "${${flags}}" PARENT_SCOPE)
endfunction()
