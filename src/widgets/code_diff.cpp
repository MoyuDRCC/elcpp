// 只读双栏 / 统一单栏代码 Diff 对比组件（对标 GitHub / VS Code Diff 视图）。
// 复用 el::editor::computeDiff + SyntaxHighlighter，支持行内字符级差异高亮、上下文折叠展开与同步滚动。
#include "code_editor_internal.h"

#include "el/core/input.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "utf.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace el::ui {
namespace {

constexpr float kDiffHeaderH = 34.f;
constexpr float kDiffPadY = 6.f;

uint64_t fnv64(std::string_view s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

struct DiffDisplayRow {
    enum class EntryKind : uint8_t { SideBySide = 0, Unified = 1, CollapsedGap = 2 };
    EntryKind entryKind = EntryKind::SideBySide;
    size_t sourceRowIdx = 0;
    // Unified 模式：0=Equal, 1=Removed(取 left), 2=Added(取 right)
    uint8_t unifiedKind = 0;
    // CollapsedGap 模式：[gapStartRow, gapEndRow)
    size_t gapStartRow = 0;
    size_t gapEndRow = 0;
    size_t gapId = 0;
};

struct DiffCachedLine {
    uint64_t hash = 0;
    std::wstring wide;
    std::vector<int> byteToWide;
    std::vector<size_t> wideToByte;
    std::vector<std::pair<int, int>> tabWideSpans;
    std::unique_ptr<TextLayout> baseLayout;
    struct Run {
        float x = 0.f;
        editor::TokenKind kind = editor::TokenKind::Plain;
        std::unique_ptr<TextLayout> layout;
    };
    std::vector<Run> runs;
    float width = 0.f;
};

struct CodeDiffState : detail::CodeDiffTarget {
    uint64_t contentKey = 0;
    std::string language = "cpp";
    editor::DiffResult diff;
    editor::Text leftDoc;
    editor::Text rightDoc;
    editor::SyntaxHighlighter leftHl{ "cpp" };
    editor::SyntaxHighlighter rightHl{ "cpp" };

    std::vector<DiffDisplayRow> displayRows;
    bool builtSideBySide = true;
    bool builtCollapse = false;
    int builtContext = 3;
    std::unordered_set<size_t> expandedGaps;

    const wchar_t* resolvedFont = nullptr;
    std::wstring requestedFamily;
    float fontSize = 12.5f;
    float dpiScale = 1.f;
    float cellW = 7.4f;
    uint64_t fontEpoch = 1;

    float scrollX = 0.f;
    float scrollY = 0.f;
    float maxPaneTextW = 0.f;
    int hoverRow = -1;
    int hoverHeaderBtn = 0;  // 0=无, 1=上一处变更, 2=下一处变更
    int activeHunkIdx = -1;
    Rect prevHunkRect{};
    Rect nextHunkRect{};

    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;
    Rect lastBodyRect{};
    float lastPaneCodeW = 300.f;
    float lastGutterW = 56.f;
    float lastLineHeight = 20.f;
    int tabSize = 4;

    // 文本拖选与 Ctrl+C 复制
    bool selecting = false;
    bool hasSelection = false;
    bool selRightPane = false;
    size_t selAnchorRow = 0;
    size_t selHeadRow = 0;
    int selAnchorWide = 0;
    int selHeadWide = 0;

    std::unordered_map<uint64_t, DiffCachedLine> lineCache;
    std::vector<editor::TokenSpan> scratchTokens;

    size_t diffHunkCount() const override { return diff.hunks.size(); }
    int diffActiveHunkIndex() const override { return activeHunkIdx; }
    bool diffJumpToHunk(size_t index) override;
    bool diffStepHunk(int delta) override;
};

bool jumpDiffHunkTo(CodeDiffState& st, size_t idx) {
    if (idx >= st.diff.hunks.size()) return false;
    st.activeHunkIdx = static_cast<int>(idx);
    const size_t targetSrcRow = st.diff.hunks[idx].startRow;
    size_t targetDispRow = 0;
    for (size_t i = 0; i < st.displayRows.size(); ++i) {
        if (st.displayRows[i].entryKind != DiffDisplayRow::EntryKind::CollapsedGap &&
            st.displayRows[i].sourceRowIdx >= targetSrcRow) {
            targetDispRow = i;
            break;
        }
    }
    const float totalH =
        static_cast<float>(std::max<size_t>(1, st.displayRows.size())) * st.lastLineHeight + kDiffPadY * 2.f;
    st.scrollY = std::clamp(static_cast<float>(targetDispRow) * st.lastLineHeight - st.lastBodyRect.h * 0.25f,
                            0.f, std::max(0.f, totalH - st.lastBodyRect.h));
    requestRedraw();
    return true;
}

bool jumpToDiffHunk(CodeDiffState& st, int delta) {
    if (st.diff.hunks.empty()) return false;
    const int n = static_cast<int>(st.diff.hunks.size());
    const int idx = (st.activeHunkIdx < 0 || st.activeHunkIdx >= n)
                        ? ((delta >= 0) ? 0 : (n - 1))
                        : ((st.activeHunkIdx + delta % n + n) % n);
    return jumpDiffHunkTo(st, static_cast<size_t>(idx));
}

bool CodeDiffState::diffJumpToHunk(size_t index) { return jumpDiffHunkTo(*this, index); }
bool CodeDiffState::diffStepHunk(int delta) { return jumpToDiffHunk(*this, delta); }

int snapDiffWideToTabBoundary(int wIdx, const std::vector<std::pair<int, int>>& tabWideSpans) {
    for (const auto& [ts, te] : tabWideSpans) {
        if (wIdx > ts && wIdx < te) {
            return (wIdx - ts) * 2 >= (te - ts) ? te : ts;
        }
    }
    return wIdx;
}

std::wstring extractDiffSelectedText(CodeDiffState& st) {
    if (!st.hasSelection || st.displayRows.empty()) return {};
    size_t r1 = st.selAnchorRow;
    int c1 = st.selAnchorWide;
    size_t r2 = st.selHeadRow;
    int c2 = st.selHeadWide;
    if (r1 > r2 || (r1 == r2 && c1 > c2)) {
        std::swap(r1, r2);
        std::swap(c1, c2);
    }
    r1 = std::min(r1, st.displayRows.size() - 1);
    r2 = std::min(r2, st.displayRows.size() - 1);

    std::wstring out;
    std::wstring scratchWide;
    std::vector<int> scratchB2W;
    std::vector<size_t> scratchW2B;
    std::vector<std::pair<int, int>> scratchTabs;

    for (size_t ri = r1; ri <= r2; ++ri) {
        const auto& disp = st.displayRows[ri];
        if (disp.entryKind == DiffDisplayRow::EntryKind::CollapsedGap) continue;
        const auto& row = st.diff.rows[disp.sourceRowIdx];
        bool isRight = false;
        size_t lineNum = 0;
        std::string_view text;
        if (st.builtSideBySide) {
            isRight = st.selRightPane;
            lineNum = isRight ? row.rightLine : row.leftLine;
            text = isRight ? std::string_view(row.rightText) : std::string_view(row.leftText);
        } else {
            isRight = (disp.unifiedKind == 2);
            lineNum = isRight ? row.rightLine : row.leftLine;
            text = isRight ? std::string_view(row.rightText) : std::string_view(row.leftText);
        }
        if (lineNum == 0) continue;
        if (!out.empty()) out.push_back(L'\n');

        // 中间完整行直接按原 UTF-8 转宽字符，保留原始 \t 且零排版开销
        if (ri > r1 && ri < r2) {
            out.append(el::detail::utf8ToWide(text));
            continue;
        }
        detail::expandUtf8ToWideWithMap(text, 0, st.tabSize, scratchWide, scratchB2W, scratchW2B, &scratchTabs);
        const int wLen = static_cast<int>(scratchWide.size());
        const int fromW = (ri == r1) ? snapDiffWideToTabBoundary(std::clamp(c1, 0, wLen), scratchTabs) : 0;
        const int toW = (ri == r2) ? snapDiffWideToTabBoundary(std::clamp(c2, 0, wLen), scratchTabs) : wLen;
        if (toW > fromW && static_cast<size_t>(toW) < scratchW2B.size()) {
            const size_t fromByte = scratchW2B[static_cast<size_t>(fromW)];
            const size_t toByte = scratchW2B[static_cast<size_t>(toW)];
            if (toByte > fromByte && toByte <= text.size()) {
                out.append(el::detail::utf8ToWide(text.substr(fromByte, toByte - fromByte)));
            }
        }
    }
    return out;
}

void ensureDiffFont(CodeDiffState& st, std::wstring_view reqView, float fontSize, float dpiScale) {
    if (st.resolvedFont && st.requestedFamily == reqView &&
        std::abs(st.fontSize - fontSize) < 0.05f && std::abs(st.dpiScale - dpiScale) < 0.01f) {
        return;
    }
    st.requestedFamily.assign(reqView);
    const std::wstring reqStr(reqView);
    const wchar_t* cands[] = { reqStr.empty() ? nullptr : reqStr.c_str(), L"Cascadia Mono", L"Consolas",
                               L"DejaVu Sans Mono", L"Courier New" };
    std::wstring chosen = L"Consolas";
    float cw = fontSize * 0.6f;
    for (const wchar_t* fam : cands) {
        if (!fam || !*fam) continue;
        FontSpec fs;
        fs.family = fam;
        fs.size = fontSize;
        const TextMetrics mi = shaper().measure(L"i", fs, kInfinity, false);
        const TextMetrics mW = shaper().measure(L"W", fs, kInfinity, false);
        if (mW.width > 1.f && std::abs(mi.width - mW.width) <= 0.6f) {
            chosen = fam;
            cw = mW.width;
            break;
        }
    }
    st.resolvedFont = Theme::current().internFamily(chosen);
    st.cellW = std::max(4.f, std::round(cw * dpiScale) / dpiScale);
    st.fontSize = fontSize;
    st.dpiScale = dpiScale;
    ++st.fontEpoch;
    st.lineCache.clear();
}

void rebuildDisplayRows(CodeDiffState& st, bool sideBySide, bool collapseUnchanged, int contextLines) {
    st.displayRows.clear();
    st.builtSideBySide = sideBySide;
    st.builtCollapse = collapseUnchanged;
    st.builtContext = contextLines;

    const size_t n = st.diff.rows.size();
    if (n == 0) return;

    // 标记哪些行需要显示（非 Equal 行及其前后 contextLines 行）
    std::vector<uint8_t> keep(n, collapseUnchanged ? 0 : 1);
    if (collapseUnchanged) {
        const size_t ctx = static_cast<size_t>(std::max(0, contextLines));
        for (size_t i = 0; i < n; ++i) {
            if (st.diff.rows[i].kind != editor::DiffRowKind::Equal) {
                const size_t a = i > ctx ? (i - ctx) : 0;
                const size_t b = std::min(n - 1, i + ctx);
                for (size_t k = a; k <= b; ++k) keep[k] = 1;
            }
        }
    }

    auto appendSourceRow = [&](size_t idx) {
        const auto& r = st.diff.rows[idx];
        if (sideBySide) {
            st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::SideBySide, idx, 0, 0, 0, 0 });
        } else {
            if (r.kind == editor::DiffRowKind::Equal) {
                st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::Unified, idx, 0, 0, 0, 0 });
            } else if (r.kind == editor::DiffRowKind::Removed) {
                st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::Unified, idx, 1, 0, 0, 0 });
            } else if (r.kind == editor::DiffRowKind::Added) {
                st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::Unified, idx, 2, 0, 0, 0 });
            } else {
                // Modified 在统一视图下拆成先删后增两行
                st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::Unified, idx, 1, 0, 0, 0 });
                st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::Unified, idx, 2, 0, 0, 0 });
            }
        }
    };

    size_t i = 0;
    size_t gapSeq = 1;
    while (i < n) {
        if (keep[i]) {
            appendSourceRow(i++);
            continue;
        }
        const size_t gStart = i;
        while (i < n && !keep[i]) ++i;
        const size_t gEnd = i;
        const size_t gid = gapSeq++;
        if (gEnd - gStart < 3 || st.expandedGaps.count(gid) > 0) {
            for (size_t k = gStart; k < gEnd; ++k) appendSourceRow(k);
        } else {
            st.displayRows.push_back(DiffDisplayRow{ DiffDisplayRow::EntryKind::CollapsedGap, 0, 0, gStart, gEnd, gid });
        }
    }
}

const DiffCachedLine& getDiffLineLayout(CodeDiffState& st, bool isRight, size_t oneBasedLine,
                                        std::string_view text) {
    const uint64_t slotKey = (static_cast<uint64_t>(oneBasedLine) << 1) | (isRight ? 1ull : 0ull);
    const uint64_t h = fnv64(text) ^ (st.fontEpoch * 1315423911ull) ^ (static_cast<uint64_t>(st.tabSize) << 40);
    auto it = st.lineCache.find(slotKey);
    if (it != st.lineCache.end() && it->second.hash == h) {
        return it->second;
    }
    if (st.lineCache.size() >= 512) st.lineCache.clear();

    DiffCachedLine entry;
    entry.hash = h;
    detail::expandUtf8ToWideWithMap(text, 0, st.tabSize, entry.wide, entry.byteToWide, entry.wideToByte,
                                    &entry.tabWideSpans);

    FontSpec baseFont;
    baseFont.family = st.resolvedFont;
    baseFont.size = st.fontSize;
    entry.baseLayout = shaper().createLayout(entry.wide, baseFont, kInfinity, false, false);
    entry.width = entry.baseLayout ? entry.baseLayout->width() : 0.f;

    if (!text.empty() && entry.baseLayout) {
        const auto& doc = isRight ? st.rightDoc : st.leftDoc;
        auto& hl = isRight ? st.rightHl : st.leftHl;
        hl.tokensForLine(doc, oneBasedLine, st.scratchTokens);

        auto emit = [&](size_t f, size_t t, editor::TokenKind kind, uint8_t style) {
            if (f >= t || t > text.size()) return;
            const int wf = entry.byteToWide[f];
            const int wt = entry.byteToWide[t];
            if (wf >= wt) return;
            const float x = shaper().caretRect(*entry.baseLayout, wf).x;
            FontSpec rf = baseFont;
            rf.weight = (style & editor::kStyleBold) ? 700 : 400;
            rf.italic = (style & editor::kStyleItalic) != 0;
            auto lay = shaper().createLayout(entry.wide.substr(static_cast<size_t>(wf), static_cast<size_t>(wt - wf)),
                                             rf, kInfinity, false, false);
            if (lay) entry.runs.push_back(DiffCachedLine::Run{ x, kind, std::move(lay) });
        };

        size_t cur = 0;
        for (const auto& sp : st.scratchTokens) {
            if (sp.from > cur) emit(cur, std::min<size_t>(sp.from, text.size()), editor::TokenKind::Plain, 0);
            const size_t e = std::min<size_t>(sp.to, text.size());
            emit(sp.from, e, sp.kind, sp.style);
            cur = e;
        }
        if (cur < text.size()) emit(cur, text.size(), editor::TokenKind::Plain, 0);
    }

    auto [ins, _] = st.lineCache.insert_or_assign(slotKey, std::move(entry));
    return ins->second;
}

struct CodeDiffVisual : VisualBase {
    std::shared_ptr<CodeDiffState> st;
    CodeEditorTheme theme;
    bool followSystemTheme = true;
    std::wstring leftTitle;
    std::wstring rightTitle;
    std::wstring fontFamily = L"Cascadia Mono";
    float fontSize = 12.5f;
    float lineHeight = 20.f;
    bool sideBySide = true;
    bool showHeader = true;
    bool showLineNumbers = true;
    bool framed = true;
};

Size measureCodeDiff(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const CodeDiffVisual*>(raw);
    const float w = isFinite(c.maxW) ? c.maxW : 720.f;
    const float rowsH = static_cast<float>(std::max<size_t>(1, v.st->displayRows.size())) * v.lineHeight + kDiffPadY * 2.f;
    const float naturalH = (v.showHeader ? kDiffHeaderH : 0.f) + rowsH + (v.framed ? 2.f : 0.f);
    const float h = isFinite(c.maxH) ? std::min(c.maxH, std::max(180.f, naturalH)) : std::min(420.f, naturalH);
    return Size{ w, h };
}

void drawCodeDiff(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CodeDiffVisual*>(raw);
    if (!v.st) return;
    auto& st = *v.st;
    const bool dark = Theme::current().dark();
    const CodeEditorTheme& theme = v.followSystemTheme ? defaultCodeEditorTheme(dark) : v.theme;

    ensureDiffFont(st, v.fontFamily, v.fontSize, c.dpiScale());
    st.lastLineHeight = v.lineHeight;

    // Diff 语义色板（暗/亮自适应高可读度）
    const Color addRowBg = dark ? Color(0x2422C55Eu) : Color(0x2216A34Au);
    const Color addInlineBg = dark ? Color(0x5A22C55Eu) : Color(0x4D22C55Eu);
    const Color addGutterBg = dark ? Color(0x3622C55Eu) : Color(0x3016A34Au);
    const Color addAccent = dark ? Color(0xFF4ADE80u) : Color(0xFF15803Du);

    const Color delRowBg = dark ? Color(0x28EF4444u) : Color(0x22DC2626u);
    const Color delInlineBg = dark ? Color(0x62EF4444u) : Color(0x4DEF4444u);
    const Color delGutterBg = dark ? Color(0x38EF4444u) : Color(0x30DC2626u);
    const Color delAccent = dark ? Color(0xFFF87171u) : Color(0xFFDC2626u);

    const Color emptyFillerBg = dark ? Color(0x14FFFFFFu) : Color(0x0D0F172Au);
    const Color gapRowBg = dark ? Color(0xFF1C2330u) : Color(0xFFEFF4FBu);
    const Color gapHoverBg = dark ? Color(0xFF263145u) : Color(0xFFDFEAF8u);

    const float inset = v.framed ? 1.f : 0.f;
    const float radius = v.framed ? 8.f : 0.f;
    if (v.framed) {
        c.fillRoundRect(v.bounds, radius, theme.background);
        c.strokeRoundRect(v.bounds, radius, theme.gutterBorder, 1.f);
    } else {
        c.fillRect(v.bounds, theme.background);
    }

    const Rect inner{ v.bounds.x + inset, v.bounds.y + inset,
                      std::max(0.f, v.bounds.w - inset * 2.f),
                      std::max(0.f, v.bounds.h - inset * 2.f) };
    if (inner.w <= 8.f || inner.h <= 8.f) return;

    c.pushClip(inner);

    const float headerH = v.showHeader ? kDiffHeaderH : 0.f;
    const FontSpec uiFont = Tok::font(Tk::kFontBase);
    FontSpec smFont = uiFont;
    smFont.size = 12.f;
    FontSpec numFont;
    numFont.family = st.resolvedFont;
    numFont.size = std::max(10.f, st.fontSize - 1.f);

    // 1. 顶栏（文件名 + 差异统计徽章 + Hunk ↑/↓ 跳转按钮）
    st.prevHunkRect = Rect{};
    st.nextHunkRect = Rect{};
    if (headerH > 0.f) {
        const Rect hdr{ inner.x, inner.y, inner.w, headerH };
        if (v.framed && radius > 1.f) {
            const float hr = std::max(0.f, radius - 1.f);
            c.fillRoundRect(hdr, Corners{ hr, hr, 0.f, 0.f }, theme.gutterBg);
        } else {
            c.fillRect(hdr, theme.gutterBg);
        }
        c.drawLine(Point{ hdr.x, hdr.bottom() }, Point{ hdr.right(), hdr.bottom() }, theme.gutterBorder, 1.f);

        // 右上角：+新增 / -删除 统计徽章 + 变更块计数 + ↑ / ↓ 跳转按钮
        const size_t totalAdd = st.diff.addedLines + st.diff.modifiedLines;
        const size_t totalDel = st.diff.removedLines + st.diff.modifiedLines;
        const std::wstring addStr = L"+" + std::to_wstring(totalAdd);
        const std::wstring delStr = L"-" + std::to_wstring(totalDel);
        const float addW = shaper().measure(addStr, smFont, kInfinity, false).width + 12.f;
        const float delW = shaper().measure(delStr, smFont, kInfinity, false).width + 12.f;

        float rightCursor = hdr.right() - 10.f;
        if (!st.diff.hunks.empty()) {
            constexpr float btnW = 24.f;
            const float btnH = hdr.h - 12.f;
            const float btnY = hdr.y + 6.f;
            st.nextHunkRect = Rect{ rightCursor - btnW, btnY, btnW, btnH };
            rightCursor = st.nextHunkRect.x - 4.f;
            st.prevHunkRect = Rect{ rightCursor - btnW, btnY, btnW, btnH };
            rightCursor = st.prevHunkRect.x - 8.f;

            const Color btnBg = dark ? Color(0xFF232936u) : Color(0xFFEDF2F7u);
            const Color btnHoverBg = dark ? Color(0xFF30384Au) : Color(0xFFDFE7F2u);
            c.fillRoundRect(st.prevHunkRect, 4.f, st.hoverHeaderBtn == 1 ? btnHoverBg : btnBg);
            c.strokeRoundRect(st.prevHunkRect, 4.f, theme.gutterBorder, 1.f);
            paintText(c, L"↑", smFont, st.prevHunkRect, theme.activeLineNumber, Align::Center, false, false);

            c.fillRoundRect(st.nextHunkRect, 4.f, st.hoverHeaderBtn == 2 ? btnHoverBg : btnBg);
            c.strokeRoundRect(st.nextHunkRect, 4.f, theme.gutterBorder, 1.f);
            paintText(c, L"↓", smFont, st.nextHunkRect, theme.activeLineNumber, Align::Center, false, false);

            const std::wstring hunkLbl =
                (st.activeHunkIdx >= 0)
                    ? (std::to_wstring(st.activeHunkIdx + 1) + L"/" + std::to_wstring(st.diff.hunks.size()) + L" 变更")
                    : (std::to_wstring(st.diff.hunks.size()) + L" 处变更");
            const float hunkW = shaper().measure(hunkLbl, smFont, kInfinity, false).width + 6.f;
            const Rect hunkRect{ rightCursor - hunkW, hdr.y, hunkW, hdr.h };
            paintText(c, hunkLbl, smFont, hunkRect, theme.lineNumber, Align::Center, false, false);
            rightCursor = hunkRect.x - 8.f;
        }

        const Rect delPill{ rightCursor - delW, hdr.y + 6.f, delW, hdr.h - 12.f };
        const Rect addPill{ delPill.x - 6.f - addW, hdr.y + 6.f, addW, hdr.h - 12.f };
        c.fillRoundRect(addPill, 4.f, addGutterBg);
        paintText(c, addStr, smFont, addPill, addAccent, Align::Center, false, false);
        c.fillRoundRect(delPill, 4.f, delGutterBg);
        paintText(c, delStr, smFont, delPill, delAccent, Align::Center, false, false);

        const float rightControlsSpan = hdr.right() - addPill.x + 12.f;
        if (v.sideBySide) {
            const float midX = std::round(hdr.x + hdr.w * 0.5f);
            paintText(c, v.leftTitle, smFont, Rect{ hdr.x + 12.f, hdr.y, std::max(40.f, midX - hdr.x - 24.f), hdr.h },
                      theme.activeLineNumber, Align::Start, false, true);
            c.drawLine(Point{ midX, hdr.y + 6.f }, Point{ midX, hdr.bottom() - 6.f }, theme.gutterBorder, 1.f);
            paintText(c, v.rightTitle, smFont,
                      Rect{ midX + 12.f, hdr.y, std::max(40.f, hdr.right() - midX - rightControlsSpan - 12.f), hdr.h },
                      theme.activeLineNumber, Align::Start, false, true);
        } else {
            const std::wstring title = v.leftTitle + L"  →  " + v.rightTitle;
            paintText(c, title, smFont,
                      Rect{ hdr.x + 12.f, hdr.y, std::max(40.f, hdr.w - rightControlsSpan - 16.f), hdr.h },
                      theme.activeLineNumber, Align::Start, false, true);
        }
    }

    // 2. 正文滚动区
    const Rect body{ inner.x, inner.y + headerH, inner.w, std::max(0.f, inner.h - headerH) };
    st.lastBodyRect = body;
    if (body.h <= 2.f) {
        c.popClip();
        return;
    }

    const size_t totalRows = st.displayRows.size();
    const float totalH = static_cast<float>(std::max<size_t>(1, totalRows)) * v.lineHeight + kDiffPadY * 2.f;
    st.scrollY = std::clamp(st.scrollY, 0.f, std::max(0.f, totalH - body.h));

    const size_t firstRow =
        (st.scrollY > v.lineHeight) ? static_cast<size_t>(std::floor((st.scrollY - v.lineHeight) / v.lineHeight)) : 0;
    const size_t lastRow =
        std::min(totalRows, static_cast<size_t>(std::ceil((st.scrollY + body.h + v.lineHeight) / v.lineHeight)) + 1);

    const float originY = body.y + kDiffPadY - st.scrollY;
    const float gutterNumW = v.showLineNumbers ? 40.f : 0.f;
    const float signW = 16.f;
    const float paneGutterW = gutterNumW + signW;
    const float uGutterW = (v.showLineNumbers ? gutterNumW * 2.f : 0.f) + signW;
    st.lastGutterW = v.sideBySide ? paneGutterW : uGutterW;
    st.lastPaneCodeW =
        v.sideBySide ? std::max(40.f, body.w * 0.5f - paneGutterW - 14.f) : std::max(40.f, body.w - uGutterW - 14.f);

    // 规范化拖选区间（若存在）
    size_t selR1 = st.selAnchorRow;
    int selC1 = st.selAnchorWide;
    size_t selR2 = st.selHeadRow;
    int selC2 = st.selHeadWide;
    if (selR1 > selR2 || (selR1 == selR2 && selC1 > selC2)) {
        std::swap(selR1, selR2);
        std::swap(selC1, selC2);
    }

    auto paintPaneCode = [&](const Rect& codeClip, float y, size_t dispRowIdx, bool isRight, size_t lineNum,
                             std::string_view text, const std::vector<editor::InlineDiffSpan>& inlineSpans,
                             Color inlineBg) {
        if (codeClip.w <= 2.f || lineNum == 0) return;
        const auto& cached = getDiffLineLayout(st, isRight, lineNum, text);
        if (cached.width > st.maxPaneTextW) st.maxPaneTextW = cached.width;

        c.pushClip(codeClip);
        const float x0 = codeClip.x + 6.f - st.scrollX;

        // 鼠标拖选高亮
        if (st.hasSelection && cached.baseLayout && dispRowIdx >= selR1 && dispRowIdx <= selR2 &&
            (!v.sideBySide || st.selRightPane == isRight)) {
            const int wLen = static_cast<int>(cached.wide.size());
            const int wf = (dispRowIdx == selR1) ? std::clamp(selC1, 0, wLen) : 0;
            const int wt = (dispRowIdx == selR2) ? std::clamp(selC2, 0, wLen) : wLen;
            const float sx1 = x0 + shaper().caretRect(*cached.baseLayout, wf).x;
            float sx2 = x0 + shaper().caretRect(*cached.baseLayout, wt).x;
            if (dispRowIdx < selR2) sx2 += st.cellW * 0.7f;
            if (sx2 > sx1) {
                c.fillRect(Rect{ sx1, y, sx2 - sx1, v.lineHeight }, theme.selectionBg);
            }
        }

        // 行内字符级差异高亮底块
        if (cached.baseLayout && !inlineSpans.empty()) {
            for (const auto& sp : inlineSpans) {
                const size_t sf = std::min<size_t>(sp.from, cached.byteToWide.size() - 1);
                const size_t stEnd = std::min<size_t>(sp.to, cached.byteToWide.size() - 1);
                if (stEnd <= sf) continue;
                const float x1 = x0 + shaper().caretRect(*cached.baseLayout, cached.byteToWide[sf]).x;
                const float x2 = x0 + shaper().caretRect(*cached.baseLayout, cached.byteToWide[stEnd]).x;
                if (x2 > x1) {
                    c.fillRoundRect(Rect{ x1, y + 1.f, x2 - x1, v.lineHeight - 2.f }, 2.f, inlineBg);
                }
            }
        }

        const float textPadY =
            cached.baseLayout ? std::max(0.f, (v.lineHeight - cached.baseLayout->height()) * 0.5f) : 1.f;
        for (const auto& run : cached.runs) {
            if (!run.layout) continue;
            const float rx = x0 + run.x;
            if (rx + run.layout->width() < codeClip.x) continue;
            if (rx > codeClip.right()) break;
            c.drawText(*run.layout, Point{ rx, y + textPadY }, detail::resolveEditorTokenColor(run.kind, theme));
        }
        c.popClip();
    };

    c.pushClip(body);

    if (v.sideBySide) {
        const float halfW = std::floor(body.w * 0.5f);
        const float midX = body.x + halfW;

        // 中缝竖线
        c.drawLine(Point{ midX, body.y }, Point{ midX, body.bottom() }, theme.gutterBorder, 1.f);

        for (size_t ri = firstRow; ri < lastRow; ++ri) {
            const float y = originY + static_cast<float>(ri) * v.lineHeight;
            if (y + v.lineHeight < body.y || y > body.bottom()) continue;
            const auto& disp = st.displayRows[ri];

            if (disp.entryKind == DiffDisplayRow::EntryKind::CollapsedGap) {
                const bool hov = (static_cast<int>(ri) == st.hoverRow);
                c.fillRect(Rect{ body.x, y, body.w, v.lineHeight }, hov ? gapHoverBg : gapRowBg);
                const size_t cnt = disp.gapEndRow - disp.gapStartRow;
                const std::wstring lbl = L"⋯  点击展开 " + std::to_wstring(cnt) + L" 行未变更代码  ⋯";
                paintText(c, lbl, smFont, Rect{ body.x, y, body.w, v.lineHeight }, theme.foldPillText, Align::Center,
                          false, false);
                continue;
            }

            const auto& row = st.diff.rows[disp.sourceRowIdx];
            const Rect leftPane{ body.x, y, halfW, v.lineHeight };
            const Rect rightPane{ midX + 1.f, y, std::max(0.f, body.right() - (midX + 1.f)), v.lineHeight };

            // 左侧背景与 Gutter
            const bool leftRemoved = (row.kind == editor::DiffRowKind::Removed || row.kind == editor::DiffRowKind::Modified);
            if (row.leftLine == 0) {
                c.fillRect(leftPane, emptyFillerBg);
            } else {
                c.fillRect(Rect{ leftPane.x, y, paneGutterW, v.lineHeight }, leftRemoved ? delGutterBg : theme.gutterBg);
                if (leftRemoved) c.fillRect(Rect{ leftPane.x + paneGutterW, y, leftPane.w - paneGutterW, v.lineHeight }, delRowBg);
                if (v.showLineNumbers) {
                    paintText(c, std::to_wstring(row.leftLine), numFont,
                              Rect{ leftPane.x + 2.f, y, gutterNumW - 6.f, v.lineHeight },
                              leftRemoved ? delAccent : theme.lineNumber, Align::End, false, false);
                }
                if (leftRemoved) {
                    paintText(c, L"-", numFont, Rect{ leftPane.x + gutterNumW, y, signW, v.lineHeight },
                              delAccent, Align::Center, false, false);
                }
                paintPaneCode(Rect{ leftPane.x + paneGutterW, y, std::max(0.f, leftPane.w - paneGutterW), v.lineHeight },
                              y, ri, false, row.leftLine, row.leftText, row.leftInline, delInlineBg);
            }

            // 右侧背景与 Gutter
            const bool rightAdded = (row.kind == editor::DiffRowKind::Added || row.kind == editor::DiffRowKind::Modified);
            if (row.rightLine == 0) {
                c.fillRect(rightPane, emptyFillerBg);
            } else {
                c.fillRect(Rect{ rightPane.x, y, paneGutterW, v.lineHeight }, rightAdded ? addGutterBg : theme.gutterBg);
                if (rightAdded) c.fillRect(Rect{ rightPane.x + paneGutterW, y, rightPane.w - paneGutterW, v.lineHeight }, addRowBg);
                if (v.showLineNumbers) {
                    paintText(c, std::to_wstring(row.rightLine), numFont,
                              Rect{ rightPane.x + 2.f, y, gutterNumW - 6.f, v.lineHeight },
                              rightAdded ? addAccent : theme.lineNumber, Align::End, false, false);
                }
                if (rightAdded) {
                    paintText(c, L"+", numFont, Rect{ rightPane.x + gutterNumW, y, signW, v.lineHeight },
                              addAccent, Align::Center, false, false);
                }
                paintPaneCode(
                    Rect{ rightPane.x + paneGutterW, y, std::max(0.f, rightPane.w - paneGutterW - 14.f), v.lineHeight },
                    y, ri, true, row.rightLine, row.rightText, row.rightInline, addInlineBg);
            }
        }
    } else {
        // 统一单栏模式（双行号列 + 符号列 + 代码区）
        for (size_t ri = firstRow; ri < lastRow; ++ri) {
            const float y = originY + static_cast<float>(ri) * v.lineHeight;
            if (y + v.lineHeight < body.y || y > body.bottom()) continue;
            const auto& disp = st.displayRows[ri];

            if (disp.entryKind == DiffDisplayRow::EntryKind::CollapsedGap) {
                const bool hov = (static_cast<int>(ri) == st.hoverRow);
                c.fillRect(Rect{ body.x, y, body.w, v.lineHeight }, hov ? gapHoverBg : gapRowBg);
                const size_t cnt = disp.gapEndRow - disp.gapStartRow;
                const std::wstring lbl = L"⋯  点击展开 " + std::to_wstring(cnt) + L" 行未变更代码  ⋯";
                paintText(c, lbl, smFont, Rect{ body.x, y, body.w, v.lineHeight }, theme.foldPillText, Align::Center,
                          false, false);
                continue;
            }

            const auto& row = st.diff.rows[disp.sourceRowIdx];
            const bool isDel = (disp.unifiedKind == 1);
            const bool isAdd = (disp.unifiedKind == 2);
            c.fillRect(Rect{ body.x, y, uGutterW, v.lineHeight },
                       isDel ? delGutterBg : (isAdd ? addGutterBg : theme.gutterBg));
            if (isDel) c.fillRect(Rect{ body.x + uGutterW, y, body.w - uGutterW, v.lineHeight }, delRowBg);
            else if (isAdd) c.fillRect(Rect{ body.x + uGutterW, y, body.w - uGutterW, v.lineHeight }, addRowBg);

            if (v.showLineNumbers) {
                if (!isAdd && row.leftLine > 0) {
                    paintText(c, std::to_wstring(row.leftLine), numFont,
                              Rect{ body.x + 2.f, y, gutterNumW - 6.f, v.lineHeight },
                              isDel ? delAccent : theme.lineNumber, Align::End, false, false);
                }
                if (!isDel && row.rightLine > 0) {
                    paintText(c, std::to_wstring(row.rightLine), numFont,
                              Rect{ body.x + gutterNumW + 2.f, y, gutterNumW - 6.f, v.lineHeight },
                              isAdd ? addAccent : theme.lineNumber, Align::End, false, false);
                }
            }
            if (isDel || isAdd) {
                paintText(c, isDel ? L"-" : L"+", numFont,
                          Rect{ body.x + (v.showLineNumbers ? gutterNumW * 2.f : 0.f), y, signW, v.lineHeight },
                          isDel ? delAccent : addAccent, Align::Center, false, false);
            }
            paintPaneCode(Rect{ body.x + uGutterW, y, std::max(0.f, body.w - uGutterW - 14.f), v.lineHeight }, y, ri,
                          isAdd, isAdd ? row.rightLine : row.leftLine,
                          isAdd ? std::string_view(row.rightText) : std::string_view(row.leftText),
                          isAdd ? row.rightInline : row.leftInline, isAdd ? addInlineBg : delInlineBg);
        }
    }

    // 3. 纵向滚动条概览标尺（Diff Overview Ruler）+ 平滑动画纵/横滚动条
    if (totalRows > 0 && body.h > 20.f) {
        const float trackY = body.y + 4.f;
        const float trackH = std::max(1.f, body.h - 8.f);
        const float rulerW = detail::kCodeScrollIdleThick;
        const float rulerX = body.right() - rulerW - detail::kCodeScrollMargin;
        const float invRows = 1.f / static_cast<float>(totalRows);
        const float tickH = std::max(2.f, trackH * invRows);
        for (size_t ri = 0; ri < totalRows; ++ri) {
            const auto& disp = st.displayRows[ri];
            if (disp.entryKind == DiffDisplayRow::EntryKind::CollapsedGap) continue;
            const auto& row = st.diff.rows[disp.sourceRowIdx];
            Color tickCol{};
            if (v.sideBySide) {
                if (row.kind == editor::DiffRowKind::Added) tickCol = addAccent.withAlpha(0.75f);
                else if (row.kind == editor::DiffRowKind::Removed) tickCol = delAccent.withAlpha(0.75f);
                else if (row.kind == editor::DiffRowKind::Modified) tickCol = theme.diagWarning.withAlpha(0.8f);
                else continue;
            } else {
                if (disp.unifiedKind == 2) tickCol = addAccent.withAlpha(0.75f);
                else if (disp.unifiedKind == 1) tickCol = delAccent.withAlpha(0.75f);
                else continue;
            }
            const float ty = trackY + static_cast<float>(ri) * invRows * trackH;
            c.fillRect(Rect{ rulerX, ty, rulerW, tickH }, tickCol);
        }
    }
    const double animNow = animationNowMs();
    const bool vAnim = st.vBar.advance(animNow);
    st.vBar.computeVertical(body, 4.f, 4.f, st.scrollY, totalH, body.h);
    st.vBar.paint(c, theme.plain, true, vAnim);

    const float totalContentW = st.maxPaneTextW + 24.f;
    if (totalContentW > st.lastPaneCodeW + 1.f && body.w > 80.f) {
        st.scrollX = std::clamp(st.scrollX, 0.f, std::max(0.f, totalContentW - st.lastPaneCodeW));
        const bool hAnim = st.hBar.advance(animNow);
        st.hBar.computeHorizontal(body, 8.f, 16.f, st.vBar.active(), st.scrollX, totalContentW, st.lastPaneCodeW);
        st.hBar.paint(c, theme.plain, false, hAnim);
    } else {
        st.hBar.resetGeometry();
    }

    c.popClip();  // body
    c.popClip();  // inner
}

uint64_t fnv64Wide(std::wstring_view s) {
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : s) {
        const uint32_t u = static_cast<uint32_t>(ch);
        h ^= (u & 0xFFu);
        h *= 1099511628211ull;
        h ^= ((u >> 8) & 0xFFu);
        h *= 1099511628211ull;
    }
    h ^= static_cast<uint64_t>(s.size());
    h *= 1099511628211ull;
    return h;
}

}  // namespace

void CodeDiffView(const CodeDiffProps& props, Modifier m) {
    auto& st = UseMemo<std::shared_ptr<CodeDiffState>>(0, [] { return std::make_shared<CodeDiffState>(); });
    if (props.controller) props.controller->bindTarget(st);

    const std::wstring_view langWide = props.language ? std::wstring_view(props.language) : std::wstring_view(L"cpp");
    uint64_t key = fnv64Wide(props.leftText);
    key ^= fnv64Wide(props.rightText) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
    key ^= fnv64Wide(langWide) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
    key ^= (props.ignoreWhitespace ? 0x9e3779b97f4a7c15ull : 0ull);

    if (st->contentKey != key) {
        const std::string leftUtf8 = el::detail::wideToUtf8(props.leftText);
        const std::string rightUtf8 = el::detail::wideToUtf8(props.rightText);
        const std::string langUtf8 = el::detail::wideToUtf8(langWide);
        st->contentKey = key;
        st->language = langUtf8;
        editor::DiffOptions diffOpt;
        diffOpt.ignoreWhitespace = props.ignoreWhitespace;
        st->diff = editor::computeDiff(leftUtf8, rightUtf8, diffOpt);
        st->leftDoc = editor::Text::of(leftUtf8);
        st->rightDoc = editor::Text::of(rightUtf8);
        st->leftHl.setLanguage(langUtf8);
        st->rightHl.setLanguage(langUtf8);
        st->leftHl.reset(st->leftDoc);
        st->rightHl.reset(st->rightDoc);
        st->expandedGaps.clear();
        st->lineCache.clear();
        st->scrollX = 0.f;
        st->scrollY = 0.f;
        st->maxPaneTextW = 0.f;
        st->activeHunkIdx = -1;
        st->hasSelection = false;
        st->selecting = false;
        rebuildDisplayRows(*st, props.sideBySide, props.collapseUnchanged, props.contextLines);
    } else if (st->builtSideBySide != props.sideBySide || st->builtCollapse != props.collapseUnchanged ||
               st->builtContext != props.contextLines) {
        if (st->builtContext != props.contextLines) st->expandedGaps.clear();
        st->hasSelection = false;
        st->selecting = false;
        rebuildDisplayRows(*st, props.sideBySide, props.collapseUnchanged, props.contextLines);
    }
    st->tabSize = std::clamp(props.tabSize, 1, 16);

    auto vis = std::make_shared<CodeDiffVisual>();
    vis->st = st;
    vis->followSystemTheme = (props.theme == nullptr);
    vis->theme = props.theme ? *props.theme : defaultCodeEditorTheme(Theme::current().dark());
    vis->leftTitle = props.leftTitle ? props.leftTitle : L"原文件";
    vis->rightTitle = props.rightTitle ? props.rightTitle : L"修改后";
    vis->fontFamily = (props.fontFamily && *props.fontFamily) ? std::wstring(props.fontFamily)
                                                              : std::wstring(L"Cascadia Mono");
    vis->fontSize = props.fontSize;
    vis->lineHeight = props.lineHeight;
    vis->sideBySide = props.sideBySide;
    vis->showHeader = props.showHeader;
    vis->showLineNumbers = props.showLineNumbers;
    vis->framed = props.framed;

    EmitSpec spec;
    spec.kind = ComponentKind::CodeDiff;
    spec.visual = vis;
    spec.draw = drawCodeDiff;
    spec.measure = measureCodeDiff;
    spec.focusable = true;
    spec.hitTestable = true;
    spec.customFocusRing = true;
    spec.onEvent = [st, vis](Event& e) -> bool {
        auto hitTestCell = [&](Point winPos, bool lockRightPane, bool& outRight, size_t& outRow, int& outWide) -> bool {
            if (st->displayRows.empty()) return false;
            const float relY = (winPos.y - st->lastBodyRect.y - kDiffPadY) + st->scrollY;
            const size_t ri = static_cast<size_t>(std::clamp<int>(
                static_cast<int>(std::floor(relY / std::max(1.f, st->lastLineHeight))),
                0, static_cast<int>(st->displayRows.size()) - 1));
            outRow = ri;
            const auto& disp = st->displayRows[ri];
            if (disp.entryKind == DiffDisplayRow::EntryKind::CollapsedGap) {
                outWide = 0;
                return false;
            }
            const auto& row = st->diff.rows[disp.sourceRowIdx];
            float codeOriginX = st->lastBodyRect.x + st->lastGutterW + 6.f;
            bool isRight = false;
            if (vis->sideBySide) {
                const float midX = st->lastBodyRect.x + std::floor(st->lastBodyRect.w * 0.5f);
                isRight = lockRightPane ? st->selRightPane : (winPos.x > midX);
                codeOriginX = (isRight ? (midX + 1.f) : st->lastBodyRect.x) + st->lastGutterW + 6.f;
            } else {
                isRight = (disp.unifiedKind == 2);
            }
            outRight = isRight;
            const size_t lineNum = isRight ? row.rightLine : row.leftLine;
            if (lineNum == 0) {
                outWide = 0;
                return true;
            }
            const std::string_view text =
                isRight ? std::string_view(row.rightText) : std::string_view(row.leftText);
            const auto& cached = getDiffLineLayout(*st, isRight, lineNum, text);
            const float relX = std::max(0.f, (winPos.x - codeOriginX) + st->scrollX);
            if (cached.baseLayout && !cached.wide.empty()) {
                outWide = snapDiffWideToTabBoundary(
                    std::clamp(shaper().hitTest(*cached.baseLayout, Point{ relX, st->lastLineHeight * 0.5f }),
                               0, static_cast<int>(cached.wide.size())),
                    cached.tabWideSpans);
            } else {
                outWide = 0;
            }
            return true;
        };

        switch (e.type) {
            case EventType::Wheel: {
                const float step = e.wheel * st->lastLineHeight * 3.f;
                if (e.shift) {
                    const float maxX = std::max(0.f, st->maxPaneTextW + 24.f - st->lastPaneCodeW);
                    st->scrollX = std::clamp(st->scrollX - step, 0.f, maxX);
                } else {
                    const float totalH = static_cast<float>(std::max<size_t>(1, st->displayRows.size())) *
                                             st->lastLineHeight +
                                         kDiffPadY * 2.f;
                    const float maxY = std::max(0.f, totalH - st->lastBodyRect.h);
                    st->scrollY = std::clamp(st->scrollY - step, 0.f, maxY);
                }
                requestRedraw();
                e.stop();
                return true;
            }
            case EventType::PointerDown: {
                if (e.button != 0) return false;
                const Point pos = e.layoutPos();
                // 顶栏 Hunk ↑ / ↓ 跳转按钮点击
                auto hitRect = [&](const Rect& r) {
                    return r.w > 0.f && pos.x >= r.x && pos.x <= r.right() &&
                           pos.y >= r.y && pos.y <= r.bottom();
                };
                if (hitRect(st->prevHunkRect)) {
                    jumpToDiffHunk(*st, -1);
                    e.stop();
                    return true;
                }
                if (hitRect(st->nextHunkRect)) {
                    jumpToDiffHunk(*st, 1);
                    e.stop();
                    return true;
                }

                if (pos.y >= st->lastBodyRect.y && pos.y <= st->lastBodyRect.bottom()) {
                    const float totalH = static_cast<float>(std::max<size_t>(1, st->displayRows.size())) *
                                             st->lastLineHeight +
                                         kDiffPadY * 2.f;
                    const float maxScrollY = std::max(0.f, totalH - st->lastBodyRect.h);
                    if (st->vBar.beginPress(pos, true, st->lastBodyRect, st->scrollY, maxScrollY)) {
                        window().setCursor(CursorShape::Arrow);
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    const float maxScrollX = std::max(0.f, st->maxPaneTextW + 24.f - st->lastPaneCodeW);
                    if (st->hBar.beginPress(pos, false, st->lastBodyRect, st->scrollX, maxScrollX)) {
                        window().setCursor(CursorShape::Arrow);
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                    // 点击折叠未变更代码条展开（清理基于旧行索引的选区防止越界错位）
                    const float relY = (pos.y - st->lastBodyRect.y - kDiffPadY) + st->scrollY;
                    if (relY >= 0.f) {
                        const size_t idx = static_cast<size_t>(std::floor(relY / st->lastLineHeight));
                        if (idx < st->displayRows.size() &&
                            st->displayRows[idx].entryKind == DiffDisplayRow::EntryKind::CollapsedGap) {
                            st->expandedGaps.insert(st->displayRows[idx].gapId);
                            st->hasSelection = false;
                            st->selecting = false;
                            rebuildDisplayRows(*st, st->builtSideBySide, st->builtCollapse, st->builtContext);
                            requestRedraw();
                            e.stop();
                            return true;
                        }
                    }
                    // 开始文本拖选
                    bool isRight = false;
                    size_t rowIdx = 0;
                    int wideIdx = 0;
                    if (hitTestCell(pos, false, isRight, rowIdx, wideIdx)) {
                        st->selecting = true;
                        st->hasSelection = true;
                        st->selRightPane = isRight;
                        st->selAnchorRow = rowIdx;
                        st->selHeadRow = rowIdx;
                        st->selAnchorWide = wideIdx;
                        st->selHeadWide = wideIdx;
                        requestRedraw();
                        e.stop();
                        return true;
                    }
                }
                return false;
            }
            case EventType::PointerMove: {
                const Point pos = e.layoutPos();
                if (st->hBar.dragging) {
                    window().setCursor(CursorShape::Arrow);
                    const float maxScrollX = std::max(0.f, st->maxPaneTextW + 24.f - st->lastPaneCodeW);
                    st->hBar.updateDrag(pos, false, std::max(1.f, st->lastBodyRect.w - 24.f), st->scrollX, maxScrollX);
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->vBar.dragging) {
                    window().setCursor(CursorShape::Arrow);
                    const float totalH = static_cast<float>(std::max<size_t>(1, st->displayRows.size())) *
                                             st->lastLineHeight +
                                         kDiffPadY * 2.f;
                    const float maxScroll = std::max(0.f, totalH - st->lastBodyRect.h);
                    st->vBar.updateDrag(pos, true, std::max(1.f, st->lastBodyRect.h - 8.f), st->scrollY, maxScroll);
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (st->selecting) {
                    bool isRight = st->selRightPane;
                    size_t rowIdx = st->selHeadRow;
                    int wideIdx = st->selHeadWide;
                    if (hitTestCell(pos, true, isRight, rowIdx, wideIdx)) {
                        st->selHeadRow = rowIdx;
                        st->selHeadWide = wideIdx;
                        requestRedraw();
                    }
                    e.stop();
                    return true;
                }
                auto hitRect = [&](const Rect& r) {
                    return r.w > 0.f && pos.x >= r.x && pos.x <= r.right() &&
                           pos.y >= r.y && pos.y <= r.bottom();
                };
                const int nextBtn = hitRect(st->prevHunkRect) ? 1 : (hitRect(st->nextHunkRect) ? 2 : 0);
                if (nextBtn != st->hoverHeaderBtn) {
                    st->hoverHeaderBtn = nextBtn;
                    window().setCursor(nextBtn != 0 ? CursorShape::Hand : CursorShape::Arrow);
                    requestRedraw();
                }
                const bool overVBar = st->vBar.active() && st->vBar.trackRect.contains(pos);
                const bool overHBar = !overVBar && st->hBar.active() && st->hBar.trackRect.contains(pos);
                if (st->vBar.setHovered(overVBar) || st->hBar.setHovered(overHBar)) {
                    requestRedraw();
                }
                if (overVBar || overHBar) {
                    window().setCursor(CursorShape::Arrow);
                    if (st->hoverRow != -1) {
                        st->hoverRow = -1;
                        requestRedraw();
                    }
                    return false;
                }
                if (nextBtn == 0 && pos.y >= st->lastBodyRect.y && pos.y <= st->lastBodyRect.bottom()) {
                    const float relY = (pos.y - st->lastBodyRect.y - kDiffPadY) + st->scrollY;
                    const int row = relY >= 0.f ? static_cast<int>(std::floor(relY / st->lastLineHeight)) : -1;
                    const bool isGap = (row >= 0 && static_cast<size_t>(row) < st->displayRows.size() &&
                                        st->displayRows[static_cast<size_t>(row)].entryKind ==
                                            DiffDisplayRow::EntryKind::CollapsedGap);
                    window().setCursor(isGap ? CursorShape::Hand : CursorShape::IBeam);
                    if (row != st->hoverRow) {
                        st->hoverRow = row;
                        requestRedraw();
                    }
                }
                return false;
            }
            case EventType::PointerUp: {
                const Point pos = e.layoutPos();
                const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
                const bool wasBarDrag = st->vBar.dragging || st->hBar.dragging;
                st->vBar.setDragging(false);
                st->hBar.setDragging(false);
                if (wasBarDrag) {
                    const bool overV = !canceled && st->vBar.active() && st->vBar.trackRect.contains(pos);
                    const bool overH = !canceled && !overV && st->hBar.active() && st->hBar.trackRect.contains(pos);
                    st->vBar.setHovered(overV);
                    st->hBar.setHovered(overH);
                    window().setCursor((overV || overH) ? CursorShape::Arrow
                                                        : (!canceled && st->lastBodyRect.contains(pos) ? CursorShape::IBeam
                                                                                                       : CursorShape::Arrow));
                    requestRedraw();
                }
                if (st->selecting) {
                    st->selecting = false;
                    if (st->selAnchorRow == st->selHeadRow && st->selAnchorWide == st->selHeadWide) {
                        st->hasSelection = false;
                        requestRedraw();
                    }
                }
                return false;
            }
            case EventType::PointerLeave:
                if (st->hoverRow != -1 || st->hoverHeaderBtn != 0 ||
                    st->vBar.setHovered(false) || st->hBar.setHovered(false)) {
                    st->hoverRow = -1;
                    st->hoverHeaderBtn = 0;
                    requestRedraw();
                }
                window().setCursor(CursorShape::Arrow);
                return false;
            case EventType::KeyDown: {
                if (e.ctrl && e.vk == Key::kC && st->hasSelection) {
                    const std::wstring copied = extractDiffSelectedText(*st);
                    if (!copied.empty()) {
                        platform().setClipboardText(copied);
                    }
                    e.stop();
                    return true;
                }
                if (e.ctrl && e.vk == Key::kA && !st->displayRows.empty()) {
                    st->hasSelection = true;
                    st->selAnchorRow = 0;
                    st->selAnchorWide = 0;
                    st->selHeadRow = st->displayRows.size() - 1;
                    st->selHeadWide = 100000;
                    requestRedraw();
                    e.stop();
                    return true;
                }
                if (e.vk == Key::kF7 || (e.alt && (e.vk == Key::kDown || e.vk == Key::kUp))) {
                    const int dir = (e.vk == Key::kUp || e.shift) ? -1 : 1;
                    jumpToDiffHunk(*st, dir);
                    e.stop();
                    return true;
                }
                return false;
            }
            default:
                return false;
        }
    };

    Emit(spec, m);
}

}  // namespace el::ui
