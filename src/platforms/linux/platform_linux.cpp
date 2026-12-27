//
// Created by cpasjuste on 30/05/23.
//

#include "platform.h"

using namespace p2d;

// PICO2D_BATTERY=volts: a battery to try the level display with
class LinuxBattery : public Battery {
    [[nodiscard]] float getVoltageRaw() const override {
        const char *v = getenv("PICO2D_BATTERY");
        return v ? (float) atof(v) : 0;
    }
};

LinuxPlatform::LinuxPlatform(const Display::Settings &settings) : Platform(settings) {
    Io::init();
    p_battery = new LinuxBattery();
    p_input = new LinuxInput();
    p_audio = new LinuxAudio();
    p_display = new LinuxDisplay(settings);
}

LinuxPlatform::~LinuxPlatform() {
    printf("~LinuxPlatform()\n");
    SDL_Quit();
}

void LinuxPlatform::sleep(const uint32_t ms) {
    usleep(ms * 1000);
}

void LinuxPlatform::setLowPower(const bool on) {
    static bool s_on = false;
    if (on != s_on) printf("LinuxPlatform: low power %s\n", on ? "on" : "off");
    s_on = on;
}
