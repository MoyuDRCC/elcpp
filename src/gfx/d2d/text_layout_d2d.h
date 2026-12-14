// 文本布局的 D2D 实现产物：度量之外还要把 IDWriteTextLayout 交给 Canvas 绘制。
// 仅 gfx_d2d 内部包含（canvas_d2d.cpp / text_shaper_d2d.cpp）。
#pragma once

#include "el/gfx/text_shaper.h"

#include <dwrite.h>
#include <wrl/client.h>

namespace el::detail {

// TextShaperD2D 创建并缓存的对象；Canvas 只读它，不拥有生命周期
class TextLayoutD2D final : public TextLayout {
public:
    TextLayoutD2D(IDWriteTextLayout* layout, const DWRITE_TEXT_METRICS& metrics, float baseline, int textLength)
        : layout_(layout), metrics_(metrics), baseline_(baseline), textLength_(textLength) {}

    IDWriteTextLayout* native() const { return layout_.Get(); }

    // 命中测试与选区要按原文长度钳制索引
    int textLength() const { return textLength_; }

    float width() const override { return metrics_.widthIncludingTrailingWhitespace; }
    float height() const override { return metrics_.height; }
    float baseline() const override { return baseline_; }
    int lineCount() const override { return static_cast<int>(metrics_.lineCount); }

private:
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout_;
    DWRITE_TEXT_METRICS metrics_{};
    float baseline_ = 0.f;
    int textLength_ = 0;
};

// TextLayout 由 TextShaperD2D 独占产出，后端内可直接下转型取 DWrite 对象
inline const TextLayoutD2D& asLayoutD2D(const TextLayout& layout) {
    return static_cast<const TextLayoutD2D&>(layout);
}

}  // namespace el::detail
