// PdfViewer 底部悬浮缩放胶囊（- | XX% ▾ | +）与档位步进工具。
#pragma once

#include "el/core/animation.h"
#include "el/core/composer.h"

#include <functional>

namespace el::ui::detail {

constexpr float kPdfMinZoom = 0.25f;
constexpr float kPdfMaxZoom = 4.0f;
constexpr float kPdfZoomStep = 0.25f;

// 对齐文档缩放 25% 档位步进（dir < 0 缩小，dir > 0 放大）
float steppedPdfZoom(float zoom, int dir);

struct PdfZoomPillProps {
    float zoom = 1.f;
    bool fitWidthMode = true;
    bool englishLabels = false;
    bool dark = false;
    bool* menuOpen = nullptr;
    PresenceState presence{};
    std::function<void(bool hovered)> onHoverChange;
    std::function<void(bool open)> onMenuOpenChange;
    std::function<void()> onFitWidth;
    std::function<void(float nextZoom)> onFixedZoom;
};

// 在 PdfViewer 底部居中的非拦截叠加层内绘制悬浮缩放胶囊
void emitPdfFloatingZoomPill(const PdfZoomPillProps& p);

}  // namespace el::ui::detail
