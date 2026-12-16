// DocumentView 自适应排版缓存、块级与表格行级虚拟化渲染、命中测试与选区文本提取。
#include "docx_viewer_internal.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>

namespace el::ui::docx_detail {
namespace {

using docx::BlockKind;
using docx::DocBlock;
using docx::Document;
using ooxml::DocHAlign;
using ooxml::DocVAlign;
using ooxml::TableCell;

inline float snapHalfPx(float v) noexcept {
    return std::floor(v) + 0.5f;
}

// 计算单页卡片的最小视觉高度（宽视口下避免短尾页显得过扁）
inline float minPaperCardHeight(const DocLayoutMetrics& m) noexcept {
    return m.wideMode ? (220.f * m.zoom) : 0.f;
}

// 查找包含给定文档 Y 坐标的块下标（用于选区起点/终点定位）
size_t findBlockAtDocY(const DocViewState& st, float docY) {
    if (st.blocks.empty()) return SIZE_MAX;
    if (docY <= st.blockTops.front()) return 0u;
    const auto it = std::upper_bound(st.blockBottoms.begin(), st.blockBottoms.end(), docY);
    if (it == st.blockBottoms.end()) return st.blocks.size() - 1u;
    return static_cast<size_t>(it - st.blockBottoms.begin());
}

// 检查表格块是否落在选区范围内
bool isTableSelected(size_t idx, const DocPos& lo, const DocPos& hi) noexcept {
    if (idx < lo.blockIndex || idx > hi.blockIndex) return false;
    if (lo.blockIndex == hi.blockIndex) return hi.charOffset > lo.charOffset;
    if (idx == lo.blockIndex) return lo.charOffset == 0u;
    if (idx == hi.blockIndex) return hi.charOffset > 0u;
    return true;
}

}  // namespace

DocSurfacePalette buildDocPalette(bool paperWhite) {
    DocSurfacePalette p;
    p.paperWhite = paperWhite;
    p.dark = Theme::current().dark();
    const Color primary = Tok::color(Tk::kColorPrimary);

    if (paperWhite) {
        p.backdropBg = p.dark ? Color(0xFF141821u) : Color(0xFFEBEFF5u);
        p.pageBg = Color(0xFFFFFFFFu);
        p.pageBorder = p.dark ? Color(0x30000000u) : Color(0xFFDDE3ECu);
        p.pageShadow = p.dark ? Color(0x58000000u) : Color(0x1C0F172Au);
        p.textDefault = Color(0xFF1F2329u);
        p.textMuted = Color(0xFF64748Bu);
        p.linkColor = Color(0xFF2563EBu);
        p.borderDefault = Color(0xFFCBD5E1u);
        p.hrColor = Color(0xFFE2E8F0u);
        p.placeholderBg = Color(0x1464748Bu);
        p.placeholderFg = Color(0xFF475569u);
        p.selFill = primary.withAlpha(0.20f);
        p.barThumb = Color(0xFF1F2329u);
    } else {
        p.backdropBg = p.dark ? Color(0xFF10131Au) : Color(0xFFEDF0F6u);
        p.pageBg = Tok::color(Tk::kColorBgCard);
        p.pageBorder = Tok::color(Tk::kColorBorderLight);
        p.pageShadow = p.dark ? Color(0x60000000u) : Color(0x180F172Au);
        p.textDefault = Tok::color(Tk::kColorTextPrimary);
        p.textMuted = Tok::color(Tk::kColorTextSecondary);
        p.linkColor = primary;
        p.borderDefault = Tok::color(Tk::kColorBorderBase);
        p.hrColor = Tok::color(Tk::kColorBorderLight);
        p.placeholderBg = Tok::color(Tk::kColorBgHover);
        p.placeholderFg = Tok::color(Tk::kColorTextSecondary);
        p.selFill = primary.withAlpha(p.dark ? 0.30f : 0.18f);
        p.barThumb = Tok::color(Tk::kColorTextPrimary);
    }
    return p;
}

doc_detail::InlineLayoutConfig makeInlineLayoutConfig(float contentWidth, float zoom) noexcept {
    doc_detail::InlineLayoutConfig cfg;
    cfg.maxWidth = std::max(60.f, contentWidth);
    cfg.scale = std::clamp(zoom, kMinZoom, kMaxZoom);
    cfg.wrap = true;
    return cfg;
}

doc_detail::InlinePaintStyle makeInlinePaintStyle(const DocSurfacePalette& pal, float zoom) noexcept {
    doc_detail::InlinePaintStyle st;
    st.scale = std::clamp(zoom, kMinZoom, kMaxZoom);
    st.renderScale = st.scale;
    st.defaultTextColor = pal.textDefault;
    st.surfaceBg = pal.pageBg;
    st.linkColor = pal.linkColor;
    st.placeholderBg = pal.placeholderBg;
    st.placeholderFg = pal.placeholderFg;
    st.darkAdaptive = (!pal.paperWhite && pal.dark);
    st.wrap = true;
    return st;
}

// 无显式分页符（仅单页卡片）时按总排版高度与纸张页高估算页数，避免长文档误显“1 页”
size_t computeDisplayPageCount(const docx::Document& doc, const DocViewState& st) noexcept {
    if (doc.blocks.empty()) return 0u;
    if (st.pages.size() > 1u) return st.pages.size();
    if (st.cachedPageCount > 1u) return st.cachedPageCount;
    if (st.metrics.totalHeight > 1.f) {
        const float pageH = std::max(200.f, doc.pageSpec.pageHeightDip * st.metrics.zoom);
        return std::max<size_t>(1u, static_cast<size_t>(std::ceil(st.metrics.totalHeight / pageH)));
    }
    return std::max<size_t>(1u, st.cachedPageCount);
}

namespace {

// 大文档（>500 块）离线块快速估算高度，避免首帧同步全量 TextShaper::measure
float estimateBlockHeight(const DocBlock& blk, float contentW, float zoom) noexcept {
    if (const auto* para = blk.asParagraph()) {
        size_t chars = 0u;
        float maxPt = 10.5f;
        float extraH = 0.f;
        for (const auto& it : para->inlines) {
            if (it.kind == ooxml::InlineKind::Image) {
                float iw = it.widthDip * zoom;
                float ih = it.heightDip * zoom;
                if (iw > contentW && iw > 1.f) {
                    ih *= (contentW / iw);
                }
                extraH += std::max(24.f, ih);
            } else {
                chars += it.text.size();
                maxPt = std::max(maxPt, it.style.sizePt);
            }
        }
        const float fontDip = std::max(8.f, maxPt * (96.f / 72.f) * zoom);
        const float lineH = fontDip * std::max(1.05f, para->style.lineHeightFactor);
        const float charsPerLine = std::max(8.f, contentW / std::max(6.f, fontDip * 0.75f));
        const float lines = std::max(1.f, std::ceil(static_cast<float>(chars) / charsPerLine));
        return std::max(0.f, para->style.spaceBeforeDip * zoom) +
               std::max(0.f, para->style.spaceAfterDip * zoom) +
               lines * lineH + extraH;
    }
    if (const auto* tbl = blk.asTable()) {
        return std::max(24.f, static_cast<float>(tbl->rows.size()) * 28.f * zoom) + kTableMarginYDip * 2.f * zoom;
    }
    if (blk.kind == BlockKind::HorizontalRule) return 16.f * zoom;
    return 0.f;
}

void rebuildBlockOffsetsAndPages(const Document& doc, DocViewState& st) {
    const DocLayoutMetrics& m = st.metrics;
    const size_t n = doc.blocks.size();
    const float pageGap = m.wideMode ? kPageGapDip : (24.f * m.zoom);
    const float minCardH = minPaperCardHeight(m);

    st.pages.clear();
    auto startPage = [&](size_t firstBlk, float topY) -> PageCardSpan {
        PageCardSpan p;
        p.firstBlock = firstBlk;
        p.endBlock = firstBlk;
        p.cardTop = topY;
        p.contentTop = topY + m.padTop;
        p.contentBottom = p.contentTop;
        p.cardBottom = p.contentTop + m.padBottom;
        return p;
    };

    float curY = m.wideMode ? kPagePadOuterDip : 0.f;
    PageCardSpan curPage = startPage(0u, curY);
    curY = curPage.contentTop;

    auto finishPage = [&](size_t endBlk) {
        curPage.endBlock = endBlk;
        curPage.contentBottom = curY;
        curPage.cardBottom = std::max(curPage.cardTop + minCardH, curY + m.padBottom);
        st.pages.push_back(curPage);
    };

    for (size_t i = 0; i < n; ++i) {
        const DocBlock& blk = doc.blocks[i];
        CachedBlockLayout& cb = st.blocks[i];
        if (blk.kind == BlockKind::PageBreak) {
            finishPage(i);
            st.blockTops[i] = curPage.cardBottom;
            st.blockBottoms[i] = curPage.cardBottom + pageGap;
            cb.height = pageGap;
            curY = st.blockBottoms[i];
            curPage = startPage(i + 1u, curY);
            curY = curPage.contentTop;
            continue;
        }
        if (const auto* para = blk.asParagraph(); para && para->pageBreakBefore && i > curPage.firstBlock) {
            finishPage(i);
            curY = curPage.cardBottom + pageGap;
            curPage = startPage(i, curY);
            curY = curPage.contentTop;
        }
        st.blockTops[i] = curY;
        st.blockBottoms[i] = curY + cb.height;
        curY = st.blockBottoms[i];
    }

    finishPage(n);
    st.metrics.totalHeight =
        st.pages.empty() ? 0.f : (st.pages.back().cardBottom + (m.wideMode ? kPagePadOuterDip : 0.f));
}

}  // namespace

void ensureDocLayout(const Document& doc, DocViewState& st, float viewportW) {
    const float safeW = std::max(120.f, std::floor(viewportW));
    const float zoom = std::clamp(st.zoom, kMinZoom, kMaxZoom);
    const FontSpec bf = Tok::font(Tk::kFontBase);
    const std::wstring baseFont = bf.family ? std::wstring(bf.family) : std::wstring{};
    if (std::fabs(st.cachedLayoutWidth - safeW) < 0.5f &&
        std::fabs(st.cachedZoom - zoom) < 0.001f &&
        st.cachedBaseFontFamily == baseFont &&
        st.blocks.size() == doc.blocks.size()) {
        return;
    }

    st.cachedLayoutWidth = safeW;
    st.cachedZoom = zoom;
    st.cachedBaseFontFamily = baseFont;

    const auto& ps = doc.pageSpec;
    DocLayoutMetrics m;
    m.wideMode = (safeW >= kWideViewportThreshold);
    m.viewportW = safeW;
    m.zoom = zoom;

    if (m.wideMode) {
        const float naturalPageW = std::clamp(ps.pageWidthDip > 100.f ? ps.pageWidthDip : 794.f, 420.f, 1100.f);
        const float basePageW = std::min(naturalPageW, std::max(460.f, safeW - 2.f * kPagePadOuterDip));
        m.pageWidth = std::floor(basePageW * zoom);
        const float ratio = m.pageWidth / naturalPageW;
        m.padLeft = std::clamp(ps.marginLeft * ratio, 28.f * zoom, m.pageWidth * 0.24f);
        m.padRight = std::clamp(ps.marginRight * ratio, 28.f * zoom, m.pageWidth * 0.24f);
        m.headerBandH = ps.headerSummary.empty() ? 0.f : (20.f * zoom);
        m.footerBandH = ps.footerSummary.empty() ? 0.f : (20.f * zoom);
        m.padTop = std::max(std::clamp(ps.marginTop * ratio, 30.f * zoom, 96.f * zoom), m.headerBandH + 14.f * zoom);
        m.padBottom = std::max(std::clamp(ps.marginBottom * ratio, 30.f * zoom, 96.f * zoom),
                               m.footerBandH + 14.f * zoom);
        m.contentWidth = std::max(120.f, m.pageWidth - m.padLeft - m.padRight);
        m.totalWidth = m.pageWidth + 2.f * kPagePadOuterDip;
    } else {
        // 窄视口铺满容器并保持对称上下内边距，避免分栏阅读时浪费两侧空间
        const float sidePad = std::clamp(safeW * 0.045f, 14.f, 24.f);
        m.pageWidth = safeW;
        m.padLeft = sidePad;
        m.padRight = sidePad;
        m.headerBandH = 0.f;
        m.footerBandH = 0.f;
        m.padTop = 18.f;
        m.padBottom = 18.f;
        m.contentWidth = std::max(80.f, safeW - m.padLeft - m.padRight);
        m.totalWidth = safeW;
    }

    const doc_detail::InlineLayoutConfig inlineCfg = makeInlineLayoutConfig(m.contentWidth, zoom);
    const size_t n = doc.blocks.size();
    const bool useLazy = (n > kLazyLayoutBlockThreshold);
    const float tblMarginY = kTableMarginYDip * zoom;

    st.blocks.clear();
    st.blocks.resize(n);
    st.blockTops.assign(n, 0.f);
    st.blockBottoms.assign(n, 0.f);
    st.metrics = m;

    for (size_t i = 0; i < n; ++i) {
        const DocBlock& blk = doc.blocks[i];
        CachedBlockLayout& cb = st.blocks[i];
        cb.kind = blk.kind;
        if (useLazy) {
            cb.measured = (blk.kind == BlockKind::PageBreak || blk.kind == BlockKind::HorizontalRule);
            cb.height = estimateBlockHeight(blk, m.contentWidth, zoom);
        } else {
            cb.measured = true;
            if (const auto* para = blk.asParagraph()) {
                cb.para = doc_detail::layoutParagraph(*para, inlineCfg);
                cb.height = cb.para.totalHeight;
            } else if (const auto* tbl = blk.asTable()) {
                cb.table = doc_detail::layoutTable(*tbl, m.contentWidth, inlineCfg);
                cb.height = cb.table.totalHeight + tblMarginY * 2.f;
            } else if (blk.kind == BlockKind::HorizontalRule) {
                cb.height = 16.f * zoom;
            }
        }
    }
    rebuildBlockOffsetsAndPages(doc, st);
}

bool ensureBlocksMeasuredRange(const Document& doc, DocViewState& st, size_t firstIdx, size_t endIdx) {
    const size_t n = std::min(doc.blocks.size(), st.blocks.size());
    if (firstIdx >= n) return false;
    endIdx = std::min(endIdx, n);
    bool anyChanged = false;
    const doc_detail::InlineLayoutConfig inlineCfg = makeInlineLayoutConfig(st.metrics.contentWidth, st.metrics.zoom);
    const float tblMarginY = kTableMarginYDip * st.metrics.zoom;

    for (size_t i = firstIdx; i < endIdx; ++i) {
        CachedBlockLayout& cb = st.blocks[i];
        if (cb.measured) continue;
        cb.measured = true;
        const DocBlock& blk = doc.blocks[i];
        const float oldH = cb.height;
        if (const auto* para = blk.asParagraph()) {
            cb.para = doc_detail::layoutParagraph(*para, inlineCfg);
            cb.height = cb.para.totalHeight;
        } else if (const auto* tbl = blk.asTable()) {
            cb.table = doc_detail::layoutTable(*tbl, st.metrics.contentWidth, inlineCfg);
            cb.height = cb.table.totalHeight + tblMarginY * 2.f;
        }
        if (std::fabs(cb.height - oldH) > 0.25f) anyChanged = true;
    }
    if (anyChanged) rebuildBlockOffsetsAndPages(doc, st);
    return anyChanged;
}

bool ensureVisibleBlocksMeasured(const Document& doc, DocViewState& st, float visTop, float visBottom) {
    if (st.blocks.size() <= kLazyLayoutBlockThreshold || st.blockBottoms.empty()) return false;
    // 测量前记录首可见块与块内相对偏移，向上预测量引起偏移变动时自动锚定补偿防跳屏
    const bool keepAnchor = (!st.smoothScrolling && st.dragMode != DragMode::ScrollV && st.scrollY > 0.f);
    const size_t anchorIdx = keepAnchor ? findBlockAtDocY(st, st.scrollY) : SIZE_MAX;
    const float anchorRel = (anchorIdx < st.blockTops.size()) ? (st.scrollY - st.blockTops[anchorIdx]) : 0.f;
    const float oldAnchorTop = (anchorIdx < st.blockTops.size()) ? st.blockTops[anchorIdx] : 0.f;

    const float margin = std::max(320.f, (visBottom - visTop) * 1.5f);
    const auto it0 = std::upper_bound(st.blockBottoms.begin(), st.blockBottoms.end(), std::max(0.f, visTop - margin));
    const auto it1 = std::lower_bound(st.blockTops.begin(), st.blockTops.end(), visBottom + margin);
    const size_t i0 = static_cast<size_t>(it0 - st.blockBottoms.begin());
    const size_t i1 = static_cast<size_t>(it1 - st.blockTops.begin());
    const bool changed = ensureBlocksMeasuredRange(doc, st, i0, std::min(st.blocks.size(), i1 + 16u));

    if (keepAnchor && anchorIdx < st.blockTops.size() && std::fabs(st.blockTops[anchorIdx] - oldAnchorTop) > 0.25f) {
        st.scrollY = std::max(0.f, st.blockTops[anchorIdx] + anchorRel);
    }
    return changed;
}

void clampDocScroll(DocViewState& st, const Rect& box) {
    const float maxX = std::max(0.f, st.metrics.totalWidth - box.w);
    const float maxY = std::max(0.f, st.metrics.totalHeight - box.h);
    st.scrollX = std::clamp(st.scrollX, 0.f, maxX);
    st.scrollY = std::clamp(st.scrollY, 0.f, maxY);
    if (st.smoothScrolling) {
        st.targetScrollY = std::clamp(st.targetScrollY, 0.f, maxY);
    }
}

void syncDocScrollbars(DocViewState& st, const Rect& box, float* outMaxX, float* outMaxY) {
    const float maxX = std::max(0.f, st.metrics.totalWidth - box.w);
    const float maxY = std::max(0.f, st.metrics.totalHeight - box.h);
    if (outMaxX) *outMaxX = maxX;
    if (outMaxY) *outMaxY = maxY;
    const bool willNeedH = (box.w > 24.f && st.metrics.totalWidth > box.w + 1.f);
    st.vBar.computeVertical(box, 4.f, willNeedH ? detail::kCodeScrollHot : 4.f,
                            st.scrollY, st.metrics.totalHeight, box.h, 28.f);
    const float hRightInset = st.vBar.active() ? detail::kCodeScrollHot : 4.f;
    st.hBar.computeHorizontal(box, 4.f, hRightInset, st.vBar.active(),
                              st.scrollX, st.metrics.totalWidth, box.w, 28.f);
}

void scrollToBlock(const Document& doc, DocViewState& st, size_t blockIndex, bool smooth) {
    if (doc.blocks.empty() || st.lastViewport.empty()) return;
    ensureDocLayout(doc, st, st.lastViewport.w);
    const size_t clamped = std::min(blockIndex, doc.blocks.size() - 1u);
    ensureBlocksMeasuredRange(doc, st, clamped, std::min(doc.blocks.size(), clamped + 24u));
    const float topPad = st.metrics.wideMode ? 24.f : 12.f;
    const float maxY = std::max(0.f, st.metrics.totalHeight - st.lastViewport.h);
    const float dstY = std::clamp(st.blockTops[clamped] - topPad, 0.f, maxY);
    if (!smooth || isReducedMotion() || std::fabs(dstY - st.scrollY) < 1.f) {
        st.smoothScrolling = false;
        st.targetBlockIndex = SIZE_MAX;
        st.scrollY = dstY;
    } else {
        st.smoothScrolling = true;
        st.targetBlockIndex = clamped;
        st.targetScrollY = dstY;
        st.smoothLastMs = 0.0;
    }
    requestRedraw();
}

size_t findActiveOutlineIndex(const Document& doc, const DocViewState& st) {
    if (doc.outline.empty() || st.blockTops.empty()) return 0u;
    const float probeY = (st.smoothScrolling ? st.targetScrollY : st.scrollY) + 48.f;
    size_t best = 0u;
    for (size_t i = 0; i < doc.outline.size(); ++i) {
        const size_t bi = doc.outline[i].blockIndex;
        if (bi < st.blockTops.size() && st.blockTops[bi] <= probeY) {
            best = i;
        }
    }
    return best;
}

float pageOriginX(const DocViewState& st, const Rect& box) {
    if (!st.metrics.wideMode) return box.x;
    if (st.metrics.totalWidth <= box.w) {
        return box.x + std::floor((box.w - st.metrics.pageWidth) * 0.5f);
    }
    return box.x + kPagePadOuterDip - st.scrollX;
}

float tableOriginX(const DocBlock& blk, const CachedBlockLayout& cb, float contentX, float contentW) {
    const auto* tbl = blk.asTable();
    if (!tbl) return contentX;
    if (tbl->align == DocHAlign::Center) {
        return contentX + std::max(0.f, (contentW - cb.table.totalWidth) * 0.5f);
    }
    if (tbl->align == DocHAlign::Right) {
        return contentX + std::max(0.f, contentW - cb.table.totalWidth);
    }
    return contentX;
}

DocPos hitTestDocPoint(const Document& doc, DocViewState& st, const Rect& box, Point winPos) {
    if (doc.blocks.empty() || st.blocks.size() != doc.blocks.size()) return {};
    const float docY = (winPos.y - box.y) + st.scrollY;
    const size_t idx = findBlockAtDocY(st, docY);
    if (idx >= doc.blocks.size()) return {};
    if (!st.blocks[idx].measured) ensureBlocksMeasuredRange(doc, st, idx, idx + 1u);

    const CachedBlockLayout& cb = st.blocks[idx];
    const float contentX = pageOriginX(st, box) + st.metrics.padLeft;
    if (cb.kind == BlockKind::Paragraph) {
        const Point local{ winPos.x - contentX, docY - st.blockTops[idx] };
        const size_t off = doc_detail::hitTestParagraph(cb.para, local);
        return DocPos{ idx, off };
    }
    if (cb.kind == BlockKind::Table) {
        const float midY = (st.blockTops[idx] + st.blockBottoms[idx]) * 0.5f;
        return DocPos{ idx, (docY < midY) ? 0u : 1u };
    }
    return DocPos{ idx, 0u };
}

bool hitTestDocLink(const Document& doc, DocViewState& st, const Rect& box,
                    Point winPos, std::wstring* outUrl) {
    if (doc.blocks.empty() || st.blocks.size() != doc.blocks.size()) return false;
    const float docY = (winPos.y - box.y) + st.scrollY;
    const size_t idx = findBlockAtDocY(st, docY);
    if (idx >= doc.blocks.size()) return false;
    if (!st.blocks[idx].measured) ensureBlocksMeasuredRange(doc, st, idx, idx + 1u);
    if (docY < st.blockTops[idx] || docY >= st.blockBottoms[idx]) return false;

    const DocBlock& blk = doc.blocks[idx];
    const CachedBlockLayout& cb = st.blocks[idx];
    const float contentX = pageOriginX(st, box) + st.metrics.padLeft;

    if (cb.kind == BlockKind::Paragraph) {
        const Point local{ winPos.x - contentX, docY - st.blockTops[idx] };
        return doc_detail::hitTestParagraphLink(cb.para, local, outUrl);
    }

    if (const auto* tbl = blk.asTable();
        tbl && cb.kind == BlockKind::Table && cb.table.colCount > 0u && cb.table.rowOffsets.size() >= 2u) {
        const float zoom = st.metrics.zoom;
        const float tblX = tableOriginX(blk, cb, contentX, st.metrics.contentWidth);
        const float tblY = st.blockTops[idx] + kTableMarginYDip * zoom;
        const float localX = winPos.x - tblX;
        const float localY = docY - tblY;
        if (localX < 0.f || localX >= cb.table.totalWidth || localY < 0.f || localY >= cb.table.totalHeight) {
            return false;
        }
        const auto rIt = std::upper_bound(cb.table.rowOffsets.begin(), cb.table.rowOffsets.end(), localY);
        const auto cIt = std::upper_bound(cb.table.colOffsets.begin(), cb.table.colOffsets.end(), localX);
        if (rIt == cb.table.rowOffsets.begin() || cIt == cb.table.colOffsets.begin()) return false;
        const size_t rowCount = cb.table.rowOffsets.size() - 1u;
        const size_t r = std::min(rowCount - 1u, static_cast<size_t>((rIt - cb.table.rowOffsets.begin()) - 1));
        const size_t col = std::min(cb.table.colCount - 1u, static_cast<size_t>((cIt - cb.table.colOffsets.begin()) - 1));
        const size_t cIdx = cb.table.cellIndex[r * cb.table.colCount + col];
        if (cIdx == SIZE_MAX || cIdx >= cb.table.cells.size()) return false;

        const doc_detail::LaidOutCell& lc = cb.table.cells[cIdx];
        const TableCell& cell = tbl->rows[lc.row].cells[lc.col];
        const size_t rSpan = std::clamp<size_t>(static_cast<size_t>(cell.rowSpan), 1u, rowCount - lc.row);
        const float cellTop = cb.table.rowOffsets[lc.row];
        const float cellH = cb.table.rowOffsets[lc.row + rSpan] - cellTop;
        const float padL = std::max(0.f, cell.padLeft * zoom);
        const float padT = std::max(0.f, cell.padTop * zoom);
        const float padB = std::max(0.f, cell.padBottom * zoom);
        const float innerH = std::max(0.f, cellH - padT - padB);

        float py = cellTop + padT;
        if (cell.vAlign == DocVAlign::Middle) py += std::max(0.f, (innerH - lc.contentHeight) * 0.5f);
        else if (cell.vAlign == DocVAlign::Bottom) py += std::max(0.f, innerH - lc.contentHeight);

        const float cellLocalX = localX - (cb.table.colOffsets[lc.col] + padL);
        for (const doc_detail::LaidOutParagraph& lp : lc.paragraphs) {
            if (localY >= py && localY < py + lp.totalHeight) {
                return doc_detail::hitTestParagraphLink(lp, Point{ cellLocalX, localY - py }, outUrl);
            }
            py += lp.totalHeight;
        }
    }
    return false;
}

std::wstring extractSelectedText(const Document& doc, const DocViewState& st) {
    if (!st.hasSelection() || doc.blocks.empty() || st.blocks.size() != doc.blocks.size()) return {};
    const DocPos lo = (st.selAnchor < st.selFocus) ? st.selAnchor : st.selFocus;
    const DocPos hi = (st.selAnchor < st.selFocus) ? st.selFocus : st.selAnchor;
    const size_t endIdx = std::min(hi.blockIndex, doc.blocks.size() - 1u);

    std::wstring out;
    for (size_t i = lo.blockIndex; i <= endIdx; ++i) {
        const CachedBlockLayout& cb = st.blocks[i];
        std::wstring piece;
        if (const auto* para = doc.blocks[i].asParagraph()) {
            const std::wstring lazyPt = cb.measured ? std::wstring{} : doc_detail::extractParagraphPlainText(*para);
            const std::wstring& pt = cb.measured ? cb.para.plainText : lazyPt;
            const size_t s0 = (i == lo.blockIndex) ? std::min(lo.charOffset, pt.size()) : 0u;
            const size_t s1 = (i == hi.blockIndex) ? std::min(hi.charOffset, pt.size()) : pt.size();
            if (s1 > s0) piece = pt.substr(s0, s1 - s0);
        } else if (const auto* tbl = doc.blocks[i].asTable(); tbl && isTableSelected(i, lo, hi)) {
            piece = doc_detail::extractTablePlainText(*tbl);
        }
        if (!piece.empty()) {
            if (!out.empty()) out.push_back(L'\n');
            out += piece;
        }
    }
    return out;
}

void drawDocxCanvas(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const DocxVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.st) return;

    DocViewState& st = *v.st;
    st.lastViewport = box;
    const DocSurfacePalette pal = buildDocPalette(v.paperWhite);

    if (!v.doc || v.doc->empty()) {
        c.fillRect(box, pal.pageBg);
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = Tok::number(Tk::kFontSizeSm);
        paintText(c, v.emptyLabel.empty() ? L"No data" : v.emptyLabel, f, box, pal.textMuted, Align::Center, false, true);
        return;
    }

    const Document& doc = *v.doc;
    ensureDocLayout(doc, st, box.w);

    // 预收敛当前视口惰性排版并同步目标块偏移（避免平滑滚动先以旧偏移收敛停帧）
    auto convergeVisibleLayout = [&]() {
        for (int pass = 0; pass < 6; ++pass) {
            const float prevY = st.scrollY;
            const bool changed = ensureVisibleBlocksMeasured(doc, st, st.scrollY, st.scrollY + box.h);
            if (st.smoothScrolling && st.targetBlockIndex < st.blockTops.size()) {
                const float topPad = st.metrics.wideMode ? 24.f : 12.f;
                const float maxY = std::max(0.f, st.metrics.totalHeight - box.h);
                st.targetScrollY = std::clamp(st.blockTops[st.targetBlockIndex] - topPad, 0.f, maxY);
            }
            clampDocScroll(st, box);
            if (!changed && std::fabs(st.scrollY - prevY) < 0.5f) break;
        }
    };
    convergeVisibleLayout();

    // 推进大纲跳转平滑滚动（指数阻尼，收敛即停零空闲续帧；仅实际位移时才二次收敛可见排版）
    const double nowMs = animationNowMs();
    bool smoothAnim = false;
    bool smoothMoved = false;
    if (st.smoothScrolling) {
        const float prevY = st.scrollY;
        const float diff = st.targetScrollY - st.scrollY;
        if (std::fabs(diff) <= 0.6f) {
            st.scrollY = st.targetScrollY;
            st.smoothScrolling = false;
            st.targetBlockIndex = SIZE_MAX;
            st.smoothLastMs = 0.0;
        } else {
            const float dt = (st.smoothLastMs > 0.0)
                                 ? static_cast<float>(std::clamp(nowMs - st.smoothLastMs, 1.0, 48.0))
                                 : 16.f;
            st.smoothLastMs = nowMs;
            st.scrollY += diff * (1.f - std::exp(-dt / 75.f));
            smoothAnim = true;
        }
        smoothMoved = (std::fabs(st.scrollY - prevY) >= 0.1f);
    }

    if (smoothMoved) {
        clampDocScroll(st, box);
        convergeVisibleLayout();
    }
    if (v.showToolbar && st.cachedPageCount <= 1u) {
        const size_t dispPages = computeDisplayPageCount(doc, st);
        if (dispPages != st.lastDisplayedPageCount) {
            st.lastDisplayedPageCount = dispPages;
            requestCompose();
        }
    }
    const DocLayoutMetrics& m = st.metrics;
    const float cardX = pageOriginX(st, box);
    const float contentX = cardX + m.padLeft;
    const float visTop = st.scrollY;
    const float visBottom = st.scrollY + box.h;

    c.pushClip(box);
    c.fillRect(box, m.wideMode ? pal.backdropBg : pal.pageBg);

    // 1. 宽视口纸张卡片底板、投影与页眉/页脚淡灰摘要（O(log P) 仅绘可见页）
    if (m.wideMode && !st.pages.empty()) {
        const auto pIt = std::upper_bound(
            st.pages.begin(), st.pages.end(), visTop,
            [](float y, const PageCardSpan& p) { return y < p.cardBottom; });
        size_t pageIdx = static_cast<size_t>(pIt - st.pages.begin());
        const size_t totalPages = st.pages.size();
        FontSpec metaFont = Tok::font(Tk::kFontBase);
        metaFont.size = std::clamp(10.5f * m.zoom, 8.f, 16.f);

        for (; pageIdx < totalPages; ++pageIdx) {
            const PageCardSpan& pg = st.pages[pageIdx];
            if (pg.cardTop >= visBottom) break;
            const Rect cardRect{ cardX, box.y + pg.cardTop - st.scrollY,
                                 m.pageWidth, std::max(1.f, pg.cardBottom - pg.cardTop) };
            c.drawShadow(cardRect, 2.f, 14.f, 0.f, 3.f, pal.pageShadow, true);
            c.fillRoundRect(cardRect, 2.f, pal.pageBg);
            c.strokeRoundRect(cardRect, 2.f, pal.pageBorder, 1.f);

            if (!doc.pageSpec.headerSummary.empty()) {
                const Rect hdrR{ contentX, cardRect.y + 10.f * m.zoom,
                                 m.contentWidth, std::max(14.f, m.headerBandH) };
                paintText(c, doc.pageSpec.headerSummary, metaFont, hdrR,
                          pal.textMuted.withAlpha(0.72f), Align::End, false, true);
            }
            if (!doc.pageSpec.footerSummary.empty() || totalPages > 1u) {
                std::wstring foot = doc.pageSpec.footerSummary;
                if (totalPages > 1u) {
                    const std::wstring pgNum = std::to_wstring(pageIdx + 1u) + L" / " + std::to_wstring(totalPages);
                    foot = foot.empty() ? pgNum : (foot + L"  ·  " + pgNum);
                }
                const float fH = std::max(14.f, m.footerBandH > 0.f ? m.footerBandH : 16.f * m.zoom);
                const Rect ftrR{ contentX, cardRect.bottom() - fH - 10.f * m.zoom, m.contentWidth, fH };
                paintText(c, foot, metaFont, ftrR, pal.textMuted.withAlpha(0.72f), Align::Center, false, true);
            }
        }
    }

    // 2. O(log N) 块级虚拟化遍历可见块 + 表格行级虚拟化裁剪
    const doc_detail::InlinePaintStyle inlineStyle = makeInlinePaintStyle(pal, m.zoom);
    const bool hasSel = st.hasSelection();
    const DocPos selLo = hasSel ? ((st.selAnchor < st.selFocus) ? st.selAnchor : st.selFocus) : DocPos{};
    const DocPos selHi = hasSel ? ((st.selAnchor < st.selFocus) ? st.selFocus : st.selAnchor) : DocPos{};
    const float tblMarginY = kTableMarginYDip * m.zoom;

    if (!st.blocks.empty()) {
        const auto it0 = std::upper_bound(st.blockBottoms.begin(), st.blockBottoms.end(), visTop);
        const size_t firstVis = static_cast<size_t>(it0 - st.blockBottoms.begin());
        const size_t blockCount = st.blocks.size();

        for (size_t i = firstVis; i < blockCount; ++i) {
            if (st.blockTops[i] >= visBottom) break;
            const DocBlock& blk = doc.blocks[i];
            const CachedBlockLayout& cb = st.blocks[i];
            const float blockY = box.y + st.blockTops[i] - st.scrollY;

            switch (cb.kind) {
                case BlockKind::Paragraph: {
                    if (const auto* para = blk.asParagraph()) {
                        size_t s0 = 0u;
                        size_t s1 = 0u;
                        if (hasSel && i >= selLo.blockIndex && i <= selHi.blockIndex) {
                            s0 = (i == selLo.blockIndex) ? std::min(selLo.charOffset, cb.para.plainText.size()) : 0u;
                            s1 = (i == selHi.blockIndex) ? std::min(selHi.charOffset, cb.para.plainText.size())
                                                         : cb.para.plainText.size();
                        }
                        doc_detail::paintParagraph(c, *para, cb.para, Point{ contentX, blockY },
                                                   inlineStyle, &st.mediaCache, s0, s1, pal.selFill);
                    }
                    break;
                }
                case BlockKind::Table: {
                    if (const auto* tbl = blk.asTable()) {
                        const float tblX = tableOriginX(blk, cb, contentX, m.contentWidth);
                        const float tblTopDoc = st.blockTops[i] + tblMarginY;
                        const float tblY = box.y + tblTopDoc - st.scrollY;
                        doc_detail::TablePaintOptions tOpt;
                        tOpt.inlineStyle = inlineStyle;
                        tOpt.defaultBorderColor = pal.borderDefault;
                        tOpt.clipTopLocal = visTop - tblTopDoc;
                        tOpt.clipBottomLocal = visBottom - tblTopDoc;
                        doc_detail::paintTable(c, *tbl, cb.table, Point{ tblX, tblY }, tOpt, &st.mediaCache);
                        if (hasSel && isTableSelected(i, selLo, selHi)) {
                            const float selTop = std::max(tblY, box.y);
                            const float selBot = std::min(tblY + cb.table.totalHeight, box.bottom());
                            if (selBot > selTop) {
                                c.fillRect(Rect{ tblX, selTop, cb.table.totalWidth, selBot - selTop },
                                           pal.selFill.withAlpha(0.16f));
                            }
                        }
                    }
                    break;
                }
                case BlockKind::HorizontalRule: {
                    const float ly = snapHalfPx(blockY + cb.height * 0.5f);
                    c.drawLine(Point{ contentX, ly }, Point{ contentX + m.contentWidth, ly }, pal.hrColor, 1.f);
                    break;
                }
                case BlockKind::PageBreak: {
                    if (!m.wideMode) {
                        const float cy = snapHalfPx(blockY + cb.height * 0.5f);
                        c.drawLineDashed(Point{ contentX, cy }, Point{ contentX + m.contentWidth, cy },
                                         pal.hrColor, 1.f, 4.f, 3.f);
                    }
                    break;
                }
            }
        }
    }

    // 3. 叠加式平滑滚动条（常规 4px 透明细条，悬停/拖拽平滑展开至 8px）
    const bool vAnim = st.vBar.advance(nowMs);
    const bool hAnim = st.hBar.advance(nowMs);
    syncDocScrollbars(st, box);
    st.vBar.paint(c, pal.barThumb, true, vAnim);
    st.hBar.paint(c, pal.barThumb, false, hAnim);
    if (smoothAnim) requestPaintFrame();

    c.popClip();
}

}  // namespace el::ui::docx_detail
