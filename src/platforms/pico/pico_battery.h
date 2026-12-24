//
// Created by cpasjuste on 01/02/24.
//

#ifndef PICO2D_PICO_BATTERY_H
#define PICO2D_PICO_BATTERY_H

namespace p2d {
    class PicoBattery : public Battery {
    public:
        PicoBattery();

    private:
        [[nodiscard]] float getVoltageRaw() const override;

        [[nodiscard]] bool readExternalPower(float raw) const override;

        bool m_adc = false;     // the pin is an ADC input
    };
}

#endif //PICO2D_PICO_BATTERY_H
