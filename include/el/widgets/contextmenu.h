// 右键菜单：包裹任意内容，在其上右键时于指针位置弹出菜单（等价 el-dropdown 的 trigger="contextmenu"）。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct ContextMenuItem {
    std::wstring key;
    std::wstring label;
    std::wstring iconName{};
    std::wstring shortcut{};          // 右侧快捷键提示（如 L"Ctrl+C"），仅展示
    bool disabled = false;
    bool divided = false;             // 上方画一条分隔线
    bool danger = false;
    // 级联子菜单：非空时该行右侧出现箭头，悬停或键盘 → / Enter 展开
    std::vector<ContextMenuItem> children;
    bool checkable = false;           // 是否参与勾选态布局并按 checked 绘制对勾
    bool checked = false;             // 勾选状态（checkable 为 true 时生效）
};

struct ContextMenuProps {
    const std::vector<ContextMenuItem>* items = nullptr;
    std::function<void(const std::wstring& key)> onCommand;
    std::function<void(bool visible)> onVisibleChange;  // 面板显隐变化时回调（供外层联动抑制悬停卡片）
    bool disabled = false;
    // 菜单打开前的拦截：返回 false 表示本次右键不弹菜单（例如只在某些行生效）
    std::function<bool()> beforeOpen;
    float maxHeight = 0.f;   // >0 且内容高超过它时，菜单面板内部纵向滚动
    float minWidth = 0.f;    // >0 时指定面板内容的最小宽度（不含外层 4px 内边距）
    // 自定义项内容：非空时整行由它绘制（悬停底与禁用态仍由组件负责）
    std::function<void(const ContextMenuItem&)> itemSlot;
};

// 包裹 child：右键（PointerDown button=1）在指针位置弹出；左键、Esc、点击外部关闭
void ContextMenu(const ContextMenuProps& props, Slot child, Modifier m = {});

}  // namespace el::ui
