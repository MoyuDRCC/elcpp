// 表单实现：Form 下发标签配置与命令式句柄，FormItem 负责"标签列 + 控件列 + 错误行"；
// 字段注册、规则求值与异步代际都在 form_store，这里只管排布与视觉。
#include "el/widgets/form.h"

#include "form_store.h"
#include "el/core/locale.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

constexpr float kLabelStarGap = 2.f;
constexpr float kErrorSlotHeight = 18.f;
constexpr float kFormVerticalGap = 4.f;
constexpr float kItemInnerGap = 2.f;

float labelTopPadForSize(ControlSize size) {
    switch (size) {
        case ControlSize::Sm: return 1.f;
        case ControlSize::Lg: return 9.f;
        default: return 5.f;
    }
}

// 表单作用域：Form 用栈顶下发标签配置、模型、尺寸、状态开关与表单级规则
struct FormScope {
    float labelWidth = 0.f;
    Align labelAlign = Align::End;
    FormLabelPosition labelPosition = FormLabelPosition::Right;
    bool inlineMode = false;
    bool disabled = false;
    bool autoLabelWidth = false;
    std::wstring_view labelSuffix = L"：";
    FormModel model;
    const std::vector<FormRule>* rules = nullptr;
    ControlSize size = ControlSize::Md;
    bool hasSize = false;
    bool statusIcon = false;
    bool showMessage = true;
    bool inlineMessage = false;
    bool hideRequiredAsterisk = false;
    bool requireAsteriskRight = false;
};
thread_local std::vector<FormScope> gFormStack;

struct FormGuard {
    explicit FormGuard(const FormScope& scope) { gFormStack.push_back(scope); }
    ~FormGuard() { gFormStack.pop_back(); }
};

FormScope currentForm() {
    if (!gFormStack.empty()) return gFormStack.back();
    FormScope fallback;
    fallback.labelWidth = Tok::number(Tk::kFormLabelWidth);
    return fallback;
}

struct FormRegistration {
    std::shared_ptr<detail::FormStore> store;
};

// 项状态：错误文案、首次挂载值、上一帧值、是否已校验及异步校验中标记
struct ItemState {
    std::wstring error;
    std::wstring initial;
    std::wstring lastValue;
    bool initialized = false;
    bool validated = false;
    bool validating = false;
};

struct ErrorVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;
};

Size measureError(const void* raw, const Constraints& c) {
    const auto& visual = *static_cast<const ErrorVisual*>(raw);
    return measureText(visual.text, visual.font, c.maxW, false);
}

void drawError(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const ErrorVisual*>(raw);
    paintText(canvas, visual.text, visual.font, visual.content, visual.color, Align::Start, false, true);
}

EmitSpec errorSpec(std::wstring_view text) {
    auto visual = std::make_shared<ErrorVisual>();
    visual->text = std::wstring(text);
    visual->font = Tok::font(Tk::kFontBase);
    visual->font.size = Tok::number(Tk::kFormErrorFontSize);
    visual->font.lineHeight = 0.f;
    visual->color = Tok::color(Tk::kColorDanger);

    EmitSpec spec;
    spec.kind = ComponentKind::Form;
    spec.visual = visual;
    spec.measure = measureError;
    spec.draw = drawError;
    spec.hitTestable = false;
    return spec;
}

std::wstring labelText(const FormScope& form, std::wstring_view label) {
    if (label.empty()) return {};
    return std::wstring(label) + std::wstring(form.labelSuffix);
}

Justify justifyOf(Align align) {
    switch (align) {
        case Align::End: return Justify::End;
        case Align::Center: return Justify::Center;
        default: return Justify::Start;
    }
}

void emitLabel(const FormScope& form, const std::wstring& label, const Slot& labelSlot, bool required,
               Align align, float width, ControlSize size) {
    const bool fixedColumn = !form.inlineMode && form.labelPosition != FormLabelPosition::Top;
    Modifier cell;
    if (fixedColumn) cell.fixedWidth(width).padding(Edges{ 0.f, labelTopPadForSize(size), 0.f, 0.f });
    cell.gapSize(kLabelStarGap).justifyContent(justifyOf(align)).alignItems(Align::Center);

    const bool showStar = required && !form.hideRequiredAsterisk;
    const TokenId labelColor = form.disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary;
    Row(cell, [&] {
        if (showStar && !form.requireAsteriskRight) {
            Text(TextProps{ L"*", Tk::kFontBase, Tk::kColorDanger, 1, false, false, Align::Start }, Modifier{});
        }
        if (labelSlot) {
            labelSlot();
        } else if (!label.empty()) {
            Text(TextProps{ label, Tk::kFontBase, labelColor, 1, true, true, Align::Start }, Modifier{});
        }
        if (showStar && form.requireAsteriskRight) {
            Text(TextProps{ L"*", Tk::kFontBase, Tk::kColorDanger, 1, false, false, Align::Start }, Modifier{});
        }
    });
}

// 异步校验旋转图标
struct ValidatingSpinnerVisual : VisualBase {
    float size = 14.f;
    Color color;
};

Size measureSpinner(const void* raw, const Constraints&) {
    const float s = static_cast<const ValidatingSpinnerVisual*>(raw)->size;
    return { s, s };
}

void drawSpinner(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const ValidatingSpinnerVisual*>(raw);
    const Point center = v.bounds.center();
    const float r = std::max(2.f, v.bounds.w * 0.5f - 1.5f);
    const double t = animationNowMs() * 0.006;
    constexpr int kSegs = 12;
    const float sweep = 4.2f;
    Path arc;
    for (int i = 0; i <= kSegs; ++i) {
        const float a = static_cast<float>(t) + sweep * static_cast<float>(i) / static_cast<float>(kSegs);
        const float px = center.x + std::cos(a) * r;
        const float py = center.y + std::sin(a) * r;
        if (i == 0) arc.moveTo(px, py);
        else arc.lineTo(px, py);
    }
    canvas.strokePath(arc, v.color, 1.6f);
    scheduleRedrawTick(16.0);
}

void emitStatusIcon(bool validating, bool hasError, bool validated) {
    if (validating) {
        auto visual = std::make_shared<ValidatingSpinnerVisual>();
        visual->size = Tok::number(Tk::kIconSm);
        visual->color = Tok::color(Tk::kColorPrimary);
        EmitSpec spec;
        spec.kind = ComponentKind::Form;
        spec.visual = visual;
        spec.measure = measureSpinner;
        spec.draw = drawSpinner;
        spec.hitTestable = false;
        Emit(spec, Modifier{});
        return;
    }
    if (!hasError && !validated) return;
    Icon(IconProps{ .icon = hasError ? Tk::kIconError : Tk::kIconSuccess,
                    .size = Tok::number(Tk::kIconSm),
                    .color = hasError ? Tk::kColorDanger : Tk::kColorSuccess },
         Modifier{});
}

void emitControlArea(const FormItemStatus& status, bool showStatusIcon, bool showMessage, bool inlineMessage,
                     bool grow, std::wstring_view error, bool validated, bool validating, const Slot& errorSlot,
                     Slot& content) {
    Modifier cell;
    if (grow) cell.growWeight(1.f);
    Column(cell, [&] {
        Provide<FormItemStatus>(status, [&] {
            if (content) content();
        });
    });
    if (showStatusIcon) emitStatusIcon(validating, !error.empty(), validated);
    if (showMessage && inlineMessage && !error.empty()) {
        if (errorSlot) errorSlot();
        else Emit(errorSpec(error), Modifier{});
    }
}

void emitErrorSlot(const FormScope& form, std::wstring_view text, const Slot& errorSlot, float labelWidth,
                   float animT) {
    auto emitMsg = [&] {
        if (text.empty() || animT <= 0.01f) return;
        Modifier msgMod;
        msgMod.gapSize(4.f).alignItems(Align::Center).fixedHeight(kErrorSlotHeight);
        if (animT < 0.999f) msgMod.opacity(animT).translate(0.f, -3.f * (1.f - animT));
        Row(std::move(msgMod), [&] {
            if (errorSlot) {
                errorSlot();
            } else {
                Icon(IconProps{ .size = 12.f, .color = Tk::kColorDanger, .name = L"alert-circle" });
                Emit(errorSpec(text), Modifier{});
            }
        });
    };
    if (form.inlineMode || form.labelPosition == FormLabelPosition::Top) {
        Row(Modifier{}.fixedHeight(kErrorSlotHeight).alignItems(Align::Center), emitMsg);
        return;
    }
    Row(Modifier{}.fixedHeight(kErrorSlotHeight).alignItems(Align::Center), [&] {
        Box(Modifier{}.fixedWidth(labelWidth + Tok::number(Tk::kFormLabelGap)).fixedHeight(1.f));
        emitMsg();
    });
}

}  // namespace

void Form(const FormProps& props, Modifier m, Slot content) {
    auto& store = UseMemo<std::shared_ptr<detail::FormStore>>(0u, [] { return std::make_shared<detail::FormStore>(); });
    auto& life = UseMemo<std::shared_ptr<char>>(1u, [] { return std::make_shared<char>(); });
    store->attach(life);
    store->beginFrame(props.model, props.scroll, props.scrollToError, props.onValidateResult, props.onValidate);

    const bool autoLabelWidth = props.autoLabelWidth && props.labelWidth < 0.f;
    float labelWidth = props.labelWidth;
    if (autoLabelWidth) {
        const float measured = store->labelWidth();
        labelWidth = measured > 0.f ? measured : Tok::number(Tk::kFormLabelWidth);
    } else if (labelWidth < 0.f) {
        labelWidth = Tok::number(Tk::kFormLabelWidth);
    }

    const ControlSize effectiveSize = resolveControlSize(props.size);
    const bool hasFormSize = props.size != ControlSize::Md || config().size != ControlSize::Md;

    FormContext ctx;
    ctx.disabled = props.disabled;
    ctx.validateAll = [store] { store->validateAll(); };
    ctx.validateField = [store](std::wstring_view field, std::function<void(std::wstring)> done) {
        store->validateField(field, std::move(done));
    };
    ctx.clearAll = [store] { store->clearAll(); };
    ctx.clearValidate = ctx.clearAll;
    ctx.resetFields = [store] { store->resetAll(); };
    ctx.scrollToField = [store](std::wstring_view field) { store->scrollToField(field); };
    ctx.clearField = [store](std::wstring_view field) { store->clearField(field); };
    ctx.resetField = [store](std::wstring_view field) { store->resetField(field); };

    FormScope scope;
    scope.labelWidth = labelWidth;
    scope.labelAlign = props.labelAlign;
    scope.labelPosition = props.labelPosition;
    scope.inlineMode = props.inlineMode;
    scope.disabled = props.disabled;
    scope.autoLabelWidth = autoLabelWidth;
    scope.labelSuffix = props.labelSuffix;
    scope.model = props.model;
    scope.rules = props.rules;
    scope.size = effectiveSize;
    scope.hasSize = hasFormSize;
    scope.statusIcon = props.statusIcon;
    scope.showMessage = props.showMessage;
    scope.inlineMessage = props.inlineMessage;
    scope.hideRequiredAsterisk = props.hideRequiredAsterisk;
    scope.requireAsteriskRight = props.requireAsteriskRight;
    FormGuard guard(scope);

    if ((m.set & kModGap) == 0) m.gapSize(props.inlineMode ? Tok::number(Tk::kFormItemGap) : kFormVerticalGap);
    if (props.inlineMode && (m.set & kModAlign) == 0) m.alignItems(Align::Start);

    EmitSpec spec;
    spec.kind = ComponentKind::Form;
    spec.layout = props.inlineMode ? LayoutKind::Row : LayoutKind::Column;
    Provide<FormContext>(ctx, [&] {
        Provide<FormRegistration>(FormRegistration{ store }, [&] {
            Emit(spec, std::move(m), std::move(content));
        });
    });

    if (autoLabelWidth && store->commitLabelWidth()) requestCompose();

    const std::function<void(FormContext)> onReady = props.onReady;
    UseEffect(0u, [onReady, ctx] {
        if (onReady) onReady(ctx);
    });
}

void FormItem(const FormItemProps& props, Slot content) {
    const FormScope form = currentForm();
    const FormRegistration& registration = UseContext<FormRegistration>();
    const std::shared_ptr<detail::FormStore> store = registration.store;
    const Locale loc = locale();
    const std::wstring field(props.field);

    const std::wstring value =
        (!field.empty() && form.model.read) ? form.model.get(field) : std::wstring(props.value);

    // 规则转自有快照（避免 wstring_view 悬垂）
    std::vector<detail::OwnedFormRule> rules;
    if (form.rules) {
        for (const FormRule& rule : *form.rules) {
            if (!rule.field.empty() && rule.field == field) rules.push_back(detail::ownFormRule(rule));
        }
    }
    if (props.rules) {
        for (const FormRule& rule : *props.rules) rules.push_back(detail::ownFormRule(rule));
    }

    bool required = props.required;
    for (const detail::OwnedFormRule& rule : rules) {
        if (rule.type == FormRuleType::Required) required = true;
    }

    const auto st = UseState<ItemState>(ItemState{});
    const auto pendingBlur = UseState<bool>(false);
    if (!st.peek().initialized) {
        ItemState& state = st.mutate();
        state.initialized = true;
        state.initial = value;
        state.lastValue = value;
    }

    auto& handle = UseMemo<std::shared_ptr<detail::FormField>>(1u, [] { return std::make_shared<detail::FormField>(); });
    handle->field = field;
    handle->initial = st.peek().initial;
    handle->run = [rules, required, value, model = form.model, loc](std::function<void(std::wstring)> done) {
        detail::validateRules(rules, required, value, model, loc, std::move(done));
    };
    handle->setValidating = [st](bool v) {
        if (!st.valid() || st.peek().validating == v) return;
        ItemState state = st.peek();
        state.validating = v;
        st.set(std::move(state));
    };
    handle->deliver = [st](std::wstring message) {
        if (!st.valid()) return;
        ItemState state = st.peek();
        state.error = std::move(message);
        state.validated = true;
        state.validating = false;
        st.set(std::move(state));
    };
    handle->clear = [st, pendingBlur] {
        if (!st.valid()) return;
        if (pendingBlur.valid()) pendingBlur.mutate() = false;
        ItemState state = st.peek();
        state.error.clear();
        state.validated = false;
        state.validating = false;
        st.set(std::move(state));
    };
    handle->reset = [st, pendingBlur] {
        if (!st.valid()) return;
        if (pendingBlur.valid()) pendingBlur.mutate() = false;
        ItemState state = st.peek();
        state.error.clear();
        state.validated = false;
        state.validating = false;
        state.lastValue = state.initial;
        st.set(std::move(state));
    };

    const ControlSize itemSize = resolveControlSize(props.size, form.hasSize, form.size);
    const bool hasItemSize = props.size != ControlSize::Md || form.hasSize;

    handle->labelWidth = 0.f;
    const std::wstring label = labelText(form, props.label);
    if (form.autoLabelWidth && props.labelWidth < 0.f && !form.inlineMode &&
        form.labelPosition != FormLabelPosition::Top) {
        const FontSpec& font = Tok::font(Tk::kFontBase);
        float width = measureText(label, font, kInfinity, false).w + 0.5f;
        if (required && !form.hideRequiredAsterisk) {
            width += measureText(L"*", font, kInfinity, false).w + kLabelStarGap;
        }
        handle->labelWidth = width;
    }

    if (store) {
        store->addField(handle);
        const bool valueChanged = st.peek().lastValue != value;
        if (valueChanged) {
            st.mutate().lastValue = value;
            ++handle->seq;
        }
        const bool blurDue = pendingBlur.peek();
        if (blurDue) pendingBlur.mutate() = false;
        if ((valueChanged && props.validateTrigger == FormTrigger::Change) ||
            (blurDue && props.validateTrigger == FormTrigger::Blur)) {
            // 同步校验当帧立即生效（避免组合期 st.set 引发冗余二次重组）；若有异步规则再走 runSession
            if (!detail::hasAsyncRules(rules) || value.empty()) {
                ItemState& s = st.mutate();
                s.error = detail::checkSyncRules(rules, required, value, form.model, loc);
                s.validated = true;
                s.validating = false;
                if (store->hasOnValidate()) {
                    postDelayed(0.0, [store, fieldName = std::wstring(props.field),
                                      ok = s.error.empty(), msg = s.error] {
                        store->notifyValidate(fieldName, ok, msg);
                    });
                }
            } else {
                const auto h = handle;
                postDelayed(0.0, [store, h] { store->validateHandle(h); });
            }
        }
    }

    if (!props.error.empty() && !st.peek().error.empty()) {
        st.mutate().error.clear();
    }
    const ItemState& item = st.get();
    const std::wstring_view error = props.error.empty() ? std::wstring_view(item.error) : props.error;

    TweenOptions errOpt;
    errOpt.durationMs = 130;
    errOpt.curve = Easing::EaseOut;
    const float errT = UseTweenFloat(!error.empty() ? 1.f : 0.f, errOpt);

    const Align align = form.labelPosition == FormLabelPosition::Right ? form.labelAlign : Align::Start;
    const float labelColumn = props.labelWidth >= 0.f ? props.labelWidth : form.labelWidth;
    const bool effStatusIcon = form.statusIcon || props.statusIcon;
    const bool effShowMessage = form.showMessage && props.showMessage;
    const bool effInlineMessage = form.inlineMessage || props.inlineMessage;

    EmitSpec spec;
    spec.kind = ComponentKind::Form;
    spec.layout = LayoutKind::Column;
    spec.hitTestable = false;
    Semantics sem;
    sem.role = Role::Group;
    sem.label = label;
    sem.disabled = form.disabled;
    if (!error.empty()) sem.hint = std::wstring(error);
    spec.semantics = &sem;

    FormItemStatus itemStatus;
    itemStatus.invalid = !error.empty();
    itemStatus.disabled = form.disabled;
    itemStatus.hasSize = hasItemSize;
    itemStatus.size = itemSize;
    if (store && props.validateTrigger == FormTrigger::Blur) {
        // 延至下一帧重组合后校验，确保 InputNumber/InputTag/Picker 在 FocusOut 落盘的新值先同步进来
        itemStatus.onBlur = [pendingBlur] {
            if (pendingBlur.valid()) pendingBlur.set(true);
        };
    }

    auto emitControlRow = [&](bool columnGrow, bool rowGrow) {
        Modifier strip;
        strip.gapSize(Tok::number(Tk::kSpaceXs)).alignItems(Align::Center);
        if (rowGrow) strip.growWeight(1.f);
        Row(strip, [&] {
            emitControlArea(itemStatus, effStatusIcon, effShowMessage, effInlineMessage, columnGrow, error,
                            item.validated, item.validating, props.errorSlot, content);
        });
    };

    const bool reserveErrorSlot = !form.inlineMode && effShowMessage && !effInlineMessage;
    handle->anchor = Emit(spec, Modifier{}.gapSize(kItemInnerGap), [&] {
        if (form.labelPosition == FormLabelPosition::Top) {
            Column(Modifier{}.gapSize(Tok::number(Tk::kSpaceXs)), [&] {
                emitLabel(form, label, props.labelSlot, required, align, labelColumn, itemSize);
                emitControlRow(true, false);
            });
        } else {
            Row(Modifier{}.gapSize(Tok::number(Tk::kFormLabelGap)), [&] {
                emitLabel(form, label, props.labelSlot, required, align, labelColumn, itemSize);
                emitControlRow(!form.inlineMode, !form.inlineMode);
            });
        }
        if (reserveErrorSlot || (effShowMessage && !effInlineMessage && !error.empty())) {
            emitErrorSlot(form, error, props.errorSlot, labelColumn, errT);
        }
    });
}

}  // namespace el::ui
