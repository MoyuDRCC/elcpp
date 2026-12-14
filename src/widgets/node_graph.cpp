// NodeGraph 主组件与 NodeGraphController：视口裁剪 + Key(id) 槽位复用 + compose=0 热路径管理。
#include "el/widgets/node_graph.h"
#include "node_graph_internal.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <unordered_set>

namespace el::ui {

struct NodeGraphController::State {
    std::weak_ptr<detail::NodeGraphRuntime> runtime;
    ViewportController fallbackViewport;
    size_t composeCount = 0;
};

NodeGraphController::NodeGraphController() : state_(std::make_shared<State>()) {}

ViewportController& NodeGraphController::viewport() {
    if (auto rt = state_->runtime.lock()) return rt->viewport;
    return state_->fallbackViewport;
}

const ViewportController& NodeGraphController::viewport() const {
    if (auto rt = state_->runtime.lock()) return rt->viewport;
    return state_->fallbackViewport;
}

void NodeGraphController::fitAll(float padding) {
    auto rt = state_->runtime.lock();
    if (!rt || !rt->props.model || rt->props.model->nodes().empty()) {
        viewport().resetView();
        return;
    }
    bool has = false;
    Rect wb{};
    for (const auto& n : rt->props.model->nodes()) {
        if (!rt->props.model->isNodeVisibleInHierarchy(n.id)) continue;
        const Rect b = rt->props.model->worldBounds(n.id);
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
    if (has) viewport().fitRect(wb, padding);
    detail::syncGraphVisibility(*rt);
}

void NodeGraphController::autoLayout(const el::graph::LayoutOptions& opt) {
    auto rt = state_->runtime.lock();
    if (!rt || !rt->props.model) return;
    el::graph::computeLayout(*rt->props.model, opt);
    detail::syncNodeGeometryToRefs(*rt);
    detail::syncGraphVisibility(*rt);
    requestCompose();
}

void NodeGraphController::selectNodes(std::vector<el::graph::NodeId> ids) {
    auto rt = state_->runtime.lock();
    if (!rt || !rt->props.model) return;
    rt->props.model->setSelectedNodes(std::move(ids));
    requestRedraw();
}

void NodeGraphController::clearSelection() {
    auto rt = state_->runtime.lock();
    if (!rt || !rt->props.model) return;
    rt->props.model->clearSelection();
    requestRedraw();
}

size_t NodeGraphController::composeCount() const { return state_->composeCount; }

namespace detail {

void ensureEdgeCache(const NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    const auto& model = *rt.props.model;
    const uint64_t topo = model.topologyRevision();
    const uint64_t geom = model.geometryRevision();
    if (rt.cachedTopoRev == topo && rt.cachedGeomRev == geom &&
        rt.cachedEdgeGeoms.size() == model.edges().size()) {
        return;
    }
    if (rt.cachedTopoRev != topo || rt.cachedParallelIndices.size() != model.edges().size()) {
        rt.cachedParallelIndices = el::graph::computeParallelEdgeIndices(model);
        rt.cachedTopoRev = topo;
    }
    const auto& edges = model.edges();
    rt.cachedEdgeGeoms.resize(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) {
        const auto [pIdx, pCnt] = rt.cachedParallelIndices[i];
        rt.cachedEdgeGeoms[i] = el::graph::computeEdgeGeometry(model, edges[i], pIdx, pCnt);
    }
    rt.cachedGeomRev = geom;
}

void syncNodeGeometryToRefs(NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    const auto& model = *rt.props.model;
    bool sizeChanged = false;
    for (el::graph::NodeId nid : rt.visibleNodeIds) {
        auto it = rt.nodeRefs.find(nid);
        if (it == rt.nodeRefs.end() || !it->second.valid()) continue;
        const auto* node = model.findNode(nid);
        if (!node) continue;
        const Rect wb = model.worldBounds(nid);
        setNodeTransform(it->second, { wb.x, wb.y }, 1.f, 1.f, 0.f, 0.f, 0.f);
        auto sit = rt.composedNodeSizes.find(nid);
        if (sit == rt.composedNodeSizes.end() ||
            std::fabs(sit->second.w - wb.w) > 0.5f || std::fabs(sit->second.h - wb.h) > 0.5f) {
            sizeChanged = true;
        }
    }
    ensureEdgeCache(rt);
    if (rt.props.renderEdgeOverlay && !rt.edgeOverlayRefs.empty()) {
        const auto& edges = model.edges();
        for (size_t i = 0; i < edges.size() && i < rt.cachedEdgeGeoms.size(); ++i) {
            auto oit = rt.edgeOverlayRefs.find(edges[i].id);
            if (oit == rt.edgeOverlayRefs.end() || !oit->second.valid()) continue;
            const Point mp = rt.cachedEdgeGeoms[i].midPoint;
            setNodeTransform(oit->second, { mp.x, mp.y }, 1.f, 1.f, 0.f, 0.f, 0.f);
        }
    }
    if (sizeChanged) requestCompose();
}

std::vector<el::graph::NodeId> computeVisibleGraphNodes(const el::graph::GraphModel& model,
                                                        const Rect& worldRect,
                                                        float zoom,
                                                        const std::vector<el::graph::NodeId>* prevVisible) {
    const float safeZ = std::max(0.1f, zoom);
    const float mountPad = 96.f / safeZ;
    const float keepPad = 240.f / safeZ;
    const bool cull = (worldRect.w > 1.f && worldRect.h > 1.f);
    const Rect mountRect{
        worldRect.x - mountPad, worldRect.y - mountPad,
        worldRect.w + mountPad * 2.f, worldRect.h + mountPad * 2.f,
    };
    const Rect keepRect{
        worldRect.x - keepPad, worldRect.y - keepPad,
        worldRect.w + keepPad * 2.f, worldRect.h + keepPad * 2.f,
    };

    std::unordered_set<el::graph::NodeId> prevSet;
    if (prevVisible && !prevVisible->empty()) {
        prevSet.insert(prevVisible->begin(), prevVisible->end());
    }

    const auto& nodes = model.nodes();
    struct SortItem {
        el::graph::NodeId id;
        int depth;
        int zOrder;
    };
    std::vector<SortItem> sorted;
    sorted.reserve(nodes.size());
    for (const auto& n : nodes) {
        if (!model.isNodeVisibleInHierarchy(n.id)) continue;
        if (cull) {
            const Rect wb = model.worldBounds(n.id);
            const Rect& gate = prevSet.count(n.id) ? keepRect : mountRect;
            if (wb.intersect(gate).empty()) continue;
        }
        int depth = 0;
        el::graph::NodeId pid = n.parentId;
        size_t guard = 0;
        while (pid != el::graph::kInvalidNodeId && guard <= nodes.size()) {
            ++depth;
            const auto* pn = model.findNode(pid);
            pid = pn ? pn->parentId : el::graph::kInvalidNodeId;
            ++guard;
        }
        sorted.push_back({ n.id, depth, n.zOrder });
    }
    // 保证父容器先于子节点、同层低 zOrder 先于高 zOrder 挂载，与 hitTestGraphNode 层序一致
    std::stable_sort(sorted.begin(), sorted.end(), [](const SortItem& a, const SortItem& b) {
        if (a.depth != b.depth) return a.depth < b.depth;
        if (a.zOrder != b.zOrder) return a.zOrder < b.zOrder;
        return a.id < b.id;
    });
    std::vector<el::graph::NodeId> ids;
    ids.reserve(sorted.size());
    for (const auto& it : sorted) ids.push_back(it.id);
    return ids;
}

std::vector<el::graph::EdgeId> computeVisibleOverlayEdges(const NodeGraphRuntime& rt) {
    std::vector<el::graph::EdgeId> out;
    if (!rt.props.model || !rt.props.renderEdgeOverlay) return out;
    const auto& model = *rt.props.model;
    ensureEdgeCache(rt);
    const Rect worldVis = rt.viewport.visibleWorldRect();
    const bool cull = (worldVis.w > 1.f && worldVis.h > 1.f);
    const float pad = 120.f / std::max(0.1f, rt.viewport.zoom());
    const Rect cullRect{ worldVis.x - pad, worldVis.y - pad, worldVis.w + pad * 2.f, worldVis.h + pad * 2.f };
    const auto& edges = model.edges();
    for (size_t i = 0; i < edges.size() && i < rt.cachedEdgeGeoms.size(); ++i) {
        const auto& e = edges[i];
        if (!model.isNodeVisibleInHierarchy(e.fromNode) || !model.isNodeVisibleInHierarchy(e.toNode)) continue;
        if (cull && rt.cachedEdgeGeoms[i].bounds.intersect(cullRect).empty()) continue;
        out.push_back(e.id);
    }
    return out;
}

void syncGraphVisibility(NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    const uint64_t topo = rt.props.model->topologyRevision();
    const auto nextVisible = computeVisibleGraphNodes(*rt.props.model, rt.viewport.visibleWorldRect(),
                                                      rt.viewport.zoom(), &rt.visibleNodeIds);
    const auto nextOverlays = computeVisibleOverlayEdges(rt);
    if (topo != rt.composedTopologyRev || nextVisible != rt.visibleNodeIds ||
        nextOverlays != rt.visibleOverlayEdgeIds) {
        requestCompose();
    }
}

namespace {

// 角落透明挂载层：自身不参与命中，确保空白处透传给下方 ViewportCanvas，只有 MiniMap 可点击
void cornerOverlaySlot(MiniMapPosition pos, const Slot& child) {
    Align alignX = (pos == MiniMapPosition::TopRight || pos == MiniMapPosition::BottomRight)
                       ? Align::End
                       : Align::Start;
    Justify justifyY = (pos == MiniMapPosition::BottomLeft || pos == MiniMapPosition::BottomRight)
                           ? Justify::End
                           : Justify::Start;
    EmitSpec spec;
    spec.kind = ComponentKind::Box;
    spec.layout = LayoutKind::Column;
    spec.hitTestable = false;
    Emit(spec,
         Mod().fillMaxSize().padding(12.f).alignItems(alignX).justifyContent(justifyY),
         child);
}

void defaultRenderNode(const el::graph::GraphNode& node, const NodeContext&) {
    Column(Mod().fillMaxSize().padding(10.f).justifyContent(Justify::Center), [&] {
        Text(L"Node #" + std::to_wstring(node.id), Mod());
    });
}

}  // namespace

}  // namespace detail

NodeRef NodeGraph(const NodeGraphProps& props, Modifier m) {
    auto rt = UseMemo<std::shared_ptr<detail::NodeGraphRuntime>>(0, [] {
        return std::make_shared<detail::NodeGraphRuntime>();
    });

    rt->props = props;
    ++rt->composeCount;
    if (props.controller) {
        if (!rt->fallbackViewportMigrated) {
            rt->fallbackViewportMigrated = true;
            // 直接沿用未挂载前的 fallbackViewport 共享状态句柄，使早于首帧取到的 ViewportController 持久同步
            rt->viewport = props.controller->state()->fallbackViewport;
        }
        rt->ctrl = std::shared_ptr<NodeGraphController>(props.controller, [](NodeGraphController*) {});
        props.controller->state()->runtime = rt;
        props.controller->state()->composeCount = rt->composeCount;
    } else if (!rt->ctrl) {
        rt->ctrl = std::make_shared<NodeGraphController>();
        rt->ctrl->state()->runtime = rt;
    }

    if (props.model) {
        rt->composedTopologyRev = props.model->topologyRevision();
        rt->visibleNodeIds = detail::computeVisibleGraphNodes(*props.model, rt->viewport.visibleWorldRect(),
                                                              rt->viewport.zoom(), &rt->visibleNodeIds);
        rt->visibleOverlayEdgeIds = detail::computeVisibleOverlayEdges(*rt);
    } else {
        rt->visibleNodeIds.clear();
        rt->visibleOverlayEdgeIds.clear();
    }
    rt->nodeRefs.clear();
    rt->composedNodeSizes.clear();
    rt->edgeOverlayRefs.clear();

    EmitSpec outerSpec;
    outerSpec.kind = ComponentKind::Box;
    outerSpec.layout = LayoutKind::Stack;
    outerSpec.hitTestable = true;
    outerSpec.onEvent = [rt](Event& e) -> bool {
        return detail::handleGraphKeyEvent(*rt, e);
    };

    return Emit(outerSpec, m, [&] {
        ViewportCanvasProps vpProps;
        vpProps.controller = &rt->viewport;
        vpProps.gridStyle = props.gridStyle;
        vpProps.gridStep = props.gridStep;
        vpProps.panOnEmptyDrag = false;
        vpProps.onViewportChange = [rt](Point, float) {
            // 仅在可见裁剪节点集合真正改变时才重组，常规平移/缩放保持 compose = 0
            detail::syncGraphVisibility(*rt);
        };
        vpProps.onViewportLayout = [rt](Size) {
            detail::syncGraphVisibility(*rt);
        };
        vpProps.onBackgroundPaint = [rt](Canvas& c, const Rect& r, const ViewportController& vc) {
            detail::paintGraphBackground(c, r, vc, *rt);
        };
        vpProps.onForegroundPaint = [rt](Canvas& c, const Rect& r, const ViewportController& vc) {
            detail::paintGraphForeground(c, r, vc, *rt);
        };
        vpProps.onPointerEvent = [rt](Event& e, Point worldPt) -> bool {
            return detail::handleGraphPointerEvent(*rt, e, worldPt);
        };
        vpProps.content = [&] {
            if (!props.model) return;
            const auto& model = *props.model;
            for (el::graph::NodeId nid : rt->visibleNodeIds) {
                const auto* node = model.findNode(nid);
                if (!node) continue;
                const Rect wb = model.worldBounds(nid);
                Key(nid, [&] {
                    NodeVisualStyle style{};
                    NodeContext ctx;
                    ctx.selected = model.isNodeSelected(nid);
                    ctx.hovered = (rt->hoveredNode == nid);
                    ctx.dragging = rt->draggingNodes && ctx.selected;
                    ctx.hoveredPort = ctx.hovered ? rt->hoveredPort : el::graph::kInvalidPortId;
                    ctx.zoom = rt->viewport.zoom();
                    if (props.resolveNodeStyle) style = props.resolveNodeStyle(*node, ctx);
                    ctx.style = &style;

                    Modifier nm = Mod()
                                      .size(wb.w, wb.h)
                                      .translate(wb.x, wb.y)
                                      .transformOrigin(0.f, 0.f)
                                      .radius(style.cornerRadius);
                    if (!node->isContainer) {
                        const Color borderCol =
                            style.borderColor.a() > 0 ? style.borderColor : Tok::color(Tk::kColorBorderBase);
                        nm.background(Tok::color(Tk::kColorBgCard)).border(borderCol, style.borderWidth);
                    }
                    if (style.dimmed) nm.opacity(0.45f);

                    rt->composedNodeSizes[nid] = { wb.w, wb.h };
                    rt->nodeRefs[nid] = Box(nm, [&] {
                        if (props.renderNode) props.renderNode(*node, ctx);
                        else detail::defaultRenderNode(*node, ctx);
                    });
                });
            }

            if (props.renderEdgeOverlay && !rt->visibleOverlayEdgeIds.empty()) {
                detail::ensureEdgeCache(*rt);
                const auto& edges = model.edges();
                for (size_t i = 0; i < edges.size() && i < rt->cachedEdgeGeoms.size(); ++i) {
                    const auto& e = edges[i];
                    if (std::find(rt->visibleOverlayEdgeIds.begin(), rt->visibleOverlayEdgeIds.end(), e.id) ==
                        rt->visibleOverlayEdgeIds.end()) {
                        continue;
                    }
                    const auto& geom = rt->cachedEdgeGeoms[i];
                    const uint64_t overlayKey = 0xE000000000000000ull ^ e.id;
                    Key(overlayKey, [&] {
                        rt->edgeOverlayRefs[e.id] = Box(
                            Mod().translate(geom.midPoint.x, geom.midPoint.y).transformOrigin(0.f, 0.f),
                            [&] { props.renderEdgeOverlay(e, geom.midPoint, rt->hoveredEdge == e.id); });
                    });
                }
            }
        };

        ViewportCanvas(vpProps, Mod().fillMaxSize());

        if ((!props.model || props.model->nodes().empty()) && props.emptyOverlay) {
            detail::cornerOverlaySlot(MiniMapPosition::TopLeft, props.emptyOverlay);
        }

        if (props.showMiniMap && props.model) {
            detail::cornerOverlaySlot(props.minimapPosition, [&] {
                MiniMapProps mp;
                mp.model = props.model;
                mp.viewport = &rt->viewport;
                mp.size = props.minimapSize;
                MiniMap(mp, Mod());
            });
        }
    });
}

}  // namespace el::ui
