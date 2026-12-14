// canvas_tools：通用 TransformBox / DropIndicator / MarqueeBox 交互原语实现。
#include "el/widgets/canvas_tools.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {

namespace {

enum class HandleKind : uint8_t { None = 0, NW, N, NE, E, SE, S, SW, W };

struct TransformState {
    TransformBoxProps props;
    NodeRef selfRef{};
    bool resizing = false;
    HandleKind activeHandle = HandleKind::None;
    Point dragStartWin{};
    Point startScale{ 1.f, 1.f };
    Rect startBounds{};
};

struct TransformVisual final : VisualBase {
    std::shared_ptr<TransformState> st;
};

CursorShape cursorForHandle(HandleKind h) {
    switch (h) {
    case HandleKind::NW:
    case HandleKind::SE: return CursorShape::SizeNWSE;
    case HandleKind::NE:
    case HandleKind::SW: return CursorShape::SizeNESW;
    case HandleKind::E:
    case HandleKind::W:  return CursorShape::SizeWE;
    case HandleKind::N:
    case HandleKind::S:  return CursorShape::SizeNS;
    default:             return CursorShape::Arrow;
    }
}

Rect handleRect(const Rect& box, HandleKind h, float size = 8.f) {
    const float hs = size * 0.5f;
    const float cx = box.x + box.w * 0.5f;
    const float cy = box.y + box.h * 0.5f;
    switch (h) {
    case HandleKind::NW: return { box.x - hs, box.y - hs, size, size };
    case HandleKind::N:  return { cx - hs, box.y - hs, size, size };
    case HandleKind::NE: return { box.right() - hs, box.y - hs, size, size };
    case HandleKind::E:  return { box.right() - hs, cy - hs, size, size };
    case HandleKind::SE: return { box.right() - hs, box.bottom() - hs, size, size };
    case HandleKind::S:  return { cx - hs, box.bottom() - hs, size, size };
    case HandleKind::SW: return { box.x - hs, box.bottom() - hs, size, size };
    case HandleKind::W:  return { box.x - hs, cy - hs, size, size };
    default:             return {};
    }
}

HandleKind hitTestHandles(const Rect& localBounds, Point pt, TransformHandleMode mode) {
    if (mode == TransformHandleMode::None) return HandleKind::None;
    constexpr HandleKind kFour[] = { HandleKind::NW, HandleKind::NE, HandleKind::SE, HandleKind::SW };
    constexpr HandleKind kEight[] = {
        HandleKind::NW, HandleKind::N, HandleKind::NE, HandleKind::E,
        HandleKind::SE, HandleKind::S, HandleKind::SW, HandleKind::W,
    };
    const auto testList = [&](const HandleKind* list, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            Rect hr = handleRect(localBounds, list[i], 10.f);
            if (hr.contains(pt)) return list[i];
        }
        return HandleKind::None;
    };
    return mode == TransformHandleMode::FourWay ? testList(kFour, 4) : testList(kEight, 8);
}

Rect computeResizedRect(const Rect& start, HandleKind h, Point delta, Size minSize,
                        bool keepAspect, float snapStep) {
    const auto snap = [&](float v) {
        return snapStep > 0.f ? std::round(v / snapStep) * snapStep : v;
    };
    const float minW = std::max(8.f, minSize.w);
    const float minH = std::max(8.f, minSize.h);
    const float aspect = (start.h > 1e-4f) ? (start.w / start.h) : 1.f;

    float left = start.x;
    float top = start.y;
    float right = start.right();
    float bottom = start.bottom();

    if (h == HandleKind::W || h == HandleKind::NW || h == HandleKind::SW) {
        left = std::min(right - minW, snap(start.x + delta.x));
    }
    if (h == HandleKind::E || h == HandleKind::NE || h == HandleKind::SE) {
        right = std::max(left + minW, snap(start.right() + delta.x));
    }
    if (h == HandleKind::N || h == HandleKind::NW || h == HandleKind::NE) {
        top = std::min(bottom - minH, snap(start.y + delta.y));
    }
    if (h == HandleKind::S || h == HandleKind::SW || h == HandleKind::SE) {
        bottom = std::max(top + minH, snap(start.bottom() + delta.y));
    }

    float w = right - left;
    float height = bottom - top;
    if (keepAspect) {
        if (h == HandleKind::N || h == HandleKind::S) {
            height = std::max(minH, minW / aspect);
            if (height < bottom - top) height = bottom - top;
            w = std::max(minW, height * aspect);
            height = w / aspect;
            const float cx = start.x + start.w * 0.5f;
            left = cx - w * 0.5f;
            right = cx + w * 0.5f;
            if (h == HandleKind::N) top = bottom - height;
            else bottom = top + height;
        } else if (h == HandleKind::E || h == HandleKind::W) {
            w = std::max(minW, minH * aspect);
            if (w < right - left) w = right - left;
            height = std::max(minH, w / aspect);
            w = height * aspect;
            const float cy = start.y + start.h * 0.5f;
            top = cy - height * 0.5f;
            bottom = cy + height * 0.5f;
            if (h == HandleKind::W) left = right - w;
            else right = left + w;
        } else {
            if (w / std::max(1.f, height) > aspect) height = w / aspect;
            else w = height * aspect;
            if (w < minW) {
                w = minW;
                height = w / aspect;
            }
            if (height < minH) {
                height = minH;
                w = height * aspect;
            }
            if (h == HandleKind::NW || h == HandleKind::SW) left = right - w;
            if (h == HandleKind::NW || h == HandleKind::NE) top = bottom - height;
        }
    }

    return { left, top, w, height };
}

void drawTransformBox(const void* raw, Canvas& c) {
    const auto& vis = *static_cast<const TransformVisual*>(raw);
    const Rect r = vis.bounds;
    const auto& st = vis.st;
    const Color primary = Tok::color(Tk::kColorPrimary);
    if (st->props.selected) {
        c.strokeRoundRect(r, 2.f, primary, 1.5f);
    } else if (st->props.hovered) {
        c.strokeRoundRectDashed(r, Corners{ 2.f }, primary.withAlpha(0.65f), 1.2f, 4.f, 3.f);
    }

    if (!st->props.badgeText.empty() && (st->props.selected || st->props.hovered)) {
        FontSpec font = Tok::font(Tk::kFontBase);
        font.size = 11.5f;
        Size ts = measureText(st->props.badgeText, font, 240.f, false);
        const Rect badge{ r.x, r.y - 22.f, ts.w + 12.f, 18.f };
        c.fillRoundRect(badge, 4.f, primary);
        paintText(c, st->props.badgeText, font, badge, Tok::color(Tk::kColorTextOnPrimary),
                  Align::Center, false, true);
    }

    if (st->props.selected && st->props.handles != TransformHandleMode::None) {
        constexpr HandleKind kFour[] = { HandleKind::NW, HandleKind::NE, HandleKind::SE, HandleKind::SW };
        constexpr HandleKind kEight[] = {
            HandleKind::NW, HandleKind::N, HandleKind::NE, HandleKind::E,
            HandleKind::SE, HandleKind::S, HandleKind::SW, HandleKind::W,
        };
        const HandleKind* list = (st->props.handles == TransformHandleMode::FourWay) ? kFour : kEight;
        const size_t count = (st->props.handles == TransformHandleMode::FourWay) ? 4 : 8;
        const Color fill = Tok::color(Tk::kColorBgCard);
        for (size_t i = 0; i < count; ++i) {
            const Rect hr = handleRect(r, list[i], 8.f);
            c.fillRoundRect(hr, 2.f, fill);
            c.strokeRoundRect(hr, 2.f, primary, 1.5f);
        }
    }
}

}  // namespace

void TransformBox(const TransformBoxProps& props, Modifier m) {
    auto vis = UseMemo<std::shared_ptr<TransformVisual>>(0, [] {
        auto v = std::make_shared<TransformVisual>();
        v->st = std::make_shared<TransformState>();
        return v;
    });
    const auto st = vis->st;
    st->props = props;

    Modifier boxMod = m;
    boxMod.size(props.bounds.w, props.bounds.h);
    boxMod.margin(Edges{ props.bounds.x, props.bounds.y, 0.f, 0.f });

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.visual = vis;
    spec.hitTestable = true;
    spec.hitSlop = 6.f;
    spec.draw = drawTransformBox;
    spec.onEvent = [st](Event& e) -> bool {
        if (!st->props.selected) {
            if (st->props.onBodyEvent) {
                st->props.onBodyEvent(e);
                return e.handled;
            }
            return false;
        }
        const Rect localRect{ 0.f, 0.f, e.bounds.w, e.bounds.h };
        if (e.type == EventType::PointerDown && e.button == 0) {
            const HandleKind hit = hitTestHandles(localRect, e.pos, st->props.handles);
            if (hit != HandleKind::None) {
                st->resizing = true;
                st->activeHandle = hit;
                st->dragStartWin = e.windowPos;
                st->startBounds = st->props.bounds;
                Rect wr{};
                nodeWindowRect(st->selfRef, &wr);
                st->startScale = {
                    (wr.w > 0.f && e.bounds.w > 1.f) ? std::max(0.05f, wr.w / e.bounds.w) : 1.f,
                    (wr.h > 0.f && e.bounds.h > 1.f) ? std::max(0.05f, wr.h / e.bounds.h) : 1.f,
                };
                window().setCursor(cursorForHandle(hit));
                if (st->props.onResizeBegin) st->props.onResizeBegin();
                e.stop();
                return true;
            }
        } else if (e.type == EventType::PointerMove) {
            if (st->resizing) {
                const Point delta{
                    (e.windowPos.x - st->dragStartWin.x) / st->startScale.x,
                    (e.windowPos.y - st->dragStartWin.y) / st->startScale.y,
                };
                const Rect next = computeResizedRect(st->startBounds, st->activeHandle, delta,
                                                     st->props.minSize, st->props.keepAspectRatio,
                                                     st->props.snapStep);
                if (st->props.onResize) st->props.onResize(next);
                window().setCursor(cursorForHandle(st->activeHandle));
                e.stop();
                return true;
            }
            const HandleKind hit = hitTestHandles(localRect, e.pos, st->props.handles);
            if (hit != HandleKind::None) {
                window().setCursor(cursorForHandle(hit));
                e.stop();
                return true;
            }
        } else if (e.type == EventType::PointerUp && st->resizing && (e.button == 0 || e.button == -1)) {
            const bool canceled = (e.button == -1 || e.windowPos.x <= -1e5f || e.windowPos.y <= -1e5f);
            Rect next = st->startBounds;
            if (!canceled) {
                const Point delta{
                    (e.windowPos.x - st->dragStartWin.x) / st->startScale.x,
                    (e.windowPos.y - st->dragStartWin.y) / st->startScale.y,
                };
                next = computeResizedRect(st->startBounds, st->activeHandle, delta,
                                          st->props.minSize, st->props.keepAspectRatio,
                                          st->props.snapStep);
            }
            st->resizing = false;
            st->activeHandle = HandleKind::None;
            window().setCursor(CursorShape::Arrow);
            if (canceled) {
                if (st->props.onResize) st->props.onResize(st->startBounds);
            } else if (st->props.onResizeEnd) {
                st->props.onResizeEnd(next);
            }
            e.stop();
            return true;
        }
        if (st->props.onBodyEvent) {
            st->props.onBodyEvent(e);
            return e.handled;
        }
        return false;
    };

    st->selfRef = Emit(spec, boxMod, [&] {
        if (props.selected && props.toolbarSlot) {
            Box(Mod().margin(Edges{ 0.f, -32.f, 0.f, 0.f }).alignItems(Align::End), props.toolbarSlot);
        }
    });
}

DropPlacement computeDropPlacement(const Rect& itemBounds, Point localPt, Orientation axis,
                                   bool allowInside, float edgeRatio) {
    const float extent = (axis == Orientation::Horizontal) ? itemBounds.w : itemBounds.h;
    const float coord = (axis == Orientation::Horizontal) ? (localPt.x - itemBounds.x)
                                                          : (localPt.y - itemBounds.y);
    if (extent <= 1e-4f) return DropPlacement::Before;
    const float ratio = std::clamp(coord / extent, 0.f, 1.f);
    if (!allowInside) {
        return ratio < 0.5f ? DropPlacement::Before : DropPlacement::After;
    }
    const float edge = std::clamp(edgeRatio, 0.05f, 0.45f);
    if (ratio < edge) return DropPlacement::Before;
    if (ratio > 1.f - edge) return DropPlacement::After;
    return DropPlacement::Inside;
}

void DropIndicatorOverlay(const DropIndicatorProps& props, Modifier m) {
    if (!props.active || props.targetRect.empty()) return;
    const Rect r = props.targetRect;
    const Color col = props.accentColor.a() > 0 ? props.accentColor : Tok::color(Tk::kColorPrimary);
    const auto placement = props.placement;
    const auto axis = props.axis;
    Modifier drawMod = m;
    drawMod.translate(r.x, r.y);

    PaintBox(PaintBoxProps{
        .measure = [r](const Constraints&) { return Size{ r.w, r.h }; },
        .paint = [col, placement, axis](Canvas& c, const Rect& drawRect) {
            if (placement == DropPlacement::Inside) {
                c.fillRoundRect(drawRect, 4.f, col.withAlpha(0.10f));
                c.strokeRoundRectDashed(drawRect, Corners{ 4.f }, col, 2.f, 5.f, 3.f);
                return;
            }
            const bool before = (placement == DropPlacement::Before);
            if (axis == Orientation::Vertical) {
                const float y = before ? drawRect.y : drawRect.bottom();
                c.drawLine({ drawRect.x + 4.f, y }, { drawRect.right() - 4.f, y }, col, 2.f);
                c.fillEllipse({ drawRect.x, y - 3.f, 6.f, 6.f }, col);
                c.fillEllipse({ drawRect.right() - 6.f, y - 3.f, 6.f, 6.f }, col);
            } else {
                const float x = before ? drawRect.x : drawRect.right();
                c.drawLine({ x, drawRect.y + 4.f }, { x, drawRect.bottom() - 4.f }, col, 2.f);
                c.fillEllipse({ x - 3.f, drawRect.y, 6.f, 6.f }, col);
                c.fillEllipse({ x - 3.f, drawRect.bottom() - 6.f, 6.f, 6.f }, col);
            }
        },
    }, drawMod);
}

namespace {

struct MarqueeState {
    MarqueeBoxProps props;
    bool selecting = false;
    Point anchorLocal{};
    Point currentLocal{};

    Rect activeRect() const {
        const float x0 = std::min(anchorLocal.x, currentLocal.x);
        const float y0 = std::min(anchorLocal.y, currentLocal.y);
        const float x1 = std::max(anchorLocal.x, currentLocal.x);
        const float y1 = std::max(anchorLocal.y, currentLocal.y);
        return { x0, y0, x1 - x0, y1 - y0 };
    }
};

struct MarqueeVisual final : VisualBase {
    std::shared_ptr<MarqueeState> st;
};

void drawMarqueeBoxOver(const void* raw, Canvas& c) {
    const auto& vis = *static_cast<const MarqueeVisual*>(raw);
    const Rect r = vis.bounds;
    const auto& st = vis.st;
    if (!st->selecting) return;
    const Rect mr = st->activeRect();
    if (mr.w < 2.f && mr.h < 2.f) return;
    const Rect winRect{ r.x + mr.x, r.y + mr.y, mr.w, mr.h };
    const Color stroke = st->props.strokeColor.a() > 0 ? st->props.strokeColor : Tok::color(Tk::kColorPrimary);
    const Color fill = st->props.fillColor.a() > 0 ? st->props.fillColor : stroke.withAlpha(0.12f);
    c.fillRect(winRect, fill);
    c.strokeRoundRect(winRect, 1.f, stroke, 1.f);
}

}  // namespace

NodeRef MarqueeBox(const MarqueeBoxProps& props, Modifier m) {
    auto vis = UseMemo<std::shared_ptr<MarqueeVisual>>(0, [] {
        auto v = std::make_shared<MarqueeVisual>();
        v->st = std::make_shared<MarqueeState>();
        return v;
    });
    const auto st = vis->st;
    st->props = props;

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.visual = vis;
    spec.hitTestable = true;
    spec.drawOver = drawMarqueeBoxOver;
    spec.onEvent = [st](Event& e) -> bool {
        if (!st->props.enabled) return false;
        if (e.type == EventType::PointerDown && e.button == 0) {
            st->selecting = true;
            st->anchorLocal = e.pos;
            st->currentLocal = e.pos;
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove && st->selecting) {
            st->currentLocal = e.pos;
            if (st->props.onSelectRect) st->props.onSelectRect(st->activeRect(), e.shift, e.ctrl);
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp && st->selecting && (e.button == 0 || e.button == -1)) {
            const bool canceled = (e.button == -1 || e.windowPos.x <= -1e5f || e.windowPos.y <= -1e5f);
            if (!canceled) st->currentLocal = e.pos;
            const Rect r = st->activeRect();
            st->selecting = false;
            if (!canceled && st->props.onSelectionEnd) st->props.onSelectionEnd(r, e.shift, e.ctrl);
            requestRedraw();
            e.stop();
            return true;
        }
        return false;
    };

    return Emit(spec, m, props.content);
}

}  // namespace el::ui
