// Tour：新手引导（遮罩挖洞 + 锚定气泡）。
// 受控：current 与 open 都由调用方持有，组件只回调目标步骤与关闭请求。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <functional>
#include <string_view>
#include <vector>

namespace el::ui {

// 一个引导步骤：高亮目标 + 气泡文案 + 气泡方位
struct TourStep {
    NodeRef target{};                              // 高亮目标；为空时气泡相对窗口居中且不挖洞
    std::wstring_view title;
    std::wstring_view description;
    Placement placement = Placement::BelowCenter;  // 气泡相对目标的位置，越界自动翻转
};

struct TourProps {
    const std::vector<TourStep>* steps = nullptr;  // 步骤表（本帧有效）
    int current = 0;                               // 受控当前步骤下标
    bool open = false;                             // 受控开合
    std::function<void(int)> onChange;             // 请求切到某步，由调用方回写 current
    std::function<void()> onClose;                 // 关闭：关闭按钮 / Esc / 跳过
    std::function<void()> onFinish;                // 最后一步"完成"（为空时退化为 onClose）
    std::wstring_view nextText = L"下一步";
    std::wstring_view prevText = L"上一步";
    std::wstring_view finishText = L"完成";
    std::wstring_view skipText = L"跳过";           // 空串不显示跳过
    bool mask = true;                              // 画半透明遮罩并挖出目标区域
    bool showClose = true;                         // 标题行右侧关闭按钮
    bool closeOnEsc = true;
    float holePadding = 0.f;                       // 高亮区外扩，<= 0 取 space.xs
    TokenId closeIcon = Tk::kIconClose;
};

void Tour(const TourProps& props);

}  // namespace el::ui
