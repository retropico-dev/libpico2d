//
// Created by cpasjuste on 05/06/23.
//

#include <algorithm>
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
}

void Display::drawPixel(int16_t x, int16_t y, uint16_t color) {
    const auto pixels = directPixels();
    if (!pixels) return put(x, y, color);
    if (x < 0 || y < 0 || x >= m_renderSize.x || y >= m_renderSize.y || color == m_colorKey
        || x < m_clip.x || y < m_clip.y || x >= m_clip.x + m_clip.w || y >= m_clip.y + m_clip.h) return;
    pixels[y * m_renderSize.x + x] = color;
}

void Display::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    const auto pixels = directPixels();
    if (!pixels || w <= 0 || h <= 0) return Adafruit_GFX::fillRect(x, y, w, h, color);
    if (color == m_colorKey) return;
    const int x0 = std::max({(int) x, (int) m_clip.x, 0});
    const int y0 = std::max({(int) y, (int) m_clip.y, 0});
    const int x1 = std::min({x + w, m_clip.x + m_clip.w, (int) m_renderSize.x});
    const int y1 = std::min({y + h, m_clip.y + m_clip.h, (int) m_renderSize.y});
    if (x0 >= x1) return;
    const uint32_t color2 = (uint32_t) color << 16 | color;
    for (int row = y0; row < y1; row++) {
        auto p = pixels + row * m_renderSize.x + x0;
        int n = x1 - x0;
        if ((uintptr_t) p & 2) {
            *p++ = color;
            n--;
        }
        // two pixels at a time
        auto p2 = (uint32_t *) p;
        for (; n >= 8; n -= 8, p2 += 4) p2[0] = p2[1] = p2[2] = p2[3] = color2;
        for (; n >= 2; n -= 2) *p2++ = color2;
        if (n > 0) *(uint16_t *) p2 = color;
    }
}

void Display::drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
    if (directPixels() && w > 0) fillRect(x, y, w, 1, color);
    else Adafruit_GFX::drawFastHLine(x, y, w, color);
}

void Display::drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
    if (directPixels() && h > 0) fillRect(x, y, 1, h, color);
    else Adafruit_GFX::drawFastVLine(x, y, h, color);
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

Display::~Display() = default;
