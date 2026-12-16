// 复合控件的键盘导航（对应 element-plus 的 roving-focus-group）：
// 组内只有一个 Tab 停靠点，方向键在项之间移动，Home / End 跳首尾，焦点经 requestFocus 落位。
// Menu / Tabs / Segmented / RadioGroup 共用本工具，不再各写一套索引运算。
#pragma once

#include "el/core/composer.h"
#include "el/core/input.h"

#include <algorithm>
#include <cstdint>

namespace el::ui {

// 方向键生效的轴：Horizontal 只吃左右，Vertical 只吃上下，Both 四向都吃
enum class FocusAxis : uint8_t { Horizontal, Vertical, Both };

// 轴上的按键步进：-1 / +1；键不在本轴上返回 0
inline int focusGroupStep(int vk, FocusAxis axis) {
    const bool horizontal = axis != FocusAxis::Vertical;
    const bool vertical = axis != FocusAxis::Horizontal;
    if (horizontal && vk == Key::kLeft) return -1;
    if (horizontal && vk == Key::kRight) return 1;
    if (vertical && vk == Key::kUp) return -1;
    if (vertical && vk == Key::kDown) return 1;
    return 0;
}

// 下一个索引：键不在本轴上返回 current 原值；到边界时 loop 环绕，否则停在边界
inline int focusGroupNext(int current, int count, int vk, FocusAxis axis, bool loop = true) {
    if (count <= 0) return -1;
    const int step = focusGroupStep(vk, axis);
    if (step == 0) return current;
    const int next = current + step;
    if (next < 0) return loop ? count - 1 : 0;
    if (next >= count) return loop ? 0 : count - 1;
    return next;
}

// 处理方向键与 Home / End：nodeAt(index) 给出该索引的节点（空引用表示该项不接焦点）。
// 返回 true 表示按键已被本组消费并置 e.handled，调用方应停止冒泡。
template <typename NodeAt>
bool focusGroupHandleKey(Event& e, int& active, int count, FocusAxis axis, NodeAt nodeAt, bool loop = true) {
    if (e.type != EventType::KeyDown || count <= 0) return false;
    const bool home = e.vk == Key::kHome;
    const bool end = e.vk == Key::kEnd;
    if (!home && !end && focusGroupStep(e.vk, axis) == 0) return false;

    const int moved = home ? 0 : (end ? count - 1 : focusGroupNext(active, count, e.vk, axis, loop));
    const int target = std::clamp(moved, 0, count - 1);
    // 轴上的键由本组接管：即使已在边界也消费，避免方向键漏到外层滚动容器或窗口
    e.stop();
    if (target == active) return true;
    active = target;
    if (const NodeRef ref = nodeAt(target); ref.valid()) requestFocus(ref, true);
    return true;
}

}  // namespace el::ui
