// 评分实现：逐星独立弹性预览动画、阈值/分星配色、半星裁剪、小数只读分数与表单继承。
#include "el/widgets/rate.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

const std::vector<std::wstring>& defaultRateTexts() {
    static const std::vector<std::wstring> kDefaults = { L"极差", L"失望", L"一般", L"满意", L"惊喜" };
    return kDefaults;
}

struct StarPopAnim {
    std::vector<float> pops;
    double lastMs = 0.0;
};

struct RateVisual : VisualBase {
    std::wstring icon;
    std::wstring voidIcon;
    std::wstring label;
    std::wstring score;
    FontSpec font;
    float starSize = 0.f;
    float gap = 0.f;
    int max = 5;
    float value = 0.f;
    int hoverIdx = -1;
    std::shared_ptr<StarPopAnim> anim;
    bool hasText = false;
    bool hasScore = false;
    bool disabled = false;
    Color voidColor;
    Color textColor;
    std::vector<Color> starColors;
};

struct RateWidths {
    float stars = 0.f;
    float text = 0.f;
    float score = 0.f;
};

RateWidths widthsOf(const RateVisual& v) {
    RateWidths w;
    w.stars = static_cast<float>(v.max) * (v.starSize + v.gap) - v.gap;
    if (v.hasText) w.text = measureText(v.label, v.font, kInfinity, false).w;
    if (v.hasScore) w.score = measureText(v.score, v.font, kInfinity, false).w;
    return w;
}

Size measureRate(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const RateVisual*>(raw);
    const RateWidths w = widthsOf(v);
    float width = w.stars;
    if (w.text > 0.f) width += v.gap + w.text;
    if (w.score > 0.f) width += v.gap + w.score;
    const float textH = std::max(v.font.lineHeight, v.font.size * 1.35f);
    return { std::min(width, c.maxW), std::max(v.starSize, textH) };
}

void stepStarAnim(const std::shared_ptr<StarPopAnim>& anim, int max, int hoverIdx, bool disabled) {
    if (!anim) return;
    if (static_cast<int>(anim->pops.size()) != max) anim->pops.assign(static_cast<size_t>(max), 0.f);
    const double now = animationNowMs();
    const float dt = anim->lastMs > 0.0 ? std::clamp(static_cast<float>((now - anim->lastMs) * 0.001), 0.001f, 0.05f)
                                        : 0.016f;
    anim->lastMs = now;
    bool moving = false;
    const float rate = 18.f;
    for (int i = 0; i < max; ++i) {
        const float target = (!disabled && i == hoverIdx) ? 1.f : 0.f;
        float& cur = anim->pops[static_cast<size_t>(i)];
        const float diff = target - cur;
        if (std::fabs(diff) > 0.004f) {
            cur += diff * std::min(1.f, dt * rate);
            moving = true;
        } else {
            cur = target;
        }
    }
    if (moving) requestPaintFrame();
    else anim->lastMs = 0.0;
}

void drawRate(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const RateVisual*>(raw);
    stepStarAnim(v.anim, v.max, v.hoverIdx, v.disabled);
    const float y = v.bounds.y + (v.bounds.h - v.starSize) * 0.5f;
    float x = v.bounds.x;
    for (int i = 0; i < v.max; ++i) {
        const Rect star{ x, y, v.starSize, v.starSize };
        const float p = (v.anim && i < static_cast<int>(v.anim->pops.size())) ? v.anim->pops[static_cast<size_t>(i)] : 0.f;
        const bool pop = p > 0.01f;
        if (pop) {
            const float sc = 1.f + 0.14f * p;
            c.pushTransform(Mat3x2::scaleAbout(sc, sc, star.center()));
        }
        c.drawSvg(SvgRef{ v.voidIcon.c_str() }, star, v.voidColor);
        const float ratio = std::clamp(v.value - static_cast<float>(i), 0.f, 1.f);
        if (ratio >= 1.f) {
            c.drawSvg(SvgRef{ v.icon.c_str() }, star, v.starColors[static_cast<size_t>(i)]);
        } else if (ratio > 0.f) {
            c.pushClip(Rect{ star.x, star.y, star.w * ratio, star.h });
            c.drawSvg(SvgRef{ v.icon.c_str() }, star, v.starColors[static_cast<size_t>(i)]);
            c.popClip();
        }
        if (pop) c.popTransform();
        x += v.starSize + v.gap;
    }

    const RateWidths w = widthsOf(v);
    const Rect textRect{ x, v.bounds.y, w.text, v.bounds.h };
    if (w.text > 0.f) paintText(c, v.label, v.font, textRect, v.textColor, Align::Start, false, true);
    if (w.score > 0.f) {
        const float scoreX = textRect.right() + (w.text > 0.f ? v.gap : 0.f);
        paintText(c, v.score, v.font, Rect{ scoreX, v.bounds.y, w.score, v.bounds.h }, v.textColor,
                  Align::Start, false, true);
    }
}

float valueAtX(const Rect& bounds, float starSize, float gap, int max, bool allowHalf, float x) {
    const float pitch = starSize + gap;
    const float starsW = static_cast<float>(max) * starSize + static_cast<float>(std::max(0, max - 1)) * gap;
    float local = x - bounds.x;
    if (local < 0.f || local > starsW) return -1.f;
    const float index = std::min(static_cast<float>(max - 1), std::floor(local / pitch));
    local -= index * pitch;
    const bool half = allowHalf && local < starSize * 0.5f;
    return index + (half ? 0.5f : 1.f);
}

std::wstring formatScoreNumber(float value, bool half, bool preserveFraction) {
    const bool hasFrac = std::fabs(value - std::round(value)) > 1e-3f;
    if (half || (preserveFraction && hasFrac)) {
        wchar_t buf[16];
        std::swprintf(buf, std::size(buf), L"%.1f", static_cast<double>(value));
        return buf;
    }
    return std::to_wstring(static_cast<int>(std::lround(value)));
}

std::wstring applyScoreTemplate(std::wstring_view tpl, const std::wstring& num) {
    if (tpl.empty()) return num;
    std::wstring out(tpl);
    const std::wstring token = L"{value}";
    size_t pos = 0;
    while ((pos = out.find(token, pos)) != std::wstring::npos) {
        out.replace(pos, token.size(), num);
        pos += num.size();
    }
    return out;
}

}  // namespace

void Rate(const RateProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    struct RateState {
        float hover = -1.f;
    };
    auto st = UseState<RateState>(RateState{});
    auto& anim = UseMemo<std::shared_ptr<StarPopAnim>>(0u, [] { return std::make_shared<StarPopAnim>(); });
    (void)st.get();
    const int max = std::max(1, props.max);
    const float stepValue = props.allowHalf ? 0.5f : 1.f;
    const float value = std::clamp(props.value, 0.f, static_cast<float>(max));
    const float hover = disabled ? -1.f : st.peek().hover;
    const float shown = hover >= 0.f ? hover : value;
    const int hoverIdx = (!disabled && hover > 0.f) ? std::clamp(static_cast<int>(std::ceil(hover)) - 1, 0, max - 1) : -1;

    auto v = std::make_shared<RateVisual>();
    v->anim = anim;
    v->hoverIdx = hoverIdx;
    v->icon = std::wstring(props.iconName);
    v->voidIcon = (disabled && !props.disabledVoidIconName.empty())
                      ? std::wstring(props.disabledVoidIconName)
                      : std::wstring(props.voidIconName);
    switch (effSize) {
        case ControlSize::Sm: v->starSize = Tok::number(Tk::kIconMd); break;
        case ControlSize::Lg: v->starSize = Tok::number(Tk::kIconLg) * 1.4f; break;
        default: v->starSize = Tok::number(Tk::kIconLg); break;
    }
    v->gap = Tok::number(Tk::kSpaceXs);
    v->font = Tok::font(Tk::kFontBase);
    v->font.size = Tok::number(Tk::kFontSizeSm);
    v->font.lineHeight = 0.f;
    v->max = max;
    v->value = shown;
    v->disabled = disabled;
    if (disabled && props.disabledVoidColor.a() > 0) v->voidColor = props.disabledVoidColor;
    else if (!disabled && props.voidColor.a() > 0) v->voidColor = props.voidColor;
    else v->voidColor = Tok::color(Tk::kColorTextDisabled);

    if (props.textColor.a() > 0) v->textColor = props.textColor;
    else v->textColor = disabled ? Tok::color(Tk::kColorTextDisabled) : Tok::color(Tk::kColorTextSecondary);

    const Color fill = Tok::color(Tk::kColorWarning);
    const bool hasColors = props.colors != nullptr && !props.colors->empty();
    v->starColors.resize(static_cast<size_t>(max));
    if (hasColors && props.thresholdColors) {
        const size_t nCols = props.colors->size();
        size_t tier = 0;
        if (shown <= static_cast<float>(props.lowThreshold)) tier = 0;
        else if (shown >= static_cast<float>(props.highThreshold)) tier = nCols - 1;
        else tier = std::min(static_cast<size_t>(1), nCols - 1);
        const Color chosen = (*props.colors)[tier];
        for (int i = 0; i < max; ++i) v->starColors[static_cast<size_t>(i)] = chosen;
    } else {
        for (int i = 0; i < max; ++i) {
            v->starColors[static_cast<size_t>(i)] =
                hasColors ? (*props.colors)[std::min(static_cast<size_t>(i), props.colors->size() - 1)] : fill;
        }
    }

    if (props.showScore) {
        v->score = applyScoreTemplate(props.scoreTemplate, formatScoreNumber(shown, props.allowHalf, disabled));
        v->hasScore = true;
    } else if (props.showText && shown > 0.f) {
        const std::vector<std::wstring>& texts =
            (props.texts != nullptr && !props.texts->empty()) ? *props.texts : defaultRateTexts();
        const size_t index = static_cast<size_t>(
            std::clamp(static_cast<int>(std::ceil(shown)) - 1, 0, static_cast<int>(texts.size()) - 1));
        v->label = texts[index];
        v->hasText = true;
    }

    std::function<void(float)> onChange = props.onChange;
    const float committed = value;
    const bool clearable = props.clearable;
    const float starSize = v->starSize;
    const float gap = v->gap;
    const bool allowHalf = props.allowHalf;

    EventFn handler = [st, onChange, clearable, committed, max, stepValue, starSize, gap,
                       allowHalf](Event& e) -> bool {
        switch (e.type) {
            case EventType::PointerMove: {
                const float next = valueAtX(e.bounds, starSize, gap, max, allowHalf, e.windowPos.x);
                if (next != st.peek().hover) {
                    st.mutate().hover = next;
                    st.touch();
                }
                return false;
            }
            case EventType::PointerLeave:
                if (st.peek().hover >= 0.f) {
                    st.mutate().hover = -1.f;
                    st.touch();
                }
                return false;
            case EventType::PointerDown: {
                if (e.button != 0) return false;
                const float picked = valueAtX(e.bounds, starSize, gap, max, allowHalf, e.windowPos.x);
                if (picked < 0.f) {
                    if (st.peek().hover >= 0.f) {
                        st.mutate().hover = -1.f;
                        st.touch();
                    }
                    return false;
                }
                st.mutate().hover = -1.f;
                st.touch();
                const float next = clearable && picked == committed ? 0.f : picked;
                if (onChange && next != committed) onChange(next);
                e.stop();
                return true;
            }
            case EventType::KeyDown: {
                if (st.peek().hover >= 0.f) {
                    st.mutate().hover = -1.f;
                    st.touch();
                }
                float next = committed;
                switch (e.vk) {
                    case Key::kRight:
                    case Key::kUp: next = std::min(committed + stepValue, static_cast<float>(max)); break;
                    case Key::kLeft:
                    case Key::kDown: next = std::max(committed - stepValue, 0.f); break;
                    case Key::kHome: next = 0.f; break;
                    case Key::kEnd: next = static_cast<float>(max); break;
                    default: return false;
                }
                if (onChange && next != committed) onChange(next);
                e.stop();
                return true;
            }
            default:
                return false;
        }
    };

    Semantics sem;
    sem.role = Role::Slider;
    sem.value = v->hasScore ? v->score : formatScoreNumber(shown, props.allowHalf, disabled);
    sem.disabled = disabled;
    sem.focusable = !disabled;
    sem.hasRange = true;
    sem.valueNow = static_cast<double>(committed);
    sem.valueMin = 0.0;
    sem.valueMax = static_cast<double>(max);
    sem.valueStep = static_cast<double>(stepValue);
    if (!disabled && onChange) {
        sem.setRangeValue = [onChange](double val) { onChange(static_cast<float>(val)); };
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Rate;
    spec.visual = v;
    spec.measure = measureRate;
    spec.draw = drawRate;
    spec.focusable = !disabled;
    spec.hitSlop = Tok::number(Tk::kSpaceXs);
    spec.onEvent = disabledGuard(disabled, std::move(handler));
    spec.semantics = &sem;

    applyCursor(m, disabled);
    Emit(spec, m);
}

}  // namespace el::ui
