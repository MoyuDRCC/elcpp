// 数学公式声明式组件实现：缓存 CompiledFormula、支持容器宽度约束折行、亮暗主题无缝换色与一键复制。
#include "el/widgets/formula.h"

#include "el/core/theme.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#if defined(EL_HAS_MATH)
#include "el/math/formula.h"
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace el::ui {
#if defined(EL_HAS_MATH)
namespace {

struct FormulaCache {
    uint64_t key = 0;
    std::wstring latex;
    std::wstring uiFontFamily;
    float maxWidth = kInfinity;
    math::CompiledFormula compiled;
};

struct FormulaVisual : VisualBase {
    std::wstring latex;
    bool displayMode = false;
    float fontSize = 14.f;
    bool wrap = true;
    bool fleqn = false;
    bool leqno = false;
    bool copyable = false;
    bool copied = false;
    Align align = Align::Center;
    TokenId colorToken = Tk::kColorTextPrimary;
    Color customColor{ 0u };
    Color customErrorColor{ 0u };
    FontSpec uiFont;
    Semantics sem;
    std::shared_ptr<FormulaCache> cache;
};

uint64_t hashFormulaProps(std::wstring_view latex, bool displayMode, float fontSize, bool wrap,
                          bool fleqn, bool leqno, const FontSpec& uiFont) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    for (wchar_t c : latex) mix(static_cast<uint64_t>(c));
    mix(displayMode ? 1ull : 0ull);
    mix(static_cast<uint64_t>(std::lround(fontSize * 100.f)));
    mix(wrap ? 1ull : 0ull);
    mix(fleqn ? 1ull : 0ull);
    mix(leqno ? 1ull : 0ull);
    if (uiFont.family) {
        for (const wchar_t* p = uiFont.family; *p; ++p) mix(static_cast<uint64_t>(*p));
    }
    mix(static_cast<uint64_t>(uiFont.weight));
    return h;
}

const math::CompiledFormula& ensureCompiled(const FormulaVisual& v, float availW) {
    const float limitW = (v.wrap && availW > 1.f && availW < kInfinity * 0.5f) ? availW : kInfinity;
    const std::wstring_view uiFam = v.uiFont.family ? std::wstring_view(v.uiFont.family) : std::wstring_view{};
    const uint64_t key = hashFormulaProps(v.latex, v.displayMode, v.fontSize, v.wrap, v.fleqn, v.leqno, v.uiFont);

    if (v.cache->key == key && v.cache->latex == v.latex && v.cache->uiFontFamily == uiFam) {
        const bool sameWidth = (std::fabs(v.cache->maxWidth - limitW) < 1.f);
        // 未发生折行且已编译宽度可完全落入当前容器时直接复用，消除行内 measure/draw 宽度差导致的缓存乒乓
        const bool fitsWithoutWrap = (!v.cache->compiled.metrics.wrapped &&
                                      v.cache->compiled.metrics.width <= limitW + 0.5f &&
                                      v.cache->maxWidth >= limitW - 0.5f);
        if (sameWidth || fitsWithoutWrap) {
            return v.cache->compiled;
        }
    }

    math::CompileOptions opt;
    opt.displayMode = v.displayMode;
    opt.baseFontSize = v.fontSize;
    opt.maxWidth = limitW;
    opt.fleqn = v.fleqn;
    opt.leqno = v.leqno;
    opt.shaper = shaperOrNull();
    opt.fallbackUiFont = v.uiFont;

    v.cache->key = key;
    v.cache->latex = v.latex;
    v.cache->uiFontFamily.assign(uiFam.begin(), uiFam.end());
    v.cache->maxWidth = limitW;
    v.cache->compiled = math::compileFormula(v.latex, opt);
    return v.cache->compiled;
}

Size measureFormula(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const FormulaVisual*>(raw);
    const float availW = c.availableWidth(kInfinity);
    const math::CompiledFormula& cf = ensureCompiled(v, availW);
    if (!cf.ok) {
        const std::wstring errLine = L"LaTeX 错误: " + cf.errorMessage + L"  [" + v.latex + L"]";
        const Size s = measureText(errLine, v.uiFont, availW, true);
        return { s.w + 16.f, s.h + 10.f };
    }
    const float padV = v.displayMode ? 8.f : 2.f;
    const float padH = v.displayMode ? 4.f : 1.f;
    const float contentW = cf.metrics.width + padH * 2.f;
    const float outW = (v.displayMode && isFinite(c.maxW)) ? std::max(contentW, c.maxW) : contentW;
    return { outW, std::max(v.fontSize, cf.metrics.totalHeight()) + padV * 2.f };
}

void drawFormula(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const FormulaVisual*>(raw);
    TextShaper* ts = shaperOrNull();
    if (!ts) return;

    const float availW = v.content.w > 1.f ? v.content.w : kInfinity;
    const math::CompiledFormula& cf = ensureCompiled(v, availW);

    const Color textColor = v.customColor.a() > 0 ? v.customColor : Tok::color(v.colorToken);
    const Color errorColor = v.customErrorColor.a() > 0 ? v.customErrorColor : Tok::color(Tk::kColorDanger);

    if (!cf.ok) {
        canvas.fillRoundRect(v.content, 4.f, errorColor.withAlpha(0.10f));
        canvas.strokeRoundRect(v.content, 4.f, errorColor.withAlpha(0.45f), 1.f);
        const std::wstring errLine = L"LaTeX 错误: " + cf.errorMessage + L"  [" + v.latex + L"]";
        paintText(canvas, errLine, v.uiFont, v.content.inset(5.f), errorColor, Align::Start, true, false);
        return;
    }

    if (v.copyable && (v.state & kHover)) {
        canvas.fillRoundRect(v.bounds, 6.f, Tok::color(Tk::kColorBgHover).withAlpha(0.65f));
    }

    const float padV = v.displayMode ? 8.f : 2.f;
    const float padH = v.displayMode ? 4.f : 1.f;
    float x = v.content.x + padH;
    if (v.displayMode && !v.fleqn) {
        if (v.align == Align::Center) {
            x = v.content.x + std::max(padH, (v.content.w - cf.metrics.width) * 0.5f);
        } else if (v.align == Align::End) {
            x = v.content.right() - padH - cf.metrics.width;
        }
    }
    const float y = v.content.y + std::max(padV, (v.content.h - cf.metrics.totalHeight()) * 0.5f);

    math::paintFormula(canvas, *ts, cf, Point{ x, y }, textColor, v.uiFont);

    if (v.copyable && v.copied) {
        const Rect badge{ v.bounds.right() - 52.f, v.bounds.y + 4.f, 48.f, 18.f };
        canvas.fillRoundRect(badge, 4.f, Tok::color(Tk::kColorSuccess).withAlpha(0.16f));
        FontSpec bf = v.uiFont;
        bf.size = 11.f;
        paintText(canvas, L"已复制", bf, badge, Tok::color(Tk::kColorSuccess), Align::Center, false, false);
    }
}

}  // namespace

void Formula(const FormulaProps& props, Modifier m) {
    auto cache = UseMemo<std::shared_ptr<FormulaCache>>(0x4B61546558ull, [] {
        return std::make_shared<FormulaCache>();
    });
    auto copied = UseState<bool>(false);

    auto v = std::make_shared<FormulaVisual>();
    v->latex.assign(props.latex.begin(), props.latex.end());
    v->displayMode = props.displayMode;
    v->uiFont = Tok::font(Tk::kFontBase);
    v->fontSize = props.fontSize > 0.f ? props.fontSize : v->uiFont.size;
    v->wrap = props.wrap;
    v->fleqn = props.fleqn;
    v->leqno = props.leqno;
    v->copyable = props.copyable;
    v->copied = copied.get();
    v->align = props.align;
    v->colorToken = props.color;
    v->customColor = props.customColor;
    v->customErrorColor = props.errorColor;
    v->cache = cache;
    v->sem.role = Role::Text;
    v->sem.label = v->latex;

    EmitSpec spec;
    spec.kind = ComponentKind::Formula;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.visual = v;
    spec.measure = measureFormula;
    spec.draw = drawFormula;
    spec.hitTestable = props.copyable;
    spec.semantics = &v->sem;

    if (props.copyable) {
        const std::wstring rawLatex = v->latex;
        spec.onEvent = [rawLatex, copied](Event& e) mutable -> bool {
            if (e.type == EventType::PointerDown && e.button == 0) {
                if (Platform* p = platformOrNull()) {
                    p->setClipboardText(rawLatex);
                }
                copied.set(true);
                postDelayed(1.2, [copied]() mutable { copied.set(false); });
                e.stop();
                return true;
            }
            return false;
        };
    }

    if (props.copyable && !(m.set & kModCursor)) {
        m.cursorShape(CursorShape::Hand);
    }

    Emit(spec, m);
}
#else
void Formula(const FormulaProps& props, Modifier m) {
    Text({ .content = props.latex, .color = props.color, .wrap = props.wrap }, m);
}
#endif

void FormulaUtf8(std::string_view latexUtf8, bool displayMode, Modifier m) {
    const std::wstring wide = el::detail::utf8ToWide(latexUtf8);
    Formula(FormulaProps{ .latex = wide, .displayMode = displayMode }, m);
}

}  // namespace el::ui
