// CodeEditor 浮层组件：查找/替换浮层条、跳转行条、自动补全弹窗与诊断悬停提示（全部复用 EmitOverlay）。
#include "code_editor_internal.h"

#include "el/core/animation.h"
#include "el/core/input.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/input.h"
#include "el/widgets/markdown.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "overlay_common.h"
#include "utf.h"

#include <algorithm>
#include <string>

namespace el::ui::detail {

void refreshSearchResults(CodeEditorViewState& st, bool jumpToNearest) {
    if (!st.model) return;
    st.searchOpt.query = el::detail::wideToUtf8(st.searchQueryWide);
    st.searchOpt.replacement = el::detail::wideToUtf8(st.replaceWide);
    st.searchRes = st.model->search(st.searchOpt);
    st.searchBuiltRev = st.model->docVersion();

    if (st.searchRes.matches.empty()) {
        st.activeMatchIdx = -1;
        return;
    }
    const size_t caret = st.model->selection().main().from();
    int nearest = 0;
    for (size_t i = 0; i < st.searchRes.matches.size(); ++i) {
        if (st.searchRes.matches[i].from >= caret) {
            nearest = static_cast<int>(i);
            break;
        }
    }
    st.activeMatchIdx = nearest;
    if (jumpToNearest) {
        const auto& m = st.searchRes.matches[static_cast<size_t>(nearest)];
        editor::TransactionSpec tr;
        tr.selection = editor::EditorSelection::single(m.from, m.to);
        tr.addToHistory = false;
        st.model->dispatch(tr);
        ensurePrimaryCaretVisible(st);
    }
}

void jumpToSearchMatch(CodeEditorViewState& st, int delta) {
    if (!st.model) return;
    if (st.searchBuiltRev != st.model->docVersion()) {
        refreshSearchResults(st, false);
    }
    if (st.searchRes.matches.empty()) return;
    const int n = static_cast<int>(st.searchRes.matches.size());
    if (st.activeMatchIdx < 0 || st.activeMatchIdx >= n) {
        st.activeMatchIdx = delta >= 0 ? 0 : (n - 1);
    } else {
        st.activeMatchIdx = (st.activeMatchIdx + delta % n + n) % n;
    }
    const auto& m = st.searchRes.matches[static_cast<size_t>(st.activeMatchIdx)];
    editor::TransactionSpec tr;
    tr.selection = editor::EditorSelection::single(m.from, m.to);
    tr.addToHistory = false;
    st.model->dispatch(tr);
    ensurePrimaryCaretVisible(st);
    requestRedraw();
}

void triggerAutocomplete(CodeEditorViewState& st, bool explicitTrigger, char triggerChar) {
    if (!st.model || !st.enableAutocomplete || st.readOnly) {
        if (st.acOpen) {
            st.acOpen = false;
            ++st.acGeneration;
            st.acItems.clear();
            requestCompose();
        }
        return;
    }
    const size_t pos = st.model->selection().main().head;
    size_t replaceFrom = pos;
    auto items = st.model->computeCompletions(pos, explicitTrigger, &replaceFrom, 32, triggerChar);
    if (items.empty()) {
        if (st.acOpen) {
            st.acOpen = false;
            ++st.acGeneration;
            st.acItems.clear();
            requestCompose();
        }
        return;
    }
    st.acItems = std::move(items);
    st.acReplaceFrom = replaceFrom;
    st.acSelected = 0;
    st.acResolvedIdx = -1;
    ++st.acGeneration;
    st.acOpen = true;
    requestCompose();
}

bool commitAutocomplete(CodeEditorViewState& st) {
    if (!st.acOpen || st.acItems.empty() || !st.model) return false;
    const int idx = std::clamp(st.acSelected, 0, static_cast<int>(st.acItems.size()) - 1);
    const auto& item = st.acItems[static_cast<size_t>(idx)].item;
    const std::string& rawInsert = item.insertText.empty() ? item.label : item.insertText;
    const size_t docLen = st.model->doc().length();
    const size_t head = st.model->selection().main().head;
    size_t from = head;
    size_t to = head;

    if (item.replaceRange.has_value()) {
        from = std::min(item.replaceRange->from, docLen);
        to = std::clamp(item.replaceRange->to, from, docLen);
    } else {
        const editor::LineInfo headLine = st.model->doc().lineAt(head);
        size_t rel = head - headLine.from;
        while (rel > 0) {
            const unsigned char ch = static_cast<unsigned char>(headLine.text[rel - 1]);
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '_') {
                --rel;
            } else {
                break;
            }
        }
        from = headLine.from + rel;
        if (st.acReplaceFrom > from && st.acReplaceFrom <= head) {
            from = st.acReplaceFrom;
        }
    }

    const bool maybeSnippet = item.isSnippet || (item.kind == "snippet") || (rawInsert.find('$') != std::string::npos);
    editor::ExpandedSnippet snip;
    if (maybeSnippet) {
        snip = editor::parseSnippet(rawInsert);
    }

    const std::string& finalInsert = maybeSnippet ? snip.text : rawInsert;
    // 先关闭旧 snippet 防止本次 dispatch 映射旧占位符
    st.snippetActive = false;
    st.snippetStops.clear();

    // 合并主替换编辑与全部附加编辑（如自动导包 #include）为单次原子事务，单次 Ctrl+Z 整体撤销
    std::vector<editor::ChangeSpec> allChanges;
    allChanges.reserve(1 + item.additionalEdits.size());
    int64_t shiftBeforeMain = 0;
    for (const auto& ae : item.additionalEdits) {
        const size_t af = std::min(ae.from, docLen);
        const size_t at = std::clamp(ae.to, af, docLen);
        // 跳过与主编辑重叠的非法附加区间，防止 ChangeSet 构造冲突
        if (at > from && af < to) continue;
        allChanges.push_back(editor::ChangeSpec{ af, at, ae.newText });
        if (at <= from) {
            shiftBeforeMain += static_cast<int64_t>(ae.newText.size()) - static_cast<int64_t>(at - af);
        }
    }
    allChanges.push_back(editor::ChangeSpec{ from, to, finalInsert });
    std::stable_sort(allChanges.begin(), allChanges.end(), [](const editor::ChangeSpec& a, const editor::ChangeSpec& b) {
        if (a.from != b.from) return a.from < b.from;
        return a.to < b.to;
    });
    const size_t mainStartAfter = static_cast<size_t>(std::max<int64_t>(0, static_cast<int64_t>(from) + shiftBeforeMain));

    editor::TransactionSpec tr;
    tr.changes = std::move(allChanges);
    if (maybeSnippet && snip.hasTabstops()) {
        const auto& s0 = snip.stops[0];
        tr.selection = editor::EditorSelection::single(mainStartAfter + s0.from, mainStartAfter + s0.to);
    } else {
        tr.selection = editor::EditorSelection::cursor(mainStartAfter + finalInsert.size());
    }
    tr.isolateHistory = editor::HistoryIsolation::Full;
    tr.userEvent = "input.complete";
    st.model->dispatch(tr);

    if (maybeSnippet && snip.stops.size() > 1) {
        for (const auto& stop : snip.stops) {
            st.snippetStops.emplace_back(mainStartAfter + stop.from, mainStartAfter + stop.to);
        }
        st.snippetStopIdx = 0;
        st.snippetActive = true;
    }

    st.acOpen = false;
    ++st.acGeneration;
    st.acItems.clear();
    ensurePrimaryCaretVisible(st);
    requestCompose();
    requestRedraw();
    return true;
}

bool advanceSnippetStop(CodeEditorViewState& st, int delta) {
    if (!st.snippetActive || st.snippetStops.empty() || !st.model) return false;
    const int nextIdx = static_cast<int>(st.snippetStopIdx) + delta;
    if (nextIdx < 0 || nextIdx >= static_cast<int>(st.snippetStops.size())) {
        st.snippetActive = false;
        st.snippetStops.clear();
        return false;
    }
    st.snippetStopIdx = static_cast<size_t>(nextIdx);
    const auto [sFrom, sTo] = st.snippetStops[st.snippetStopIdx];
    const size_t docLen = st.model->doc().length();
    editor::TransactionSpec tr;
    tr.selection = editor::EditorSelection::single(std::min(sFrom, docLen), std::min(sTo, docLen));
    tr.addToHistory = false;
    st.model->dispatch(tr);
    if (st.snippetStopIdx + 1 >= st.snippetStops.size()) {
        // 到达最终落点 $0 后自动结束片段跳转
        st.snippetActive = false;
        st.snippetStops.clear();
    }
    ensurePrimaryCaretVisible(st);
    requestRedraw();
    return true;
}

namespace {

Color kindBadgeColor(std::string_view kind, const CodeEditorTheme& t) {
    if (kind == "keyword") return t.keyword;
    if (kind == "type" || kind == "class" || kind == "struct" || kind == "enum" || kind == "interface") return t.type;
    if (kind == "func" || kind == "method" || kind == "ctor") return t.function;
    if (kind == "const" || kind == "enumMember") return t.constant;
    if (kind == "snippet") return t.macro;
    if (kind == "namespace" || kind == "module") return t.preproc;
    if (kind == "field" || kind == "property") return t.property;
    return t.variable;
}

const wchar_t* kindBadgeIcon(std::string_view kind) {
    if (kind == "keyword") return L"hash";
    if (kind == "type" || kind == "class" || kind == "struct" || kind == "interface") return L"layers";
    if (kind == "enum" || kind == "enumMember") return L"brackets";
    if (kind == "func" || kind == "method" || kind == "ctor") return L"sigma";
    if (kind == "const") return L"lock";
    if (kind == "snippet") return L"sparkles";
    if (kind == "namespace" || kind == "module") return L"package";
    if (kind == "field" || kind == "property") return L"braces";
    return L"code";
}

PresenceSpec editorPopupPresence() {
    PresenceSpec sp;
    sp.enterMs = 130;
    sp.exitMs = 90;
    sp.enterCurve = Easing::EaseOut;
    sp.exitCurve = Easing::EaseIn;
    return sp;
}

}  // namespace

void emitCodeEditorOverlays(const std::shared_ptr<CodeEditorViewState>& st, NodeRef editorNode,
                            const CodeEditorTheme& theme) {
    if (!st || !st->model) return;
    const bool en = (locale().close != L"关闭");
    const Color panelBg = Tok::color(Tk::kColorBgCard);
    const Color panelBorder = Tok::color(Tk::kColorBorderBase);
    const Color activeRowBg = Tok::color(Tk::kColorPrimary).withAlpha(Theme::current().dark() ? 0.24f : 0.14f);

    // 1. 查找 / 替换浮层条（带 UsePresence 过渡、Preserve Case AB 与选区内查找 Sel）
    Key(0xCE001001ull, [&]() {
        const bool showSearch = st->searchOpen && st->lastBounds.w > 120.f;
        const PresenceState ps = UsePresence(showSearch, editorPopupPresence());
        if (!ps.mounted) return;
        const float barW = std::min(490.f, std::max(300.f, st->lastBounds.w - 28.f));
        const Point barPos{ st->lastBounds.right() - barW - 14.f, st->lastBounds.y + 8.f };

        OverlaySpec ov;
        ov.z = 1100;
        ov.placement = Placement::AtPoint;
        ov.at = barPos;
        ov.dismissOnOutsideClick = false;
        ov.onDismiss = [st, editorNode]() {
            st->searchOpen = false;
            st->replaceOpen = false;
            requestFocus(editorNode, false);
            requestCompose();
        };

        auto vis = std::make_shared<detail::SurfaceVisual>();
        vis->radius = 8.f;
        vis->bg = panelBg;
        vis->border = panelBorder;
        EmitSpec shell;
        shell.layout = LayoutKind::Column;
        shell.hitTestable = true;
        shell.visual = vis;
        shell.draw = detail::drawSurface;
        EmitOverlay(
            ov, shell,
            Mod()
                .fixedWidth(barW)
                .padding(8.f)
                .gapSize(6.f)
                .opacity(ps.opacity)
                .translate(0.f, -6.f * (1.f - ps.progress)),
            [st, editorNode, en]() {
                Row(Mod().gapSize(4.f).alignItems(Align::Center).fillMaxWidth(), [&]() {
                    Input({ .value = st->searchQueryWide,
                            .placeholder = en ? L"Find..." : L"查找…",
                            .onChange = [st](std::wstring v) {
                                st->searchQueryWide = std::move(v);
                                refreshSearchResults(*st, true);
                                requestCompose();
                                requestRedraw();
                            },
                            .onSubmit = [st]() {
                                if (!st->searchQueryWide.empty() &&
                                    (st->searchHistory.empty() || st->searchHistory.front() != st->searchQueryWide)) {
                                    st->searchHistory.insert(st->searchHistory.begin(), st->searchQueryWide);
                                    if (st->searchHistory.size() > 16) st->searchHistory.resize(16);
                                }
                                jumpToSearchMatch(*st, 1);
                            },
                            .size = ControlSize::Sm,
                            .onKeyDown = [st, editorNode](Event& ev) {
                                if (ev.vk == Key::kEscape) {
                                    st->searchOpen = false;
                                    st->replaceOpen = false;
                                    requestFocus(editorNode, false);
                                    requestCompose();
                                    requestRedraw();
                                    ev.stop();
                                    return true;
                                }
                                if (ev.vk == Key::kF3 || (ev.vk == Key::kEnter && ev.shift)) {
                                    jumpToSearchMatch(*st, ev.shift ? -1 : 1);
                                    ev.stop();
                                    return true;
                                }
                                if (ev.alt && ev.vk == Key::kDown && !st->searchHistory.empty()) {
                                    st->searchQueryWide = st->searchHistory.front();
                                    refreshSearchResults(*st, true);
                                    requestCompose();
                                    ev.stop();
                                    return true;
                                }
                                return false;
                            },
                            .autoFocus = std::exchange(st->pendingSearchFocus, false) },
                          Mod().growWeight(1.f));

                    std::wstring badge;
                    TokenId badgeCol = Tk::kColorTextSecondary;
                    if (!st->searchRes.regexError.empty()) {
                        badge = en ? L"Bad Regex" : L"正则错误";
                        badgeCol = Tk::kColorDanger;
                    } else if (!st->searchQueryWide.empty()) {
                        if (st->searchRes.matches.empty()) {
                            badge = L"0/0";
                        } else {
                            badge = std::to_wstring(std::max(1, st->activeMatchIdx + 1)) + L"/" +
                                    std::to_wstring(st->searchRes.matches.size()) +
                                    (st->searchRes.truncated ? L"+" : L"");
                        }
                    }
                    if (!badge.empty()) {
                        Text(TextProps{ .content = badge, .font = Tk::kFontSizeXs, .color = badgeCol, .wrap = false },
                             Mod().padding(4.f, 2.f));
                    }

                    auto toggleChip = [&](const wchar_t* lbl, bool active, std::function<void()> onClick) {
                        Button({ .label = lbl,
                                 .type = active ? ButtonType::Primary : ButtonType::Default,
                                 .size = ControlSize::Sm,
                                 .onClick = std::move(onClick),
                                 .plain = active });
                    };
                    toggleChip(L"Aa", st->searchOpt.caseSensitive, [st]() {
                        st->searchOpt.caseSensitive = !st->searchOpt.caseSensitive;
                        refreshSearchResults(*st, true);
                        requestCompose();
                        requestRedraw();
                    });
                    toggleChip(L"W", st->searchOpt.wholeWord, [st]() {
                        st->searchOpt.wholeWord = !st->searchOpt.wholeWord;
                        refreshSearchResults(*st, true);
                        requestCompose();
                        requestRedraw();
                    });
                    toggleChip(L".*", st->searchOpt.regex, [st]() {
                        st->searchOpt.regex = !st->searchOpt.regex;
                        refreshSearchResults(*st, true);
                        requestCompose();
                        requestRedraw();
                    });
                    toggleChip(L"Sel", st->searchOpt.inSelection, [st]() {
                        st->searchOpt.inSelection = !st->searchOpt.inSelection;
                        if (st->searchOpt.inSelection) {
                            const auto& m = st->model->selection().main();
                            st->searchOpt.rangeFrom = m.from();
                            st->searchOpt.rangeTo = m.to();
                        }
                        refreshSearchResults(*st, true);
                        requestCompose();
                        requestRedraw();
                    });
                    Button({ .label = L"↑", .size = ControlSize::Sm, .onClick = [st]() { jumpToSearchMatch(*st, -1); } });
                    Button({ .label = L"↓", .size = ControlSize::Sm, .onClick = [st]() { jumpToSearchMatch(*st, 1); } });
                    Button({ .label = L"×",
                             .type = ButtonType::Text,
                             .size = ControlSize::Sm,
                             .onClick = [st, editorNode]() {
                                 st->searchOpen = false;
                                 st->replaceOpen = false;
                                 requestFocus(editorNode, false);
                                 requestCompose();
                                 requestRedraw();
                             } });
                });

                if (st->replaceOpen && !st->readOnly) {
                    Row(Mod().gapSize(4.f).alignItems(Align::Center).fillMaxWidth(), [&]() {
                        Input({ .value = st->replaceWide,
                                .placeholder = en ? L"Replace with..." : L"替换为…",
                                .onChange = [st](std::wstring v) {
                                    st->replaceWide = std::move(v);
                                    st->searchOpt.replacement = el::detail::wideToUtf8(st->replaceWide);
                                    requestCompose();
                                },
                                .size = ControlSize::Sm,
                                .onKeyDown = [st, editorNode](Event& ev) {
                                    if (ev.vk == Key::kEscape) {
                                        st->searchOpen = false;
                                        st->replaceOpen = false;
                                        requestFocus(editorNode, false);
                                        requestCompose();
                                        requestRedraw();
                                        ev.stop();
                                        return true;
                                    }
                                    return false;
                                } },
                              Mod().growWeight(1.f));
                        Button({ .label = L"AB",
                                 .type = st->searchOpt.preserveCase ? ButtonType::Primary : ButtonType::Default,
                                 .size = ControlSize::Sm,
                                 .onClick = [st]() {
                                     st->searchOpt.preserveCase = !st->searchOpt.preserveCase;
                                     requestCompose();
                                 },
                                 .plain = st->searchOpt.preserveCase });
                        Button({ .label = en ? L"Replace" : L"替换",
                                 .size = ControlSize::Sm,
                                 .onClick = [st]() {
                                     if (st->searchBuiltRev != st->model->docVersion()) {
                                         refreshSearchResults(*st, false);
                                     }
                                     if (st->activeMatchIdx >= 0 &&
                                         static_cast<size_t>(st->activeMatchIdx) < st->searchRes.matches.size()) {
                                         st->searchOpt.replacement = el::detail::wideToUtf8(st->replaceWide);
                                         st->model->replaceCurrent(
                                             st->searchOpt,
                                             st->searchRes.matches[static_cast<size_t>(st->activeMatchIdx)]);
                                         refreshSearchResults(*st, true);
                                         requestCompose();
                                         requestRedraw();
                                     }
                                 } });
                        Button({ .label = en ? L"All" : L"全部",
                                 .type = ButtonType::Primary,
                                 .size = ControlSize::Sm,
                                 .onClick = [st]() {
                                     st->searchOpt.replacement = el::detail::wideToUtf8(st->replaceWide);
                                     st->model->replaceAll(st->searchOpt);
                                     refreshSearchResults(*st, false);
                                     requestCompose();
                                     requestRedraw();
                                 } });
                    });
                }
            });
    });

    // 2. 跳转行浮层条（Ctrl+G，跳行后触发目标行脉冲闪烁）
    Key(0xCE001002ull, [&]() {
        const bool showGoto = st->gotoLineOpen && st->lastBounds.w > 120.f;
        const PresenceState ps = UsePresence(showGoto, editorPopupPresence());
        if (!ps.mounted) return;
        const float barW = 240.f;
        const Point pos{ st->lastBounds.x + (st->lastBounds.w - barW) * 0.5f, st->lastBounds.y + 8.f };
        OverlaySpec ov;
        ov.z = 1110;
        ov.placement = Placement::AtPoint;
        ov.at = pos;
        ov.dismissOnOutsideClick = true;
        ov.onDismiss = [st, editorNode]() {
            st->gotoLineOpen = false;
            requestFocus(editorNode, false);
            requestCompose();
        };
        auto vis = std::make_shared<detail::SurfaceVisual>();
        vis->radius = 8.f;
        vis->bg = panelBg;
        vis->border = panelBorder;
        EmitSpec shell;
        shell.layout = LayoutKind::Row;
        shell.hitTestable = true;
        shell.visual = vis;
        shell.draw = detail::drawSurface;
        EmitOverlay(
            ov, shell,
            Mod()
                .fixedWidth(barW)
                .padding(8.f)
                .gapSize(6.f)
                .opacity(ps.opacity)
                .translate(0.f, -6.f * (1.f - ps.progress)),
            [st, editorNode, en]() {
                const std::wstring ph = (en ? L"Line (1.." : L"行号 (1..") + std::to_wstring(st->model->lineCount()) + L")";
                Input({ .value = st->gotoLineWide,
                        .placeholder = ph,
                        .onChange = [st](std::wstring v) {
                            st->gotoLineWide = std::move(v);
                            requestCompose();
                        },
                        .onSubmit = [st, editorNode]() {
                            size_t target = 1;
                            try {
                                target = static_cast<size_t>(std::stoull(st->gotoLineWide));
                            } catch (...) {
                                target = 1;
                            }
                            target = std::clamp<size_t>(target, 1, std::max<size_t>(1, st->model->lineCount()));
                            st->gotoLineOpen = false;
                            if (auto ctrl = st->boundController.lock()) {
                                ctrl->flashLine(target, 500, 900, true);
                            } else {
                                scrollEditorToLine(*st, target, true);
                            }
                            requestFocus(editorNode, false);
                            requestCompose();
                            requestRedraw();
                        },
                        .size = ControlSize::Sm,
                        .onKeyDown = [st, editorNode](Event& ev) {
                            if (ev.vk == Key::kEscape) {
                                st->gotoLineOpen = false;
                                requestFocus(editorNode, false);
                                requestCompose();
                                ev.stop();
                                return true;
                            }
                            return false;
                        },
                        .autoFocus = std::exchange(st->pendingGotoFocus, false) },
                      Mod().growWeight(1.f));
            });
    });

    // 3. 自动补全弹窗（投影浮岛 + 彩色矢量分类图标 + 可滚动 Markdown 文档侧栏）
    Key(0xCE001003ull, [&]() {
        const bool showAc = st->acOpen && !st->acItems.empty();
        const PresenceState ps = UsePresence(showAc, editorPopupPresence());
        if (!ps.mounted || st->acItems.empty()) return;
        constexpr int kMaxShown = 8;
        const int count = static_cast<int>(std::min<size_t>(st->acItems.size(), kMaxShown));
        const int selIdx = std::clamp(st->acSelected, 0, static_cast<int>(st->acItems.size()) - 1);
        const int scrollStart = std::clamp(selIdx - kMaxShown + 1, 0,
                                           std::max(0, static_cast<int>(st->acItems.size()) - count));

        if (st->showCompletionDocs && (st->onResolveCompletionFull || st->onResolveCompletionDoc) &&
            st->acResolvedIdx != selIdx &&
            st->acItems[static_cast<size_t>(selIdx)].item.documentation.empty()) {
            st->acResolvedIdx = selIdx;
            const uint64_t gen = st->acGeneration;
            const uint64_t udata = st->acItems[static_cast<size_t>(selIdx)].item.userData;
            std::weak_ptr<CodeEditorViewState> weakSt = st;
            auto applyResolved = [weakSt, gen, selIdx, udata](std::string resolvedDoc,
                                                               std::vector<editor::TextEditRange> resolvedEdits) {
                if (resolvedDoc.empty() && resolvedEdits.empty()) return;
                auto s = weakSt.lock();
                if (!s || !s->acOpen || s->acGeneration != gen) return;
                if (selIdx < 0 || static_cast<size_t>(selIdx) >= s->acItems.size()) return;
                if (udata != 0 && s->acItems[static_cast<size_t>(selIdx)].item.userData != udata) return;
                auto& item = s->acItems[static_cast<size_t>(selIdx)].item;
                if (!resolvedDoc.empty()) item.documentation = std::move(resolvedDoc);
                if (!resolvedEdits.empty()) item.additionalEdits = std::move(resolvedEdits);
                requestCompose();
            };
            if (st->onResolveCompletionFull) {
                st->onResolveCompletionFull(st->acItems[static_cast<size_t>(selIdx)].item, std::move(applyResolved));
            } else {
                st->onResolveCompletionDoc(
                    st->acItems[static_cast<size_t>(selIdx)].item,
                    [cb = std::move(applyResolved)](std::string resolvedDoc) { cb(std::move(resolvedDoc), {}); });
            }
        }

        const auto& selItem = st->acItems[static_cast<size_t>(selIdx)].item;
        const bool showDocPane = st->showCompletionDocs && (!selItem.documentation.empty() || !selItem.detail.empty());
        const float listW = 320.f;
        const float docW = showDocPane ? 260.f : 0.f;
        const float popupW = listW + (showDocPane ? (docW + 1.f) : 0.f);
        const float itemH = 26.f;
        const float footerH = 20.f;
        const float popupH = static_cast<float>(count) * itemH + footerH + 10.f;
        const Size winSz = window().size();
        const float rightBound = (winSz.w > 120.f) ? winSz.w : st->lastBounds.right();
        const float bottomBound = (winSz.h > 120.f) ? winSz.h : st->lastBounds.bottom();
        float px = st->acCaretWindowRect.x;
        float py = st->acCaretWindowRect.bottom() + 4.f;
        if (px + popupW > rightBound - 8.f) px = std::max(8.f, rightBound - popupW - 8.f);
        if (py + popupH > bottomBound - 8.f && st->acCaretWindowRect.y - popupH - 4.f > 8.f) {
            py = st->acCaretWindowRect.y - popupH - 4.f;
        }

        OverlaySpec ov;
        ov.z = 1120;
        ov.placement = Placement::AtPoint;
        ov.at = Point{ px, py };
        ov.dismissOnOutsideClick = true;
        ov.dismissIgnoreAnchor = true;
        ov.anchor = editorNode.p;
        ov.onDismiss = [st]() {
            st->acOpen = false;
            ++st->acGeneration;
            st->acItems.clear();
            requestCompose();
        };

        auto vis = std::make_shared<detail::SurfaceVisual>();
        vis->radius = 7.f;
        vis->bg = panelBg;
        vis->border = panelBorder;
        EmitSpec shell;
        shell.layout = LayoutKind::Row;
        shell.hitTestable = true;
        shell.visual = vis;
        shell.draw = detail::drawSurface;
        EmitOverlay(
            ov, shell,
            Mod().fixedWidth(popupW).opacity(ps.opacity).translate(0.f, 4.f * (1.f - ps.progress)),
            [st, count, scrollStart, selIdx, listW, docW, popupH, showDocPane, itemH, activeRowBg, panelBorder, theme]() {
                Column(Mod().fixedWidth(listW).padding(4.f), [&]() {
                    for (int i = 0; i < count; ++i) {
                        const int idx = scrollStart + i;
                        const auto& sc = st->acItems[static_cast<size_t>(idx)];
                        const bool selected = (idx == selIdx);
                        const Color badgeCol = kindBadgeColor(sc.item.kind, theme);

                        Box(Mod().fillMaxWidth().fixedHeight(itemH).padding(6.f, 0.f).radius(4.f)
                                .background(selected ? activeRowBg : Color(0u)),
                            [st, idx](Event& e) {
                                if (e.type == EventType::PointerDown) {
                                    st->acSelected = idx;
                                    commitAutocomplete(*st);
                                    e.stop();
                                    return true;
                                }
                                if (e.type == EventType::PointerEnter && st->acSelected != idx) {
                                    st->acSelected = idx;
                                    requestCompose();
                                }
                                return false;
                            },
                            [&]() {
                                Row(Mod().gapSize(6.f).alignItems(Align::Center).fillMaxWidth().fixedHeight(itemH), [&]() {
                                    Box(Mod().size(18.f, 18.f).radius(4.f).background(badgeCol.withAlpha(0.18f))
                                            .alignItems(Align::Center).justifyContent(Justify::Center),
                                        [&]() {
                                            Icon(IconProps{ .size = 11.f,
                                                            .name = kindBadgeIcon(sc.item.kind),
                                                            .customColor = badgeCol });
                                        });
                                    if (sc.matchedRanges.size() >= 2) {
                                        Row(Mod().gapSize(0.f).alignItems(Align::Center).growWeight(1.f), [&]() {
                                            const std::string& lbl = sc.item.label;
                                            size_t cur = 0;
                                            for (size_t ri = 0; ri + 1 < sc.matchedRanges.size(); ri += 2) {
                                                const size_t mf = std::min(sc.matchedRanges[ri], lbl.size());
                                                const size_t mt = std::min(sc.matchedRanges[ri + 1], lbl.size());
                                                if (mf > cur) {
                                                    Text(TextProps{ .content = el::detail::utf8ToWide(lbl.substr(cur, mf - cur)),
                                                                    .font = Tk::kFontSizeSm,
                                                                    .color = sc.item.deprecated ? Tk::kColorTextPlaceholder : Tk::kColorTextPrimary,
                                                                    .wrap = false });
                                                }
                                                if (mt > mf) {
                                                    Text(TextProps{ .content = el::detail::utf8ToWide(lbl.substr(mf, mt - mf)),
                                                                    .font = Tk::kFontSizeSm,
                                                                    .color = Tk::kColorPrimary,
                                                                    .wrap = false });
                                                }
                                                cur = mt;
                                            }
                                            if (cur < lbl.size()) {
                                                Text(TextProps{ .content = el::detail::utf8ToWide(lbl.substr(cur)),
                                                                .font = Tk::kFontSizeSm,
                                                                .color = sc.item.deprecated ? Tk::kColorTextPlaceholder : Tk::kColorTextPrimary,
                                                                .ellipsis = true,
                                                                .wrap = false });
                                            }
                                        });
                                    } else {
                                        Text(TextProps{ .content = el::detail::utf8ToWide(sc.item.label),
                                                        .font = Tk::kFontSizeSm,
                                                        .color = sc.item.deprecated ? Tk::kColorTextPlaceholder : Tk::kColorTextPrimary,
                                                        .ellipsis = true,
                                                        .wrap = false },
                                             Mod().growWeight(1.f));
                                    }
                                    if (!sc.item.detail.empty()) {
                                        Text(TextProps{ .content = el::detail::utf8ToWide(sc.item.detail),
                                                        .font = Tk::kFontSizeXs,
                                                        .color = Tk::kColorTextSecondary,
                                                        .ellipsis = true,
                                                        .wrap = false },
                                             Mod().maxSize(120.f, itemH));
                                    }
                                });
                            });
                    }
                    Box(Mod().fillMaxWidth().fixedHeight(1.f).background(panelBorder.withAlpha(0.55f)));
                    Row(Mod().fillMaxWidth().padding(6.f, 3.f).alignItems(Align::Center), [&]() {
                        Text(TextProps{ .content = L"↑↓ · Enter / Tab · Esc",
                                        .font = Tk::kFontSizeXs,
                                        .color = Tk::kColorTextPlaceholder,
                                        .wrap = false });
                    });
                });

                if (showDocPane) {
                    const auto& active = st->acItems[static_cast<size_t>(selIdx)].item;
                    Box(Mod().fixedWidth(1.f).fillMaxHeight().background(panelBorder.withAlpha(0.65f)));
                    Scroll(ScrollProps{}, Mod().fixedWidth(docW).fixedHeight(std::max(popupH, 160.f)), [&]() {
                        Column(Mod().fillMaxWidth().padding(8.f).gapSize(4.f), [&]() {
                            Text(TextProps{ .content = el::detail::utf8ToWide(active.label),
                                            .font = Tk::kFontSizeSm,
                                            .color = Tk::kColorPrimary,
                                            .ellipsis = true,
                                            .wrap = false });
                            if (!active.detail.empty()) {
                                Text(TextProps{ .content = el::detail::utf8ToWide(active.detail),
                                                .font = Tk::kFontSizeXs,
                                                .color = Tk::kColorTextSecondary,
                                                .wrap = true });
                            }
                            if (!active.documentation.empty()) {
                                Box(Mod().fillMaxWidth().fixedHeight(1.f).background(panelBorder.withAlpha(0.45f)));
                                const std::wstring docTextW = el::detail::utf8ToWide(active.documentation);
                                MarkdownProps mp;
                                mp.markdown = docTextW;
                                mp.fontSize = 12.f;
                                mp.lineHeightScale = 1.4f;
                                mp.blockGap = 4.f;
                                mp.enableMermaid = false;
                                mp.enableLatex = false;
                                mp.showCodeBlockHeader = false;
                                mp.enableCodeCollapse = false;
                                mp.enableCodeLineNumber = false;
                                mp.selectable = true;
                                Markdown(mp, Mod().fillMaxWidth());
                            }
                        });
                    });
                }
            });
    });

    // 4. 诊断悬停气泡
    Key(0xCE001004ull, [&]() {
        const bool showDiag = st->diagTipOpen && !st->hoverDiag.message.empty();
        const PresenceState ps = UsePresence(showDiag, editorPopupPresence());
        if (!ps.mounted || st->hoverDiag.message.empty()) return;
        Color sevBorder = theme.diagError;
        TokenId sevTok = Tk::kColorDanger;
        const wchar_t* sevLabel = en ? L"Error" : L"错误";
        switch (st->hoverDiag.severity) {
            case editor::Diagnostic::Severity::Error:
                sevBorder = theme.diagError;
                sevTok = Tk::kColorDanger;
                sevLabel = en ? L"Error" : L"错误";
                break;
            case editor::Diagnostic::Severity::Warning:
                sevBorder = theme.diagWarning;
                sevTok = Tk::kColorWarning;
                sevLabel = en ? L"Warning" : L"警告";
                break;
            case editor::Diagnostic::Severity::Info:
                sevBorder = theme.diagInfo;
                sevTok = Tk::kColorPrimary;
                sevLabel = en ? L"Info" : L"提示";
                break;
            case editor::Diagnostic::Severity::Hint:
                sevBorder = theme.diagHint;
                sevTok = Tk::kColorTextSecondary;
                sevLabel = en ? L"Hint" : L"建议";
                break;
        }
        OverlaySpec ov;
        ov.z = 1130;
        ov.placement = Placement::AtPoint;
        ov.at = Point{ st->diagTipPos.x, st->diagTipPos.y + 18.f };
        ov.dismissOnOutsideClick = false;
        auto vis = std::make_shared<detail::SurfaceVisual>();
        vis->radius = 6.f;
        vis->bg = panelBg;
        vis->border = sevBorder.withAlpha(0.75f);
        EmitSpec shell;
        shell.layout = LayoutKind::Row;
        shell.hitTestable = false;
        shell.visual = vis;
        shell.draw = detail::drawSurface;
        EmitOverlay(
            ov, shell,
            Mod()
                .maxSize(400.f, 160.f)
                .padding(10.f, 6.f)
                .gapSize(8.f)
                .opacity(ps.opacity),
            [st, sevTok, sevLabel]() {
                Text(TextProps{ .content = sevLabel, .font = Tk::kFontSizeXs, .color = sevTok, .wrap = false });
                Text(TextProps{ .content = el::detail::utf8ToWide(st->hoverDiag.message),
                                .font = Tk::kFontSizeXs,
                                .color = Tk::kColorTextPrimary,
                                .wrap = true });
                if (!st->hoverDiag.source.empty()) {
                    const std::wstring src = L"[" + el::detail::utf8ToWide(st->hoverDiag.source) + L"]";
                    Text(TextProps{ .content = src,
                                    .font = Tk::kFontSizeXs,
                                    .color = Tk::kColorTextSecondary,
                                    .wrap = false });
                }
            });
    });

    // 5. 右键上下文菜单（本地化文案 + onCopyText 剪贴板历史同步）
    Key(0xCE001005ull, [&]() {
        const PresenceState ps = UsePresence(st->ctxMenuOpen, editorPopupPresence());
        if (!ps.mounted) return;
        const float menuW = 204.f;
        OverlaySpec ov;
        ov.z = 1140;
        ov.placement = Placement::AtPoint;
        ov.at = st->ctxMenuPos;
        ov.dismissOnOutsideClick = true;
        ov.onDismiss = [st, editorNode]() {
            st->ctxMenuOpen = false;
            requestFocus(editorNode, false);
            requestCompose();
        };

        auto vis = std::make_shared<detail::SurfaceVisual>();
        vis->radius = 7.f;
        vis->bg = panelBg;
        vis->border = panelBorder;
        EmitSpec shell;
        shell.layout = LayoutKind::Column;
        shell.hitTestable = true;
        shell.visual = vis;
        shell.draw = detail::drawSurface;
        EmitOverlay(
            ov, shell,
            Mod().fixedWidth(menuW).padding(4.f).gapSize(1.f).opacity(ps.opacity),
            [st, editorNode, activeRowBg, panelBorder, en]() {
                int itemSeq = 0;
                auto menuRow = [&](const wchar_t* label, const wchar_t* shortcut, bool enabled,
                                   std::function<void()> action) {
                    const int rowId = itemSeq++;
                    const bool hov = enabled && (st->ctxMenuHover == rowId);
                    Box(Mod()
                            .fillMaxWidth()
                            .fixedHeight(26.f)
                            .padding(8.f, 0.f)
                            .radius(4.f)
                            .background(hov ? activeRowBg : Color(0u)),
                        [st, editorNode, enabled, rowId, action = std::move(action)](Event& e) {
                            if (e.type == EventType::PointerEnter && st->ctxMenuHover != rowId) {
                                st->ctxMenuHover = rowId;
                                requestCompose();
                                return false;
                            }
                            if (e.type == EventType::PointerLeave && st->ctxMenuHover == rowId) {
                                st->ctxMenuHover = -1;
                                requestCompose();
                                return false;
                            }
                            if (e.type == EventType::PointerDown && e.button == 0) {
                                st->ctxMenuOpen = false;
                                st->ctxMenuHover = -1;
                                if (enabled && action) action();
                                requestFocus(editorNode, false);
                                requestCompose();
                                requestRedraw();
                                e.stop();
                                return true;
                            }
                            return false;
                        },
                        [&]() {
                            Row(Mod().fillMaxWidth().fixedHeight(26.f).alignItems(Align::Center), [&]() {
                                Text(TextProps{ .content = label,
                                                .font = Tk::kFontSizeSm,
                                                .color = enabled ? Tk::kColorTextPrimary : Tk::kColorTextPlaceholder,
                                                .wrap = false },
                                     Mod().growWeight(1.f));
                                if (shortcut && *shortcut) {
                                    Text(TextProps{ .content = shortcut,
                                                    .font = Tk::kFontSizeXs,
                                                    .color = Tk::kColorTextSecondary,
                                                    .wrap = false });
                                }
                            });
                        });
                };
                auto divider = [&]() {
                    Box(Mod().fillMaxWidth().fixedHeight(1.f).margin(Edges(3.f, 4.f)).background(panelBorder.withAlpha(0.6f)));
                };

                const bool writable = !st->readOnly;
                menuRow(en ? L"Cut" : L"剪切", L"Ctrl+X", writable, [st]() {
                    const std::string cut = st->model->cutSelectedTextUtf8(true);
                    platform().setClipboardText(el::detail::utf8ToWide(cut));
                    if (st->onCopyText && !cut.empty()) st->onCopyText(cut);
                    ensurePrimaryCaretVisible(*st);
                });
                menuRow(en ? L"Copy" : L"复制", L"Ctrl+C", true, [st]() {
                    const std::string cp = st->model->selectedTextUtf8(true);
                    platform().setClipboardText(el::detail::utf8ToWide(cp));
                    if (st->onCopyText && !cp.empty()) st->onCopyText(cp);
                });
                menuRow(en ? L"Paste" : L"粘贴", L"Ctrl+V", writable, [st]() {
                    const std::wstring clip = platform().clipboardText();
                    if (!clip.empty()) {
                        st->model->pasteText(el::detail::wideToUtf8(clip));
                        ensurePrimaryCaretVisible(*st);
                    }
                });
                menuRow(en ? L"Select All" : L"全选", L"Ctrl+A", true, [st]() {
                    st->model->executeCommand(editor::EditorCommand::SelectAll);
                });
                divider();
                if (st->enableSearch) {
                    menuRow(en ? L"Find..." : L"查找…", L"Ctrl+F", true, [st]() {
                        st->searchOpen = true;
                        st->replaceOpen = false;
                        st->pendingSearchFocus = true;
                        refreshSearchResults(*st, false);
                    });
                    if (writable) {
                        menuRow(en ? L"Replace..." : L"替换…", L"Ctrl+R", true, [st]() {
                            st->searchOpen = true;
                            st->replaceOpen = true;
                            st->pendingSearchFocus = true;
                            refreshSearchResults(*st, false);
                        });
                    }
                }
                menuRow(en ? L"Go to Line..." : L"跳转到行…", L"Ctrl+G", true, [st]() {
                    st->gotoLineOpen = true;
                    st->pendingGotoFocus = true;
                    st->gotoLineWide = std::to_wstring(st->model->lineAt(st->model->selection().main().head).number);
                });
                divider();
                menuRow(en ? L"Toggle Line Comment" : L"切换行注释", L"Ctrl+/", writable, [st]() {
                    st->model->executeCommand(editor::EditorCommand::ToggleLineComment);
                });
                const bool isFolded = st->model->isLineFolded(st->ctxMenuLine);
                menuRow(isFolded ? (en ? L"Unfold Region" : L"展开当前代码块")
                                 : (en ? L"Fold Region" : L"折叠当前代码块"),
                        L"Ctrl+=", true, [st]() {
                            st->model->toggleFoldAtLine(st->ctxMenuLine);
                            st->heightMapRev = 0;
                        });
                menuRow(en ? L"Undo" : L"撤销", L"Ctrl+Z", writable && st->model->canUndo(), [st]() {
                    st->model->undo();
                    ensurePrimaryCaretVisible(*st);
                });
                menuRow(en ? L"Redo" : L"重做", L"Ctrl+Shift+Z", writable && st->model->canRedo(), [st]() {
                    st->model->redo();
                    ensurePrimaryCaretVisible(*st);
                });
                const bool canFormat = hasActiveDocumentFormatter(*st);
                if (canFormat) {
                    divider();
                    menuRow(en ? L"Format Document" : L"格式化文档", L"Ctrl+Alt+L", writable, [st]() {
                        formatCodeEditorDocument(*st);
                    });
                }
                if (!st->contextActions.empty()) {
                    bool anyVisible = false;
                    for (const auto& act : st->contextActions) {
                        if (!act.when || act.when()) {
                            if (!anyVisible) {
                                divider();
                                anyVisible = true;
                            }
                            menuRow(act.label.c_str(), act.shortcutHint.c_str(), true, act.onTrigger);
                        }
                    }
                }
            });
    });
}

}  // namespace el::ui::detail
