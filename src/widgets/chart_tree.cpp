// 树图实现（ECharts 全能力对齐版）：
// 支持正交左→右（LeftToRight）、正交上→下（TopToBottom）与径向树（Radial），
// 支持平滑三次贝塞尔或直角折线连枝、点击任意分支平滑折叠/展开子树（带折叠数角标）、
// 悬停高亮根到当前节点的完整路径与零重组平滑形变动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

struct FlatTreeNode {
    std::wstring pathKey;
    std::wstring name;
    std::wstring fullPath;
    double value = kChartAuto;
    Color color{};
    int depth = 0;
    int parentIdx = -1;
    bool hasChildren = false;
    bool collapsed = false;
    int hiddenDescendants = 0;
    float slot = 0.f;      // 归一化槽位 [0, 1]
    Point pos{};           // 屏幕坐标
    float angleRad = 0.f;  // 径向模式角度
    float alpha = 1.f;
};

struct TreeSnapshot {
    std::vector<FlatTreeNode> nodes;
    int maxDepth = 0;
};

int countAllDescendants(const TreeChartNode& n) {
    int c = 0;
    for (const auto& ch : n.children) c += 1 + countAllDescendants(ch);
    return c;
}

struct TreeRuntime : ChartRuntimeBase {
    TreeChartProps props;
    std::unordered_map<std::wstring, bool> collapseOverrides;
    TreeSnapshot fromSnap;
    TreeSnapshot toSnap;
    TreeSnapshot curSnap;
    std::vector<int> morphFromIdx;
    std::vector<Point> morphOrigins;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredIdx = -1;

    Rect cachedBounds{};
    bool cachedDark = false;
    ChartChrome cachedChrome;
    Rect plotRect{};
    Point radialCenter{};
    float radialR = 80.f;

    bool isCollapsed(const std::wstring& key, bool defVal) const {
        auto it = collapseOverrides.find(key);
        return it != collapseOverrides.end() ? it->second : defVal;
    }

    void hashNode(Hasher& h, const TreeChartNode& n, const std::wstring& key) const {
        h.mixString(n.name);
        h.mixDouble(n.value);
        h.mixColor(n.color);
        h.mixBool(isCollapsed(key, n.collapsed));
        h.mixInt(static_cast<int64_t>(n.children.size()));
        for (size_t i = 0; i < n.children.size(); ++i) {
            hashNode(h, n.children[i], key + L"/" + std::to_wstring(i));
        }
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixInt(static_cast<int>(props.layout));
        h.mixInt(static_cast<int>(props.edgeShape));
        h.mixBool(props.collapsible);
        h.mixFloat(props.nodeRadius);
        h.mixBool(props.showLabels);
        hashNode(h, props.root, L"0");
        h.mixPalette(props.palette);
        return h.h;
    }

    float collectRecursive(const TreeChartNode& node, const std::wstring& key, const std::wstring& prefix,
                           int depth, int parentIdx, size_t branchIdx, Color inheritedCol,
                           bool dark, float& leafCursor, std::vector<FlatTreeNode>& out, int& outMaxDepth) const {
        const int myIdx = static_cast<int>(out.size());
        const bool hasCh = !node.children.empty();
        const bool col = hasCh && isCollapsed(key, node.collapsed);
        outMaxDepth = std::max(outMaxDepth, depth);

        Color c = inheritedCol;
        if (node.color.a() != 0) c = node.color;
        else if (depth == 0) c = resolveSeriesColor(0, Color{ 0u }, props.palette, dark);
        else if (depth == 1) c = resolveSeriesColor(branchIdx, Color{ 0u }, props.palette, dark);

        const std::wstring full = prefix.empty() ? node.name : (prefix + L" / " + node.name);

        FlatTreeNode fn;
        fn.pathKey = key;
        fn.name = node.name;
        fn.fullPath = full;
        fn.value = node.value;
        fn.color = c;
        fn.depth = depth;
        fn.parentIdx = parentIdx;
        fn.hasChildren = hasCh;
        fn.collapsed = col;
        fn.hiddenDescendants = col ? countAllDescendants(node) : 0;
        out.push_back(fn);

        if (!hasCh || col) {
            const float s = leafCursor;
            leafCursor += 1.f;
            out[static_cast<size_t>(myIdx)].slot = s;
            return s;
        }

        float firstS = 0.f;
        float lastS = 0.f;
        for (size_t i = 0; i < node.children.size(); ++i) {
            const float cs = collectRecursive(node.children[i], key + L"/" + std::to_wstring(i), full,
                                              depth + 1, myIdx, depth == 0 ? i : branchIdx, c, dark,
                                              leafCursor, out, outMaxDepth);
            if (i == 0) firstS = cs;
            lastS = cs;
        }
        const float mid = (firstS + lastS) * 0.5f;
        out[static_cast<size_t>(myIdx)].slot = mid;
        return mid;
    }

    TreeSnapshot buildTargetSnapshot(const Rect& bounds, const ChartTheme& theme) {
        TreeSnapshot snap;
        ChartLegend noLegend;
        noLegend.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, noLegend, {}, theme, 0, false);

        if (props.root.name.empty() && props.root.children.empty()) return snap;

        float leafCount = 0.f;
        collectRecursive(props.root, L"0", L"", 0, -1, 0, Color{ 0u }, theme.dark, leafCount, snap.nodes, snap.maxDepth);

        const float denomLeaf = std::max(1.f, leafCount - 1.f);
        const float denomDepth = static_cast<float>(std::max(1, snap.maxDepth));

        if (props.layout == TreeLayout::LeftToRight) {
            const float padL = props.showLabels ? 52.f : 18.f;
            const float padR = props.showLabels ? 72.f : 18.f;
            plotRect = Rect{ cachedChrome.contentRect.x + padL, cachedChrome.contentRect.y + 14.f,
                             std::max(40.f, cachedChrome.contentRect.w - padL - padR),
                             std::max(40.f, cachedChrome.contentRect.h - 28.f) };
            for (auto& nd : snap.nodes) {
                const float dx = snap.maxDepth > 0 ? (static_cast<float>(nd.depth) / denomDepth) : 0.5f;
                const float dy = leafCount > 1.f ? (nd.slot / denomLeaf) : 0.5f;
                nd.pos = { plotRect.x + dx * plotRect.w, plotRect.y + dy * plotRect.h };
            }
        } else if (props.layout == TreeLayout::TopToBottom) {
            const float padX = 24.f;
            const float padT = 22.f;
            const float padB = props.showLabels ? 28.f : 16.f;
            plotRect = Rect{ cachedChrome.contentRect.x + padX, cachedChrome.contentRect.y + padT,
                             std::max(40.f, cachedChrome.contentRect.w - padX * 2.f),
                             std::max(40.f, cachedChrome.contentRect.h - padT - padB) };
            for (auto& nd : snap.nodes) {
                const float dy = snap.maxDepth > 0 ? (static_cast<float>(nd.depth) / denomDepth) : 0.5f;
                const float dx = leafCount > 1.f ? (nd.slot / denomLeaf) : 0.5f;
                nd.pos = { plotRect.x + dx * plotRect.w, plotRect.y + dy * plotRect.h };
            }
        } else {
            // 径向树布局
            plotRect = cachedChrome.contentRect.inset(8.f);
            radialCenter = plotRect.center();
            const float labelReserve = props.showLabels ? 36.f : 10.f;
            radialR = std::max(24.f, std::min(plotRect.w, plotRect.h) * 0.5f - labelReserve);
            for (auto& nd : snap.nodes) {
                if (nd.depth == 0) {
                    nd.pos = radialCenter;
                    nd.angleRad = 0.f;
                } else {
                    const float ang = -kPi * 0.5f + kTwoPi * (nd.slot / std::max(1.f, leafCount));
                    const float r = (static_cast<float>(nd.depth) / denomDepth) * radialR;
                    nd.angleRad = ang;
                    nd.pos = { radialCenter.x + std::cos(ang) * r, radialCenter.y + std::sin(ang) * r };
                }
            }
        }
        return snap;
    }

    void prepareMorphMap() {
        std::vector<std::wstring> fk, tk;
        fk.reserve(fromSnap.nodes.size());
        tk.reserve(toSnap.nodes.size());
        for (const auto& n : fromSnap.nodes) fk.push_back(n.pathKey);
        for (const auto& n : toSnap.nodes) tk.push_back(n.pathKey);
        buildMorphIndexMap(fk, tk, morphFromIdx);
        morphOrigins.assign(toSnap.nodes.size(), toSnap.nodes.empty() ? Point{} : toSnap.nodes[0].pos);
        for (size_t i = 0; i < toSnap.nodes.size(); ++i) {
            if (morphFromIdx[i] >= 0) continue;
            int p = toSnap.nodes[i].parentIdx;
            while (p >= 0 && static_cast<size_t>(p) < morphFromIdx.size()) {
                if (morphFromIdx[static_cast<size_t>(p)] >= 0) {
                    morphOrigins[i] = fromSnap.nodes[static_cast<size_t>(morphFromIdx[static_cast<size_t>(p)])].pos;
                    break;
                }
                p = toSnap.nodes[static_cast<size_t>(p)].parentIdx;
            }
        }
    }

    const TreeSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        curSnap = toSnap;
        for (size_t i = 0; i < curSnap.nodes.size(); ++i) {
            auto& o = curSnap.nodes[i];
            const int srcIdx = i < morphFromIdx.size() ? morphFromIdx[i] : -1;
            if (srcIdx >= 0 && static_cast<size_t>(srcIdx) < fromSnap.nodes.size()) {
                const Point& p0 = fromSnap.nodes[static_cast<size_t>(srcIdx)].pos;
                o.pos = { anim::lerp(p0.x, o.pos.x, t), anim::lerp(p0.y, o.pos.y, t) };
                o.alpha = 1.f;
            } else {
                const Point origin = i < morphOrigins.size() ? morphOrigins[i] : curSnap.nodes[0].pos;
                o.pos = { anim::lerp(origin.x, o.pos.x, t), anim::lerp(origin.y, o.pos.y, t) };
                o.alpha = t;
            }
        }
        return curSnap;
    }

    void syncLayout(const Rect& bounds, const ChartTheme& theme, double nowMs, bool forceTransition = false) {
        const uint64_t h = computeHash();
        const bool firstMount = !mounted;
        const bool dataChanged = (h != lastDataHash);
        const bool sizeOrThemeChanged = (cachedBounds != bounds || cachedDark != theme.dark);
        if (!firstMount && !dataChanged && !sizeOrThemeChanged && !forceTransition) return;

        cachedBounds = bounds;
        cachedDark = theme.dark;
        if (firstMount) {
            mounted = true;
            lastDataHash = h;
            toSnap = buildTargetSnapshot(bounds, theme);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
        } else if (dataChanged || forceTransition) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            toSnap = buildTargetSnapshot(bounds, theme);
            if (props.animation.enabled) {
                prepareMorphMap();
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        } else {
            toSnap = buildTargetSnapshot(bounds, theme);
            fromSnap = toSnap;
            updateClock.active = false;
        }
    }
};

struct TreeVisual : VisualBase {
    std::shared_ptr<TreeRuntime> rt;
};

Size measureTreeChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 500.f, 270.f);
}

void drawTreeChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const TreeVisual*>(raw);
    TreeRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const TreeSnapshot& cur = rt.sampleSnapshot(nowMs);
    if (cur.nodes.empty()) {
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

    // 命中测试
    int hit = -1;
    if (rt.pointerInside) {
        const float hitR = std::max(9.f, rt.props.nodeRadius + 5.f);
        for (int i = static_cast<int>(cur.nodes.size()) - 1; i >= 0; --i) {
            const Point& p = cur.nodes[static_cast<size_t>(i)].pos;
            if (std::hypot(rt.pointerWindow.x - p.x, rt.pointerWindow.y - p.y) <= hitR) {
                hit = i;
                break;
            }
        }
    }
    rt.hoveredIdx = hit;

    // 标记根到悬停节点的祖先链路
    std::vector<uint8_t> onPath(cur.nodes.size(), 0);
    if (hit >= 0) {
        int c = hit;
        while (c >= 0) {
            onPath[static_cast<size_t>(c)] = 1;
            c = cur.nodes[static_cast<size_t>(c)].parentIdx;
        }
    }

    const Point rootPos = cur.nodes[0].pos;
    auto animPos = [&](const FlatTreeNode& nd) -> Point {
        return { anim::lerp(rootPos.x, nd.pos.x, enterT), anim::lerp(rootPos.y, nd.pos.y, enterT) };
    };

    // 1. 绘制连枝
    for (size_t i = 1; i < cur.nodes.size(); ++i) {
        const auto& nd = cur.nodes[i];
        if (nd.parentIdx < 0) continue;
        const auto& par = cur.nodes[static_cast<size_t>(nd.parentIdx)];

        const Point p0 = animPos(par);
        const Point p1 = animPos(nd);
        const bool hl = (hit >= 0 && onPath[i] != 0);
        const Color col = hl ? nd.color.withAlpha(0.95f * nd.alpha)
                             : theme.axisLine.withAlpha((hit >= 0 ? 0.35f : 0.78f) * nd.alpha);
        const float lw = hl ? 2.1f : 1.3f;

        Path ep;
        ep.moveTo(p0.x, p0.y);
        if (rt.props.layout == TreeLayout::LeftToRight) {
            const float mx = (p0.x + p1.x) * 0.5f;
            if (rt.props.edgeShape == TreeEdgeShape::Polyline) {
                ep.lineTo(mx, p0.y).lineTo(mx, p1.y).lineTo(p1.x, p1.y);
            } else {
                ep.cubicTo(mx, p0.y, mx, p1.y, p1.x, p1.y);
            }
        } else if (rt.props.layout == TreeLayout::TopToBottom) {
            const float my = (p0.y + p1.y) * 0.5f;
            if (rt.props.edgeShape == TreeEdgeShape::Polyline) {
                ep.lineTo(p0.x, my).lineTo(p1.x, my).lineTo(p1.x, p1.y);
            } else {
                ep.cubicTo(p0.x, my, p1.x, my, p1.x, p1.y);
            }
        } else {
            const Point ctr = rt.radialCenter;
            const float r0 = std::hypot(p0.x - ctr.x, p0.y - ctr.y);
            const float r1 = std::hypot(p1.x - ctr.x, p1.y - ctr.y);
            const float rm = (r0 + r1) * 0.5f;
            const Point c0 = (par.depth == 0) ? ctr : Point{ ctr.x + std::cos(par.angleRad) * rm, ctr.y + std::sin(par.angleRad) * rm };
            const Point c1{ ctr.x + std::cos(nd.angleRad) * rm, ctr.y + std::sin(nd.angleRad) * rm };
            ep.cubicTo(c0.x, c0.y, c1.x, c1.y, p1.x, p1.y);
        }
        canvas.strokePath(ep, col, lw);
    }

    // 2. 绘制节点与标签
    for (size_t i = 0; i < cur.nodes.size(); ++i) {
        const auto& nd = cur.nodes[i];
        const Point p = animPos(nd);
        const bool isHov = (static_cast<int>(i) == hit);
        const bool hl = (hit < 0 || onPath[i] != 0);
        const float a = (hl ? 1.f : 0.45f) * nd.alpha * enterT;
        const float r = rt.props.nodeRadius * (isHov ? 1.30f : (nd.collapsed ? 1.15f : 1.f));

        if (isHov) {
            canvas.fillEllipse(Rect{ p.x - r - 4.f, p.y - r - 4.f, (r + 4.f) * 2.f, (r + 4.f) * 2.f },
                               nd.color.withAlpha(0.24f));
        }

        if (nd.collapsed) {
            // 折叠节点用实心强调圆 + "+N" 小角标
            canvas.fillEllipse(Rect{ p.x - r, p.y - r, r * 2.f, r * 2.f }, nd.color.withAlpha(a));
            canvas.strokeRoundRect(Rect{ p.x - r, p.y - r, r * 2.f, r * 2.f }, r, theme.cardBg.withAlpha(a), 1.4f);
        } else if (nd.hasChildren) {
            drawHollowDot(canvas, p.x, p.y, r, 1.8f, nd.color.withAlpha(a), theme.cardBg.withAlpha(a));
        } else {
            canvas.fillEllipse(Rect{ p.x - r * 0.85f, p.y - r * 0.85f, r * 1.7f, r * 1.7f }, nd.color.withAlpha(a));
        }

        if (rt.props.showLabels && enterT > 0.55f) {
            std::wstring lbl = nd.name;
            if (nd.collapsed && nd.hiddenDescendants > 0) {
                lbl += L" (+" + std::to_wstring(nd.hiddenDescendants) + L")";
            }
            const Color tc = (isHov ? theme.textPrimary : theme.textSecondary).withAlpha(a);
            if (rt.props.layout == TreeLayout::LeftToRight) {
                const bool onLeft = (nd.hasChildren && !nd.collapsed);
                drawAlignedText(canvas, lbl, theme.fontAxis,
                                { onLeft ? (p.x - r - 6.f) : (p.x + r + 6.f), p.y },
                                onLeft ? Align::End : Align::Start, Align::Center, tc);
            } else if (rt.props.layout == TreeLayout::TopToBottom) {
                const bool above = (nd.depth == 0);
                drawAlignedText(canvas, lbl, theme.fontAxis,
                                { p.x, above ? (p.y - r - 5.f) : (p.y + r + 5.f) },
                                Align::Center, above ? Align::End : Align::Start, tc);
            } else if (nd.depth == 0) {
                drawAlignedText(canvas, lbl, theme.fontAxis, { p.x, p.y - r - 5.f }, Align::Center, Align::End, tc);
            } else {
                const float deg = nd.angleRad / kDegToRad;
                const bool leftSide = (std::cos(nd.angleRad) < 0.f);
                const float rot = leftSide ? (deg + 180.f) : deg;
                const Point lp{ p.x + std::cos(nd.angleRad) * (r + 5.f), p.y + std::sin(nd.angleRad) * (r + 5.f) };
                drawAlignedText(canvas, lbl, theme.fontAxis, lp,
                                leftSide ? Align::End : Align::Start, Align::Center, tc, rot);
            }
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hit >= 0 && static_cast<size_t>(hit) < cur.nodes.size()) {
        const auto& nd = cur.nodes[static_cast<size_t>(hit)];
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = nd.fullPath;
        if (std::isfinite(nd.value)) {
            tip.rows.push_back({ nd.color, L"数值", formatTooltipVal(rt.props.tooltip, nd.depth, hit, nd.value, 2), true });
        }
        if (nd.hasChildren && rt.props.collapsible) {
            tip.rows.push_back({ Tok::color(Tk::kColorPrimary), L"操作",
                                 nd.collapsed ? L"点击展开子树" : L"点击折叠子树", false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void TreeChart(const TreeChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<TreeRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<TreeRuntime>();
    std::shared_ptr<TreeRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<TreeVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureTreeChart;
    spec.draw = drawTreeChart;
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
        if (e.type == EventType::PointerDown && e.button == 0 && rt->hoveredIdx >= 0 &&
            static_cast<size_t>(rt->hoveredIdx) < rt->toSnap.nodes.size()) {
            const auto& nd = rt->toSnap.nodes[static_cast<size_t>(rt->hoveredIdx)];
            if (rt->props.onItemClick) {
                ChartHit hit;
                hit.seriesIndex = nd.depth;
                hit.dataIndex = rt->hoveredIdx;
                hit.itemName = nd.name;
                hit.value = std::isfinite(nd.value) ? nd.value : 0.0;
                rt->props.onItemClick(hit);
            }
            if (rt->props.collapsible && nd.hasChildren) {
                rt->collapseOverrides[nd.pathKey] = !nd.collapsed;
                rt->syncLayout(rt->cachedBounds, resolveChartTheme(), animationNowMs(), true);
                requestRedraw();
                e.stop();
                return true;
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
