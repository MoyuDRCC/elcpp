// Collapse / CollapseItem 实现：折叠状态、展开高度动画与箭头旋转。
#include "el/widgets/collapse.h"

#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace el::ui {
namespace {

// 主题表还没有折叠面板条目，几何细节集中在这里
constexpr float kHeaderHeight = 44.f;   // 标题行高度
constexpr float kArrowSize = 12.f;      // 箭头图标边长
constexpr float kArrowMaxAngle = 90.f;  // 展开时箭头从右指转到下指

// 折叠组与项之间的私有契约：项从上下文读开合状态，组件之间不传指针
struct CollapseCtx {
    std::function<bool(std::wstring_view)> isOpen;
    std::function<void(std::wstring_view)> toggle;
};

// 组只画顶边：每项自己画底边，合起来正好是"项与项之间一条线"
struct CollapseRootVisual : VisualBase {
    Color line;
};

void drawCollapseRoot(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CollapseRootVisual*>(raw);
    c.fillRect(Rect{ v.bounds.x, v.bounds.y, v.bounds.w, Tok::number(Tk::kBorderWidth) }, v.line);
}

struct CollapseItemVisual : VisualBase {
    Color line;
};

void drawCollapseItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CollapseItemVisual*>(raw);
    const float thickness = Tok::number(Tk::kBorderWidth);
    c.fillRect(Rect{ v.bounds.x, v.bounds.bottom() - thickness, v.bounds.w, thickness }, v.line);
}

// 标题行整块自绘：悬停底色、标题与旋转箭头在同一节点里，命中区就是整行
struct CollapseHeaderVisual : VisualBase {
    std::wstring title;
    std::wstring iconName;
    FontSpec font;
    float arrow = 0.f;   // 0 = 收起，1 = 展开
    float padX = 16.f;
    bool disabled = false;
    Color fg;
    Color hoverBg;
    Color arrowFg;
};

Size measureCollapseHeader(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CollapseHeaderVisual*>(raw);
    return { v.padX * 2.f, kHeaderHeight };
}

// 绕中心旋转：[m11 m12; m21 m22; dx dy]
Mat3x2 rotateAbout(Point center, float degrees) {
    const float rad = degrees * 3.14159265f / 180.f;
    const float cs = std::cos(rad);
    const float sn = std::sin(rad);
    Mat3x2 m;
    m.m11 = cs;
    m.m12 = sn;
    m.m21 = -sn;
    m.m22 = cs;
    m.dx = center.x - (cs * center.x - sn * center.y);
    m.dy = center.y - (sn * center.x + cs * center.y);
    return m;
}

void drawCollapseHeader(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CollapseHeaderVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    if (h > 0.01f) {
        c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(h * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }

    const Rect arrowBox{ v.bounds.right() - v.padX - kArrowSize, v.bounds.y + (v.bounds.h - kArrowSize) * 0.5f,
                         kArrowSize, kArrowSize };
    const Rect textRect{ v.bounds.x + v.padX, v.bounds.y,
                         std::max(0.f, v.bounds.w - v.padX * 2.f - kArrowSize - Tok::number(Tk::kSpaceSm)),
                         v.bounds.h };
    paintText(c, v.title, v.font, textRect, v.fg, Align::Start, false, true);

    c.pushTransform(rotateAbout(arrowBox.center(), kArrowMaxAngle * v.arrow));
    c.drawSvg(SvgRef{ v.iconName.c_str() }, arrowBox, v.arrowFg);
    c.popTransform();
}

// 展开集合的唯一变更规则：手风琴只留一项，其余按需增删
std::vector<std::wstring> toggled(const std::vector<std::wstring>& current, const std::wstring& value,
                                  bool accordion) {
    const auto it = std::find(current.begin(), current.end(), value);
    const bool open = it != current.end();
    if (accordion) return open ? std::vector<std::wstring>{} : std::vector<std::wstring>{ value };
    std::vector<std::wstring> next = current;
    if (open) next.erase(next.begin() + (it - current.begin()));
    else next.push_back(value);
    return next;
}

}  // namespace

void Collapse(const CollapseProps& props, Modifier m, Slot content) {
    auto internal = UseState<std::vector<std::wstring>>(props.defaultValues ? *props.defaultValues
                                                                          : std::vector<std::wstring>{});

    // 组合期读：受控取 props，非受控取内部状态
    const auto isOpen = [values = props.values, internal](std::wstring_view value) {
        const std::vector<std::wstring>& list = values ? *values : internal.get();
        return std::find(list.begin(), list.end(), value) != list.end();
    };

    // 事件回调活得比本帧长：受控时按值快照集合，非受控时只捕获状态句柄
    CollapseCtx ctx;
    ctx.isOpen = isOpen;
    if (props.values) {
        ctx.toggle = [snapshot = *props.values, accordion = props.accordion,
                      before = props.beforeCollapse,
                      onChange = props.onChange](std::wstring_view value) mutable {
            if (before && !before(value)) return;
            snapshot = toggled(snapshot, std::wstring(value), accordion);
            if (onChange) onChange(snapshot);
        };
    } else {
        ctx.toggle = [internal, accordion = props.accordion, before = props.beforeCollapse,
                      onChange = props.onChange](std::wstring_view value) {
            if (before && !before(value)) return;
            std::vector<std::wstring> next = toggled(internal.peek(), std::wstring(value), accordion);
            internal.set(next);
            if (onChange) onChange(next);
        };
    }

    auto root = std::make_shared<CollapseRootVisual>();
    root->line = Tok::color(Tk::kColorBorderLight);

    EmitSpec spec;
    spec.kind = ComponentKind::Collapse;
    spec.layout = LayoutKind::Column;
    spec.visual = root;
    spec.draw = drawCollapseRoot;
    spec.hitTestable = false;
    Emit(spec, std::move(m), [&] {
        Provide(ctx, [&] {
            if (content) content();
        });
    });
}

void CollapseItem(const CollapseItemProps& props, Modifier m, Slot content) {
    const CollapseCtx& ctx = UseContext<CollapseCtx>();
    const std::wstring value(props.value);
    const bool disabled = props.disabled;
    const bool open = ctx.isOpen ? ctx.isOpen(value) : false;

    // 展开高度取内容节点的上一帧布局高度：内容由调用方组合，只有布局后才知道多高。
    // 量到新高度时补一帧重组，展开动画才能落到真实高度（与 Form 自动标签宽同一套做法）
    auto bodyRef = UseState<NodeRef>(NodeRef{});
    auto bodyHeight = UseState<float>(0.f);
    auto measured = UseState<bool>(false);
    float naturalHeight = bodyHeight.peek();
    if (bodyRef.peek().valid()) {
        Rect prev{};
        if (nodeRect(bodyRef.peek(), &prev) && prev.h > 0.f && prev.h != naturalHeight) {
            naturalHeight = prev.h;
            bodyHeight.mutate() = naturalHeight;
            requestCompose();
        }
    }
    TweenOptions bodyOpt;
    bodyOpt.durationMs = open ? 230 : 175;
    bodyOpt.curve = open ? Curve(Easing::EmphasizedDecel) : Curve(Easing::Snappy);
    bodyOpt.affectsLayout = true;
    const float t = UseTweenFloat(open ? 1.f : 0.f, bodyOpt);
    const float arrowT = UseSpringFloat(open ? 1.f : 0.f, SpringSpec::snappy());

    auto header = std::make_shared<CollapseHeaderVisual>();
    header->title = std::wstring(props.title);
    header->iconName = props.iconName.empty() ? Tok::text(Tk::kIconChevronRight) : std::wstring(props.iconName);
    header->font = Tok::font(Tk::kFontBase);
    header->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    header->arrow = arrowT;
    header->padX = Tok::number(Tk::kSpaceLg);
    header->disabled = disabled;
    header->fg = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorTextPrimary);
    header->hoverBg = Tok::color(Tk::kColorBgHover);
    header->arrowFg = Tok::color(disabled ? Tk::kColorTextDisabled : Tk::kColorTextSecondary);

    auto surface = std::make_shared<CollapseItemVisual>();
    surface->line = Tok::color(Tk::kColorBorderLight);

    Semantics sem;
    sem.role = Role::Group;
    sem.label = std::wstring(props.title);
    sem.disabled = disabled;
    sem.expandable = true;
    sem.expanded = open;
    if (!disabled && ctx.toggle) {
        sem.toggleExpand = [toggle = ctx.toggle, value] { toggle(value); };
        sem.invoke = sem.toggleExpand;
    }
    sem.mergeDescendants = !open;

    Modifier root = std::move(m);
    if (!(root.set & kModGap)) root.gapSize(0.f);

    EmitSpec spec;
    spec.kind = ComponentKind::Collapse;
    spec.layout = LayoutKind::Column;
    spec.visual = surface;
    spec.draw = drawCollapseItem;
    spec.semantics = &sem;
    spec.hitTestable = false;

    Emit(spec, std::move(root), [&] {
        EmitSpec hs;
        hs.kind = ComponentKind::Collapse;
        hs.visual = header;
        hs.measure = measureCollapseHeader;
        hs.draw = drawCollapseHeader;
        hs.interactionPaint = disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        hs.focusable = !disabled;
        hs.onEvent = disabledGuard(disabled, makeClickHandler([toggle = ctx.toggle, value] {
            if (toggle) toggle(value);
        }));
        Emit(hs, disabled ? Modifier{} : Modifier{}.cursorShape(CursorShape::Hand));

        if (!open && t <= 0.002f) return;

        EmitSpec body;
        body.kind = ComponentKind::Collapse;
        body.layout = LayoutKind::Scroll;
        body.scroll.axis = Orientation::Vertical;
        body.scroll.showBar = false;
        body.hitTestable = false;
        // 完全展开后释放固定高度约束，让内部动态增减的内容自然撑高；过渡期裁切并同步柔和淡入
        Modifier bodyMod;
        if (!open || t < 0.999f) {
            bodyMod.fixedHeight(std::max(0.f, naturalHeight * t));
            bodyMod.opacity(std::clamp(t * 1.35f, 0.f, 1.f));
        }
        NodeRef inner{};
        Emit(body, std::move(bodyMod), [&] {
            inner = Column(Modifier{}
                               .padding(Edges{ Tok::number(Tk::kSpaceLg), 0.f, Tok::number(Tk::kSpaceLg),
                                               Tok::number(Tk::kSpaceMd) }),
                           content);
        });
        if (inner.valid()) {
            bodyRef.mutate() = inner;
            if (!measured.peek()) {   // 首次量不到高度：补一帧重组，下一帧就能读到
                measured.mutate() = true;
                requestCompose();
            }
        }
    });
}

}  // namespace el::ui
