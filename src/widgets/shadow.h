// 物理柔化投影与圆角高光描边：委托后端 9-slice 高斯模糊贴图，彻底消除分层阶梯波纹，
// 并支持两档投影间按 hoverT 平滑插值（如 Card 悬停浮起）。
#pragma once

#include "el/gfx/canvas.h"

#include <algorithm>

namespace el::ui::detail {

struct ShadowStyle {
    float spread = 8.f;          // 高斯模糊半径参考值（DIP）
    float offsetY = 4.f;         // 垂直偏移（DIP）
    int steps = 7;               // 兼容保留字段
    float lightTotalAlpha = 0.085f;
    float darkTotalAlpha = 0.22f;
    float lightContactAlpha = 0.028f;
    float darkContactAlpha = 0.10f;
};

inline ShadowStyle lerpShadow(const ShadowStyle& a, const ShadowStyle& b, float t) {
    const float k = std::clamp(t, 0.f, 1.f);
    auto lerp = [k](float x, float y) { return x + (y - x) * k; };
    return ShadowStyle{
        .spread = lerp(a.spread, b.spread),
        .offsetY = lerp(a.offsetY, b.offsetY),
        .steps = b.steps,
        .lightTotalAlpha = lerp(a.lightTotalAlpha, b.lightTotalAlpha),
        .darkTotalAlpha = lerp(a.darkTotalAlpha, b.darkTotalAlpha),
        .lightContactAlpha = lerp(a.lightContactAlpha, b.lightContactAlpha),
        .darkContactAlpha = lerp(a.darkContactAlpha, b.darkContactAlpha),
    };
}

inline void drawSoftShadow(Canvas& c, const Rect& bounds, float radius, bool dark, const ShadowStyle& s,
                           float intensity = 1.f) {
    if (bounds.w <= 0.f || bounds.h <= 0.f || intensity <= 0.005f) return;
    const Color black(0xFF000000u);
    const float k = std::clamp(intensity, 0.f, 1.f);

    // 1. 广域漫反射高斯环境影：使用 9-slice 离屏高斯核渲染，柔和自然无波纹
    const float ambientA = (dark ? s.darkTotalAlpha : s.lightTotalAlpha) * k;
    const float blur = std::clamp(s.spread * 1.45f, 3.f, 34.f);
    if (ambientA > 0.003f) {
        c.drawShadow(bounds, radius, blur, 0.f, s.offsetY, black.withAlpha(ambientA));
    }

    // 2. 紧贴底边的短距接触影：让表面稳固落位不发飘
    const float contactA = (dark ? s.darkContactAlpha : s.lightContactAlpha) * k;
    if (contactA > 0.003f) {
        c.drawShadow(bounds, radius, std::max(1.5f, s.spread * 0.28f), 0.f,
                     std::min(1.5f, std::max(0.5f, s.offsetY * 0.25f)), black.withAlpha(contactA));
    }
}

// 扁平化克制投影：委托后端 9-slice 精确高斯模糊贴图，仅用于浮层、模态与可选悬停浮起；
// 扁平化体系下取消拟物玻璃高光描边，强调干脆的 1px 语义边框与清晰层级。
inline void drawTopHighlightRim(Canvas&, const Rect&, float, bool, float = 0.08f) {}

inline constexpr ShadowStyle kCardShadow{
    .spread = 4.f,
    .offsetY = 1.f,
    .steps = 6,
    .lightTotalAlpha = 0.032f,
    .darkTotalAlpha = 0.10f,
    .lightContactAlpha = 0.015f,
    .darkContactAlpha = 0.05f,
};

inline constexpr ShadowStyle kCardHoverShadow{
    .spread = 8.f,
    .offsetY = 3.f,
    .steps = 8,
    .lightTotalAlpha = 0.055f,
    .darkTotalAlpha = 0.16f,
    .lightContactAlpha = 0.020f,
    .darkContactAlpha = 0.07f,
};

inline constexpr ShadowStyle kFloatingShadow{
    .spread = 10.f,
    .offsetY = 4.f,
    .steps = 8,
    .lightTotalAlpha = 0.070f,
    .darkTotalAlpha = 0.22f,
    .lightContactAlpha = 0.025f,
    .darkContactAlpha = 0.08f,
};

inline constexpr ShadowStyle kTooltipShadow{
    .spread = 6.f,
    .offsetY = 2.f,
    .steps = 6,
    .lightTotalAlpha = 0.075f,
    .darkTotalAlpha = 0.20f,
    .lightContactAlpha = 0.025f,
    .darkContactAlpha = 0.07f,
};

inline constexpr ShadowStyle kModalShadow{
    .spread = 18.f,
    .offsetY = 8.f,
    .steps = 10,
    .lightTotalAlpha = 0.110f,
    .darkTotalAlpha = 0.32f,
    .lightContactAlpha = 0.030f,
    .darkContactAlpha = 0.10f,
};

}  // namespace el::ui::detail
