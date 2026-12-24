//
// Created by cpasjuste on 01/02/24.
//

#ifndef PICO2D_BATTERY_H
#define PICO2D_BATTERY_H

#include <cstdint>
#include "clock.h"

namespace p2d {
    class Battery {
    public:
        virtual ~Battery() = default;

        // a sample every 500 ms, the level is their average over 5 s (the very first one is used as is,
        // so there is a level at once, also when USB is plugged in or out)
        void loop() {
            if (m_first || m_sample_clock.getElapsedTime().asMilliseconds() >= 500) {
                m_sample_clock.restart();
                const float raw = getVoltageRaw();
                const bool external = readExternalPower(raw);
                if (m_first || external != m_external) {
                    m_first = false;
                    m_external = external;
                    m_get_voltage_count = 0;
                    m_voltage_average = 0;
                    m_clock.restart();
                    setVoltage(raw);
                } else {
                    m_voltage_average += raw;
                    m_get_voltage_count++;
                }
            }

            if (m_clock.getElapsedTime().asMilliseconds() >= 5000 && m_get_voltage_count) {
                setVoltage(m_voltage_average / (float) m_get_voltage_count);
                m_get_voltage_count = 0;
                m_voltage_average = 0;
                m_clock.restart();
            }
        }

        // of the battery; on USB, of the USB supply
        [[nodiscard]] float getVoltage() const { return m_voltage; }

        [[nodiscard]] uint8_t getPercent() const { return m_percent; }

        // powered by USB: the level of the battery itself is unknown (100% is reported)
        [[nodiscard]] bool isExternalPower() const { return m_external; }

        // charge of a LiPo cell at a voltage, under a light load (it falls slowly around 3.7 - 3.8 V,
        // then quickly)
        static uint8_t toPercent(float v) {
            static constexpr struct { float v; uint8_t pct; } curve[] = {
                    {3.27f, 0}, {3.50f, 3}, {3.61f, 7}, {3.69f, 15}, {3.73f, 25}, {3.77f, 35}, {3.80f, 45},
                    {3.84f, 55}, {3.88f, 63}, {3.95f, 73}, {4.02f, 82}, {4.10f, 92}, {4.17f, 100}};
            constexpr int n = sizeof(curve) / sizeof(curve[0]);
            if (v <= curve[0].v) return 0;
            for (int i = 1; i < n; i++) {
                if (v >= curve[i].v) continue;
                const float f = (v - curve[i - 1].v) / (curve[i].v - curve[i - 1].v);
                return (uint8_t) ((float) curve[i - 1].pct + f * (float) (curve[i].pct - curve[i - 1].pct) + 0.5f);
            }
            return 100;
        }

        // false: the voltage can't be read (no sense pin on this board)
        [[nodiscard]] bool isAvailable() const { return m_voltage > 1.0f; }

    protected:
        // without a pin that tells: more than a LiPo cell can have (4.2 V)
        [[nodiscard]] virtual bool readExternalPower(float raw) const { return raw + m_drop > 4.25f; }

        float m_drop = 0;       // lost between the battery and the measure (volts)

    private:
        void setVoltage(float raw) {
            m_voltage = m_external || raw < 1.0f ? raw : raw + m_drop;
            m_percent = m_external ? 100 : toPercent(m_voltage);
        }

        bool m_first = true;
        bool m_external = false;
        float m_voltage = 0;
        float m_voltage_average = 0;
        uint32_t m_get_voltage_count = 0;
        uint8_t m_percent = 0;
        Clock m_clock{};
        Clock m_sample_clock{};

        [[nodiscard]] virtual float getVoltageRaw() const { return 0; }
    };
}

#endif //PICO2D_BATTERY_H
