// 视口高度与折叠/软换行视觉行映射树（对标 CodeMirror 6 heightmap.ts）。
#include "el/editor/document.h"
#include "editor_internal.h"

#include <algorithm>
#include <cmath>

namespace el::editor {

namespace {

int codepointVisualWidth(uint32_t cp) {
    // 常见 East Asian Wide / CJK / 全角标点占 2 列
    if ((cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0x2E80u && cp <= 0x303Eu) ||
        (cp >= 0x3040u && cp <= 0xA4CFu) || (cp >= 0xAC00u && cp <= 0xD7A3u) ||
        (cp >= 0xF900u && cp <= 0xFAFFu) || (cp >= 0xFE10u && cp <= 0xFE6Fu) ||
        (cp >= 0xFF00u && cp <= 0xFF60u) || (cp >= 0xFFE0u && cp <= 0xFFE6u) ||
        (cp >= 0x1F300u && cp <= 0x1FAFFu)) {
        return 2;
    }
    return 1;
}

struct InlineFlowCol {
    size_t relByte = 0;
    int cols = 0;
};

std::vector<uint32_t> computeWrapOffsets(std::string_view lineText, int wrapCols, int tabSize,
                                         const std::vector<InlineFlowCol>* inlineCols = nullptr) {
    std::vector<uint32_t> offsets;
    offsets.push_back(0);
    if (lineText.empty() || wrapCols <= 1) {
        offsets.push_back(static_cast<uint32_t>(lineText.size()));
        return offsets;
    }

    int col = 0;
    size_t i = 0;
    size_t wIdx = 0;
    size_t lastBreakByte = 0;
    int colAtLastBreak = 0;
    while (i < lineText.size()) {
        int extraWidgetCols = 0;
        if (inlineCols) {
            while (wIdx < inlineCols->size() && (*inlineCols)[wIdx].relByte < i) ++wIdx;
            size_t probe = wIdx;
            while (probe < inlineCols->size() && (*inlineCols)[probe].relByte == i) {
                extraWidgetCols += (*inlineCols)[probe].cols;
                ++probe;
            }
        }
        size_t len = 0;
        const uint32_t cp = detail::decodeUtf8(lineText, i, &len);
        if (len == 0) len = 1;
        const int w = extraWidgetCols +
                      ((cp == '\t') ? (tabSize - ((col + extraWidgetCols) % tabSize)) : codepointVisualWidth(cp));
        if (col + w > wrapCols && i > offsets.back()) {
            // 优先在词边界（空白或标点后）软折行，按真实视觉列宽而非 UTF-8 字节数衡量回退距离
            size_t split = i;
            if (lastBreakByte > offsets.back() && (col - colAtLastBreak) <= (wrapCols / 2)) {
                split = lastBreakByte;
            }
            offsets.push_back(static_cast<uint32_t>(split));
            col = 0;
            lastBreakByte = 0;
            colAtLastBreak = 0;
            i = split;
            if (inlineCols) {
                while (wIdx > 0 && (*inlineCols)[wIdx - 1].relByte >= split) --wIdx;
            }
            continue;
        }
        if (inlineCols) {
            while (wIdx < inlineCols->size() && (*inlineCols)[wIdx].relByte <= i) ++wIdx;
        }
        col += w;
        i += len;
        if (cp == ' ' || cp == '\t' || cp == ',' || cp == ';' || cp == ')' || cp == ']' || cp == '/' || cp == '-') {
            lastBreakByte = i;
            colAtLastBreak = col;
        }
    }
    if (offsets.back() < lineText.size()) {
        offsets.push_back(static_cast<uint32_t>(lineText.size()));
    }
    return offsets;
}

}  // namespace

void HeightMap::sortAndComputeGapVisuals() {
    totalGapHeight_ = 0.f;
    if (gaps_.empty()) return;

    auto resolveBeforeVisual = [&](size_t afterLogical) -> size_t {
        if (afterLogical == 0 || logicalLineCount_ == 0) return 0;
        size_t targetLog = std::min(afterLogical, logicalLineCount_);
        if (!folds_.empty()) {
            auto fit = std::upper_bound(folds_.begin(), folds_.end(), targetLog,
                                        [](size_t ln, const FoldSpan& f) { return ln < f.startLine; });
            if (fit != folds_.begin()) {
                --fit;
                if (targetLog >= fit->startLine && targetLog <= fit->endLine) {
                    targetLog = fit->startLine;
                }
            }
        }
        if (!wordWrap_) {
            const size_t vis = visualLineForLogical(targetLog);
            return std::min(totalVisualLines_, vis + 1);
        }
        auto it = std::lower_bound(wrapMeta_.begin(), wrapMeta_.end(), targetLog,
                                   [](const WrapLineMeta& m, size_t target) { return m.logicalLine < target; });
        if (it == wrapMeta_.end()) return totalVisualLines_;
        return std::min(totalVisualLines_, it->prefixVisual + it->subLineCount);
    };

    for (auto& g : gaps_) {
        g.beforeVisualLine = resolveBeforeVisual(g.afterLogicalLine);
        totalGapHeight_ += g.height;
    }
    std::stable_sort(gaps_.begin(), gaps_.end(), [](const BlockGap& a, const BlockGap& b) {
        if (a.beforeVisualLine != b.beforeVisualLine) return a.beforeVisualLine < b.beforeVisualLine;
        return a.id < b.id;
    });
}

void HeightMap::setGap(uint64_t id, size_t afterLogicalLine, float height) {
    if (height <= 0.f) {
        removeGap(id);
        return;
    }
    for (auto& g : gaps_) {
        if (g.id == id) {
            g.afterLogicalLine = afterLogicalLine;
            g.height = height;
            sortAndComputeGapVisuals();
            return;
        }
    }
    gaps_.push_back(BlockGap{ id, afterLogicalLine, height, 0 });
    sortAndComputeGapVisuals();
}

bool HeightMap::removeGap(uint64_t id) {
    for (auto it = gaps_.begin(); it != gaps_.end(); ++it) {
        if (it->id == id) {
            gaps_.erase(it);
            sortAndComputeGapVisuals();
            return true;
        }
    }
    return false;
}

void HeightMap::clearGaps() {
    if (gaps_.empty()) return;
    gaps_.clear();
    totalGapHeight_ = 0.f;
}

float HeightMap::yForVisualLine(size_t visIdx) const {
    const float base = static_cast<float>(visIdx) * lineHeight_;
    if (gaps_.empty()) return base;
    float gapSum = 0.f;
    for (const auto& g : gaps_) {
        if (g.beforeVisualLine <= visIdx) gapSum += g.height;
        else break;
    }
    return base + gapSum;
}

float HeightMap::yForGap(uint64_t id) const {
    float gapPrefix = 0.f;
    for (const auto& g : gaps_) {
        if (g.id == id) return static_cast<float>(g.beforeVisualLine) * lineHeight_ + gapPrefix;
        gapPrefix += g.height;
    }
    return -1.f;
}

void HeightMap::setLineHeight(float lineHeight) {
    lineHeight_ = std::max(8.f, lineHeight);
}

void HeightMap::rebuild(const Text& doc, const RangeSet& foldedRanges, bool wordWrap, int wrapCols, int tabSize,
                        const RangeSet* customDecorations) {
    wordWrap_ = wordWrap;
    wrapCols_ = std::max(8, wrapCols);
    tabSize_ = std::clamp(tabSize, 1, 16);
    logicalLineCount_ = doc.lines();
    folds_.clear();
    wrapMeta_.clear();

    // 1. 提取有序互不重叠的跨行折叠区间
    if (!foldedRanges.isEmpty()) {
        foldedRanges.between(0, doc.length(), [&](size_t from, size_t to, const Decoration& d) {
            if (d.kind != DecorationKind::Replace || to <= from) return true;
            const size_t sLine = doc.lineAt(from).number;
            const size_t eLine = doc.lineAt(to).number;
            if (eLine <= sLine) return true;
            if (!folds_.empty() && sLine <= folds_.back().endLine) {
                // 嵌套折叠归并到外层可见折叠区间
                if (eLine > folds_.back().endLine) {
                    folds_.back().endLine = eLine;
                    folds_.back().toByte = to;
                }
                return true;
            }
            folds_.push_back(FoldSpan{ sLine, eLine, from, to });
            return true;
        });
    }

    size_t hiddenLines = 0;
    for (auto& f : folds_) {
        f.hiddenBefore = hiddenLines;
        hiddenLines += (f.endLine - f.startLine);
    }

    if (!wordWrap_) {
        totalVisualLines_ = std::max<size_t>(1, logicalLineCount_ - hiddenLines);
        sortAndComputeGapVisuals();
        return;
    }

    // 2. 软换行模式：为所有可见逻辑行建立轻量级视觉子行前缀和
    //    优化：未实际折行的单行不分配 subLineOffsets 堆内存，25 万行内均可丝滑软换行
    constexpr size_t kMaxSoftWrapLines = 250000;
    const size_t visibleLogical = std::max<size_t>(1, logicalLineCount_ - hiddenLines);
    if (visibleLogical > kMaxSoftWrapLines) {
        wordWrap_ = false;
        totalVisualLines_ = visibleLogical;
        sortAndComputeGapVisuals();
        return;
    }

    wrapMeta_.reserve(visibleLogical);
    size_t prefix = 0;
    size_t foldIdx = 0;

    doc.forEachLine(1, logicalLineCount_, [&](const LineInfo& li) {
        while (foldIdx < folds_.size() && li.number > folds_[foldIdx].endLine) ++foldIdx;
        if (foldIdx < folds_.size() && li.number > folds_[foldIdx].startLine &&
            li.number <= folds_[foldIdx].endLine) {
            return true;  // 被折叠隐藏
        }
        WrapLineMeta m;
        m.logicalLine = li.number;
        m.prefixVisual = prefix;
        // 若本行是折叠头，仅折行到折叠起点前
        std::string_view shown = li.text;
        if (foldIdx < folds_.size() && li.number == folds_[foldIdx].startLine) {
            const size_t rel = folds_[foldIdx].fromByte > li.from ? (folds_[foldIdx].fromByte - li.from) : 0;
            shown = std::string_view(li.text).substr(0, std::min(rel, li.text.size()));
        }
        // 若存在行内流式 Inlay 挂件，采集本行相对字节与估算列宽参与软折行
        std::vector<InlineFlowCol> lineInlineCols;
        if (customDecorations && !customDecorations->isEmpty()) {
            const size_t lineEnd = li.from + shown.size();
            customDecorations->between(li.from, lineEnd, [&](size_t df, size_t, const Decoration& d) {
                if (d.kind == DecorationKind::Widget && (d.styleFlags & kStyleInlineFlow) && !d.widgetText.empty() &&
                    df >= li.from && df <= lineEnd) {
                    int wCols = 2;
                    for (size_t p = 0; p < d.widgetText.size();) {
                        size_t clen = 0;
                        const uint32_t cp = detail::decodeUtf8(d.widgetText, p, &clen);
                        wCols += codepointVisualWidth(cp);
                        p += (clen == 0 ? 1 : clen);
                    }
                    lineInlineCols.push_back(InlineFlowCol{ df - li.from, wCols });
                }
                return true;
            });
            if (lineInlineCols.size() > 1) {
                std::stable_sort(lineInlineCols.begin(), lineInlineCols.end(),
                                 [](const InlineFlowCol& a, const InlineFlowCol& b) { return a.relByte < b.relByte; });
            }
        }
        // 快路径：ASCII/短行字节数不超过 wrapCols_ 且不含 Tab 与行内挂件时绝不可能折行（0 堆分配）
        bool fastSingle = lineInlineCols.empty() && (shown.size() <= static_cast<size_t>(wrapCols_));
        if (fastSingle) {
            for (unsigned char ch : shown) {
                if (ch == '\t' || ch >= 0x80u) {
                    fastSingle = false;
                    break;
                }
            }
        }
        if (fastSingle) {
            m.subLineCount = 1;
        } else {
            auto offs = computeWrapOffsets(shown, wrapCols_, tabSize_,
                                           lineInlineCols.empty() ? nullptr : &lineInlineCols);
            const uint32_t cnt = static_cast<uint32_t>(std::max<size_t>(1, offs.size() - 1));
            m.subLineCount = cnt;
            if (cnt > 1) {
                m.subLineOffsets = std::move(offs);
            }
        }
        prefix += m.subLineCount;
        wrapMeta_.push_back(std::move(m));
        return true;
    });
    totalVisualLines_ = std::max<size_t>(1, prefix);
    sortAndComputeGapVisuals();
}

size_t HeightMap::visualLineAtY(float y) const {
    if (y <= 0.f || lineHeight_ <= 0.f || totalVisualLines_ == 0) return 0;
    const size_t maxVis = totalVisualLines_ - 1;
    if (gaps_.empty()) {
        const size_t idx = static_cast<size_t>(std::floor(y / lineHeight_));
        return std::min(idx, maxVis);
    }
    float gapPrefix = 0.f;
    for (const auto& g : gaps_) {
        const float gapTop = static_cast<float>(g.beforeVisualLine) * lineHeight_ + gapPrefix;
        if (y < gapTop) {
            const size_t idx = static_cast<size_t>(std::floor((y - gapPrefix) / lineHeight_));
            return std::min(idx, maxVis);
        }
        if (y < gapTop + g.height) {
            return std::min(g.beforeVisualLine > 0 ? g.beforeVisualLine - 1 : 0, maxVis);
        }
        gapPrefix += g.height;
    }
    const size_t idx = static_cast<size_t>(std::floor(std::max(0.f, y - gapPrefix) / lineHeight_));
    return std::min(idx, maxVis);
}

bool HeightMap::isLineHidden(size_t oneBasedLogicalLine) const {
    if (folds_.empty()) return false;
    auto it = std::upper_bound(folds_.begin(), folds_.end(), oneBasedLogicalLine,
                               [](size_t ln, const FoldSpan& f) { return ln < f.startLine; });
    if (it == folds_.begin()) return false;
    --it;
    return oneBasedLogicalLine > it->startLine && oneBasedLogicalLine <= it->endLine;
}

size_t HeightMap::visualLineForLogical(size_t oneBasedLogicalLine) const {
    oneBasedLogicalLine = std::clamp<size_t>(oneBasedLogicalLine, 1, logicalLineCount_);
    const FoldSpan* containingOrPrev = nullptr;
    if (!folds_.empty()) {
        auto fit = std::upper_bound(folds_.begin(), folds_.end(), oneBasedLogicalLine,
                                    [](size_t ln, const FoldSpan& f) { return ln < f.startLine; });
        if (fit != folds_.begin()) {
            --fit;
            containingOrPrev = &(*fit);
            if (oneBasedLogicalLine > fit->startLine && oneBasedLogicalLine <= fit->endLine) {
                oneBasedLogicalLine = fit->startLine;
            }
        }
    }

    if (!wordWrap_) {
        if (!containingOrPrev) return oneBasedLogicalLine - 1;
        if (oneBasedLogicalLine == containingOrPrev->startLine) {
            return (oneBasedLogicalLine - 1) - containingOrPrev->hiddenBefore;
        }
        const size_t totalHiddenBefore =
            containingOrPrev->hiddenBefore + (containingOrPrev->endLine - containingOrPrev->startLine);
        return (oneBasedLogicalLine - 1) - totalHiddenBefore;
    }

    auto it = std::lower_bound(wrapMeta_.begin(), wrapMeta_.end(), oneBasedLogicalLine,
                               [](const WrapLineMeta& m, size_t target) { return m.logicalLine < target; });
    if (it == wrapMeta_.end()) return totalVisualLines_ > 0 ? totalVisualLines_ - 1 : 0;
    return it->prefixVisual;
}

size_t HeightMap::visualLineForPos(const Text& doc, size_t bytePos) const {
    bytePos = std::min(bytePos, doc.length());
    const LineInfo li = doc.lineAt(bytePos);
    const size_t baseVis = visualLineForLogical(li.number);
    if (!wordWrap_ || wrapMeta_.empty()) return baseVis;

    // 若 bytePos 落在被折叠行（如折叠尾 '}' 后缀），映射到折叠头逻辑行的最后一个子行
    size_t hostLogical = li.number;
    bool inFoldTail = false;
    if (!folds_.empty()) {
        auto fit = std::upper_bound(folds_.begin(), folds_.end(), li.number,
                                    [](size_t ln, const FoldSpan& f) { return ln < f.startLine; });
        if (fit != folds_.begin()) {
            --fit;
            if (li.number > fit->startLine && li.number <= fit->endLine) {
                hostLogical = fit->startLine;
                inFoldTail = true;
            }
        }
    }

    auto it = std::lower_bound(wrapMeta_.begin(), wrapMeta_.end(), hostLogical,
                               [](const WrapLineMeta& m, size_t target) { return m.logicalLine < target; });
    if (it == wrapMeta_.end() || it->logicalLine != hostLogical) return baseVis;
    if (inFoldTail) return it->prefixVisual + (it->subLineCount > 0 ? it->subLineCount - 1 : 0);
    if (it->subLineOffsets.empty()) return it->prefixVisual;
    const uint32_t rel = static_cast<uint32_t>(bytePos - li.from);
    for (uint32_t sub = 0; sub + 1 < it->subLineOffsets.size(); ++sub) {
        if (rel < it->subLineOffsets[sub + 1] || sub + 2 == it->subLineOffsets.size()) {
            return it->prefixVisual + sub;
        }
    }
    return baseVis;
}

VisualLineRef HeightMap::visualLineInfo(const Text& doc, size_t visualIndex) const {
    visualIndex = std::min(visualIndex, totalVisualLines_ > 0 ? totalVisualLines_ - 1 : 0);

    if (!wordWrap_) {
        size_t logical = visualIndex + 1;
        const FoldSpan* matchedFold = nullptr;
        if (!folds_.empty()) {
            auto fit = std::upper_bound(folds_.begin(), folds_.end(), visualIndex,
                                        [](size_t vis, const FoldSpan& f) {
                                            return vis < ((f.startLine - 1) - f.hiddenBefore);
                                        });
            if (fit != folds_.begin()) {
                --fit;
                const size_t foldVis = (fit->startLine - 1) - fit->hiddenBefore;
                if (visualIndex == foldVis) {
                    logical = fit->startLine;
                    matchedFold = &(*fit);
                } else {
                    const size_t hiddenAfter = fit->hiddenBefore + (fit->endLine - fit->startLine);
                    logical = visualIndex + 1 + hiddenAfter;
                }
            }
        }
        logical = std::clamp<size_t>(logical, 1, doc.lines());
        const LineInfo li = doc.line(logical);
        VisualLineRef ref;
        ref.logicalLine = logical;
        ref.visualIndex = visualIndex;
        ref.subLine = 0;
        ref.byteFrom = li.from;
        ref.byteTo = li.to;
        if (matchedFold) {
            ref.byteTo = std::clamp(matchedFold->fromByte, li.from, li.to);
            ref.hasFoldPlaceholder = true;
            ref.foldFromByte = ref.byteTo;
            ref.foldToByte = matchedFold->toByte;
            ref.foldEndLogicalLine = std::clamp<size_t>(matchedFold->endLine, 1, doc.lines());
            ref.foldEndLineToByte = doc.line(ref.foldEndLogicalLine).to;
        }
        return ref;
    }

    // 软换行模式：在 wrapMeta_ 前缀和与 folds_ 上双路二分查找
    auto it = std::upper_bound(wrapMeta_.begin(), wrapMeta_.end(), visualIndex,
                               [](size_t target, const WrapLineMeta& m) { return target < m.prefixVisual; });
    if (it != wrapMeta_.begin()) --it;
    const uint16_t sub = static_cast<uint16_t>(
        std::min<size_t>(visualIndex - it->prefixVisual, it->subLineCount > 0 ? it->subLineCount - 1 : 0));
    const LineInfo li = doc.line(it->logicalLine);
    VisualLineRef ref;
    ref.logicalLine = it->logicalLine;
    ref.visualIndex = visualIndex;
    ref.subLine = sub;

    const FoldSpan* matchedFold = nullptr;
    if (!folds_.empty()) {
        auto fit = std::lower_bound(folds_.begin(), folds_.end(), it->logicalLine,
                                    [](const FoldSpan& f, size_t ln) { return f.startLine < ln; });
        if (fit != folds_.end() && fit->startLine == it->logicalLine) {
            matchedFold = &(*fit);
        }
    }

    if (it->subLineOffsets.empty()) {
        ref.byteFrom = li.from;
        ref.byteTo = matchedFold ? std::clamp(matchedFold->fromByte, li.from, li.to) : li.to;
    } else {
        ref.byteFrom = li.from + it->subLineOffsets[sub];
        ref.byteTo = li.from + it->subLineOffsets[sub + 1];
    }

    if (matchedFold && static_cast<uint32_t>(sub) + 1u == it->subLineCount) {
        ref.hasFoldPlaceholder = true;
        ref.foldFromByte = ref.byteTo;
        ref.foldToByte = matchedFold->toByte;
        ref.foldEndLogicalLine = std::clamp<size_t>(matchedFold->endLine, 1, doc.lines());
        ref.foldEndLineToByte = doc.line(ref.foldEndLogicalLine).to;
    }
    return ref;
}

void HeightMap::forEachVisibleLine(const Text& doc, float topY, float bottomY,
                                   const std::function<void(const VisualLineRef&)>& fn) const {
    if (!fn || totalVisualLines_ == 0) return;
    const size_t first = visualLineAtY(std::max(0.f, topY));
    const size_t last = std::min(totalVisualLines_ - 1, visualLineAtY(std::max(0.f, bottomY)) + 1);
    for (size_t v = first; v <= last; ++v) {
        fn(visualLineInfo(doc, v));
    }
}

}  // namespace el::editor
