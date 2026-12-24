//
// Created by cpasjuste on 31/05/23.
//

#ifndef P2D_AUDIO_H
#define P2D_AUDIO_H

#include <cstdint>

namespace p2d {
    class Audio {
    public:
        explicit Audio() = default;

        virtual ~Audio() = default;

        // the output queues `buffers` buffers of `samples` frames (samples * buffers in all, whatever the size
        // of the writes). More: absorbs burstier writes, at the cost of latency when the writer runs ahead
        virtual void setup(uint16_t rate, uint16_t samples, uint8_t channels = 2, uint8_t buffers = 4) {
            (void) buffers;
            m_rate = rate;
            m_samples = samples;
            m_channels = channels;
        }

        virtual void play(const void *data, int samples) {};

        // like play, but never waits: takes what the output has room for now and returns how many frames
        // it took (the caller keeps the rest for later)
        virtual int playSome(const void *data, int samples) {
            play(data, samples);
            return samples;
        }

        // range: 0 - 100
        virtual uint8_t getVolume() { return m_volume; }

        // range: 0 - 100
        virtual void setVolume(uint8_t volume) {
            if (volume > m_volume_max) volume = m_volume_max;
            m_volume = volume;
        }

        // level of the source (1 = as it is): brings quiet sources to the level of the others at the same
        // volume. Loud peaks are then rounded off instead of clipped.
        virtual void setGain(float gain) {
            m_gain = static_cast<int32_t>((gain < 0 ? 0 : gain > 8 ? 8 : gain) * 4096);
        }

        // range: 0 - x
        virtual uint8_t getVolumeMax() { return m_volume_max; }

    protected:
        // volume and gain on 'count' values (always inline: used by code in RAM on the pico)
        __attribute__((always_inline)) inline void mix(int16_t *dst, const int16_t *src, uint32_t count) const {
            const int32_t gain = m_gain * m_volume / 100;   // in 1/4096, 8 at most: no overflow
            if (gain <= 4096) {
                for (uint32_t i = 0; i < count; i++) dst[i] = static_cast<int16_t>((src[i] * gain) >> 12);
                return;
            }
            for (uint32_t i = 0; i < count; i++) {
                int32_t v = (src[i] * gain) >> 12;
                if (static_cast<uint32_t>(v + LIMIT) > 2 * LIMIT) v = v < 0 ? -limit(-v) : limit(v);
                dst[i] = static_cast<int16_t>(v);
            }
        }

        // from 3/4 of the full scale on: half the slope, then a quarter, then flat
        static constexpr int32_t LIMIT = 24576;

        __attribute__((always_inline)) static inline int32_t limit(int32_t v) {
            v = v < 32768 ? LIMIT + ((v - LIMIT) >> 1) : 28672 + ((v - 32768) >> 2);
            return v > 32767 ? 32767 : v;
        }

        int32_t m_gain = 4096;
        uint16_t m_rate = 44100;
        uint16_t m_samples = 735;
        uint8_t m_channels = 2;
        uint8_t m_volume = 50;
        // 100: samples sent as they are. A max98357a at 6 dB (GAIN to 3v3) then gives 0.8 W at most in 8 ohms
        uint8_t m_volume_max = 100;
    };
}

#endif //P2D_AUDIO_H
