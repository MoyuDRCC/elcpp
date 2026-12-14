// ActionToolbar IDE 组合工具栏（图标按钮 / Toggle / SplitButton / 分隔线 / Spacer）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/dropdown.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

enum class ToolbarItemKind : uint8_t {
    Button = 0,
    Toggle,
    SplitButton,
    Separator,
    Spacer,
};

struct ToolbarItem {
    std::wstring key;
    ToolbarItemKind kind = ToolbarItemKind::Button;
    std::wstring label;
    std::wstring iconName;
    std::wstring tooltip;
    Color iconColor{ 0u };
    bool checked = false;
    bool disabled = false;
    bool showLabel = false;
    std::function<void()> onClick;
    std::vector<DropdownItem> dropdownItems;
    std::function<void(std::wstring)> onDropdownCommand;
};

struct ActionToolbarProps {
    const std::vector<ToolbarItem>* items = nullptr;
    float height = 34.f;
    float buttonSize = 26.f;
    std::function<void(const std::wstring& key)> onAction;
};

void ActionToolbar(const ActionToolbarProps& props, Modifier m = {});

}  // namespace el::ui
