// Collapse / CollapseItem：折叠面板（element-plus 对照 §5.1 Collapse）。
// 展开集合受控于 CollapseProps::values（非空即受控），展开高度与箭头旋转走 UseAnimatedFloat。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct CollapseProps {
    const std::vector<std::wstring>* values = nullptr;          // 受控展开集合，非空指针即受控
    bool accordion = false;                                     // 同时只展开一项
    const std::vector<std::wstring>* defaultValues = nullptr;   // 非受控时的初始展开项
    std::function<bool(std::wstring_view)> beforeCollapse;      // 返回 false 取消本次切换
    std::function<void(std::vector<std::wstring>)> onChange;
};

void Collapse(const CollapseProps& props, Modifier m = {}, Slot content = {});

struct CollapseItemProps {
    std::wstring_view value;
    std::wstring_view title;
    bool disabled = false;
    std::wstring_view iconName;   // 展开箭头图标，空则用 chevron-right
};

void CollapseItem(const CollapseItemProps& props, Modifier m = {}, Slot content = {});

}  // namespace el::ui
