// CodeEditor 键盘事件与快捷键路由（独立编译单元，保持排版模块精简）。
#include "code_editor_internal.h"

#include "utf.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace el::ui {
namespace detail {

void applyColumnBoxSelection(CodeEditorViewState& st, size_t anchorLine, int anchorCol, size_t headLine, int headCol) {
    if (!st.model) return;
    constexpr size_t kMaxColumnLines = 500;
    const size_t total = std::max<size_t>(1, st.model->lineCount());
    anchorLine = std::clamp<size_t>(anchorLine, 1, total);
    headLine = std::clamp<size_t>(headLine, 1, total);
    // 对称裁切跨度，确保 st.colHeadLine 始终与真实选区活动边缘行保持同步
    if (headLine >= anchorLine) {
        headLine = std::min(headLine, anchorLine + kMaxColumnLines - 1);
    } else {
        const size_t minLine = anchorLine > (kMaxColumnLines - 1) ? anchorLine - (kMaxColumnLines - 1) : 1;
        headLine = std::max(headLine, minLine);
    }
    anchorCol = std::max(0, anchorCol);
    headCol = std::max(0, headCol);
    st.colAnchorLine = anchorLine;
    st.colAnchorCol = anchorCol;
    st.colHeadLine = headLine;
    st.colHeadCol = headCol;
    st.colBlockActive = true;

    const size_t sLine = std::min(anchorLine, headLine);
    const size_t eLine = std::max(anchorLine, headLine);
    const int sCol = std::min(anchorCol, headCol);
    const int eCol = std::max(anchorCol, headCol);
    const bool reverseCols = anchorCol > headCol;
    std::vector<editor::SelectionRange> colRanges;
    colRanges.reserve(eLine - sLine + 1);
    for (size_t ln = sLine; ln <= eLine; ++ln) {
        const auto li = st.model->line(ln);
        const size_t fromB = st.model->doc().clampBoundary(li.from + byteOffsetForVisualCol(li.text, sCol, st.tabSize));
        const size_t toB = st.model->doc().clampBoundary(li.from + byteOffsetForVisualCol(li.text, eCol, st.tabSize));
        colRanges.push_back(editor::SelectionRange{ reverseCols ? toB : fromB, reverseCols ? fromB : toB });
    }
    if (colRanges.empty()) return;
    const size_t mainIdx = (headLine >= anchorLine) ? (colRanges.size() - 1) : 0;
    editor::TransactionSpec tr;
    tr.selection = editor::EditorSelection::create(std::move(colRanges), mainIdx);
    tr.addToHistory = false;
    st.model->dispatch(tr);
}

bool setEditorColumnSelectionMode(CodeEditorViewState& st, bool enabled, bool notify) {
    if (st.columnSelectionMode == enabled) return false;
    st.columnSelectionMode = enabled;
    st.colBlockActive = false;
    if (notify && st.onColumnSelectionModeChanged) {
        auto cb = st.onColumnSelectionModeChanged;
        cb(enabled);
    }
    requestRedraw();
    return true;
}

bool handleCodeEditorKeyDown(const std::shared_ptr<CodeEditorViewState>& st, float baseFontSize, Event& e) {
    // IME 组合输入进行中时不抢占方向键/回车/Esc/退格，交由系统输入法处理候选词
    if (!st->composition.empty()) return false;

    if (st->acOpen && !st->acItems.empty()) {
        if (e.vk == Key::kDown && !e.alt && !e.ctrl) {
            st->acSelected = (st->acSelected + 1) % static_cast<int>(st->acItems.size());
            requestCompose();
            e.stop();
            return true;
        }
        if (e.vk == Key::kUp && !e.alt && !e.ctrl) {
            const int n = static_cast<int>(st->acItems.size());
            st->acSelected = (st->acSelected - 1 + n) % n;
            requestCompose();
            e.stop();
            return true;
        }
        if ((e.vk == Key::kEnter || e.vk == Key::kTab) && !e.ctrl && !e.alt) {
            commitAutocomplete(*st);
            e.stop();
            return true;
        }
        if (e.vk == Key::kEscape) {
            st->acOpen = false;
            st->acItems.clear();
            requestCompose();
            e.stop();
            return true;
        }
    }

    // 宿主前置按键拦截：允许上层按自身键位表无冲突接管 Ctrl+R / Ctrl+D / Ctrl+Y / Alt+J 等编辑键位
    if (st->onKeyDown) {
        std::shared_ptr<CodeEditorController> bound = st->boundController.lock();
        CodeEditorController tempCtrl;
        CodeEditorController* ctrl = bound.get();
        if (!ctrl) {
            tempCtrl.bindView(st);
            ctrl = &tempCtrl;
        }
        if (st->onKeyDown(e, *ctrl)) {
            e.stop();
            return true;
        }
    }

    if (e.vk == Key::kEscape) {
        if (st->snippetActive) {
            st->snippetActive = false;
            st->snippetStops.clear();
            e.stop();
            return true;
        }
        if (st->model->selection().size() > 1) {
            st->colBlockActive = false;
            editor::TransactionSpec tr;
            tr.selection = st->model->selection().asSingle();
            tr.addToHistory = false;
            st->model->dispatch(tr);
            requestRedraw();
            e.stop();
            return true;
        }
        if (st->searchOpen || st->gotoLineOpen) {
            st->searchOpen = false;
            st->replaceOpen = false;
            st->gotoLineOpen = false;
            requestCompose();
            requestRedraw();
            e.stop();
            return true;
        }
        return false;
    }

    const int pageLines = std::max(1, static_cast<int>(std::floor(st->lastCodeArea.h / st->lineHeight)) - 1);

    if (e.ctrl && e.alt && !e.shift && e.vk == Key::kL) {
        if (!st->readOnly && hasActiveDocumentFormatter(*st)) {
            if (st->acOpen) {
                st->acOpen = false;
                st->acItems.clear();
                requestCompose();
            }
            formatCodeEditorDocument(*st);
            e.stop();
            return true;
        }
        return false;
    }

    if (e.ctrl && !e.alt) {
        if (st->acOpen && e.vk != Key::kSpace && e.vk != Key::kCtrl && e.vk != Key::kLCtrl && e.vk != Key::kRCtrl) {
            st->acOpen = false;
            st->acItems.clear();
            requestCompose();
        }
        auto runCtrlCmd = [&](editor::EditorCommand cmd, bool keepCaretVisible) {
            st->colBlockActive = false;
            st->model->executeCommand(cmd);
            if (keepCaretVisible) ensurePrimaryCaretVisible(*st);
            requestRedraw();
            e.stop();
            return true;
        };
        if (e.vk == Key::kF && st->enableSearch) {
            st->searchOpen = true;
            st->replaceOpen = false;
            st->pendingSearchFocus = true;
            const auto& main = st->model->selection().main();
            if (!main.empty() && main.to() - main.from() <= 128) {
                const std::string picked = st->model->doc().sliceString(main.from(), main.to());
                if (picked.find('\n') == std::string::npos) st->searchQueryWide = el::detail::utf8ToWide(picked);
            }
            refreshSearchResults(*st, false);
            requestCompose();
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kH && st->enableSearch) {
            st->searchOpen = true;
            st->replaceOpen = !st->readOnly;
            st->pendingSearchFocus = true;
            refreshSearchResults(*st, false);
            requestCompose();
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kG) {
            st->gotoLineOpen = true;
            st->pendingGotoFocus = true;
            st->gotoLineWide = std::to_wstring(st->model->lineAt(st->model->selection().main().head).number);
            requestCompose();
            e.stop();
            return true;
        }
        if (e.vk == Key::kSpace && st->enableAutocomplete) {
            syncEditorImePosition(*st);
            triggerAutocomplete(*st, true);
            e.stop();
            return true;
        }
        if (e.vk == Key::kS) {
            st->model->triggerSave();
            e.stop();
            return true;
        }
        if (e.vk == Key::kC) {
            const std::string copied = st->model->selectedTextUtf8(true);
            platform().setClipboardText(el::detail::utf8ToWide(copied));
            if (st->onCopyText && !copied.empty()) st->onCopyText(copied);
            e.stop();
            return true;
        }
        if (e.vk == Key::kX) {
            const std::string cut = st->model->cutSelectedTextUtf8(true);
            platform().setClipboardText(el::detail::utf8ToWide(cut));
            if (st->onCopyText && !cut.empty()) st->onCopyText(cut);
            ensurePrimaryCaretVisible(*st);
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kV) {
            const std::wstring clip = platform().clipboardText();
            if (!clip.empty() && !st->readOnly) {
                st->colBlockActive = false;
                st->model->pasteText(el::detail::wideToUtf8(clip));
                ensurePrimaryCaretVisible(*st);
                restartCaretBlink(st);
                requestRedraw();
            }
            e.stop();
            return true;
        }
        if (e.vk == Key::kA) return runCtrlCmd(editor::EditorCommand::SelectAll, false);
        if (e.vk == Key::kZ) {
            return runCtrlCmd(e.shift ? editor::EditorCommand::Redo : editor::EditorCommand::Undo, true);
        }
        if (e.vk == Key::kY) return runCtrlCmd(editor::EditorCommand::Redo, true);
        if (e.vk == Key::kD) return runCtrlCmd(editor::EditorCommand::SelectNextOccurrence, true);
        if (e.vk == Key::kOemSlash) return runCtrlCmd(editor::EditorCommand::ToggleLineComment, false);
        if (e.vk == Key::kK && e.shift) return runCtrlCmd(editor::EditorCommand::DeleteLine, true);
        if (e.vk == Key::kOemBackslash && e.shift) return runCtrlCmd(editor::EditorCommand::JumpToMatchingBracket, true);
        if (e.vk == Key::kOemLBracket && e.shift) {
            st->model->foldAtLine(st->model->lineAt(st->model->selection().main().head).number);
            st->heightMapRev = 0;
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kOemRBracket && e.shift) {
            st->model->unfoldAtLine(st->model->lineAt(st->model->selection().main().head).number);
            st->heightMapRev = 0;
            requestRedraw();
            e.stop();
            return true;
        }
        if (e.vk == Key::kOemRBracket && !e.shift) return runCtrlCmd(editor::EditorCommand::IndentMore, false);
        if (e.vk == Key::kOemLBracket && !e.shift) return runCtrlCmd(editor::EditorCommand::IndentLess, false);
        if (e.vk == Key::kPlus || e.vk == Key::kMinus || e.vk == Key::k0) {
            const float delta = (e.vk == Key::kPlus) ? 1.f : (e.vk == Key::kMinus ? -1.f : 0.f);
            applyEditorZoom(*st, baseFontSize, delta, e.vk == Key::k0);
            e.stop();
            return true;
        }
    }

    if (e.alt && !e.ctrl && (e.vk == Key::kUp || e.vk == Key::kDown)) {
        const auto cmd = (e.vk == Key::kUp)
                             ? (e.shift ? editor::EditorCommand::CopyLineUp : editor::EditorCommand::MoveLineUp)
                             : (e.shift ? editor::EditorCommand::CopyLineDown : editor::EditorCommand::MoveLineDown);
        if (st->model->executeCommand(cmd)) {
            ensurePrimaryCaretVisible(*st);
            requestRedraw();
        }
        e.stop();
        return true;
    }

    // Alt+Shift+Insert：切换列选择模式（对齐 IDEA Block/Column Selection Mode）
    if (e.alt && e.shift && !e.ctrl && e.vk == Key::kInsert) {
        setEditorColumnSelectionMode(*st, !st->columnSelectionMode, true);
        e.stop();
        return true;
    }

    // 列选择模式下 Shift+方向键按矩形块扩展多光标选区
    if (st->columnSelectionMode && e.shift && !e.ctrl && !e.alt &&
        (e.vk == Key::kUp || e.vk == Key::kDown || e.vk == Key::kLeft || e.vk == Key::kRight)) {
        if (!st->colBlockActive || st->model->selection().size() == 1) {
            const auto& main = st->model->selection().main();
            const auto aLi = st->model->lineAt(main.anchor);
            const auto hLi = st->model->lineAt(main.head);
            const size_t aOff = main.anchor >= aLi.from ? std::min(main.anchor - aLi.from, aLi.text.size()) : 0;
            const size_t hOff = main.head >= hLi.from ? std::min(main.head - hLi.from, hLi.text.size()) : 0;
            st->colAnchorLine = aLi.number;
            st->colAnchorCol = advanceVisualColsInUtf8(std::string_view(aLi.text).substr(0, aOff), 0, st->tabSize);
            st->colHeadLine = hLi.number;
            st->colHeadCol = advanceVisualColsInUtf8(std::string_view(hLi.text).substr(0, hOff), 0, st->tabSize);
        }
        size_t nextLine = st->colHeadLine;
        int nextCol = st->colHeadCol;
        if (e.vk == Key::kUp && nextLine > 1) --nextLine;
        else if (e.vk == Key::kDown && nextLine < st->model->lineCount()) ++nextLine;
        else if (e.vk == Key::kLeft && nextCol > 0) --nextCol;
        else if (e.vk == Key::kRight) {
            // 列块矩形向右延伸时以块跨度内最宽行作为上限，允许跨越中间短行/空行
            const size_t lo = std::min(st->colAnchorLine, nextLine);
            const size_t hi = std::max(st->colAnchorLine, nextLine);
            int maxBlockCols = 0;
            for (size_t ln = lo; ln <= hi; ++ln) {
                maxBlockCols = std::max(maxBlockCols, advanceVisualColsInUtf8(st->model->line(ln).text, 0, st->tabSize));
            }
            if (nextCol < maxBlockCols) ++nextCol;
        }
        applyColumnBoxSelection(*st, st->colAnchorLine, st->colAnchorCol, nextLine, nextCol);
        ensurePrimaryCaretVisible(*st);
        restartCaretBlink(st);
        requestRedraw();
        e.stop();
        return true;
    }

    // 标准光标导航与编辑键（readOnly 下编辑/Tab 命令返回 false，放行 Tab 焦点导航）
    bool handled = false;
    auto runCmd = [&](editor::EditorCommand cmd) {
        st->colBlockActive = false;
        handled = st->model->executeCommand(cmd, pageLines);
    };

    switch (e.vk) {
        case Key::kLeft:
            if (e.ctrl) runCmd(e.shift ? editor::EditorCommand::SelectWordLeft : editor::EditorCommand::MoveWordLeft);
            else runCmd(e.shift ? editor::EditorCommand::SelectLeft : editor::EditorCommand::MoveLeft);
            break;
        case Key::kRight:
            if (e.ctrl) runCmd(e.shift ? editor::EditorCommand::SelectWordRight : editor::EditorCommand::MoveWordRight);
            else runCmd(e.shift ? editor::EditorCommand::SelectRight : editor::EditorCommand::MoveRight);
            break;
        case Key::kUp: runCmd(e.shift ? editor::EditorCommand::SelectUp : editor::EditorCommand::MoveUp); break;
        case Key::kDown: runCmd(e.shift ? editor::EditorCommand::SelectDown : editor::EditorCommand::MoveDown); break;
        case Key::kHome:
            if (e.ctrl) runCmd(e.shift ? editor::EditorCommand::SelectDocStart : editor::EditorCommand::MoveDocStart);
            else runCmd(e.shift ? editor::EditorCommand::SelectLineStart : editor::EditorCommand::MoveLineStart);
            break;
        case Key::kEnd:
            if (e.ctrl) runCmd(e.shift ? editor::EditorCommand::SelectDocEnd : editor::EditorCommand::MoveDocEnd);
            else runCmd(e.shift ? editor::EditorCommand::SelectLineEnd : editor::EditorCommand::MoveLineEnd);
            break;
        case Key::kPageUp: runCmd(e.shift ? editor::EditorCommand::SelectPageUp : editor::EditorCommand::PageUp); break;
        case Key::kPageDown: runCmd(e.shift ? editor::EditorCommand::SelectPageDown : editor::EditorCommand::PageDown); break;
        case Key::kBack: runCmd(e.ctrl ? editor::EditorCommand::DeleteWordBackward : editor::EditorCommand::DeleteBackward); break;
        case Key::kDelete: runCmd(e.ctrl ? editor::EditorCommand::DeleteWordForward : editor::EditorCommand::DeleteForward); break;
        case Key::kEnter: runCmd(editor::EditorCommand::InsertNewlineAndIndent); break;
        case Key::kTab:
            if (!st->readOnly && st->snippetActive && advanceSnippetStop(*st, e.shift ? -1 : 1)) {
                handled = true;
                break;
            }
            runCmd(e.shift ? editor::EditorCommand::IndentLess : editor::EditorCommand::IndentMore);
            break;
        case Key::kF3:
            if (st->searchOpen) {
                jumpToSearchMatch(*st, e.shift ? -1 : 1);
                handled = true;
            }
            break;
        default: break;
    }

    if (handled) {
        ensurePrimaryCaretVisible(*st);
        restartCaretBlink(st);
        if (st->acOpen) {
            if (e.vk == Key::kBack || e.vk == Key::kDelete) {
                triggerAutocomplete(*st, false);
            } else if (e.vk != Key::kF3) {
                st->acOpen = false;
                st->acItems.clear();
                requestCompose();
            }
        }
        if (st->searchOpen && st->searchBuiltRev != st->model->docVersion()) {
            refreshSearchResults(*st, false);
        }
        requestRedraw();
        e.stop();
        return true;
    }
    return false;
}

}  // namespace detail

bool CodeEditorController::isColumnSelectionMode() const {
    auto st = view_.lock();
    return st ? st->columnSelectionMode : false;
}

void CodeEditorController::setColumnSelectionMode(bool enabled) {
    if (auto st = view_.lock()) detail::setEditorColumnSelectionMode(*st, enabled, true);
}

bool CodeEditorController::toggleColumnSelectionMode() {
    auto st = view_.lock();
    if (!st) return false;
    detail::setEditorColumnSelectionMode(*st, !st->columnSelectionMode, true);
    return st->columnSelectionMode;
}

}  // namespace el::ui
