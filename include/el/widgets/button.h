// 按钮（08 §4、17 §20）：四种视觉类型、三档尺寸、加载指示器与键盘触发；
// 虚线描边、链接形态与按钮组（相邻圆角合并）沿用同一套三态配色。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <functional>
#include <string_view>

namespace el::ui {

// Default：卡片底 + 边框；Primary/Success/Warning/Danger/Info：语义底色；Text：透明底
enum class ButtonType : uint8_t { Default, Primary, Danger, Text, Success, Warning, Info };

struct ButtonProps {
    std::wstring_view label;
    ButtonType type = ButtonType::Default;
    ControlSize size = ControlSize::Md;
    bool disabled = false;
    bool loading = false;
    bool block = false;          // 撑满父容器宽度
    TokenId icon = kInvalidToken;  // 字符串 token（图标名）
    std::function<void()> onClick;
    std::wstring_view iconName{};  // 可选直接指定内置图标名，非空时优先于 icon token
    bool plain = false;            // 朴素按钮：浅底描边，悬停反色实心
    bool round = false;            // 胶囊圆角
    bool circle = false;           // 正圆按钮（常配纯图标）
    bool iconRight = false;        // 图标后置
    bool dashed = false;           // 虚线描边（次级与朴素按钮）
    bool link = false;             // 链接形态：无底无边，悬停主色并加下划线
    std::wstring_view loadingText{};      // 加载态文案：非空时替换 label
    std::wstring_view loadingIconName{};  // 加载态图标名：非空时替代旋转指示器
    IconStyle iconStyle = IconStyle::Outline;
    bool iconAnimated = false;            // Duotone 图标在按钮悬停时联动播放动效
};

void Button(const ButtonProps& props, Modifier m = {});

// 按钮组：相邻按钮间距 0、只保留整组外沿圆角（接缝合并），可按方向竖排
struct ButtonGroupProps {
    Orientation direction = Orientation::Horizontal;
    Slot content;
};
void ButtonGroup(const ButtonGroupProps& props, Modifier m = {});

}  // namespace el::ui
