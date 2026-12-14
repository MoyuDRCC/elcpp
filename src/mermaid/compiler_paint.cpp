// Mermaid 编译、原生 Canvas 渲染与命中检测统一入口（纯 C++20，零平台头）。
#include "mermaid_ir.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace el::mermaid {

const wchar_t* diagramTypeName(DiagramType type) {
    switch (type) {
    case DiagramType::Flowchart: return L"Flowchart 流程图";
    case DiagramType::Sequence:  return L"Sequence 时序图";
    case DiagramType::State:     return L"State 状态图";
    case DiagramType::Class:     return L"Class 类图";
    case DiagramType::Er:        return L"ER 实体关系图";
    case DiagramType::Gantt:     return L"Gantt 甘特图";
    case DiagramType::Pie:       return L"Pie 饼图";
    case DiagramType::XYChart:   return L"XYChart 折柱图";
    case DiagramType::Radar:     return L"Radar 雷达图";
    case DiagramType::Sankey:    return L"Sankey 桑基图";
    case DiagramType::Treemap:   return L"Treemap 矩形树图";
    case DiagramType::Mindmap:   return L"Mindmap 思维导图";
    case DiagramType::Unknown:
    default:                     return L"未知图表";
    }
}

bool isChartBridgeType(DiagramType type) {
    switch (type) {
    case DiagramType::Pie:
    case DiagramType::XYChart:
    case DiagramType::Radar:
    case DiagramType::Sankey:
    case DiagramType::Treemap:
    case DiagramType::Mindmap:
        return true;
    default:
        return false;
    }
}

MermaidPalette defaultPalette(bool dark) {
    MermaidPalette p;
    p.dark = dark;
    if (!dark) {
        p.canvasBg      = Color::rgb(0xFFFFFF);
        p.nodeBg        = Color::rgb(0xF8FAFC);
        p.nodeBorder    = Color::rgb(0x4A6682);
        p.nodeText      = Color::rgb(0x1E293B);
        p.nodeHoverBg   = Color::rgb(0xEBF0F5);
        p.clusterBg     = Color::argbV(0x90, 0xF1F5F9);
        p.clusterBorder = Color::rgb(0x94A3B8);
        p.clusterTitle  = Color::rgb(0x334155);
        p.edgeLine      = Color::rgb(0x64748B);
        p.edgeLabelBg   = Color::argbV(0xEC, 0xFFFFFF);
        p.edgeLabelText = Color::rgb(0x334155);
        p.accent        = Color::rgb(0x4A6682);
        p.accentSoft    = Color::argbV(0x28, 0x4A6682);
        p.noteBg        = Color::rgb(0xFEF9C3);
        p.noteBorder    = Color::rgb(0xCA8A04);
        p.noteText      = Color::rgb(0x713F12);
        p.ganttGrid     = Color::rgb(0xE2E8F0);
        p.ganttDone     = Color::rgb(0x94A3B8);
        p.ganttActive   = Color::rgb(0x4A6682);
        p.ganttCrit     = Color::rgb(0xEF4444);
        p.ganttDefault  = Color::rgb(0x3B82F6);
        p.errorBg       = Color::rgb(0xFEF2F2);
        p.errorBorder   = Color::rgb(0xF87171);
        p.errorText     = Color::rgb(0xB91C1C);
    } else {
        p.canvasBg      = Color::rgb(0x161B22);
        p.nodeBg        = Color::rgb(0x1E2530);
        p.nodeBorder    = Color::rgb(0x6082A3);
        p.nodeText      = Color::rgb(0xE2E8F0);
        p.nodeHoverBg   = Color::rgb(0x273242);
        p.clusterBg     = Color::argbV(0x88, 0x1A212B);
        p.clusterBorder = Color::rgb(0x475569);
        p.clusterTitle  = Color::rgb(0xCBD5E1);
        p.edgeLine      = Color::rgb(0x94A3B8);
        p.edgeLabelBg   = Color::argbV(0xEB, 0x161B22);
        p.edgeLabelText = Color::rgb(0xCBD5E1);
        p.accent        = Color::rgb(0x6082A3);
        p.accentSoft    = Color::argbV(0x34, 0x6082A3);
        p.noteBg        = Color::rgb(0x3B3318);
        p.noteBorder    = Color::rgb(0xCA8A04);
        p.noteText      = Color::rgb(0xFEF08A);
        p.ganttGrid     = Color::rgb(0x27303E);
        p.ganttDone     = Color::rgb(0x475569);
        p.ganttActive   = Color::rgb(0x6082A3);
        p.ganttCrit     = Color::rgb(0xF87171);
        p.ganttDefault  = Color::rgb(0x60A5FA);
        p.errorBg       = Color::rgb(0x2D161A);
        p.errorBorder   = Color::rgb(0xDC2626);
        p.errorText     = Color::rgb(0xFCA5A5);
    }
    return p;
}

const ChartBridgeData* CompiledDiagram::chartBridge() const {
    if (!impl || !impl->hasChartBridge) return nullptr;
    return &impl->chartBridge;
}

CompiledDiagram compileDiagram(std::wstring_view code, const CompileOptions& opt) {
    CompiledDiagram out;
    if (code.size() > opt.maxInputBytes) {
        out.ok = false;
        out.errorLine = 1;
        out.errorColumn = 1;
        out.errorMessage = L"Mermaid 源码超过单次长度上限 (" + std::to_wstring(opt.maxInputBytes) + L" 字符)";
        return out;
    }

    auto pre = detail::preprocessMermaid(code);
    out.title = pre.title;
    out.type = pre.type;

    if (pre.cleaned.empty()) {
        out.ok = false;
        out.errorLine = 1;
        out.errorColumn = 1;
        out.errorMessage = L"Mermaid 源码为空";
        return out;
    }
    if (pre.type == DiagramType::Unknown) {
        out.ok = false;
        out.unsupported = true;
        out.errorLine = pre.lineMap.empty() ? 1 : pre.lineMap.front();
        out.errorColumn = 1;
        out.errorMessage = L"暂不支持的图表类型: " + pre.detectedKeyword;
        return out;
    }

    auto impl = std::make_shared<CompiledDiagram::Impl>();
    impl->type = pre.type;
    impl->uiFont = opt.uiFont;
    if (!impl->uiFont.family) impl->uiFont.family = L"Microsoft YaHei UI";
    impl->baseFontSize = opt.baseFontSize > 0.f ? opt.baseFontSize : 13.f;
    impl->uiFont.size = impl->baseFontSize;

    detail::ParseResult pr;
    size_t formulaCount = 0;

    if (isChartBridgeType(pre.type)) {
        pr = detail::parseChartBridge(pre, opt, impl->chartBridge);
        impl->hasChartBridge = pr.ok;
        out.width = 560.f;
        out.height = 320.f;
    } else if (pre.type == DiagramType::Flowchart || pre.type == DiagramType::State ||
               pre.type == DiagramType::Class || pre.type == DiagramType::Er) {
        if (pre.type == DiagramType::Flowchart)      pr = detail::parseFlowchart(pre, opt, impl->graph);
        else if (pre.type == DiagramType::State)     pr = detail::parseStateDiagram(pre, opt, impl->graph);
        else if (pre.type == DiagramType::Class)     pr = detail::parseClassDiagram(pre, opt, impl->graph);
        else                                         pr = detail::parseErDiagram(pre, opt, impl->graph);

        if (pr.ok) {
            detail::measureGraphNodesAndEdges(impl->graph, opt, &formulaCount);
            detail::layoutGraphCompound(impl->graph, opt);
            detail::buildGraphPathsAndMarkers(impl->graph);
            out.width = impl->graph.width;
            out.height = impl->graph.height;
            out.nodeCount = impl->graph.nodes.size();
            out.edgeCount = impl->graph.edges.size();
        }
    } else if (pre.type == DiagramType::Sequence) {
        pr = detail::parseSequenceDiagram(pre, opt, impl->sequence);
        if (pr.ok) {
            detail::layoutSequenceDiagram(impl->sequence, opt, &formulaCount);
            out.width = impl->sequence.width;
            out.height = impl->sequence.height;
            out.nodeCount = impl->sequence.participants.size();
            out.edgeCount = impl->sequence.events.size();
        }
    } else if (pre.type == DiagramType::Gantt) {
        pr = detail::parseGanttDiagram(pre, opt, impl->gantt);
        if (pr.ok) {
            detail::layoutGanttDiagram(impl->gantt, opt);
            if (out.title.empty()) out.title = impl->gantt.title;
            out.width = impl->gantt.width;
            out.height = impl->gantt.height;
            out.nodeCount = impl->gantt.tasks.size();
        }
    }

    if (!pr.ok) {
        out.ok = false;
        out.errorLine = pr.line;
        out.errorColumn = pr.column;
        out.errorMessage = pr.message;
        return out;
    }

    out.formulaCount = formulaCount;
    out.impl = std::move(impl);
    return out;
}

CompiledDiagram compileDiagramUtf8(std::string_view codeUtf8, const CompileOptions& opt) {
    const std::wstring wide = el::detail::utf8ToWide(codeUtf8);
    return compileDiagram(wide, opt);
}

namespace {

// 儒略连续日转 MM-DD 展示标签
std::wstring formatDayShort(double days) {
    const int z = static_cast<int>(std::floor(days)) + 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10u ? (mp + 3u) : (mp - 9u);
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%02u-%02u", m, d);
    return buf;
}

void drawTextSingle(Canvas& canvas, TextShaper& shaper, const std::wstring& s, const FontSpec& font,
                    const Rect& r, Color color, Align align) {
    if (s.empty()) return;
    const TextLayout* tl = shaper.layout(s, font, std::max(4.f, r.w), false, true);
    if (!tl) return;
    float x = r.x;
    if (align == Align::Center) x = r.x + (r.w - tl->width()) * 0.5f;
    else if (align == Align::End) x = r.right() - tl->width();
    const float y = r.y + (r.h - tl->height()) * 0.5f;
    canvas.drawText(*tl, Point{ x, y }, color);
}

void paintGraph(Canvas& canvas, TextShaper& shaper, const detail::GraphIR& g,
                const FontSpec& baseFont, const MermaidPalette& pal, const PaintState& state) {
    FontSpec smallFont = baseFont;
    smallFont.size = std::max(10.5f, baseFont.size * 0.88f);
    FontSpec titleFont = baseFont;
    titleFont.weight = 600;

    int hoveredIdx = -1;
    if (!state.hoveredNodeId.empty()) {
        auto it = g.idToIndex.find(state.hoveredNodeId);
        if (it != g.idToIndex.end() && !g.nodes[it->second].isCluster) {
            hoveredIdx = it->second;
        }
    }

    auto visibleBox = [&](const Rect& box) -> bool {
        if (state.visibleLogicRect.empty()) return true;
        return !box.intersect(state.visibleLogicRect).empty();
    };

    // 1. 按嵌套深度从小到大绘制 Subgraph / Namespace / Composite State 背景框
    auto clusterDepth = [&](int idx) -> int {
        int d = 0, p = g.nodes[idx].parentCluster;
        while (p >= 0 && d < 16) { ++d; p = g.nodes[p].parentCluster; }
        return d;
    };
    std::vector<int> clusterOrder;
    for (int i = 0; i < static_cast<int>(g.nodes.size()); ++i) {
        if (g.nodes[i].isCluster) clusterOrder.push_back(i);
    }
    std::sort(clusterOrder.begin(), clusterOrder.end(), [&](int a, int b) {
        return clusterDepth(a) < clusterDepth(b);
    });
    for (int ci : clusterOrder) {
        const auto& c = g.nodes[ci];
        const Rect box{ c.x - c.w * 0.5f, c.y - c.h * 0.5f, c.w, c.h };
        if (!visibleBox(box)) continue;
        const Color bg = c.fill.a() ? c.fill : pal.clusterBg;
        const Color bd = c.stroke.a() ? c.stroke : pal.clusterBorder;
        canvas.fillRoundRect(box, 8.f, bg);
        canvas.strokeRoundRectDashed(box, Corners(8.f), bd, c.strokeWidth > 0.f ? c.strokeWidth : 1.2f, 5.f, 4.f);
        if (!c.label.empty()) {
            const Rect titleBox{ box.x + 10.f, box.y + 6.f, box.w - 20.f, std::max(18.f, c.label.height + 4.f) };
            detail::paintRichLabel(canvas, shaper, c.label, titleBox,
                                   c.textColor.a() ? c.textColor : pal.clusterTitle, titleFont, Align::Center);
        }
    }

    // 2. 绘制边与箭头（悬停节点时突出一跳关联边，其余边略微淡化）
    for (const auto& e : g.edges) {
        if (e.lineStyle == detail::EdgeLineStyle::Invisible || e.cachedPath.empty()) continue;
        const bool isAdjacent = (hoveredIdx >= 0 && (e.src == hoveredIdx || e.dst == hoveredIdx));
        Color col = e.stroke.a() ? e.stroke : (isAdjacent ? pal.accent : pal.edgeLine);
        if (hoveredIdx >= 0 && !isAdjacent) col = col.withAlpha(0.38f);

        float lw = e.strokeWidth > 0.f ? e.strokeWidth
                                       : (e.lineStyle == detail::EdgeLineStyle::Thick ? 2.6f : 1.5f);
        if (isAdjacent) lw += 0.7f;

        if (e.lineStyle == detail::EdgeLineStyle::Dashed) {
            canvas.strokePathDashed(e.cachedPath, col, lw, 6.f, 4.f);
        } else {
            canvas.strokePath(e.cachedPath, col, lw);
        }

        detail::drawArrowHead(canvas, e.startArrow, e.startTip, e.startDir, col, pal.canvasBg, lw);
        detail::drawArrowHead(canvas, e.endArrow, e.endTip, e.endDir, col, pal.canvasBg, lw);

        // 边中间标签胶囊
        if (!e.label.empty()) {
            const float padX = 6.f, padY = 2.5f;
            const Rect lb{ e.labelPos.x - e.label.width * 0.5f - padX,
                           e.labelPos.y - e.label.height * 0.5f - padY,
                           e.label.width + padX * 2.f,
                           e.label.height + padY * 2.f };
            canvas.fillRoundRect(lb, 4.f, pal.edgeLabelBg);
            detail::paintRichLabel(canvas, shaper, e.label, lb,
                                   isAdjacent ? pal.accent : pal.edgeLabelText, smallFont, Align::Center);
        }
        // Class 图端点基数标签
        if (!e.startLabel.empty()) {
            const Rect sr{ e.startTip.x - e.startDir.x * 16.f - 18.f, e.startTip.y - e.startDir.y * 16.f - 10.f, 36.f, 18.f };
            drawTextSingle(canvas, shaper, e.startLabel, smallFont, sr, pal.edgeLabelText, Align::Center);
        }
        if (!e.endLabel.empty()) {
            const Rect er{ e.endTip.x - e.endDir.x * 16.f - 18.f, e.endTip.y - e.endDir.y * 16.f - 10.f, 36.f, 18.f };
            drawTextSingle(canvas, shaper, e.endLabel, smallFont, er, pal.edgeLabelText, Align::Center);
        }
    }

    // 3. 绘制所有非分组节点
    for (int ni = 0; ni < static_cast<int>(g.nodes.size()); ++ni) {
        const auto& n = g.nodes[ni];
        if (n.isCluster) continue;
        const Rect box{ n.x - n.w * 0.5f, n.y - n.h * 0.5f, n.w, n.h };
        if (!visibleBox(box)) continue;

        const bool isHovered = (ni == hoveredIdx);
        const bool isSelected = (!state.selectedNodeId.empty() && n.id == state.selectedNodeId);

        Color fill = n.fill.a() ? n.fill : (n.shape == detail::NodeShape::NoteBox ? pal.noteBg : pal.nodeBg);
        Color stroke = n.stroke.a() ? n.stroke : (n.shape == detail::NodeShape::NoteBox ? pal.noteBorder : pal.nodeBorder);
        Color textC = n.textColor.a() ? n.textColor : (n.shape == detail::NodeShape::NoteBox ? pal.noteText : pal.nodeText);
        if (isHovered && n.fill.a() == 0) fill = pal.nodeHoverBg;
        if (isHovered || isSelected) stroke = pal.accent;
        float sw = n.strokeWidth > 0.f ? n.strokeWidth : ((isHovered || isSelected) ? 2.2f : 1.4f);

        if (n.shape == detail::NodeShape::StateStart) {
            canvas.fillPath(n.cachedShapePath, stroke);
            continue;
        }
        if (n.shape == detail::NodeShape::StateEnd) {
            canvas.fillPath(n.cachedShapePath, pal.canvasBg);
            canvas.strokePath(n.cachedShapePath, stroke, 2.f);
            Path inner;
            inner.addCircle(n.x, n.y, std::min(n.w, n.h) * 0.30f);
            canvas.fillPath(inner, stroke);
            continue;
        }
        if (n.shape == detail::NodeShape::ForkJoin) {
            canvas.fillPath(n.cachedShapePath, stroke);
            continue;
        }

        // 柔和投影（仅在非极大图时绘制，保证大图帧率）
        if (g.nodes.size() <= 80 && !pal.dark &&
            (n.shape == detail::NodeShape::Rect || n.shape == detail::NodeShape::RoundRect ||
             n.shape == detail::NodeShape::ClassBox || n.shape == detail::NodeShape::ErEntityBox)) {
            canvas.drawShadow(box, 6.f, 8.f, 0.f, 2.f, Color::argbV(0x14, 0x0F172A));
        }

        // 主体填充与描边
        canvas.fillPath(n.cachedShapePath, fill);
        if (n.strokeDashed) {
            canvas.strokePathDashed(n.cachedShapePath, stroke, sw, 5.f, 3.f);
        } else {
            canvas.strokePath(n.cachedShapePath, stroke, sw);
        }

        // 特殊形状附加装饰线
        if (n.shape == detail::NodeShape::Subroutine) {
            canvas.drawLine({ box.x + 9.f, box.y }, { box.x + 9.f, box.bottom() }, stroke, sw);
            canvas.drawLine({ box.right() - 9.f, box.y }, { box.right() - 9.f, box.bottom() }, stroke, sw);
        } else if (n.shape == detail::NodeShape::DoubleCircle) {
            Path inner;
            inner.addCircle(n.x, n.y, std::max(4.f, std::min(n.w, n.h) * 0.5f - 5.f));
            canvas.strokePath(inner, stroke, sw);
        } else if (n.shape == detail::NodeShape::Cylinder) {
            const float ry = std::min(10.f, n.h * 0.18f);
            const float kx = n.w * 0.5f * 0.55228475f;
            const float ky = ry * 0.55228475f;
            const float topY = box.y + ry;
            Path lip;
            lip.moveTo(box.x, topY);
            lip.cubicTo(box.x, topY + ky, n.x - kx, topY + ry, n.x, topY + ry);
            lip.cubicTo(n.x + kx, topY + ry, box.right(), topY + ky, box.right(), topY);
            canvas.strokePath(lip, stroke, sw);
        } else if (n.shape == detail::NodeShape::NoteBox) {
            const float fold = 10.f;
            Path ear;
            ear.moveTo(box.right() - fold, box.y).lineTo(box.right() - fold, box.y + fold)
               .lineTo(box.right(), box.y + fold);
            canvas.strokePath(ear, stroke, sw);
        }

        // 特殊卡片内容绘制：ClassBox / ErEntityBox
        if (n.shape == detail::NodeShape::ClassBox) {
            const Rect headR{ box.x, box.y, box.w, n.headerH };
            canvas.fillRoundRect(headR, Corners(4.f, 4.f, 0.f, 0.f), pal.accentSoft);
            detail::paintRichLabel(canvas, shaper, n.label, headR.inset(6.f), textC, baseFont, Align::Center);

            float y = box.y + n.headerH;
            if (!n.attrLabels.empty()) {
                canvas.drawLine({ box.x, y }, { box.right(), y }, stroke.withAlpha(0.55f), 1.f);
                y += 5.f;
                for (const auto& rl : n.attrLabels) {
                    const Rect rr{ box.x + 10.f, y, box.w - 20.f, rl.height };
                    detail::paintRichLabel(canvas, shaper, rl, rr, textC, smallFont, Align::Start);
                    y += rl.height + 5.f;
                }
                y += 5.f;
            }
            if (!n.methodLabels.empty()) {
                canvas.drawLine({ box.x, y }, { box.right(), y }, stroke.withAlpha(0.55f), 1.f);
                y += 5.f;
                for (const auto& rl : n.methodLabels) {
                    const Rect rr{ box.x + 10.f, y, box.w - 20.f, rl.height };
                    detail::paintRichLabel(canvas, shaper, rl, rr, textC, smallFont, Align::Start);
                    y += rl.height + 5.f;
                }
            }
            continue;
        }

        if (n.shape == detail::NodeShape::ErEntityBox) {
            const Rect headR{ box.x, box.y, box.w, n.headerH };
            canvas.fillRoundRect(headR, Corners(4.f, 4.f, 0.f, 0.f), pal.accentSoft);
            detail::paintRichLabel(canvas, shaper, n.label, headR.inset(6.f), textC, baseFont, Align::Center);

            float y = box.y + n.headerH;
            const float rowH = std::max(22.f, smallFont.size * 1.65f);
            for (size_t ri = 0; ri < n.erRows.size(); ++ri) {
                const auto& row = n.erRows[ri];
                if (ri % 2 == 1) {
                    canvas.fillRect(Rect{ box.x + 1.f, y, box.w - 2.f, rowH }, pal.accentSoft.withAlpha(0.08f));
                }
                canvas.drawLine({ box.x, y }, { box.right(), y }, stroke.withAlpha(0.35f), 1.f);
                drawTextSingle(canvas, shaper, row.type, smallFont,
                               Rect{ box.x + 8.f, y, n.erColW[0] - 8.f, rowH }, pal.edgeLabelText, Align::Start);
                drawTextSingle(canvas, shaper, row.name, smallFont,
                               Rect{ box.x + 8.f + n.erColW[0], y, n.erColW[1] - 8.f, rowH }, textC, Align::Start);
                if (!row.keyTag.empty() && n.erColW[2] > 0.f) {
                    drawTextSingle(canvas, shaper, row.keyTag, smallFont,
                                   Rect{ box.x + 8.f + n.erColW[0] + n.erColW[1], y, n.erColW[2] - 8.f, rowH },
                                   pal.accent, Align::Start);
                }
                y += rowH;
            }
            continue;
        }

        // 常规节点富文本标签
        if (!n.label.empty()) {
            Rect textBox = box.inset(6.f);
            if (n.shape == detail::NodeShape::Cylinder) {
                textBox.y += 8.f;
                textBox.h = std::max(10.f, textBox.h - 8.f);
            }
            detail::paintRichLabel(canvas, shaper, n.label, textBox, textC, baseFont, Align::Center);
        }
    }
}

void drawSeqActor(Canvas& canvas, TextShaper& shaper, const detail::SeqParticipant& p,
                  float topY, const FontSpec& font, const MermaidPalette& pal, bool hovered) {
    const Color st = hovered ? pal.accent : pal.nodeBorder;
    const float cx = p.x;
    const float headR = 9.f;
    const float headCy = topY + headR + 2.f;
    Path head;
    head.addCircle(cx, headCy, headR);
    canvas.fillPath(head, hovered ? pal.nodeHoverBg : pal.nodeBg);
    canvas.strokePath(head, st, 1.6f);
    // 躯干、手臂与双腿
    canvas.drawLine({ cx, headCy + headR }, { cx, headCy + headR + 14.f }, st, 1.6f);
    canvas.drawLine({ cx - 12.f, headCy + headR + 5.f }, { cx + 12.f, headCy + headR + 5.f }, st, 1.6f);
    canvas.drawLine({ cx, headCy + headR + 14.f }, { cx - 9.f, headCy + headR + 25.f }, st, 1.6f);
    canvas.drawLine({ cx, headCy + headR + 14.f }, { cx + 9.f, headCy + headR + 25.f }, st, 1.6f);
    const Rect labelR{ cx - p.boxW * 0.5f, headCy + headR + 27.f, p.boxW, p.label.height + 4.f };
    detail::paintRichLabel(canvas, shaper, p.label, labelR, pal.nodeText, font, Align::Center);
}

void paintSequence(Canvas& canvas, TextShaper& shaper, const detail::SequenceIR& seq,
                   const FontSpec& baseFont, const MermaidPalette& pal, const PaintState& state) {
    FontSpec msgFont = baseFont;
    msgFont.size = std::max(11.f, baseFont.size * 0.92f);
    FontSpec tagFont = msgFont;
    tagFont.weight = 700;

    // 1. Rect 高亮背景区
    for (const auto& b : seq.blocks) {
        if (!b.isRectHighlight) continue;
        Color c = b.fillColor.a() ? b.fillColor.withAlpha(0.22f) : pal.accentSoft;
        canvas.fillRoundRect(b.rect, 4.f, c);
    }

    // 2. 虚线生命线
    for (const auto& p : seq.participants) {
        canvas.drawLineDashed({ p.x, seq.headerBottomY }, { p.x, seq.lifelineBottomY },
                              pal.clusterBorder, 1.2f, 5.f, 4.f);
    }

    // 3. 激活条
    for (const auto& act : seq.activations) {
        if (act.participantIdx < 0 || act.participantIdx >= static_cast<int>(seq.participants.size())) continue;
        const float cx = seq.participants[act.participantIdx].x + static_cast<float>(act.depth) * 5.f;
        const Rect r{ cx - 5.f, act.yStart, 10.f, std::max(12.f, act.yEnd - act.yStart) };
        canvas.fillRoundRect(r, 2.f, pal.accentSoft);
        canvas.strokeRoundRect(r, 2.f, pal.accent, 1.2f);
    }

    // 4. loop / alt / opt / par 嵌套控制块
    for (const auto& b : seq.blocks) {
        if (b.isRectHighlight) continue;
        canvas.fillRoundRect(b.rect, 4.f, pal.clusterBg.withAlpha(0.28f));
        canvas.strokeRoundRect(b.rect, 4.f, pal.clusterBorder, 1.2f);
        // 左上角斜切关键词角标
        const float tagW = std::max(48.f, static_cast<float>(b.keyword.size()) * 8.5f + 16.f);
        const float tagH = 20.f;
        Path tag;
        tag.moveTo(b.rect.x, b.rect.y)
           .lineTo(b.rect.x + tagW, b.rect.y)
           .lineTo(b.rect.x + tagW, b.rect.y + tagH - 5.f)
           .lineTo(b.rect.x + tagW - 6.f, b.rect.y + tagH)
           .lineTo(b.rect.x, b.rect.y + tagH).close();
        canvas.fillPath(tag, pal.accentSoft);
        canvas.strokePath(tag, pal.clusterBorder, 1.f);
        drawTextSingle(canvas, shaper, b.keyword, tagFont,
                       Rect{ b.rect.x + 4.f, b.rect.y, tagW - 10.f, tagH }, pal.accent, Align::Center);
        if (!b.title.empty()) {
            drawTextSingle(canvas, shaper, L"[" + b.title + L"]", msgFont,
                           Rect{ b.rect.x + tagW + 8.f, b.rect.y, b.rect.w - tagW - 16.f, tagH },
                           pal.clusterTitle, Align::Start);
        }
        for (const auto& [divY, divTitle] : b.dividers) {
            canvas.drawLineDashed({ b.rect.x, divY }, { b.rect.right(), divY },
                                  pal.clusterBorder, 1.1f, 5.f, 4.f);
            if (!divTitle.empty()) {
                drawTextSingle(canvas, shaper, L"[" + divTitle + L"]", msgFont,
                               Rect{ b.rect.x + 10.f, divY + 2.f, b.rect.w - 20.f, 18.f },
                               pal.clusterTitle, Align::Start);
            }
        }
    }

    // 5. 顶/底参与者框或火柴人 Actor
    for (const auto& p : seq.participants) {
        const bool hov = (!state.hoveredNodeId.empty() && state.hoveredNodeId == p.id);
        const float topY = seq.headerBottomY - p.boxH;
        const float botY = seq.lifelineBottomY;
        if (p.isActor) {
            drawSeqActor(canvas, shaper, p, topY, baseFont, pal, hov);
            drawSeqActor(canvas, shaper, p, botY + 4.f, baseFont, pal, hov);
        } else {
            for (float yy : { topY, botY }) {
                const Rect box{ p.x - p.boxW * 0.5f, yy, p.boxW, p.boxH };
                canvas.fillRoundRect(box, 6.f, hov ? pal.nodeHoverBg : pal.nodeBg);
                canvas.strokeRoundRect(box, 6.f, hov ? pal.accent : pal.nodeBorder, hov ? 2.f : 1.4f);
                detail::paintRichLabel(canvas, shaper, p.label, box.inset(6.f), pal.nodeText, baseFont, Align::Center);
            }
        }
    }

    // 6. 消息箭头与 Note
    for (const auto& ev : seq.events) {
        if (ev.kind == detail::SeqEventKind::Message) {
            if (ev.activateDelta == 2 || ev.activateDelta == -2) continue;
            if (ev.fromIdx < 0 || ev.toIdx < 0) continue;
            const float x1 = seq.participants[ev.fromIdx].x;
            const float x2 = seq.participants[ev.toIdx].x;
            const bool dotted = (ev.arrow == detail::SeqArrowKind::DottedArrow ||
                                 ev.arrow == detail::SeqArrowKind::DottedLine ||
                                 ev.arrow == detail::SeqArrowKind::DottedCross ||
                                 ev.arrow == detail::SeqArrowKind::DottedAsync);
            detail::ArrowHead head = detail::ArrowHead::Normal;
            if (ev.arrow == detail::SeqArrowKind::SolidLine || ev.arrow == detail::SeqArrowKind::DottedLine)
                head = detail::ArrowHead::None;
            else if (ev.arrow == detail::SeqArrowKind::SolidCross || ev.arrow == detail::SeqArrowKind::DottedCross)
                head = detail::ArrowHead::Cross;
            else if (ev.arrow == detail::SeqArrowKind::SolidAsync || ev.arrow == detail::SeqArrowKind::DottedAsync)
                head = detail::ArrowHead::Open;

            if (ev.fromIdx == ev.toIdx) {
                // 自调用回路
                const float loopW = 38.f, loopH = 22.f;
                Path lp;
                lp.moveTo(x1, ev.y).lineTo(x1 + loopW, ev.y).lineTo(x1 + loopW, ev.y + loopH).lineTo(x1 + 5.f, ev.y + loopH);
                if (dotted) canvas.strokePathDashed(lp, pal.edgeLine, 1.5f, 5.f, 4.f);
                else canvas.strokePath(lp, pal.edgeLine, 1.5f);
                detail::drawArrowHead(canvas, head, { x1, ev.y + loopH }, { -1.f, 0.f }, pal.edgeLine, pal.canvasBg, 1.5f);
                if (!ev.label.empty()) {
                    const Rect lr{ x1 + 8.f, ev.y - ev.label.height - 4.f, ev.label.width + 8.f, ev.label.height + 2.f };
                    detail::paintRichLabel(canvas, shaper, ev.label, lr, pal.edgeLabelText, msgFont, Align::Start);
                }
            } else {
                const float dirX = (x2 > x1) ? 1.f : -1.f;
                const float trim = (head == detail::ArrowHead::Normal) ? 6.f : 0.f;
                if (dotted) canvas.drawLineDashed({ x1, ev.y }, { x2 - dirX * trim, ev.y }, pal.edgeLine, 1.5f, 5.f, 4.f);
                else canvas.drawLine({ x1, ev.y }, { x2 - dirX * trim, ev.y }, pal.edgeLine, 1.5f);
                detail::drawArrowHead(canvas, head, { x2, ev.y }, { dirX, 0.f }, pal.edgeLine, pal.canvasBg, 1.5f);

                if (!ev.label.empty()) {
                    const float midX = (x1 + x2) * 0.5f;
                    const Rect lr{ midX - ev.label.width * 0.5f - 4.f, ev.y - ev.label.height - 5.f,
                                   ev.label.width + 8.f, ev.label.height + 2.f };
                    detail::paintRichLabel(canvas, shaper, ev.label, lr, pal.edgeLabelText, msgFont, Align::Center);
                }
            }
        } else if (ev.kind == detail::SeqEventKind::Note) {
            Path np = detail::buildNodeShapePath(detail::NodeShape::NoteBox, ev.box.center().x, ev.box.center().y,
                                                 ev.box.w, ev.box.h);
            canvas.fillPath(np, pal.noteBg);
            canvas.strokePath(np, pal.noteBorder, 1.2f);
            const float fold = 10.f;
            Path ear;
            ear.moveTo(ev.box.right() - fold, ev.box.y)
               .lineTo(ev.box.right() - fold, ev.box.y + fold)
               .lineTo(ev.box.right(), ev.box.y + fold);
            canvas.strokePath(ear, pal.noteBorder, 1.2f);
            detail::paintRichLabel(canvas, shaper, ev.label, ev.box.inset(6.f), pal.noteText, msgFont, Align::Center);
        }
    }
}

void paintGantt(Canvas& canvas, TextShaper& shaper, const detail::GanttIR& gantt,
                const FontSpec& baseFont, const MermaidPalette& pal, const PaintState& state) {
    FontSpec titleFont = baseFont;
    titleFont.size = baseFont.size + 3.f;
    titleFont.weight = 700;
    FontSpec smallFont = baseFont;
    smallFont.size = std::max(10.5f, baseFont.size * 0.85f);
    FontSpec secFont = baseFont;
    secFont.weight = 600;

    if (!gantt.title.empty()) {
        drawTextSingle(canvas, shaper, gantt.title, titleFont,
                       Rect{ 12.f, 8.f, gantt.width - 24.f, 26.f }, pal.nodeText, Align::Center);
    }

    // 1. 分组斑马带与左侧分组标题
    for (size_t si = 0; si < gantt.sections.size(); ++si) {
        const auto& sec = gantt.sections[si];
        if (sec.rowCount <= 0) continue;
        const float y0 = gantt.headerH + 8.f + static_cast<float>(sec.firstRow) * gantt.rowH;
        const float h = static_cast<float>(sec.rowCount) * gantt.rowH;
        if (si % 2 == 0) {
            canvas.fillRect(Rect{ 8.f, y0, gantt.width - 16.f, h }, pal.clusterBg.withAlpha(0.45f));
        }
        drawTextSingle(canvas, shaper, sec.name, secFont,
                       Rect{ 12.f, y0, gantt.labelColW - 8.f, h }, pal.clusterTitle, Align::Start);
    }

    // 2. 垂直日期刻度线与日期标签
    const int tickCount = 6;
    const double span = std::max(1.0, gantt.maxDay - gantt.minDay);
    const float gridTop = gantt.headerH + 4.f;
    const float gridBottom = gantt.height - 16.f;
    for (int i = 0; i <= tickCount; ++i) {
        const float ratio = static_cast<float>(i) / static_cast<float>(tickCount);
        const float x = gantt.chartLeft + ratio * gantt.chartWidth;
        canvas.drawLine({ x, gridTop }, { x, gridBottom }, pal.ganttGrid, 1.f);
        const double day = gantt.minDay + span * static_cast<double>(ratio);
        drawTextSingle(canvas, shaper, formatDayShort(day), smallFont,
                       Rect{ x - 28.f, gantt.headerH - 20.f, 56.f, 18.f }, pal.edgeLabelText, Align::Center);
    }
    canvas.drawLine({ gantt.chartLeft, gridTop }, { gantt.chartLeft + gantt.chartWidth, gridTop }, pal.clusterBorder, 1.f);

    // 3. 任务条与里程碑菱形
    for (const auto& tk : gantt.tasks) {
        Color barCol = pal.ganttDefault;
        if (tk.status == detail::GanttTaskStatus::Done) barCol = pal.ganttDone;
        else if (tk.status == detail::GanttTaskStatus::Active) barCol = pal.ganttActive;
        else if (tk.status == detail::GanttTaskStatus::Crit || tk.isCrit) barCol = pal.ganttCrit;

        const std::wstring taskKey = tk.id.empty() ? tk.name : tk.id;
        const bool isHov = (!state.hoveredNodeId.empty() && state.hoveredNodeId == taskKey);
        if (tk.status == detail::GanttTaskStatus::Milestone) {
            const Point c = tk.barRect.center();
            const float r = isHov ? 9.5f : 8.f;
            Path dm;
            dm.moveTo(c.x, c.y - r).lineTo(c.x + r, c.y).lineTo(c.x, c.y + r).lineTo(c.x - r, c.y).close();
            canvas.fillPath(dm, pal.ganttCrit);
            if (isHov) canvas.strokePath(dm, pal.accent, 1.6f);
            drawTextSingle(canvas, shaper, tk.name, smallFont,
                           Rect{ c.x + r + 6.f, tk.rowY, 200.f, gantt.rowH }, pal.nodeText, Align::Start);
        } else {
            canvas.fillRoundRect(tk.barRect, 4.f, isHov ? barCol.adjustLightness(0.06f) : barCol);
            if (isHov) {
                canvas.strokeRoundRect(tk.barRect, 4.f, pal.accent, 1.8f);
            } else if (tk.isCrit) {
                canvas.strokeRoundRect(tk.barRect, 4.f, pal.ganttCrit.adjustLightness(-0.15f), 1.6f);
            }
            const TextMetrics tm = shaper.measure(tk.name, smallFont, kInfinity, false);
            if (tm.width + 12.f <= tk.barRect.w) {
                drawTextSingle(canvas, shaper, tk.name, smallFont, tk.barRect.inset(4.f),
                               Color::rgb(0xFFFFFF), Align::Center);
            } else {
                drawTextSingle(canvas, shaper, tk.name, smallFont,
                               Rect{ tk.barRect.right() + 6.f, tk.rowY, 220.f, gantt.rowH },
                               pal.nodeText, Align::Start);
            }
        }
    }
}

}  // namespace

void paintDiagram(Canvas& canvas, TextShaper& shaper, const CompiledDiagram& diagram,
                  const MermaidPalette& palette, const PaintState& state) {
    if (!diagram.ok || !diagram.impl) return;
    const auto& impl = *diagram.impl;

    switch (impl.type) {
    case DiagramType::Flowchart:
    case DiagramType::State:
    case DiagramType::Class:
    case DiagramType::Er:
        paintGraph(canvas, shaper, impl.graph, impl.uiFont, palette, state);
        break;
    case DiagramType::Sequence:
        paintSequence(canvas, shaper, impl.sequence, impl.uiFont, palette, state);
        break;
    case DiagramType::Gantt:
        paintGantt(canvas, shaper, impl.gantt, impl.uiFont, palette, state);
        break;
    default:
        break;
    }
}

HitResult hitTestDiagram(const CompiledDiagram& diagram, Point logicPos) {
    HitResult res;
    if (!diagram.ok || !diagram.impl) return res;
    const auto& impl = *diagram.impl;

    if (impl.type == DiagramType::Flowchart || impl.type == DiagramType::State ||
        impl.type == DiagramType::Class || impl.type == DiagramType::Er) {
        for (int i = static_cast<int>(impl.graph.nodes.size()) - 1; i >= 0; --i) {
            const auto& n = impl.graph.nodes[i];
            if (n.isCluster) continue;
            const Rect box{ n.x - n.w * 0.5f, n.y - n.h * 0.5f, n.w, n.h };
            if (box.contains(logicPos)) {
                res.hit = true;
                res.nodeId = n.id;
                res.label = n.labelText;
                res.logicBounds = box;
                return res;
            }
        }
    } else if (impl.type == DiagramType::Sequence) {
        for (const auto& p : impl.sequence.participants) {
            const Rect topBox{ p.x - p.boxW * 0.5f, impl.sequence.headerBottomY - p.boxH, p.boxW, p.boxH };
            const Rect botBox{ p.x - p.boxW * 0.5f, impl.sequence.lifelineBottomY, p.boxW, p.boxH };
            if (topBox.contains(logicPos) || botBox.contains(logicPos)) {
                res.hit = true;
                res.nodeId = p.id;
                res.label = p.labelText;
                res.logicBounds = topBox.contains(logicPos) ? topBox : botBox;
                return res;
            }
        }
    } else if (impl.type == DiagramType::Gantt) {
        for (const auto& tk : impl.gantt.tasks) {
            if (tk.barRect.contains(logicPos)) {
                res.hit = true;
                res.nodeId = tk.id.empty() ? tk.name : tk.id;
                res.label = tk.name;
                res.logicBounds = tk.barRect;
                return res;
            }
        }
    }
    return res;
}

}  // namespace el::mermaid
