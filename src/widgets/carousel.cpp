// 轮播实现：内容放在受控滚动容器里，切换 = 让偏移平滑滑到目标项；
// 箭头与指示器由根节点自绘，命中同一套几何（carouselGeom），不额外发射绝对定位节点。
#include "el/widgets/carousel.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kArrowSize = 32.f;
constexpr float kArrowInset = 12.f;
constexpr float kDotSize = 6.f;
constexpr float kDotActiveW = 18.f;
constexpr float kDotGap = 6.f;
constexpr float kIndicatorHeight = 28.f;

// 内容视口宽度：只能在绘制期从节点矩形得知，回写到状态后补一帧按真实宽度重排
struct ViewportVisual : VisualBase {
    State<float> width;
};

void recordViewport(const void* raw, Canvas&) {
    const auto& v = *static_cast<const ViewportVisual*>(raw);
    if (std::fabs(v.width.peek() - v.bounds.w) <= 0.5f) return;
    v.width.set(v.bounds.w);
    window().requestFrame();
}

struct CarouselState {
    std::size_t index = 0;
    bool hovered = false;
    uint32_t timer = 0;   // 自动播放令牌：每次排期自增，过期回调自行退出
};

// 箭头热区与指示器点位的统一几何：绘制与命中都调它，避免两处算法漂移
struct CarouselGeom {
    Rect prev;
    Rect next;
    std::vector<Rect> dots;
    bool arrows = false;
};

CarouselGeom carouselGeom(const Rect& bounds, float contentH, std::size_t count, std::size_t activeIndex,
                          CarouselIndicator indicator, bool arrows) {
    CarouselGeom g;
    g.arrows = arrows && count > 1;
    if (g.arrows) {
        const float y = bounds.y + std::max(0.f, (contentH - kArrowSize) * 0.5f);
        g.prev = Rect{ bounds.x + kArrowInset, y, kArrowSize, kArrowSize };
        g.next = Rect{ bounds.right() - kArrowInset - kArrowSize, y, kArrowSize, kArrowSize };
    }
    if (indicator == CarouselIndicator::None || count < 2) return g;
    // 激活指示点伸展为圆润药丸，其余为精致圆点
    float total = 0.f;
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0) total += kDotGap;
        total += (i == activeIndex) ? kDotActiveW : kDotSize;
    }
    float x = bounds.x + (bounds.w - total) * 0.5f;
    const float y = indicator == CarouselIndicator::Inside
                        ? bounds.y + contentH - Tok::number(Tk::kSpaceMd) - kDotSize
                        : bounds.y + contentH + (kIndicatorHeight - kDotSize) * 0.5f;
    g.dots.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float w = (i == activeIndex) ? kDotActiveW : kDotSize;
        g.dots[i] = Rect{ x, y, w, kDotSize };
        x += w + kDotGap;
    }
    return g;
}

struct CarouselVisual : VisualBase {
    std::size_t count = 0;
    std::size_t index = 0;
    float contentH = 0.f;
    CarouselIndicator indicator = CarouselIndicator::Inside;
    bool arrows = false;
    float arrowAlpha = 1.f;
    Color arrowBg;
    Color arrowBorder;
    Color arrowFg;
    Color dotActive;
    Color dotIdle;
    Color dotOutline;
};

void drawArrow(Canvas& c, const Rect& box, const wchar_t* icon, Color bg, Color border, Color fg, float alpha) {
    if (alpha <= 0.01f) return;
    c.fillEllipse(box, bg.withAlpha((static_cast<float>(bg.a()) / 255.f) * alpha));
    c.strokeRoundRect(box, box.w * 0.5f, border.withAlpha((static_cast<float>(border.a()) / 255.f) * alpha), 1.f);
    const float inset = 9.f;
    c.drawSvg(SvgRef{ icon }, box.inset(inset), fg.withAlpha((static_cast<float>(fg.a()) / 255.f) * alpha));
}

void drawCarouselOver(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CarouselVisual*>(raw);
    const CarouselGeom g = carouselGeom(v.bounds, v.contentH, v.count, v.index, v.indicator, v.arrows);
    if (g.arrows && v.arrowAlpha > 0.01f) {
        drawArrow(c, g.prev, L"chevron-left", v.arrowBg, v.arrowBorder, v.arrowFg, v.arrowAlpha);
        drawArrow(c, g.next, L"chevron-right", v.arrowBg, v.arrowBorder, v.arrowFg, v.arrowAlpha);
    }
    const float dotR = kDotSize * 0.5f;
    for (std::size_t i = 0; i < g.dots.size(); ++i) {
        const bool active = i == v.index;
        c.fillRoundRect(g.dots[i], dotR, active ? v.dotActive : v.dotIdle);
        if (!active && v.dotOutline.a() > 0) {
            c.strokeRoundRect(g.dots[i], dotR, v.dotOutline, 1.f);
        }
    }
}

// 目标项：越界按 loop 折回，不循环时停住
std::size_t stepped(std::size_t index, int delta, std::size_t count, bool loop) {
    if (count == 0) return 0;
    const long long next = static_cast<long long>(index) + delta;
    if (loop) {
        const long long n = static_cast<long long>(count);
        return static_cast<std::size_t>(((next % n) + n) % n);
    }
    return static_cast<std::size_t>(std::clamp<long long>(next, 0, static_cast<long long>(count) - 1));
}

}  // namespace

void Carousel(const CarouselProps& props, Modifier m) {
    auto st = UseState<CarouselState>(CarouselState{ .index = props.initialIndex });
    auto viewport = UseState<float>(0.f);
    CarouselState s = st.get();
    const float viewportWidth = viewport.get();

    const std::size_t count = props.count;
    const std::size_t index = count == 0 ? 0 : std::min(s.index, count - 1);
    if (count > 0 && s.index != index) st.mutate().index = index;

    const bool vertical = props.direction == CarouselDirection::Vertical;
    const float contentH = std::max(0.f, props.height);
    const float extent = vertical ? contentH : viewportWidth;

    // 切换物理弹簧：连按多次时平滑衔接速度，不再硬切重启
    const float pos = UseSpringFloat(static_cast<float>(index), SpringSpec::gentle());
    const bool arrowsEnabled = !props.disabled && props.arrow != CarouselArrow::None;
    const bool arrowsWanted = arrowsEnabled && (props.arrow == CarouselArrow::Always || s.hovered);
    const float arrowAlpha = UseTweenFloat(
        arrowsWanted ? 1.f : 0.f,
        TweenOptions{ .durationMs = static_cast<int>(Tok::number(Tk::kMotionFast)), .curve = Easing::Standard });
    auto visual = std::make_shared<CarouselVisual>();
    visual->count = count;
    visual->index = index;
    visual->contentH = contentH;
    visual->indicator = props.indicatorPosition;
    visual->arrows = arrowsEnabled;
    visual->arrowAlpha = arrowAlpha;
    visual->arrowBg = Tok::color(Tk::kColorBgCard).withAlpha(0.92f);
    visual->arrowBorder = Tok::color(Tk::kColorBorderBase);
    visual->arrowFg = Tok::color(Tk::kColorTextPrimary);
    visual->dotActive = Tok::color(Tk::kColorPrimary);
    visual->dotIdle = props.indicatorPosition == CarouselIndicator::Inside
                          ? Tok::color(Tk::kColorTextPrimary).withAlpha(0.28f)
                          : Tok::color(Tk::kColorBorderBase);
    visual->dotOutline = props.indicatorPosition == CarouselIndicator::Inside
                             ? Color(0xFFFFFFFFu).withAlpha(0.45f)
                             : Color(0u);

    auto probe = std::make_shared<ViewportVisual>();
    probe->width = viewport;

    std::function<void(std::size_t)> onChange = props.onChange;
    std::function<void(std::size_t)> goTo = [st, count, onChange](std::size_t next) {
        if (count == 0) return;
        CarouselState cur = st.peek();
        if (cur.index == next) return;
        cur.index = next;
        st.set(std::move(cur));
        if (onChange) onChange(next);
    };

    // 自动播放：索引 / 悬停 / 开关 / 数量任一变化都重排一次，旧令牌的回调自行退出
    const uint64_t timerKey = static_cast<uint64_t>(index) * 8191u + (s.hovered ? 7u : 0u) +
                              (props.autoplay ? 0u : 1u) + static_cast<uint64_t>(count) * 131u;
    UseEffect(timerKey, [st, goTo, count = count, index = index, interval = props.interval,
                         loop = props.loop, autoplay = props.autoplay, hovered = s.hovered,
                         pauseOnHover = props.pauseOnHover] {
        if (!autoplay || (pauseOnHover && hovered) || count < 2) return;
        CarouselState cur = st.peek();
        const uint32_t token = ++cur.timer;
        st.mutate() = cur;
        const double delay = std::max(0.2, interval / 1000.0);
        postDelayed(delay, [st, goTo, token, index, count, loop] {
            if (!st.valid()) return;
            const CarouselState now = st.peek();
            if (now.timer != token || now.index != index) return;
            if (index + 1 >= count && !loop) return;
            goTo(stepped(index, 1, count, loop));
        });
    });

    // 根节点自绘箭头与指示器，命中矩形取绘制期回写的 visual->bounds（与 Splitter 同一套做法）
    EventFn handler = [st, goTo, visual, count, vertical, disabled = props.disabled,
                       indicator = props.indicatorPosition, arrow = props.arrow,
                       loop = props.loop](Event& e) -> bool {
        if (disabled) return false;
        switch (e.type) {
            case EventType::PointerEnter:
                if (!st.peek().hovered) {
                    st.mutate().hovered = true;
                    st.touch();
                }
                return false;
            case EventType::PointerLeave:
                if (st.peek().hovered) {
                    st.mutate().hovered = false;
                    st.touch();
                }
                return false;
            case EventType::PointerUp: {
                if (e.button != 0) return false;
                const CarouselState cur = st.peek();
                const bool arrows = arrow != CarouselArrow::None &&
                                    (arrow == CarouselArrow::Always || cur.hovered);
                const CarouselGeom g =
                    carouselGeom(visual->bounds, visual->contentH, count, cur.index, indicator, arrows);
                if (g.arrows && g.prev.contains(e.windowPos)) {
                    goTo(stepped(cur.index, -1, count, loop));
                    e.stop();
                    return true;
                }
                if (g.arrows && g.next.contains(e.windowPos)) {
                    goTo(stepped(cur.index, 1, count, loop));
                    e.stop();
                    return true;
                }
                for (std::size_t i = 0; i < g.dots.size(); ++i) {
                    if (g.dots[i].inset(-Tok::number(Tk::kSpaceXs)).contains(e.windowPos)) {
                        goTo(i);
                        e.stop();
                        return true;
                    }
                }
                return false;
            }
            case EventType::KeyDown: {
                const CarouselState cur = st.peek();
                std::size_t next = cur.index;
                switch (e.vk) {
                    case Key::kLeft:
                        if (vertical) return false;
                        next = stepped(cur.index, -1, count, loop);
                        break;
                    case Key::kRight:
                        if (vertical) return false;
                        next = stepped(cur.index, 1, count, loop);
                        break;
                    case Key::kUp:
                        if (!vertical) return false;
                        next = stepped(cur.index, -1, count, loop);
                        break;
                    case Key::kDown:
                        if (!vertical) return false;
                        next = stepped(cur.index, 1, count, loop);
                        break;
                    case Key::kHome: next = 0; break;
                    case Key::kEnd: next = count == 0 ? 0 : count - 1; break;
                    default: return false;
                }
                goTo(next);
                e.stop();
                return true;
            }
            default: return false;
        }
    };

    Modifier rootMod = std::move(m);
    if ((rootMod.set & kModAlign) == 0) rootMod.alignItems(Align::Stretch);
    if (props.indicatorPosition == CarouselIndicator::Outside) {
        rootMod.fixedHeight(contentH + kIndicatorHeight);
    } else {
        rootMod.fixedHeight(contentH);
    }

    Semantics carSem;
    carSem.role = Role::Group;
    carSem.label = L"轮播";
    carSem.disabled = props.disabled;
    carSem.focusable = !props.disabled;
    if (props.count > 0) {
        carSem.setSize = static_cast<int32_t>(props.count);
        carSem.posInSet = static_cast<int32_t>(visual->index) + 1;
    }

    EmitSpec root;
    root.kind = ComponentKind::Carousel;
    root.layout = LayoutKind::Column;
    root.visual = visual;
    root.drawOver = drawCarouselOver;
    root.focusable = !props.disabled;
    root.semantics = &carSem;
    root.onEvent = handler;
    applyCursor(rootMod, props.disabled, CursorShape::Hand);

    Emit(root, std::move(rootMod), [&] {
        EmitSpec view;
        view.kind = ComponentKind::Carousel;
        view.layout = LayoutKind::Scroll;
        view.visual = probe;
        view.draw = recordViewport;
        view.scroll.axis = vertical ? Orientation::Vertical : Orientation::Horizontal;
        view.scroll.offset = pos * extent;
        // 内容总长故意报成与视口相等：滚轮在轮播上不被吞掉（11 §5 到边界要传给外层），
        // 实际位移由 offset 直接给出，不依赖可滚距离
        view.scroll.contentExtent = extent;
        view.scroll.showBar = false;
        Emit(view, Modifier{}.fixedHeight(contentH), [&] {
            const auto slot = [&](std::size_t i) {
                if (vertical) {
                    Box(Modifier{}.fixedHeight(extent), [&] {
                        if (props.item) props.item(i);
                    });
                } else {
                    Box(Modifier{}.fixedWidth(extent), [&] {
                        if (props.item) props.item(i);
                    });
                }
            };
            if (vertical) {
                Column(Modifier{}, [&] {
                    for (std::size_t i = 0; i < count; ++i) {
                        Key(static_cast<uint64_t>(i) + 1u, [&] { slot(i); });
                    }
                });
            } else {
                Row(Modifier{}, [&] {
                    for (std::size_t i = 0; i < count; ++i) {
                        Key(static_cast<uint64_t>(i) + 1u, [&] { slot(i); });
                    }
                });
            }
        });
    });
}

}  // namespace el::ui
