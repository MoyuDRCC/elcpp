// 统计与树图桥接解析器（Pie / XYChart / Radar / Sankey / Treemap / Mindmap -> ChartBridgeData）：
// 解析后由组件层直接派发到 elcpp 既有 ECharts 对标图表内核，零重复造轮子。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>

namespace el::mermaid::detail {
namespace {

std::wstring unquote(std::wstring_view s) {
    std::wstring t = trimWs(s);
    if (t.size() >= 2 && ((t.front() == L'"' && t.back() == L'"') ||
                          (t.front() == L'\'' && t.back() == L'\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::vector<std::wstring> splitBracketList(std::wstring_view s) {
    std::vector<std::wstring> out;
    size_t lb = s.find(L'[');
    size_t rb = s.rfind(L']');
    if (lb == std::wstring_view::npos || rb == std::wstring_view::npos || rb <= lb) return out;
    std::wstring_view inner = s.substr(lb + 1, rb - lb - 1);
    size_t p = 0;
    while (p <= inner.size()) {
        size_t cm = inner.find(L',', p);
        std::wstring item = unquote(cm == std::wstring_view::npos ? inner.substr(p) : inner.substr(p, cm - p));
        if (!item.empty()) out.push_back(std::move(item));
        if (cm == std::wstring_view::npos) break;
        p = cm + 1;
    }
    return out;
}

std::vector<double> parseNumberList(std::wstring_view s) {
    std::vector<double> out;
    for (const auto& tok : splitBracketList(s)) {
        try {
            out.push_back(std::stod(tok));
        } catch (...) {}
    }
    return out;
}

std::vector<std::wstring> getRawLines(const PreprocessedCode& pre) {
    std::vector<std::wstring> lines;
    size_t pos = 0;
    while (pos <= pre.cleaned.size()) {
        size_t nl = pre.cleaned.find(L'\n', pos);
        lines.push_back((nl == std::wstring::npos) ? pre.cleaned.substr(pos) : pre.cleaned.substr(pos, nl - pos));
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }
    return lines;
}

// 去除 Mindmap 节点形状外框 ((root)) / (node) / [node] / {{node}}
std::wstring stripMindmapShape(std::wstring_view raw) {
    std::wstring s = trimWs(raw);
    static const std::pair<const wchar_t*, const wchar_t*> kPairs[] = {
        { L"((", L"))" }, { L"{{", L"}}" }, { L"([", L"])" },
        { L"(", L")" },   { L"[", L"]" },   { L"{", L"}" },
    };
    for (const auto& [op, cl] : kPairs) {
        std::wstring_view ov(op), cv(cl);
        if (s.size() > ov.size() + cv.size() &&
            s.substr(0, ov.size()) == ov && s.substr(s.size() - cv.size()) == cv) {
            return unquote(s.substr(ov.size(), s.size() - ov.size() - cv.size()));
        }
    }
    return unquote(s);
}

}  // namespace

ParseResult parseChartBridge(const PreprocessedCode& pre, const CompileOptions& opt, ChartBridgeData& out) {
    (void)opt;
    out.title = pre.title;
    const auto lines = getRawLines(pre);
    bool headerDone = false;

    switch (pre.type) {
    case DiagramType::Pie: {
        for (const auto& raw : lines) {
            std::wstring t = trimWs(raw);
            if (t.empty()) continue;
            if (!headerDone) {
                headerDone = true;
                if (toLowerAscii(t).find(L"showdata") != std::wstring::npos) out.pieShowData = true;
                size_t ti = toLowerAscii(t).find(L"title ");
                if (ti != std::wstring::npos) out.title = unquote(t.substr(ti + 6));
                continue;
            }
            if (startsWithNoCase(t, L"title ")) {
                out.title = unquote(t.substr(6));
                continue;
            }
            size_t col = t.find(L':');
            if (col != std::wstring::npos) {
                std::wstring label = unquote(t.substr(0, col));
                try {
                    double v = std::stod(trimWs(t.substr(col + 1)));
                    if (!label.empty() && v >= 0.0) {
                        out.pieSlices.push_back({ std::move(label), v });
                    }
                } catch (...) {}
            }
        }
        if (out.pieSlices.empty()) return { false, 1, 1, L"Pie 图未定义任何数据项" };
        return {};
    }

    case DiagramType::XYChart: {
        int barIdx = 0, lineIdx = 0;
        for (const auto& raw : lines) {
            std::wstring t = trimWs(raw);
            if (t.empty()) continue;
            if (!headerDone) { headerDone = true; continue; }
            if (startsWithNoCase(t, L"title ")) {
                out.title = unquote(t.substr(6));
            } else if (startsWithNoCase(t, L"x-axis ")) {
                std::wstring rest = trimWs(t.substr(7));
                size_t lb = rest.find(L'[');
                if (lb != std::wstring::npos) {
                    out.xAxisTitle = unquote(rest.substr(0, lb));
                    out.xCategories = splitBracketList(rest);
                } else {
                    out.xAxisTitle = unquote(rest);
                }
            } else if (startsWithNoCase(t, L"y-axis ")) {
                std::wstring rest = trimWs(t.substr(7));
                size_t arrow = rest.find(L"-->");
                if (arrow != std::wstring::npos) {
                    std::wstring left = trimWs(rest.substr(0, arrow));
                    std::wstring right = trimWs(rest.substr(arrow + 3));
                    // 拆分标题与最小值
                    size_t sp = left.find_last_of(L" \t");
                    if (sp != std::wstring::npos) {
                        out.yAxisTitle = unquote(left.substr(0, sp));
                        left = trimWs(left.substr(sp + 1));
                    }
                    try {
                        out.yMin = std::stod(left);
                        out.yMax = std::stod(right);
                        out.hasYRange = true;
                    } catch (...) {}
                } else {
                    out.yAxisTitle = unquote(rest);
                }
            } else if (startsWithNoCase(t, L"bar ") || startsWithNoCase(t, L"line ")) {
                const bool isBar = startsWithNoCase(t, L"bar ");
                std::wstring rest = trimWs(t.substr(isBar ? 4 : 5));
                size_t lb = rest.find(L'[');
                std::wstring sname = (lb != std::wstring::npos) ? unquote(rest.substr(0, lb)) : L"";
                if (sname.empty()) {
                    sname = isBar ? (L"柱状 " + std::to_wstring(++barIdx)) : (L"折线 " + std::to_wstring(++lineIdx));
                }
                auto vals = parseNumberList(rest);
                if (!vals.empty()) {
                    out.xySeries.push_back({ isBar, std::move(sname), std::move(vals) });
                }
            }
        }
        if (out.xySeries.empty()) return { false, 1, 1, L"XYChart 未定义任何 bar 或 line 系列" };
        return {};
    }

    case DiagramType::Radar: {
        for (const auto& raw : lines) {
            std::wstring t = trimWs(raw);
            if (t.empty()) continue;
            if (!headerDone) { headerDone = true; continue; }
            if (startsWithNoCase(t, L"title ")) {
                out.title = unquote(t.substr(6));
            } else if (startsWithNoCase(t, L"axis ")) {
                std::wstring rest = trimWs(t.substr(5));
                size_t p = 0;
                while (p <= rest.size()) {
                    size_t cm = rest.find(L',', p);
                    std::wstring item = trimWs(cm == std::wstring::npos ? rest.substr(p) : rest.substr(p, cm - p));
                    size_t lb = item.find(L'['), rb = item.rfind(L']');
                    if (lb != std::wstring::npos && rb != std::wstring::npos && rb > lb) {
                        item = unquote(item.substr(lb + 1, rb - lb - 1));
                    } else {
                        item = unquote(item);
                    }
                    if (!item.empty()) out.radarAxes.push_back(std::move(item));
                    if (cm == std::wstring::npos) break;
                    p = cm + 1;
                }
            } else if (startsWithNoCase(t, L"curve ")) {
                std::wstring rest = trimWs(t.substr(6));
                size_t lb = rest.find(L'{');
                size_t rb = rest.rfind(L'}');
                if (lb != std::wstring::npos && rb != std::wstring::npos && rb > lb) {
                    std::wstring head = trimWs(rest.substr(0, lb));
                    std::wstring sname = head;
                    size_t b1 = head.find(L'['), b2 = head.rfind(L']');
                    if (b1 != std::wstring::npos && b2 != std::wstring::npos && b2 > b1) {
                        sname = unquote(head.substr(b1 + 1, b2 - b1 - 1));
                    }
                    std::wstring_view inner = std::wstring_view(rest).substr(lb + 1, rb - lb - 1);
                    std::vector<double> vals;
                    size_t p = 0;
                    while (p <= inner.size()) {
                        size_t cm = inner.find(L',', p);
                        std::wstring item = trimWs(cm == std::wstring_view::npos ? inner.substr(p) : inner.substr(p, cm - p));
                        size_t col = item.find(L':');
                        if (col != std::wstring::npos) item = trimWs(item.substr(col + 1));
                        try { vals.push_back(std::stod(item)); } catch (...) {}
                        if (cm == std::wstring_view::npos) break;
                        p = cm + 1;
                    }
                    if (!vals.empty()) out.radarSeries.push_back({ std::move(sname), std::move(vals) });
                }
            } else if (startsWithNoCase(t, L"max ")) {
                try { out.radarMax = std::stod(trimWs(t.substr(4))); out.hasRadarMax = true; } catch (...) {}
            }
        }
        if (out.radarAxes.empty() || out.radarSeries.empty()) {
            return { false, 1, 1, L"Radar 图缺少 axis 或 curve 定义" };
        }
        return {};
    }

    case DiagramType::Sankey: {
        for (const auto& raw : lines) {
            std::wstring t = trimWs(raw);
            if (t.empty()) continue;
            if (!headerDone) { headerDone = true; continue; }
            size_t c1 = t.find(L',');
            size_t c2 = (c1 == std::wstring::npos) ? std::wstring::npos : t.find(L',', c1 + 1);
            if (c1 != std::wstring::npos && c2 != std::wstring::npos) {
                std::wstring src = unquote(t.substr(0, c1));
                std::wstring dst = unquote(t.substr(c1 + 1, c2 - c1 - 1));
                try {
                    double v = std::stod(trimWs(t.substr(c2 + 1)));
                    if (!src.empty() && !dst.empty() && v > 0.0) {
                        out.sankeyLinks.push_back({ std::move(src), std::move(dst), v });
                    }
                } catch (...) {}
            }
        }
        if (out.sankeyLinks.empty()) return { false, 1, 1, L"Sankey 图未定义任何流向三元组" };
        return {};
    }

    case DiagramType::Treemap:
    case DiagramType::Mindmap: {
        const bool isTreemap = (pre.type == DiagramType::Treemap);
        std::vector<std::pair<int, BridgeTreeNode*>> stack;
        out.treeRoot = BridgeTreeNode{};
        bool hasRoot = false;

        // 为防止 vector 重分配令指针失效，先建扁平节点池再转树
        struct FlatTreeItem {
            int indent = 0;
            int parent = -1;
            std::wstring name;
            double value = 0.0;
        };
        std::vector<FlatTreeItem> pool;

        for (const auto& raw : lines) {
            std::wstring t = trimWs(raw);
            if (t.empty()) continue;
            if (!headerDone) { headerDone = true; continue; }
            if (startsWithNoCase(t, L"::icon(") || startsWithNoCase(t, L":::")) continue;

            int indent = 0;
            for (wchar_t c : raw) {
                if (c == L' ') ++indent;
                else if (c == L'\t') indent += 4;
                else break;
            }

            std::wstring name = t;
            double val = 0.0;
            if (isTreemap) {
                size_t col = t.rfind(L':');
                if (col != std::wstring::npos) {
                    try {
                        val = std::stod(trimWs(t.substr(col + 1)));
                        name = unquote(t.substr(0, col));
                    } catch (...) {
                        name = unquote(t);
                    }
                } else {
                    name = unquote(t);
                }
            } else {
                name = stripMindmapShape(t);
            }

            int parentIdx = -1;
            for (int k = static_cast<int>(pool.size()) - 1; k >= 0; --k) {
                if (pool[k].indent < indent) {
                    parentIdx = k;
                    break;
                }
            }
            pool.push_back({ indent, parentIdx, std::move(name), val });
            hasRoot = true;
        }

        if (!hasRoot) {
            return { false, 1, 1, isTreemap ? L"Treemap 未定义任何节点" : L"Mindmap 未定义任何节点" };
        }

        // 若有多个顶层节点，自动包一层虚拟根
        std::vector<int> roots;
        for (int i = 0; i < static_cast<int>(pool.size()); ++i) {
            if (pool[i].parent < 0) roots.push_back(i);
        }

        auto buildNode = [&](auto&& self, int idx) -> BridgeTreeNode {
            BridgeTreeNode bn;
            bn.name = pool[idx].name;
            bn.value = pool[idx].value;
            for (int c = 0; c < static_cast<int>(pool.size()); ++c) {
                if (pool[c].parent == idx) bn.children.push_back(self(self, c));
            }
            if (bn.children.empty() && bn.value <= 0.0 && isTreemap) bn.value = 1.0;
            return bn;
        };

        if (roots.size() == 1) {
            out.treeRoot = buildNode(buildNode, roots[0]);
        } else {
            out.treeRoot.name = out.title.empty() ? (isTreemap ? L"Treemap" : L"Mindmap") : out.title;
            for (int r : roots) out.treeRoot.children.push_back(buildNode(buildNode, r));
        }
        (void)stack;
        return {};
    }

    default:
        return { false, 1, 1, L"非桥接图表类型" };
    }
}

}  // namespace el::mermaid::detail
