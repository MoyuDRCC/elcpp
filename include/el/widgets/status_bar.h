// StatusBar 底部状态栏组件（Git 分支 / 编码格式 / 行尾 LF·CRLF / 行列号 / 后台进度条 / 诊断计数）。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <vector>

namespace el::ui {

enum class StatusItemAlign : uint8_t { Left = 0, Right = 1 };

struct StatusItem {
    std::wstring key;
    std::wstring text;
    std::wstring iconName{};
    std::wstring tooltip{};
    StatusItemAlign align = StatusItemAlign::Left;
    Color fgColor{ 0u };
    Color bgColor{ 0u };
    bool progress = false;        // true 时绘制紧凑进度条（progressValue < 0 为不定态动画条）
    float progressValue = -1.f;   // 0.0..1.0
    bool disabled = false;
    std::function<void()> onClick;
};

struct StatusBarProps {
    const std::vector<StatusItem>* items = nullptr;
    float height = 24.f;
    bool showTopBorder = true;  // 设为 false 时隐藏顶部分隔线，避免与上游容器底边重叠出现双线
    std::function<void(const std::wstring& key)> onItemClick;
    std::function<void(Point screenDip)> onContextMenu;  // 状态栏右键定制菜单回调（窗口客户区逻辑坐标）
};

void StatusBar(const StatusBarProps& props, Modifier m = {});

}  // namespace el::ui
