// 分层复合图布局引擎（参考 Mermaid layered.ts + compound.ts，纯数值零依赖）：
// 支持 TB/BT/LR/RL 四方向、多级嵌套 subgraph、去环反转、跨层虚拟节点与标签占位、
// 重心交叉最小化、非重叠坐标拉直、端口分散与自环外扩。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <queue>
#include <unordered_set>

namespace el::mermaid::detail {

int GraphIR::ensureNode(const std::wstring& id, int currentCluster) {
    auto it = idToIndex.find(id);
    if (it != idToIndex.end()) {
        GraphNode& existing = nodes[static_cast<size_t>(it->second)];
        if (existing.parentCluster < 0 && currentCluster >= 0 && it->second != currentCluster) {
            existing.parentCluster = currentCluster;
        }
        return it->second;
    }
    const int idx = static_cast<int>(nodes.size());
    GraphNode n;
    n.id = id;
    n.labelText = id;
    n.parentCluster = currentCluster;
    nodes.push_back(std::move(n));
    idToIndex[id] = idx;
    return idx;
}

void GraphIR::applyClassDefs() {
    for (auto& n : nodes) {
        for (const auto& cls : n.cssClasses) {
            auto it = classDefs.find(cls);
            if (it == classDefs.end()) continue;
            const StyleClass& sc = it->second;
            if (n.fill.a() == 0 && sc.fill.a() != 0) n.fill = sc.fill;
            if (n.stroke.a() == 0 && sc.stroke.a() != 0) n.stroke = sc.stroke;
            if (n.textColor.a() == 0 && sc.color.a() != 0) n.textColor = sc.color;
            if (n.strokeWidth <= 0.f && sc.strokeWidth > 0.f) n.strokeWidth = sc.strokeWidth;
            if (sc.strokeDashed) n.strokeDashed = true;
        }
    }
}

void measureGraphNodesAndEdges(GraphIR& g, const CompileOptions& opt, size_t* outFormulas) {
    FontSpec baseFont = opt.uiFont;
    if (!baseFont.family) baseFont.family = L"Microsoft YaHei UI";
    baseFont.size = opt.baseFontSize > 0.f ? opt.baseFontSize : 13.f;

    FontSpec smallFont = baseFont;
    smallFont.size = std::max(10.5f, baseFont.size * 0.88f);

    FontSpec titleFont = baseFont;
    titleFont.weight = 600;

    size_t formulaTotal = 0;

    for (auto& n : g.nodes) {
        if (n.isCluster) {
            n.label = buildRichLabel(n.labelText, titleFont, kInfinity, opt.shaper);
            formulaTotal += n.label.formulaCount;
            n.padX = 22.f;
            n.padBottom = 20.f;
            n.padTop = n.label.empty() ? 22.f : (n.label.height + 26.f);
            n.minW = n.label.empty() ? 80.f : (n.label.width + n.padX * 2.f + 8.f);
            continue;
        }

        if (n.shape == NodeShape::StateStart) {
            n.w = 22.f;
            n.h = 22.f;
            continue;
        }
        if (n.shape == NodeShape::StateEnd) {
            n.w = 26.f;
            n.h = 26.f;
            continue;
        }
        if (n.shape == NodeShape::ForkJoin) {
            const bool horiz = (g.direction == FlowDir::LR || g.direction == FlowDir::RL);
            n.w = horiz ? 10.f : 86.f;
            n.h = horiz ? 86.f : 10.f;
            continue;
        }
        if (n.shape == NodeShape::ClassBox) {
            std::wstring headStr;
            if (!n.stereotype.empty()) {
                headStr = n.stereotype + L"\n**" + n.labelText + L"**";
            } else {
                headStr = L"**" + n.labelText + L"**";
            }
            n.label = buildRichLabel(headStr, baseFont, opt.wrappingWidth, opt.shaper);
            formulaTotal += n.label.formulaCount;

            float maxW = std::max(110.f, n.label.width + 28.f);
            n.headerH = std::max(34.f, n.label.height + 16.f);

            n.attrLabels.clear();
            n.section1H = 0.f;
            for (const auto& a : n.classAttrs) {
                RichLabel rl = buildRichLabel(a, smallFont, opt.wrappingWidth * 1.25f, opt.shaper);
                formulaTotal += rl.formulaCount;
                maxW = std::max(maxW, rl.width + 24.f);
                n.section1H += rl.height + 5.f;
                n.attrLabels.push_back(std::move(rl));
            }
            if (!n.attrLabels.empty()) n.section1H += 10.f;

            n.methodLabels.clear();
            n.section2H = 0.f;
            for (const auto& m : n.classMethods) {
                RichLabel rl = buildRichLabel(m, smallFont, opt.wrappingWidth * 1.25f, opt.shaper);
                formulaTotal += rl.formulaCount;
                maxW = std::max(maxW, rl.width + 24.f);
                n.section2H += rl.height + 5.f;
                n.methodLabels.push_back(std::move(rl));
            }
            if (!n.methodLabels.empty()) n.section2H += 10.f;

            n.w = maxW;
            n.h = n.headerH + n.section1H + n.section2H;
            continue;
        }
        if (n.shape == NodeShape::ErEntityBox) {
            n.label = buildRichLabel(L"**" + n.labelText + L"**", baseFont, opt.wrappingWidth, opt.shaper);
            formulaTotal += n.label.formulaCount;
            n.headerH = std::max(32.f, n.label.height + 14.f);

            float c0 = 42.f, c1 = 56.f, c2 = 0.f;
            for (const auto& r : n.erRows) {
                RichLabel t0 = buildRichLabel(r.type, smallFont, 120.f, opt.shaper);
                RichLabel t1 = buildRichLabel(r.name, smallFont, 160.f, opt.shaper);
                RichLabel t2 = buildRichLabel(r.keyTag, smallFont, 60.f, opt.shaper);
                c0 = std::max(c0, t0.width + 14.f);
                c1 = std::max(c1, t1.width + 14.f);
                if (!r.keyTag.empty()) c2 = std::max(c2, t2.width + 14.f);
            }
            n.erColW[0] = c0;
            n.erColW[1] = c1;
            n.erColW[2] = c2;
            const float tableW = c0 + c1 + c2;
            n.w = std::max(std::max(108.f, n.label.width + 28.f), tableW + 8.f);
            const float rowH = std::max(22.f, smallFont.size * 1.65f);
            n.section1H = static_cast<float>(n.erRows.size()) * rowH;
            n.h = n.headerH + n.section1H + (n.erRows.empty() ? 0.f : 4.f);
            continue;
        }

        // 常规 Flowchart / State / Note 节点
        n.label = buildRichLabel(n.labelText, baseFont, opt.wrappingWidth, opt.shaper);
        formulaTotal += n.label.formulaCount;

        const float lw = std::max(24.f, n.label.width);
        const float lh = std::max(18.f, n.label.height);
        const float padX = 28.f;
        const float padY = 18.f;

        switch (n.shape) {
        case NodeShape::Diamond: {
            // 菱形内接矩形满足 w/2 + h/2 覆盖，保证文本完全落在菱形内部
            const float bw = lw + 22.f;
            const float bh = lh + 16.f;
            n.w = std::max(64.f, bw + bh * 0.72f);
            n.h = std::max(54.f, bh + bw * 0.42f);
            break;
        }
        case NodeShape::Circle:
        case NodeShape::DoubleCircle: {
            const float diag = std::sqrt(lw * lw + lh * lh) + (n.shape == NodeShape::DoubleCircle ? 26.f : 18.f);
            const float d = std::max(46.f, diag);
            n.w = d;
            n.h = d;
            break;
        }
        case NodeShape::Hexagon:
            n.w = lw + padX + lh * 0.55f + 10.f;
            n.h = std::max(38.f, lh + padY);
            break;
        case NodeShape::Stadium:
            n.h = std::max(38.f, lh + padY);
            n.w = std::max(n.h + 24.f, lw + n.h * 0.65f + 16.f);
            break;
        case NodeShape::Cylinder:
            n.w = std::max(68.f, lw + padX);
            n.h = std::max(48.f, lh + padY + 18.f);
            break;
        case NodeShape::Subroutine:
            n.w = std::max(72.f, lw + padX + 18.f);
            n.h = std::max(38.f, lh + padY);
            break;
        case NodeShape::Parallelogram:
        case NodeShape::ParallelogramAlt:
        case NodeShape::Trapezoid:
        case NodeShape::TrapezoidAlt:
        case NodeShape::Asymmetric:
            n.w = std::max(72.f, lw + padX + 22.f);
            n.h = std::max(38.f, lh + padY);
            break;
        default:
            n.w = std::max(64.f, lw + padX);
            n.h = std::max(38.f, lh + padY);
            break;
        }
    }

    for (auto& e : g.edges) {
        if (!e.labelText.empty()) {
            e.label = buildRichLabel(e.labelText, smallFont, opt.wrappingWidth * 0.85f, opt.shaper);
            formulaTotal += e.label.formulaCount;
        }
    }

    if (outFormulas) *outFormulas = formulaTotal;
}

namespace {

// 局部平图 Sugiyama 节点与边
struct FlatNode {
    int origNodeIdx = -1;     // >=0 为真实图节点/子图，-1 为跨层虚拟/标签节点
    int origEdgeIdx = -1;     // 虚拟节点归属的平图边下标
    bool isLabel = false;
    float w = 0.f;            // 规范 TB 坐标系下的横轴宽
    float h = 0.f;            // 规范 TB 坐标系下的流向高
    int rank = 0;
    int order = 0;
    float x = 0.f;            // 中心 X（规范 TB 坐标）
    float y = 0.f;            // 中心 Y（规范 TB 坐标）
};

struct FlatEdge {
    int u = -1;               // 局部节点下标
    int v = -1;
    int origEdgeIdx = -1;     // 对应 GraphIR::edges 下标（-1 表示抬升代理边）
    int minlen = 1;
    bool reversed = false;
    float labelW = 0.f;       // 规范 TB 坐标下标签宽高
    float labelH = 0.f;
    std::vector<int> chain;   // u -> dummy... -> v 的完整节点链（含虚拟节点）
    int labelNode = -1;
};

struct FlatResult {
    float width = 0.f;
    float height = 0.f;
    std::vector<Point> nodeCenters;  // 旋转回目标方向后的中心坐标（左上角从 (0,0) 起）
    // 同层直接边的路由点（已在目标方向下）
    std::unordered_map<int, std::vector<RoutePoint>> edgeRoutes;
    std::unordered_map<int, Point> edgeLabels;
};

// 规范 TB 布局核心（Sugiyama 6 步）
FlatResult runFlatSugiyama(const std::vector<Size>& itemSizes,
                           const std::vector<FlatEdge>& rawEdges,
                           FlowDir dir, float nodeSep, float rankSep) {
    FlatResult res;
    const int nOrig = static_cast<int>(itemSizes.size());
    if (nOrig == 0) return res;

    const bool sideways = (dir == FlowDir::LR || dir == FlowDir::RL);

    std::vector<FlatNode> fnodes;
    fnodes.reserve(static_cast<size_t>(nOrig) * 2);
    for (int i = 0; i < nOrig; ++i) {
        FlatNode fn;
        fn.origNodeIdx = i;
        fn.w = sideways ? itemSizes[i].h : itemSizes[i].w;
        fn.h = sideways ? itemSizes[i].w : itemSizes[i].h;
        fn.order = i;
        fnodes.push_back(fn);
    }

    // 1. 过滤自环，构造工作边
    std::vector<FlatEdge> fedges;
    fedges.reserve(rawEdges.size());
    for (const auto& re : rawEdges) {
        if (re.u < 0 || re.v < 0 || re.u >= nOrig || re.v >= nOrig || re.u == re.v) continue;
        FlatEdge fe = re;
        if (sideways) {
            std::swap(fe.labelW, fe.labelH);
        }
        fedges.push_back(std::move(fe));
    }

    // 2. DFS 去环（反转回边，保持声明序稳定）
    {
        std::vector<std::vector<int>> adj(nOrig);
        for (int ei = 0; ei < static_cast<int>(fedges.size()); ++ei) {
            adj[fedges[ei].u].push_back(ei);
        }
        std::vector<uint8_t> color(nOrig, 0);  // 0=unvisited, 1=visiting, 2=done
        auto dfs = [&](auto&& self, int u) -> void {
            color[u] = 1;
            for (int ei : adj[u]) {
                int v = fedges[ei].v;
                if (color[v] == 1) {
                    fedges[ei].reversed = true;
                    std::swap(fedges[ei].u, fedges[ei].v);
                } else if (color[v] == 0) {
                    self(self, v);
                }
            }
            color[u] = 2;
        };
        for (int i = 0; i < nOrig; ++i) {
            if (color[i] == 0) dfs(dfs, i);
        }
    }

    // 3. 最长路径分层（Kahn 拓扑 + 反向拉紧减少跨层边长度）
    {
        std::vector<std::vector<int>> outAdj(nOrig), inAdj(nOrig);
        std::vector<int> indeg(nOrig, 0);
        for (int ei = 0; ei < static_cast<int>(fedges.size()); ++ei) {
            outAdj[fedges[ei].u].push_back(ei);
            inAdj[fedges[ei].v].push_back(ei);
            indeg[fedges[ei].v]++;
        }
        std::queue<int> q;
        for (int i = 0; i < nOrig; ++i) {
            if (indeg[i] == 0) q.push(i);
        }
        std::vector<int> topo;
        topo.reserve(nOrig);
        while (!q.empty()) {
            int u = q.front();
            q.pop();
            topo.push_back(u);
            for (int ei : outAdj[u]) {
                int v = fedges[ei].v;
                const int need = fnodes[u].rank + std::max(1, fedges[ei].minlen);
                if (need > fnodes[v].rank) fnodes[v].rank = need;
                if (--indeg[v] == 0) q.push(v);
            }
        }
        // 拉紧无入边/低入度节点使其靠近后继，减少长跨度空边
        for (int idx = static_cast<int>(topo.size()) - 1; idx >= 0; --idx) {
            int u = topo[idx];
            if (outAdj[u].empty()) continue;
            int minSuccRank = 1000000;
            for (int ei : outAdj[u]) {
                int cand = fnodes[fedges[ei].v].rank - std::max(1, fedges[ei].minlen);
                if (cand < minSuccRank) minSuccRank = cand;
            }
            if (inAdj[u].empty() && minSuccRank > fnodes[u].rank && minSuccRank < 1000000) {
                fnodes[u].rank = minSuccRank;
            }
        }
        // 若存在带标签的 1 跨度边，统一将所有 rank 乘以 2 给标签留出专属中间层（当且仅当图有边标签时）
        bool anyLabel = false;
        for (const auto& fe : fedges) {
            if (fe.labelW > 0.f && fe.labelH > 0.f) {
                anyLabel = true;
                break;
            }
        }
        if (anyLabel) {
            for (int i = 0; i < nOrig; ++i) fnodes[i].rank *= 2;
        }
    }

    int maxRank = 0;
    for (int i = 0; i < nOrig; ++i) maxRank = std::max(maxRank, fnodes[i].rank);

    // 4. 插入跨层虚拟节点（含边标签占位虚拟节点）
    struct SegEdge { int u, v; };
    std::vector<SegEdge> segEdges;
    for (int ei = 0; ei < static_cast<int>(fedges.size()); ++ei) {
        auto& fe = fedges[ei];
        const int r0 = fnodes[fe.u].rank;
        const int r1 = fnodes[fe.v].rank;
        fe.chain.clear();
        fe.chain.push_back(fe.u);
        const int span = r1 - r0;
        const int labelRank = (fe.labelW > 0.f && span >= 2) ? (r0 + span / 2) : -1;
        int prev = fe.u;
        for (int r = r0 + 1; r < r1; ++r) {
            FlatNode dn;
            dn.origNodeIdx = -1;
            dn.origEdgeIdx = ei;
            dn.rank = r;
            if (r == labelRank) {
                dn.isLabel = true;
                dn.w = fe.labelW + 14.f;
                dn.h = fe.labelH + 6.f;
                fe.labelNode = static_cast<int>(fnodes.size());
            } else {
                dn.w = 6.f;
                dn.h = 4.f;
            }
            const int dIdx = static_cast<int>(fnodes.size());
            fnodes.push_back(dn);
            segEdges.push_back({ prev, dIdx });
            fe.chain.push_back(dIdx);
            prev = dIdx;
        }
        segEdges.push_back({ prev, fe.v });
        fe.chain.push_back(fe.v);
    }

    const int nAll = static_cast<int>(fnodes.size());
    std::vector<std::vector<int>> layers(static_cast<size_t>(maxRank + 1));
    for (int i = 0; i < nAll; ++i) {
        fnodes[i].order = static_cast<int>(layers[fnodes[i].rank].size());
        layers[fnodes[i].rank].push_back(i);
    }

    std::vector<std::vector<int>> upN(nAll), downN(nAll);
    for (const auto& se : segEdges) {
        downN[se.u].push_back(se.v);
        upN[se.v].push_back(se.u);
    }

    // 5. 重心法交叉最小化（上下交替扫掠 + 局部相邻交换）
    const int sweeps = (nAll > 240) ? 6 : 14;
    std::vector<float> bary(nAll, 0.f);

    auto reorderLayer = [&](int r, bool useUp) {
        auto& layer = layers[r];
        if (layer.size() <= 1) return;
        for (size_t pos = 0; pos < layer.size(); ++pos) {
            int u = layer[pos];
            const auto& nbrs = useUp ? upN[u] : downN[u];
            if (nbrs.empty()) {
                bary[u] = static_cast<float>(pos);
            } else {
                float sum = 0.f;
                for (int v : nbrs) sum += static_cast<float>(fnodes[v].order);
                bary[u] = sum / static_cast<float>(nbrs.size());
            }
        }
        std::stable_sort(layer.begin(), layer.end(), [&](int a, int b) {
            if (std::fabs(bary[a] - bary[b]) > 1e-4f) return bary[a] < bary[b];
            return fnodes[a].order < fnodes[b].order;
        });
        for (size_t pos = 0; pos < layer.size(); ++pos) {
            fnodes[layer[pos]].order = static_cast<int>(pos);
        }
    };

    for (int s = 0; s < sweeps; ++s) {
        for (int r = 1; r <= maxRank; ++r) reorderLayer(r, true);
        for (int r = maxRank - 1; r >= 0; --r) reorderLayer(r, false);
    }

    // 6. X/Y 坐标分配：先按层居中排布，再做迭代中值拉直 + 非重叠推挤
    const float dummySep = std::max(16.f, nodeSep * 0.45f);
    auto sepBetween = [&](int a, int b) -> float {
        return (fnodes[a].origNodeIdx < 0 && fnodes[b].origNodeIdx < 0 &&
                !fnodes[a].isLabel && !fnodes[b].isLabel)
                   ? dummySep
                   : nodeSep;
    };

    for (int r = 0; r <= maxRank; ++r) {
        auto& layer = layers[r];
        if (layer.empty()) continue;
        float curX = 0.f;
        for (size_t i = 0; i < layer.size(); ++i) {
            int u = layer[i];
            if (i > 0) curX += sepBetween(layer[i - 1], u);
            fnodes[u].x = curX + fnodes[u].w * 0.5f;
            curX += fnodes[u].w;
        }
        const float shift = -curX * 0.5f;
        for (int u : layer) fnodes[u].x += shift;
    }

    // 迭代拉直（向下 + 向上拉向邻居均值，同时严格保持同层无重叠）
    auto packLayer = [&](std::vector<int>& layer) {
        if (layer.size() <= 1) return;
        // 从左向右消除重叠
        for (size_t i = 1; i < layer.size(); ++i) {
            int prev = layer[i - 1];
            int cur = layer[i];
            const float minX = fnodes[prev].x + (fnodes[prev].w + fnodes[cur].w) * 0.5f + sepBetween(prev, cur);
            if (fnodes[cur].x < minX) fnodes[cur].x = minX;
        }
        // 轻微回拉居中，防止向右漂移
        float leftEdge = fnodes[layer.front()].x - fnodes[layer.front()].w * 0.5f;
        float rightEdge = fnodes[layer.back()].x + fnodes[layer.back()].w * 0.5f;
        float mid = (leftEdge + rightEdge) * 0.5f;
        if (std::fabs(mid) > 80.f) {
            const float corr = -mid * 0.25f;
            for (int u : layer) fnodes[u].x += corr;
        }
    };

    for (int iter = 0; iter < 8; ++iter) {
        for (int r = 1; r <= maxRank; ++r) {
            for (int u : layers[r]) {
                if (upN[u].empty()) continue;
                float sum = 0.f;
                for (int p : upN[u]) sum += fnodes[p].x;
                fnodes[u].x = fnodes[u].x * 0.35f + (sum / static_cast<float>(upN[u].size())) * 0.65f;
            }
            packLayer(layers[r]);
        }
        for (int r = maxRank - 1; r >= 0; --r) {
            for (int u : layers[r]) {
                if (downN[u].empty()) continue;
                float sum = 0.f;
                for (int c : downN[u]) sum += fnodes[c].x;
                fnodes[u].x = fnodes[u].x * 0.35f + (sum / static_cast<float>(downN[u].size())) * 0.65f;
            }
            packLayer(layers[r]);
        }
    }

    // 7. Y 坐标分配：每层取真实最大高度，纯虚拟层使用紧凑层距
    float curY = 0.f;
    for (int r = 0; r <= maxRank; ++r) {
        auto& layer = layers[r];
        if (layer.empty()) continue;
        float maxH = 0.f;
        bool hasReal = false;
        bool hasLabel = false;
        for (int u : layer) {
            maxH = std::max(maxH, fnodes[u].h);
            if (fnodes[u].origNodeIdx >= 0) hasReal = true;
            if (fnodes[u].isLabel) hasLabel = true;
        }
        if (r > 0) {
            const float gap = (!hasReal && !hasLabel)
                                  ? std::max(14.f, rankSep * 0.35f)
                                  : (!hasReal && hasLabel) ? std::max(18.f, rankSep * 0.48f) : rankSep;
            curY += gap;
        }
        const float cy = curY + maxH * 0.5f;
        for (int u : layer) fnodes[u].y = cy;
        curY += maxH;
    }

    // 计算 TB 包围盒并归一到 (0, 0) 起
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (int i = 0; i < nAll; ++i) {
        minX = std::min(minX, fnodes[i].x - fnodes[i].w * 0.5f);
        maxX = std::max(maxX, fnodes[i].x + fnodes[i].w * 0.5f);
        minY = std::min(minY, fnodes[i].y - fnodes[i].h * 0.5f);
        maxY = std::max(maxY, fnodes[i].y + fnodes[i].h * 0.5f);
    }
    if (minX > maxX) {
        minX = maxX = minY = maxY = 0.f;
    }
    const float tbW = maxX - minX;
    const float tbH = maxY - minY;
    for (int i = 0; i < nAll; ++i) {
        fnodes[i].x -= minX;
        fnodes[i].y -= minY;
    }

    // 端口分散：按目标 X 排序，将共享同一节点侧边的多条边均匀错开
    std::vector<std::vector<int>> outEdgesOf(nOrig), inEdgesOf(nOrig);
    for (int ei = 0; ei < static_cast<int>(fedges.size()); ++ei) {
        outEdgesOf[fedges[ei].u].push_back(ei);
        inEdgesOf[fedges[ei].v].push_back(ei);
    }
    std::vector<float> tailOff(fedges.size(), 0.f);
    std::vector<float> headOff(fedges.size(), 0.f);
    for (int u = 0; u < nOrig; ++u) {
        auto& outs = outEdgesOf[u];
        if (outs.size() > 1) {
            std::sort(outs.begin(), outs.end(), [&](int a, int b) {
                int na = fedges[a].chain.size() > 1 ? fedges[a].chain[1] : fedges[a].v;
                int nb = fedges[b].chain.size() > 1 ? fedges[b].chain[1] : fedges[b].v;
                return fnodes[na].x < fnodes[nb].x;
            });
            const float span = std::max(0.f, fnodes[u].w - 24.f);
            const float step = std::min(18.f, span / static_cast<float>(outs.size()));
            const float start = -step * static_cast<float>(outs.size() - 1) * 0.5f;
            for (size_t k = 0; k < outs.size(); ++k) {
                tailOff[outs[k]] = start + step * static_cast<float>(k);
            }
        }
        auto& ins = inEdgesOf[u];
        if (ins.size() > 1) {
            std::sort(ins.begin(), ins.end(), [&](int a, int b) {
                const auto& ca = fedges[a].chain;
                const auto& cb = fedges[b].chain;
                int pa = ca.size() > 1 ? ca[ca.size() - 2] : fedges[a].u;
                int pb = cb.size() > 1 ? cb[cb.size() - 2] : fedges[b].u;
                return fnodes[pa].x < fnodes[pb].x;
            });
            const float span = std::max(0.f, fnodes[u].w - 24.f);
            const float step = std::min(18.f, span / static_cast<float>(ins.size()));
            const float start = -step * static_cast<float>(ins.size() - 1) * 0.5f;
            for (size_t k = 0; k < ins.size(); ++k) {
                headOff[ins[k]] = start + step * static_cast<float>(k);
            }
        }
    }

    // 坐标方向映射函数（TB -> TB / BT / LR / RL）
    auto mapPoint = [&](float x, float y) -> Point {
        switch (dir) {
        case FlowDir::BT: return { x, tbH - y };
        case FlowDir::LR: return { y, x };
        case FlowDir::RL: return { tbH - y, x };
        case FlowDir::TB:
        default:          return { x, y };
        }
    };

    res.width = sideways ? tbH : tbW;
    res.height = sideways ? tbW : tbH;
    res.nodeCenters.resize(nOrig);
    for (int i = 0; i < nOrig; ++i) {
        res.nodeCenters[i] = mapPoint(fnodes[i].x, fnodes[i].y);
    }

    // 生成同层边的路由点
    const uint8_t flowAxis = sideways ? 1 : 0;
    for (int ei = 0; ei < static_cast<int>(fedges.size()); ++ei) {
        const auto& fe = fedges[ei];
        if (fe.origEdgeIdx < 0) continue;

        std::vector<RoutePoint> pts;
        const auto& uNode = fnodes[fe.u];
        const auto& vNode = fnodes[fe.v];

        Point pStart = mapPoint(uNode.x + tailOff[ei], uNode.y + uNode.h * 0.5f);
        pts.push_back({ pStart.x, pStart.y, flowAxis });

        for (size_t k = 1; k + 1 < fe.chain.size(); ++k) {
            const auto& dn = fnodes[fe.chain[k]];
            Point mp = mapPoint(dn.x, dn.y);
            pts.push_back({ mp.x, mp.y, flowAxis });
        }

        Point pEnd = mapPoint(vNode.x + headOff[ei], vNode.y - vNode.h * 0.5f);
        pts.push_back({ pEnd.x, pEnd.y, flowAxis });

        if (fe.reversed) {
            std::reverse(pts.begin(), pts.end());
        }

        res.edgeRoutes[fe.origEdgeIdx] = std::move(pts);

        if (fe.labelNode >= 0) {
            Point lp = mapPoint(fnodes[fe.labelNode].x, fnodes[fe.labelNode].y);
            res.edgeLabels[fe.origEdgeIdx] = lp;
        } else if (fe.labelW > 0.f) {
            Point lp = mapPoint((uNode.x + tailOff[ei] + vNode.x + headOff[ei]) * 0.5f,
                                (uNode.y + uNode.h * 0.5f + vNode.y - vNode.h * 0.5f) * 0.5f);
            res.edgeLabels[fe.origEdgeIdx] = lp;
        }
    }

    return res;
}

// 查找节点在目标容器 (parentCluster) 下的直接子代表索引；不在该容器内返回 -1
int directChildInCluster(const GraphIR& g, int nodeIdx, int targetCluster) {
    int cur = nodeIdx;
    int guard = 0;
    while (cur >= 0 && guard++ < 32) {
        int p = g.nodes[cur].parentCluster;
        if (p == targetCluster) return cur;
        cur = p;
    }
    return -1;
}

void shiftSubtree(GraphIR& g, int clusterIdx, float dx, float dy) {
    for (int i = 0; i < static_cast<int>(g.nodes.size()); ++i) {
        if (i == clusterIdx) continue;
        // 检查是否是 clusterIdx 的后代
        int p = g.nodes[i].parentCluster;
        int guard = 0;
        while (p >= 0 && guard++ < 32) {
            if (p == clusterIdx) {
                g.nodes[i].x += dx;
                g.nodes[i].y += dy;
                break;
            }
            p = g.nodes[p].parentCluster;
        }
    }
}

void shiftSubtreeRoutes(GraphIR& g, int clusterIdx, float dx, float dy,
                        std::unordered_map<int, std::vector<RoutePoint>>& allRoutes,
                        std::unordered_map<int, Point>& allLabels) {
    auto isDesc = [&](int idx) -> bool {
        int p = g.nodes[idx].parentCluster;
        int guard = 0;
        while (p >= 0 && guard++ < 32) {
            if (p == clusterIdx) return true;
            p = g.nodes[p].parentCluster;
        }
        return false;
    };
    for (auto& kv : allRoutes) {
        const auto& e = g.edges[kv.first];
        if (isDesc(e.src) && isDesc(e.dst)) {
            for (auto& pt : kv.second) {
                pt.x += dx;
                pt.y += dy;
            }
            auto lit = allLabels.find(kv.first);
            if (lit != allLabels.end()) {
                lit->second.x += dx;
                lit->second.y += dy;
            }
        }
    }
}

void layoutClusterRecursive(GraphIR& g, int clusterIdx, FlowDir inheritedDir,
                            const CompileOptions& opt, int depth,
                            std::unordered_map<int, std::vector<RoutePoint>>& allRoutes,
                            std::unordered_map<int, Point>& allLabels) {
    FlowDir dir = inheritedDir;
    if (clusterIdx >= 0 && g.nodes[clusterIdx].hasDirOverride) {
        dir = g.nodes[clusterIdx].dirOverride;
    }

    // 收集本层直接子节点（普通节点 + 直接子图）
    std::vector<int> members;
    for (int i = 0; i < static_cast<int>(g.nodes.size()); ++i) {
        if (g.nodes[i].parentCluster == clusterIdx) {
            members.push_back(i);
        }
    }

    // 先递归布局所有直接子图，获取子图真实尺寸
    if (depth < opt.maxSubgraphDepth) {
        for (int m : members) {
            if (g.nodes[m].isCluster) {
                layoutClusterRecursive(g, m, dir, opt, depth + 1, allRoutes, allLabels);
            }
        }
    }

    if (members.empty()) {
        if (clusterIdx >= 0) {
            g.nodes[clusterIdx].w = std::max(100.f, g.nodes[clusterIdx].minW);
            g.nodes[clusterIdx].h = std::max(60.f, g.nodes[clusterIdx].padTop + g.nodes[clusterIdx].padBottom);
        }
        return;
    }

    std::unordered_map<int, int> globalToLocal;
    std::vector<Size> itemSizes;
    itemSizes.reserve(members.size());
    for (size_t i = 0; i < members.size(); ++i) {
        int gi = members[i];
        globalToLocal[gi] = static_cast<int>(i);
        itemSizes.push_back({ g.nodes[gi].w, g.nodes[gi].h });
    }

    // 收集本层边（包括子图内节点跨子图边界抬升到本层的代理边）
    std::vector<FlatEdge> flatEdges;
    for (int ei = 0; ei < static_cast<int>(g.edges.size()); ++ei) {
        const auto& e = g.edges[ei];
        if (e.src < 0 || e.dst < 0) continue;
        int repU = directChildInCluster(g, e.src, clusterIdx);
        int repV = directChildInCluster(g, e.dst, clusterIdx);
        if (repU < 0 || repV < 0 || repU == repV) continue;

        auto itu = globalToLocal.find(repU);
        auto itv = globalToLocal.find(repV);
        if (itu == globalToLocal.end() || itv == globalToLocal.end()) continue;

        const bool isDirectSameLevel = (repU == e.src && repV == e.dst);
        FlatEdge fe;
        fe.u = itu->second;
        fe.v = itv->second;
        fe.origEdgeIdx = isDirectSameLevel ? ei : -1;
        fe.minlen = std::max(1, e.minlen);
        if (isDirectSameLevel && !e.label.empty()) {
            fe.labelW = e.label.width;
            fe.labelH = e.label.height;
        }
        flatEdges.push_back(std::move(fe));
    }

    FlatResult fres = runFlatSugiyama(itemSizes, flatEdges, dir, opt.nodeSpacing, opt.rankSpacing);

    float offX = 0.f, offY = 0.f;
    if (clusterIdx >= 0) {
        auto& cl = g.nodes[clusterIdx];
        const float innerW = std::max(fres.width, cl.minW - cl.padX * 2.f);
        const float extraX = (innerW - fres.width) * 0.5f;
        cl.w = innerW + cl.padX * 2.f;
        cl.h = fres.height + cl.padTop + cl.padBottom;
        cl.x = cl.w * 0.5f;
        cl.y = cl.h * 0.5f;
        offX = cl.padX + extraX;
        offY = cl.padTop;
    } else {
        g.width = fres.width;
        g.height = fres.height;
    }

    // 写回本层节点坐标；若是子图，则平移子图内全部后代节点与边
    for (size_t i = 0; i < members.size(); ++i) {
        int gi = members[i];
        const float nx = fres.nodeCenters[i].x + offX;
        const float ny = fres.nodeCenters[i].y + offY;
        if (g.nodes[gi].isCluster) {
            const float dx = nx - g.nodes[gi].x;
            const float dy = ny - g.nodes[gi].y;
            g.nodes[gi].x = nx;
            g.nodes[gi].y = ny;
            shiftSubtree(g, gi, dx, dy);
            shiftSubtreeRoutes(g, gi, dx, dy, allRoutes, allLabels);
        } else {
            g.nodes[gi].x = nx;
            g.nodes[gi].y = ny;
        }
    }

    for (auto& kv : fres.edgeRoutes) {
        for (auto& pt : kv.second) {
            pt.x += offX;
            pt.y += offY;
        }
        allRoutes[kv.first] = std::move(kv.second);
    }
    for (auto& kv : fres.edgeLabels) {
        allLabels[kv.first] = { kv.second.x + offX, kv.second.y + offY };
    }
}

}  // namespace

void layoutGraphCompound(GraphIR& g, const CompileOptions& opt) {
    if (g.nodes.empty()) {
        g.width = 0.f;
        g.height = 0.f;
        return;
    }

    std::unordered_map<int, std::vector<RoutePoint>> allRoutes;
    std::unordered_map<int, Point> allLabels;

    layoutClusterRecursive(g, -1, g.direction, opt, 0, allRoutes, allLabels);

    const bool sideways = (g.direction == FlowDir::LR || g.direction == FlowDir::RL);
    const uint8_t flowAxis = sideways ? 1 : 0;

    // 处理自环和跨子图边
    std::unordered_map<int, int> selfLoopCount;
    for (int ei = 0; ei < static_cast<int>(g.edges.size()); ++ei) {
        auto& e = g.edges[ei];
        if (e.src < 0 || e.dst < 0) continue;

        if (e.src == e.dst) {
            const auto& n = g.nodes[e.src];
            const int k = selfLoopCount[e.src]++;
            const float reach = 26.f + static_cast<float>(k) * 24.f;
            const float span = std::clamp(std::min(n.w, n.h) * 0.34f, 12.f, 26.f);
            if (!sideways) {
                const float rx = n.x + n.w * 0.5f;
                e.route = {
                    { rx, n.y - span * 0.5f, 1 },
                    { rx + reach, n.y - span * 0.5f, 1 },
                    { rx + reach, n.y + span * 0.5f, 1 },
                    { rx, n.y + span * 0.5f, 1 },
                };
                e.labelPos = { rx + reach + e.label.width * 0.5f + 8.f, n.y };
            } else {
                const float by = n.y + n.h * 0.5f;
                e.route = {
                    { n.x - span * 0.5f, by, 0 },
                    { n.x - span * 0.5f, by + reach, 0 },
                    { n.x + span * 0.5f, by + reach, 0 },
                    { n.x + span * 0.5f, by, 0 },
                };
                e.labelPos = { n.x, by + reach + e.label.height * 0.5f + 8.f };
            }
            continue;
        }

        auto rit = allRoutes.find(ei);
        if (rit != allRoutes.end()) {
            e.route = std::move(rit->second);
            auto lit = allLabels.find(ei);
            if (lit != allLabels.end()) {
                e.labelPos = lit->second;
            } else if (e.route.size() >= 2) {
                const auto& a = e.route[e.route.size() / 2 - 1];
                const auto& b = e.route[e.route.size() / 2];
                e.labelPos = { (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f };
            }
        } else {
            // 跨子图边：基于源/目标实际中心构造干净的三段正交 S-弯路由
            const auto& u = g.nodes[e.src];
            const auto& v = g.nodes[e.dst];
            const float dx = v.x - u.x;
            const float dy = v.y - u.y;
            if (!sideways) {
                const float sy = dy >= 0.f ? (u.y + u.h * 0.5f) : (u.y - u.h * 0.5f);
                const float ty = dy >= 0.f ? (v.y - v.h * 0.5f) : (v.y + v.h * 0.5f);
                const float my = (sy + ty) * 0.5f;
                e.route = {
                    { u.x, sy, flowAxis },
                    { u.x, my, flowAxis },
                    { v.x, my, flowAxis },
                    { v.x, ty, flowAxis },
                };
                e.labelPos = { (u.x + v.x) * 0.5f, my };
            } else {
                const float sx = dx >= 0.f ? (u.x + u.w * 0.5f) : (u.x - u.w * 0.5f);
                const float tx = dx >= 0.f ? (v.x - v.w * 0.5f) : (v.x + v.w * 0.5f);
                const float mx = (sx + tx) * 0.5f;
                e.route = {
                    { sx, u.y, flowAxis },
                    { mx, u.y, flowAxis },
                    { mx, v.y, flowAxis },
                    { tx, v.y, flowAxis },
                };
                e.labelPos = { mx, (u.y + v.y) * 0.5f };
            }
        }
    }

    // 统一计算含自环与边标签的总包围盒，归零并加少量安全边衬
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (const auto& n : g.nodes) {
        minX = std::min(minX, n.x - n.w * 0.5f);
        maxX = std::max(maxX, n.x + n.w * 0.5f);
        minY = std::min(minY, n.y - n.h * 0.5f);
        maxY = std::max(maxY, n.y + n.h * 0.5f);
    }
    for (const auto& e : g.edges) {
        for (const auto& p : e.route) {
            minX = std::min(minX, p.x - 4.f);
            maxX = std::max(maxX, p.x + 4.f);
            minY = std::min(minY, p.y - 4.f);
            maxY = std::max(maxY, p.y + 4.f);
        }
        if (!e.label.empty()) {
            minX = std::min(minX, e.labelPos.x - e.label.width * 0.5f - 6.f);
            maxX = std::max(maxX, e.labelPos.x + e.label.width * 0.5f + 6.f);
            minY = std::min(minY, e.labelPos.y - e.label.height * 0.5f - 4.f);
            maxY = std::max(maxY, e.labelPos.y + e.label.height * 0.5f + 4.f);
        }
    }
    if (minX > maxX) {
        g.width = 0.f;
        g.height = 0.f;
        return;
    }

    constexpr float kMargin = 12.f;
    const float sx = kMargin - minX;
    const float sy = kMargin - minY;
    for (auto& n : g.nodes) {
        n.x += sx;
        n.y += sy;
    }
    for (auto& e : g.edges) {
        for (auto& p : e.route) {
            p.x += sx;
            p.y += sy;
        }
        e.labelPos.x += sx;
        e.labelPos.y += sy;
    }
    g.width = (maxX - minX) + kMargin * 2.f;
    g.height = (maxY - minY) + kMargin * 2.f;
}

}  // namespace el::mermaid::detail
