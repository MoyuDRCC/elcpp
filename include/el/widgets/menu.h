// 菜单：数据驱动的侧边 / 顶栏导航（对应 element-plus 的 Menu / SubMenu / MenuItem / MenuGroup）。
// MenuItem 的 children 非空即子菜单（SubMenu）；group 为真时按分组标题渲染，其 children 为组内项（MenuGroup）。
#pragma once

#include "el/core/composer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct MenuItem {
    std::wstring key;                 // 唯一键：选中 / 展开 / 回调都用它
    std::wstring label;
    std::wstring iconName{};          // 非空时在标签前画内置矢量图标
    bool disabled = false;
    std::vector<MenuItem> children;   // 非空即有子菜单
    bool group = false;               // 分组标题：label 作标题，children 为组内项
};

enum class MenuMode : uint8_t { Horizontal, Vertical };

struct MenuProps {
    std::wstring activeKey;                      // 受控选中项；点击只回调 onSelect
    const std::vector<MenuItem>* items = nullptr;
    MenuMode mode = MenuMode::Vertical;
    bool collapse = false;                       // 竖向折叠：只显图标，悬停出名称
    bool uniqueOpened = false;                   // 同时只保留一个展开的子菜单
    const std::vector<std::wstring>* defaultOpeneds = nullptr;  // 首次挂载展开的子菜单
    std::function<void(std::wstring)> onSelect;
    std::function<void(std::wstring, bool)> onOpenChange;
    float width = -1.f;                          // 竖向展开宽度，<0 取 200
    float collapsedWidth = -1.f;                 // 竖向折叠宽度，<0 取 64
};

// 竖向根节点是可选中的导航列；横排一级横排，子菜单走 Popover，溢出横向滚动
void Menu(const MenuProps& props, Modifier m = {});

}  // namespace el::ui
