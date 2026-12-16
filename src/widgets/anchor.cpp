// 页内锚点与目录导航实现：几何全部取自布局结果，不额外维护偏移表。
// 元素 id 在下一次 reconcile 后才落到节点上，所以导航用"上一帧记录的引用"算几何，当帧引用留给下一帧。
#include "el/widgets/anchor.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <memory>

namespace el::ui {
namespace {

// 顶边容差：锚点进入视口顶部附近即视为"当前章节"
constexpr float kActiveSlop = 36.f;
constexpr float kJumpTopMargin = 16.f;
constexpr std::size_t kMaxAnchors = 12;
constexpr float kItemH = 26.f;
constexpr float kMarkerBarW = 2.f;
constexpr float kMarkerBarH = 12.f;
constexpr float kMarkerDotSz = 6.f;

// 跨帧保留的引用集合：结构没变就不写状态，避免每帧重组
struct NavRefs {
    NodeRef scroll{};
    NodeRef anchors[kMaxAnchors]{};
    std::size_t count = 0;
};

bool sameRefs(const NavRefs& a, const NavRefs& b) {
    if (a.scroll.p != b.scroll.p || a.count != b.count) return false;
    for (std::size_t i = 0; i < a.count; ++i) {
        if (a.anchors[i].p != b.anchors[i].p) return false;
    }
    return true;
}

// 锚点滚动目标偏移：将章节滚到视口顶部留出柔和边距，与当前滚动位置无关；
// offset 是固定表头/工具栏占住的高度，再多滚这么多让标题真正露出来
bool anchorScrollTarget(NodeRef anchor, NodeRef scroll, float offset, float* out) {
    Rect view{};
    Rect rect{};
    if (!nodeRect(scroll, &view) || !nodeRect(anchor, &rect)) return false;
    *out = std::max(0.f, nodeScrollOffset(scroll) + (rect.y - view.y) - kJumpTopMargin - offset);
    return true;
}

// 绘制期实时测算当前激活章节：无需因滚轮或拖滚动条触发重组，逐帧同步高亮
std::size_t activeAnchorIndex(const NavRefs& refs) {
    Rect view{};
    if (!nodeRect(refs.scroll, &view) || refs.count == 0) return 0;
    std::size_t active = 0;
    for (std::size_t i = 0; i < refs.count; ++i) {
        Rect rect{};
        if (!nodeRect(refs.anchors[i], &rect)) continue;
        if (rect.y - view.y > kActiveSlop) break;
        active = i;
    }
    return active;
}

struct AnchorItemVisual : VisualBase {
    std::wstring label;
    std::shared_ptr<const NavRefs> refs;
    std::size_t index = 0;
    AnchorMarker marker = AnchorMarker::Line;
    bool horizontal = false;
    FontSpec fontNormal;
    FontSpec fontActive;
    Color bgActive;
    Color bgHover;
    Color barActive;
    Color dotIdle;
    Color fgActive;
    Color fgNormal;
};

// 标记占位宽：线 / 点各占一列，None 时文字顶到内边距
float markerSpan(AnchorMarker marker, float gap) {
    switch (marker) {
        case AnchorMarker::Line: return kMarkerBarW + gap;
        case AnchorMarker::Dot: return kMarkerDotSz + gap;
        case AnchorMarker::None: return 0.f;
    }
    return 0.f;
}

Size measureAnchorItem(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const AnchorItemVisual*>(raw);
    const float padX = Tok::number(Tk::kSpaceSm);
    const float w = measureText(v.label, v.fontActive, c.maxW, false).w + padX * 2.f +
                    markerSpan(v.marker, padX);
    return { w, kItemH };
}

void drawAnchorItem(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const AnchorItemVisual*>(raw);
    const bool on = v.refs && v.index == activeAnchorIndex(*v.refs);
    const float r = Tok::number(Tk::kRadiusSm);
    if (on) {
        c.fillRoundRect(v.bounds, r, v.bgActive);
    } else if (v.hoverT > 0.01f) {
        c.fillRoundRect(v.bounds, r, v.bgHover.withAlpha(v.hoverT * (static_cast<float>(v.bgHover.a()) / 255.f)));
    }

    const float padX = Tok::number(Tk::kSpaceSm);
    float textX = v.bounds.x + padX;
    if (v.marker == AnchorMarker::Line) {
        if (on) {
            if (v.horizontal) {
                // 横排：指示线贴在条目底边
                c.fillRoundRect(Rect{ v.bounds.x + padX, v.bounds.bottom() - kMarkerBarW,
                                      std::max(0.f, v.bounds.w - padX * 2.f), kMarkerBarW },
                                1.f, v.barActive);
            } else {
                c.fillRoundRect(Rect{ v.bounds.x + padX, v.bounds.y + (v.bounds.h - kMarkerBarH) * 0.5f,
                                      kMarkerBarW, kMarkerBarH },
                                1.f, v.barActive);
            }
        }
        textX += kMarkerBarW + padX;
    } else if (v.marker == AnchorMarker::Dot) {
        const Rect dot{ v.bounds.x + padX, v.bounds.y + (v.bounds.h - kMarkerDotSz) * 0.5f,
                        kMarkerDotSz, kMarkerDotSz };
        c.fillEllipse(dot, on ? v.barActive : v.dotIdle);
        textX += kMarkerDotSz + padX;
    }
    const Rect textRect{ textX, v.bounds.y, std::max(0.f, v.bounds.right() - padX - textX), v.bounds.h };
    paintText(c, v.label, on ? v.fontActive : v.fontNormal, textRect, on ? v.fgActive : v.fgNormal,
              Align::Start, false, true);
}

}  // namespace

void AnchorNav(const AnchorNavProps& props, Modifier m) {
    if (!props.items || !props.anchors || props.count == 0) return;

    // 记录本帧引用（真正的元素 id 下一次 reconcile 才生效，供下一帧算几何）
    State<NavRefs> refs = UseState<NavRefs>(NavRefs{});
    NavRefs previous = refs.get();
    NavRefs current;
    current.scroll = props.scroll;
    current.count = props.count < kMaxAnchors ? props.count : kMaxAnchors;
    for (std::size_t i = 0; i < current.count; ++i) current.anchors[i] = props.anchors[i];
    if (!sameRefs(current, previous)) refs.set(current);

    auto sharedRefs = std::make_shared<NavRefs>(previous);

    FontSpec fontNormal = Tok::font(Tk::kFontBase);
    fontNormal.size = Tok::number(Tk::kFontSizeXs);
    fontNormal.lineHeight = 0.f;

    FontSpec fontActive = Tok::font(Tk::kFontBase);
    fontActive.size = Tok::number(Tk::kFontSizeSm);
    fontActive.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    fontActive.lineHeight = 0.f;

    const Color bgActive = Tok::color(Tk::kColorPrimarySubtle).withAlpha(0.75f);
    const Color bgHover = Tok::color(Tk::kColorBgHover).withAlpha(0.70f);
    const Color barActive = Tok::color(Tk::kColorPrimary);
    const Color fgActive = Tok::color(Tk::kColorPrimary);
    const Color fgNormal = Tok::color(Tk::kColorTextSecondary);

    const bool horizontal = props.direction == Orientation::Horizontal;

    auto emitItems = [&] {
        for (std::size_t i = 0; i < props.count; ++i) {
            const NodeRef target = i < previous.count ? previous.anchors[i] : NodeRef{};
            const NodeRef scroll = previous.scroll;
            const float offset = props.offset;
            std::function<void(int)> onPick = props.onPick;

            auto itemVis = std::make_shared<AnchorItemVisual>();
            itemVis->label = std::wstring(props.items[i].label);
            itemVis->refs = sharedRefs;
            itemVis->index = i;
            itemVis->marker = props.marker;
            itemVis->horizontal = horizontal;
            itemVis->fontNormal = fontNormal;
            itemVis->fontActive = fontActive;
            itemVis->bgActive = bgActive;
            itemVis->bgHover = bgHover;
            itemVis->barActive = barActive;
            itemVis->dotIdle = Tok::color(Tk::kColorBorderBase);
            itemVis->fgActive = fgActive;
            itemVis->fgNormal = fgNormal;

            auto jump = [target, scroll, onPick, i, offset] {
                float top = 0.f;
                if (!anchorScrollTarget(target, scroll, offset, &top)) return;
                setScrollOffset(scroll, top, true);
                if (onPick) onPick(static_cast<int>(i));
            };
            Semantics itemSem;
            itemSem.role = Role::Link;
            itemSem.label = itemVis->label;
            itemSem.invoke = jump;

            EmitSpec itemSpec;
            itemSpec.kind = ComponentKind::Box;
            itemSpec.layout = LayoutKind::Leaf;
            itemSpec.visual = itemVis;
            itemSpec.measure = measureAnchorItem;
            itemSpec.draw = drawAnchorItem;
            itemSpec.interactionPaint = InteractionPaintPolicy::Animated;
            itemSpec.semantics = &itemSem;
            itemSpec.onEvent = makeClickHandler(std::move(jump));
            Emit(itemSpec, Modifier{}.fixedHeight(kItemH).radius(Tok::number(Tk::kRadiusSm))
                                .cursorShape(CursorShape::Hand));
        }
    };

    if (!horizontal) {
        // 竖排：标题 + 逐项（目录栏的常规形态）
        Column(std::move(m), [&] {
            if (!props.title.empty()) {
                FontSpec titleFont = Tok::font(Tk::kFontBase);
                titleFont.size = Tok::number(Tk::kFontSizeXs);
                titleFont.lineHeight = 0.f;
                Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPlaceholder, 1, true, false,
                                Align::Start, &titleFont },
                     Modifier{}.padding(Tok::number(Tk::kSpaceXs), 0.f, 0.f, Tok::number(Tk::kSpaceXs)));
            }
            emitItems();
        });
        return;
    }

    // 横排：只看条目，标题不参与（横条上的"本页目录"没有意义）
    Modifier rm = std::move(m);
    if (!(rm.set & kModGap)) rm.gapSize(Tok::number(Tk::kSpaceSm));
    if (!(rm.set & kModAlign)) rm.alignItems(Align::Center);
    Row(std::move(rm), emitItems);
}

}  // namespace el::ui
