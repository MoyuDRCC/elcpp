// Dropdown 下拉菜单：挂载在触发器上的命令浮层，支持图标、分隔线、危险项、二级子菜单与悬停/点击触发。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

struct DropdownItem {
    std::wstring key;
    std::wstring label;
    std::wstring iconName{};
    bool disabled = false;
    bool divided = false;   // 在此项上方绘制带上下留白的内缩分隔线
    bool danger = false;    // 危险操作红色高亮
    bool isHeader = false;  // 分组小标题：紧凑行高、不参与点击或键盘导航
    // 级联子菜单：非空时该行右侧出现箭头，悬停或键盘 → / Enter 展开
    std::vector<DropdownItem> children;
    std::wstring shortcutHint{}; // 右侧快捷键提示（如 L"Ctrl+K"），仅展示
    bool checkable = false;      // 是否参与勾选态布局并按 checked 绘制对勾
    bool checked = false;        // 勾选状态（checkable 为 true 时生效）
};

// Manual：完全受控（由外层 props.open 驱动，不拦截触发器的左键/右键/拖拽事件，适用于标签页右键菜单）
enum class DropdownTrigger : uint8_t { Click, Hover, Manual };

struct DropdownProps {
    const std::vector<DropdownItem>* items = nullptr;
    DropdownTrigger trigger = DropdownTrigger::Click;
    Placement placement = Placement::BelowStart;
    bool hideOnClick = true;
    bool disabled = false;
    std::function<void(std::wstring)> onCommand;
    float maxHeight = 0.f;   // >0 且内容高超过它时，菜单面板内部纵向滚动
    float minWidth = 0.f;    // >0 时指定面板内容的最小宽度（不含外层 4px 内边距）
    bool matchAnchorWidth = false;  // 为真时面板总宽至少与触发器锚点等宽
    float itemHeight = 0.f;  // >0 时覆盖默认项高；<=0 时普通 34px / dense 30px
    bool dense = false;      // 紧凑列表形态（30px 行高、22px 分组标题）

    // ---- 形态与开合 ----
    bool splitButton = false;   // 触发器右侧独立箭头：主区点击走 onClick，箭头才开合菜单
    std::function<void()> onClick;  // splitButton 时主区点击（触发器自身不要再挂点击回调）
    const bool* open = nullptr;     // 非空为受控开合（指针须在组件存活期内有效）
    std::function<void(bool)> onVisibleChange;  // 开合变化事件：受控时由调用方落地
    int showTimeout = -1;           // 悬停显示延时（毫秒），<0 取 150
    int hideTimeout = -1;           // 移出隐藏延时（毫秒），<0 取 200
    // 自定义项内容：非空时整行由它绘制（悬停底与禁用态仍由组件负责），项高由 itemHeight/dense 决定
    std::function<void(const DropdownItem&)> itemSlot;
};

void Dropdown(const DropdownProps& props, Slot trigger, Modifier m = {});

}  // namespace el::ui
