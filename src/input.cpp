//
// Created by cpasjuste on 31/05/23.
//

#include "input.h"

using namespace p2d;

// A d-pad or a stick can't press opposite directions together, a keyboard can (debug console, desktop):
// games don't expect it (Ghost Pilots: UP + LEFT + RIGHT flies the ship out of the screen for good).
// The last one pressed wins, neither when both came at once.
uint16_t Input::filterOpposite(uint16_t buttons) {
    static constexpr uint16_t pairs[] = {Button::LEFT | Button::RIGHT, Button::UP | Button::DOWN};
    uint16_t filtered = buttons;
    for (const uint16_t pair: pairs) {
        if ((buttons & pair) != pair) continue;
        const uint16_t before = m_held & pair;
        const uint16_t keep = before == pair ? m_filtered & pair    // still both held: same choice
                                             : before ? pair & ~before : 0;
        filtered = (uint16_t) ((filtered & ~pair) | keep);
    }
    m_held = buttons;
    m_filtered = filtered;
    return filtered;
}

void Input::onUpdate() {
    m_buttons = filterOpposite(m_buttons);

    // save "raw" buttons state
    m_raw_buttons = m_buttons;

    // handle auto-repeat
    if (m_repeatClock.getElapsedTime().asMilliseconds() >= m_repeatDelayMs) {
        m_repeatClock.restart();
        m_buttons_prev = m_buttons;
    } else {
        uint16_t diff = m_buttons_prev ^ m_buttons;
        m_buttons_prev = m_buttons;
        if (diff > 0) {
            m_repeatClock.restart();
        } else {
            m_buttons = Button::DELAY;
        }
    }
}
