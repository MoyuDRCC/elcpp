// State Diagram v2 / Class Diagram / ER Diagram 解析器（全部输出统一 GraphIR，复用分层复合布局引擎）。
#include "mermaid_ir.h"

#include <algorithm>
#include <cwctype>

namespace el::mermaid::detail {
namespace {

bool parseDirSimple(std::wstring_view tok, FlowDir* out) {
    std::wstring s = toLowerAscii(trimWs(tok));
    if (s == L"tb" || s == L"td") { *out = FlowDir::TB; return true; }
    if (s == L"bt")               { *out = FlowDir::BT; return true; }
    if (s == L"lr")               { *out = FlowDir::LR; return true; }
    if (s == L"rl")               { *out = FlowDir::RL; return true; }
    return false;
}

std::wstring stripQuotes(std::wstring_view s) {
    std::wstring t = trimWs(s);
    if (t.size() >= 2 && ((t.front() == L'"' && t.back() == L'"') ||
                          (t.front() == L'\'' && t.back() == L'\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::vector<std::pair<int, std::wstring>> splitCleanLines(const PreprocessedCode& pre) {
    std::vector<std::pair<int, std::wstring>> out;
    size_t pos = 0, idx = 0;
    while (pos <= pre.cleaned.size()) {
        size_t nl = pre.cleaned.find(L'\n', pos);
        std::wstring line = (nl == std::wstring::npos) ? pre.cleaned.substr(pos) : pre.cleaned.substr(pos, nl - pos);
        int orig = idx < pre.lineMap.size() ? pre.lineMap[idx] : static_cast<int>(idx + 1);
        out.emplace_back(orig, std::move(line));
        ++idx;
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }
    return out;
}

}  // namespace

// ======================== 1. State Diagram (stateDiagram-v2) ========================
ParseResult parseStateDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out) {
    const auto lines = splitCleanLines(pre);
    std::vector<int> clusterStack;
    int startCounter = 0;
    int endCounter = 0;
    int noteCounter = 0;
    bool headerDone = false;

    auto ensureState = [&](const std::wstring& rawId, bool isTarget, int cluster) -> int {
        if (rawId == L"[*]") {
            std::wstring sid = isTarget
                ? (L"__state_end_" + std::to_wstring(++endCounter))
                : (L"__state_start_" + std::to_wstring(++startCounter));
            int idx = out.ensureNode(sid, cluster);
            out.nodes[idx].shape = isTarget ? NodeShape::StateEnd : NodeShape::StateStart;
            out.nodes[idx].labelText.clear();
            return idx;
        }
        int idx = out.ensureNode(rawId, cluster);
        if (out.nodes[idx].shape == NodeShape::Rect) {
            out.nodes[idx].shape = NodeShape::RoundRect;
        }
        return idx;
    };

    for (const auto& [origLine, rawLine] : lines) {
        std::wstring t = trimWs(rawLine);
        if (t.empty()) continue;
        if (!headerDone) { headerDone = true; continue; }

        const int curCluster = clusterStack.empty() ? -1 : clusterStack.back();

        if (t == L"}") {
            if (!clusterStack.empty()) clusterStack.pop_back();
            continue;
        }
        if (t == L"--") continue;  // 并发分隔符容忍

        if (startsWithNoCase(t, L"direction ")) {
            FlowDir d;
            if (parseDirSimple(t.substr(10), &d)) {
                if (curCluster >= 0) {
                    out.nodes[curCluster].hasDirOverride = true;
                    out.nodes[curCluster].dirOverride = d;
                } else {
                    out.direction = d;
                }
            }
            continue;
        }

        // note right of / left of S : text
        if (startsWithNoCase(t, L"note ")) {
            size_t ofPos = toLowerAscii(t).find(L" of ");
            size_t col = t.find(L':', ofPos == std::wstring::npos ? 0 : ofPos);
            if (ofPos != std::wstring::npos && col != std::wstring::npos) {
                std::wstring targetId = trimWs(t.substr(ofPos + 4, col - (ofPos + 4)));
                std::wstring noteTxt = trimWs(t.substr(col + 1));
                int tIdx = ensureState(targetId, false, curCluster);
                int nIdx = out.ensureNode(L"__note_" + std::to_wstring(++noteCounter), curCluster);
                out.nodes[nIdx].shape = NodeShape::NoteBox;
                out.nodes[nIdx].labelText = noteTxt;
                GraphEdge e;
                e.src = tIdx;
                e.dst = nIdx;
                e.lineStyle = EdgeLineStyle::Dashed;
                e.endArrow = ArrowHead::None;
                out.edges.push_back(std::move(e));
            }
            continue;
        }

        // state "Label" as id / state id { / state id <<choice|fork|join>>
        if (startsWithNoCase(t, L"state ")) {
            std::wstring rest = trimWs(t.substr(6));
            if (!rest.empty() && rest.back() == L'{') {
                std::wstring head = trimWs(rest.substr(0, rest.size() - 1));
                std::wstring cid = head, clabel = head;
                size_t asPos = toLowerAscii(head).find(L" as ");
                if (asPos != std::wstring::npos) {
                    clabel = stripQuotes(head.substr(0, asPos));
                    cid = trimWs(head.substr(asPos + 4));
                }
                int cIdx = out.ensureNode(cid, curCluster);
                out.nodes[cIdx].isCluster = true;
                out.nodes[cIdx].labelText = clabel;
                if (static_cast<int>(clusterStack.size()) < opt.maxSubgraphDepth) {
                    clusterStack.push_back(cIdx);
                }
                continue;
            }
            size_t lt = rest.find(L"<<");
            size_t gt = rest.find(L">>");
            if (lt != std::wstring::npos && gt != std::wstring::npos && gt > lt) {
                std::wstring id = trimWs(rest.substr(0, lt));
                std::wstring stereo = toLowerAscii(trimWs(rest.substr(lt + 2, gt - lt - 2)));
                int idx = ensureState(id, false, curCluster);
                if (stereo == L"choice") {
                    out.nodes[idx].shape = NodeShape::Diamond;
                    out.nodes[idx].labelText.clear();
                } else if (stereo == L"fork" || stereo == L"join") {
                    out.nodes[idx].shape = NodeShape::ForkJoin;
                    out.nodes[idx].labelText.clear();
                }
                continue;
            }
            size_t asPos = toLowerAscii(rest).find(L" as ");
            if (asPos != std::wstring::npos) {
                std::wstring label = stripQuotes(rest.substr(0, asPos));
                std::wstring id = trimWs(rest.substr(asPos + 4));
                int idx = ensureState(id, false, curCluster);
                out.nodes[idx].labelText = label;
                continue;
            }
        }

        // 状态转移：A --> B : label
        size_t arrowPos = t.find(L"-->");
        if (arrowPos != std::wstring::npos) {
            std::wstring lhs = trimWs(t.substr(0, arrowPos));
            std::wstring rhsAll = trimWs(t.substr(arrowPos + 3));
            std::wstring rhs = rhsAll, elabel;
            size_t col = rhsAll.find(L':');
            if (col != std::wstring::npos) {
                rhs = trimWs(rhsAll.substr(0, col));
                elabel = trimWs(rhsAll.substr(col + 1));
            }
            if (!lhs.empty() && !rhs.empty() && out.nodes.size() < opt.maxNodes && out.edges.size() < opt.maxEdges) {
                int u = ensureState(lhs, false, curCluster);
                int v = ensureState(rhs, true, curCluster);
                GraphEdge e;
                e.src = u;
                e.dst = v;
                e.labelText = elabel;
                e.endArrow = ArrowHead::Normal;
                out.edges.push_back(std::move(e));
            }
            continue;
        }

        // 状态描述：StateId : description
        size_t col = t.find(L':');
        if (col != std::wstring::npos) {
            std::wstring id = trimWs(t.substr(0, col));
            std::wstring desc = trimWs(t.substr(col + 1));
            if (!id.empty() && id.find(L' ') == std::wstring::npos) {
                int idx = ensureState(id, false, curCluster);
                if (out.nodes[idx].labelText == id) {
                    out.nodes[idx].labelText = L"**" + id + L"**\n" + desc;
                } else {
                    out.nodes[idx].labelText += L"\n" + desc;
                }
            }
            continue;
        }
        (void)origLine;
    }

    if (out.nodes.empty()) {
        return { false, 1, 1, L"状态图未定义任何状态或转移" };
    }
    return {};
}

// ======================== 2. Class Diagram (classDiagram) ========================
namespace {

struct UmlRelSpec {
    const wchar_t* token;
    EdgeLineStyle style;
    ArrowHead startArrow;
    ArrowHead endArrow;
};

constexpr UmlRelSpec kUmlRels[] = {
    { L"<|--", EdgeLineStyle::Solid,  ArrowHead::UmlInherit,       ArrowHead::None },
    { L"--|>", EdgeLineStyle::Solid,  ArrowHead::None,             ArrowHead::UmlInherit },
    { L"<|..", EdgeLineStyle::Dashed, ArrowHead::UmlInherit,       ArrowHead::None },
    { L"..|>", EdgeLineStyle::Dashed, ArrowHead::None,             ArrowHead::UmlInherit },
    { L"*--",  EdgeLineStyle::Solid,  ArrowHead::UmlDiamondFilled, ArrowHead::None },
    { L"--*",  EdgeLineStyle::Solid,  ArrowHead::None,             ArrowHead::UmlDiamondFilled },
    { L"o--",  EdgeLineStyle::Solid,  ArrowHead::UmlDiamondOpen,   ArrowHead::None },
    { L"--o",  EdgeLineStyle::Solid,  ArrowHead::None,             ArrowHead::UmlDiamondOpen },
    { L"<-->", EdgeLineStyle::Solid,  ArrowHead::Open,             ArrowHead::Open },
    { L"<..>", EdgeLineStyle::Dashed, ArrowHead::Open,             ArrowHead::Open },
    { L"-->",  EdgeLineStyle::Solid,  ArrowHead::None,             ArrowHead::Open },
    { L"<--",  EdgeLineStyle::Solid,  ArrowHead::Open,             ArrowHead::None },
    { L"..>",  EdgeLineStyle::Dashed, ArrowHead::None,             ArrowHead::Open },
    { L"<..",  EdgeLineStyle::Dashed, ArrowHead::Open,             ArrowHead::None },
    { L"--",   EdgeLineStyle::Solid,  ArrowHead::None,             ArrowHead::None },
    { L"..",   EdgeLineStyle::Dashed, ArrowHead::None,             ArrowHead::None },
};

void addClassMember(GraphNode& n, const std::wstring& raw) {
    std::wstring m = trimWs(raw);
    if (m.empty()) return;
    if (m.size() >= 4 && m.substr(0, 2) == L"<<" && m.substr(m.size() - 2) == L">>") {
        n.stereotype = m;
        return;
    }
    if (m.find(L'(') != std::wstring::npos && m.find(L')') != std::wstring::npos) {
        n.classMethods.push_back(m);
    } else {
        n.classAttrs.push_back(m);
    }
}

}  // namespace

ParseResult parseClassDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out) {
    const auto lines = splitCleanLines(pre);
    int curClassIdx = -1;
    int curNsCluster = -1;
    bool headerDone = false;

    auto ensureClass = [&](const std::wstring& id) -> int {
        int idx = out.ensureNode(id, curNsCluster);
        out.nodes[idx].shape = NodeShape::ClassBox;
        return idx;
    };

    for (const auto& [origLine, rawLine] : lines) {
        std::wstring t = trimWs(rawLine);
        if (t.empty()) continue;
        if (!headerDone) { headerDone = true; continue; }

        if (t == L"}") {
            if (curClassIdx >= 0) curClassIdx = -1;
            else if (curNsCluster >= 0) curNsCluster = -1;
            continue;
        }

        if (curClassIdx >= 0) {
            addClassMember(out.nodes[curClassIdx], t);
            continue;
        }

        if (startsWithNoCase(t, L"direction ")) {
            FlowDir d;
            if (parseDirSimple(t.substr(10), &d)) out.direction = d;
            continue;
        }

        if (startsWithNoCase(t, L"namespace ")) {
            std::wstring rest = trimWs(t.substr(10));
            if (!rest.empty() && rest.back() == L'{') rest = trimWs(rest.substr(0, rest.size() - 1));
            int cIdx = out.ensureNode(L"__ns_" + rest, -1);
            out.nodes[cIdx].isCluster = true;
            out.nodes[cIdx].labelText = rest;
            curNsCluster = cIdx;
            continue;
        }

        // <<interface>> ClassName
        if (t.rfind(L"<<", 0) == 0) {
            size_t gt = t.find(L">>");
            if (gt != std::wstring::npos) {
                std::wstring st = t.substr(0, gt + 2);
                std::wstring cn = trimWs(t.substr(gt + 2));
                if (!cn.empty()) {
                    int idx = ensureClass(cn);
                    out.nodes[idx].stereotype = st;
                }
            }
            continue;
        }

        // class Foo { 或 class Foo
        if (startsWithNoCase(t, L"class ")) {
            std::wstring rest = trimWs(t.substr(6));
            bool opensBlock = false;
            if (!rest.empty() && rest.back() == L'{') {
                opensBlock = true;
                rest = trimWs(rest.substr(0, rest.size() - 1));
            }
            // 可选显示名 class Foo["显示名"]
            std::wstring cid = rest, clabel = rest;
            size_t lb = rest.find(L'['), rb = rest.rfind(L']');
            if (lb != std::wstring::npos && rb != std::wstring::npos && rb > lb) {
                cid = trimWs(rest.substr(0, lb));
                clabel = stripQuotes(rest.substr(lb + 1, rb - lb - 1));
            }
            if (!cid.empty() && out.nodes.size() < opt.maxNodes) {
                int idx = ensureClass(cid);
                out.nodes[idx].labelText = clabel;
                if (opensBlock) curClassIdx = idx;
            }
            continue;
        }

        // 关系边：ClassA "1" *-- "0..*" ClassB : label
        bool matchedRel = false;
        for (const auto& spec : kUmlRels) {
            const std::wstring_view tok(spec.token);
            size_t rp = t.find(tok);
            if (rp == std::wstring::npos) continue;
            // 避免把单行成员里的冒号或普通单词误认为 --
            std::wstring lhsPart = trimWs(t.substr(0, rp));
            std::wstring rhsAll = trimWs(t.substr(rp + tok.size()));
            if (lhsPart.empty() || rhsAll.empty()) continue;

            std::wstring elabel;
            size_t col = rhsAll.find(L':');
            std::wstring rhsPart = rhsAll;
            if (col != std::wstring::npos) {
                rhsPart = trimWs(rhsAll.substr(0, col));
                elabel = trimWs(rhsAll.substr(col + 1));
            }

            // 拆分可选引号基数：ClassA "1" / "0..*" ClassB
            std::wstring lhsId = lhsPart, startMult;
            size_t q1 = lhsPart.find(L'"');
            if (q1 != std::wstring::npos) {
                lhsId = trimWs(lhsPart.substr(0, q1));
                startMult = stripQuotes(lhsPart.substr(q1));
            }
            std::wstring rhsId = rhsPart, endMult;
            if (!rhsPart.empty() && rhsPart.front() == L'"') {
                size_t q2 = rhsPart.find(L'"', 1);
                if (q2 != std::wstring::npos) {
                    endMult = rhsPart.substr(1, q2 - 1);
                    rhsId = trimWs(rhsPart.substr(q2 + 1));
                }
            }

            if (!lhsId.empty() && !rhsId.empty() && out.nodes.size() < opt.maxNodes && out.edges.size() < opt.maxEdges) {
                int u = ensureClass(lhsId);
                int v = ensureClass(rhsId);
                GraphEdge e;
                e.src = u;
                e.dst = v;
                e.lineStyle = spec.style;
                e.startArrow = spec.startArrow;
                e.endArrow = spec.endArrow;
                e.labelText = elabel;
                e.startLabel = startMult;
                e.endLabel = endMult;
                out.edges.push_back(std::move(e));
                matchedRel = true;
                break;
            }
        }
        if (matchedRel) continue;

        // 单行成员：ClassA : +int id
        size_t col = t.find(L':');
        if (col != std::wstring::npos) {
            std::wstring cn = trimWs(t.substr(0, col));
            std::wstring member = trimWs(t.substr(col + 1));
            if (!cn.empty() && cn.find(L' ') == std::wstring::npos) {
                int idx = ensureClass(cn);
                addClassMember(out.nodes[idx], member);
            }
        }
        (void)origLine;
    }

    if (out.nodes.empty()) {
        return { false, 1, 1, L"类图未定义任何类或关系" };
    }
    return {};
}

// ======================== 3. ER Diagram (erDiagram) ========================
namespace {

bool parseErLeftEnd(std::wstring_view s, ArrowHead* out) {
    if (s == L"|o" || s == L"o|") { *out = ArrowHead::ErZeroOrOne; return true; }
    if (s == L"||")               { *out = ArrowHead::ErOnlyOne; return true; }
    if (s == L"}o" || s == L"o{") { *out = ArrowHead::ErZeroOrMore; return true; }
    if (s == L"}|" || s == L"|{") { *out = ArrowHead::ErOneOrMore; return true; }
    return false;
}

}  // namespace

ParseResult parseErDiagram(const PreprocessedCode& pre, const CompileOptions& opt, GraphIR& out) {
    const auto lines = splitCleanLines(pre);
    int curEntityIdx = -1;
    bool headerDone = false;

    auto ensureEntity = [&](const std::wstring& id) -> int {
        int idx = out.ensureNode(id, -1);
        out.nodes[idx].shape = NodeShape::ErEntityBox;
        return idx;
    };

    for (const auto& [origLine, rawLine] : lines) {
        std::wstring t = trimWs(rawLine);
        if (t.empty()) continue;
        if (!headerDone) { headerDone = true; continue; }

        if (t == L"}") {
            curEntityIdx = -1;
            continue;
        }

        if (curEntityIdx >= 0) {
            // 字段行：type name [PK/FK/UK] ["comment"]
            std::wstring rest = t;
            std::wstring comment;
            size_t q = rest.find(L'"');
            if (q != std::wstring::npos) {
                comment = stripQuotes(rest.substr(q));
                rest = trimWs(rest.substr(0, q));
            }
            std::vector<std::wstring> parts;
            size_t p = 0;
            while (p < rest.size()) {
                while (p < rest.size() && (rest[p] == L' ' || rest[p] == L'\t')) ++p;
                size_t s = p;
                while (p < rest.size() && rest[p] != L' ' && rest[p] != L'\t') ++p;
                if (p > s) parts.push_back(rest.substr(s, p - s));
            }
            if (parts.size() >= 2) {
                ErAttributeRow row;
                row.type = parts[0];
                row.name = parts[1];
                if (parts.size() >= 3) row.keyTag = parts[2];
                row.comment = comment;
                out.nodes[curEntityIdx].erRows.push_back(std::move(row));
            }
            continue;
        }

        if (startsWithNoCase(t, L"direction ")) {
            FlowDir d;
            if (parseDirSimple(t.substr(10), &d)) out.direction = d;
            continue;
        }

        // 实体块：CUSTOMER {
        if (!t.empty() && t.back() == L'{') {
            std::wstring entName = stripQuotes(trimWs(t.substr(0, t.size() - 1)));
            if (!entName.empty() && out.nodes.size() < opt.maxNodes) {
                curEntityIdx = ensureEntity(entName);
            }
            continue;
        }

        // 关系行：ENTITY_A ||--o{ ENTITY_B : "places"
        size_t linePos = t.find(L"--");
        EdgeLineStyle lstyle = EdgeLineStyle::Solid;
        if (linePos == std::wstring::npos) {
            linePos = t.find(L"..");
            lstyle = EdgeLineStyle::Dashed;
        }
        if (linePos != std::wstring::npos && linePos >= 2 && linePos + 4 <= t.size()) {
            ArrowHead leftHead = ArrowHead::ErOnlyOne;
            ArrowHead rightHead = ArrowHead::ErOnlyOne;
            std::wstring_view ltok = std::wstring_view(t).substr(linePos - 2, 2);
            std::wstring_view rtok = std::wstring_view(t).substr(linePos + 2, 2);
            if (parseErLeftEnd(ltok, &leftHead) && parseErLeftEnd(rtok, &rightHead)) {
                std::wstring entA = stripQuotes(trimWs(t.substr(0, linePos - 2)));
                std::wstring rhsAll = trimWs(t.substr(linePos + 4));
                std::wstring entB = rhsAll, elabel;
                size_t col = rhsAll.find(L':');
                if (col != std::wstring::npos) {
                    entB = stripQuotes(trimWs(rhsAll.substr(0, col)));
                    elabel = stripQuotes(trimWs(rhsAll.substr(col + 1)));
                }
                if (!entA.empty() && !entB.empty() && out.nodes.size() < opt.maxNodes && out.edges.size() < opt.maxEdges) {
                    int u = ensureEntity(entA);
                    int v = ensureEntity(entB);
                    GraphEdge e;
                    e.src = u;
                    e.dst = v;
                    e.lineStyle = lstyle;
                    e.startArrow = leftHead;
                    e.endArrow = rightHead;
                    e.labelText = elabel;
                    out.edges.push_back(std::move(e));
                }
            }
        }
        (void)origLine;
    }

    if (out.nodes.empty()) {
        return { false, 1, 1, L"ER 图未定义任何实体或关系" };
    }
    return {};
}

}  // namespace el::mermaid::detail
