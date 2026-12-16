// Tabs 组件实现（Breadcrumb 与 Segmented 见 segmented.cpp）。
#include "el/widgets/tabs.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "tabs_internal.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

constexpr float kTabBarH = 38.f;
constexpr float kTabCloseSz = 12.f;
constexpr float kTabArrowW = 24.f;       // 溢出时两侧箭头按钮宽度
constexpr float kTabScrollStep = 120.f;  // 箭头单次滚动的距离
constexpr float kTabAddW = 38.f;

// ---------------- Tabs ----------------
struct TabVisual : VisualBase {
    std::wstring label;
    std::wstring iconName;
    FontSpec font;
    TabType type = TabType::Line;
    bool active = false;
    bool disabled = false;
    bool closable = false;
    bool stretch = false;
    bool first = false;
    bool vertical = false;  // 竖排标签条（Left / Right）
    bool lowSide = false;   // 指示线贴右/下边（Top / Left），否则贴左/上边
    bool customContent = false;  // 标签内容由 labelSlot 提供：背景与指示条照画，图标与文字不画
    bool slidingIndicator = false; // 已由标签条统一绘制滑动指示条时，单项不再重复静态绘制
    Color accent;
    Color fgNormal;
    Color fgHover;
    Color fgDisabled;
    Color cardBg;
    Color border;
    Color hoverBg;
    float padX = 14.f;
    float iconSz = 14.f;
    float gap = 6.f;
};

Rect tabCloseRect(const Rect& bounds, float padX) {
    return Rect{ bounds.right() - padX * 0.7f - kTabCloseSz,
                 bounds.y + (bounds.h - kTabCloseSz) * 0.5f, kTabCloseSz, kTabCloseSz };
}

bool tabCloseHit(const Rect& bounds, float padX, Point winPos) {
    return tabCloseRect(bounds, padX).inset(-4.f).contains(winPos);
}

// 标签自身宽度：内边距 + 图标 + 文案 + 关闭按钮（测量与标签条内容总宽共用）
float tabWidthOf(const TabVisual& v) {
    const float tw = v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w;
    float w = v.padX * 2.f + tw;
    if (!v.iconName.empty()) w += v.iconSz + (v.label.empty() ? 0.f : v.gap);
    if (v.closable) w += kTabCloseSz + 6.f;
    return w;
}

Size measureTab(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TabVisual*>(raw);
    return { tabWidthOf(v), kTabBarH };
}

void drawTab(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TabVisual*>(raw);
    const float h = v.disabled ? 0.f : v.hoverT;
    const Rect& b = v.bounds;

    if (v.vertical && v.type != TabType::Line) {
        // 竖排标签无法沿用横向条带"开口"造型，用整块圆角卡片表示选中
        const float r = Tok::number(Tk::kRadiusSm);
        if (v.active) {
            c.fillRoundRect(b, r, v.cardBg);
            c.strokeRoundRect(b, r, v.border, 1.f);
        } else if (h > 0.01f) {
            c.fillRoundRect(b, r, v.hoverBg.withAlpha(0.55f * h));
        }
    } else if (v.type == TabType::Card || v.type == TabType::BorderCard) {
        if (v.active) {
            if (v.type == TabType::Card) {
                const float r = Tok::number(Tk::kRadiusMd);
                constexpr float kKappa = 0.5522847498f;
                const float x0 = b.x + 0.5f;
                const float x1 = b.right() - 0.5f;
                if (v.lowSide) {
                    // 顶部标签条：上圆角、下开口接正文
                    const Corners topRound{ r, r, 0.f, 0.f };
                    c.fillRoundRect(Rect{ b.x, b.y, b.w, b.h + 1.5f }, topRound, v.cardBg);
                    const float y0 = b.y + 0.5f;
                    const float y1 = b.bottom();
                    const float cr = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
                    const float k = cr * kKappa;
                    Path cap;
                    cap.moveTo(x0, y1)
                        .lineTo(x0, y0 + cr)
                        .cubicTo(x0, y0 + cr - k, x0 + cr - k, y0, x0 + cr, y0)
                        .lineTo(x1 - cr, y0)
                        .cubicTo(x1 - cr + k, y0, x1, y0 + cr - k, x1, y0 + cr)
                        .lineTo(x1, y1);
                    c.strokePath(cap, v.border, 1.f);
                } else {
                    // 底部标签条：下圆角、上开口接正文
                    const Corners botRound{ 0.f, 0.f, r, r };
                    c.fillRoundRect(Rect{ b.x, b.y - 1.5f, b.w, b.h + 1.5f }, botRound, v.cardBg);
                    const float y0 = b.y;
                    const float y1 = b.bottom() - 0.5f;
                    const float cr = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
                    const float k = cr * kKappa;
                    Path cap;
                    cap.moveTo(x0, y0)
                        .lineTo(x0, y1 - cr)
                        .cubicTo(x0, y1 - cr + k, x0 + cr - k, y1, x0 + cr, y1)
                        .lineTo(x1 - cr, y1)
                        .cubicTo(x1 - cr + k, y1, x1, y1 - cr + k, x1, y1 - cr)
                        .lineTo(x1, y0);
                    c.strokePath(cap, v.border, 1.f);
                }
            } else {
                const Rect fillR = v.lowSide ? Rect{ b.x, b.y, b.w, b.h + 1.f }
                                             : Rect{ b.x, b.y - 1.f, b.w, b.h + 1.f };
                c.fillRect(fillR, v.cardBg);
                if (!v.first) c.drawLine(Point{ b.x, b.y }, Point{ b.x, b.bottom() }, v.border, 1.f);
                c.drawLine(Point{ b.right() - 1.f, b.y }, Point{ b.right() - 1.f, b.bottom() }, v.border, 1.f);
            }
        } else if (h > 0.01f) {
            c.fillRect(b, v.hoverBg.withAlpha(0.55f * h));
        }
    } else if (h > 0.01f) {
        c.fillRoundRect(Rect{ b.x + 2.f, b.y + 4.f, std::max(0.f, b.w - 4.f), std::max(0.f, b.h - 8.f) },
                        Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(h * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }

    const Color fg = v.disabled ? v.fgDisabled : (v.active ? v.accent : v.fgNormal.mix(v.fgHover, h));
    const float tail = v.closable ? (kTabCloseSz + 6.f) : 0.f;
    if (!v.customContent) {
        const float tw = v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w;
        const float iconSpan = v.iconName.empty() ? 0.f : (v.iconSz + (v.label.empty() ? 0.f : v.gap));
        const float innerW = std::max(0.f, b.w - v.padX * 2.f - tail);
        float x = b.x + v.padX + (v.stretch ? std::max(0.f, (innerW - iconSpan - tw) * 0.5f) : 0.f);

        if (!v.iconName.empty()) {
            const Rect ir{ x, b.y + (b.h - v.iconSz) * 0.5f, v.iconSz, v.iconSz };
            c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, fg);
            x += v.iconSz + v.gap;
        }
        if (!v.label.empty()) {
            const float textAvail = std::max(0.f, b.right() - v.padX - tail - x);
            paintText(c, v.label, v.font, Rect{ x, b.y, textAvail, b.h }, fg, Align::Start, false, true);
        }
    }
    if (v.closable) {
        const Rect cr = tabCloseRect(b, v.padX);
        c.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, cr,
                  v.disabled ? v.fgDisabled : fg.withAlpha(v.active ? 0.9f : (0.62f + 0.28f * h)));
    }

    // 激活指示条（仅在首帧尚未量出滑动指示条几何时兜底绘制）
    if (v.type == TabType::Line && v.active && !v.slidingIndicator) {
        const float inset = v.stretch ? 8.f : v.padX * 0.5f;
        if (v.vertical) {
            const float len = std::max(12.f, b.h - inset * 2.f);
            const float ix = v.lowSide ? b.right() - 2.f : b.x;
            c.fillRoundRect(Rect{ ix, b.y + (b.h - len) * 0.5f, 2.f, len }, 1.f, v.accent);
        } else {
            const float len = std::max(12.f, b.w - inset * 2.f);
            const float iy = v.lowSide ? b.bottom() - 2.f : b.y;
            c.fillRoundRect(Rect{ b.x + (b.w - len) * 0.5f, iy, len, 2.f }, 1.f, v.accent);
        }
    }
}

struct TabStripVisual : VisualBase {
    TabType type = TabType::Line;
    Color bg;
    Color border;
    Color accent;
    bool vertical = false;
    bool lowSide = false;
    bool hasSlider = false;
    float sliderPos = 0.f;  // 相对标签条起点的滑动位置
    float sliderLen = 0.f;  // 滑动指示条长度
    float clipLeft = 0.f;   // 溢出箭头区域裁切，防止指示条覆写箭头按钮
    float clipRight = 0.f;
};

void drawTabStrip(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TabStripVisual*>(raw);
    if (v.type == TabType::BorderCard) c.fillRect(v.bounds, v.bg);
    // 分隔线贴内容一侧：Top / Left 在右（下）边，Bottom / Right 在左（上）边
    if (v.vertical) {
        const float x = v.lowSide ? v.bounds.right() - 1.f : v.bounds.x;
        c.fillRect(Rect{ x, v.bounds.y, 1.f, v.bounds.h }, v.border);
    } else {
        const float y = v.lowSide ? v.bounds.bottom() - 1.f : v.bounds.y;
        c.fillRect(Rect{ v.bounds.x, y, v.bounds.w, 1.f }, v.border);
    }
}

void drawTabStripOver(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TabStripVisual*>(raw);
    if (v.type != TabType::Line || !v.hasSlider || v.sliderLen <= 1.f) return;
    const Rect clip = v.vertical
                          ? v.bounds
                          : Rect{ v.bounds.x + v.clipLeft, v.bounds.y,
                                  std::max(0.f, v.bounds.w - v.clipLeft - v.clipRight), v.bounds.h };
    c.pushClip(clip);
    if (v.vertical) {
        const float ix = v.lowSide ? v.bounds.right() - 2.f : v.bounds.x;
        c.fillRoundRect(Rect{ ix, v.bounds.y + v.sliderPos, 2.f, v.sliderLen }, 1.f, v.accent);
    } else {
        const float iy = v.lowSide ? v.bounds.bottom() - 2.f : v.bounds.y;
        c.fillRoundRect(Rect{ v.bounds.x + v.sliderPos, iy, v.sliderLen, 2.f }, 1.f, v.accent);
    }
    c.popClip();
}

// 溢出时的滚动箭头：整块可点，悬停给一层柔和底色
struct TabArrowVisual : VisualBase {
    std::wstring iconName;
    Color fg;
    Color hoverBg;
};

Size measureTabArrow(const void*, const Constraints&) { return { kTabArrowW, kTabBarH }; }

void drawTabArrow(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TabArrowVisual*>(raw);
    if (v.hoverT > 0.01f) {
        c.fillRoundRect(v.bounds.inset(3.f), Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(v.hoverT * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }
    const float sz = 12.f;
    const Rect ir{ v.bounds.x + (v.bounds.w - sz) * 0.5f, v.bounds.y + (v.bounds.h - sz) * 0.5f, sz, sz };
    c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, v.fg);
}

// addable 的 + 按钮：自定义 addIcon 时只画悬停底，内容由插槽提供
struct TabAddVisual : VisualBase {
    Color fg;
    Color hoverBg;
    bool customContent = false;
};

Size measureTabAdd(const void*, const Constraints&) { return { kTabAddW, kTabBarH }; }

void drawTabAdd(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TabAddVisual*>(raw);
    if (v.hoverT > 0.01f) {
        c.fillRoundRect(v.bounds.inset(4.f), Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(v.hoverT * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }
    if (v.customContent) return;
    const float sz = 12.f;
    const Rect ir{ v.bounds.x + (v.bounds.w - sz) * 0.5f, v.bounds.y + (v.bounds.h - sz) * 0.5f, sz, sz };
    c.drawSvg(SvgRef{ L"plus" }, ir, v.fg);
}

// 标签条的滚动视口：绘制期回填视口宽（测量阶段拿不到），并在激活项变化时按它的实际几何滚入可视区
struct TabScrollVisual : VisualBase {
    State<float> offset;
    State<float> viewport;
    State<int> revealed;   // 已滚入可视区的激活项下标，-1 表示无
    float contentExtent = 0.f;
    NodeRef activeNode;    // 激活标签节点：标签宽度可能由插槽决定，按真实矩形显露
    int activeIndex = -1;
};

void drawTabScroll(const void* raw, Canvas&) {
    const auto& v = *static_cast<const TabScrollVisual*>(raw);
    const float extent = v.bounds.w;
    if (extent <= 0.5f) return;  // 布局尚未确定
    bool changed = false;
    if (std::fabs(v.viewport.peek() - extent) > 0.5f) {
        v.viewport.set(extent);
        changed = true;
    }
    const float maxOffset = std::max(0.f, v.contentExtent - extent);
    float next = std::clamp(v.offset.peek(), 0.f, maxOffset);
    if (v.revealed.peek() != v.activeIndex) {
        v.revealed.set(v.activeIndex);
        Rect act{};
        if (nodeRect(v.activeNode, &act)) {
            if (act.x < v.bounds.x) next -= v.bounds.x - act.x;
            else if (act.right() > v.bounds.right()) next += act.right() - v.bounds.right();
        }
        next = std::clamp(next, 0.f, maxOffset);
        changed = true;
    }
    if (std::fabs(next - v.offset.peek()) > 0.5f) {
        v.offset.set(next);
        changed = true;
    }
    // 状态标脏只重跑作用域，这里显式要一帧把新偏移交给滚动容器
    if (changed) window().requestFrame();
}

using detail::edgeEnabledMeta;
using detail::NavMeta;
using detail::nextEnabledMeta;

// 跨帧记录标签条的可滚动节点、标签条外壳与激活项：支持滑动指示条与 scrollToActiveTab
struct StripScroll {
    State<float> offset;
    State<float> viewport;
    State<int> revealed;
    NodeRef strip{};    // 标签条外壳：滑动指示条的参考坐标系
    NodeRef scroll{};   // 滚动容器（横向溢出或被竖排时）
    NodeRef active{};   // 激活标签
    NodeRef content{};  // 标签条内容：实测总宽用于补足测宽误差
    bool vertical = false;
};

struct BorderCardFrameVisual : VisualBase {
    Color bg;
    Color border;
    float radius = 8.f;
};

void drawBorderCardFrame(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const BorderCardFrameVisual*>(raw);
    c.fillRoundRect(v.bounds, v.radius, v.bg);
}

void drawBorderCardOver(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const BorderCardFrameVisual*>(raw);
    c.strokeRoundRect(v.bounds, v.radius, v.border, Tok::number(Tk::kBorderWidth));
}

}  // namespace

void Tabs(const TabsProps& props, Modifier m, Slot content) {
    static const std::vector<TabItem> kEmptyTabs;
    const std::vector<TabItem>& items = props.items ? *props.items : kEmptyTabs;
    const bool isBorderCard = props.type == TabType::BorderCard;
    const bool dark = Theme::current().dark();
    const bool vertical = props.tabPosition == TabPosition::Left || props.tabPosition == TabPosition::Right;
    // 标签条在内容之前（Top / Left），否则在之后；lowSide 表示分隔线与指示线贴条带的右/下边
    const bool stripFirst = props.tabPosition == TabPosition::Top || props.tabPosition == TabPosition::Left;
    const bool lowSide = stripFirst;
    const float barGap = props.type == TabType::Card ? 4.f : 0.f;

    // 横向标签条的受控滚动偏移；视口宽由绘制期回填，用于判断溢出与钳制偏移
    auto stripOffset = UseState<float>(0.f);
    auto stripViewport = UseState<float>(0.f);
    auto stripRevealed = UseState<int>(-1);
    auto overflowOpen = UseState<bool>(false);
    // 跨帧的可滚动节点与激活项：scrollToActiveTab 与滑动激活指示条共用
    auto& stripScroll = UseMemo<std::shared_ptr<StripScroll>>(0u, [] { return std::make_shared<StripScroll>(); });
    auto hadSlideGeom = UseState<bool>(false);
    // 上一帧实测的激活标签几何 → 物理弹簧驱动 Line 模式滑动激活指示条（首帧直接落位不从 0 飞入）
    Rect stripRect{};
    Rect activeRect{};
    const bool hasSlidingGeom = props.type == TabType::Line && nodeRect(stripScroll->strip, &stripRect) &&
                                nodeRect(stripScroll->active, &activeRect) && activeRect.w > 0.f && activeRect.h > 0.f;
    const float targetPos = hasSlidingGeom
                                ? (vertical ? (activeRect.y - stripRect.y + (props.stretch ? 8.f : 7.f))
                                            : (activeRect.x - stripRect.x + (props.stretch ? 8.f : 7.f)))
                                : 0.f;
    const float targetLen = hasSlidingGeom
                                ? std::max(12.f, (vertical ? activeRect.h : activeRect.w) - (props.stretch ? 16.f : 14.f))
                                : 0.f;
    const bool snapSlide = !hadSlideGeom.peek() || !hasSlidingGeom;
    if (hadSlideGeom.peek() != hasSlidingGeom) hadSlideGeom.mutate() = hasSlidingGeom;
    const float animSlidePos = UseSpringFloat(targetPos, SpringSpec::snappy(), SpringOptions{ .snap = snapSlide });
    const float animSlideLen = UseSpringFloat(targetLen, SpringSpec::snappy(), SpringOptions{ .snap = snapSlide });

    stripScroll->offset = stripOffset;
    stripScroll->viewport = stripViewport;
    stripScroll->revealed = stripRevealed;
    stripScroll->vertical = vertical;
    stripScroll->strip = NodeRef{};
    stripScroll->scroll = NodeRef{};
    stripScroll->content = NodeRef{};
    stripScroll->active = NodeRef{};

    // 标签视觉与宽度先算好：横向条用内容总宽判断溢出，竖排用最大宽度统一列宽
    std::vector<std::shared_ptr<TabVisual>> tabs;
    tabs.reserve(items.size());
    float stripWidth = 0.f;
    float contentWidth = 0.f;
    int activeIndex = -1;
    float cursor = 0.f;
    for (size_t i = 0; i < items.size(); ++i) {
        const TabItem& item = items[i];
        const bool active = item.key == props.activeKey;
        auto tv = std::make_shared<TabVisual>();
        tv->label = item.label;
        tv->iconName = item.iconName;
        tv->font = Tok::font(Tk::kFontBase);
        tv->font.weight =
            static_cast<int>(Tok::number(active ? Tk::kFontWeightSemibold : Tk::kFontWeightMedium));
        tv->font.lineHeight = 0.f;
        tv->type = props.type;
        tv->active = active;
        tv->disabled = item.disabled;
        tv->closable = (item.closable || props.editable) && !item.disabled;
        tv->stretch = props.stretch;
        tv->first = (i == 0);
        tv->vertical = vertical;
        tv->lowSide = lowSide;
        tv->accent = Tok::color(Tk::kColorPrimary);
        tv->fgNormal = Tok::color(Tk::kColorTextRegular);
        tv->fgHover = Tok::color(Tk::kColorTextPrimary);
        tv->fgDisabled = Tok::color(Tk::kColorTextDisabled);
        tv->cardBg = Tok::color(Tk::kColorBgCard);
        tv->border = Tok::color(Tk::kColorBorderBase);
        tv->hoverBg = Tok::color(Tk::kColorBgHover);
        tv->customContent = static_cast<bool>(item.labelSlot);
        tv->slidingIndicator = hasSlidingGeom;

        const float w = tabWidthOf(*tv);
        if (active) activeIndex = static_cast<int>(i);
        stripWidth = std::max(stripWidth, w);
        cursor += w + (i + 1 < items.size() ? barGap : 0.f);
        tabs.push_back(std::move(tv));
    }
    contentWidth = props.addable ? cursor + (items.empty() ? 0.f : barGap) + kTabAddW : cursor;
    // 自定义标签的宽度由内容决定，测算值可能偏小：用上一帧标签条内容的实测宽补足
    Rect measured{};
    if (nodeRect(stripScroll->content, &measured)) contentWidth = std::max(contentWidth, measured.w);

    // 切换：beforeLeave 返回 false 时既不切换也不回调
    const auto onChange = props.onChange;
    const auto beforeLeave = props.beforeLeave;
    const std::wstring activeKey = props.activeKey;
    auto switchTo = [onChange, beforeLeave, activeKey](const std::wstring& key) {
        if (key == activeKey) return;  // 点当前标签不是切换，不回调也不问 beforeLeave
        if (beforeLeave && !beforeLeave(key)) return;
        if (onChange) onChange(key);
    };

    auto tabMeta = std::make_shared<std::vector<NavMeta>>();
    tabMeta->reserve(items.size());
    for (const TabItem& item : items) tabMeta->push_back(NavMeta{ item.key, item.disabled });

    // roving 焦点停靠点：激活标签；没有激活项时落在首个可用项（12 §2 的列表身份规则）
    const int focusStop = activeIndex >= 0 ? activeIndex : edgeEnabledMeta(*tabMeta, false);

    // 命令式句柄：首次挂载交付一次，卸载后句柄失效
    TabsProps::Api api;
    api.scrollToActiveTab = [cell = stripScroll] {
        Rect view{};
        Rect act{};
        if (!nodeRect(cell->scroll, &view) || !nodeRect(cell->active, &act)) return;
        if (cell->vertical) {
            // 竖排的滚动容器自持偏移：直接按激活项与视口的差写入
            setScrollOffset(cell->scroll, nodeScrollOffset(cell->scroll) + (act.y - view.y));
            return;
        }
        // 横向：清掉"已显露"标记，绘制期按激活项的真实矩形重新滚入
        cell->revealed.set(-1);
        requestCompose();
    };
    UseEffect(0u, [api, onReady = props.onReady] {
        if (onReady) onReady(api);
    });

    auto tabRefs = std::make_shared<std::vector<NodeRef>>(items.size());

    auto emitTab = [&](size_t i) {
        const TabItem& item = items[i];
        const std::shared_ptr<TabVisual>& tv = tabs[i];
        const bool custom = tv->customContent;

        Modifier tm;
        if (vertical) tm.fixedWidth(stripWidth);
        else if (props.stretch) tm.growWeight(1.f);
        applyCursor(tm, item.disabled);

        Semantics tabSem;
        tabSem.role = Role::Tab;
        tabSem.label = item.label;
        tabSem.selectable = true;
        tabSem.selected = tv->active;
        tabSem.disabled = item.disabled;
        tabSem.focusable = !item.disabled;
        tabSem.setSize = static_cast<int32_t>(items.size());
        tabSem.posInSet = static_cast<int32_t>(i) + 1;
        if (!item.disabled) {
            tabSem.select = [switchTo, onTabClick = props.onTabClick, key = item.key] {
                if (onTabClick) onTabClick(key);
                switchTo(key);
            };
            tabSem.invoke = tabSem.select;
        }

        EmitSpec ts;
        ts.kind = ComponentKind::Tabs;
        ts.visual = tv;
        ts.draw = drawTab;
        ts.interactionPaint = item.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
        ts.focusable = !item.disabled && static_cast<int>(i) == focusStop;
        ts.semantics = &tabSem;

        Slot slotContent;
        if (custom) {
            // 自定义标签：尺寸交给内容，右侧给关闭按钮留位
            ts.layout = LayoutKind::Row;
            const float padR = tv->padX + (tv->closable ? kTabCloseSz + 6.f : 0.f);
            tm.fixedHeight(kTabBarH).padding(Edges{ tv->padX, 0.f, padR, 0.f }).gapSize(tv->gap)
              .alignItems(Align::Center);
            const std::wstring icon = item.iconName;
            const TokenId iconFg = item.disabled ? Tk::kColorTextDisabled
                                                 : (tv->active ? Tk::kColorPrimary : Tk::kColorTextRegular);
            const float iconSz = tv->iconSz;
            const Slot labelSlot = item.labelSlot;
            slotContent = [icon, iconFg, iconSz, labelSlot] {
                if (!icon.empty()) Icon(IconProps{ .size = iconSz, .color = iconFg, .name = icon });
                labelSlot();
            };
        } else {
            ts.measure = measureTab;
        }

        const std::wstring key = item.key;
        const bool closable = tv->closable;
        const float padX = tv->padX;
        const int index = static_cast<int>(i);
        auto onRemove = props.onRemove;
        auto onTabClick = props.onTabClick;
        // 每次点击都回调 onTabClick（含当前标签），切换另由 switchTo 决定
        EventFn click = makeClickHandler([switchTo, onTabClick, key] {
            if (onTabClick) onTabClick(key);
            switchTo(key);
        });
        const bool midClose = closable && props.middleClickClose;
        ts.onEvent = disabledGuard(item.disabled, [click, switchTo, onRemove, key, closable, midClose, padX, index, vertical,
                                                   refs = tabRefs, meta = tabMeta](Event& e) -> bool {
            if (midClose && e.button == 2 && (e.type == EventType::PointerDown || e.type == EventType::PointerUp)) {
                if (e.type == EventType::PointerUp && e.insideBounds() && onRemove) onRemove(key);
                e.stop();
                return true;
            }
            if (closable && (e.type == EventType::PointerDown || e.type == EventType::PointerUp)) {
                if (tabCloseHit(e.bounds, padX, e.windowPos)) {
                    if (e.type == EventType::PointerUp && onRemove) onRemove(key);
                    e.stop();
                    return true;
                }
            }
            if (e.type == EventType::KeyDown) {
                if (e.vk == Key::kEnter || e.vk == Key::kSpace) {
                    if (!e.repeat) switchTo(key);
                    e.stop();
                    return true;
                }
                // 方向键 / Home / End：竖排吃上下键、横排吃左右键，环形移动并同步切换
                const bool back = vertical ? (e.vk == Key::kUp) : (e.vk == Key::kLeft);
                const bool fwd = vertical ? (e.vk == Key::kDown) : (e.vk == Key::kRight);
                int target = -1;
                if (back) target = nextEnabledMeta(*meta, index, -1);
                else if (fwd) target = nextEnabledMeta(*meta, index, 1);
                else if (e.vk == Key::kHome) target = edgeEnabledMeta(*meta, false);
                else if (e.vk == Key::kEnd) target = edgeEnabledMeta(*meta, true);
                if (target >= 0) {
                    if (target < static_cast<int>(refs->size())) requestFocus((*refs)[static_cast<size_t>(target)], true);
                    switchTo((*meta)[static_cast<size_t>(target)].key);
                    e.stop();
                    return true;
                }
                return false;
            }
            return click(e);
        });
        // 列表项身份：中间插入 / 删除标签后各项状态不串位（12 §2）
        NodeRef node;
        Key(static_cast<uint64_t>(std::hash<std::wstring>{}(item.key)) + 1u, [&] {
            node = Emit(ts, std::move(tm), std::move(slotContent));
        });
        (*tabRefs)[i] = node;
    };

    auto emitTabItems = [&] {
        for (size_t i = 0; i < tabs.size(); ++i) emitTab(i);
        if (!props.addable) return;
        auto av = std::make_shared<TabAddVisual>();
        av->fg = Tok::color(Tk::kColorTextSecondary);
        av->hoverBg = Tok::color(Tk::kColorBgHover);
        av->customContent = static_cast<bool>(props.addIcon);
        Semantics addSem;
        addSem.role = Role::Button;
        addSem.label = L"新增标签";
        addSem.focusable = true;
        auto onAdd = props.onAdd;
        if (onAdd) addSem.invoke = onAdd;

        EmitSpec as;
        as.kind = ComponentKind::Tabs;
        as.visual = av;
        as.draw = drawTabAdd;
        as.interactionPaint = InteractionPaintPolicy::Animated;
        as.focusable = true;
        as.semantics = &addSem;
        as.onEvent = makeActivatableHandler([onAdd] {
            if (onAdd) onAdd();
        });
        Modifier am = Modifier{}.fixedHeight(kTabBarH).cursorShape(CursorShape::Hand).alignItems(Align::Center);
        if (vertical) am.fixedWidth(stripWidth);
        if (props.addIcon) {
            // 自定义 + 图标：宽度交给内容
            as.layout = LayoutKind::Row;
            const Slot addIcon = props.addIcon;
            Emit(as, std::move(am), [addIcon] { addIcon(); });
            return;
        }
        as.measure = measureTabAdd;
        if (!vertical) am.fixedWidth(kTabAddW);
        Emit(as, std::move(am));
    };

    auto makeStripVisual = [&] {
        auto sv = std::make_shared<TabStripVisual>();
        sv->type = props.type;
        const Color page = Tok::color(Tk::kColorBgPage);
        sv->bg = dark ? Tok::color(Tk::kColorBgHover).compositeOver(page).mix(page, 0.5f) : page;
        sv->border = Tok::color(isBorderCard ? Tk::kColorBorderBase : Tk::kColorBorderLight);
        sv->accent = Tok::color(Tk::kColorPrimary);
        sv->vertical = vertical;
        sv->lowSide = lowSide;
        sv->hasSlider = hasSlidingGeom;
        sv->sliderPos = animSlidePos;
        sv->sliderLen = animSlideLen;
        return sv;
    };

    Modifier rm = std::move(m);
    if (vertical && !(rm.set & kModAlign)) rm.alignItems(Align::Stretch);

    Semantics tabsSem;
    tabsSem.role = Role::TabList;

    EmitSpec root;
    root.kind = ComponentKind::Tabs;
    root.layout = vertical ? LayoutKind::Row : LayoutKind::Column;
    root.semantics = &tabsSem;
    if (isBorderCard) {
        auto frame = std::make_shared<BorderCardFrameVisual>();
        frame->bg = Tok::color(Tk::kColorBgCard);
        frame->border = Tok::color(Tk::kColorBorderBase);
        frame->radius = Tok::number(Tk::kRadiusLg);
        root.visual = frame;
        root.draw = drawBorderCardFrame;
        root.drawOver = drawBorderCardOver;
        rm.radius(frame->radius).clipContent(true);
    }

    Emit(root, std::move(rm), [&] {
        auto emitStrip = [&] {
            if (vertical) {
                // 竖排：滚动容器本身就是标签条，分隔线贴内容一侧
                EmitSpec sc;
                sc.kind = ComponentKind::Tabs;
                sc.layout = LayoutKind::Scroll;
                sc.visual = makeStripVisual();
                sc.draw = drawTabStrip;
                sc.drawOver = drawTabStripOver;
                sc.scroll.axis = Orientation::Vertical;
                sc.scroll.showBar = false;
                const NodeRef node = Emit(sc, Modifier{}.fixedWidth(stripWidth), [&] {
                    stripScroll->content = Column(Modifier{}.gapSize(barGap), emitTabItems);
                });
                stripScroll->strip = node;
                stripScroll->scroll = node;
                if (activeIndex >= 0) stripScroll->active = (*tabRefs)[static_cast<size_t>(activeIndex)];
                return;
            }
            if (props.stretch) {
                // 均分模式标签本就铺满整条，无需滚动与箭头
                EmitSpec hs;
                hs.kind = ComponentKind::Tabs;
                hs.layout = LayoutKind::Row;
                hs.visual = makeStripVisual();
                hs.draw = drawTabStrip;
                hs.drawOver = drawTabStripOver;
                stripScroll->strip = Emit(hs, Modifier{}.fixedHeight(kTabBarH).gapSize(barGap), [&] {
                    stripScroll->content = Row(Modifier{}.gapSize(barGap), emitTabItems);
                });
                if (activeIndex >= 0) stripScroll->active = (*tabRefs)[static_cast<size_t>(activeIndex)];
                return;
            }
            const float viewport = stripViewport.get();
            const bool overflow = viewport > 0.f && contentWidth > viewport + 0.5f;
            const bool showOverflowMenu = overflow && props.overflowMenu;
            if (!showOverflowMenu && overflowOpen.peek()) overflowOpen.mutate() = false;

            auto stripVis = makeStripVisual();
            if (overflow) {
                stripVis->clipLeft = kTabArrowW;
                stripVis->clipRight = showOverflowMenu ? (kTabArrowW * 2.f) : kTabArrowW;
            }
            EmitSpec hs;
            hs.kind = ComponentKind::Tabs;
            hs.layout = LayoutKind::Row;
            hs.visual = std::move(stripVis);
            hs.draw = drawTabStrip;
            hs.drawOver = drawTabStripOver;
            NodeRef moreAnchor{};
            stripScroll->strip = Emit(hs, Modifier{}.fixedHeight(kTabBarH), [&] {
                auto emitArrow = [&](float dir) {
                    auto av = std::make_shared<TabArrowVisual>();
                    av->iconName = dir < 0.f ? L"chevron-left" : L"chevron-right";
                    av->fg = Tok::color(Tk::kColorTextSecondary);
                    av->hoverBg = Tok::color(Tk::kColorBgHover);
                    const float limit = std::max(0.f, contentWidth - stripViewport.get());
                    auto stepScroll = [stripOffset, dir, limit] {
                        stripOffset.set(std::clamp(stripOffset.peek() + dir * kTabScrollStep, 0.f, limit));
                    };
                    Semantics arrowSem;
                    arrowSem.role = Role::Button;
                    arrowSem.label = dir < 0.f ? L"向左滚动标签" : L"向右滚动标签";
                    arrowSem.focusable = true;
                    arrowSem.invoke = stepScroll;
                    EmitSpec as;
                    as.kind = ComponentKind::Tabs;
                    as.visual = av;
                    as.measure = measureTabArrow;
                    as.draw = drawTabArrow;
                    as.interactionPaint = InteractionPaintPolicy::Animated;
                    as.focusable = true;
                    as.semantics = &arrowSem;
                    as.onEvent = makeActivatableHandler(stepScroll);
                    Emit(as, Modifier{}.fixedWidth(kTabArrowW).fixedHeight(kTabBarH).cursorShape(CursorShape::Hand));
                };
                if (overflow) emitArrow(-1.f);

                auto probe = std::make_shared<TabScrollVisual>();
                probe->offset = stripOffset;
                probe->viewport = stripViewport;
                probe->revealed = stripRevealed;
                probe->contentExtent = contentWidth;
                probe->activeIndex = activeIndex;

                EmitSpec sc;
                sc.kind = ComponentKind::Tabs;
                sc.layout = LayoutKind::Scroll;
                sc.visual = probe;
                sc.draw = drawTabScroll;
                sc.scroll.axis = Orientation::Horizontal;
                sc.scroll.offset = stripOffset.get();
                sc.scroll.contentExtent = contentWidth;
                sc.scroll.showBar = false;
                sc.scroll.onScroll = [stripOffset](float value) { stripOffset.set(value); };
                const NodeRef node = Emit(sc, Modifier{}.growWeight(1.f).fixedHeight(kTabBarH), [&] {
                    stripScroll->content = Row(Modifier{}.gapSize(barGap), emitTabItems);
                });
                stripScroll->scroll = node;
                if (activeIndex >= 0) {
                    const NodeRef active = (*tabRefs)[static_cast<size_t>(activeIndex)];
                    stripScroll->active = active;
                    probe->activeNode = active;
                }

                if (overflow) emitArrow(1.f);
                if (showOverflowMenu) {
                    auto mv = std::make_shared<TabArrowVisual>();
                    mv->iconName = L"chevron-down";
                    mv->fg = Tok::color(Tk::kColorTextSecondary);
                    mv->hoverBg = Tok::color(Tk::kColorBgHover);
                    auto toggleMore = [overflowOpen] { overflowOpen.set(!overflowOpen.peek()); };
                    Semantics moreSem;
                    moreSem.role = Role::Button;
                    moreSem.label = L"更多标签";
                    moreSem.focusable = true;
                    moreSem.expandable = true;
                    moreSem.expanded = overflowOpen.peek();
                    moreSem.invoke = toggleMore;
                    moreSem.toggleExpand = toggleMore;
                    EmitSpec ms;
                    ms.kind = ComponentKind::Tabs;
                    ms.visual = mv;
                    ms.measure = measureTabArrow;
                    ms.draw = drawTabArrow;
                    ms.interactionPaint = InteractionPaintPolicy::Animated;
                    ms.focusable = true;
                    ms.semantics = &moreSem;
                    EventFn moreAct = makeActivatableHandler(toggleMore);
                    ms.onEvent = [moreAct, overflowOpen](Event& e) -> bool {
                        if (e.type == EventType::KeyDown && e.vk == Key::kEscape && overflowOpen.peek()) {
                            overflowOpen.set(false);
                            e.stop();
                            return true;
                        }
                        return moreAct(e);
                    };
                    moreAnchor = Emit(ms, Modifier{}.fixedWidth(kTabArrowW).fixedHeight(kTabBarH).cursorShape(CursorShape::Hand));
                }
            });

            if (showOverflowMenu && overflowOpen.get() && moreAnchor.valid()) {
                OverlaySpec ov{};
                ov.z = static_cast<int32_t>(Tok::number(Tk::kZDropdown));
                ov.placement = Placement::BelowEnd;
                ov.anchor = moreAnchor.p;
                ov.dismissOnOutsideClick = true;
                ov.dismissIgnoreAnchor = true;
                ov.hideWhenAnchorOffscreen = true;
                ov.onDismiss = [overflowOpen] { overflowOpen.set(false); };

                EmitSpec panel{};
                panel.kind = ComponentKind::Box;
                panel.layout = LayoutKind::Column;
                Modifier pm = Modifier{}
                                  .minSize(160.f, 0.f)
                                  .maxSize(260.f, 260.f)
                                  .padding(4.f)
                                  .background(Tok::color(Tk::kColorBgCard))
                                  .border(Tok::color(Tk::kColorBorderBase), 1.f)
                                  .radius(Tok::number(Tk::kRadiusMd));
                EmitOverlay(ov, panel, std::move(pm), [&] {
                    Scroll(ScrollProps{ .axis = Orientation::Vertical, .showBar = true },
                           Modifier{}.fillMaxWidth().maxSize(kInfinity, 252.f), [&] {
                               Column(Modifier{}.fillMaxWidth().gapSize(2.f), [&] {
                                   for (size_t i = 0; i < items.size(); ++i) {
                                       const TabItem& it = items[i];
                                       const bool isAct = (static_cast<int>(i) == activeIndex);
                                       const std::wstring key = it.key;
                                       Modifier rowM = Modifier{}
                                                           .fillMaxWidth()
                                                           .padding(10.f, 6.f)
                                                           .radius(Tok::number(Tk::kRadiusSm))
                                                           .cursorShape(it.disabled ? CursorShape::NotAllowed : CursorShape::Hand);
                                       if (isAct) rowM.background(Tok::color(Tk::kColorPrimarySubtle));
                                       EventFn rowClick = disabledGuard(
                                           it.disabled, makeClickHandler([switchTo, overflowOpen, stripRevealed, key, i] {
                                               overflowOpen.set(false);
                                               stripRevealed.set(static_cast<int>(i));
                                               switchTo(key);
                                           }));
                                       Row(std::move(rowM), std::move(rowClick), [&] {
                                           Text(TextProps{ .content = it.label,
                                                           .font = Tk::kFontBase,
                                                           .color = isAct ? Tk::kColorPrimary : Tk::kColorTextRegular,
                                                           .ellipsis = true,
                                                           .wrap = false },
                                                Modifier{}.growWeight(1.f));
                                       });
                                   }
                               });
                           });
                });
            }
        };

        auto emitContent = [&] {
            if (!content) return;
            Edges pad{};
            if (isBorderCard) {
                pad = Edges(Tok::number(Tk::kSpaceLg));
            } else if (props.tabPosition == TabPosition::Top) {
                pad = Edges{ 0.f, Tok::number(Tk::kSpaceMd), 0.f, 0.f };
            } else if (props.tabPosition == TabPosition::Bottom) {
                pad = Edges{ 0.f, 0.f, 0.f, Tok::number(Tk::kSpaceMd) };
            }
            Modifier cm = Modifier{}.padding(pad);
            if (vertical) cm.growWeight(1.f);
            Column(cm, std::move(content));
        };

        if (stripFirst) {
            emitStrip();
            emitContent();
        } else {
            emitContent();
            emitStrip();
        }
    });
}

}  // namespace el::ui
