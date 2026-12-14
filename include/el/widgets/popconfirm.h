// 气泡确认：Popover + Button 组合的二次确认（element-plus Popconfirm）。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/button.h"
#include "el/widgets/overlay.h"

#include <functional>
#include <string_view>

namespace el::ui {

struct PopconfirmProps {
    std::wstring_view title;
    std::wstring_view confirmText{};   // 为空时取 locale().confirm
    std::wstring_view cancelText{};    // 为空时取 locale().cancel
    ButtonType type = ButtonType::Primary;         // 确认按钮类型（danger 为真时改危险色）
    bool danger = false;
    Placement placement = Placement::AboveCenter;  // 默认压在触发器上方，越界自动翻转
    std::function<void()> onConfirm;
    std::function<void()> onCancel;
    bool disabled = false;             // 为真时不弹面板，触发器照常工作
    const bool* open = nullptr;        // 非空为受控：开合以它为准（指针须在组件存活期内有效）
    std::function<void(bool)> onOpenChange;  // 每次开合请求都回调，受控时由调用方落地
    // ---- 完善扩展 ----
    ButtonType cancelButtonType = ButtonType::Text;  // 取消按钮类型（默认轻量文本按钮，与 Element Plus 对齐）
    float width = -1.f;                // >0 固定面板宽度；<0 按标题与按钮自适应
    std::wstring_view iconName{};      // 非空时覆盖默认警告图标
    Color iconColor{ 0u };             // alpha > 0 时覆盖默认图标语义色
    bool hideIcon = false;             // 隐藏标题前置图标
    bool showArrow = true;
    TooltipEffect effect = TooltipEffect::Light;
    int hideAfter = -1;                // 关闭延时（毫秒）
    // 自定义操作区插槽：接收 confirm / cancel 两个收起回调，非空时替代默认按钮行
    std::function<void(std::function<void()> confirm, std::function<void()> cancel)> actions;
};

// 确认 / 取消都先回调再收起面板；面板宽度支持固定或自适应，按钮右对齐
void Popconfirm(const PopconfirmProps& props, Slot trigger);

}  // namespace el::ui
