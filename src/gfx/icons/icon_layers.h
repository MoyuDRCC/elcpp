// 多层图标几何与图标注册表：只构造 Path，不涉及任何后端类型，任何渲染后端都能复用。
// 支持五层描述：subtleFill（低透明衬底）、fill（实体）、cutout + cutoutStroke（布尔挖空）、stroke（描边）。
#pragma once

#include "el/gfx/path.h"

#include <cstddef>

namespace el::detail {

struct IconLayers {
    Path subtleFill;
    Path fill;
    Path cutout;
    Path cutoutStroke;
    Path stroke;
    float strokeWidth = 1.85f;
    float cutoutStrokeWidth = 2.1f;
};

struct IconDef {
    const wchar_t* name;
    void (*build)(IconLayers&);
};

// 一张分类表 = 一个 TU：新增图标只改对应分类文件，名字表与构造代码在同一处维护。
struct IconTable {
    const IconDef* defs;
    std::size_t count;
};

extern const IconTable kBasicIcons;
extern const IconTable kNavIcons;
extern const IconTable kStatusIcons;
extern const IconTable kLayoutIcons;
extern const IconTable kFileIcons;
extern const IconTable kActionIcons;
extern const IconTable kDevIcons;
extern const IconTable kMediaIcons;
extern const IconTable kAccountIcons;

// 按名字查找并构造几何；未注册返回 false（调用方决定如何降级）。
bool lookupIconLayers(const wchar_t* name, IconLayers* out);

}  // namespace el::detail
