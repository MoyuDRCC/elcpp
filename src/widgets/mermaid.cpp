// Mermaid 声明式组件实现：
// 1) UseMemo 按 (code, fontSize, wrappingWidth, uiFont) 缓存不可变 CompiledDiagram（与容器尺寸、亮暗主题完全解耦）
// 2) 原生图种（Flowchart/Sequence/State/Class/ER/Gantt）支持 Roam 缩放平移、悬停一跳高亮、节点点击与悬浮工具条
// 3) 统计/树图（Pie/XY/Radar/Sankey/Treemap/Mindmap）零开销桥接 elcpp 既有图表内核
#include "el/widgets/mermaid.h"

#include "el/core/theme.h"
#include "el/widgets/chart.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>

namespace el::ui {
#if defined(EL_HAS_MERMAID)
namespace {

struct MermaidCache {
    uint64_t key = 0;
    std::wstring code;
    std::wstring uiFontFamily;
    mermaid::CompiledDiagram compiled;
    bool valid = false;

    // 交互态（零重组更新，仅触发 requestRedraw）
    float userZoom = 1.f;
    Point userPan{};
    bool userTransformed = false;
    bool dragging = false;
    bool draggedMoved = false;
    Point dragLastPos{};
    std::wstring hoveredNodeId;
    std::wstring selectedNodeId;
    int hoveredTool = -1;       // 0:-  1:+  2:Fit  3:1:1  4:Copy
    bool copied = false;
    double lastClickMs = 0.0;
    uint64_t lastNotifiedKey = 0;
};

struct MermaidVisual : VisualBase {
    std::wstring code;
    MermaidTheme themeOverride;
    float fontSize = 13.f;
    float wrappingWidth = 210.f;
    float padding = 16.f;
    bool framed = true;
    bool interactive = true;
    bool ctrlWheelZoom = true;
    bool fitToView = true;
    bool showToolbar = true;
    bool showErrorDetail = true;
    float minZoom = 0.25f;
    float maxZoom = 4.0f;
    FontSpec uiFont;
    Semantics sem;
    std::shared_ptr<MermaidCache> cache;
};

uint64_t hashMermaidInput(std::wstring_view code, float fontSize, float wrappingWidth, const FontSpec& uiFont) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(static_cast<uint64_t>(code.size()));
    for (wchar_t c : code) mix(static_cast<uint64_t>(c));
    mix(static_cast<uint64_t>(std::lround(fontSize * 100.f)));
    mix(static_cast<uint64_t>(std::lround(wrappingWidth * 10.f)));
    if (uiFont.family) {
        for (const wchar_t* p = uiFont.family; *p; ++p) mix(static_cast<uint64_t>(*p));
    }
    mix(static_cast<uint64_t>(uiFont.weight));
    return h;
}

const mermaid::CompiledDiagram& ensureCompiled(MermaidCache& cache, std::wstring_view code,
                                               float fontSize, float wrappingWidth, const FontSpec& uiFont) {
    const uint64_t key = hashMermaidInput(code, fontSize, wrappingWidth, uiFont);
    const std::wstring_view fam = uiFont.family ? std::wstring_view(uiFont.family) : std::wstring_view{};
    if (cache.valid && cache.key == key && cache.code == code && cache.uiFontFamily == fam) {
        return cache.compiled;
    }

    mermaid::CompileOptions opt;
    opt.baseFontSize = fontSize;
    opt.wrappingWidth = wrappingWidth;
    opt.shaper = shaperOrNull();
    opt.uiFont = uiFont;

    cache.key = key;
    cache.code.assign(code.begin(), code.end());
    cache.uiFontFamily.assign(fam.begin(), fam.end());
    cache.compiled = mermaid::compileDiagram(code, opt);
    cache.valid = true;
    // 内容变更时重置缩放/平移，避免视图飘在画布外
    cache.userZoom = 1.f;
    cache.userPan = {};
    cache.userTransformed = false;
    cache.hoveredNodeId.clear();
    return cache.compiled;
}

mermaid::MermaidPalette resolvePalette(const MermaidTheme& ov) {
    const bool dark = Theme::current().dark();
    mermaid::MermaidPalette p = mermaid::defaultPalette(dark);
    p.canvasBg = Tok::color(Tk::kColorBgCard);
    p.nodeText = Tok::color(Tk::kColorTextPrimary);
    p.clusterTitle = Tok::color(Tk::kColorTextSecondary);
    p.edgeLabelText = Tok::color(Tk::kColorTextSecondary);
    p.accent = Tok::color(Tk::kColorPrimary);
    p.accentSoft = p.accent.withAlpha(dark ? 0.24f : 0.14f);
    p.nodeBorder = p.accent.mix(Tok::color(Tk::kColorBorderBase), 0.35f);
    const Color hoverSurface = Tok::color(Tk::kColorBgHover).compositeOver(p.canvasBg);
    p.nodeBg = dark ? hoverSurface.mix(p.canvasBg, 0.45f)
                    : Tok::color(Tk::kColorBgPage).mix(p.canvasBg, 0.55f);
    p.nodeHoverBg = p.nodeBg.mix(p.accent, dark ? 0.22f : 0.12f);
    p.clusterBg = hoverSurface.withAlpha(dark ? 0.50f : 0.60f);
    p.clusterBorder = Tok::color(Tk::kColorBorderBase);
    p.edgeLabelBg = p.canvasBg.withAlpha(0.96f);

    if (ov.canvasBg.a())      p.canvasBg = ov.canvasBg;
    if (ov.nodeBg.a())        p.nodeBg = ov.nodeBg;
    if (ov.nodeBorder.a())    p.nodeBorder = ov.nodeBorder;
    if (ov.nodeText.a())      p.nodeText = ov.nodeText;
    if (ov.clusterBg.a())     p.clusterBg = ov.clusterBg;
    if (ov.clusterBorder.a()) p.clusterBorder = ov.clusterBorder;
    if (ov.edgeLine.a())      p.edgeLine = ov.edgeLine;
    if (ov.edgeLabelBg.a())   p.edgeLabelBg = ov.edgeLabelBg;
    if (ov.accentColor.a())   { p.accent = ov.accentColor; p.accentSoft = ov.accentColor.withAlpha(0.18f); }
    if (ov.errorBg.a())       p.errorBg = ov.errorBg;
    if (ov.errorBorder.a())   p.errorBorder = ov.errorBorder;
    return p;
}

// 计算当前内容矩形到逻辑图坐标的仿射矩阵（逻辑 -> 窗口坐标）
struct ViewTransform {
    float scale = 1.f;
    float tx = 0.f;
    float ty = 0.f;

    Mat3x2 toMatrix() const {
        Mat3x2 m;
        m.m11 = scale;
        m.m22 = scale;
        m.dx = tx;
        m.dy = ty;
        return m;
    }
    Point windowToLogic(Point w) const {
        const float inv = 1.f / std::max(0.01f, scale);
        return { (w.x - tx) * inv, (w.y - ty) * inv };
    }
};

ViewTransform computeViewTransform(const Rect& viewport, const mermaid::CompiledDiagram& diag,
                                   const MermaidCache& cache, float pad, bool fitToView,
                                   float minZoom, float maxZoom) {
    ViewTransform vt;
    const float innerW = std::max(1.f, viewport.w - pad * 2.f);
    const float innerH = std::max(1.f, viewport.h - pad * 2.f);
    const float dw = std::max(1.f, diag.width);
    const float dh = std::max(1.f, diag.height);

    float baseScale = 1.f;
    if (fitToView) {
        baseScale = std::min(1.f, std::min(innerW / dw, innerH / dh));
        baseScale = std::clamp(baseScale, minZoom, maxZoom);
    }

    vt.scale = std::clamp(baseScale * cache.userZoom, minZoom, maxZoom);
    const float scaledW = dw * vt.scale;
    const float scaledH = dh * vt.scale;
    vt.tx = viewport.x + (viewport.w - scaledW) * 0.5f + cache.userPan.x;
    vt.ty = viewport.y + (viewport.h - scaledH) * 0.5f + cache.userPan.y;
    return vt;
}

constexpr int kToolCount = 5;
Rect toolbarButtonRect(const Rect& bounds, int idx) {
    static constexpr float kWidths[kToolCount] = { 26.f, 26.f, 38.f, 34.f, 38.f };
    constexpr float kBtnH = 24.f;
    constexpr float kGap = 4.f;
    float totalW = static_cast<float>(kToolCount - 1) * kGap;
    for (float w : kWidths) totalW += w;
    float x = bounds.right() - totalW - 10.f;
    for (int i = 0; i < idx; ++i) x += kWidths[i] + kGap;
    return Rect{ x, bounds.y + 8.f, kWidths[idx], kBtnH };
}

Size measureMermaid(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const MermaidVisual*>(raw);
    const auto& diag = ensureCompiled(*v.cache, v.code, v.fontSize, v.wrappingWidth, v.uiFont);

    const float availW = c.availableWidth(600.f);
    if (!diag.ok) {
        return { availW, 88.f };
    }
    const float natW = diag.width + v.padding * 2.f;
    const float natH = diag.height + v.padding * 2.f;

    float outW = isFinite(c.maxW) ? c.maxW : std::clamp(natW, 240.f, 960.f);
    float outH = natH;
    if (isFinite(c.maxH)) {
        outH = std::min(c.maxH, std::max(c.minH, natH));
    } else {
        // 在无界滚动流中按可用宽度等比推算自然高度，避免大图超高撑破页面
        if (v.fitToView && natW > outW && natW > 1.f) {
            const float ratio = std::max(v.minZoom, (outW - v.padding * 2.f) / std::max(1.f, diag.width));
            outH = diag.height * ratio + v.padding * 2.f;
        }
        outH = std::clamp(outH, 120.f, 560.f);
    }
    return { std::max(c.minW, outW), std::max(c.minH, outH) };
}

void drawMermaid(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const MermaidVisual*>(raw);
    TextShaper* ts = shaperOrNull();
    if (!ts) return;

    const auto& diag = ensureCompiled(*v.cache, v.code, v.fontSize, v.wrappingWidth, v.uiFont);
    const auto pal = resolvePalette(v.themeOverride);
    const Rect box = v.bounds;

    if (v.framed) {
        canvas.fillRoundRect(box, 8.f, pal.canvasBg);
        canvas.strokeRoundRect(box, 8.f, Tok::color(Tk::kColorBorderLight), 1.f);
    }

    if (!diag.ok) {
        if (!v.showErrorDetail) return;
        const Rect card = box.inset(12.f);
        canvas.fillRoundRect(card, 6.f, pal.errorBg);
        canvas.strokeRoundRect(card, 6.f, pal.errorBorder, 1.f);
        FontSpec tf = v.uiFont;
        tf.weight = 600;
        const std::wstring head = diag.unsupported ? L"Mermaid 暂不支持此图表类型" : L"Mermaid 语法解析错误";
        paintText(canvas, head, tf, Rect{ card.x + 12.f, card.y + 8.f, card.w - 24.f, 20.f },
                  pal.errorText, Align::Start, false, true);
        std::wstring detail = diag.errorMessage;
        if (diag.errorLine > 0) {
            detail = L"第 " + std::to_wstring(diag.errorLine) + L" 行: " + detail;
        }
        paintText(canvas, detail, v.uiFont, Rect{ card.x + 12.f, card.y + 30.f, card.w - 24.f, card.h - 36.f },
                  pal.errorText, Align::Start, true, false);
        return;
    }

    const ViewTransform vt = computeViewTransform(box, diag, *v.cache, v.padding, v.fitToView, v.minZoom, v.maxZoom);

    canvas.pushRoundRectClip(box.inset(1.f), 7.f);
    canvas.pushTransform(vt.toMatrix());

    mermaid::PaintState ps;
    ps.hoveredNodeId = v.cache->hoveredNodeId;
    ps.selectedNodeId = v.cache->selectedNodeId;
    ps.zoom = vt.scale;
    const Point visTL = vt.windowToLogic({ box.x - 16.f, box.y - 16.f });
    const Point visBR = vt.windowToLogic({ box.right() + 16.f, box.bottom() + 16.f });
    ps.visibleLogicRect = Rect{ visTL.x, visTL.y, std::max(0.f, visBR.x - visTL.x), std::max(0.f, visBR.y - visTL.y) };

    mermaid::paintDiagram(canvas, *ts, diag, pal, ps);

    canvas.popTransform();

    // 左上角可选标题胶囊
    if (!diag.title.empty() && diag.type != mermaid::DiagramType::Gantt) {
        FontSpec tf = v.uiFont;
        tf.size = 11.5f;
        tf.weight = 600;
        const TextMetrics tm = ts->measure(diag.title, tf, 260.f, false);
        const Rect tb{ box.x + 10.f, box.y + 8.f, tm.width + 16.f, 22.f };
        canvas.fillRoundRect(tb, 5.f, pal.canvasBg.withAlpha(0.88f));
        canvas.strokeRoundRect(tb, 5.f, Tok::color(Tk::kColorBorderLight), 1.f);
        paintText(canvas, diag.title, tf, tb, Tok::color(Tk::kColorTextSecondary), Align::Center, false, true);
    }

    // 右上角轻量悬浮工具条（鼠标悬停或已缩放时展示）
    if (v.showToolbar && v.interactive && ((v.state & kHover) || v.cache->userTransformed || v.cache->copied)) {
        static const wchar_t* kLabels[kToolCount] = { L"-", L"+", L"适应", L"1:1", L"复制" };
        FontSpec bf = v.uiFont;
        bf.size = 11.f;
        for (int i = 0; i < kToolCount; ++i) {
            const Rect br = toolbarButtonRect(box, i);
            const bool isHov = (v.cache->hoveredTool == i);
            const bool isCopiedBtn = (i == 4 && v.cache->copied);
            Color bg = isCopiedBtn ? Tok::color(Tk::kColorSuccess).withAlpha(0.18f)
                                   : (isHov ? Tok::color(Tk::kColorBgHover) : pal.canvasBg.withAlpha(0.94f));
            Color bd = isCopiedBtn ? Tok::color(Tk::kColorSuccess)
                                   : (isHov ? Tok::color(Tk::kColorBorderBase) : Tok::color(Tk::kColorBorderLight));
            Color fg = isCopiedBtn ? Tok::color(Tk::kColorSuccess)
                                   : (isHov ? Tok::color(Tk::kColorTextPrimary) : Tok::color(Tk::kColorTextSecondary));
            canvas.fillRoundRect(br, 4.f, bg);
            canvas.strokeRoundRect(br, 4.f, bd, 1.f);
            paintText(canvas, isCopiedBtn ? L"✓" : kLabels[i], bf, br, fg, Align::Center, false, false);
        }
    }

    canvas.popClip();
}

// 递归转换 BridgeTreeNode -> TreemapNode / TreeChartNode
TreemapNode toTreemapNode(const mermaid::BridgeTreeNode& src) {
    TreemapNode dst;
    dst.name = src.name;
    dst.value = src.value;
    for (const auto& c : src.children) dst.children.push_back(toTreemapNode(c));
    return dst;
}

TreeChartNode toTreeChartNode(const mermaid::BridgeTreeNode& src) {
    TreeChartNode dst;
    dst.name = src.name;
    for (const auto& c : src.children) dst.children.push_back(toTreeChartNode(c));
    return dst;
}

void emitChartBridge(const MermaidProps& props, const mermaid::CompiledDiagram& diag, Modifier m) {
    const auto* bd = diag.chartBridge();
    if (!bd) return;

    auto renderInner = [&] {
        Modifier innerM = Mod().fillMaxSize();
        switch (diag.type) {
        case mermaid::DiagramType::Pie: {
            PieChartProps cp;
            cp.title.text = bd->title;
            for (const auto& sl : bd->pieSlices) {
                cp.items.push_back({ sl.label, sl.value });
            }
            cp.showLabels = true;
            cp.showPercent = true;
            PieChart(cp, innerM);
            break;
        }
        case mermaid::DiagramType::XYChart: {
            ComboChartProps cp;
            cp.title.text = bd->title;
            cp.categories = bd->xCategories;
            cp.xAxis.name = bd->xAxisTitle;
            cp.yAxisLeft.name = bd->yAxisTitle;
            if (bd->hasYRange) {
                cp.yAxisLeft.min = bd->yMin;
                cp.yAxisLeft.max = bd->yMax;
            }
            for (const auto& s : bd->xySeries) {
                ComboSeries cs;
                cs.name = s.name;
                cs.kind = s.isBar ? ComboSeriesKind::Bar : ComboSeriesKind::Line;
                cs.data = s.values;
                cp.series.push_back(std::move(cs));
            }
            ComboChart(cp, innerM);
            break;
        }
        case mermaid::DiagramType::Radar: {
            RadarChartProps cp;
            cp.title.text = bd->title;
            double maxV = bd->hasRadarMax ? bd->radarMax : 0.0;
            if (!bd->hasRadarMax) {
                for (const auto& s : bd->radarSeries) {
                    for (double v : s.values) maxV = std::max(maxV, v);
                }
                if (maxV <= 0.0) maxV = 100.0;
            }
            for (const auto& ax : bd->radarAxes) {
                cp.indicators.push_back({ ax, maxV, 0.0 });
            }
            for (const auto& s : bd->radarSeries) {
                cp.series.push_back({ s.name, s.values });
            }
            RadarChart(cp, innerM);
            break;
        }
        case mermaid::DiagramType::Sankey: {
            SankeyChartProps cp;
            cp.title.text = bd->title;
            for (const auto& lk : bd->sankeyLinks) {
                cp.links.push_back({ lk.source, lk.target, lk.value });
            }
            SankeyChart(cp, innerM);
            break;
        }
        case mermaid::DiagramType::Treemap: {
            TreemapChartProps cp;
            cp.title.text = bd->title;
            cp.rootName = bd->treeRoot.name.empty() ? L"全部" : bd->treeRoot.name;
            for (const auto& c : bd->treeRoot.children) {
                cp.nodes.push_back(toTreemapNode(c));
            }
            if (cp.nodes.empty() && !bd->treeRoot.name.empty()) {
                cp.nodes.push_back(toTreemapNode(bd->treeRoot));
            }
            TreemapChart(cp, innerM);
            break;
        }
        case mermaid::DiagramType::Mindmap: {
            TreeChartProps cp;
            cp.title.text = bd->title;
            cp.root = toTreeChartNode(bd->treeRoot);
            cp.layout = TreeLayout::LeftToRight;
            cp.edgeShape = TreeEdgeShape::Curve;
            TreeChart(cp, innerM);
            break;
        }
        default:
            break;
        }
    };

    if (props.framed) {
        Modifier boxM = m;
        boxM.padding(8.f).radius(8.f)
            .background(props.theme.canvasBg.a() ? props.theme.canvasBg : Tok::color(Tk::kColorBgCard))
            .border(Tok::color(Tk::kColorBorderLight), 1.f);
        Box(boxM, renderInner);
    } else {
        Box(m, renderInner);
    }
}

}  // namespace

void Mermaid(const MermaidProps& props, Modifier m) {
    auto cache = UseMemo<std::shared_ptr<MermaidCache>>(0x4D65726D616964ull, [] {
        return std::make_shared<MermaidCache>();
    });

    FontSpec uiFont = Tok::font(Tk::kFontBase);
    const float fontSize = props.fontSize > 0.f ? props.fontSize : uiFont.size;
    const float wrapW = props.wrappingWidth > 40.f ? props.wrappingWidth : 210.f;

    const auto& diag = ensureCompiled(*cache, props.code, fontSize, wrapW, uiFont);

    if (props.onParsed && cache->lastNotifiedKey != cache->key) {
        cache->lastNotifiedKey = cache->key;
        MermaidParseStatus st;
        st.type = diag.type;
        st.ok = diag.ok;
        st.unsupported = diag.unsupported;
        st.line = diag.errorLine;
        st.column = diag.errorColumn;
        st.message = diag.errorMessage;
        st.nodeCount = diag.nodeCount;
        st.edgeCount = diag.edgeCount;
        st.formulaCount = diag.formulaCount;
        props.onParsed(st);
    }

    // 统计与树图直接桥接 elcpp 既有图表组件
    if (diag.ok && mermaid::isChartBridgeType(diag.type)) {
        emitChartBridge(props, diag, m);
        return;
    }

    auto v = std::make_shared<MermaidVisual>();
    v->code.assign(props.code.begin(), props.code.end());
    v->themeOverride = props.theme;
    v->fontSize = fontSize;
    v->wrappingWidth = wrapW;
    v->padding = props.padding >= 0.f ? props.padding : 16.f;
    v->framed = props.framed;
    v->interactive = props.interactive;
    v->ctrlWheelZoom = props.ctrlWheelZoom;
    v->fitToView = props.fitToView;
    v->showToolbar = props.showToolbar;
    v->showErrorDetail = props.showErrorDetail;
    v->minZoom = std::clamp(props.minZoom, 0.1f, 1.f);
    v->maxZoom = std::clamp(props.maxZoom, 1.f, 8.f);
    v->uiFont = uiFont;
    v->cache = cache;
    v->sem.role = Role::Group;
    v->sem.label = diag.title.empty() ? std::wstring(mermaid::diagramTypeName(diag.type)) : diag.title;

    EmitSpec spec;
    spec.kind = ComponentKind::Mermaid;
    spec.interactionPaint = InteractionPaintPolicy::InstantOnly;
    spec.visual = v;
    spec.measure = measureMermaid;
    spec.draw = drawMermaid;
    spec.hitTestable = props.interactive;
    spec.semantics = &v->sem;

    if (props.interactive) {
        const float pad = v->padding;
        const bool fit = v->fitToView;
        const bool showTb = v->showToolbar;
        const bool ctrlWheel = v->ctrlWheelZoom;
        const float minZ = v->minZoom;
        const float maxZ = v->maxZoom;
        const auto onClick = props.onNodeClick;
        const auto onHover = props.onNodeHover;

        spec.onEvent = [cache, pad, fit, showTb, ctrlWheel, minZ, maxZ, onClick, onHover](Event& e) mutable -> bool {
            if (!cache->valid || !cache->compiled.ok) return false;
            const Rect box = e.bounds;

            // 1. 工具条命中检测
            auto hitTool = [&](Point winPos) -> int {
                if (!showTb) return -1;
                for (int i = 0; i < kToolCount; ++i) {
                    if (toolbarButtonRect(box, i).contains(winPos)) return i;
                }
                return -1;
            };

            if (e.type == EventType::PointerLeave) {
                bool changed = !cache->hoveredNodeId.empty() || cache->hoveredTool >= 0;
                cache->hoveredNodeId.clear();
                cache->hoveredTool = -1;
                cache->dragging = false;
                if (changed) {
                    if (onHover) onHover(L"");
                    requestRedraw();
                }
                return false;
            }

            if (e.type == EventType::Wheel) {
                if (ctrlWheel && !e.ctrl) return false;
                const ViewTransform vtBefore = computeViewTransform(box, cache->compiled, *cache, pad, fit, minZ, maxZ);
                const Point pivotLogic = vtBefore.windowToLogic(e.windowPos);
                const float factor = (e.wheel > 0.f) ? 1.15f : (1.f / 1.15f);
                cache->userZoom = std::clamp(cache->userZoom * factor, minZ / std::max(0.1f, vtBefore.scale / cache->userZoom),
                                             maxZ / std::max(0.1f, vtBefore.scale / cache->userZoom));
                cache->userTransformed = true;
                const ViewTransform vtAfter = computeViewTransform(box, cache->compiled, *cache, pad, fit, minZ, maxZ);
                // 保持鼠标指针所指逻辑点不动
                const Point newWin{ pivotLogic.x * vtAfter.scale + vtAfter.tx, pivotLogic.y * vtAfter.scale + vtAfter.ty };
                cache->userPan.x += e.windowPos.x - newWin.x;
                cache->userPan.y += e.windowPos.y - newWin.y;
                requestRedraw();
                e.stop();
                return true;
            }

            if (e.type == EventType::PointerDown && e.button == 0) {
                const int ti = hitTool(e.windowPos);
                if (ti >= 0) {
                    if (ti == 0) {
                        cache->userZoom = std::max(0.25f, cache->userZoom / 1.2f);
                        cache->userTransformed = true;
                    } else if (ti == 1) {
                        cache->userZoom = std::min(4.0f, cache->userZoom * 1.2f);
                        cache->userTransformed = true;
                    } else if (ti == 2) {
                        cache->userZoom = 1.f;
                        cache->userPan = {};
                        cache->userTransformed = false;
                    } else if (ti == 3) {
                        const ViewTransform vt0 = computeViewTransform(box, cache->compiled, MermaidCache{}, pad, fit, minZ, maxZ);
                        cache->userZoom = 1.f / std::max(0.1f, vt0.scale);
                        cache->userPan = {};
                        cache->userTransformed = true;
                    } else if (ti == 4) {
                        if (Platform* p = platformOrNull()) {
                            p->setClipboardText(cache->code);
                        }
                        cache->copied = true;
                        postDelayed(1.2, [cache]() mutable {
                            cache->copied = false;
                            requestRedraw();
                        });
                    }
                    requestRedraw();
                    e.stop();
                    return true;
                }

                // 双击画布复位视图
                const double nowMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                if (nowMs > 0.0 && (nowMs - cache->lastClickMs) < 320.0) {
                    cache->userZoom = 1.f;
                    cache->userPan = {};
                    cache->userTransformed = false;
                    cache->lastClickMs = 0.0;
                    requestRedraw();
                    e.stop();
                    return true;
                }
                cache->lastClickMs = nowMs;
                cache->dragging = true;
                cache->draggedMoved = false;
                cache->dragLastPos = e.windowPos;
                e.stop();
                return true;
            }

            if (e.type == EventType::PointerMove) {
                if (cache->dragging) {
                    const float dx = e.windowPos.x - cache->dragLastPos.x;
                    const float dy = e.windowPos.y - cache->dragLastPos.y;
                    if (std::hypot(dx, dy) > 2.f) cache->draggedMoved = true;
                    cache->userPan.x += dx;
                    cache->userPan.y += dy;
                    cache->userTransformed = true;
                    cache->dragLastPos = e.windowPos;
                    requestRedraw();
                    e.stop();
                    return true;
                }

                const int ti = hitTool(e.windowPos);
                bool needRedraw = (ti != cache->hoveredTool);
                cache->hoveredTool = ti;

                std::wstring newHover;
                if (ti < 0) {
                    const ViewTransform vt = computeViewTransform(box, cache->compiled, *cache, pad, fit, minZ, maxZ);
                    const auto hr = mermaid::hitTestDiagram(cache->compiled, vt.windowToLogic(e.windowPos));
                    if (hr.hit) newHover = hr.nodeId;
                }
                if (newHover != cache->hoveredNodeId) {
                    cache->hoveredNodeId = newHover;
                    if (onHover) onHover(newHover);
                    needRedraw = true;
                }
                if (needRedraw) requestRedraw();
                return false;
            }

            if (e.type == EventType::PointerUp && e.button == 0) {
                const bool wasDrag = cache->dragging;
                const bool moved = cache->draggedMoved;
                cache->dragging = false;
                cache->draggedMoved = false;
                if (wasDrag && !moved) {
                    const ViewTransform vt = computeViewTransform(box, cache->compiled, *cache, pad, fit, minZ, maxZ);
                    const auto hr = mermaid::hitTestDiagram(cache->compiled, vt.windowToLogic(e.windowPos));
                    if (hr.hit) {
                        cache->selectedNodeId = hr.nodeId;
                        if (onClick) onClick(hr.nodeId, hr.label);
                        requestRedraw();
                    } else if (!cache->selectedNodeId.empty()) {
                        cache->selectedNodeId.clear();
                        requestRedraw();
                    }
                }
                if (wasDrag) {
                    e.stop();
                    return true;
                }
            }
            return false;
        };
    }

    Emit(spec, m);
}
#else
void Mermaid(const MermaidProps& props, Modifier m) {
    Text({ .content = props.code, .wrap = true }, m);
}
#endif

void MermaidUtf8(std::string_view codeUtf8, Modifier m) {
    const std::wstring wide = el::detail::utf8ToWide(codeUtf8);
    Mermaid(MermaidProps{ .code = wide }, m);
}

}  // namespace el::ui
