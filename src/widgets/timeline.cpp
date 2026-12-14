// Timeline 实现：轴线与节点自绘，内容用 Text 原语排列。
#include "el/widgets/timeline.h"

#include "el/core/locale.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <utility>

namespace el::ui {
namespace {

// 主题表还没有时间线条目，几何细节集中在这里
constexpr float kAxisWidth = 22.f;   // 轴线列宽
constexpr float kDotSize = 10.f;     // 节点直径
constexpr float kDotTopGap = 6.f;    // 节点相对条目顶部的偏移

struct TimelineAxisVisual : VisualBase {
    std::wstring iconName;
    Color tone;
    Color line;
    Color surface;   // 空心节点的填充底色
    Color glyph;     // 节点内图标颜色
    float dot = kDotSize;
    bool hollow = false;
    bool first = false;
    bool last = false;
};

Size measureTimelineAxis(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const TimelineAxisVisual*>(raw);
    return { kAxisWidth, v.dot };
}

void drawTimelineAxis(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const TimelineAxisVisual*>(raw);
    const float d = std::min(v.dot, std::min(v.bounds.w, v.bounds.h));
    const float cx = v.bounds.x + v.bounds.w * 0.5f;
    const Rect dot{ cx - d * 0.5f, v.bounds.y + kDotTopGap, d, d };
    const float thickness = Tok::number(Tk::kBorderWidth);

    // 竖线：首项从节点中心起、末项到节点中心止，中间项整段贯通
    const float top = v.first ? dot.center().y : v.bounds.y;
    const float bottom = v.last ? dot.center().y : v.bounds.bottom();
    if (bottom > top) c.fillRect(Rect{ cx - thickness * 0.5f, top, thickness, bottom - top }, v.line);

    if (v.hollow) {
        c.fillEllipse(dot, v.surface);
        c.strokeRoundRect(dot, d * 0.5f, v.tone, Tok::number(Tk::kFocusRingWidth));
    } else {
        c.fillEllipse(dot, v.tone);
    }
    if (!v.iconName.empty()) c.drawSvg(SvgRef{ v.iconName.c_str() }, dot.inset(d * 0.22f), v.glyph);
}

// 语义色：默认灰、其余按 type 取语义色，显式 color 优先
Color toneOf(const TimelineItem& item) {
    if (item.color.a() > 0) return item.color;
    switch (item.type) {
        case 1: return Tok::color(Tk::kColorPrimary);
        case 2: return Tok::color(Tk::kColorSuccess);
        case 3: return Tok::color(Tk::kColorWarning);
        case 4: return Tok::color(Tk::kColorDanger);
        default: return Tok::color(Tk::kColorBorderBase);
    }
}

}  // namespace

void Timeline(const TimelineProps& props, Modifier m) {
    static const std::vector<TimelineItem> kNoItems;
    const std::vector<TimelineItem>& items = props.items ? *props.items : kNoItems;

    if (items.empty()) {
        Text(TextProps{ locale().noData, Tk::kFontBase, Tk::kColorTextPlaceholder }, std::move(m));
        return;
    }

    Semantics sem;
    sem.role = Role::List;

    Modifier root = std::move(m);
    if (!(root.set & kModGap)) root.gapSize(0.f);
    root.alignItems(Align::Stretch);

    EmitSpec spec;
    spec.kind = ComponentKind::Timeline;
    spec.layout = LayoutKind::Column;
    spec.semantics = &sem;

    const FontSpec timeFont = [] {
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = Tok::number(Tk::kFontSizeXs);
        f.lineHeight = 0.f;
        return f;
    }();

    Emit(spec, std::move(root), [&] {
        const size_t count = items.size();
        for (size_t slotIndex = 0; slotIndex < count; ++slotIndex) {
            const size_t index = props.reverse ? count - 1 - slotIndex : slotIndex;
            const TimelineItem& item = items[index];
            const bool axisFirst = item.placement == TimelinePlacement::Left;

            Key(static_cast<uint64_t>(index) + 1, [&] {
                Row(Modifier{}.alignItems(Align::Stretch), [&] {
                    const auto emitAxis = [&] {
                        auto axis = std::make_shared<TimelineAxisVisual>();
                        axis->iconName = item.iconName;
                        axis->tone = toneOf(item);
                        axis->line = Tok::color(Tk::kColorBorderLight);
                        axis->surface = Tok::color(Tk::kColorBgCard);
                        axis->glyph = item.hollow ? axis->tone : Tok::color(Tk::kColorTextOnPrimary);
                        axis->hollow = item.hollow;
                        axis->first = slotIndex == 0;
                        axis->last = slotIndex + 1 == count;

                        EmitSpec as;
                        as.kind = ComponentKind::Timeline;
                        as.visual = axis;
                        as.measure = measureTimelineAxis;
                        as.draw = drawTimelineAxis;
                        as.hitTestable = false;
                        Emit(as, Modifier{}.fixedWidth(kAxisWidth));
                    };
                    const auto emitBody = [&] {
                        // 时间戳在正文上方；条目之间靠上下内边距拉开，轴线不断开
                        const float padX = Tok::number(Tk::kSpaceSm);
                        Column(Modifier{}
                                   .growWeight(1.f)
                                   .padding(Edges{ axisFirst ? padX : 0.f, Tok::number(Tk::kSpaceXs),
                                                   axisFirst ? 0.f : padX, Tok::number(Tk::kSpaceMd) })
                                   .alignItems(axisFirst ? Align::Start : Align::End),
                               [&] {
                                   if (!item.timestamp.empty()) {
                                       Text(TextProps{ item.timestamp, Tk::kFontBase, Tk::kColorTextPlaceholder, 1,
                                                       true, false,
                                                       axisFirst ? Align::Start : Align::End, &timeFont });
                                   }
                                   // 正文是只读内容：默认可拖选复制（05 §6）
                                   TextProps contentProps;
                                   contentProps.content = item.content;
                                   contentProps.color = Tk::kColorTextRegular;
                                   contentProps.align = axisFirst ? Align::Start : Align::End;
                                   contentProps.selectable = true;
                                   Text(contentProps);
                               });
                    };

                    if (axisFirst) {
                        emitAxis();
                        emitBody();
                    } else {
                        emitBody();
                        emitAxis();
                    }
                });
            });
        }
    });
}

}  // namespace el::ui
