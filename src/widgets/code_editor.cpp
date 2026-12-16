// CodeEditor 控制器与声明式交互主体：指针命中、列选/多光标、键盘快捷键与完整 IME 生命周期。
#include "code_editor_internal.h"

#include "el/core/input.h"
#include "el/core/theme.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace el::ui {

namespace {
constexpr double kDoubleClickMs = 420.0;
}  // namespace

EditorViewSession::EditorViewSession() : state_(std::make_shared<detail::CodeEditorViewState>()) {}
EditorViewSession::~EditorViewSession() = default;

void CodeEditor(const CodeEditorProps& props, Modifier m) {
    auto& memoSt = UseMemo<std::shared_ptr<detail::CodeEditorViewState>>(0, [] {
        return std::make_shared<detail::CodeEditorViewState>();
    });
    std::shared_ptr<detail::CodeEditorViewState> st =
        (props.session && props.session->state()) ? props.session->state() : memoSt;

    const std::string langUtf8 = props.language ? el::detail::wideToUtf8(props.language) : std::string("cpp");

    if (props.model) {
        if (st->model != props.model) {
            st->model = props.model;
            st->ownsModel = false;
            st->lineCache.clear();
            st->heightMapRev = 0;
            st->maxContentWidth = 0.f;
            st->scrollX = 0.f;
            st->scrollY = 0.f;
            st->targetScrollX = 0.f;
            st->targetScrollY = 0.f;
            st->scrollVelX = 0.f;
            st->scrollVelY = 0.f;
            st->hasTargetScrollX = false;
            st->hasTargetScrollY = false;
            st->lastScrollAnimMs = 0.0;
            st->caretDrawX = -1.f;
            st->caretDrawY = -1.f;
        }
    } else if (!st->initialized || !st->model) {
        editor::EditorConfig cfg;
        cfg.language = langUtf8;
        cfg.tabSize = props.tabSize;
        cfg.readOnly = props.readOnly;
        st->model = std::make_shared<editor::EditorModel>(el::detail::wideToUtf8(props.initialValue), cfg);
        st->ownsModel = true;
    }
    st->initialized = true;

    if (st->ownsModel && st->model->config().language != langUtf8) {
        st->model->setLanguage(langUtf8);
    }
    st->model->setReadOnly(props.readOnly);
    if (st->model->config().tabSize != props.tabSize) {
        st->model->setTabSize(props.tabSize);
    }
    st->wordWrap = props.wordWrap;
    st->readOnly = props.readOnly;
    st->enableSearch = props.enableSearch;
    st->enableAutocomplete = props.enableAutocomplete;
    st->cursorBlinkEnabled = props.cursorBlink;
    st->smoothScrolling = props.smoothScrolling;
    st->smoothCaret = props.smoothCaret;
    st->rightMarginColumn = std::max(0, props.rightMarginColumn);
    st->ctrlClickLink = props.ctrlClickLink;
    st->onSymbolClick = props.onSymbolClick;
    st->onCopyText = props.onCopyText;
    st->onColumnSelectionModeChanged = props.onColumnSelectionModeChanged;
    if (props.columnSelectionMode != st->lastPropColumnSelectionMode) {
        st->lastPropColumnSelectionMode = props.columnSelectionMode;
        st->columnSelectionMode = props.columnSelectionMode;
        st->colBlockActive = false;
    }
    st->bracketPairColorization = props.bracketPairColorization;
    st->tabSize = std::clamp(props.tabSize, 1, 16);
    st->baseFontSize = props.fontSize;
    const float effectiveFontSize = std::clamp(props.fontSize + st->zoomDelta, 9.f, 26.f);
    st->lineHeight = std::max(12.f, std::round(std::max(12.f, props.lineHeight) *
                                               (effectiveFontSize / std::max(1.f, props.fontSize))));
    st->onChange = props.onChange;
    st->onSave = props.onSave;
    st->onCursorChange = props.onCursorChange;
    st->onDropFiles = props.onDropFiles;
    st->lineDiffProvider = props.lineDiffProvider;
    if (props.gutterMarkers) st->gutterMarkers = *props.gutterMarkers;
    else st->gutterMarkers.clear();
    st->onGutterClick = props.onGutterClick;
    st->onGutterMarkerClick = props.onGutterMarkerClick;
    st->onGutterContextMenu = props.onGutterContextMenu;
    st->lineNumberStart = std::max<size_t>(1, props.lineNumberStart);
    st->onWidgetClick = props.onWidgetClick;
    st->onLinkClick = props.onLinkClick;
    st->onKeyDown = props.onKeyDown;
    st->boundController = props.controller;
    st->hoverDelayMs = std::max(50, props.hoverDelayMs);
    st->onHover = props.onHover;
    st->onVisibleRangeChanged = props.onVisibleRangeChanged;
    st->annotationGutterWidth = std::max(0.f, props.annotationGutterWidth);
    st->annotationProvider = props.annotationProvider;
    st->onAnnotationClick = props.onAnnotationClick;
    st->onAnnotationContextMenu = props.onAnnotationContextMenu;
    st->showCompletionDocs = props.showCompletionDocs;
    st->onResolveCompletionDoc = props.onResolveCompletionDoc;
    st->onResolveCompletionFull = props.onResolveCompletionFull;
    if (st->intentionBulb.line != props.intentionBulb.line) {
        st->hoverIntentionBulb = false;
        st->lastIntentionBulbRect = Rect{};
        st->intentionBulbLineSince = props.intentionBulb.line;
        st->intentionBulbSetMs = (props.intentionBulb.line > 0) ? detail::editorMonotonicMs() : 0.0;
    }
    st->intentionBulb = props.intentionBulb;
    st->onIntentionBulbClick = props.onIntentionBulbClick;
    st->peekLine = (props.peekOverlay && props.peekOverlay->afterLogicalLine > 0)
                       ? props.peekOverlay->afterLogicalLine
                       : 0;
    st->peekHeight = (props.peekOverlay && props.peekOverlay->afterLogicalLine > 0 && props.peekOverlay->height > 0.f)
                         ? props.peekOverlay->height
                         : 0.f;
    detail::syncCodeEditorExtraProps(*st, props);
    if (props.controller) {
        props.controller->bindView(st);
    }

    UseEffectCleanup(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(st->model.get())), [st]() -> std::function<void()> {
        std::shared_ptr<editor::EditorModel> boundModel = st->model;
        if (!boundModel) return {};
        std::weak_ptr<detail::CodeEditorViewState> weak = st;
        const uint64_t tok = boundModel->addChangeListener(
            [weak](const editor::EditorModel& m, const editor::ChangeDesc* desc) {
                auto s = weak.lock();
                if (!s) return;
                if (!desc) {
                    s->snippetActive = false;
                    s->snippetStops.clear();
                } else {
                    if (!s->viewDecorations.isEmpty()) {
                        s->viewDecorations = s->viewDecorations.map(*desc);
                    }
                    if (s->snippetActive && !s->snippetStops.empty()) {
                        for (size_t si = 0; si < s->snippetStops.size(); ++si) {
                            auto& [sf, stEnd] = s->snippetStops[si];
                            if (si == s->snippetStopIdx) {
                                sf = desc->mapPos(sf, -1);
                                stEnd = std::max(sf, desc->mapPos(stEnd, 1));
                            } else {
                                sf = desc->mapPos(sf, 1);
                                stEnd = std::max(sf, desc->mapPos(stEnd, 1));
                            }
                        }
                    }
                    if (s->onChange) {
                        s->onChange(m.textWide());
                    }
                }
                if (s->searchOpen && s->searchBuiltRev != m.docVersion()) {
                    detail::refreshSearchResults(*s, false);
                }
                requestRedraw();
            });
        st->modelListenerToken = tok;
        st->boundListenerModel = boundModel.get();
        return [boundModel, tok, weak]() {
            boundModel->removeChangeListener(tok);
            if (auto s = weak.lock()) {
                if (s->boundListenerModel == boundModel.get()) {
                    s->modelListenerToken = 0;
                    s->boundListenerModel = nullptr;
                }
            }
        };
    });

    if (props.onSave) {
        std::weak_ptr<detail::CodeEditorViewState> weak = st;
        st->model->setOnSave([weak]() {
            if (auto s = weak.lock()) {
                if (s->onSave) s->onSave();
            }
        });
    } else if (st->ownsModel) {
        st->model->setOnSave({});
    }
    if (props.onCursorChange) {
        std::weak_ptr<detail::CodeEditorViewState> weak = st;
        st->model->setOnSelectionChange([weak](const editor::EditorModel& m) {
            if (auto s = weak.lock()) {
                if (s->onCursorChange) {
                    const size_t head = m.selection().main().head;
                    const auto li = m.lineAt(head);
                    s->onCursorChange(li.number, (head - li.from) + 1, m.selection().size());
                }
            }
        });
    } else if (st->ownsModel) {
        st->model->setOnSelectionChange({});
    }

    auto vis = std::make_shared<detail::CodeEditorVisual>();
    vis->st = st;
    vis->followSystemTheme = (props.theme == nullptr);
    vis->theme = props.theme ? *props.theme : defaultCodeEditorTheme(Theme::current().dark());
    vis->fontFamily = (props.fontFamily && *props.fontFamily) ? std::wstring(props.fontFamily)
                                                              : std::wstring(L"Cascadia Mono");
    vis->fontSize = props.fontSize;
    vis->lineHeight = props.lineHeight;
    vis->framed = props.framed;
    vis->showLineNumbers = props.showLineNumbers;
    vis->showFoldGutter = props.showFoldGutter;
    vis->showIndentGuides = props.showIndentGuides;
    vis->highlightActiveLine = props.highlightActiveLine;
    vis->highlightBracketMatch = props.highlightBracketMatch;
    vis->highlightSelectionMatches = props.highlightSelectionMatches;
    vis->showWhitespace = props.showWhitespace;
    vis->showMinimap = props.showMinimap;
    vis->minimapWidth = props.minimapWidth;
    vis->bracketPairColorization = props.bracketPairColorization;
    vis->stickyScroll = props.stickyScroll;
    vis->showOverviewRuler = props.showOverviewRuler;
    vis->rightMarginColumn = std::max(0, props.rightMarginColumn);

    EmitSpec spec;
    spec.kind = ComponentKind::CodeEditor;
    spec.visual = vis;
    spec.draw = detail::drawCodeEditor;
    spec.measure = detail::measureCodeEditor;
    spec.focusable = true;
    spec.hitTestable = true;
    spec.textInput = !props.readOnly;
    spec.captureKeys = true;
    spec.autoCaretBlink = (props.cursorBlink && !props.readOnly);
    spec.customFocusRing = true;

    spec.onEvent = [st, vis](Event& e) -> bool {
        if (!st->model) return false;

        switch (e.type) {
            case EventType::FocusIn:
                st->focused = true;
                detail::syncEditorImePosition(*st);
                detail::restartCaretBlink(st);
                requestRedraw();
                return true;

            case EventType::FocusOut:
                st->focused = false;
                st->caretVisible = false;
                ++st->blinkSeq;
                if (!st->composition.empty()) {
                    st->composition.clear();
                    window().cancelImeComposition();
                }
                if (st->acOpen) {
                    st->acOpen = false;
                    st->acItems.clear();
                    requestCompose();
                }
                requestRedraw();
                return true;

            case EventType::Wheel: {
                ++st->hoverTicket;
                if (st->hoverIntentionBulb || st->lastIntentionBulbRect.w > 0.f) {
                    st->hoverIntentionBulb = false;
                    st->lastIntentionBulbRect = Rect{};
                }
                if (st->hoverActive) {
                    st->hoverActive = false;
                    if (st->onHover) st->onHover(CodeEditorHoverEvent{ .leaving = true });
                }
                if (e.ctrl) {
                    detail::applyEditorZoom(*st, vis->fontSize, e.wheel > 0.f ? 1.f : -1.f, false);
                    e.stop();
                    return true;
                }
                const float step = e.wheel * st->lineHeight * 3.f;
                const bool useSmooth = st->smoothScrolling && !isReducedMotion() && std::fabs(e.wheel) >= 0.85f;
                const bool wasAnimating = st->hasTargetScrollX || st->hasTargetScrollY;
                if (e.shift && !st->wordWrap) {
                    const float maxX =
                        std::max(0.f, st->maxContentWidth + detail::kEditorCodePadLeft + 48.f - st->lastCodeArea.w);
                    if (useSmooth) {
                        if (pushSmoothScrollDelta(st->scrollX, -step, maxX, st->targetScrollX, st->scrollVelX,
                                                  st->hasTargetScrollX)) {
                            if (!wasAnimating) st->lastScrollAnimMs = 0.0;
                            requestPaintFrame();
                        }
                    } else {
                        st->scrollX = std::clamp(st->scrollX - step, 0.f, maxX);
                        st->targetScrollX = st->scrollX;
                        st->scrollVelX = 0.f;
                        st->hasTargetScrollX = false;
                    }
                } else {
                    const float totalH = st->heightMap.totalHeight() + detail::kEditorPadY * 2.f;
                    const float maxY = std::max(0.f, totalH - st->lastCodeArea.h);
                    if (useSmooth) {
                        if (pushSmoothScrollDelta(st->scrollY, -step, maxY, st->targetScrollY, st->scrollVelY,
                                                  st->hasTargetScrollY)) {
                            if (!wasAnimating) st->lastScrollAnimMs = 0.0;
                            requestPaintFrame();
                        }
                    } else {
                        st->scrollY = std::clamp(st->scrollY - step, 0.f, maxY);
                        st->targetScrollY = st->scrollY;
                        st->scrollVelY = 0.f;
                        st->hasTargetScrollY = false;
                        if (st->onScrollYChangedInternal) st->onScrollYChangedInternal(st->scrollY);
                    }
                }
                detail::syncEditorImePosition(*st);
                if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                requestRedraw();
                e.stop();
                return true;
            }

            case EventType::PointerDown: {
                const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
                ++st->hoverTicket;
                if (st->hoverActive) {
                    st->hoverActive = false;
                    if (st->onHover) st->onHover(CodeEditorHoverEvent{ .leaving = true });
                }
                if (!st->composition.empty()) {
                    st->composition.clear();
                    window().cancelImeComposition();
                }
                if (e.button == 1) {
                    if (detail::dispatchGutterContextMenu(*st, vis->showFoldGutter, absPos)) {
                        requestCompose();
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    size_t hitLn = 1;
                    const size_t pos = detail::hitTestEditorDocPos(*st, e.pos, &hitLn);
                    const auto& mainSel = st->model->selection().main();
                    if (mainSel.empty() || pos < mainSel.from() || pos > mainSel.to()) {
                        editor::TransactionSpec tr;
                        tr.selection = editor::EditorSelection::cursor(pos);
                        tr.addToHistory = false;
                        st->model->dispatch(tr);
                    }
                    st->ctxMenuLine = hitLn;
                    st->ctxMenuPos = e.windowPos;
                    st->ctxMenuHover = -1;
                    st->ctxMenuOpen = true;
                    st->acOpen = false;
                    st->diagTipOpen = false;
                    requestCompose();
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (e.button != 0) return false;
                if (st->ctxMenuOpen) {
                    st->ctxMenuOpen = false;
                    st->ctxMenuHover = -1;
                    requestCompose();
                }
                if (st->lastStickyRect.h > 0.f && absPos.x >= st->lastStickyRect.x &&
                    absPos.x <= st->lastStickyRect.right() && absPos.y >= st->lastStickyRect.y &&
                    absPos.y <= st->lastStickyRect.bottom()) {
                    const size_t idx = static_cast<size_t>(std::max(
                        0.f, std::floor((absPos.y - st->lastStickyRect.y) / std::max(1.f, st->lineHeight))));
                    if (idx < st->stickyScopes.size()) {
                        detail::scrollEditorToLine(*st, st->stickyScopes[idx].logicalLine, false);
                        e.stop();
                        return true;
                    }
                }
                const float totalH = st->heightMap.totalHeight() + detail::kEditorPadY * 2.f;
                const float maxScrollY = std::max(0.f, totalH - st->lastCodeArea.h);
                if (st->vBar.beginPress(absPos, true, st->lastCodeArea, st->scrollY, maxScrollY)) {
                    window().setCursor(CursorShape::Arrow);
                    if (!st->vBar.dragging) {
                        if (st->onScrollYChangedInternal) st->onScrollYChangedInternal(st->scrollY);
                        if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                    }
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (!st->wordWrap) {
                    const float totalW = st->maxContentWidth + detail::kEditorCodePadLeft + 48.f;
                    const float maxScrollX = std::max(0.f, totalW - st->lastCodeArea.w);
                    if (st->hBar.beginPress(absPos, false, st->lastCodeArea, st->scrollX, maxScrollX)) {
                        window().setCursor(CursorShape::Arrow);
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                }

                if (st->lastMinimapRect.w > 0.f && absPos.x >= st->lastMinimapRect.x &&
                    absPos.x <= st->lastMinimapRect.right() && absPos.y >= st->lastMinimapRect.y &&
                    absPos.y <= st->lastMinimapRect.bottom()) {
                    st->draggingMinimap = true;
                    const float miniTotalH = st->heightMap.totalHeight() + detail::kEditorPadY * 2.f;
                    const float maxScroll = std::max(0.f, miniTotalH - st->lastCodeArea.h);
                    const float ratio = std::clamp(
                        (absPos.y - st->lastMinimapRect.y) / std::max(1.f, st->lastMinimapRect.h), 0.f, 1.f);
                    st->scrollY = ratio * maxScroll;
                    st->targetScrollY = st->scrollY;
                    st->scrollVelY = 0.f;
                    st->hasTargetScrollY = false;
                    if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                    requestRedraw();
                    e.stop();
                    return true;
                }

                if (st->lastIntentionBulbRect.w > 0.f && st->lastIntentionBulbRect.contains(absPos)) {
                    if (st->onIntentionBulbClick && st->intentionBulb.line > 0) {
                        st->onIntentionBulbClick(st->intentionBulb.line, st->lastIntentionBulbRect);
                    }
                    e.stop();
                    return true;
                }

                if (st->lastGutterW > 0.f && absPos.x >= st->lastBounds.x && absPos.x < st->lastCodeArea.x) {
                    const float docY =
                        std::max(0.f, (absPos.y - st->lastCodeArea.y - detail::kEditorPadY) + st->scrollY);
                    const size_t visIdx = st->heightMap.visualLineAtY(docY);
                    const auto vref = st->heightMap.visualLineInfo(st->model->doc(), visIdx);
                    const float annotW = (st->annotationGutterWidth > 0.f && st->annotationProvider)
                                             ? st->annotationGutterWidth
                                             : 0.f;
                    const float gutterLeft = st->lastCodeArea.x - st->lastGutterW;
                    if (annotW > 0.f && absPos.x < gutterLeft + annotW) {
                        if (st->onAnnotationClick) {
                            uint64_t tag = 0;
                            if (const auto ann = st->annotationProvider(vref.logicalLine); ann.has_value()) {
                                tag = ann->tag;
                            }
                            st->onAnnotationClick(vref.logicalLine, tag);
                        }
                        e.stop();
                        return true;
                    }
                    const bool hasDiffBar = static_cast<bool>(st->lineDiffProvider);
                    const float diffZoneW = hasDiffBar ? 5.f : 0.f;
                    const float foldRight = st->lastCodeArea.x - diffZoneW;
                    const float foldLeft = foldRight - (vis->showFoldGutter ? 16.f : 0.f);
                    int colKind = 0;
                    if (hasDiffBar && absPos.x >= foldRight) {
                        colKind = 1;
                    } else if (vis->showFoldGutter && absPos.x >= foldLeft) {
                        colKind = 2;
                        if (st->model->toggleFoldAtLine(vref.logicalLine)) {
                            st->heightMapRev = 0;
                            if (st->onGutterClick) st->onGutterClick(vref.logicalLine, colKind);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                    } else if (detail::dispatchGutterMarkerClick(
                                   *st, vref.logicalLine, absPos.x,
                                   st->lastCodeArea.y + detail::kEditorPadY - st->scrollY +
                                       st->heightMap.yForVisualLine(visIdx))) {
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    if (st->onGutterClick) {
                        st->onGutterClick(vref.logicalLine, colKind);
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    const auto li = st->model->line(vref.logicalLine);
                    const size_t endPos = std::min(st->model->doc().length(), li.to + 1);
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::single(li.from, endPos);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    requestRedraw();
                    e.stop();
                    return true;
                }

                if (st->onWidgetClick) {
                    for (const auto& wh : st->frameWidgets) {
                        if (wh.rect.contains(absPos)) {
                            st->onWidgetClick(wh.offset, wh.deco);
                            e.stop();
                            return true;
                        }
                    }
                }
                if (st->onLinkClick) {
                    for (const auto& lh : st->frameLinks) {
                        if (lh.rect.contains(absPos)) {
                            st->onLinkClick(lh.offset, lh.deco);
                            e.stop();
                            return true;
                        }
                    }
                }

                const float docY =
                    std::max(0.f, (absPos.y - st->lastCodeArea.y - detail::kEditorPadY) + st->scrollY);
                const size_t hitVisIdx = st->heightMap.visualLineAtY(docY);
                const auto hitVRef = st->heightMap.visualLineInfo(st->model->doc(), hitVisIdx);
                if (hitVRef.hasFoldPlaceholder) {
                    const auto li = st->model->line(hitVRef.logicalLine);
                    const auto& cached = detail::getOrBuildEditorVisualLine(*st, hitVRef, li, st->lastCodeArea.w);
                    const float pillX =
                        st->lastCodeArea.x + detail::kEditorCodePadLeft + cached.lineWidth + 4.f - st->scrollX;
                    if (absPos.x >= pillX && absPos.x <= pillX + 22.f) {
                        st->model->unfoldAtLine(hitVRef.logicalLine);
                        st->heightMapRev = 0;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                }

                if (st->acOpen) {
                    st->acOpen = false;
                    st->acItems.clear();
                    requestCompose();
                }

                const double now = detail::editorMonotonicMs();
                const bool nearPrev = std::abs(e.pos.x - st->lastClickPos.x) <= 5.f &&
                                      std::abs(e.pos.y - st->lastClickPos.y) <= 5.f;
                if ((now - st->lastClickMs) <= kDoubleClickMs && nearPrev) {
                    st->clickCount = (st->clickCount % 3) + 1;
                } else {
                    st->clickCount = 1;
                }
                st->lastClickMs = now;
                st->lastClickPos = e.pos;

                size_t hitLine = 1;
                int hitCol = 0;
                const size_t pos = detail::hitTestEditorDocPos(*st, e.pos, &hitLine, &hitCol);

                if (e.alt && !e.shift) {
                    st->draggingColumn = true;
                    detail::applyColumnBoxSelection(*st, hitLine, hitCol, hitLine, hitCol);
                } else if (st->columnSelectionMode && e.shift && !e.alt) {
                    if (!st->colBlockActive || st->model->selection().size() <= 1) {
                        const auto& main = st->model->selection().main();
                        const auto aLi = st->model->lineAt(main.anchor);
                        const size_t aOff = main.anchor >= aLi.from ? std::min(main.anchor - aLi.from, aLi.text.size()) : 0;
                        st->colAnchorLine = aLi.number;
                        st->colAnchorCol = detail::advanceVisualColsInUtf8(
                            std::string_view(aLi.text).substr(0, aOff), 0, st->tabSize);
                    }
                    st->draggingColumn = true;
                    detail::applyColumnBoxSelection(*st, st->colAnchorLine, st->colAnchorCol, hitLine, hitCol);
                } else if (st->columnSelectionMode && !e.shift && !e.ctrl && st->clickCount == 1) {
                    st->draggingColumn = true;
                    detail::applyColumnBoxSelection(*st, hitLine, hitCol, hitLine, hitCol);
                } else if ((st->ctrlClickLink && e.alt && e.shift) || (!st->ctrlClickLink && e.ctrl)) {
                    editor::TransactionSpec tr;
                    tr.selection = st->model->selection().addRange(editor::SelectionRange::cursor(pos), true);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    st->draggingText = true;
                } else if (st->ctrlClickLink && e.ctrl && !e.alt && !e.shift) {
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::cursor(pos);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    if (st->onSymbolClick) {
                        const auto li = st->model->line(hitLine);
                        st->onSymbolClick(hitLine, (pos >= li.from ? (pos - li.from) : 0) + 1);
                    }
                } else if (st->clickCount == 2) {
                    st->colBlockActive = false;
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::create({ editor::wordRangeAt(st->model->doc(), pos) }, 0);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                } else if (st->clickCount == 3) {
                    st->colBlockActive = false;
                    const auto li = st->model->line(hitLine);
                    const size_t endPos = std::min(st->model->doc().length(), li.to + 1);
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::single(li.from, endPos);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                } else if (e.shift) {
                    const auto& main = st->model->selection().main();
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::single(main.anchor, pos);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    st->draggingText = true;
                } else {
                    editor::TransactionSpec tr;
                    tr.selection = editor::EditorSelection::cursor(pos);
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    st->draggingText = true;
                }
                detail::syncEditorImePosition(*st);
                detail::restartCaretBlink(st);
                requestRedraw();
                e.stop();
                return true;
            }

            case EventType::PointerMove: {
                const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
                if (st->draggingMinimap) {
                    const float totalH = st->heightMap.totalHeight() + detail::kEditorPadY * 2.f;
                    const float maxScroll = std::max(0.f, totalH - st->lastCodeArea.h);
                    const float ratio = std::clamp(
                        (absPos.y - st->lastMinimapRect.y) / std::max(1.f, st->lastMinimapRect.h), 0.f, 1.f);
                    st->scrollY = ratio * maxScroll;
                    st->targetScrollY = st->scrollY;
                    st->scrollVelY = 0.f;
                    st->hasTargetScrollY = false;
                    if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->vBar.dragging) {
                    window().setCursor(CursorShape::Arrow);
                    const float totalH = st->heightMap.totalHeight() + detail::kEditorPadY * 2.f;
                    const float maxScroll = std::max(0.f, totalH - st->lastCodeArea.h);
                    st->vBar.updateDrag(absPos, true, std::max(1.f, st->lastCodeArea.h - 8.f), st->scrollY, maxScroll);
                    st->targetScrollY = st->scrollY;
                    st->scrollVelY = 0.f;
                    st->hasTargetScrollY = false;
                    if (st->onScrollYChangedInternal) st->onScrollYChangedInternal(st->scrollY);
                    if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->hBar.dragging) {
                    window().setCursor(CursorShape::Arrow);
                    const float totalW = st->maxContentWidth + detail::kEditorCodePadLeft + 48.f;
                    const float maxScroll = std::max(0.f, totalW - st->lastCodeArea.w);
                    st->hBar.updateDrag(absPos, false, std::max(1.f, st->lastCodeArea.w - 16.f), st->scrollX, maxScroll);
                    st->targetScrollX = st->scrollX;
                    st->scrollVelX = 0.f;
                    st->hasTargetScrollX = false;
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->draggingColumn) {
                    size_t curLine = 1;
                    int curCol = 0;
                    detail::hitTestEditorDocPos(*st, e.pos, &curLine, &curCol);
                    detail::applyColumnBoxSelection(*st, st->colAnchorLine, st->colAnchorCol, curLine, curCol);
                    detail::ensurePrimaryCaretVisible(*st);
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->draggingText) {
                    const size_t pos = detail::hitTestEditorDocPos(*st, e.pos);
                    const auto& sel = st->model->selection();
                    editor::TransactionSpec tr;
                    tr.selection = sel.replaceRange(sel.main().extend(pos), sel.mainIndex());
                    tr.addToHistory = false;
                    st->model->dispatch(tr);
                    detail::ensurePrimaryCaretVisible(*st);
                    requestRedraw();
                    e.stop();
                    return true;
                }

                const bool overVBar = st->vBar.active() && st->vBar.trackRect.contains(absPos);
                const bool overHBar = !overVBar && st->hBar.active() && st->hBar.trackRect.contains(absPos);
                if (st->vBar.setHovered(overVBar) || st->hBar.setHovered(overHBar)) {
                    requestRedraw();
                }

                if (overVBar || overHBar) {
                    // 滚动条悬停态切换为标准箭头光标，并抑制正文/诊断悬停气泡
                    ++st->hoverTicket;
                    if (st->hoverActive) {
                        st->hoverActive = false;
                        if (st->onHover) st->onHover(CodeEditorHoverEvent{ .leaving = true });
                    }
                    window().setCursor(CursorShape::Arrow);
                    if (st->hoverGutterLine != -1 || st->hoverIntentionBulb) {
                        st->hoverGutterLine = -1;
                        st->hoverIntentionBulb = false;
                        requestRedraw();
                    }
                    if (st->diagTipOpen) {
                        st->diagTipOpen = false;
                        st->hoverDiagIndex = SIZE_MAX;
                        requestCompose();
                    }
                } else if (st->lastGutterW > 0.f && absPos.x < st->lastCodeArea.x) {
                    ++st->hoverTicket;
                    if (st->hoverActive) {
                        st->hoverActive = false;
                        if (st->onHover) st->onHover(CodeEditorHoverEvent{ .leaving = true });
                    }
                    const bool underSticky =
                        st->lastStickyRect.w > 0.f && st->lastStickyRect.contains(absPos);
                    const bool onBulb = !underSticky && st->lastIntentionBulbRect.w > 0.f &&
                                        st->lastIntentionBulbRect.contains(absPos);
                    window().setCursor(onBulb ? CursorShape::Hand : CursorShape::Arrow);
                    const float docY =
                        std::max(0.f, (absPos.y - st->lastCodeArea.y - detail::kEditorPadY) + st->scrollY);
                    const size_t visIdx = st->heightMap.visualLineAtY(docY);
                    const int hovLine =
                        static_cast<int>(st->heightMap.visualLineInfo(st->model->doc(), visIdx).logicalLine);
                    if (hovLine != st->hoverGutterLine || onBulb != st->hoverIntentionBulb) {
                        st->hoverGutterLine = hovLine;
                        st->hoverIntentionBulb = onBulb;
                        requestRedraw();
                    }
                } else if (st->lastMinimapRect.w > 0.f && absPos.x >= st->lastMinimapRect.x) {
                    ++st->hoverTicket;
                    if (st->hoverActive) {
                        st->hoverActive = false;
                        if (st->onHover) st->onHover(CodeEditorHoverEvent{ .leaving = true });
                    }
                    window().setCursor(CursorShape::Arrow);
                    if (st->hoverGutterLine != -1 || st->hoverIntentionBulb) {
                        st->hoverGutterLine = -1;
                        st->hoverIntentionBulb = false;
                        requestRedraw();
                    }
                    if (st->diagTipOpen) {
                        st->diagTipOpen = false;
                        st->hoverDiagIndex = SIZE_MAX;
                        requestCompose();
                    }
                } else {
                    bool onInteractiveDeco = false;
                    if (st->onWidgetClick) {
                        for (const auto& wh : st->frameWidgets) {
                            if (wh.rect.contains(absPos)) { onInteractiveDeco = true; break; }
                        }
                    }
                    if (!onInteractiveDeco && st->onLinkClick) {
                        for (const auto& lh : st->frameLinks) {
                            if (lh.rect.contains(absPos)) { onInteractiveDeco = true; break; }
                        }
                    }
                    // Sticky Scroll 悬停行追踪 + Ctrl+Hover 符号下划线高亮
                    const int nextSticky =
                        (st->lastStickyRect.h > 0.f && st->lastStickyRect.contains(absPos))
                            ? static_cast<int>(std::floor((absPos.y - st->lastStickyRect.y) / std::max(1.f, st->lineHeight)))
                            : -1;
                    if (nextSticky != st->hoverStickyIdx) {
                        st->hoverStickyIdx = nextSticky;
                        requestRedraw();
                    }
                    if (st->ctrlClickLink && e.ctrl && !e.alt && !e.shift && nextSticky < 0) {
                        const size_t hoverPos = detail::hitTestEditorDocPos(*st, e.pos);
                        const auto wr = editor::wordRangeAt(st->model->doc(), hoverPos);
                        const size_t wf = wr.empty() ? 0 : wr.from();
                        const size_t wt = wr.empty() ? 0 : wr.to();
                        if (wf != st->ctrlHoverWordFrom || wt != st->ctrlHoverWordTo) {
                            st->ctrlHoverWordFrom = wf;
                            st->ctrlHoverWordTo = wt;
                            requestRedraw();
                        }
                        if (!wr.empty()) onInteractiveDeco = true;
                    } else if (st->ctrlHoverWordFrom != 0 || st->ctrlHoverWordTo != 0) {
                        st->ctrlHoverWordFrom = 0;
                        st->ctrlHoverWordTo = 0;
                        requestRedraw();
                    }
                    window().setCursor((onInteractiveDeco || nextSticky >= 0) ? CursorShape::Hand : CursorShape::IBeam);
                    if (st->hoverGutterLine != -1 || st->hoverIntentionBulb) {
                        st->hoverGutterLine = -1;
                        st->hoverIntentionBulb = false;
                        requestRedraw();
                    }
                    const auto& diags = st->model->diagnostics();
                    if (!diags.empty()) {
                        const size_t hoverPos = detail::hitTestEditorDocPos(*st, e.pos);
                        size_t foundIdx = SIZE_MAX;
                        for (size_t i = 0; i < diags.size(); ++i) {
                            const size_t df = diags[i].from;
                            if (df > hoverPos) break;
                            const size_t dt = std::max(diags[i].to, df + 1);
                            if (hoverPos <= dt) {
                                foundIdx = i;
                                break;
                            }
                        }
                        if (foundIdx != st->hoverDiagIndex) {
                            st->hoverDiagIndex = foundIdx;
                            if (foundIdx != SIZE_MAX) {
                                st->diagTipOpen = true;
                                st->hoverDiag = diags[foundIdx];
                                st->diagTipPos = e.windowPos;
                            } else {
                                st->diagTipOpen = false;
                            }
                            requestCompose();
                        }
                    }
                    // 鼠标停驻防抖悬停事件（用于 LSP Hover 文档或调试变量求值）
                    if (st->onHover) {
                        st->hoverPendingWinPos = e.windowPos;
                        st->hoverPendingLocalPos = e.pos;
                        const uint64_t ticket = ++st->hoverTicket;
                        const double delaySec = static_cast<double>(std::max(50, st->hoverDelayMs)) / 1000.0;
                        std::weak_ptr<detail::CodeEditorViewState> weakSt = st;
                        postDelayed(delaySec, [weakSt, ticket]() {
                            auto s = weakSt.lock();
                            if (!s || s->hoverTicket != ticket || !s->onHover || !s->model) return;
                            const size_t off = detail::hitTestEditorDocPos(*s, s->hoverPendingLocalPos);
                            const editor::LineInfo hli = s->model->lineAt(off);
                            CodeEditorHoverEvent hev;
                            hev.byteOffset = off;
                            hev.line = hli.number;
                            hev.col = (off >= hli.from) ? (off - hli.from + 1) : 1;
                            hev.screenDip = s->hoverPendingWinPos;
                            hev.leaving = false;
                            s->hoverActive = true;
                            s->onHover(hev);
                        });
                    }
                }
                return false;
            }

            case EventType::PointerUp: {
                const bool wasBarDrag = st->vBar.dragging || st->hBar.dragging;
                st->draggingText = false;
                st->draggingColumn = false;
                st->vBar.setDragging(false);
                st->hBar.setDragging(false);
                st->draggingMinimap = false;
                if (wasBarDrag) {
                    const Point absPos{ e.bounds.x + e.pos.x, e.bounds.y + e.pos.y };
                    const bool overV = st->vBar.active() && st->vBar.trackRect.contains(absPos);
                    const bool overH = !overV && st->hBar.active() && st->hBar.trackRect.contains(absPos);
                    st->vBar.setHovered(overV);
                    st->hBar.setHovered(overH);
                    window().setCursor((overV || overH) ? CursorShape::Arrow
                                                        : (st->lastCodeArea.contains(absPos) ? CursorShape::IBeam
                                                                                             : CursorShape::Arrow));
                    requestRedraw();
                }
                return false;
            }

            case EventType::PointerLeave:
                ++st->hoverTicket;
                if (st->hoverActive) {
                    st->hoverActive = false;
                    if (st->onHover) {
                        CodeEditorHoverEvent leaveEv;
                        leaveEv.leaving = true;
                        st->onHover(leaveEv);
                    }
                }
                if (st->hoverGutterLine != -1 || st->hoverIntentionBulb || st->hoverStickyIdx != -1 ||
                    st->ctrlHoverWordFrom != 0 || st->ctrlHoverWordTo != 0 ||
                    st->vBar.setHovered(false) || st->hBar.setHovered(false)) {
                    st->hoverGutterLine = -1;
                    st->hoverIntentionBulb = false;
                    st->hoverStickyIdx = -1;
                    st->ctrlHoverWordFrom = 0;
                    st->ctrlHoverWordTo = 0;
                    requestRedraw();
                }
                window().setCursor(CursorShape::Arrow);
                if (st->diagTipOpen) {
                    st->diagTipOpen = false;
                    st->hoverDiagIndex = SIZE_MAX;
                    requestCompose();
                }
                return false;

            case EventType::KeyDown:
                ++st->hoverTicket;
                if (st->hoverActive) {
                    st->hoverActive = false;
                    if (st->onHover) {
                        CodeEditorHoverEvent leaveEv;
                        leaveEv.leaving = true;
                        st->onHover(leaveEv);
                    }
                }
                return detail::handleCodeEditorKeyDown(st, vis->fontSize, e);

            case EventType::Char: {
                if (st->readOnly || (e.ctrl && !e.alt)) return false;
                wchar_t scratch = 0;
                const std::wstring_view raw = e.charText(scratch);
                if (raw.empty()) return false;
                if (raw.size() == 1 && (raw[0] < 0x20 || raw[0] == 0x7F)) return false;
                std::wstring piece;
                if constexpr (sizeof(wchar_t) == 2) {
                    if (raw.size() == 1 && raw[0] >= 0xD800 && raw[0] <= 0xDBFF) {
                        st->pendingHighSurrogate = raw[0];
                        e.stop();
                        return true;
                    }
                    if (raw.size() == 1 && raw[0] >= 0xDC00 && raw[0] <= 0xDFFF && st->pendingHighSurrogate != 0) {
                        piece.push_back(st->pendingHighSurrogate);
                        piece.push_back(raw[0]);
                        st->pendingHighSurrogate = 0;
                    } else {
                        st->pendingHighSurrogate = 0;
                        piece.assign(raw);
                    }
                } else {
                    piece.assign(raw);
                }
                const std::string utf8 = el::detail::wideToUtf8(piece);
                st->colBlockActive = false;
                st->model->insertText(utf8, true);
                detail::ensurePrimaryCaretVisible(*st);
                detail::restartCaretBlink(st);
                if (st->enableAutocomplete && utf8.size() == 1) {
                    const char ch = utf8[0];
                    const bool isIdent = ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_');
                    const bool isTrigger = (ch == '.' || ch == '>' || ch == ':');
                    if (isIdent || isTrigger) {
                        detail::triggerAutocomplete(*st, false, isTrigger ? ch : '\0');
                    } else if (st->acOpen) {
                        st->acOpen = false;
                        ++st->acGeneration;
                        st->acItems.clear();
                        requestCompose();
                    }
                } else if (st->acOpen) {
                    st->acOpen = false;
                    ++st->acGeneration;
                    st->acItems.clear();
                    requestCompose();
                }
                requestRedraw();
                e.stop();
                return true;
            }

            case EventType::CompositionUpdate: {
                if (st->readOnly) return false;
                if (st->acOpen) {
                    st->acOpen = false;
                    st->acItems.clear();
                    requestCompose();
                }
                st->composition.assign(e.text ? e.text : L"", static_cast<size_t>(std::max(0, e.textLength)));
                detail::syncEditorImePosition(*st);
                if (st->peekLine > 0 && st->peekHeight > 0.f) requestCompose();
                requestRedraw();
                e.stop();
                return true;
            }

            case EventType::CompositionCommit: {
                if (st->readOnly) return false;
                st->composition.clear();
                if (e.text && e.textLength > 0) {
                    st->colBlockActive = false;
                    std::wstring committed(e.text, static_cast<size_t>(e.textLength));
                    st->model->insertText(el::detail::wideToUtf8(committed), false);
                    detail::ensurePrimaryCaretVisible(*st);
                    detail::restartCaretBlink(st);
                }
                requestRedraw();
                e.stop();
                return true;
            }

            case EventType::DropFiles: {
                if (st->onDropFiles && e.files && e.fileCount > 0) {
                    std::vector<std::wstring> paths;
                    paths.reserve(static_cast<size_t>(e.fileCount));
                    for (int i = 0; i < e.fileCount; ++i) {
                        if (e.files[i] && *e.files[i]) paths.emplace_back(e.files[i]);
                    }
                    if (!paths.empty()) {
                        st->onDropFiles(paths);
                        e.stop();
                        return true;
                    }
                }
                return false;
            }

            default:
                return false;
        }
    };

    NodeRef editorNode;
    const bool hasPeek = props.peekOverlay && props.peekOverlay->afterLogicalLine > 0 &&
                         props.peekOverlay->height > 0.f && props.peekOverlay->content;
    if (hasPeek) {
        detail::ensureEditorHeightMap(*st, std::max(120.f, st->lastCodeArea.w));
        const float relGapY = st->heightMap.yForGap(1);
        const float gapTop = detail::kEditorPadY - st->scrollY + std::max(0.f, relGapY);
        const float annotW = (st->annotationGutterWidth > 0.f && st->annotationProvider) ? st->annotationGutterWidth : 0.f;
        const bool reserveBulb = static_cast<bool>(st->onIntentionBulbClick) || st->intentionBulb.line > 0;
        const float gutterW =
            detail::computeEditorGutterWidth(*st, props.showLineNumbers, props.showFoldGutter,
                                             !st->gutterMarkers.empty(), static_cast<bool>(st->lineDiffProvider), annotW,
                                             reserveBulb);
        const float gapX = gutterW + (props.framed ? 1.f : 0.f);
        const float rightPad = (props.showMinimap ? props.minimapWidth : 0.f) + 14.f;
        const float codeH = std::max(st->peekHeight + 20.f, st->lastCodeArea.h);
        Stack(std::move(m).clipContent(), [&] {
            editorNode = Emit(spec, Mod().fillMaxSize());
            if (gapTop + st->peekHeight > 0.f && gapTop < codeH) {
                Box(Mod().margin(Edges{ gapX, gapTop, rightPad, 0.f })
                         .fillMaxWidth()
                         .fixedHeight(st->peekHeight)
                         .clipContent(),
                    props.peekOverlay->content);
            }
        });
    } else {
        editorNode = Emit(spec, m);
    }
    st->lastNodeRef = editorNode;
    const CodeEditorTheme& overlayTheme =
        props.theme ? *props.theme : defaultCodeEditorTheme(Theme::current().dark());
    detail::emitCodeEditorOverlays(st, editorNode, overlayTheme);
}

}  // namespace el::ui
