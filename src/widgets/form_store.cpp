// 表单数据层实现：规则求值、字段注册、异步代际与命令式入口。
#include "form_store.h"

#include "el/core/log.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <regex>
#include <utility>

namespace el::ui::detail {
namespace {

constexpr std::wstring_view kEmailPattern = LR"(^[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}$)";

float maxLengthOf(const OwnedFormRule& rule) {
    return rule.maxValue >= 0.f ? rule.maxValue : rule.minValue;
}

// 规则未给 message 时的内置文案，参数取规则自身的长度阈值（通过 Locale 注入支持国际化）
std::wstring messageOf(const OwnedFormRule& rule, const Locale& loc) {
    if (!rule.message.empty()) return rule.message;
    switch (rule.type) {
        case FormRuleType::Required: return loc.formRequired;
        case FormRuleType::MinLength:
            return localeFormat(loc.formMinLength, { std::to_wstring(static_cast<int>(rule.minValue)) });
        case FormRuleType::MaxLength:
            return localeFormat(loc.formMaxLength, { std::to_wstring(static_cast<int>(maxLengthOf(rule))) });
        case FormRuleType::Email: return loc.formEmail;
        default: return loc.formInvalid;
    }
}

// 正则匹配整串且忽略大小写
bool patternMatches(const std::wstring& pattern, std::wstring_view value) {
    if (pattern.empty()) return true;
    try {
        const std::wregex re{ pattern, std::wregex::icase };
        return std::regex_match(std::wstring(value), re);
    } catch (const std::regex_error&) {
        return false;
    }
}

// 规则判定：Custom 同时跑值校验与跨字段校验，两者都成立才算通过（空值也允许 Custom / modelValidate 参与条件校验）
bool checkRule(const OwnedFormRule& rule, std::wstring_view value, const FormModel& model) {
    switch (rule.type) {
        case FormRuleType::Required: return !value.empty();
        case FormRuleType::MinLength: return value.empty() || static_cast<float>(value.size()) >= rule.minValue;
        case FormRuleType::MaxLength: return value.empty() || static_cast<float>(value.size()) <= maxLengthOf(rule);
        case FormRuleType::Pattern: return value.empty() || patternMatches(rule.pattern, value);
        case FormRuleType::Email: return value.empty() || patternMatches(std::wstring(kEmailPattern), value);
        case FormRuleType::Custom: break;
    }
    if (rule.validate && !rule.validate(value)) return false;
    return !rule.modelValidate || rule.modelValidate(model);
}

bool hasAsyncRule(const std::vector<OwnedFormRule>& rules) {
    return std::any_of(rules.begin(), rules.end(),
                       [](const OwnedFormRule& rule) { return rule.asyncValidate != nullptr; });
}

// 异步链：按声明顺序串行，首条不通过即交付；done 只交付一次
void runAsync(const std::shared_ptr<const std::vector<OwnedFormRule>>& rules,
              const std::shared_ptr<const std::wstring>& value, std::size_t index,
              const std::function<void(std::wstring)>& done) {
    for (std::size_t i = index; i < rules->size(); ++i) {
        const auto& async = (*rules)[i].asyncValidate;
        if (!async) continue;
        async(*value, [rules, value, i, done](std::wstring message) {
            if (!message.empty()) {
                done(std::move(message));
                return;
            }
            runAsync(rules, value, i + 1, done);
        });
        return;
    }
    done(std::wstring{});
}

}  // namespace

std::wstring checkSyncRules(const std::vector<OwnedFormRule>& rules, bool required, std::wstring_view value,
                            const FormModel& model, const Locale& loc) {
    bool hasExplicitRequired = false;
    for (const OwnedFormRule& rule : rules) {
        if (rule.type == FormRuleType::Required) hasExplicitRequired = true;
        if (!checkRule(rule, value, model)) return messageOf(rule, loc);
    }
    if (required && !hasExplicitRequired && value.empty()) return loc.formRequired;
    return {};
}

bool hasAsyncRules(const std::vector<OwnedFormRule>& rules) { return hasAsyncRule(rules); }

void validateRules(const std::vector<OwnedFormRule>& rules, bool required, std::wstring_view value,
                   const FormModel& model, const Locale& loc, std::function<void(std::wstring)> done) {
    std::wstring message = checkSyncRules(rules, required, value, model, loc);
    // 可选空字段不触发远程 asyncValidate，避免提交未填选填项时无意义请求
    if (!message.empty() || value.empty() || !hasAsyncRule(rules)) {
        if (done) done(std::move(message));
        return;
    }
    auto once = std::make_shared<bool>(false);
    auto deliver = [once, done = std::move(done)](std::wstring text) {
        if (*once) return;
        *once = true;
        if (done) done(std::move(text));
    };
    runAsync(std::make_shared<const std::vector<OwnedFormRule>>(rules),
             std::make_shared<const std::wstring>(value), 0, deliver);
}

void FormStore::beginFrame(FormModel model, NodeRef scroll, bool scrollToError,
                           std::function<void(bool, std::wstring)> onResult,
                           std::function<void(std::wstring_view, bool, std::wstring)> onValidate) {
    fields_.clear();
    model_ = std::move(model);
    scroll_ = scroll;
    scrollToError_ = scrollToError;
    onResult_ = std::move(onResult);
    onValidate_ = std::move(onValidate);
}

void FormStore::addField(const std::shared_ptr<FormField>& field) {
    if (field) fields_.push_back(field);
}

std::shared_ptr<FormField> FormStore::find(std::wstring_view field) const {
    if (field.empty()) return nullptr;
    for (const std::weak_ptr<FormField>& weak : fields_) {
        const std::shared_ptr<FormField> item = weak.lock();
        if (item && item->field == field) return item;
    }
    return nullptr;
}

std::vector<std::shared_ptr<FormField>> FormStore::liveFields() const {
    std::vector<std::shared_ptr<FormField>> live;
    live.reserve(fields_.size());
    for (const std::weak_ptr<FormField>& weak : fields_) {
        const std::shared_ptr<FormField> item = weak.lock();
        if (item && item->run) live.push_back(item);
    }
    return live;
}

// 一轮校验：逐项自增代际号后求值，回执只在"项仍挂载且代际未变"时写回，按声明顺序挑出首个错误项
void FormStore::runSession(const std::vector<std::shared_ptr<FormField>>& fields,
                           std::function<void(bool, std::wstring, std::shared_ptr<FormField>)> report) {
    auto session = std::make_shared<ValidateSession>();
    session->report = std::move(report);
    if (fields.empty()) {
        if (session->report) session->report(true, std::wstring{}, nullptr);
        return;
    }
    session->pending = fields.size();
    session->errors.resize(fields.size());
    session->ordered.reserve(fields.size());
    for (const auto& f : fields) session->ordered.push_back(f);

    const std::weak_ptr<char> life = life_;
    const auto onValidate = onValidate_;

    for (std::size_t idx = 0; idx < fields.size(); ++idx) {
        const std::shared_ptr<FormField>& field = fields[idx];
        const std::weak_ptr<FormField> weak = field;
        const uint64_t seq = ++field->seq;
        if (field->setValidating) field->setValidating(true);
        field->run([weak, seq, idx, session, life, onValidate](std::wstring message) {
            const std::shared_ptr<FormField> item = weak.lock();
            const bool active = !life.expired() && item && item->seq == seq;
            if (active) {
                const bool itemOk = message.empty();
                const std::wstring fieldName = item->field;
                item->deliver(message);
                if (onValidate) onValidate(fieldName, itemOk, message);
                session->errors[idx] = std::move(message);
            } else {
                session->report = nullptr;
            }
            if (--session->pending == 0 && session->report) {
                bool ok = true;
                std::wstring firstError;
                std::shared_ptr<FormField> firstFailed;
                for (std::size_t i = 0; i < session->errors.size(); ++i) {
                    if (!session->errors[i].empty()) {
                        ok = false;
                        firstError = session->errors[i];
                        firstFailed = session->ordered[i].lock();
                        break;
                    }
                }
                session->report(ok, std::move(firstError), std::move(firstFailed));
            }
        });
    }
}

void FormStore::validateAll() {
    if (!alive()) return;
    const std::weak_ptr<char> life = life_;
    const std::function<void(bool, std::wstring)> onResult = onResult_;
    const bool scrollToErr = scrollToError_;
    const std::shared_ptr<const FormStore*> _unused{};
    (void)_unused;
    runSession(liveFields(), [this, life, onResult, scrollToErr](bool ok, std::wstring first,
                                                                 std::shared_ptr<FormField> firstFailed) {
        if (life.expired()) return;
        if (!ok && scrollToErr && firstFailed && firstFailed->anchor.valid()) {
            focusAndScrollField(firstFailed);
        }
        if (onResult) onResult(ok, std::move(first));
    });
}

void FormStore::validateField(std::wstring_view field, std::function<void(std::wstring)> done) {
    if (!alive()) return;
    const std::shared_ptr<FormField> item = find(field);
    if (!item) return;
    const std::weak_ptr<char> life = life_;
    runSession({ item }, [life, done = std::move(done)](bool, std::wstring first, std::shared_ptr<FormField>) {
        if (life.expired() || !done) return;
        done(std::move(first));
    });
}

void FormStore::validateHandle(const std::shared_ptr<FormField>& field) {
    if (!alive() || !field || !field->run) return;
    runSession({ field }, nullptr);
}

void FormStore::clearAll() {
    if (!alive()) return;
    for (const std::weak_ptr<FormField>& weak : fields_) {
        const std::shared_ptr<FormField> item = weak.lock();
        if (!item) continue;
        ++item->seq;  // 作废未完成的异步校验，防止清空后错误复活
        if (item->clear) item->clear();
    }
}

void FormStore::resetAll() {
    if (!alive()) return;
    for (const std::weak_ptr<FormField>& weak : fields_) {
        const std::shared_ptr<FormField> item = weak.lock();
        if (!item) continue;
        ++item->seq;
        if (!item->field.empty() && model_.write) {
            model_.set(item->field, item->initial);
        }
        if (item->reset) item->reset();
    }
}

void FormStore::clearField(std::wstring_view field) {
    if (!alive()) return;
    const std::shared_ptr<FormField> item = find(field);
    if (!item) return;
    ++item->seq;
    if (item->clear) item->clear();
}

void FormStore::resetField(std::wstring_view field) {
    if (!alive()) return;
    const std::shared_ptr<FormField> item = find(field);
    if (!item) return;
    ++item->seq;
    if (!item->field.empty() && model_.write) {
        model_.set(item->field, item->initial);
    }
    if (item->reset) item->reset();
}

void FormStore::scrollToAnchor(NodeRef anchor) const {
    if (!anchor.valid()) return;
    const float margin = Tok::number(Tk::kSpaceMd);
    if (scroll_.valid()) {
        Rect itemRect{}, viewRect{};
        if (!nodeRect(anchor, &itemRect) || !nodeRect(scroll_, &viewRect)) return;
        float target = nodeScrollOffset(scroll_);
        if (itemRect.y < viewRect.y + margin) target += itemRect.y - viewRect.y - margin;
        else if (itemRect.bottom() > viewRect.bottom() - margin) target += itemRect.bottom() - viewRect.bottom() + margin;
        else return;
        setScrollOffset(scroll_, target);
        return;
    }
    scrollNodeIntoView(anchor, margin);
}

void FormStore::focusAndScrollField(const std::shared_ptr<FormField>& field) const {
    if (!field || !field->anchor.valid()) return;
    scrollToAnchor(field->anchor);
    focusFirstIn(field->anchor, false);
}

void FormStore::scrollToField(std::wstring_view field) const {
    const std::shared_ptr<FormField> item = find(field);
    if (!item) return;
    focusAndScrollField(item);
}

bool FormStore::commitLabelWidth() {
    float maxWidth = 0.f;
    for (const std::weak_ptr<FormField>& weak : fields_) {
        const std::shared_ptr<FormField> item = weak.lock();
        if (item) maxWidth = std::max(maxWidth, item->labelWidth);
    }
    if (maxWidth == labelWidth_) return false;
    labelWidth_ = maxWidth;
    return true;
}

}  // namespace el::ui::detail
