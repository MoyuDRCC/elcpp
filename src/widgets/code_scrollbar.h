// 代码类组件共享叠加滚动条（CodeEditor / CodeDiffView / CodeBlock）：
// 常规态浅淡纤细（4px / 0.14），悬停与拖拽采用帧率无关指数阻尼平滑加粗高亮（8px / 0.46 / 0.64）。
#pragma once

#include "el/core/animation.h"
#include "el/core/composer.h"

#include <algorithm>
#include <cmath>

namespace el::ui::detail {

inline constexpr float kCodeScrollIdleThick = 4.f;
inline constexpr float kCodeScrollHoverThick = 8.f;
inline constexpr float kCodeScrollHot = 14.f;
inline constexpr float kCodeScrollMargin = 3.f;

struct CodeScrollBarAxis {
    bool hovered = false;
    bool dragging = false;
    float hoverT = 0.f;      // 0 = 常规纤细态，1 = 悬停/拖拽加粗态
    float dragT = 0.f;       // 0 = 非拖拽，1 = 拖拽强高亮态
    double lastStepMs = 0.0; // 上次动画步进时间戳；收敛后归零，零空闲消耗
    Rect trackRect{};        // 14px 交互热区（用于悬停光标判定与点击/拖拽）
    Rect thumbRect{};        // 当前可视滑块矩形
    float trackStart = 0.f;  // 有效滚动轨道起点（含 inset）
    float trackSpan = 0.f;   // 有效滚动轨道长度（扣除首尾 inset 与角位预留）
    float dragAnchor = 0.f;
    float dragStartScroll = 0.f;

    bool active() const { return trackRect.w > 0.f && trackRect.h > 0.f; }

    bool setHovered(bool next) {
        if (hovered == next) return false;
        hovered = next;
        return true;
    }

    bool setDragging(bool next) {
        if (dragging == next) return false;
        dragging = next;
        return true;
    }

    // 帧率无关指数阻尼推进：悬停展开利落（48ms），移出回落柔和（72ms），收敛即停
    bool advance(double nowMs) {
        const float targetHover = (hovered || dragging) ? 1.f : 0.f;
        const float targetDrag = dragging ? 1.f : 0.f;
        const bool needHover = std::fabs(targetHover - hoverT) > 0.004f;
        const bool needDrag = std::fabs(targetDrag - dragT) > 0.004f;
        if (!needHover && !needDrag) {
            hoverT = targetHover;
            dragT = targetDrag;
            lastStepMs = 0.0;
            return false;
        }
        const float dt = (lastStepMs > 0.0)
                             ? static_cast<float>(std::clamp(nowMs - lastStepMs, 1.0, 48.0))
                             : 16.f;
        lastStepMs = nowMs;

        auto step = [dt](float& val, float target, float tauMs) -> bool {
            const float diff = target - val;
            if (std::fabs(diff) <= 0.004f) {
                val = target;
                return false;
            }
            val += diff * (1.f - std::exp(-dt / tauMs));
            if (std::fabs(target - val) <= 0.004f) {
                val = target;
                return false;
            }
            return true;
        };

        const bool runH = step(hoverT, targetHover, targetHover > hoverT ? 48.f : 72.f);
        const bool runD = step(dragT, targetDrag, 38.f);
        if (!runH && !runD) {
            lastStepMs = 0.0;
            return false;
        }
        return true;
    }

    float thickness() const {
        return kCodeScrollIdleThick + (kCodeScrollHoverThick - kCodeScrollIdleThick) * hoverT;
    }

    float alpha() const {
        return 0.14f + 0.32f * hoverT + 0.18f * dragT;
    }

    void resetGeometry() {
        trackRect = Rect{};
        thumbRect = Rect{};
        trackStart = 0.f;
        trackSpan = 0.f;
    }

    // 计算纵向滚动条热区与当前滑块（右外沿锚定 host.right() - margin，加粗时向左展开零抖动）
    Rect computeVertical(const Rect& host, float insetTop, float insetBottom,
                         float scrollY, float contentH, float viewH, float minThumb = 24.f) {
        if (viewH <= 16.f || contentH <= viewH + 1.f) {
            resetGeometry();
            return Rect{};
        }
        const float trackY = host.y + insetTop;
        const float trackH = std::max(0.f, host.h - insetTop - insetBottom);
        if (trackH <= 8.f) {
            resetGeometry();
            return Rect{};
        }
        const bool reserveBottomCorner = (insetBottom >= kCodeScrollHot - 0.5f);
        const float hotH = std::max(0.f, host.h - (reserveBottomCorner ? kCodeScrollHot : 0.f));
        trackRect = Rect{ host.right() - kCodeScrollHot, host.y, kCodeScrollHot, hotH };
        trackStart = trackY;
        trackSpan = trackH;
        const float ratio = std::clamp(viewH / contentH, 0.08f, 1.f);
        const float thumbH = std::min(trackH, std::max(minThumb, trackH * ratio));
        const float maxScroll = contentH - viewH;
        const float t = maxScroll > 0.f ? std::clamp(scrollY / maxScroll, 0.f, 1.f) : 0.f;
        const float thick = thickness();
        thumbRect = Rect{ host.right() - thick - kCodeScrollMargin,
                          trackY + t * (trackH - thumbH),
                          thick, thumbH };
        return thumbRect;
    }

    // 计算横向滚动条热区与当前滑块（底外沿锚定 host.bottom() - margin，加粗时向上展开零抖动）
    Rect computeHorizontal(const Rect& host, float insetLeft, float insetRight, bool reserveCorner,
                           float scrollX, float contentW, float viewW, float minThumb = 28.f) {
        if (viewW <= 24.f || contentW <= viewW + 1.f) {
            resetGeometry();
            return Rect{};
        }
        const float trackX = host.x + insetLeft;
        const float trackW = std::max(0.f, host.w - insetLeft - insetRight);
        if (trackW <= 12.f) {
            resetGeometry();
            return Rect{};
        }
        const float hotW = std::max(0.f, host.w - (reserveCorner ? kCodeScrollHot : 0.f));
        trackRect = Rect{ host.x, host.bottom() - kCodeScrollHot, hotW, kCodeScrollHot };
        trackStart = trackX;
        trackSpan = trackW;
        const float ratio = std::clamp(viewW / contentW, 0.1f, 1.f);
        const float thumbW = std::min(trackW, std::max(minThumb, trackW * ratio));
        const float maxScroll = contentW - viewW;
        const float t = maxScroll > 0.f ? std::clamp(scrollX / maxScroll, 0.f, 1.f) : 0.f;
        const float thick = thickness();
        thumbRect = Rect{ trackX + t * (trackW - thumbW),
                          host.bottom() - thick - kCodeScrollMargin,
                          thumbW, thick };
        return thumbRect;
    }

    // 绘制滑块并在动画未收敛时按当前节点局部脏区请求续帧
    void paint(Canvas& c, Color baseColor, bool vertical, bool animating) const {
        if (thumbRect.w <= 0.f || thumbRect.h <= 0.f) return;
        const float radius = (vertical ? thumbRect.w : thumbRect.h) * 0.5f;
        c.fillRoundRect(thumbRect, radius, baseColor.withAlpha(alpha()));
        if (animating) requestPaintFrame();
    }

    // 统一处理按下（pos 须与 host/trackRect 同属节点布局坐标系 e.layoutPos()）：命中滑块进入拖拽，命中轨道空白直接定位/跳转
    bool beginPress(Point pos, bool vertical, const Rect& host, float& scroll, float maxScroll,
                    bool pageJumpOnTrack = false, float pageStep = 0.f) {
        if (!active() || !trackRect.contains(pos) || maxScroll <= 0.f) return false;
        hovered = true;
        const float axis = vertical ? pos.y : pos.x;
        const float thumbStart = vertical ? thumbRect.y : thumbRect.x;
        const float thumbEnd = vertical ? thumbRect.bottom() : thumbRect.right();
        const float thumbLen = vertical ? thumbRect.h : thumbRect.w;
        if (axis >= thumbStart && axis <= thumbEnd) {
            dragging = true;
            dragAnchor = axis;
            dragStartScroll = scroll;
        } else if (pageJumpOnTrack && pageStep > 0.f) {
            const float dir = axis < thumbStart ? -1.f : 1.f;
            scroll = std::clamp(scroll + dir * pageStep, 0.f, maxScroll);
        } else {
            const float origin = (trackSpan > 0.f) ? trackStart : (vertical ? host.y : host.x);
            const float span = (trackSpan > 0.f) ? trackSpan : std::max(1.f, vertical ? host.h : host.w);
            const float avail = std::max(1.f, span - thumbLen);
            const float ratio = std::clamp((axis - origin - thumbLen * 0.5f) / avail, 0.f, 1.f);
            scroll = ratio * maxScroll;
        }
        return true;
    }

    // 统一处理拖拽：按轨道净行程 1:1 映射滚动位移
    bool updateDrag(Point pos, bool vertical, float trackLen, float& scroll, float maxScroll) const {
        if (!dragging || maxScroll <= 0.f) return false;
        const float thumbLen = vertical ? thumbRect.h : thumbRect.w;
        const float effectiveSpan = (trackSpan > 0.f) ? trackSpan : trackLen;
        const float avail = std::max(1.f, effectiveSpan - thumbLen);
        const float delta = (vertical ? pos.y : pos.x) - dragAnchor;
        scroll = std::clamp(dragStartScroll + delta * (maxScroll / avail), 0.f, maxScroll);
        return true;
    }
};

}  // namespace el::ui::detail
