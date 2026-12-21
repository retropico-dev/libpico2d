//
// Created by cpasjuste on 31/05/23.
//

#include <pico/stdio.h>
#include <hardware/gpio.h>
#include "platform.h"
#include "pinout.h"

#if defined(BTN_PIN_SLEEP)

#include "sleep.h"

#endif

using namespace p2d;

PicoInput::PicoInput() : Input() {
    // setup buttons pins
    m_mapping[0] = {B1, BTN_PIN_A, "B1"};
    m_mapping[1] = {B2, BTN_PIN_B, "B2"};
    m_mapping[2] = {START, BTN_PIN_START, "START"};
    m_mapping[3] = {SELECT, BTN_PIN_SELECT, "SELECT"};
    m_mapping[4] = {LEFT, BTN_PIN_LEFT, "LEFT"};
    m_mapping[5] = {RIGHT, BTN_PIN_RIGHT, "RIGHT"};
    m_mapping[6] = {UP, BTN_PIN_UP, "UP"};
    m_mapping[7] = {DOWN, BTN_PIN_DOWN, "DOWN"};
#if defined(BTN_PIN_VOL_U) && defined(BTN_PIN_VOL_D)
    m_mapping[8] = {VOL_UP, BTN_PIN_VOL_U, "VOL_UP"};
    m_mapping[9] = {VOL_DOWN, BTN_PIN_VOL_D, "VOL_DOWN"};
#endif

    for (const auto &map: m_mapping) {
        if (map.pin != -1) {
            gpio_set_function(map.pin, GPIO_FUNC_SIO);
            gpio_set_dir(map.pin, GPIO_IN);
            gpio_pull_up(map.pin);
            printf("PicoInput: setting up pin %i as %s (pull-up: %i)\r\n",
                   map.pin, map.name.c_str(), gpio_is_pulled_up(map.pin));
        }
    }

#if defined(BTN_PIN_SLEEP)
    gpio_set_function(BTN_PIN_SLEEP, GPIO_FUNC_SIO);
    gpio_set_dir(BTN_PIN_SLEEP, false);
    gpio_pull_up(BTN_PIN_SLEEP);
    printf("PicoInput: setting up pin %i as sleep button\r\n", BTN_PIN_SLEEP);
#endif
}

#if defined(PICO_DEBUG_UART) || defined(PICO_DEBUG_USB)
#include <pico/time.h>

// Keyboard on the debug console: a terminal sends characters, never key releases. A key counts as held
// until P2D_UART_KEY_HOLD_MS after its last character: the terminal's key repeat (a character every
// ~30-40 ms) then keeps it held, and a single tap is one short press (no "autofire").
// Keys: 1 = B1, 2 = B2, 4 = SELECT, 5 = START, arrows (ESC [ A/B/C/D) = d-pad, +/- = volume, q = QUIT.
// tools/pico_debug.py sends the real key state instead: RS (0x1e) + 4 letters 'a'-'p' (one per 4 bits,
// most significant first: letters, so a lost RS never turns the rest into the terminal keys above), a
// mask of the buttons held (bit order of s_buttons below, then QUIT), on every change and every 100 ms
// while held;
// it counts until P2D_UART_STATE_MS without a new one (the script stopped: all released).
#ifndef P2D_UART_KEY_HOLD_MS
#define P2D_UART_KEY_HOLD_MS 120
#endif
#ifndef P2D_UART_STATE_MS
#define P2D_UART_STATE_MS 300
#endif

uint16_t PicoInput::uartButtons() {
    static const uint16_t s_buttons[] = {B1, B2, SELECT, START, UP, DOWN, RIGHT, LEFT, VOL_UP, VOL_DOWN};
    static uint32_t s_until[10];         // per button: held until this time (ms)
    static int s_esc;                   // escape sequence state: 0, 1 (ESC), 2 (ESC [)
    static int s_state_n = -1;          // hex digits of a state message read so far (-1: none)
    static uint32_t s_state, s_state_mask, s_state_until;
    const uint32_t now = to_ms_since_boot(get_absolute_time());
    uint16_t quit = 0;

    int c;
    while ((c = getchar_timeout_us(0)) >= 0) {
        int b = -1;
        if (s_state_n >= 0) {           // a state message from pico_debug.py
            const int h = c >= 'a' && c <= 'p' ? c - 'a' : -1;
            if (h < 0) {
                s_state_n = -1;
                continue;
            }
            s_state = s_state << 4 | (uint32_t) h;
            if (++s_state_n == 4) {
                s_state_mask = s_state;
                s_state_until = now + P2D_UART_STATE_MS;
                s_state_n = -1;
            }
            continue;
        }
        if (c == 0x1e) {
            s_state_n = 0;
            s_state = 0;
            continue;
        }
        if (s_esc == 1) {
            s_esc = c == '[' ? 2 : 0;
            continue;
        }
        if (s_esc == 2) {
            s_esc = 0;
            if (c >= 'A' && c <= 'D') b = 4 + (c - 'A');    // up, down, right, left
        } else if (c == 27) {
            s_esc = 1;
        } else if (c == '1') b = 0;
        else if (c == '2') b = 1;
        else if (c == '4') b = 2;
        else if (c == '5') b = 3;
        else if (c == '+') b = 8;
        else if (c == '-') b = 9;
        else if (c == 'q') quit = QUIT;
        if (b >= 0) s_until[b] = now + P2D_UART_KEY_HOLD_MS;
    }

    uint16_t buttons = quit;
    for (int i = 0; i < 10; i++) {
        if ((int32_t) (s_until[i] - now) > 0) buttons |= s_buttons[i];
    }
    if ((int32_t) (s_state_until - now) > 0) {
        for (int i = 0; i < 10; i++) if (s_state_mask & (1u << i)) buttons |= s_buttons[i];
        if (s_state_mask & (1u << 10)) buttons |= QUIT;
    }
    return buttons;
}
#endif

void PicoInput::onUpdate() {
    // reset buttons state
    m_buttons = 0;

    // check for buttons (keyboard) press
    for (const auto &map: m_mapping) {
        if (map.pin != -1) m_buttons |= gpio_get(map.pin) ? 0 : map.button;
    }

#if defined(BTN_PIN_SLEEP)
    // check for sleep button
    if (!gpio_get(BTN_PIN_SLEEP)) {
        Sleep::sleep();
    }
#endif

#if defined(PICO_DEBUG_UART) || defined(PICO_DEBUG_USB)
    m_buttons |= uartButtons();
#endif

    // handle repeat delay
    Input::onUpdate();
}
