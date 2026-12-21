//
// Created by cpasjuste on 31/05/23.
//

#ifndef P2D_INPUT_PICO_H
#define P2D_INPUT_PICO_H

namespace p2d {
    class PicoInput : public Input {
    public:
        PicoInput();

        void onUpdate() override;

    private:
        static uint16_t uartButtons();  // keys typed on the debug console (PICO_DEBUG_UART / USB)
    };
}

#endif //P2D_INPUT_PICO_H
