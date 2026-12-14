// 按钮实现：Linear / Raycast 质感（微阴影、顶边微高光、三态配色、尺寸自适应与键盘触发）。
// 虚线描边与按钮组的圆角合并都在绘制期按视觉字段推导，不改变布局协议。
#include "el/widgets/button.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace el::ui {
namespace {

constexpr float kFullTurn = 360.f;
constexpr float kSpinDegPerSec = 260.f;     // 加载圈基础转速
constexpr float kDashLen = 5.f;             // 虚线短划长度
constexpr float kDashGap = 3.f;             // 虚线间隔

// 按钮组上下文：方向 + 序号游标；总数在组内子节点全部发射后回填（合并圆角要用）
struct ButtonGroupCtx {
    Orientation direction = Orientation::Horizontal;
    int* cursor = nullptr;
    std::shared_ptr<int> count;
};

struct ButtonVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    std::wstring icon;        // 空表示无图标
    float iconSize = 0.f;
    float height = 0.f;
    float padX = 0.f;
    float gap = 0.f;
    float minWidth = 0.f;
    float radius = 0.f;
    Corners corners;
    float borderWidth = 0.f;
    bool loading = false;
    bool spinner = true;      // false 时 loading 用小图标代替旋转环
    bool disabled = false;
    bool elevated = false;
    bool dark = false;
    bool circle = false;
    bool iconRight = false;
    bool dashed = false;
    bool link = false;
    bool mergeGroup = false;  // 与相邻按钮合并圆角
    int groupIndex = 0;
    Orientation groupDirection = Orientation::Horizontal;
    std::shared_ptr<int> groupCount;
    double spinStartMs = 0.0;
    // 配色按 常态/悬停/按下 三态保存，绘制期按 state 选择（08 §3）
    Color fill[3];
    Color border[3];
    Color text[3];
    bool hasBorder = false;
    IconStyle iconStyle = IconStyle::Outline;
    bool iconAnimated = false;
    Color cardBackdrop = Color::rgb(0xFFFFFF);
    std::shared_ptr<IconMotionState> iconMotion;
};

// 图标（或加载环）占位宽度：文字存在时才加间距
float leadWidth(const ButtonVisual& v) {
    if (v.icon.empty() && !v.loading) return 0.f;
    return v.label.empty() ? v.iconSize : v.iconSize + v.gap;
}

float labelWidth(const ButtonVisual& v) {
    return v.label.empty() ? 0.f : measureText(v.label, v.font, kInfinity, false).w;
}

// 组内合并圆角：首项保留左（上）端圆角，末项保留右（下）端圆角，中间项全平
Corners cornersOf(const ButtonVisual& v) {
    if (!v.mergeGroup) return v.corners;
    Corners k = v.corners;
    const bool horizontal = v.groupDirection == Orientation::Horizontal;
    const int count = v.groupCount ? *v.groupCount : 0;
    const bool first = v.groupIndex == 0;
    const bool last = count > 0 && v.groupIndex == count - 1;
    if (horizontal) {
        if (!first) {
            k.tl = 0.f;
            k.bl = 0.f;
        }
        if (!last) {
            k.tr = 0.f;
            k.br = 0.f;
        }
    } else {
        if (!first) {
            k.tl = 0.f;
            k.tr = 0.f;
        }
        if (!last) {
            k.bl = 0.f;
            k.br = 0.f;
        }
    }
    return k;
}

// 零重组三态平滑混色：常态 → 悬停 → 按下
Color blendStateColor(const Color (&c)[3], float h, float a) {
    return c[0].mix(c[1], h).mix(c[2], a);
}

Size measureButton(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const ButtonVisual*>(raw);
    if (v.circle || (v.label.empty() && (!v.icon.empty() || v.loading))) {
        return { v.height, v.height };   // 正圆/纯图标按钮保持精致正方形
    }
    return { std::max(v.minWidth, v.padX * 2.f + leadWidth(v) + labelWidth(v)), v.height };
}

void drawButton(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ButtonVisual*>(raw);
    const bool inert = v.disabled || v.loading;
    const float h = inert ? 0.f : v.hoverT;
    const float a = inert ? 0.f : v.activeT;
    const Corners corner = cornersOf(v);

    // 轻微按压触感：扁平按钮按下微缩 1.5%（组内按钮不做缩放，避免接缝错位）
    const bool pressScale = !inert && !v.link && !v.mergeGroup && a > 0.01f;
    if (pressScale) {
        const float sc = 1.f - 0.015f * a;
        c.pushTransform(Mat3x2::scaleAbout(sc, sc, v.bounds.center()));
    }

    const Color fill = blendStateColor(v.fill, h, a);
    const Color border = blendStateColor(v.border, h, a);
    const Color fg = blendStateColor(v.text, h, a);

    // 现代扁平纯色填充 + 锐利 1px 描边（移除拟物渐变、阴影与玻璃顶边高光）
    if (fill.a() > 0) {
        c.fillRoundRect(v.bounds, corner, fill);
    }
    if (v.hasBorder && border.a() > 0) {
        if (v.dashed) c.strokeRoundRectDashed(v.bounds, corner, border, v.borderWidth, kDashLen, kDashGap);
        else c.strokeRoundRect(v.bounds, corner, border, v.borderWidth);
    }

    // 内容整体水平居中；过长时从左边距开始并被按钮矩形裁剪
    const bool hasIcon = !v.icon.empty() || v.loading;
    const float lead = leadWidth(v);
    const float textW = labelWidth(v);
    const float contentPadX = v.label.empty() ? 0.f : v.padX;
    const float startX = v.bounds.x + std::max(contentPadX, (v.bounds.w - lead - textW) * 0.5f);
    c.pushClip(v.bounds);

    const bool rightIcon = v.iconRight && hasIcon && !v.label.empty();
    const float iconX = rightIcon ? (startX + textW + v.gap) : startX;
    const float textX = rightIcon ? startX : (startX + lead);

    if (hasIcon) {
        const Rect box{ iconX, v.bounds.y + (v.bounds.h - v.iconSize) * 0.5f, v.iconSize, v.iconSize };
        if (v.loading && v.spinner) {
            const Point centre = box.center();
            const float strokeWidth = 1.65f;
            const float r = std::max(0.f, v.iconSize * 0.5f - strokeWidth);
            // 底层淡色轨道圆环 + 非对称呼吸伸缩旋转主弧线（Material / Linear 质感）
            Path track;
            addArc(track, centre.x, centre.y, r, 0.f, 359.5f);
            c.strokePath(track, fg.withAlpha(0.20f), strokeWidth);
            const double sec = std::max(0.0, (animationNowMs() - v.spinStartMs) / 1000.0);
            const float breath = static_cast<float>(0.5 - 0.5 * std::cos(sec * 3.6));
            const float sweep = 56.f + 214.f * breath;
            const float headShift = static_cast<float>(std::sin(sec * 3.6) * 28.0);
            const float spinDeg = static_cast<float>(std::fmod(sec * kSpinDegPerSec, kFullTurn)) + headShift;
            Path arc;
            addArc(arc, centre.x, centre.y, r, spinDeg, sweep);
            c.strokePath(arc, fg, strokeWidth);
        } else {
            Color sec(0u);
            if (v.iconStyle == IconStyle::Duotone) {
                const Color base = fill.a() >= 200 ? fill : v.cardBackdrop;
                const Color mixed = base.mix(fg, 0.4f);
                sec = Color((fg.a() << 24) | (mixed.argb & 0x00FFFFFFu));
            }
            float anim = 0.f;
            bool returning = false;
            if (v.iconAnimated && v.iconMotion) {
                const bool hovered = !inert && (v.state & kHover) != 0;
                advanceIconMotion(*v.iconMotion, hovered);
                anim = v.iconMotion->progress;
                returning = v.iconMotion->returning;
            }
            SvgRef svg{ v.icon.c_str(), v.iconStyle, sec, anim, returning };
            c.drawSvg(svg, box, fg);
        }
    }
    if (!v.label.empty()) {
        const float availW = rightIcon
                                 ? std::max(0.f, iconX - v.gap - textX)
                                 : std::max(0.f, v.bounds.right() - textX);
        const Rect textRect{ textX, v.bounds.y, availW, v.bounds.h };
        paintText(c, v.label, v.font, textRect, fg, Align::Start, false, true);
        // 链接形态：悬停时文字下方渐显 1px 下划线
        if (v.link && h > 0.01f && textW > 0.f) {
            const float thickness = Tok::number(Tk::kBorderWidth);
            const float textH = measureText(v.label, v.font, kInfinity, false).h;
            const float y = v.bounds.y + (v.bounds.h - textH) * 0.5f + textH - thickness;
            c.drawLine({ textX, y }, { textX + std::min(textW, availW), y }, fg.withAlpha(h), thickness);
        }
    }
    c.popClip();
    if (pressScale) c.popTransform();

    // 绘制期自续帧（贴合原生 VSync，滚出视口被裁剪后自动停止）
    if (v.loading && v.spinner) requestPaintFrame();
}

// 按钮组内悬停/按下/聚焦时补绘完整描边，避免接缝边被右侧邻居 -1px 负外边距遮挡
void drawButtonGroupOver(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ButtonVisual*>(raw);
    if (!v.mergeGroup || !v.hasBorder || v.disabled || v.loading) return;
    const float hi = std::max({ v.hoverT, v.activeT, v.focusT });
    if (hi <= 0.02f) return;
    const Color border = blendStateColor(v.border, v.hoverT, v.activeT);
    if (border.a() == 0) return;
    const Corners corner = cornersOf(v);
    if (v.dashed) c.strokeRoundRectDashed(v.bounds, corner, border, v.borderWidth, kDashLen, kDashGap);
    else c.strokeRoundRect(v.bounds, corner, border, v.borderWidth);
}

}  // namespace

void Button(const ButtonProps& props, Modifier m) {
    const bool interactive = !props.disabled && !props.loading;
    const bool dark = Theme::current().dark();
    const Color transparent(0u);

    auto v = std::make_shared<ButtonVisual>();
    // 加载态文案替换标签；loadingIconName 非空时用静态图标代替旋转环
    v->label = std::wstring(props.loading && !props.loadingText.empty() ? props.loadingText : props.label);
    v->font = Tok::font(Tk::kFontBase);
    v->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    v->font.lineHeight = 0.f;
    v->loading = props.loading;
    v->disabled = props.disabled;
    v->dark = dark;
    v->circle = props.circle;
    v->iconRight = props.iconRight;
    v->iconStyle = props.iconStyle;
    v->iconAnimated = props.iconAnimated;
    v->cardBackdrop = Tok::color(Tk::kColorBgCard);
    if (props.iconAnimated) {
        v->iconMotion = UseMemo<std::shared_ptr<IconMotionState>>(
            1u, [] { return std::make_shared<IconMotionState>(); });
    }
    if (props.loading && !props.loadingIconName.empty()) {
        v->icon = std::wstring(props.loadingIconName);
        v->spinner = false;
    } else if (!props.iconName.empty()) {
        v->icon = std::wstring(props.iconName);
    } else if (props.icon != kInvalidToken) {
        v->icon = Tok::text(props.icon);
    }

    // 尺寸档：高度、字号、左右留白与随行图标比例协调
    switch (props.size) {
        case ControlSize::Sm:
            v->height = Tok::number(Tk::kButtonHeightSm);
            v->iconSize = 13.f;
            v->padX = Tok::number(Tk::kControlPaddingXSm) + 2.f;
            v->minWidth = 48.f;
            v->font.size = Tok::number(Tk::kFontSizeXs);
            break;
        case ControlSize::Lg:
            v->height = Tok::number(Tk::kButtonHeightLg);
            v->iconSize = 17.f;
            v->padX = Tok::number(Tk::kControlPaddingXLg) + 2.f;
            v->minWidth = 72.f;
            v->font.size = Tok::number(Tk::kFontSizeBase) + 1.f;
            break;
        default:
            v->height = Tok::number(Tk::kButtonHeightMd);
            v->iconSize = 15.f;
            v->padX = Tok::number(Tk::kButtonPaddingX);
            v->minWidth = Tok::number(Tk::kButtonMinWidth);
            v->font.size = Tok::number(Tk::kFontSizeBase);
            break;
    }
    v->gap = Tok::number(Tk::kButtonGap);
    const float baseRadius = (props.size == ControlSize::Sm)
                                 ? std::min(Tok::number(Tk::kButtonRadius), Tok::number(Tk::kRadiusSm))
                                 : Tok::number(Tk::kButtonRadius);
    v->radius = (props.round || props.circle) ? v->height * 0.5f : baseRadius;
    v->corners = Corners(v->radius);
    v->borderWidth = Tok::number(Tk::kBorderWidth);

    const Color primary = Tok::color(Tk::kColorPrimary);
    const Color borderBase = Tok::color(Tk::kColorBorderBase);
    const Color bgCard = Tok::color(Tk::kColorBgCard);
    const Color bgHover = Tok::color(Tk::kColorBgHover);
    const Color bgActive = Tok::color(Tk::kColorBgActive);
    const Color onPrimary = Tok::color(Tk::kColorTextOnPrimary);
    const Color textPrimary = Tok::color(Tk::kColorTextPrimary);
    const Color textRegular = Tok::color(Tk::kColorTextRegular);

    // 语义按钮统一调色 helper（Primary / Success / Warning / Danger / Info）
    auto applySemanticPalette = [&](Color base, Color hover, Color active) {
        if (props.plain) {
            v->fill[0] = base.withAlpha(dark ? 0.14f : 0.09f);
            v->fill[1] = base;
            v->fill[2] = active;
            v->border[0] = base.withAlpha(dark ? 0.36f : 0.30f);
            v->border[1] = base;
            v->border[2] = active;
            v->hasBorder = true;
            v->elevated = false;
            v->text[0] = base;
            v->text[1] = onPrimary;
            v->text[2] = onPrimary;
        } else {
            v->fill[0] = base;
            v->fill[1] = hover;
            v->fill[2] = active;
            v->border[0] = base;
            v->border[1] = hover;
            v->border[2] = active;
            v->hasBorder = true;
            v->elevated = false;
            for (Color& c : v->text) c = onPrimary;
        }
    };

    auto toneColors = [&](TokenId tok, Color& base, Color& hover, Color& active) {
        base = Tok::color(tok);
        // HSL 亮度调节替代 sRGB 混黑，避免暖色（Warning/Danger）悬停按下发褐发脏
        hover = base.adjustLightness(dark ? 0.055f : -0.045f);
        active = base.adjustLightness(dark ? -0.055f : -0.09f);
    };

    switch (props.type) {
        case ButtonType::Primary:
            applySemanticPalette(primary, Tok::color(Tk::kColorPrimaryHover), Tok::color(Tk::kColorPrimaryActive));
            break;
        case ButtonType::Success: {
            Color base, hover, active;
            toneColors(Tk::kColorSuccess, base, hover, active);
            applySemanticPalette(base, hover, active);
            break;
        }
        case ButtonType::Warning: {
            Color base, hover, active;
            toneColors(Tk::kColorWarning, base, hover, active);
            applySemanticPalette(base, hover, active);
            break;
        }
        case ButtonType::Danger: {
            Color base, hover, active;
            toneColors(Tk::kColorDanger, base, hover, active);
            applySemanticPalette(base, hover, active);
            break;
        }
        case ButtonType::Info: {
            Color base, hover, active;
            toneColors(Tk::kColorInfo, base, hover, active);
            applySemanticPalette(base, hover, active);
            break;
        }
        case ButtonType::Text:
            // Ghost / Toolbar 按钮：默认克制中性色，悬停显现轻量圆角底与高对比文字
            v->fill[0] = transparent;
            v->fill[1] = bgHover;
            v->fill[2] = bgActive;
            v->text[0] = textRegular;
            v->text[1] = textPrimary;
            v->text[2] = textPrimary;
            break;
        default: {
            // 次级按钮：plain 时悬停主色描边与主色文字；常规时中性边框强化（半透明悬停 Token 先合成至实底）
            const Color hoverFill = bgHover.compositeOver(bgCard);
            const Color activeFill = bgActive.compositeOver(bgCard);
            v->fill[0] = dark ? bgCard.mix(hoverFill, 0.55f) : bgCard;
            v->fill[1] = props.plain ? v->fill[0] : (dark ? hoverFill.mix(activeFill, 0.45f) : hoverFill);
            v->fill[2] = props.plain ? primary.withAlpha(0.10f) : activeFill;
            v->border[0] = borderBase;
            v->border[1] = props.plain
                               ? primary
                               : (dark ? borderBase.mix(Color(0xFFFFFFFFu), 0.14f)
                                       : borderBase.mix(Color(0xFF000000u), 0.14f));
            v->border[2] = props.plain ? Tok::color(Tk::kColorPrimaryActive) : v->border[1];
            v->hasBorder = true;
            v->elevated = !props.plain;
            v->text[0] = textPrimary;
            v->text[1] = props.plain ? primary : textPrimary;
            v->text[2] = props.plain ? Tok::color(Tk::kColorPrimaryActive) : textPrimary;
            break;
        }
    }

    if (props.link) {
        // 链接形态：无底无边；常态用语义色（默认中性），悬停转主色并加下划线
        const Color tone = props.type == ButtonType::Danger    ? Tok::color(Tk::kColorDanger)
                           : props.type == ButtonType::Success ? Tok::color(Tk::kColorSuccess)
                           : props.type == ButtonType::Warning ? Tok::color(Tk::kColorWarning)
                           : props.type == ButtonType::Info    ? Tok::color(Tk::kColorInfo)
                           : props.type == ButtonType::Primary ? primary
                                                              : textRegular;
        for (Color& c : v->fill) c = transparent;
        v->hasBorder = false;
        v->elevated = false;
        v->link = true;
        v->text[0] = tone;
        v->text[1] = tone == textRegular ? primary : tone.adjustLightness(dark ? 0.08f : -0.07f);
        v->text[2] = v->text[1].adjustLightness(dark ? -0.05f : -0.07f);
    }
    v->dashed = props.dashed && v->hasBorder;

    if (props.disabled) {
        // 禁用：中性底色 + 文字禁用色，不叠透明度图层（08 §2）
        for (Color& c : v->fill) c = props.type == ButtonType::Text || props.link ? transparent : Tok::color(Tk::kColorBgPage);
        for (Color& c : v->border) c = Tok::color(Tk::kColorBorderLight);
        for (Color& c : v->text) c = Tok::color(Tk::kColorTextDisabled);
        v->elevated = false;
    }

    // 按钮组：序号与总数由组上下文给出，接缝处的圆角在绘制期合并
    int groupIndex = -1;
    Orientation groupDirection = Orientation::Horizontal;
    std::shared_ptr<int> groupCount;
    if (const auto* group = static_cast<const ButtonGroupCtx*>(detail::findContext(detail::typeToken<ButtonGroupCtx>()))) {
        if (group->cursor) {
            groupIndex = (*group->cursor)++;
            groupDirection = group->direction;
            groupCount = group->count;
        }
    }

    if ((props.round || props.circle) && !(m.set & kModRadius)) m.radius(v->radius);

    // 加载指示器：相位在绘制期由帧时钟推导，逐帧只标脏绘制，不触发重组（08 §3）
    auto spinStart = UseState<double>(-1.0);
    if (props.loading && v->spinner) {
        if (spinStart.peek() < 0.0) spinStart.mutate() = animationNowMs();
        v->spinStartMs = spinStart.peek();
    } else if (spinStart.peek() >= 0.0) {
        spinStart.mutate() = -1.0;
    }

    // 键盘：焦点态 Enter/Space 等价于一次点击（屏蔽长按重复连发，08 §4）
    std::function<void()> onClick = props.onClick;
    EventFn pointer = makeClickHandler(onClick);
    EventFn handler = [onClick, pointer](Event& e) -> bool {
        if (e.type == EventType::KeyDown && (e.vk == Key::kEnter || e.vk == Key::kSpace)) {
            if (e.repeat) return true;
            if (onClick) onClick();
            e.stop();
            return true;
        }
        return pointer(e);
    };

    if (!(m.set & kModCursor)) {
        if (props.disabled) m.cursorShape(CursorShape::NotAllowed);
        else if (interactive) m.cursorShape(CursorShape::Hand);
    }
    if (props.block && !(m.set & kModWidth)) m.growWeight(1.f);
    if (groupIndex > 0 && v->hasBorder && !(m.set & kModMargin)) {
        // 接缝合并：有边框的相邻按钮向接缝侧压 1px，两条 1px 描边叠成一条
        const float bw = v->borderWidth;
        m.margin(groupDirection == Orientation::Horizontal ? Edges{ -bw, 0.f, 0.f, 0.f }
                                                          : Edges{ 0.f, -bw, 0.f, 0.f });
    }
    v->mergeGroup = groupIndex >= 0 && !props.round && !props.circle;
    v->groupIndex = std::max(0, groupIndex);
    v->groupDirection = groupDirection;
    v->groupCount = std::move(groupCount);

    // 语义：按钮（19 §4）；加载中也算不可操作
    Semantics sem;
    sem.role = Role::Button;
    sem.label = std::wstring(v->label);
    sem.disabled = !interactive;
    sem.invoke = interactive && props.onClick ? props.onClick : nullptr;

    EmitSpec spec;
    spec.kind = ComponentKind::Button;
    spec.visual = v;
    spec.measure = measureButton;
    spec.draw = drawButton;
    spec.drawOver = v->mergeGroup ? drawButtonGroupOver : nullptr;
    spec.interactionPaint = interactive ? InteractionPaintPolicy::Animated : InteractionPaintPolicy::None;
    spec.focusable = interactive;
    spec.onEvent = disabledGuard(!interactive, std::move(handler));
    spec.semantics = &sem;
    Emit(spec, m);
}

void ButtonGroup(const ButtonGroupProps& props, Modifier m) {
    int cursor = 0;
    ButtonGroupCtx ctx;
    ctx.direction = props.direction;
    ctx.cursor = &cursor;
    ctx.count = std::make_shared<int>(0);
    // 相邻按钮间距为 0，组只负责排布方向与接缝圆角
    if ((m.set & kModGap) == 0) m.gapSize(0.f);
    if ((m.set & kModAlign) == 0) m.alignItems(Align::Center);

    EmitSpec spec;
    spec.kind = ComponentKind::Button;
    spec.layout = props.direction == Orientation::Horizontal ? LayoutKind::Row : LayoutKind::Column;
    Provide<ButtonGroupCtx>(ctx, [&] {
        Emit(spec, std::move(m), [&] {
            if (props.content) props.content();
            *ctx.count = cursor;   // 子节点全部发射完才知道组内按钮数量
        });
    });
}

}  // namespace el::ui
