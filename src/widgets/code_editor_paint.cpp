// CodeEditor 渲染管线：正文可视行多色锚定绘制、IME 预编辑串、Gutter、Minimap、Sticky Scroll 与标尺。
#include "code_editor_internal.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace el::ui::detail {

namespace {

uint64_t mixRev(uint64_t a, uint64_t b) {
    a ^= b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2);
    return a;
}

Color resolveDiagColor(editor::Diagnostic::Severity sev, const CodeEditorTheme& t) {
    switch (sev) {
        case editor::Diagnostic::Severity::Error: return t.diagError;
        case editor::Diagnostic::Severity::Warning: return t.diagWarning;
        case editor::Diagnostic::Severity::Info: return t.diagInfo;
        case editor::Diagnostic::Severity::Hint: return t.diagHint;
    }
    return t.diagError;
}

Color resolveRainbowBracketColor(int8_t depth, bool dark, const CodeEditorTheme& t) {
    if (depth >= 6) return t.diagError;
    static const Color kDarkPalette[6] = {
        Color(0xFFFFD166u), Color(0xFFC084FCu), Color(0xFF38BDF8u),
        Color(0xFF4ADE80u), Color(0xFFFB923Cu), Color(0xFFF472B6u),
    };
    static const Color kLightPalette[6] = {
        Color(0xFF0369A1u), Color(0xFF7E22CEu), Color(0xFFB45309u),
        Color(0xFF15803Du), Color(0xFFBE185Du), Color(0xFF0F766Eu),
    };
    const int idx = std::clamp<int>(depth, 0, 5);
    return dark ? kDarkPalette[idx] : kLightPalette[idx];
}

void drawCurlyWave(Canvas& c, float x1, float x2, float baselineY, Color color) {
    if (x2 <= x1 + 1.f) return;
    Path p;
    constexpr float kStep = 3.f;
    constexpr float kAmp = 1.6f;
    float x = x1;
    bool up = true;
    p.moveTo(x, baselineY);
    while (x < x2) {
        const float nx = std::min(x2, x + kStep);
        p.lineTo(nx, up ? (baselineY - kAmp) : (baselineY + kAmp * 0.6f));
        x = nx;
        up = !up;
    }
    c.strokePath(p, color, 1.25f);
}

void drawFoldChevron(Canvas& c, float cx, float cy, bool folded, Color color) {
    Path p;
    if (folded) {
        p.moveTo(cx - 2.5f, cy - 4.f);
        p.lineTo(cx + 2.5f, cy);
        p.lineTo(cx - 2.5f, cy + 4.f);
    } else {
        p.moveTo(cx - 4.f, cy - 2.f);
        p.lineTo(cx, cy + 2.5f);
        p.lineTo(cx + 4.f, cy - 2.f);
    }
    c.strokePath(p, color, 1.4f);
}

}  // namespace

void drawCodeEditor(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CodeEditorVisual*>(raw);
    if (!v.st || !v.st->model) return;
    auto& st = *v.st;
    const CodeEditorTheme& theme = v.followSystemTheme ? defaultCodeEditorTheme(Theme::current().dark()) : v.theme;

    const float effectiveFontSize = std::clamp(v.fontSize + st.zoomDelta, 9.f, 26.f);
    const float effectiveLineH =
        std::max(12.f, std::round(v.lineHeight * (effectiveFontSize / std::max(1.f, v.fontSize))));
    st.lineHeight = effectiveLineH;
    ensureEditorMonoMetrics(st, v.fontFamily, effectiveFontSize, c.dpiScale());
    const float inset = v.framed ? 1.f : 0.f;
    const float radius = v.framed ? 8.f : 0.f;

    const uint64_t docFoldRev = mixRev(st.model->docVersion(), st.model->foldVersion());
    if (st.maxWidthRev != docFoldRev) {
        st.maxContentWidth = 0.f;
        st.maxWidthRev = docFoldRev;
    }

    if (v.framed) {
        const Color border = (v.state & kFocus) ? Tok::color(Tk::kColorPrimary) : theme.gutterBorder;
        c.fillRoundRect(v.bounds, radius, theme.background);
        c.strokeRoundRect(v.bounds, radius, border, 1.f);
    } else {
        c.fillRect(v.bounds, theme.background);
    }

    const Rect inner{ v.bounds.x + inset, v.bounds.y + inset,
                      std::max(0.f, v.bounds.w - inset * 2.f),
                      std::max(0.f, v.bounds.h - inset * 2.f) };
    if (inner.w <= 4.f || inner.h <= 4.f) return;

    st.frameWidgets.clear();
    st.frameLinks.clear();
    st.lastIntentionBulbRect = Rect{};
    const bool hasMarkers = !st.gutterMarkers.empty();
    const bool hasDiffBar = static_cast<bool>(st.lineDiffProvider);
    const float annotW = (st.annotationGutterWidth > 0.f && st.annotationProvider) ? st.annotationGutterWidth : 0.f;
    const bool reserveBulbSlot = static_cast<bool>(st.onIntentionBulbClick) || st.intentionBulb.line > 0;
    const float gutterW =
        computeEditorGutterWidth(st, v.showLineNumbers, v.showFoldGutter, hasMarkers, hasDiffBar, annotW,
                                 reserveBulbSlot);
    const float miniW = (v.showMinimap && inner.w > gutterW + v.minimapWidth + 140.f)
                            ? std::clamp(v.minimapWidth, 56.f, 160.f)
                            : 0.f;
    const Rect gutterRect{ inner.x, inner.y, std::min(gutterW, inner.w), inner.h };
    const Rect minimapRect{ inner.right() - miniW, inner.y, miniW, inner.h };
    const Rect codeArea{ inner.x + gutterRect.w, inner.y,
                         std::max(0.f, inner.w - gutterRect.w - minimapRect.w), inner.h };
    st.lastBounds = v.bounds;
    st.lastCodeArea = codeArea;
    st.lastMinimapRect = minimapRect;
    st.lastGutterW = gutterRect.w;

    ensureEditorHeightMap(st, codeArea.w);
    if (st.pendingFlashLine > 0) {
        const size_t targetLine = st.pendingFlashLine;
        const bool center = st.pendingFlashCenter;
        st.pendingFlashLine = 0;
        st.pendingScrollToCaret = false;
        scrollEditorToLine(st, targetLine, center);
        st.flashLine = targetLine;
        st.flashStartMs = editorMonotonicMs();
        requestPaintFrame();
    } else if (st.pendingScrollToCaret) {
        st.pendingScrollToCaret = false;
        ensurePrimaryCaretVisible(st);
    }
    const float totalH = st.heightMap.totalHeight() + kEditorPadY * 2.f;
    const float maxScrollY = std::max(0.f, totalH - codeArea.h);
    const double nowMs = editorMonotonicMs();
    if (st.hasTargetScrollY || st.hasTargetScrollX) {
        const float dt = static_cast<float>(std::clamp(nowMs - st.lastScrollAnimMs, 1.0, 48.0));
        st.lastScrollAnimMs = nowMs;
        const float k = 1.f - std::exp(-dt / 36.f);
        bool keepTick = false;
        if (st.hasTargetScrollY) {
            st.targetScrollY = std::clamp(st.targetScrollY, 0.f, maxScrollY);
            const float diffY = st.targetScrollY - st.scrollY;
            if (std::abs(diffY) <= 0.45f) {
                st.scrollY = st.targetScrollY;
                st.hasTargetScrollY = false;
            } else {
                st.scrollY += diffY * k;
                keepTick = true;
            }
            if (st.onScrollYChangedInternal) st.onScrollYChangedInternal(st.scrollY);
            if (st.peekLine > 0 && st.peekHeight > 0.f) requestCompose();
        }
        if (st.hasTargetScrollX) {
            const float diffX = st.targetScrollX - st.scrollX;
            if (std::abs(diffX) <= 0.45f) {
                st.scrollX = st.targetScrollX;
                st.hasTargetScrollX = false;
            } else {
                st.scrollX += diffX * k;
                keepTick = true;
            }
        }
        if (keepTick) requestPaintFrame();
    }
    st.scrollY = std::clamp(st.scrollY, 0.f, maxScrollY);
    if (st.wordWrap) st.scrollX = 0.f;

    const auto& doc = st.model->doc();
    const auto& sel = st.model->selection();
    const size_t primaryLine = doc.lineAt(sel.main().head).number;
    // 计算主光标所在行的缩进列，用于高亮活动作用域缩进参考线
    int activeIndentCol = 0;
    {
        const auto pli = doc.line(primaryLine);
        for (char ch : pli.text) {
            if (ch == ' ') ++activeIndentCol;
            else if (ch == '\t') activeIndentCol += st.tabSize - (activeIndentCol % st.tabSize);
            else break;
        }
    }
    const editor::BracketMatch bracketMatch =
        v.highlightBracketMatch ? st.model->activeBracketMatch() : editor::BracketMatch{};

    const size_t firstVisIdx = st.heightMap.visualLineAtY(std::max(0.f, st.scrollY - st.lineHeight));
    const size_t lastVisIdx =
        std::min(st.heightMap.totalVisualLines() - 1,
                 st.heightMap.visualLineAtY(st.scrollY + codeArea.h + st.lineHeight) + 1);
    const editor::VisualLineRef firstVRef = st.heightMap.visualLineInfo(doc, firstVisIdx);
    const editor::VisualLineRef lastVRef = st.heightMap.visualLineInfo(doc, lastVisIdx);

    // 视口可见逻辑行范围变化时，150ms 防抖推送给宿主（供按需拉取 Inlay Hints / Semantic Tokens）
    if (st.onVisibleRangeChanged &&
        (firstVRef.logicalLine != st.pendingVisFirstLine || lastVRef.logicalLine != st.pendingVisLastLine)) {
        st.pendingVisFirstLine = firstVRef.logicalLine;
        st.pendingVisLastLine = lastVRef.logicalLine;
        const uint64_t ticket = ++st.visRangeTicket;
        std::weak_ptr<CodeEditorViewState> weakSt = v.st;
        postDelayed(0.15, [weakSt, ticket]() {
            auto s = weakSt.lock();
            if (!s || s->visRangeTicket != ticket || !s->onVisibleRangeChanged) return;
            if (s->pendingVisFirstLine == s->lastVisibleFirstLine &&
                s->pendingVisLastLine == s->lastVisibleLastLine) {
                return;
            }
            s->lastVisibleFirstLine = s->pendingVisFirstLine;
            s->lastVisibleLastLine = s->pendingVisLastLine;
            s->onVisibleRangeChanged(s->lastVisibleFirstLine, s->lastVisibleLastLine);
        });
    }

    std::vector<editor::SearchMatch> selMatches;
    if (v.highlightSelectionMatches && !sel.main().empty() && sel.main().to() - sel.main().from() <= 64) {
        const std::string picked = doc.sliceString(sel.main().from(), sel.main().to());
        if (picked.find('\n') == std::string::npos && picked.find_first_not_of(" \t") != std::string::npos) {
            editor::SearchOptions so;
            so.query = picked;
            so.caseSensitive = true;
            selMatches = editor::searchMatchesInRange(doc, so, firstVRef.byteFrom, lastVRef.byteTo, 200);
        }
    }

    c.pushClip(inner);
    if (gutterRect.w > 0.f) {
        if (v.framed && radius > 1.f) {
            const float gr = std::max(0.f, radius - 1.f);
            c.fillRoundRect(gutterRect, Corners{ gr, 0.f, 0.f, gr }, theme.gutterBg);
        } else {
            c.fillRect(gutterRect, theme.gutterBg);
        }
        c.drawLine(Point{ gutterRect.right(), gutterRect.y }, Point{ gutterRect.right(), gutterRect.bottom() },
                   theme.gutterBorder, 1.f);
    }

    const FontSpec numFont = makeEditorMonoFont(st.resolvedFont, std::max(10.f, st.fontSize - 1.f));
    const FontSpec pillFont = makeEditorMonoFont(st.resolvedFont, std::max(10.f, st.fontSize - 1.5f));
    const float contentOriginY = codeArea.y + kEditorPadY - st.scrollY;
    float observedMaxW = st.maxContentWidth;

    c.pushClip(codeArea);
    if (v.rightMarginColumn > 0 && !st.wordWrap) {
        const float rmx =
            std::round(codeArea.x + kEditorCodePadLeft - st.scrollX + static_cast<float>(v.rightMarginColumn) * st.cellW) +
            0.5f;
        if (rmx > codeArea.x && rmx < codeArea.right()) {
            const Color rmCol = theme.rightMargin.a() > 0 ? theme.rightMargin : theme.indentGuide.withAlpha(0.55f);
            c.drawLine(Point{ rmx, codeArea.y }, Point{ rmx, codeArea.bottom() }, rmCol, 1.f);
        }
    }
    if (st.peekLine > 0 && st.peekHeight > 0.f) {
        const float relGapY = st.heightMap.yForGap(1);
        if (relGapY >= 0.f) {
            const float gapY = contentOriginY + relGapY;
            if (gapY + st.peekHeight >= codeArea.y && gapY <= codeArea.bottom()) {
                const Rect gapRect{ codeArea.x, gapY, codeArea.w, st.peekHeight };
                c.fillRect(gapRect, theme.gutterBg);
                c.drawLine(Point{ gapRect.x, gapRect.y + 0.5f }, Point{ gapRect.right(), gapRect.y + 0.5f },
                           theme.caret.withAlpha(0.55f), 1.5f);
                c.drawLine(Point{ gapRect.x, gapRect.bottom() - 0.5f }, Point{ gapRect.right(), gapRect.bottom() - 0.5f },
                           theme.gutterBorder, 1.f);
            }
        }
    }
    for (size_t vi = firstVisIdx; vi <= lastVisIdx; ++vi) {
        const editor::VisualLineRef vref = st.heightMap.visualLineInfo(doc, vi);
        const editor::LineInfo li = doc.line(vref.logicalLine);
        const float y = contentOriginY + st.heightMap.yForVisualLine(vi);
        if (y + st.lineHeight < codeArea.y || y > codeArea.bottom()) continue;

        const auto& cached = getOrBuildEditorVisualLine(st, vref, li, codeArea.w);
        if (cached.lineWidth > observedMaxW) observedMaxW = cached.lineWidth;

        const float textX0 = codeArea.x + kEditorCodePadLeft - st.scrollX;

        if (v.highlightActiveLine && vref.logicalLine == primaryLine && sel.size() == 1 && sel.main().empty()) {
            c.fillRect(Rect{ codeArea.x, y, codeArea.w, st.lineHeight }, theme.activeLineBg);
        }

        if (st.flashLine > 0 && vref.logicalLine == st.flashLine) {
            const double elapsed = editorMonotonicMs() - st.flashStartMs;
            const double totalMs = static_cast<double>(st.flashHoldMs + st.flashFadeMs);
            if (elapsed >= 0.0 && elapsed < totalMs) {
                float alpha = 1.f;
                if (elapsed > static_cast<double>(st.flashHoldMs) && st.flashFadeMs > 0) {
                    const float u = static_cast<float>((elapsed - st.flashHoldMs) / st.flashFadeMs);
                    alpha = 1.f - ease(Easing::EaseOut, std::clamp(u, 0.f, 1.f));
                }
                const Color accent = Tok::color(Tk::kColorPrimary);
                c.fillRect(Rect{ codeArea.x, y, codeArea.w, st.lineHeight }, accent.withAlpha(0.22f * alpha));
                c.fillRect(Rect{ codeArea.x, y, 3.f, st.lineHeight }, accent.withAlpha(0.90f * alpha));
                requestPaintFrame();
            } else if (elapsed >= totalMs) {
                st.flashLine = 0;
            }
        }

        auto paintLineDecos = [&](const editor::RangeSet& rs) {
            if (rs.isEmpty()) return;
            rs.between(li.from, li.to, [&](size_t, size_t, const editor::Decoration& dec) {
                if (dec.kind == editor::DecorationKind::Line && dec.bgColor != 0) {
                    const Color bg(dec.bgColor);
                    c.fillRect(Rect{ codeArea.x, y, codeArea.w, st.lineHeight }, bg);
                    c.fillRect(Rect{ codeArea.x, y, 3.f, st.lineHeight }, bg.withAlpha(0.85f));
                }
                return true;
            });
        };
        paintLineDecos(st.viewDecorations);
        paintLineDecos(st.model->state().customDecorations);

        if (v.showIndentGuides && vref.subLine == 0 && !li.text.empty()) {
            int leadingCols = 0;
            for (char ch : li.text) {
                if (ch == ' ') ++leadingCols;
                else if (ch == '\t') leadingCols += st.tabSize - (leadingCols % st.tabSize);
                else break;
            }
            const Color actGuide =
                theme.activeIndentGuide.a() > 0 ? theme.activeIndentGuide : theme.indentGuide.mix(theme.plain, 0.28f);
            for (int col = st.tabSize; col < leadingCols; col += st.tabSize) {
                const float gx = std::round(textX0 + static_cast<float>(col) * st.cellW) + 0.5f;
                if (gx > codeArea.x && gx < codeArea.right()) {
                    const bool isActiveGuide =
                        (activeIndentCol >= st.tabSize && col == ((activeIndentCol / st.tabSize) * st.tabSize));
                    c.drawLine(Point{ gx, y }, Point{ gx, y + st.lineHeight },
                               isActiveGuide ? actGuide : theme.indentGuide, 1.f);
                }
            }
        }

        auto rangeToRect = [&](size_t bFrom, size_t bTo) -> Rect {
            if (bTo <= bFrom) return Rect{};
            const float x1 = textX0 + xForByteInVisualLine(cached, li, bFrom, st.tabSize, st.cellW);
            const float x2 = textX0 + xForByteInVisualLine(cached, li, bTo, st.tabSize, st.cellW);
            if (x2 <= codeArea.x || x1 >= codeArea.right()) return Rect{};
            const float cx1 = std::max(x1, codeArea.x - 2.f);
            const float cx2 = std::min(x2, codeArea.right() + 2.f);
            return Rect{ cx1, y, std::max(2.f, cx2 - cx1), st.lineHeight };
        };

        if (st.ctrlHoverWordTo > st.ctrlHoverWordFrom && st.ctrlHoverWordTo > vref.byteFrom &&
            st.ctrlHoverWordFrom < vref.byteTo) {
            const Rect hr =
                rangeToRect(std::max(st.ctrlHoverWordFrom, vref.byteFrom), std::min(st.ctrlHoverWordTo, vref.byteTo));
            if (hr.w > 0.f) {
                c.drawLine(Point{ hr.x, y + st.lineHeight - 2.f }, Point{ hr.right(), y + st.lineHeight - 2.f },
                           theme.link.a() > 0 ? theme.link : Tok::color(Tk::kColorPrimary), 1.f);
            }
        }

        for (const auto& sm : selMatches) {
            if (sm.to <= vref.byteFrom || sm.from >= vref.byteTo) continue;
            if (sm.from == sel.main().from() && sm.to == sel.main().to()) continue;
            const Rect r = rangeToRect(std::max(sm.from, vref.byteFrom), std::min(sm.to, vref.byteTo));
            if (r.w > 0.f) c.fillRoundRect(r, 2.f, theme.selectionMatchBg);
        }

        if (st.searchOpen && !st.searchRes.matches.empty()) {
            const auto& ms = st.searchRes.matches;
            auto it = std::lower_bound(ms.begin(), ms.end(), vref.byteFrom,
                                       [](const editor::SearchMatch& m, size_t pos) { return m.to <= pos; });
            for (; it != ms.end() && it->from < vref.byteTo; ++it) {
                const int mIdx = static_cast<int>(it - ms.begin());
                const Rect r = rangeToRect(std::max(it->from, vref.byteFrom), std::min(it->to, vref.byteTo));
                if (r.w > 0.f) {
                    c.fillRoundRect(r, 2.f, mIdx == st.activeMatchIdx ? theme.activeSearchMatchBg : theme.searchMatchBg);
                }
            }
        }

        if (bracketMatch.found && bracketMatch.matched) {
            auto paintBracket = [&](size_t bf, size_t bt) {
                if (bt <= vref.byteFrom || bf >= vref.byteTo) return;
                const Rect r = rangeToRect(bf, bt);
                if (r.w > 0.f) {
                    c.fillRoundRect(r, 2.f, theme.bracketMatchBg);
                    c.strokeRoundRect(r, 2.f, theme.bracketMatchBorder, 1.f);
                }
            };
            paintBracket(bracketMatch.openFrom, bracketMatch.openTo);
            paintBracket(bracketMatch.closeFrom, bracketMatch.closeTo);
        }

        const Color selCol = st.focused ? theme.selectionBg : theme.inactiveSelectionBg;
        for (const auto& r : sel.ranges()) {
            if (r.empty()) continue;
            if (r.to() < vref.byteFrom || r.from() > vref.byteTo) continue;
            const size_t sf = std::max(r.from(), vref.byteFrom);
            const size_t stEnd = std::min(r.to(), vref.byteTo);
            Rect sr = rangeToRect(sf, stEnd);
            if (r.to() > vref.byteTo && vref.byteTo == li.to) {
                const float endX = textX0 + cached.lineWidth;
                if (sr.w <= 0.f) {
                    if (endX + st.cellW > codeArea.x && endX < codeArea.right()) {
                        sr = Rect{ endX, y, st.cellW * 0.7f, st.lineHeight };
                    }
                } else {
                    sr.w += st.cellW * 0.7f;
                }
            }
            if (sr.w > 0.f) c.fillRect(sr, selCol);
        }

        auto paintMarkBgDecos = [&](const editor::RangeSet& rs) {
            if (rs.isEmpty()) return;
            rs.between(vref.byteFrom, vref.byteTo, [&](size_t df, size_t dt, const editor::Decoration& dec) {
                if (dec.kind == editor::DecorationKind::Mark && dt > df && dec.bgColor != 0) {
                    const Rect r = rangeToRect(std::max(df, vref.byteFrom), std::min(dt, vref.byteTo));
                    if (r.w > 0.f) c.fillRoundRect(r, 2.f, Color(dec.bgColor));
                }
                return true;
            });
        };
        paintMarkBgDecos(st.viewDecorations);
        paintMarkBgDecos(st.model->state().customDecorations);

        if (v.showWhitespace && cached.baseLayout && !cached.expandedWide.empty()) {
            const float midY = std::round(y + st.lineHeight * 0.5f) + 0.5f;
            size_t tabIdx = 0;
            for (const auto& [twf, twt] : cached.tabWideSpans) {
                const float tx1 = textX0 + cached.windowOriginX + shaper().caretRect(*cached.baseLayout, twf).x + 2.f;
                const float tx2 = textX0 + cached.windowOriginX + shaper().caretRect(*cached.baseLayout, twt).x - 2.f;
                if (tx2 > codeArea.x && tx1 < codeArea.right() && tx2 > tx1 + 3.f) {
                    c.drawLine(Point{ tx1, midY }, Point{ tx2, midY }, theme.whitespace, 1.f);
                    Path arrow;
                    arrow.moveTo(tx2 - 3.f, midY - 2.5f);
                    arrow.lineTo(tx2, midY);
                    arrow.lineTo(tx2 - 3.f, midY + 2.5f);
                    c.strokePath(arrow, theme.whitespace, 1.f);
                }
            }
            for (size_t wi = 0; wi < cached.expandedWide.size(); ++wi) {
                while (tabIdx < cached.tabWideSpans.size() &&
                       static_cast<int>(wi) >= cached.tabWideSpans[tabIdx].second) {
                    ++tabIdx;
                }
                if (tabIdx < cached.tabWideSpans.size() &&
                    static_cast<int>(wi) >= cached.tabWideSpans[tabIdx].first &&
                    static_cast<int>(wi) < cached.tabWideSpans[tabIdx].second) {
                    continue;
                }
                if (cached.expandedWide[wi] == L' ') {
                    const float cx = textX0 + cached.windowOriginX +
                                     shaper().caretRect(*cached.baseLayout, static_cast<int>(wi)).x + st.cellW * 0.5f;
                    if (cx > codeArea.x && cx < codeArea.right()) {
                        c.fillEllipse(Rect{ cx - 1.f, midY - 1.f, 2.f, 2.f }, theme.whitespace);
                    }
                }
            }
        }

        const bool isDarkMode = Theme::current().dark();
        const float textPadY = cached.baseLayout ? std::max(0.f, (st.lineHeight - cached.baseLayout->height()) * 0.5f)
                                                 : 1.f;
        for (const auto& run : cached.runs) {
            if (!run.layout) continue;
            const float rx = textX0 + run.x;
            const float rw = run.layout->width();
            if (rx + rw < codeArea.x) continue;
            if (rx > codeArea.right()) break;
            const Color baseCol = (run.semanticFgColor != 0)
                                      ? Color(run.semanticFgColor)
                                      : ((run.bracketDepth >= 0 && v.bracketPairColorization)
                                             ? resolveRainbowBracketColor(run.bracketDepth, isDarkMode, theme)
                                             : resolveEditorTokenColor(run.kind, theme));
            const Color col = (run.style & editor::kStyleDimmed)
                                  ? baseCol.withAlpha((static_cast<float>(baseCol.a()) / 255.f) * 0.42f)
                                  : baseCol;
            c.drawText(*run.layout, Point{ rx, y + textPadY }, col);
        }

        // 绘制已纳入排版的行内流式 Inlay Hints 药丸（与左右代码零重叠，同时登记可点击区域）
        for (const auto& iw : cached.inlineWidgets) {
            const Rect pill{ textX0 + iw.x, y + 2.f, iw.pillW, std::max(12.f, st.lineHeight - 4.f) };
            if (pill.right() < codeArea.x) continue;
            if (pill.x > codeArea.right()) break;
            const Color pillBg = iw.deco.bgColor != 0 ? Color(iw.deco.bgColor) : theme.foldPillBg;
            const Color pillFg = iw.deco.fgColor != 0 ? Color(iw.deco.fgColor) : theme.foldPillText;
            c.fillRoundRect(pill, 4.f, pillBg);
            paintText(c, iw.text, pillFont, pill, pillFg, Align::Center, false, false);
            st.frameWidgets.push_back(HitDecorationRect{ pill, li.from + iw.relByte, iw.deco });
        }

        const CachedVisualLine* tailPtr = nullptr;
        editor::LineInfo foldEndLi{};
        if (vref.hasFoldPlaceholder) {
            const float px = textX0 + cached.lineWidth + 4.f;
            const Rect pill{ px, y + 2.f, 22.f, std::max(12.f, st.lineHeight - 4.f) };
            if (pill.x < codeArea.right()) {
                c.fillRoundRect(pill, 4.f, theme.foldPillBg);
                paintText(c, L"…", pillFont, pill, theme.foldPillText, Align::Center, false, false);
            }
            if (vref.foldEndLogicalLine > vref.logicalLine && vref.foldToByte <= vref.foldEndLineToByte) {
                foldEndLi = doc.line(vref.foldEndLogicalLine);
                if (vref.foldToByte < foldEndLi.to) {
                    editor::VisualLineRef tailRef{};
                    tailRef.logicalLine = vref.foldEndLogicalLine;
                    tailRef.subLine = 0xFFFEu;
                    tailRef.byteFrom = std::clamp(vref.foldToByte, foldEndLi.from, foldEndLi.to);
                    tailRef.byteTo = foldEndLi.to;
                    const auto& tailCached = getOrBuildEditorVisualLine(st, tailRef, foldEndLi, codeArea.w);
                    tailPtr = &tailCached;
                    const float tailTextX0 = textX0 + cached.lineWidth + 30.f;
                    const float totalFoldedW = cached.lineWidth + 30.f + tailCached.lineWidth;
                    if (totalFoldedW > observedMaxW) observedMaxW = totalFoldedW;
                    const float tailPadY =
                        tailCached.baseLayout
                            ? std::max(0.f, (st.lineHeight - tailCached.baseLayout->height()) * 0.5f)
                            : 1.f;
                    for (const auto& run : tailCached.runs) {
                        if (!run.layout) continue;
                        const float rx = tailTextX0 + run.x;
                        const float rw = run.layout->width();
                        if (rx + rw < codeArea.x) continue;
                        if (rx > codeArea.right()) break;
                        const Color baseCol = (run.semanticFgColor != 0)
                                                  ? Color(run.semanticFgColor)
                                                  : ((run.bracketDepth >= 0 && v.bracketPairColorization)
                                                         ? resolveRainbowBracketColor(run.bracketDepth, isDarkMode, theme)
                                                         : resolveEditorTokenColor(run.kind, theme));
                        const Color col = (run.style & editor::kStyleDimmed)
                                              ? baseCol.withAlpha((static_cast<float>(baseCol.a()) / 255.f) * 0.42f)
                                              : baseCol;
                        c.drawText(*run.layout, Point{ rx, y + tailPadY }, col);
                    }
                }
            }
        }

        for (const auto& diag : st.model->diagnostics()) {
            const size_t dFrom = diag.from;
            if (dFrom >= vref.byteTo) break;
            const size_t dTo = std::max(diag.to, dFrom + 1);
            if (dTo <= vref.byteFrom) continue;
            const Rect r = rangeToRect(std::max(dFrom, vref.byteFrom), std::min(dTo, vref.byteTo));
            if (r.w > 0.f) {
                drawCurlyWave(c, r.x, r.right(), y + st.lineHeight - 2.5f, resolveDiagColor(diag.severity, theme));
            }
        }

        if (!st.model->state().customDecorations.isEmpty()) {
            st.model->state().customDecorations.between(
                vref.byteFrom, vref.byteTo, [&](size_t df, size_t dt, const editor::Decoration& dec) {
                    if (dec.kind == editor::DecorationKind::Mark && dt > df) {
                        const Rect r = rangeToRect(std::max(df, vref.byteFrom), std::min(dt, vref.byteTo));
                        if (r.w > 0.f) {
                            if ((dec.styleFlags & editor::kStyleBoxBorder) && dec.borderColor != 0) {
                                c.strokeRoundRect(r, 2.f, Color(dec.borderColor), 1.f);
                            }
                            const Color lineCol = dec.fgColor != 0 ? Color(dec.fgColor) : theme.diagInfo;
                            if (dec.styleFlags & editor::kStyleUnderline) {
                                c.drawLine(Point{ r.x, y + st.lineHeight - 2.f },
                                           Point{ r.right(), y + st.lineHeight - 2.f }, lineCol, 1.f);
                            }
                            if (dec.styleFlags & editor::kStyleCurlyUnderline) {
                                drawCurlyWave(c, r.x, r.right(), y + st.lineHeight - 2.5f, lineCol);
                            }
                            if (dec.styleFlags & editor::kStyleStrike) {
                                c.drawLine(Point{ r.x, y + st.lineHeight * 0.5f },
                                           Point{ r.right(), y + st.lineHeight * 0.5f }, lineCol, 1.f);
                            }
                        }
                    } else if (dec.kind == editor::DecorationKind::Link && dt > df) {
                        const Rect r = rangeToRect(std::max(df, vref.byteFrom), std::min(dt, vref.byteTo));
                        if (r.w > 0.f) {
                            const Color lc = dec.fgColor != 0 ? Color(dec.fgColor) : theme.link;
                            c.drawLine(Point{ r.x, y + st.lineHeight - 2.f },
                                       Point{ r.right(), y + st.lineHeight - 2.f }, lc, 1.f);
                            st.frameLinks.push_back(HitDecorationRect{ r, df, dec });
                        }
                    } else if (dec.kind == editor::DecorationKind::Widget &&
                               !(dec.styleFlags & editor::kStyleInlineFlow) &&
                               !dec.widgetText.empty() &&
                               df >= vref.byteFrom && df <= vref.byteTo) {
                        const float wx = (df < vref.byteTo)
                                             ? (textX0 + xForByteInVisualLine(cached, li, df, st.tabSize, st.cellW) + 4.f)
                                             : (textX0 + cached.lineWidth + 8.f);
                        const std::wstring wText = el::detail::utf8ToWide(dec.widgetText);
                        const TextMetrics wm = shaper().measure(wText, pillFont, kInfinity, false);
                        const Rect pill{ wx, y + 2.f, wm.width + 10.f, std::max(12.f, st.lineHeight - 4.f) };
                        if (pill.x < codeArea.right()) {
                            const Color pillBg = dec.bgColor != 0 ? Color(dec.bgColor) : theme.foldPillBg;
                            const Color pillFg = dec.fgColor != 0 ? Color(dec.fgColor) : theme.foldPillText;
                            c.fillRoundRect(pill, 4.f, pillBg);
                            paintText(c, wText, pillFont, pill, pillFg, Align::Center, false, false);
                            st.frameWidgets.push_back(HitDecorationRect{ pill, df, dec });
                        }
                    }
                    return true;
                });
        }

        // 多光标竖线（梯形柔和呼吸 alpha + 单光标平滑滑行 + IME 预编辑串）
        const float caretAlpha = (!st.cursorBlinkEnabled || st.readOnly) ? 1.f : el::caretAlphaNow();
        if (st.focused && (caretAlpha > 0.01f || !st.composition.empty())) {
            for (size_t ri = 0; ri < sel.size(); ++ri) {
                const bool isMain = (ri == sel.mainIndex());
                const bool isMainComp = isMain && !st.composition.empty();
                if (caretAlpha <= 0.01f && !isMainComp) continue;
                const size_t head = sel.ranges()[ri].head;
                const bool inFoldTail =
                    vref.hasFoldPlaceholder && vref.foldEndLogicalLine > vref.logicalLine &&
                    head >= vref.foldToByte && head <= vref.foldEndLineToByte;
                if (!inFoldTail) {
                    if (head < vref.byteFrom || head > vref.byteTo) continue;
                    if (head == vref.byteTo && vref.byteTo < li.to) continue;
                }
                float cx = textX0;
                if (inFoldTail) {
                    cx = textX0 + cached.lineWidth + 30.f;
                    if (tailPtr) {
                        cx += xForByteInVisualLine(*tailPtr, foldEndLi, head, st.tabSize, st.cellW);
                    }
                } else {
                    cx = textX0 + xForByteInVisualLine(cached, li, head, st.tabSize, st.cellW);
                }
                float cy = y;
                if (isMain && !isMainComp && st.smoothCaret && sel.size() == 1 && !st.draggingText) {
                    const float targetLocalX = cx - codeArea.x;
                    const float targetLocalY = y - codeArea.y;
                    if (st.caretDrawX < 0.f || st.caretDrawDocRev != st.model->docVersion()) {
                        st.caretDrawX = targetLocalX;
                        st.caretDrawY = targetLocalY;
                        st.caretAnimLastMs = nowMs;
                        st.caretDrawDocRev = st.model->docVersion();
                    } else {
                        const float dt = static_cast<float>(std::clamp(nowMs - st.caretAnimLastMs, 1.0, 48.0));
                        st.caretAnimLastMs = nowMs;
                        const float k = 1.f - std::exp(-dt / 18.f);
                        const float dx = targetLocalX - st.caretDrawX;
                        const float dy = targetLocalY - st.caretDrawY;
                        if (std::abs(dx) > 0.35f || std::abs(dy) > 0.35f) {
                            st.caretDrawX += dx * k;
                            st.caretDrawY += dy * k;
                            requestPaintFrame();
                        } else {
                            st.caretDrawX = targetLocalX;
                            st.caretDrawY = targetLocalY;
                        }
                    }
                    cx = codeArea.x + st.caretDrawX;
                    cy = codeArea.y + st.caretDrawY;
                }
                if (isMainComp) {
                    const FontSpec compFont = makeEditorMonoFont(st.resolvedFont, st.fontSize);
                    const auto compLay = shaper().createLayout(st.composition, compFont, kInfinity, false, false);
                    if (compLay) {
                        const float cw = compLay->width();
                        c.fillRect(Rect{ cx, y, cw + 2.f, st.lineHeight }, theme.activeLineBg);
                        c.drawText(*compLay, Point{ cx, y + textPadY }, theme.plain);
                        c.drawLine(Point{ cx, y + st.lineHeight - 2.f }, Point{ cx + cw, y + st.lineHeight - 2.f },
                                   theme.caret, 1.5f);
                        cx += cw;
                    }
                }
                const float drawA = isMainComp ? 1.f : caretAlpha;
                c.fillRect(Rect{ std::round(cx), cy + 1.5f, 2.f, std::max(8.f, st.lineHeight - 3.f) },
                           theme.caret.withAlpha(drawA));
            }
        }
    }
    c.popClip();  // codeArea

    st.maxContentWidth = observedMaxW;

    // Gutter 绘制（可选同步注解列 + 多标记叠加列 + 意图灯泡槽位 + 诊断圆点 + 行号 + 折叠箭头 + Git Diff 竖条）
    if (gutterRect.w > 0.f) {
        c.pushClip(gutterRect);
        const float annotOffset = (annotW > 0.f) ? (annotW + 1.f) : 0.f;
        const float diffZoneW = hasDiffBar ? 5.f : 0.f;
        const float foldZoneW = v.showFoldGutter ? 16.f : 0.f;
        const bool dualMarkers = hasMarkers && hasDualGutterMarkers(st.gutterMarkers);
        const float markerZoneW = hasMarkers ? (dualMarkers ? 26.f : 14.f) : 0.f;
        const float bulbZoneW = reserveBulbSlot ? 18.f : 0.f;
        const float markerLeft = gutterRect.x + annotOffset;
        const float bulbLeft = markerLeft + markerZoneW;
        const float numLeft = bulbLeft + bulbZoneW + 6.f;
        const float numRight = gutterRect.right() - diffZoneW - foldZoneW - 6.f;
        if (annotW > 0.f) {
            c.drawLine(Point{ gutterRect.x + annotW + 0.5f, gutterRect.y },
                       Point{ gutterRect.x + annotW + 0.5f, gutterRect.bottom() },
                       theme.gutterBorder.withAlpha(0.75f), 1.f);
        }
        for (size_t vi = firstVisIdx; vi <= lastVisIdx; ++vi) {
            const editor::VisualLineRef vref = st.heightMap.visualLineInfo(doc, vi);
            if (vref.subLine > 0) continue;
            const float y = contentOriginY + st.heightMap.yForVisualLine(vi);
            if (y + st.lineHeight < gutterRect.y || y > gutterRect.bottom()) continue;

            if (annotW > 0.f && st.annotationProvider) {
                if (const auto ann = st.annotationProvider(vref.logicalLine); ann.has_value()) {
                    const Rect aRect{ gutterRect.x, y, annotW, st.lineHeight };
                    if (ann->bgColor.a() > 0) c.fillRect(aRect, ann->bgColor);
                    const Color aFg = ann->fgColor.a() > 0 ? ann->fgColor : theme.lineNumber;
                    paintText(c, ann->text, pillFont,
                              Rect{ aRect.x + 6.f, y, std::max(0.f, annotW - 10.f), st.lineHeight },
                              aFg, Align::Start, false, true);
                }
            }

            if (hasMarkers) {
                for (const auto& mk : st.gutterMarkers) {
                    if (mk.line != vref.logicalLine) continue;
                    const Color mc = mk.color.a() > 0 ? mk.color : theme.diagError;
                    const float slotX = markerLeft + ((dualMarkers && mk.tag >= kActionGutterMarkerTagMin) ? 15.f : 4.f);
                    if (!mk.iconName.empty()) {
                        const Rect ir{ slotX, y + (st.lineHeight - 12.f) * 0.5f, 12.f, 12.f };
                        c.drawSvg(SvgRef{ mk.iconName.c_str() }, ir, mc);
                    } else {
                        c.fillEllipse(Rect{ slotX + 1.f, y + (st.lineHeight - 9.f) * 0.5f, 9.f, 9.f }, mc);
                    }
                }
            }

            // 意图/快速修复灯泡：180ms 驻留防闪烁淡入，固定槽位零水平抖动
            if (st.intentionBulb.line > 0 && vref.logicalLine == st.intentionBulb.line) {
                const double elapsedBulb = (st.intentionBulbSetMs > 0.0) ? std::max(0.0, nowMs - st.intentionBulbSetMs) : 200.0;
                const float bulbFade = (elapsedBulb < 180.0) ? static_cast<float>(elapsedBulb / 180.0) : 1.f;
                if (elapsedBulb < 180.0) requestPaintFrame();
                const Rect bulbRect{ bulbLeft + 1.f, y + (st.lineHeight - 16.f) * 0.5f, 16.f, 16.f };
                const float hx0 = std::max(gutterRect.x, bulbRect.x);
                const float hy0 = std::max(gutterRect.y, bulbRect.y);
                const float hx1 = std::min(gutterRect.right(), bulbRect.right());
                const float hy1 = std::min(gutterRect.bottom(), bulbRect.bottom());
                if (hx1 > hx0 && hy1 > hy0) {
                    st.lastIntentionBulbRect = Rect{ hx0, hy0, hx1 - hx0, hy1 - hy0 };
                }
                const Color bulbCol = st.intentionBulb.isQuickFix ? Color(0xFFEF4444u) : Color(0xFFF59E0Bu);
                c.fillRoundRect(bulbRect, 4.f, bulbCol.withAlpha((st.hoverIntentionBulb ? 0.26f : 0.12f) * bulbFade));
                if (st.hoverIntentionBulb) {
                    c.strokeRoundRect(bulbRect, 4.f, bulbCol.withAlpha(0.75f * bulbFade), 1.f);
                }
                c.drawSvg(SvgRef{ L"lightbulb" }, bulbRect.inset(1.5f), bulbCol.withAlpha(bulbFade));
            }

            int worstSev = 99;
            const editor::LineInfo li = doc.line(vref.logicalLine);
            for (const auto& diag : st.model->diagnostics()) {
                if (diag.from > li.to) break;
                if (diag.to >= li.from) {
                    worstSev = std::min(worstSev, static_cast<int>(diag.severity));
                }
            }
            if (worstSev < 99) {
                const Color dc = resolveDiagColor(static_cast<editor::Diagnostic::Severity>(worstSev), theme);
                c.fillEllipse(Rect{ numLeft - 2.f, y + (st.lineHeight - 6.f) * 0.5f, 6.f, 6.f }, dc);
            }

            if (v.showLineNumbers) {
                const bool active = (vref.logicalLine == primaryLine);
                const Color fg = active ? theme.activeLineNumber : theme.lineNumber;
                const size_t dispLine = vref.logicalLine + (st.lineNumberStart > 1 ? st.lineNumberStart - 1 : 0);
                paintText(c, std::to_wstring(dispLine), numFont,
                          Rect{ numLeft + 4.f, y, std::max(8.f, numRight - (numLeft + 4.f)), st.lineHeight },
                          fg, Align::End, false, false);
            }

            if (v.showFoldGutter) {
                const bool folded = vref.hasFoldPlaceholder || st.model->isLineFolded(vref.logicalLine);
                const bool showFoldBtn =
                    folded || (st.hoverGutterLine >= 0) || (vref.logicalLine == primaryLine);
                if (showFoldBtn && (folded || st.model->queryFoldableAtLine(vref.logicalLine).has_value())) {
                    const float cx = gutterRect.right() - diffZoneW - 8.f;
                    const float cy = y + st.lineHeight * 0.5f;
                    const Color chevCol =
                        (static_cast<int>(vref.logicalLine) == st.hoverGutterLine || folded)
                            ? theme.activeLineNumber
                            : theme.lineNumber;
                    drawFoldChevron(c, cx, cy, folded, chevCol);
                }
            }

            if (hasDiffBar) {
                const GutterDiffKind dk = st.lineDiffProvider(vref.logicalLine);
                if (dk != GutterDiffKind::None) {
                    const float bx = gutterRect.right() - 4.f;
                    const Color vcsAdd = theme.vcsAdded.a() > 0 ? theme.vcsAdded : Color(0xFF3FB950u);
                    const Color vcsMod = theme.vcsModified.a() > 0 ? theme.vcsModified : Color(0xFF3574F0u);
                    const Color vcsDel = theme.vcsDeleted.a() > 0 ? theme.vcsDeleted : Color(0xFF6F737Au);
                    if (dk == GutterDiffKind::Deleted) {
                        Path tri;
                        tri.moveTo(bx, y + st.lineHeight - 3.f);
                        tri.lineTo(bx + 3.5f, y + st.lineHeight);
                        tri.lineTo(bx, y + st.lineHeight);
                        tri.close();
                        c.fillPath(tri, vcsDel);
                    } else {
                        c.fillRect(Rect{ bx, y + 1.f, 3.f, std::max(4.f, st.lineHeight - 2.f) },
                                   (dk == GutterDiffKind::Added) ? vcsAdd : vcsMod);
                    }
                }
            }
        }
        c.popClip();

        // 悬停灯泡提示胶囊（在 gutterRect 裁剪之外绘制，避免被行号栏右边界裁切）
        if (st.hoverIntentionBulb && st.lastIntentionBulbRect.w > 0.f && !st.intentionBulb.tooltip.empty()) {
            const TextMetrics tm = shaper().measure(st.intentionBulb.tooltip, pillFont, 280.f, false);
            const float tipW = std::min(280.f, tm.width + 14.f);
            const float tipH = std::max(20.f, tm.height + 6.f);
            const float tx = std::min(inner.right() - tipW - 4.f, st.lastIntentionBulbRect.right() + 6.f);
            const float minTy = inner.y + 2.f;
            const float maxTy = std::max(minTy, inner.bottom() - tipH - 2.f);
            const float ty = std::clamp(st.lastIntentionBulbRect.y - 2.f, minTy, maxTy);
            const Rect tipRect{ tx, ty, tipW, tipH };
            c.fillRoundRect(tipRect, 4.f, Tok::color(Tk::kColorBgCard));
            c.strokeRoundRect(tipRect, 4.f, Tok::color(Tk::kColorBorderBase), 1.f);
            paintText(c, st.intentionBulb.tooltip, pillFont,
                      Rect{ tipRect.x + 6.f, tipRect.y, std::max(0.f, tipRect.w - 12.f), tipRect.h },
                      Tok::color(Tk::kColorTextPrimary), Align::Start, false, true);
        }
    }

    // Minimap 矢量缩略图（复用 st.minimapTokens 零堆分配分词）
    if (minimapRect.w > 0.f && minimapRect.h > 8.f) {
        c.pushClip(minimapRect);
        if (v.framed && radius > 1.f) {
            const float mr = std::max(0.f, radius - 1.f);
            c.fillRoundRect(minimapRect, Corners{ 0.f, mr, mr, 0.f }, theme.gutterBg);
        } else {
            c.fillRect(minimapRect, theme.gutterBg);
        }
        c.drawLine(Point{ minimapRect.x, minimapRect.y }, Point{ minimapRect.x, minimapRect.bottom() },
                   theme.gutterBorder, 1.f);

        constexpr float kMiniRowPitch = 2.6f;
        constexpr float kMiniBarH = 1.6f;
        constexpr float kMiniCharW = 1.15f;
        const size_t totalVis = std::max<size_t>(1, st.heightMap.totalVisualLines());
        const size_t maxMiniRows =
            std::max<size_t>(1, static_cast<size_t>(std::floor((minimapRect.h - 8.f) / kMiniRowPitch)));
        const float miniMaxScrollY = std::max(0.f, totalH - codeArea.h);
        const float scrollFrac = miniMaxScrollY > 0.f ? std::clamp(st.scrollY / miniMaxScrollY, 0.f, 1.f) : 0.f;
        const size_t miniStartVis =
            (totalVis > maxMiniRows)
                ? static_cast<size_t>(std::round(scrollFrac * static_cast<float>(totalVis - maxMiniRows)))
                : 0;
        const size_t miniEndVis = std::min(totalVis, miniStartVis + maxMiniRows);

        const float sliderTopVis = st.scrollY / std::max(1.f, st.lineHeight);
        const float sliderRows = codeArea.h / std::max(1.f, st.lineHeight);
        const float sliderY = minimapRect.y + 4.f + (sliderTopVis - static_cast<float>(miniStartVis)) * kMiniRowPitch;
        const float sliderH = std::max(14.f, std::min(minimapRect.h - 8.f, sliderRows * kMiniRowPitch));
        const Color sliderFill =
            st.draggingMinimap ? theme.caret.withAlpha(0.24f) : theme.plain.withAlpha(0.11f);
        c.fillRect(Rect{ minimapRect.x + 1.f, sliderY, minimapRect.w - 1.f, sliderH }, sliderFill);

        const float barX0 = minimapRect.x + 6.f;
        const float maxBarW = std::max(8.f, minimapRect.w - 16.f);
        for (size_t vi = miniStartVis; vi < miniEndVis; ++vi) {
            const float my = minimapRect.y + 4.f + static_cast<float>(vi - miniStartVis) * kMiniRowPitch;
            const auto vref = st.heightMap.visualLineInfo(doc, vi);
            const auto li = doc.line(vref.logicalLine);
            if (vref.logicalLine == primaryLine && vref.subLine == 0) {
                c.fillRect(Rect{ minimapRect.x + 1.f, my - 0.5f, minimapRect.w - 1.f, kMiniRowPitch },
                           theme.caret.withAlpha(0.16f));
            }
            if (li.text.empty()) continue;
            st.model->highlighter().tokenizeLineTransient(doc, vref.logicalLine, st.minimapTokens);
            size_t col = 0;
            for (const auto& sp : st.minimapTokens) {
                if (sp.to <= sp.from || sp.from >= li.text.size()) continue;
                const size_t sEnd = std::min<size_t>(sp.to, li.text.size());
                size_t k = sp.from;
                while (k < sEnd && (li.text[k] == ' ' || li.text[k] == '\t')) {
                    col += (li.text[k] == '\t') ? static_cast<size_t>(st.tabSize) : 1u;
                    ++k;
                }
                if (k >= sEnd) continue;
                const size_t runChars = sEnd - k;
                const float rx = barX0 + static_cast<float>(col) * kMiniCharW;
                if (rx >= barX0 + maxBarW) break;
                const float rw = std::min(barX0 + maxBarW - rx, std::max(1.5f, static_cast<float>(runChars) * kMiniCharW));
                c.fillRect(Rect{ rx, my, rw, kMiniBarH }, resolveEditorTokenColor(sp.kind, theme).withAlpha(0.62f));
                col += runChars;
            }
        }

        const auto& miniDiags = st.model->diagnostics();
        const size_t miniDiagLimit = std::min<size_t>(miniDiags.size(), 500);
        for (size_t di = 0; di < miniDiagLimit; ++di) {
            const auto& diag = miniDiags[di];
            const size_t dv = st.heightMap.visualLineForPos(doc, diag.from);
            if (dv >= miniStartVis && dv < miniEndVis) {
                const float dy = minimapRect.y + 4.f + static_cast<float>(dv - miniStartVis) * kMiniRowPitch;
                c.fillRect(Rect{ minimapRect.right() - 7.f, dy, 5.f, 2.5f }, resolveDiagColor(diag.severity, theme));
            }
        }
        if (st.searchOpen && !st.searchRes.matches.empty()) {
            const size_t limit = std::min<size_t>(st.searchRes.matches.size(), 500);
            for (size_t i = 0; i < limit; ++i) {
                const size_t mv = st.heightMap.visualLineForPos(doc, st.searchRes.matches[i].from);
                if (mv >= miniStartVis && mv < miniEndVis) {
                    const float my = minimapRect.y + 4.f + static_cast<float>(mv - miniStartVis) * kMiniRowPitch;
                    c.fillRect(Rect{ minimapRect.right() - 11.f, my, 4.f, 2.2f }, theme.activeSearchMatchBg);
                }
            }
        }
        c.popClip();
    }

    // Sticky Scroll 顶部吸顶作用域条
    st.lastStickyRect = Rect{};
    if (v.stickyScroll && st.scrollY > st.lineHeight * 0.5f && codeArea.h > st.lineHeight * 4.f) {
        const size_t topVis = st.heightMap.visualLineAtY(st.scrollY);
        const size_t topLogical = st.heightMap.visualLineInfo(doc, topVis).logicalLine;
        if (st.stickyCacheRev != docFoldRev || st.stickyCacheTopLine != topLogical) {
            st.stickyScopes = st.model->queryStickyScopes(topLogical, 3);
            st.stickyCacheRev = docFoldRev;
            st.stickyCacheTopLine = topLogical;
        }
        if (!st.stickyScopes.empty()) {
            const float stickyH = static_cast<float>(st.stickyScopes.size()) * st.lineHeight;
            const Rect stickyBox{ inner.x, inner.y, gutterRect.w + codeArea.w, stickyH };
            st.lastStickyRect = stickyBox;

            c.pushClip(stickyBox);
            const Color stickyBg = Theme::current().dark() ? theme.gutterBg : theme.activeLineBg;
            c.fillRect(stickyBox, stickyBg);
            if (gutterRect.w > 0.f) {
                c.fillRect(Rect{ gutterRect.x, stickyBox.y, gutterRect.w, stickyH }, theme.gutterBg);
                c.drawLine(Point{ gutterRect.right(), stickyBox.y }, Point{ gutterRect.right(), stickyBox.bottom() },
                           theme.gutterBorder, 1.f);
            }
            const bool isDarkSticky = Theme::current().dark();
            const float stickyDiffW = hasDiffBar ? 5.f : 0.f;
            const float stickyFoldW = v.showFoldGutter ? 16.f : 0.f;
            const float stickyNumRight = gutterRect.right() - stickyDiffW - stickyFoldW - 6.f;
            const float stickyTextX0 = codeArea.x + kEditorCodePadLeft - st.scrollX;

            for (size_t si = 0; si < st.stickyScopes.size(); ++si) {
                const float sy = stickyBox.y + static_cast<float>(si) * st.lineHeight;
                if (static_cast<int>(si) == st.hoverStickyIdx) {
                    c.fillRect(Rect{ stickyBox.x, sy, stickyBox.w, st.lineHeight },
                               theme.activeLineBg.withAlpha(0.95f));
                }
                const size_t sLine = st.stickyScopes[si].logicalLine;
                if (v.showLineNumbers && gutterRect.w > 0.f) {
                    const size_t dispSLine = sLine + (st.lineNumberStart > 1 ? st.lineNumberStart - 1 : 0);
                    paintText(c, std::to_wstring(dispSLine), numFont,
                              Rect{ gutterRect.x + 8.f, sy, std::max(8.f, stickyNumRight - (gutterRect.x + 8.f)),
                                    st.lineHeight },
                              theme.lineNumber, Align::End, false, false);
                }
                const editor::LineInfo sLi = doc.line(sLine);
                editor::VisualLineRef svref;
                svref.logicalLine = sLine;
                svref.byteFrom = sLi.from;
                svref.byteTo = sLi.to;
                const auto& scached = getOrBuildEditorVisualLine(st, svref, sLi, codeArea.w, true);
                const float spady =
                    scached.baseLayout ? std::max(0.f, (st.lineHeight - scached.baseLayout->height()) * 0.5f) : 1.f;
                c.pushClip(Rect{ codeArea.x, sy, codeArea.w, st.lineHeight });
                for (const auto& run : scached.runs) {
                    if (!run.layout) continue;
                    const float rx = stickyTextX0 + run.x;
                    if (rx + run.layout->width() < codeArea.x) continue;
                    if (rx > codeArea.right()) break;
                    const Color col = (run.bracketDepth >= 0 && v.bracketPairColorization)
                                          ? resolveRainbowBracketColor(run.bracketDepth, isDarkSticky, theme)
                                          : resolveEditorTokenColor(run.kind, theme);
                    c.drawText(*run.layout, Point{ rx, sy + spady }, col);
                }
                c.popClip();
            }
            c.drawLine(Point{ stickyBox.x, stickyBox.bottom() - 0.5f },
                       Point{ stickyBox.right(), stickyBox.bottom() - 0.5f }, theme.gutterBorder, 1.f);
            c.popClip();
            // Sticky Scroll 底部柔和投影渐变，拉开与滚动正文层的视觉纵深
            const Rect shR{ stickyBox.x, stickyBox.bottom(), stickyBox.w, 6.f };
            const Color shCol = Color(0xFF000000u).withAlpha(Theme::current().dark() ? 0.28f : 0.10f);
            c.fillRectGradient(shR, LinearGradient::vertical(shR, shCol, Color{ 0u }));
        }
    }

    // 独立 10px Error Stripe 概览标尺（显示光标/断点/书签/VCS/诊断/搜索命中，与浮动滚动条错位防重叠）
    const float stripeReserve = v.showOverviewRuler ? 10.f : 0.f;
    if (v.showOverviewRuler && codeArea.h > 24.f && st.heightMap.totalVisualLines() > 0) {
        const float rulerW = 8.f;
        const float rulerX = codeArea.right() - rulerW - 1.f;
        const float rulerTrackY = codeArea.y + 4.f;
        const float rulerTrackH = std::max(1.f, codeArea.h - 8.f);
        const float invVis = 1.f / static_cast<float>(std::max<size_t>(1, st.heightMap.totalVisualLines()));
        const size_t caretVis = st.heightMap.visualLineForPos(doc, sel.main().head);
        const float cy = rulerTrackY + static_cast<float>(caretVis) * invVis * rulerTrackH;
        c.fillRect(Rect{ rulerX, cy, rulerW, 2.f }, theme.caret.withAlpha(0.75f));

        const size_t markerLim = std::min<size_t>(st.gutterMarkers.size(), 250);
        for (size_t mi = 0; mi < markerLim; ++mi) {
            const auto& mk = st.gutterMarkers[mi];
            if (mk.line == 0 || mk.line > doc.lines()) continue;
            const size_t mv = st.heightMap.visualLineForLogical(mk.line);
            const float my = rulerTrackY + static_cast<float>(mv) * invVis * rulerTrackH;
            c.fillRect(Rect{ rulerX, my, 4.f, 2.5f }, mk.color.a() > 0 ? mk.color : Tok::color(Tk::kColorPrimary));
        }

        const auto& rulerDiags = st.model->diagnostics();
        const size_t rulerDiagLimit = std::min<size_t>(rulerDiags.size(), 500);
        for (size_t di = 0; di < rulerDiagLimit; ++di) {
            const auto& diag = rulerDiags[di];
            const size_t dv = st.heightMap.visualLineForPos(doc, diag.from);
            const float dy = rulerTrackY + static_cast<float>(dv) * invVis * rulerTrackH;
            c.fillRect(Rect{ rulerX + 2.f, dy, rulerW - 2.f, 2.5f }, resolveDiagColor(diag.severity, theme));
        }
        if (st.searchOpen && !st.searchRes.matches.empty()) {
            const size_t limit = std::min<size_t>(st.searchRes.matches.size(), 400);
            for (size_t i = 0; i < limit; ++i) {
                const size_t mv = st.heightMap.visualLineForPos(doc, st.searchRes.matches[i].from);
                const float my = rulerTrackY + static_cast<float>(mv) * invVis * rulerTrackH;
                c.fillRect(Rect{ rulerX, my, rulerW, 2.f }, theme.activeSearchMatchBg);
            }
        }
    }
    const double animNow = animationNowMs();
    const bool vAnim = st.vBar.advance(animNow);
    const Rect vBarArea{ codeArea.x, codeArea.y, std::max(1.f, codeArea.w - stripeReserve), codeArea.h };
    st.vBar.computeVertical(vBarArea, 4.f, 4.f, st.scrollY, totalH, codeArea.h);
    st.vBar.paint(c, theme.plain, true, vAnim);

    if (st.wordWrap) {
        st.hBar.resetGeometry();
    } else {
        const bool hAnim = st.hBar.advance(animNow);
        const float totalW = st.maxContentWidth + kEditorCodePadLeft + 48.f;
        st.hBar.computeHorizontal(codeArea, 4.f, 12.f, st.vBar.active(), st.scrollX, totalW, codeArea.w);
        st.hBar.paint(c, theme.plain, false, hAnim);
    }

    c.popClip();  // inner
}

}  // namespace el::ui::detail
