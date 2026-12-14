// 表单数据层：字段注册表、规则求值（含异步与跨字段）、命令式入口与标签宽度统计。
// 这里不发射节点、不碰布局；form.cpp 只负责"标签列 + 控件列 + 错误行"的排布与视觉。
#pragma once

#include "el/core/locale.h"
#include "el/core/locale.h"
#include "el/widgets/form.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui::detail {

// 内部规则快照：把调用方的 wstring_view 拷进 std::wstring，异步回执或延后提交时绝不悬垂
struct OwnedFormRule {
    FormRuleType type = FormRuleType::Required;
    std::wstring message;
    float minValue = 0.f;
    float maxValue = -1.f;
    std::wstring pattern;
    std::function<bool(std::wstring_view)> validate;
    std::wstring field;
    std::function<bool(const FormModel& model)> modelValidate;
    std::function<void(std::wstring_view value, std::function<void(std::wstring)> done)> asyncValidate;
};

inline OwnedFormRule ownFormRule(const FormRule& r) {
    OwnedFormRule o;
    o.type = r.type;
    o.message = std::wstring(r.message);
    o.minValue = r.minValue;
    o.maxValue = r.maxValue;
    o.pattern = std::wstring(r.pattern);
    o.validate = r.validate;
    o.field = std::wstring(r.field);
    o.modelValidate = r.modelValidate;
    o.asyncValidate = r.asyncValidate;
    return o;
}

// 字段句柄：FormItem 每次重组刷新内容，FormStore 只持弱引用——项卸载后校验自然空转
struct FormField {
    std::wstring field;       // 字段路径；未声明时为空，只能被整表校验覆盖
    std::wstring initial;     // 首次挂载值，resetFields 回写用
    NodeRef anchor;           // 项容器节点，scrollToField 定位用
    float labelWidth = 0.f;   // 标签测量宽度，0 表示不参与自动宽度
    uint64_t seq = 0;         // 异步代际：只接受本轮校验的回执
    // 规则求值：规则已按本帧 props 组装进闭包，done 交回错误文案（空串通过）
    std::function<void(std::function<void(std::wstring)> done)> run;
    std::function<void(bool)> setValidating;    // 异步校验进行中状态切换
    std::function<void(std::wstring)> deliver;  // 把结果写回项自身状态
    std::function<void()> clear;                // 清该项错误与已校验标记
    std::function<void()> reset;                // 清错误并把"上一帧值"复位到首次挂载值
};

// 一轮校验的聚合：异步回执到齐才回报；按声明顺序取首条不通过项用于聚焦与滚动定位
struct ValidateSession {
    std::size_t pending = 0;
    std::vector<std::wstring> errors;
    std::vector<std::weak_ptr<FormField>> ordered;
    std::function<void(bool, std::wstring, std::shared_ptr<FormField>)> report;
};

struct FormStore {
    // ---- 帧生命周期 ----
    // 存活标记由 Form 的 UseMemo 槽位持有：Form 卸载后标记失效，命令式入口与异步回执随之空转
    void attach(const std::shared_ptr<char>& life) { life_ = life; }
    bool alive() const { return !life_.expired(); }
    void beginFrame(FormModel model, NodeRef scroll, bool scrollToError,
                    std::function<void(bool, std::wstring)> onResult,
                    std::function<void(std::wstring_view, bool, std::wstring)> onValidate);

    // ---- 字段注册：每帧重新登记，条件渲染的项不登记即视为卸载 ----
    void addField(const std::shared_ptr<FormField>& field);

    // ---- 校验与命令式入口 ----
    void validateAll();
    void validateField(std::wstring_view field, std::function<void(std::wstring)> done);
    void validateHandle(const std::shared_ptr<FormField>& field);  // 值变化 / 失焦触发的自动校验，只写回项自身
    void clearAll();
    void resetAll();
    void clearField(std::wstring_view field);
    void resetField(std::wstring_view field);
    void scrollToField(std::wstring_view field) const;

    // ---- 自动标签宽度：本帧量、帧末提交，变化时由 Form 补一帧重组 ----
    float labelWidth() const { return labelWidth_; }
    bool commitLabelWidth();
    bool hasOnValidate() const { return static_cast<bool>(onValidate_); }
    void notifyValidate(std::wstring_view field, bool ok, const std::wstring& error) const {
        if (alive() && onValidate_) {
            const auto cb = onValidate_;
            cb(field, ok, error);
        }
    }

private:
    std::shared_ptr<FormField> find(std::wstring_view field) const;
    std::vector<std::shared_ptr<FormField>> liveFields() const;
    void scrollToAnchor(NodeRef anchor) const;
    void focusAndScrollField(const std::shared_ptr<FormField>& field) const;
    void runSession(const std::vector<std::shared_ptr<FormField>>& fields,
                    std::function<void(bool, std::wstring, std::shared_ptr<FormField>)> report);

    std::vector<std::weak_ptr<FormField>> fields_;
    std::weak_ptr<char> life_;
    FormModel model_;
    NodeRef scroll_{};
    bool scrollToError_ = true;
    std::function<void(bool, std::wstring)> onResult_;
    std::function<void(std::wstring_view, bool, std::wstring)> onValidate_;
    float labelWidth_ = 0.f;
};

// 规则求值：同步规则先跑，随后按声明顺序串行跑异步规则，done 只交付一次。
// asyncValidate 的实现必须在 UI 线程调用它拿到的 done
std::wstring checkSyncRules(const std::vector<OwnedFormRule>& rules, bool required, std::wstring_view value,
                            const FormModel& model, const Locale& loc);
bool hasAsyncRules(const std::vector<OwnedFormRule>& rules);
void validateRules(const std::vector<OwnedFormRule>& rules, bool required, std::wstring_view value,
                   const FormModel& model, const Locale& loc, std::function<void(std::wstring)> done);

}  // namespace el::ui::detail
