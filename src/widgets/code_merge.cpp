// 三路代码合并组件：Local（只读） | Result（可编辑结果） | Remote（只读）。
// 采用基于 ChangeDesc 位置追踪的增量局部事务裁决：保留全部手工修改并支持 Ctrl+Z 撤销。
#include "el/widgets/code_editor.h"

#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"
#include "code_editor_internal.h"
#include "utf.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace el::ui {

namespace detail {

enum class MergeChoice : uint8_t { Unresolved = 0, AcceptLeft = 1, AcceptRight = 2, AcceptBoth = 3 };

struct ConflictLocation {
    size_t hunkIdx = 0;
    size_t localLine = 1;
    size_t remoteLine = 1;
};

struct TrackedHunkSpan {
    size_t from = 0;  // resultModel 中的字节起点
    size_t to = 0;    // resultModel 中的字节终点（非最后一块时包含末尾换行符）
};

struct CodeMergeState {
    uint64_t inputHash = 0;
    editor::MergeResult merge;
    std::vector<MergeChoice> choices;
    std::vector<TrackedHunkSpan> spans;
    std::vector<ConflictLocation> conflicts;
    int activeConflict = 0;
    bool suppressingNotify = false;
    bool applyingResolve = false;

    std::shared_ptr<editor::EditorModel> localModel;
    std::shared_ptr<editor::EditorModel> resultModel;
    std::shared_ptr<editor::EditorModel> remoteModel;
    std::shared_ptr<CodeEditorController> localCtrl = CodeEditorController::create();
    std::shared_ptr<CodeEditorController> resultCtrl = CodeEditorController::create();
    std::shared_ptr<CodeEditorController> remoteCtrl = CodeEditorController::create();
    std::shared_ptr<EditorViewSession> localSession = EditorViewSession::create();
    std::shared_ptr<EditorViewSession> resultSession = EditorViewSession::create();
    std::shared_ptr<EditorViewSession> remoteSession = EditorViewSession::create();
    bool syncingScroll = false;

    std::function<void(std::wstring)> onResultChange;
    std::function<void()> onStateChanged;

    std::vector<std::string> linesForHunk(size_t idx, MergeChoice ch) const {
        const auto& h = merge.hunks[idx];
        if (h.kind != editor::MergeHunkKind::Conflict) return h.resolvedLines;
        switch (ch) {
            case MergeChoice::AcceptLeft:
                return h.localLines;
            case MergeChoice::AcceptRight:
                return h.remoteLines;
            case MergeChoice::AcceptBoth: {
                std::vector<std::string> both = h.localLines;
                both.insert(both.end(), h.remoteLines.begin(), h.remoteLines.end());
                return both;
            }
            case MergeChoice::Unresolved:
            default:
                return h.resolvedLines;
        }
    }

    static std::string serializeHunkLines(const std::vector<std::string>& lines, bool appendTrailingNewline) {
        std::string out;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i > 0) out.push_back('\n');
            out += lines[i];
        }
        if (appendTrailingNewline && !lines.empty()) {
            out.push_back('\n');
        }
        return out;
    }

    static editor::RangeSet lineDecorations(const editor::Text& doc,
                                            const std::vector<std::pair<size_t, uint32_t>>& marks) {
        std::vector<editor::DecorationRange> out;
        const size_t n = doc.lines();
        for (const auto& [ln, col] : marks) {
            if (ln == 0 || ln > n) continue;
            const auto li = doc.line(ln);
            out.push_back(editor::DecorationRange{ li.from, li.from, editor::Decoration::line(col) });
        }
        return editor::RangeSet::of(std::move(out), true);
    }

    void refreshResultDecorations() {
        if (!resultModel) return;
        const auto& doc = resultModel->doc();
        const size_t docLen = doc.length();
        std::vector<std::pair<size_t, uint32_t>> resMarks;
        for (const auto& cl : conflicts) {
            if (cl.hunkIdx >= spans.size()) continue;
            const auto& sp = spans[cl.hunkIdx];
            const size_t clampedFrom = std::min(sp.from, docLen);
            const size_t clampedTo = std::min(std::max(sp.from, sp.to), docLen);
            const size_t firstLn = doc.lineAt(clampedFrom).number;
            size_t lastLn = firstLn;
            if (clampedTo > clampedFrom) {
                const size_t endProbe = clampedTo - 1;
                lastLn = doc.lineAt(endProbe).number;
            }
            const uint32_t rc = (choices[cl.hunkIdx] == MergeChoice::Unresolved) ? 0x33EF4444u : 0x2422C55Eu;
            for (size_t ln = firstLn; ln <= lastLn; ++ln) resMarks.emplace_back(ln, rc);
        }
        resultModel->setCustomDecorations(lineDecorations(doc, resMarks));
    }

    static bool sliceHasConflictMarker(const editor::Text& doc, size_t from, size_t to) {
        const size_t docLen = doc.length();
        const size_t f = std::min(from, docLen);
        const size_t t = std::min(std::max(f, to), docLen);
        if (t <= f) return false;
        const size_t firstLn = doc.lineAt(f).number;
        const size_t lastLn = doc.lineAt(t - 1).number;
        for (size_t ln = firstLn; ln <= lastLn; ++ln) {
            const std::string text = doc.line(ln).text;
            if (text.rfind("<<<<<<<", 0) == 0 || text == "=======" || text.rfind(">>>>>>>", 0) == 0) {
                return true;
            }
        }
        return false;
    }

    void onResultModelChanged(const editor::ChangeDesc* desc) {
        if (!resultModel) return;
        const auto& doc = resultModel->doc();
        const size_t docLen = doc.length();
        bool choiceStateChanged = false;
        if (desc && !applyingResolve && !spans.empty()) {
            // 维护单调切分点 cuts[0..N] 保证相邻 hunk 永不重叠；空区间处的纯插入（如 Ctrl+Z 撤销空采纳）由空冲突块吸收
            const size_t n = spans.size();
            std::vector<size_t> cuts(n + 1, 0);
            cuts[0] = 0;
            for (size_t i = 1; i < n; ++i) cuts[i] = spans[i].from;
            cuts[n] = docLen;

            std::vector<size_t> newCuts(n + 1, 0);
            newCuts[0] = 0;
            newCuts[n] = docLen;
            for (size_t i = 1; i < n; ++i) {
                const bool prevEmpty = (spans[i - 1].from == spans[i - 1].to);
                const size_t mapped = desc->mapPos(cuts[i], prevEmpty ? 1 : -1);
                newCuts[i] = std::clamp(mapped, newCuts[i - 1], docLen);
            }
            for (size_t i = 0; i < n; ++i) {
                spans[i].from = newCuts[i];
                spans[i].to = newCuts[i + 1];
            }
            for (const auto& cl : conflicts) {
                if (cl.hunkIdx >= spans.size() || cl.hunkIdx >= choices.size()) continue;
                const bool hasMark = sliceHasConflictMarker(doc, spans[cl.hunkIdx].from, spans[cl.hunkIdx].to);
                if (hasMark && choices[cl.hunkIdx] != MergeChoice::Unresolved) {
                    choices[cl.hunkIdx] = MergeChoice::Unresolved;
                    choiceStateChanged = true;
                } else if (!hasMark && choices[cl.hunkIdx] == MergeChoice::Unresolved) {
                    choices[cl.hunkIdx] = MergeChoice::AcceptBoth;
                    choiceStateChanged = true;
                }
            }
            refreshResultDecorations();
        }
        if (choiceStateChanged && onStateChanged) onStateChanged();
        if (!suppressingNotify && onResultChange) {
            onResultChange(resultModel->textWide());
        }
    }

    void buildInitialResult() {
        std::string resText;
        std::vector<std::pair<size_t, uint32_t>> localMarks, remoteMarks;
        conflicts.clear();
        spans.assign(merge.hunks.size(), TrackedHunkSpan{});

        // 为每个块分配连续半开字节区间 [from, to)；非末尾非空块包含末尾 '\n'，确保空块置换也无残留空行
        for (size_t i = 0; i < merge.hunks.size(); ++i) {
            const auto& h = merge.hunks[i];
            const auto chosen = linesForHunk(i, choices[i]);
            const bool hasFollowing = (i + 1 < merge.hunks.size());
            const size_t startOff = resText.size();
            resText += serializeHunkLines(chosen, hasFollowing);
            spans[i] = TrackedHunkSpan{ startOff, resText.size() };

            if (h.kind == editor::MergeHunkKind::LocalChange || h.kind == editor::MergeHunkKind::Conflict) {
                const uint32_t c = (h.kind == editor::MergeHunkKind::Conflict) ? 0x2EEB7B34u : 0x263B82F6u;
                for (size_t ln = h.localFrom; ln < h.localTo; ++ln) localMarks.emplace_back(ln, c);
            }
            if (h.kind == editor::MergeHunkKind::RemoteChange || h.kind == editor::MergeHunkKind::Conflict) {
                const uint32_t c = (h.kind == editor::MergeHunkKind::Conflict) ? 0x2EEB7B34u : 0x2622C55Eu;
                for (size_t ln = h.remoteFrom; ln < h.remoteTo; ++ln) remoteMarks.emplace_back(ln, c);
            }
            if (h.kind == editor::MergeHunkKind::Conflict) {
                conflicts.push_back(ConflictLocation{ i, h.localFrom, h.remoteFrom });
            }
        }
        // 若末尾块为空但前一块带了尾换行，保持区间自洽不截断，直接写入结果模型
        suppressingNotify = true;
        applyingResolve = true;
        resultModel->setText(resText);
        localModel->setCustomDecorations(lineDecorations(localModel->doc(), localMarks));
        remoteModel->setCustomDecorations(lineDecorations(remoteModel->doc(), remoteMarks));
        refreshResultDecorations();
        applyingResolve = false;
        suppressingNotify = false;
        if (onResultChange) onResultChange(el::detail::utf8ToWide(resText));
    }

    void resetInputs(std::wstring_view baseW, std::wstring_view localW, std::wstring_view remoteW,
                     std::string_view lang) {
        const std::string baseUtf8 = el::detail::wideToUtf8(baseW);
        const std::string localUtf8 = el::detail::wideToUtf8(localW);
        const std::string remoteUtf8 = el::detail::wideToUtf8(remoteW);

        editor::EditorConfig roCfg;
        roCfg.language = std::string(lang);
        roCfg.readOnly = true;

        editor::EditorConfig rwCfg;
        rwCfg.language = std::string(lang);
        rwCfg.readOnly = false;

        localModel = std::make_shared<editor::EditorModel>(localUtf8, roCfg);
        remoteModel = std::make_shared<editor::EditorModel>(remoteUtf8, roCfg);
        resultModel = std::make_shared<editor::EditorModel>("", rwCfg);

        merge = editor::computeMerge3Way(baseUtf8, localUtf8, remoteUtf8);
        choices.assign(merge.hunks.size(), MergeChoice::Unresolved);
        activeConflict = 0;
        buildInitialResult();
    }

    size_t unresolvedCount() const {
        size_t cnt = 0;
        for (const auto& c : conflicts) {
            if (choices[c.hunkIdx] == MergeChoice::Unresolved) ++cnt;
        }
        return cnt;
    }

    bool hasConflictMarkers() const {
        if (!resultModel) return false;
        const auto& doc = resultModel->doc();
        const size_t total = doc.lines();
        for (size_t ln = 1; ln <= total; ++ln) {
            const std::string text = doc.line(ln).text;
            if (text.rfind("<<<<<<<", 0) == 0 || text == "=======" || text.rfind(">>>>>>>", 0) == 0) {
                return true;
            }
        }
        return false;
    }

    void jumpToConflict(int idx) {
        if (conflicts.empty() || !resultModel) return;
        const int n = static_cast<int>(conflicts.size());
        activeConflict = ((idx % n) + n) % n;
        const auto& cl = conflicts[static_cast<size_t>(activeConflict)];
        const size_t docLen = resultModel->doc().length();
        const size_t off = (cl.hunkIdx < spans.size()) ? std::min(spans[cl.hunkIdx].from, docLen) : 0;
        const size_t resLine = resultModel->doc().lineAt(off).number;
        // 跳转到冲突点时分别定位三栏对应行号，避免三栏滚动同步用 Remote 覆盖 Local/Result
        syncingScroll = true;
        localCtrl->flashLine(cl.localLine);
        resultCtrl->flashLine(resLine);
        remoteCtrl->flashLine(cl.remoteLine);
        syncingScroll = false;
        if (onStateChanged) onStateChanged();
    }

    // 仅针对目标冲突块集合构造局部单事务替换，不触碰文档其余手工修改区域
    void applyChoicesIncremental(const std::vector<size_t>& targetHunks, MergeChoice ch) {
        if (targetHunks.empty() || !resultModel) return;
        const size_t docLen = resultModel->doc().length();
        std::vector<size_t> sorted = targetHunks;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

        editor::TransactionSpec tr;
        tr.addToHistory = true;
        tr.userEvent = "merge.resolve";
        struct PendingSpanDelta {
            size_t hunkIdx = 0;
            size_t oldLen = 0;
            size_t newLen = 0;
        };
        std::vector<PendingSpanDelta> deltas;

        for (size_t hi : sorted) {
            if (hi >= merge.hunks.size() || hi >= spans.size()) continue;
            const auto& sp = spans[hi];
            const size_t from = std::min(sp.from, docLen);
            const size_t to = std::min(std::max(from, sp.to), docLen);
            const bool hasFollowing = (hi + 1 < merge.hunks.size());
            const std::string rep = serializeHunkLines(linesForHunk(hi, ch), hasFollowing);
            tr.changes.push_back(editor::ChangeSpec{ from, to, rep });
            deltas.push_back(PendingSpanDelta{ hi, to - from, rep.size() });
            choices[hi] = ch;
        }
        if (tr.changes.empty()) return;

        // 同步更新全部块的追踪区间，待 spans 与装饰一致后再统一发出结果通知
        suppressingNotify = true;
        applyingResolve = true;
        resultModel->dispatch(tr);
        int64_t cumulativeShift = 0;
        size_t dCursor = 0;
        for (size_t i = 0; i < spans.size(); ++i) {
            spans[i].from = static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(spans[i].from) + cumulativeShift));
            if (dCursor < deltas.size() && deltas[dCursor].hunkIdx == i) {
                spans[i].to = spans[i].from + deltas[dCursor].newLen;
                cumulativeShift += static_cast<int64_t>(deltas[dCursor].newLen) -
                                   static_cast<int64_t>(deltas[dCursor].oldLen);
                ++dCursor;
            } else {
                spans[i].to = static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(spans[i].to) + cumulativeShift));
            }
        }
        refreshResultDecorations();
        applyingResolve = false;
        suppressingNotify = false;
        if (onResultChange) onResultChange(resultModel->textWide());
        if (onStateChanged) onStateChanged();
    }

    void resolveActive(MergeChoice ch) {
        if (conflicts.empty()) return;
        const size_t idx = static_cast<size_t>(
            std::clamp(activeConflict, 0, static_cast<int>(conflicts.size()) - 1));
        applyChoicesIncremental({ conflicts[idx].hunkIdx }, ch);
    }

    void resolveAll(MergeChoice ch) {
        std::vector<size_t> ids;
        ids.reserve(conflicts.size());
        for (const auto& cl : conflicts) {
            if (choices[cl.hunkIdx] == MergeChoice::Unresolved) ids.push_back(cl.hunkIdx);
        }
        if (ids.empty()) {
            for (const auto& cl : conflicts) ids.push_back(cl.hunkIdx);
        }
        applyChoicesIncremental(ids, ch);
    }
};

}  // namespace detail

size_t CodeMergeController::totalConflicts() const {
    auto st = state_.lock();
    return st ? st->conflicts.size() : 0;
}

size_t CodeMergeController::unresolvedConflicts() const {
    auto st = state_.lock();
    return st ? st->unresolvedCount() : 0;
}

bool CodeMergeController::hasConflictMarkers() const {
    auto st = state_.lock();
    return st ? st->hasConflictMarkers() : false;
}

std::wstring CodeMergeController::resultText() const {
    auto st = state_.lock();
    return (st && st->resultModel) ? st->resultModel->textWide() : std::wstring{};
}

void CodeMergeController::jumpToNextConflict() {
    auto st = state_.lock();
    if (st) st->jumpToConflict(st->activeConflict + 1);
}

void CodeMergeController::jumpToPrevConflict() {
    auto st = state_.lock();
    if (st) st->jumpToConflict(st->activeConflict - 1);
}

void CodeMergeController::resolveAllLeft() {
    auto st = state_.lock();
    if (st) st->resolveAll(detail::MergeChoice::AcceptLeft);
}

void CodeMergeController::resolveAllRight() {
    auto st = state_.lock();
    if (st) st->resolveAll(detail::MergeChoice::AcceptRight);
}

namespace {

uint64_t fnvStr(uint64_t h, std::wstring_view s) {
    for (wchar_t c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h ^ 0x9e3779b97f4a7c15ull;
}

void emitPaneHeader(std::wstring_view title, Color bg, Color border) {
    Row(Mod().fixedHeight(28.f).fillMaxWidth().padding(10.f, 0.f).background(bg).alignItems(Align::Center), [&] {
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = Tok::number(Tk::kFontSizeXs);
        f.weight = 600;
        Text(TextProps{ .content = title, .color = Tk::kColorTextPrimary, .ellipsis = true, .wrap = false, .fontSpec = &f });
    });
    Box(Mod().fixedHeight(1.f).fillMaxWidth().background(border));
}

}  // namespace

void CodeMergeView(const CodeMergeProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<detail::CodeMergeState>>(0, [] {
        return std::make_shared<detail::CodeMergeState>();
    });
    auto rev = UseState<uint64_t>(0);
    (void)rev.get();

    const std::string langUtf8 = props.language ? el::detail::wideToUtf8(props.language) : std::string("cpp");
    uint64_t h = 14695981039346656037ull;
    h = fnvStr(h, props.baseText);
    h = fnvStr(h, props.localText);
    h = fnvStr(h, props.remoteText);
    for (unsigned char c : langUtf8) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }

    st->onResultChange = props.onResultChange;
    st->onStateChanged = [rev]() mutable { rev.set(rev.peek() + 1); };
    if (st->inputHash != h || !st->localModel) {
        st->inputHash = h;
        st->resetInputs(props.baseText, props.localText, props.remoteText, langUtf8);
    }
    if (props.controller) {
        props.controller->bindState(st);
    }

    // 绑定结果模型变更监听器，实时映射各冲突块在手工编辑后的字节区间
    UseEffectCleanup(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(st->resultModel.get())),
                     [st]() -> std::function<void()> {
                         auto model = st->resultModel;
                         if (!model) return {};
                         std::weak_ptr<detail::CodeMergeState> weak = st;
                         const uint64_t tok = model->addChangeListener(
                             [weak](const editor::EditorModel&, const editor::ChangeDesc* desc) {
                                 if (auto s = weak.lock()) s->onResultModelChanged(desc);
                             });
                         return [model, tok]() { model->removeChangeListener(tok); };
                     });

    // 绑定三栏垂直滚动实时联动
    auto bindSync = [st](const std::shared_ptr<EditorViewSession>& src,
                         const std::shared_ptr<EditorViewSession>& dstA,
                         const std::shared_ptr<EditorViewSession>& dstB) {
        if (auto sSt = src ? src->state() : nullptr) {
            std::weak_ptr<detail::CodeMergeState> weak = st;
            sSt->onScrollYChangedInternal = [weak, dstA, dstB](float y) {
                auto s = weak.lock();
                if (!s || s->syncingScroll) return;
                s->syncingScroll = true;
                auto apply = [y](const std::shared_ptr<EditorViewSession>& dst) {
                    if (auto dSt = dst ? dst->state() : nullptr) {
                        const float maxY = std::max(
                            0.f, dSt->heightMap.totalHeight() + detail::kEditorPadY * 2.f - dSt->lastCodeArea.h);
                        dSt->scrollY = std::clamp(y, 0.f, maxY);
                    }
                };
                apply(dstA);
                apply(dstB);
                s->syncingScroll = false;
                requestRedraw();
            };
        }
    };
    bindSync(st->localSession, st->resultSession, st->remoteSession);
    bindSync(st->resultSession, st->localSession, st->remoteSession);
    bindSync(st->remoteSession, st->localSession, st->resultSession);

    const Color borderCol = Tok::color(Tk::kColorBorderBase);
    const Color barBg = Tok::color(Tk::kColorBgCard);
    const size_t totalConf = st->conflicts.size();
    const size_t remConf = st->unresolvedCount();
    const auto& loc = locale();

    Modifier rootMod = std::move(m).clipContent();
    if (props.framed) rootMod.border(borderCol, 1.f).radius(Tok::number(Tk::kRadiusMd));

    Column(std::move(rootMod), [&] {
        // 顶部合并操作栏：冲突计数 + 上/下冲突导航 + 局部增量采纳左侧/右侧/双方 + 宿主扩展插槽
        if (props.showToolbar) {
            Row(Mod().fixedHeight(36.f).fillMaxWidth().background(barBg).padding(10.f, 0.f)
                     .alignItems(Align::Center).gapSize(6.f),
                [&] {
                    FontSpec tf = Tok::font(Tk::kFontBase);
                    tf.size = Tok::number(Tk::kFontSizeXs);
                    tf.weight = 600;
                    const std::wstring remW = std::to_wstring(remConf);
                    const std::wstring totW = std::to_wstring(totalConf);
                    const std::wstring statusStr =
                        totalConf == 0 ? loc.mergeNoConflicts
                                       : (remConf == 0 ? loc.mergeAllResolved
                                                       : localeFormat(loc.mergeUnresolved, { remW, totW }));
                    Text(TextProps{ .content = statusStr,
                                    .color = remConf > 0 ? Tk::kColorWarning : Tk::kColorSuccess,
                                    .fontSpec = &tf });
                    Box(Mod().growWeight(1.f));
                    Button(ButtonProps{
                        .label = loc.mergePrevConflict,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->jumpToConflict(st->activeConflict - 1); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeNextConflict,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->jumpToConflict(st->activeConflict + 1); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeAcceptLeft,
                        .type = ButtonType::Primary,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->resolveActive(detail::MergeChoice::AcceptLeft); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeAcceptRight,
                        .type = ButtonType::Primary,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->resolveActive(detail::MergeChoice::AcceptRight); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeAcceptBoth,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->resolveActive(detail::MergeChoice::AcceptBoth); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeAllLeft,
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->resolveAll(detail::MergeChoice::AcceptLeft); },
                    });
                    Button(ButtonProps{
                        .label = loc.mergeAllRight,
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = totalConf == 0,
                        .onClick = [st]() { st->resolveAll(detail::MergeChoice::AcceptRight); },
                    });
                    if (props.toolbarTrailingSlot) props.toolbarTrailingSlot();
                });
            Box(Mod().fixedHeight(1.f).fillMaxWidth().background(borderCol));
        }

        // 三栏编辑区：Local | Result | Remote
        Row(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
            Column(Mod().growWeight(1.f).fillMaxHeight().clipContent(), [&] {
                emitPaneHeader(props.localTitle ? props.localTitle : L"Local", barBg, borderCol);
                CodeEditor(CodeEditorProps{
                    .model = st->localModel,
                    .language = props.language,
                    .fontFamily = props.fontFamily,
                    .fontSize = props.fontSize,
                    .lineHeight = props.lineHeight,
                    .framed = false,
                    .readOnly = true,
                    .showLineNumbers = props.showLineNumbers,
                    .showFoldGutter = false,
                    .tabSize = props.tabSize,
                    .theme = props.theme,
                    .controller = st->localCtrl,
                    .session = st->localSession,
                }, Mod().growWeight(1.f).fillMaxWidth());
            });
            Box(Mod().fixedWidth(1.f).fillMaxHeight().background(borderCol));

            Column(Mod().growWeight(1.1f).fillMaxHeight().clipContent(), [&] {
                emitPaneHeader(props.resultTitle ? props.resultTitle : L"Result", barBg, borderCol);
                CodeEditor(CodeEditorProps{
                    .model = st->resultModel,
                    .language = props.language,
                    .fontFamily = props.fontFamily,
                    .fontSize = props.fontSize,
                    .lineHeight = props.lineHeight,
                    .framed = false,
                    .readOnly = false,
                    .showLineNumbers = props.showLineNumbers,
                    .showFoldGutter = false,
                    .tabSize = props.tabSize,
                    .theme = props.theme,
                    .controller = st->resultCtrl,
                    .session = st->resultSession,
                }, Mod().growWeight(1.f).fillMaxWidth());
            });
            Box(Mod().fixedWidth(1.f).fillMaxHeight().background(borderCol));

            Column(Mod().growWeight(1.f).fillMaxHeight().clipContent(), [&] {
                emitPaneHeader(props.remoteTitle ? props.remoteTitle : L"Remote", barBg, borderCol);
                CodeEditor(CodeEditorProps{
                    .model = st->remoteModel,
                    .language = props.language,
                    .fontFamily = props.fontFamily,
                    .fontSize = props.fontSize,
                    .lineHeight = props.lineHeight,
                    .framed = false,
                    .readOnly = true,
                    .showLineNumbers = props.showLineNumbers,
                    .showFoldGutter = false,
                    .tabSize = props.tabSize,
                    .theme = props.theme,
                    .controller = st->remoteCtrl,
                    .session = st->remoteSession,
                }, Mod().growWeight(1.f).fillMaxWidth());
            });
        });
    });
}

}  // namespace el::ui
