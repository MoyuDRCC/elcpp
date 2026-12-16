// CodeEditor 主题色板、可视行本地排版缓存、水平窗口坐标映射、Tab 半宽命中测试与视口滚动辅助。
#include "code_editor_internal.h"

#include "el/core/input.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "utf.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

namespace el::ui {

const CodeEditorTheme& defaultCodeEditorTheme(bool dark) {
    static const CodeEditorTheme kDark{
        .background = Color(0xFF161920u),
        .gutterBg = Color(0xFF13161Cu),
        .gutterBorder = Color(0xFF252A35u),
        .lineNumber = Color(0xFF566074u),
        .activeLineNumber = Color(0xFFD7DCE6u),
        .activeLineBg = Color(0xFF1E232Eu),
        .selectionBg = Color(0x663B82F6u),
        .inactiveSelectionBg = Color(0x386B7280u),
        .searchMatchBg = Color(0x55E5A030u),
        .activeSearchMatchBg = Color(0x99F59E0Bu),
        .selectionMatchBg = Color(0x3D60A5FAu),
        .bracketMatchBg = Color(0x3360A5FAu),
        .bracketMatchBorder = Color(0x9993C5FDu),
        .indentGuide = Color(0x24A0AEC0u),
        .foldPillBg = Color(0xFF2B3242u),
        .foldPillText = Color(0xFF9FB0CEu),
        .caret = Color(0xFF60A5FAu),
        .whitespace = Color(0x3894A3B8u),
        .plain = Color(0xFFDCE2ECu),
        .keyword = Color(0xFF79B8FFu),
        .controlKeyword = Color(0xFFC792EAu),
        .type = Color(0xFF56D4C0u),
        .function = Color(0xFF82AAFFu),
        .property = Color(0xFF9CDCFEu),
        .variable = Color(0xFFF0C674u),
        .constant = Color(0xFFF78C6Cu),
        .string = Color(0xFFA5D684u),
        .comment = Color(0xFF6A778Cu),
        .number = Color(0xFFF78C6Cu),
        .op = Color(0xFF89DDFFu),
        .punct = Color(0xFF9AA5B8u),
        .preproc = Color(0xFFC792EAu),
        .macro = Color(0xFFE5C07Bu),
        .tag = Color(0xFFF07178u),
        .attribute = Color(0xFFFFCB6Bu),
        .heading = Color(0xFF79B8FFu),
        .link = Color(0xFF56D4C0u),
        .builtin = Color(0xFFDCDCAAu),
        .diagError = Color(0xFFF87171u),
        .diagWarning = Color(0xFFFBBF24u),
        .diagInfo = Color(0xFF60A5FAu),
        .diagHint = Color(0xFF94A3B8u),
    };
    static const CodeEditorTheme kLight{
        .background = Color(0xFFFFFFFFu),
        .gutterBg = Color(0xFFF7F9FCu),
        .gutterBorder = Color(0xFFE5E9F0u),
        .lineNumber = Color(0xFF8C959Fu),
        .activeLineNumber = Color(0xFF1F2328u),
        .activeLineBg = Color(0xFFF3F6FBu),
        .selectionBg = Color(0x4D3B82F6u),
        .inactiveSelectionBg = Color(0x3094A3B8u),
        .searchMatchBg = Color(0x55FDE047u),
        .activeSearchMatchBg = Color(0x99F59E0Bu),
        .selectionMatchBg = Color(0x333B82F6u),
        .bracketMatchBg = Color(0x2E3B82F6u),
        .bracketMatchBorder = Color(0x882563EBu),
        .indentGuide = Color(0x2464748Bu),
        .foldPillBg = Color(0xFFE8EEF7u),
        .foldPillText = Color(0xFF475569u),
        .caret = Color(0xFF2563EBu),
        .whitespace = Color(0x4464748Bu),
        .plain = Color(0xFF1F2328u),
        .keyword = Color(0xFF0550AEu),
        .controlKeyword = Color(0xFFAF00DBu),
        .type = Color(0xFF0A7B73u),
        .function = Color(0xFF6639BAu),
        .property = Color(0xFF005CC5u),
        .variable = Color(0xFF953800u),
        .constant = Color(0xFF0550AEu),
        .string = Color(0xFF116329u),
        .comment = Color(0xFF6E7781u),
        .number = Color(0xFF0550AEu),
        .op = Color(0xFFCF222Eu),
        .punct = Color(0xFF57606Au),
        .preproc = Color(0xFFAF00DBu),
        .macro = Color(0xFF953800u),
        .tag = Color(0xFF116329u),
        .attribute = Color(0xFF0550AEu),
        .heading = Color(0xFF0550AEu),
        .link = Color(0xFF0969DAu),
        .builtin = Color(0xFF795E26u),
        .diagError = Color(0xFFDC2626u),
        .diagWarning = Color(0xFFD97706u),
        .diagInfo = Color(0xFF2563EBu),
        .diagHint = Color(0xFF64748Bu),
    };
    return dark ? kDark : kLight;
}

namespace detail {

namespace {

constexpr size_t kMaxLineCacheEntries = 256;
constexpr size_t kLongLineWindowThreshold = 2048;

uint64_t hashCombine(uint64_t a, uint64_t b) {
    a ^= b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2);
    return a;
}

uint64_t hashStr(std::string_view s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

// 结合 Tab 展开区间执行 50% 像素中点吸附，避免点击在 4 空格制表符后半段时被钳回 Tab 起点
size_t snapHitWideIndexToByte(const CachedVisualLine& cached, float localX) {
    if (!cached.baseLayout || cached.expandedWide.empty() || cached.wideToByte.empty()) return 0;
    int wideIdx = std::clamp(shaper().hitTest(*cached.baseLayout, Point{ localX, 4.f }),
                             0, static_cast<int>(cached.wideToByte.size()) - 1);
    if (!cached.tabWideSpans.empty()) {
        auto it = std::upper_bound(cached.tabWideSpans.begin(), cached.tabWideSpans.end(), wideIdx,
                                   [](int idx, const std::pair<int, int>& sp) { return idx < sp.first; });
        if (it != cached.tabWideSpans.begin()) {
            --it;
            if (wideIdx >= it->first && wideIdx < it->second) {
                const float x0 = shaper().caretRect(*cached.baseLayout, it->first).x;
                const float x1 = shaper().caretRect(*cached.baseLayout, it->second).x;
                wideIdx = (localX >= (x0 + x1) * 0.5f)
                              ? std::min(it->second, static_cast<int>(cached.wideToByte.size()) - 1)
                              : it->first;
            }
        }
    }
    return cached.wideToByte[static_cast<size_t>(wideIdx)];
}

}  // namespace

double editorMonotonicMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

FontSpec makeEditorMonoFont(const wchar_t* family, float size, int weight, bool italic) {
    FontSpec f;
    f.family = family ? family : L"Consolas";
    f.size = size;
    f.weight = weight;
    f.italic = italic;
    return f;
}

void ensureEditorMonoMetrics(CodeEditorViewState& st, std::wstring_view requestedFamily, float fontSize,
                             float dpiScale) {
    if (st.resolvedFont != nullptr && st.requestedFamily == requestedFamily &&
        std::abs(st.fontSize - fontSize) < 0.05f && std::abs(st.dpiScale - dpiScale) < 0.01f) {
        return;
    }
    st.requestedFamily.assign(requestedFamily);
    const wchar_t* reqInterned =
        st.requestedFamily.empty() ? nullptr : Theme::current().internFamily(st.requestedFamily);
    const wchar_t* candidates[] = { reqInterned, L"Cascadia Mono", L"Consolas", L"DejaVu Sans Mono", L"Courier New" };
    const wchar_t* chosen = L"Consolas";
    float cellW = fontSize * 0.6f;
    for (const wchar_t* fam : candidates) {
        if (!fam || !*fam) continue;
        const FontSpec fs = makeEditorMonoFont(fam, fontSize);
        const TextMetrics mi = shaper().measure(L"i", fs, kInfinity, false);
        const TextMetrics mW = shaper().measure(L"W", fs, kInfinity, false);
        if (mW.width > 1.f && std::abs(mi.width - mW.width) <= 0.6f) {
            chosen = fam;
            cellW = mW.width;
            break;
        }
    }
    st.resolvedFont = Theme::current().internFamily(std::wstring(chosen));
    st.cellW = std::max(4.f, std::round(cellW * dpiScale) / dpiScale);
    st.fontSize = fontSize;
    st.dpiScale = dpiScale;
    ++st.fontEpoch;
    st.lineCache.clear();
}

const CachedVisualLine& getOrBuildEditorVisualLine(CodeEditorViewState& st, const editor::VisualLineRef& vref,
                                                   const editor::LineInfo& li, float viewW, bool isSticky) {
    const size_t subRelStart = vref.byteFrom - li.from;
    size_t subRelEnd = vref.byteTo - li.from;
    if (vref.hasFoldPlaceholder && vref.foldFromByte >= vref.byteFrom && vref.foldFromByte <= vref.byteTo) {
        subRelEnd = vref.foldFromByte - li.from;
    }
    subRelEnd = std::min(subRelEnd, li.text.size());

    int subStartCol = 0;
    if (subRelStart > 0) {
        subStartCol = advanceVisualColsInUtf8(std::string_view(li.text.data(), subRelStart), 0, st.tabSize);
    }

    size_t winStart = subRelStart;
    size_t winEnd = subRelEnd;
    int winStartCol = subStartCol;
    float winOriginX = 0.f;
    if (!st.wordWrap && !isSticky && (subRelEnd - subRelStart) > kLongLineWindowThreshold) {
        const std::string_view fullSub(li.text.data() + subRelStart, subRelEnd - subRelStart);
        const int targetStartCol =
            std::max(0, static_cast<int>(std::floor(st.scrollX / std::max(1.f, st.cellW))) - 128);
        const int windowCols =
            static_cast<int>(std::ceil(viewW / std::max(1.f, st.cellW))) + 384;
        int relCol = 0;
        const size_t relOff = byteOffsetForVisualCol(fullSub, targetStartCol, st.tabSize, &relCol);
        winStart = subRelStart + relOff;
        winStartCol = subStartCol + relCol;
        const std::string_view remSub(li.text.data() + winStart, subRelEnd - winStart);
        winEnd = winStart + byteOffsetForVisualCol(remSub, windowCols, st.tabSize, nullptr);
        winOriginX = static_cast<float>(relCol) * st.cellW;
    }

    const std::string_view slice(li.text.data() + winStart, winEnd - winStart);
    uint64_t key = hashCombine(vref.logicalLine, vref.subLine);
    key = hashCombine(key, isSticky ? 0x571C4Eull : 0ull);
    key = hashCombine(key, hashStr(slice));
    key = hashCombine(key, winStart);
    key = hashCombine(key, static_cast<uint64_t>(winStartCol));
    key = hashCombine(key, st.fontEpoch);
    key = hashCombine(key, static_cast<uint64_t>(st.tabSize));
    const uint64_t bracketStateKey =
        st.bracketPairColorization
            ? st.model->highlighter().bracketStateHashBeforeLine(st.model->doc(), vref.logicalLine)
            : 0ull;
    key = hashCombine(key, bracketStateKey);
    const uint64_t tokHash = st.model->highlighter().tokenSummaryHashForLine(st.model->doc(), vref.logicalLine);
    key = hashCombine(key, tokHash);
    key = hashCombine(key, st.model->semanticVersion());
    key = hashCombine(key, st.model->customDecoVersion());

    const uint64_t slotId = hashCombine(vref.logicalLine,
                                        (static_cast<uint64_t>(vref.subLine) << 2) | (isSticky ? 1ull : 0ull));
    auto it = st.lineCache.find(slotId);
    if (it != st.lineCache.end() && it->second.keyHash == key) {
        it->second.lastUsedTick = ++st.cacheTick;
        return it->second;
    }

    if (st.lineCache.size() >= kMaxLineCacheEntries) {
        std::vector<std::pair<uint64_t, uint64_t>> ages;
        ages.reserve(st.lineCache.size());
        for (const auto& kv : st.lineCache) ages.emplace_back(kv.second.lastUsedTick, kv.first);
        std::nth_element(ages.begin(), ages.begin() + static_cast<ptrdiff_t>(ages.size() / 2), ages.end());
        for (size_t k = 0; k < ages.size() / 2; ++k) st.lineCache.erase(ages[k].second);
    }

    CachedVisualLine entry;
    entry.keyHash = key;
    entry.subRelStartByte = subRelStart;
    entry.subStartCol = subStartCol;
    entry.windowStartByte = winStart;
    entry.windowEndByte = winEnd;
    entry.windowOriginX = winOriginX;
    entry.lastUsedTick = ++st.cacheTick;

    expandUtf8ToWideWithMap(slice, winStartCol, st.tabSize, entry.expandedWide, entry.byteToWide, entry.wideToByte,
                            &entry.tabWideSpans, &entry.windowEndCol);

    const FontSpec baseFont = makeEditorMonoFont(st.resolvedFont, st.fontSize, 400, false);
    entry.baseLayout = shaper().createLayout(entry.expandedWide, baseFont, kInfinity, false, false);

    // 采集本行可见窗口内的行内流式 Inlay 挂件（按字节偏移与 startSide 排序并计算累计推挤量）
    if (!isSticky && !st.model->state().customDecorations.isEmpty()) {
        const FontSpec pillFont = makeEditorMonoFont(st.resolvedFont, std::max(10.f, st.fontSize - 1.5f), 500, false);
        const size_t absWinStart = li.from + winStart;
        const size_t absWinEnd = li.from + winEnd;
        st.model->state().customDecorations.between(
            absWinStart, absWinEnd, [&](size_t df, size_t, const editor::Decoration& dec) {
                if (dec.kind == editor::DecorationKind::Widget && (dec.styleFlags & editor::kStyleInlineFlow) &&
                    !dec.widgetText.empty() && df >= absWinStart && df <= absWinEnd) {
                    const size_t relByte = df - li.from;
                    // 软换行非末子行时，落在子行右边界的挂件归属下一子行首，避免跨子行重复绘制
                    if (relByte == winEnd && winEnd < li.text.size() && subRelEnd < li.text.size()) return true;
                    CachedInlineWidget iw;
                    iw.relByte = relByte;
                    iw.startSide = dec.startSide;
                    iw.text = el::detail::utf8ToWide(dec.widgetText);
                    const TextMetrics wm = shaper().measure(iw.text, pillFont, kInfinity, false);
                    iw.pillW = wm.width + 10.f;
                    iw.advance = iw.pillW + 6.f;  // 左右各 3px 呼吸间距
                    iw.deco = dec;
                    entry.inlineWidgets.push_back(std::move(iw));
                }
                return true;
            });
        if (entry.inlineWidgets.size() > 1) {
            std::stable_sort(entry.inlineWidgets.begin(), entry.inlineWidgets.end(),
                             [](const CachedInlineWidget& a, const CachedInlineWidget& b) {
                                 if (a.relByte != b.relByte) return a.relByte < b.relByte;
                                 return a.startSide < b.startSide;
                             });
        }
        float cumAdv = 0.f;
        for (auto& iw : entry.inlineWidgets) {
            const size_t relWin = std::min(iw.relByte - winStart, entry.byteToWide.size() - 1);
            iw.baseX = entry.baseLayout ? (winOriginX + shaper().caretRect(*entry.baseLayout, entry.byteToWide[relWin]).x)
                                        : winOriginX;
            iw.x = iw.baseX + cumAdv + 3.f;
            cumAdv += iw.advance;
        }
        entry.totalInlineAdvance = cumAdv;
    }

    auto inlineShiftAt = [&](size_t relByte) -> float {
        float adv = 0.f;
        for (const auto& iw : entry.inlineWidgets) {
            if (iw.relByte <= relByte) adv += iw.advance;
            else break;
        }
        return adv;
    };

    float totalW = entry.baseLayout ? (winOriginX + entry.baseLayout->width() + entry.totalInlineAdvance)
                                    : (winOriginX + entry.totalInlineAdvance);
    if (winEnd < subRelEnd) {
        const std::string_view tail(li.text.data() + winEnd, subRelEnd - winEnd);
        const int endCol = advanceVisualColsInUtf8(tail, entry.windowEndCol, st.tabSize);
        totalW += static_cast<float>(endCol - entry.windowEndCol) * st.cellW;
    }
    entry.lineWidth = totalW;

    if (!slice.empty() && entry.baseLayout) {
        st.model->highlighter().tokensForLine(st.model->doc(), vref.logicalLine, st.scratchTokens);
        std::vector<editor::BracketColorSpan> bracketSpans;
        if (st.bracketPairColorization) {
            bracketSpans = editor::computeLineBracketDepths(st.model->doc(), st.model->highlighter(), vref.logicalLine);
        }

        std::vector<std::pair<size_t, size_t>> dimSpans;
        if (!st.model->state().customDecorations.isEmpty()) {
            st.model->state().customDecorations.between(
                li.from + winStart, li.from + winEnd,
                [&](size_t df, size_t dt, const editor::Decoration& dec) {
                    if (dec.kind == editor::DecorationKind::Mark && (dec.styleFlags & editor::kStyleDimmed)) {
                        const size_t sf = std::max(df, li.from + winStart) - li.from;
                        const size_t stEnd = std::min(dt, li.from + winEnd) - li.from;
                        if (stEnd > sf) dimSpans.emplace_back(sf, stEnd);
                    }
                    return true;
                });
        }
        auto isDimmedSpan = [&](size_t sFrom, size_t sTo) {
            for (const auto& ds : dimSpans) {
                if (sTo > ds.first && sFrom < ds.second) return true;
            }
            return false;
        };

        auto emitSubPiece = [&](size_t bFrom, size_t bTo, editor::TokenKind kind, uint8_t style, int8_t bDepth,
                                uint32_t semanticFg) {
            if (bFrom >= bTo) return;
            if (!dimSpans.empty() && isDimmedSpan(bFrom, bTo)) style |= editor::kStyleDimmed;
            const int wFrom = entry.byteToWide[bFrom - winStart];
            const int wTo = entry.byteToWide[bTo - winStart];
            if (wFrom >= wTo) return;
            const std::wstring runText = entry.expandedWide.substr(static_cast<size_t>(wFrom),
                                                                   static_cast<size_t>(wTo - wFrom));
            const float x = winOriginX + shaper().caretRect(*entry.baseLayout, wFrom).x + inlineShiftAt(bFrom);
            const int weight = (style & editor::kStyleBold) ? 700 : 400;
            const bool italic = (style & editor::kStyleItalic) != 0;
            const FontSpec runFont = makeEditorMonoFont(st.resolvedFont, st.fontSize, weight, italic);
            auto lay = shaper().createLayout(runText, runFont, kInfinity, false, false);
            if (lay) {
                entry.runs.push_back(CachedTokenRun{ x, kind, style, bDepth, semanticFg, std::move(lay) });
            }
        };

        auto emitPiece = [&](size_t bFrom, size_t bTo, editor::TokenKind kind, uint8_t style, int8_t bDepth,
                             uint32_t semanticFg) {
            if (bFrom >= bTo) return;
            if (entry.inlineWidgets.empty()) {
                emitSubPiece(bFrom, bTo, kind, style, bDepth, semanticFg);
                return;
            }
            // 按行内挂件插入点拆分 Token Run，使挂件右侧字符精确顺移
            size_t cur = bFrom;
            for (const auto& iw : entry.inlineWidgets) {
                if (iw.relByte <= cur) continue;
                if (iw.relByte >= bTo) break;
                emitSubPiece(cur, iw.relByte, kind, style, bDepth, semanticFg);
                cur = iw.relByte;
            }
            if (cur < bTo) emitSubPiece(cur, bTo, kind, style, bDepth, semanticFg);
        };

        // 采集本行可见窗口内的外部语义高亮覆盖（LSP 语义着色优先于词法着色）
        struct SemSpan {
            size_t from;
            size_t to;
            editor::TokenKind kind;
            uint8_t style;
            uint32_t fg;
        };
        std::vector<SemSpan> semSpans;
        if (!st.model->semanticTokens().isEmpty()) {
            st.model->semanticTokens().between(
                li.from + winStart, li.from + winEnd,
                [&](size_t df, size_t dt, const editor::Decoration& dec) {
                    const size_t sf = std::max(df, li.from + winStart) - li.from;
                    const size_t stEnd = std::min(dt, li.from + winEnd) - li.from;
                    if (stEnd > sf) {
                        semSpans.push_back(SemSpan{ sf, stEnd, static_cast<editor::TokenKind>(dec.tag),
                                                    dec.styleFlags, dec.fgColor });
                    }
                    return true;
                });
        }

        auto emitBracketsAndPiece = [&](size_t bFrom, size_t bTo, editor::TokenKind kind, uint8_t style, uint32_t semFg) {
            if (bFrom >= bTo) return;
            if (bracketSpans.empty() || kind == editor::TokenKind::Comment || kind == editor::TokenKind::String) {
                emitPiece(bFrom, bTo, kind, style, -1, semFg);
                return;
            }
            size_t cur = bFrom;
            for (const auto& bs : bracketSpans) {
                if (bs.offset < cur) continue;
                if (bs.offset >= bTo) break;
                if (bs.offset > cur) emitPiece(cur, bs.offset, kind, style, -1, semFg);
                const int8_t depthTag = bs.unmatched ? static_cast<int8_t>(6) : static_cast<int8_t>(bs.depth);
                emitPiece(bs.offset, bs.offset + 1, kind, style, depthTag, semFg);
                cur = bs.offset + 1;
            }
            if (cur < bTo) emitPiece(cur, bTo, kind, style, -1, semFg);
        };

        auto emitRun = [&](size_t bFrom, size_t bTo, editor::TokenKind kind, uint8_t style) {
            if (bFrom >= bTo) return;
            if (semSpans.empty()) {
                emitBracketsAndPiece(bFrom, bTo, kind, style, 0);
                return;
            }
            size_t cur = bFrom;
            for (const auto& sem : semSpans) {
                if (sem.to <= cur) continue;
                if (sem.from >= bTo) break;
                if (sem.from > cur) emitBracketsAndPiece(cur, sem.from, kind, style, 0);
                const size_t ovEnd = std::min(sem.to, bTo);
                emitBracketsAndPiece(std::max(cur, sem.from), ovEnd, sem.kind, sem.style, sem.fg);
                cur = ovEnd;
            }
            if (cur < bTo) emitBracketsAndPiece(cur, bTo, kind, style, 0);
        };

        size_t cursor = winStart;
        for (const auto& sp : st.scratchTokens) {
            if (sp.to <= winStart) continue;
            if (sp.from >= winEnd) break;
            const size_t sFrom = std::max<size_t>(sp.from, winStart);
            const size_t sTo = std::min<size_t>(sp.to, winEnd);
            if (sFrom > cursor) emitRun(cursor, sFrom, editor::TokenKind::Plain, 0);
            emitRun(sFrom, sTo, sp.kind, sp.style);
            cursor = sTo;
        }
        if (cursor < winEnd) emitRun(cursor, winEnd, editor::TokenKind::Plain, 0);
    }

    auto [inserted, _] = st.lineCache.insert_or_assign(slotId, std::move(entry));
    return inserted->second;
}

float xForByteInVisualLine(const CachedVisualLine& cached, const editor::LineInfo& li, size_t bytePos,
                           int tabSize, float cellW) {
    const size_t relInLine = (bytePos > li.from) ? std::min(bytePos - li.from, li.text.size()) : 0;
    // 光标/选区边界按 startSide 亲和：side < 0（如参数提示 base:）落在挂件之后；side >= 0（如类型提示 : int）落在挂件之前
    auto inlineShift = [&](size_t relByte) -> float {
        float adv = 0.f;
        for (const auto& iw : cached.inlineWidgets) {
            if (iw.relByte < relByte || (iw.relByte == relByte && iw.startSide < 0)) {
                adv += iw.advance;
            } else {
                break;
            }
        }
        return adv;
    };
    if (relInLine <= cached.subRelStartByte) return inlineShift(cached.subRelStartByte);
    if (relInLine < cached.windowStartByte) {
        const std::string_view pre(li.text.data() + cached.subRelStartByte, relInLine - cached.subRelStartByte);
        const int col = advanceVisualColsInUtf8(pre, cached.subStartCol, tabSize);
        return static_cast<float>(col - cached.subStartCol) * cellW;
    }
    if (relInLine <= cached.windowEndByte && cached.baseLayout) {
        const size_t relWin = std::min(relInLine - cached.windowStartByte, cached.byteToWide.size() - 1);
        return cached.windowOriginX + shaper().caretRect(*cached.baseLayout, cached.byteToWide[relWin]).x +
               inlineShift(relInLine);
    }
    const float winRightX =
        cached.windowOriginX + (cached.baseLayout ? cached.baseLayout->width() : 0.f) + cached.totalInlineAdvance;
    if (relInLine > cached.windowEndByte && cached.windowEndByte < li.text.size()) {
        const std::string_view post(li.text.data() + cached.windowEndByte, relInLine - cached.windowEndByte);
        const int endCol = advanceVisualColsInUtf8(post, cached.windowEndCol, tabSize);
        return winRightX + static_cast<float>(endCol - cached.windowEndCol) * cellW;
    }
    return winRightX;
}

void ensureEditorHeightMap(CodeEditorViewState& st, float codeAreaW) {
    if (!st.model) return;
    const int wrapCols = std::max(12, static_cast<int>(std::floor((codeAreaW - kEditorCodePadLeft - 12.f) /
                                                                  std::max(4.f, st.cellW))));
    uint64_t targetLayoutRev = hashCombine(st.model->docVersion(), st.model->foldVersion());
    if (st.wordWrap) targetLayoutRev = hashCombine(targetLayoutRev, st.model->customDecoVersion());
    const bool dirty = (st.heightMapRev != targetLayoutRev) || (st.heightMapWrap != st.wordWrap) ||
                       (st.wordWrap && st.heightMapWrapCols != wrapCols) ||
                       (st.heightMapTabSize != st.tabSize) ||
                       (std::abs(st.heightMapLineHeight - st.lineHeight) > 0.1f);
    if (dirty) {
        st.heightMap.setLineHeight(st.lineHeight);
        st.heightMap.rebuild(st.model->doc(), st.model->state().foldedRanges, st.wordWrap, wrapCols, st.tabSize,
                             st.wordWrap ? &st.model->state().customDecorations : nullptr);
        st.heightMapRev = targetLayoutRev;
        st.heightMapWrap = st.wordWrap;
        st.heightMapWrapCols = wrapCols;
        st.heightMapTabSize = st.tabSize;
        st.heightMapLineHeight = st.lineHeight;
    }
    if (st.peekLine > 0 && st.peekHeight > 0.f) {
        st.heightMap.setGap(1, st.peekLine, st.peekHeight);
    } else if (!st.heightMap.gaps().empty()) {
        st.heightMap.removeGap(1);
    }
}

float computeEditorGutterWidth(const CodeEditorViewState& st, bool showLineNumbers, bool showFoldGutter,
                               bool hasMarkers, bool hasDiffBar, float annotationW, bool reserveBulbSlot) {
    const float annotPad = (annotationW > 0.f) ? (annotationW + 1.f) : 0.f;
    if (annotPad <= 0.f && !showLineNumbers && !showFoldGutter && !hasMarkers && !hasDiffBar && !reserveBulbSlot) {
        return 0.f;
    }
    float w = annotPad + 8.f;
    if (hasMarkers) w += hasDualGutterMarkers(st.gutterMarkers) ? 26.f : 14.f;
    if (reserveBulbSlot) w += 18.f;
    if (showLineNumbers && st.model) {
        size_t lines = std::max<size_t>(1, st.model->lineCount()) +
                       (st.lineNumberStart > 1 ? st.lineNumberStart - 1 : 0);
        int digits = 1;
        while (lines >= 10) {
            lines /= 10;
            ++digits;
        }
        digits = std::max(digits, 3);
        w += static_cast<float>(digits) * st.cellW + 12.f;
    }
    if (showFoldGutter) w += 16.f;
    if (hasDiffBar) w += 5.f;
    return std::round(w);
}

bool dispatchGutterMarkerClick(const CodeEditorViewState& st, size_t oneBasedLine, float winX, float rowY) {
    if (!st.onGutterMarkerClick || st.gutterMarkers.empty()) return false;
    const float annotW = (st.annotationGutterWidth > 0.f && st.annotationProvider) ? st.annotationGutterWidth : 0.f;
    const float markerLeft = (st.lastCodeArea.x - st.lastGutterW) + ((annotW > 0.f) ? (annotW + 1.f) : 0.f);
    const float actionLeft = markerLeft + (hasDualGutterMarkers(st.gutterMarkers) ? 14.f : 0.f);
    if (winX < actionLeft || winX > actionLeft + 16.f) return false;
    for (const auto& mk : st.gutterMarkers) {
        if (mk.line != oneBasedLine || mk.tag < kActionGutterMarkerTagMin) continue;
        const Rect anchor{ actionLeft, rowY, 16.f, st.lineHeight };
        if (st.onGutterMarkerClick(oneBasedLine, mk, anchor)) return true;
    }
    return false;
}

bool dispatchGutterContextMenu(CodeEditorViewState& st, bool showFoldGutter, Point winPos) {
    if (!st.model || st.lastGutterW <= 0.f) return false;
    const float annotW = st.annotationProvider ? st.annotationGutterWidth : 0.f;
    const float gutterLeft = st.lastCodeArea.x - st.lastGutterW;
    if (winPos.x < gutterLeft || winPos.x >= st.lastCodeArea.x) return false;
    const float docY = std::max(0.f, (winPos.y - st.lastCodeArea.y - kEditorPadY) + st.scrollY);
    const size_t visIdx = st.heightMap.visualLineAtY(docY);
    const auto vref = st.heightMap.visualLineInfo(st.model->doc(), visIdx);
    const float rowY = st.lastCodeArea.y + kEditorPadY - st.scrollY + st.heightMap.yForVisualLine(visIdx);
    if (st.onAnnotationContextMenu && annotW > 0.f && winPos.x < gutterLeft + annotW) {
        uint64_t tag = 0;
        if (const auto ann = st.annotationProvider(vref.logicalLine); ann.has_value()) tag = ann->tag;
        if (st.onAnnotationContextMenu(vref.logicalLine, tag, Rect{ gutterLeft, rowY, annotW, st.lineHeight })) {
            st.ctxMenuOpen = false;
            return true;
        }
        return false;
    }
    if (!st.onGutterContextMenu || winPos.x < gutterLeft + annotW) return false;
    const bool hasDiffBar = static_cast<bool>(st.lineDiffProvider);
    const float diffZoneW = hasDiffBar ? 5.f : 0.f;
    const float foldRight = st.lastCodeArea.x - diffZoneW;
    const float foldLeft = foldRight - (showFoldGutter ? 16.f : 0.f);
    int colKind = 0;
    if (hasDiffBar && winPos.x >= foldRight) colKind = 1;
    else if (showFoldGutter && winPos.x >= foldLeft) colKind = 2;
    const Rect anchorRect{ gutterLeft, rowY, st.lastGutterW, st.lineHeight };
    if (!st.onGutterContextMenu(vref.logicalLine, colKind, anchorRect)) return false;
    st.ctxMenuOpen = false;
    st.acOpen = false;
    st.diagTipOpen = false;
    return true;
}

size_t hitTestEditorDocPos(CodeEditorViewState& st, Point localPos, size_t* outLogicalLine, int* outVisualCol) {
    if (!st.model) return 0;
    const Rect area = st.lastCodeArea;
    ensureEditorHeightMap(st, area.w);

    const float docY = std::max(0.f, (localPos.y - (area.y - st.lastBounds.y) - kEditorPadY) + st.scrollY);
    const size_t visIdx = st.heightMap.visualLineAtY(docY);
    const editor::VisualLineRef vref = st.heightMap.visualLineInfo(st.model->doc(), visIdx);
    const editor::LineInfo li = st.model->line(vref.logicalLine);
    if (outLogicalLine) *outLogicalLine = vref.logicalLine;

    const auto& cached = getOrBuildEditorVisualLine(st, vref, li, area.w);
    const float relX = (localPos.x - (area.x - st.lastBounds.x) - kEditorCodePadLeft) + st.scrollX;
    if (outVisualCol) {
        *outVisualCol = cached.subStartCol + std::max(0, static_cast<int>(std::round(relX / std::max(1.f, st.cellW))));
    }
    if (vref.hasFoldPlaceholder && vref.foldEndLogicalLine > vref.logicalLine &&
        vref.foldToByte < vref.foldEndLineToByte && relX > cached.lineWidth + 30.f) {
        const editor::LineInfo endLi = st.model->line(vref.foldEndLogicalLine);
        editor::VisualLineRef tailRef{};
        tailRef.logicalLine = vref.foldEndLogicalLine;
        tailRef.subLine = 0xFFFEu;
        tailRef.byteFrom = std::clamp(vref.foldToByte, endLi.from, endLi.to);
        tailRef.byteTo = endLi.to;
        const auto& tailCached = getOrBuildEditorVisualLine(st, tailRef, endLi, area.w);
        if (tailCached.baseLayout && !tailCached.expandedWide.empty()) {
            const float tailRelX = std::max(0.f, relX - (cached.lineWidth + 30.f) - tailCached.windowOriginX);
            if (outLogicalLine) *outLogicalLine = vref.foldEndLogicalLine;
            return st.model->doc().clampBoundary(endLi.from + tailCached.windowStartByte +
                                                 snapHitWideIndexToByte(tailCached, tailRelX));
        }
    }
    if (relX < cached.windowOriginX) {
        const int targetCol = cached.subStartCol + std::max(0, static_cast<int>(std::round(relX / std::max(1.f, st.cellW))));
        const std::string_view pre(li.text.data() + cached.subRelStartByte, cached.windowStartByte - cached.subRelStartByte);
        return st.model->doc().clampBoundary(li.from + cached.subRelStartByte +
                                             byteOffsetForVisualCol(pre, targetCol - cached.subStartCol, st.tabSize));
    }
    const float winRightX =
        cached.windowOriginX + (cached.baseLayout ? cached.baseLayout->width() : 0.f) + cached.totalInlineAdvance;
    if (relX > winRightX && cached.windowEndByte < (vref.byteTo - li.from)) {
        const size_t subRelEnd = std::min(vref.byteTo - li.from, li.text.size());
        const int extraCols = std::max(0, static_cast<int>(std::round((relX - winRightX) / std::max(1.f, st.cellW))));
        const std::string_view post(li.text.data() + cached.windowEndByte, subRelEnd - cached.windowEndByte);
        size_t i = 0;
        int col = cached.windowEndCol;
        const int goalCol = cached.windowEndCol + extraCols;
        while (i < post.size() && col < goalCol) {
            if (post[i] == '\t') {
                const int step = st.tabSize - (col % st.tabSize);
                if (col + step > goalCol) {
                    if (goalCol - col >= (step + 1) / 2) ++i;
                    break;
                }
                col += step;
                ++i;
            } else {
                size_t len = 1;
                const uint32_t cp = decodeUtf8Editor(post, i, &len);
                const int w = codepointColsInEditor(cp);
                if (col + w > goalCol) break;
                col += w;
                i += len;
            }
        }
        return st.model->doc().clampBoundary(li.from + cached.windowEndByte + i);
    }
    if (!cached.baseLayout || cached.expandedWide.empty()) {
        return vref.byteFrom;
    }
    // 反向扣除行内流式 Inlay 挂件占位宽度；若直接点击药丸内部，吸附到该挂件绑定的字节偏移
    float adjustedX = relX;
    for (const auto& iw : cached.inlineWidgets) {
        const float slotStart = iw.x - 3.f;
        const float slotEnd = slotStart + iw.advance;
        if (relX >= slotStart && relX <= slotEnd) {
            return st.model->doc().clampBoundary(li.from + iw.relByte);
        }
        if (relX > slotEnd) adjustedX -= iw.advance;
        else break;
    }
    const size_t relByte = snapHitWideIndexToByte(cached, std::max(0.f, adjustedX - cached.windowOriginX));
    return st.model->doc().clampBoundary(li.from + cached.windowStartByte + relByte);
}

Rect editorCaretLocalRectForPos(CodeEditorViewState& st, size_t bytePos) {
    if (!st.model) return Rect{ 0.f, 0.f, 2.f, st.lineHeight };
    ensureEditorHeightMap(st, st.lastCodeArea.w);
    const size_t visIdx = st.heightMap.visualLineForPos(st.model->doc(), bytePos);
    const editor::VisualLineRef vref = st.heightMap.visualLineInfo(st.model->doc(), visIdx);
    const editor::LineInfo li = st.model->line(vref.logicalLine);
    const auto& cached = getOrBuildEditorVisualLine(st, vref, li, st.lastCodeArea.w);

    float x = 0.f;
    if (vref.hasFoldPlaceholder && bytePos >= vref.foldToByte &&
        vref.foldEndLogicalLine > vref.logicalLine && vref.foldToByte <= vref.foldEndLineToByte) {
        const editor::LineInfo endLi = st.model->line(vref.foldEndLogicalLine);
        editor::VisualLineRef tailRef{};
        tailRef.logicalLine = vref.foldEndLogicalLine;
        tailRef.subLine = 0xFFFEu;
        tailRef.byteFrom = std::clamp(vref.foldToByte, endLi.from, endLi.to);
        tailRef.byteTo = endLi.to;
        const auto& tailCached = getOrBuildEditorVisualLine(st, tailRef, endLi, st.lastCodeArea.w);
        x = cached.lineWidth + 30.f + xForByteInVisualLine(tailCached, endLi, bytePos, st.tabSize, st.cellW);
    } else {
        x = xForByteInVisualLine(cached, li, bytePos, st.tabSize, st.cellW);
    }
    const float y = st.heightMap.yForVisualLine(visIdx);
    return Rect{ x, y, 2.f, st.lineHeight };
}

void syncEditorImePosition(CodeEditorViewState& st) {
    if (!st.focused || !st.model || st.lastCodeArea.w <= 0.f) return;
    const Rect localCaret = editorCaretLocalRectForPos(st, st.model->selection().main().head);
    const Rect winCaret{ st.lastCodeArea.x + kEditorCodePadLeft + localCaret.x - st.scrollX,
                         st.lastCodeArea.y + kEditorPadY + localCaret.y - st.scrollY,
                         2.f, st.lineHeight };
    st.acCaretWindowRect = el::setFocusedImeRect(winCaret);
}

Size measureCodeEditor(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const CodeEditorVisual*>(raw);
    const float w = isFinite(c.maxW) ? c.maxW : 640.f;
    const float h = isFinite(c.maxH) ? c.maxH : std::max(220.f, v.lineHeight * 14.f);
    return Size{ w, h };
}

void ensurePrimaryCaretVisible(CodeEditorViewState& st) {
    if (!st.model || st.lastCodeArea.h <= 4.f) {
        st.pendingScrollToCaret = true;
        return;
    }
    const Rect caret = editorCaretLocalRectForPos(st, st.model->selection().main().head);
    const float viewH = std::max(st.lineHeight, st.lastCodeArea.h - kEditorPadY * 2.f);
    const float viewW = std::max(40.f, st.lastCodeArea.w - kEditorCodePadLeft - 16.f);

    const float prevScrollY = st.scrollY;
    if (caret.y < st.scrollY) {
        st.scrollY = caret.y;
    } else if (caret.y + caret.h > st.scrollY + viewH) {
        st.scrollY = caret.y + caret.h - viewH;
    }
    const float totalH = st.heightMap.totalHeight() + kEditorPadY * 2.f;
    st.scrollY = std::clamp(st.scrollY, 0.f, std::max(0.f, totalH - st.lastCodeArea.h));
    if (std::abs(st.scrollY - prevScrollY) > 0.25f) {
        if (st.onScrollYChangedInternal) st.onScrollYChangedInternal(st.scrollY);
        if (st.peekLine > 0 && st.peekHeight > 0.f) requestCompose();
    }

    if (!st.wordWrap) {
        if (caret.x < st.scrollX) {
            st.scrollX = std::max(0.f, caret.x - 24.f);
        } else if (caret.x + 24.f > st.scrollX + viewW) {
            st.scrollX = caret.x + 24.f - viewW;
        }
    } else {
        st.scrollX = 0.f;
    }
    st.targetScrollY = st.scrollY;
    st.targetScrollX = st.scrollX;
    st.scrollVelY = 0.f;
    st.scrollVelX = 0.f;
    st.hasTargetScrollY = false;
    st.hasTargetScrollX = false;
    st.lastScrollAnimMs = 0.0;
    syncEditorImePosition(st);
}

void scrollEditorToLine(CodeEditorViewState& st, size_t oneBasedLine, bool center) {
    if (!st.model) return;
    const size_t clampedLine = std::clamp<size_t>(oneBasedLine, 1, std::max<size_t>(1, st.model->lineCount()));
    const auto li = st.model->line(clampedLine);
    editor::TransactionSpec tr;
    tr.selection = editor::EditorSelection::cursor(li.from);
    tr.addToHistory = false;
    st.model->dispatch(tr);

    ensureEditorHeightMap(st, std::max(120.f, st.lastCodeArea.w));
    const size_t vis = st.heightMap.visualLineForLogical(clampedLine);
    const float targetY = st.heightMap.yForVisualLine(vis);
    const float totalH = st.heightMap.totalHeight() + kEditorPadY * 2.f;
    const float maxScroll = std::max(0.f, totalH - st.lastCodeArea.h);
    const float destY = (center && st.lastCodeArea.h > st.lineHeight * 2.f)
                            ? std::clamp(targetY - st.lastCodeArea.h * 0.35f, 0.f, maxScroll)
                            : std::clamp(targetY, 0.f, maxScroll);
    const bool wasAnimating = st.hasTargetScrollY || st.hasTargetScrollX;
    if (st.smoothScrolling && !isReducedMotion() && st.lastCodeArea.h > st.lineHeight * 2.f &&
        setSmoothScrollTarget(st.scrollY, destY, maxScroll, st.targetScrollY, st.scrollVelY, st.hasTargetScrollY)) {
        if (!wasAnimating) st.lastScrollAnimMs = 0.0;
        requestPaintFrame();
    } else {
        st.scrollY = destY;
        st.targetScrollY = destY;
        st.scrollVelY = 0.f;
        st.hasTargetScrollY = false;
        if (st.onScrollYChangedInternal) st.onScrollYChangedInternal(st.scrollY);
    }
    syncEditorImePosition(st);
    if (st.peekLine > 0 && st.peekHeight > 0.f) requestCompose();
    requestRedraw();
}

bool applyEditorZoom(CodeEditorViewState& st, float baseFontSize, float stepDelta, bool reset) {
    const float prevZoom = st.zoomDelta;
    if (reset) {
        st.zoomDelta = 0.f;
    } else {
        const float nextFont = std::clamp(baseFontSize + st.zoomDelta + stepDelta, 9.f, 26.f);
        st.zoomDelta = nextFont - baseFontSize;
    }
    if (std::abs(st.zoomDelta - prevZoom) > 0.01f) {
        st.lineCache.clear();
        st.heightMapRev = 0;
        if (st.peekLine > 0 && st.peekHeight > 0.f) requestCompose();
        requestRedraw();
        return true;
    }
    return false;
}

void restartCaretBlink(const std::shared_ptr<CodeEditorViewState>& st) {
    if (!st) return;
    st->caretVisible = true;
    ++st->blinkSeq;
    st->blinkTimerPending = false;
    el::resetCaretBlink();
}

}  // namespace detail
}  // namespace el::ui
