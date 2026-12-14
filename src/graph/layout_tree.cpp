// el_graph 对称树形布局：Reingold-Tilford 子树跨度测算，零重叠且父节点居中对称。
#include "el/graph/layout.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace el::graph::detail {

namespace {

struct TreeMetrics {
    std::vector<std::vector<size_t>> children;
    std::vector<float> span;
    std::vector<float> depthSize;
    std::vector<int> depth;
};

float measureSpan(const GraphModel& model, const std::vector<NodeId>& items,
                  TreeMetrics& tm, size_t u, int d, bool horiz, float nodeGap) {
    tm.depth[u] = d;
    const auto* gn = model.findNode(items[u]);
    const float selfCross = gn ? (horiz ? gn->bounds.h : gn->bounds.w) : 120.f;
    const float selfPrimary = gn ? (horiz ? gn->bounds.w : gn->bounds.h) : 80.f;
    if (static_cast<size_t>(d) >= tm.depthSize.size()) {
        tm.depthSize.resize(static_cast<size_t>(d) + 1, 0.f);
    }
    tm.depthSize[static_cast<size_t>(d)] = std::max(tm.depthSize[static_cast<size_t>(d)], selfPrimary);

    if (tm.children[u].empty()) {
        tm.span[u] = selfCross;
        return tm.span[u];
    }
    float total = 0.f;
    for (size_t i = 0; i < tm.children[u].size(); ++i) {
        if (i > 0) total += nodeGap;
        total += measureSpan(model, items, tm, tm.children[u][i], d + 1, horiz, nodeGap);
    }
    tm.span[u] = std::max(selfCross, total);
    return tm.span[u];
}

void placeSubtree(GraphModel& model, const std::vector<NodeId>& items, const TreeMetrics& tm,
                  const std::vector<float>& depthPos, size_t u, float startCross,
                  bool horiz, bool reversePrimary, float totalPrimary,
                  float ox, float oy, const LayoutOptions& opt) {
    GraphNode* gn = model.findNode(items[u]);
    if (!gn) return;
    const float w = gn->bounds.w;
    const float h = gn->bounds.h;
    const float selfCross = horiz ? h : w;
    const float cross = startCross + (tm.span[u] - selfCross) * 0.5f;
    float prim = depthPos[static_cast<size_t>(tm.depth[u])];
    if (reversePrimary) {
        prim = totalPrimary - prim - (horiz ? w : h);
    }

    if (!(opt.respectPinned && gn->pinned)) {
        gn->bounds.x = ox + (horiz ? prim : cross);
        gn->bounds.y = oy + (horiz ? cross : prim);
    }

    float childSum = 0.f;
    for (size_t i = 0; i < tm.children[u].size(); ++i) {
        if (i > 0) childSum += opt.nodeGap;
        childSum += tm.span[tm.children[u][i]];
    }
    float curCross = startCross + (tm.span[u] - childSum) * 0.5f;
    for (size_t v : tm.children[u]) {
        placeSubtree(model, items, tm, depthPos, v, curCross, horiz, reversePrimary,
                     totalPrimary, ox, oy, opt);
        curCross += tm.span[v] + opt.nodeGap;
    }
}

NodeId liftTreeToScopeChild(const GraphModel& model, NodeId id, NodeId scopeParent,
                             const std::unordered_set<NodeId>& scopeSet) {
    NodeId cur = id;
    size_t guard = 0;
    while (cur != kInvalidNodeId && guard <= model.nodes().size()) {
        if (scopeSet.count(cur)) return cur;
        const GraphNode* n = model.findNode(cur);
        if (!n || n->parentId == scopeParent) return scopeSet.count(cur) ? cur : kInvalidNodeId;
        cur = n->parentId;
        ++guard;
    }
    return kInvalidNodeId;
}

void layoutScopeTree(GraphModel& model, NodeId scopeParent, const LayoutOptions& opt,
                     Rect* outContentBounds) {
    std::vector<NodeId> items = model.childrenOf(scopeParent);
    if (items.empty()) {
        if (outContentBounds) *outContentBounds = {};
        return;
    }

    for (NodeId nid : items) {
        GraphNode* n = model.findNode(nid);
        if (!n || !n->isContainer || n->collapsed) continue;
        Rect childBox{};
        layoutScopeTree(model, nid, opt, &childBox);
        if (childBox.w > 0.f && childBox.h > 0.f && !(opt.respectPinned && n->pinned)) {
            n->bounds.w = std::max(n->minSize.w, childBox.right() + opt.containerPadding);
            n->bounds.h = std::max(n->minSize.h, childBox.bottom() + opt.containerPadding);
        }
    }

    const size_t n = items.size();
    std::unordered_map<NodeId, size_t> indexOf;
    std::unordered_set<NodeId> scopeSet;
    indexOf.reserve(n);
    scopeSet.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        indexOf[items[i]] = i;
        scopeSet.insert(items[i]);
    }

    // 构造无环生成森林（将跨容器边上提至当前作用域子节点，忽略回边与多余汇聚边）
    std::vector<std::vector<size_t>> rawAdj(n);
    std::vector<int> indeg(n, 0);
    for (const auto& ge : model.edges()) {
        const NodeId lu = liftTreeToScopeChild(model, ge.fromNode, scopeParent, scopeSet);
        const NodeId lv = liftTreeToScopeChild(model, ge.toNode, scopeParent, scopeSet);
        if (lu == kInvalidNodeId || lv == kInvalidNodeId || lu == lv) continue;
        rawAdj[indexOf[lu]].push_back(indexOf[lv]);
        ++indeg[indexOf[lv]];
    }

    TreeMetrics tm;
    tm.children.resize(n);
    tm.span.assign(n, 0.f);
    tm.depth.assign(n, 0);

    std::vector<bool> visited(n, false);
    std::vector<size_t> roots;
    for (size_t i = 0; i < n; ++i) {
        if (indeg[i] == 0) roots.push_back(i);
    }
    auto buildTree = [&](auto& self, size_t u) -> void {
        visited[u] = true;
        for (size_t v : rawAdj[u]) {
            if (!visited[v]) {
                tm.children[u].push_back(v);
                self(self, v);
            }
        }
    };
    for (size_t r : roots) {
        if (!visited[r]) buildTree(buildTree, r);
    }
    for (size_t i = 0; i < n; ++i) {
        if (!visited[i]) {
            roots.push_back(i);
            buildTree(buildTree, i);
        }
    }

    const bool horiz = (opt.direction == LayoutDirection::LR || opt.direction == LayoutDirection::RL);
    const bool reversePrimary = (opt.direction == LayoutDirection::BT || opt.direction == LayoutDirection::RL);

    for (size_t r : roots) {
        measureSpan(model, items, tm, r, 0, horiz, opt.nodeGap);
    }

    std::vector<float> depthPos(tm.depthSize.size(), 0.f);
    float totalPrimary = 0.f;
    for (size_t d = 0; d < tm.depthSize.size(); ++d) {
        depthPos[d] = totalPrimary;
        totalPrimary += tm.depthSize[d];
        if (d + 1 < tm.depthSize.size()) totalPrimary += opt.rankGap;
    }

    const float ox = (scopeParent != kInvalidNodeId) ? opt.containerPadding : 48.f;
    const float oy = (scopeParent != kInvalidNodeId) ? (opt.containerHeader + opt.containerPadding) : 48.f;
    float curCross = 0.f;
    for (size_t r : roots) {
        placeSubtree(model, items, tm, depthPos, r, curCross, horiz, reversePrimary,
                     totalPrimary, ox, oy, opt);
        curCross += tm.span[r] + opt.nodeGap;
    }

    if (outContentBounds) {
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (NodeId nid : items) {
            if (const auto* gn = model.findNode(nid)) {
                minX = std::min(minX, gn->bounds.x);
                minY = std::min(minY, gn->bounds.y);
                maxX = std::max(maxX, gn->bounds.right());
                maxY = std::max(maxY, gn->bounds.bottom());
            }
        }
        if (minX <= maxX && minY <= maxY) {
            *outContentBounds = { minX, minY, maxX - minX, maxY - minY };
        }
    }
}

}  // namespace

void computeTreeLayout(GraphModel& model, const LayoutOptions& opt) {
    layoutScopeTree(model, kInvalidNodeId, opt, nullptr);
    model.bumpGeometry();
}

}  // namespace el::graph::detail
