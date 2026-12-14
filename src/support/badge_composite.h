// 托盘 RGBA 角标圆点合成内部辅助（Win32 与 Linux 共享，零平台头依赖）。
#pragma once

#include "el/base.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace el::detail {

inline void compositeRgbaBadgeDot(uint8_t* rgba, int w, int h, el::Color color) {
    if (!rgba || w <= 0 || h <= 0) return;
    const float r = std::max(2.5f, static_cast<float>(std::min(w, h)) * 0.22f);
    const float stroke = std::max(1.0f, static_cast<float>(std::min(w, h)) * 0.045f);
    const float outerR = r + stroke;
    const float cx = static_cast<float>(w) - r - stroke;
    const float cy = static_cast<float>(h) - r - stroke;

    const float lum = (0.299f * color.r() + 0.587f * color.g() + 0.114f * color.b()) / 255.f;
    const uint8_t rimR = lum > 0.55f ? 0x16u : 0xFFu;
    const uint8_t rimG = lum > 0.55f ? 0x18u : 0xFFu;
    const uint8_t rimB = lum > 0.55f ? 0x20u : 0xFFu;
    const float dotAlpha = static_cast<float>(color.a()) / 255.f;

    auto blendPx = [&](int x, int y, uint8_t sr, uint8_t sg, uint8_t sb, float sa) {
        if (sa <= 0.f) return;
        const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
        const float da = static_cast<float>(rgba[idx + 3]) / 255.f;
        const float outA = sa + da * (1.f - sa);
        if (outA <= 1e-5f) return;
        auto mixCh = [&](uint8_t s, uint8_t d) -> uint8_t {
            const float v = (static_cast<float>(s) * sa + static_cast<float>(d) * da * (1.f - sa)) / outA;
            return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
        };
        rgba[idx + 0] = mixCh(sr, rgba[idx + 0]);
        rgba[idx + 1] = mixCh(sg, rgba[idx + 1]);
        rgba[idx + 2] = mixCh(sb, rgba[idx + 2]);
        rgba[idx + 3] = static_cast<uint8_t>(std::clamp(std::lround(outA * 255.f), 0L, 255L));
    };

    const int y0 = std::max(0, static_cast<int>(std::floor(cy - outerR - 1.f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(cy + outerR + 1.f)));
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - outerR - 1.f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(cx + outerR + 1.f)));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float dy = (static_cast<float>(y) + 0.5f) - cy;
            const float d = std::sqrt(dx * dx + dy * dy);
            const float outerCov = std::clamp(outerR + 0.5f - d, 0.f, 1.f);
            if (outerCov <= 0.f) continue;
            const float innerCov = std::clamp(r + 0.5f - d, 0.f, 1.f);
            if (outerCov > innerCov) {
                blendPx(x, y, rimR, rimG, rimB, (outerCov - innerCov) * 0.92f);
            }
            if (innerCov > 0.f) {
                blendPx(x, y, static_cast<uint8_t>(color.r()), static_cast<uint8_t>(color.g()),
                        static_cast<uint8_t>(color.b()), innerCov * dotAlpha);
            }
        }
    }
}

}  // namespace el::detail
