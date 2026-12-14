// 字形双图集（Mask R8 / ClearType RGBA + Color Emoji RGBA），带代际驱逐防显存膨胀。
#pragma once

#include "vk_internal.h"

#include <cstdint>
#include <vector>

namespace el::vk {

enum class GlyphFormat : uint8_t {
    MaskR8 = 0,
    ClearTypeRgb = 1,
    ColorRgba = 2,
};

struct GlyphKey {
    uint64_t fontId = 0;
    uint32_t glyphId = 0;
    int32_t sizeQ = 0;   // 量化字号（* 16）
    uint8_t format = 0;  // GlyphFormat
    uint32_t rgba = 0;   // 仅使用前景色(paletteIndex == 0xFFFF)的彩色字形携带打包颜色，其余为 0

    bool operator==(const GlyphKey& o) const {
        return fontId == o.fontId && glyphId == o.glyphId && sizeQ == o.sizeQ && format == o.format && rgba == o.rgba;
    }
};

struct GlyphEntry {
    const VkTex2D* tex = nullptr;
    Rect uv{};          // [u0, v0, u1, v1]
    float offX = 0.f;   // 相对画笔基线的物理像素左偏
    float offY = 0.f;   // 相对画笔基线的物理像素上偏
    float widthPx = 0.f;
    float heightPx = 0.f;
    uint8_t format = 0;
    uint32_t lastUseFrame = 0;
};

class GlyphAtlasVk {
public:
    virtual ~GlyphAtlasVk() = default;
    virtual void beginFrame() = 0;
    virtual void trim(bool aggressive) = 0;
    virtual const GlyphEntry* find(const GlyphKey& key) = 0;
    // pixels: MaskR8 为 1B/px, ClearTypeRgb 为预乘/覆盖 BGRA32 (4B/px), ColorRgba 为预乘 BGRA32 (4B/px)
    virtual const GlyphEntry* insert(const GlyphKey& key, int w, int h, float offX, float offY, const void* pixels) = 0;
};

}  // namespace el::vk
