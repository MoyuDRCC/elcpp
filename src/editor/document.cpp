// EditorModel 顶层门面：事务派发、撤销重做、折叠、诊断、查找替换、补全收集与 UTF 桥接。
#include "el/editor/document.h"
#include "editor_internal.h"
#include "utf.h"

#include <algorithm>
#include <unordered_set>

namespace el::editor {

namespace {

const std::pair<std::string, std::string>* findPairForOpen(
    const std::vector<std::pair<std::string, std::string>>& pairs, std::string_view ch) {
    for (const auto& p : pairs) {
        if (p.first == ch) return &p;
    }
    return nullptr;
}

bool hasClosingPair(const std::vector<std::pair<std::string, std::string>>& pairs, std::string_view ch) {
    for (const auto& p : pairs) {
        if (p.second == ch) return true;
    }
    return false;
}

bool isIdentChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_';
}

void collectDocumentWords(const Text& doc, size_t aroundLine, std::string_view skipWord,
                          std::unordered_set<std::string>& seen, std::vector<CompletionItem>& out) {
    const size_t total = doc.lines();
    const size_t fromLine = (aroundLine > 400) ? (aroundLine - 400) : 1;
    const size_t toLine = std::min(total, aroundLine + 400);
    doc.forEachLine(fromLine, toLine, [&](const LineInfo& li) {
        const std::string& s = li.text;
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char u = static_cast<unsigned char>(s[i]);
            if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u == '_') {
                const size_t start = i++;
                while (i < s.size() && isIdentChar(s[i])) ++i;
                const size_t len = i - start;
                if (len >= 2 && len <= 64) {
                    const std::string_view w(s.data() + start, len);
                    if (w != skipWord) {
                        std::string wordStr(w);
                        if (seen.insert(wordStr).second) {
                            out.push_back(CompletionItem{ std::move(wordStr), {}, "identifier", "var", 0 });
                            if (seen.size() >= 1500) return false;
                        }
                    }
                }
            } else {
                ++i;
            }
        }
        return true;
    });
}

}  // namespace

LineEnding detectLineEnding(std::string_view utf8) {
    for (size_t i = 0; i < utf8.size(); ++i) {
        if (utf8[i] == '\r' && i + 1 < utf8.size() && utf8[i + 1] == '\n') {
            return LineEnding::CRLF;
        }
        if (utf8[i] == '\n') return LineEnding::LF;
    }
    return LineEnding::LF;
}

EditorModel::EditorModel(std::string_view initialUtf8, const EditorConfig& config)
    : config_(config), highlighter_(config.language) {
    state_.lineEnding = initialUtf8.empty() ? config.lineEnding : detectLineEnding(initialUtf8);
    state_.doc = Text::of(initialUtf8);
    state_.selection = EditorSelection::cursor(0);
    state_.revision = 1;
    highlighter_.reset(state_.doc);
}

void EditorModel::setConfig(const EditorConfig& cfg) {
    const bool langChanged = (cfg.language != config_.language);
    const int nextTab = std::clamp(cfg.tabSize, 1, 16);
    const bool tabChanged = (nextTab != config_.tabSize);
    config_ = cfg;
    config_.tabSize = nextTab;
    if (langChanged) {
        highlighter_.setLanguage(config_.language);
        highlighter_.reset(state_.doc);
    }
    if (langChanged || tabChanged) {
        ++state_.docRevision;
        ++state_.revision;
    }
}

void EditorModel::setLanguage(std::string_view languageName) {
    std::string next(languageName);
    if (next == config_.language) return;
    config_.language = std::move(next);
    highlighter_.setLanguage(config_.language);
    highlighter_.reset(state_.doc);
    ++state_.docRevision;
    ++state_.revision;
}

void EditorModel::setTabSize(int tabSize) {
    const int clamped = std::clamp(tabSize, 1, 16);
    if (config_.tabSize == clamped) return;
    config_.tabSize = clamped;
    ++state_.docRevision;
    ++state_.revision;
}

uint64_t EditorModel::addChangeListener(std::function<void(const EditorModel&, const ChangeDesc*)> cb) {
    if (!cb) return 0;
    const uint64_t tok = nextListenerToken_++;
    changeListeners_.push_back(ChangeListener{ tok, std::move(cb) });
    return tok;
}

void EditorModel::removeChangeListener(uint64_t token) {
    if (token == 0) return;
    changeListeners_.erase(
        std::remove_if(changeListeners_.begin(), changeListeners_.end(),
                       [token](const ChangeListener& l) { return l.token == token; }),
        changeListeners_.end());
}

bool EditorModel::unfoldTouchedBy(size_t from, size_t to) {
    if (state_.foldedRanges.isEmpty()) return false;
    bool touched = false;
    state_.foldedRanges.between(from, to, [&](size_t a, size_t b, const Decoration&) {
        if (a < to && b > from) {
            touched = true;
            return false;
        }
        if (from == to && a < from && b > from) {
            touched = true;
            return false;
        }
        return true;
    });
    if (!touched) return false;
    state_.foldedRanges = state_.foldedRanges.update(
        {}, false,
        [&](size_t a, size_t b, const Decoration&) {
            if (from == to) return !(a < from && b > from);
            return (a >= to || b <= from);
        },
        from, to);
    return true;
}

namespace {

EditorSelection clampSelectionToDoc(const Text& doc, const EditorSelection& sel) {
    std::vector<SelectionRange> clamped;
    clamped.reserve(sel.size());
    for (auto r : sel.ranges()) {
        r.anchor = doc.clampBoundary(std::min(r.anchor, doc.length()));
        r.head = doc.clampBoundary(std::min(r.head, doc.length()));
        clamped.push_back(r);
    }
    return EditorSelection::create(std::move(clamped), sel.mainIndex());
}

}  // namespace

void EditorModel::applyDocumentTransition(Text nextDoc, EditorSelection nextSel, const ChangeSet& changes,
                                          bool docChanged, bool notifyChange) {
    const EditorSelection selBefore = state_.selection;

    state_.doc = std::move(nextDoc);
    state_.selection = std::move(nextSel);

    bool foldChanged = false;
    if (docChanged) {
        if (!state_.foldedRanges.isEmpty()) {
            state_.foldedRanges = state_.foldedRanges.map(changes.desc());
            foldChanged = true;
            changes.iterChangedRanges(
                [&](size_t /*fa*/, size_t /*ta*/, size_t fb, size_t tb) { unfoldTouchedBy(fb, tb); },
                false);
        }
        if (!state_.customDecorations.isEmpty()) {
            state_.customDecorations = state_.customDecorations.map(changes.desc());
        }
        if (!state_.semanticTokens.isEmpty()) {
            state_.semanticTokens = state_.semanticTokens.map(changes.desc());
            ++state_.semanticRevision;
        }
        if (!state_.diagnostics.empty()) {
            ChangeDesc::PosMapper fromMapper(changes.desc());
            for (auto& diag : state_.diagnostics) {
                const size_t nf = fromMapper.mapPos(diag.from, 1);
                ChangeDesc::PosMapper endMapper = fromMapper;
                diag.from = nf;
                diag.to = std::max(nf, endMapper.mapPos(diag.to, -1));
            }
        }
        highlighter_.applyChanges(state_.doc, changes.desc());
        ++state_.docRevision;
    }

    // 光标落入折叠区间内部时自动展开
    for (const auto& r : state_.selection.ranges()) {
        if (unfoldTouchedBy(r.head, r.head)) foldChanged = true;
    }
    if (foldChanged) ++state_.foldRevision;

    const bool selChanged = (state_.selection != selBefore);
    if (docChanged || selChanged || foldChanged) {
        ++state_.revision;
    }

    if (docChanged && notifyChange) {
        if (onChange_) onChange_(*this);
        const auto listenersCopy = changeListeners_;
        const ChangeDesc* descPtr = &changes.desc();
        for (const auto& l : listenersCopy) {
            if (l.cb) l.cb(*this, descPtr);
        }
    }
    if ((docChanged || selChanged) && onSelectionChange_) {
        onSelectionChange_(*this);
    }
}

void EditorModel::dispatch(const TransactionSpec& spec) {
    const Text docBefore = state_.doc;
    const EditorSelection selBefore = state_.selection;

    ChangeSet changes = ChangeSet::of(spec.changes, docBefore.length());
    const bool docChanged = !changes.empty();

    Text nextDoc = docChanged ? changes.apply(docBefore) : docBefore;
    EditorSelection nextSel = spec.selection.has_value()
                                  ? *spec.selection
                                  : (docChanged ? selBefore.map(changes.desc()) : selBefore);
    nextSel = clampSelectionToDoc(nextDoc, nextSel);

    if (docChanged) {
        Transaction tr;
        tr.startState = &state_;
        tr.changes = changes;
        tr.newSelection = nextSel;
        tr.docChanged = docChanged;
        tr.selectionSet = spec.selection.has_value();
        tr.addToHistory = spec.addToHistory;
        tr.isolateHistory = spec.isolateHistory;
        tr.userEvent = spec.userEvent;
        tr.timestampMs = spec.timestampMs > 0.0 ? spec.timestampMs : detail::monotonicMs();
        history_.record(tr, docBefore, selBefore, config_.maxHistoryDepth, config_.maxHistoryBytes,
                        config_.historyGroupDelayMs);
    }

    applyDocumentTransition(std::move(nextDoc), std::move(nextSel), changes, docChanged, true);
}

void EditorModel::setText(std::string_view utf8) {
    const bool hadFolds = !state_.foldedRanges.isEmpty();
    const bool hadSemantic = !state_.semanticTokens.isEmpty();
    state_.lineEnding = utf8.empty() ? config_.lineEnding : detectLineEnding(utf8);
    state_.doc = Text::of(utf8);
    state_.selection = EditorSelection::cursor(0);
    state_.foldedRanges = RangeSet::empty();
    state_.customDecorations = RangeSet::empty();
    state_.semanticTokens = RangeSet::empty();
    state_.diagnostics.clear();
    history_.clear();
    highlighter_.reset(state_.doc);
    ++state_.docRevision;
    if (hadFolds) ++state_.foldRevision;
    if (hadSemantic) ++state_.semanticRevision;
    ++state_.customDecoRevision;
    ++state_.revision;
    const auto listenersCopy = changeListeners_;
    for (const auto& l : listenersCopy) {
        if (l.cb) l.cb(*this, nullptr);
    }
    if (onSelectionChange_) onSelectionChange_(*this);
}

void EditorModel::setTextWide(std::wstring_view wide) {
    setText(el::detail::wideToUtf8(wide));
}

std::string EditorModel::textUtf8() const {
    return state_.doc.toString();
}

std::wstring EditorModel::textWide() const {
    return el::detail::utf8ToWide(state_.doc.toString());
}

void EditorModel::setLineEnding(LineEnding le) {
    if (state_.lineEnding == le) return;
    state_.lineEnding = le;
    ++state_.revision;
}

std::string EditorModel::exportTextWithLineEnding() const {
    std::string raw = state_.doc.toString();
    if (state_.lineEnding == LineEnding::LF) return raw;
    size_t nlCount = 0;
    for (char c : raw) {
        if (c == '\n') ++nlCount;
    }
    if (nlCount == 0) return raw;
    std::string out;
    out.reserve(raw.size() + nlCount);
    for (char c : raw) {
        if (c == '\n') out.push_back('\r');
        out.push_back(c);
    }
    return out;
}

void EditorModel::insertText(std::string_view utf8, bool autoPair) {
    if (config_.readOnly || utf8.empty()) return;
    const Text& d = state_.doc;
    const EditorSelection& sel = state_.selection;

    // 1. 语言驱动的智能跳越闭符号 / 选区包裹 / 自动配对闭合
    if (autoPair && config_.autoCloseBrackets && utf8.size() == 1) {
        const auto& langDef = highlighter_.language();
        const auto& autoPairs = langDef.autoClosingPairs;
        const auto& surrPairs = langDef.surroundingPairs.empty() ? autoPairs : langDef.surroundingPairs;
        const char ch = utf8[0];

        bool anyNonEmpty = false;
        for (const auto& r : sel.ranges()) {
            if (!r.empty()) {
                anyNonEmpty = true;
                break;
            }
        }

        // 无选区且光标右侧紧邻语言表中的相同闭符号时，直接跳越
        if (!anyNonEmpty && hasClosingPair(autoPairs, utf8) && sel.size() == 1 &&
            sel.main().head < d.length() && d.codepointAt(sel.main().head) == static_cast<uint32_t>(ch)) {
            TransactionSpec tr;
            tr.selection = EditorSelection::cursor(sel.main().head + 1);
            tr.addToHistory = false;
            dispatch(tr);
            return;
        }

        const auto* matched = findPairForOpen(anyNonEmpty ? surrPairs : autoPairs, utf8);
        if (matched != nullptr && !matched->second.empty()) {
            const std::string& openStr = matched->first;
            const std::string& closeStr = matched->second;
            std::vector<ChangeSpec> specs;
            std::vector<SelectionRange> newSels;
            int64_t delta = 0;
            bool handledPair = true;
            for (const auto& r : sel.ranges()) {
                if (!r.empty()) {
                    const std::string inner = d.sliceString(r.from(), r.to());
                    std::string wrapped;
                    wrapped.reserve(openStr.size() + inner.size() + closeStr.size());
                    wrapped.append(openStr);
                    wrapped.append(inner);
                    wrapped.append(closeStr);
                    const size_t newFrom =
                        static_cast<size_t>(static_cast<int64_t>(r.from()) + delta) + openStr.size();
                    newSels.push_back(SelectionRange::range(newFrom, newFrom + inner.size()));
                    delta += static_cast<int64_t>(openStr.size() + closeStr.size());
                    specs.push_back(ChangeSpec{ r.from(), r.to(), std::move(wrapped) });
                } else {
                    const uint32_t nextCp = r.head < d.length() ? d.codepointAt(r.head) : 0;
                    const bool nextIsWord = nextCp != 0 && classifyCodepoint(nextCp) == CharCategory::Word;
                    if (nextIsWord && (ch == '"' || ch == '\'' || ch == '`')) {
                        handledPair = false;
                        break;
                    }
                    std::string pair;
                    pair.reserve(openStr.size() + closeStr.size());
                    pair.append(openStr);
                    pair.append(closeStr);
                    const size_t newCursor =
                        static_cast<size_t>(static_cast<int64_t>(r.from()) + delta) + openStr.size();
                    newSels.push_back(SelectionRange::cursor(newCursor));
                    delta += static_cast<int64_t>(pair.size());
                    specs.push_back(ChangeSpec{ r.from(), r.to(), std::move(pair) });
                }
            }
            if (handledPair) {
                TransactionSpec tr;
                tr.changes = std::move(specs);
                tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
                tr.userEvent = "input.type";
                dispatch(tr);
                return;
            }
        }
    }

    // 2. 常规多光标插入
    const std::string norm = detail::normalizeNewlines(utf8);
    std::vector<ChangeSpec> specs;
    std::vector<SelectionRange> newSels;
    specs.reserve(sel.size());
    newSels.reserve(sel.size());
    int64_t delta = 0;
    for (const auto& r : sel.ranges()) {
        const size_t newCursor =
            static_cast<size_t>(static_cast<int64_t>(r.from()) + delta) + norm.size();
        newSels.push_back(SelectionRange::cursor(newCursor));
        delta += static_cast<int64_t>(norm.size()) - static_cast<int64_t>(r.to() - r.from());
        specs.push_back(ChangeSpec{ r.from(), r.to(), norm });
    }
    TransactionSpec tr;
    tr.changes = std::move(specs);
    tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
    tr.userEvent = "input.type";
    dispatch(tr);
}

void EditorModel::pasteText(std::string_view utf8) {
    if (config_.readOnly || utf8.empty()) return;
    const std::string norm = detail::normalizeNewlines(utf8);
    const EditorSelection& sel = state_.selection;

    // 多光标粘贴：若剪贴板行数恰好等于光标数，每光标逐行分配（对齐 VS Code / CM6）
    std::vector<std::string> lines;
    if (sel.size() > 1) {
        size_t s = 0;
        for (size_t i = 0; i <= norm.size(); ++i) {
            if (i == norm.size() || norm[i] == '\n') {
                lines.emplace_back(norm.data() + s, i - s);
                s = i + 1;
            }
        }
    }
    const bool distributeLines = (sel.size() > 1 && lines.size() == sel.size());

    std::vector<ChangeSpec> specs;
    std::vector<SelectionRange> newSels;
    int64_t delta = 0;
    for (size_t i = 0; i < sel.size(); ++i) {
        const auto& r = sel.ranges()[i];
        const std::string& piece = distributeLines ? lines[i] : norm;
        const size_t newCursor =
            static_cast<size_t>(static_cast<int64_t>(r.from()) + delta) + piece.size();
        newSels.push_back(SelectionRange::cursor(newCursor));
        delta += static_cast<int64_t>(piece.size()) - static_cast<int64_t>(r.to() - r.from());
        specs.push_back(ChangeSpec{ r.from(), r.to(), piece });
    }
    TransactionSpec tr;
    tr.changes = std::move(specs);
    tr.selection = EditorSelection::create(std::move(newSels), sel.mainIndex());
    tr.isolateHistory = HistoryIsolation::Full;
    tr.userEvent = "input.paste";
    dispatch(tr);
}

std::string EditorModel::selectedTextUtf8(bool copyWholeLineIfEmpty) const {
    const Text& d = state_.doc;
    const EditorSelection& sel = state_.selection;
    bool anyNonEmpty = false;
    for (const auto& r : sel.ranges()) {
        if (!r.empty()) {
            anyNonEmpty = true;
            break;
        }
    }
    std::string out;
    if (!anyNonEmpty) {
        if (!copyWholeLineIfEmpty) return {};
        const LineInfo li = d.lineAt(sel.main().head);
        return li.text + "\n";
    }
    for (size_t i = 0; i < sel.size(); ++i) {
        if (i > 0) out.push_back('\n');
        const auto& r = sel.ranges()[i];
        if (!r.empty()) out.append(d.sliceString(r.from(), r.to()));
    }
    return out;
}

std::string EditorModel::cutSelectedTextUtf8(bool cutWholeLineIfEmpty) {
    const std::string copied = selectedTextUtf8(cutWholeLineIfEmpty);
    if (config_.readOnly) return copied;
    bool anyNonEmpty = false;
    for (const auto& r : state_.selection.ranges()) {
        if (!r.empty()) {
            anyNonEmpty = true;
            break;
        }
    }
    if (anyNonEmpty) {
        std::vector<ChangeSpec> specs;
        for (const auto& r : state_.selection.ranges()) {
            if (!r.empty()) specs.push_back(ChangeSpec{ r.from(), r.to(), {} });
        }
        TransactionSpec tr;
        tr.changes = std::move(specs);
        tr.isolateHistory = HistoryIsolation::Full;
        tr.userEvent = "delete.cut";
        dispatch(tr);
    } else if (cutWholeLineIfEmpty) {
        executeCommand(EditorCommand::DeleteLine);
    }
    return copied;
}

bool EditorModel::undo() {
    if (config_.readOnly) return false;
    auto pop = history_.popUndo(state_.doc, state_.selection, config_.maxHistoryDepth, config_.maxHistoryBytes);
    if (!pop) return false;
    Text nextDoc = pop->changes.apply(state_.doc);
    EditorSelection sel = clampSelectionToDoc(nextDoc, pop->selection);
    applyDocumentTransition(std::move(nextDoc), std::move(sel), pop->changes, !pop->changes.empty(), true);
    return true;
}

bool EditorModel::redo() {
    if (config_.readOnly) return false;
    auto pop = history_.popRedo(state_.doc, state_.selection, config_.maxHistoryDepth, config_.maxHistoryBytes);
    if (!pop) return false;
    Text nextDoc = pop->changes.apply(state_.doc);
    EditorSelection sel = clampSelectionToDoc(nextDoc, pop->selection);
    applyDocumentTransition(std::move(nextDoc), std::move(sel), pop->changes, !pop->changes.empty(), true);
    return true;
}

BracketMatch EditorModel::activeBracketMatch() {
    return matchBrackets(state_.doc, highlighter_, state_.selection.main().head);
}

bool EditorModel::isLineFolded(size_t oneBasedLine) const {
    if (state_.foldedRanges.isEmpty()) return false;
    const LineInfo li = state_.doc.line(oneBasedLine);
    bool found = false;
    state_.foldedRanges.between(li.from, li.to, [&](size_t from, size_t to, const Decoration& d) {
        if (d.kind == DecorationKind::Replace && from >= li.from && from <= li.to && to > li.to) {
            found = true;
            return false;
        }
        return true;
    });
    return found;
}

bool EditorModel::foldAtLine(size_t oneBasedLine) {
    if (isLineFolded(oneBasedLine)) return false;
    auto fr = queryFoldableAtLine(oneBasedLine);
    if (!fr) return false;
    DecorationRange dr{ fr->fromPos, fr->toPos, Decoration::replace("…", 1) };
    state_.foldedRanges = state_.foldedRanges.update({ std::move(dr) }, true);
    // 若主光标被折叠盖住，移到折叠头之前
    const size_t head = state_.selection.main().head;
    if (head > fr->fromPos && head < fr->toPos) {
        state_.selection = EditorSelection::cursor(fr->fromPos);
    }
    ++state_.foldRevision;
    ++state_.revision;
    return true;
}

bool EditorModel::unfoldAtLine(size_t oneBasedLine) {
    if (state_.foldedRanges.isEmpty()) return false;
    const LineInfo li = state_.doc.line(oneBasedLine);
    bool removed = false;
    state_.foldedRanges = state_.foldedRanges.update(
        {}, false,
        [&](size_t from, size_t to, const Decoration&) {
            if (from >= li.from && from <= li.to && to > li.to) {
                removed = true;
                return false;
            }
            return true;
        },
        li.from, li.to);
    if (removed) {
        ++state_.foldRevision;
        ++state_.revision;
    }
    return removed;
}

bool EditorModel::toggleFoldAtLine(size_t oneBasedLine) {
    return isLineFolded(oneBasedLine) ? unfoldAtLine(oneBasedLine) : foldAtLine(oneBasedLine);
}

void EditorModel::foldAll() {
    auto ranges = allFoldProvider_ ? allFoldProvider_(state_.doc, config_.tabSize)
                                   : allFoldableRanges(state_.doc, highlighter_, 20000, config_.tabSize);
    if (ranges.empty()) return;
    std::vector<DecorationRange> decos;
    decos.reserve(ranges.size());
    size_t coveredUntilLine = 0;
    for (const auto& fr : ranges) {
        if (fr.fromLine <= coveredUntilLine) continue;  // 仅折叠顶层块，展开体验更自然
        decos.push_back(DecorationRange{ fr.fromPos, fr.toPos, Decoration::replace("…", 1) });
        coveredUntilLine = fr.toLine;
    }
    state_.foldedRanges = RangeSet::of(std::move(decos), true);
    ++state_.foldRevision;
    ++state_.revision;
}

void EditorModel::unfoldAll() {
    if (state_.foldedRanges.isEmpty()) return;
    state_.foldedRanges = RangeSet::empty();
    ++state_.foldRevision;
    ++state_.revision;
}

void EditorModel::setDiagnostics(std::vector<Diagnostic> diagnostics) {
    std::stable_sort(diagnostics.begin(), diagnostics.end(), [](const Diagnostic& a, const Diagnostic& b) {
        if (a.from != b.from) return a.from < b.from;
        return a.to < b.to;
    });
    state_.diagnostics = std::move(diagnostics);
    ++state_.revision;
}

void EditorModel::setCustomDecorations(RangeSet decos) {
    state_.customDecorations = std::move(decos);
    ++state_.customDecoRevision;
    ++state_.revision;
}

bool EditorModel::setSemanticTokens(RangeSet tokens, uint64_t expectedDocRevision) {
    if (expectedDocRevision != 0 && expectedDocRevision != state_.docRevision) return false;
    state_.semanticTokens = std::move(tokens);
    ++state_.semanticRevision;
    ++state_.revision;
    return true;
}

bool EditorModel::setSemanticTokens(const std::vector<SemanticToken>& tokens, uint64_t expectedDocRevision) {
    if (expectedDocRevision != 0 && expectedDocRevision != state_.docRevision) return false;
    std::vector<DecorationRange> ranges;
    ranges.reserve(tokens.size());
    const size_t docLen = state_.doc.length();
    for (const auto& t : tokens) {
        const size_t f = std::min(t.from, docLen);
        const size_t e = std::min(t.to, docLen);
        if (e <= f) continue;
        ranges.push_back(DecorationRange{
            f, e, Decoration::mark(t.fgColor, 0, t.style, 0, static_cast<uint8_t>(t.kind)) });
    }
    state_.semanticTokens = RangeSet::of(std::move(ranges), true);
    ++state_.semanticRevision;
    ++state_.revision;
    return true;
}

void EditorModel::clearSemanticTokens() {
    if (state_.semanticTokens.isEmpty()) return;
    state_.semanticTokens = RangeSet::empty();
    ++state_.semanticRevision;
    ++state_.revision;
}

void EditorModel::setFoldProviders(FoldRangeProvider single, AllFoldRangesProvider all) {
    foldProvider_ = std::move(single);
    allFoldProvider_ = std::move(all);
}

void EditorModel::setStickyScopeProvider(StickyScopeProvider provider) {
    stickyScopeProvider_ = std::move(provider);
}

std::optional<FoldRange> EditorModel::queryFoldableAtLine(size_t oneBasedLine) {
    if (foldProvider_) {
        if (auto custom = foldProvider_(state_.doc, oneBasedLine, config_.tabSize)) return custom;
    }
    return foldableAtLine(state_.doc, highlighter_, oneBasedLine, config_.tabSize);
}

std::vector<StickyScopeLine> EditorModel::queryStickyScopes(size_t topVisibleLogicalLine, int maxDepth) {
    if (stickyScopeProvider_) {
        return stickyScopeProvider_(state_.doc, topVisibleLogicalLine, maxDepth, config_.tabSize);
    }
    return computeStickyScopes(state_.doc, highlighter_, topVisibleLogicalLine, maxDepth, 400, config_.tabSize);
}

SearchResult EditorModel::search(const SearchOptions& opt) const {
    return searchDocument(state_.doc, opt);
}

namespace {

// 保留原文大小写模式（全大写 / 全小写 / 首字母大写）应用于替换词
std::string applyPreserveCaseText(std::string_view matched, std::string_view replacement) {
    if (matched.empty() || replacement.empty()) return std::string(replacement);
    bool hasAlpha = false;
    bool allUpper = true;
    bool allLower = true;
    for (unsigned char c : matched) {
        if (std::isalpha(c)) {
            hasAlpha = true;
            if (!std::isupper(c)) allUpper = false;
            if (!std::islower(c)) allLower = false;
        }
    }
    if (!hasAlpha) return std::string(replacement);
    std::string out(replacement);
    if (allUpper) {
        for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    } else if (allLower) {
        for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    } else if (std::isupper(static_cast<unsigned char>(matched[0]))) {
        out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    }
    return out;
}

}  // namespace

bool EditorModel::replaceCurrent(const SearchOptions& opt, const SearchMatch& match) {
    if (config_.readOnly || match.to > state_.doc.length() || match.from > match.to) return false;
    if (!opt.query.empty()) {
        const auto check = searchMatchesInRange(state_.doc, opt, match.from, match.to, 8);
        bool stillMatches = false;
        for (const auto& m : check) {
            if (m.from == match.from && m.to == match.to) {
                stillMatches = true;
                break;
            }
        }
        if (!stillMatches) return false;
    }
    const std::string rep = opt.preserveCase
                                ? applyPreserveCaseText(state_.doc.sliceString(match.from, match.to), opt.replacement)
                                : opt.replacement;
    TransactionSpec tr;
    tr.changes = { ChangeSpec{ match.from, match.to, rep } };
    tr.selection = EditorSelection::cursor(match.from + rep.size());
    tr.isolateHistory = HistoryIsolation::Full;
    tr.userEvent = "input.replace";
    dispatch(tr);
    return true;
}

size_t EditorModel::replaceAll(const SearchOptions& opt) {
    if (config_.readOnly || opt.query.empty()) return 0;
    const SearchResult sr = searchDocument(state_.doc, opt);
    if (sr.matches.empty() || !sr.regexError.empty()) return 0;
    std::vector<ChangeSpec> specs;
    specs.reserve(sr.matches.size());
    for (const auto& m : sr.matches) {
        const std::string rep = opt.preserveCase
                                    ? applyPreserveCaseText(state_.doc.sliceString(m.from, m.to), opt.replacement)
                                    : opt.replacement;
        specs.push_back(ChangeSpec{ m.from, m.to, rep });
    }
    TransactionSpec tr;
    tr.changes = std::move(specs);
    tr.isolateHistory = HistoryIsolation::Full;
    tr.userEvent = "input.replaceAll";
    dispatch(tr);
    return sr.matches.size();
}

void EditorModel::setCompletionProvider(CompletionProvider provider) {
    completionProvider_ = std::move(provider);
}

std::vector<ScoredCompletion> EditorModel::computeCompletions(size_t bytePos, bool explicitTrigger,
                                                              size_t* outReplaceFrom,
                                                              size_t maxResults,
                                                              char triggerChar) const {
    std::vector<ScoredCompletion> scored;
    bytePos = std::min(bytePos, state_.doc.length());
    const LineInfo li = state_.doc.lineAt(bytePos);
    const size_t rel = bytePos - li.from;

    size_t startRel = rel;
    while (startRel > 0 && isIdentChar(li.text[startRel - 1])) --startRel;
    const std::string prefix = li.text.substr(startRel, rel - startRel);
    if (outReplaceFrom) *outReplaceFrom = li.from + startRel;
    if (!explicitTrigger && triggerChar == '\0' && prefix.empty()) return scored;

    std::vector<CompletionItem> candidates;
    std::unordered_set<std::string> seen;

    // 1. 业务自定义补全提供者（优先级最高）
    if (completionProvider_) {
        CompletionContext ctx{ &state_.doc, bytePos, li.from + startRel, prefix, explicitTrigger, triggerChar };
        completionProvider_(ctx, candidates);
        for (const auto& item : candidates) seen.insert(item.label);
    }

    // 2. 当前语言关键字 / 控制流 / 类型 / 常量
    const LanguageDef& lang = highlighter_.language();
    auto addList = [&](const std::vector<std::string>& list, const char* kind, int boost) {
        for (const auto& kw : list) {
            if (seen.insert(kw).second) {
                CompletionItem ci;
                ci.label = kw;
                ci.detail = lang.displayName;
                ci.kind = kind;
                ci.boost = boost;
                candidates.push_back(std::move(ci));
            }
        }
    };
    addList(lang.controlKeywords, "keyword", 15);
    addList(lang.keywords, "keyword", 12);
    addList(lang.types, "type", 10);
    addList(lang.constants, "const", 8);

    // 3. 邻近文档标识符采集
    collectDocumentWords(state_.doc, li.number, prefix, seen, candidates);

    // 4. CM6 FuzzyMatcher 过滤与排序（优先匹配 filterText，同分按 preselect > sortText > label）
    std::vector<size_t> matchedRanges;
    for (auto& item : candidates) {
        int score = 0;
        const std::string& matchTarget = item.filterText.empty() ? item.label : item.filterText;
        if (fuzzyMatch(prefix, matchTarget, score, matchedRanges)) {
            if (!item.filterText.empty()) {
                // filterText 与 label 不同步时重新匹配 label 获取高亮区间，避免高亮下标越界
                int ignoredScore = 0;
                std::vector<size_t> labelRanges;
                if (fuzzyMatch(prefix, item.label, ignoredScore, labelRanges)) {
                    matchedRanges = std::move(labelRanges);
                } else {
                    matchedRanges.clear();
                }
            }
            const int totalScore = score + item.boost + (item.preselect ? 500 : 0);
            scored.push_back(ScoredCompletion{ std::move(item), totalScore, matchedRanges });
        }
    }

    std::stable_sort(scored.begin(), scored.end(), [](const ScoredCompletion& a, const ScoredCompletion& b) {
        if (a.score != b.score) return a.score > b.score;
        const std::string& sa = a.item.sortText.empty() ? a.item.label : a.item.sortText;
        const std::string& sb = b.item.sortText.empty() ? b.item.label : b.item.sortText;
        if (sa != sb) return sa < sb;
        return a.item.label < b.item.label;
    });
    if (scored.size() > maxResults) scored.resize(maxResults);
    return scored;
}

PagedFileAdapter::PagedFileAdapter(uint64_t totalBytes, ChunkReader reader, size_t pageBytes) {
    reset(totalBytes, std::move(reader), pageBytes);
}

void PagedFileAdapter::reset(uint64_t totalBytes, ChunkReader reader, size_t pageBytes) {
    totalBytes_ = totalBytes;
    reader_ = std::move(reader);
    pageBytes_ = std::max<size_t>(4096u, pageBytes);
    lineOffsets_.assign(1, 0);
    indexedEnd_ = 0;
}

void PagedFileAdapter::indexUpToLine(size_t targetOneBasedLine) {
    if (!reader_ || indexedEnd_ >= totalBytes_) return;
    while (lineOffsets_.size() <= targetOneBasedLine && indexedEnd_ < totalBytes_) {
        const size_t toRead = static_cast<size_t>(std::min<uint64_t>(pageBytes_, totalBytes_ - indexedEnd_));
        const std::string chunk = reader_(indexedEnd_, toRead);
        if (chunk.empty()) break;
        for (size_t i = 0; i < chunk.size(); ++i) {
            if (chunk[i] == '\n') lineOffsets_.push_back(indexedEnd_ + i + 1);
        }
        indexedEnd_ += chunk.size();
    }
}

std::string PagedFileAdapter::readLineWindow(size_t startOneBasedLine, size_t lineCount, size_t* outActualStart) {
    if (startOneBasedLine < 1) startOneBasedLine = 1;
    if (lineCount == 0 || !reader_ || totalBytes_ == 0) {
        if (outActualStart) *outActualStart = 1;
        return {};
    }
    const size_t endLine = startOneBasedLine + lineCount;
    indexUpToLine(endLine);

    const size_t maxStart = lineOffsets_.empty() ? 1 : lineOffsets_.size();
    const size_t actualStart = std::min(startOneBasedLine, maxStart);
    if (outActualStart) *outActualStart = actualStart;

    const uint64_t beginOff = lineOffsets_[actualStart - 1];
    uint64_t endOff = totalBytes_;
    const size_t endIdx = (actualStart - 1) + lineCount;
    if (endIdx < lineOffsets_.size()) endOff = lineOffsets_[endIdx];
    else endOff = indexedEnd_;

    if (endOff <= beginOff) return {};
    return reader_(beginOff, static_cast<size_t>(endOff - beginOff));
}

}  // namespace el::editor
