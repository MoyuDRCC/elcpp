// PowerPoint 预设几何路径 (prstGeom) 与自定义几何 (custGeom) 缩放生成器（纯数学，零 UI 依赖）。
#pragma once

#include "el/pptx/presentation.h"

#include <string_view>
#include <vector>

namespace el::pptx {

// 根据 OOXML prstGeom 名称与归一化调节值生成 [0, w] × [0, h] 坐标空间内的矢量路径
std::vector<CustomPathCmd> buildPresetGeometry(std::string_view prstGeom,
                                               const std::vector<float>& adjustValues,
                                               float w,
                                               float h);

// 将 a:custGeom 的原始坐标路径缩放到目标尺寸 [0, dstW] × [0, dstH]
std::vector<CustomPathCmd> transformCustomPath(const std::vector<CustomPathCmd>& cmds,
                                               float customCoordW,
                                               float customCoordH,
                                               float dstW,
                                               float dstH);

}  // namespace el::pptx
