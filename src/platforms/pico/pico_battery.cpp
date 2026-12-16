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

static bool is_usb_powered() {
#if defined PICO_VBUS_PIN
    gpio_set_function(PICO_VBUS_PIN, GPIO_FUNC_SIO);
    return !gpio_get(PICO_VBUS_PIN);
#else
    return false;
#endif
}

PicoBattery::PicoBattery(float vMin, float vMax) : Battery(vMin, vMax) {
    // ADC pins: GPIO26-29 (RP2040, RP2350A), GPIO40-47 (RP2350B)
    if (BAT_PIN_SENSE < (int) ADC_BASE_PIN || BAT_PIN_SENSE >= (int) (ADC_BASE_PIN + NUM_ADC_CHANNELS - 1)) {
        printf("PicoBattery: gpio %i is not an adc pin on this chip, no battery level\r\n", BAT_PIN_SENSE);
        return;
    }
    adc_init();
    adc_gpio_init(BAT_PIN_SENSE);
    adc_select_input(BAT_PIN_SENSE - ADC_BASE_PIN);
    m_adc = true;
    // init internal pin 24 (powered via usb)
    //gpio_init(24);
    //gpio_set_dir(24, GPIO_IN);
}

float PicoBattery::getVoltageRaw() const {
    //printf("getVoltageRaw: usb == %i\r\n", is_usb_powered());
    return m_adc ? (float) adc_read() * CONV_FACTOR : 0;
}
