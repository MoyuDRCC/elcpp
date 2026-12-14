// 数字输入实现：双精度计算、步进按钮（含长按连发）、表单继承与 SpinButton 语义。
#include "el/widgets/input_number.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <string>

namespace el::ui {
namespace {

constexpr double kRepeatDelaySec = 0.36;
constexpr double kRepeatIntervalSec = 0.07;

struct StepButtonVisual : VisualBase {
    std::wstring icon;
    float radius = 0.f;
    float iconSize = 0.f;
    bool disabled = false;
    bool sepLeft = false;
    bool sepRight = false;
    bool sepTop = false;
    bool sepBottom = false;
    Color iconColor;
    Color hoverBg;
    Color activeBg;
    Color borderColor;
};

void drawStepButton(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const StepButtonVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float a = v.disabled ? 0.f : v.activeT;
    if (h > 0.01f || a > 0.01f) {
        const Color bg = Color(0u).mix(v.hoverBg, h).mix(v.activeBg, a);
        c.fillRoundRect(v.bounds, v.radius, bg);
    }
    if (v.sepLeft) {
        c.drawLine(Point{ v.bounds.x, v.bounds.y + 2.f }, Point{ v.bounds.x, v.bounds.bottom() - 2.f },
                   v.borderColor, 1.f);
    }
    if (v.sepRight) {
        c.drawLine(Point{ v.bounds.right(), v.bounds.y + 2.f },
                   Point{ v.bounds.right(), v.bounds.bottom() - 2.f }, v.borderColor, 1.f);
    }
    if (v.sepTop) {
        c.drawLine(Point{ v.bounds.x, v.bounds.y }, Point{ v.bounds.right(), v.bounds.y }, v.borderColor, 1.f);
    }
    if (v.sepBottom) {
        c.drawLine(Point{ v.bounds.x, v.bounds.bottom() }, Point{ v.bounds.right(), v.bounds.bottom() },
                   v.borderColor, 1.f);
    }
    const float side = std::min(v.iconSize, std::min(v.bounds.w, v.bounds.h));
    const Rect icon{ v.bounds.x + (v.bounds.w - side) * 0.5f, v.bounds.y + (v.bounds.h - side) * 0.5f,
                     side, side };
    c.drawSvg(SvgRef{ v.icon.c_str() }, icon, v.iconColor);
}

struct RepeatHoldState {
    bool pressing = false;
    uint64_t token = 0;
};

void scheduleHoldStep(State<RepeatHoldState> hold, uint64_t token, std::function<void()> onStep) {
    postDelayed(kRepeatIntervalSec, [hold, token, onStep] {
        if (!hold.valid()) return;
        const RepeatHoldState s = hold.peek();
        if (!s.pressing || s.token != token) return;
        if (onStep) onStep();
        scheduleHoldStep(hold, token, onStep);
    });
}

// 步进按钮：支持点击与长按连续步进；不进焦点链，焦点留在输入框
void emitStepButton(const std::wstring& icon, const std::wstring& a11yLabel, bool disabled, float radius,
                    float iconSize, bool sepLeft, bool sepRight, bool sepTop, bool sepBottom,
                    State<RepeatHoldState> hold, Modifier m, std::function<void()> onStep) {
    if (disabled && hold.peek().pressing) {
        RepeatHoldState& s = hold.mutate();
        s.pressing = false;
        ++s.token;
    }

    auto v = std::make_shared<StepButtonVisual>();
    v->icon = icon;
    v->radius = radius;
    v->iconSize = iconSize;
    v->disabled = disabled;
    v->sepLeft = sepLeft;
    v->sepRight = sepRight;
    v->sepTop = sepTop;
    v->sepBottom = sepBottom;
    v->iconColor = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary);
    v->hoverBg = Tok::color(Tk::kColorBgHover);
    v->activeBg = Tok::color(Tk::kColorBgActive);
    v->borderColor = Tok::color(Tk::kColorBorderLight);

    Semantics sem;
    sem.role = Role::Button;
    sem.label = a11yLabel;
    sem.disabled = disabled;
    sem.focusable = false;

    applyCursor(m, disabled);
    EmitSpec spec;
    spec.kind = ComponentKind::Button;
    spec.visual = v;
    spec.draw = drawStepButton;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = false;
    spec.semantics = &sem;
    spec.onEvent = [disabled, hold, onStep](Event& e) -> bool {
        // 即使步进至极值触发 disabled，仍允许 PointerUp/Leave 收口清除连发状态
        if ((e.type == EventType::PointerUp && e.button == 0) || e.type == EventType::PointerLeave) {
            if (hold.peek().pressing) {
                RepeatHoldState& s = hold.mutate();
                s.pressing = false;
                ++s.token;
            }
            if (!disabled && e.type == EventType::PointerUp) {
                e.stop();
                return true;
            }
            return false;
        }
        if (disabled) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (onStep) onStep();
            RepeatHoldState& s = hold.mutate();
            s.pressing = true;
            const uint64_t token = ++s.token;
            postDelayed(kRepeatDelaySec, [hold, token, onStep] {
                if (!hold.valid()) return;
                const RepeatHoldState cur = hold.peek();
                if (!cur.pressing || cur.token != token) return;
                if (onStep) onStep();
                scheduleHoldStep(hold, token, onStep);
            });
            e.stop();
            return true;
        }
        return false;
    };
    Emit(spec, m);
}

float controlHeightOf(ControlSize size) {
    switch (size) {
        case ControlSize::Sm: return Tok::number(Tk::kControlHeightSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlHeightLg);
        default: return Tok::number(Tk::kInputHeight);
    }
}

int decimalDigits(double val) {
    if (!std::isfinite(val)) return 0;
    int digits = 0;
    double scaled = std::fabs(val);
    while (digits < 6 && std::fabs(scaled - std::round(scaled)) > 1e-6) {
        scaled *= 10.0;
        ++digits;
    }
    return digits;
}

// 精度：显式给出优先，否则取 value 与 step 的最大小数位数（对齐 el-input-number）
int precisionOf(double value, double step, int precision) {
    if (precision >= 0) return std::min(precision, 6);
    return std::max(decimalDigits(value), decimalDigits(step));
}

std::wstring formatNumber(double value, int precision) {
    if (!std::isfinite(value)) return L"";
    wchar_t buf[64];
    std::swprintf(buf, std::size(buf), L"%.*f", precision, value);
    return buf;
}

double parseNumber(std::wstring_view text) {
    const std::wstring buf(text);
    const wchar_t* begin = buf.c_str();
    wchar_t* end = nullptr;
    const double parsed = std::wcstod(begin, &end);
    if (end == begin) return std::nan("");
    while (*end != L'\0' && std::iswspace(*end) != 0) ++end;
    if (*end != L'\0') return std::nan("");
    return parsed;
}

double normalizeNumber(double value, double min, double max, double step, bool strictly, int precision) {
    double v = std::isfinite(value) ? value : 0.0;
    if (strictly && step > 0.0) v = std::round(v / step) * step;
    const double scale = std::pow(10.0, static_cast<double>(precision));
    v = std::round(v * scale) / scale;
    if (std::isfinite(min)) v = std::max(v, min);
    if (std::isfinite(max)) v = std::min(v, max);
    if (v == 0.0) v = 0.0;
    return v;
}

bool isBlank(const std::wstring& text) {
    return text.find_first_not_of(L" \t\r\n") == std::wstring::npos;
}

bool sameNumber(double a, double b) {
    if (std::isnan(a) && std::isnan(b)) return true;
    return a == b;
}

}  // namespace

void InputNumber(const InputNumberProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    const double stepSize = (props.step > 0.f && std::isfinite(props.step)) ? static_cast<double>(props.step) : 1.0;
    const double min = isFinite(props.min) ? static_cast<double>(props.min) : -std::numeric_limits<double>::infinity();
    const double rawMax = isFinite(props.max) ? static_cast<double>(props.max) : std::numeric_limits<double>::infinity();
    const double max = (std::isfinite(min) && std::isfinite(rawMax) && rawMax < min) ? min : rawMax;
    const double propValue = static_cast<double>(props.value);
    const int precision = precisionOf(propValue, stepSize, props.precision);

    std::function<std::wstring(float)> userFormatter = props.formatter;
    auto format = [userFormatter, precision](double v) {
        return userFormatter ? userFormatter(static_cast<float>(v)) : formatNumber(v, precision);
    };

    struct NumberState {
        std::wstring text;
        double value = 0.0;
        int lastPrecision = -1;
        bool hasFormatter = false;
        bool focused = false;
    };
    auto st = UseState<NumberState>(NumberState{ format(propValue), propValue, precision,
                                                 static_cast<bool>(userFormatter), false });
    auto decHold = UseState<RepeatHoldState>(RepeatHoldState{});
    auto incHold = UseState<RepeatHoldState>(RepeatHoldState{});
    (void)st.get();
    NumberState& s = st.mutate();

    const bool hasFmt = static_cast<bool>(userFormatter);
    if (!sameNumber(propValue, s.value) || precision != s.lastPrecision || hasFmt != s.hasFormatter) {
        s.value = propValue;
        s.lastPrecision = precision;
        s.hasFormatter = hasFmt;
        if (!s.focused) s.text = format(s.value);
    }

    const bool strictly = props.stepStrictly;
    auto normalize = [min, max, stepSize, strictly, precision](double v) {
        return normalizeNumber(v, min, max, stepSize, strictly, precision);
    };

    std::function<void(float)> onChange = props.onChange;
    std::function<void(float)> onInput = props.onInput;
    std::function<float(std::wstring_view)> userParser = props.parser;

    auto parseRaw = [userParser](std::wstring_view raw) -> double {
        if (userParser) return static_cast<double>(userParser(raw));
        return parseNumber(raw);
    };

    auto apply = [st, onChange, format](double next) {
        NumberState& ns = st.mutate();
        const double previous = ns.value;
        ns.value = next;
        ns.text = format(next);
        st.touch();
        if (onChange && !sameNumber(next, previous)) onChange(static_cast<float>(next));
    };

    auto commit = [st, apply, format, normalize, parseRaw, clearValue = static_cast<double>(props.valueOnClear)] {
        NumberState& ns = st.mutate();
        const std::wstring raw = ns.text;
        double next = 0.0;
        if (isBlank(raw)) {
            next = normalize(clearValue);
        } else {
            const double parsed = parseRaw(raw);
            if (!std::isfinite(parsed)) {
                ns.text = format(ns.value);
                st.touch();
                return;
            }
            next = normalize(parsed);
        }
        apply(next);
    };

    auto step = [st, apply, format, normalize, parseRaw, stepSize](int deltaSteps) {
        const NumberState snap = st.peek();
        double base = std::isfinite(snap.value) ? snap.value : 0.0;
        if (snap.focused && !isBlank(snap.text)) {
            const double parsed = parseRaw(snap.text);
            if (std::isfinite(parsed)) base = normalize(parsed);
        }
        const double next = normalize(base + static_cast<double>(deltaSteps) * stepSize);
        if (sameNumber(next, snap.value) && snap.text == format(next)) return;
        apply(next);
    };

    // 停用步进状态：聚焦编辑中优先参考合法草稿
    double curNum = s.value;
    if (s.focused && !isBlank(s.text)) {
        const double parsed = parseRaw(s.text);
        if (std::isfinite(parsed)) curNum = parsed;
    }
    const bool atMin = disabled || props.readonly || (std::isfinite(min) && curNum <= min);
    const bool atMax = disabled || props.readonly || (std::isfinite(max) && curNum >= max);

    InputProps input;
    input.value = s.text;
    input.size = effSize;
    input.placeholder = props.placeholder;
    input.disabled = disabled;
    input.readonly = props.readonly;
    input.invalid = invalid;
    input.selectAllOnFocus = true;
    input.onFocus = [st, userFocus = props.onFocus] {
        st.mutate().focused = true;
        if (userFocus) userFocus();
    };
    input.onBlur = [st, commit, userBlur = props.onBlur] {
        st.mutate().focused = false;
        commit();
        if (userBlur) userBlur();
    };
    input.onChange = [st, onInput, normalize, parseRaw](std::wstring next) {
        NumberState draft = st.peek();
        draft.text = std::move(next);
        st.set(draft);
        if (onInput && !isBlank(draft.text)) {
            const double parsed = parseRaw(draft.text);
            if (std::isfinite(parsed)) onInput(static_cast<float>(normalize(parsed)));
        }
    };
    input.onSubmit = commit;
    if (!disabled && !props.readonly) {
        input.onKeyDown = [step](Event& e) -> bool {
            switch (e.vk) {
                case Key::kUp: step(1); return true;
                case Key::kPageUp: step(10); return true;
                case Key::kDown: step(-1); return true;
                case Key::kPageDown: step(-10); return true;
                default: return false;
            }
        };
    }

    const std::wstring decIcon =
        props.decreaseIcon.empty() ? std::wstring(Tok::text(props.controlsPosition == ControlsPosition::Both ? Tk::kIconMinus : Tk::kIconChevronDown))
                                   : std::wstring(props.decreaseIcon);
    const std::wstring incIcon =
        props.increaseIcon.empty() ? std::wstring(Tok::text(props.controlsPosition == ControlsPosition::Both ? Tk::kIconPlus : Tk::kIconChevronUp))
                                   : std::wstring(props.increaseIcon);

    if (props.prefix && (!props.controls || props.controlsPosition == ControlsPosition::Right)) {
        input.prefix = props.prefix;
    }

    if (props.controls) {
        const float height = controlHeightOf(effSize);
        const float btnWidth = Tok::number(Tk::kControlHeightSm);
        const float iconSize = Tok::number(Tk::kIconSm);
        const float radius = Tok::number(Tk::kInputRadius);
        const float halfHeight = std::floor((height - 2.f) * 0.5f);
        if (props.controlsPosition == ControlsPosition::Both) {
            input.prefix = [&] {
                Row(Mod().gapSize(4.f).alignItems(Align::Center), [&] {
                    emitStepButton(decIcon, L"减少", atMin, radius, iconSize, false, true, false, false, decHold,
                                   Modifier{}.fixedWidth(btnWidth).fixedHeight(height - 2.f), [step] { step(-1); });
                    if (props.prefix) props.prefix();
                });
            };
            input.suffix = [&] {
                Row(Mod().gapSize(4.f).alignItems(Align::Center), [&] {
                    if (props.suffix) props.suffix();
                    emitStepButton(incIcon, L"增加", atMax, radius, iconSize, true, false, false, false, incHold,
                                   Modifier{}.fixedWidth(btnWidth).fixedHeight(height - 2.f), [step] { step(1); });
                });
            };
        } else {
            const float chevron = std::min(iconSize, halfHeight - 2.f);
            input.suffix = [&] {
                Row(Mod().gapSize(4.f).alignItems(Align::Center), [&] {
                    if (props.suffix) props.suffix();
                    Column(Modifier{}.fixedWidth(btnWidth), [&] {
                        emitStepButton(incIcon, L"增加", atMax, radius, chevron, true, false, false, true, incHold,
                                       Modifier{}.fixedHeight(halfHeight), [step] { step(1); });
                        emitStepButton(decIcon, L"减少", atMin, radius, chevron, true, false, false, false, decHold,
                                       Modifier{}.fixedHeight(halfHeight), [step] { step(-1); });
                    });
                });
            };
        }
    } else if (props.suffix) {
        input.suffix = props.suffix;
    }

    SemanticsOverride spinSem = SemanticsOf(Role::SpinButton)
                                    .value(s.text)
                                    .disabled(disabled)
                                    .focusable(!disabled);
    if (std::isfinite(min) && std::isfinite(max)) {
        spinSem.range(s.value, min, max, stepSize);
        if (!disabled && !props.readonly) {
            spinSem.setRangeValue([apply, normalize](double val) { apply(normalize(val)); });
        }
    }
    Provide<SemanticsOverride>(spinSem, [&] { Input(input, m); });
}

}  // namespace el::ui
