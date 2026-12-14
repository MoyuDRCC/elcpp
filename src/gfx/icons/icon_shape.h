// 图标几何共享件：被多类图标复用的取点与轮廓基形。圆角/圆弧的通用构造在 el/gfx/path.h。
#pragma once

#include "icon_layers.h"

namespace el::detail {

Point polar(float cx, float cy, float r, float deg);
void addRoundedPolygon(Path& path, const Point* pts, size_t n, float cornerTrim);

// 被多枚图标复用为底形的构造件：不注册到名字表，只在分类文件里作为基础叠加
void iconSearch(IconLayers& l);
void addShieldContour(Path& p);
void addFolderBase(IconLayers& l);
void addPageBase(IconLayers& l);

}  // namespace el::detail
