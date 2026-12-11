//
// Created by cpasjuste on 05/06/23.
//

#include "platform.h"

using namespace p2d;

Display::Display(const Utility::Vec2i &displaySize, const Utility::Vec2i &renderSize,
                 const Utility::Vec4i &renderBounds, const Buffering &buffering,
                 const Format &format, float spiSpeedMhz)
        : Adafruit_GFX(renderBounds.w, renderBounds.h) {
    m_clip = renderBounds;
    m_displaySize = displaySize;
    m_renderSize = renderSize;
    m_renderBounds = renderBounds;
    m_buffering = buffering;
    m_format = format;
    m_pitch = m_renderSize.x * m_bpp;
    m_bpp = 2;

    // pixel line buffer for drawSurface
    m_line_buffer = (uint16_t *) malloc(m_pitch);
    memset(m_line_buffer, 0, m_pitch);
}

void in_ram(Display::put)(const uint16_t *buffer, uint32_t count) {
    for (uint_fast16_t i = 0; i < count; i++) {
        put(buffer[i]);
    }
}

void in_ram(Display::drawSurface)(Surface *surface, const Utility::Vec4i &bounds) {
    if (!surface || !surface->getPixels()) return;

    const auto pixels = surface->getPixels();
    const auto pitch = surface->getPitch();
    const auto srcSize = surface->getSize();

    if (srcSize == Utility::Vec2i{bounds.w, bounds.h}) { // no scaling
        const bool isBitmap = surface->isBitmap();
        // clip horizontally to the render area
        const int16_t x0 = bounds.x < 0 ? (int16_t) -bounds.x : (int16_t) 0;
        const int16_t width = (int16_t) (std::min(srcSize.x, (int16_t) (m_renderSize.x - bounds.x)) - x0);
        if (width <= 0) return;
        for (int16_t y = 0; y < bounds.h; y++) {
            // skip lines out of screen
            if (bounds.y + y < 0 || bounds.y + y >= m_renderSize.y) continue;
            setCursor((int16_t) (bounds.x + x0), (int16_t) (bounds.y + y));
            // bitmaps are stored bottom-up
            const int16_t row = isBitmap ? (int16_t) (srcSize.y - y - 1) : y;
            const auto line = (uint16_t *) (pixels + row * pitch) + x0;
            if (surface->isAlphaEnabled())
                put(line, width);
            else
                putFast(line, width);
        }
    } else {
        // nearest-neighbor scaling
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const auto bpp = surface->getBpp();
        const int xRatio = (srcSize.x << 16) / bounds.w + 1;
        const int yRatio = (srcSize.y << 16) / bounds.h + 1;
        for (int i = 0; i < bounds.h; i++) {
            if (bounds.y + i < 0 || bounds.y + i >= m_renderSize.y) continue;
            const int y = (i * yRatio) >> 16;
            const auto line = pixels + (surface->isBitmap() ? srcSize.y - y - 1 : y) * pitch;
            setCursor(bounds.x, (int16_t) (bounds.y + i));
            for (int j = 0; j < bounds.w; j++) {
                const int x = (j * xRatio) >> 16;
                put(*(uint16_t *) (line + x * bpp));
            }
        }
    }
}

void in_ram(Display::clear)() {
    setCursor(0, 0);
    for (int y = 0; y < m_displaySize.y; y++) {
        for (int x = 0; x < m_displaySize.x; x++) {
            put(m_clearColor);
        }
    }
}

Display::~Display() {
    free(m_line_buffer);
}
