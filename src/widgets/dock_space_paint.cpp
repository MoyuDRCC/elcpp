// DockSpace 绘制、拖拽毛玻璃双卡预览、窗格内发光闪烁与浮窗物理弹簧回弹实现。
#include "dock_space_internal.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace el::ui::detail {

namespace {

constexpr float kPi = 3.14159265f;
// 对齐原版 DSH spring.ts 参数：RESPONSE=0.32s, DAMPING_RATIO=0.72, SUBSTEP=1/480s
constexpr float kSpringResponse = 0.32f;
constexpr float kSpringDamping = 0.72f;
constexpr float kSpringOmega = 2.f * kPi / kSpringResponse;
constexpr float kSpringSubstep = 1.f / 480.f;
constexpr float kSpringRestDist = 1.f;
constexpr float kSpringRestSpeed = 60.f;
constexpr float kSpringMaxVel = 1500.f;
constexpr double kSpringDeadlineMs = 900.0;
constexpr double kSpringMaxFrameMs = 64.0;
constexpr double kSpringStallMs = 250.0;
constexpr float kFloatResistance = 72.f;

float resistAxis(float value, float legalVal) {
    const float over = value - legalVal;
    if (std::fabs(over) < 0.01f) return value;
    const float d = std::fabs(over);
    // 渐近阻尼：越界位移永远不超过 kFloatResistance
    const float resisted = (d * kFloatResistance) / (d + kFloatResistance);
    return legalVal + (over > 0.f ? resisted : -resisted);
}

FloatSpringAxis stepSpringAxis(FloatSpringAxis axis, float target, float dtSec) {
    const int steps = std::max(1, static_cast<int>(std::ceil(dtSec / kSpringSubstep)));
    const float h = dtSec / static_cast<float>(steps);
    float pos = axis.position;
    float vel = axis.velocity;
    for (int i = 0; i < steps; ++i) {
        vel += (-kSpringOmega * kSpringOmega * (pos - target) - 2.f * kSpringDamping * kSpringOmega * vel) * h;
        pos += vel * h;
    }
    return { pos, vel };
}

float launchSpringVelocity(float pos, float target, float vel, float reach) {
    const float offset = pos - target;
    if (std::fabs(offset) < 0.01f) return 0.f;
    if ((vel > 0.f) != (offset > 0.f)) return vel;
    const float cap = kSpringOmega * std::max(0.f, reach - std::fabs(offset));
    return (offset > 0.f ? 1.f : -1.f) * std::min(std::fabs(vel), cap);
}

bool springAxisSettled(FloatSpringAxis axis, float target) {
    return std::fabs(axis.position - target) <= kSpringRestDist && std::fabs(axis.velocity) <= kSpringRestSpeed;
}

// 绘制落区方向示意图标（20×20 面板框 + 目标半区/全区实心填充，对齐 TabPanel.tsx ZoneGlyph）
void drawDropZoneGlyph(Canvas& c, Point center, dock::DropZone zone, Color col) {
    const Rect frame{ center.x - 9.f, center.y - 8.f, 18.f, 16.f };
    c.strokeRoundRect(frame, 3.5f, col, 1.4f);
    Rect fill{};
    switch (zone) {
        case dock::DropZone::Left:
            fill = Rect{ frame.x + 1.f, frame.y + 1.f, frame.w * 0.5f - 1.f, frame.h - 2.f };
            c.fillRoundRect(fill, Corners{ 2.5f, 0.f, 0.f, 2.5f }, col);
            break;
        case dock::DropZone::Right:
            fill = Rect{ frame.x + frame.w * 0.5f, frame.y + 1.f, frame.w * 0.5f - 1.f, frame.h - 2.f };
            c.fillRoundRect(fill, Corners{ 0.f, 2.5f, 2.5f, 0.f }, col);
            break;
        case dock::DropZone::Top:
            fill = Rect{ frame.x + 1.f, frame.y + 1.f, frame.w - 2.f, frame.h * 0.5f - 1.f };
            c.fillRoundRect(fill, Corners{ 2.5f, 2.5f, 0.f, 0.f }, col);
            break;
        case dock::DropZone::Bottom:
            fill = Rect{ frame.x + 1.f, frame.y + frame.h * 0.5f, frame.w - 2.f, frame.h * 0.5f - 1.f };
            c.fillRoundRect(fill, Corners{ 0.f, 0.f, 2.5f, 2.5f }, col);
            break;
        case dock::DropZone::Center:
        default:
            fill = Rect{ frame.x + 3.f, frame.y + 3.f, frame.w - 6.f, frame.h - 6.f };
            c.fillRoundRect(fill, 1.8f, col);
            break;
    }
}

std::wstring_view dropZoneLabel(dock::DropZone zone, bool english) {
    switch (zone) {
        case dock::DropZone::Left: return english ? L"Split left" : L"在左侧分栏";
        case dock::DropZone::Right: return english ? L"Split right" : L"在右侧分栏";
        case dock::DropZone::Top: return english ? L"Split top" : L"在上方分栏";
        case dock::DropZone::Bottom: return english ? L"Split bottom" : L"在下方分栏";
        case dock::DropZone::Center: return english ? L"Move here" : L"移至此窗格";
        default: return {};
    }
}

void drawDropHintCard(Canvas& c, const Rect& box, dock::DropZone zone, bool active, float animT,
                      Color accent, bool english) {
    if (box.w < 12.f || box.h < 12.f) return;
    const float sc = 0.98f + 0.02f * animT;
    const float dw = box.w * (1.f - sc) * 0.5f;
    const float dh = box.h * (1.f - sc) * 0.5f;
    const Rect card{ box.x + dw, box.y + dh, std::max(0.f, box.w - dw * 2.f), std::max(0.f, box.h - dh * 2.f) };

    const Color borderIdle = Tok::color(Tk::kColorBorderBase).scaleAlpha(0.85f * animT);
    const Color borderCol = active ? accent.withAlpha(animT) : borderIdle;
    if (active) {
        c.fillRoundRect(card, 14.f, accent.withAlpha(0.08f * animT));
    }
    c.strokeRoundRectDashed(card, Corners(14.f), borderCol, 1.5f, 6.f, 4.f);

    const Color fg = (active ? Tok::color(Tk::kColorTextSecondary) : Tok::color(Tk::kColorTextPlaceholder))
                         .withAlpha(animT);
    const float cx = card.x + card.w * 0.5f;
    const float cy = card.y + card.h * 0.5f;
    drawDropZoneGlyph(c, Point{ cx, cy - 12.f }, zone, fg);

    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = 13.f;
    font.weight = 500;
    const std::wstring lbl(dropZoneLabel(zone, english));
    paintText(c, lbl, font, Rect{ card.x + 12.f, cy + 4.f, std::max(0.f, card.w - 24.f), 22.f },
              fg, Align::Center, false, true);
}

// 绘制 600ms 窗格内发光闪烁（对齐 SidebarRight.module.css flashOdd / flashEven）
void drawPaneFlashGlow(Canvas& c, const Rect& paneRect, float strength, bool dark) {
    if (strength <= 0.005f || paneRect.w < 8.f || paneRect.h < 8.f) return;
    const Color base = dark ? Color(0xFFFFFFFFu) : Tok::color(Tk::kColorPrimary);
    // 1px 内描边环 + 近光晕 + 远光晕（模拟 inset box-shadow 48% / 16% / 10%）
    c.strokeRoundRect(Rect{ paneRect.x + 0.5f, paneRect.y + 0.5f, paneRect.w - 1.f, paneRect.h - 1.f },
                      0.f, base.withAlpha(0.48f * strength), 1.f);
    constexpr float kFar = 10.f;
    const Color nearCol = base.withAlpha(0.18f * strength);
    const Color clear = base.withAlpha(0.f);
    const Rect topBand{ paneRect.x, paneRect.y, paneRect.w, std::min(kFar, paneRect.h * 0.5f) };
    const Rect botBand{ paneRect.x, paneRect.bottom() - std::min(kFar, paneRect.h * 0.5f),
                        paneRect.w, std::min(kFar, paneRect.h * 0.5f) };
    const Rect leftBand{ paneRect.x, paneRect.y, std::min(kFar, paneRect.w * 0.5f), paneRect.h };
    const Rect rightBand{ paneRect.right() - std::min(kFar, paneRect.w * 0.5f), paneRect.y,
                          std::min(kFar, paneRect.w * 0.5f), paneRect.h };
    c.fillRectGradient(topBand, LinearGradient::vertical(topBand, nearCol, clear));
    c.fillRectGradient(botBand, LinearGradient::vertical(botBand, clear, nearCol));
    c.fillRectGradient(leftBand, LinearGradient::horizontal(leftBand, nearCol, clear));
    c.fillRectGradient(rightBand, LinearGradient::horizontal(rightBand, clear, nearCol));
}

}  // namespace

Rect clampFloatRectWithInset(const Rect& rect, const Rect& viewport, float topInset, float minW, float minH) {
    const float availH = std::max(minH, viewport.h - topInset);
    Rect out = rect;
    out.w = std::clamp(out.w, minW, std::max(minW, viewport.w));
    out.h = std::clamp(out.h, minH, availH);
    out.x = std::clamp(out.x, viewport.x, std::max(viewport.x, viewport.right() - out.w));
    out.y = std::clamp(out.y, viewport.y + topInset, std::max(viewport.y + topInset, viewport.bottom() - out.h));
    return out;
}

Rect resistedFloatRect(const Rect& desired, const Rect& legal) {
    Rect out = desired;
    out.x = resistAxis(desired.x, legal.x);
    out.y = resistAxis(desired.y, legal.y);
    return out;
}

void recordFloatSample(std::vector<FloatDrawnSample>& samples, double nowMs, const Rect& drawn) {
    samples.push_back(FloatDrawnSample{ nowMs, drawn.x, drawn.y });
    while (samples.size() > 1 && nowMs - samples.front().tMs > 100.0) {
        samples.erase(samples.begin());
    }
}

Point computeReleaseVelocity(const std::vector<FloatDrawnSample>& samples) {
    if (samples.size() < 2) return { 0.f, 0.f };
    const auto& first = samples.front();
    const auto& last = samples.back();
    const double dtMs = last.tMs - first.tMs;
    if (dtMs <= 0.5) return { 0.f, 0.f };
    auto rate = [&](float travel) {
        return std::clamp(static_cast<float>(travel / dtMs * 1000.0), -kSpringMaxVel, kSpringMaxVel);
    };
    return { rate(last.x - first.x), rate(last.y - first.y) };
}

void startFloatSpring(FloatSettlingState& st, dock::PaneId paneId, const Rect& from, const Rect& target,
                      Point releaseVel) {
    const double now = animationNowMs();
    st.active = true;
    st.paneId = paneId;
    st.target = target;
    st.current = from;
    st.startedMs = now;
    st.lastMs = now;
    st.x = { from.x, launchSpringVelocity(from.x, target.x, releaseVel.x, kFloatResistance) };
    st.y = { from.y, launchSpringVelocity(from.y, target.y, releaseVel.y, kFloatResistance) };
}

bool stepFloatSpring(FloatSettlingState& st, double nowMs) {
    if (!st.active) return false;
    const double gap = nowMs - st.lastMs;
    st.lastMs = nowMs;
    if (gap > kSpringStallMs || (nowMs - st.startedMs) >= kSpringDeadlineMs) {
        st.active = false;
        st.current = st.target;
        return false;
    }
    const float dtSec = static_cast<float>(std::clamp(gap, 0.0, kSpringMaxFrameMs)) / 1000.f;
    if (dtSec > 0.f) {
        st.x = stepSpringAxis(st.x, st.target.x, dtSec);
        st.y = stepSpringAxis(st.y, st.target.y, dtSec);
    }
    if (springAxisSettled(st.x, st.target.x) && springAxisSettled(st.y, st.target.y)) {
        st.active = false;
        st.current = st.target;
        return false;
    }
    st.current = Rect{ st.x.position, st.y.position, st.target.w, st.target.h };
    return true;
}

void drawDockOverlay(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const DockOverlayVisual*>(vp);
    if (!v.ui) return;
    const DockUiState& ui = *v.ui;
    const double now = animationNowMs();
    const Color accent = Tok::color(Tk::kColorPrimary);
    const bool dark = Theme::current().dark();

    // 1. 重复揭示已显示停靠窗格的 600ms 内发光闪烁（对齐 SidebarRight.module.css；减弱动态模式下稳态保持 600ms）
    if (ui.activeFlashPane.valid() && ui.flashStartMs > 0.0 && v.model) {
        const double elapsed = now - ui.flashStartMs;
        constexpr double kFlashDurationMs = 600.0;
        if (elapsed >= 0.0 && elapsed < kFlashDurationMs) {
            const bool rm = isReducedMotion();
            const float raw = static_cast<float>(elapsed / kFlashDurationMs);
            const float strength = rm ? 1.f : (1.f - ease(Easing::EaseInOut, raw));
            const Rect localVp{ 0.f, 0.f, v.bounds.w, v.bounds.h };
            const auto geom = v.model->computeLayout(localVp, v.handleThickness);
            for (const auto& pl : geom.dockedPanes) {
                if (pl.paneId == ui.activeFlashPane) {
                    const Rect drawPane{ pl.bounds.x + v.bounds.x, pl.bounds.y + v.bounds.y,
                                         pl.bounds.w, pl.bounds.h };
                    drawPaneFlashGlow(c, drawPane, strength, dark);
                    break;
                }
            }
            if (rm) {
                scheduleRedrawTick(std::max(16.0, kFlashDurationMs - elapsed + 8.0));
            } else {
                requestPaintFrame();
            }
        }
    }

    if ((!ui.draggingTab || !ui.dragActive) && !ui.externalDragActive) return;

    // 2. 窗格内容区拖拽落区预览：140ms 淡入遮罩 + 水平双卡/中央单卡虚线指引（标签条插入走 .slot 光标）
    const bool showBodyDrop =
        ui.hoverZone != dock::DropZone::None &&
        ui.hoverZone != dock::DropZone::Float &&
        ui.hoverInsertIndex < 0 &&
        ui.hoverTargetRect.w > 8.f &&
        ui.hoverTargetRect.h > 8.f;
    if (showBodyDrop) {
        const bool rm = isReducedMotion();
        const float rawT = rm ? 1.f : static_cast<float>(std::clamp((now - ui.overlayStartMs) / 140.0, 0.0, 1.0));
        const float animT = rm ? 1.f : ease(Easing::EaseOut, rawT);
        if (!rm && rawT < 1.f) requestPaintFrame();

        const Rect bodyR{ ui.hoverTargetRect.x + v.bounds.x, ui.hoverTargetRect.y + v.bounds.y,
                          ui.hoverTargetRect.w, ui.hoverTargetRect.h };
        const Color scrimCol = Tok::color(Tk::kColorBgPage).withAlpha(0.72f * animT);
        c.fillBackdropBlur(bodyR, 0.f, 6.f * animT, 1.f, scrimCol);

        constexpr float kPad = 8.f;
        constexpr float kHalfGap = 4.f;
        if (v.horizontalSplitOnly && ui.hoverZone != dock::DropZone::Center) {
            const float halfW = bodyR.w * 0.5f;
            const Rect leftBox{ bodyR.x + kPad, bodyR.y + kPad,
                                std::max(0.f, halfW - kPad - kHalfGap), std::max(0.f, bodyR.h - kPad * 2.f) };
            const Rect rightBox{ bodyR.x + halfW + kHalfGap, bodyR.y + kPad,
                                 std::max(0.f, bodyR.w - halfW - kHalfGap - kPad), std::max(0.f, bodyR.h - kPad * 2.f) };
            drawDropHintCard(c, leftBox, dock::DropZone::Left, ui.hoverZone == dock::DropZone::Left,
                             animT, accent, v.englishLabels);
            drawDropHintCard(c, rightBox, dock::DropZone::Right, ui.hoverZone == dock::DropZone::Right,
                             animT, accent, v.englishLabels);
        } else {
            Rect hintBox{};
            if (ui.hoverZone == dock::DropZone::Center) {
                hintBox = Rect{ bodyR.x + kPad, bodyR.y + kPad,
                                std::max(0.f, bodyR.w - kPad * 2.f), std::max(0.f, bodyR.h - kPad * 2.f) };
            } else {
                const Rect prev = dock::DockModel::previewRectForZone(bodyR, ui.hoverZone);
                hintBox = Rect{ prev.x + 2.f, prev.y + 2.f,
                                std::max(0.f, prev.w - 4.f), std::max(0.f, prev.h - 4.f) };
            }
            auto& mutUi = const_cast<DockUiState&>(ui);
            if (rm || mutUi.animHintBox.w <= 1.f || rawT < 0.05f) {
                mutUi.animHintBox = hintBox;
                mutUi.animHintLastMs = now;
            } else {
                const float dt = static_cast<float>(std::clamp(now - mutUi.animHintLastMs, 1.0, 50.0));
                mutUi.animHintLastMs = now;
                const float k = 1.f - std::exp(-dt / 32.f);
                mutUi.animHintBox.x += (hintBox.x - mutUi.animHintBox.x) * k;
                mutUi.animHintBox.y += (hintBox.y - mutUi.animHintBox.y) * k;
                mutUi.animHintBox.w += (hintBox.w - mutUi.animHintBox.w) * k;
                mutUi.animHintBox.h += (hintBox.h - mutUi.animHintBox.h) * k;
                const float err = std::fabs(hintBox.x - mutUi.animHintBox.x) +
                                  std::fabs(hintBox.y - mutUi.animHintBox.y) +
                                  std::fabs(hintBox.w - mutUi.animHintBox.w) +
                                  std::fabs(hintBox.h - mutUi.animHintBox.h);
                if (err > 0.6f) requestPaintFrame();
            }
            drawDropHintCard(c, mutUi.animHintBox, ui.hoverZone, true, animT, accent, v.englishLabels);
        }
    }

    if (!ui.draggingTab || !ui.dragActive) return;

    // 3. 跟随指针的拖拽标签轻量幽灵胶囊
    const Rect ghost{ ui.dragCurWin.x - ui.rootAbs.x + v.bounds.x + 12.f,
                      ui.dragCurWin.y - ui.rootAbs.y + v.bounds.y + 12.f,
                      168.f, 28.f };
    c.drawShadow(ghost, 8.f, 12.f, 0.f, 4.f, Color(0x28000000u));
    c.fillRoundRect(ghost, 8.f, Tok::color(Tk::kColorBgCard));
    c.strokeRoundRect(ghost, 8.f, Tok::color(Tk::kColorBorderBase), 1.f);
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = 12.5f;
    font.weight = 500;
    std::wstring dragTitle;
    if (v.model) {
        if (const dock::DockTab* dt = v.model->findTab(ui.dragTabId)) dragTitle = dt->title;
    }
    std::wstring hint = dragTitle;
    if (ui.detachToWindow) hint = dragTitle + (v.englishLabels ? L" (Window)" : L" (独立窗口)");
    else if (ui.hoverZone == dock::DropZone::Float) hint = dragTitle + (v.englishLabels ? L" (Float)" : L" (浮窗)");
    paintText(c, hint, font, Rect{ ghost.x + 10.f, ghost.y, ghost.w - 20.f, ghost.h },
              Tok::color(Tk::kColorTextPrimary), Align::Start, false, true);
}

void resolveHoverDropZone(const dock::DockModel& model, const Rect& vp, Point localPt,
                          float tabBarH, float handleThick, bool allowSplit, bool horizontalOnly,
                          bool allowFloat, dock::TabId selfTabId, DockUiState& s) {
    const dock::PaneId prevPane = s.hoverTargetPane;
    const dock::DropZone prevZone = s.hoverZone;
    s.hoverTargetPane = {};
    s.hoverZone = dock::DropZone::None;
    s.hoverInsertIndex = -1;
    s.hoverTargetRect = {};
    if (!vp.contains(localPt)) {
        if (allowFloat) s.hoverZone = dock::DropZone::Float;
        return;
    }
    const auto g = model.computeLayout(vp, handleThick);
    for (const auto& p : g.dockedPanes) {
        if (!p.bounds.contains(localPt)) continue;
        s.hoverTargetPane = p.paneId;
        const dock::DockPane* dp = model.findPane(p.paneId);
        if (localPt.y < p.bounds.y + tabBarH) {
            s.hoverZone = dock::DropZone::Center;
            s.hoverTargetRect = Rect{ p.bounds.x, p.bounds.y, p.bounds.w, tabBarH };
            if (dp && !dp->tabs.empty()) {
                // 按标签真实估算宽度（含 10px 槽位与当前横向滚动偏移）精确计算插入槽位索引
                float scrollX = 0.f;
                if (auto sit = s.stripScrollX.find(p.paneId.v); sit != s.stripScrollX.end()) scrollX = sit->second;
                const float relX = (localPt.x - (p.bounds.x + 10.f)) + scrollX;
                const bool isLoneQuiet =
                    dp->tabs.size() == 1 && model.findTab(dp->tabs.front()) && !model.findTab(dp->tabs.front())->closable;
                float cursor = 0.f;
                int insertIdx = static_cast<int>(dp->tabs.size());
                for (size_t i = 0; i < dp->tabs.size(); ++i) {
                    const dock::DockTab* t = model.findTab(dp->tabs[i]);
                    const float w = t ? estimateFlatTabWidth(*t, isLoneQuiet) : 80.f;
                    if (relX < cursor + w * 0.5f) {
                        insertIdx = static_cast<int>(i);
                        break;
                    }
                    cursor += w + 10.f;
                }
                s.hoverInsertIndex = std::clamp(insertIdx, 0, static_cast<int>(dp->tabs.size()));
            }
        } else {
            const Rect contentBox{ p.bounds.x, p.bounds.y + tabBarH,
                                   p.bounds.w, std::max(1.f, p.bounds.h - tabBarH) };
            const bool canSplitHere =
                allowSplit && (!selfTabId.valid() || model.canSplitWithTab(p.paneId, selfTabId));
            s.hoverZone = dock::DockModel::hitDropZone(contentBox, localPt, canSplitHere, horizontalOnly);
            s.hoverTargetRect = contentBox;
            if (prevPane != p.paneId || prevZone == dock::DropZone::None || prevZone == dock::DropZone::Float ||
                s.lastOverlayPane != p.paneId) {
                s.overlayStartMs = animationNowMs();
                s.lastOverlayPane = p.paneId;
            }
            s.lastOverlayZone = s.hoverZone;
        }
        return;
    }
}

void drawHandle(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const HandleVisual*>(vp);
    const bool dark = Theme::current().dark();
    if (v.islandsMode) {
        const float t = v.active ? 1.f : std::clamp(v.hoverT, 0.f, 1.f);
        if (t > 0.01f) {
            const Color col = Tok::color(Tk::kColorPrimary).withAlpha(0.75f * t);
            if (v.orientation == Orientation::Horizontal) {
                const float cx = v.bounds.x + v.bounds.w * 0.5f;
                c.fillRoundRect(Rect{ cx - 1.f, v.bounds.y + 8.f, 2.f, std::max(0.f, v.bounds.h - 16.f) }, 1.f, col);
            } else {
                const float cy = v.bounds.y + v.bounds.h * 0.5f;
                c.fillRoundRect(Rect{ v.bounds.x + 8.f, cy - 1.f, std::max(0.f, v.bounds.w - 16.f), 2.f }, 1.f, col);
            }
        }
        return;
    }
    if (v.flatChrome) {
        // 对齐原版 dockkit.module.css：静止态 0.5px 极细发丝线，悬停/拖拽 120ms 渐显 1px 灰色渐变握柄
        const Color restLine = dark ? Color(0xFF2E3036u) : Color(0xFFE5E7EBu);
        const float cx = v.bounds.x + v.bounds.w * 0.5f;
        const float cy = v.bounds.y + v.bounds.h * 0.5f;
        if (v.orientation == Orientation::Horizontal) {
            c.drawLine(Point{ cx, v.bounds.y }, Point{ cx, v.bounds.bottom() }, restLine, 0.75f);
        } else {
            c.drawLine(Point{ v.bounds.x, cy }, Point{ v.bounds.right(), cy }, restLine, 0.75f);
        }
        const float t = v.active ? 1.f : std::clamp(v.hoverT, 0.f, 1.f);
        if (t > 0.01f) {
            const Color peak = (dark ? Color(0xFF81858Cu) : Color(0xFFADB2B8u)).withAlpha(t);
            const Color clear = peak.withAlpha(0.f);
            LinearGradient grad;
            grad.stops[0] = { 0.f, clear };
            grad.stops[1] = { 0.5f, peak };
            grad.stops[2] = { 1.f, clear };
            grad.count = 3;
            if (v.orientation == Orientation::Horizontal) {
                const Rect grip{ cx - 0.5f, v.bounds.y, 1.f, v.bounds.h };
                grad.start = { grip.x, grip.y };
                grad.end = { grip.x, grip.bottom() };
                c.fillRectGradient(grip, grad);
            } else {
                const Rect grip{ v.bounds.x, cy - 0.5f, v.bounds.w, 1.f };
                grad.start = { grip.x, grip.y };
                grad.end = { grip.right(), grip.y };
                c.fillRectGradient(grip, grad);
            }
        }
        return;
    }

    const bool hot = v.active || ((v.state & kHover) != 0);
    const Color lineColor = hot ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorBorderBase);
    if (v.orientation == Orientation::Horizontal) {
        const float cx = v.bounds.x + v.bounds.w * 0.5f;
        c.drawLine(Point{ cx, v.bounds.y }, Point{ cx, v.bounds.bottom() }, lineColor, hot ? 2.f : 1.f);
    } else {
        const float cy = v.bounds.y + v.bounds.h * 0.5f;
        c.drawLine(Point{ v.bounds.x, cy }, Point{ v.bounds.right(), cy }, lineColor, hot ? 2.f : 1.f);
    }
}

Rect tabCloseRect(const Rect& bounds, bool flatChrome) {
    if (flatChrome) {
        // 对齐 dockkit.module.css .tabClose：20×20 绝对定位，距右边缘 4px、距顶 4px
        return Rect{ bounds.right() - 24.f, bounds.y + (bounds.h - 20.f) * 0.5f, 20.f, 20.f };
    }
    return Rect{ bounds.right() - 22.f, bounds.y + (bounds.h - 16.f) * 0.5f, 16.f, 16.f };
}

float estimateFlatTabWidth(const dock::DockTab& tab, bool quiet) {
    float textW = 0.f;
    for (wchar_t ch : tab.title) {
        textW += (static_cast<uint32_t>(ch) > 0x7Fu) ? 13.0f : 7.4f;
    }
    const float iconW = tab.iconName.empty() ? 0.f : 20.f;
    // 预留关闭/钉住/未保存圆点占位区（24px），避免状态变化引发标签宽度抖动
    const float actionW = (!quiet && (tab.closable || tab.pinned || tab.dirty)) ? 24.f : 0.f;
    const float raw = 20.f + iconW + textW + actionW;
    // 对齐原版 dockkit.module.css .tab：content-box min 80px / max 170px + 左右内边距 20px = 100..190px
    return std::clamp(raw, quiet ? 64.f : 100.f, 190.f);
}

void drawPinGlyph(Canvas& c, const Rect& cr, Color col) {
    const float cx = cr.x + cr.w * 0.5f;
    const float cy = cr.y + cr.h * 0.5f;
    c.drawLine(Point{ cx - 2.5f, cy - 3.5f }, Point{ cx + 2.5f, cy - 3.5f }, col, 1.4f);
    c.drawLine(Point{ cx - 1.8f, cy - 3.5f }, Point{ cx - 2.6f, cy + 0.8f }, col, 1.2f);
    c.drawLine(Point{ cx + 1.8f, cy - 3.5f }, Point{ cx + 2.6f, cy + 0.8f }, col, 1.2f);
    c.drawLine(Point{ cx - 3.2f, cy + 0.8f }, Point{ cx + 3.2f, cy + 0.8f }, col, 1.4f);
    c.drawLine(Point{ cx, cy + 0.8f }, Point{ cx, cy + 4.4f }, col, 1.3f);
}

void drawTabSlot(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const TabSlotVisual*>(vp);
    const Rect r = v.bounds;
    const float cx = r.x + r.w * 0.5f;
    if (v.showCaret) {
        // 对齐 dockkit.module.css .slotCaret：2×20 主题色插入光标
        const Rect caret{ cx - 1.f, r.y + (r.h - 20.f) * 0.5f, 2.f, 20.f };
        c.fillRoundRect(caret, 1.f, Tok::color(Tk::kColorPrimary));
        return;
    }
    if (v.showDivider) {
        const bool dark = Theme::current().dark();
        const Color sep = dark ? Color(0xFF34363Au) : Color(0xFFE5E7EBu);
        const float y0 = r.y + (r.h - 14.f) * 0.5f;
        c.drawLine(Point{ cx, y0 }, Point{ cx, y0 + 14.f }, sep, 0.75f);
    }
}

void drawStripScrollOverlay(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const StripScrollOverlayVisual*>(vp);
    constexpr float kFadeW = 24.f;
    if (v.bounds.w <= kFadeW || v.bounds.h <= 1.f) return;
    if (v.fadeLeft) {
        const Rect lr{ v.bounds.x, v.bounds.y, kFadeW, v.bounds.h };
        c.fillRectGradient(lr, LinearGradient::horizontal(lr, v.fadeBg, v.fadeBg.withAlpha(0.f)));
    }
    if (v.fadeRight) {
        const Rect rr{ v.bounds.right() - kFadeW, v.bounds.y, kFadeW, v.bounds.h };
        c.fillRectGradient(rr, LinearGradient::horizontal(rr, v.fadeBg.withAlpha(0.f), v.fadeBg));
    }
}

void drawTabChip(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const TabChipVisual*>(vp);
    const Rect r = v.bounds;
    const float hoverT = std::clamp(v.hoverT, 0.f, 1.f);
    const bool hovered = (v.state & kHover) != 0;
    const bool dark = Theme::current().dark();

    if (v.ideaTabs) {
        // 底色与悬停/激活层次全部由当前主题 Token + 可选 paneBg 合成生成（保证标题右缘渐隐遮罩始终为实色）
        const Color paneBg = v.paneBg.a() > 0 ? v.paneBg : Tok::color(Tk::kColorBgCard);
        const Color baseTint = v.bgTint.a() > 0 ? v.bgTint.compositeOver(paneBg) : paneBg;
        const Color hoverCol = Tok::color(Tk::kColorBgHover).compositeOver(paneBg);
        const Color activeBg = paneBg.mix(hoverCol, dark ? 0.55f : 0.75f);
        const Color hoverBg = paneBg.mix(hoverCol, dark ? 0.35f : 0.45f);
        const Color chipBg = v.quiet ? baseTint
                                     : (v.active ? baseTint.mix(activeBg, 0.72f) : baseTint.mix(hoverBg, hoverT));
        if (v.bgTint.a() > 0 || v.active || hoverT > 0.01f) {
            c.fillRect(r, chipBg);
        }
        if (v.active && !v.quiet) {
            c.fillRoundRect(Rect{ r.x + 4.f, r.bottom() - 3.f, std::max(0.f, r.w - 8.f), 3.f },
                            1.5f, Tok::color(Tk::kColorPrimary));
        }

        const float contentAlpha = v.dragging ? 0.5f : 1.f;
        float textX = r.x + 10.f;
        {
            const Rect ir{ textX, r.y + (r.h - 15.f) * 0.5f, 15.f, 15.f };
            const Color ic = (v.iconColor.a() > 0
                                  ? v.iconColor
                                  : (v.active ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary)))
                                 .withAlpha(contentAlpha);
            if (v.renderTabIcon && v.renderTabIcon(v.tab, c, ir, ic)) {
                textX += 20.f;
            } else if (!v.iconName.empty()) {
                c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, ic);
                textX += 20.f;
            }
        }

        const bool showDirtyDot = (!v.quiet && !v.pinned && v.dirty && !hovered && !v.closeHot);
        const float closeVis = (!v.quiet && v.closable && !v.pinned)
                                   ? (v.dirty ? ((hovered || v.closeHot) ? 1.f : 0.f) : (v.active ? 1.f : hoverT))
                                   : 0.f;
        const bool showActionSlot = (v.pinned && !v.quiet) || showDirtyDot || closeVis > 0.02f;
        // 裁剪高度扣除底部 4px，避免标题渐变遮罩覆盖激活标签的 3px 主题色底线
        const float clipH = (v.active && !v.quiet) ? std::max(0.f, r.h - 4.f) : r.h;
        const Rect titleClip{ textX, r.y, std::max(0.f, r.right() - 10.f - textX), clipH };
        FontSpec font = Tok::font(Tk::kFontBase);
        font.size = 12.5f;
        font.weight = (v.active && !v.quiet) ? 600 : 400;
        const Color txtCol = (v.titleColor.a() > 0
                                  ? v.titleColor
                                  : ((v.active || v.quiet) ? Tok::color(Tk::kColorTextPrimary)
                                                           : Tok::color(Tk::kColorTextSecondary)))
                                 .withAlpha(contentAlpha);
        if (titleClip.w > 2.f) {
            c.pushClip(titleClip);
            paintText(c, v.title, font, Rect{ titleClip.x, r.y, 10000.f, r.h },
                      txtCol, Align::Start, false, false);
            const float solidCoverRight = showActionSlot ? (showDirtyDot || v.pinned ? 14.f : 14.f * closeVis) : 0.f;
            const float fadeW = 14.f;
            const float fadeEnd = titleClip.right() - solidCoverRight;
            const float fadeStart = std::max(titleClip.x, fadeEnd - fadeW);
            if (fadeEnd > fadeStart) {
                const Rect fadeR{ fadeStart, titleClip.y, fadeEnd - fadeStart, clipH };
                c.fillRectGradient(fadeR, LinearGradient::horizontal(fadeR, chipBg.withAlpha(0.f), chipBg));
            }
            if (solidCoverRight > 0.f && fadeEnd < titleClip.right()) {
                c.fillRect(Rect{ fadeEnd, titleClip.y, titleClip.right() - fadeEnd, clipH }, chipBg);
            }
            c.popClip();
        }

        if (v.pinned && !v.quiet) {
            const Rect cr = tabCloseRect(r, true);
            if (v.closeHot) c.fillRoundRect(cr, 5.f, Tok::color(Tk::kColorBgHover));
            drawPinGlyph(c, cr, (v.closeHot || v.dirty) ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextSecondary));
        } else if (showDirtyDot) {
            const Rect cr = tabCloseRect(r, true);
            const float cx = cr.x + cr.w * 0.5f;
            const float cy = cr.y + cr.h * 0.5f;
            c.fillEllipse(Rect{ cx - 3.2f, cy - 3.2f, 6.4f, 6.4f },
                          Tok::color(Tk::kColorPrimary).withAlpha(contentAlpha));
        } else if (closeVis > 0.02f) {
            const Rect cr = tabCloseRect(r, true);
            if (v.closeHot) c.fillRoundRect(cr, 5.f, Tok::color(Tk::kColorBgHover).scaleAlpha(closeVis));
            const std::wstring& closeIcon = Tok::text(Tk::kIconClose);
            const Color cc = (v.closeHot ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextPlaceholder)).withAlpha(closeVis);
            c.drawSvg(SvgRef{ closeIcon.c_str() }, Rect{ cr.x + 4.f, cr.y + 4.f, cr.w - 8.f, cr.h - 8.f }, cc);
        }
        return;
    }

    if (v.flatChrome) {
        const Color paneBg = v.paneBg.a() > 0 ? v.paneBg : Tok::color(Tk::kColorBgCard);
        const Color hoverCol = Tok::color(Tk::kColorBgHover).compositeOver(paneBg);
        const Color activeBg = paneBg.mix(hoverCol, dark ? 0.6f : 0.78f);
        const Color hoverBg = paneBg.mix(hoverCol, dark ? 0.35f : 0.48f);
        const Color chipBg = v.quiet ? paneBg
                                     : (v.active ? activeBg : paneBg.mix(hoverBg, std::clamp(v.hoverT, 0.f, 1.f)));
        if (!v.quiet && (v.active || v.hoverT > 0.01f)) {
            c.fillRoundRect(r, 8.f, chipBg);
        }

        const float contentAlpha = v.dragging ? 0.5f : 1.f;
        float textX = r.x + 10.f;
        {
            const Rect ir{ textX, r.y + (r.h - 15.f) * 0.5f, 15.f, 15.f };
            const Color ic = (v.iconColor.a() > 0
                                  ? v.iconColor
                                  : (v.active ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary)))
                                 .withAlpha(contentAlpha);
            if (v.renderTabIcon && v.renderTabIcon(v.tab, c, ir, ic)) {
                textX += 20.f;
            } else if (!v.iconName.empty()) {
                c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, ic);
                textX += 20.f;
            }
        }

        const bool showCloseBtn = !v.quiet && ((v.pinned) || (v.closable && (v.active || hovered)));
        // 标题始终延展至右侧 10px（绝不因关闭按钮显隐而抖动），尾部通过线性渐变自然淡出
        const Rect titleClip{ textX, r.y, std::max(0.f, r.right() - 10.f - textX), r.h };
        FontSpec font = Tok::font(Tk::kFontBase);
        font.size = 13.f;
        font.weight = 400;
        const Color txtCol = (v.titleColor.a() > 0
                                  ? v.titleColor
                                  : ((v.active || v.quiet) ? Tok::color(Tk::kColorTextPrimary)
                                                           : Tok::color(Tk::kColorTextSecondary)))
                                 .withAlpha(contentAlpha);
        if (titleClip.w > 2.f) {
            c.pushClip(titleClip);
            paintText(c, v.title, font, Rect{ titleClip.x, titleClip.y, 10000.f, titleClip.h },
                      txtCol, Align::Start, false, false);
            // 尾部 16px 渐隐遮罩：显示关闭按钮时将渐隐区左移 14px，让文字平滑隐入关闭按钮背后
            const float solidCoverRight = showCloseBtn ? 14.f : 0.f;
            const float fadeW = 16.f;
            const float fadeEnd = titleClip.right() - solidCoverRight;
            const float fadeStart = std::max(titleClip.x, fadeEnd - fadeW);
            if (fadeEnd > fadeStart) {
                const Rect fadeR{ fadeStart, titleClip.y, fadeEnd - fadeStart, titleClip.h };
                c.fillRectGradient(fadeR, LinearGradient::horizontal(fadeR, chipBg.withAlpha(0.f), chipBg));
            }
            if (solidCoverRight > 0.f && fadeEnd < titleClip.right()) {
                c.fillRect(Rect{ fadeEnd, titleClip.y, titleClip.right() - fadeEnd, titleClip.h }, chipBg);
            }
            c.popClip();
        }

        if (v.pinned && !v.quiet) {
            const Rect cr = tabCloseRect(r, true);
            if (v.closeHot) c.fillRoundRect(cr, 6.f, dark ? Color(0xFF3A3A3Eu) : Color(0xFFE2E5EAu));
            drawPinGlyph(c, cr, v.closeHot ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextSecondary));
        } else if (v.closable && !v.quiet && (v.active || hovered)) {
            const Rect cr = tabCloseRect(r, true);
            if (v.closeHot) c.fillRoundRect(cr, 6.f, dark ? Color(0xFF3A3A3Eu) : Color(0xFFE2E5EAu));
            const std::wstring& closeIcon = Tok::text(Tk::kIconClose);
            const Color cc = v.closeHot ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextPlaceholder);
            c.drawSvg(SvgRef{ closeIcon.c_str() }, Rect{ cr.x + 4.f, cr.y + 4.f, cr.w - 8.f, cr.h - 8.f }, cc);
        }
        return;
    }

    const Color bg = v.active ? Tok::color(Tk::kColorBgCard)
                              : (hovered ? Tok::color(Tk::kColorBgHover) : Color(0u));
    if (bg.a() > 0) {
        c.fillRoundRect(Rect{ r.x + 2.f, r.y + 4.f, std::max(0.f, r.w - 4.f), std::max(0.f, r.h - 6.f) }, 6.f, bg);
    }
    if (v.active) {
        c.fillRect(Rect{ r.x + 8.f, r.bottom() - 2.f, std::max(0.f, r.w - 16.f), 2.f }, Tok::color(Tk::kColorPrimary));
    }
    float textX = r.x + 9.f;
    {
        const Rect ir{ textX, r.y + (r.h - 14.f) * 0.5f, 14.f, 14.f };
        const Color ic = v.iconColor.a() > 0
                             ? v.iconColor
                             : (v.active ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextSecondary));
        if (v.renderTabIcon && v.renderTabIcon(v.tab, c, ir, ic)) {
            textX += 18.f;
        } else if (!v.iconName.empty()) {
            c.drawSvg(SvgRef{ v.iconName.c_str() }, ir, ic);
            textX += 18.f;
        }
    }
    const float rightPad = (v.closable || v.pinned) ? 24.f : 8.f;
    const Rect textRect{ textX, r.y, std::max(0.f, r.right() - rightPad - textX), r.h };
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = Tok::number(Tk::kFontSizeXs);
    font.weight = v.active ? 600 : 400;
    const Color txtCol = v.titleColor.a() > 0
                             ? v.titleColor
                             : (v.active ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary));
    paintText(c, v.title, font, textRect, txtCol, Align::Start, false, true);

    if (v.pinned) {
        const Rect cr = tabCloseRect(r, false);
        if (v.closeHot) c.fillRoundRect(cr, 4.f, Tok::color(Tk::kColorBgHover));
        drawPinGlyph(c, cr, (v.closeHot || v.dirty) ? Tok::color(Tk::kColorPrimary) : Tok::color(Tk::kColorTextSecondary));
    } else if (v.dirty && !hovered && !v.closeHot) {
        const Rect cr = tabCloseRect(r, false);
        const float cx = cr.x + cr.w * 0.5f;
        const float cy = cr.y + cr.h * 0.5f;
        c.fillEllipse(Rect{ cx - 3.f, cy - 3.f, 6.f, 6.f }, Tok::color(Tk::kColorPrimary));
    } else if (v.closable && (v.active || hovered)) {
        const Rect cr = tabCloseRect(r, false);
        if (v.closeHot) c.fillRoundRect(cr, 4.f, Tok::color(Tk::kColorBgHover));
        const std::wstring& closeIcon = Tok::text(Tk::kIconClose);
        c.drawSvg(SvgRef{ closeIcon.c_str() }, Rect{ cr.x + 2.f, cr.y + 2.f, cr.w - 4.f, cr.h - 4.f },
                  Tok::color(Tk::kColorTextSecondary));
    }
}

void drawAddTabBtn(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const AddTabBtnVisual*>(vp);
    const Rect r = v.bounds;
    const float t = std::clamp(v.hoverT, 0.f, 1.f);
    if (t > 0.01f) {
        c.fillRoundRect(r, 8.f, Tok::color(Tk::kColorBgHover).withAlpha(t));
    }
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const float arm = 5.f;
    const Color col = Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), t);
    c.drawLine(Point{ cx - arm, cy }, Point{ cx + arm, cy }, col, 1.4f);
    c.drawLine(Point{ cx, cy - arm }, Point{ cx, cy + arm }, col, 1.4f);
}

void drawFloatActionBtn(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const FloatActionBtnVisual*>(vp);
    const Rect r = v.bounds;
    const float t = std::clamp(v.hoverT, 0.f, 1.f);
    if (t > 0.01f) {
        const Color hov = v.dark ? Color(0xFF35363Au) : Color(0xFFECEFF3u);
        c.fillRoundRect(r, 8.f, hov.withAlpha(t));
    }
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const Color col = Tok::color(Tk::kColorTextSecondary).mix(Tok::color(Tk::kColorTextPrimary), t);
    if (v.isClose) {
        c.drawLine(Point{ cx - 4.5f, cy - 4.5f }, Point{ cx + 4.5f, cy + 4.5f }, col, 1.4f);
        c.drawLine(Point{ cx + 4.5f, cy - 4.5f }, Point{ cx - 4.5f, cy + 4.5f }, col, 1.4f);
    } else {
        // 停靠回右侧栏图标（对齐原版 FloatHeader IconPanelLeftOutlineRegular 镜像）
        const Rect box{ cx - 6.5f, cy - 5.5f, 13.f, 11.f };
        c.strokeRoundRect(box, 2.5f, col, 1.3f);
        c.drawLine(Point{ box.right() - 4.2f, box.y }, Point{ box.right() - 4.2f, box.bottom() }, col, 1.3f);
    }
}

void drawPaneChrome(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const PaneChromeVisual*>(vp);
    const Rect r = v.bounds;
    const Color bg = v.paneBg.a() > 0 ? v.paneBg : Tok::color(Tk::kColorBgCard);
    const bool dark = Theme::current().dark();
    if (!v.isFloat && (v.flatChrome || v.islandsMode)) {
        if (v.islandsMode) {
            c.fillRoundRect(r, v.islandRadius, bg);
            const Color brd = v.focused ? Tok::color(Tk::kColorBorderBase) : Tok::color(Tk::kColorBorderLight);
            c.strokeRoundRect(r, v.islandRadius, brd, 1.f);
        } else {
            c.fillRect(r, bg);
        }
        if (v.ideaTabs) {
            const float x0 = v.islandsMode ? (r.x + 1.f) : r.x;
            const float x1 = v.islandsMode ? (r.right() - 1.f) : r.right();
            c.drawLine(Point{ x0, r.y + v.tabBarH }, Point{ x1, r.y + v.tabBarH },
                       Tok::color(Tk::kColorBorderLight), 1.f);
        }
        return;
    }
    if (v.isFloat && v.flatChrome) {
        // 对齐 dockkit.module.css .float：大圆角抬起面板 + prominent 阴影 + 绘制期实时 600ms 外发光闪烁
        registerPaintOccluder(mapPaintRectToWindow(r));
        constexpr float kFloatRadius = 28.f;
        float flashAlpha = 0.f;
        if (v.flashStartMs > 0.0) {
            const double elapsed = animationNowMs() - v.flashStartMs;
            constexpr double kFlashDurationMs = 600.0;
            if (elapsed >= 0.0 && elapsed < kFlashDurationMs) {
                const bool rm = isReducedMotion();
                flashAlpha = rm ? 1.f : (1.f - ease(Easing::EaseInOut, static_cast<float>(elapsed / kFlashDurationMs)));
                if (rm) {
                    scheduleRedrawTick(std::max(16.0, kFlashDurationMs - elapsed + 8.0));
                } else {
                    requestPaintFrame();
                }
            }
        }
        c.drawShadow(r, kFloatRadius, 24.f, 0.f, 8.f, Color(dark ? 0x58000000u : 0x26000000u));
        if (flashAlpha > 0.005f) {
            const Color glow = (dark ? Color(0xFFFFFFFFu) : Tok::color(Tk::kColorPrimary)).withAlpha(0.45f * flashAlpha);
            c.drawShadow(r, kFloatRadius, 12.f, 0.f, 0.f, glow);
        }
        const Color floatBg = dark ? Color(0xFF232326u) : Color(0xFFFFFFFFu);
        const Color stroke = dark ? Color(0xFF3A3B40u) : Color(0xFFE2E5EAu);
        c.fillRoundRect(r, kFloatRadius, floatBg);
        c.strokeRoundRect(r, kFloatRadius,
                          flashAlpha > 0.005f
                              ? stroke.mix(dark ? Color(0xFFFFFFFFu) : Tok::color(Tk::kColorPrimary), flashAlpha * 0.65f)
                              : stroke,
                          1.f);
        return;
    }
    const Color barBg = dark ? Color(0xFF151822u) : Color(0xFFF4F6FAu);
    const Color border = v.focused ? Tok::color(Tk::kColorPrimary).withAlpha(0.55f) : Tok::color(Tk::kColorBorderBase);
    if (v.isFloat) {
        registerPaintOccluder(mapPaintRectToWindow(r));
        c.drawShadow(r, 10.f, 16.f, 0.f, 5.f, Color(0x36000000u));
        c.fillRoundRect(r, 10.f, bg);
        c.fillRoundRect(Rect{ r.x, r.y, r.w, v.tabBarH }, Corners{ 10.f, 10.f, 0.f, 0.f }, barBg);
        c.strokeRoundRect(r, 10.f, border, 1.f);
    } else {
        c.fillRect(r, bg);
        c.fillRect(Rect{ r.x, r.y, r.w, v.tabBarH }, barBg);
        c.strokeRoundRect(r, 0.f, border, 1.f);
    }
    c.drawLine(Point{ r.x, r.y + v.tabBarH }, Point{ r.right(), r.y + v.tabBarH }, Tok::color(Tk::kColorBorderBase), 1.f);
}

void observeDockHostSize(const void* vp, Canvas&) {
    const auto& v = *static_cast<const SizeObserverVisual*>(vp);
    if (!v.measuredSize.valid() || v.bounds.w < 10.f || v.bounds.h < 10.f) return;
    const Size prev = v.measuredSize.peek();
    if (std::fabs(v.bounds.w - prev.w) > 1.f || std::fabs(v.bounds.h - prev.h) > 1.f) {
        v.measuredSize.set(Size{ v.bounds.w, v.bounds.h });
        if (Window* w = currentWindow()) w->requestFrame();
    }
}

}  // namespace el::ui::detail
