// Modifier 的阶段脏判定：位掩码 + 字段逐项比较（01 §7）。
#include "el/core/modifier.h"

namespace el {

bool Modifier::sameLayout(const Modifier& o) const {
    const uint32_t a = set & kLayoutBits, b = o.set & kLayoutBits;
    if (a != b) return false;
    return mar == o.mar && pad == o.pad && width == o.width && height == o.height &&
           minWidth == o.minWidth && minHeight == o.minHeight && maxWidth == o.maxWidth &&
           maxHeight == o.maxHeight && grow == o.grow && shrink == o.shrink && gap == o.gap &&
           align == o.align && justify == o.justify && wrap == o.wrap;
}

bool Modifier::samePaint(const Modifier& o) const {
    const uint32_t a = set & kPaintBits, b = o.set & kPaintBits;
    if (a != b) return false;
    return bg == o.bg && borderColor == o.borderColor && corner == o.corner && borderWidth == o.borderWidth &&
           opacityValue == o.opacityValue && translateOffset.x == o.translateOffset.x &&
           translateOffset.y == o.translateOffset.y && scaleFactor == o.scaleFactor &&
           scaleFactorY == o.scaleFactorY && rotationDeg == o.rotationDeg &&
           originX == o.originX && originY == o.originY && clipToBounds == o.clipToBounds;
}

}  // namespace el
