// 勾选类控件实现：控件 + 标签整行命中、分段按钮缝隙合并、WAI-ARIA 单选组漫游焦点与表单状态继承。
#include "el/widgets/toggle.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/path.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kHitSlop = 4.f;

template <typename T>
const T* findGroup() {
    return static_cast<const T*>(detail::findContext(detail::typeToken<T>()));
}

uint64_t hashOptionValue(std::wstring_view v) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : v) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
    return h == 0 ? 1ull : h;
}

// 按钮形态组内角标裁切上下文：合并相邻描边与首尾圆角
struct ButtonSegmentInfo {
    bool isFirst = true;
    bool isLast = true;
    bool vertical = false;
};

// 单选组键盘漫游焦点表：按组合顺序登记全部可用 Radio
struct RadioNavEntry {
    NodeRef ref;
    std::wstring value;
    bool checked = false;
    std::function<void()> activate;
};

struct RadioGroupNav {
    std::vector<RadioNavEntry> items;
    bool anyChecked = false;
    bool allowFallback = false;
};

float scaleOf(ControlSize size) {
    const TokenId id = size == ControlSize::Sm   ? Tk::kControlHeightSm
                       : size == ControlSize::Lg ? Tk::kControlHeightLg
                                                 : Tk::kControlHeightMd;
    return Tok::number(id) / Tok::number(Tk::kControlHeightMd);
}

FontSpec fontOf(ControlSize size) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(size == ControlSize::Sm   ? Tk::kFontSizeSm
                            : size == ControlSize::Lg ? Tk::kFontSizeLg
                                                      : Tk::kFontSizeBase);
    return font;
}

struct ToggleRow {
    Rect control;
    Rect label;
};

ToggleRow layoutRow(const Rect& area, float controlW, float controlH, float gap) {
    ToggleRow row;
    row.control = Rect{ area.x, area.y + (area.h - controlH) * 0.5f, controlW, controlH };
    const float labelX = row.control.right() + gap;
    row.label = Rect{ labelX, area.y, std::max(0.f, area.right() - labelX), area.h };
    return row;
}

Size measureRow(const std::wstring& label, const FontSpec& font, float controlW, float controlH, float gap) {
    if (label.empty()) return { controlW, controlH };
    const Size text = measureText(label, font, kInfinity, false);
    return { controlW + gap + text.w, std::max(controlH, text.h) };
}

void addCircle(Path& path, float cx, float cy, float r) {
    constexpr float kKappa = 0.5522847498f;
    const float k = r * kKappa;
    path.moveTo(cx + r, cy);
    path.cubicTo(cx + r, cy + k, cx + k, cy + r, cx, cy + r);
    path.cubicTo(cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    path.cubicTo(cx - r, cy - k, cx - k, cy - r, cx, cy - r);
    path.cubicTo(cx + k, cy - r, cx + r, cy - k, cx + r, cy);
    path.close();
}

EventFn toggleHandler(std::function<void()> toggle) {
    EventFn pointer = makeClickHandler(toggle);
    return [pointer = std::move(pointer), toggle](Event& e) -> bool {
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            if (e.repeat) return true;
            toggle();
            e.stop();
            return true;
        }
        return pointer(e);
    };
}

void drawButtonForm(const Rect& bounds, const std::wstring& label, const FontSpec& font, const Corners& corners,
                    const std::wstring& icon, float iconSize, float gap, bool checked, float hoverT,
                    float activeT, bool disabled, float borderWidth, TokenId fillTok, TokenId textTok, Canvas& c) {
    const float h = disabled ? 0.f : hoverT;
    const float a = disabled ? 0.f : activeT;
    const Color basePrimary = fillTok != kInvalidToken ? Tok::color(fillTok) : Tok::color(Tk::kColorPrimary);
    Color accent = basePrimary
                       .mix(Tok::color(Tk::kColorPrimaryHover), fillTok == kInvalidToken ? h : h * 0.35f)
                       .mix(Tok::color(Tk::kColorPrimaryActive), fillTok == kInvalidToken ? a : a * 0.35f);
    if (disabled) accent = Tok::color(Tk::kColorTextDisabled);
    const Color bg = checked
                         ? accent
                         : (disabled ? Tok::color(Tk::kColorBgPage)
                                     : Tok::color(Tk::kColorBgCard)
                                           .mix(Tok::color(Tk::kColorBgHover), h)
                                           .mix(Tok::color(Tk::kColorBgActive), a));
    const Color edge = checked
                           ? accent
                           : (disabled ? Tok::color(Tk::kColorBorderLight)
                                       : Tok::color(Tk::kColorBorderBase).mix(accent, std::max(h, a)));
    c.fillRoundRect(bounds, corners, bg);
    c.strokeRoundRect(bounds, corners, edge, borderWidth);

    const float textW = label.empty() ? 0.f : measureText(label, font, kInfinity, false).w;
    const float lead = icon.empty() ? 0.f : iconSize + (textW > 0.f ? gap : 0.f);
    const float startX = bounds.x + std::max(0.f, (bounds.w - lead - textW) * 0.5f);
    const Color activeFg = textTok != kInvalidToken ? Tok::color(textTok) : Tok::color(Tk::kColorTextOnPrimary);
    const Color fg = disabled
                         ? Tok::color(Tk::kColorTextDisabled)
                         : (checked ? activeFg
                                    : Tok::color(Tk::kColorTextRegular).mix(basePrimary, h * 0.65f));
    if (!icon.empty()) {
        const Rect box{ startX, bounds.y + (bounds.h - iconSize) * 0.5f, iconSize, iconSize };
        c.drawSvg(SvgRef{ icon.c_str() }, box, fg);
    }
    if (!label.empty()) {
        paintText(c, label, font, Rect{ startX + lead, bounds.y, textW, bounds.h }, fg, Align::Start, false, true);
    }
}

Size measureButtonForm(const std::wstring& label, const FontSpec& font, float height, float padX, float iconW,
                       float gap) {
    const float textW = label.empty() ? 0.f : measureText(label, font, kInfinity, false).w;
    const float lead = iconW > 0.f ? iconW + (textW > 0.f ? gap : 0.f) : 0.f;
    return { padX * 2.f + lead + textW, height };
}

void drawBorderFrame(const Rect& bounds, float radius, float width, bool active, float hoverT, bool disabled,
                     Canvas& c) {
    const Color bg = disabled ? Tok::color(Tk::kColorBgPage) : Tok::color(Tk::kColorBgCard);
    const float t = disabled ? 0.f : (active ? 1.f : hoverT);
    const Color edge = disabled ? Tok::color(Tk::kColorBorderLight)
                                : Tok::color(Tk::kColorBorderBase).mix(Tok::color(Tk::kColorPrimary), t);
    c.fillRoundRect(bounds, radius, bg);
    c.strokeRoundRect(bounds, radius, edge, width);
}

Corners segmentCorners(float r, const ButtonSegmentInfo* seg) {
    if (!seg) return Corners(r);
    if (seg->vertical) {
        return Corners{
            seg->isFirst ? r : 0.f,
            seg->isFirst ? r : 0.f,
            seg->isLast ? r : 0.f,
            seg->isLast ? r : 0.f,
        };
    }
    return Corners{
        seg->isFirst ? r : 0.f,
        seg->isLast ? r : 0.f,
        seg->isLast ? r : 0.f,
        seg->isFirst ? r : 0.f,
    };
}

// ---- Checkbox ----

struct CheckboxVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    float boxSize = 0.f;
    float gap = 0.f;
    float radius = 0.f;
    float borderWidth = 0.f;
    float checkT = 0.f;
    bool checked = false;
    bool indeterminate = false;
    bool drawMinus = false;
    bool disabled = false;
    bool bordered = false;
    bool asButton = false;
    Corners buttonCorners;
    float padX = 0.f;
    float height = 0.f;
    float iconSize = 0.f;
    TokenId fill = kInvalidToken;
    TokenId textColor = kInvalidToken;
};

Size measureCheckbox(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CheckboxVisual*>(raw);
    if (v.asButton) return measureButtonForm(v.label, v.font, v.height, v.padX, v.iconSize, v.gap);
    const Size inner = measureRow(v.label, v.font, v.boxSize, v.boxSize, v.gap);
    if (!v.bordered) return inner;
    return { inner.w + v.padX * 2.f, std::max(v.height, inner.h) };
}

void drawCheckbox(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CheckboxVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float a = v.disabled ? 0.f : v.activeT;
    const bool dark = Theme::current().dark();
    const bool marked = v.checked || v.indeterminate;

    if (v.asButton) {
        const std::wstring icon =
            marked ? Tok::text(v.indeterminate ? Tk::kIconMinus : Tk::kIconCheck) : std::wstring{};
        drawButtonForm(v.bounds, v.label, v.font, v.buttonCorners, icon, v.iconSize, v.gap, marked, h, a, v.disabled,
                       v.borderWidth, v.fill, v.textColor, c);
        return;
    }

    const Rect area = v.bordered
                          ? Rect{ v.bounds.x + v.padX, v.bounds.y,
                                  std::max(0.f, v.bounds.w - v.padX * 2.f), v.bounds.h }
                          : v.bounds;
    if (v.bordered) {
        drawBorderFrame(v.bounds, Tok::number(Tk::kRadiusSm), v.borderWidth, marked, h, v.disabled, c);
    }
    const ToggleRow row = layoutRow(area, v.boxSize, v.boxSize, v.gap);

    Color accent = Tok::color(Tk::kColorPrimary)
                       .mix(Tok::color(Tk::kColorPrimaryHover), h)
                       .mix(Tok::color(Tk::kColorPrimaryActive), a);
    if (v.disabled) accent = Tok::color(Tk::kColorTextDisabled);

    if (h > 0.01f) {
        c.fillRoundRect(row.control.inset(-2.5f), v.radius + 2.5f, accent.withAlpha(0.14f * h));
    }

    const float pressScale = 1.f - 0.08f * a;
    if (a > 0.01f) c.pushTransform(Mat3x2::scaleAbout(pressScale, pressScale, row.control.center()));

    const Color emptyBg = v.disabled
                              ? Tok::color(Tk::kColorBgPage)
                              : (dark ? Tok::color(Tk::kColorBgPage).mix(Tok::color(Tk::kColorBgCard), 0.4f)
                                      : Tok::color(Tk::kColorBgCard));
    const float fillK = std::clamp(v.checkT, 0.f, 1.f);
    c.fillRoundRect(row.control, v.radius, emptyBg.mix(accent, fillK));
    const Color emptyBorder = v.disabled
                                  ? Tok::color(Tk::kColorBorderLight)
                                  : Tok::color(Tk::kColorBorderBase).mix(Tok::color(Tk::kColorPrimary), h);
    const Color checkedRim = v.disabled
                                 ? Tok::color(Tk::kColorBorderLight)
                                 : (dark ? Color(0xFFFFFFFFu).withAlpha(0.14f) : accent.mix(Color(0xFF000000u), 0.12f));
    c.strokeRoundRect(row.control, v.radius, emptyBorder.mix(checkedRim, fillK), v.borderWidth);

    if (v.checkT > 0.02f) {
        const TokenId icon = v.drawMinus ? Tk::kIconMinus : Tk::kIconCheck;
        const std::wstring& name = Tok::text(icon);
        SvgRef svg{ name.c_str() };
        const float pop = std::clamp(v.checkT, 0.f, 1.15f);
        const Rect iconBox = row.control.inset(2.2f);
        c.pushTransform(Mat3x2::scaleAbout(pop, pop, iconBox.center()));
        c.drawSvg(svg, iconBox, Tok::color(Tk::kColorTextOnPrimary).withAlpha(std::clamp(v.checkT, 0.f, 1.f)));
        c.popTransform();
    }
    if (a > 0.01f) c.popTransform();

    if (!v.label.empty()) {
        const Color labelColor = v.disabled
                                     ? Tok::color(Tk::kColorTextDisabled)
                                     : (marked ? Tok::color(Tk::kColorPrimary)
                                               : Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorTextPrimary), h));
        paintText(c, v.label, v.font, row.label, labelColor, Align::Start, false, true);
    }
}

// ---- Radio ----

struct RadioVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    float size = 0.f;
    float gap = 0.f;
    float borderWidth = 0.f;
    float checkT = 0.f;
    bool checked = false;
    bool disabled = false;
    bool bordered = false;
    bool asButton = false;
    Corners buttonCorners;
    float padX = 0.f;
    float height = 0.f;
    TokenId fill = kInvalidToken;
    TokenId textColor = kInvalidToken;
};

Size measureRadio(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const RadioVisual*>(raw);
    if (v.asButton) return measureButtonForm(v.label, v.font, v.height, v.padX, 0.f, v.gap);
    const Size inner = measureRow(v.label, v.font, v.size, v.size, v.gap);
    if (!v.bordered) return inner;
    return { inner.w + v.padX * 2.f, std::max(v.height, inner.h) };
}

void drawRadio(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const RadioVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const float a = v.disabled ? 0.f : v.activeT;
    const bool dark = Theme::current().dark();

    if (v.asButton) {
        drawButtonForm(v.bounds, v.label, v.font, v.buttonCorners, std::wstring{}, 0.f, v.gap, v.checked, h, a,
                       v.disabled, v.borderWidth, v.fill, v.textColor, c);
        return;
    }

    const Rect area = v.bordered
                          ? Rect{ v.bounds.x + v.padX, v.bounds.y,
                                  std::max(0.f, v.bounds.w - v.padX * 2.f), v.bounds.h }
                          : v.bounds;
    if (v.bordered) {
        drawBorderFrame(v.bounds, Tok::number(Tk::kRadiusSm), v.borderWidth, v.checked, h, v.disabled, c);
    }
    const ToggleRow row = layoutRow(area, v.size, v.size, v.gap);
    const Point centre = row.control.center();
    const float radius = v.size * 0.5f - v.borderWidth * 0.5f;

    Color accent = Tok::color(Tk::kColorPrimary)
                       .mix(Tok::color(Tk::kColorPrimaryHover), h)
                       .mix(Tok::color(Tk::kColorPrimaryActive), a);
    if (v.disabled) accent = Tok::color(Tk::kColorTextDisabled);

    if (h > 0.01f) {
        c.fillEllipse(row.control.inset(-2.5f), accent.withAlpha(0.14f * h));
    }

    const float pressScale = 1.f - 0.08f * a;
    if (a > 0.01f) c.pushTransform(Mat3x2::scaleAbout(pressScale, pressScale, centre));

    const float fillK = std::clamp(v.checkT, 0.f, 1.f);
    const Color emptyBg = v.disabled
                              ? Tok::color(Tk::kColorBgPage)
                              : (dark ? Tok::color(Tk::kColorBgPage).mix(Tok::color(Tk::kColorBgCard), 0.4f)
                                      : Tok::color(Tk::kColorBgCard));
    c.fillEllipse(row.control, emptyBg.mix(accent, fillK));

    if (fillK < 0.99f) {
        const Color ring = v.disabled
                               ? Tok::color(Tk::kColorBorderLight)
                               : Tok::color(Tk::kColorBorderBase).mix(accent, std::max(h, fillK));
        Path circle;
        addCircle(circle, centre.x, centre.y, radius);
        c.strokePath(circle, ring.withAlpha(1.f - fillK * 0.6f), v.borderWidth);
    }
    if (v.checkT > 0.02f) {
        const float dot = v.size * 0.40f * std::clamp(v.checkT, 0.f, 1.15f);
        c.fillEllipse(Rect{ centre.x - dot * 0.5f, centre.y - dot * 0.5f, dot, dot },
                      Tok::color(Tk::kColorTextOnPrimary).withAlpha(fillK));
    }
    if (a > 0.01f) c.popTransform();

    if (!v.label.empty()) {
        const Color labelColor = v.disabled
                                     ? Tok::color(Tk::kColorTextDisabled)
                                     : (v.checked ? Tok::color(Tk::kColorPrimary)
                                                  : Tok::color(Tk::kColorTextRegular).mix(Tok::color(Tk::kColorTextPrimary), h));
        paintText(c, v.label, v.font, row.label, labelColor, Align::Start, false, true);
    }
}

// ---- Switch ----

constexpr float kSpinDegPerSec = 288.f;
constexpr float kKnobIconRatio = 0.6f;

struct SwitchVisual : VisualBase {
    float width = 0.f;
    float height = 0.f;
    float knob = 0.f;
    float knobT = 0.f;
    float gap = 0.f;
    float leftLabelW = 0.f;
    float rightLabelW = 0.f;
    std::wstring activeText;
    std::wstring inactiveText;
    bool dualExternalLabels = false;
    FontSpec inlineFont;
    FontSpec labelFont;
    bool inlinePrompt = false;
    bool loading = false;
    bool checked = false;
    bool disabled = false;
    std::wstring activeIcon;
    std::wstring inactiveIcon;
    float iconSize = 0.f;
    TokenId activeColor = kInvalidToken;
    TokenId inactiveColor = kInvalidToken;
    TokenId borderColor = kInvalidToken;
};

Size measureSwitch(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const SwitchVisual*>(raw);
    float totalW = v.width;
    if (v.leftLabelW > 0.f) totalW += v.leftLabelW + v.gap;
    if (v.rightLabelW > 0.f) totalW += v.gap + v.rightLabelW;
    return { totalW, v.height };
}

void scheduleSpinTick() { requestPaintFrame(); }

Color tinted(Color base, float h, float a, bool dark) {
    Color c = base;
    if (h > 0.01f) c = c.adjustLightness((dark ? 0.06f : -0.04f) * h);
    if (a > 0.01f) c = c.adjustLightness(-0.08f * a);
    return c;
}

void drawSwitch(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const SwitchVisual*>(raw);
    const bool inert = v.disabled || v.loading;
    const float h = inert ? 0.f : v.hoverT;
    const float a = inert ? 0.f : v.activeT;
    const bool dark = Theme::current().dark();

    const float trackX = v.bounds.x + (v.leftLabelW > 0.f ? v.leftLabelW + v.gap : 0.f);
    const Rect track{ trackX, v.bounds.y, std::min(v.width, std::max(0.f, v.bounds.right() - trackX)), v.bounds.h };

    if (!v.inlinePrompt && v.dualExternalLabels && v.leftLabelW > 0.f) {
        const Rect leftArea{ v.bounds.x, track.y, v.leftLabelW, track.h };
        const Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                                    : (!v.checked ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextSecondary));
        paintText(c, v.inactiveText, v.labelFont, leftArea, fg, Align::End, false, true);
    }

    Color offTrack = v.inactiveColor != kInvalidToken
                         ? tinted(Tok::color(v.inactiveColor), h, a, dark)
                         : (dark ? Tok::color(Tk::kColorBgActive) : Tok::color(Tk::kColorBorderBase));
    if (v.inactiveColor == kInvalidToken && h > 0.01f) {
        offTrack = offTrack.mix(dark ? Color(0xFFFFFFFFu) : Color(0xFF000000u), 0.08f * h);
    }
    const Color onTrack = v.activeColor != kInvalidToken
                              ? tinted(Tok::color(v.activeColor), h, a, dark)
                              : Tok::color(Tk::kColorPrimary)
                                    .mix(Tok::color(Tk::kColorPrimaryHover), h)
                                    .mix(Tok::color(Tk::kColorPrimaryActive), a);

    Color trackFill = offTrack.mix(onTrack, std::clamp(v.knobT, 0.f, 1.f));
    if (v.disabled) {
        trackFill = trackFill.mix(Tok::color(Tk::kColorBgPage), dark ? 0.55f : 0.62f);
    } else if (v.loading) {
        trackFill = trackFill.mix(Tok::color(Tk::kColorBgPage), 0.22f);
    }

    const float pillR = v.height * 0.5f;
    if (h > 0.01f) {
        c.fillRoundRect(track.inset(-2.5f), pillR + 2.5f, onTrack.withAlpha(0.14f * h));
    }
    c.fillRoundRect(track, pillR, trackFill);
    const bool customBorder = v.borderColor != kInvalidToken;
    if (v.disabled) {
        c.strokeRoundRect(track, pillR, Tok::color(Tk::kColorBorderLight), Tok::number(Tk::kBorderWidth));
    } else if (v.knobT < 0.99f || customBorder) {
        const Color edge = customBorder ? Tok::color(v.borderColor) : Tok::color(Tk::kColorBorderBase);
        const float alpha = customBorder ? 1.f : std::clamp(1.f - v.knobT, 0.f, 1.f);
        c.strokeRoundRect(track, pillR, edge.scaleAlpha(alpha), Tok::number(Tk::kBorderWidth));
    }

    const float padding = (v.height - v.knob) * 0.5f;
    const float stretch = inert ? 0.f : (2.6f * a);
    const float knobW = v.knob + stretch;
    const float travel = std::max(0.f, track.w - v.height - stretch);
    const float knobX = track.x + padding + travel * std::clamp(v.knobT, 0.f, 1.f);
    const Rect knob{ knobX, track.y + padding, knobW, v.knob };
    const float knobR = v.knob * 0.5f;
    const Color knobColor = v.disabled
                                ? Tok::color(Tk::kColorBgCard).mix(Tok::color(Tk::kColorTextOnPrimary), 0.55f)
                                : Tok::color(Tk::kColorTextOnPrimary);
    c.fillRoundRect(knob, knobR, knobColor);
    if (!dark) {
        c.strokeRoundRect(knob, knobR, Color(0xFF000000u).withAlpha(v.disabled ? 0.06f : 0.10f), 1.f);
    }

    // 加载态隐藏滑块内动作图标，避免旋转弧与图标重叠；居中按实际拉伸宽 knobW 计算
    if (!v.loading) {
        const std::wstring& icon = v.knobT >= 0.5f ? v.activeIcon : v.inactiveIcon;
        if (!icon.empty()) {
            const float side = std::min(v.iconSize, v.knob);
            const Rect box{ knob.x + (knobW - side) * 0.5f, knob.y + (v.knob - side) * 0.5f, side, side };
            c.drawSvg(SvgRef{ icon.c_str() }, box,
                      v.disabled ? Tok::color(Tk::kColorBorderLight) : Tok::color(Tk::kColorTextSecondary));
        }
    }

    if (v.inlinePrompt) {
        const bool on = v.knobT >= 0.5f;
        const std::wstring& text = on ? v.activeText : v.inactiveText;
        const float alpha = on ? v.knobT : 1.f - v.knobT;
        if (!text.empty() && alpha > 0.01f) {
            const float edge = padding + 2.f;
            const Rect area =
                on ? Rect{ track.x + edge, track.y, std::max(0.f, knobX - edge - track.x - 2.f), track.h }
                   : Rect{ knob.right() + 2.f, track.y,
                           std::max(0.f, track.right() - knob.right() - edge - 2.f), track.h };
            const Color fg =
                (v.disabled ? Tok::color(Tk::kColorTextDisabled)
                            : (on ? Tok::color(Tk::kColorTextOnPrimary) : Tok::color(Tk::kColorTextRegular)))
                    .withAlpha(alpha);
            paintText(c, text, v.inlineFont, area, fg, Align::Center, false, false);
        }
    }

    if (v.loading) {
        const float spinStroke = std::max(1.2f, v.knob * 0.11f);
        const float spinR = std::max(0.f, v.knob * 0.5f - spinStroke - 0.8f);
        const Point centre = knob.center();
        const double sec = animationNowMs() / 1000.0;
        const float breath = static_cast<float>(0.5 - 0.5 * std::cos(sec * 3.6));
        const float sweep = 60.f + 205.f * breath;
        const float deg = static_cast<float>(std::fmod(sec * kSpinDegPerSec, 360.0)) +
                          static_cast<float>(std::sin(sec * 3.6) * 26.0);
        const Color spinColor = Tok::color(Tk::kColorPrimary);
        Path ring;
        addArc(ring, centre.x, centre.y, spinR, 0.f, 359.5f);
        c.strokePath(ring, spinColor.withAlpha(0.18f), spinStroke);
        Path arc;
        addArc(arc, centre.x, centre.y, spinR, deg, sweep);
        c.strokePath(arc, spinColor, spinStroke);
        scheduleSpinTick();
    }

    if (!v.inlinePrompt && v.rightLabelW > 0.f) {
        const std::wstring& rightText = v.dualExternalLabels ? v.activeText : (v.checked ? v.activeText : v.inactiveText);
        if (!rightText.empty()) {
            const Rect area{ track.right() + v.gap, track.y,
                             std::max(0.f, v.bounds.right() - track.right() - v.gap), track.h };
            const Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                                        : (v.checked ? (v.dualExternalLabels ? Tok::color(Tk::kColorPrimary)
                                                                             : Tok::color(Tk::kColorTextPrimary))
                                                     : Tok::color(Tk::kColorTextSecondary));
            paintText(c, rightText, v.labelFont, area, fg, Align::Start, false, true);
        }
    }
}

}  // namespace

void Checkbox(const CheckboxProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const CheckboxGroupContext* group = findGroup<CheckboxGroupContext>();
    const ButtonSegmentInfo* seg = static_cast<const ButtonSegmentInfo*>(detail::findContext(detail::typeToken<ButtonSegmentInfo>()));

    const std::wstring value = std::wstring(props.value);
    const bool grouped = group != nullptr && !value.empty();
    const std::vector<std::wstring> groupValues = grouped ? group->values : std::vector<std::wstring>{};
    const int groupMin = grouped ? group->min : 0;
    const int groupMax = grouped ? group->max : 0;
    const std::function<void(std::vector<std::wstring>)> groupChange = grouped ? group->onChange : nullptr;
    const bool checked = grouped
                             ? std::find(groupValues.begin(), groupValues.end(), value) != groupValues.end()
                             : props.checked;
    const bool limitBlocked = grouped && ((checked && groupMin > 0 && static_cast<int>(groupValues.size()) <= groupMin) ||
                                          (!checked && groupMax > 0 && static_cast<int>(groupValues.size()) >= groupMax));
    const bool disabled = props.disabled || formStatus.disabled || (group != nullptr && group->disabled) || limitBlocked;

    const ControlSize effSize =
        resolveControlSize(props.size, group != nullptr && group->size != ControlSize::Md ? true : formStatus.hasSize,
                           (group != nullptr && group->size != ControlSize::Md) ? group->size : formStatus.size);
    const bool effBorder = props.border || (group != nullptr && group->border);
    const CheckboxStyle effStyle = props.style != CheckboxStyle::Box ? props.style
                                 : (group != nullptr ? group->style : CheckboxStyle::Box);
    const TokenId effFill = props.fill != kInvalidToken ? props.fill : (group != nullptr ? group->fill : kInvalidToken);
    const TokenId effTextColor =
        props.textColor != kInvalidToken ? props.textColor : (group != nullptr ? group->textColor : kInvalidToken);

    auto lastIndet = UseState<bool>(false);
    const bool indeterminate = grouped ? false : props.indeterminate;
    if (checked || indeterminate) lastIndet.mutate() = indeterminate;

    auto v = std::make_shared<CheckboxVisual>();
    v->label = std::wstring(props.label);
    v->font = fontOf(effSize);
    v->boxSize = Tok::number(Tk::kCheckboxSize) * scaleOf(effSize);
    v->gap = Tok::number(Tk::kCheckboxGap);
    v->radius = Tok::number(Tk::kCheckboxRadius);
    v->borderWidth = Tok::number(Tk::kBorderWidth);
    v->checked = checked;
    v->indeterminate = indeterminate;
    v->drawMinus = indeterminate || (!checked && lastIndet.peek());
    v->checkT = UseSpringFloat((checked || indeterminate) ? 1.f : 0.f, SpringSpec::bouncy());
    v->disabled = disabled;
    v->bordered = effBorder;
    v->asButton = effStyle == CheckboxStyle::Button;
    v->buttonCorners = segmentCorners(Tok::number(Tk::kButtonRadius), seg);
    v->fill = effFill;
    v->textColor = effTextColor;
    v->padX = effSize == ControlSize::Sm ? Tok::number(Tk::kControlPaddingXSm)
            : effSize == ControlSize::Lg ? Tok::number(Tk::kControlPaddingXLg)
                                         : Tok::number(Tk::kSpaceSm);
    v->height = Tok::number(effSize == ControlSize::Sm   ? Tk::kControlHeightSm
                            : effSize == ControlSize::Lg ? Tk::kControlHeightLg
                                                         : Tk::kControlHeightMd);
    v->iconSize = effSize == ControlSize::Sm ? 12.f : Tok::number(Tk::kIconSm);

    std::function<void(bool)> onChange = grouped ? nullptr : props.onChange;
    auto toggle = [grouped, value, checked, groupValues, groupMin, groupMax, groupChange, onChange] {
        if (!grouped) {
            if (onChange) onChange(!checked);
            return;
        }
        std::vector<std::wstring> next = groupValues;
        auto it = std::find(next.begin(), next.end(), value);
        if (it != next.end()) {
            if (groupMin > 0 && static_cast<int>(next.size()) <= groupMin) return;
            next.erase(it);
        } else {
            if (groupMax > 0 && static_cast<int>(next.size()) >= groupMax) return;
            next.push_back(value);
        }
        if (groupChange) groupChange(std::move(next));
    };

    applyCursor(m, disabled);
    m.hitSlopSize(kHitSlop);
    if (v->asButton && seg && !seg->isFirst) {
        const float bw = v->borderWidth;
        if (seg->vertical) m.margin(Edges{ 0.f, -bw, 0.f, 0.f });
        else m.margin(Edges{ -bw, 0.f, 0.f, 0.f });
    }

    Semantics sem;
    sem.role = Role::Checkbox;
    sem.label = std::wstring(props.label);
    sem.checked = checked;
    if (indeterminate) sem.value = L"mixed";
    sem.disabled = disabled;
    if (!disabled) sem.invoke = toggle;

    EmitSpec spec;
    spec.kind = ComponentKind::Checkbox;
    spec.visual = v;
    spec.measure = measureCheckbox;
    spec.draw = drawCheckbox;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !disabled;
    spec.hitSlop = kHitSlop;
    spec.onEvent = disabledGuard(disabled, toggleHandler(toggle));
    spec.semantics = &sem;
    Emit(spec, m);
}

void Radio(const RadioProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const RadioGroupContext* group = findGroup<RadioGroupContext>();
    const ButtonSegmentInfo* seg = static_cast<const ButtonSegmentInfo*>(detail::findContext(detail::typeToken<ButtonSegmentInfo>()));
    RadioGroupNav* nav = const_cast<RadioGroupNav*>(static_cast<const RadioGroupNav*>(detail::findContext(detail::typeToken<RadioGroupNav>())));

    const std::wstring value = std::wstring(props.value);
    const bool grouped = group != nullptr && !value.empty();
    const bool disabled = props.disabled || formStatus.disabled || (group != nullptr && group->disabled);
    const std::wstring groupValue = grouped ? group->value : std::wstring{};
    const std::function<void(std::wstring)> groupChange = grouped ? group->onChange : nullptr;
    const bool checked = grouped ? groupValue == value : props.checked;

    const ControlSize effSize =
        resolveControlSize(props.size, group != nullptr && group->size != ControlSize::Md ? true : formStatus.hasSize,
                           (group != nullptr && group->size != ControlSize::Md) ? group->size : formStatus.size);
    const bool effBorder = props.border || (group != nullptr && group->border);
    const RadioStyle effStyle = props.style != RadioStyle::Box ? props.style
                              : (group != nullptr ? group->style : RadioStyle::Box);
    const TokenId effFill = props.fill != kInvalidToken ? props.fill : (group != nullptr ? group->fill : kInvalidToken);
    const TokenId effTextColor =
        props.textColor != kInvalidToken ? props.textColor : (group != nullptr ? group->textColor : kInvalidToken);

    auto v = std::make_shared<RadioVisual>();
    v->label = std::wstring(props.label);
    v->font = fontOf(effSize);
    v->size = Tok::number(Tk::kRadioSize) * scaleOf(effSize);
    v->gap = Tok::number(Tk::kCheckboxGap);
    v->borderWidth = Tok::number(Tk::kBorderWidth);
    v->checked = checked;
    v->checkT = UseSpringFloat(checked ? 1.f : 0.f, SpringSpec::bouncy());
    auto selfNode = UseMemo<std::shared_ptr<NodeRef>>(0u, [] { return std::make_shared<NodeRef>(); });
    v->disabled = disabled;
    v->bordered = effBorder;
    v->asButton = effStyle == RadioStyle::Button;
    v->buttonCorners = segmentCorners(Tok::number(Tk::kButtonRadius), seg);
    v->fill = effFill;
    v->textColor = effTextColor;
    v->padX = effSize == ControlSize::Sm ? Tok::number(Tk::kControlPaddingXSm)
            : effSize == ControlSize::Lg ? Tok::number(Tk::kControlPaddingXLg)
                                         : Tok::number(Tk::kSpaceSm);
    v->height = Tok::number(effSize == ControlSize::Sm   ? Tk::kControlHeightSm
                            : effSize == ControlSize::Lg ? Tk::kControlHeightLg
                                                         : Tk::kControlHeightMd);

    std::function<void()> onChange = grouped ? nullptr : props.onChange;
    auto toggle = [grouped, value, groupValue, groupChange, onChange] {
        if (!grouped) {
            if (onChange) onChange();
            return;
        }
        if (value == groupValue) return;
        if (groupChange) groupChange(value);
    };

    applyCursor(m, disabled);
    m.hitSlopSize(kHitSlop);
    if (v->asButton && seg && !seg->isFirst) {
        const float bw = v->borderWidth;
        if (seg->vertical) m.margin(Edges{ 0.f, -bw, 0.f, 0.f });
        else m.margin(Edges{ -bw, 0.f, 0.f, 0.f });
    }

    // 漫游焦点：若组内已有有效选中项则仅选中项可 Tab 停驻，否则首个可用项可 Tab 停驻；方向键统一切换并转移焦点
    bool tabStop = !disabled;
    if (grouped && nav != nullptr && !disabled) {
        const bool hadEntry = !nav->items.empty();
        if (checked) {
            tabStop = true;
        } else if (nav->allowFallback) {
            tabStop = !hadEntry && !nav->anyChecked;
        } else {
            tabStop = false;
        }
    }

    Semantics sem;
    sem.role = Role::Radio;
    sem.label = std::wstring(props.label);
    sem.checked = checked;
    sem.selectable = true;
    sem.selected = checked;
    sem.disabled = disabled;
    if (!disabled) {
        sem.invoke = toggle;
        sem.select = toggle;
    }

    EventFn baseHandler = toggleHandler(toggle);
    EventFn fullHandler = [nav, value, selfNode, baseHandler = std::move(baseHandler)](Event& e) -> bool {
        if (nav != nullptr && e.type == EventType::KeyDown &&
            (e.vk == Key::kLeft || e.vk == Key::kUp || e.vk == Key::kRight || e.vk == Key::kDown)) {
            const int n = static_cast<int>(nav->items.size());
            if (n > 1) {
                int cur = -1;
                for (int i = 0; i < n; ++i) {
                    if (nav->items[static_cast<size_t>(i)].value == value) {
                        cur = i;
                        break;
                    }
                }
                if (cur >= 0) {
                    const int dir = (e.vk == Key::kRight || e.vk == Key::kDown) ? 1 : -1;
                    const int nextIdx = (cur + dir + n) % n;
                    const RadioNavEntry& target = nav->items[static_cast<size_t>(nextIdx)];
                    if (target.activate) target.activate();
                    if (target.ref.valid()) {
                        const NodeRef targetRef = target.ref;
                        postDelayed(0.0, [targetRef] { requestFocus(targetRef, true); });
                    }
                    e.stop();
                    return true;
                }
            }
        }
        const bool handled = baseHandler(e);
        if (handled && e.type == EventType::PointerUp && e.button == 0 && e.insideBounds()) {
            postDelayed(0.0, [selfNode] {
                if (selfNode && selfNode->valid()) requestFocus(*selfNode, false);
            });
        }
        return handled;
    };

    EmitSpec spec;
    spec.kind = ComponentKind::Radio;
    spec.visual = v;
    spec.measure = measureRadio;
    spec.draw = drawRadio;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = tabStop;
    spec.hitSlop = kHitSlop;
    spec.onEvent = disabledGuard(disabled, std::move(fullHandler));
    spec.semantics = &sem;
    const NodeRef ref = Emit(spec, m);
    *selfNode = ref;
    if (grouped && nav != nullptr && !disabled) {
        nav->items.push_back(RadioNavEntry{ ref, value, checked, toggle });
        if (checked) nav->anyChecked = true;
    }
}

void Switch(const SwitchProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);
    const float scale = scaleOf(effSize);

    auto v = std::make_shared<SwitchVisual>();
    v->height = Tok::number(Tk::kSwitchHeight) * scale;
    v->knob = Tok::number(Tk::kSwitchKnob) * scale;
    v->gap = Tok::number(Tk::kSpaceSm);
    v->activeText = std::wstring(props.activeText);
    v->inactiveText = std::wstring(props.inactiveText);
    v->inlinePrompt = props.inlinePrompt;
    v->loading = props.loading;
    v->checked = props.checked;
    v->disabled = disabled;
    const bool interactive = !disabled && !props.loading;
    v->inlineFont = Tok::font(Tk::kFontBase);
    v->inlineFont.size = effSize == ControlSize::Sm ? 9.5f : (effSize == ControlSize::Lg ? 12.5f : 11.f);
    v->inlineFont.lineHeight = 0.f;
    v->labelFont = fontOf(effSize);
    v->activeIcon = std::wstring(props.activeIcon);
    v->inactiveIcon = std::wstring(props.inactiveIcon);
    v->iconSize = v->knob * kKnobIconRatio;
    v->activeColor = props.activeColor;
    v->inactiveColor = props.inactiveColor;
    v->borderColor = props.borderColor;

    const float baseWidth = props.width > 0.f ? props.width : Tok::number(Tk::kSwitchWidth) * scale;
    if (props.inlinePrompt) {
        const float textW = std::max(measureText(v->activeText, v->inlineFont, kInfinity, false).w,
                                     measureText(v->inactiveText, v->inlineFont, kInfinity, false).w);
        const float extra = textW > 0.f ? textW + Tok::number(Tk::kSpaceSm) : 0.f;
        v->width = std::max(baseWidth, Tok::number(Tk::kSwitchWidth) * scale + extra);
    } else {
        v->width = baseWidth;
        v->dualExternalLabels = !v->activeText.empty() && !v->inactiveText.empty();
        if (v->dualExternalLabels) {
            v->leftLabelW = measureText(v->inactiveText, v->labelFont, kInfinity, false).w;
            v->rightLabelW = measureText(v->activeText, v->labelFont, kInfinity, false).w;
        } else {
            v->rightLabelW = std::max(measureText(v->activeText, v->labelFont, kInfinity, false).w,
                                      measureText(v->inactiveText, v->labelFont, kInfinity, false).w);
        }
    }

    const float target = props.checked ? 1.f : 0.f;
    v->knobT = UseSpringFloat(target, SpringSpec::snappy());

    std::function<void(bool)> onChange = props.onChange;
    const std::function<bool(bool)> beforeChange = props.beforeChange;
    const bool checked = props.checked;
    auto toggle = [onChange, beforeChange, checked] {
        const bool next = !checked;
        if (beforeChange && !beforeChange(next)) return;
        if (onChange) onChange(next);
    };

    applyCursor(m, !interactive);
    m.hitSlopSize(kHitSlop);

    Semantics sem;
    sem.role = Role::Switch;
    if (!props.ariaLabel.empty()) sem.label = std::wstring(props.ariaLabel);
    else sem.label = checked ? v->activeText : v->inactiveText;
    sem.checked = checked;
    sem.disabled = !interactive;
    if (interactive) sem.invoke = toggle;

    EmitSpec spec;
    spec.kind = ComponentKind::Switch;
    spec.visual = v;
    spec.measure = measureSwitch;
    spec.draw = drawSwitch;
    spec.interactionPaint = interactive ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
    spec.focusable = interactive;
    spec.hitSlop = kHitSlop;
    spec.onEvent = disabledGuard(!interactive, toggleHandler(toggle));
    spec.semantics = &sem;
    Emit(spec, m);
}

namespace {

void emitCheckboxOptions(const CheckboxGroupProps& props) {
    if (!props.options) return;
    const size_t n = props.options->size();
    const bool vertical = props.direction == Orientation::Vertical;
    for (size_t i = 0; i < n; ++i) {
        const ToggleOption& option = (*props.options)[i];
        const ButtonSegmentInfo seg{ i == 0, i + 1 == n, vertical };
        Key(hashOptionValue(option.value), [&] {
            Provide<ButtonSegmentInfo>(seg, [&] {
                Checkbox(CheckboxProps{ .checked = false,
                                        .disabled = option.disabled,
                                        .label = option.label,
                                        .value = option.value,
                                        .size = props.size,
                                        .border = props.border,
                                        .style = props.style,
                                        .fill = props.fill,
                                        .textColor = props.textColor });
            });
        });
    }
}

void emitRadioOptions(const RadioGroupProps& props) {
    if (!props.options) return;
    const size_t n = props.options->size();
    const bool vertical = props.direction == Orientation::Vertical;
    for (size_t i = 0; i < n; ++i) {
        const ToggleOption& option = (*props.options)[i];
        const ButtonSegmentInfo seg{ i == 0, i + 1 == n, vertical };
        Key(hashOptionValue(option.value), [&] {
            Provide<ButtonSegmentInfo>(seg, [&] {
                Radio(RadioProps{ .checked = false,
                                  .disabled = option.disabled,
                                  .label = option.label,
                                  .value = option.value,
                                  .size = props.size,
                                  .border = props.border,
                                  .style = props.style,
                                  .fill = props.fill,
                                  .textColor = props.textColor });
            });
        });
    }
}

}  // namespace

void CheckboxGroup(const CheckboxGroupProps& props, Modifier m, Slot content) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    CheckboxGroupProps resolved = props;
    resolved.disabled = props.disabled || formStatus.disabled;
    resolved.size = effectiveFormSize(props.size, formStatus);

    if ((m.set & kModGap) == 0) {
        m.gapSize(resolved.style == CheckboxStyle::Button ? 0.f : Tok::number(Tk::kSpaceSm));
    }
    if ((m.set & kModAlign) == 0) {
        m.alignItems(resolved.direction == Orientation::Vertical ? Align::Start : Align::Center);
    }

    Semantics sem;
    sem.role = Role::Group;
    sem.disabled = resolved.disabled;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = resolved.direction == Orientation::Vertical ? LayoutKind::Column : LayoutKind::Row;
    spec.semantics = &sem;
    Provide<CheckboxGroupContext>(resolved, [&] {
        Emit(spec, std::move(m), [&] {
            emitCheckboxOptions(resolved);
            if (content) content();
        });
    });
}

void RadioGroup(const RadioGroupProps& props, Modifier m, Slot content) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    RadioGroupProps resolved = props;
    resolved.disabled = props.disabled || formStatus.disabled;
    resolved.size = effectiveFormSize(props.size, formStatus);

    auto& nav = UseMemo<RadioGroupNav>(0u, [] { return RadioGroupNav{}; });
    State<bool> prevAnyChecked = UseState<bool>(false);
    nav.items.clear();
    nav.allowFallback = resolved.value.empty() || !prevAnyChecked.get();
    nav.anyChecked = false;

    if ((m.set & kModGap) == 0) {
        m.gapSize(resolved.style == RadioStyle::Button ? 0.f : Tok::number(Tk::kSpaceSm));
    }
    if ((m.set & kModAlign) == 0) {
        m.alignItems(resolved.direction == Orientation::Vertical ? Align::Start : Align::Center);
    }

    Semantics sem;
    sem.role = Role::Group;
    sem.disabled = resolved.disabled;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = resolved.direction == Orientation::Vertical ? LayoutKind::Column : LayoutKind::Row;
    spec.semantics = &sem;
    Provide<RadioGroupNav>(nav, [&] {
        Provide<RadioGroupContext>(resolved, [&] {
            Emit(spec, std::move(m), [&] {
                emitRadioOptions(resolved);
                if (content) content();
            });
        });
    });
    if (nav.anyChecked != prevAnyChecked.peek()) {
        prevAnyChecked.set(nav.anyChecked);
    }
}

}  // namespace el::ui
