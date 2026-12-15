// 跨组件、跨窗口内部拖放会话路由实现（仅 UI 线程访问，零平台头）。
#include "el/core/drag.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "runtime.h"

#include <algorithm>
#include <cmath>

namespace el {
namespace {

constexpr float kAutoScrollEdgeDip = 28.f;
constexpr float kAutoScrollMinSpeed = 120.f;
constexpr float kAutoScrollMaxSpeed = 480.f;
constexpr float kGhostOutset = 6.f;

struct DragSessionState {
    bool active = false;
    DragPayload payload;
    detail::View* sourceView = nullptr;
    detail::Node* sourceNode = nullptr;
    uint32_t sourceA11yId = 0;
    uint64_t sourceEpoch = 0;

    detail::View* hoverView = nullptr;
    detail::Node* hoverNode = nullptr;
    uint32_t hoverA11yId = 0;
    uint64_t hoverEpoch = 0;

    detail::View* ghostView = nullptr;
    Rect prevGhostRect{};

    Point lastSourceWinPos{};
    Point lastHoverWinPos{ -1e6f, -1e6f };
    bool hasHoverPos = false;
    bool lastShift = false;
    bool lastCtrl = false;
    bool lastAlt = false;
    double lastAutoScrollMs = 0.0;

    DropEffect effect = DropEffect::None;
};

DragSessionState& dragState() {
    static DragSessionState s;
    return s;
}

Rect outsetRect(const Rect& r, float pad) {
    return Rect{ r.x - pad, r.y - pad, r.w + pad * 2.f, r.h + pad * 2.f };
}

Rect unionDirtyRect(const Rect& a, const Rect& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    const float x0 = std::min(a.x, b.x);
    const float y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.right(), b.right());
    const float y1 = std::max(a.bottom(), b.bottom());
    return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
}

Rect computeGhostRect(const DragPayload& payload, Point cursorWinPos) {
    const float w = payload.ghostSize.w > 0.f ? payload.ghostSize.w : 196.f;
    const float h = payload.ghostSize.h > 0.f ? payload.ghostSize.h : 40.f;
    return Rect{ cursorWinPos.x + 14.f, cursorWinPos.y + 16.f, w, h };
}

void dirtyGhostCleanup(DragSessionState& s) {
    if (s.ghostView && !s.prevGhostRect.empty()) {
        s.ghostView->markPaintDirtyRect(outsetRect(s.prevGhostRect, kGhostOutset));
    }
    s.ghostView = nullptr;
    s.prevGhostRect = Rect{};
}

// 将窗口局部 DIP 坐标转为跨屏全局逻辑坐标（兼容无边框与标准边框窗口）
Point windowLocalToScreenDip(Window& w, Point localDip) {
    const Rect fb = w.frameBounds();
    const Size cs = w.size();
    const float borderX = std::max(0.f, (fb.w - cs.w) * 0.5f);
    const float topFrame = std::max(0.f, fb.h - cs.h - borderX);
    return Point{ fb.x + borderX + localDip.x, fb.y + topFrame + localDip.y };
}

Point screenDipToWindowLocal(Window& w, Point screenDip) {
    const Rect fb = w.frameBounds();
    const Size cs = w.size();
    const float borderX = std::max(0.f, (fb.w - cs.w) * 0.5f);
    const float topFrame = std::max(0.f, fb.h - cs.h - borderX);
    return Point{ screenDip.x - fb.x - borderX, screenDip.y - fb.y - topFrame };
}

void sendDragEventToNode(detail::View& view, detail::Node* target, EventType type,
                         Point winPos, bool shift, bool ctrl, bool alt,
                         const DragPayload* payload, DropEffect& inOutEffect) {
    if (!target) return;
    Event e{ type };
    e.windowPos = winPos;
    e.pos = detail::windowToNodeLocal(*target, winPos);
    e.bounds = target->abs;
    e.shift = shift;
    e.ctrl = ctrl;
    e.alt = alt;
    e.drag = payload;
    e.dropEffect = inOutEffect;
    view.dragBubble(target, e);
    inOutEffect = e.dropEffect;
}

void leaveCurrentHover(bool shift, bool ctrl, bool alt) {
    auto& s = dragState();
    if (!s.hoverView || !s.hoverNode) {
        s.hoverNode = nullptr;
        return;
    }
    detail::Node* live = s.hoverView->dragResolveNode(s.hoverNode, s.hoverA11yId, s.hoverEpoch);
    if (live) {
        DropEffect dummy = DropEffect::None;
        sendDragEventToNode(*s.hoverView, live, EventType::DragLeave,
                            Point{ -1e6f, -1e6f }, shift, ctrl, alt, &s.payload, dummy);
    }
    s.hoverNode = nullptr;
    s.hoverA11yId = 0;
}

void updateDragCursor(detail::View* view, DropEffect eff) {
    if (!view || !view->windowOrNull()) return;
    CursorShape shape = CursorShape::NotAllowed;
    if (eff == DropEffect::Copy || eff == DropEffect::Link) shape = CursorShape::Hand;
    else if (eff == DropEffect::Move) shape = CursorShape::Move;
    view->window().setCursor(shape);
}

void finishDrag(DropEffect finalEffect, bool shift, bool ctrl, bool alt) {
    auto& s = dragState();
    if (!s.active) return;
    dirtyGhostCleanup(s);

    detail::View* srcView = s.sourceView;
    detail::Node* srcNode =
        srcView ? srcView->dragResolveNode(s.sourceNode, s.sourceA11yId, s.sourceEpoch) : nullptr;
    DragPayload payloadCopy = std::move(s.payload);

    s.active = false;
    s.sourceView = nullptr;
    s.sourceNode = nullptr;
    s.hoverView = nullptr;
    s.hoverNode = nullptr;
    s.hasHoverPos = false;
    s.lastAutoScrollMs = 0.0;
    s.effect = DropEffect::None;

    if (srcView && srcView->windowOrNull()) {
        srcView->window().setCursor(CursorShape::Arrow);
    }
    if (srcView && srcNode) {
        DropEffect eff = finalEffect;
        sendDragEventToNode(*srcView, srcNode, EventType::DragEnd,
                            srcView->lastMouse(), shift, ctrl, alt, &payloadCopy, eff);
    }
}

float scrollViewportExtent(const detail::Node& n, bool horizontal) {
    const detail::ScrollExt* sc = n.scrollExt();
    if (horizontal) return std::max(0.f, n.abs.w - n.mod.pad.horizontal() - (sc ? sc->reservedGutterV : 0.f));
    return std::max(0.f, n.abs.h - n.mod.pad.vertical() - (sc ? sc->reservedGutterH : 0.f));
}

float currentScrollOffset(const detail::Node& n, bool horizontal) {
    const detail::ScrollExt* sc = n.scrollExt();
    if (!sc) return 0.f;
    if (horizontal) {
        if (sc->spec.bothAxes) return sc->spec.offsetX >= 0.f ? sc->spec.offsetX : sc->offsetX;
        return sc->spec.offset >= 0.f ? sc->spec.offset : sc->offset;
    }
    return sc->spec.offset >= 0.f ? sc->spec.offset : sc->offset;
}

float scrollMaxOffset(const detail::Node& n, bool horizontal) {
    const detail::ScrollExt* sc = n.scrollExt();
    if (!sc) return 0.f;
    const float extent = horizontal
                             ? (sc->spec.bothAxes ? sc->spec.contentExtentX : sc->spec.contentExtent)
                             : sc->spec.contentExtent;
    return std::max(0.f, extent - scrollViewportExtent(n, horizontal));
}

}  // namespace

namespace detail {

void dragOnMove(View& sourceView, Point windowPos, bool shift, bool ctrl, bool alt) {
    auto& s = dragState();
    if (!s.active) return;

    s.lastSourceWinPos = windowPos;
    s.lastShift = shift;
    s.lastCtrl = ctrl;
    s.lastAlt = alt;

    View* targetView = &sourceView;
    Point targetPos = windowPos;
    if (Window* srcWin = sourceView.windowOrNull()) {
        const Point screenDip = windowLocalToScreenDip(*srcWin, windowPos);
        if (Window* hitWin = sourceView.platform().windowFromScreenPoint(screenDip)) {
            if (View* hitView = View::findByWindow(hitWin)) {
                targetView = hitView;
                targetPos = (hitView == &sourceView) ? windowPos : screenDipToWindowLocal(*hitWin, screenDip);
            }
        }
    }

    if (s.hoverView != targetView) {
        leaveCurrentHover(shift, ctrl, alt);
        dirtyGhostCleanup(s);
        s.hoverView = targetView;
        s.lastAutoScrollMs = 0.0;
    }
    s.lastHoverWinPos = targetPos;
    s.hasHoverPos = true;

    Node* hit = targetView->dragHitAt(targetPos);
    Node* prevHover = s.hoverView->dragResolveNode(s.hoverNode, s.hoverA11yId, s.hoverEpoch);
    if (hit != prevHover) {
        leaveCurrentHover(shift, ctrl, alt);
        s.hoverNode = hit;
        s.hoverA11yId = hit ? hit->a11yId : 0;
        s.hoverEpoch = targetView->destroyEpoch();
        if (hit) {
            DropEffect enterEff = DropEffect::None;
            sendDragEventToNode(*targetView, hit, EventType::DragEnter,
                                targetPos, shift, ctrl, alt, &s.payload, enterEff);
            s.effect = enterEff;
        } else {
            s.effect = DropEffect::None;
        }
    }

    Node* curHover = s.hoverView->dragResolveNode(s.hoverNode, s.hoverA11yId, s.hoverEpoch);
    if (curHover) {
        DropEffect overEff = DropEffect::None;
        sendDragEventToNode(*targetView, curHover, EventType::DragOver,
                            targetPos, shift, ctrl, alt, &s.payload, overEff);
        s.effect = overEff;
    } else {
        s.effect = DropEffect::None;
    }
    updateDragCursor(&sourceView, s.effect);

    // 幽灵浮层局部标脏：prevGhostRect_ ∪ nextGhostRect 消除残影
    const Rect nextGhost = computeGhostRect(s.payload, targetPos);
    const Rect dirty = (s.ghostView == targetView)
                           ? unionDirtyRect(outsetRect(s.prevGhostRect, kGhostOutset), outsetRect(nextGhost, kGhostOutset))
                           : outsetRect(nextGhost, kGhostOutset);
    s.ghostView = targetView;
    s.prevGhostRect = nextGhost;
    targetView->markPaintDirtyRect(dirty);
}

void dragOnDrop(View& sourceView, Point windowPos, bool shift, bool ctrl, bool alt) {
    auto& s = dragState();
    if (!s.active) return;
    dragOnMove(sourceView, windowPos, shift, ctrl, alt);

    DropEffect resultEff = DropEffect::None;
    if (s.hoverView && s.hoverNode && s.effect != DropEffect::None) {
        Node* live = s.hoverView->dragResolveNode(s.hoverNode, s.hoverA11yId, s.hoverEpoch);
        if (live) {
            Point targetPos = windowPos;
            if (s.hoverView != &sourceView && sourceView.windowOrNull() && s.hoverView->windowOrNull()) {
                const Point screenDip = windowLocalToScreenDip(*sourceView.windowOrNull(), windowPos);
                targetPos = screenDipToWindowLocal(*s.hoverView->windowOrNull(), screenDip);
            }
            DropEffect dropEff = s.effect;
            sendDragEventToNode(*s.hoverView, live, EventType::Drop,
                                targetPos, shift, ctrl, alt, &s.payload, dropEff);
            resultEff = dropEff != DropEffect::None ? dropEff : s.effect;
        }
    }
    leaveCurrentHover(shift, ctrl, alt);
    finishDrag(resultEff, shift, ctrl, alt);
}

void dragOnModifiersChanged(bool shift, bool ctrl, bool alt) {
    auto& s = dragState();
    if (!s.active || !s.sourceView) return;
    if (s.lastShift == shift && s.lastCtrl == ctrl && s.lastAlt == alt) return;
    dragOnMove(*s.sourceView, s.lastSourceWinPos, shift, ctrl, alt);
}

void dragOnViewDestroyed(View& v) {
    auto& s = dragState();
    if (!s.active) return;
    if (s.ghostView == &v) {
        s.ghostView = nullptr;
        s.prevGhostRect = Rect{};
    }
    if (s.sourceView == &v || s.hoverView == &v) {
        if (s.hoverView == &v) {
            s.hoverView = nullptr;
            s.hoverNode = nullptr;
        }
        if (s.sourceView == &v) {
            s.sourceView = nullptr;
            s.sourceNode = nullptr;
        }
        finishDrag(DropEffect::None, false, false, false);
    }
}

void dragOnNodeDestroyed(Node* n) {
    auto& s = dragState();
    if (!s.active || !n) return;
    if (s.hoverNode == n) s.hoverNode = nullptr;
    if (s.sourceNode == n) s.sourceNode = nullptr;
}

void paintDragGhost(View& v, Canvas& c) {
    const auto& s = dragState();
    if (!s.active || s.ghostView != &v || !s.hasHoverPos) return;
    const Rect r = computeGhostRect(s.payload, s.lastHoverWinPos);
    if (r.empty()) return;

    c.pushOpacity(0.90f, outsetRect(r, kGhostOutset));
    if (s.payload.ghostPaint) {
        c.pushTransform(Mat3x2::translate(r.x, r.y));
        s.payload.ghostPaint(c, Size{ r.w, r.h });
        c.popTransform();
        c.popOpacity();
        return;
    }

    const Color bg = Tok::color(Tk::kColorBgCard);
    const Color border = s.effect == DropEffect::None ? Tok::color(Tk::kColorBorderBase) : Tok::color(Tk::kColorPrimary);
    const Color textCol = Tok::color(Tk::kColorTextPrimary);
    c.fillRoundRect(r, 6.f, bg);
    c.strokeRoundRect(r, 6.f, border, 1.f);

    const float badgeSize = 18.f;
    const Rect badge{ r.x + 10.f, r.y + (r.h - badgeSize) * 0.5f, badgeSize, badgeSize };
    Color badgeBg = Tok::color(Tk::kColorTextSecondary);
    const wchar_t* glyph = L"✕";
    if (s.effect == DropEffect::Copy) {
        badgeBg = Tok::color(Tk::kColorSuccess);
        glyph = L"+";
    } else if (s.effect == DropEffect::Move) {
        badgeBg = Tok::color(Tk::kColorPrimary);
        glyph = L"→";
    } else if (s.effect == DropEffect::Link) {
        badgeBg = Tok::color(Tk::kColorInfo);
        glyph = L"↗";
    }
    c.fillRoundRect(badge, 4.f, badgeBg.withAlpha(0.18f));
    FontSpec font = Tok::font(Tk::kFontBase);
    font.size = 12.f;
    paintText(c, glyph, font, badge, badgeBg, Align::Center, false, true);

    const std::wstring& label = !s.payload.summary.empty() ? s.payload.summary : std::wstring(L"Dragging");
    const Rect textRect{ badge.right() + 8.f, r.y, std::max(0.f, r.w - (badgeSize + 26.f)), r.h };
    paintText(c, label, font, textRect, textCol, Align::Start, false, true);
    c.popOpacity();
}

bool advanceDragAutoScroll(View& v, double nowMs) {
    auto& s = dragState();
    if (!s.active || !s.hasHoverPos) {
        s.lastAutoScrollMs = 0.0;
        return false;
    }
    if (s.hoverView != &v) return false;

    const float dtSec = s.lastAutoScrollMs > 0.0
                            ? static_cast<float>(std::clamp((nowMs - s.lastAutoScrollMs) / 1000.0, 0.004, 0.05))
                            : 0.016f;

    auto calcDelta = [&](float dist, float maxOff, float curOff, int dir) -> float {
        if (dist < 0.f || dist > kAutoScrollEdgeDip) return 0.f;
        if (dir < 0 && curOff <= 0.f) return 0.f;
        if (dir > 0 && curOff >= maxOff) return 0.f;
        const float ratio = 1.f - std::clamp(dist / kAutoScrollEdgeDip, 0.f, 1.f);
        const float speed = kAutoScrollMinSpeed + ratio * (kAutoScrollMaxSpeed - kAutoScrollMinSpeed);
        return static_cast<float>(dir) * speed * dtSec;
    };

    Node* hit = v.dragHitAt(s.lastHoverWinPos);
    Node* scroller = nullptr;
    bool canY = false, canX = false;
    float nextY = 0.f, nextX = 0.f;

    // 跳过自身无滚动余量或受控且无 onScroll 回调的内层容器，继续向上寻找可滚祖先
    for (Node* p = hit; p != nullptr; p = p->parent) {
        if (p->layout != LayoutKind::Scroll) continue;
        const ScrollExt* sc = p->scrollExt();
        if (!sc) continue;
        const Point local = windowToNodeLocal(*p, s.lastHoverWinPos);
        const Rect inner{ p->mod.pad.l, p->mod.pad.t,
                          std::max(0.f, p->abs.w - p->mod.pad.horizontal()),
                          std::max(0.f, p->abs.h - p->mod.pad.vertical()) };
        if (inner.empty() || !inner.contains(local)) continue;

        bool yOk = false, xOk = false;
        float yTarget = 0.f, xTarget = 0.f;
        if (sc->spec.bothAxes || sc->spec.axis == Orientation::Vertical) {
            const bool writable = (sc->spec.offset < 0.f) || static_cast<bool>(sc->spec.onScroll);
            const float curY = currentScrollOffset(*p, false);
            const float maxY = scrollMaxOffset(*p, false);
            if (writable && maxY > 0.f) {
                float dy = calcDelta(local.y - inner.y, maxY, curY, -1);
                if (dy == 0.f) dy = calcDelta(inner.bottom() - local.y, maxY, curY, +1);
                yTarget = std::clamp(curY + dy, 0.f, maxY);
                yOk = (dy != 0.f && std::abs(yTarget - curY) > 1e-4f);
            }
        }
        if (sc->spec.bothAxes || sc->spec.axis == Orientation::Horizontal) {
            const bool writable = sc->spec.bothAxes
                                      ? ((sc->spec.offsetX < 0.f) || static_cast<bool>(sc->spec.onScrollX))
                                      : ((sc->spec.offset < 0.f) || static_cast<bool>(sc->spec.onScroll));
            const float curX = currentScrollOffset(*p, true);
            const float maxX = scrollMaxOffset(*p, true);
            if (writable && maxX > 0.f) {
                float dx = calcDelta(local.x - inner.x, maxX, curX, -1);
                if (dx == 0.f) dx = calcDelta(inner.right() - local.x, maxX, curX, +1);
                xTarget = std::clamp(curX + dx, 0.f, maxX);
                xOk = (dx != 0.f && std::abs(xTarget - curX) > 1e-4f);
            }
        }
        if (yOk || xOk) {
            scroller = p;
            canY = yOk;
            nextY = yTarget;
            canX = xOk;
            nextX = xTarget;
            break;
        }
    }
    if (!scroller) {
        s.lastAutoScrollMs = 0.0;
        return false;
    }

    s.lastAutoScrollMs = nowMs;
    if (canY) v.applyScrollOffset(*scroller, nextY);
    if (canX) {
        const ScrollExt* sc = scroller->scrollExt();
        if (sc && sc->spec.bothAxes) v.applyScrollOffsetX(*scroller, nextX);
        else v.applyScrollOffset(*scroller, nextX);
    }
    if (s.sourceView) {
        dragOnMove(*s.sourceView, s.lastSourceWinPos, s.lastShift, s.lastCtrl, s.lastAlt);
    }
    return true;
}

}  // namespace detail

bool beginDrag(DragPayload payload, NodeRef sourceNode) {
    detail::View* view = detail::currentViewOrNull();
    auto& s = dragState();
    if (!view || s.active) return false;

    detail::Node* src = sourceNode.valid()
                            ? view->findNodeByElement(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(sourceNode.p)))
                            : nullptr;
    view->releasePointerCaptureForDrag();

    s.active = true;
    s.payload = std::move(payload);
    s.sourceView = view;
    s.sourceNode = src;
    s.sourceA11yId = src ? src->a11yId : 0;
    s.sourceEpoch = view->destroyEpoch();
    s.hoverView = view;
    s.hoverNode = nullptr;
    s.hoverA11yId = 0;
    s.hoverEpoch = 0;
    s.ghostView = nullptr;
    s.prevGhostRect = Rect{};
    s.lastAutoScrollMs = 0.0;
    s.effect = DropEffect::None;

    detail::dragOnMove(*view, view->lastMouse(), view->shiftDown(), view->ctrlDown(), view->altDown());
    return true;
}

bool isDragging() {
    return dragState().active;
}

const DragPayload* activeDragPayload() {
    const auto& s = dragState();
    return s.active ? &s.payload : nullptr;
}

void cancelDrag() {
    if (!dragState().active) return;
    leaveCurrentHover(false, false, false);
    finishDrag(DropEffect::None, false, false, false);
}

}  // namespace el
