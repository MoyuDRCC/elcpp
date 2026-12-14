// KaTeX SVG 路径解析与动态矢量生成：将 1000-unit viewBox 预缩放到 DIP 空间，
// 并将 400000 超长尾迹钳制到目标宽度附近，避免 Vulkan 过度曲线细分与超大 Stencil 覆盖盒。
#pragma once

#include "el/gfx/path.h"

#include <string>
#include <string_view>

namespace el::math {

// 解析 SVG path d 字符串并按线性变换 (x*sx + ox, y*sy + oy) 写入 el::Path；
// 若 clampMaxVb > clampMinVb，将水平 viewBox 坐标钳制到 [clampMinVb, clampMaxVb]，消除 400000 超长尾迹
void parseSvgPathD(std::string_view d, float sx, float sy, float ox, float oy,
                   Path& out, float clampMinVb = 0.f, float clampMaxVb = 0.f);

// 生成 \sqrt 路径字符串（对齐 KaTeX svgGeometry.ts 的 sqrtPath）
std::string buildSqrtSvgPath(std::string_view sizeName, float extraVinculumEm, float viewBoxHeight);

// 生成高定界符（tallDelim）SVG 路径字符串
std::string buildTallDelimSvgPath(std::string_view label, float midHeight);

// 生成 \phase 路径字符串
std::string buildPhaseSvgPath(float yViewBox);

struct StretchySvgInfo {
    const char* paths[3] = { nullptr, nullptr, nullptr };
    int pathCount = 0;
    float minWidthEm = 0.f;
    float viewBoxHeight = 0.f;
    int alignMode = 0;  // 0=xMin, 1=xMid, 2=xMax
};

bool lookupStretchySvgInfo(std::string_view label, StretchySvgInfo& out);

}  // namespace el::math
