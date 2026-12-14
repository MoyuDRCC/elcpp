// 全套桌面与 CodeMirror 6 标准编辑命令实现（支持多光标、智能缩进、注释切换、行移动、Ctrl+D 等）。
#include "el/editor/document.h"
#include "editor_internal.h"

#include <algorithm>
#include <set>

namespace el::editor {

namespace {

int visualColOfPos(const LineInfo& li, size_t bytePos, int tabSize) {
    const size_t rel = std::min(bytePos - li.from, li.text.size());
    int col = 0;
    size_t i = 0;
    while (i < rel) {
        size_t len = 0;
        const uint32_t cp = detail::decodeUtf8(li.text, i, &len);
        if (len == 0) len = 1;
        if (cp == '\t') col += tabSize - (col % tabSize);
        else ++col;
        i += len;
    }
    return col;
}

size_t bytePosForVisualCol(const LineInfo& li, int targetCol, int tabSize) {
    int col = 0;
    size_t i = 0;
    while (i < li.text.size()) {
        size_t len = 0;
        const uint32_t cp = detail::decodeUtf8(li.text, i, &len);
        if (len == 0) len = 1;
        const int step = (cp == '\t') ? (tabSize - (col % tabSize)) : 1;
        if (col + step > targetCol) break;
        col += step;
        i += len;
    }
    return li.from + i;
}

size_t firstNonBlankInLine(const LineInfo& li) {
    size_t i = 0;
    while (i < li.text.size() && (li.text[i] == ' ' || li.text[i] == '\t')) ++i;
    return li.from + i;
}

}  // namespace

bool EditorModel::executeCommand(EditorCommand cmd, int pageLines) {
    const Text& d = state_.doc;
    const EditorSelection& sel = state_.selection;
    const int tabSz = std::clamp(config_.tabSize, 1, 16);

    switch (cmd) {
        case EditorCommand::Undo: return undo();
        case EditorCommand::Redo: return redo();

        case EditorCommand::SelectAll: {
            TransactionSpec tr;
            tr.selection = EditorSelection::single(0, d.length());
            tr.addToHistory = false;
            tr.scrollIntoView = false;
            dispatch(tr);
            return true;
        }

        // ---- 移动与扩展选区（多光标逐个执行） ----
        case EditorCommand::MoveLeft:
        case EditorCommand::SelectLeft:
        case EditorCommand::MoveRight:
        case EditorCommand::SelectRight:
        case EditorCommand::MoveWordLeft:
        case EditorCommand::SelectWordLeft:
        case EditorCommand::MoveWordRight:
        case EditorCommand::SelectWordRight:
        case EditorCommand::MoveLineStart:
        case EditorCommand::SelectLineStart:
        case EditorCommand::MoveLineEnd:
        case EditorCommand::SelectLineEnd:
        case EditorCommand::MoveDocStart:
        case EditorCommand::SelectDocStart:
        case EditorCommand::MoveDocEnd:
        case EditorCommand::SelectDocEnd: {
            const bool extend =
                (cmd == EditorCommand::SelectLeft || cmd == EditorCommand::SelectRight ||
                 cmd == EditorCommand::SelectWordLeft || cmd == EditorCommand::SelectWordRight ||
                 cmd == EditorCommand::SelectLineStart || cmd == EditorCommand::SelectLineEnd ||
                 cmd == EditorCommand::SelectDocStart || cmd == EditorCommand::SelectDocEnd);

            std::vector<SelectionRange> nextRanges;
            nextRanges.reserve(sel.size());
            for (const auto& r : sel.ranges()) {
                size_t newHead = r.head;
                switch (cmd) {
                    case EditorCommand::MoveLeft:
                        newHead = r.empty() ? d.prevChar(r.head) : r.from();
                        break;
                    case EditorCommand::SelectLeft:
                        newHead = d.prevChar(r.head);
                        break;
                    case EditorCommand::MoveRight:
                        newHead = r.empty() ? d.nextChar(r.head) : r.to();
                        break;
                    case EditorCommand::SelectRight:
                        newHead = d.nextChar(r.head);
                        break;
                    case EditorCommand::MoveWordLeft:
                    case EditorCommand::SelectWordLeft:
                        newHead = findWordStart(d, r.head);
                        break;
                    case EditorCommand::MoveWordRight:
                    case EditorCommand::SelectWordRight:
                        newHead = findWordEnd(d, r.head);
                        break;
                    case EditorCommand::MoveLineStart:
                    case EditorCommand::SelectLineStart: {
                        // 智能 Home：在行首缩进处与绝对列 0 之间切换
                        const LineInfo li = d.lineAt(r.head);
                        const size_t firstNonBlank = firstNonBlankInLine(li);
                        newHead = (r.head == firstNonBlank) ? li.from : firstNonBlank;
                        break;
                    }
                    case EditorCommand::MoveLineEnd:
                    case EditorCommand::SelectLineEnd:
                        newHead = d.lineAt(r.head).to;
                        break;
                    case EditorCommand::MoveDocStart:
                    case EditorCommand::SelectDocStart:
                        newHead = 0;
                        break;
                    case EditorCommand::MoveDocEnd:
                    case EditorCommand::SelectDocEnd:
                        newHead = d.length();
                        break;
                    default: break;
                }
                nextRanges.push_back(extend ? r.extend(newHead) : SelectionRange::cursor(newHead));
            }
            TransactionSpec tr;
            tr.selection = EditorSelection::create(std::move(nextRanges), sel.mainIndex());
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        // ---- 上下与翻页（保持 goalColumn 列记忆） ----
        case EditorCommand::MoveUp:
        case EditorCommand::SelectUp:
        case EditorCommand::MoveDown:
        case EditorCommand::SelectDown:
        case EditorCommand::PageUp:
        case EditorCommand::SelectPageUp:
        case EditorCommand::PageDown:
        case EditorCommand::SelectPageDown: {
            const bool extend =
                (cmd == EditorCommand::SelectUp || cmd == EditorCommand::SelectDown ||
                 cmd == EditorCommand::SelectPageUp || cmd == EditorCommand::SelectPageDown);
            const bool up =
                (cmd == EditorCommand::MoveUp || cmd == EditorCommand::SelectUp ||
                 cmd == EditorCommand::PageUp || cmd == EditorCommand::SelectPageUp);
            const int step =
                (cmd == EditorCommand::PageUp || cmd == EditorCommand::SelectPageUp ||
                 cmd == EditorCommand::PageDown || cmd == EditorCommand::SelectPageDown)
                    ? std::max(1, pageLines)
                    : 1;

            std::vector<SelectionRange> nextRanges;
            nextRanges.reserve(sel.size());
            const size_t totalLines = d.lines();

            // 辅助：查询某 1-based 行是否被折叠隐藏，若被隐藏返回 (foldStartLine, foldEndLine)
            auto findEnclosingFold = [&](size_t ln, size_t& outStart, size_t& outEnd) -> bool {
                if (state_.foldedRanges.isEmpty()) return false;
                const LineInfo probe = d.line(ln);
                bool hidden = false;
                state_.foldedRanges.between(probe.from, probe.to, [&](size_t f, size_t t, const Decoration& dec) {
                    if (dec.kind != DecorationKind::Replace || t <= f) return true;
                    const size_t sLn = d.lineAt(f).number;
                    const size_t eLn = d.lineAt(t).number;
                    if (ln > sLn && ln <= eLn) {
                        outStart = sLn;
                        outEnd = eLn;
                        hidden = true;
                        return false;
                    }
                    return true;
                });
                return hidden;
            };

            for (const auto& r : sel.ranges()) {
                const size_t basePos = (!extend && !r.empty()) ? (up ? r.from() : r.to()) : r.head;
                const LineInfo li = d.lineAt(basePos);
                const int goal = (r.goalColumn >= 0) ? r.goalColumn : visualColOfPos(li, basePos, tabSz);
                size_t newHead = basePos;
                if (up) {
                    if (li.number == 1) {
                        newHead = 0;
                    } else {
                        size_t targetLine = (li.number > static_cast<size_t>(step))
                                                ? (li.number - static_cast<size_t>(step))
                                                : 1;
                        size_t fs = 0, fe = 0;
                        while (findEnclosingFold(targetLine, fs, fe) && fs < targetLine) {
                            targetLine = fs;
                        }
                        newHead = bytePosForVisualCol(d.line(targetLine), goal, tabSz);
                    }
                } else {
                    if (li.number >= totalLines) {
                        newHead = d.length();
                    } else {
                        size_t targetLine = std::min(totalLines, li.number + static_cast<size_t>(step));
                        size_t fs = 0, fe = 0;
                        while (findEnclosingFold(targetLine, fs, fe)) {
                            if (fe < totalLines) {
                                targetLine = fe + 1;
                            } else {
                                targetLine = fs;
                                break;
                            }
                        }
                        newHead = bytePosForVisualCol(d.line(targetLine), goal, tabSz);
                    }
                }
                nextRanges.push_back(extend ? r.extend(newHead, goal) : SelectionRange::cursor(newHead, 0, goal));
            }
            TransactionSpec tr;
            tr.selection = EditorSelection::create(std::move(nextRanges), sel.mainIndex());
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        // ---- 匹配括号跳转 ----
        case EditorCommand::JumpToMatchingBracket: {
            const BracketMatch bm = activeBracketMatch();
            if (!bm.found || !bm.matched) return false;
            const size_t head = sel.main().head;
            const size_t target = (head == bm.openFrom || head == bm.openTo) ? bm.closeFrom : bm.openFrom;
            TransactionSpec tr;
            tr.selection = EditorSelection::cursor(target);
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        // ---- Ctrl+D：选中当前词 / 增量查找下一个相同匹配（超万处匹配也不丢失，单整词自动启用整词边界） ----
        case EditorCommand::SelectNextOccurrence: {
            const SelectionRange& main = sel.main();
            if (main.empty()) {
                const SelectionRange word = wordRangeAt(d, main.head);
                if (word.empty()) return false;
                TransactionSpec tr;
                tr.selection = sel.replaceRange(word, sel.mainIndex());
                tr.addToHistory = false;
                dispatch(tr);
                return true;
            }
            const std::string needle = d.sliceString(main.from(), main.to());
            if (needle.empty()) return false;

            const SelectionRange mainWord = wordRangeAt(d, main.from());
            const bool isSingleWord = (!mainWord.empty() && mainWord.from() == main.from() && mainWord.to() == main.to());

            SearchOptions opt;
            opt.query = needle;
            opt.caseSensitive = true;
            opt.wholeWord = isSingleWord;

            auto alreadySelected = [&](size_t f, size_t t) -> bool {
                auto it = std::lower_bound(sel.ranges().begin(), sel.ranges().end(), f,
                                           [](const SelectionRange& r, size_t target) { return r.from() < target; });
                return it != sel.ranges().end() && it->from() == f && it->to() == t;
            };

            const size_t searchStart = sel.ranges().back().to();
            std::optional<SearchMatch> found;

            auto scanRange = [&](size_t fromB, size_t toB) {
                size_t cursor = fromB;
                while (cursor < toB && !found) {
                    const size_t chunkEnd = std::min(toB, cursor + 65536u + needle.size());
                    const auto batch = searchMatchesInRange(d, opt, cursor, chunkEnd, 512);
                    for (const auto& m : batch) {
                        if (m.from >= fromB && m.to <= toB && !alreadySelected(m.from, m.to)) {
                            found = m;
                            return;
                        }
                    }
                    if (batch.size() >= 512 && !batch.empty()) {
                        cursor = std::max(cursor + 1, batch.back().from + 1);
                        continue;
                    }
                    if (chunkEnd >= toB) break;
                    cursor = chunkEnd - needle.size() + 1;
                }
            };

            scanRange(searchStart, d.length());
            if (!found && searchStart > 0) {
                scanRange(0, std::min(d.length(), searchStart + needle.size() - 1));
            }
            if (!found) return false;
            TransactionSpec tr;
            tr.selection = sel.addRange(SelectionRange::range(found->from, found->to), true);
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        case EditorCommand::SelectPreviousOccurrence: {
            if (sel.size() <= 1) return false;
            std::vector<SelectionRange> nextRanges = sel.ranges();
            const size_t removeIdx = std::min(sel.mainIndex(), nextRanges.size() - 1);
            nextRanges.erase(nextRanges.begin() + static_cast<ptrdiff_t>(removeIdx));
            const size_t nextMain = nextRanges.empty() ? 0 : std::min(removeIdx > 0 ? removeIdx - 1 : 0, nextRanges.size() - 1);
            TransactionSpec tr;
            tr.selection = EditorSelection::create(std::move(nextRanges), nextMain);
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        case EditorCommand::SelectAllOccurrences: {
            SelectionRange pivot = sel.main();
            if (pivot.empty()) {
                pivot = wordRangeAt(d, pivot.head);
                if (pivot.empty()) return false;
            }
            const std::string needle = d.sliceString(pivot.from(), pivot.to());
            if (needle.empty()) return false;
            const SelectionRange mainWord = wordRangeAt(d, pivot.from());
            const bool isSingleWord = (!mainWord.empty() && mainWord.from() == pivot.from() && mainWord.to() == pivot.to());
            SearchOptions opt;
            opt.query = needle;
            opt.caseSensitive = true;
            opt.wholeWord = isSingleWord;
            const SearchResult sr = searchDocument(d, opt, 500);
            if (sr.matches.empty()) return false;
            std::vector<SelectionRange> nextRanges;
            nextRanges.reserve(sr.matches.size());
            size_t mainIdx = 0;
            for (size_t i = 0; i < sr.matches.size(); ++i) {
                nextRanges.push_back(SelectionRange::range(sr.matches[i].from, sr.matches[i].to));
                if (sr.matches[i].from == pivot.from() && sr.matches[i].to == pivot.to()) {
                    mainIdx = i;
                }
            }
            TransactionSpec tr;
            tr.selection = EditorSelection::create(std::move(nextRanges), mainIdx);
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        case EditorCommand::AddCaretAbove:
        case EditorCommand::AddCaretBelow: {
            const bool up = (cmd == EditorCommand::AddCaretAbove);
            const SelectionRange& edge = up ? sel.ranges().front() : sel.ranges().back();
            const LineInfo li = d.lineAt(edge.head);
            if ((up && li.number <= 1) || (!up && li.number >= d.lines())) return false;
            const int col = (edge.goalColumn >= 0) ? edge.goalColumn : visualColOfPos(li, edge.head, tabSz);
            const LineInfo targetLi = d.line(up ? li.number - 1 : li.number + 1);
            const size_t newHead = bytePosForVisualCol(targetLi, col, tabSz);
            TransactionSpec tr;
            tr.selection = sel.addRange(SelectionRange::cursor(newHead), true);
            tr.addToHistory = false;
            dispatch(tr);
            return true;
        }

        default: break;
    }

    if (config_.readOnly) return false;

    // ---------------- 以下为修改文档的编辑命令 ----------------

    switch (cmd) {
        case EditorCommand::DeleteBackward:
        case EditorCommand::DeleteWordBackward: {
            std::vector<ChangeSpec> specs;
            specs.reserve(sel.size());
            for (const auto& r : sel.ranges()) {
                if (!r.empty()) {
                    specs.push_back(ChangeSpec{ r.from(), r.to(), {} });
                } else if (r.head > 0) {
                    if (cmd == EditorCommand::DeleteWordBackward) {
                        specs.push_back(ChangeSpec{ findWordStart(d, r.head), r.head, {} });
                    } else {
                        const size_t prev = d.prevChar(r.head);
                        size_t delTo = r.head;
                        // 自动配对删除：(|) 按 Backspace 同时删掉右侧配对符（依语言配置判定）
                        if (config_.autoCloseBrackets && r.head < d.length() && r.head - prev == 1) {
                            const uint32_t lc = d.codepointAt(prev);
                            const uint32_t rc = d.codepointAt(r.head);
                            if (lc < 128 && rc < 128) {
                                const char lo = static_cast<char>(lc);
                                const char ro = static_cast<char>(rc);
                                bool matched = false;
                                for (const auto& p : highlighter_.language().autoClosingPairs) {
                                    if (p.first.size() == 1 && p.second.size() == 1 &&
                                        p.first[0] == lo && p.second[0] == ro) {
                                        matched = true;
                                        break;
                                    }
                                }
                                if (matched) delTo = r.head + 1;
                            }
                        }
                        specs.push_back(ChangeSpec{ prev, delTo, {} });
                    }
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.userEvent = "delete.backward";
            dispatch(tr);
            return true;
        }

        case EditorCommand::DeleteForward:
        case EditorCommand::DeleteWordForward: {
            std::vector<ChangeSpec> specs;
            specs.reserve(sel.size());
            for (const auto& r : sel.ranges()) {
                if (!r.empty()) {
                    specs.push_back(ChangeSpec{ r.from(), r.to(), {} });
                } else if (r.head < d.length()) {
                    const size_t next = (cmd == EditorCommand::DeleteWordForward) ? findWordEnd(d, r.head)
                                                                                  : d.nextChar(r.head);
                    specs.push_back(ChangeSpec{ r.head, next, {} });
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.userEvent = "delete.forward";
            dispatch(tr);
            return true;
        }

        case EditorCommand::DeleteLine: {
            auto endLineExclusiveAtCol0 = [&](const SelectionRange& r) -> size_t {
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                return e;
            };
            std::set<size_t> lineNums;
            for (const auto& r : sel.ranges()) {
                const size_t s = d.lineAt(r.from()).number;
                const size_t e = endLineExclusiveAtCol0(r);
                for (size_t ln = s; ln <= e; ++ln) lineNums.insert(ln);
            }
            std::vector<ChangeSpec> specs;
            const size_t totalLines = d.lines();
            for (size_t ln : lineNums) {
                const LineInfo li = d.line(ln);
                size_t f = li.from;
                size_t t = li.to;
                if (ln < totalLines) {
                    t = li.to + 1;  // 连同行末 '\n' 一起删
                } else if (ln > 1) {
                    f = li.from - 1;  // 末行连同前一个 '\n' 一起删
                }
                if (!specs.empty() && f <= specs.back().to) {
                    specs.back().to = std::max(specs.back().to, t);
                } else {
                    specs.push_back(ChangeSpec{ f, t, {} });
                }
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "delete.line";
            dispatch(tr);
            return true;
        }

        case EditorCommand::InsertNewlineAndIndent: {
            auto makeIndentPad = [&](int cols) -> std::string {
                cols = std::max(0, cols);
                if (config_.insertSpaces) return std::string(static_cast<size_t>(cols), ' ');
                std::string pad(static_cast<size_t>(cols / tabSz), '\t');
                pad.append(static_cast<size_t>(cols % tabSz), ' ');
                return pad;
            };
            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels;
            int64_t delta = 0;
            for (const auto& r : sel.ranges()) {
                std::string ins = "\n";
                size_t cursorRelOffset = 1;
                if (config_.autoIndent) {
                    const int indentCols = computeAutoIndent(d, r.from(), tabSz);
                    const std::string pad = makeIndentPad(indentCols);
                    const char32_t lc = (r.empty() && r.from() > 0) ? d.codepointAt(r.from() - 1) : 0;
                    const char32_t rc = (r.empty() && r.to() < d.length()) ? d.codepointAt(r.to()) : 0;
                    auto isBracketClosingPair = [&]() -> bool {
                        if (!config_.autoCloseBrackets || lc == 0 || rc == 0 || lc > 127 || rc > 127) return false;
                        if (lc != '{' && lc != '[' && lc != '(') return false;
                        const auto& pairs = highlighter_.language().autoClosingPairs;
                        for (const auto& pr : pairs) {
                            if (pr.first.size() == 1 && pr.second.size() == 1 &&
                                static_cast<char32_t>(pr.first[0]) == lc &&
                                static_cast<char32_t>(pr.second[0]) == rc) {
                                return true;
                            }
                        }
                        return false;
                    };
                    const bool splitBraces = isBracketClosingPair();
                    if (splitBraces) {
                        const std::string outerPad = makeIndentPad(std::max(0, indentCols - tabSz));
                        ins = "\n" + pad + "\n" + outerPad;
                        cursorRelOffset = 1 + pad.size();
                    } else {
                        ins = "\n" + pad;
                        cursorRelOffset = ins.size();
                    }
                }
                const size_t newCursor =
                    static_cast<size_t>(static_cast<int64_t>(r.from()) + delta) + cursorRelOffset;
                newSels.push_back(SelectionRange::cursor(newCursor));
                delta += static_cast<int64_t>(ins.size()) - static_cast<int64_t>(r.to() - r.from());
                specs.push_back(ChangeSpec{ r.from(), r.to(), std::move(ins) });
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
            tr.isolateHistory = HistoryIsolation::Before;
            tr.userEvent = "input.newline";
            dispatch(tr);
            return true;
        }

        case EditorCommand::IndentMore: {
            const std::string unit =
                config_.insertSpaces ? std::string(static_cast<size_t>(tabSz), ' ') : std::string("\t");
            bool anyMultiLine = false;
            for (const auto& r : sel.ranges()) {
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                if (!r.empty() && s != e) {
                    anyMultiLine = true;
                    break;
                }
            }
            if (!anyMultiLine && sel.ranges().size() == 1 && sel.main().empty()) {
                insertText(unit, false);
                return true;
            }
            std::set<size_t> lineNums;
            for (const auto& r : sel.ranges()) {
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                for (size_t ln = s; ln <= e; ++ln) lineNums.insert(ln);
            }
            std::vector<ChangeSpec> specs;
            for (size_t ln : lineNums) {
                const LineInfo li = d.line(ln);
                specs.push_back(ChangeSpec{ li.from, li.from, unit });
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.indent";
            dispatch(tr);
            return true;
        }

        case EditorCommand::IndentLess: {
            std::set<size_t> lineNums;
            for (const auto& r : sel.ranges()) {
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                for (size_t ln = s; ln <= e; ++ln) lineNums.insert(ln);
            }
            std::vector<ChangeSpec> specs;
            for (size_t ln : lineNums) {
                const LineInfo li = d.line(ln);
                size_t removeCount = 0;
                if (!li.text.empty() && li.text[0] == '\t') {
                    removeCount = 1;
                } else {
                    while (removeCount < li.text.size() && removeCount < static_cast<size_t>(tabSz) &&
                           li.text[removeCount] == ' ') {
                        ++removeCount;
                    }
                }
                if (removeCount > 0) {
                    specs.push_back(ChangeSpec{ li.from, li.from + removeCount, {} });
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "delete.dedent";
            dispatch(tr);
            return true;
        }

        case EditorCommand::ToggleLineComment: {
            const std::string& token = highlighter_.language().lineComment;
            if (token.empty()) return false;
            std::set<size_t> lineNums;
            for (const auto& r : sel.ranges()) {
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                for (size_t ln = s; ln <= e; ++ln) lineNums.insert(ln);
            }
            bool allCommented = true;
            bool anyNonBlank = false;
            size_t minIndentBytes = SIZE_MAX;
            for (size_t ln : lineNums) {
                const LineInfo li = d.line(ln);
                size_t i = 0;
                while (i < li.text.size() && (li.text[i] == ' ' || li.text[i] == '\t')) ++i;
                if (i == li.text.size()) continue;
                anyNonBlank = true;
                minIndentBytes = std::min(minIndentBytes, i);
                if (li.text.substr(i, token.size()) != token) {
                    allCommented = false;
                }
            }
            std::vector<ChangeSpec> specs;
            if (!anyNonBlank) {
                for (size_t ln : lineNums) {
                    const LineInfo li = d.line(ln);
                    specs.push_back(ChangeSpec{ li.to, li.to, token + " " });
                }
            } else {
                for (size_t ln : lineNums) {
                    const LineInfo li = d.line(ln);
                    size_t i = 0;
                    while (i < li.text.size() && (li.text[i] == ' ' || li.text[i] == '\t')) ++i;
                    if (i == li.text.size()) continue;  // 空行跳过不强插注释
                    if (allCommented) {
                        if (li.text.substr(i, token.size()) == token) {
                            size_t delLen = token.size();
                            if (i + delLen < li.text.size() && li.text[i + delLen] == ' ') ++delLen;
                            specs.push_back(ChangeSpec{ li.from + i, li.from + i + delLen, {} });
                        }
                    } else {
                        const size_t insertOff = std::min(minIndentBytes, i);
                        specs.push_back(ChangeSpec{ li.from + insertOff, li.from + insertOff, token + " " });
                    }
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.comment";
            dispatch(tr);
            return true;
        }

        case EditorCommand::MoveLineUp:
        case EditorCommand::MoveLineDown: {
            const bool up = (cmd == EditorCommand::MoveLineUp);
            struct LineBlock {
                size_t sLine = 0;
                size_t eLine = 0;
                std::vector<size_t> rangeIndices;
            };
            std::vector<LineBlock> blocks;
            for (size_t ri = 0; ri < sel.ranges().size(); ++ri) {
                const auto& r = sel.ranges()[ri];
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                if (!blocks.empty() && s <= blocks.back().eLine + 1) {
                    blocks.back().eLine = std::max(blocks.back().eLine, e);
                    blocks.back().rangeIndices.push_back(ri);
                } else {
                    blocks.push_back(LineBlock{ s, e, { ri } });
                }
            }
            if (blocks.empty()) return false;
            if (up && blocks.front().sLine <= 1) return false;
            if (!up && blocks.back().eLine >= d.lines()) return false;

            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels = sel.ranges();
            for (const auto& blk : blocks) {
                const LineInfo first = d.line(blk.sLine);
                const LineInfo last = d.line(blk.eLine);
                const std::string text = d.sliceString(first.from, last.to);
                int64_t shift = 0;
                if (up) {
                    const LineInfo above = d.line(blk.sLine - 1);
                    specs.push_back(ChangeSpec{ above.from, last.to, text + "\n" + above.text });
                    shift = -static_cast<int64_t>(above.text.size() + 1);
                } else {
                    const LineInfo below = d.line(blk.eLine + 1);
                    specs.push_back(ChangeSpec{ first.from, below.to, below.text + "\n" + text });
                    shift = static_cast<int64_t>(below.text.size() + 1);
                }
                for (size_t ri : blk.rangeIndices) {
                    newSels[ri].anchor = static_cast<size_t>(static_cast<int64_t>(newSels[ri].anchor) + shift);
                    newSels[ri].head = static_cast<size_t>(static_cast<int64_t>(newSels[ri].head) + shift);
                }
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "move.line";
            dispatch(tr);
            return true;
        }

        case EditorCommand::CopyLineUp:
        case EditorCommand::CopyLineDown: {
            const bool down = (cmd == EditorCommand::CopyLineDown);
            struct LineBlock {
                size_t sLine = 0;
                size_t eLine = 0;
                std::vector<size_t> rangeIndices;
            };
            std::vector<LineBlock> blocks;
            for (size_t ri = 0; ri < sel.ranges().size(); ++ri) {
                const auto& r = sel.ranges()[ri];
                const size_t s = d.lineAt(r.from()).number;
                size_t e = d.lineAt(r.to()).number;
                if (!r.empty() && e > s && d.lineAt(r.to()).from == r.to()) --e;
                if (!blocks.empty() && s <= blocks.back().eLine) {
                    blocks.back().eLine = std::max(blocks.back().eLine, e);
                    blocks.back().rangeIndices.push_back(ri);
                } else {
                    blocks.push_back(LineBlock{ s, e, { ri } });
                }
            }
            if (blocks.empty()) return false;

            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels = sel.ranges();
            int64_t cumulativeGrowth = 0;
            for (const auto& blk : blocks) {
                const LineInfo first = d.line(blk.sLine);
                const LineInfo last = d.line(blk.eLine);
                const std::string text = d.sliceString(first.from, last.to);
                const int64_t added = static_cast<int64_t>(text.size() + 1);
                specs.push_back(ChangeSpec{ last.to, last.to, "\n" + text });
                const int64_t shift = cumulativeGrowth + (down ? added : 0);
                for (size_t ri : blk.rangeIndices) {
                    newSels[ri].anchor = static_cast<size_t>(static_cast<int64_t>(newSels[ri].anchor) + shift);
                    newSels[ri].head = static_cast<size_t>(static_cast<int64_t>(newSels[ri].head) + shift);
                }
                cumulativeGrowth += added;
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.copyline";
            dispatch(tr);
            return true;
        }

        case EditorCommand::DuplicateLineOrSelection: {
            // 任意选区非空时就地复制各选区并高亮新副本；全部为空光标时等价向下复制整行
            bool anySelection = false;
            for (const auto& r : sel.ranges()) {
                if (!r.empty()) { anySelection = true; break; }
            }
            if (!anySelection) {
                return executeCommand(EditorCommand::CopyLineDown, pageLines);
            }
            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels;
            specs.reserve(sel.size());
            newSels.reserve(sel.size());
            size_t growth = 0;
            for (const auto& r : sel.ranges()) {
                if (r.empty()) {
                    const LineInfo li = d.lineAt(r.head);
                    const std::string text = "\n" + li.text;
                    specs.push_back(ChangeSpec{ li.to, li.to, text });
                    const size_t newHead = r.head + growth + text.size();
                    newSels.push_back(SelectionRange::cursor(newHead));
                    growth += text.size();
                } else {
                    const std::string seg = d.sliceString(r.from(), r.to());
                    specs.push_back(ChangeSpec{ r.to(), r.to(), seg });
                    const size_t nf = r.to() + growth;
                    newSels.push_back(SelectionRange::range(nf, nf + seg.size()));
                    growth += seg.size();
                }
            }
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.duplicate";
            dispatch(tr);
            return true;
        }

        case EditorCommand::JoinLines: {
            std::vector<ChangeSpec> specs;
            std::vector<size_t> visitedLines;
            for (const auto& r : sel.ranges()) {
                const size_t sLine = d.lineAt(r.from()).number;
                size_t eLine = d.lineAt(r.to()).number;
                if (!r.empty() && eLine > sLine && d.lineAt(r.to()).from == r.to()) --eLine;
                const size_t lastJoin = (eLine > sLine) ? (eLine - 1) : sLine;
                for (size_t ln = sLine; ln <= lastJoin && ln < d.lines(); ++ln) {
                    if (!visitedLines.empty() && visitedLines.back() >= ln) continue;
                    visitedLines.push_back(ln);
                    const LineInfo cur = d.line(ln);
                    const LineInfo nxt = d.line(ln + 1);
                    size_t leadWs = 0;
                    while (leadWs < nxt.text.size() && (nxt.text[leadWs] == ' ' || nxt.text[leadWs] == '\t')) ++leadWs;
                    size_t trailWs = cur.text.size();
                    while (trailWs > 0 && (cur.text[trailWs - 1] == ' ' || cur.text[trailWs - 1] == '\t')) --trailWs;
                    const std::string sep = (trailWs > 0 && leadWs < nxt.text.size()) ? " " : "";
                    specs.push_back(ChangeSpec{ cur.from + trailWs, nxt.from + leadWs, sep });
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.joinlines";
            dispatch(tr);
            return true;
        }

        case EditorCommand::ToggleBlockComment: {
            const LanguageDef& lang = highlighter_.language();
            const std::string& openTok = lang.blockCommentOpen;
            const std::string& closeTok = lang.blockCommentClose;
            if (openTok.empty() || closeTok.empty()) return false;
            const size_t oLen = openTok.size();
            const size_t cLen = closeTok.size();
            const int64_t wrapDelta = static_cast<int64_t>(oLen + cLen);
            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels;
            int64_t delta = 0;
            for (const auto& r : sel.ranges()) {
                size_t f = r.from();
                size_t t = r.to();
                if (f == t) {
                    const LineInfo li = d.lineAt(f);
                    f = li.from;
                    t = li.to;
                }
                const std::string body = d.sliceString(f, t);
                if (body.size() >= oLen + cLen && body.starts_with(openTok) && body.ends_with(closeTok)) {
                    const std::string inner = body.substr(oLen, body.size() - oLen - cLen);
                    specs.push_back(ChangeSpec{ f, t, inner });
                    const size_t nf = static_cast<size_t>(static_cast<int64_t>(f) + delta);
                    newSels.push_back(SelectionRange::range(nf, nf + inner.size()));
                    delta -= wrapDelta;
                } else {
                    const std::string wrapped = openTok + body + closeTok;
                    specs.push_back(ChangeSpec{ f, t, wrapped });
                    const size_t nf = static_cast<size_t>(static_cast<int64_t>(f) + delta);
                    newSels.push_back(SelectionRange::range(nf, nf + wrapped.size()));
                    delta += wrapDelta;
                }
            }
            if (specs.empty()) return false;
            TransactionSpec tr;
            tr.changes = std::move(specs);
            tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
            tr.isolateHistory = HistoryIsolation::Full;
            tr.userEvent = "input.blockcomment";
            dispatch(tr);
            return true;
        }

        default: break;
    }
    return false;
}

}  // namespace el::editor
