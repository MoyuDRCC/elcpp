// NodeGraph 交互热路径：端口连线吸附、节点拖拽（setNodeTransform + compose=0）、框选与快捷键。
#include "el/widgets/node_graph.h"
#include "node_graph_internal.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace el::ui::detail {

namespace {

void refreshDraggedNodeTransforms(NodeGraphRuntime& rt, const std::vector<el::graph::NodeId>& rootIds) {
    if (!rt.props.model) return;
    const auto& model = *rt.props.model;

    std::unordered_set<el::graph::NodeId> moved(rootIds.begin(), rootIds.end());
    bool added = true;
    while (added) {
        added = false;
        for (const auto& n : model.nodes()) {
            if (!moved.count(n.id) && moved.count(n.parentId)) {
                moved.insert(n.id);
                added = true;
            }
        }
    }

    for (el::graph::NodeId nid : moved) {
        auto it = rt.nodeRefs.find(nid);
        if (it == rt.nodeRefs.end() || !it->second.valid()) continue;
        const Rect wb = model.worldBounds(nid);
        setNodeTransform(it->second, { wb.x, wb.y }, 1.f, 1.f, 0.f, 0.f, 0.f);
    }

    if (rt.props.renderEdgeOverlay && !rt.edgeOverlayRefs.empty()) {
        ensureEdgeCache(rt);
        const auto& edges = model.edges();
        for (size_t i = 0; i < edges.size() && i < rt.cachedEdgeGeoms.size(); ++i) {
            const auto& e = edges[i];
            if (!moved.count(e.fromNode) && !moved.count(e.toNode)) continue;
            auto oit = rt.edgeOverlayRefs.find(e.id);
            if (oit == rt.edgeOverlayRefs.end() || !oit->second.valid()) continue;
            const Point mp = rt.cachedEdgeGeoms[i].midPoint;
            setNodeTransform(oit->second, { mp.x, mp.y }, 1.f, 1.f, 0.f, 0.f, 0.f);
        }
    }
}

void deleteSelection(NodeGraphRuntime& rt) {
    if (!rt.props.model) return;
    auto& model = *rt.props.model;
    const auto selNodes = model.selectedNodes();
    const auto selEdges = model.selectedEdges();
    if (selNodes.empty() && selEdges.empty()) return;

    if (rt.props.onDelete) {
        rt.props.onDelete(selNodes, selEdges);
        return;
    }

    if (rt.props.undoStack) rt.props.undoStack->beginGroup("Delete Graph Selection");
    if (!selEdges.empty()) {
        el::graph::executeGraphCommand(rt.props.undoStack, el::graph::makeRemoveEdgesCommand(model, selEdges));
    }
    if (!selNodes.empty()) {
        el::graph::executeGraphCommand(rt.props.undoStack, el::graph::makeRemoveNodesCommand(model, selNodes));
    }
    if (rt.props.undoStack) rt.props.undoStack->endGroup();

    if (rt.props.onSelectionChange) rt.props.onSelectionChange(model.selectedNodes());
    syncGraphVisibility(rt);
    requestRedraw();
}

}  // namespace

el::graph::NodeId hitTestGraphNode(const el::graph::GraphModel& model, Point worldPt) {
    const auto& nodes = model.nodes();
    el::graph::NodeId best = el::graph::kInvalidNodeId;
    int bestDepth = -1;
    int bestZ = -1000000;

    for (const auto& n : nodes) {
        if (!model.isNodeVisibleInHierarchy(n.id)) continue;
        const Rect wb = model.worldBounds(n.id);
        if (!wb.contains(worldPt)) continue;
        int depth = 0;
        el::graph::NodeId pid = n.parentId;
        size_t guard = 0;
        while (pid != el::graph::kInvalidNodeId && guard <= nodes.size()) {
            ++depth;
            const auto* pn = model.findNode(pid);
            pid = pn ? pn->parentId : el::graph::kInvalidNodeId;
            ++guard;
        }
        // 优先命中嵌套更深的子节点，同层按 zOrder 倒序命中
        if (depth > bestDepth || (depth == bestDepth && n.zOrder >= bestZ)) {
            best = n.id;
            bestDepth = depth;
            bestZ = n.zOrder;
        }
    }
    return best;
}

std::optional<PortEndpoint> hitTestGraphPort(const el::graph::GraphModel& model, Point worldPt, float radius) {
    const auto& nodes = model.nodes();
    for (size_t i = nodes.size(); i > 0; --i) {
        const auto& n = nodes[i - 1];
        if (!model.isNodeVisibleInHierarchy(n.id)) continue;
        for (const auto& p : n.ports) {
            const Point pp = model.portWorldPosition(n.id, p.id);
            if (std::hypot(worldPt.x - pp.x, worldPt.y - pp.y) <= radius) {
                return PortEndpoint{ n.id, p.id, pp };
            }
        }
    }
    return std::nullopt;
}

el::graph::EdgeId hitTestGraphEdgeCached(const NodeGraphRuntime& rt, Point worldPt, float tolerance) {
    if (!rt.props.model) return el::graph::kInvalidEdgeId;
    const auto& model = *rt.props.model;
    ensureEdgeCache(rt);
    const auto& edges = model.edges();
    for (size_t i = edges.size(); i > 0 && i <= rt.cachedEdgeGeoms.size(); --i) {
        const auto& e = edges[i - 1];
        if (!model.isNodeVisibleInHierarchy(e.fromNode) || !model.isNodeVisibleInHierarchy(e.toNode)) continue;
        const auto& geom = rt.cachedEdgeGeoms[i - 1];
        const Rect inflated{
            geom.bounds.x - tolerance, geom.bounds.y - tolerance,
            geom.bounds.w + tolerance * 2.f, geom.bounds.h + tolerance * 2.f,
        };
        if (!inflated.contains(worldPt)) continue;
        if (el::graph::distanceToEdge(geom, worldPt) <= tolerance) return e.id;
    }
    return el::graph::kInvalidEdgeId;
}

bool defaultCanConnect(const el::graph::GraphModel& model, const PortEndpoint& from, const PortEndpoint& to) {
    if (from.node == el::graph::kInvalidNodeId || to.node == el::graph::kInvalidNodeId) return false;
    if (from.node == to.node && from.port == to.port) return false;
    const auto* fn = model.findNode(from.node);
    const auto* tn = model.findNode(to.node);
    if (!fn || !tn) return false;

    const el::graph::GraphPort* fp = nullptr;
    const el::graph::GraphPort* tp = nullptr;
    for (const auto& p : fn->ports) {
        if (p.id == from.port) {
            fp = &p;
            break;
        }
    }
    for (const auto& p : tn->ports) {
        if (p.id == to.port) {
            tp = &p;
            break;
        }
    }
    if (!fp || !tp) return true;
    if (fp->direction == el::graph::PortDirection::In && tp->direction == el::graph::PortDirection::In) {
        return false;
    }
    if (fp->direction == el::graph::PortDirection::Out && tp->direction == el::graph::PortDirection::Out) {
        return false;
    }
    if (!fp->typeTag.empty() && !tp->typeTag.empty() && fp->typeTag != tp->typeTag) {
        return false;
    }
    if (fp->maxConnections > 0 && model.portConnectionCount(from.node, from.port) >= fp->maxConnections) {
        return false;
    }
    if (tp->maxConnections > 0 && model.portConnectionCount(to.node, to.port) >= tp->maxConnections) {
        return false;
    }
    return true;
}

bool handleGraphPointerEvent(NodeGraphRuntime& rt, Event& e, Point worldPt) {
    if (!rt.props.model) return false;
    auto& model = *rt.props.model;
    const float z = std::max(0.05f, rt.viewport.zoom());
    const float portHitR = 11.f / z;
    const float edgeHitTol = 7.f / z;

    if (e.type == EventType::PointerLeave) {
        if (rt.hoveredNode != el::graph::kInvalidNodeId || rt.hoveredPort != el::graph::kInvalidPortId ||
            rt.hoveredEdge != el::graph::kInvalidEdgeId) {
            rt.hoveredNode = el::graph::kInvalidNodeId;
            rt.hoveredPort = el::graph::kInvalidPortId;
            rt.hoveredEdge = el::graph::kInvalidEdgeId;
            requestRedraw();
        }
        return false;
    }

    if (e.type == EventType::PointerMove) {
        if (rt.connecting) {
            rt.connectCursorWorld = worldPt;
            auto target = hitTestGraphPort(model, worldPt, portHitR * 1.4f);
            if (target) {
                const bool ok = rt.props.canConnect
                                    ? rt.props.canConnect(rt.connectFrom, *target)
                                    : defaultCanConnect(model, rt.connectFrom, *target);
                rt.connectSnapTarget = ok ? target : std::nullopt;
            } else {
                rt.connectSnapTarget = std::nullopt;
            }
            requestRedraw();
            e.stop();
            return true;
        }

        if (rt.draggingNodes) {
            Point delta{ worldPt.x - rt.dragStartWorld.x, worldPt.y - rt.dragStartWorld.y };
            if (rt.props.snapToGrid && rt.props.gridStep > 1.f && !rt.dragInitialBounds.empty()) {
                const Rect& base = rt.dragInitialBounds[0].before;
                const float snappedX = std::round((base.x + delta.x) / rt.props.gridStep) * rt.props.gridStep;
                const float snappedY = std::round((base.y + delta.y) / rt.props.gridStep) * rt.props.gridStep;
                delta = { snappedX - base.x, snappedY - base.y };
            }
            std::vector<el::graph::NodeId> movingIds;
            movingIds.reserve(rt.dragInitialBounds.size());
            for (const auto& s : rt.dragInitialBounds) movingIds.push_back(s.id);

            rt.alignGuides.clear();
            if (rt.props.enableAlignGuides) {
                // alignGuides 需要依据拖前原始静止参照测算
                for (const auto& s : rt.dragInitialBounds) model.setNodeBounds(s.id, s.before);
                el::graph::computeAlignGuides(model, movingIds, delta, 6.f / z, &delta, &rt.alignGuides);
            }
            for (auto& s : rt.dragInitialBounds) {
                Rect next = s.before;
                next.x += delta.x;
                next.y += delta.y;
                s.after = next;
                model.setNodeBounds(s.id, next);
            }
            refreshDraggedNodeTransforms(rt, movingIds);
            if (rt.props.onNodeDragOver && rt.primaryDragNode != el::graph::kInvalidNodeId) {
                rt.props.onNodeDragOver(rt.primaryDragNode, worldPt);
            }
            requestRedraw();
            e.stop();
            return true;
        }

        if (rt.marqueeActive) {
            rt.marqueeEndWorld = worldPt;
            requestRedraw();
            e.stop();
            return true;
        }

        // 非拖拽态更新悬停高亮（命中边直接复用双修订号缓存，零重组）
        const auto hp = hitTestGraphPort(model, worldPt, portHitR);
        const el::graph::NodeId hn = hp ? hp->node : hitTestGraphNode(model, worldPt);
        const el::graph::PortId hpid = hp ? hp->port : el::graph::kInvalidPortId;
        const el::graph::EdgeId he =
            (hn == el::graph::kInvalidNodeId && !hp) ? hitTestGraphEdgeCached(rt, worldPt, edgeHitTol)
                                                     : el::graph::kInvalidEdgeId;
        if (hn != rt.hoveredNode || hpid != rt.hoveredPort || he != rt.hoveredEdge) {
            rt.hoveredNode = hn;
            rt.hoveredPort = hpid;
            rt.hoveredEdge = he;
            requestRedraw();
        }
        return false;
    }

    if (e.type == EventType::PointerDown && e.button == 0) {
        // 1. 端口优先级最高：拖出新连线
        if (auto hp = hitTestGraphPort(model, worldPt, portHitR)) {
            rt.connecting = true;
            rt.connectFrom = *hp;
            rt.connectCursorWorld = worldPt;
            rt.connectSnapTarget = std::nullopt;
            requestRedraw();
            e.stop();
            return true;
        }

        // 2. 命中节点：选中并开启移动拖拽
        const el::graph::NodeId hitNode = hitTestGraphNode(model, worldPt);
        if (hitNode != el::graph::kInvalidNodeId) {
            const auto* gn = model.findNode(hitNode);
            if (gn && gn->selectable) {
                std::vector<el::graph::NodeId> nextSel = model.selectedNodes();
                if (e.shift || e.ctrl) {
                    auto it = std::find(nextSel.begin(), nextSel.end(), hitNode);
                    if (it == nextSel.end()) nextSel.push_back(hitNode);
                    else nextSel.erase(it);
                } else if (!model.isNodeSelected(hitNode)) {
                    nextSel = { hitNode };
                }
                model.setSelectedEdges({});
                model.setSelectedNodes(nextSel);
                if (rt.props.onSelectionChange) rt.props.onSelectionChange(model.selectedNodes());
            }

            if (gn && gn->draggable) {
                rt.draggingNodes = true;
                rt.primaryDragNode = hitNode;
                rt.dragStartWorld = worldPt;
                rt.dragInitialBounds.clear();
                const auto& sel = model.selectedNodes();
                if (model.isNodeSelected(hitNode) && !sel.empty()) {
                    // 同时选中复合容器及其子节点时，只记录最顶层移动节点，避免子节点 2x 位移
                    std::unordered_set<el::graph::NodeId> selSet(sel.begin(), sel.end());
                    for (el::graph::NodeId nid : sel) {
                        bool ancestorMoving = false;
                        el::graph::NodeId pid = el::graph::kInvalidNodeId;
                        if (const auto* n = model.findNode(nid)) pid = n->parentId;
                        while (pid != el::graph::kInvalidNodeId) {
                            if (selSet.count(pid)) {
                                ancestorMoving = true;
                                break;
                            }
                            const auto* pn = model.findNode(pid);
                            pid = pn ? pn->parentId : el::graph::kInvalidNodeId;
                        }
                        if (ancestorMoving) continue;
                        if (const auto* n = model.findNode(nid); n && n->draggable) {
                            rt.dragInitialBounds.push_back({ nid, n->bounds, n->bounds });
                        }
                    }
                } else {
                    rt.dragInitialBounds.push_back({ hitNode, gn->bounds, gn->bounds });
                }
            }
            requestRedraw();
            e.stop();
            return true;
        }

        // 3. 命中边：选中边
        const el::graph::EdgeId hitEdge = hitTestGraphEdgeCached(rt, worldPt, edgeHitTol);
        if (hitEdge != el::graph::kInvalidEdgeId) {
            model.setSelectedNodes({});
            model.setSelectedEdges({ hitEdge });
            if (rt.props.onSelectionChange) rt.props.onSelectionChange({});
            requestRedraw();
            e.stop();
            return true;
        }

        // 4. 空白区点击：开启框选（Shift/Ctrl 累加；否则清选）
        if (!e.shift && !e.ctrl) {
            model.clearSelection();
            if (rt.props.onSelectionChange) rt.props.onSelectionChange({});
        }
        rt.marqueeActive = true;
        rt.marqueeStartWorld = worldPt;
        rt.marqueeEndWorld = worldPt;
        requestRedraw();
        e.stop();
        return true;
    }

    if (e.type == EventType::PointerUp && (e.button == 0 || e.button == -1)) {
        const bool canceled = (e.button == -1 || e.windowPos.x <= -1e5f || e.windowPos.y <= -1e5f);
        if (rt.connecting) {
            rt.connecting = false;
            if (!canceled && rt.connectSnapTarget) {
                PortEndpoint src = rt.connectFrom;
                PortEndpoint dst = *rt.connectSnapTarget;
                // 从 In 拖向 Out 时自动归一为 Out -> In 方向
                auto dirOf = [&](const PortEndpoint& ep) -> std::optional<el::graph::PortDirection> {
                    if (const auto* n = model.findNode(ep.node)) {
                        for (const auto& p : n->ports) {
                            if (p.id == ep.port) return p.direction;
                        }
                    }
                    return std::nullopt;
                };
                if (dirOf(src) == el::graph::PortDirection::In && dirOf(dst) == el::graph::PortDirection::Out) {
                    std::swap(src, dst);
                }
                el::graph::GraphEdge newEdge;
                newEdge.fromNode = src.node;
                newEdge.fromPort = src.port;
                newEdge.toNode = dst.node;
                newEdge.toPort = dst.port;
                const size_t beforeCnt = model.edges().size();
                if (rt.props.undoStack) {
                    auto cmd = el::graph::makeAddEdgeCommand(model, newEdge);
                    el::graph::executeGraphCommand(rt.props.undoStack, std::move(cmd));
                } else {
                    model.addEdge(newEdge);
                }
                if (rt.props.onConnect && model.edges().size() > beforeCnt) {
                    rt.props.onConnect(model.edges().back().id);
                }
                syncGraphVisibility(rt);
            }
            rt.connectSnapTarget = std::nullopt;
            requestRedraw();
            e.stop();
            return true;
        }

        if (rt.draggingNodes) {
            rt.draggingNodes = false;
            rt.alignGuides.clear();
            bool moved = false;
            for (const auto& s : rt.dragInitialBounds) {
                if (std::fabs(s.before.x - s.after.x) > 0.1f || std::fabs(s.before.y - s.after.y) > 0.1f) {
                    moved = true;
                    break;
                }
            }
            if (moved && rt.props.undoStack) {
                rt.props.undoStack->push(el::graph::makeMoveNodesCommand(model, rt.dragInitialBounds, 0));
            }
            rt.dragInitialBounds.clear();
            rt.primaryDragNode = el::graph::kInvalidNodeId;
            syncGraphVisibility(rt);
            requestRedraw();
            e.stop();
            return true;
        }

        if (rt.marqueeActive) {
            rt.marqueeActive = false;
            const float x0 = std::min(rt.marqueeStartWorld.x, rt.marqueeEndWorld.x);
            const float y0 = std::min(rt.marqueeStartWorld.y, rt.marqueeEndWorld.y);
            const float x1 = std::max(rt.marqueeStartWorld.x, rt.marqueeEndWorld.x);
            const float y1 = std::max(rt.marqueeStartWorld.y, rt.marqueeEndWorld.y);
            const Rect mr{ x0, y0, x1 - x0, y1 - y0 };
            if (!canceled && (mr.w > 3.f || mr.h > 3.f)) {
                std::vector<el::graph::NodeId> sel = (e.shift || e.ctrl) ? model.selectedNodes()
                                                                         : std::vector<el::graph::NodeId>{};
                for (const auto& n : model.nodes()) {
                    if (!n.selectable || !model.isNodeVisibleInHierarchy(n.id)) continue;
                    const Rect wb = model.worldBounds(n.id);
                    if (wb.intersect(mr).empty()) continue;
                    auto it = std::find(sel.begin(), sel.end(), n.id);
                    if (e.ctrl) {
                        if (it != sel.end()) sel.erase(it);
                        else sel.push_back(n.id);
                    } else if (it == sel.end()) {
                        sel.push_back(n.id);
                    }
                }
                model.setSelectedEdges({});
                model.setSelectedNodes(std::move(sel));
                if (rt.props.onSelectionChange) rt.props.onSelectionChange(model.selectedNodes());
            }
            requestRedraw();
            e.stop();
            return true;
        }
    }

    return false;
}

bool handleGraphKeyEvent(NodeGraphRuntime& rt, Event& e) {
    if (!rt.props.model || e.type != EventType::KeyDown) return false;
    auto& model = *rt.props.model;

    if (e.vk == Key::kDelete || e.vk == Key::kBack) {
        deleteSelection(rt);
        e.stop();
        return true;
    }
    if (e.ctrl && e.vk == Key::kZ && rt.props.undoStack) {
        if (e.shift) rt.props.undoStack->redo();
        else rt.props.undoStack->undo();
        syncNodeGeometryToRefs(rt);
        syncGraphVisibility(rt);
        requestRedraw();
        e.stop();
        return true;
    }
    if (e.ctrl && e.vk == Key::kY && rt.props.undoStack) {
        rt.props.undoStack->redo();
        syncNodeGeometryToRefs(rt);
        syncGraphVisibility(rt);
        requestRedraw();
        e.stop();
        return true;
    }
    if (e.ctrl && e.vk == Key::kA) {
        std::vector<el::graph::NodeId> all;
        for (const auto& n : model.nodes()) {
            if (n.selectable && model.isNodeVisibleInHierarchy(n.id)) all.push_back(n.id);
        }
        model.setSelectedEdges({});
        model.setSelectedNodes(std::move(all));
        if (rt.props.onSelectionChange) rt.props.onSelectionChange(model.selectedNodes());
        requestRedraw();
        e.stop();
        return true;
    }
    if (e.vk == Key::kEscape) {
        if (rt.connecting) {
            rt.connecting = false;
            rt.connectSnapTarget = std::nullopt;
            requestRedraw();
            e.stop();
            return true;
        }
        if (rt.marqueeActive) {
            rt.marqueeActive = false;
            requestRedraw();
            e.stop();
            return true;
        }
    }
    return false;
}

}  // namespace el::ui::detail
