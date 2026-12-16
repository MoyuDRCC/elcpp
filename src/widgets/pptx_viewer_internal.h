// SlideDeckView 内部状态、渲染模式枚举与跨模块共享接口（组件实例级持有，与 Presentation 解耦）。
#pragma once

#include "code_scrollbar.h"
#include "doc_inline_layout.h"
#include "doc_media_cache.h"
#include "doc_table_paint.h"
#include "el/widgets/pptx_viewer.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::ui::pptx_detail {

// 渲染模式：主画布开启阴影、虚线与 autofit 缩字；缩略图跳过阴影与虚线并启用极小字裁剪
enum class SlidePaintMode : uint8_t {
    Main = 0,
    Thumbnail = 1,
};

enum class DragTarget : uint8_t {
    None = 0,
    CanvasVBar,
    CanvasHBar,
    ThumbVBar,
    SelectBox,
    PanCanvas,
};

inline constexpr float kThumbPaneWidth = 168.f;
inline constexpr float kNarrowCollapseWidth = 640.f;
inline constexpr float kMinZoom = 0.5f;
inline constexpr float kMaxZoom = 3.0f;
inline constexpr float kCanvasPad = 24.f;
inline constexpr float kThumbPadX = 12.f;
inline constexpr float kThumbPadY = 10.f;
inline constexpr float kThumbGap = 12.f;
inline constexpr float kThumbNumCol = 20.f;

// 组合 (slideIdx, elemPathHash) 为稳定的 64 位缓存键
inline uint64_t makeAutofitKey(size_t slideIdx, uint64_t elemPathHash) noexcept {
    uint64_t h = 14695981039346656037ull;
    h ^= static_cast<uint64_t>(slideIdx);
    h *= 1099511628211ull;
    h ^= elemPathHash + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

inline uint64_t mixPathHash(uint64_t seed, size_t index) noexcept {
    uint64_t h = seed ^ static_cast<uint64_t>(index + 1u);
    h *= 1099511628211ull;
    return h;
}

struct CachedTextBodyLayout {
    size_t slideIdx = 0;
    std::vector<doc_detail::LaidOutParagraph> paragraphs;
    float totalHeight = 0.f;
};

struct CachedTableLayout {
    size_t slideIdx = 0;
    doc_detail::LaidOutTable laid;
};

// 组件实例级运行态（通过 UseMemo 持有，绝不把 GPU 句柄或缓存挂在 Presentation 上）
struct PptxViewState {
    std::weak_ptr<const pptx::Presentation> boundPres;
    bool hasBoundPres = false;
    std::vector<size_t> visibleSlides;  // 过滤 slide.hidden 后的真实页下标列表
    size_t visiblePos = 0;              // 当前页在 visibleSlides 中的下标

    bool fitMode = true;                // true 表示自动适应主画布视口
    float zoom = 1.f;                   // 手动缩放倍率 [0.5, 3.0]（相对原始逻辑尺寸）
    float scrollX = 0.f;                // 放大态横向偏移（DIP）
    float scrollY = 0.f;                // 放大态纵向偏移（DIP）
    float thumbScrollY = 0.f;           // 左侧缩略图栏纵向滚动偏移

    bool thumbsOpen = true;             // 左侧缩略图栏展开态
    bool thumbsUserToggled = false;     // 记录用户是否手动切换过，防止自动折叠覆盖用户意愿
    bool notesOpen = false;             // 底部演讲者备注栏展开态

    NodeRef canvasNode{};
    Rect lastCanvasViewport{};
    Rect lastThumbViewport{};
    float lastRootWidth = 0.f;
    int lastDisplayedZoomPct = -1;

    detail::CodeScrollBarAxis vBar;
    detail::CodeScrollBarAxis hBar;
    detail::CodeScrollBarAxis thumbVBar;

    doc_detail::DocMediaCache mediaCache;
    std::wstring cachedBaseFontFamily;  // 主题字体变化时自动清空排版缓存
    std::wstring imagePlaceholderLabel; // Compose 期从 locale() 捕获，供 Paint 期使用
    std::wstring objectPlaceholderLabel;
    std::unordered_map<uint64_t, float> autofitCache;  // normAutofit 二分缩字因子缓存
    std::unordered_map<uint64_t, CachedTextBodyLayout> textLayoutCache;  // 文本框排版缓存（主画布与缩略图共享）
    std::unordered_map<uint64_t, CachedTableLayout> tableLayoutCache;    // 表格排版缓存（主画布与缩略图共享）

    int hoveredThumbPos = -1;
    DragTarget dragTarget = DragTarget::None;
    Point panStartPos{};
    float panStartScrollX = 0.f;
    float panStartScrollY = 0.f;

    // 幻灯片逻辑坐标系下的文本框选区域
    bool hasSelection = false;
    Point selStartSlide{};
    Point selEndSlide{};

    Rect selectionSlideRect() const noexcept {
        const float x0 = std::min(selStartSlide.x, selEndSlide.x);
        const float y0 = std::min(selStartSlide.y, selEndSlide.y);
        const float x1 = std::max(selStartSlide.x, selEndSlide.x);
        const float y1 = std::max(selStartSlide.y, selEndSlide.y);
        return Rect{ x0, y0, x1 - x0, y1 - y0 };
    }

    size_t currentRealSlideIndex() const noexcept {
        if (visibleSlides.empty()) return 0u;
        const size_t idx = std::min(visiblePos, visibleSlides.size() - 1u);
        return visibleSlides[idx];
    }
};

struct PptxCanvasVisual : VisualBase {
    std::shared_ptr<pptx::Presentation> pres;
    std::shared_ptr<PptxViewState> st;
    bool allowZoom = true;
    bool showControls = true;
    std::wstring emptyLabel;  // Compose 期从 locale() 捕获
};

struct PptxThumbVisual : VisualBase {
    std::shared_ptr<pptx::Presentation> pres;
    std::shared_ptr<PptxViewState> st;
};

// 纯矢量幻灯片渲染入口（同时服务主画布与左侧缩略图）
void paintSlide(Canvas& c,
                const pptx::Presentation& pres,
                const pptx::Slide& slide,
                size_t slideIdx,
                const Rect& targetRect,
                SlidePaintMode mode,
                PptxViewState& st);

// 提取当前页纯文本；当 filterSlideRect 非空时仅提取与该逻辑矩形相交的文本框/表格文本
std::wstring extractSlidePlainText(const pptx::Slide& slide, const Rect* filterSlideRect = nullptr);

// 计算「适应画布」缩放倍率
float computeFitScale(const pptx::Presentation& pres, const Rect& viewport, float padDip = kCanvasPad) noexcept;

// 计算当前实际渲染倍率与居中后的幻灯片窗口矩形
float effectiveSlideScale(const pptx::Presentation& pres, const PptxViewState& st, const Rect& viewport) noexcept;
void clampCanvasScroll(const pptx::Presentation& pres, PptxViewState& st, const Rect& viewport) noexcept;
Rect computeSlideWindowRect(const pptx::Presentation& pres, const PptxViewState& st, const Rect& viewport) noexcept;

}  // namespace el::ui::pptx_detail
