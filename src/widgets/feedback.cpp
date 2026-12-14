// Alert 与 Progress 实现。
#include "el/widgets/feedback.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {
namespace {

// ---------------- Alert ----------------
struct AlertSurfaceVisual : VisualBase {
    Color bg;
    Color border;
    float radius = 8.f;
};

void drawAlertSurface(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const AlertSurfaceVisual*>(raw);
    c.fillRoundRect(v.bounds, v.radius, v.bg);
    if (v.border.a() > 0) c.strokeRoundRect(v.bounds, v.radius, v.border, Tok::number(Tk::kBorderWidth));
}

struct AlertCloseVisual : VisualBase {
    std::wstring label;
    std::wstring icon;  // 关闭图标名：调用方覆盖或内置叉号
    FontSpec font;
    Color fg;
    Color hoverBg;
    bool textMode = false;
};

Size measureAlertClose(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const AlertCloseVisual*>(raw);
    if (v.textMode) {
        const Size s = measureText(v.label, v.font, kInfinity, false);
        return { s.w + 8.f, std::max(20.f, s.h + 4.f) };
    }
    return { 22.f, 22.f };
}

void drawAlertClose(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const AlertCloseVisual*>(raw);
    const float h = v.hoverT;
    if (h > 0.01f) {
        c.fillRoundRect(v.bounds, Tok::number(Tk::kRadiusSm),
                        v.hoverBg.withAlpha(h * (static_cast<float>(v.hoverBg.a()) / 255.f)));
    }
    if (v.textMode) {
        paintText(c, v.label, v.font, v.bounds, v.fg, Align::Center, false, false);
    } else {
        c.drawSvg(SvgRef{ v.icon.c_str() }, v.bounds.inset(4.5f), v.fg.withAlpha(0.75f + 0.25f * h));
    }
}

// ---------------- Progress ----------------
struct ProgressVisual : VisualBase {
    ProgressType type = ProgressType::Line;
    ProgressStatus status = ProgressStatus::Normal;
    float percentage = 0.f;
    float strokeWidth = 6.f;
    float diameter = 108.f;
    bool showText = true;
    bool textInside = false;
    bool striped = false;
    bool stripedFlow = true;
    bool indeterminate = false;
    ProgressLinecap linecap = ProgressLinecap::Round;
    std::wstring label;
    bool hasCustomFormat = false;
    Color accent;
    Color accent2;                        // alpha > 0 时与 accent 组成双色渐变
    std::vector<ProgressColorStop> stops;  // 分段着色表
    float successPct = -1.f;
    Color successColor;
    Color trackColor;
    Color textColor;
    Color onAccentColor;
    FontSpec labelFont;
    double animStartMs = 0.0;
};

Size measureProgress(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const ProgressVisual*>(raw);
    if (v.type != ProgressType::Line) {
        return { v.diameter, v.diameter };
    }
    const float w = isFinite(c.maxW) ? c.maxW : 240.f;
    const float h = std::max(v.strokeWidth, v.textInside ? 18.f : 20.f);
    return { w, h };
}

// 绘制期续帧：贴合原生 VSync，离屏被视口裁剪后自动停止
void scheduleProgressTick() { requestPaintFrame(); }

// 进度色带：有分段表按段取色，否则在 accent → accent2 之间插值；
// 未超过 successPct 的一段换成功色，表示"已确认完成"的部分
struct ProgressRamp {
    const std::vector<ProgressColorStop>* stops = nullptr;
    Color from;
    Color to;
    Color success;
    float successPct = -1.f;
    float percentage = 0.f;
    bool blend = false;

    // 逐点取色才需要采样带：单色且无成功分段时一条圆角矩形即可
    bool ramped() const { return blend || successPct >= 0.f || (stops != nullptr && stops->size() > 1); }

    Color at(float t) const {
        const float k = std::clamp(t, 0.f, 1.f);
        if (stops != nullptr && !stops->empty()) {
            for (const ProgressColorStop& s : *stops) {
                if (k * 100.f <= s.offset) return s.color;
            }
            return stops->back().color;
        }
        return blend ? from.mix(to, k) : from;
    }

    // t 是整条进度上的相对位置：换算回百分比后与成功阈值比较
    Color paint(float t) const { return successPct >= 0.f && t * percentage <= successPct ? success : at(t); }
};

// 线形填充：双色渐变直接走原生 LinearGradient，分段色表按精确色标铺色，彻底消除 48 段采样阶梯
void paintRampBar(Canvas& c, const Rect& fill, float radius, const ProgressRamp& ramp) {
    const float cap = std::min(radius, std::min(fill.h, fill.w) * 0.5f);
    if (!ramp.ramped()) {
        c.fillRoundRect(fill, cap, ramp.paint(0.f));
        return;
    }
    if (ramp.blend && ramp.successPct < 0.f && (ramp.stops == nullptr || ramp.stops->empty())) {
        c.fillRoundRectGradient(fill, cap, LinearGradient::horizontal(fill, ramp.from, ramp.to));
        return;
    }
    c.pushRoundRectClip(fill, cap);
    if (ramp.blend) {
        c.fillRectGradient(fill, LinearGradient::horizontal(fill, ramp.from, ramp.to));
    } else if (ramp.stops != nullptr && !ramp.stops->empty()) {
        float prevX = fill.x;
        for (const ProgressColorStop& s : *ramp.stops) {
            const float endX = fill.x + fill.w * std::clamp(s.offset / 100.f, 0.f, 1.f);
            if (endX > prevX) {
                c.fillRect(Rect{ prevX, fill.y, endX - prevX, fill.h }, s.color);
                prevX = endX;
            }
        }
        if (prevX < fill.right()) {
            c.fillRect(Rect{ prevX, fill.y, fill.right() - prevX, fill.h }, ramp.stops->back().color);
        }
    } else {
        c.fillRect(fill, ramp.from);
    }
    if (ramp.successPct >= 0.f && ramp.percentage > 0.f) {
        const float okRatio = std::clamp(ramp.successPct / ramp.percentage, 0.f, 1.f);
        if (okRatio > 0.f) {
            c.fillRoundRect(Rect{ fill.x, fill.y, fill.w * okRatio, fill.h }, cap, ramp.success);
        }
    }
    c.popClip();
}

// 圆弧上的点：与 addArc 同一角度约定（0° 指向 +x，顺时针为正）
Point arcPoint(float cx, float cy, float r, float deg) {
    constexpr float kDegToRad = 3.14159265358979f / 180.f;
    return { cx + r * std::cos(deg * kDegToRad), cy + r * std::sin(deg * kDegToRad) };
}

// 值弧：后端没有渐变描边，按 3° 小弧逐段取色描边
void paintRampArc(Canvas& c, const ProgressRamp& ramp, float cx, float cy, float radius, float startDeg,
                  float sweepDeg, float width) {
    if (!ramp.ramped()) {
        Path arc;
        addArc(arc, cx, cy, radius, startDeg, sweepDeg);
        c.strokePath(arc, ramp.paint(0.f), width);
        return;
    }
    const int steps = std::clamp(static_cast<int>(std::fabs(sweepDeg) / 3.f), 1, 96);
    for (int i = 0; i < steps; ++i) {
        const float a0 = startDeg + sweepDeg * static_cast<float>(i) / static_cast<float>(steps);
        const float a1 = startDeg + sweepDeg * static_cast<float>(i + 1) / static_cast<float>(steps);
        Path seg;
        addArc(seg, cx, cy, radius, a0, a1 - a0);
        c.strokePath(seg, ramp.paint((static_cast<float>(i) + 0.5f) / static_cast<float>(steps)), width);
    }
}

void drawProgress(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ProgressVisual*>(raw);
    const float pct = std::clamp(v.percentage, 0.f, 100.f);
    const bool animated = v.indeterminate || (v.striped && v.stripedFlow && v.type == ProgressType::Line);
    const double elapsedSec = std::max(0.0, (animationNowMs() - v.animStartMs) / 1000.0);

    ProgressRamp ramp;
    ramp.stops = &v.stops;
    ramp.from = v.accent;
    ramp.to = v.accent2;
    ramp.success = v.successColor;
    ramp.successPct = v.successPct;
    ramp.percentage = pct;
    ramp.blend = v.accent2.a() > 0;

    if (v.type == ProgressType::Line) {
        const float textSlotW = (v.showText && !v.textInside) ? 44.f : 0.f;
        const float gap = textSlotW > 0.f ? 8.f : 0.f;
        const float trackW = std::max(0.f, v.content.w - textSlotW - gap);
        const float barH = std::max(4.f, v.strokeWidth);
        const float barY = v.content.y + (v.content.h - barH) * 0.5f;
        const float r = v.linecap == ProgressLinecap::Round ? barH * 0.5f : 0.f;
        const Rect track{ v.content.x, barY, trackW, barH };

        c.fillRoundRect(track, r, v.trackColor);
        if (trackW > 0.f) {
            c.pushRoundRectClip(track, r);
            if (v.indeterminate) {
                // 双相位 Material 流体脉冲条：前半程加速伸展滑入，后半程收束滑出
                const float cycle = static_cast<float>(std::fmod(elapsedSec / 1.55, 1.0));
                const float head = ease(Easing::EmphasizedDecel, std::clamp(cycle * 1.35f, 0.f, 1.f));
                const float tail = ease(Easing::EmphasizedAccel, std::clamp((cycle - 0.22f) / 0.78f, 0.f, 1.f));
                const float x0 = track.x + trackW * tail;
                const float x1 = track.x + trackW * head;
                const float segW = std::max(barH, x1 - x0);
                if (x1 > x0 + 0.5f) {
                    c.fillRoundRect(Rect{ x0, track.y, segW, barH }, r, v.accent);
                }
            } else if (pct > 0.f) {
                const float fillW = std::clamp(trackW * (pct / 100.f), std::min(trackW, barH), trackW);
                const Rect fillRect{ track.x, track.y, fillW, barH };
                paintRampBar(c, fillRect, r, ramp);

                if (v.striped) {
                    c.pushRoundRectClip(fillRect, r);
                    const float period = std::max(14.f, barH * 2.2f);
                    const float shift = v.stripedFlow ? static_cast<float>(std::fmod(elapsedSec * 36.0, period)) : 0.f;
                    const Color stripeCol = v.onAccentColor.withAlpha(0.20f);
                    for (float sx = fillRect.x - period + shift; sx < fillRect.right() + period; sx += period) {
                        Path slant;
                        slant.moveTo(sx, fillRect.bottom())
                            .lineTo(sx + period * 0.45f, fillRect.bottom())
                            .lineTo(sx + period * 0.85f, fillRect.y)
                            .lineTo(sx + period * 0.40f, fillRect.y)
                            .close();
                        c.fillPath(slant, stripeCol);
                    }
                    c.popClip();
                }

                if (v.textInside && barH >= 15.f) {
                    const float txPad = 6.f;
                    const Rect inRect{ fillRect.x + txPad, fillRect.y,
                                       std::max(0.f, fillRect.w - txPad * 2.f), barH };
                    if (inRect.w >= 26.f) {
                        paintText(c, v.label, v.labelFont, inRect, v.onAccentColor, Align::End, false, false);
                    }
                }
            }
            c.popClip();
        }

        if (v.showText && !v.textInside) {
            const Rect rightBox{ track.right() + gap, v.content.y, textSlotW, v.content.h };
            if (!v.hasCustomFormat && v.status != ProgressStatus::Normal) {
                const float iconSz = 15.f;
                const wchar_t* iconName = v.status == ProgressStatus::Success
                                              ? Tok::text(Tk::kIconSuccess).c_str()
                                              : (v.status == ProgressStatus::Warning
                                                     ? Tok::text(Tk::kIconWarning).c_str()
                                                     : Tok::text(Tk::kIconError).c_str());
                const Rect ir{ rightBox.x, rightBox.y + (rightBox.h - iconSz) * 0.5f, iconSz, iconSz };
                c.drawSvg(SvgRef{ iconName }, ir, v.accent);
            } else {
                paintText(c, v.label, v.labelFont, rightBox, v.textColor, Align::Start, false, true);
            }
        }
    } else {
        // Circle (360°) & Dashboard (270° 缺口仪表盘)
        const bool dash = v.type == ProgressType::Dashboard;
        const float size = std::min(v.content.w, v.content.h);
        const float sw = std::clamp(v.strokeWidth, 3.f, size * 0.25f);
        const float cx = v.content.x + v.content.w * 0.5f;
        const float cy = v.content.y + v.content.h * 0.5f;
        const float radius = std::max(4.f, (size - sw) * 0.5f);
        const float startDeg = dash ? 135.f : -90.f;
        const float totalSweep = dash ? 270.f : 359.6f;

        Path trackPath;
        addArc(trackPath, cx, cy, radius, startDeg, totalSweep);
        c.strokePath(trackPath, v.trackColor, sw);

        if (pct > 0.f) {
            const float activeSweep = std::max(0.5f, totalSweep * (pct / 100.f));
            paintRampArc(c, ramp, cx, cy, radius, startDeg, activeSweep, sw);
            if (v.linecap == ProgressLinecap::Round) {
                // 描边没有线帽参数：两端各补一个直径等于线宽的圆
                const float hw = sw * 0.5f;
                const Point a = arcPoint(cx, cy, radius, startDeg);
                const Point b = arcPoint(cx, cy, radius, startDeg + activeSweep);
                c.fillEllipse(Rect{ a.x - hw, a.y - hw, sw, sw }, ramp.paint(0.f));
                c.fillEllipse(Rect{ b.x - hw, b.y - hw, sw, sw }, ramp.paint(1.f));
            }
        }

        if (v.showText) {
            if (!v.hasCustomFormat && v.status != ProgressStatus::Normal) {
                const float iconSz = std::clamp(size * 0.24f, 16.f, 28.f);
                const wchar_t* iconName = v.status == ProgressStatus::Success
                                              ? Tok::text(Tk::kIconSuccess).c_str()
                                              : (v.status == ProgressStatus::Warning
                                                     ? Tok::text(Tk::kIconWarning).c_str()
                                                     : Tok::text(Tk::kIconError).c_str());
                const Rect ir{ cx - iconSz * 0.5f, cy - iconSz * 0.5f, iconSz, iconSz };
                c.drawSvg(SvgRef{ iconName }, ir, v.accent);
            } else {
                const Rect tr{ cx - radius + sw, cy - 16.f, std::max(0.f, (radius - sw) * 2.f), 32.f };
                paintText(c, v.label, v.labelFont, tr, v.textColor, Align::Center, false, true);
            }
        }
    }

    if (animated) scheduleProgressTick();
}

// ---------------- Result ----------------
// 主题表没有对应条目的排版细节（17 §16）：圆形图标底、副标题与内容块的限宽
constexpr float kResultIconRatio = 0.46f;    // 图标边长 = 圆直径 × 该比例
constexpr float kResultCompactIcon = 40.f;   // 紧凑模式的圆直径
constexpr float kResultIconBgAlpha = 0.12f;  // 语义色铺成底圆的透明度
constexpr float kResultSubtitleMax = 480.f;  // 副标题限宽，超出换行
constexpr float kResultBlockMax = 560.f;     // 标题与内容块的限宽

struct ResultIconVisual : VisualBase {
    std::wstring iconName;
    float diameter = 56.f;
    Color bg;
    Color fg;
};

Size measureResultIcon(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const ResultIconVisual*>(raw);
    return { v.diameter, v.diameter };
}

void drawResultIcon(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ResultIconVisual*>(raw);
    c.fillEllipse(v.bounds, v.bg);
    const float side = v.diameter * kResultIconRatio;
    const Rect icon{ v.bounds.x + (v.bounds.w - side) * 0.5f, v.bounds.y + (v.bounds.h - side) * 0.5f, side, side };
    c.drawSvg(SvgRef{ v.iconName.c_str() }, icon, v.fg);
}

// 状态 → 默认图标 + 语义色（403 / 404 / 500 复用警告 / 信息 / 危险三色）
struct ResultTone {
    const wchar_t* icon = nullptr;
    TokenId color = Tk::kColorInfo;
};

ResultTone resultTone(ResultStatus status) {
    switch (status) {
        case ResultStatus::Success:     return { Tok::text(Tk::kIconSuccess).c_str(), Tk::kColorSuccess };
        case ResultStatus::Warning:     return { Tok::text(Tk::kIconWarning).c_str(), Tk::kColorWarning };
        case ResultStatus::Error:       return { Tok::text(Tk::kIconError).c_str(), Tk::kColorDanger };
        case ResultStatus::Forbidden:   return { L"lock", Tk::kColorWarning };
        case ResultStatus::NotFound:    return { L"file-search", Tk::kColorInfo };
        case ResultStatus::ServerError: return { L"server", Tk::kColorDanger };
        default:                        return { Tok::text(Tk::kIconInfo).c_str(), Tk::kColorInfo };
    }
}

}  // namespace

namespace {

void emitAlertImpl(const AlertProps& props, bool controlledOpen, bool isControlled, Modifier m) {
    auto selfVisible = UseState<bool>(true);
    const bool selfDismiss = !isControlled && (props.autoDismiss || (props.closable && !props.onClose));
    const bool targetOpen = isControlled ? controlledOpen : (!selfDismiss || selfVisible.get());

    PresenceSpec pspec;
    pspec.enterMs = 140;
    pspec.exitMs = 150;
    pspec.enterCurve = Easing::EaseOut;
    pspec.exitCurve = Easing::EmphasizedAccel;
    pspec.animateOnMount = false;
    const PresenceState ps = UsePresence(targetOpen, pspec);
    if (!ps.mounted) return;

    const bool isDarkEffect = props.effect == AlertEffect::Dark;
    const bool darkTheme = Theme::current().dark();

    TokenId toneTok = Tk::kColorPrimary;
    TokenId subtleTok = Tk::kColorPrimarySubtle;
    TokenId iconTok = Tk::kIconInfo;
    switch (props.type) {
        case AlertType::Success:
            toneTok = Tk::kColorSuccess;
            subtleTok = Tk::kColorSuccessSubtle;
            iconTok = Tk::kIconSuccess;
            break;
        case AlertType::Warning:
            toneTok = Tk::kColorWarning;
            subtleTok = Tk::kColorWarningSubtle;
            iconTok = Tk::kIconWarning;
            break;
        case AlertType::Error:
            toneTok = Tk::kColorDanger;
            subtleTok = Tk::kColorDangerSubtle;
            iconTok = Tk::kIconError;
            break;
        case AlertType::Primary:
            toneTok = Tk::kColorPrimary;
            subtleTok = Tk::kColorPrimarySubtle;
            iconTok = Tk::kIconInfo;
            break;
        default: break;
    }

    const Color tone = Tok::color(toneTok);
    const Color onPrimary = Tok::color(Tk::kColorTextOnPrimary);

    auto surf = std::make_shared<AlertSurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = isDarkEffect ? tone : Tok::color(subtleTok);
    surf->border = isDarkEffect ? tone : tone.withAlpha(darkTheme ? 0.34f : 0.24f);

    const bool hasDesc = !props.description.empty() || props.descriptionContent != nullptr;
    const float padX = Tok::number(Tk::kSpaceMd) + 2.f;
    const float padY = hasDesc ? 11.f : 9.f;
    const float gap = Tok::number(Tk::kSpaceSm) + 2.f;

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModPadding)) rootMod.padding(padX, padY);
    rootMod.gapSize(gap)
           .alignItems(hasDesc ? Align::Start : Align::Center)
           .justifyContent(Justify::Start);
    if (ps.opacity < 0.999f) {
        rootMod.opacity(ps.opacity).translate(0.f, -4.f * (1.f - ps.opacity));
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Alert;
    spec.layout = LayoutKind::Row;
    spec.visual = surf;
    spec.draw = drawAlertSurface;
    spec.hitTestable = false;
    // 无障碍：整条横幅是一段提示，标题作为名称
    Semantics sem;
    sem.role = Role::Alert;
    sem.label = std::wstring(props.title);
    sem.live = true;
    spec.semantics = &sem;

    const std::function<void()> onClose = props.onClose;
    const std::function<void()> handleClose = [selfDismiss, selfVisible, onClose] {
        if (selfDismiss) selfVisible.set(false);
        if (onClose) onClose();
    };

    Emit(spec, std::move(rootMod), [&] {
        // 内容主区：独立占满剩余宽度，center=true 时仅图标与文本居中，右侧关闭按钮始终贴右边缘
        Row(Modifier{}
                .growWeight(1.f)
                .gapSize(gap)
                .alignItems(hasDesc ? Align::Start : Align::Center)
                .justifyContent(props.center ? Justify::Center : Justify::Start),
            [&] {
                if (props.icon) {
                    Box(Modifier{}.alignItems(Align::Center).justifyContent(Justify::Center), props.icon);
                } else if (props.showIcon) {
                    const float iconSz = hasDesc ? 18.f : 15.f;
                    const TokenId icColorTok = isDarkEffect ? Tk::kColorTextOnPrimary : toneTok;
                    Icon(IconProps{ .icon = iconTok, .size = iconSz, .color = icColorTok },
                         hasDesc ? Modifier{}.padding(Edges{ 0.f, 2.f, 0.f, 0.f }) : Modifier{});
                }

                Column(Modifier{}
                           .growWeight(props.center ? 0.f : 1.f)
                           .gapSize(3.f)
                           .alignItems(props.center ? Align::Center : Align::Start),
                       [&] {
                           if (props.titleContent) {
                               props.titleContent();
                           } else if (!props.title.empty()) {
                               FontSpec tf = Tok::font(Tk::kFontBase);
                               tf.weight = static_cast<int>(
                                   Tok::number(hasDesc ? Tk::kFontWeightSemibold : Tk::kFontWeightMedium));
                               tf.lineHeight = 19.f;
                               Text(TextProps{ props.title, Tk::kFontBase,
                                               isDarkEffect ? Tk::kColorTextOnPrimary
                                                            : (hasDesc ? toneTok : Tk::kColorTextPrimary),
                                               0, false, true, props.center ? Align::Center : Align::Start, &tf });
                           }
                           if (props.descriptionContent) {
                               props.descriptionContent();
                           } else if (!props.description.empty()) {
                               FontSpec df = Tok::font(Tk::kFontBase);
                               df.size = Tok::number(Tk::kFontSizeXs);
                               df.lineHeight = 18.f;
                               Text(TextProps{ props.description, Tk::kFontBase,
                                               isDarkEffect ? Tk::kColorTextOnPrimary : Tk::kColorTextRegular,
                                               0, false, true, props.center ? Align::Center : Align::Start, &df });
                           }
                       });
            });

        if (props.closable && !ps.exiting) {
            auto cv = std::make_shared<AlertCloseVisual>();
            cv->textMode = !props.closeText.empty();
            cv->label = std::wstring(props.closeText);
            cv->icon = props.closeIcon.empty() ? Tok::text(Tk::kIconClose) : std::wstring(props.closeIcon);
            cv->font = Tok::font(Tk::kFontBase);
            cv->font.size = Tok::number(Tk::kFontSizeXs);
            cv->font.lineHeight = 0.f;
            cv->fg = isDarkEffect ? onPrimary : Tok::color(Tk::kColorTextSecondary);
            cv->hoverBg = isDarkEffect ? onPrimary.withAlpha(0.16f) : Tok::color(Tk::kColorBgHover);

            Semantics closeSem;
            closeSem.role = Role::Button;
            closeSem.label = props.closeText.empty() ? locale().close : std::wstring(props.closeText);
            closeSem.focusable = true;

            EmitSpec cs;
            cs.kind = ComponentKind::Alert;
            cs.visual = cv;
            cs.measure = measureAlertClose;
            cs.draw = drawAlertClose;
            cs.interactionPaint = InteractionPaintPolicy::Animated;
            cs.focusable = true;
            cs.semantics = &closeSem;
            cs.onEvent = makeActivatableHandler(handleClose);
            Emit(cs, Modifier{}.cursorShape(CursorShape::Hand));
        }
    });
}

}  // namespace

void Alert(const AlertProps& props, Modifier m) {
    emitAlertImpl(props, true, false, std::move(m));
}

void Alert(const AlertProps& props, bool open, Modifier m) {
    emitAlertImpl(props, open, true, std::move(m));
}

void Progress(const ProgressProps& props, Modifier m) {
    const bool dark = Theme::current().dark();
    const float pct = std::clamp(props.percentage, 0.f, 100.f);

    Color accent = Tok::color(Tk::kColorPrimary);
    switch (props.status) {
        case ProgressStatus::Success:   accent = Tok::color(Tk::kColorSuccess); break;
        case ProgressStatus::Warning:   accent = Tok::color(Tk::kColorWarning); break;
        case ProgressStatus::Exception: accent = Tok::color(Tk::kColorDanger); break;
        default:
            if (props.color.a() > 0) accent = props.color;
            break;
    }

    const float animatedPct = UseSpringFloat(pct, SpringSpec::gentle());
    auto v = std::make_shared<ProgressVisual>();
    v->type = props.type;
    v->status = props.status;
    v->percentage = animatedPct;
    v->diameter = std::max(48.f, props.width);
    if (props.strokeWidth > 0.f) v->strokeWidth = props.strokeWidth;
    else v->strokeWidth = (props.type == ProgressType::Line && props.textInside) ? 18.f : 6.f;
    v->showText = props.showText;
    v->textInside = props.textInside && props.type == ProgressType::Line;
    v->striped = props.striped;
    v->stripedFlow = props.stripedFlow;
    v->indeterminate = props.indeterminate && props.type == ProgressType::Line;
    v->linecap = props.linecap;
    // 分段表优先于双色渐变；两者都没有时整条用主色
    if (props.colorStops != nullptr && props.colorStopCount > 0) {
        v->stops.assign(props.colorStops, props.colorStops + props.colorStopCount);
    } else {
        v->accent2 = props.color2;
    }
    v->successColor = Tok::color(Tk::kColorSuccess);
    if (props.successPercentage >= 0.f) v->successPct = std::clamp(props.successPercentage, 0.f, 100.f);
    v->hasCustomFormat = !props.format.empty();
    v->label = v->hasCustomFormat ? std::wstring(props.format)
                                  : (std::to_wstring(static_cast<int>(std::lround(pct))) + L"%");
    v->accent = accent;
    v->trackColor = dark ? Tok::color(Tk::kColorBgHover) : Tok::color(Tk::kColorBorderLight);
    v->textColor = Tok::color(Tk::kColorTextPrimary);
    v->onAccentColor = Tok::color(Tk::kColorTextOnPrimary);
    v->labelFont = Tok::font(Tk::kFontBase);
    v->labelFont.size = props.type == ProgressType::Line
                            ? Tok::number(Tk::kFontSizeXs)
                            : std::clamp(v->diameter * 0.21f, 12.f, 22.f);
    v->labelFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    v->labelFont.lineHeight = 0.f;
    v->labelFont.tabularNums = true;

    auto startSlot = UseState<double>(-1.0);
    const bool anim = v->indeterminate || (v->striped && v->stripedFlow && v->type == ProgressType::Line);
    if (anim) {
        if (startSlot.peek() < 0.0) startSlot.mutate() = animationNowMs();
        v->animStartMs = startSlot.peek();
    } else if (startSlot.peek() >= 0.0) {
        startSlot.mutate() = -1.0;
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Progress;
    spec.visual = v;
    spec.measure = measureProgress;
    spec.draw = drawProgress;
    spec.hitTestable = false;
    // 无障碍：进度条只读地报当前百分比与 RangeValue 范围（19 §4）
    Semantics sem;
    sem.role = Role::ProgressBar;
    sem.value = v->label;
    sem.hasRange = !v->indeterminate;
    sem.valueNow = static_cast<double>(pct);
    sem.valueMin = 0.0;
    sem.valueMax = 100.0;
    sem.valueStep = 1.0;
    spec.semantics = &sem;
    Emit(spec, std::move(m));
}

void Result(const ResultProps& props, Modifier m, Slot extra, Slot content) {
    const bool compact = props.compact;
    const ResultTone tone = resultTone(props.status);
    const Color accent = Tok::color(tone.color);
    const float spacing = Tok::number(compact ? Tk::kSpaceXs : Tk::kSpaceSm);
    const float attachGap = Tok::number(compact ? Tk::kSpaceXs : Tk::kSpaceMd);
    // 圆直径取 iconSize，紧凑模式固定 40；小于 24 的图标在页面上已看不清
    const float diameter = compact ? kResultCompactIcon : std::max(24.f, props.iconSize);

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModPadding)) {
        const float padV = Tok::number(Tk::kSpaceXl);
        rootMod.padding(Edges{ 0.f, padV, 0.f, padV });
    }
    rootMod.gapSize(spacing).alignItems(Align::Center);

    EmitSpec spec;
    spec.kind = ComponentKind::Result;
    spec.layout = LayoutKind::Column;
    // 无障碍：状态页整体是一段状态说明，标题作为名称
    Semantics sem;
    sem.role = Role::Status;
    sem.label = std::wstring(props.title);
    spec.semantics = &sem;
    Emit(spec, std::move(rootMod), [&] {
        if (props.icon) {
            // 自定义图标内容：保留同尺寸圆形底，形状与对齐交给调用方
            Box(Modifier{}.size(diameter, diameter)
                    .radius(diameter * 0.5f)
                    .background(accent.withAlpha(kResultIconBgAlpha))
                    .alignItems(Align::Center)
                    .justifyContent(Justify::Center),
                props.icon);
        } else {
            auto badgeVis = std::make_shared<ResultIconVisual>();
            badgeVis->iconName = props.iconName.empty() ? std::wstring(tone.icon) : std::wstring(props.iconName);
            badgeVis->diameter = diameter;
            badgeVis->bg = accent.withAlpha(kResultIconBgAlpha);
            badgeVis->fg = accent;

            EmitSpec badge;
            badge.kind = ComponentKind::Result;
            badge.visual = badgeVis;
            badge.measure = measureResultIcon;
            badge.draw = drawResultIcon;
            badge.hitTestable = false;
            Emit(badge);
        }

        if (!props.title.empty()) {
            FontSpec titleFont = Tok::font(Tk::kFontBase);
            titleFont.size = Tok::number(compact ? Tk::kFontSizeBase : Tk::kFontSizeXl);
            titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
            titleFont.lineHeight = 0.f;
            Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 2, true, true, Align::Center,
                            &titleFont },
                 Modifier{}.maxSize(kResultBlockMax, kInfinity));
        }
        if (!props.subTitle.empty()) {
            Text(TextProps{ props.subTitle, Tk::kFontBase, Tk::kColorTextSecondary, 0, false, true, Align::Center },
                 Modifier{}.maxSize(kResultSubtitleMax, kInfinity));
        }
        // extra / content 自带一段上间距：根容器的 gap 只负责图标、标题、副标题之间。
        // extra 用 Row 包住，调用方放多个按钮时自动横排
        if (extra) {
            Row(Modifier{}.padding(Edges{ 0.f, attachGap, 0.f, 0.f }).gapSize(spacing), std::move(extra));
        }
        if (content) {
            Box(Modifier{}.padding(Edges{ 0.f, attachGap, 0.f, 0.f }), [&] {
                Column(Modifier{}.maxSize(kResultBlockMax, kInfinity)
                           .padding(Tok::number(Tk::kSpaceLg))
                           .radius(Tok::number(Tk::kRadiusMd))
                           .background(Tok::color(Tk::kColorBgPage)),
                       std::move(content));
            });
        }
    });
}

}  // namespace el::ui
