// 文本布局的 PangoCairo 实现产物：仅 el_gfx_cairo 内部包含（canvas_cairo / text_shaper_pango）。
#pragma once

#include "el/gfx/text_shaper.h"

#include <pango/pangocairo.h>

#include <cstdint>
#include <string>
#include <vector>

namespace el::detail {

class TextLayoutPango final : public TextLayout {
public:
    TextLayoutPango(PangoLayout* layout, std::string utf8, std::vector<uint32_t> charToByte,
                    float width, float height, float baseline, float topOffset, int lineCount, int textLength)
        : layout_(layout),
          utf8_(std::move(utf8)),
          charToByte_(std::move(charToByte)),
          width_(width),
          height_(height),
          baseline_(baseline),
          topOffset_(topOffset),
          lineCount_(lineCount),
          textLength_(textLength) {}

    ~TextLayoutPango() override {
        if (layout_) g_object_unref(layout_);
    }

    TextLayoutPango(const TextLayoutPango&) = delete;
    TextLayoutPango& operator=(const TextLayoutPango&) = delete;

    PangoLayout* native() const { return layout_; }
    const std::string& utf8() const { return utf8_; }
    const std::vector<uint32_t>& charToByte() const { return charToByte_; }
    float topOffset() const { return topOffset_; }
    int textLength() const { return textLength_; }

    float width() const override { return width_; }
    float height() const override { return height_; }
    float baseline() const override { return baseline_; }
    int lineCount() const override { return lineCount_; }

private:
    PangoLayout* layout_ = nullptr;
    std::string utf8_;
    std::vector<uint32_t> charToByte_;  // size == textLength_ + 1
    float width_ = 0.f;
    float height_ = 0.f;
    float baseline_ = 0.f;
    float topOffset_ = 0.f;             // 固定行高下基线对齐的纵向微调（DIP）
    int lineCount_ = 0;
    int textLength_ = 0;
};

inline const TextLayoutPango& asLayoutPango(const TextLayout& layout) {
    return static_cast<const TextLayoutPango&>(layout);
}

}  // namespace el::detail
