// 旭日图实现（ECharts 全能力对齐版）：
// 支持多层级环形扇区递归排版（复用圆角扇区构建器）、自适应切向/径向不倒置文字、
// 点击任意父扇区平滑下钻放大 360° 与点击中心圆返回上一级、悬停祖先/子孙链路高亮与零重组动画。
#include "chart_core.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::ui {
namespace {

using namespace chart_detail;

double sunburstNodeSum(const SunburstNode& n) {
    if (n.children.empty()) return std::max(0.0, std::isfinite(n.value) ? n.value : 0.0);
    double s = 0.0;
    for (const auto& c : n.children) s += sunburstNodeSum(c);
    return s > 0.0 ? s : std::max(0.0, std::isfinite(n.value) ? n.value : 0.0);
}

int sunburstMaxDepth(const std::vector<SunburstNode>& list) {
    int md = 0;
    for (const auto& n : list) {
        if (sunburstNodeSum(n) <= 1e-9) continue;
        md = std::max(md, 1 + sunburstMaxDepth(n.children));
    }
    return md;
}

struct SunSector {
    std::wstring pathKey;
    std::wstring name;
    std::wstring fullPath;
    std::vector<size_t> nodePath;
    int depth = 0;         // 相对当前显示根的环层（0, 1, 2...）
    int parentIdx = -1;
    float a0 = 0.f;        // 弧度
    float a1 = 0.f;
    float r0Ratio = 0.f;   // 相对主外半径的比例
    float r1Ratio = 0.f;
    Color color{};
    double value = 0.0;
    double rootTotal = 1.0;
    float labelWidth = 0.f;
    bool hasChildren = false;
};

struct SunburstSnapshot {
    std::vector<SunSector> sectors;
    double rootTotal = 1.0;
    std::wstring centerLabel;
    int maxDepth = 1;
};

struct SunburstRuntime : ChartRuntimeBase {
    SunburstChartProps props;
    std::vector<size_t> drillPath;
    SunburstSnapshot fromSnap;
    SunburstSnapshot toSnap;
    SunburstSnapshot curSnap;
    std::vector<int> morphFromIdx;
    TransitionClock enterClock;
    TransitionClock updateClock;

    int hoveredIdx = -1;
    bool hoveredCenter = false;

    Rect cachedBounds{};
    bool cachedDark = false;
    ChartChrome cachedChrome;
    Point center{};
    float outerR = 80.f;
    float innerR = 16.f;

    void hashNode(Hasher& h, const SunburstNode& n) const {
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
        h.mixFloat(props.innerRadiusRatio);
        h.mixFloat(props.outerRadiusRatio);
        h.mixFloat(props.padAngleDeg);
        h.mixFloat(props.borderRadius);
        h.mixBool(props.showLabels);
        h.mixBool(props.sortDescending);
        h.mixInt(static_cast<int64_t>(drillPath.size()));
        for (size_t idx : drillPath) h.mixInt(static_cast<int64_t>(idx));
        h.mixInt(static_cast<int64_t>(props.nodes.size()));
        for (const auto& n : props.nodes) hashNode(h, n);
        h.mixPalette(props.palette);
        return h.h;
    }

    const std::vector<SunburstNode>* resolveCurrentLevel(std::wstring& outCenterLabel, Color& inheritedCol, bool dark) {
        outCenterLabel = L"";
        inheritedCol = Color{ 0u };
        const std::vector<SunburstNode>* cur = &props.nodes;
        for (size_t d = 0; d < drillPath.size(); ++d) {
            const size_t idx = drillPath[d];
            if (idx >= cur->size() || (*cur)[idx].children.empty()) {
                drillPath.resize(d);
                break;
            }
            const auto& node = (*cur)[idx];
            if (d == 0) inheritedCol = resolveSeriesColor(idx, node.color, props.palette, dark);
            else if (node.color.a() != 0) inheritedCol = node.color;
            outCenterLabel = node.name;
            cur = &node.children;
        }
        return cur;
    }

    void collectRecursive(const std::vector<SunburstNode>& list, const std::vector<size_t>& basePath,
                          const std::wstring& pathPrefix, int relDepth, int totalDepth, int parentIdx,
                          float spanA0, float spanA1, Color parentCol, double rootTotal, const ChartTheme& theme,
                          std::vector<SunSector>& out) const {
        if (list.empty() || spanA1 - spanA0 <= 1e-4f || relDepth >= totalDepth) return;

        std::vector<size_t> order;
        order.reserve(list.size());
        double levelSum = 0.0;
        for (size_t i = 0; i < list.size(); ++i) {
            const double v = sunburstNodeSum(list[i]);
            if (v > 1e-9) {
                order.push_back(i);
                levelSum += v;
            }
        }
        if (order.empty() || levelSum <= 1e-9) return;
        if (props.sortDescending) {
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return sunburstNodeSum(list[a]) > sunburstNodeSum(list[b]);
            });
        }

        const float inR = std::clamp(props.innerRadiusRatio, 0.06f, 0.45f);
        const float ringSpan = (1.f - inR) / static_cast<float>(std::max(1, totalDepth));
        const float r0 = inR + static_cast<float>(relDepth) * ringSpan;
        const float r1 = inR + static_cast<float>(relDepth + 1) * ringSpan - 0.016f;

        float cursor = spanA0;
        const float totalSweep = spanA1 - spanA0;
        for (size_t k = 0; k < order.size(); ++k) {
            const size_t i = order[k];
            const auto& node = list[i];
            const double val = sunburstNodeSum(node);
            const float sweep = static_cast<float>(val / levelSum) * totalSweep;
            const float a0 = cursor;
            const float a1 = cursor + sweep;
            cursor = a1;

            Color col = parentCol;
            if (node.color.a() != 0) {
                col = node.color;
            } else if (col.a() == 0) {
                col = resolveSeriesColor(i, Color{ 0u }, props.palette, theme.dark);
            } else {
                const float lightDelta = (theme.dark ? -0.04f : 0.07f) + ((static_cast<int>(k) % 3) - 1) * 0.035f;
                col = col.adjustLightness(lightDelta);
            }

            std::vector<size_t> nPath = basePath;
            nPath.push_back(i);
            std::wstring idxKey;
            for (size_t p : nPath) {
                if (!idxKey.empty()) idxKey.push_back(L'/');
                idxKey += std::to_wstring(p);
            }
            const std::wstring full = pathPrefix.empty() ? node.name : (pathPrefix + L" / " + node.name);

            const int myIdx = static_cast<int>(out.size());
            SunSector sec;
            sec.pathKey = std::move(idxKey);
            sec.name = node.name;
            sec.fullPath = full;
            sec.nodePath = nPath;
            sec.depth = relDepth;
            sec.parentIdx = parentIdx;
            sec.a0 = a0;
            sec.a1 = a1;
            sec.r0Ratio = r0;
            sec.r1Ratio = std::max(r0 + 0.02f, r1);
            sec.color = col;
            sec.value = val;
            sec.rootTotal = rootTotal;
            sec.labelWidth = props.showLabels ? measureText(node.name, theme.fontAxis, 80.f, false).w : 0.f;
            sec.hasChildren = !node.children.empty();
            out.push_back(sec);

            if (!node.children.empty()) {
                collectRecursive(node.children, nPath, full, relDepth + 1, totalDepth, myIdx,
                                 a0, a1, col, rootTotal, theme, out);
            }
        }
    }

    SunburstSnapshot buildTargetSnapshot(const Rect& bounds, const ChartTheme& theme) {
        SunburstSnapshot snap;
        ChartLegend noLegend;
        noLegend.show = false;
        cachedChrome = layoutChartChrome(bounds, props.title, noLegend, {}, theme, 0, false);

        const Rect& area = cachedChrome.contentRect;
        center = area.center();
        outerR = std::max(20.f, std::min(area.w, area.h) * 0.5f * std::clamp(props.outerRadiusRatio, 0.5f, 0.98f));
        innerR = outerR * std::clamp(props.innerRadiusRatio, 0.06f, 0.45f);

        Color inheritedCol{ 0u };
        const std::vector<SunburstNode>* level = resolveCurrentLevel(snap.centerLabel, inheritedCol, theme.dark);

        double total = 0.0;
        for (const auto& n : *level) total += sunburstNodeSum(n);
        snap.rootTotal = std::max(1e-9, total);
        if (total <= 1e-9) return snap;

        snap.maxDepth = std::max(1, sunburstMaxDepth(*level));
        const float startRad = -kPi * 0.5f;
        collectRecursive(*level, drillPath, snap.centerLabel, 0, snap.maxDepth, -1,
                         startRad, startRad + kTwoPi, inheritedCol, snap.rootTotal, theme, snap.sectors);
        return snap;
    }

    void prepareMorphMap() {
        std::vector<std::wstring> fk, tk;
        fk.reserve(fromSnap.sectors.size());
        tk.reserve(toSnap.sectors.size());
        for (const auto& s : fromSnap.sectors) fk.push_back(s.pathKey);
        for (const auto& s : toSnap.sectors) tk.push_back(s.pathKey);
        buildMorphIndexMap(fk, tk, morphFromIdx);
    }

    const SunburstSnapshot& sampleSnapshot(double nowMs) {
        if (!updateClock.active) return toSnap;
        const float t = updateClock.progress(nowMs);
        if (t >= 1.f) return toSnap;

        curSnap = toSnap;
        for (size_t i = 0; i < curSnap.sectors.size(); ++i) {
            auto& o = curSnap.sectors[i];
            const int srcIdx = i < morphFromIdx.size() ? morphFromIdx[i] : -1;
            if (srcIdx >= 0 && static_cast<size_t>(srcIdx) < fromSnap.sectors.size()) {
                const auto& src = fromSnap.sectors[static_cast<size_t>(srcIdx)];
                o.a0 = anim::lerp(src.a0, o.a0, t);
                o.a1 = anim::lerp(src.a1, o.a1, t);
                o.r0Ratio = anim::lerp(src.r0Ratio, o.r0Ratio, t);
                o.r1Ratio = anim::lerp(src.r1Ratio, o.r1Ratio, t);
            } else {
                const float mid = (o.a0 + o.a1) * 0.5f;
                o.a0 = anim::lerp(mid, o.a0, t);
                o.a1 = anim::lerp(mid, o.a1, t);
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

struct SunburstVisual : VisualBase {
    std::shared_ptr<SunburstRuntime> rt;
};

Size measureSunburstChart(const void*, const Constraints& c) {
    return measureChartDefault(c, 420.f, 270.f);
}

bool isAncestorOf(const std::vector<SunSector>& secs, int anc, int node) {
    int cur = node;
    while (cur >= 0) {
        if (cur == anc) return true;
        cur = secs[static_cast<size_t>(cur)].parentIdx;
    }
    return false;
}

void drawSunburstChart(const void* raw, Canvas& canvas) {
    const auto& visual = *static_cast<const SunburstVisual*>(raw);
    SunburstRuntime& rt = *visual.rt;
    const Rect& bounds = visual.bounds;
    if (bounds.w < 20.f || bounds.h < 20.f) return;

    const double nowMs = animationNowMs();
    const float dt = rt.computeDt(nowMs);
    const ChartTheme theme = resolveChartTheme();

    rt.syncLayout(bounds, theme, nowMs);
    drawChartChrome(canvas, rt.cachedChrome, rt.props.title, {}, -1, theme);

    const SunburstSnapshot& cur = rt.sampleSnapshot(nowMs);
    if (cur.sectors.empty()) {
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

    const Point ctr = rt.center;
    const float outerR = rt.outerR;
    const float innerR = rt.innerR;

    // 命中测试
    int hit = -1;
    bool hitCtr = false;
    if (rt.pointerInside) {
        const float dx = rt.pointerWindow.x - ctr.x;
        const float dy = rt.pointerWindow.y - ctr.y;
        const float dist = std::hypot(dx, dy);
        if (dist <= innerR) {
            hitCtr = !rt.drillPath.empty() && rt.props.drillDown;
        } else if (dist <= outerR + 4.f) {
            float ang = std::atan2(dy, dx);
            const float startRad = -kPi * 0.5f;
            while (ang < startRad) ang += kTwoPi;
            while (ang >= startRad + kTwoPi) ang -= kTwoPi;
            const float ratio = dist / std::max(1.f, outerR);
            for (size_t i = 0; i < cur.sectors.size(); ++i) {
                const auto& s = cur.sectors[i];
                if (ratio >= s.r0Ratio && ratio <= s.r1Ratio + 0.015f && ang >= s.a0 && ang <= s.a1) {
                    hit = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    rt.hoveredIdx = hit;
    rt.hoveredCenter = hitCtr;

    const float startRad = -kPi * 0.5f;
    const float padRad = rt.props.padAngleDeg * kDegToRad;

    Path secPath;
    for (size_t i = 0; i < cur.sectors.size(); ++i) {
        const auto& s = cur.sectors[i];
        const float a0 = startRad + (s.a0 - startRad) * enterT;
        const float a1 = startRad + (s.a1 - startRad) * enterT;
        const float sweep = a1 - a0;
        if (sweep <= 0.005f) continue;

        const float pad = std::min(padRad * 0.5f, sweep * 0.22f);
        const float r0 = s.r0Ratio * outerR;
        const float r1 = s.r1Ratio * outerR + (static_cast<int>(i) == hit ? 2.5f : 0.f);

        const bool inLineage = (hit < 0) || isAncestorOf(cur.sectors, static_cast<int>(i), hit) ||
                               isAncestorOf(cur.sectors, hit, static_cast<int>(i));
        const float alpha = inLineage ? 1.f : 0.30f;
        Color col = (static_cast<int>(i) == hit) ? s.color.adjustLightness(theme.dark ? 0.08f : 0.05f) : s.color;

        secPath.clear();
        buildSectorPath(secPath, ctr.x, ctr.y, r0, r1, a0 + pad, a1 - pad, rt.props.borderRadius);
        canvas.fillPath(secPath, col.withAlpha(alpha));
        if (rt.props.padAngleDeg <= 0.5f) {
            canvas.strokePath(secPath, theme.cardBg.withAlpha(0.75f), 0.9f);
        }

        // 自适应弧内文字（不倒置，使用快照期缓存的标签宽避免每帧重建 TextLayout）
        if (rt.props.showLabels && enterT > 0.72f) {
            const float midA = (a0 + a1) * 0.5f;
            const float midR = (r0 + r1) * 0.5f;
            const float arcLen = midR * (sweep - pad * 2.f);
            const float thick = r1 - r0;
            if (arcLen >= 18.f && thick >= 14.f) {
                const float lx = ctr.x + std::cos(midA) * midR;
                const float ly = ctr.y + std::sin(midA) * midR;
                const float tw = s.labelWidth;
                const bool radialFit = (thick >= tw + 6.f && arcLen >= 13.f);
                const bool tangFit = (arcLen >= tw + 6.f && thick >= 14.f);
                if (radialFit || tangFit) {
                    float deg = (radialFit && !tangFit) ? (midA / kDegToRad) : (midA / kDegToRad + 90.f);
                    while (deg > 90.f) deg -= 180.f;
                    while (deg < -90.f) deg += 180.f;
                    const Color txtCol = isLightColor(col) ? Color::rgb(0x0F172Au).withAlpha(alpha)
                                                           : Color::rgb(0xFFFFFFu).withAlpha(alpha);
                    drawAlignedText(canvas, s.name, theme.fontAxis, { lx, ly }, Align::Center, Align::Center, txtCol, deg);
                }
            }
        }
    }

    // 中心圆（下钻状态时可点击返回上一级）
    if (innerR >= 10.f) {
        const Rect cRect{ ctr.x - innerR + 1.f, ctr.y - innerR + 1.f, (innerR - 1.f) * 2.f, (innerR - 1.f) * 2.f };
        const bool canBack = !rt.drillPath.empty() && rt.props.drillDown;
        const Color cBg = hitCtr ? Tok::color(Tk::kColorPrimary).withAlpha(0.18f) : theme.cardBg;
        canvas.fillEllipse(cRect, cBg);
        if (canBack) {
            canvas.strokeRoundRect(cRect, innerR - 1.f, Tok::color(Tk::kColorPrimary).withAlpha(hitCtr ? 0.9f : 0.45f), 1.4f);
            const std::wstring lbl = rt.props.rootName.empty() ? L"‹ 返回" : (L"‹ " + rt.props.rootName);
            drawAlignedText(canvas, lbl, theme.fontAxis, ctr, Align::Center, Align::Center,
                            Tok::color(Tk::kColorPrimary));
        }
    }

    // Tooltip
    TooltipContent tip;
    if (rt.props.tooltip.show && hit >= 0 && static_cast<size_t>(hit) < cur.sectors.size()) {
        const auto& s = cur.sectors[static_cast<size_t>(hit)];
        const double pct = s.rootTotal > 1e-9 ? (s.value / s.rootTotal * 100.0) : 0.0;
        tip.visible = true;
        tip.anchor = rt.pointerWindow;
        tip.title = s.fullPath;
        tip.rows.push_back({ s.color, L"数值",
                             rt.props.tooltip.valueFormatter
                                 ? rt.props.tooltip.valueFormatter(s.depth, hit, s.value)
                                 : formatNumber(s.value, 2),
                             true });
        tip.rows.push_back({ theme.textMuted, L"当前占比", formatNumber(pct, 1) + L"%", false });
        if (s.hasChildren && rt.props.drillDown) {
            tip.rows.push_back({ Tok::color(Tk::kColorPrimary), L"操作", L"点击下钻放大", false });
        }
    }
    animating |= rt.tooltip.stepAndDraw(canvas, bounds, tip, dt, theme);

    if (animating) scheduleRedrawTick(16.0);
}

}  // namespace

void SunburstChart(const SunburstChartProps& props, Modifier m) {
    auto state = UseState<std::shared_ptr<SunburstRuntime>>(nullptr);
    if (!state.peek()) state.mutate() = std::make_shared<SunburstRuntime>();
    std::shared_ptr<SunburstRuntime> rt = state.peek();
    rt->props = props;

    auto visual = std::make_shared<SunburstVisual>();
    visual->rt = rt;

    EmitSpec spec;
    spec.kind = ComponentKind::Chart;
    spec.visual = visual;
    spec.measure = measureSunburstChart;
    spec.draw = drawSunburstChart;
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
            if (rt->hoveredCenter && !rt->drillPath.empty() && rt->props.drillDown) {
                rt->drillPath.pop_back();
                rt->syncLayout(rt->cachedBounds, resolveChartTheme(), animationNowMs(), true);
                requestRedraw();
                e.stop();
                return true;
            }
            if (rt->hoveredIdx >= 0 && static_cast<size_t>(rt->hoveredIdx) < rt->toSnap.sectors.size()) {
                const auto& s = rt->toSnap.sectors[static_cast<size_t>(rt->hoveredIdx)];
                if (rt->props.onItemClick) {
                    ChartHit hit;
                    hit.seriesIndex = s.depth;
                    hit.dataIndex = rt->hoveredIdx;
                    hit.itemName = s.name;
                    hit.value = s.value;
                    rt->props.onItemClick(hit);
                }
                if (rt->props.drillDown && s.hasChildren && !s.nodePath.empty()) {
                    rt->drillPath = s.nodePath;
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
