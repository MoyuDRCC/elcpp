// Steps / Step 实现：序号圆点与连接线自绘，标题与描述交给 Text 原语。
#include "el/widgets/steps.h"

#include "el/core/locale.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <utility>

namespace el::ui {
namespace {

// 主题表还没有步骤条条目，几何细节集中在这里
constexpr float kStepDot = 26.f;       // 序号圆直径
constexpr float kStepDotSmall = 18.f;  // simple 模式的圆点
constexpr float kStepLineGap = 6.f;    // 圆点与连接线之间
constexpr float kStepTitleGap = 8.f;   // 图标行与标题之间

// 圆点：状态色块 + 状态图标 / 序号；连接线画在同一节点里，绘制与布局同源
struct StepHeadVisual : VisualBase {
    StepStatus status = StepStatus::Wait;
    int number = 1;
    std::wstring iconName;
    FontSpec font;
    bool simple = false;
    bool last = false;
    bool vertical = false;
    bool center = false;
    bool finished = false;
    float dot = kStepDot;
    Color dotBg;
    Color dotFg;
    Color lineActive;
    Color lineIdle;
};

Size measureStepHead(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const StepHeadVisual*>(raw);
    const float d = v.simple ? kStepDotSmall : v.dot;
    return { d, d };
}

// 状态图标：完成打勾、出错告警，其余显示序号
const wchar_t* stepGlyph(StepStatus status) {
    switch (status) {
        case StepStatus::Finish: return Tok::text(Tk::kIconCheck).c_str();
        case StepStatus::Error: return Tok::text(Tk::kIconError).c_str();
        default: return nullptr;
    }
}

void drawStepHead(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const StepHeadVisual*>(raw);
    const float d = std::min(v.simple ? kStepDotSmall : v.dot, std::min(v.bounds.w, v.bounds.h));
    const float cx = v.center ? v.bounds.x + v.bounds.w * 0.5f : v.bounds.x + d * 0.5f;
    const Rect circle{ cx - d * 0.5f, v.vertical ? v.bounds.y : v.bounds.y + (v.bounds.h - d) * 0.5f, d, d };
    c.fillEllipse(circle, v.dotBg);

    const wchar_t* glyph = v.iconName.empty() ? stepGlyph(v.status) : v.iconName.c_str();
    if (glyph) {
        c.drawSvg(SvgRef{ glyph }, circle.inset(d * 0.27f), v.dotFg);
    } else {
        paintText(c, std::to_wstring(v.number), v.font, circle, v.dotFg, Align::Center, false, false);
    }

    if (v.simple) return;
    const float thickness = Tok::number(Tk::kBorderWidth);
    const Color line = v.finished ? v.lineActive : v.lineIdle;
    if (v.vertical) {
        if (v.last) return;
        const float y = circle.bottom() + kStepLineGap;
        if (y < v.bounds.bottom()) {
            c.fillRect(Rect{ cx - thickness * 0.5f, y, thickness, v.bounds.bottom() - y }, line);
        }
        return;
    }
    // 水平居中对齐：补齐左侧入线，消除圆点之间的半段断线
    if (v.center && v.number > 1) {
        const float leftEnd = circle.x - kStepLineGap;
        if (leftEnd > v.bounds.x) {
            const Color inLine = (v.status == StepStatus::Finish || v.status == StepStatus::Process)
                                     ? v.lineActive
                                     : v.lineIdle;
            c.fillRect(Rect{ v.bounds.x, circle.center().y - thickness * 0.5f, leftEnd - v.bounds.x, thickness },
                       inLine);
        }
    }
    if (v.last) return;
    const float x = circle.right() + kStepLineGap;
    if (x < v.bounds.right()) {
        c.fillRect(Rect{ x, circle.center().y - thickness * 0.5f, v.bounds.right() - x, thickness }, line);
    }
}

// 小字号字体：行高交回字体自身，避免 12px 文本沿用 base 的 22px 行高
FontSpec smallFont(TokenId sizeToken) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(sizeToken);
    font.lineHeight = 0.f;
    return font;
}

// 步骤可点时的统一事件：指针走 makeClickHandler，键盘补 Enter / Space
EventFn stepClickHandler(std::function<void()> onClick) {
    EventFn click = makeClickHandler(onClick);
    return [onClick = std::move(onClick), click = std::move(click)](Event& e) -> bool {
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            if (onClick) onClick();
            e.stop();
            return true;
        }
        return click(e);
    };
}

}  // namespace

void Step(const StepProps& props, Modifier m) {
    const bool simple = props.simple;
    const bool stacked = props.direction == Orientation::Vertical && !simple;
    const bool last = props.count > 0 && props.index + 1 >= props.count;

    TokenId titleTok = Tk::kColorTextSecondary;
    Color dotBg = Tok::color(Tk::kColorBgHover);
    Color dotFg = Tok::color(Tk::kColorTextSecondary);
    switch (props.status) {
        case StepStatus::Finish:
            titleTok = Tk::kColorTextPrimary;
            dotBg = Tok::color(Tk::kColorPrimary);
            dotFg = Tok::color(Tk::kColorTextOnPrimary);
            break;
        case StepStatus::Process:
            titleTok = Tk::kColorPrimary;
            dotBg = Tok::color(Tk::kColorPrimary);
            dotFg = Tok::color(Tk::kColorTextOnPrimary);
            break;
        case StepStatus::Error:
            titleTok = Tk::kColorDanger;
            dotBg = Tok::color(Tk::kColorDanger);
            dotFg = Tok::color(Tk::kColorTextOnPrimary);
            break;
        default: break;
    }

    Semantics sem;
    sem.role = Role::ListItem;
    sem.label = std::wstring(props.title);
    sem.hint = std::wstring(props.description);
    sem.selected = props.current;
    sem.focusable = static_cast<bool>(props.onClick);
    sem.invoke = props.onClick;

    auto head = std::make_shared<StepHeadVisual>();
    head->status = props.status;
    head->number = props.index + 1;
    head->iconName = std::wstring(props.iconName);
    head->font = smallFont(Tk::kFontSizeSm);
    head->simple = simple;
    head->last = last;
    head->vertical = stacked;
    head->center = props.alignCenter;
    head->finished = props.status == StepStatus::Finish;
    head->dotBg = dotBg;
    head->dotFg = dotFg;
    head->lineActive = Tok::color(Tk::kColorPrimary);
    head->lineIdle = Tok::color(Tk::kColorBorderBase);

    EmitSpec headSpec;
    headSpec.kind = ComponentKind::Steps;
    headSpec.visual = head;
    headSpec.measure = measureStepHead;
    headSpec.draw = drawStepHead;
    headSpec.hitTestable = false;

    FontSpec titleFont = Tok::font(Tk::kFontBase);
    titleFont.weight = static_cast<int>(Tok::number(simple || props.current ? Tk::kFontWeightMedium
                                                                          : Tk::kFontWeightNormal));
    const Align textAlign = props.alignCenter && !stacked && !simple ? Align::Center : Align::Start;

    Modifier root = std::move(m);
    if (!(root.set & kModGap)) root.gapSize(Tok::number(Tk::kSpaceXs));
    if (props.onClick) root.cursorShape(CursorShape::Hand);

    // 水平：图标行（图标 + 连接线）在上，标题与描述在下；simple / 竖排：图标在左、文案在右
    const bool rowLayout = simple || stacked;
    Modifier inner = std::move(root);
    if (rowLayout) {
        inner.alignItems(simple ? Align::Center : Align::Stretch)
             .gapSize(Tok::number(simple ? Tk::kSpaceSm : Tk::kSpaceMd));
    } else {
        inner.alignItems(Align::Stretch);
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Steps;
    spec.layout = rowLayout ? LayoutKind::Row : LayoutKind::Column;
    spec.semantics = &sem;
    if (props.onClick) {
        spec.onEvent = stepClickHandler(props.onClick);
        spec.focusable = true;
    }

    Emit(spec, std::move(inner), [&] {
        Emit(headSpec);
        if (simple) {
            Text(TextProps{ props.title, Tk::kFontBase, titleTok, 1, true, false, Align::Start, &titleFont });
            return;
        }
        if (stacked) {
            Column(Modifier{}.growWeight(1.f).alignItems(Align::Start), [&] {
                Text(TextProps{ props.title, Tk::kFontBase, titleTok, 1, true, false, Align::Start, &titleFont });
                if (!props.description.empty()) {
                    Text(TextProps{ props.description, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true });
                }
            });
            return;
        }
        Text(TextProps{ props.title, Tk::kFontBase, titleTok, 1, true, false, textAlign, &titleFont },
             Modifier{}.padding(Edges{ 0.f, kStepTitleGap - Tok::number(Tk::kSpaceXs), 0.f, 0.f }));
        if (!props.description.empty()) {
            Text(TextProps{ props.description, Tk::kFontBase, Tk::kColorTextSecondary, 2, true, true, textAlign });
        }
    });
}

void Steps(const StepsProps& props, Modifier m) {
    static const std::vector<StepItem> kNoItems;
    const std::vector<StepItem>& items = props.items ? *props.items : kNoItems;

    if (items.empty()) {
        Text(TextProps{ locale().noData, Tk::kFontBase, Tk::kColorTextPlaceholder }, std::move(m));
        return;
    }

    const bool simple = props.simple;
    const bool vertical = props.direction == Orientation::Vertical && !simple;
    const bool verticalAxis = props.direction == Orientation::Vertical;

    Semantics sem;
    sem.role = Role::List;

    const auto statusOf = [&](size_t index) -> StepStatus {
        if (items[index].status) return *items[index].status;
        if (static_cast<int>(index) < props.active) return props.finishStatus;
        if (static_cast<int>(index) == props.active) return props.processStatus;
        return StepStatus::Wait;
    };

    Modifier root = std::move(m);
    if (!(root.set & kModGap)) root.gapSize(simple ? Tok::number(Tk::kSpaceSm) : 0.f);
    root.alignItems(simple ? Align::Center : Align::Stretch);
    if (simple) root.wrapItems(true);

    EmitSpec spec;
    spec.kind = ComponentKind::Steps;
    spec.layout = vertical ? LayoutKind::Column : LayoutKind::Row;
    spec.semantics = &sem;

    Emit(spec, std::move(root), [&] {
        const bool clickable = static_cast<bool>(props.onChange);
        for (size_t i = 0; i < items.size(); ++i) {
            if (simple && i > 0) {
                Icon(IconProps{ .size = Tok::number(Tk::kIconSm),
                                .color = Tk::kColorTextPlaceholder,
                                .name = verticalAxis ? Tok::text(Tk::kIconChevronDown)
                                                     : Tok::text(Tk::kIconChevronRight) });
            }
            const StepItem& item = items[i];
            StepProps sp;
            sp.title = item.title;
            sp.description = item.description;
            sp.iconName = item.iconName;
            sp.status = statusOf(i);
            sp.index = static_cast<int>(i);
            sp.count = static_cast<int>(items.size());
            sp.current = props.active == static_cast<int>(i);
            sp.direction = props.direction;
            sp.simple = simple;
            sp.alignCenter = props.alignCenter;
            if (clickable) {
                auto onChange = props.onChange;
                const int at = static_cast<int>(i);
                sp.onClick = [onChange, at] { onChange(at); };
            }
            Modifier sm;
            if (!simple && !vertical) sm.growWeight(1.f);
            Key(static_cast<uint64_t>(i) + 1, [&] { Step(sp, std::move(sm)); });
        }
    });
}

}  // namespace el::ui
