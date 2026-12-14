// DesktopMenuBar 桌面应用顶栏下拉菜单组件（支持滑过无缝切换、快捷键右对齐、勾选态与多级子菜单）。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

struct MenuBarItem {
    std::wstring key;
    std::wstring label;
    std::wstring iconName{};
    std::wstring shortcutHint{};   // 右对齐快捷键文本（如 L"Ctrl+Shift+P"）
    wchar_t mnemonic = 0;          // Alt 助记字符（如 L'F'）
    bool checkable = false;
    bool checked = false;
    bool disabled = false;
    bool divided = false;          // 上方画一条分隔线
    std::vector<MenuBarItem> children;
    std::function<void()> onTrigger;
};

struct DesktopMenuBarProps {
    const std::vector<MenuBarItem>* items = nullptr;
    std::function<void(const std::wstring& key)> onCommand;
    float height = 30.f;
    float minPopupWidth = 220.f;
};

void DesktopMenuBar(const DesktopMenuBarProps& props, Modifier m = {});

}  // namespace el::ui
