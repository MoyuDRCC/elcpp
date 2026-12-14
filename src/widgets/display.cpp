// 展示类组件实现：Link / Tag / Badge / Divider / Space / Card / GridRow / Col。
// 视觉全部走 token；叶子组件自己画，容器组件只组合原语。
#include "el/widgets/display.h"

#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"
#include "shadow.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace el::ui {
namespace {

// 主题表没有覆盖到的细节常量（17 §4 / §8），集中在这里，避免散落的裸数字
constexpr float kTagCloseGap = 4.f;            // 文字与关闭图标之间
constexpr float kCardTitleHeight = 44.f;       // 标题区高度
constexpr float kBadgeHeight = 15.f;           // 精致紧凑角标高度（避免遮挡主体文字）
constexpr float kBadgeFontSize = 10.f;         // 角标紧凑字号（10px SemiBold）
constexpr float kBadgePadX = 4.5f;             // 多字符角标左右内边距
constexpr float kBadgeDotSize = 7.f;           // 圆点角标直径
constexpr float kBadgeBgAlpha = 0.88f;         // 角标底色微透度（更轻盈、减少遮挡感）
constexpr float kHoverOverlayAlpha = 0.08f;    // 悬停加深：主色叠在底色上的透明度
constexpr float kTagIconRatio = 0.6f;          // 标签图标边长 = 标签高 × 0.6
constexpr float kTagSizeSmRatio = 0.8f;        // 小号标签高 = tag.height × 0.8
constexpr float kTagSizeLgRatio = 1.2f;        // 大号标签高 = tag.height × 1.2

// 小字号字体：token 里只有一套 font.base，这里换字号并把行高交回字体自身，
// 否则 12/13px 的文本会沿用 22px 行高，在 16/20px 高的控件里下坠（17 §4、§5）
FontSpec smallFont(TokenId sizeToken) {
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(sizeToken);
    font.lineHeight = 0.f;
    return font;
}

// ---------------- Link ----------------
struct LinkVisual : VisualBase {
    std::wstring text;
    std::wstring icon;
    bool iconRight = false;
    float iconSize = 0.f;
    float gap = 0.f;
    FontSpec font;
    Color color;
    Color hoverColor;
    Color disabledColor;
    bool disabled = false;
    bool underlineAlways = false;
    bool underlineHover = true;
};

Size measureLink(const void* raw, const Constraints& c) {
    const auto& visual = *static_cast<const LinkVisual*>(raw);
    const Size text = measureText(visual.text, visual.font, c.maxW, false);
    if (visual.icon.empty()) return text;
    return { text.w + visual.iconSize + visual.gap, std::max(text.h, visual.iconSize) };
}

void drawLink(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const LinkVisual*>(raw);
    const float h = visual.disabled ? 0.f : std::max(visual.hoverT, visual.activeT);
    const Color color = visual.disabled ? visual.disabledColor : visual.color.mix(visual.hoverColor, h);
    float textX = visual.content.x;
    float textRight = visual.content.right();
    const float iconY = visual.content.y + (visual.content.h - visual.iconSize) * 0.5f;
    if (!visual.icon.empty()) {
        const float iconX = visual.iconRight ? visual.content.right() - visual.iconSize : visual.content.x;
        canvas.drawSvg(SvgRef{ visual.icon.c_str() }, Rect{ iconX, iconY, visual.iconSize, visual.iconSize }, color);
        if (visual.iconRight) textRight -= visual.iconSize + visual.gap;
        else textX += visual.iconSize + visual.gap;
    }
    const float avail = std::max(0.f, textRight - textX);
    const float textW = std::min(avail, measureText(visual.text, visual.font, kInfinity, false).w);
    paintText(canvas, visual.text, visual.font, Rect{ textX, visual.content.y, avail, visual.content.h }, color,
              Align::Start, false, false);
    const float lineAlpha = visual.underlineAlways ? 1.f : (visual.underlineHover ? h : 0.f);
    if (!visual.disabled && lineAlpha > 0.01f) {
        const float thickness = Tok::number(Tk::kBorderWidth);
        const float y = visual.content.bottom() - thickness;
        canvas.drawLine({ textX, y }, { textX + textW, y }, color.withAlpha(lineAlpha), thickness);
    }
}

// ---------------- Tag ----------------
struct TagVisual : VisualBase {
    std::wstring text;
    std::wstring icon;
    FontSpec font;
    Color bg;
    Color border;
    Color fg;
    bool closable = false;
    bool bordered = true;
    bool interactive = false;   // 关闭/点击/显式命中：悬停才叠加深色
    float radius = 0.f;
    float padX = 0.f;
    float iconSize = 0.f;
    float height = 0.f;
    float gap = 0.f;
};

// 关闭图标的矩形与命中区都从 bounds 推导，保证绘制与点击一致
Rect tagCloseRect(const Rect& bounds, float padX, float iconSize) {
    return { bounds.right() - padX - iconSize, bounds.y + (bounds.h - iconSize) * 0.5f, iconSize, iconSize };
}

Size measureTag(const void* raw, const Constraints& c) {
    const auto& visual = *static_cast<const TagVisual*>(raw);
    float width = visual.padX * 2.f + measureText(visual.text, visual.font, c.maxW, false).w;
    if (!visual.icon.empty()) width += visual.iconSize + visual.gap;
    if (visual.closable) width += visual.gap + visual.iconSize;
    return { width, visual.height };
}

void drawTag(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const TagVisual*>(raw);
    const Rect& box = visual.bounds;
    canvas.fillRoundRect(box, visual.radius, visual.bg);
    // 悬停：主色以低透明度平滑叠在底色上，只加深不换色（17 §4）
    if (visual.interactive && visual.hoverT > 0.01f) {
        canvas.fillRoundRect(box, visual.radius, visual.fg.withAlpha(kHoverOverlayAlpha * visual.hoverT));
    }
    // 1px 极细语义描边：扁平风格下的精致轮廓
    if (visual.bordered && visual.border.a() > 0) {
        canvas.strokeRoundRect(box, visual.radius, visual.border, Tok::number(Tk::kBorderWidth));
    }

    float x = box.x + visual.padX;
    if (!visual.icon.empty()) {
        const Rect icon{ x, box.y + (box.h - visual.iconSize) * 0.5f, visual.iconSize, visual.iconSize };
        canvas.drawSvg(SvgRef{ visual.icon.c_str() }, icon, visual.fg);
        x = icon.right() + visual.gap;
    }
    const float tail = visual.closable ? kTagCloseGap + visual.iconSize + visual.padX : visual.padX;
    const Rect textRect{ x, box.y, std::max(0.f, box.right() - x - tail), box.h };
    paintText(canvas, visual.text, visual.font, textRect, visual.fg, Align::Start, false, true);
    if (visual.closable) {
        const Rect icon = tagCloseRect(box, visual.padX, visual.iconSize);
        canvas.drawSvg(SvgRef{ Tok::text(Tk::kIconClose).c_str() }, icon, visual.fg.withAlpha(0.85f));
    }
}

// ---------------- Badge ----------------
struct BadgeVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    Color bg;
    Color fg;
    bool dot = false;
};

Size measureBadge(const void* raw, const Constraints& c) {
    const auto& visual = *static_cast<const BadgeVisual*>(raw);
    if (visual.dot) return { kBadgeDotSize, kBadgeDotSize };
    // 单字符保持正圆（宽 = 高），多字符按内容紧致收宽
    const float width = measureText(visual.label, visual.font, c.maxW, false).w + kBadgePadX * 2.f;
    return { std::max(kBadgeHeight, std::ceil(width)), kBadgeHeight };
}

void drawBadge(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const BadgeVisual*>(raw);
    const Color cutout = Tok::color(Tk::kColorBgCard).withAlpha(0.84f);
    if (visual.dot) {
        canvas.fillEllipse(visual.bounds.inset(-1.25f), cutout);
        canvas.fillEllipse(visual.bounds, visual.bg);
        return;
    }
    const float r = visual.bounds.h * 0.5f;
    canvas.fillRoundRect(visual.bounds.inset(-1.25f), r + 1.25f, cutout);
    canvas.fillRoundRect(visual.bounds, r, visual.bg);
    paintText(canvas, visual.label, visual.font, visual.content, visual.fg, Align::Center, false, false);
}

// ---------------- Divider ----------------
struct DividerVisual : VisualBase {
    bool vertical = false;
    BorderStyle style = BorderStyle::Solid;
    DividerPosition pos = DividerPosition::Center;
    std::wstring text;
    FontSpec font;
    Color line;
    Color textColor;
    float gap = 0.f;
};

// 一条分割线段：实线直画，虚线/点线走原生硬件虚线画笔
void drawRule(Canvas& canvas, Point a, Point b, Color color, float thickness, BorderStyle style) {
    if (style == BorderStyle::Solid) {
        canvas.drawLine(a, b, color, thickness);
        return;
    }
    const float on = style == BorderStyle::Dotted ? thickness : thickness * 5.f;
    const float off = style == BorderStyle::Dotted ? thickness * 2.2f : thickness * 3.f;
    canvas.drawLineDashed(a, b, color, thickness, on, off);
}

Size measureDivider(const void* raw, const Constraints& c) {
    const auto& visual = *static_cast<const DividerVisual*>(raw);
    const float thickness = Tok::number(Tk::kBorderWidth);
    // 垂直分割线只占 1px：高度由调用方的尺寸决定（17 §6）
    if (visual.vertical) return { thickness, 0.f };
    // 水平分割线自己撑满可用宽；无界（如放进 Row）时退化为 0 宽
    const float width = isFinite(c.maxW) ? c.maxW : 0.f;
    if (visual.text.empty()) return { width, thickness };
    return { width, measureText(visual.text, visual.font, kInfinity, false).h };
}

void drawDivider(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const DividerVisual*>(raw);
    const float thickness = Tok::number(Tk::kBorderWidth);
    if (visual.vertical) {
        const float x = visual.content.x + (visual.content.w - thickness) * 0.5f;
        drawRule(canvas, { x + thickness * 0.5f, visual.content.y },
                 { x + thickness * 0.5f, visual.content.bottom() }, visual.line, thickness, visual.style);
        return;
    }
    const float y = visual.content.y + (visual.content.h - thickness) * 0.5f + thickness * 0.5f;
    if (visual.text.empty()) {
        drawRule(canvas, { visual.content.x, y }, { visual.content.right(), y }, visual.line, thickness,
                 visual.style);
        return;
    }
    // 有文字：按 Left / Center / Right 摆文案，两侧留 gap
    const float textWidth = measureText(visual.text, visual.font, kInfinity, false).w;
    const float minSide = 20.f;
    float textX = visual.content.x + (visual.content.w - textWidth) * 0.5f;
    if (visual.pos == DividerPosition::Left) {
        textX = visual.content.x + minSide + visual.gap;
    } else if (visual.pos == DividerPosition::Right) {
        textX = visual.content.right() - minSide - visual.gap - textWidth;
    }
    textX = std::clamp(textX, visual.content.x, std::max(visual.content.x, visual.content.right() - textWidth));
    const float leftEnd = std::max(visual.content.x, textX - visual.gap);
    const float rightStart = std::min(visual.content.right(), textX + textWidth + visual.gap);
    drawRule(canvas, { visual.content.x, y }, { leftEnd, y }, visual.line, thickness, visual.style);
    drawRule(canvas, { rightStart, y }, { visual.content.right(), y }, visual.line, thickness, visual.style);
    paintText(canvas, visual.text, visual.font, Rect{ textX, visual.content.y, textWidth, visual.content.h },
              visual.textColor, Align::Start, false, false);
}

// ---------------- Empty ----------------
struct EmptyBadgeVisual : VisualBase {
    std::wstring iconName;
    float size = 52.f;
    Color ringBg;
    Color coreBg;
    Color border;
    Color iconFg;
};

Size measureEmptyBadge(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const EmptyBadgeVisual*>(raw);
    return { v.size, v.size };
}

void drawEmptyBadge(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const EmptyBadgeVisual*>(raw);
    canvas.fillEllipse(v.bounds, v.ringBg);
    const Rect core = v.bounds.inset(std::max(4.f, v.size * 0.12f));
    canvas.fillEllipse(core, v.coreBg);
    canvas.strokeRoundRect(core, core.w * 0.5f, v.border, 1.f);
    const float iconPad = core.w * 0.27f;
    canvas.drawSvg(SvgRef{ v.iconName.c_str() }, core.inset(iconPad), v.iconFg);
}

// ---------------- Card ----------------
struct CardVisual : VisualBase {
    Color bg;
    Color border;
    Color borderHover;
    float radius = 0.f;
    bool shadowAlways = true;
    bool shadowHover = false;
    bool hoverable = false;
};

void drawCard(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const CardVisual*>(raw);
    const Rect& box = visual.bounds;
    const float radius = visual.radius;
    const bool dark = Theme::current().dark();
    const float h = visual.hoverable ? visual.hoverT : 0.f;
    if (visual.shadowAlways) {
        const detail::ShadowStyle s = h > 0.01f
                                          ? detail::lerpShadow(detail::kCardShadow, detail::kCardHoverShadow, h)
                                          : detail::kCardShadow;
        detail::drawSoftShadow(canvas, box, radius, dark, s);
    } else if (visual.shadowHover && h > 0.01f) {
        detail::drawSoftShadow(canvas, box, radius, dark, detail::kCardHoverShadow, h);
    }
    canvas.fillRoundRect(box, radius, visual.bg);
    canvas.strokeRoundRect(box, radius, visual.border.mix(visual.borderHover, h), Tok::number(Tk::kBorderWidth));
}

}  // namespace

void Link(const LinkProps& props, Modifier m) {
    auto visual = std::make_shared<LinkVisual>();
    visual->text = std::wstring(props.text);
    visual->icon = std::wstring(props.iconName);
    visual->iconRight = props.iconRight;
    visual->iconSize = Tok::number(Tk::kIconSm);
    visual->gap = Tok::number(Tk::kSpaceXs);
    visual->font = Tok::font(Tk::kFontBase);
    visual->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    // 类型扩展：0 默认 / 1 主要 / 2 危险 / 3 成功 / 4 警告 / 5 信息
    const TokenId toneTok = props.type == 1   ? Tk::kColorPrimary
                            : props.type == 2 ? Tk::kColorDanger
                            : props.type == 3 ? Tk::kColorSuccess
                            : props.type == 4 ? Tk::kColorWarning
                            : props.type == 5 ? Tk::kColorInfo
                                              : Tk::kColorTextLink;
    const bool dark = Theme::current().dark();
    visual->color = Tok::color(toneTok);
    visual->hoverColor = props.type == 0
                             ? Tok::color(Tk::kColorPrimaryHover)
                             : Tok::color(toneTok).adjustLightness(dark ? 0.08f : -0.08f);
    visual->disabledColor = Tok::color(Tk::kColorTextDisabled);
    visual->disabled = props.disabled;
    // 下划线三态：Always 常显；Hover 悬停（underlineOnHover = false 等价 Never）
    const bool underlined = Tok::number(Tk::kLinkUnderlineOnHover) > 0.f;
    visual->underlineAlways = underlined && props.underline == LinkUnderline::Always;
    visual->underlineHover = underlined && props.underlineOnHover && props.underline == LinkUnderline::Hover;

    EmitSpec spec;
    spec.kind = ComponentKind::Link;
    spec.visual = visual;
    spec.measure = measureLink;
    spec.draw = drawLink;
    spec.interactionPaint = props.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::Animated;
    spec.focusable = !props.disabled;

    // 指针走统一点击判定，键盘补 Enter / Space（17 §2）；href 只在 onClick 缺省时生效
    std::wstring href(props.href);
    auto activate = [onClick = props.onClick, href = std::move(href)] {
        if (onClick) onClick();
        else if (!href.empty()) platform().openUrl(href);
    };
    Semantics linkSem;
    linkSem.role = Role::Link;
    linkSem.label = visual->text;
    linkSem.disabled = props.disabled;
    linkSem.focusable = !props.disabled;
    if (!props.disabled) linkSem.invoke = activate;
    spec.semantics = &linkSem;
    EventFn click = makeClickHandler(activate);
    spec.onEvent = [activate, click = std::move(click)](Event& e) -> bool {
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            activate();
            e.stop();
            return true;
        }
        return click(e);
    };
    spec.onEvent = disabledGuard(props.disabled, std::move(spec.onEvent));
    applyCursor(m, props.disabled);
    Emit(spec, m);
}

void Tag(const TagProps& props, Modifier m) {
    auto visual = std::make_shared<TagVisual>();
    visual->text = std::wstring(props.text);
    visual->icon = std::wstring(props.iconName);
    visual->font = smallFont(props.size == ControlSize::Lg ? Tk::kFontSizeBase : Tk::kFontSizeXs);
    visual->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));

    Color tone = Tok::color(Tk::kColorTextRegular);
    Color subtle = Tok::color(Tk::kColorBgHover);
    switch (props.type) {
        case 1: tone = Tok::color(Tk::kColorSuccess); subtle = Tok::color(Tk::kColorSuccessSubtle); break;
        case 2: tone = Tok::color(Tk::kColorWarning); subtle = Tok::color(Tk::kColorWarningSubtle); break;
        case 3: tone = Tok::color(Tk::kColorDanger); subtle = Tok::color(Tk::kColorDangerSubtle); break;
        case 4: tone = Tok::color(Tk::kColorPrimary); subtle = Tok::color(Tk::kColorPrimarySubtle); break;
        default: break;
    }
    // 显式主色优先：浅底 0.12、文字实色、Plain 边框实色，其余按 type 推导（17 §4）
    const bool custom = props.color.a() > 0;
    if (custom) tone = props.color;
    const Color solidTone = custom ? tone : (props.type == 0 ? Tok::color(Tk::kColorInfo) : tone);
    switch (props.effect) {
        case TagEffect::Dark:
            visual->bg = solidTone;
            visual->fg = Tok::color(Tk::kColorTextOnPrimary);
            visual->border = solidTone;
            break;
        case TagEffect::Plain:
            visual->bg = Tok::color(Tk::kColorBgCard);
            visual->fg = tone;
            visual->border = custom ? tone
                                    : (props.type == 0 ? Tok::color(Tk::kColorBorderBase) : tone.withAlpha(0.45f));
            break;
        default:
            visual->bg = custom ? tone.withAlpha(0.12f) : subtle;
            visual->fg = tone;
            visual->border = props.type == 0 && !custom ? Tok::color(Tk::kColorBorderBase) : tone.withAlpha(0.26f);
            break;
    }
    // 尺寸档：高度围绕 tag.height 缩放，图标与圆角跟着高度走
    const float ratio = props.size == ControlSize::Sm   ? kTagSizeSmRatio
                        : props.size == ControlSize::Lg ? kTagSizeLgRatio
                                                        : 1.f;
    visual->height = Tok::number(Tk::kTagHeight) * ratio;
    visual->iconSize = visual->height * kTagIconRatio;
    visual->gap = kTagCloseGap;
    visual->closable = props.closable;
    visual->bordered = props.bordered;
    visual->radius = props.round ? visual->height * 0.5f : Tok::number(Tk::kTagRadius);
    visual->padX = Tok::number(Tk::kTagPaddingX);
    visual->interactive = props.closable || props.hit || props.onClick != nullptr;

    EmitSpec spec;
    spec.kind = ComponentKind::Tag;
    spec.visual = visual;
    spec.measure = measureTag;
    spec.draw = drawTag;
    spec.interactionPaint = visual->interactive ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
    // 无关闭/点击时不响应指针，点击留给父节点（17 §4）
    spec.hitTestable = visual->interactive;
    if (visual->interactive) {
        const bool closable = props.closable;
        const bool clickable = props.onClick != nullptr;
        spec.onEvent = [padX = visual->padX, iconSize = visual->iconSize, closable, clickable,
                        onClose = std::move(props.onClose), onClick = props.onClick](Event& e) -> bool {
            if ((e.type != EventType::PointerDown && e.type != EventType::PointerUp) || e.button != 0) return false;
            if (closable) {
                // 只有落在关闭命中区里的指针事件才消费
                const Rect icon = tagCloseRect(e.bounds, padX, iconSize);
                const float hit = Tok::number(Tk::kIconSm);   // 命中区外扩到 icon.sm（17 §4）
                const Rect area{ icon.x + (icon.w - hit) * 0.5f, icon.y + (icon.h - hit) * 0.5f, hit, hit };
                if (area.contains(e.windowPos)) {
                    if (e.type == EventType::PointerUp && onClose) onClose();
                    e.stop();
                    return true;
                }
            }
            if (!clickable) return false;   // 仅声明 hit：不消费，父节点照常收到事件
            if (e.type == EventType::PointerUp && e.insideBounds()) {
                onClick();
            }
            e.stop();
            return true;
        };
        m.cursorShape(CursorShape::Hand);
    }
    Semantics tagSem;
    tagSem.role = visual->interactive ? Role::Button : Role::Status;
    tagSem.label = visual->text;
    if (props.onClick) tagSem.invoke = props.onClick;
    else if (props.closable && props.onClose) tagSem.invoke = props.onClose;
    spec.semantics = &tagSem;
    Emit(spec, m);
}

void Badge(const BadgeProps& props, Modifier m) {
    const bool hasStr = !props.value.empty();
    const bool hasContent = static_cast<bool>(props.content);
    const bool visible = !props.hidden && (props.dot || hasStr || hasContent || props.showZero || props.count > 0);
    // 角标叠在子元素右上角：Stack 只取最大尺寸，角标不参与布局（17 §5）
    Stack(std::move(m), [&] {
        if (props.child) props.child();
        if (!visible) return;

        TokenId bgTok = Tk::kColorDanger;
        switch (props.type) {
            case 1: bgTok = Tk::kColorPrimary; break;
            case 2: bgTok = Tk::kColorSuccess; break;
            case 3: bgTok = Tk::kColorWarning; break;
            case 4: bgTok = Tk::kColorInfo; break;
            default: break;
        }
        const Color rawBg = props.color.a() > 0 ? props.color : Tok::color(bgTok);
        const Color bg = rawBg.withAlpha((static_cast<float>(rawBg.a()) / 255.f) * kBadgeBgAlpha);
        const Color fg = Tok::color(Tk::kColorTextOnPrimary);
        if (hasContent) {
            // 自定义内容：真容器承载任意子节点（图标、文本），右上角自然悬挑避免压住主体
            Box(Modifier{}
                    .background(bg)
                    .radius(kBadgeHeight * 0.5f)
                    .border(Tok::color(Tk::kColorBgCard).withAlpha(0.84f), 1.25f)
                    .padding(Edges{ kBadgePadX, 0.f, kBadgePadX, 0.f })
                    .minSize(0.f, kBadgeHeight)
                    .alignItems(Align::End)
                    .justifyContent(Justify::Center)
                    .translate(6.f + props.offset.x, -5.f + props.offset.y),
                [&] { props.content(); });
            return;
        }

        auto visual = std::make_shared<BadgeVisual>();
        visual->font = Tok::font(Tk::kFontBase);
        visual->font.size = kBadgeFontSize;
        visual->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
        visual->font.lineHeight = 0.f;
        visual->font.tabularNums = true;
        visual->bg = bg;
        visual->fg = fg;
        visual->dot = props.dot;
        if (!props.dot) {
            if (hasStr) visual->label = std::wstring(props.value);
            else visual->label = props.count > props.max ? std::to_wstring(props.max) + L"+" : std::to_wstring(props.count);
        }

        // 角标向外侧右上肩微悬挑，避免遮挡主体文字（同时叠加调用方 offset）
        float shiftX = props.offset.x;
        float shiftY = props.offset.y;
        if (props.dot) {
            shiftX += 2.5f;
            shiftY -= 2.5f;
        } else {
            const float textW = measureText(visual->label, visual->font, kInfinity, false).w;
            const float pillW = std::max(kBadgeHeight, std::ceil(textW + kBadgePadX * 2.f));
            shiftX += std::round(pillW * 0.45f);
            shiftY -= std::round(kBadgeHeight * 0.35f);
        }

        Semantics badgeSem;
        badgeSem.role = Role::Status;
        badgeSem.label = visual->label;

        EmitSpec spec;
        spec.kind = ComponentKind::Badge;
        spec.visual = visual;
        spec.measure = measureBadge;
        spec.draw = drawBadge;
        spec.hitTestable = false;   // 角标不吞指针：点击穿透到被标注的元素
        if (!visual->label.empty()) spec.semantics = &badgeSem;
        Emit(spec, Modifier{}.alignItems(Align::End).translate(shiftX, shiftY));
    });
}

void Divider(const DividerProps& props, Modifier m) {
    auto visual = std::make_shared<DividerVisual>();
    visual->vertical = props.orientation == Orientation::Vertical;
    visual->style = props.dashed ? BorderStyle::Dashed : props.borderStyle;
    visual->pos = props.contentPosition;
    visual->text = visual->vertical ? std::wstring{} : std::wstring(props.text);
    visual->font = smallFont(Tk::kFontSizeXs);
    visual->line = Tok::color(Tk::kColorBorderLight);
    visual->textColor = Tok::color(Tk::kColorTextSecondary);
    visual->gap = Tok::number(Tk::kSpaceMd);

    EmitSpec spec;
    spec.kind = ComponentKind::Divider;
    spec.visual = visual;
    spec.measure = measureDivider;
    spec.draw = drawDivider;
    spec.hitTestable = false;
    Semantics divSem;
    divSem.role = Role::Separator;
    divSem.label = visual->text;
    spec.semantics = &divSem;
    Emit(spec, m);
}

void Space(const SpaceProps& props, Modifier m, Slot content) {
    // 纯间距容器：gap = size，两侧不加 padding；交叉轴按最大子项对齐，不拉伸（17 §7）
    m.gapSize(Tok::number(props.size)).alignItems(props.alignment);
    if (props.wrap) m.wrapItems(true);
    EmitSpec spec;
    spec.kind = ComponentKind::Space;
    spec.layout = props.direction == Orientation::Horizontal ? LayoutKind::Row : LayoutKind::Column;
    Emit(spec, std::move(m), std::move(content));
}

void Space(const SpaceProps& props, Modifier m, std::initializer_list<Slot> items) {
    // 多子项：相邻项之间插入 spacer；fill 时每项套一层等权占位盒（子项自身无法被注入 grow）
    m.gapSize(Tok::number(props.size)).alignItems(props.alignment);
    if (props.wrap) m.wrapItems(true);
    EmitSpec spec;
    spec.kind = ComponentKind::Space;
    spec.layout = props.direction == Orientation::Horizontal ? LayoutKind::Row : LayoutKind::Column;
    const float ratio = std::max(0.01f, props.fillRatio);
    Emit(spec, std::move(m), [&] {
        bool first = true;
        for (const Slot& item : items) {
            if (!first && props.spacer) props.spacer();
            first = false;
            if (props.fill) Box(Modifier{}.growWeight(ratio), item);
            else if (item) item();
        }
    });
}

void Card(const CardProps& props, Modifier m, Slot content) {
    const float padding = props.padding >= 0.f ? props.padding : Tok::number(Tk::kCardPadding);
    // shadow = false 与 Never 等价；Hover 只在悬停时压阴影
    const ShadowMode mode = props.shadow ? props.shadowMode : ShadowMode::Never;
    auto visual = std::make_shared<CardVisual>();
    visual->bg = Tok::color(Tk::kColorBgCard);
    visual->border = Tok::color(Tk::kColorBorderLight);
    visual->borderHover = Tok::color(Tk::kColorBorderBase);
    visual->radius = Tok::number(Tk::kCardRadius);
    visual->shadowAlways = mode == ShadowMode::Always;
    visual->shadowHover = mode == ShadowMode::Hover;
    visual->hoverable = props.hoverable || mode == ShadowMode::Hover;

    Semantics cardSem;
    cardSem.role = Role::Group;
    cardSem.label = std::wstring(props.title);

    EmitSpec spec;
    spec.kind = ComponentKind::Card;
    spec.visual = visual;
    spec.draw = drawCard;
    spec.layout = LayoutKind::Column;
    if (!props.title.empty()) spec.semantics = &cardSem;
    if (visual->hoverable) {
        spec.interactionPaint = InteractionPaintPolicy::Animated;
        // 引擎只给"有事件处理器或可聚焦"的节点挂 hover，这里用空处理器接入（17 §8）
        spec.onEvent = [](Event&) { return false; };
    }
    if (props.hoverable) m.cursorShape(CursorShape::Hand);

    Emit(spec, std::move(m), [&] {
        // 标题区高 44 + 极细 1px 分隔线，内容区 padding；不裁剪子节点，弹层可越出卡片
        const bool hasExtra = static_cast<bool>(props.extra);
        if (props.header) {
            // 自定义头部：整块替换 title + extra，下方仍画同一条分隔线
            Row(Modifier{}
                    .minSize(0.f, kCardTitleHeight)
                    .padding(Edges{ padding, 0.f, padding, 0.f })
                    .alignItems(Align::Center),
                [&] { props.header(); });
            Divider({});
        } else if (!props.title.empty() || hasExtra) {
            FontSpec titleFont = Tok::font(Tk::kFontBase);
            titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
            Row(Modifier{}
                    .fixedHeight(kCardTitleHeight)
                    .padding(Edges{ padding, 0.f, padding, 0.f })
                    .gapSize(Tok::number(Tk::kSpaceSm))
                    .alignItems(Align::Center),
                [&] {
                    if (!props.title.empty()) {
                        Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, true,
                                        Align::Start, &titleFont },
                             Modifier{}.growWeight(1.f));
                    } else {
                        Box(Modifier{}.growWeight(1.f));
                    }
                    if (hasExtra) props.extra();
                });
            Divider({});
        }
        // 内容区在卡片有确定高度时吃满剩余空间（Table 之类的定高子节点靠它拿到有限高度）
        Column(Modifier{}.growWeight(1.f).padding(padding), [&] {
            if (content) content();
        });
        // 底部操作区：1px 极细线 + 内边距 + 右对齐；footer 为空时整块不占位（17 §8）
        if (props.footer) {
            Box(Modifier{}.fixedHeight(Tok::number(Tk::kBorderWidth))
                    .background(Tok::color(Tk::kColorBorderLighter)));
            Row(Modifier{}.padding(padding).gapSize(Tok::number(Tk::kSpaceSm)).justifyContent(Justify::End),
                [&] { props.footer(); });
        }
    });
}

void GridRow(const GridRowProps& props, Modifier m, Slot content) {
    // 24 栅格行：gutter 即列间距，span 由 Col 的 grow 权重表达（17 §9）
    m.gapSize(props.gutter).alignItems(props.align).justifyContent(props.justify);
    EmitSpec spec;
    spec.kind = ComponentKind::RowCol;
    spec.layout = LayoutKind::Row;
    Emit(spec, std::move(m), std::move(content));
}

void Col(const ColProps& props, Modifier m, Slot content) {
    const int span = std::clamp(props.span, 1, 24);
    // offset 用前置占位表达：占位与列共用 grow 权重体系，随行宽等比换算
    if (props.offset > 0) {
        EmitSpec spacer;
        spacer.kind = ComponentKind::RowCol;
        spacer.layout = LayoutKind::Column;
        Emit(spacer, Modifier{}.growWeight(static_cast<float>(props.offset)));
    }
    m.growWeight(static_cast<float>(span));
    EmitSpec spec;
    spec.kind = ComponentKind::RowCol;
    spec.layout = LayoutKind::Column;
    Emit(spec, std::move(m), std::move(content));
}

void Empty(const EmptyProps& props, Modifier m, Slot footer) {
    Modifier colMod = std::move(m);
    if (!(colMod.set & kModPadding)) colMod.padding(Tok::number(Tk::kSpaceXl));
    colMod.gapSize(Tok::number(Tk::kSpaceSm)).alignItems(Align::Center).justifyContent(Justify::Center);
    EmitSpec root;
    root.kind = ComponentKind::Empty;
    root.layout = LayoutKind::Column;
    Emit(root, std::move(colMod), [&] {
        if (props.image) {
            // 自定义占位图：整块替换默认的图标徽章
            props.image();
        } else {
            auto bv = std::make_shared<EmptyBadgeVisual>();
            bv->iconName = props.iconName.empty() ? L"inbox" : std::wstring(props.iconName);
            bv->size = std::max(28.f, props.imageSize);
            bv->ringBg = Tok::color(Tk::kColorBgHover).withAlpha(0.75f);
            bv->coreBg = Tok::color(Tk::kColorBgCard);
            bv->border = Tok::color(Tk::kColorBorderLight);
            bv->iconFg = Tok::color(Tk::kColorTextPlaceholder);
            EmitSpec badge;
            badge.kind = ComponentKind::Empty;
            badge.visual = bv;
            badge.measure = measureEmptyBadge;
            badge.draw = drawEmptyBadge;
            badge.hitTestable = false;
            Emit(badge, Modifier{});
        }

        if (!props.description.empty()) {
            Text(TextProps{ props.description, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true, Align::Center });
        }
        if (footer) {
            Box(Modifier{}.padding(Edges{ 0.f, 4.f, 0.f, 0.f }), std::move(footer));
        }
    });
}

namespace {

struct TextShimmerTick {
    bool armed = false;
    Rect dirty{};
};

struct TextShimmerVisual : VisualBase {
    std::wstring text;
    float fontSize = 13.f;
    int weight = 500;
    Color baseColor{};
    Color highlightColor{};
    int periodMs = 1500;
    float bandWidth = 0.32f;
    bool active = true;
    bool ellipsis = true;
    mutable float cachedMeasureW = -1.f;
    mutable float cachedTextW = 0.f;
    mutable std::shared_ptr<TextShimmerTick> tick = std::make_shared<TextShimmerTick>();
};

void drawTextShimmer(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const TextShimmerVisual*>(vp);
    if (v.text.empty()) return;
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = v.fontSize;
    font.weight = v.weight;
    font.lineHeight = 0.f;
    const Rect r = v.content;
    // 1. 先绘制底色文本
    paintText(c, v.text, font, r, v.baseColor, Align::Start, false, v.ellipsis);
    if (!v.active || isReducedMotion()) return;

    // 每次绘制同步最新窗口可视坐标（叠加祖先变换与滚动裁剪），确保滚动后局部标脏不越界
    if (v.tick) {
        const Rect mapped = mapPaintRectToWindow(v.bounds);
        const Rect clip = currentPaintClipRect();
        v.tick->dirty = clip.empty() ? mapped : mapped.intersect(clip);
    }

    // 2. 对齐原版 TextShimmer 1.5s 周期（前 2/3 活跃扫光 + 后 1/3 静息停顿）+ 4 阶柔和羽化带，30fps 局部脏区节流
    const double now = animationNowMs();
    const double period = static_cast<double>(std::max(300, v.periodMs));
    const double rawPhase = std::fmod(now, period) / period;
    constexpr double kActiveSpan = 2.0 / 3.0;
    if (rawPhase < kActiveSpan) {
        if (std::fabs(v.cachedMeasureW - r.w) > 0.5f) {
            v.cachedMeasureW = r.w;
            v.cachedTextW = std::min(r.w, std::max(24.f, measureText(v.text, font, r.w, false).w));
        }
        const float sweep = static_cast<float>(rawPhase / kActiveSpan);
        const float textW = v.cachedTextW;
        const float bandW = std::max(24.f, textW * std::clamp(v.bandWidth, 0.22f, 0.65f));
        const float centerX = r.x - bandW * 0.5f + sweep * (textW + bandW);

        static constexpr float kBandFracs[4] = { 1.00f, 0.74f, 0.50f, 0.28f };
        static constexpr float kBandAlphas[4] = { 0.22f, 0.48f, 0.76f, 1.00f };
        for (int bi = 0; bi < 4; ++bi) {
            const float halfW = bandW * 0.5f * kBandFracs[bi];
            const float x0 = std::max(r.x, centerX - halfW);
            const float x1 = std::min(r.right(), centerX + halfW);
            if (x1 - x0 <= 0.5f) continue;
            c.pushClip(Rect{ x0, r.y, x1 - x0, r.h });
            paintText(c, v.text, font, r, v.baseColor.mix(v.highlightColor, kBandAlphas[bi]),
                      Align::Start, false, v.ellipsis);
            c.popClip();
        }
        if (v.tick && !v.tick->armed) {
            v.tick->armed = true;
            std::weak_ptr<TextShimmerTick> weakTick = v.tick;
            postDelayed(1.0 / 30.0, [weakTick] {
                if (auto t = weakTick.lock()) {
                    t->armed = false;
                    requestPaintRect(t->dirty);
                }
            });
        }
    } else if (v.tick && !v.tick->armed) {
        // 1/3 静息停顿期内仅定时唤醒下一周期首帧（+4ms 安全裕度避免浮点边界提前唤醒停滞）
        v.tick->armed = true;
        std::weak_ptr<TextShimmerTick> weakTick = v.tick;
        const double remSec = std::max(0.016, (1.0 - rawPhase) * period / 1000.0 + 0.004);
        postDelayed(remSec, [weakTick] {
            if (auto t = weakTick.lock()) {
                t->armed = false;
                requestPaintRect(t->dirty);
            }
        });
    }
}

Size measureTextShimmer(const void* vp, const Constraints& cs) {
    const auto& v = *static_cast<const TextShimmerVisual*>(vp);
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = v.fontSize;
    font.weight = v.weight;
    font.lineHeight = 0.f;
    const Size s = measureText(v.text, font, cs.maxW > 0.f ? cs.maxW : 1000.f, false);
    return { std::min(s.w, cs.maxW > 0.f ? cs.maxW : s.w), std::max(s.h, v.fontSize * 1.4f) };
}

}  // namespace

void TextShimmer(const TextShimmerProps& props, Modifier m) {
    auto vis = std::make_shared<TextShimmerVisual>();
    vis->text.assign(props.text);
    vis->fontSize = props.fontSize > 0.f ? props.fontSize : Tok::number(Tk::kFontSizeSm);
    vis->weight = props.weight;
    vis->baseColor = props.baseColor.a() > 0 ? props.baseColor : Tok::color(Tk::kColorTextSecondary);
    if (props.highlightColor.a() > 0) {
        vis->highlightColor = props.highlightColor;
    } else {
        vis->highlightColor = Theme::current().dark() ? Color(0xFFFFFFFFu) : Tok::color(Tk::kColorPrimary);
    }
    vis->periodMs = props.periodMs;
    vis->bandWidth = props.bandWidth;
    vis->active = props.active;
    vis->ellipsis = props.ellipsis;

    EmitSpec spec;
    spec.kind = ComponentKind::TextShimmer;
    spec.interactionPaint = InteractionPaintPolicy::None;
    spec.visual = vis;
    spec.draw = drawTextShimmer;
    spec.measure = measureTextShimmer;
    spec.hitTestable = false;
    Emit(spec, std::move(m));
}

}  // namespace el::ui
