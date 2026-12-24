//
// Created by cpasjuste on 31/05/23.
//

#include <hardware/pio.h>
#include <hardware/dma.h>
#include "platform.h"
#include "pinout.h"

//#define audio_pio __CONCAT(pio, PICO_AUDIO_I2S_PIO)
#define audio_pio AUDIO_PIO
#define audio_sm AUDIO_SM

using namespace p2d;

#if AUDIO_PIN_DATA < 0 || AUDIO_PIN_CLOCK < 0 || AUDIO_PIN_RESET < 0
static uint32_t dummy_frame_start;
#endif

void PicoAudio::setup(uint16_t rate, uint16_t samples, uint8_t channels, uint8_t buffers) {
#if AUDIO_PIN_DATA < 0 || AUDIO_PIN_CLOCK < 0 || AUDIO_PIN_RESET < 0
    Audio::setup(rate, samples, channels);
    printf("PicoAudio::setup(DUMMY): rate: %i, samples: %i, channels: %i\r\n",
           m_rate, m_samples, m_channels);
#else
    // the i2s output (pio, dma, buffer pool) can only be set up once
    if (p_producer_pool) {
        if (rate != m_rate || samples != m_samples || channels != m_channels) {
            printf("PicoAudio::setup: already set up (rate: %i, samples: %i, channels: %i), ignoring\r\n",
                   m_rate, m_samples, m_channels);
        }
        return;
    }

    Audio::setup(rate, samples, channels);
    printf("PicoAudio::setup: rate: %i, samples: %i, channels: %i\r\n",
           m_rate, m_samples, m_channels);

    // referenced by the buffer pool and the i2s output: must outlive this call
    static audio_format_t audio_format;
    static audio_buffer_format producer_format;
    audio_format.sample_freq = m_rate;
    audio_format.format = AUDIO_BUFFER_FORMAT_PCM_S16;
    audio_format.channel_count = m_channels;
    producer_format.format = &audio_format;
    producer_format.sample_stride = static_cast<uint16_t>(m_channels * 2);

    // audio_i2s_setup claims
    //uint8_t pio_sm = pio_claim_unused_sm(audio_pio, true);
    uint8_t dma_channel = dma_claim_unused_channel(true);
    // audio_i2s_setup will use pio_sm_claim / dma_channel_claim so free them before
    dma_channel_unclaim(dma_channel);
    //pio_sm_unclaim(audio_pio, pio_sm);

    m_i2s_config = {
            .data_pin = AUDIO_PIN_DATA,
            .clock_pin_base = AUDIO_PIN_CLOCK,
            .dma_channel = dma_channel,
            .pio_sm = audio_sm
    };

    p_producer_pool = audio_new_producer_pool(&producer_format, buffers < 2 ? 2 : buffers, m_samples);
    const struct audio_format *output_format = audio_i2s_setup(&audio_format, &m_i2s_config);
    if (!output_format) {
        panic("PicoAudio::setup: audio_i2s_setup failed\n");
    }

    bool ret = audio_i2s_connect(p_producer_pool);
    if (!ret) {
        panic("PicoAudio::setup: audio_i2s_connect_extra failed\r\n");
    }

    audio_i2s_set_enabled(true);

    printf("\r\n");
#endif
}

void in_ram(PicoAudio::play)(const void *data, int samples) {
    write(data, samples, true);
}

int in_ram(PicoAudio::playSome)(const void *data, int samples) {
#if AUDIO_PIN_DATA < 0 || AUDIO_PIN_CLOCK < 0 || AUDIO_PIN_RESET < 0
    (void) data;
    return samples;         // no output: nothing to wait for (the caller paces itself)
#else
    return write(data, samples, false);
#endif
}

int in_ram(PicoAudio::write)(const void *data, int samples, bool block) {
    const int total = samples;
#if AUDIO_PIN_DATA < 0 || AUDIO_PIN_CLOCK < 0 || AUDIO_PIN_RESET < 0
    // sync on audio
    const uint32_t frame_time = time_us_32() - dummy_frame_start;
    // target frame time
    const auto target_frame_time = static_cast<uint32_t>((static_cast<uint64_t>(samples) * 1000000) / m_rate);
    // if we completed the frame too quickly, sleep for the remaining time
    if (frame_time < target_frame_time) {
        sleep_us(target_frame_time - frame_time);
    }
    //
    dummy_frame_start = time_us_32();
#else
    if (!p_producer_pool) return total;

    // the pool buffers hold m_samples frames, and are queued once full: a write goes on in the buffer the
    // last one left (no room lost, whatever the size of the writes)
    auto src = static_cast<const int16_t *>(data);
    while (samples > 0) {
        if (!p_buffer) {
            p_buffer = take_audio_buffer(p_producer_pool, block);
            if (!p_buffer) return total - samples;  // no room now (non-blocking)
            m_fill = 0;
        }
        const int count = samples < m_samples - m_fill ? samples : m_samples - m_fill;
        auto dst = reinterpret_cast<int16_t *>(p_buffer->buffer->bytes) + m_fill * m_channels;
        const uint32_t values = static_cast<uint32_t>(count) * m_channels;
        if (m_volume == 100 && m_gain == 4096) memcpy(dst, src, values * sizeof(int16_t));
        else mix(dst, src, values);
        m_fill += count;
        if (m_fill == m_samples) {
            p_buffer->sample_count = m_samples;
            give_audio_buffer(p_producer_pool, p_buffer);
            p_buffer = nullptr;
        }
        src += values;
        samples -= count;
    }
#endif
    return total;
}
