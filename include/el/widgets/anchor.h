// 页内锚点与目录导航：文档类页面滚动定位的最小组合。
#pragma once

#include "el/core/composer.h"

#include <cstddef>
#include <functional>
#include <string_view>

namespace el::ui {

// 当前章节标记的形态：短竖线（默认）、小圆点、不画
enum class AnchorMarker : uint8_t { Line, Dot, None };

// 目录项：anchors 与 items 一一对应，锚点可取任意容器块的节点引用（Row/Column/Box 都返回）
struct AnchorItem {
    std::wstring_view label;
};

struct AnchorNavProps {
    NodeRef scroll;                    // 目标滚动容器（Scroll 节点）
    const AnchorItem* items = nullptr;  // 目录项
    const NodeRef* anchors = nullptr;   // 与目录项一一对应的锚点（顺序一致）
    std::size_t count = 0;
    std::wstring_view title = L"本页目录";
    std::function<void(int)> onPick;    // 可选：点击后同步业务状态
    float offset = 0.f;                 // 跳转目标再减去的偏移（固定表头/工具栏高度）

    // ---- 形态 ----
    AnchorMarker marker = AnchorMarker::Line;   // 当前章节标记形态
    // 排布方向：Vertical 竖排（默认）；Horizontal 横排，此时不显示 title
    Orientation direction = Orientation::Vertical;
};

// 页内目录：按滚动位置高亮当前章节，点击把目标章节滚到视口顶部。
// 由调用方放在滚动容器之外，天然是"悬浮在右侧"的固定栏。
void AnchorNav(const AnchorNavProps& props, Modifier m = {});

}  // namespace el::ui
