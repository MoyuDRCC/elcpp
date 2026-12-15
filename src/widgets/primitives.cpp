// 原语实现：Text / Icon / PaintBox / 四种容器（布局由内核完成，这里只提供测量与绘制）。
#include "el/widgets/primitives.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace el::ui {
namespace {

// ---- Text ----
struct TextVisual : VisualBase {
    std::wstring text;
    FontSpec font;
    Color color;

    Align align = Align::Start;
    bool wrap = true;
    bool ellipsis = false;
    bool selectable = false;
    bool strikethrough = false;
    int maxLines = 0;    // >1 时按行数裁剪，末行以 … 收尾
};

// 行高：显式 lineHeight 优先，否则用实测高度摊到行数上（多行裁剪与选区几何共用）
float lineHeightOf(const TextMetrics& m, const FontSpec& font) {
    if (font.lineHeight > 0.f) return font.lineHeight;
    return m.lineCount > 0 ? m.height / static_cast<float>(m.lineCount) : m.height;
}

// 多行省略：先按末行位置粗切，再逐字回退到 … 能塞进末行（17 §1）
std::wstring clampToLines(const std::wstring& text, const FontSpec& font, float width, int maxLines) {
    const TextMetrics full = shaper().measure(text, font, width, true);
    if (full.lineCount <= maxLines) return text;
    const float lineH = lineHeightOf(full, font);
    int cut = static_cast<int>(text.size());
    if (const TextLayout* layout = shaper().layout(text, font, width, true, false)) {
        cut = shaper().hitTest(*layout, Point{ width, static_cast<float>(maxLines) * lineH - lineH * 0.5f });
    }
    cut = std::clamp(cut, 0, static_cast<int>(text.size()));
    std::wstring out = text.substr(0, static_cast<size_t>(cut));
    while (!out.empty() && shaper().measure(out + L"…", font, width, true).lineCount > maxLines) {
        out.pop_back();
        while (!out.empty() && out.back() == L' ') out.pop_back();
    }
    return out + L"…";
}

// 本帧实际绘制的文本与排版：绘制、命中、复制共用同一份几何
struct TextRun {
    std::wstring shown;
    const TextLayout* layout = nullptr;
    float x = 0.f, y = 0.f;
};

TextRun makeRun(const TextVisual& v) {
    TextRun run;
    const float width = v.content.w;
    run.shown = (v.maxLines > 1 && v.wrap) ? clampToLines(v.text, v.font, width, v.maxLines) : v.text;
    run.layout = shaper().layout(run.shown, v.font, (v.wrap || v.ellipsis) ? width + 0.5f : kInfinity, v.wrap,
                                v.ellipsis);
    if (!run.layout) return run;
    run.x = v.content.x;
    if (v.align == Align::Center) run.x = v.content.x + (width - run.layout->width()) * 0.5f;
    else if (v.align == Align::End) run.x = v.content.right() - run.layout->width();
    const bool centerV = (run.layout->height() < v.content.h) || (v.content.h > 0.f && run.layout->lineCount() <= 1);
    run.y = v.content.y + (centerV ? (v.content.h - run.layout->height()) * 0.5f : 0.f);
    return run;
}

Size measureTextVisual(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const TextVisual*>(raw);
    if (v.text.empty()) return { 0.f, v.font.lineHeight > 0.f ? v.font.lineHeight : v.font.size };
    const TextMetrics m = shaper().measure(v.text, v.font, v.wrap ? c.maxW : kInfinity, v.wrap);
    float h = m.height;
    if (v.maxLines > 1 && v.wrap) h = std::min(h, lineHeightOf(m, v.font) * static_cast<float>(v.maxLines));
    return { m.width, h };
}

void drawTextVisual(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TextVisual*>(raw);
    if (!v.selectable && !v.strikethrough && !(v.maxLines > 1 && v.wrap)) {
        paintText(c, v.text, v.font, v.content, v.color, v.align, v.wrap, v.ellipsis);
        return;
    }
    const TextRun run = makeRun(v);
    if (!run.layout) return;
    const float rx = std::floor(run.x);
    const float ry = std::floor(run.y);
    c.drawText(*run.layout, Point{ rx, ry }, v.color);
    if (v.strikethrough && !run.shown.empty()) {
        for (const Rect& r : shaper().selectionRects(*run.layout, 0, static_cast<int>(run.shown.size()))) {
            if (r.w <= 0.5f || r.h <= 0.5f) continue;
            const float sy = std::floor(ry + r.y + r.h * 0.54f) + 0.5f;
            c.drawLine(Point{ rx + r.x, sy }, Point{ rx + r.right(), sy }, v.color, 1.f);
        }
    }
}

// ---- 文本跨度服务（05 §6）：把 TextVisual 的排版交给核心的选择层 ----

// 命中：点落在这段文本的矩形里才回字符索引（否则让核心继续找别的节点）
bool spanHitIndex(void*, const void* raw, Point windowPos, int* index) {
    const auto& v = *static_cast<const TextVisual*>(raw);
    if (v.text.empty()) return false;
    // 纵向留一点余量：行高比字号大时，点在行距上仍算命中这一行
    const float slack = 2.f;
    if (windowPos.x < v.content.x - slack || windowPos.x > v.content.right() + slack) return false;
    if (windowPos.y < v.content.y - slack || windowPos.y > v.content.bottom() + slack) return false;
    const TextRun run = makeRun(v);
    if (!run.layout) return false;
    *index = shaper().hitTest(*run.layout, Point{ windowPos.x - run.x, windowPos.y - run.y });
    return true;
}

bool spanSelectable(void*, const void* raw) {
    return static_cast<const TextVisual*>(raw)->selectable;
}

bool spanTextOf(void*, const void* raw, std::wstring* out) {
    const TextRun run = makeRun(*static_cast<const TextVisual*>(raw));
    *out = run.shown;
    return !out->empty();
}

void spanHighlight(void*, const void* raw, int from, int to, Canvas& c) {
    const auto& v = *static_cast<const TextVisual*>(raw);
    const TextRun run = makeRun(v);
    if (!run.layout) return;
    const int size = static_cast<int>(run.shown.size());
    const int lo = std::clamp(std::min(from, to), 0, size);
    const int hi = std::clamp(std::max(from, to), 0, size);
    if (lo == hi) return;
    for (const Rect& r : shaper().selectionRects(*run.layout, lo, hi)) {
        c.fillRect(Rect{ run.x + r.x, run.y + r.y, r.w, r.h }, Tok::color(Tk::kColorSelectionBg));
    }
}

// 首次绘制文本时注册一次：核心的选择层靠这三个回调认识文本
void ensureTextSpanHost() {
    static const bool once = [] {
        TextSpanHost host;
        host.hitIndex = &spanHitIndex;
        host.textOf = &spanTextOf;
        host.highlight = &spanHighlight;
        host.selectable = &spanSelectable;
        setTextSpanHost(host);
        return true;
    }();
    (void)once;
}

// ---- Icon ----
struct IconVisual : VisualBase {
    std::wstring name;
    float size = 20.f;
    Color color;
    Color secondaryColor = Color(0u);
    IconStyle style = IconStyle::Outline;
    bool animated = false;
    float animProgress = -1.f;
    std::shared_ptr<IconMotionState> motion;
};

Size measureIcon(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const IconVisual*>(raw);
    return { v.size, v.size };
}

void drawIcon(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const IconVisual*>(raw);
    float anim = 0.f;
    bool returning = false;
    if (v.animProgress >= 0.f) {
        anim = std::clamp(v.animProgress, 0.f, 1.f);
    } else if (v.animated && v.motion) {
        const bool hovered = (v.state & kHover) != 0 && (v.state & kDisabled) == 0;
        advanceIconMotion(*v.motion, hovered);
        anim = v.motion->progress;
        returning = v.motion->returning;
    }
    SvgRef svg{ v.name.c_str(), v.style, v.secondaryColor, anim, returning };
    const float side = std::min(v.content.w, v.content.h);
    const Rect dst{ v.content.x + (v.content.w - side) * 0.5f,
                    v.content.y + (v.content.h - side) * 0.5f, side, side };
    c.drawSvg(svg, dst, v.color);
}

// ---- PaintBox ----

struct PaintBoxVisual : VisualBase {
    std::function<Size(const Constraints&)> measure;
    std::function<void(Canvas&, const Rect&)> paint;
};

// 回调报的尺寸必须落在约束内：上界无界时只保下界，越界钳制（02 §2 协议第 1 条）
float clampAxis(float value, float lo, float hi) {
    const float upper = isFinite(hi) ? std::max(lo, hi) : kInfinity;
    return std::clamp(value, lo, upper);
}

Size measurePaintBox(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const PaintBoxVisual*>(raw);
    if (!v.measure) return { 0.f, 0.f };
    const Size s = v.measure(c);
    return { clampAxis(s.w, c.minW, c.maxW), clampAxis(s.h, c.minH, c.maxH) };
}

void drawPaintBox(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PaintBoxVisual*>(raw);
    if (!v.paint) return;
    // 自绘内容裁剪到自身矩形：越界笔画不外溢（与滚动容器同一套 pushClip）
    c.pushClip(v.bounds);
    v.paint(c, v.bounds);
    c.popClip();
}

}  // namespace

void Text(const TextProps& props, Modifier m) {
    ensureTextSpanHost();
    auto visual = std::make_shared<TextVisual>();
    visual->text = std::wstring(props.content);
    visual->font = props.fontSpec ? *props.fontSpec : Tok::font(props.font);
    visual->color = Tok::color(props.color);
    visual->align = props.align;
    visual->wrap = props.wrap && props.maxLines != 1;
    visual->ellipsis = props.ellipsis || props.maxLines == 1;
    visual->selectable = props.selectable;
    visual->strikethrough = props.strikethrough;
    visual->maxLines = std::max(0, props.maxLines);

    // 语义：文本节点只读（19 §4）
    Semantics sem;
    sem.role = Role::Text;
    sem.label = std::wstring(props.content);

    // 文本不吃指针：拖选由框架的选择层统一处理（05 §10），节点本身不参与命中测试，
    // 因此标签不会抢按钮/卡片/表格行的点击
    EmitSpec spec;
    spec.kind = ComponentKind::Text;
    spec.interactionPaint = InteractionPaintPolicy::None;
    spec.visual = visual;
    spec.measure = measureTextVisual;
    spec.draw = drawTextVisual;
    spec.hitTestable = false;
    spec.semantics = &sem;
    Emit(spec, m);
}

void advanceIconMotion(IconMotionState& state, bool active, float enterMs, float exitMs) {
    const double now = animationNowMs();
    if (state.wasActive != active) {
        state.wasActive = active;
        if (active) {
            state.returning = false;
        } else if (state.progress >= 0.95f) {
            state.returning = true;
        }
        state.lastMs = now;
    }
    const float dtMs = state.lastMs > 0.0 ? static_cast<float>(std::clamp(now - state.lastMs, 0.0, 48.0)) : 0.f;
    state.lastMs = now;

    if (active && state.progress < 1.f) {
        state.progress = std::min(1.f, state.progress + dtMs / std::max(1.f, enterMs));
        if (state.progress < 1.f) scheduleRedrawTick(8.0);
        else state.lastMs = 0.0;
    } else if (!active && state.progress > 0.f) {
        state.progress = std::max(0.f, state.progress - dtMs / std::max(1.f, exitMs));
        if (state.progress > 0.f) {
            scheduleRedrawTick(8.0);
        } else {
            state.returning = false;
            state.lastMs = 0.0;
        }
    } else {
        state.lastMs = 0.0;
    }
}

void Icon(const IconProps& props, Modifier m) {
    auto visual = std::make_shared<IconVisual>();
    visual->name = props.name.empty() ? Tok::text(props.icon) : std::wstring(props.name);
    visual->size = props.size > 0.f ? props.size : Tok::number(Tk::kIconMd);
    visual->color = props.customColor.a() > 0 ? props.customColor : Tok::color(props.color);
    visual->style = props.style;
    visual->animated = props.animated;
    visual->animProgress = props.animProgress;
    if (props.animated && props.animProgress < 0.f) {
        visual->motion = UseMemo<std::shared_ptr<IconMotionState>>(
            1u, [] { return std::make_shared<IconMotionState>(); });
    }
    if (props.secondaryColor != kInvalidToken) {
        visual->secondaryColor = Tok::color(props.secondaryColor);
    } else if (props.style == IconStyle::Duotone) {
        const Color backdrop = Tok::color(Tk::kColorBgCard);
        const Color mixed = backdrop.mix(visual->color, 0.4f);
        visual->secondaryColor = Color((visual->color.a() << 24) | (mixed.argb & 0x00FFFFFFu));
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Icon;
    spec.visual = visual;
    spec.measure = measureIcon;
    spec.draw = drawIcon;
    // 开启独立悬停动效且非外部驱动时参与悬停命中，事件返回 false 以免拦截父容器点击
    if (props.animated && props.animProgress < 0.f) {
        spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
        spec.hitTestable = true;
        spec.onEvent = [](Event&) { return false; };
    } else {
        spec.hitTestable = false;  // 图标不参与命中，点击交给父节点（17 §3）
    }
    Emit(spec, m);
}

void PaintBox(const PaintBoxProps& props, Modifier m) {
    auto visual = std::make_shared<PaintBoxVisual>();
    visual->measure = props.measure;
    visual->paint = props.paint;

    EmitSpec spec;
    spec.kind = ComponentKind::PaintBox;   // 独立类型：模板可按它整体替换自绘内容（14 §2）
    spec.interactionPaint = InteractionPaintPolicy::None;
    spec.visual = visual;
    spec.measure = measurePaintBox;
    spec.draw = drawPaintBox;
    spec.hitTestable = false;  // 全透明命中会挡住底下真正可点的兄弟节点；点击交给外层带事件的 Box
    Emit(spec, std::move(m));
}

namespace {

// 容器共用：layout 决定方向，onEvent 为空时不可命中（与无事件的 Box 一致）
NodeRef emitContainer(LayoutKind layout, Modifier m, EventFn onEvent, Slot content) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = layout;
    spec.hitTestable = onEvent != nullptr || content != nullptr;
    spec.onEvent = std::move(onEvent);
    return Emit(spec, m, std::move(content));
}

}  // namespace

NodeRef Row(Modifier m, Slot content) {
    return emitContainer(LayoutKind::Row, m, nullptr, std::move(content));
}

NodeRef Row(Modifier m, EventFn onEvent, Slot content) {
    return emitContainer(LayoutKind::Row, m, std::move(onEvent), std::move(content));
}

NodeRef Column(Modifier m, Slot content) {
    return emitContainer(LayoutKind::Column, m, nullptr, std::move(content));
}

NodeRef Column(Modifier m, EventFn onEvent, Slot content) {
    return emitContainer(LayoutKind::Column, m, std::move(onEvent), std::move(content));
}

NodeRef Stack(Modifier m, Slot content) {
    return emitContainer(LayoutKind::Stack, m, nullptr, std::move(content));
}

NodeRef Stack(Modifier m, EventFn onEvent, Slot content) {
    return emitContainer(LayoutKind::Stack, m, std::move(onEvent), std::move(content));
}

NodeRef WorldBox(Modifier m, Slot content) {
    return emitContainer(LayoutKind::World, m, nullptr, std::move(content));
}

void Grid(const GridProps& props, Modifier m, Slot content) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Grid;
    spec.grid.tracks = props.tracks;
    spec.grid.count = props.count;
    spec.grid.gap = props.gap;
    Emit(spec, m, std::move(content));
}

NodeRef Scroll(ScrollProps props, Modifier m, Slot content) {
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Scroll;
    spec.scroll.axis = props.axis;
    spec.scroll.offset = props.offset;
    spec.scroll.contentExtent = props.contentExtent;
    spec.scroll.onScroll = std::move(props.onScroll);
    spec.scroll.showBar = props.showBar;
    spec.scroll.barOpacity = props.barOpacity;
    spec.scroll.gutter = props.gutter;
    spec.scroll.bothAxes = props.bothAxes;
    spec.scroll.offsetX = props.offsetX;
    spec.scroll.contentExtentX = props.contentExtentX;
    spec.scroll.onScrollX = std::move(props.onScrollX);
    spec.scroll.onOffsetObserved = std::move(props.onOffsetObserved);
    return Emit(spec, m, std::move(content));
}

}  // namespace el::ui