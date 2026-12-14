// 桑基图实现（ECharts 全能力对齐版）：
// 自动拓扑分层（出度为 0 节点对齐末层）、多轮质心松弛去交叉与防碰撞布局、
// 横向/纵向双流向支持、三次贝塞尔渐变/跟随源色流带、悬停节点/流带上下游联动高亮与零重组动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct SankeyNodeGeo {
    std::wstring name;
    Color color{};
    int depth = 0;
    double value = 0.0;
    double inSum = 0.0;
    double outSum = 0.0;
    Rect rect{};
};

struct SankeyLinkGeo {
    int src = -1;
    int dst = -1;
    double value = 0.0;
    float sStart = 0.f;  // 源节点边缘上的起点偏移（DIP）
    float sSize = 0.f;   // 源端带宽
    float tStart = 0.f;  // 目标节点边缘上的起点偏移（DIP）
    float tSize = 0.f;   // 目标端带宽
};

struct SankeySnapshot {
    std::vector<SankeyNodeGeo> nodes;
    std::vector<SankeyLinkGeo> links;
    int maxDepth = 0;
};

struct SankeyRuntime : ChartRuntimeBase {
    SankeyChartProps props;
    SankeySnapshot fromSnap;
    SankeySnapshot toSnap;
    SankeySnapshot curSnap;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredNode = -1;
    int hoveredLink = -1;

    Rect cachedBounds{};
    bool cachedDark = false;
    ChartChrome cachedChrome;
    Rect plotRect{};

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixInt(static_cast<int>(props.orient));
        h.mixInt(static_cast<int>(props.linkColor));
        h.mixFloat(props.nodeWidth);
        h.mixFloat(props.nodeGap);
        h.mixFloat(props.linkOpacity);
        h.mixBool(props.showLabels);
        h.mixInt(static_cast<int64_t>(props.nodes.size()));
        for (const auto& n : props.nodes) {
            h.mixString(n.name);
            h.mixColor(n.color);
            h.mixInt(n.depth);
        }
        h.mixInt(static_cast<int64_t>(props.links.size()));
        for (const auto& l : props.links) {
            h.mixString(l.source);
            h.mixString(l.target);
            h.mixDouble(l.value);
        }
        h.mixPalette(props.palette);
        return h.h;
    }

    SankeySnapshot buildLayout(const Rect& bounds, const ChartTheme& theme) {
        SankeySnapshot snap;
        ChartLegend noLegend;
        noLegend.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, noLegend, {}, theme, 0, false);

        const bool horiz = (props.orient == SankeyOrient::Horizontal);
        const float padL = (props.showLabels && horiz) ? 14.f : 12.f;
        const float padR = (props.showLabels && horiz) ? 74.f : 12.f;
        const float padT = (props.showLabels && !horiz) ? 20.f : 10.f;
        const float padB = (props.showLabels && !horiz) ? 20.f : 10.f;
        plotRect = Rect{ cachedChrome.contentRect.x + padL, cachedChrome.contentRect.y + padT,
                         std::max(40.f, cachedChrome.contentRect.w - padL - padR),
                         std::max(40.f, cachedChrome.contentRect.h - padT - padB) };

        // 1. 收集所有节点并建索引表
        std::unordered_map<std::wstring, int> nameToIdx;
        std::vector<int> forcedDepth;
        auto ensureNode = [&](const std::wstring& name, Color explicitCol, int fDepth) -> int {
            auto it = nameToIdx.find(name);
            if (it != nameToIdx.end()) return it->second;
            const int idx = static_cast<int>(snap.nodes.size());
            nameToIdx[name] = idx;
            SankeyNodeGeo ng;
            ng.name = name;
            ng.color = resolveSeriesColor(static_cast<size_t>(idx), explicitCol, props.palette, theme.dark);
            snap.nodes.push_back(std::move(ng));
            forcedDepth.push_back(fDepth);
            return idx;
        };

        for (const auto& n : props.nodes) {
            if (!n.name.empty()) ensureNode(n.name, n.color, n.depth);
        }
        for (const auto& l : props.links) {
            if (l.source.empty() || l.target.empty() || l.source == l.target ||
                !std::isfinite(l.value) || l.value <= 0.0) {
                continue;
            }
            const int s = ensureNode(l.source, Color{ 0u }, -1);
            const int t = ensureNode(l.target, Color{ 0u }, -1);
            snap.links.push_back(SankeyLinkGeo{ s, t, l.value, 0.f, 0.f, 0.f, 0.f });
            snap.nodes[static_cast<size_t>(s)].outSum += l.value;
            snap.nodes[static_cast<size_t>(t)].inSum += l.value;
        }

        const size_t nc = snap.nodes.size();
        if (nc == 0 || snap.links.empty()) return snap;

        for (auto& n : snap.nodes) n.value = std::max({ n.inSum, n.outSum, 1e-6 });

        // 2. 拓扑最长路径分层（含防环上限保护），汇点对齐到最末层
        std::vector<int> outDeg(nc, 0);
        for (const auto& l : snap.links) outDeg[static_cast<size_t>(l.src)]++;

        for (size_t i = 0; i < nc; ++i) {
            snap.nodes[i].depth = forcedDepth[i] >= 0 ? forcedDepth[i] : 0;
        }
        for (size_t iter = 0; iter < nc; ++iter) {
            bool changed = false;
            for (const auto& l : snap.links) {
                if (forcedDepth[static_cast<size_t>(l.dst)] >= 0) continue;
                const int cand = snap.nodes[static_cast<size_t>(l.src)].depth + 1;
                if (cand > snap.nodes[static_cast<size_t>(l.dst)].depth) {
                    snap.nodes[static_cast<size_t>(l.dst)].depth = cand;
                    changed = true;
                }
            }
            if (!changed) break;
        }
        int maxD = 0;
        for (const auto& n : snap.nodes) maxD = std::max(maxD, n.depth);
        for (size_t i = 0; i < nc; ++i) {
            if (forcedDepth[i] < 0 && outDeg[i] == 0 && maxD > 0) snap.nodes[i].depth = maxD;
        }
        snap.maxDepth = maxD;

        std::vector<std::vector<int>> layers(static_cast<size_t>(maxD + 1));
        for (size_t i = 0; i < nc; ++i) {
            layers[static_cast<size_t>(std::clamp(snap.nodes[i].depth, 0, maxD))].push_back(static_cast<int>(i));
        }

        // 3. 计算全局比例尺（所有层中最大总值 + 间隙均适配绘图区跨度）
        const float crossSpan = horiz ? plotRect.h : plotRect.w;
        const float mainSpan = horiz ? plotRect.w : plotRect.h;
        const float nw = std::clamp(props.nodeWidth, 6.f, 28.f);
        const float gap = std::clamp(props.nodeGap, 3.f, 28.f);

        double ky = 1e18;
        for (const auto& lay : layers) {
            if (lay.empty()) continue;
            double sumV = 0.0;
            for (int ni : lay) sumV += snap.nodes[static_cast<size_t>(ni)].value;
            const float avail = std::max(12.f, crossSpan - gap * static_cast<float>(lay.size() - 1));
            if (sumV > 1e-9) ky = std::min(ky, static_cast<double>(avail) / sumV);
        }
        if (!std::isfinite(ky) || ky > 1e12) ky = 1.0;

        // 4. 初始按层顺序排布 + 多轮前向/后向质心松弛与防碰撞
        std::vector<float> pos(nc, 0.f);
        std::vector<float> extent(nc, 0.f);
        for (size_t i = 0; i < nc; ++i) {
            extent[i] = std::max(3.f, static_cast<float>(snap.nodes[i].value * ky));
        }

        for (const auto& lay : layers) {
            float cur = 0.f;
            for (int ni : lay) {
                pos[static_cast<size_t>(ni)] = cur;
                cur += extent[static_cast<size_t>(ni)] + gap;
            }
            // 居中偏移
            const float used = std::max(0.f, cur - gap);
            const float shift = std::max(0.f, (crossSpan - used) * 0.5f);
            for (int ni : lay) pos[static_cast<size_t>(ni)] += shift;
        }

        std::vector<std::vector<size_t>> inLinks(nc), outLinks(nc);
        for (size_t li = 0; li < snap.links.size(); ++li) {
            outLinks[static_cast<size_t>(snap.links[li].src)].push_back(li);
            inLinks[static_cast<size_t>(snap.links[li].dst)].push_back(li);
        }

        auto resolveCollisions = [&](std::vector<int>& lay) {
            std::stable_sort(lay.begin(), lay.end(), [&](int a, int b) {
                return pos[static_cast<size_t>(a)] < pos[static_cast<size_t>(b)];
            });
            float y0 = 0.f;
            for (int ni : lay) {
                const size_t idx = static_cast<size_t>(ni);
                if (pos[idx] < y0) pos[idx] = y0;
                y0 = pos[idx] + extent[idx] + gap;
            }
            // 底部超出时自底向上回推
            const float overflow = (y0 - gap) - crossSpan;
            if (overflow > 0.f && !lay.empty()) {
                pos[static_cast<size_t>(lay.back())] -= overflow;
                for (int k = static_cast<int>(lay.size()) - 2; k >= 0; --k) {
                    const size_t curI = static_cast<size_t>(lay[static_cast<size_t>(k)]);
                    const size_t nxtI = static_cast<size_t>(lay[static_cast<size_t>(k + 1)]);
                    const float maxPos = pos[nxtI] - gap - extent[curI];
                    if (pos[curI] > maxPos) pos[curI] = maxPos;
                }
                if (pos[static_cast<size_t>(lay.front())] < 0.f) {
                    const float fix = -pos[static_cast<size_t>(lay.front())];
                    for (int ni : lay) pos[static_cast<size_t>(ni)] += fix;
                }
            }
        };

        const int iters = std::clamp(props.layoutIterations, 0, 48);
        for (int it = 0; it < iters; ++it) {
            const float alpha = std::pow(0.95f, static_cast<float>(it)) * 0.5f;
            // 左到右松弛
            for (size_t d = 1; d < layers.size(); ++d) {
                for (int ni : layers[d]) {
                    const size_t idx = static_cast<size_t>(ni);
                    if (inLinks[idx].empty()) continue;
                    double wSum = 0.0, cSum = 0.0;
                    for (size_t li : inLinks[idx]) {
                        const auto& lk = snap.links[li];
                        const size_t sI = static_cast<size_t>(lk.src);
                        cSum += (pos[sI] + extent[sI] * 0.5f) * lk.value;
                        wSum += lk.value;
                    }
                    if (wSum > 1e-9) {
                        const float target = static_cast<float>(cSum / wSum) - extent[idx] * 0.5f;
                        pos[idx] += (target - pos[idx]) * alpha;
                    }
                }
                resolveCollisions(layers[d]);
            }
            // 右到左松弛
            for (int d = static_cast<int>(layers.size()) - 2; d >= 0; --d) {
                for (int ni : layers[static_cast<size_t>(d)]) {
                    const size_t idx = static_cast<size_t>(ni);
                    if (outLinks[idx].empty()) continue;
                    double wSum = 0.0, cSum = 0.0;
                    for (size_t li : outLinks[idx]) {
                        const auto& lk = snap.links[li];
                        const size_t tI = static_cast<size_t>(lk.dst);
                        cSum += (pos[tI] + extent[tI] * 0.5f) * lk.value;
                        wSum += lk.value;
                    }
                    if (wSum > 1e-9) {
                        const float target = static_cast<float>(cSum / wSum) - extent[idx] * 0.5f;
                        pos[idx] += (target - pos[idx]) * alpha;
                    }
                }
                resolveCollisions(layers[static_cast<size_t>(d)]);
            }
        }

        // 5. 生成节点矩形
        const float colStep = maxD > 0 ? ((mainSpan - nw) / static_cast<float>(maxD)) : 0.f;
        for (size_t i = 0; i < nc; ++i) {
            const float mainCoord = static_cast<float>(snap.nodes[i].depth) * colStep;
            if (horiz) {
                snap.nodes[i].rect = Rect{ plotRect.x + mainCoord, plotRect.y + pos[i], nw, extent[i] };
            } else {
                snap.nodes[i].rect = Rect{ plotRect.x + pos[i], plotRect.y + mainCoord, extent[i], nw };
            }
        }

        // 6. 按对端坐标排序各节点进出口链路，计算无交叉堆叠端口偏移
        for (size_t i = 0; i < nc; ++i) {
            std::stable_sort(outLinks[i].begin(), outLinks[i].end(), [&](size_t a, size_t b) {
                return pos[static_cast<size_t>(snap.links[a].dst)] < pos[static_cast<size_t>(snap.links[b].dst)];
            });
            float cur = 0.f;
            for (size_t li : outLinks[i]) {
                const float bw = std::max(1.f, static_cast<float>(snap.links[li].value * ky));
                snap.links[li].sStart = cur;
                snap.links[li].sSize = bw;
                cur += bw;
            }
            std::stable_sort(inLinks[i].begin(), inLinks[i].end(), [&](size_t a, size_t b) {
                return pos[static_cast<size_t>(snap.links[a].src)] < pos[static_cast<size_t>(snap.links[b].src)];
            });
            cur = 0.f;
            for (size_t li : inLinks[i]) {
                const float bw = std::max(1.f, static_cast<float>(snap.links[li].value * ky));
                snap.links[li].tStart = cur;
                snap.links[li].tSize = bw;
                cur += bw;
            }
        }
        return snap;
    }

    const SankeySnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        if (fromSnap.nodes.size() != toSnap.nodes.size() || fromSnap.links.size() != toSnap.links.size()) {
            return toSnap;
        }
        curSnap = toSnap;
        for (size_t i = 0; i < curSnap.nodes.size(); ++i) {
            const Rect& r0 = fromSnap.nodes[i].rect;
            const Rect& r1 = toSnap.nodes[i].rect;
            curSnap.nodes[i].rect = Rect{
                anim::lerp(r0.x, r1.x, t), anim::lerp(r0.y, r1.y, t),
                anim::lerp(r0.w, r1.w, t), anim::lerp(r0.h, r1.h, t),
            };
            curSnap.nodes[i].value = fromSnap.nodes[i].value + (toSnap.nodes[i].value - fromSnap.nodes[i].value) * t;
        }
        for (size_t i = 0; i < curSnap.links.size(); ++i) {
            const auto& l0 = fromSnap.links[i];
            const auto& l1 = toSnap.links[i];
            curSnap.links[i].sStart = anim::lerp(l0.sStart, l1.sStart, t);
            curSnap.links[i].sSize = anim::lerp(l0.sSize, l1.sSize, t);
            curSnap.links[i].tStart = anim::lerp(l0.tStart, l1.tStart, t);
            curSnap.links[i].tSize = anim::lerp(l0.tSize, l1.tSize, t);
        }
        return curSnap;
    }

    void syncLayout(const Rect& bounds, const ChartTheme& theme, double nowMs) {
        const uint64_t h = computeHash();
        const bool firstMount = !mounted;
        const bool dataChanged = (h != lastDataHash);
        const bool sizeOrThemeChanged = (cachedBounds != bounds || cachedDark != theme.dark);
        if (!firstMount && !dataChanged && !sizeOrThemeChanged) return;

        cachedBounds = bounds;
        cachedDark = theme.dark;
        if (firstMount) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildLayout(bounds, theme);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
        } else if (dataChanged) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildLayout(bounds, theme);
            if (props.animation.enabled) {
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        } else {
            toSnap = buildLayout(bounds, theme);
            fromSnap = toSnap;
            updateClock.active = false;
        }
    }
};

struct SankeyVisual : VisualBase {
    std::shared_ptr<SankeyRuntime> rt;
};

Size measureSankeyChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 520.f, 270.f);
}

// 采样三次贝塞尔曲线用于精准流带命中测试
float evalCubic1D(float p0, float p1, float p2, float p3, float t) {
    const float u = 1.f - t;
    return u * u * u * p0 + 3.f * u * u * t * p1 + 3.f * u * t * t * p2 + t * t * t * p3;
}

bool hitTestRibbon(Point pt, const SankeyNodeGeo& sNode, const SankeyNodeGeo& tNode,
                   const SankeyLinkGeo& lk, bool horiz) {
    if (horiz) {
        const float x0 = sNode.rect.right();
        const float x1 = tNode.rect.x;
        if (pt.x < std::min(x0, x1) - 1.f || pt.x > std::max(x0, x1) + 1.f || std::fabs(x1 - x0) < 1.f) return false;
        const float u = std::clamp((pt.x - x0) / (x1 - x0), 0.f, 1.f);
        const float yTop0 = sNode.rect.y + lk.sStart;
        const float yTop1 = tNode.rect.y + lk.tStart;
        const float yTop = evalCubic1D(yTop0, yTop0, yTop1, yTop1, u);
        const float yBot = evalCubic1D(yTop0 + lk.sSize, yTop0 + lk.sSize, yTop1 + lk.tSize, yTop1 + lk.tSize, u);
        return pt.y >= std::min(yTop, yBot) - 1.5f && pt.y <= std::max(yTop, yBot) + 1.5f;
    } else {
        const float y0 = sNode.rect.bottom();
        const float y1 = tNode.rect.y;
        if (pt.y < std::min(y0, y1) - 1.f || pt.y > std::max(y0, y1) + 1.f || std::fabs(y1 - y0) < 1.f) return false;
        const float u = std::clamp((pt.y - y0) / (y1 - y0), 0.f, 1.f);
        const float xL0 = sNode.rect.x + lk.sStart;
        const float xL1 = tNode.rect.x + lk.tStart;
        const float xL = evalCubic1D(xL0, xL0, xL1, xL1, u);
        const float xR = evalCubic1D(xL0 + lk.sSize, xL0 + lk.sSize, xL1 + lk.tSize, xL1 + lk.tSize, u);
        return pt.x >= std::min(xL, xR) - 1.5f && pt.x <= std::max(xL, xR) + 1.5f;
    }
}

void drawSankeyChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const SankeyVisual*>(raw);
    SankeyRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const SankeySnapshot& cur = rt.sampleSnapshot(nowMs);
    if (cur.nodes.empty() || cur.links.empty()) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    bool animating = false;
    const float enterT = rt.enterClock.progress(nowMs);
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    const bool horiz = (rt.props.orient == SankeyOrient::Horizontal);

    // 命中测试：节点优先，其次流带
    int hitNode = -1;
    int hitLink = -1;
    if (rt.pointerInside) {
        for (size_t i = 0; i < cur.nodes.size(); ++i) {
            if (cur.nodes[i].rect.inset(-2.f).contains(rt.pointerWindow)) {
                hitNode = static_cast<int>(i);
                break;
            }
        }
        if (hitNode < 0) {
            for (size_t i = 0; i < cur.links.size(); ++i) {
                const auto& lk = cur.links[i];
                if (hitTestRibbon(rt.pointerWindow, cur.nodes[static_cast<size_t>(lk.src)],
                                  cur.nodes[static_cast<size_t>(lk.dst)], lk, horiz)) {
                    hitLink = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    rt.hoveredNode = hitNode;
    rt.hoveredLink = hitLink;

    const bool anyHover = (hitNode >= 0 || hitLink >= 0);

    // 1. 绘制流带（入场时沿主轴平滑揭幕）
    const Rect clipR = horiz
                           ? Rect{ rt.plotRect.x - 4.f, rt.plotRect.y - 4.f,
                                   rt.plotRect.w * enterT + 8.f, rt.plotRect.h + 8.f }
                           : Rect{ rt.plotRect.x - 4.f, rt.plotRect.y - 4.f,
                                   rt.plotRect.w + 8.f, rt.plotRect.h * enterT + 8.f };
    canvas.pushClip(clipR);
    for (size_t i = 0; i < cur.links.size(); ++i) {
        const auto& lk = cur.links[i];
        const auto& sN = cur.nodes[static_cast<size_t>(lk.src)];
        const auto& tN = cur.nodes[static_cast<size_t>(lk.dst)];

        const bool related = (static_cast<int>(i) == hitLink) ||
                             (hitNode >= 0 && (lk.src == hitNode || lk.dst == hitNode));
        const float op = !anyHover ? rt.props.linkOpacity
                                   : (related ? std::min(0.76f, rt.props.linkOpacity + 0.34f) : 0.09f);

        Path ribbon;
        Rect gradBox{};
        if (horiz) {
            const float x0 = sN.rect.right();
            const float x1 = tN.rect.x;
            const float mx = (x0 + x1) * 0.5f;
            const float y0a = sN.rect.y + lk.sStart;
            const float y0b = y0a + lk.sSize;
            const float y1a = tN.rect.y + lk.tStart;
            const float y1b = y1a + lk.tSize;
            ribbon.moveTo(x0, y0a)
                .cubicTo(mx, y0a, mx, y1a, x1, y1a)
                .lineTo(x1, y1b)
                .cubicTo(mx, y1b, mx, y0b, x0, y0b)
                .close();
            gradBox = Rect{ x0, std::min(y0a, y1a), std::max(1.f, x1 - x0),
                            std::max(1.f, std::max(y0b, y1b) - std::min(y0a, y1a)) };
        } else {
            const float y0 = sN.rect.bottom();
            const float y1 = tN.rect.y;
            const float my = (y0 + y1) * 0.5f;
            const float x0a = sN.rect.x + lk.sStart;
            const float x0b = x0a + lk.sSize;
            const float x1a = tN.rect.x + lk.tStart;
            const float x1b = x1a + lk.tSize;
            ribbon.moveTo(x0a, y0)
                .cubicTo(x0a, my, x1a, my, x1a, y1)
                .lineTo(x1b, y1)
                .cubicTo(x1b, my, x0b, my, x0b, y0)
                .close();
            gradBox = Rect{ std::min(x0a, x1a), y0,
                            std::max(1.f, std::max(x0b, x1b) - std::min(x0a, x1a)),
                            std::max(1.f, y1 - y0) };
        }

        if (rt.props.linkColor == SankeyLinkColor::Gradient) {
            const LinearGradient grad = horiz
                                            ? LinearGradient::horizontal(gradBox, sN.color.withAlpha(op), tN.color.withAlpha(op))
                                            : LinearGradient::vertical(gradBox, sN.color.withAlpha(op), tN.color.withAlpha(op));
            canvas.fillPathGradient(ribbon, grad);
        } else {
            Color c = theme.axisLine;
            if (rt.props.linkColor == SankeyLinkColor::Source) c = sN.color;
            else if (rt.props.linkColor == SankeyLinkColor::Target) c = tN.color;
            canvas.fillPath(ribbon, c.withAlpha(op));
        }
    }
    canvas.popClip();

    // 2. 绘制节点矩形与标签
    for (size_t i = 0; i < cur.nodes.size(); ++i) {
        const auto& n = cur.nodes[i];
        bool related = (static_cast<int>(i) == hitNode);
        if (!related && hitLink >= 0) {
            const auto& lk = cur.links[static_cast<size_t>(hitLink)];
            related = (lk.src == static_cast<int>(i) || lk.dst == static_cast<int>(i));
        }
        if (!related && hitNode >= 0) {
            for (const auto& lk : cur.links) {
                if ((lk.src == hitNode && lk.dst == static_cast<int>(i)) ||
                    (lk.dst == hitNode && lk.src == static_cast<int>(i))) {
                    related = true;
                    break;
                }
            }
        }

        const float a = (!anyHover || related ? 1.f : 0.35f) * enterT;
        Color c = (static_cast<int>(i) == hitNode) ? n.color.adjustLightness(theme.dark ? 0.08f : 0.05f) : n.color;
        canvas.fillRoundRect(n.rect, 2.f, c.withAlpha(a));
        if (static_cast<int>(i) == hitNode) {
            canvas.strokeRoundRect(n.rect.inset(-0.6f), 2.5f, theme.textPrimary.withAlpha(0.85f), 1.4f);
        }

        if (rt.props.showLabels && enterT > 0.5f) {
            const Color lblCol = theme.textPrimary.withAlpha(a);
            if (horiz) {
                drawAlignedText(canvas, n.name, theme.fontAxis, { n.rect.right() + 6.f, n.rect.center().y },
                                Align::Start, Align::Center, lblCol);
            } else {
                const bool atBottom = (n.depth == cur.maxDepth && cur.maxDepth > 0);
                drawAlignedText(canvas, n.name, theme.fontAxis,
                                { n.rect.center().x, atBottom ? (n.rect.bottom() + 5.f) : (n.rect.y - 5.f) },
                                Align::Center, atBottom ? Align::Start : Align::End, lblCol);
            }
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show) {
        if (hitNode >= 0 && static_cast<size_t>(hitNode) < cur.nodes.size()) {
            const auto& n = cur.nodes[static_cast<size_t>(hitNode)];
            tip.visible = true;
            tip.anchor = rt.pointerWindow;
            tip.title = n.name;
            tip.rows.push_back({ n.color, L"总流量", formatTooltipVal(rt.props.tooltip, n.depth, hitNode, n.value, 1), true });
            if (n.inSum > 1e-6) tip.rows.push_back({ theme.textMuted, L"流入", formatTooltipVal(rt.props.tooltip, n.depth, hitNode, n.inSum, 1), false });
            if (n.outSum > 1e-6) tip.rows.push_back({ theme.textMuted, L"流出", formatTooltipVal(rt.props.tooltip, n.depth, hitNode, n.outSum, 1), false });
        } else if (hitLink >= 0 && static_cast<size_t>(hitLink) < cur.links.size()) {
            const auto& lk = cur.links[static_cast<size_t>(hitLink)];
            const auto& sN = cur.nodes[static_cast<size_t>(lk.src)];
            const auto& tN = cur.nodes[static_cast<size_t>(lk.dst)];
            tip.visible = true;
            tip.anchor = rt.pointerWindow;
            tip.title = sN.name + L" → " + tN.name;
            tip.rows.push_back({ sN.color, L"流量", formatTooltipVal(rt.props.tooltip, -1, hitLink, lk.value, 1), true });
            if (sN.value > 1e-6) {
                tip.rows.push_back({ theme.textMuted, L"占源节点", formatNumber(lk.value / sN.value * 100.0, 1) + L"%", false });
            }
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void SankeyChart(const SankeyChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<SankeyRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<SankeyRuntime>();
    std::shared_ptr<SankeyRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<SankeyVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureSankeyChart;
    spec.draw = drawSankeyChart;
    spec.hitTestable = true;
    spec.onEvent = [rt](Event& e) -> bool {
        if (e.type == EventType::PointerMove || e.type == EventType::PointerEnter) {
            rt->pointerInside = true;
            rt->pointerLocal = e.pos;
            rt->pointerWindow = e.windowPos;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerLeave) {
            rt->pointerInside = false;
            requestRedraw();
            return false;
        }
        if (e.type == EventType::PointerDown && e.button == 0 && rt->props.onItemClick) {
            if (rt->hoveredNode >= 0 && static_cast<size_t>(rt->hoveredNode) < rt->toSnap.nodes.size()) {
                const auto& n = rt->toSnap.nodes[static_cast<size_t>(rt->hoveredNode)];
                ChartHit hit;
                hit.seriesIndex = n.depth;
                hit.dataIndex = rt->hoveredNode;
                hit.itemName = n.name;
                hit.value = n.value;
                rt->props.onItemClick(hit);
                e.stop();
                return true;
            }
            if (rt->hoveredLink >= 0 && static_cast<size_t>(rt->hoveredLink) < rt->toSnap.links.size()) {
                const auto& lk = rt->toSnap.links[static_cast<size_t>(rt->hoveredLink)];
                ChartHit hit;
                hit.seriesIndex = -1;
                hit.dataIndex = rt->hoveredLink;
                hit.itemName = rt->toSnap.nodes[static_cast<size_t>(lk.src)].name + L" → " +
                               rt->toSnap.nodes[static_cast<size_t>(lk.dst)].name;
                hit.value = lk.value;
                rt->props.onItemClick(hit);
                e.stop();
                return true;
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
