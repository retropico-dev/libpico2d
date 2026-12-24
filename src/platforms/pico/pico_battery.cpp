//
// Created by cpasjuste on 01/02/24.
//

#include <hardware/adc.h>
#include <cstdio>
#include "battery.h"
#include "pico_battery.h"

using namespace p2d;

// the board's pinout (GPIO_PIN_VBAT), not the SDK board's PICO_VSYS_PIN: a custom board often borrows
// the board file of another one (e.g. pimoroni_pico_plus2_rp2350: GPIO43)
#include "pinout.h"
#define CONV_FACTOR (3.3f * 3.0f / (1 << 12))

PicoBattery::PicoBattery() {
    // the board measures VSYS, behind a diode: what it loses is added back (not on USB, the battery is not seen)
    m_drop = P2D_BATTERY_DROP_MV / 1000.f;
#if BAT_PIN_VBUS > -1
    gpio_init(BAT_PIN_VBUS);    // input, no pull: the board has a divider on it
    gpio_disable_pulls(BAT_PIN_VBUS);
#endif
    // ADC pins: GPIO26-29 (RP2040, RP2350A), GPIO40-47 (RP2350B)
    if (BAT_PIN_SENSE < (int) ADC_BASE_PIN || BAT_PIN_SENSE >= (int) (ADC_BASE_PIN + NUM_ADC_CHANNELS - 1)) {
        printf("PicoBattery: gpio %i is not an adc pin on this chip, no battery level\r\n", BAT_PIN_SENSE);
        return;
    }
    adc_init();
    adc_gpio_init(BAT_PIN_SENSE);
    adc_select_input(BAT_PIN_SENSE - ADC_BASE_PIN);
    m_adc = true;
}

bool PicoBattery::readExternalPower(float raw) const {
#if BAT_PIN_VBUS > -1
    return gpio_get(BAT_PIN_VBUS);
#else
    return Battery::readExternalPower(raw);
#endif
}

float PicoBattery::getVoltageRaw() const {
    return m_adc ? (float) adc_read() * CONV_FACTOR : 0;
}
