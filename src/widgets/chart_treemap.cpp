// 矩形树图实现（ECharts 全能力对齐版）：
// 采用 Bruls-Huizing-van Wijk Squarified 矩形切分算法，支持多层级父分组标题栏、
// 点击分支平滑下钻（Drill-down）与底部交互式面包屑逐级返回、自动反色标签与零重组形变动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

double treemapNodeSum(const TreemapNode& node) {
    if (node.children.empty()) return std::max(0.0, std::isfinite(node.value) ? node.value : 0.0);
    double s = 0.0;
    for (const auto& ch : node.children) s += treemapNodeSum(ch);
    return s > 0.0 ? s : std::max(0.0, std::isfinite(node.value) ? node.value : 0.0);
}

struct SquarifyItem {
    size_t origIdx = 0;
    double value = 0.0;
};

struct SquarifyOut {
    size_t origIdx = 0;
    Rect rect{};
};

float worstAspect(const std::vector<double>& rowAreas, float sideLen) {
    if (rowAreas.empty() || sideLen <= 1e-4f) return 1e9f;
    double sum = 0.0;
    double lo = 1e18;
    double hi = 0.0;
    for (double a : rowAreas) {
        sum += a;
        lo = std::min(lo, a);
        hi = std::max(hi, a);
    }
    if (sum <= 1e-9 || lo <= 1e-9) return 1e9f;
    const double s2 = static_cast<double>(sideLen) * static_cast<double>(sideLen);
    const double sum2 = sum * sum;
    return static_cast<float>(std::max((s2 * hi) / sum2, sum2 / (s2 * lo)));
}

void squarifyLayout(const Rect& bounds, const std::vector<SquarifyItem>& items, std::vector<SquarifyOut>& out) {
    out.clear();
    if (items.empty() || bounds.w <= 1.f || bounds.h <= 1.f) return;

    std::vector<SquarifyItem> sorted;
    sorted.reserve(items.size());
    double totalVal = 0.0;
    for (const auto& it : items) {
        if (it.value > 1e-9) {
            sorted.push_back(it);
            totalVal += it.value;
        }
    }
    if (sorted.empty() || totalVal <= 1e-9) return;
    std::stable_sort(sorted.begin(), sorted.end(), [](const SquarifyItem& a, const SquarifyItem& b) {
        return a.value > b.value;
    });

    const double totalArea = static_cast<double>(bounds.w) * static_cast<double>(bounds.h);
    Rect rem = bounds;
    size_t idx = 0;

    while (idx < sorted.size() && rem.w > 0.5f && rem.h > 0.5f) {
        const bool verticalStrip = (rem.w >= rem.h);
        const float side = verticalStrip ? rem.h : rem.w;

        std::vector<size_t> rowIndices;
        std::vector<double> rowAreas;
        double rowSum = 0.0;

        while (idx < sorted.size()) {
            const double area = (sorted[idx].value / totalVal) * totalArea;
            if (rowAreas.empty()) {
                rowIndices.push_back(sorted[idx].origIdx);
                rowAreas.push_back(area);
                rowSum += area;
                ++idx;
            } else {
                const float before = worstAspect(rowAreas, side);
                rowAreas.push_back(area);
                const float after = worstAspect(rowAreas, side);
                if (after <= before) {
                    rowIndices.push_back(sorted[idx].origIdx);
                    rowSum += area;
                    ++idx;
                } else {
                    rowAreas.pop_back();
                    break;
                }
            }
        }

        const float thickness = side > 1e-4f ? static_cast<float>(rowSum / static_cast<double>(side)) : 0.f;
        float cursor = verticalStrip ? rem.y : rem.x;
        for (size_t k = 0; k < rowIndices.size(); ++k) {
            const float len = rowSum > 1e-9 ? static_cast<float>(rowAreas[k] / rowSum) * side : 0.f;
            Rect r = verticalStrip ? Rect{ rem.x, cursor, std::min(thickness, rem.w), len }
                                   : Rect{ cursor, rem.y, len, std::min(thickness, rem.h) };
            out.push_back(SquarifyOut{ rowIndices[k], r });
            cursor += len;
        }

        if (verticalStrip) {
            const float dx = std::min(thickness, rem.w);
            rem.x += dx;
            rem.w -= dx;
        } else {
            const float dy = std::min(thickness, rem.h);
            rem.y += dy;
            rem.h -= dy;
        }
    }
}

struct TreeTile {
    std::wstring pathKey;
    std::wstring name;
    std::wstring fullPath;
    std::vector<size_t> nodePath;
    Rect rect{};
    Color color{};
    double value = 0.0;
    double rootTotal = 1.0;
    int depth = 0;         // 相对当前下钻根的深度（0 = 直接子节点，1 = 孙节点）
    bool hasChildren = false;
    bool isContainer = false;
    float headerH = 0.f;
    float alpha = 1.f;
};

struct BreadcrumbChip {
    Rect rect{};
    std::wstring label;
    size_t targetDepth = 0;
};

struct TreemapSnapshot {
    std::vector<TreeTile> tiles;
    double rootTotal = 1.0;
};

struct TreemapRuntime : ChartRuntimeBase {
    TreemapChartProps props;
    std::vector<size_t> drillPath;
    TreemapSnapshot fromSnap;
    TreemapSnapshot toSnap;
    TreemapSnapshot curSnap;
    std::vector<int> morphFromIdx;  // 过渡启动时预计算，渲染帧零堆分配查表
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredTile = -1;
    int hoveredCrumb = -1;

    Rect cachedBounds{};
    uint64_t cachedLayoutHash = 0;
    bool cachedDark = false;
    ChartChrome cachedChrome;
    Rect plotRect{};
    Rect breadcrumbRect{};
    std::vector<BreadcrumbChip> crumbs;

    void hashNode(Hasher& h, const TreemapNode& n) const {
        h.mixString(n.name);
        h.mixDouble(n.value);
        h.mixColor(n.color);
        h.mixInt(static_cast<int64_t>(n.children.size()));
        for (const auto& c : n.children) hashNode(h, c);
    }

    uint64_t computeHash() const {
        Hasher h;
        h.mixString(props.title.text);
        h.mixString(props.title.subtext);
        h.mixString(props.rootName);
        h.mixBool(props.drillDown);
        h.mixBool(props.showBreadcrumb);
        h.mixBool(props.showValues);
        h.mixBool(props.showUpperLabel);
        h.mixInt(props.visibleDepth);
        h.mixFloat(props.gap);
        h.mixFloat(props.borderRadius);
        h.mixInt(static_cast<int64_t>(drillPath.size()));
        for (size_t idx : drillPath) h.mixInt(static_cast<int64_t>(idx));
        h.mixInt(static_cast<int64_t>(props.nodes.size()));
        for (const auto& n : props.nodes) hashNode(h, n);
        h.mixPalette(props.palette);
        return h.h;
    }

    const std::vector<TreemapNode>* resolveCurrentLevel(std::vector<std::wstring>& crumbLabels,
                                                        Color& inheritedColor, bool dark) {
        crumbLabels.clear();
        crumbLabels.push_back(props.rootName.empty() ? L"全部" : props.rootName);
        inheritedColor = Color{ 0u };

        const std::vector<TreemapNode>* cur = &props.nodes;
        for (size_t depth = 0; depth < drillPath.size(); ++depth) {
            const size_t idx = drillPath[depth];
            if (idx >= cur->size() || (*cur)[idx].children.empty()) {
                drillPath.resize(depth);
                break;
            }
            const auto& node = (*cur)[idx];
            if (depth == 0) {
                inheritedColor = resolveSeriesColor(idx, node.color, props.palette, dark);
            } else if (node.color.a() != 0) {
                inheritedColor = node.color;
            }
            crumbLabels.push_back(node.name);
            cur = &node.children;
        }
        return cur;
    }

    void layoutRecursive(const std::vector<TreemapNode>& list, const Rect& area,
                         const std::vector<size_t>& basePath, const std::wstring& pathPrefix,
                         int relDepth, int maxDepth, Color parentCol, double rootTotal,
                         bool dark, std::vector<TreeTile>& out) const {
        if (list.empty() || area.w < 2.f || area.h < 2.f) return;

        std::vector<SquarifyItem> items;
        items.reserve(list.size());
        for (size_t i = 0; i < list.size(); ++i) {
            const double v = treemapNodeSum(list[i]);
            if (v > 1e-9) items.push_back(SquarifyItem{ i, v });
        }
        std::vector<SquarifyOut> rects;
        squarifyLayout(area, items, rects);

        const float halfGap = props.gap * 0.5f;
        for (size_t k = 0; k < rects.size(); ++k) {
            const size_t i = rects[k].origIdx;
            const auto& node = list[i];
            const double val = treemapNodeSum(node);
            const Rect r = rects[k].rect.inset(halfGap);
            if (r.w < 1.f || r.h < 1.f) continue;

            Color col = parentCol;
            if (node.color.a() != 0) {
                col = node.color;
            } else if (col.a() == 0) {
                col = resolveSeriesColor(i, Color{ 0u }, props.palette, dark);
            } else {
                const float shift = ((static_cast<int>(k) % 4) - 1.5f) * 0.045f + (dark ? 0.02f : 0.04f);
                col = col.adjustLightness(shift);
            }

            std::vector<size_t> nPath = basePath;
            nPath.push_back(i);
            std::wstring idxKey;
            for (size_t p : nPath) {
                if (!idxKey.empty()) idxKey.push_back(L'/');
                idxKey += std::to_wstring(p);
            }
            const std::wstring fullName = pathPrefix.empty() ? node.name : (pathPrefix + L" / " + node.name);
            const bool canExpand = !node.children.empty() && (relDepth + 1 < maxDepth) && (r.w >= 34.f && r.h >= 34.f);

            TreeTile tile;
            tile.pathKey = std::move(idxKey);
            tile.name = node.name;
            tile.fullPath = fullName;
            tile.nodePath = nPath;
            tile.rect = r;
            tile.color = col;
            tile.value = val;
            tile.rootTotal = rootTotal;
            tile.depth = relDepth;
            tile.hasChildren = !node.children.empty();
            tile.isContainer = canExpand;
            tile.headerH = (canExpand && props.showUpperLabel && r.h >= 46.f) ? 19.f : 0.f;
            tile.alpha = 1.f;
            out.push_back(tile);

            if (canExpand) {
                const float innerPad = std::max(1.5f, props.gap);
                const Rect inner{ r.x + innerPad, r.y + tile.headerH + innerPad,
                                  std::max(0.f, r.w - innerPad * 2.f),
                                  std::max(0.f, r.h - tile.headerH - innerPad * 2.f) };
                layoutRecursive(node.children, inner, nPath, fullName, relDepth + 1, maxDepth,
                                col, rootTotal, dark, out);
            }
        }
    }

    TreemapSnapshot buildTargetSnapshot(const Rect& bounds, const ChartTheme& theme) {
        TreemapSnapshot snap;
        ChartLegend noLegend;
        noLegend.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, noLegend, {}, theme, 0, false);

        Rect area = cachedChrome.contentRect.inset(4.f);
        std::vector<std::wstring> crumbLabels;
        Color inheritedCol{ 0u };
        const std::vector<TreemapNode>* level = resolveCurrentLevel(crumbLabels, inheritedCol, theme.dark);

        const bool showCrumb = props.showBreadcrumb && props.drillDown;
        if (showCrumb && area.h > 64.f) {
            const float ch = 22.f;
            breadcrumbRect = Rect{ area.x, area.bottom() - ch, area.w, ch };
            area.h -= (ch + 6.f);
        } else {
            breadcrumbRect = Rect{};
        }
        plotRect = area;

        // 排布底部面包屑按钮
        crumbs.clear();
        if (!breadcrumbRect.empty()) {
            float cx = breadcrumbRect.x;
            for (size_t i = 0; i < crumbLabels.size(); ++i) {
                const Size sz = measureText(crumbLabels[i], theme.fontAxis, 140.f, false);
                const float cw = sz.w + 14.f;
                if (cx + cw > breadcrumbRect.right() && i > 0) break;
                crumbs.push_back(BreadcrumbChip{ Rect{ cx, breadcrumbRect.y + 1.f, cw, breadcrumbRect.h - 2.f },
                                                 crumbLabels[i], i });
                cx += cw + 14.f;
            }
        }

        double total = 0.0;
        for (const auto& n : *level) total += treemapNodeSum(n);
        snap.rootTotal = std::max(1e-9, total);
        if (total <= 1e-9) return snap;

        const std::wstring prefix = crumbLabels.size() > 1 ? crumbLabels.back() : L"";
        const int maxD = std::clamp(props.visibleDepth, 1, 3);
        layoutRecursive(*level, plotRect, drillPath, prefix, 0, maxD, inheritedCol, snap.rootTotal, theme.dark, snap.tiles);
        return snap;
    }

    void prepareMorphMap() {
        std::vector<std::wstring> fk, tk;
        fk.reserve(fromSnap.tiles.size());
        tk.reserve(toSnap.tiles.size());
        for (const auto& t : fromSnap.tiles) fk.push_back(t.pathKey);
        for (const auto& t : toSnap.tiles) tk.push_back(t.pathKey);
        buildMorphIndexMap(fk, tk, morphFromIdx);
    }

    const TreemapSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        curSnap.rootTotal = toSnap.rootTotal;
        curSnap.tiles.resize(toSnap.tiles.size());
        const Point ctr = plotRect.center();
        for (size_t i = 0; i < toSnap.tiles.size(); ++i) {
            const auto& dst = toSnap.tiles[i];
            const int srcIdx = i < morphFromIdx.size() ? morphFromIdx[i] : -1;
            TreeTile o = dst;
            if (srcIdx >= 0 && static_cast<size_t>(srcIdx) < fromSnap.tiles.size()) {
                const auto& src = fromSnap.tiles[static_cast<size_t>(srcIdx)];
                o.rect = Rect{
                    anim::lerp(src.rect.x, dst.rect.x, t),
                    anim::lerp(src.rect.y, dst.rect.y, t),
                    anim::lerp(src.rect.w, dst.rect.w, t),
                    anim::lerp(src.rect.h, dst.rect.h, t),
                };
                o.value = src.value + (dst.value - src.value) * t;
                o.alpha = 1.f;
            } else {
                const float sx = anim::lerp(ctr.x, dst.rect.x, t);
                const float sy = anim::lerp(ctr.y, dst.rect.y, t);
                o.rect = Rect{ sx, sy, dst.rect.w * t, dst.rect.h * t };
                o.alpha = t;
            }
            curSnap.tiles[i] = std::move(o);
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
            cachedLayoutHash = h;
            toSnap = buildTargetSnapshot(bounds, theme);
            fromSnap = toSnap;
            if (props.animation.enabled) {
                enterClock.start(nowMs, props.animation.enterDurationMs, props.animation.easing);
            }
        } else if (dataChanged || forceTransition) {
            fromSnap = sampleSnapshot(nowMs);
            lastDataHash = h;
            cachedLayoutHash = h;
            toSnap = buildTargetSnapshot(bounds, theme);
            if (props.animation.enabled) {
                prepareMorphMap();
                updateClock.start(nowMs, props.animation.updateDurationMs, props.animation.easing);
            } else {
                fromSnap = toSnap;
                updateClock.active = false;
            }
        } else {
            // 仅窗口尺寸或亮暗主题变更，直接重排避免滞后
            toSnap = buildTargetSnapshot(bounds, theme);
            fromSnap = toSnap;
            updateClock.active = false;
        }
    }
};

struct TreemapVisual : VisualBase {
    std::shared_ptr<TreemapRuntime> rt;
};

Size measureTreemapChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 500.f, 270.f);
}

void drawTreemapChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const TreemapVisual*>(raw);
    TreemapRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const TreemapSnapshot& cur = rt.sampleSnapshot(nowMs);
    if (cur.tiles.empty()) {
        drawChartEmpty(canvas, rt.cachedChrome.contentRect, rt.props.emptyText, theme);
        return;
    }

    const float maxDelay = 160.f;
    bool animating = false;
    if (rt.enterClock.active) {
        if (rt.enterClock.finished(nowMs, maxDelay)) rt.enterClock.active = false;
        else animating = true;
    }
    if (rt.updateClock.active) {
        if (rt.updateClock.finished(nowMs)) rt.updateClock.active = false;
        else animating = true;
    }

    // 命中测试（后绘制的子块优先命中）
    int hit = -1;
    int hitCrumb = -1;
    if (rt.pointerInside) {
        for (size_t i = 0; i < rt.crumbs.size(); ++i) {
            if (rt.crumbs[i].rect.contains(rt.pointerWindow)) {
                hitCrumb = static_cast<int>(i);
                break;
            }
        }
        if (hitCrumb < 0) {
            for (int i = static_cast<int>(cur.tiles.size()) - 1; i >= 0; --i) {
                if (cur.tiles[static_cast<size_t>(i)].rect.contains(rt.pointerWindow)) {
                    hit = i;
                    break;
                }
            }
        }
    }
    rt.hoveredTile = hit;
    rt.hoveredCrumb = hitCrumb;

    const float totalTiles = static_cast<float>(std::max<size_t>(1, cur.tiles.size()));
    for (size_t i = 0; i < cur.tiles.size(); ++i) {
        const auto& tile = cur.tiles[i];
        const float delay = (static_cast<float>(i) / totalTiles) * maxDelay;
        const float ep = rt.enterClock.progress(nowMs, delay);
        if (ep <= 0.01f) continue;

        const float scale = 0.90f + 0.10f * ep;
        const float rw = tile.rect.w * scale;
        const float rh = tile.rect.h * scale;
        const Rect r{ tile.rect.x + (tile.rect.w - rw) * 0.5f, tile.rect.y + (tile.rect.h - rh) * 0.5f, rw, rh };
        if (r.w < 1.f || r.h < 1.f) continue;

        const bool isHov = (static_cast<int>(i) == hit);
        const float rad = std::min(rt.props.borderRadius, std::min(r.w, r.h) * 0.25f);
        const float a = tile.alpha * ep;

        Color fillCol = tile.color;
        if (tile.isContainer) {
            fillCol = fillCol.adjustLightness(theme.dark ? -0.14f : -0.06f);
        }
        if (isHov) fillCol = fillCol.adjustLightness(theme.dark ? 0.08f : 0.05f);

        if (rad <= 0.5f) canvas.fillRect(r, fillCol.withAlpha(a));
        else canvas.fillRoundRect(r, rad, fillCol.withAlpha(a));

        if (isHov) {
            canvas.strokeRoundRect(r.inset(0.5f), rad, theme.textPrimary.withAlpha(0.85f * a), 1.6f);
        } else if (tile.isContainer) {
            canvas.strokeRoundRect(r, rad, theme.cardBg.withAlpha(0.35f * a), 1.f);
        }

        // 标题与数值文本
        if (ep > 0.55f) {
            const Color txtCol = isLightColor(fillCol) ? Color::rgb(0x0F172Au).withAlpha(a)
                                                       : Color::rgb(0xFFFFFFu).withAlpha(a);
            const Color subCol = txtCol.withAlpha(0.78f * a);

            if (tile.isContainer && tile.headerH > 0.f && r.w >= 42.f) {
                canvas.pushClip(Rect{ r.x + 5.f, r.y, r.w - 10.f, tile.headerH });
                drawAlignedText(canvas, tile.name, theme.fontValue, { r.x + 6.f, r.y + tile.headerH * 0.5f + 1.f },
                                Align::Start, Align::Center, txtCol);
                canvas.popClip();
            } else if (!tile.isContainer && r.w >= 34.f && r.h >= 20.f) {
                canvas.pushClip(r.inset(4.f));
                if (rt.props.showValues && r.h >= 38.f && r.w >= 54.f) {
                    drawAlignedText(canvas, tile.name, theme.fontValue, { r.x + 7.f, r.y + 8.f },
                                    Align::Start, Align::Start, txtCol);
                    const double pct = tile.rootTotal > 1e-9 ? (tile.value / tile.rootTotal * 100.0) : 0.0;
                    const std::wstring valLine = formatNumber(tile.value, 1, true) + L" (" + formatNumber(pct, 1) + L"%)";
                    drawAlignedText(canvas, valLine, theme.fontAxis, { r.x + 7.f, r.y + 24.f },
                                    Align::Start, Align::Start, subCol);
                } else {
                    drawAlignedText(canvas, tile.name, theme.fontAxis, r.center(),
                                    Align::Center, Align::Center, txtCol);
                }
                canvas.popClip();
            }
        }
    }

    // 底部交互面包屑路径
    if (!rt.crumbs.empty()) {
        const Color primary = Tok::color(Tk::kColorPrimary);
        for (size_t i = 0; i < rt.crumbs.size(); ++i) {
            const auto& c = rt.crumbs[i];
            const bool isLast = (i + 1 == rt.crumbs.size());
            const bool isHov = (static_cast<int>(i) == hitCrumb);
            const Color bg = isLast ? primary.withAlpha(theme.dark ? 0.28f : 0.14f)
                                    : (isHov ? theme.barTrack.adjustLightness(theme.dark ? 0.08f : -0.06f) : theme.barTrack);
            canvas.fillRoundRect(c.rect, 4.f, bg);
            const Color tc = isLast ? primary : (isHov ? theme.textPrimary : theme.textSecondary);
            drawAlignedText(canvas, c.label, theme.fontAxis, c.rect.center(), Align::Center, Align::Center, tc);
            if (!isLast) {
                drawAlignedText(canvas, L"›", theme.fontAxis, { c.rect.right() + 7.f, c.rect.center().y },
                                Align::Center, Align::Center, theme.textMuted);
            }
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hit >= 0 && static_cast<size_t>(hit) < cur.tiles.size()) {
        const auto& tile = cur.tiles[static_cast<size_t>(hit)];
        const double pct = tile.rootTotal > 1e-9 ? (tile.value / tile.rootTotal * 100.0) : 0.0;
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = tile.fullPath;
        tip.rows.push_back({ tile.color, L"数值",
                             rt.props.tooltip.valueFormatter
                                 ? rt.props.tooltip.valueFormatter(tile.depth, hit, tile.value)
                                 : formatNumber(tile.value, 2),
                             true });
        tip.rows.push_back({ theme.textMuted, L"当前占比", formatNumber(pct, 1) + L"%", false });
        if (tile.hasChildren && rt.props.drillDown) {
            tip.rows.push_back({ Tok::color(Tk::kColorPrimary), L"操作", L"点击下钻展开", false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void TreemapChart(const TreemapChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<TreemapRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<TreemapRuntime>();
    std::shared_ptr<TreemapRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<TreemapVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureTreemapChart;
    spec.draw = drawTreemapChart;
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
        if (e.type == EventType::PointerDown && e.button == 0) {
            if (rt->hoveredCrumb >= 0 && static_cast<size_t>(rt->hoveredCrumb) < rt->crumbs.size()) {
                const size_t targetDepth = rt->crumbs[static_cast<size_t>(rt->hoveredCrumb)].targetDepth;
                if (targetDepth < rt->drillPath.size()) {
                    rt->drillPath.resize(targetDepth);
                    rt->syncLayout(rt->cachedBounds, resolveChartTheme(), animationNowMs(), true);
                    requestRedraw();
                    e.stop();
                    return true;
                }
            }
            if (rt->hoveredTile >= 0 && static_cast<size_t>(rt->hoveredTile) < rt->toSnap.tiles.size()) {
                const auto& tile = rt->toSnap.tiles[static_cast<size_t>(rt->hoveredTile)];
                if (rt->props.onItemClick) {
                    ChartHit hit;
                    hit.seriesIndex = tile.depth;
                    hit.dataIndex = rt->hoveredTile;
                    hit.itemName = tile.name;
                    hit.value = tile.value;
                    rt->props.onItemClick(hit);
                }
                if (rt->props.drillDown && tile.hasChildren && !tile.nodePath.empty()) {
                    rt->drillPath = tile.nodePath;
                    rt->syncLayout(rt->cachedBounds, resolveChartTheme(), animationNowMs(), true);
                    requestRedraw();
                    e.stop();
                    return true;
                }
            }
        }
        return false;
    };

    Emit(spec, m);
}

}  // namespace el::ui
