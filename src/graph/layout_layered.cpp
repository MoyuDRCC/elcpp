// el_graph 分层有向图自动布局（Sugiyama 算法 + 复合容器递归 + 有环破环恢复 + 端口防交叉）。
#include "el/graph/layout.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace el::graph {

namespace detail {
void computeTreeLayout(GraphModel& model, const LayoutOptions& opt);
}  // namespace detail

namespace {

NodeId liftToScopeChild(const GraphModel& model, NodeId id, NodeId scopeParent,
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

struct DirEdge {
    size_t from = 0;
    size_t to = 0;
    float portBias = 0.5f;
};

void layoutScopeLayered(GraphModel& model, NodeId scopeParent, const LayoutOptions& opt,
                        Rect* outContentBounds) {
    std::vector<NodeId> items = model.childrenOf(scopeParent);
    if (items.empty()) {
        if (outContentBounds) *outContentBounds = {};
        return;
    }

    // 先自底向上递归排版展开中的子容器，使容器自身宽高先确定
    for (NodeId nid : items) {
        GraphNode* n = model.findNode(nid);
        if (!n || !n->isContainer || n->collapsed) continue;
        Rect childBox{};
        layoutScopeLayered(model, nid, opt, &childBox);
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

    // 提取本作用域内有效有向边（自环仅记录，不推挤分层）
    std::vector<DirEdge> edges;
    for (const auto& ge : model.edges()) {
        const NodeId lu = liftToScopeChild(model, ge.fromNode, scopeParent, scopeSet);
        const NodeId lv = liftToScopeChild(model, ge.toNode, scopeParent, scopeSet);
        if (lu == kInvalidNodeId || lv == kInvalidNodeId || lu == lv) continue;
        float bias = 0.5f;
        if (const auto* fn = model.findNode(ge.fromNode)) {
            for (const auto& p : fn->ports) {
                if (p.id == ge.fromPort) {
                    bias = p.offsetRatio;
                    break;
                }
            }
        }
        edges.push_back({ indexOf[lu], indexOf[lv], bias });
    }

    // 三色 DFS 识别回边并临时反转，确保有环图也能产出无环分层
    std::vector<std::vector<size_t>> adjRaw(n);
    for (size_t ei = 0; ei < edges.size(); ++ei) {
        adjRaw[edges[ei].from].push_back(ei);
    }
    std::vector<uint8_t> color(n, 0);
    std::vector<bool> reversed(edges.size(), false);
    auto dfsCycle = [&](auto& self, size_t u) -> void {
        color[u] = 1;
        for (size_t ei : adjRaw[u]) {
            const size_t v = edges[ei].to;
            if (color[v] == 1) {
                reversed[ei] = true;
            } else if (color[v] == 0) {
                self(self, v);
            }
        }
        color[u] = 2;
    };
    for (size_t i = 0; i < n; ++i) {
        if (color[i] == 0) dfsCycle(dfsCycle, i);
    }

    std::vector<DirEdge> dagEdges = edges;
    for (size_t ei = 0; ei < dagEdges.size(); ++ei) {
        if (reversed[ei]) std::swap(dagEdges[ei].from, dagEdges[ei].to);
    }

    // Kahn 拓扑最长路径分层（保留端口偏置权重供重心法使用）
    struct WeightedNbr {
        size_t node = 0;
        float portBias = 0.5f;
    };
    std::vector<std::vector<WeightedNbr>> dagOut(n);
    std::vector<std::vector<WeightedNbr>> dagIn(n);
    std::vector<int> indeg(n, 0);
    for (const auto& de : dagEdges) {
        dagOut[de.from].push_back({ de.to, de.portBias });
        dagIn[de.to].push_back({ de.from, de.portBias });
        ++indeg[de.to];
    }

    std::vector<int> rank(n, 0);
    std::vector<size_t> queue;
    queue.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (indeg[i] == 0) queue.push_back(i);
    }
    for (size_t head = 0; head < queue.size(); ++head) {
        const size_t u = queue[head];
        for (const auto& nb : dagOut[u]) {
            rank[nb.node] = std::max(rank[nb.node], rank[u] + 1);
            if (--indeg[nb.node] == 0) queue.push_back(nb.node);
        }
    }

    int maxRank = 0;
    for (int r : rank) maxRank = std::max(maxRank, r);
    std::vector<std::vector<size_t>> layers(static_cast<size_t>(maxRank) + 1);
    for (size_t i = 0; i < n; ++i) layers[static_cast<size_t>(rank[i])].push_back(i);

    // 多轮重心法交叉最小化（结合同侧多端口偏置）
    std::vector<float> orderKey(n, 0.f);
    for (size_t l = 0; l < layers.size(); ++l) {
        for (size_t pos = 0; pos < layers[l].size(); ++pos) {
            orderKey[layers[l][pos]] = static_cast<float>(pos);
        }
    }
    for (int pass = 0; pass < 4; ++pass) {
        const bool forward = (pass % 2) == 0;
        const int start = forward ? 1 : maxRank - 1;
        const int end = forward ? maxRank + 1 : -1;
        const int step = forward ? 1 : -1;
        for (int li = start; li != end; li += step) {
            auto& layer = layers[static_cast<size_t>(li)];
            std::stable_sort(layer.begin(), layer.end(), [&](size_t a, size_t b) {
                auto score = [&](size_t u) {
                    const auto& nbrs = forward ? dagIn[u] : dagOut[u];
                    if (nbrs.empty()) return orderKey[u];
                    float sum = 0.f;
                    for (const auto& nb : nbrs) {
                        sum += orderKey[nb.node] + (nb.portBias - 0.5f) * 0.25f;
                    }
                    return sum / static_cast<float>(nbrs.size());
                };
                return score(a) < score(b);
            });
            for (size_t pos = 0; pos < layer.size(); ++pos) {
                orderKey[layer[pos]] = static_cast<float>(pos);
            }
        }
    }

    const bool horiz = (opt.direction == LayoutDirection::LR || opt.direction == LayoutDirection::RL);
    const bool reversePrimary = (opt.direction == LayoutDirection::BT || opt.direction == LayoutDirection::RL);

    std::vector<float> rankDepth(layers.size(), 0.f);
    float totalPrimary = 0.f;
    float maxCross = 0.f;
    for (size_t li = 0; li < layers.size(); ++li) {
        float maxP = 0.f;
        float sumC = 0.f;
        for (size_t idx : layers[li]) {
            const auto* gn = model.findNode(items[idx]);
            const float w = gn ? gn->bounds.w : 180.f;
            const float h = gn ? gn->bounds.h : 84.f;
            maxP = std::max(maxP, horiz ? w : h);
            sumC += (horiz ? h : w);
        }
        if (!layers[li].empty()) sumC += opt.nodeGap * static_cast<float>(layers[li].size() - 1);
        rankDepth[li] = maxP;
        totalPrimary += maxP + (li + 1 < layers.size() ? opt.rankGap : 0.f);
        maxCross = std::max(maxCross, sumC);
    }

    std::vector<Point> coords(n);
    float curPrimary = 0.f;
    for (size_t li = 0; li < layers.size(); ++li) {
        float layerCross = 0.f;
        for (size_t idx : layers[li]) {
            const auto* gn = model.findNode(items[idx]);
            layerCross += horiz ? (gn ? gn->bounds.h : 84.f) : (gn ? gn->bounds.w : 180.f);
        }
        if (!layers[li].empty()) layerCross += opt.nodeGap * static_cast<float>(layers[li].size() - 1);
        float curCross = (maxCross - layerCross) * 0.5f;

        for (size_t idx : layers[li]) {
            const auto* gn = model.findNode(items[idx]);
            const float w = gn ? gn->bounds.w : 180.f;
            const float h = gn ? gn->bounds.h : 84.f;
            float pCoord = curPrimary + (rankDepth[li] - (horiz ? w : h)) * 0.5f;
            if (reversePrimary) {
                pCoord = totalPrimary - pCoord - (horiz ? w : h);
            }
            coords[idx] = horiz ? Point{ pCoord, curCross } : Point{ curCross, pCoord };
            curCross += (horiz ? h : w) + opt.nodeGap;
        }
        curPrimary += rankDepth[li] + opt.rankGap;
    }

    const float ox = (scopeParent != kInvalidNodeId) ? opt.containerPadding : 48.f;
    const float oy = (scopeParent != kInvalidNodeId) ? (opt.containerHeader + opt.containerPadding) : 48.f;
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (size_t i = 0; i < n; ++i) {
        GraphNode* gn = model.findNode(items[i]);
        if (!gn) continue;
        if (!(opt.respectPinned && gn->pinned)) {
            gn->bounds.x = ox + coords[i].x;
            gn->bounds.y = oy + coords[i].y;
        }
        minX = std::min(minX, gn->bounds.x);
        minY = std::min(minY, gn->bounds.y);
        maxX = std::max(maxX, gn->bounds.right());
        maxY = std::max(maxY, gn->bounds.bottom());
    }
    if (outContentBounds && minX <= maxX && minY <= maxY) {
        *outContentBounds = { minX, minY, maxX - minX, maxY - minY };
    }
}

}  // namespace

void computeLayout(GraphModel& model, const LayoutOptions& opt) {
    if (opt.mode == LayoutMode::Free) return;
    if (opt.mode == LayoutMode::Tree) {
        detail::computeTreeLayout(model, opt);
        return;
    }
    layoutScopeLayered(model, kInvalidNodeId, opt, nullptr);
    model.bumpGeometry();
}

}  // namespace el::graph
