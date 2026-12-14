// Flowchart / Graph 上下文敏感解析器：
// 支持 14 种节点形状、嵌套 subgraph + 独立 direction、链式与 & 分叉边、
// |label| 与 -- label --> 边标签、$$...$$ 原样保护、style / classDef / class / :::className。
#include "mermaid_ir.h"

#include <algorithm>
#include <cwctype>

namespace el::mermaid::detail {
namespace {

bool parseDirToken(std::wstring_view tok, FlowDir* out) {
    std::wstring s = toLowerAscii(trimWs(tok));
    if (s == L"tb" || s == L"td") { *out = FlowDir::TB; return true; }
    if (s == L"bt")               { *out = FlowDir::BT; return true; }
    if (s == L"lr")               { *out = FlowDir::LR; return true; }
    if (s == L"rl")               { *out = FlowDir::RL; return true; }
    return false;
}

bool isIdChar(wchar_t c) {
    return std::iswalnum(static_cast<wint_t>(c)) || c == L'_' || c == L'-' || c > 0x7F;
}

// 解析 style/classDef 的逗号分隔键值（fill:#xxx,stroke:#yyy,color:#zzz,stroke-width:2px,stroke-dasharray:5 5）
void parseStyleList(std::wstring_view list, StyleClass& sc) {
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t comma = list.find(L',', pos);
        std::wstring item = trimWs(comma == std::wstring_view::npos ? list.substr(pos) : list.substr(pos, comma - pos));
        size_t colon = item.find(L':');
        if (colon != std::wstring::npos) {
            std::wstring key = toLowerAscii(trimWs(item.substr(0, colon)));
            std::wstring val = trimWs(item.substr(colon + 1));
            Color c;
            if (key == L"fill" && parseCssColor(val, &c)) sc.fill = c;
            else if (key == L"stroke" && parseCssColor(val, &c)) sc.stroke = c;
            else if (key == L"color" && parseCssColor(val, &c)) sc.color = c;
            else if (key == L"stroke-width") {
                try { sc.strokeWidth = std::stof(val); } catch (...) {}
            } else if (key == L"stroke-dasharray" && !val.empty() && val != L"none" && val != L"0") {
                sc.strokeDashed = true;
            }
        }
        if (comma == std::wstring_view::npos) break;
        pos = comma + 1;
    }
}

// 去除外层双引号并保护 $$...$$ 内反斜杠
std::wstring unquoteLabel(std::wstring_view raw) {
    std::wstring s = trimWs(raw);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

// 形状括号对表（按开闭定界符长度降序匹配，避免前缀歧义）
struct ShapeDelim {
    const wchar_t* open;
    const wchar_t* close;
    NodeShape shape;
};

constexpr ShapeDelim kShapeDelims[] = {
    { L"(((", L")))", NodeShape::DoubleCircle },
    { L"([",  L"])",  NodeShape::Stadium },
    { L"[[",  L"]]",  NodeShape::Subroutine },
    { L"[(",  L")]",  NodeShape::Cylinder },
    { L"((",  L"))",  NodeShape::Circle },
    { L"{{",  L"}}",  NodeShape::Hexagon },
    { L"[/",  L"/]",  NodeShape::Parallelogram },
    { L"[\\", L"\\]", NodeShape::ParallelogramAlt },
    { L"[/",  L"\\]", NodeShape::Trapezoid },
    { L"[\\", L"/]",  NodeShape::TrapezoidAlt },
    { L"[",   L"]",   NodeShape::Rect },
    { L"(",   L")",   NodeShape::RoundRect },
    { L"{",   L"}",   NodeShape::Diamond },
    { L">",   L"]",   NodeShape::Asymmetric },
};

// 查找与开定界符匹配的闭定界符，严格跳过双引号与 $$...$$ 公式区间，并平衡单层嵌套括号（如 A(func(x)) / B[arr[0]]）
size_t findMatchingClose(std::wstring_view line, size_t start, std::wstring_view openDelim,
                         std::wstring_view closeDelim) {
    bool inQuote = false;
    bool inMath = false;
    int nestDepth = 0;
    const size_t n = line.size();
    const size_t clen = closeDelim.size();
    const wchar_t nestOpen = (clen == 1 && (closeDelim[0] == L')' || closeDelim[0] == L']' || closeDelim[0] == L'}'))
                                 ? openDelim.back()
                                 : 0;
    const wchar_t nestClose = (nestOpen != 0) ? closeDelim[0] : 0;

    for (size_t i = start; i + clen <= n; ++i) {
        if (i + 1 < n && line[i] == L'$' && line[i + 1] == L'$') {
            inMath = !inMath;
            ++i;
            continue;
        }
        if (!inMath && line[i] == L'"') {
            inQuote = !inQuote;
            continue;
        }
        if (!inQuote && !inMath) {
            if (nestOpen != 0 && line[i] == nestOpen && nestOpen != nestClose) {
                ++nestDepth;
                continue;
            }
            if (line.substr(i, clen) == closeDelim) {
                if (nestDepth > 0) {
                    --nestDepth;
                    continue;
                }
                return i;
            }
        }
    }
    return std::wstring_view::npos;
}

// 从 pos 解析一个节点（含可选形状与 :::className），返回节点在 GraphIR 的下标；失败返回 -1
int parseNodeRef(std::wstring_view line, size_t& pos, GraphIR& g, int currentCluster, size_t maxNodes) {
    const size_t n = line.size();
    while (pos < n && (line[pos] == L' ' || line[pos] == L'\t')) ++pos;
    if (pos >= n) return -1;

    // 读节点 ID（遇到形状定界符、空白、边运算符开头、& 或 ::: 停止）
    const size_t idStart = pos;
    while (pos < n) {
        wchar_t c = line[pos];
        if (c == L' ' || c == L'\t' || c == L'[' || c == L'(' || c == L'{' || c == L'>' ||
            c == L'<' || c == L'=' || c == L'~' || c == L'&' || c == L';' || c == L'|') {
            break;
        }
        if (c == L':' && pos + 2 < n && line[pos + 1] == L':' && line[pos + 2] == L':') break;
        // 碰到边连接符前缀 (-- / -. / -x / -o) 时停止
        if (c == L'-' && pos + 1 < n &&
            (line[pos + 1] == L'-' || line[pos + 1] == L'.' || line[pos + 1] == L'>')) {
            break;
        }
        if (!isIdChar(c)) break;
        ++pos;
    }
    if (pos == idStart) return -1;
    std::wstring id(line.substr(idStart, pos - idStart));

    if (g.idToIndex.find(id) == g.idToIndex.end() && g.nodes.size() >= maxNodes) {
        return -1;
    }
    const int idx = g.ensureNode(id, currentCluster);

    // 可选紧随的形状与标签
    for (const auto& sd : kShapeDelims) {
        const std::wstring_view ov(sd.open);
        const std::wstring_view cv(sd.close);
        if (pos + ov.size() <= n && line.substr(pos, ov.size()) == ov) {
            const size_t contentStart = pos + ov.size();
            const size_t closePos = findMatchingClose(line, contentStart, ov, cv);
            if (closePos != std::wstring_view::npos) {
                g.nodes[idx].shape = sd.shape;
                g.nodes[idx].labelText = unquoteLabel(line.substr(contentStart, closePos - contentStart));
                pos = closePos + cv.size();
                break;
            }
        }
    }

    // 可选 :::className 语法
    if (pos + 3 < n && line.substr(pos, 3) == L":::") {
        pos += 3;
        size_t cs = pos;
        while (pos < n && isIdChar(line[pos])) ++pos;
        if (pos > cs) {
            g.nodes[idx].cssClasses.emplace_back(line.substr(cs, pos - cs));
        }
    }
    return idx;
}

struct ParsedEdgeOp {
    EdgeLineStyle style = EdgeLineStyle::Solid;
    ArrowHead startArrow = ArrowHead::None;
    ArrowHead endArrow = ArrowHead::Normal;
    int minlen = 1;
    std::wstring inlineLabel;
};

// 解析一条边运算符（支持 --> / --- / -.-> / -.- / ==> / === / <--> / o--o / x--x / ~~~ 及 -- text --> / -->|text|）
bool parseEdgeOp(std::wstring_view line, size_t& pos, ParsedEdgeOp& op) {
    const size_t n = line.size();
    while (pos < n && (line[pos] == L' ' || line[pos] == L'\t')) ++pos;
    if (pos >= n) return false;

    const size_t save = pos;
    op = ParsedEdgeOp{};

    // 可选起始箭头（< / o / x）
    if (line[pos] == L'<') {
        op.startArrow = ArrowHead::Normal;
        ++pos;
    } else if (line[pos] == L'o' && pos + 2 < n && (line[pos + 1] == L'-' || line[pos + 1] == L'=')) {
        op.startArrow = ArrowHead::Dot;
        ++pos;
    } else if (line[pos] == L'x' && pos + 2 < n && (line[pos + 1] == L'-' || line[pos + 1] == L'=')) {
        op.startArrow = ArrowHead::Cross;
        ++pos;
    }

    if (pos >= n) { pos = save; return false; }

    // 不可见边 ~~~
    if (line[pos] == L'~') {
        size_t cnt = 0;
        while (pos < n && line[pos] == L'~') { ++pos; ++cnt; }
        if (cnt >= 3) {
            op.style = EdgeLineStyle::Invisible;
            op.endArrow = ArrowHead::None;
            op.minlen = std::max(1, static_cast<int>(cnt) - 2);
            return true;
        }
        pos = save;
        return false;
    }

    // 粗线 === / ==> / == text ==>
    if (line[pos] == L'=') {
        size_t cnt = 0;
        while (pos < n && line[pos] == L'=') { ++pos; ++cnt; }
        if (cnt < 2) { pos = save; return false; }
        op.style = EdgeLineStyle::Thick;
        op.endArrow = ArrowHead::None;
        // 检查 == text ==> 形式
        if (pos < n && line[pos] == L' ') {
            const size_t endEq = line.find(L"==", pos + 1);
            if (endEq != std::wstring_view::npos) {
                op.inlineLabel = unquoteLabel(line.substr(pos, endEq - pos));
                pos = endEq;
                while (pos < n && line[pos] == L'=') ++pos;
            }
        }
        if (pos < n && line[pos] == L'>') { op.endArrow = ArrowHead::Normal; ++pos; }
        else if (pos < n && line[pos] == L'o') { op.endArrow = ArrowHead::Dot; ++pos; }
        else if (pos < n && line[pos] == L'x') { op.endArrow = ArrowHead::Cross; ++pos; }
        op.minlen = std::max(1, static_cast<int>(cnt) - 1);
    } else if (line[pos] == L'-') {
        // 虚线 -.-> / -.- / -. text .-> 或实线 --> / --- / -- text -->
        if (pos + 1 < n && line[pos + 1] == L'.') {
            op.style = EdgeLineStyle::Dashed;
            op.endArrow = ArrowHead::None;
            pos += 2;
            // -. text .-> 形式
            size_t dotIdx = pos;
            while (dotIdx < n && line[dotIdx] == L'.') ++dotIdx;
            if (dotIdx < n && line[dotIdx] == L'-') {
                pos = dotIdx + 1;
                while (pos < n && line[pos] == L'-') ++pos;
            } else {
                const size_t closeDot = line.find(L".-", pos);
                if (closeDot != std::wstring_view::npos) {
                    op.inlineLabel = unquoteLabel(line.substr(pos, closeDot - pos));
                    pos = closeDot + 2;
                    while (pos < n && line[pos] == L'-') ++pos;
                } else {
                    pos = save;
                    return false;
                }
            }
            if (pos < n && line[pos] == L'>') { op.endArrow = ArrowHead::Normal; ++pos; }
            else if (pos < n && line[pos] == L'o') { op.endArrow = ArrowHead::Dot; ++pos; }
            else if (pos < n && line[pos] == L'x') { op.endArrow = ArrowHead::Cross; ++pos; }
        } else {
            size_t cnt = 0;
            while (pos < n && line[pos] == L'-') { ++pos; ++cnt; }
            if (cnt < 2) { pos = save; return false; }
            op.style = EdgeLineStyle::Solid;
            op.endArrow = ArrowHead::None;
            // 检查 -- text --> 或 -- text --- 形式（注意必须后跟 -- 且中间无箭头）
            if (cnt == 2 && pos < n && line[pos] == L' ') {
                const size_t nextDash = line.find(L"--", pos + 1);
                if (nextDash != std::wstring_view::npos) {
                    const std::wstring_view between = line.substr(pos, nextDash - pos);
                    if (between.find(L"-->") == std::wstring_view::npos) {
                        op.inlineLabel = unquoteLabel(between);
                        pos = nextDash;
                        cnt = 0;
                        while (pos < n && line[pos] == L'-') { ++pos; ++cnt; }
                    }
                }
            }
            if (pos < n && line[pos] == L'>') { op.endArrow = ArrowHead::Normal; ++pos; }
            else if (pos < n && line[pos] == L'o') { op.endArrow = ArrowHead::Dot; ++pos; }
            else if (pos < n && line[pos] == L'x') { op.endArrow = ArrowHead::Cross; ++pos; }
            else if (cnt < 3 && op.startArrow == ArrowHead::None) {
                // 仅两个 -- 且无箭头不是合法无向边
                pos = save;
                return false;
            }
            op.minlen = std::max(1, static_cast<int>(cnt) - 1);
        }
    } else {
        pos = save;
        return false;
    }

    // 检查紧随的 |edge label| 语法
    while (pos < n && (line[pos] == L' ' || line[pos] == L'\t')) ++pos;
    if (pos < n && line[pos] == L'|') {
        const size_t closePipe = findMatchingClose(line, pos + 1, L"|", L"|");
        if (closePipe != std::wstring_view::npos) {
            op.inlineLabel = unquoteLabel(line.substr(pos + 1, closePipe - (pos + 1)));
            pos = closePipe + 1;
        }
    }
    return true;
}

// 按行外分号拆分语句（忽略引号、[]/()/ {} 与 $$...$$ 内部的分号）
std::vector<std::wstring> splitStatements(std::wstring_view line) {
    std::vector<std::wstring> stmts;
    std::wstring cur;
    bool inQuote = false, inMath = false;
    int depth = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        wchar_t c = line[i];
        if (i + 1 < line.size() && c == L'$' && line[i + 1] == L'$') {
            inMath = !inMath;
            cur.append(L"$$");
            ++i;
            continue;
        }
        if (!inMath && c == L'"') inQuote = !inQuote;
        if (!inQuote && !inMath) {
            if (c == L'[' || c == L'(' || c == L'{') ++depth;
            else if ((c == L']' || c == L')' || c == L'}') && depth > 0) --depth;
            if (c == L';' && depth == 0) {
                std::wstring t = trimWs(cur);
                if (!t.empty()) stmts.push_back(std::move(t));
                cur.clear();
                continue;
            }
        }
        cur.push_back(c);
    }
    std::wstring t = trimWs(cur);
    if (!t.empty()) stmts.push_back(std::move(t));
    return stmts;
}

}  // namespace

ParseResult parseFlowchart(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out) {
    ParseResult pr;
    std::vector<int> clusterStack;
    int autoSubgraphId = 0;

    size_t pos = 0;
    size_t lineIdx = 0;
    bool headerParsed = false;

    while (pos <= pre.cleaned.size()) {
        size_t nl = pre.cleaned.find(L'\n', pos);
        std::wstring rawLine = (nl == std::wstring::npos)
            ? pre.cleaned.substr(pos)
            : pre.cleaned.substr(pos, nl - pos);
        const int origLine = lineIdx < pre.lineMap.size() ? pre.lineMap[lineIdx] : static_cast<int>(lineIdx + 1);
        ++lineIdx;

        for (const std::wstring& stmt : splitStatements(rawLine)) {
            if (stmt.empty()) continue;

            if (!headerParsed) {
                headerParsed = true;
                size_t sp = stmt.find_first_of(L" \t");
                if (sp != std::wstring::npos) {
                    FlowDir d;
                    if (parseDirToken(stmt.substr(sp + 1), &d)) out.direction = d;
                }
                continue;
            }

            const int curCluster = clusterStack.empty() ? -1 : clusterStack.back();

            // 1. direction TB/LR/...（子图内或顶层）
            if (startsWithNoCase(stmt, L"direction ") || startsWithNoCase(stmt, L"direction\t")) {
                FlowDir d;
                if (parseDirToken(stmt.substr(9), &d)) {
                    if (curCluster >= 0) {
                        out.nodes[curCluster].hasDirOverride = true;
                        out.nodes[curCluster].dirOverride = d;
                    } else {
                        out.direction = d;
                    }
                }
                continue;
            }

            // 2. subgraph id [标题] 或 subgraph 标题
            if (startsWithNoCase(stmt, L"subgraph ") || startsWithNoCase(stmt, L"subgraph\t") ||
                toLowerAscii(stmt) == L"subgraph") {
                if (static_cast<int>(clusterStack.size()) >= opt.maxSubgraphDepth) {
                    return { false, origLine, 1, L"subgraph 嵌套层数超过上限" };
                }
                std::wstring rest = stmt.size() > 8 ? trimWs(stmt.substr(8)) : L"";
                std::wstring cid, ctitle;
                const size_t lb = rest.find(L'[');
                const size_t rb = rest.rfind(L']');
                if (lb != std::wstring::npos && rb != std::wstring::npos && rb > lb) {
                    cid = trimWs(rest.substr(0, lb));
                    ctitle = unquoteLabel(rest.substr(lb + 1, rb - lb - 1));
                } else if (!rest.empty()) {
                    // 无括号时，去掉首尾引号同时作 ID 与标题
                    std::wstring unq = unquoteLabel(rest);
                    cid = unq;
                    ctitle = unq;
                }
                if (cid.empty()) cid = L"__sub_" + std::to_wstring(++autoSubgraphId);
                const int cIdx = out.ensureNode(cid, curCluster);
                out.nodes[cIdx].isCluster = true;
                out.nodes[cIdx].labelText = ctitle;
                clusterStack.push_back(cIdx);
                continue;
            }

            // 3. end 关闭当前 subgraph
            if (toLowerAscii(stmt) == L"end") {
                if (!clusterStack.empty()) clusterStack.pop_back();
                continue;
            }

            // 4. classDef clsName fill:#...,stroke:#...
            if (startsWithNoCase(stmt, L"classdef ")) {
                std::wstring rest = trimWs(stmt.substr(9));
                size_t sp = rest.find_first_of(L" \t");
                if (sp != std::wstring::npos) {
                    std::wstring clsName = trimWs(rest.substr(0, sp));
                    StyleClass sc;
                    parseStyleList(rest.substr(sp + 1), sc);
                    out.classDefs[clsName] = sc;
                }
                continue;
            }

            // 5. class A,B clsName
            if (startsWithNoCase(stmt, L"class ")) {
                std::wstring rest = trimWs(stmt.substr(6));
                size_t sp = rest.find_last_of(L" \t");
                if (sp != std::wstring::npos) {
                    std::wstring idsPart = trimWs(rest.substr(0, sp));
                    std::wstring clsName = trimWs(rest.substr(sp + 1));
                    size_t p = 0;
                    while (p <= idsPart.size()) {
                        size_t cm = idsPart.find(L',', p);
                        std::wstring id = trimWs(cm == std::wstring::npos ? idsPart.substr(p) : idsPart.substr(p, cm - p));
                        if (!id.empty()) {
                            int idx = out.ensureNode(id, curCluster);
                            out.nodes[idx].cssClasses.push_back(clsName);
                        }
                        if (cm == std::wstring::npos) break;
                        p = cm + 1;
                    }
                }
                continue;
            }

            // 6. style nodeId fill:#...,stroke:#...
            if (startsWithNoCase(stmt, L"style ")) {
                std::wstring rest = trimWs(stmt.substr(6));
                size_t sp = rest.find_first_of(L" \t");
                if (sp != std::wstring::npos) {
                    std::wstring id = trimWs(rest.substr(0, sp));
                    StyleClass sc;
                    parseStyleList(rest.substr(sp + 1), sc);
                    int idx = out.ensureNode(id, curCluster);
                    if (sc.fill.a() != 0) out.nodes[idx].fill = sc.fill;
                    if (sc.stroke.a() != 0) out.nodes[idx].stroke = sc.stroke;
                    if (sc.color.a() != 0) out.nodes[idx].textColor = sc.color;
                    if (sc.strokeWidth > 0.f) out.nodes[idx].strokeWidth = sc.strokeWidth;
                    if (sc.strokeDashed) out.nodes[idx].strokeDashed = true;
                }
                continue;
            }

            // 7. linkStyle / click（静默容忍不报错）
            if (startsWithNoCase(stmt, L"linkstyle ") || startsWithNoCase(stmt, L"click ")) {
                continue;
            }

            // 8. 节点与链式/分叉边语句：A & B --> C & D --> E
            size_t cursor = 0;
            auto parseNodeGroup = [&](std::vector<int>& group) -> bool {
                group.clear();
                while (true) {
                    int ni = parseNodeRef(stmt, cursor, out, curCluster, opt.maxNodes);
                    if (ni < 0) return !group.empty();
                    group.push_back(ni);
                    while (cursor < stmt.size() && (stmt[cursor] == L' ' || stmt[cursor] == L'\t')) ++cursor;
                    if (cursor < stmt.size() && stmt[cursor] == L'&') {
                        ++cursor;
                        continue;
                    }
                    break;
                }
                return !group.empty();
            };

            std::vector<int> leftGroup;
            if (!parseNodeGroup(leftGroup)) {
                return { false, origLine, static_cast<int>(cursor + 1), L"无法识别的流程图语句: " + stmt };
            }

            while (cursor < stmt.size()) {
                ParsedEdgeOp op;
                if (!parseEdgeOp(stmt, cursor, op)) break;
                std::vector<int> rightGroup;
                if (!parseNodeGroup(rightGroup)) {
                    return { false, origLine, static_cast<int>(cursor + 1), L"连线右侧缺少目标节点: " + stmt };
                }
                for (int u : leftGroup) {
                    for (int v : rightGroup) {
                        if (out.edges.size() >= opt.maxEdges) {
                            return { false, origLine, 1, L"边数量超过上限" };
                        }
                        GraphEdge e;
                        e.src = u;
                        e.dst = v;
                        e.labelText = op.inlineLabel;
                        e.lineStyle = op.style;
                        e.startArrow = op.startArrow;
                        e.endArrow = op.endArrow;
                        e.minlen = op.minlen;
                        out.edges.push_back(std::move(e));
                    }
                }
                leftGroup = std::move(rightGroup);
            }
        }

        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }

    out.applyClassDefs();
    if (out.nodes.empty()) {
        return { false, 1, 1, L"流程图未定义任何节点" };
    }
    return pr;
}

}  // namespace el::mermaid::detail
