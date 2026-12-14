// CodeEditor 外部命令控制器实现：封装查找、跳行、补全、缩放、闪烁与坐标查询接口。
#include "code_editor_internal.h"

#include "el/core/animation.h"
#include "el/editor/formatter.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace el::ui {

void CodeEditorController::openSearch(bool withReplace) {
    auto st = view_.lock();
    if (!st || !st->model || !st->enableSearch) return;
    st->searchOpen = true;
    st->replaceOpen = withReplace && !st->readOnly;
    st->pendingSearchFocus = true;
    st->ctxMenuOpen = false;
    const auto& main = st->model->selection().main();
    if (!main.empty() && main.to() - main.from() <= 128) {
        const std::string picked = st->model->doc().sliceString(main.from(), main.to());
        if (picked.find('\n') == std::string::npos) {
            st->searchQueryWide = el::detail::utf8ToWide(picked);
        }
    }
    detail::refreshSearchResults(*st, false);
    requestCompose();
    requestRedraw();
}

void CodeEditorController::closeSearch() {
    auto st = view_.lock();
    if (!st) return;
    if (st->searchOpen || st->replaceOpen) {
        st->searchOpen = false;
        st->replaceOpen = false;
        requestCompose();
        requestRedraw();
    }
}

void CodeEditorController::openGotoLine() {
    auto st = view_.lock();
    if (!st || !st->model) return;
    st->gotoLineOpen = true;
    st->pendingGotoFocus = true;
    st->ctxMenuOpen = false;
    st->gotoLineWide = std::to_wstring(st->model->lineAt(st->model->selection().main().head).number);
    requestCompose();
}

void CodeEditorController::triggerAutocomplete() {
    auto st = view_.lock();
    if (!st || !st->model || !st->enableAutocomplete || st->readOnly) return;
    if (st->lastNodeRef.p) {
        requestFocus(st->lastNodeRef, false);
    }
    st->focused = true;
    detail::syncEditorImePosition(*st);
    detail::triggerAutocomplete(*st, true);
}

void CodeEditorController::executeCommand(editor::EditorCommand cmd, bool keepCaretVisible) {
    auto st = view_.lock();
    if (!st || !st->model) return;
    const int pageLines = std::max(1, static_cast<int>(std::floor(st->lastCodeArea.h / std::max(1.f, st->lineHeight))) - 1);
    if (st->model->executeCommand(cmd, pageLines)) {
        if (keepCaretVisible) detail::ensurePrimaryCaretVisible(*st);
        detail::syncEditorImePosition(*st);
        detail::restartCaretBlink(st);
        requestRedraw();
    }
}

void CodeEditorController::scrollToLine(size_t oneBasedLine, bool center) {
    pendingFlashLine_ = 0;
    auto st = view_.lock();
    if (!st) return;
    st->pendingFlashLine = 0;
    detail::scrollEditorToLine(*st, oneBasedLine, center);
}

void CodeEditorController::bindView(const std::shared_ptr<detail::CodeEditorViewState>& view) {
    view_ = view;
    if (view && pendingFlashLine_ > 0) {
        view->pendingFlashLine = pendingFlashLine_;
        view->pendingFlashCenter = pendingFlashCenter_;
        view->flashHoldMs = pendingFlashHoldMs_;
        view->flashFadeMs = pendingFlashFadeMs_;
        pendingFlashLine_ = 0;
        requestRedraw();
    }
}

void CodeEditorController::flashLine(size_t oneBasedLine, int holdMs, int fadeMs, bool center) {
    if (oneBasedLine == 0) return;
    const int clampedHold = std::max(0, holdMs);
    const int clampedFade = std::max(1, fadeMs);
    auto st = view_.lock();
    if (!st) {
        // 编辑器尚未挂载时暂存跳行请求，待 bindView 与首帧布局完成后消费
        pendingFlashLine_ = oneBasedLine;
        pendingFlashHoldMs_ = clampedHold;
        pendingFlashFadeMs_ = clampedFade;
        pendingFlashCenter_ = center;
        return;
    }
    if (st->lastCodeArea.h <= st->lineHeight * 2.f) {
        st->pendingFlashLine = oneBasedLine;
        st->pendingFlashCenter = center;
        st->flashHoldMs = clampedHold;
        st->flashFadeMs = clampedFade;
        requestRedraw();
        return;
    }
    st->pendingFlashLine = 0;
    detail::scrollEditorToLine(*st, oneBasedLine, center);
    st->flashLine = oneBasedLine;
    st->flashStartMs = detail::editorMonotonicMs();
    st->flashHoldMs = clampedHold;
    st->flashFadeMs = clampedFade;
    requestRedraw();
}

void CodeEditorController::focus() {
    auto st = view_.lock();
    if (!st || !st->lastNodeRef.p) return;
    requestFocus(st->lastNodeRef, false);
}

void CodeEditorController::zoomIn() {
    if (auto st = view_.lock()) detail::applyEditorZoom(*st, st->baseFontSize, 1.f, false);
}

void CodeEditorController::zoomOut() {
    if (auto st = view_.lock()) detail::applyEditorZoom(*st, st->baseFontSize, -1.f, false);
}

void CodeEditorController::resetZoom() {
    if (auto st = view_.lock()) detail::applyEditorZoom(*st, st->baseFontSize, 0.f, true);
}

float CodeEditorController::zoomDelta() const {
    auto st = view_.lock();
    return st ? st->zoomDelta : 0.f;
}

Rect CodeEditorController::caretScreenRect() const {
    auto st = view_.lock();
    if (!st || !st->model || st->lastCodeArea.w <= 0.f) return Rect{};
    const Rect localCaret = detail::editorCaretLocalRectForPos(*st, st->model->selection().main().head);
    return Rect{
        st->lastCodeArea.x + detail::kEditorCodePadLeft + localCaret.x - st->scrollX,
        st->lastCodeArea.y + detail::kEditorPadY + localCaret.y - st->scrollY,
        std::max(2.f, st->cellW),
        st->lineHeight,
    };
}

Rect CodeEditorController::lineScreenRect(size_t oneBasedLine) const {
    auto st = view_.lock();
    if (!st || !st->model || st->lastCodeArea.w <= 0.f || oneBasedLine == 0) return Rect{};
    const size_t clamped = std::min(oneBasedLine, st->model->lineCount());
    detail::ensureEditorHeightMap(*st, st->lastCodeArea.w);
    const size_t visIdx = st->heightMap.visualLineForLogical(clamped);
    const float y = st->lastCodeArea.y + detail::kEditorPadY + st->heightMap.yForVisualLine(visIdx) - st->scrollY;
    return Rect{ st->lastCodeArea.x, y, st->lastCodeArea.w, st->lineHeight };
}

std::pair<size_t, size_t> CodeEditorController::visibleLogicalLineRange() const {
    auto st = view_.lock();
    if (!st || !st->model || st->lastCodeArea.h <= 0.f) return { 1, 1 };
    detail::ensureEditorHeightMap(*st, st->lastCodeArea.w);
    const size_t totalVis = std::max<size_t>(1, st->heightMap.totalVisualLines());
    const size_t firstVis = st->heightMap.visualLineAtY(std::max(0.f, st->scrollY));
    const size_t lastVis = std::min(totalVis - 1, st->heightMap.visualLineAtY(st->scrollY + st->lastCodeArea.h));
    const size_t firstLog = st->heightMap.visualLineInfo(st->model->doc(), firstVis).logicalLine;
    const size_t lastLog = st->heightMap.visualLineInfo(st->model->doc(), lastVis).logicalLine;
    return { firstLog, std::max(firstLog, lastLog) };
}

bool CodeEditorController::formatDocument() {
    auto st = view_.lock();
    return st ? detail::formatCodeEditorDocument(*st) : false;
}

void CodeEditorController::insertSnippet(std::string_view snippet) {
    if (auto st = view_.lock()) detail::insertCodeEditorSnippet(*st, snippet);
}

namespace detail {

namespace {

std::string stripCrToLf(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

}  // namespace

void syncCodeEditorExtraProps(CodeEditorViewState& st, const CodeEditorProps& props) {
    // 若绑定了外部 EditorModel，优先以其 config().language 为准，缺省时回落到 props.language
    const std::string modelLang = st.model ? st.model->config().language : std::string{};
    if (!modelLang.empty() && modelLang != "plaintext") {
        st.languageName = modelLang;
    } else if (props.language && *props.language) {
        st.languageName = el::detail::wideToUtf8(props.language);
    } else if (!modelLang.empty()) {
        st.languageName = modelLang;
    } else {
        st.languageName = "cpp";
    }
    st.formatProfile = (props.formatProfile && *props.formatProfile)
                           ? el::detail::wideToUtf8(props.formatProfile)
                           : std::string{};
    st.onFormatError = props.onFormatError;
    st.contextActions = props.contextActions;
}

bool hasActiveDocumentFormatter(const CodeEditorViewState& st) {
    if (!st.formatProfile.empty() && editor::HasDocumentFormatter(st.formatProfile)) return true;
    return !st.languageName.empty() && editor::HasDocumentFormatter(st.languageName);
}

bool formatCodeEditorDocument(CodeEditorViewState& st) {
    if (!st.model || st.readOnly) return false;
    if (!hasActiveDocumentFormatter(st)) return false;

    const std::string beforeLf = st.model->doc().toString();
    const std::string input = st.model->exportTextWithLineEnding();
    editor::DocumentFormatRequest req;
    req.utf8Text = input;
    req.language = st.languageName;
    req.profile = st.formatProfile;
    req.tabSize = st.tabSize;
    req.lineEnding = st.model->lineEnding();

    const editor::DocumentFormatResult res = editor::FormatDocumentText(req);
    if (!res.ok) {
        if (st.onFormatError && !res.errorMessage.empty()) {
            st.onFormatError(el::detail::utf8ToWide(res.errorMessage));
        }
        return false;
    }

    const std::string afterLf = stripCrToLf(res.formattedUtf8);
    if (afterLf == beforeLf) return true;

    const size_t oldHead = st.model->selection().main().head;
    const size_t nextCaret = editor::mapCursorByNonWhitespace(beforeLf, oldHead, afterLf);

    editor::TransactionSpec tr;
    tr.changes.push_back(editor::ChangeSpec{ 0, st.model->doc().length(), afterLf });
    tr.selection = editor::EditorSelection::cursor(nextCaret);
    tr.isolateHistory = editor::HistoryIsolation::Full;
    tr.userEvent = "format.document";
    st.model->dispatch(tr);

    st.snippetActive = false;
    st.snippetStops.clear();
    ensurePrimaryCaretVisible(st);
    syncEditorImePosition(st);
    requestRedraw();
    return true;
}

void insertCodeEditorSnippet(CodeEditorViewState& st, std::string_view snippet) {
    if (!st.model || st.readOnly || snippet.empty()) return;
    const std::string normalized = stripCrToLf(snippet);
    const editor::ExpandedSnippet snip = editor::parseSnippet(normalized);
    const auto& mainSel = st.model->selection().main();
    const size_t from = mainSel.from();
    const size_t to = mainSel.to();

    st.snippetActive = false;
    st.snippetStops.clear();

    editor::TransactionSpec tr;
    tr.changes.push_back(editor::ChangeSpec{ from, to, snip.text });
    if (snip.hasTabstops()) {
        const auto& s0 = snip.stops[0];
        tr.selection = editor::EditorSelection::single(from + s0.from, from + s0.to);
    } else {
        tr.selection = editor::EditorSelection::cursor(from + snip.text.size());
    }
    tr.isolateHistory = editor::HistoryIsolation::Full;
    tr.userEvent = "input.snippet";
    st.model->dispatch(tr);

    if (snip.stops.size() > 1) {
        for (const auto& stop : snip.stops) {
            st.snippetStops.emplace_back(from + stop.from, from + stop.to);
        }
        st.snippetStopIdx = 0;
        st.snippetActive = true;
    }
    ensurePrimaryCaretVisible(st);
    syncEditorImePosition(st);
    requestRedraw();
}

}  // namespace detail

}  // namespace el::ui
