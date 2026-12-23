//
// Created by cpasjuste on 01/02/24.
//

#ifndef PICO2D_BATTERY_H
#define PICO2D_BATTERY_H

#include <cstdint>
#include <cmath>
#include "clock.h"

namespace p2d {
    class Battery {
    public:
        virtual ~Battery() = default;

        explicit Battery(const float vMin = 3.0f, const float vMax = 4.2f) {
            m_v_max = vMax;
            m_v_min = vMin;
            m_v_range = vMax - vMin;

        };

        // a sample every 500 ms, the level is their average over 5 s (the very first one is used as is,
        // so there is a level at once)
        void loop() {
            if (m_first) {
                m_first = false;
                setVoltage(getVoltageRaw());
            }

            if (m_sample_clock.getElapsedTime().asMilliseconds() >= 500) {
                m_sample_clock.restart();
                m_voltage_average += getVoltageRaw();
                m_get_voltage_count++;
            }

            if (m_clock.getElapsedTime().asMilliseconds() >= 5000 && m_get_voltage_count) {
                setVoltage(m_voltage_average / (float) m_get_voltage_count);
                m_get_voltage_count = 0;
                m_voltage_average = 0;
                m_clock.restart();
            }
        }

        [[nodiscard]] float getVoltage() const { return m_voltage; }

        [[nodiscard]] uint8_t getPercent() const { return m_percent; }

        // false: the voltage can't be read (no sense pin on this board)
        [[nodiscard]] bool isAvailable() const { return m_voltage > 1.0f; }

    private:
        void setVoltage(float v) {
            m_voltage = v;
            double v_now = std::fmin(m_voltage - m_v_min, m_v_range);
            m_percent = (uint8_t) std::fmax((v_now * 100 / m_v_range), 0);
        }

        bool m_first = true;
        float m_v_min = 0;
        float m_v_max = 0;
        float m_v_range = 0;
        float m_voltage = 0;
        float m_voltage_average = 0;
        uint32_t m_get_voltage_count = 0;
        uint32_t m_percent = 0;
        Clock m_clock{};
        Clock m_sample_clock{};

        [[nodiscard]] virtual float getVoltageRaw() const { return 0; }
    };
}

#endif //PICO2D_BATTERY_H
