// 9-slice 圆角矩形解析 SDF + 可分离 2D 高斯模糊 + 2x2 Bayer 微抖动。
#include "shadow_blur.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace el::detail {

static_assert(std::endian::native == std::endian::little, "elcpp shadow pixel packing assumes little-endian");

ShadowPixels generateShadowPixels(float radius, float blur, uint32_t rgb) {
    const float r = std::clamp(radius, 0.f, 48.f);
    const float b = std::clamp(blur, 1.f, 36.f);
    const float sigma = std::max(0.8f, b * 0.45f);
    const int kRad = std::max(1, static_cast<int>(std::ceil(sigma * 2.75f)));
    const int pad = kRad + 1;
    const int rInt = static_cast<int>(std::ceil(r));
    // 角落切片必须同时覆盖外扩模糊尾（pad）与内侧圆角/模糊衰减区（max(rInt, kRad)），
    // 否则小圆角源矩形窄于卷积核会导致阴影整体衰减发虚、直边与圆角密度失衡
    const int corner = pad + std::max(rInt, kRad);
    const int inner = 4;  // 中央可拉伸区（距四边 >= kRad，保证纯均匀内部密度）
    const int side = corner * 2 + inner;

    // 1. 圆角矩形解析覆盖率（亚像素抗锯齿 SDF）
    std::vector<float> bufA(static_cast<size_t>(side) * static_cast<size_t>(side), 0.f);
    const float halfBox = static_cast<float>(side - pad * 2) * 0.5f;
    const float center = static_cast<float>(side) * 0.5f;
    const float qHalf = std::max(0.f, halfBox - r);
    for (int y = 0; y < side; ++y) {
        const float dy = std::fabs((static_cast<float>(y) + 0.5f) - center) - qHalf;
        for (int x = 0; x < side; ++x) {
            const float dx = std::fabs((static_cast<float>(x) + 0.5f) - center) - qHalf;
            const float ox = std::max(dx, 0.f);
            const float oy = std::max(dy, 0.f);
            const float sdf = std::hypot(ox, oy) + std::min(std::max(dx, dy), 0.f) - r;
            bufA[static_cast<size_t>(y) * static_cast<size_t>(side) + static_cast<size_t>(x)] =
                std::clamp(0.5f - sdf, 0.f, 1.f);
        }
    }

    // 2. 1D 高斯核
    std::vector<float> kernel(static_cast<size_t>(kRad * 2 + 1), 0.f);
    float kSum = 0.f;
    const float inv2s2 = 1.f / (2.f * sigma * sigma);
    for (int i = -kRad; i <= kRad; ++i) {
        const float w = std::exp(-static_cast<float>(i * i) * inv2s2);
        kernel[static_cast<size_t>(i + kRad)] = w;
        kSum += w;
    }
    for (float& w : kernel) w /= kSum;

    // 3. 水平可分离卷积
    std::vector<float> bufB(bufA.size(), 0.f);
    for (int y = 0; y < side; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(side);
        for (int x = 0; x < side; ++x) {
            float acc = 0.f;
            for (int k = -kRad; k <= kRad; ++k) {
                const int sx = x + k;
                if (sx >= 0 && sx < side) {
                    acc += bufA[row + static_cast<size_t>(sx)] * kernel[static_cast<size_t>(k + kRad)];
                }
            }
            bufB[row + static_cast<size_t>(x)] = acc;
        }
    }

    // 4. 垂直卷积并打包为预乘 BGRA（附 2x2 Bayer 微抖动消除 8-bit 阶梯条纹）
    static constexpr float kBayer[2][2] = { { -0.25f, 0.25f }, { 0.375f, -0.125f } };
    const float cr = static_cast<float>((rgb >> 16) & 0xFFu);
    const float cg = static_cast<float>((rgb >> 8) & 0xFFu);
    const float cb = static_cast<float>(rgb & 0xFFu);
    ShadowPixels out;
    out.bgraPremul.resize(bufA.size(), 0u);
    out.side = side;
    out.corner = corner;
    out.pad = pad;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            float acc = 0.f;
            for (int k = -kRad; k <= kRad; ++k) {
                const int sy = y + k;
                if (sy >= 0 && sy < side) {
                    acc += bufB[static_cast<size_t>(sy) * static_cast<size_t>(side) + static_cast<size_t>(x)] *
                           kernel[static_cast<size_t>(k + kRad)];
                }
            }
            const float aFloat = std::clamp(acc * 255.f + kBayer[y & 1][x & 1], 0.f, 255.f);
            const uint32_t a = static_cast<uint32_t>(aFloat + 0.5f);
            const float af = static_cast<float>(a) / 255.f;
            const uint32_t pr = static_cast<uint32_t>(cr * af + 0.5f);
            const uint32_t pg = static_cast<uint32_t>(cg * af + 0.5f);
            const uint32_t pb = static_cast<uint32_t>(cb * af + 0.5f);
            out.bgraPremul[static_cast<size_t>(y) * static_cast<size_t>(side) + static_cast<size_t>(x)] =
                (a << 24) | (pr << 16) | (pg << 8) | pb;
        }
    }
    return out;
}

}  // namespace el::detail
