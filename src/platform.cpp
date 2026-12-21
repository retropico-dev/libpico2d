//
// Created by cpasjuste on 29/12/23.
//

#include "platform.h"

using namespace p2d;

static Platform *s_platform = nullptr;

Platform::Platform(const Display::Settings &displaySettings) : Widget() {
    s_platform = this;
    Platform::setPosition(0, 0);
    Platform::setSize(displaySettings.displaySize.x, displaySettings.displaySize.y);
}

bool Platform::loop() {
    // input
    onInput(0);
    if (p_input->getButtons() & Input::Button::QUIT) {
        return false;
    }

    // update loop
    onUpdate(m_delta_clock.restart());

    // drawing
    onDraw({0, 0, getSize().x, getSize().y});

    return true;
}

void Platform::onUpdate(Time delta) {
    // battery
    if (p_battery) p_battery->loop();

    // runtime
    if (m_elapsed_clock.getElapsedTime().asSeconds() >= 60) {
        m_runtime_minutes++;
        m_elapsed_clock.restart();
    }

    // fps: frames over the real time elapsed (the check runs once per frame, a little past the second)
    const uint64_t fps_us = m_fps_clock.getElapsedTime().asMicroseconds();
    if (fps_us >= 1000000) {
        m_fps = (float) ((double) m_frames * 1e6 / (double) fps_us);
        m_drawn_fps = (float) ((double) m_drawn * 1e6 / (double) fps_us);
        m_frames = m_drawn = 0;
        m_fps_clock.restart();
        if (m_stats_print) {
            auto heapPercent = (uint16_t) (((float) Utility::getUsedHeap()
                                            / (float) Utility::getTotalHeap()) * 100);
            auto psramPercent = (uint16_t) (((float) Utility::getUsedPSRAMHeap()
                                             / (float) Utility::getTotalPSRAMHeap()) * 100);
            printf("fps: %.1f (drawn %.1f), heap: %i/%i (%i%%), psram: %i/%i (%i%%), battery: %i%% (%.02fv), runtime: %lu minutes\r\n",
                   (double) m_fps, (double) m_drawn_fps,
                   Utility::getUsedHeap(), Utility::getTotalHeap(), heapPercent,
                   Utility::getUsedPSRAMHeap(), Utility::getTotalPSRAMHeap(), psramPercent,
                   p_battery->getPercent(), p_battery->getVoltage(), m_runtime_minutes);
        }
    }

    Widget::onUpdate(delta);

    m_frames++;
}

bool Platform::onInput(const uint16_t &dummy) {
    // update buttons state
    p_input->onUpdate();

    auto buttons = p_input->getButtons();
    if (buttons && buttons != Input::Button::DELAY) {
        // call input callback on childs
        return Widget::onInput(buttons);
    }

    return false;
}

void Platform::onDraw(const Utility::Vec4i &bounds) {
    if (p_display) {
        // clear screen
        p_display->clear();

        // draw child's
        Widget::onDraw(bounds);

        // flip screen
        p_display->flip();
        m_drawn++;
    }
}

Platform *Platform::instance() {
    return s_platform;
}

Platform::~Platform() {
    printf("~Platform()\n");
    delete (p_display);
    delete (p_audio);
    delete (p_input);
    delete (p_battery);
    Io::exit();
}
