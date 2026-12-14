// 9-slice 圆角矩形高斯模糊阴影生成器（纯 CPU，D2D 与 Cairo 共用，输出小端序预乘 BGRA32）。
#pragma once

#include <cstdint>
#include <vector>

namespace el::detail {

struct ShadowPixels {
    std::vector<uint32_t> bgraPremul;  // 预乘 BGRA32：(a << 24) | (pr << 16) | (pg << 8) | pb
    int side = 0;                      // 位图边长（1px = 1 DIP）
    int corner = 0;                    // 9-slice 四角切分尺寸（pad + radius）
    int pad = 0;                       // 阴影向外扩散边距
};

// radius 与 blur 已做范围钳制与 0.5 DIP 量化；rgb 仅用低 24 位（不含 alpha）
ShadowPixels generateShadowPixels(float radius, float blur, uint32_t rgb);

}  // namespace el::detail
