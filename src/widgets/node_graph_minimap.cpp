// MiniMap：实时矢量缩略小地图，支持点击跳转与视口红框拖拽平移。
#include "el/widgets/node_graph.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {

namespace {

struct MiniMapTransform {
    Rect worldBounds{};
    float scale = 1.f;
    Point offset{};
    bool valid = false;
};

MiniMapTransform computeMiniMapTransform(const el::graph::GraphModel* model,
                                         const ViewportController* vp, const Rect& r) {
    MiniMapTransform t;
    if (!model) return t;
    bool has = false;
    Rect wb{};
    for (const auto& n : model->nodes()) {
        if (!model->isNodeVisibleInHierarchy(n.id)) continue;
        const Rect b = model->worldBounds(n.id);
        if (!has) {
            wb = b;
            has = true;
        } else {
            const float x0 = std::min(wb.x, b.x);
            const float y0 = std::min(wb.y, b.y);
            const float x1 = std::max(wb.right(), b.right());
            const float y1 = std::max(wb.bottom(), b.bottom());
            wb = { x0, y0, x1 - x0, y1 - y0 };
        }
    }
    if (vp) {
        const Rect vw = vp->visibleWorldRect();
        if (!vw.empty()) {
            if (!has) {
                wb = vw;
                has = true;
            } else {
                const float x0 = std::min(wb.x, vw.x);
                const float y0 = std::min(wb.y, vw.y);
                const float x1 = std::max(wb.right(), vw.right());
                const float y1 = std::max(wb.bottom(), vw.bottom());
                wb = { x0, y0, x1 - x0, y1 - y0 };
            }
        }
    }
    if (!has || wb.w <= 0.f || wb.h <= 0.f) return t;

    const float pad = 10.f;
    const float iw = std::max(8.f, r.w - pad * 2.f);
    const float ih = std::max(8.f, r.h - pad * 2.f);
    t.scale = std::min(iw / std::max(1.f, wb.w), ih / std::max(1.f, wb.h));
    t.worldBounds = wb;
    t.offset = {
        r.x + (r.w - wb.w * t.scale) * 0.5f - wb.x * t.scale,
        r.y + (r.h - wb.h * t.scale) * 0.5f - wb.y * t.scale,
    };
    t.valid = true;
    return t;
}

struct MiniMapState {
    MiniMapProps props;
    bool dragging = false;
    MiniMapTransform dragTransform{};
};

struct MiniMapVisual final : VisualBase {
    std::shared_ptr<MiniMapState> st;
};

void drawMiniMap(const void* raw, Canvas& c) {
    const auto& vis = *static_cast<const MiniMapVisual*>(raw);
    const Rect r = vis.bounds;
    const auto& st = vis.st;
    const Color bg = st->props.bgColor.a() > 0 ? st->props.bgColor : Tok::color(Tk::kColorBgCard).withAlpha(0.92f);
    const Color border = Tok::color(Tk::kColorBorderBase);
    const Color nodeCol = st->props.nodeColor.a() > 0 ? st->props.nodeColor : Tok::color(Tk::kColorTextSecondary).withAlpha(0.45f);
    const Color activeCol = st->props.activeColor.a() > 0 ? st->props.activeColor : Tok::color(Tk::kColorPrimary);

    c.fillRoundRect(r, 8.f, bg);
    c.strokeRoundRect(r, 8.f, border, 1.f);

    const auto* model = st->props.model;
    if (!model) return;
    const auto mt = computeMiniMapTransform(model, st->props.viewport, r);
    if (!mt.valid) return;

    c.pushRoundRectClip(r, 8.f);

    const Color edgeCol = border.scaleAlpha(0.75f);
    for (const auto& e : model->edges()) {
        if (!model->isNodeVisibleInHierarchy(e.fromNode) || !model->isNodeVisibleInHierarchy(e.toNode)) continue;
        const Point pa = model->portWorldPosition(e.fromNode, e.fromPort);
        const Point pb = model->portWorldPosition(e.toNode, e.toPort);
        c.drawLine({ mt.offset.x + pa.x * mt.scale, mt.offset.y + pa.y * mt.scale },
                   { mt.offset.x + pb.x * mt.scale, mt.offset.y + pb.y * mt.scale }, edgeCol, 1.f);
    }

    for (const auto& n : model->nodes()) {
        if (!model->isNodeVisibleInHierarchy(n.id)) continue;
        const Rect b = model->worldBounds(n.id);
        const Rect mr{
            mt.offset.x + b.x * mt.scale,
            mt.offset.y + b.y * mt.scale,
            std::max(3.f, b.w * mt.scale),
            std::max(2.f, b.h * mt.scale),
        };
        const bool sel = model->isNodeSelected(n.id);
        c.fillRoundRect(mr, 1.5f, sel ? activeCol : nodeCol);
    }

    if (st->props.viewport) {
        const Rect vw = st->props.viewport->visibleWorldRect();
        const Rect vr{
            mt.offset.x + vw.x * mt.scale,
            mt.offset.y + vw.y * mt.scale,
            std::max(8.f, vw.w * mt.scale),
            std::max(8.f, vw.h * mt.scale),
        };
        c.fillRect(vr, activeCol.withAlpha(0.10f));
        c.strokeRoundRect(vr, 2.f, activeCol, 1.4f);
    }
    c.popClip();
}

}  // namespace

void MiniMap(const MiniMapProps& props, Modifier m) {
    auto vis = UseMemo<std::shared_ptr<MiniMapVisual>>(0, [] {
        auto v = std::make_shared<MiniMapVisual>();
        v->st = std::make_shared<MiniMapState>();
        return v;
    });
    const auto st = vis->st;
    st->props = props;

    Modifier mod = m;
    mod.size(props.size.w, props.size.h);

    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Leaf;
    spec.visual = vis;
    spec.hitTestable = true;
    spec.draw = drawMiniMap;
    spec.onEvent = [st](Event& e) -> bool {
        if (!st->props.model || !st->props.viewport) return false;
        auto applyTransform = [&](const MiniMapTransform& mt, Point localPos) {
            if (!mt.valid || mt.scale <= 1e-5f) return;
            const Point worldTarget{
                (localPos.x - mt.offset.x) / mt.scale,
                (localPos.y - mt.offset.y) / mt.scale,
            };
            st->props.viewport->panTo(worldTarget);
            requestRedraw();
        };
        if (e.type == EventType::PointerDown && e.button == 0) {
            const Rect localRect{ 0.f, 0.f, e.bounds.w, e.bounds.h };
            st->dragTransform = computeMiniMapTransform(st->props.model, st->props.viewport, localRect);
            st->dragging = st->dragTransform.valid;
            if (st->dragging) applyTransform(st->dragTransform, e.pos);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerMove && st->dragging) {
            applyTransform(st->dragTransform, e.pos);
            e.stop();
            return true;
        }
        if (e.type == EventType::PointerUp && st->dragging && (e.button == 0 || e.button == -1)) {
            st->dragging = false;
            st->dragTransform = {};
            e.stop();
            return true;
        }
        return false;
    };

    Emit(spec, mod);
}

}  // namespace el::ui
