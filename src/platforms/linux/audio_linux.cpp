//
// Created by cpasjuste on 31/05/23.
//

#include "platform.h"
#include "audio_linux.h"

using namespace p2d;

LinuxAudio::LinuxAudio() {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
}

void LinuxAudio::setup(uint16_t rate, uint16_t samples, uint8_t channels, uint8_t buffers) {
    // call base class
    Audio::setup(rate, samples, channels);

    // the pico output's length, less the buffer being filled
    m_max_queued = static_cast<Uint32>(samples) * (buffers > 2 ? buffers - 1 : 1) * m_channels * sizeof(int16_t);

    // first close device if already setup
    if (m_dev != 0u) {
        SDL_PauseAudioDevice(m_dev, 1);
        SDL_CloseAudioDevice(m_dev);
    }

    SDL_AudioSpec want, got;
    want.freq = rate;
    want.format = AUDIO_S16;
    want.channels = m_channels;
    want.samples = samples < 512 ? 512 : samples;
    want.callback = nullptr;
    want.userdata = nullptr;

    if ((m_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, 0)) == 0) {
        printf("LinuxAudio::setup:  could not open audio device: %s", SDL_GetError());
        exit(EXIT_FAILURE);
    }

    printf("LinuxAudio::setup: \n\tfreq: %i\n\tsamples: %i\n\tdriver: %s\n",
           got.freq, got.samples,
           SDL_GetAudioDeviceName(0, 0));

    SDL_PauseAudioDevice(m_dev, 0);
}

void LinuxAudio::play(const void *data, int samples) {
    if (!m_dev) return;
    const auto bytes = static_cast<Uint32>(samples * m_channels * sizeof(int16_t));
    // block while the output is full, like the pico i2s output: the emulation is then paced by the audio
    // clock instead of running at the display refresh rate
    while (SDL_GetQueuedAudioSize(m_dev) > m_max_queued) SDL_Delay(1);
    m_mix.resize(static_cast<size_t>(samples) * m_channels);
    mix(m_mix.data(), static_cast<const int16_t *>(data), static_cast<uint32_t>(m_mix.size()));
    SDL_QueueAudio(m_dev, m_mix.data(), bytes);
}

LinuxAudio::~LinuxAudio() {
    if (m_dev != 0) {
        SDL_PauseAudioDevice(m_dev, 1);
        SDL_CloseAudioDevice(m_dev);
    }

    if (SDL_WasInit(SDL_INIT_AUDIO)) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}
