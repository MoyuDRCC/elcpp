// SlideDeckView 三区交互布局实现：虚拟化纯矢量缩略图栏、高清矢量主画布、缩放平移、键盘翻页、选区复制与演讲者备注。
#include "el/widgets/pptx_viewer.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"
#include "pptx_viewer_internal.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

using namespace pptx_detail;

struct PptxRootVisual : VisualBase {
    std::shared_ptr<PptxViewState> st;
};

bool effectiveThumbsOpen(const PptxViewState& st, bool showThumbnails) noexcept {
    if (!showThumbnails) return false;
    if (!st.thumbsUserToggled && st.lastRootWidth > 1.f && st.lastRootWidth < kNarrowCollapseWidth) {
        return false;
    }
    return st.thumbsOpen;
}

void resetScrollAxis(detail::CodeScrollBarAxis& bar) noexcept {
    bar.resetGeometry();
    bar.setHovered(false);
    bar.setDragging(false);
}

void syncCanvasScrollBars(PptxViewState& st, const Rect& box, float contentW, float contentH) noexcept {
    const bool needV = contentH > box.h + 1.f;
    const bool needH = contentW > box.w + 1.f;
    st.vBar.computeVertical(box, 4.f, needH ? 14.f : 4.f, st.scrollY, contentH, box.h);
    st.hBar.computeHorizontal(box, 4.f, needV ? 14.f : 4.f, needV, st.scrollX, contentW, box.w);
}

void onPptxRootLayout(const VisualBase& base, Size size) {
    const auto& v = static_cast<const PptxRootVisual&>(base);
    if (!v.st || size.w <= 1.f) return;
    const bool wasNarrow = (v.st->lastRootWidth > 1.f && v.st->lastRootWidth < kNarrowCollapseWidth);
    const bool isNarrow = (size.w < kNarrowCollapseWidth);
    v.st->lastRootWidth = size.w;
    // 跨越窄宽阈值时仅触发重组由派生状态折叠/恢复，不破坏用户偏好的 thumbsOpen
    if (!v.st->thumbsUserToggled && v.st->thumbsOpen && (wasNarrow != isNarrow)) {
        requestCompose();
    }
}

// 主画布布局完成时同步完整视口矩形并收敛底部缩放百分比显示（showControls 关闭时不触发重排）
void onPptxCanvasLayout(const VisualBase& base, Size size) {
    const auto& v = static_cast<const PptxCanvasVisual&>(base);
    if (!v.st || size.w <= 1.f || size.h <= 1.f) return;
    Rect box = base.bounds;
    if (box.w <= 0.f && box.h <= 0.f) {
        box.x = v.st->lastCanvasViewport.x;
        box.y = v.st->lastCanvasViewport.y;
    }
    box.w = size.w;
    box.h = size.h;
    v.st->lastCanvasViewport = box;
    if (v.showControls && v.pres && v.st->fitMode) {
        const float eff = effectiveSlideScale(*v.pres, *v.st, v.st->lastCanvasViewport);
        const int pct = static_cast<int>(std::lround(eff * 100.f));
        if (pct != v.st->lastDisplayedZoomPct) {
            requestCompose();
        }
    }
}

void rebuildVisibleSlides(const pptx::Presentation& pres, PptxViewState& st) {
    st.visibleSlides.clear();
    st.visibleSlides.reserve(pres.slides.size());
    for (size_t i = 0u; i < pres.slides.size(); ++i) {
        if (!pres.slides[i].hidden) st.visibleSlides.push_back(i);
    }
    if (st.visibleSlides.empty() && !pres.slides.empty()) {
        for (size_t i = 0u; i < pres.slides.size(); ++i) st.visibleSlides.push_back(i);
    }
}

struct ThumbMetrics {
    float cardW = 118.f, cardH = 66.f, stride = 78.f, contentH = 0.f;
};

ThumbMetrics computeThumbMetrics(const pptx::Presentation& pres, size_t count) noexcept {
    ThumbMetrics m;
    const float slideW = (pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f;
    const float slideH = (pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f;
    m.cardW = std::max(64.f, kThumbPaneWidth - kThumbPadX * 2.f - kThumbNumCol - 6.f);
    m.cardH = std::clamp(m.cardW * (slideH / slideW), 44.f, 108.f);
    m.stride = m.cardH + kThumbGap;
    m.contentH = (count == 0u) ? 0.f
                               : (kThumbPadY * 2.f + static_cast<float>(count) * m.cardH +
                                  static_cast<float>(count - 1u) * kThumbGap);
    return m;
}

void clampThumbScroll(const pptx::Presentation& pres, PptxViewState& st, float viewH) noexcept {
    const ThumbMetrics m = computeThumbMetrics(pres, st.visibleSlides.size());
    st.thumbScrollY = std::clamp(st.thumbScrollY, 0.f, std::max(0.f, m.contentH - viewH));
}

void ensureThumbVisible(const pptx::Presentation& pres, PptxViewState& st) noexcept {
    if (st.lastThumbViewport.h <= 16.f || st.visibleSlides.empty()) return;
    const ThumbMetrics m = computeThumbMetrics(pres, st.visibleSlides.size());
    const float top = kThumbPadY + static_cast<float>(st.visiblePos) * m.stride;
    const float bottom = top + m.cardH;
    if (top < st.thumbScrollY + kThumbPadY) {
        st.thumbScrollY = std::max(0.f, top - kThumbPadY);
    } else if (bottom > st.thumbScrollY + st.lastThumbViewport.h - kThumbPadY) {
        st.thumbScrollY = bottom - st.lastThumbViewport.h + kThumbPadY;
    }
    clampThumbScroll(pres, st, st.lastThumbViewport.h);
}

void navigateToVisiblePos(const std::shared_ptr<pptx::Presentation>& pres,
                          const std::shared_ptr<PptxViewState>& st,
                          const State<uint64_t>& uiRev,
                          const SlideDeckViewProps& props,
                          size_t nextPos) {
    if (!pres || st->visibleSlides.empty()) return;
    const size_t clamped = std::min(nextPos, st->visibleSlides.size() - 1u);
    if (clamped == st->visiblePos) return;
    st->visiblePos = clamped;
    st->hasSelection = false;
    st->scrollX = 0.f;
    st->scrollY = 0.f;
    ensureThumbVisible(*pres, *st);
    uiRev.set(uiRev.peek() + 1u);
    if (props.onSlideChange) props.onSlideChange(st->currentRealSlideIndex());
}

// 以窗口坐标 anchorWin 为缩放锚点等比调整滚动偏移，避免放大时画面跳回左上角
void applyCanvasZoom(const pptx::Presentation& pres, PptxViewState& st, float nextZoom,
                     const Rect& viewport, Point anchorWin, const State<uint64_t>& uiRev) {
    const float clampedNext = std::clamp(nextZoom, kMinZoom, kMaxZoom);
    if (!viewport.empty()) {
        const float oldScale = std::max(0.05f, effectiveSlideScale(pres, st, viewport));
        const Rect oldSlideRect = computeSlideWindowRect(pres, st, viewport);
        const float slidePtX = (anchorWin.x - oldSlideRect.x) / oldScale;
        const float slidePtY = (anchorWin.y - oldSlideRect.y) / oldScale;
        st.fitMode = false;
        st.zoom = clampedNext;
        st.scrollX = viewport.x + kCanvasPad + slidePtX * st.zoom - anchorWin.x;
        st.scrollY = viewport.y + kCanvasPad + slidePtY * st.zoom - anchorWin.y;
        clampCanvasScroll(pres, st, viewport);
    } else {
        st.fitMode = false;
        st.zoom = clampedNext;
    }
    uiRev.set(uiRev.peek() + 1u);
}

// 左侧虚拟化纯矢量缩略图栏绘制（仅直绘当前可见的 6–8 张缩略图）
void drawThumbPane(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PptxThumbVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.st || !v.pres) return;
    auto& st = *v.st;
    const auto& pres = *v.pres;
    st.lastThumbViewport = box;

    const bool dark = Theme::current().dark();
    const Color primary = Tok::color(Tk::kColorPrimary);
    const Color textSec = Tok::color(Tk::kColorTextSecondary);
    c.fillRect(box, dark ? Color(0xFF151821u) : Color(0xFFF3F5F9u));
    c.drawLine(Point{ box.right() - 0.5f, box.y }, Point{ box.right() - 0.5f, box.bottom() },
               Tok::color(Tk::kColorBorderLight), 1.f);

    const size_t count = st.visibleSlides.size();
    if (count == 0u) return;
    const ThumbMetrics m = computeThumbMetrics(pres, count);
    clampThumbScroll(pres, st, box.h);

    const size_t firstIdx = static_cast<size_t>(std::max(
        0, static_cast<int>(std::floor(std::max(0.f, st.thumbScrollY - kThumbPadY) / m.stride))));
    const size_t lastIdx = std::min(
        count - 1u,
        static_cast<size_t>(std::max(0, static_cast<int>(std::ceil((st.thumbScrollY + box.h) / m.stride)))));

    FontSpec numFont = Tok::font(Tk::kFontMono);
    numFont.size = 11.f;

    c.pushClip(box);
    for (size_t pos = firstIdx; pos <= lastIdx; ++pos) {
        const float itemY = box.y + kThumbPadY + static_cast<float>(pos) * m.stride - st.thumbScrollY;
        const Rect cardRect{ box.x + kThumbPadX + kThumbNumCol, itemY, m.cardW, m.cardH };
        if (cardRect.bottom() < box.y - 8.f || cardRect.y > box.bottom() + 8.f) continue;

        const bool isCurrent = (pos == st.visiblePos);
        const bool isHovered = (static_cast<int>(pos) == st.hoveredThumbPos);
        numFont.weight = isCurrent ? 700 : 400;
        paintText(c, std::to_wstring(pos + 1u), numFont, Rect{ box.x + 4.f, itemY, kThumbNumCol + 4.f, m.cardH },
                  isCurrent ? primary : textSec, Align::Center, false, false);

        if (isCurrent) c.fillRoundRect(cardRect.inset(-3.f), 5.f, primary.withAlpha(0.14f));
        const size_t realIdx = st.visibleSlides[pos];
        if (realIdx < pres.slides.size()) {
            paintSlide(c, pres, pres.slides[realIdx], realIdx, cardRect, SlidePaintMode::Thumbnail, st);
        }
        const Color strokeCol = isCurrent ? primary
                                          : (isHovered ? primary.withAlpha(0.55f)
                                                       : (dark ? Color(0x2AFFFFFFu) : Color(0x22000000u)));
        c.strokeRoundRect(cardRect, 2.f, strokeCol, isCurrent ? 2.f : (isHovered ? 1.25f : 1.f));
    }

    const bool anim = st.thumbVBar.advance(animationNowMs());
    st.thumbVBar.computeVertical(box, 4.f, 4.f, st.thumbScrollY, m.contentH, box.h);
    st.thumbVBar.paint(c, dark ? Color(0xFFE2E8F0u) : Color(0xFF334155u), true, anim);
    c.popClip();
}

bool handleThumbEvent(Event& e, const std::shared_ptr<pptx::Presentation>& pres,
                      const std::shared_ptr<PptxViewState>& st, const State<uint64_t>& uiRev,
                      const SlideDeckViewProps& props) {
    if (!pres || st->visibleSlides.empty()) return false;
    const Rect box = e.bounds;
    const Point pos = e.layoutPos();
    const ThumbMetrics m = computeThumbMetrics(*pres, st->visibleSlides.size());
    const float maxScroll = std::max(0.f, m.contentH - box.h);

    auto hitThumbPos = [&](Point pt) -> int {
        if (!box.contains(pt)) return -1;
        const float relY = (pt.y - box.y) + st->thumbScrollY - kThumbPadY;
        if (relY < 0.f) return -1;
        const int idx = static_cast<int>(relY / m.stride);
        if (idx < 0 || static_cast<size_t>(idx) >= st->visibleSlides.size()) return -1;
        return (relY - static_cast<float>(idx) * m.stride <= m.cardH + 2.f) ? idx : -1;
    };

    auto stopEvent = [&]() -> bool { e.stop(); return true; };
    auto stopRedraw = [&]() -> bool { requestRedraw(); return stopEvent(); };

    if (e.type == EventType::Wheel) {
        if (maxScroll <= 0.f) return false;
        const float step = (platformOrNull() ? platformOrNull()->wheelStepDip() : 96.f) * 0.7f;
        st->thumbScrollY = std::clamp(st->thumbScrollY - e.wheel * step, 0.f, maxScroll);
        return stopRedraw();
    }
    if (e.type == EventType::PointerDown && e.button == 0) {
        st->thumbVBar.computeVertical(box, 4.f, 4.f, st->thumbScrollY, m.contentH, box.h);
        if (st->thumbVBar.beginPress(pos, true, box, st->thumbScrollY, maxScroll, true, box.h * 0.8f)) {
            st->dragTarget = st->thumbVBar.dragging ? DragTarget::ThumbVBar : DragTarget::None;
            return stopRedraw();
        }
        const int hit = hitThumbPos(pos);
        if (hit >= 0) {
            navigateToVisiblePos(pres, st, uiRev, props, static_cast<size_t>(hit));
            return stopEvent();
        }
        return false;
    }
    if (e.type == EventType::PointerMove) {
        if (st->dragTarget == DragTarget::ThumbVBar) {
            if (st->thumbVBar.updateDrag(pos, true, std::max(1.f, box.h - 8.f), st->thumbScrollY, maxScroll)) {
                requestRedraw();
            }
            return stopEvent();
        }
        const bool barHov = st->thumbVBar.active() && st->thumbVBar.trackRect.contains(pos);
        const bool barChanged = st->thumbVBar.setHovered(barHov);
        const int nextHov = barHov ? -1 : hitThumbPos(pos);
        const bool itemChanged = (nextHov != st->hoveredThumbPos);
        st->hoveredThumbPos = nextHov;
        if (Window* w = currentWindow()) {
            w->setCursor((barHov || nextHov >= 0) ? CursorShape::Hand : CursorShape::Arrow);
        }
        if (barChanged || itemChanged) requestRedraw();
        return false;
    }
    if (e.type == EventType::PointerUp && st->dragTarget == DragTarget::ThumbVBar) {
        const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
        st->thumbVBar.setDragging(false);
        st->thumbVBar.setHovered(!canceled && st->thumbVBar.active() && st->thumbVBar.trackRect.contains(pos));
        st->dragTarget = DragTarget::None;
        return stopRedraw();
    }
    if (e.type == EventType::PointerLeave) {
        const bool dirtyBar = st->thumbVBar.setHovered(false);
        const bool dirtyItem = (st->hoveredThumbPos != -1);
        st->hoveredThumbPos = -1;
        if (dirtyBar || dirtyItem) requestRedraw();
    }
    return false;
}

// 中部高清矢量主画布绘制
void drawMainCanvas(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const PptxCanvasVisual*>(raw);
    const Rect box = v.bounds;
    if (box.empty() || !v.st) return;
    auto& st = *v.st;
    st.lastCanvasViewport = box;

    const bool dark = Theme::current().dark();
    c.fillRect(box, dark ? Color(0xFF181B22u) : Color(0xFFE7EBF2u));
    if (!v.pres || st.visibleSlides.empty()) {
        FontSpec f = Tok::font(Tk::kFontBase);
        const std::wstring& emptyTxt = v.emptyLabel.empty() ? std::wstring(L"暂无可展示的幻灯片") : v.emptyLabel;
        paintText(c, emptyTxt, f, box, Tok::color(Tk::kColorTextSecondary), Align::Center, false, true);
        return;
    }

    const auto& pres = *v.pres;
    clampCanvasScroll(pres, st, box);
    const Rect slideRect = computeSlideWindowRect(pres, st, box);
    const size_t realIdx = st.currentRealSlideIndex();

    c.pushClip(box);
    if (realIdx < pres.slides.size()) {
        c.drawShadow(slideRect, 2.f, 20.f, 0.f, 4.f, dark ? Color(0x52000000u) : Color(0x1C000000u), true);
        paintSlide(c, pres, pres.slides[realIdx], realIdx, slideRect, SlidePaintMode::Main, st);
        c.strokeRoundRect(slideRect, 1.f, dark ? Color(0x22FFFFFFu) : Color(0x18000000u), 1.f);
    }

    if (st.dragTarget == DragTarget::SelectBox || st.hasSelection) {
        const Rect selSlide = st.selectionSlideRect();
        if (selSlide.w > 2.f || selSlide.h > 2.f) {
            const float scale = effectiveSlideScale(pres, st, box);
            const Rect selWin{ slideRect.x + selSlide.x * scale, slideRect.y + selSlide.y * scale,
                               selSlide.w * scale, selSlide.h * scale };
            const Color primary = Tok::color(Tk::kColorPrimary);
            c.fillRect(selWin, primary.withAlpha(0.12f));
            c.strokeRoundRectDashed(selWin, Corners(2.f), primary.withAlpha(0.85f), 1.f, 4.f, 3.f);
        }
    }

    const float scale = effectiveSlideScale(pres, st, box);
    const float contentW = ((pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f) * scale + kCanvasPad * 2.f;
    const float contentH = ((pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f) * scale + kCanvasPad * 2.f;
    const double nowMs = animationNowMs();
    const bool animV = st.vBar.advance(nowMs);
    const bool animH = st.hBar.advance(nowMs);
    const Color barBase = dark ? Color(0xFFE2E8F0u) : Color(0xFF334155u);
    syncCanvasScrollBars(st, box, contentW, contentH);
    st.vBar.paint(c, barBase, true, animV);
    st.hBar.paint(c, barBase, false, animH);
    c.popClip();
}

Point winToSlidePoint(const pptx::Presentation& pres, const PptxViewState& st, const Rect& viewport,
                      Point winPos) noexcept {
    const Rect slideRect = computeSlideWindowRect(pres, st, viewport);
    const float scale = std::max(0.05f, effectiveSlideScale(pres, st, viewport));
    const float slideW = (pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f;
    const float slideH = (pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f;
    return Point{ std::clamp((winPos.x - slideRect.x) / scale, 0.f, slideW),
                  std::clamp((winPos.y - slideRect.y) / scale, 0.f, slideH) };
}

bool handleCanvasEvent(Event& e, const std::shared_ptr<pptx::Presentation>& pres,
                       const std::shared_ptr<PptxViewState>& st, const State<uint64_t>& uiRev,
                       const SlideDeckViewProps& props) {
    if (!pres || st->visibleSlides.empty()) return false;
    const Rect box = e.bounds;
    // 统一转到与 e.bounds 同坐标系的布局坐标，避免 DockSpace translate 祖先导致滚动条/框选/缩放锚点偏移
    const Point pos = e.layoutPos();
    if (!box.empty()) st->lastCanvasViewport = box;
    const float scale = effectiveSlideScale(*pres, *st, box);
    const float contentW = ((pres->slideWidthDip > 1.f) ? pres->slideWidthDip : 960.f) * scale + kCanvasPad * 2.f;
    const float contentH = ((pres->slideHeightDip > 1.f) ? pres->slideHeightDip : 540.f) * scale + kCanvasPad * 2.f;
    const float maxScrollX = std::max(0.f, contentW - box.w);
    const float maxScrollY = std::max(0.f, contentH - box.h);
    auto stopEvent = [&]() -> bool { e.stop(); return true; };
    auto stopRedraw = [&]() -> bool { requestRedraw(); return stopEvent(); };
    auto beginPan = [&]() {
        st->dragTarget = DragTarget::PanCanvas;
        st->panStartPos = pos;
        st->panStartScrollX = st->scrollX;
        st->panStartScrollY = st->scrollY;
    };

    switch (e.type) {
        case EventType::Wheel: {
            if (props.allowZoom && e.ctrl) {
                const float cur = effectiveSlideScale(*pres, *st, box);
                applyCanvasZoom(*pres, *st, cur * (e.wheel > 0.f ? 1.12f : 1.f / 1.12f), box, pos, uiRev);
                return stopEvent();
            }
            const float step = (platformOrNull() ? platformOrNull()->wheelStepDip() : 96.f) * 0.75f;
            if ((e.shift || std::fabs(e.wheelX) > 1e-3f) && maxScrollX > 1.f) {
                const float delta = e.shift ? (-e.wheel * step) : (e.wheelX * step);
                st->scrollX = std::clamp(st->scrollX + delta, 0.f, maxScrollX);
                return stopRedraw();
            }
            if (maxScrollY > 1.f) {
                st->scrollY = std::clamp(st->scrollY - e.wheel * step, 0.f, maxScrollY);
                return stopRedraw();
            }
            // 仅横向溢出时滚轮驱动横向平移，避免误触发上下翻页
            if (maxScrollX > 1.f) {
                st->scrollX = std::clamp(st->scrollX - e.wheel * step, 0.f, maxScrollX);
                return stopRedraw();
            }
            if (e.wheel > 0.f && st->visiblePos > 0u) {
                navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos - 1u);
                return stopEvent();
            }
            if (e.wheel < 0.f && st->visiblePos + 1u < st->visibleSlides.size()) {
                navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos + 1u);
                return stopEvent();
            }
            return false;
        }
        case EventType::PointerDown: {
            if (e.button == 0) {
                syncCanvasScrollBars(*st, box, contentW, contentH);
                if (st->vBar.beginPress(pos, true, box, st->scrollY, maxScrollY, true, box.h * 0.8f)) {
                    st->dragTarget = st->vBar.dragging ? DragTarget::CanvasVBar : DragTarget::None;
                    return stopRedraw();
                }
                if (st->hBar.beginPress(pos, false, box, st->scrollX, maxScrollX, true, box.w * 0.8f)) {
                    st->dragTarget = st->hBar.dragging ? DragTarget::CanvasHBar : DragTarget::None;
                    return stopRedraw();
                }
                if (computeSlideWindowRect(*pres, *st, box).contains(pos)) {
                    if (e.alt && (maxScrollX > 1.f || maxScrollY > 1.f)) {
                        beginPan();
                    } else {
                        st->selStartSlide = st->selEndSlide = winToSlidePoint(*pres, *st, box, pos);
                        st->hasSelection = false;
                        st->dragTarget = DragTarget::SelectBox;
                    }
                    return stopRedraw();
                }
                if (st->hasSelection) {
                    st->hasSelection = false;
                    return stopRedraw();
                }
                return stopEvent();
            }
            if (e.button == 2 && (maxScrollX > 1.f || maxScrollY > 1.f)) {
                beginPan();
                return stopEvent();
            }
            return false;
        }
        case EventType::PointerMove: {
            if (st->dragTarget == DragTarget::CanvasVBar) {
                const float len = std::max(1.f, box.h - (maxScrollX > 1.f ? 18.f : 8.f));
                if (st->vBar.updateDrag(pos, true, len, st->scrollY, maxScrollY)) requestRedraw();
                return stopEvent();
            }
            if (st->dragTarget == DragTarget::CanvasHBar) {
                const float len = std::max(1.f, box.w - (maxScrollY > 1.f ? 18.f : 8.f));
                if (st->hBar.updateDrag(pos, false, len, st->scrollX, maxScrollX)) requestRedraw();
                return stopEvent();
            }
            if (st->dragTarget == DragTarget::PanCanvas) {
                st->scrollX = std::clamp(st->panStartScrollX - (pos.x - st->panStartPos.x), 0.f, maxScrollX);
                st->scrollY = std::clamp(st->panStartScrollY - (pos.y - st->panStartPos.y), 0.f, maxScrollY);
                return stopRedraw();
            }
            if (st->dragTarget == DragTarget::SelectBox) {
                st->selEndSlide = winToSlidePoint(*pres, *st, box, pos);
                return stopRedraw();
            }
            const bool vHov = st->vBar.active() && st->vBar.trackRect.contains(pos);
            const bool hHov = !vHov && st->hBar.active() && st->hBar.trackRect.contains(pos);
            const bool dirtyV = st->vBar.setHovered(vHov);
            const bool dirtyH = st->hBar.setHovered(hHov);
            if (Window* w = currentWindow()) w->setCursor((vHov || hHov) ? CursorShape::Hand : CursorShape::Arrow);
            if (dirtyV || dirtyH) requestRedraw();
            return false;
        }
        case EventType::PointerUp: {
            if (st->dragTarget == DragTarget::None) return false;
            const bool canceled = (e.windowPos.x < -1e5f || e.windowPos.y < -1e5f);
            if (st->dragTarget == DragTarget::CanvasVBar) {
                st->vBar.setDragging(false);
                st->vBar.setHovered(!canceled && st->vBar.active() && st->vBar.trackRect.contains(pos));
            } else if (st->dragTarget == DragTarget::CanvasHBar) {
                st->hBar.setDragging(false);
                st->hBar.setHovered(!canceled && st->hBar.active() && st->hBar.trackRect.contains(pos));
            } else if (st->dragTarget == DragTarget::SelectBox) {
                // 窗口失焦时 input.cpp 会合成 {-1e6, -1e6} 的取消事件，直接取消选框而非钳制到 (0,0)
                if (canceled) {
                    st->hasSelection = false;
                } else {
                    st->selEndSlide = winToSlidePoint(*pres, *st, box, pos);
                    const Rect sel = st->selectionSlideRect();
                    st->hasSelection = (sel.w >= 4.f || sel.h >= 4.f);
                }
            }
            st->dragTarget = DragTarget::None;
            return stopRedraw();
        }
        case EventType::PointerLeave: {
            const bool dirtyV = st->vBar.setHovered(false);
            const bool dirtyH = st->hBar.setHovered(false);
            if (dirtyV || dirtyH) requestRedraw();
            return false;
        }
        case EventType::KeyDown: {
            if (e.ctrl && e.vk == Key::kA) {
                const float sw = (pres->slideWidthDip > 1.f) ? pres->slideWidthDip : 960.f;
                const float sh = (pres->slideHeightDip > 1.f) ? pres->slideHeightDip : 540.f;
                st->selStartSlide = Point{ 0.f, 0.f };
                st->selEndSlide = Point{ sw, sh };
                st->hasSelection = true;
                return stopRedraw();
            }
            if (e.ctrl && e.vk == Key::kC) {
                const size_t realIdx = st->currentRealSlideIndex();
                if (realIdx < pres->slides.size()) {
                    const auto& slide = pres->slides[realIdx];
                    const Rect sel = st->selectionSlideRect();
                    // 仅在无框选时复制整页；用户拉出空选框时不再静默回退复制整页
                    const std::wstring copied =
                        st->hasSelection ? extractSlidePlainText(slide, &sel) : extractSlidePlainText(slide, nullptr);
                    if (!copied.empty()) {
                        if (Platform* plat = platformOrNull()) plat->setClipboardText(copied);
                    }
                }
                return stopEvent();
            }
            if (e.ctrl && props.allowZoom) {
                if (e.vk == Key::k0 || e.vk == 0x60) {
                    st->fitMode = true;
                    st->scrollX = st->scrollY = 0.f;
                    uiRev.set(uiRev.peek() + 1u);
                    return stopEvent();
                }
                if (e.vk == Key::kPlus || e.vk == 0x6B || e.vk == Key::kMinus || e.vk == 0x6D) {
                    const float cur = effectiveSlideScale(*pres, *st, box);
                    const bool zoomIn = (e.vk == Key::kPlus || e.vk == 0x6B);
                    applyCanvasZoom(*pres, *st, zoomIn ? cur * 1.15f : cur / 1.15f, box, box.center(), uiRev);
                    return stopEvent();
                }
            }
            if (e.vk == Key::kUp || e.vk == Key::kLeft || e.vk == Key::kPageUp) {
                if (st->visiblePos > 0u) navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos - 1u);
                return stopEvent();
            }
            if (e.vk == Key::kDown || e.vk == Key::kRight || e.vk == Key::kPageDown || e.vk == Key::kSpace) {
                if (st->visiblePos + 1u < st->visibleSlides.size()) {
                    navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos + 1u);
                }
                return stopEvent();
            }
            if (e.vk == Key::kHome) {
                navigateToVisiblePos(pres, st, uiRev, props, 0u);
                return stopEvent();
            }
            if (e.vk == Key::kEnd) {
                navigateToVisiblePos(pres, st, uiRev, props, st->visibleSlides.size() - 1u);
                return stopEvent();
            }
            if (e.vk == Key::kEscape && st->hasSelection) {
                st->hasSelection = false;
                return stopRedraw();
            }
            return false;
        }
        default:
            return false;
    }
}

void syncPresentationState(PptxViewState& st, const std::shared_ptr<pptx::Presentation>& pres, bool showThumbnails) {
    if ((st.boundPres.lock().get() != pres.get()) || (st.hasBoundPres && !pres)) {
        // 演示文稿切换或清空：安全重置弱引用、媒体句柄缓存、autofit/排版缓存与可见页索引
        st.boundPres = pres;
        st.hasBoundPres = (pres != nullptr);
        st.mediaCache.bindMedia(pres ? pres->media : nullptr);
        st.autofitCache.clear();
        st.textLayoutCache.clear();
        st.tableLayoutCache.clear();
        st.lastDisplayedZoomPct = -1;
        st.visiblePos = 0u;
        st.fitMode = true;
        st.zoom = 1.f;
        st.scrollX = st.scrollY = st.thumbScrollY = 0.f;
        resetScrollAxis(st.vBar);
        resetScrollAxis(st.hBar);
        resetScrollAxis(st.thumbVBar);
        st.hasSelection = false;
        st.dragTarget = DragTarget::None;
        st.hoveredThumbPos = -1;
        st.notesOpen = false;
        st.thumbsUserToggled = false;
        st.thumbsOpen = showThumbnails;
        if (pres) rebuildVisibleSlides(*pres, st);
        else st.visibleSlides.clear();
    } else if (pres) {
        st.mediaCache.bindMedia(pres->media);
        if (st.visibleSlides.empty() && !pres->slides.empty()) rebuildVisibleSlides(*pres, st);
        if (!st.visibleSlides.empty() && st.visiblePos >= st.visibleSlides.size()) {
            st.visiblePos = st.visibleSlides.size() - 1u;
        }
    }
}

}  // namespace

void SlideDeckView(const SlideDeckViewProps& props, Modifier m) {
    auto st = UseMemo<std::shared_ptr<PptxViewState>>(1, [&] {
        auto s = std::make_shared<PptxViewState>();
        s->thumbsOpen = props.showThumbnails;
        return s;
    });
    UseEffectCleanup(0, [weak = std::weak_ptr<PptxViewState>(st)] {
        return [weak] {
            if (auto s = weak.lock()) s->mediaCache.clear();
        };
    });

    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();

    const auto pres = props.presentation;
    syncPresentationState(*st, pres, props.showThumbnails);

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModBorder)) rootMod.border(Tok::color(Tk::kColorBorderBase), 1.f);
    if (!(rootMod.set & kModRadius)) rootMod.radius(Tok::number(Tk::kRadiusMd));
    rootMod.clipContent();

    const bool dark = Theme::current().dark();
    const Locale& loc = locale();
    st->imagePlaceholderLabel = loc.slideImagePlaceholder;
    st->objectPlaceholderLabel = loc.slideObjectPlaceholder;
    const size_t visibleCount = st->visibleSlides.size();
    const size_t realIdx = st->currentRealSlideIndex();
    const bool effectiveThumbs = effectiveThumbsOpen(*st, props.showThumbnails);
    const std::wstring curNotes =
        (pres && visibleCount > 0u && realIdx < pres->slides.size()) ? pres->slides[realIdx].notesText : std::wstring{};

    auto rootVis = std::make_shared<PptxRootVisual>();
    rootVis->st = st;
    EmitSpec rootSpec;
    rootSpec.kind = ComponentKind::PptxViewer;
    rootSpec.visual = rootVis;
    rootSpec.layout = LayoutKind::Column;
    rootSpec.onLayout = onPptxRootLayout;

    Emit(rootSpec, std::move(rootMod), [&] {
        // 1. 主体区：左侧纯矢量虚拟缩略图栏 + 中部高清矢量主画布
        Row(Mod().growWeight(1.f).fillMaxWidth(), [&] {
            if (effectiveThumbs && pres && visibleCount > 0u) {
                auto thumbVis = std::make_shared<PptxThumbVisual>();
                thumbVis->pres = pres;
                thumbVis->st = st;
                EmitSpec thumbSpec;
                thumbSpec.kind = ComponentKind::PptxViewer;
                thumbSpec.visual = thumbVis;
                thumbSpec.draw = drawThumbPane;
                thumbSpec.onEvent = [pres, st, uiRev, props](Event& e) -> bool {
                    return handleThumbEvent(e, pres, st, uiRev, props);
                };
                Emit(thumbSpec, Mod().fixedWidth(kThumbPaneWidth).fillMaxHeight().clipContent());
            }

            auto canvasVis = std::make_shared<PptxCanvasVisual>();
            canvasVis->pres = pres;
            canvasVis->st = st;
            canvasVis->allowZoom = props.allowZoom;
            canvasVis->showControls = props.showControls;
            canvasVis->emptyLabel = loc.slideEmpty;
            EmitSpec canvasSpec;
            canvasSpec.kind = ComponentKind::PptxViewer;
            canvasSpec.visual = canvasVis;
            canvasSpec.draw = drawMainCanvas;
            canvasSpec.onLayout = onPptxCanvasLayout;
            canvasSpec.focusable = true;
            canvasSpec.customFocusRing = true;
            canvasSpec.captureKeys = true;
            canvasSpec.onEvent = [pres, st, uiRev, props](Event& e) -> bool {
                return handleCanvasEvent(e, pres, st, uiRev, props);
            };
            st->canvasNode = Emit(canvasSpec, Mod().growWeight(1.f).fillMaxHeight().clipContent());
        });

        // 2. 可折叠演讲者备注面板
        if (props.showNotes && st->notesOpen && !curNotes.empty()) {
            Column(Mod().fillMaxWidth().fixedHeight(96.f)
                       .background(dark ? Color(0xFF141720u) : Color(0xFFFAFBFDu))
                       .border(Tok::color(Tk::kColorBorderLight), 1.f)
                       .padding(Edges{ 12.f, 8.f, 12.f, 8.f }).gapSize(4.f),
                   [&] {
                       FontSpec hdrFont = Tok::font(Tk::kFontBase);
                       hdrFont.size = Tok::number(Tk::kFontSizeXs);
                       hdrFont.weight = 600;
                       Text(TextProps{ .content = loc.slideNotesTitle, .color = Tk::kColorTextSecondary, .wrap = false, .fontSpec = &hdrFont });
                       ScrollProps sp;
                       sp.axis = Orientation::Vertical;
                       Scroll(sp, Mod().growWeight(1.f).fillMaxWidth(), [&] {
                           FontSpec bodyFont = Tok::font(Tk::kFontBase);
                           bodyFont.size = Tok::number(Tk::kFontSizeSm);
                           Text(TextProps{ .content = curNotes, .color = Tk::kColorTextPrimary,
                                           .wrap = true, .fontSpec = &bodyFont, .selectable = true },
                                Mod().fillMaxWidth());
                       });
                   });
        }

        // 3. 底部控制条：缩略图开关、页码导航、备注开关与适应画布/缩放百分比
        if (props.showControls) {
            const bool hasViewport = !st->lastCanvasViewport.empty();
            const float effScale = (pres && hasViewport)
                                       ? effectiveSlideScale(*pres, *st, st->lastCanvasViewport)
                                       : (st->fitMode ? 1.f : st->zoom);
            const int zoomPct = static_cast<int>(std::lround(effScale * 100.f));
            // 首次布局完成前 fitMode 保持 -1 与占位文案，避免首帧闪烁「适应 100%」后跳变
            st->lastDisplayedZoomPct = (st->fitMode && !hasViewport) ? -1 : zoomPct;
            const std::wstring pageLabel =
                (visibleCount > 0u)
                    ? localeFormat(loc.pageInfo, { std::to_wstring(st->visiblePos + 1u), std::to_wstring(visibleCount) })
                    : L"0 / 0";

            Row(Mod().fillMaxWidth().fixedHeight(36.f)
                    .background(dark ? Color(0xFF151822u) : Color(0xFFF6F8FCu))
                    .border(Tok::color(Tk::kColorBorderLight), 1.f)
                    .padding(Edges{ 10.f, 0.f, 10.f, 0.f }).alignItems(Align::Center).gapSize(6.f),
                [&] {
                    if (props.showThumbnails) {
                        Button(ButtonProps{
                            .label = loc.slideThumbnails,
                            .type = effectiveThumbs ? ButtonType::Primary : ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [st, uiRev, showThumbs = props.showThumbnails] {
                                const bool cur = effectiveThumbsOpen(*st, showThumbs);
                                st->thumbsUserToggled = true;
                                st->thumbsOpen = !cur;
                                uiRev.set(uiRev.peek() + 1u);
                            },
                            .plain = effectiveThumbs,
                        });
                    }
                    Button(ButtonProps{
                        .label = loc.prevPage, .type = ButtonType::Text, .size = ControlSize::Sm,
                        .disabled = (!pres || visibleCount == 0u || st->visiblePos == 0u),
                        .onClick = [pres, st, uiRev, props] {
                            if (st->visiblePos > 0u) navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos - 1u);
                        },
                    });
                    FontSpec metaFont = Tok::font(Tk::kFontMono);
                    metaFont.size = Tok::number(Tk::kFontSizeXs);
                    metaFont.weight = 600;
                    Text(TextProps{ .content = pageLabel, .color = Tk::kColorTextPrimary, .wrap = false, .fontSpec = &metaFont });
                    Button(ButtonProps{
                        .label = loc.nextPage, .type = ButtonType::Text, .size = ControlSize::Sm,
                        .disabled = (!pres || visibleCount == 0u || st->visiblePos + 1u >= visibleCount),
                        .onClick = [pres, st, uiRev, props] {
                            if (st->visiblePos + 1u < st->visibleSlides.size()) {
                                navigateToVisiblePos(pres, st, uiRev, props, st->visiblePos + 1u);
                            }
                        },
                    });

                    Box(Mod().growWeight(1.f));

                    if (props.showNotes && !curNotes.empty()) {
                        Button(ButtonProps{
                            .label = st->notesOpen ? loc.slideHideNotes : loc.slideNotes,
                            .type = st->notesOpen ? ButtonType::Primary : ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [st, uiRev] {
                                st->notesOpen = !st->notesOpen;
                                uiRev.set(uiRev.peek() + 1u);
                            },
                            .plain = st->notesOpen,
                        });
                    }
                    if (props.allowZoom && pres && visibleCount > 0u) {
                        auto zoomFromCenter = [pres, st, uiRev](float factor) {
                            Rect vp = st->lastCanvasViewport;
                            Rect live{};
                            if (st->canvasNode.valid() && nodeRect(st->canvasNode, &live) && !live.empty()) {
                                vp = live;
                                st->lastCanvasViewport = live;
                            }
                            const float cur = !vp.empty() ? effectiveSlideScale(*pres, *st, vp) : st->zoom;
                            applyCanvasZoom(*pres, *st, cur * factor, vp, vp.center(), uiRev);
                        };
                        Button(ButtonProps{
                            .label = L"−", .type = ButtonType::Text, .size = ControlSize::Sm,
                            .disabled = (effScale <= kMinZoom + 0.001f),
                            .onClick = [zoomFromCenter] { zoomFromCenter(1.f / 1.15f); },
                        });
                        const std::wstring zoomLabel =
                            st->fitMode
                                ? localeFormat(loc.slideFitZoom, { hasViewport ? std::to_wstring(zoomPct) : std::wstring(L"--") })
                                : (std::to_wstring(zoomPct) + L"%");
                        Button(ButtonProps{
                            .label = zoomLabel,
                            .type = st->fitMode ? ButtonType::Primary : ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [st, uiRev] {
                                st->fitMode = true;
                                st->scrollX = st->scrollY = 0.f;
                                uiRev.set(uiRev.peek() + 1u);
                            },
                            .plain = st->fitMode,
                        });
                        Button(ButtonProps{
                            .label = L"+", .type = ButtonType::Text, .size = ControlSize::Sm,
                            .disabled = (effScale >= kMaxZoom - 0.001f),
                            .onClick = [zoomFromCenter] { zoomFromCenter(1.15f); },
                        });
                    }
                });
        }
    });
}

}  // namespace el::ui
