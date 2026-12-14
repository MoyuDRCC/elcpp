// 数字输入（element-plus InputNumber 对照）：文本编辑复用 Input，解析、双精度规范化与长按步进集中在这里。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

// 步进按钮位置：Right 上下两个箭头叠在输入框右侧；Both 减号在左、加号在右
enum class ControlsPosition : uint8_t { Right, Both };

struct InputNumberProps {
    float value = 0.f;
    float min = -kInfinity;          // kInfinity 表示该侧不限
    float max = kInfinity;
    float step = 1.f;
    bool stepStrictly = false;       // 取值必须是 step 的整数倍
    int precision = -1;              // <0 表示按 value 与 step 的最大小数位数推断
    bool controls = true;            // 是否显示步进按钮
    ControlsPosition controlsPosition = ControlsPosition::Right;
    bool disabled = false;
    bool readonly = false;
    ControlSize size = ControlSize::Md;
    std::wstring_view placeholder;
    std::function<std::wstring(float)> formatter;    // 值 → 文本，缺省按 precision 输出
    std::function<float(std::wstring_view)> parser;  // 文本 → 值，返回 NaN 表示解析失败
    float valueOnClear = 0.f;        // 文本被清空并提交时写入的值
    std::function<void(float)> onChange;
    // ---- 扩展 ----
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void(float)> onInput;              // 聚焦编辑时实时解析成功的合法数值回调
    Slot prefix;                                     // 自定义前缀（ControlsPosition::Right 时置于输入区前）
    Slot suffix;                                     // 自定义后缀（置于步进按钮之前）
    std::wstring_view decreaseIcon{};                // 自定义减小图标名
    std::wstring_view increaseIcon{};                // 自定义增大图标名
    bool invalid = false;
};

void InputNumber(const InputNumberProps& props, Modifier m = {});

}  // namespace el::ui
