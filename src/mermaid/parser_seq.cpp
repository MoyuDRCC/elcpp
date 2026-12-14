// Sequence Diagram (sequenceDiagram) 解析器：
// 支持 participant/actor + as、autonumber、8 种消息箭头、+/- 激活条、Note left/right/over、
// loop/alt/else/opt/par/and/critical/break/rect 嵌套块。
#include "mermaid_ir.h"

#include <algorithm>

namespace el::mermaid::detail {

int SequenceIR::ensureParticipant(const std::wstring& id, const std::wstring& alias, bool isActor) {
    auto it = idToIndex.find(id);
    if (it != idToIndex.end()) {
        auto& p = participants[static_cast<size_t>(it->second)];
        if (!alias.empty()) p.labelText = alias;
        if (isActor) p.isActor = true;
        return it->second;
    }
    const int idx = static_cast<int>(participants.size());
    SeqParticipant sp;
    sp.id = id;
    sp.labelText = alias.empty() ? id : alias;
    sp.isActor = isActor;
    participants.push_back(std::move(sp));
    idToIndex[id] = idx;
    return idx;
}

namespace {

struct SeqArrowToken {
    const wchar_t* tok;
    SeqArrowKind kind;
};

// 按长度降序匹配，避免 -->> 被 --> 提前截断
constexpr SeqArrowToken kSeqArrows[] = {
    { L"-->>", SeqArrowKind::DottedArrow },
    { L"->>",  SeqArrowKind::SolidArrow },
    { L"-->",  SeqArrowKind::DottedLine },
    { L"->",   SeqArrowKind::SolidLine },
    { L"--x",  SeqArrowKind::DottedCross },
    { L"-x",   SeqArrowKind::SolidCross },
    { L"--)",  SeqArrowKind::DottedAsync },
    { L"-)",   SeqArrowKind::SolidAsync },
};

}  // namespace

ParseResult parseSequenceDiagram(const PreprocessedCode& pre, const CompileOptions& opt, SequenceIR& out) {
    size_t pos = 0, lineIdx = 0;
    bool headerDone = false;
    int msgSeq = 0;
    std::vector<int> activeBlockDepth;  // 0 = normal block, 1 = rect

    while (pos <= pre.cleaned.size()) {
        size_t nl = pre.cleaned.find(L'\n', pos);
        std::wstring rawLine = (nl == std::wstring::npos) ? pre.cleaned.substr(pos) : pre.cleaned.substr(pos, nl - pos);
        const int origLine = lineIdx < pre.lineMap.size() ? pre.lineMap[lineIdx] : static_cast<int>(lineIdx + 1);
        ++lineIdx;

        std::wstring t = trimWs(rawLine);
        if (!t.empty()) {
            if (!headerDone) {
                headerDone = true;
            } else if (toLowerAscii(t) == L"autonumber") {
                out.autonumber = true;
            } else if (startsWithNoCase(t, L"participant ") || startsWithNoCase(t, L"actor ")) {
                const bool isActor = startsWithNoCase(t, L"actor ");
                std::wstring rest = trimWs(t.substr(isActor ? 6 : 12));
                std::wstring id = rest, alias;
                size_t asPos = toLowerAscii(rest).find(L" as ");
                if (asPos != std::wstring::npos) {
                    id = trimWs(rest.substr(0, asPos));
                    alias = trimWs(rest.substr(asPos + 4));
                }
                if (!id.empty() && out.participants.size() < opt.maxNodes) {
                    out.ensureParticipant(id, alias, isActor);
                }
            } else if (startsWithNoCase(t, L"activate ") || startsWithNoCase(t, L"deactivate ")) {
                const bool act = startsWithNoCase(t, L"activate ");
                std::wstring id = trimWs(t.substr(act ? 9 : 11));
                if (!id.empty()) {
                    int pIdx = out.ensureParticipant(id);
                    // 挂到最近一条事件或单独记录在 activations 构造阶段
                    SeqEvent ev;
                    ev.kind = SeqEventKind::Message;
                    ev.fromIdx = pIdx;
                    ev.toIdx = pIdx;
                    ev.activateDelta = act ? 2 : -2;  // 2/-2 表示显式无消息激活/去激活指令
                    out.events.push_back(std::move(ev));
                }
            } else if (startsWithNoCase(t, L"note ")) {
                size_t col = t.find(L':');
                if (col != std::wstring::npos) {
                    std::wstring head = trimWs(t.substr(5, col - 5));
                    std::wstring body = trimWs(t.substr(col + 1));
                    SeqEvent ev;
                    ev.kind = SeqEventKind::Note;
                    ev.text = body;
                    if (startsWithNoCase(head, L"left of ")) {
                        ev.notePos = SeqNotePos::LeftOf;
                        int p = out.ensureParticipant(trimWs(head.substr(8)));
                        ev.fromIdx = ev.toIdx = p;
                    } else if (startsWithNoCase(head, L"right of ")) {
                        ev.notePos = SeqNotePos::RightOf;
                        int p = out.ensureParticipant(trimWs(head.substr(9)));
                        ev.fromIdx = ev.toIdx = p;
                    } else if (startsWithNoCase(head, L"over ")) {
                        ev.notePos = SeqNotePos::Over;
                        std::wstring targets = trimWs(head.substr(5));
                        size_t cm = targets.find(L',');
                        if (cm != std::wstring::npos) {
                            ev.fromIdx = out.ensureParticipant(trimWs(targets.substr(0, cm)));
                            ev.toIdx = out.ensureParticipant(trimWs(targets.substr(cm + 1)));
                        } else {
                            int p = out.ensureParticipant(targets);
                            ev.fromIdx = ev.toIdx = p;
                        }
                    }
                    if (ev.fromIdx >= 0) out.events.push_back(std::move(ev));
                }
            } else if (startsWithNoCase(t, L"rect ")) {
                SeqEvent ev;
                ev.kind = SeqEventKind::RectStart;
                Color c;
                if (parseCssColor(trimWs(t.substr(5)), &c)) ev.rectColor = c;
                out.events.push_back(std::move(ev));
                activeBlockDepth.push_back(1);
            } else if (startsWithNoCase(t, L"loop") || startsWithNoCase(t, L"alt") ||
                       startsWithNoCase(t, L"opt") || startsWithNoCase(t, L"par") ||
                       startsWithNoCase(t, L"critical") || startsWithNoCase(t, L"break")) {
                size_t sp = t.find_first_of(L" \t");
                SeqEvent ev;
                ev.kind = SeqEventKind::BlockStart;
                ev.keyword = toLowerAscii(sp == std::wstring::npos ? t : t.substr(0, sp));
                ev.text = sp == std::wstring::npos ? L"" : trimWs(t.substr(sp + 1));
                out.events.push_back(std::move(ev));
                activeBlockDepth.push_back(0);
            } else if (startsWithNoCase(t, L"else") || startsWithNoCase(t, L"and")) {
                size_t sp = t.find_first_of(L" \t");
                SeqEvent ev;
                ev.kind = SeqEventKind::BlockSection;
                ev.keyword = toLowerAscii(sp == std::wstring::npos ? t : t.substr(0, sp));
                ev.text = sp == std::wstring::npos ? L"" : trimWs(t.substr(sp + 1));
                out.events.push_back(std::move(ev));
            } else if (toLowerAscii(t) == L"end") {
                if (!activeBlockDepth.empty()) {
                    SeqEvent ev;
                    ev.kind = (activeBlockDepth.back() == 1) ? SeqEventKind::RectEnd : SeqEventKind::BlockEnd;
                    activeBlockDepth.pop_back();
                    out.events.push_back(std::move(ev));
                }
            } else {
                // 解析消息：A ->>+ B : message
                bool matched = false;
                for (const auto& ar : kSeqArrows) {
                    const std::wstring_view tok(ar.tok);
                    size_t ap = t.find(tok);
                    if (ap == std::wstring::npos) continue;
                    std::wstring lhs = trimWs(t.substr(0, ap));
                    std::wstring rhsAll = t.substr(ap + tok.size());
                    int actDelta = 0;
                    if (!rhsAll.empty() && rhsAll[0] == L'+') {
                        actDelta = 1;
                        rhsAll = rhsAll.substr(1);
                    } else if (!rhsAll.empty() && rhsAll[0] == L'-') {
                        actDelta = -1;
                        rhsAll = rhsAll.substr(1);
                    }
                    rhsAll = trimWs(rhsAll);
                    std::wstring rhs = rhsAll, msgText;
                    size_t col = rhsAll.find(L':');
                    if (col != std::wstring::npos) {
                        rhs = trimWs(rhsAll.substr(0, col));
                        msgText = trimWs(rhsAll.substr(col + 1));
                    }
                    if (!lhs.empty() && !rhs.empty() && out.events.size() < opt.maxEdges) {
                        SeqEvent ev;
                        ev.kind = SeqEventKind::Message;
                        ev.fromIdx = out.ensureParticipant(lhs);
                        ev.toIdx = out.ensureParticipant(rhs);
                        ev.arrow = ar.kind;
                        ev.text = msgText;
                        ev.activateDelta = actDelta;
                        if (out.autonumber) ev.msgNumber = ++msgSeq;
                        out.events.push_back(std::move(ev));
                        matched = true;
                    }
                    break;
                }
                (void)matched;
                (void)origLine;
            }
        }

        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }

    if (out.participants.empty()) {
        return { false, 1, 1, L"时序图未定义任何参与者或消息" };
    }
    return {};
}

}  // namespace el::mermaid::detail
