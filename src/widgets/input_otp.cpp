// InputOTP 实现：整块一个自绘节点，支持多种视觉变体、分隔符、校验器、IME 定位与表单状态继承。
#include "el/widgets/input_otp.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/form.h"
#include "el/widgets/interaction.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <memory>
#include <utility>

namespace el::ui {
namespace {

struct OtpState {
    int caret = 0;
    std::wstring composition;
};

struct OtpVisual : VisualBase {
    std::wstring value;
    std::wstring composition;
    int length = 6;
    int caret = 0;
    bool mask = false;
    bool disabled = false;
    bool readonly = false;
    bool invalid = false;
    InputOtpType type = InputOtpType::Outlined;
    std::vector<std::wstring> separators;  // length - 1 项
    std::vector<float> cellXs;             // 每格相对 bounds.x 的起始 X
    float cellW = 0.f;
    float cellH = 0.f;
    float gap = 0.f;
    float radius = 0.f;
    float borderW = 1.f;
    float focusBorderW = 1.f;
    float totalW = 0.f;
    FontSpec font;
    FontSpec sepFont;
    Color bg;
    Color filledBg;
    Color hoverBg;
    Color border;
    Color hoverBorder;
    Color focusBorder;
    Color invalidBorder;
    Color textColor;
    Color sepColor;
    Color caretColor;
    Color disabledBg;
    Color disabledText;
};

void computeCellLayout(OtpVisual& v) {
    v.cellXs.clear();
    const int n = std::max(0, v.length);
    v.cellXs.reserve(static_cast<size_t>(n));
    float x = 0.f;
    for (int i = 0; i < n; ++i) {
        v.cellXs.push_back(x);
        x += v.cellW;
        if (i + 1 < n) {
            const std::wstring& sep = (static_cast<size_t>(i) < v.separators.size()) ? v.separators[i] : std::wstring{};
            if (!sep.empty()) {
                const float sw = measureText(sep, v.sepFont, kInfinity, false).w;
                x += v.gap + sw + v.gap;
            } else {
                x += v.gap;
            }
        }
    }
    v.totalW = x;
}

Size measureOtp(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const OtpVisual*>(raw);
    return { v.totalW, v.cellH };
}

std::wstring cellGlyph(const OtpVisual& v, int index) {
    if (index < 0 || index >= static_cast<int>(v.value.size())) return std::wstring{};
    return std::wstring(1, v.mask ? L'\u2022' : v.value[static_cast<size_t>(index)]);
}

void drawOtp(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const OtpVisual*>(raw);
    const bool focused = !v.disabled && (v.state & kFocus) != 0;
    const float h = v.disabled ? 0.f : v.hoverT;
    const float f = v.disabled ? 0.f : v.focusT;
    const int activeCell = v.length > 0 ? std::min(v.caret, v.length - 1) : -1;
    const float top = v.bounds.y + std::max(0.f, (v.bounds.h - v.cellH) * 0.5f);

    for (int i = 0; i < v.length; ++i) {
        const Rect cell{ v.bounds.x + v.cellXs[static_cast<size_t>(i)], top, v.cellW, v.cellH };
        const bool active = focused && i == activeCell;
        const Color activeEdge = v.invalid ? v.invalidBorder : v.focusBorder;
        const Color baseEdge = v.invalid ? v.invalidBorder : v.border.mix(v.hoverBorder, h);

        if (v.type == InputOtpType::Underlined) {
            if (active && f > 0.01f) {
                c.fillRect(Rect{ cell.x, cell.y, cell.w, cell.h }, v.hoverBg.withAlpha(0.35f * f));
            }
            const float bw = active ? v.focusBorderW : v.borderW;
            const Color lineColor = active ? baseEdge.mix(activeEdge, f) : baseEdge;
            c.fillRect(Rect{ cell.x, cell.bottom() - bw, cell.w, bw }, lineColor);
        } else {
            const Color cellBg = v.disabled ? v.disabledBg
                                            : (v.type == InputOtpType::Filled ? v.filledBg.mix(v.bg, active ? f : 0.f) : v.bg);
            c.fillRoundRect(cell, v.radius, cellBg);
            if (v.type == InputOtpType::Outlined || active || v.invalid) {
                const Color stroke = active ? baseEdge.mix(activeEdge, f) : baseEdge;
                const float bw = active ? (v.borderW + (v.focusBorderW - v.borderW) * f) : v.borderW;
                c.strokeRoundRect(cell, v.radius, stroke, bw);
            }
        }

        const std::wstring glyph = cellGlyph(v, i);
        if (!glyph.empty()) {
            paintText(c, glyph, v.font, cell, v.disabled ? v.disabledText : v.textColor, Align::Center, false, false);
        }

        if (i + 1 < v.length && static_cast<size_t>(i) < v.separators.size() && !v.separators[i].empty()) {
            const float nextX = v.bounds.x + v.cellXs[static_cast<size_t>(i + 1)];
            const Rect sepRect{ cell.right(), top, nextX - cell.right(), v.cellH };
            paintText(c, v.separators[i], v.sepFont, sepRect, v.sepColor, Align::Center, false, false);
        }
    }

    const float caretA = caretAlphaNow();
    if (!focused || activeCell < 0 || !v.composition.empty() || caretA <= 0.02f) return;
    const std::wstring glyph = cellGlyph(v, activeCell);
    float cx = v.bounds.x + v.cellXs[static_cast<size_t>(activeCell)] + v.cellW * 0.5f;
    if (!glyph.empty()) {
        const float glyphW = measureText(glyph, v.font, kInfinity, false).w;
        cx += glyphW * 0.5f + 2.f;
    }
    const float caretH = std::min(v.cellH * 0.5f, v.font.size * 1.4f);
    c.fillRoundRect(Rect{ cx, top + (v.cellH - caretH) * 0.5f, 1.5f, caretH }, 0.75f,
                    v.caretColor.withAlpha(caretA));
}

struct OtpContext {
    int length = 6;
    std::wstring value;
    std::function<void(std::wstring)> onChange;
    std::function<void(std::wstring)> onFinish;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> notifyFormBlur;
    std::function<bool(wchar_t)> validator;
    bool disabled = false;
    bool readonly = false;
    bool mask = false;
    std::vector<float> cellXs;
    float cellW = 32.f;
    float cellH = 32.f;
};

bool validChar(const OtpContext& ctx, wchar_t ch) {
    if (ch < Key::kSpace) return false;
    return ctx.validator ? ctx.validator(ch) : (std::iswalnum(static_cast<wint_t>(ch)) != 0);
}

void syncImeCell(const OtpContext& ctx, const Rect& bounds, int caret) {
    if (ctx.mask || ctx.length <= 0 || ctx.cellXs.empty()) return;
    const int active = std::clamp(caret, 0, ctx.length - 1);
    const float cx = bounds.x + ctx.cellXs[static_cast<size_t>(active)];
    const float top = bounds.y + std::max(0.f, (bounds.h - ctx.cellH) * 0.5f);
    el::setFocusedImeRect(Rect{ cx, top, ctx.cellW, ctx.cellH });
}

void commitOtp(State<OtpState> st, const OtpContext& ctx, std::wstring next, int caret) {
    OtpState s = st.peek();
    s.caret = std::clamp(caret, 0, ctx.length);
    s.composition.clear();
    st.set(std::move(s));
    const bool completed = ctx.length > 0 && static_cast<int>(next.size()) == ctx.length && next != ctx.value;
    if (ctx.onChange) ctx.onChange(next);
    if (completed && ctx.onFinish) ctx.onFinish(next);
}

void insertChar(State<OtpState> st, const OtpContext& ctx, wchar_t ch) {
    if (ctx.disabled || ctx.readonly || ctx.length <= 0) return;
    std::wstring next = ctx.value;
    if (static_cast<int>(next.size()) > ctx.length) next.resize(static_cast<size_t>(ctx.length));
    const int curLen = static_cast<int>(next.size());
    int caret = std::clamp(st.peek().caret, 0, curLen);
    if (caret < curLen) {
        // 落在已有格上优先覆写该格并推进，操作符合验证码格子直觉
        next[static_cast<size_t>(caret)] = ch;
        commitOtp(st, ctx, std::move(next), std::min(caret + 1, ctx.length));
    } else if (curLen < ctx.length) {
        next.push_back(ch);
        commitOtp(st, ctx, std::move(next), curLen + 1);
    } else {
        const int slot = std::min(caret, ctx.length - 1);
        next[static_cast<size_t>(slot)] = ch;
        commitOtp(st, ctx, std::move(next), ctx.length);
    }
}

void fillChars(State<OtpState> st, const OtpContext& ctx, std::wstring_view text) {
    if (ctx.disabled || ctx.readonly || ctx.length <= 0) return;
    std::wstring chars;
    for (wchar_t ch : text) {
        if (validChar(ctx, ch)) chars.push_back(ch);
    }
    if (chars.empty()) return;
    std::wstring next = ctx.value;
    if (static_cast<int>(next.size()) > ctx.length) next.resize(static_cast<size_t>(ctx.length));
    int caret = std::clamp(st.peek().caret, 0, static_cast<int>(next.size()));
    if (caret >= ctx.length) caret = ctx.length - 1;
    for (wchar_t ch : chars) {
        if (caret >= ctx.length) break;
        if (caret < static_cast<int>(next.size())) next[static_cast<size_t>(caret)] = ch;
        else next.push_back(ch);
        ++caret;
    }
    commitOtp(st, ctx, std::move(next), caret);
}

void eraseBefore(State<OtpState> st, const OtpContext& ctx) {
    if (ctx.disabled || ctx.readonly || ctx.value.empty()) return;
    std::wstring next = ctx.value;
    const int curLen = static_cast<int>(next.size());
    const int caret = std::clamp(st.peek().caret, 0, curLen);
    const int index = caret > 0 ? caret - 1 : 0;
    if (index >= curLen) return;
    next.erase(next.begin() + index);
    commitOtp(st, ctx, std::move(next), index);
}

void eraseAt(State<OtpState> st, const OtpContext& ctx) {
    if (ctx.disabled || ctx.readonly) return;
    std::wstring next = ctx.value;
    const int caret = std::clamp(st.peek().caret, 0, static_cast<int>(next.size()));
    if (caret >= static_cast<int>(next.size())) return;
    next.erase(next.begin() + caret);
    commitOtp(st, ctx, std::move(next), caret);
}

void moveCaret(State<OtpState> st, const OtpContext& ctx, int caret) {
    OtpState s = st.peek();
    const int next = std::clamp(caret, 0, static_cast<int>(ctx.value.size()));
    if (next == s.caret) return;
    s.caret = next;
    st.set(std::move(s));
}

EventFn makeOtpHandler(State<OtpState> st, const OtpContext& ctx) {
    return [st, ctx](Event& e) -> bool {
        switch (e.type) {
            case EventType::KeyDown: {
                if (ctx.disabled) return false;
                const int caret = st.peek().caret;
                const int len = static_cast<int>(ctx.value.size());
                switch (e.vk) {
                    case Key::kBack: eraseBefore(st, ctx); break;
                    case Key::kDelete: eraseAt(st, ctx); break;
                    case Key::kLeft:
                    case Key::kUp: moveCaret(st, ctx, caret - 1); break;
                    case Key::kRight:
                    case Key::kDown: moveCaret(st, ctx, caret + 1); break;
                    case Key::kHome: moveCaret(st, ctx, 0); break;
                    case Key::kEnd: moveCaret(st, ctx, len); break;
                    case Key::kC:
                        if (!e.ctrl) return false;
                        if (!ctx.mask && !ctx.value.empty()) platform().setClipboardText(ctx.value);
                        break;
                    case Key::kV:
                        if (!e.ctrl || ctx.readonly) return false;
                        fillChars(st, ctx, platform().clipboardText());
                        break;
                    default: return false;
                }
                syncImeCell(ctx, e.bounds, st.peek().caret);
                e.stop();
                return true;
            }
            case EventType::Char: {
                if (ctx.disabled || ctx.readonly) return false;
                if (!validChar(ctx, e.ch)) return false;
                insertChar(st, ctx, e.ch);
                syncImeCell(ctx, e.bounds, st.peek().caret);
                e.stop();
                return true;
            }
            case EventType::CompositionUpdate:
                if (ctx.disabled || ctx.readonly || ctx.mask) return false;
                st.mutate().composition.assign(e.text != nullptr ? e.text : L"",
                                               static_cast<size_t>(e.text != nullptr ? e.textLength : 0));
                syncImeCell(ctx, e.bounds, st.peek().caret);
                st.touch();
                e.stop();
                return true;
            case EventType::CompositionCommit:
                if (ctx.disabled || ctx.readonly || ctx.mask) return false;
                st.mutate().composition.clear();
                if (e.text != nullptr && e.textLength > 0) {
                    fillChars(st, ctx, std::wstring_view(e.text, static_cast<size_t>(e.textLength)));
                }
                syncImeCell(ctx, e.bounds, st.peek().caret);
                e.stop();
                return true;
            case EventType::PointerDown: {
                if (ctx.disabled || e.button != 0) return false;
                int picked = static_cast<int>(ctx.cellXs.size());
                for (int i = 0; i < static_cast<int>(ctx.cellXs.size()); ++i) {
                    if (e.pos.x <= ctx.cellXs[static_cast<size_t>(i)] + ctx.cellW + 4.f) {
                        picked = i;
                        break;
                    }
                }
                moveCaret(st, ctx, picked);
                syncImeCell(ctx, e.bounds, st.peek().caret);
                e.stop();
                return true;
            }
            case EventType::FocusIn:
                moveCaret(st, ctx, static_cast<int>(ctx.value.size()));
                syncImeCell(ctx, e.bounds, st.peek().caret);
                if (ctx.onFocus) ctx.onFocus();
                return false;
            case EventType::FocusOut:
                st.mutate().composition.clear();
                if (ctx.onBlur) ctx.onBlur();
                if (ctx.notifyFormBlur) ctx.notifyFormBlur();
                return false;
            default: return false;
        }
    };
}

FontSpec otpFontOf(ControlSize size) {
    FontSpec font = Tok::font(Tk::kFontBase);
    switch (size) {
        case ControlSize::Sm: font.size = Tok::number(Tk::kFontSizeBase); break;
        case ControlSize::Lg: font.size = Tok::number(Tk::kFontSizeLg) + 3.f; break;
        default: font.size = Tok::number(Tk::kFontSizeLg); break;
    }
    font.lineHeight = 0.f;
    return font;
}

float cellHeightOf(ControlSize size) {
    switch (size) {
        case ControlSize::Sm: return Tok::number(Tk::kControlHeightSm);
        case ControlSize::Lg: return Tok::number(Tk::kControlHeightLg);
        default: return Tok::number(Tk::kControlHeightMd);
    }
}

}  // namespace

void InputOtp(const InputOtpProps& props, Modifier m) {
    const FormItemStatus formStatus = UseContext<FormItemStatus>();
    const bool disabled = props.disabled || formStatus.disabled;
    const bool invalid = props.invalid || formStatus.invalid;
    const ControlSize effSize = effectiveFormSize(props.size, formStatus);

    State<OtpState> st = UseState<OtpState>(OtpState{});

    const int n = std::max(0, props.length);
    const float cellH = cellHeightOf(effSize);
    const float cellW = props.cellWidth > 0.f ? props.cellWidth : cellH;
    const float gap = Tok::number(Tk::kSpaceSm);

    auto visual = std::make_shared<OtpVisual>();
    visual->value = props.value;
    visual->composition = st.get().composition;
    visual->length = n;
    visual->caret = st.get().caret;
    visual->mask = props.mask;
    visual->disabled = disabled;
    visual->readonly = props.readonly;
    visual->invalid = invalid;
    visual->type = props.type;
    visual->cellW = cellW;
    visual->cellH = cellH;
    visual->gap = gap;
    visual->radius = Tok::number(Tk::kInputRadius);
    visual->borderW = Tok::number(Tk::kInputBorderWidth);
    visual->focusBorderW = Tok::number(Tk::kInputBorderWidthFocus);
    visual->font = otpFontOf(effSize);
    visual->sepFont = Tok::font(Tk::kFontBase);
    visual->sepFont.lineHeight = 0.f;

    if (n > 1) {
        visual->separators.resize(static_cast<size_t>(n - 1));
        for (int i = 0; i < n - 1; ++i) {
            if (props.separatorFn) visual->separators[static_cast<size_t>(i)] = props.separatorFn(i);
            else if (!props.separator.empty()) visual->separators[static_cast<size_t>(i)] = std::wstring(props.separator);
        }
    }
    computeCellLayout(*visual);

    const bool dark = Theme::current().dark();
    const Color bgPage = Tok::color(Tk::kColorBgPage);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color borderBase = Tok::color(Tk::kColorBorderBase);
    visual->bg = dark ? bgPage.mix(bgCard, 0.35f) : bgCard;
    visual->filledBg = Tok::color(Tk::kColorBgHover);
    visual->hoverBg = Tok::color(Tk::kColorBgHover);
    visual->border = borderBase;
    visual->hoverBorder = dark ? borderBase.mix(Color(0xFFFFFFFFu), 0.16f)
                               : borderBase.mix(Color(0xFF000000u), 0.16f);
    visual->focusBorder = Tok::color(Tk::kColorBorderFocus);
    visual->invalidBorder = Tok::color(Tk::kColorDanger);
    visual->textColor = Tok::color(Tk::kColorTextPrimary);
    visual->sepColor = Tok::color(Tk::kColorTextSecondary);
    visual->caretColor = Tok::color(Tk::kColorPrimary);
    visual->disabledBg = bgPage;
    visual->disabledText = Tok::color(Tk::kColorTextDisabled);
    if (disabled) visual->state |= kDisabled;

    OtpContext ctx;
    ctx.length = visual->length;
    ctx.value = props.value;
    ctx.onChange = props.onChange;
    ctx.onFinish = props.onFinish;
    ctx.onFocus = props.onFocus;
    ctx.onBlur = props.onBlur;
    ctx.notifyFormBlur = formStatus.onBlur;
    ctx.validator = props.validator;
    ctx.disabled = disabled;
    ctx.readonly = props.readonly;
    ctx.mask = props.mask;
    ctx.cellXs = visual->cellXs;
    ctx.cellW = cellW;
    ctx.cellH = cellH;

    Semantics sem;
    sem.role = Role::TextBox;
    sem.value = props.mask ? std::wstring(props.value.size(), L'\u2022') : props.value;
    sem.disabled = disabled;
    sem.focusable = !disabled;

    applyCursor(m, disabled, CursorShape::IBeam);
    EmitSpec spec;
    spec.kind = ComponentKind::InputOtp;
    spec.visual = visual;
    spec.measure = measureOtp;
    spec.draw = drawOtp;
    spec.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !disabled;
    spec.textInput = !disabled && !props.readonly && !props.mask;
    spec.customFocusRing = true;
    spec.onEvent = disabledGuard(disabled, makeOtpHandler(st, ctx));
    spec.semantics = &sem;
    Emit(spec, std::move(m));
}

}  // namespace el::ui
