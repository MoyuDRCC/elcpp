// 表单容器：Form / FormItem（08 §5.6、17 §20）。
// FormItem 布局 = Row(标签列固定宽, 控件列 grow)，错误文案挂在控件列下方或右侧。
// Form 通过 ui::Provide 下发 FormContext（命令式入口）与内部登记通道，
// FormItem 每帧把自身句柄登记进 FormStore：字段注册表、规则求值、异步代际与标签宽度都在那里。
#pragma once

#include "el/core/composer.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace el::ui {

// 规则类型：按声明顺序逐条判定，首条不通过即为该项错误
enum class FormRuleType : uint8_t { Required, MinLength, MaxLength, Pattern, Email, Custom };

// 校验时机：Change 在值变化时自动校验；Blur / Submit 由调用方经 FormContext 显式触发
enum class FormTrigger : uint8_t { Change, Blur, Submit };

// 表单级模型：按 field 路径读值，write 可为空（为空时 resetFields 只能清错误）。
// 两个回调里的 wstring_view 只在本次调用内有效，需要跨帧保存时自行复制
struct FormModel {
    std::function<std::wstring(std::wstring_view field)> read;
    std::function<void(std::wstring_view field, std::wstring value)> write;

    std::wstring get(std::wstring_view field) const { return read ? read(field) : std::wstring{}; }
    void set(std::wstring_view field, std::wstring value) const {
        if (write) write(field, std::move(value));
    }
};

// 单条规则：message 为空时用内置文案；MinLength / MaxLength 的长度阈值都放在 minValue；
// pattern 为 ECMAScript 正则且忽略大小写（匹配整串）；Custom 的 validate 返回 true 表示通过
struct FormRule {
    FormRuleType type = FormRuleType::Required;
    std::wstring_view message;
    float minValue = 0.f;
    std::wstring_view pattern;
    std::function<bool(std::wstring_view)> validate;
    // ---- 扩展 ----
    std::wstring_view field;  // 表单级规则的目标字段路径（必填，留空不会被任何项取用）；项级规则留空
    // 跨字段规则：拿到整表 model 的读取器，与 validate 同时成立才算通过
    std::function<bool(const FormModel& model)> modelValidate;
    // 异步校验：同步规则全部通过后调用，回调交回错误文案（空串表示通过）。
    // done 必须在 UI 线程调用（主线程事件、postDelayed、请求完成后回主线程均可）
    std::function<void(std::wstring_view value, std::function<void(std::wstring)> done)> asyncValidate;
    float maxValue = -1.f;    // >= 0 时用于 MaxLength 上限（未设时沿用 minValue 以兼容既有写法）
};

// 表单句柄：Form 首次挂载时交给调用方；Form 卸载后所有入口空转，不会悬垂
struct FormContext {
    bool disabled = false;              // 整表禁用标记，下游表单控件自动继承 FormItemStatus::disabled
    std::function<void()> validateAll;  // 校验全部项，结果经 FormProps::onValidateResult 回报
    std::function<void()> clearAll;     // 清空全部项的内部错误
    // ---- 命令式入口 ----
    // 单字段校验：done 收到该项错误文案（空串通过）；字段未登记（如条件渲染未挂载）时不回调
    std::function<void(std::wstring_view field, std::function<void(std::wstring)> done)> validateField;
    std::function<void()> resetFields;   // 回到首次挂载值并清错误；无 model.write 时只清错误
    std::function<void()> clearValidate; // 清空校验结果，与 clearAll 同义
    // 让字段进入 FormProps::scroll 的视口；未给滚动容器时自动向上查找最近滚动祖先
    std::function<void(std::wstring_view field)> scrollToField;
    // 单字段清错与单字段复位
    std::function<void(std::wstring_view field)> clearField;
    std::function<void(std::wstring_view field)> resetField;
};

// 表单项校验状态上下文：FormItem 通过 Provide 下发，内部控件自动继承禁用、错误红框、尺寸与失焦校验
struct FormItemStatus {
    bool invalid = false;
    bool disabled = false;
    bool hasSize = false;
    ControlSize size = ControlSize::Md;
    std::function<void()> onBlur;

    void notifyBlur() const {
        if (onBlur) onBlur();
    }
};

// 尺寸合并助手：未传或 Md 时继承 FormItemStatus / UiConfig::size
inline ControlSize effectiveFormSize(ControlSize propSize, const FormItemStatus& status) {
    return resolveControlSize(propSize, status.hasSize, status.size);
}

// 标签位置：Right / Left 为标签列在控件左侧（前者右对齐、后者左对齐），Top 为标签在控件上方
enum class FormLabelPosition : uint8_t { Right, Left, Top };

struct FormProps {
    float labelWidth = -1.f;         // <0 表示取 form.label.width；autoLabelWidth 打开时按标签实测宽度取最大值
    Align labelAlign = Align::End;   // 标签文本对齐；labelPosition 为 Left / Top 时固定左对齐
    std::function<void(FormContext)> onReady;                                       // 首次挂载回调一次
    std::function<void(bool ok, std::wstring firstErrorMessage)> onValidateResult;  // 校验结果
    FormLabelPosition labelPosition = FormLabelPosition::Right;
    bool inlineMode = false;         // 行内表单：项横向排列，标签宽度随内容
    bool disabled = false;           // 整表禁用标记，写进 FormContext 并经 FormItemStatus 透传下游控件
    std::wstring_view labelSuffix = L"：";  // 拼在标签文本后
    // ---- 扩展 ----
    FormModel model;                            // 表单级模型：按 field 读写，FormItem.field 非空时以它为准
    // 表单级规则：每条都要写 field，FormItem 按自己的 field 取用；项级规则仍然走 FormItemProps::rules
    const std::vector<FormRule>* rules = nullptr;
    NodeRef scroll = {};                        // scrollToField 的滚动容器（Scroll 的返回值）
    bool autoLabelWidth = false;                // 按各项标签测量宽度取最大值；显式 labelWidth 优先
    ControlSize size = ControlSize::Md;         // 表单级控件尺寸（透传 FormItemStatus::size）
    bool statusIcon = false;                    // 表单级状态图标开关
    bool showMessage = true;                    // 表单级错误文案显示开关
    bool inlineMessage = false;                 // 表单级行内错误显示开关
    bool hideRequiredAsterisk = false;          // 隐藏必填红色星号
    bool requireAsteriskRight = false;          // 星号画在标签右侧（默认左侧）
    bool scrollToError = true;                  // validateAll 校验失败时自动滚动并聚焦到首项错误
    std::function<void(std::wstring_view field, bool ok, std::wstring message)> onValidate;  // 单项校验结束回调
};
void Form(const FormProps& props, Modifier m = {}, Slot content = {});

struct FormItemProps {
    std::wstring_view label;
    std::wstring_view error;         // 外部受控错误，非空时优先于规则算出的错误
    const std::vector<FormRule>* rules = nullptr;
    bool required = false;           // 等同一条内置文案的 Required 规则，并显示必填星号
    std::wstring_view value;         // 参与规则校验的受控值（与内容控件同源）
    // ---- 扩展 ----
    // 字段路径：非空且 Form.model.read 可用时以模型值为准，value 只作无模型时的受控值
    std::wstring_view field;
    // 自动校验时机：Change 在值变化时校验；Blur 在控件失焦（FormItemStatus::notifyBlur）时校验；Submit 手动触发
    FormTrigger validateTrigger = FormTrigger::Submit;
    bool showMessage = true;         // false 时不占错误行（错误仍参与 statusIcon）
    bool inlineMessage = false;      // 错误文案放控件右侧，不另起一行
    bool statusIcon = false;         // 控件列右侧画状态图标：校验中转圈、失败危险色、通过成功色
    float labelWidth = -1.f;         // 本项标签列宽，<0 取 Form 的宽度
    ControlSize size = ControlSize::Md;  // 本项尺寸覆盖
    Slot labelSlot;                  // 自定义标签内容（非空时替代默认 label 文本，保留必填星号逻辑）
    Slot errorSlot;                  // 自定义错误提示内容
};
void FormItem(const FormItemProps& props, Slot content = {});

}  // namespace el::ui
