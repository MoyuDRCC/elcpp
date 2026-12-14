// 勾选类控件（08 §5.2）：Checkbox / Radio / Switch，整行可点；组容器统一下发选中集合 / 组值 / 尺寸 / 形态 / 禁用态。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 勾选类形态：Box = 方框/圆点 + 标签；Button = 整块渲染成分段按钮（Element Plus 的 *-button）
enum class CheckboxStyle : uint8_t { Box, Button };
using RadioStyle = CheckboxStyle;

struct CheckboxProps {
    bool checked = false;
    bool indeterminate = false;
    bool disabled = false;
    std::wstring_view label;
    std::function<void(bool)> onChange;

    // ---- 扩展增强 ----
    std::wstring_view value{};  // 组内取值：非空时勾选状态由 CheckboxGroup 决定
    ControlSize size = ControlSize::Md;         // 尺寸档：方框与字号按档缩放
    bool border = false;                        // 带框：控件 + 标签包一层描边底（仅 Box 形态）
    CheckboxStyle style = CheckboxStyle::Box;   // Button：标签渲染成按钮
    TokenId fill = kInvalidToken;               // 按钮形态激活填充色（默认 color.primary）
    TokenId textColor = kInvalidToken;          // 按钮形态激活文字色（默认 text.onPrimary）
};

struct RadioProps {
    bool checked = false;
    bool disabled = false;
    std::wstring_view label;
    std::function<void()> onChange;

    // ---- 扩展增强 ----
    std::wstring_view value{};  // 组内取值：非空时选中状态由 RadioGroup 决定
    ControlSize size = ControlSize::Md;
    bool border = false;
    RadioStyle style = RadioStyle::Box;
    TokenId fill = kInvalidToken;               // 按钮形态激活填充色
    TokenId textColor = kInvalidToken;          // 按钮形态激活文字色
};

struct SwitchProps {
    bool checked = false;
    bool disabled = false;
    std::function<void(bool)> onChange;

    // ---- 扩展增强 ----
    std::wstring_view activeText{};                 // 打开态文案
    std::wstring_view inactiveText{};               // 关闭态文案
    bool inlinePrompt = false;                      // 文案画在轨道内，否则左右两侧分别排布文案并高亮当前侧
    bool loading = false;                           // 转圈并拒绝点击（隐藏滑块内动作图标避免重叠）
    std::function<bool(bool next)> beforeChange;    // 返回 false 拦截切换，异步由调用方处理
    ControlSize size = ControlSize::Md;             // 尺寸档：轨道与滑块按档缩放
    std::wstring_view activeIcon{};                 // 打开态滑块内图标名（如 L"check"）
    std::wstring_view inactiveIcon{};               // 关闭态滑块内图标名
    TokenId activeColor = kInvalidToken;            // 打开态轨道色 token，缺省 color.primary
    TokenId inactiveColor = kInvalidToken;          // 关闭态轨道色 token，缺省 border.base / 暗色 bg.active
    TokenId borderColor = kInvalidToken;            // 轨道描边色 token，缺省 border.base
    float width = 0.f;                              // >0 时覆盖默认轨道宽
    std::wstring_view ariaLabel{};                  // 无障碍名称（缺省由文案推导）
};

// 组选项：options 非空时组容器按数据生成子项，调用方不必手写每个子控件
struct ToggleOption {
    std::wstring value;
    std::wstring label;
    bool disabled = false;
};

// 复选框组：组内 Checkbox 用自己的 value 与集合匹配，点击增删集合
struct CheckboxGroupProps {
    std::vector<std::wstring> values;
    int min = 0;                                                    // 0 = 不限；达到上下限时自动对相应选项标禁用
    int max = 0;
    bool disabled = false;
    std::function<void(std::vector<std::wstring>)> onChange;

    // ---- 扩展增强 ----
    const std::vector<ToggleOption>* options = nullptr;  // 数据驱动：按 options 生成 Checkbox 子项
    ControlSize size = ControlSize::Md;                  // 下发给子项的尺寸档（手写子项与 options 均生效）
    CheckboxStyle style = CheckboxStyle::Box;
    bool border = false;
    Orientation direction = Orientation::Horizontal;
    TokenId fill = kInvalidToken;
    TokenId textColor = kInvalidToken;
};

// 单选框组：组内 Radio 用自己的 value 与组值比较，点击写入组值（内置 WAI-ARIA 方向键漫游焦点）
struct RadioGroupProps {
    std::wstring value;
    bool disabled = false;
    std::function<void(std::wstring)> onChange;

    // ---- 扩展增强 ----
    const std::vector<ToggleOption>* options = nullptr;
    ControlSize size = ControlSize::Md;
    RadioStyle style = RadioStyle::Box;
    bool border = false;
    Orientation direction = Orientation::Horizontal;
    TokenId fill = kInvalidToken;
    TokenId textColor = kInvalidToken;
};

using CheckboxGroupContext = CheckboxGroupProps;
using RadioGroupContext = RadioGroupProps;

void Checkbox(const CheckboxProps& props, Modifier m = {});
void Radio(const RadioProps& props, Modifier m = {});
void Switch(const SwitchProps& props, Modifier m = {});
void CheckboxGroup(const CheckboxGroupProps& props, Modifier m = {}, Slot content = {});
void RadioGroup(const RadioGroupProps& props, Modifier m = {}, Slot content = {});

}  // namespace el::ui
