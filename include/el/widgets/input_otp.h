// InputOTP：验证码 / 一次性口令输入。每格独立绘制光标，输入自动跳格。
// 受控：value 与 onChange；活动格（光标所在格）是组件内部状态。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

enum class InputOtpType : uint8_t { Outlined, Filled, Underlined };

struct InputOtpProps {
    int length = 6;                        // 格数
    std::wstring value;                    // 受控值：按格顺序存放已输入字符
    std::function<void(std::wstring)> onChange;
    bool mask = false;                     // 掩码显示（圆点）
    bool disabled = false;
    ControlSize size = ControlSize::Md;    // 尺寸档：格高 24 / 32 / 40
    float cellWidth = 0.f;                 // >0 固定格宽；<=0 用格高（方形格）
    // ---- 扩展 ----
    bool readonly = false;
    bool invalid = false;
    std::function<bool(wchar_t)> validator;       // 字符合法性校验（空表示字母数字 std::iswalnum）
    InputOtpType type = InputOtpType::Outlined;   // 格子视觉风格：描边 / 填充 / 下划线
    std::wstring_view separator{};                // 格间固定分隔符（如 L"-"）
    std::function<std::wstring(int index)> separatorFn;  // 按间隔索引返回分隔符（空串表示该处不画）
    std::function<void(std::wstring)> onFinish;   // 填满 length 格时触发
    std::function<void()> onFocus;
    std::function<void()> onBlur;
};

void InputOtp(const InputOtpProps& props, Modifier m = {});

}  // namespace el::ui
