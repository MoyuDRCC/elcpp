// DocumentView 内部共享状态、排版缓存结构、自适应表面几何与绘制/交互接口。
#pragma once

#include "code_scrollbar.h"
#include "doc_inline_layout.h"
#include "doc_media_cache.h"
#include "doc_table_paint.h"
#include "el/widgets/docx_viewer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace el::ui::docx_detail {

inline constexpr float kWideViewportThreshold = 540.f;
inline constexpr float kOutlineAutoCollapseWidth = 720.f;
inline constexpr float kOutlineMinContainerWidth = 420.f;
inline constexpr size_t kLazyLayoutBlockThreshold = 500u;
inline constexpr float kMinZoom = 0.5f;
inline constexpr float kMaxZoom = 2.0f;
inline constexpr float kPageGapDip = 18.f;
inline constexpr float kPagePadOuterDip = 20.f;
inline constexpr float kOutlineWidthDip = 210.f;
inline constexpr float kToolbarHeightDip = 36.f;
inline constexpr float kTableMarginYDip = 6.f;

enum class DragMode : uint8_t {
    None = 0,
    SelectText,
    ScrollV,
    ScrollH,
};

struct DocSurfacePalette {
    bool paperWhite = true;
    bool dark = false;
    Color backdropBg;
    Color pageBg;
    Color pageBorder;
    Color pageShadow;
    Color textDefault;
    Color textMuted;
    Color linkColor;
    Color borderDefault;
    Color hrColor;
    Color placeholderBg;
    Color placeholderFg;
    Color selFill;
    Color barThumb;
};

struct PageCardSpan {
    size_t firstBlock = 0;
    size_t endBlock = 0;
    float cardTop = 0.f;
    float cardBottom = 0.f;
    float contentTop = 0.f;
    float contentBottom = 0.f;
};

struct DocLayoutMetrics {
    bool wideMode = true;
    float viewportW = 0.f;
    float zoom = 1.f;
    float pageWidth = 0.f;
    float padLeft = 0.f;
    float padRight = 0.f;
    float padTop = 0.f;
    float padBottom = 0.f;
    float contentWidth = 0.f;
    float headerBandH = 0.f;
    float footerBandH = 0.f;
    float totalWidth = 0.f;
    float totalHeight = 0.f;
};

struct CachedBlockLayout {
    docx::BlockKind kind = docx::BlockKind::Paragraph;
    doc_detail::LaidOutParagraph para;
    doc_detail::LaidOutTable table;
    float height = 0.f;
    bool measured = false;  // 大文档惰性排版标记：false 表示当前为估算高度
};

struct DocPos {
    size_t blockIndex = SIZE_MAX;
    size_t charOffset = 0;

    bool valid() const noexcept { return blockIndex != SIZE_MAX; }
    bool operator==(const DocPos& o) const noexcept {
        return blockIndex == o.blockIndex && charOffset == o.charOffset;
    }
    bool operator<(const DocPos& o) const noexcept {
        return (blockIndex != o.blockIndex) ? (blockIndex < o.blockIndex) : (charOffset < o.charOffset);
    }
};

struct DocViewState {
    std::weak_ptr<const docx::Document> boundDoc;
    bool hasBoundDoc = false;
    size_t cachedParaCount = 0;
    size_t cachedPageCount = 0;
    size_t lastDisplayedPageCount = 0;
    float lastRootWidth = 0.f;
    doc_detail::DocMediaCache mediaCache;
    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;

    float scrollX = 0.f;
    float scrollY = 0.f;
    float zoom = 1.f;
    bool outlineOpen = false;
    bool outlineInitialized = false;
    bool outlineUserExpandedInNarrow = false;
    bool lastDrawerVisible = false;
    size_t activeOutlineIdx = 0;
    Rect lastViewport{};

    // 大纲跳转平滑滚动状态（收敛后立即停止续帧，空闲零开销；记录目标块以适应惰性高度变化）
    bool smoothScrolling = false;
    size_t targetBlockIndex = SIZE_MAX;
    float targetScrollY = 0.f;
    double smoothLastMs = 0.0;

    // 块级惰性排版缓存（随视口宽、缩放倍率与主题字体家族失效重建）
    float cachedLayoutWidth = -1.f;
    float cachedZoom = -1.f;
    std::wstring cachedBaseFontFamily;
    DocLayoutMetrics metrics;
    std::vector<CachedBlockLayout> blocks;
    std::vector<float> blockTops;
    std::vector<float> blockBottoms;
    std::vector<PageCardSpan> pages;

    // 拖选文本与超链接悬停态
    DragMode dragMode = DragMode::None;
    DocPos selAnchor{};
    DocPos selFocus{};
    Point pressWinPos{};
    bool pointerMoved = false;
    std::wstring hoveredLink;
    CursorShape lastCursor = CursorShape::Arrow;

    bool hasSelection() const noexcept {
        return selAnchor.valid() && selFocus.valid() && !(selAnchor == selFocus);
    }

    void clearSelection() noexcept {
        selAnchor = DocPos{};
        selFocus = DocPos{};
    }

    void invalidateLayout() noexcept {
        cachedLayoutWidth = -1.f;
        cachedZoom = -1.f;
        blocks.clear();
        blockTops.clear();
        blockBottoms.clear();
        pages.clear();
    }
};

struct DocxVisual : VisualBase {
    std::shared_ptr<docx::Document> doc;
    std::shared_ptr<DocViewState> st;
    bool paperWhite = true;
    bool showToolbar = true;
    std::wstring emptyLabel;  // Compose 期从 locale() 捕获，供 Paint 期渲染空态
};

DocSurfacePalette buildDocPalette(bool paperWhite);
doc_detail::InlineLayoutConfig makeInlineLayoutConfig(float contentWidth, float zoom) noexcept;
doc_detail::InlinePaintStyle makeInlinePaintStyle(const DocSurfacePalette& pal, float zoom) noexcept;
size_t computeDisplayPageCount(const docx::Document& doc, const DocViewState& st) noexcept;

void ensureDocLayout(const docx::Document& doc, DocViewState& st, float viewportW);
bool ensureBlocksMeasuredRange(const docx::Document& doc, DocViewState& st, size_t firstIdx, size_t endIdx);
bool ensureVisibleBlocksMeasured(const docx::Document& doc, DocViewState& st, float visTop, float visBottom);
void clampDocScroll(DocViewState& st, const Rect& box);
void syncDocScrollbars(DocViewState& st, const Rect& box, float* outMaxX = nullptr, float* outMaxY = nullptr);
void scrollToBlock(const docx::Document& doc, DocViewState& st, size_t blockIndex, bool smooth);
size_t findActiveOutlineIndex(const docx::Document& doc, const DocViewState& st);
float pageOriginX(const DocViewState& st, const Rect& box);
float tableOriginX(const docx::DocBlock& blk, const CachedBlockLayout& cb, float contentX, float contentW);

DocPos hitTestDocPoint(const docx::Document& doc, DocViewState& st, const Rect& box, Point winPos);
bool hitTestDocLink(const docx::Document& doc, DocViewState& st, const Rect& box,
                    Point winPos, std::wstring* outUrl);
std::wstring extractSelectedText(const docx::Document& doc, const DocViewState& st);

void drawDocxCanvas(const void* raw, Canvas& c);

}  // namespace el::ui::docx_detail
