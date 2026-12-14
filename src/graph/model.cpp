// el_graph 图模型实现：复合容器嵌套防环校验、世界坐标累计、端口解析与双修订号管理。
#include "el/graph/model.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace el::graph {

void GraphModel::rebuildNodeIndex() {
    nodeIndex_.clear();
    nodeIndex_.reserve(nodes_.size());
    for (size_t i = 0; i < nodes_.size(); ++i) nodeIndex_[nodes_[i].id] = i;
}

void GraphModel::rebuildEdgeIndex() {
    edgeIndex_.clear();
    edgeIndex_.reserve(edges_.size());
    for (size_t i = 0; i < edges_.size(); ++i) edgeIndex_[edges_[i].id] = i;
}

void GraphModel::clear() {
    nodes_.clear();
    edges_.clear();
    nodeIndex_.clear();
    edgeIndex_.clear();
    selectedNodes_.clear();
    selectedEdges_.clear();
    nextNodeId_ = 1;
    nextEdgeId_ = 1;
    bumpTopology();
}

NodeId GraphModel::addNode(GraphNode node) {
    if (node.id == kInvalidNodeId || findNode(node.id) != nullptr) {
        node.id = nextNodeId_++;
    } else if (node.id >= nextNodeId_) {
        nextNodeId_ = node.id + 1;
    }
    if (node.parentId != kInvalidNodeId) {
        const GraphNode* p = findNode(node.parentId);
        if (!p || !p->isContainer || node.parentId == node.id) {
            node.parentId = kInvalidNodeId;
        }
    }
    const NodeId newId = node.id;
    nodeIndex_[newId] = nodes_.size();
    nodes_.push_back(std::move(node));
    bumpTopology();
    return newId;
}

bool GraphModel::restoreNode(GraphNode node) {
    if (node.id == kInvalidNodeId || findNode(node.id) != nullptr) return false;
    if (node.parentId != kInvalidNodeId) {
        const GraphNode* p = findNode(node.parentId);
        if (!p || !p->isContainer || node.parentId == node.id || isDescendantOf(node.parentId, node.id)) {
            node.parentId = kInvalidNodeId;
        }
    }
    if (node.id >= nextNodeId_) nextNodeId_ = node.id + 1;
    nodeIndex_[node.id] = nodes_.size();
    nodes_.push_back(std::move(node));
    bumpTopology();
    return true;
}

bool GraphModel::removeNode(NodeId id, bool cascadeChildren) {
    if (findNode(id) == nullptr) return false;

    std::unordered_set<NodeId> toRemove;
    toRemove.insert(id);
    if (cascadeChildren) {
        bool added = true;
        while (added) {
            added = false;
            for (const auto& n : nodes_) {
                if (!toRemove.count(n.id) && toRemove.count(n.parentId)) {
                    toRemove.insert(n.id);
                    added = true;
                }
            }
        }
    } else {
        const Rect parentWorld = worldBounds(id);
        NodeId grandParent = kInvalidNodeId;
        if (const auto* n = findNode(id)) grandParent = n->parentId;
        for (auto& n : nodes_) {
            if (n.parentId == id) {
                n.bounds.x += parentWorld.x;
                n.bounds.y += parentWorld.y;
                const Rect gpWorld = grandParent != kInvalidNodeId ? worldBounds(grandParent) : Rect{};
                n.bounds.x -= gpWorld.x;
                n.bounds.y -= gpWorld.y;
                n.parentId = grandParent;
            }
        }
    }

    std::unordered_set<EdgeId> removedEdges;
    for (const auto& e : edges_) {
        if (toRemove.count(e.fromNode) || toRemove.count(e.toNode)) {
            removedEdges.insert(e.id);
        }
    }
    edges_.erase(std::remove_if(edges_.begin(), edges_.end(),
                                [&](const GraphEdge& e) { return removedEdges.count(e.id) > 0; }),
                 edges_.end());
    nodes_.erase(std::remove_if(nodes_.begin(), nodes_.end(),
                                [&](const GraphNode& n) { return toRemove.count(n.id) > 0; }),
                 nodes_.end());
    rebuildNodeIndex();
    rebuildEdgeIndex();

    selectedNodes_.erase(std::remove_if(selectedNodes_.begin(), selectedNodes_.end(),
                                        [&](NodeId nid) { return toRemove.count(nid) > 0; }),
                         selectedNodes_.end());
    selectedEdges_.erase(std::remove_if(selectedEdges_.begin(), selectedEdges_.end(),
                                        [&](EdgeId eid) { return removedEdges.count(eid) > 0; }),
                         selectedEdges_.end());

    bumpTopology();
    return true;
}

EdgeId GraphModel::addEdge(GraphEdge edge) {
    const GraphNode* from = findNode(edge.fromNode);
    const GraphNode* to = findNode(edge.toNode);
    if (!from || !to) return kInvalidEdgeId;

    if (edge.id == kInvalidEdgeId || findEdge(edge.id) != nullptr) {
        edge.id = nextEdgeId_++;
    } else if (edge.id >= nextEdgeId_) {
        nextEdgeId_ = edge.id + 1;
    }
    const EdgeId newId = edge.id;
    edgeIndex_[newId] = edges_.size();
    edges_.push_back(std::move(edge));
    bumpTopology();
    return newId;
}

bool GraphModel::restoreEdge(GraphEdge edge) {
    if (edge.id == kInvalidEdgeId || findEdge(edge.id) != nullptr) return false;
    if (!findNode(edge.fromNode) || !findNode(edge.toNode)) return false;
    if (edge.id >= nextEdgeId_) nextEdgeId_ = edge.id + 1;
    edgeIndex_[edge.id] = edges_.size();
    edges_.push_back(std::move(edge));
    bumpTopology();
    return true;
}

bool GraphModel::removeEdge(EdgeId id) {
    auto it = edgeIndex_.find(id);
    if (it == edgeIndex_.end()) return false;
    edges_.erase(edges_.begin() + static_cast<std::ptrdiff_t>(it->second));
    rebuildEdgeIndex();
    selectedEdges_.erase(std::remove(selectedEdges_.begin(), selectedEdges_.end(), id),
                         selectedEdges_.end());
    bumpTopology();
    return true;
}

bool GraphModel::reconnectEdge(EdgeId id, NodeId fromNode, PortId fromPort,
                               NodeId toNode, PortId toPort) {
    GraphEdge* e = findEdge(id);
    if (!e || !findNode(fromNode) || !findNode(toNode)) return false;
    e->fromNode = fromNode;
    e->fromPort = fromPort;
    e->toNode = toNode;
    e->toPort = toPort;
    bumpTopology();
    return true;
}

bool GraphModel::isDescendantOf(NodeId candidate, NodeId ancestor) const {
    if (candidate == kInvalidNodeId || ancestor == kInvalidNodeId) return false;
    NodeId cur = candidate;
    size_t guard = 0;
    while (cur != kInvalidNodeId && guard <= nodes_.size()) {
        if (cur == ancestor) return true;
        const GraphNode* n = findNode(cur);
        if (!n) break;
        cur = n->parentId;
        ++guard;
    }
    return false;
}

bool GraphModel::setParent(NodeId child, NodeId newParent, bool preserveWorldPosition) {
    GraphNode* ch = findNode(child);
    if (!ch) return false;
    if (newParent != kInvalidNodeId) {
        const GraphNode* p = findNode(newParent);
        // 严禁非容器当父节点、严禁自环及祖先环
        if (!p || !p->isContainer || newParent == child || isDescendantOf(newParent, child)) {
            return false;
        }
    }
    if (ch->parentId == newParent) return true;

    const Rect oldWorld = worldBounds(child);
    ch->parentId = newParent;
    if (preserveWorldPosition) {
        const Point localPos = worldToLocal(newParent, { oldWorld.x, oldWorld.y });
        ch->bounds.x = localPos.x;
        ch->bounds.y = localPos.y;
    }
    bumpTopology();
    return true;
}

bool GraphModel::setNodeBounds(NodeId id, const Rect& localBounds) {
    GraphNode* n = findNode(id);
    if (!n) return false;
    n->bounds = {
        localBounds.x,
        localBounds.y,
        std::max(n->minSize.w, localBounds.w),
        std::max(n->minSize.h, localBounds.h),
    };
    bumpGeometry();
    return true;
}

bool GraphModel::moveNode(NodeId id, Point delta) {
    GraphNode* n = findNode(id);
    if (!n) return false;
    n->bounds.x += delta.x;
    n->bounds.y += delta.y;
    bumpGeometry();
    return true;
}

Rect GraphModel::worldBounds(NodeId id) const {
    const GraphNode* n = findNode(id);
    if (!n) return {};
    Rect r = n->bounds;
    NodeId pid = n->parentId;
    size_t guard = 0;
    while (pid != kInvalidNodeId && guard <= nodes_.size()) {
        const GraphNode* p = findNode(pid);
        if (!p) break;
        r.x += p->bounds.x;
        r.y += p->bounds.y;
        pid = p->parentId;
        ++guard;
    }
    return r;
}

Point GraphModel::worldToLocal(NodeId parentId, Point worldPt) const {
    if (parentId == kInvalidNodeId) return worldPt;
    const Rect pw = worldBounds(parentId);
    return { worldPt.x - pw.x, worldPt.y - pw.y };
}

Point GraphModel::portLocalPosition(const GraphNode& node, PortId portId, PortSide* outSide) const {
    for (const auto& p : node.ports) {
        if (p.id != portId) continue;
        if (outSide) *outSide = p.side;
        const float t = std::clamp(p.offsetRatio, 0.f, 1.f);
        switch (p.side) {
        case PortSide::Left:   return { 0.f, node.bounds.h * t };
        case PortSide::Right:  return { node.bounds.w, node.bounds.h * t };
        case PortSide::Top:    return { node.bounds.w * t, 0.f };
        case PortSide::Bottom: return { node.bounds.w * t, node.bounds.h };
        }
    }
    if (outSide) *outSide = PortSide::Right;
    return { node.bounds.w * 0.5f, node.bounds.h * 0.5f };
}

Point GraphModel::portWorldPosition(NodeId nodeId, PortId portId, PortSide* outSide) const {
    const GraphNode* n = findNode(nodeId);
    if (!n) return {};
    const Rect wb = worldBounds(nodeId);
    if (portId != kInvalidPortId) {
        for (const auto& p : n->ports) {
            if (p.id == portId) {
                const Point lp = portLocalPosition(*n, portId, outSide);
                return { wb.x + lp.x, wb.y + lp.y };
            }
        }
    }
    if (outSide) *outSide = PortSide::Right;
    return { wb.x + wb.w * 0.5f, wb.y + wb.h * 0.5f };
}

PortSide GraphModel::resolveEdgeEndpointSide(const GraphEdge& edge, bool isSource) const {
    const NodeId nid = isSource ? edge.fromNode : edge.toNode;
    const PortId pid = isSource ? edge.fromPort : edge.toPort;
    const GraphNode* n = findNode(nid);
    if (n && pid != kInvalidPortId) {
        for (const auto& p : n->ports) {
            if (p.id == pid) return p.side;
        }
    }
    const Rect a = worldBounds(edge.fromNode);
    const Rect b = worldBounds(edge.toNode);
    const float dx = (b.x + b.w * 0.5f) - (a.x + a.w * 0.5f);
    const float dy = (b.y + b.h * 0.5f) - (a.y + a.h * 0.5f);
    if (std::fabs(dx) >= std::fabs(dy)) {
        if (isSource) return dx >= 0.f ? PortSide::Right : PortSide::Left;
        return dx >= 0.f ? PortSide::Left : PortSide::Right;
    }
    if (isSource) return dy >= 0.f ? PortSide::Bottom : PortSide::Top;
    return dy >= 0.f ? PortSide::Top : PortSide::Bottom;
}

const GraphNode* GraphModel::findNode(NodeId id) const {
    auto it = nodeIndex_.find(id);
    return (it != nodeIndex_.end() && it->second < nodes_.size()) ? &nodes_[it->second] : nullptr;
}

GraphNode* GraphModel::findNode(NodeId id) {
    auto it = nodeIndex_.find(id);
    return (it != nodeIndex_.end() && it->second < nodes_.size()) ? &nodes_[it->second] : nullptr;
}

const GraphEdge* GraphModel::findEdge(EdgeId id) const {
    auto it = edgeIndex_.find(id);
    return (it != edgeIndex_.end() && it->second < edges_.size()) ? &edges_[it->second] : nullptr;
}

GraphEdge* GraphModel::findEdge(EdgeId id) {
    auto it = edgeIndex_.find(id);
    return (it != edgeIndex_.end() && it->second < edges_.size()) ? &edges_[it->second] : nullptr;
}

std::vector<NodeId> GraphModel::childrenOf(NodeId parentId) const {
    std::vector<NodeId> out;
    for (const auto& n : nodes_) {
        if (n.parentId == parentId) out.push_back(n.id);
    }
    return out;
}

std::vector<EdgeId> GraphModel::edgesForNode(NodeId id) const {
    std::vector<EdgeId> out;
    for (const auto& e : edges_) {
        if (e.fromNode == id || e.toNode == id) out.push_back(e.id);
    }
    return out;
}

uint32_t GraphModel::portConnectionCount(NodeId nodeId, PortId portId) const {
    uint32_t count = 0;
    for (const auto& e : edges_) {
        if ((e.fromNode == nodeId && e.fromPort == portId) ||
            (e.toNode == nodeId && e.toPort == portId)) {
            ++count;
        }
    }
    return count;
}

bool GraphModel::isNodeVisibleInHierarchy(NodeId id) const {
    const GraphNode* n = findNode(id);
    if (!n) return false;
    NodeId pid = n->parentId;
    size_t guard = 0;
    while (pid != kInvalidNodeId && guard <= nodes_.size()) {
        const GraphNode* p = findNode(pid);
        if (!p) return true;
        if (p->collapsed) return false;
        pid = p->parentId;
        ++guard;
    }
    return true;
}

bool GraphModel::isNodeSelected(NodeId id) const {
    return std::find(selectedNodes_.begin(), selectedNodes_.end(), id) != selectedNodes_.end();
}

bool GraphModel::isEdgeSelected(EdgeId id) const {
    return std::find(selectedEdges_.begin(), selectedEdges_.end(), id) != selectedEdges_.end();
}

void GraphModel::setSelectedNodes(std::vector<NodeId> ids) {
    selectedNodes_ = std::move(ids);
    bumpGeometry();
}

void GraphModel::setSelectedEdges(std::vector<EdgeId> ids) {
    selectedEdges_ = std::move(ids);
    bumpGeometry();
}

void GraphModel::clearSelection() {
    if (selectedNodes_.empty() && selectedEdges_.empty()) return;
    selectedNodes_.clear();
    selectedEdges_.clear();
    bumpGeometry();
}

}  // namespace el::graph
