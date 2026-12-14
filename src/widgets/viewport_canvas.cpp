// ViewportCanvas：双层无限二维交互视口实现（零平台依赖、零布局震荡、支持 compose=0 平移缩放）。
#include "el/widgets/viewport_canvas.h"

#include "el/core/theme.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>

namespace el::ui {

struct ViewportController::State {
    Point pan{ 0.f, 0.f };
    float zoom = 1.f;
    Size viewportSize{ 0.f, 0.f };
    float minZoom = 0.1f;
    float maxZoom = 4.0f;
    bool controlled = false;
    NodeRef worldRef{};
    std::function<void(Point, float)> onViewportChange;
    std::function<void(Size)> onViewportLayout;

    void apply(Point nextPan, float nextZoom) {
        const float clampedZoom = std::clamp(nextZoom, minZoom, maxZoom);
        if (std::fabs(nextPan.x - pan.x) < 1e-4f && std::fabs(nextPan.y - pan.y) < 1e-4f &&
            std::fabs(clampedZoom - zoom) < 1e-5f) {
            return;
        }
        if (controlled) {
            if (onViewportChange) onViewportChange(nextPan, clampedZoom);
            return;
        }
        pan = nextPan;
        zoom = clampedZoom;
        if (worldRef.valid()) {
            // 原地更新内层 WorldBox 仿射矩阵，确保平移/缩放过程 compose = 0
            setNodeTransform(worldRef, pan, zoom, zoom, 0.f, 0.f, 0.f);
        }
        if (onViewportChange) onViewportChange(pan, zoom);
    }
};

ViewportController::ViewportController() : state_(std::make_shared<State>()) {}

Point ViewportController::pan() const { return state_->pan; }
float ViewportController::zoom() const { return state_->zoom; }
Size ViewportController::viewportSize() const { return state_->viewportSize; }

Rect ViewportController::visibleWorldRect() const {
    const float z = std::max(1e-4f, state_->zoom);
    return {
        -state_->pan.x / z,
        -state_->pan.y / z,
        state_->viewportSize.w / z,
        state_->viewportSize.h / z,
    };
}

void ViewportController::panTo(Point worldCenter) {
    const float cx = state_->viewportSize.w * 0.5f;
    const float cy = state_->viewportSize.h * 0.5f;
    state_->apply({ cx - worldCenter.x * state_->zoom, cy - worldCenter.y * state_->zoom }, state_->zoom);
}

void ViewportController::zoomTo(float zoom, std::optional<Point> anchorViewportDip) {
    const float targetZoom = std::clamp(zoom, state_->minZoom, state_->maxZoom);
    const Point anchor = anchorViewportDip.value_or(
        Point{ state_->viewportSize.w * 0.5f, state_->viewportSize.h * 0.5f });
    const float oldZ = std::max(1e-4f, state_->zoom);
    const Point worldAnchor{ (anchor.x - state_->pan.x) / oldZ, (anchor.y - state_->pan.y) / oldZ };
    const Point nextPan{ anchor.x - worldAnchor.x * targetZoom, anchor.y - worldAnchor.y * targetZoom };
    state_->apply(nextPan, targetZoom);
}

void ViewportController::fitRect(const Rect& worldBounds, float padding) {
    const float vw = std::max(1.f, state_->viewportSize.w);
    const float vh = std::max(1.f, state_->viewportSize.h);
    if (worldBounds.w <= 0.f || worldBounds.h <= 0.f) {
        resetView();
        return;
    }
    const float availW = std::max(16.f, vw - padding * 2.f);
    const float availH = std::max(16.f, vh - padding * 2.f);
    const float fitZ = std::clamp(std::min(availW / worldBounds.w, availH / worldBounds.h),
                                  state_->minZoom, state_->maxZoom);
    const float cx = worldBounds.x + worldBounds.w * 0.5f;
    const float cy = worldBounds.y + worldBounds.h * 0.5f;
    state_->apply({ vw * 0.5f - cx * fitZ, vh * 0.5f - cy * fitZ }, fitZ);
}

void ViewportController::resetView() { state_->apply({ 0.f, 0.f }, 1.f); }

Point ViewportController::screenToWorld(Point viewportPt) const {
    const float z = std::max(1e-4f, state_->zoom);
    return { (viewportPt.x - state_->pan.x) / z, (viewportPt.y - state_->pan.y) / z };
}

Point ViewportController::worldToScreen(Point worldPt) const {
    return { worldPt.x * state_->zoom + state_->pan.x, worldPt.y * state_->zoom + state_->pan.y };
}

namespace {

struct ViewportVisual final : VisualBase {
    std::shared_ptr<ViewportController> ctrl;
    ViewportCanvasProps props;
    bool panning = false;
    bool spaceDown = false;
    Point dragStartScreen{};
    Point dragStartPan{};
    int panButton = -1;
};

float chooseAdaptiveStep(float baseStep, float zoom) {
    float step = std::max(4.f, baseStep);
    float px = step * zoom;
    for (int i = 0; i < 8 && px < 14.f; ++i) {
        step *= 2.f;
        px = step * zoom;
    }
    for (int i = 0; i < 8 && px > 48.f; ++i) {
        step *= 0.5f;
        px = step * zoom;
    }
    return step;
}

void paintViewportGrid(Canvas& c, const Rect& r, const ViewportVisual& v) {
    const Color bg = v.props.bgColor.a() > 0 ? v.props.bgColor : Tok::color(Tk::kColorBgPage);
    c.fillRect(r, bg);

    if (v.props.gridStyle == ViewportGridStyle::None) return;
    const auto st = v.ctrl->state();
    const float zoom = std::max(1e-4f, st->zoom);
    const Point pan = st->pan;
    const Color baseGrid = v.props.gridColor.a() > 0 ? v.props.gridColor : Tok::color(Tk::kColorBorderLight);

    const float step = v.props.gridStyle == ViewportGridStyle::Adaptive
                           ? chooseAdaptiveStep(v.props.gridStep, zoom)
                           : std::max(4.f, v.props.gridStep);
    const float stepPx = step * zoom;
    if (stepPx < 4.f) return;

    const float wx0 = -pan.x / zoom;
    const float wy0 = -pan.y / zoom;
    const float wx1 = wx0 + r.w / zoom;
    const float wy1 = wy0 + r.h / zoom;
    const float startX = std::floor(wx0 / step) * step;
    const float startY = std::floor(wy0 / step) * step;

    const int countX = std::min(512, static_cast<int>(std::ceil((wx1 - startX) / step)) + 1);
    const int countY = std::min(512, static_cast<int>(std::ceil((wy1 - startY) / step)) + 1);

    if (v.props.gridStyle == ViewportGridStyle::Dots) {
        const Color dotCol = baseGrid.withAlpha(0.75f);
        const float dotSize = std::clamp(1.2f + zoom * 0.5f, 1.2f, 2.6f);
        const float half = dotSize * 0.5f;
        for (int ix = 0; ix < countX; ++ix) {
            const float sx = r.x + (startX + static_cast<float>(ix) * step) * zoom + pan.x;
            if (sx < r.x - 2.f || sx > r.right() + 2.f) continue;
            for (int iy = 0; iy < countY; ++iy) {
                const float sy = r.y + (startY + static_cast<float>(iy) * step) * zoom + pan.y;
                if (sy < r.y - 2.f || sy > r.bottom() + 2.f) continue;
                c.fillRect({ sx - half, sy - half, dotSize, dotSize }, dotCol);
            }
        }
        return;
    }

    const Color minorCol = baseGrid.withAlpha(0.35f);
    const Color majorCol = baseGrid.withAlpha(0.65f);
    const bool adaptive = (v.props.gridStyle == ViewportGridStyle::Adaptive);

    for (int ix = 0; ix < countX; ++ix) {
        const float wx = startX + static_cast<float>(ix) * step;
        const float sx = r.x + wx * zoom + pan.x;
        if (sx < r.x - 1.f || sx > r.right() + 1.f) continue;
        const long long gridIdx = static_cast<long long>(std::llround(wx / step));
        const bool isMajor = adaptive && ((gridIdx % 4) == 0);
        c.drawLine({ sx, r.y }, { sx, r.bottom() }, isMajor ? majorCol : minorCol, 1.f);
    }
    for (int iy = 0; iy < countY; ++iy) {
        const float wy = startY + static_cast<float>(iy) * step;
        const float sy = r.y + wy * zoom + pan.y;
        if (sy < r.y - 1.f || sy > r.bottom() + 1.f) continue;
        const long long gridIdx = static_cast<long long>(std::llround(wy / step));
        const bool isMajor = adaptive && ((gridIdx % 4) == 0);
        c.drawLine({ r.x, sy }, { r.right(), sy }, isMajor ? majorCol : minorCol, 1.f);
    }
}

Size measureViewport(const void*, const Constraints& c) {
    return { c.availableWidth(480.f), c.availableHeight(320.f) };
}

void drawViewportBg(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ViewportVisual*>(raw);
    const Rect r = v.bounds;
    if (r.empty()) return;
    c.pushClip(r);
    paintViewportGrid(c, r, v);
    if (v.props.onBackgroundPaint) {
        const auto st = v.ctrl->state();
        Mat3x2 m;
        m.m11 = st->zoom;
        m.m22 = st->zoom;
        m.dx = r.x + st->pan.x;
        m.dy = r.y + st->pan.y;
        c.pushTransform(m);
        v.props.onBackgroundPaint(c, r, *v.ctrl);
        c.popTransform();
    }
    c.popClip();
}

void drawViewportFg(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const ViewportVisual*>(raw);
    if (!v.props.onForegroundPaint || v.bounds.empty()) return;
    c.pushClip(v.bounds);
    v.props.onForegroundPaint(c, v.bounds, *v.ctrl);
    c.popClip();
}

void onViewportLayout(const VisualBase& raw, Size size) {
    const auto& v = static_cast<const ViewportVisual&>(raw);
    auto st = v.ctrl->state();
    const bool changed = std::fabs(st->viewportSize.w - size.w) > 0.5f ||
                         std::fabs(st->viewportSize.h - size.h) > 0.5f;
    st->viewportSize = size;
    if (changed && st->onViewportLayout) st->onViewportLayout(size);
}

}  // namespace

NodeRef ViewportCanvas(const ViewportCanvasProps& props, Modifier m) {
    auto visual = UseMemo<std::shared_ptr<ViewportVisual>>(0, [&] {
        auto v = std::make_shared<ViewportVisual>();
        v->ctrl = std::make_shared<ViewportController>();
        return v;
    });

    if (props.controller) {
        *visual->ctrl = *props.controller;
    }
    auto st = visual->ctrl->state();
    st->minZoom = std::max(0.02f, props.minZoom);
    st->maxZoom = std::max(st->minZoom, props.maxZoom);
    st->controlled = props.pan.has_value() || props.zoom.has_value();
    st->onViewportChange = props.onViewportChange;
    st->onViewportLayout = props.onViewportLayout;
    if (props.pan.has_value()) st->pan = *props.pan;
    if (props.zoom.has_value()) st->zoom = std::clamp(*props.zoom, st->minZoom, st->maxZoom);
    visual->props = props;

    Modifier outerMod = m;
    outerMod.clipContent(true);
    if (visual->spaceDown) {
        outerMod.cursor = visual->panning ? CursorShape::Grabbing : CursorShape::Grab;
        outerMod.set |= kModCursor;
    }

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Stack;
    spec.visual = visual;
    spec.measure = measureViewport;
    spec.draw = drawViewportBg;
    spec.drawOver = drawViewportFg;
    spec.onLayout = onViewportLayout;
    spec.focusable = props.focusable;
    spec.customFocusRing = true;
    spec.hitTestable = true;
    spec.onEvent = [visual](Event& e) -> bool {
        auto stPtr = visual->ctrl->state();
        if (e.type == EventType::KeyDown && e.vk == Key::kSpace) {
            if (!el::isTextInputFocused() && !visual->spaceDown) {
                visual->spaceDown = true;
                window().setCursor(CursorShape::Grab);
            }
            return false;
        }
        if (e.type == EventType::KeyUp && e.vk == Key::kSpace) {
            visual->spaceDown = false;
            if (!visual->panning) window().setCursor(CursorShape::Arrow);
            return false;
        }
        if (e.type == EventType::FocusOut) {
            visual->spaceDown = false;
            visual->panning = false;
            visual->panButton = -1;
            window().setCursor(CursorShape::Arrow);
            return false;
        }

        if (visual->props.onPointerEvent &&
            (e.type == EventType::PointerDown || e.type == EventType::PointerMove ||
             e.type == EventType::PointerUp || e.type == EventType::PointerLeave ||
             e.type == EventType::Wheel)) {
            const bool allowPan = (e.type == EventType::PointerDown &&
                                   (e.button == 2 || (e.button == 0 && visual->spaceDown)));
            if (!allowPan && !visual->panning) {
                const Point worldPt = visual->ctrl->screenToWorld(e.pos);
                if (visual->props.onPointerEvent(e, worldPt)) return true;
            }
        }

        if (e.type == EventType::PointerDown) {
            const bool startPan = (e.button == 2) ||
                                  (e.button == 0 && (visual->spaceDown || visual->props.panOnEmptyDrag));
            if (startPan) {
                visual->panning = true;
                visual->panButton = e.button;
                visual->dragStartScreen = e.windowPos;
                visual->dragStartPan = stPtr->pan;
                window().setCursor(CursorShape::Grabbing);
                e.stop();
                return true;
            }
        } else if (e.type == EventType::PointerMove && visual->panning) {
            const Point nextPan{
                visual->dragStartPan.x + (e.windowPos.x - visual->dragStartScreen.x),
                visual->dragStartPan.y + (e.windowPos.y - visual->dragStartScreen.y),
            };
            stPtr->apply(nextPan, stPtr->zoom);
            window().setCursor(CursorShape::Grabbing);
            e.stop();
            return true;
        } else if (e.type == EventType::PointerMove && visual->spaceDown) {
            window().setCursor(CursorShape::Grab);
        } else if (e.type == EventType::PointerUp && visual->panning &&
                   (e.button == visual->panButton || e.button == -1)) {
            visual->panning = false;
            visual->panButton = -1;
            window().setCursor(visual->spaceDown ? CursorShape::Grab : CursorShape::Arrow);
            e.stop();
            return true;
        } else if (e.type == EventType::Wheel) {
            if (e.ctrl || !visual->props.wheelZoomRequiresCtrl) {
                const float factor = std::pow(1.12f, e.wheel);
                visual->ctrl->zoomTo(stPtr->zoom * factor, e.pos);
            } else {
                const float dx = e.shift ? (e.wheel * 42.f) : (-e.wheelX * 42.f);
                const float dy = e.shift ? 0.f : (e.wheel * 42.f);
                stPtr->apply({ stPtr->pan.x + dx, stPtr->pan.y + dy }, stPtr->zoom);
            }
            e.stop();
            return true;
        }
        return false;
    };

    return Emit(spec, outerMod, [&] {
        Modifier worldMod = Mod().translate(st->pan.x, st->pan.y).scale(st->zoom).transformOrigin(0.f, 0.f);
        st->worldRef = WorldBox(worldMod, visual->props.content);
    });
}

}  // namespace el::ui
