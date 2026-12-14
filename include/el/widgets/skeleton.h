// Skeleton / SkeletonItem：加载占位（element-plus 对照 §5.1 Skeleton）。
// Skeleton 按 rows / count 铺占位块，loading = false 时改渲染内容槽；animated 用帧时钟做渐变位移。
#pragma once

#include "el/core/composer.h"

#include <cstdint>

namespace el::ui {

enum class SkeletonVariant : uint8_t { Text, Rect, Circle, Avatar };

struct SkeletonProps {
    int rows = 3;                                // Text 变体的行数
    bool animated = false;                       // 渐变位移高亮
    bool loading = true;                         // false 时渲染内容槽
    int count = 1;                               // 整块模板重复次数
    SkeletonVariant variant = SkeletonVariant::Text;
};

void Skeleton(const SkeletonProps& props, Modifier m = {}, Slot content = {});

struct SkeletonItemProps {
    SkeletonVariant variant = SkeletonVariant::Text;
    float width = -1.f;    // <0 按变体默认：Text / Rect 撑满，Circle / Avatar 取固定边长
    float height = -1.f;   // <0 按变体默认
    bool animated = false;
};

void SkeletonItem(const SkeletonItemProps& props, Modifier m = {});

}  // namespace el::ui
