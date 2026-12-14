// Watermark：内容水印。文本按网格旋转平铺，可画在内容之上（不吞指针）或作为背景层。
#pragma once

#include "el/core/composer.h"

#include <string_view>

namespace el::ui {

// Overlay：画在内容之后（压在上面，不参与命中）；Background：画在内容之前
enum class WatermarkLayer : uint8_t { Overlay, Background };

struct WatermarkProps {
    std::wstring_view text = L"内部资料";
    Color color{};           // alpha 为 0 时取 color.text.placeholder
    float fontSize = 0.f;    // <= 0 取 font.size.sm
    float rotate = -22.f;    // 旋转角度（度），负值逆时针
    float opacity = 0.12f;   // 0..1，只调整 color 的透明度；<= 0 保持 token 原有透明度
    float gapX = 0.f;        // 平铺水平间距，<= 0 取 space.xl
    float gapY = 0.f;        // 平铺垂直间距，<= 0 取 space.xl
    bool repeat = true;      // false：只在内容中心画一个
    WatermarkLayer layer = WatermarkLayer::Overlay;
};

// content 为空时按 Modifier 给出的尺寸占位（纯水印块）
void Watermark(const WatermarkProps& props, Slot content = {}, Modifier m = {});

}  // namespace el::ui
