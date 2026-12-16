// SlideDeckView 纯矢量幻灯片渲染引擎（支持主画布高保真与缩略图快路径，零跨层私有头依赖）。
#include "pptx_viewer_internal.h"

#include "doc_inline_layout.h"
#include "doc_table_paint.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace el::pptx {
// 由 el_pptx 导出的预设几何生成器，避免重复维护 20+ OOXML 预设几何公式
std::vector<CustomPathCmd> buildPresetGeometry(std::string_view prstGeom,
                                               const std::vector<float>& adjustValues,
                                               float w,
                                               float h);
}  // namespace el::pptx

namespace el::ui::pptx_detail {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.f;
constexpr float kKappa = 0.5522847498f;
constexpr int kMaxGroupDepth = 16;
// 母版装饰、版式装饰与正文图元采用独立路径哈希前缀，确保跨层缓存键零碰撞
constexpr uint64_t kSeedMasterDecor = 0x5050544D41535452ull;
constexpr uint64_t kSeedLayoutDecor = 0x5050544C41594F54ull;
constexpr uint64_t kSeedSlideElems = 14695981039346656037ull;

// 从已排序色标数组中按 t ∈ [0, 1] 线性采样 ARGB 颜色
Color sampleGradStops(const std::vector<std::pair<float, uint32_t>>& stops, float t) noexcept {
    if (stops.empty()) return Color(0xFFFFFFFFu);
    if (stops.size() == 1u || t <= stops.front().first) return Color(stops.front().second);
    if (t >= stops.back().first) return Color(stops.back().second);
    for (size_t i = 1u; i < stops.size(); ++i) {
        const float p0 = stops[i - 1u].first;
        const float p1 = stops[i].first;
        if (t <= p1) {
            const float span = p1 - p0;
            const float frac = (span > 1e-5f) ? std::clamp((t - p0) / span, 0.f, 1.f) : 0.f;
            return Color(stops[i - 1u].second).mix(Color(stops[i].second), frac);
        }
    }
    return Color(stops.back().second);
}

// 将 OOXML 线性渐变转换为 el::LinearGradient（超过 4 色标均匀重采样为 4 stop）
bool buildLinearGradient(const pptx::FillStyle& fill, const Rect& bounds, LinearGradient* out) {
    if (!out || fill.gradStops.empty() || bounds.empty()) return false;
    std::vector<std::pair<float, uint32_t>> sorted = fill.gradStops;
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& s : sorted) s.first = std::clamp(s.first, 0.f, 1.f);

    const float rad = fill.gradAngleDeg * kDegToRad;
    const float dx = std::cos(rad);
    const float dy = std::sin(rad);
    const Point center = bounds.center();
    const float halfLen = std::max(1.f, (std::fabs(dx) * bounds.w + std::fabs(dy) * bounds.h) * 0.5f);

    LinearGradient g;
    g.start = { center.x - dx * halfLen, center.y - dy * halfLen };
    g.end = { center.x + dx * halfLen, center.y + dy * halfLen };
    if (sorted.size() == 1u) {
        g.stops[0] = { 0.f, Color(sorted[0].second) };
        g.stops[1] = { 1.f, Color(sorted[0].second) };
        g.count = 2;
    } else if (sorted.size() <= 4u) {
        g.count = static_cast<uint8_t>(sorted.size());
        for (size_t i = 0u; i < sorted.size(); ++i) g.stops[i] = { sorted[i].first, Color(sorted[i].second) };
    } else {
        g.count = 4;
        for (int i = 0; i < 4; ++i) {
            const float pos = static_cast<float>(i) / 3.f;
            g.stops[i] = { pos, sampleGradStops(sorted, pos) };
        }
    }
    *out = g;
    return true;
}

// 构造几何/图片变换（先绕中心翻转，再绕中心旋转，最后平移）
Mat3x2 buildGeomTransform(const pptx::Transform2D& xfrm) noexcept {
    Mat3x2 m;
    const Point pivot{ xfrm.w * 0.5f, xfrm.h * 0.5f };
    if (xfrm.flipH || xfrm.flipV) {
        m = m * Mat3x2::scaleAbout(xfrm.flipH ? -1.f : 1.f, xfrm.flipV ? -1.f : 1.f, pivot);
    }
    if (std::fabs(xfrm.rotationDeg) > 1e-3f) m = m * Mat3x2::rotateAbout(xfrm.rotationDeg, pivot);
    if (std::fabs(xfrm.x) > 1e-4f || std::fabs(xfrm.y) > 1e-4f) m = m * Mat3x2::translate(xfrm.x, xfrm.y);
    return m;
}

// 构造文本/表格变换（严格遵守 ECMA-376：严禁施加自身负缩放翻转，仅旋转与平移）
Mat3x2 buildTextTransform(const pptx::Transform2D& xfrm, bool counterFlipH, bool counterFlipV) noexcept {
    Mat3x2 m;
    const Point pivot{ xfrm.w * 0.5f, xfrm.h * 0.5f };
    if (counterFlipH || counterFlipV) {
        m = m * Mat3x2::scaleAbout(counterFlipH ? -1.f : 1.f, counterFlipV ? -1.f : 1.f, pivot);
    }
    if (std::fabs(xfrm.rotationDeg) > 1e-3f) m = m * Mat3x2::rotateAbout(xfrm.rotationDeg, pivot);
    if (std::fabs(xfrm.x) > 1e-4f || std::fabs(xfrm.y) > 1e-4f) m = m * Mat3x2::translate(xfrm.x, xfrm.y);
    return m;
}

struct PathEndpoints {
    bool hasHead = false;
    bool hasTail = false;
    Point head{}, headDir{}, tail{}, tailDir{};
};

bool normalizeVec(float dx, float dy, Point* out) noexcept {
    const float len = std::hypot(dx, dy);
    if (len <= 1e-4f) return false;
    *out = { dx / len, dy / len };
    return true;
}

// 统一计算 roundRect 圆角半径（OOXML 默认 0.16667，钳制于 [0, 0.5] × 短边）
float resolveRoundRectRadius(float w, float h, const std::vector<float>& adjustValues) noexcept {
    const float adj = (!adjustValues.empty() && std::isfinite(adjustValues[0]))
                          ? std::clamp(adjustValues[0], 0.f, 0.5f)
                          : 0.16667f;
    return std::min(std::max(0.f, w), std::max(0.f, h)) * adj;
}

void buildEllipsePath(Path& p, float w, float h) {
    const float cx = w * 0.5f, cy = h * 0.5f, kx = cx * kKappa, ky = cy * kKappa;
    p.moveTo(cx, 0.f)
        .cubicTo(cx + kx, 0.f, w, cy - ky, w, cy)
        .cubicTo(w, cy + ky, cx + kx, h, cx, h)
        .cubicTo(cx - kx, h, 0.f, cy + ky, 0.f, cy)
        .cubicTo(0.f, cy - ky, cx - kx, 0.f, cx, 0.f)
        .close();
}

// 将 CustomPathCmd 列表转换为 el::Path；对开放路径独立求解首尾切线，防止单端退化控制点抹掉另一端箭头
void appendCustomPathCmds(const std::vector<pptx::CustomPathCmd>& cmds, float sx, float sy,
                          Path& path, PathEndpoints* outEnd) {
    if (cmds.empty()) return;
    path.reserve(cmds.size());

    Point cur{}, headPt{}, headNext{}, lastPrev{}, lastEnd{};
    bool hasCur = false, hasFirstSeg = false, closed = false;
    auto recordSeg = [&](Point firstTan, Point prevPt, Point endPt) {
        if (hasCur && !hasFirstSeg) {
            headNext = firstTan;
            hasFirstSeg = true;
        }
        lastPrev = prevPt;
        lastEnd = endPt;
        cur = endPt;
        hasCur = true;
    };

    for (const auto& cmd : cmds) {
        using Op = pptx::CustomPathCmd::Op;
        switch (cmd.op) {
            case Op::MoveTo:
                cur = { cmd.pts[0] * sx, cmd.pts[1] * sy };
                hasCur = true;
                if (!hasFirstSeg) headPt = cur;
                path.moveTo(cur.x, cur.y);
                break;
            case Op::LineTo: {
                const Point to{ cmd.pts[0] * sx, cmd.pts[1] * sy };
                recordSeg(to, cur, to);
                path.lineTo(to.x, to.y);
                break;
            }
            case Op::QuadTo: {
                const Point q{ cmd.pts[0] * sx, cmd.pts[1] * sy };
                const Point to{ cmd.pts[2] * sx, cmd.pts[3] * sy };
                const Point c1{ cur.x + (q.x - cur.x) * (2.f / 3.f), cur.y + (q.y - cur.y) * (2.f / 3.f) };
                const Point c2{ to.x + (q.x - to.x) * (2.f / 3.f), to.y + (q.y - to.y) * (2.f / 3.f) };
                const Point headTan = (std::hypot(q.x - cur.x, q.y - cur.y) > 1e-4f) ? q : to;
                const Point tailTan = (std::hypot(q.x - to.x, q.y - to.y) > 1e-4f) ? q : cur;
                recordSeg(headTan, tailTan, to);
                path.cubicTo(c1.x, c1.y, c2.x, c2.y, to.x, to.y);
                break;
            }
            case Op::CubicTo: {
                const Point c1{ cmd.pts[0] * sx, cmd.pts[1] * sy };
                const Point c2{ cmd.pts[2] * sx, cmd.pts[3] * sy };
                const Point to{ cmd.pts[4] * sx, cmd.pts[5] * sy };
                const Point headTan = (std::hypot(c1.x - cur.x, c1.y - cur.y) > 1e-4f)
                                          ? c1
                                          : ((std::hypot(c2.x - cur.x, c2.y - cur.y) > 1e-4f) ? c2 : to);
                const Point tailTan = (std::hypot(c2.x - to.x, c2.y - to.y) > 1e-4f)
                                          ? c2
                                          : ((std::hypot(c1.x - to.x, c1.y - to.y) > 1e-4f) ? c1 : cur);
                recordSeg(headTan, tailTan, to);
                path.cubicTo(c1.x, c1.y, c2.x, c2.y, to.x, to.y);
                break;
            }
            case Op::Close:
                closed = true;
                path.close();
                break;
        }
    }
    if (outEnd && !closed && hasFirstSeg) {
        Point hd{}, td{};
        if (normalizeVec(headNext.x - headPt.x, headNext.y - headPt.y, &hd)) {
            outEnd->hasHead = true; outEnd->head = headPt; outEnd->headDir = hd;
        }
        if (normalizeVec(lastPrev.x - lastEnd.x, lastPrev.y - lastEnd.y, &td)) {
            outEnd->hasTail = true; outEnd->tail = lastEnd; outEnd->tailDir = td;
        }
    }
}

void buildRectPath(Path& p, float w, float h) {
    p.moveTo(0.f, 0.f).lineTo(w, 0.f).lineTo(w, h).lineTo(0.f, h).close();
}

// 将 ShapeElement 的 customPath 或 prstGeom 转换为 el::Path，并记录开放线段起止切线
Path buildShapePath(const pptx::ShapeElement& shape, PathEndpoints* outEnd) {
    Path path;
    const float w = shape.xfrm.w, h = shape.xfrm.h;
    if (w < 0.f || h < 0.f) return path;

    if (!shape.customPath.empty()) {
        const float sx = (shape.customCoordW > 0.f && w > 0.f) ? (w / shape.customCoordW) : 1.f;
        const float sy = (shape.customCoordH > 0.f && h > 0.f) ? (h / shape.customCoordH) : 1.f;
        appendCustomPathCmds(shape.customPath, sx, sy, path, outEnd);
        return path;
    }

    const std::string_view g = shape.prstGeom;
    if (g == "line" || g == "straightConnector1") {
        path.moveTo(0.f, 0.f).lineTo(w, h);
        if (outEnd) {
            Point hd{}, td{};
            if (normalizeVec(w, h, &hd)) { outEnd->hasHead = true; outEnd->head = { 0.f, 0.f }; outEnd->headDir = hd; }
            if (normalizeVec(-w, -h, &td)) { outEnd->hasTail = true; outEnd->tail = { w, h }; outEnd->tailDir = td; }
        }
    } else if (g == "ellipse" || g == "oval") {
        buildEllipsePath(path, w, h);
    } else if (g == "roundRect") {
        const float rad = resolveRoundRectRadius(w, h, shape.adjustValues);
        if (rad > 1e-4f) path.addRoundRect(Rect{ 0.f, 0.f, w, h }, Corners(rad));
        else buildRectPath(path, w, h);
    } else if (g.empty() || g == "rect") {
        buildRectPath(path, w, h);
    } else {
        appendCustomPathCmds(pptx::buildPresetGeometry(g, shape.adjustValues, w, h), 1.f, 1.f, path, outEnd);
        if (path.empty()) buildRectPath(path, w, h);
    }
    return path;
}

void strokePathWithStyle(Canvas& c, const Path& path, const pptx::StrokeStyle& st, SlidePaintMode mode) {
    if (!st.visible() || path.empty()) return;
    const Color col(st.colorArgb);
    const float w = std::max(0.5f, st.widthDip);
    if (mode == SlidePaintMode::Thumbnail || st.dash == pptx::StrokeDash::Solid) {
        c.strokePath(path, col, w);
        return;
    }
    if (st.dash == pptx::StrokeDash::Dash) {
        c.strokePathDashed(path, col, w, std::max(5.f, w * 4.f), std::max(3.f, w * 2.5f));
    } else if (st.dash == pptx::StrokeDash::Dot) {
        c.strokePathDashed(path, col, w, std::max(1.2f, w * 1.1f), std::max(2.2f, w * 2.f));
    } else {
        // DashDot 降级为紧凑短虚线
        c.strokePathDashed(path, col, w, std::max(3.f, w * 2.6f), std::max(2.f, w * 1.8f));
    }
}

// 沿切线方向 dirUnit（由端点指向线内侧）在 tip 处绘制线端箭头
void drawArrowHead(Canvas& c, Point tip, Point dirUnit, pptx::ArrowKind kind, Color col, float strokeW) {
    if (kind == pptx::ArrowKind::None) return;
    const float len = std::max(7.f, strokeW * 4.2f);
    const float halfW = len * 0.48f;
    const Point perp{ -dirUnit.y, dirUnit.x };
    const Point base{ tip.x + dirUnit.x * len, tip.y + dirUnit.y * len };
    const Point left{ base.x + perp.x * halfW, base.y + perp.y * halfW };
    const Point right{ base.x - perp.x * halfW, base.y - perp.y * halfW };

    if (kind == pptx::ArrowKind::Triangle) {
        Path p;
        p.moveTo(tip.x, tip.y).lineTo(left.x, left.y).lineTo(right.x, right.y).close();
        c.fillPath(p, col);
    } else if (kind == pptx::ArrowKind::Stealth) {
        const Point notch{ tip.x + dirUnit.x * (len * 0.72f), tip.y + dirUnit.y * (len * 0.72f) };
        Path p;
        p.moveTo(tip.x, tip.y).lineTo(left.x, left.y).lineTo(notch.x, notch.y).lineTo(right.x, right.y).close();
        c.fillPath(p, col);
    } else if (kind == pptx::ArrowKind::Open) {
        Path p;
        p.moveTo(left.x, left.y).lineTo(tip.x, tip.y).lineTo(right.x, right.y);
        c.strokePath(p, col, std::max(1.f, strokeW));
    } else if (kind == pptx::ArrowKind::Oval) {
        const float r = std::max(3.f, strokeW * 1.9f);
        c.fillEllipse(Rect{ tip.x - r, tip.y - r, r * 2.f, r * 2.f }, col);
    }
}

void paintBackground(Canvas& c, const pptx::FillStyle& bg, const Rect& slideRect,
                     SlidePaintMode mode, PptxViewState& st) {
    c.fillRect(slideRect, Color(0xFFFFFFFFu));
    if (bg.kind == pptx::FillStyle::Kind::Solid) {
        if ((bg.colorArgb & 0xFF000000u) != 0u) c.fillRect(slideRect, Color(bg.colorArgb));
    } else if (bg.kind == pptx::FillStyle::Kind::LinearGradient) {
        LinearGradient grad;
        if (buildLinearGradient(bg, slideRect, &grad)) c.fillRectGradient(slideRect, grad);
    } else if (bg.kind == pptx::FillStyle::Kind::Picture) {
        const auto media = st.mediaCache.acquire(bg.mediaId, (mode == SlidePaintMode::Thumbnail) ? 512.f : 2048.f);
        if (media.valid()) doc_detail::DocMediaCache::draw(c, media, slideRect);
    }
}

// 按页码距离淘汰最远的约一半缓存条目，避免超限时整表 clear 引发当前活跃页重排抖动
template <typename CacheMap>
void evictFarthestHalf(CacheMap& cache, size_t activeSlideIdx, size_t maxEntries) {
    if (cache.size() <= maxEntries) return;
    struct EntryDist { uint64_t key; size_t dist; };
    std::vector<EntryDist> order;
    order.reserve(cache.size());
    for (const auto& [k, v] : cache) {
        const size_t d = (v.slideIdx >= activeSlideIdx) ? (v.slideIdx - activeSlideIdx) : (activeSlideIdx - v.slideIdx);
        order.push_back(EntryDist{ k, d });
    }
    const size_t dropCount = cache.size() / 2u;
    if (dropCount == 0u) return;
    std::nth_element(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(dropCount), order.end(),
                     [](const EntryDist& a, const EntryDist& b) { return a.dist > b.dist; });
    size_t erased = 0u;
    for (size_t i = 0u; i < dropCount; ++i) {
        if (order[i].dist > 0u) { cache.erase(order[i].key); ++erased; }
    }
    // 极端单页超量场景保底释放一半，防止缓存失控增长
    if (erased == 0u && cache.size() > maxEntries * 2u) {
        for (size_t i = 0u; i < dropCount; ++i) cache.erase(order[i].key);
    }
}

float maxParagraphScreenDip(const ooxml::ParagraphBlock& para, float textScale, float renderScale) noexcept {
    float maxDip = 0.f;
    for (const auto& item : para.inlines) {
        if (item.kind == ooxml::InlineKind::Image || item.kind == ooxml::InlineKind::Math) {
            return 999.f;
        }
        const float pt = (item.style.sizePt > 0.f) ? item.style.sizePt : 10.5f;
        maxDip = std::max(maxDip, pt * (96.f / 72.f) * textScale * renderScale);
    }
    return maxDip;
}

float measureTextBodyHeight(const pptx::SlideTextBody& tb, float availW, float scale,
                            const doc_detail::InlineLayoutConfig& baseCfg) {
    doc_detail::InlineLayoutConfig cfg = baseCfg;
    cfg.maxWidth = availW;
    cfg.scale = scale;
    float totalH = 0.f;
    for (const auto& para : tb.paragraphs) totalH += doc_detail::layoutParagraph(para, cfg).totalHeight;
    return totalH;
}

// 主画布模式下为 normAutofit 文本框按 (slideIdx, elemPathHash) 缓存最多 5 次二分缩字
float resolveAutofitScale(const pptx::SlideTextBody& tb, float availW, float availH, size_t slideIdx,
                          uint64_t elemPathHash, SlidePaintMode mode,
                          const doc_detail::InlineLayoutConfig& baseCfg, PptxViewState& st) {
    const float baseScale = std::clamp((tb.fontScale > 0.f) ? tb.fontScale : 1.f, 0.45f, 1.f);
    if (!tb.normAutofit || availH <= 4.f) return baseScale;

    const uint64_t key = makeAutofitKey(slideIdx, elemPathHash);
    if (const auto it = st.autofitCache.find(key); it != st.autofitCache.end()) return it->second;
    if (mode == SlidePaintMode::Thumbnail) return baseScale;

    if (measureTextBodyHeight(tb, availW, baseScale, baseCfg) <= availH + 0.5f) {
        st.autofitCache.emplace(key, baseScale);
        return baseScale;
    }

    float lo = 0.45f, hi = baseScale, best = 0.45f;
    for (int iter = 0; iter < 5; ++iter) {
        const float mid = (lo + hi) * 0.5f;
        if (measureTextBodyHeight(tb, availW, mid, baseCfg) <= availH + 0.5f) {
            best = mid;
            lo = mid;
        } else {
            hi = mid;
        }
    }
    st.autofitCache.emplace(key, best);
    return best;
}

struct PaintCtx {
    size_t slideIdx = 0;
    SlidePaintMode mode = SlidePaintMode::Main;
    float renderScale = 1.f;
    PptxViewState* st = nullptr;
};

void paintTextBody(Canvas& c, const pptx::Transform2D& xfrm, const pptx::SlideTextBody& tb,
                   uint64_t elemPathHash, bool inheritedFlipH, bool inheritedFlipV, const PaintCtx& ctx) {
    if (tb.paragraphs.empty() || xfrm.w <= 1.f || xfrm.h <= 1.f) return;

    const float availW = std::max(4.f, xfrm.w - tb.padLeft - tb.padRight);
    const float availH = std::max(4.f, xfrm.h - tb.padTop - tb.padBottom);

    doc_detail::InlineLayoutConfig layoutCfg;
    layoutCfg.maxWidth = availW;
    layoutCfg.lineReduction = std::clamp(tb.lineReduction, 0.f, 0.5f);
    layoutCfg.wrap = tb.wrap;
    layoutCfg.scale = resolveAutofitScale(tb, availW, availH, ctx.slideIdx, elemPathHash, ctx.mode, layoutCfg, *ctx.st);

    if (ctx.mode == SlidePaintMode::Thumbnail) {
        float maxScreenDip = 0.f;
        for (const auto& para : tb.paragraphs) {
            maxScreenDip = std::max(maxScreenDip, maxParagraphScreenDip(para, layoutCfg.scale, ctx.renderScale));
        }
        if (maxScreenDip < 2.2f) return;
    }

    // 主画布与缩略图共享逻辑坐标排版缓存（按 slideIdx + elemPathHash + 量化 scale 索引）
    const uint64_t scaleBits = static_cast<uint64_t>(std::max(1l, std::lround(layoutCfg.scale * 1000.f)));
    const uint64_t cacheKey = makeAutofitKey(ctx.slideIdx, mixPathHash(elemPathHash, scaleBits));
    auto cacheIt = ctx.st->textLayoutCache.find(cacheKey);
    if (cacheIt == ctx.st->textLayoutCache.end()) {
        evictFarthestHalf(ctx.st->textLayoutCache, ctx.slideIdx, 512u);
        CachedTextBodyLayout built;
        built.slideIdx = ctx.slideIdx;
        built.paragraphs.reserve(tb.paragraphs.size());
        for (const auto& para : tb.paragraphs) {
            auto laid = doc_detail::layoutParagraph(para, layoutCfg);
            built.totalHeight += laid.totalHeight;
            built.paragraphs.push_back(std::move(laid));
        }
        cacheIt = ctx.st->textLayoutCache.emplace(cacheKey, std::move(built)).first;
    }
    const auto& laidList = cacheIt->second.paragraphs;
    const float totalH = cacheIt->second.totalHeight;

    float startY = tb.padTop;
    if (tb.vAlign == ooxml::DocVAlign::Middle) startY += std::max(0.f, (availH - totalH) * 0.5f);
    else if (tb.vAlign == ooxml::DocVAlign::Bottom) startY += std::max(0.f, availH - totalH);

    doc_detail::InlinePaintStyle paintStyle;
    paintStyle.scale = layoutCfg.scale;
    paintStyle.renderScale = ctx.renderScale;
    paintStyle.defaultTextColor = Color(0xFF1F2329u);
    paintStyle.linkColor = Color(0xFF2563EBu);
    paintStyle.skipTinyText = (ctx.mode == SlidePaintMode::Thumbnail);
    paintStyle.wrap = tb.wrap;

    // 仅施加平移与旋转（不施加形状自身翻转；若祖先群组翻转则在局部抵消以保证不倒字）
    c.pushTransform(buildTextTransform(xfrm, inheritedFlipH, inheritedFlipV));
    float y = startY;
    for (size_t i = 0u; i < tb.paragraphs.size(); ++i) {
        if (ctx.mode != SlidePaintMode::Thumbnail ||
            maxParagraphScreenDip(tb.paragraphs[i], layoutCfg.scale, ctx.renderScale) >= 2.2f) {
            doc_detail::paintParagraph(c, tb.paragraphs[i], laidList[i], Point{ tb.padLeft, y }, paintStyle,
                                       &ctx.st->mediaCache);
        }
        y += laidList[i].totalHeight;
    }
    c.popTransform();
}

void paintShape(Canvas& c, const pptx::ShapeElement& shape, uint64_t elemPathHash,
                bool inheritedFlipH, bool inheritedFlipV, const PaintCtx& ctx) {
    const float w = shape.xfrm.w, h = shape.xfrm.h;
    const bool hasGeom = (w > 0.f || h > 0.f) &&
                         (shape.fill.kind != pptx::FillStyle::Kind::None || shape.stroke.visible());
    if (hasGeom) {
        PathEndpoints endpoints{};
        const Path path = buildShapePath(shape, &endpoints);
        const Rect localRect{ 0.f, 0.f, w, h };

        c.pushTransform(buildGeomTransform(shape.xfrm));
        if (shape.hasShadow && ctx.mode == SlidePaintMode::Main && w > 2.f && h > 2.f) {
            const float rad = (shape.prstGeom == "ellipse" || shape.prstGeom == "oval")
                                  ? std::min(w, h) * 0.5f
                                  : ((shape.prstGeom == "roundRect")
                                         ? resolveRoundRectRadius(w, h, shape.adjustValues)
                                         : 4.f);
            c.drawShadow(localRect, rad, 12.f, 0.f, 3.f, Color(0x22000000u));
        }

        if (shape.fill.kind == pptx::FillStyle::Kind::Solid) {
            if ((shape.fill.colorArgb & 0xFF000000u) != 0u) c.fillPath(path, Color(shape.fill.colorArgb));
        } else if (shape.fill.kind == pptx::FillStyle::Kind::LinearGradient) {
            LinearGradient grad;
            if (buildLinearGradient(shape.fill, localRect, &grad)) c.fillPathGradient(path, grad);
        } else if (shape.fill.kind == pptx::FillStyle::Kind::Picture) {
            const float maxSide = (ctx.mode == SlidePaintMode::Thumbnail) ? 512.f : 2048.f;
            const auto media = ctx.st->mediaCache.acquire(shape.fill.mediaId, maxSide);
            if (media.valid()) {
                if (shape.prstGeom == "roundRect") {
                    const float clipR = resolveRoundRectRadius(w, h, shape.adjustValues);
                    c.pushRoundRectClip(localRect, clipR);
                } else if (shape.prstGeom == "rect" || (shape.prstGeom.empty() && shape.customPath.empty())) {
                    // 使用 pushRoundRectClip(..., 0.f)：轴对齐走快速矩形裁剪，旋转时自动升级为旋转矩形遮罩
                    c.pushRoundRectClip(localRect, 0.f);
                } else {
                    // 椭圆、多边形、箭头与自定义路径均走真实矢量路径裁剪
                    c.pushPathClip(path, localRect);
                }
                doc_detail::DocMediaCache::draw(c, media, localRect);
                c.popClip();
            }
        }

        if (shape.stroke.visible()) {
            strokePathWithStyle(c, path, shape.stroke, ctx.mode);
            const Color col(shape.stroke.colorArgb);
            if (endpoints.hasHead) {
                drawArrowHead(c, endpoints.head, endpoints.headDir, shape.stroke.headArrow, col, shape.stroke.widthDip);
            }
            if (endpoints.hasTail) {
                drawArrowHead(c, endpoints.tail, endpoints.tailDir, shape.stroke.tailArrow, col, shape.stroke.widthDip);
            }
        }
        c.popTransform();
    }

    if (shape.textBody.has_value()) {
        paintTextBody(c, shape.xfrm, *shape.textBody, elemPathHash, inheritedFlipH, inheritedFlipV, ctx);
    }
}

void paintPicture(Canvas& c, const pptx::PictureElement& pic, const PaintCtx& ctx) {
    const float w = pic.xfrm.w, h = pic.xfrm.h;
    if (w <= 0.5f || h <= 0.5f) return;

    const Rect localRect{ 0.f, 0.f, w, h };
    const auto media = ctx.st->mediaCache.acquire(pic.mediaId, (ctx.mode == SlidePaintMode::Thumbnail) ? 512.f : 2048.f);

    c.pushTransform(buildGeomTransform(pic.xfrm));

    // 按裁剪几何构建真实路径或圆角裁剪：ellipse 走真椭圆路径，roundRect 走统一圆角半径，其余预设走矢量路径裁剪
    Path clipPath;
    float clipRadius = 0.f;
    bool pushedClip = false;
    if (pic.clipGeom == "ellipse" || pic.clipGeom == "oval") {
        buildEllipsePath(clipPath, w, h);
        c.pushPathClip(clipPath, localRect);
        pushedClip = true;
    } else if (pic.clipGeom == "roundRect") {
        clipRadius = resolveRoundRectRadius(w, h, pic.clipAdjustValues);
        if (clipRadius > 0.f) {
            c.pushRoundRectClip(localRect, clipRadius);
            pushedClip = true;
        }
    } else if (!pic.clipGeom.empty() && pic.clipGeom != "rect") {
        const auto cmds = pptx::buildPresetGeometry(pic.clipGeom, pic.clipAdjustValues, w, h);
        appendCustomPathCmds(cmds, 1.f, 1.f, clipPath, nullptr);
        if (!clipPath.empty()) {
            c.pushPathClip(clipPath, localRect);
            pushedClip = true;
        }
    }

    if (media.valid()) {
        doc_detail::DocMediaCache::draw(c, media, localRect, pic.cropL, pic.cropT, pic.cropR, pic.cropB, pic.opacity);
    } else {
        c.fillRoundRect(localRect, clipRadius, Color(0x1464748Bu));
        if (ctx.mode == SlidePaintMode::Main) {
            FontSpec f = Tok::font(Tk::kFontBase);
            f.size = std::clamp(h * 0.14f, 10.f, 16.f);
            const std::wstring& imgTxt = ctx.st->imagePlaceholderLabel.empty() ? std::wstring(L"Image") : ctx.st->imagePlaceholderLabel;
            paintText(c, imgTxt, f, localRect, Color(0xFF64748Bu), Align::Center, false, true);
        }
    }
    if (pushedClip) c.popClip();

    if (pic.stroke.visible()) {
        if (!clipPath.empty()) {
            strokePathWithStyle(c, clipPath, pic.stroke, ctx.mode);
        } else {
            Path borderPath;
            if (clipRadius > 0.f) borderPath.addRoundRect(localRect, Corners(clipRadius));
            else buildRectPath(borderPath, w, h);
            strokePathWithStyle(c, borderPath, pic.stroke, ctx.mode);
        }
    }
    c.popTransform();
}

void paintTableElem(Canvas& c, const pptx::TableElement& te, uint64_t elemPathHash,
                    bool inheritedFlipH, bool inheritedFlipV, const PaintCtx& ctx) {
    if (te.table.rows.empty() || te.xfrm.w <= 2.f) return;

    doc_detail::InlineLayoutConfig layoutCfg;
    layoutCfg.maxWidth = te.xfrm.w;
    layoutCfg.scale = 1.f;
    layoutCfg.wrap = true;

    doc_detail::TablePaintOptions opt;
    opt.inlineStyle.scale = 1.f;
    opt.inlineStyle.renderScale = ctx.renderScale;
    opt.inlineStyle.defaultTextColor = Color(0xFF1F2329u);
    opt.inlineStyle.skipTinyText = (ctx.mode == SlidePaintMode::Thumbnail);
    opt.defaultBorderColor = Color(0xFFCBD5E1u);

    // 主画布与缩略图共享逻辑表格排版缓存，按页码距离智能淘汰
    const uint64_t tKey = makeAutofitKey(ctx.slideIdx, elemPathHash);
    auto tIt = ctx.st->tableLayoutCache.find(tKey);
    if (tIt == ctx.st->tableLayoutCache.end()) {
        evictFarthestHalf(ctx.st->tableLayoutCache, ctx.slideIdx, 128u);
        CachedTableLayout entry{ ctx.slideIdx, doc_detail::layoutTable(te.table, te.xfrm.w, layoutCfg) };
        tIt = ctx.st->tableLayoutCache.emplace(tKey, std::move(entry)).first;
    }
    c.pushTransform(buildTextTransform(te.xfrm, inheritedFlipH, inheritedFlipV));
    doc_detail::paintTable(c, te.table, tIt->second.laid, Point{ 0.f, 0.f }, opt, &ctx.st->mediaCache);
    c.popTransform();
}

void paintPlaceholder(Canvas& c, const pptx::PlaceholderElement& ph, bool inheritedFlipH, bool inheritedFlipV,
                      const PaintCtx& ctx) {
    if (ph.xfrm.w <= 2.f || ph.xfrm.h <= 2.f) return;
    const Rect r{ 0.f, 0.f, ph.xfrm.w, ph.xfrm.h };
    c.pushTransform(buildTextTransform(ph.xfrm, inheritedFlipH, inheritedFlipV));
    c.fillRoundRect(r, 8.f, Color(0x1464748Bu));
    if (ctx.mode == SlidePaintMode::Thumbnail) {
        c.strokeRoundRect(r, 4.f, Color(0xFF94A3B8u), 1.f);
    } else {
        c.strokeRoundRectDashed(r, Corners(8.f), Color(0xFF94A3B8u), 1.5f, 6.f, 4.f);
        FontSpec f = Tok::font(Tk::kFontBase);
        f.size = std::clamp(std::min(ph.xfrm.w * 0.08f, ph.xfrm.h * 0.16f), 11.f, 18.f);
        f.weight = 500;
        const std::wstring& objFallback = ctx.st->objectPlaceholderLabel.empty() ? std::wstring(L"Object") : ctx.st->objectPlaceholderLabel;
        const std::wstring& txt = ph.label.empty() ? objFallback : ph.label;
        paintText(c, txt, f, r.inset(8.f), Color(0xFF475569u), Align::Center, true, true);
    }
    c.popTransform();
}

void paintElementRecursive(Canvas& c, const pptx::SlideElement& elem, uint64_t elemPathHash, int depth,
                           bool inheritedFlipH, bool inheritedFlipV, const PaintCtx& ctx) {
    switch (elem.kind()) {
        case pptx::ElementKind::Shape:
            if (const auto* s = elem.asShape()) paintShape(c, *s, elemPathHash, inheritedFlipH, inheritedFlipV, ctx);
            break;
        case pptx::ElementKind::Picture:
            if (const auto* p = elem.asPicture()) paintPicture(c, *p, ctx);
            break;
        case pptx::ElementKind::Table:
            if (const auto* t = elem.asTable()) paintTableElem(c, *t, elemPathHash, inheritedFlipH, inheritedFlipV, ctx);
            break;
        case pptx::ElementKind::Placeholder:
            if (const auto* ph = elem.asPlaceholder()) paintPlaceholder(c, *ph, inheritedFlipH, inheritedFlipV, ctx);
            break;
        case pptx::ElementKind::Group: {
            const auto* grp = elem.asGroup();
            if (!grp || depth >= kMaxGroupDepth || grp->children.empty()) break;
            if (grp->childCoord.w <= 1e-4f && grp->childCoord.h <= 1e-4f) break;

            // 将子坐标系 childCoord 映射至 group.xfrm 坐标系（单轴为 0 的纯水平/垂直线群组该轴保持 1.0）
            const float sx = (grp->childCoord.w > 1e-4f) ? (grp->xfrm.w / grp->childCoord.w) : 1.f;
            const float sy = (grp->childCoord.h > 1e-4f) ? (grp->xfrm.h / grp->childCoord.h) : 1.f;
            const Mat3x2 groupMat = Mat3x2::translate(-grp->childCoord.x, -grp->childCoord.y) *
                                    Mat3x2::scaleAbout(sx, sy, Point{ 0.f, 0.f }) *
                                    buildGeomTransform(grp->xfrm);
            c.pushTransform(groupMat);
            const bool nextFlipH = inheritedFlipH ^ grp->xfrm.flipH;
            const bool nextFlipV = inheritedFlipV ^ grp->xfrm.flipV;
            for (size_t i = 0u; i < grp->children.size(); ++i) {
                paintElementRecursive(c, grp->children[i], mixPathHash(elemPathHash, i), depth + 1,
                                      nextFlipH, nextFlipV, ctx);
            }
            c.popTransform();
            break;
        }
    }
}

Rect mapRectByMat(const Rect& r, const Mat3x2& m) noexcept {
    const Point p0 = m.transformPoint({ r.x, r.y });
    const Point p1 = m.transformPoint({ r.right(), r.y });
    const Point p2 = m.transformPoint({ r.x, r.bottom() });
    const Point p3 = m.transformPoint({ r.right(), r.bottom() });
    const float minX = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float maxX = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float minY = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float maxY = std::max({ p0.y, p1.y, p2.y, p3.y });
    return Rect{ minX, minY, maxX - minX, maxY - minY };
}

void appendLine(std::wstring& out, const std::wstring& chunk) {
    if (chunk.empty()) return;
    if (!out.empty() && out.back() != L'\n') out.push_back(L'\n');
    out.append(chunk);
}

void collectElementText(const pptx::SlideElement& elem, const Mat3x2& parentMat, int depth,
                        const Rect* filterRect, std::wstring& out) {
    auto hitsFilter = [&](const pptx::Transform2D& xfrm) -> bool {
        if (!filterRect) return true;
        const Mat3x2 elemMat = buildGeomTransform(xfrm) * parentMat;
        return !mapRectByMat(Rect{ 0.f, 0.f, xfrm.w, xfrm.h }, elemMat).intersect(*filterRect).empty();
    };
    if (const auto* s = elem.asShape()) {
        if (s->textBody.has_value() && hitsFilter(s->xfrm)) {
            for (const auto& para : s->textBody->paragraphs) {
                appendLine(out, doc_detail::extractParagraphPlainText(para));
            }
        }
    } else if (const auto* t = elem.asTable()) {
        if (hitsFilter(t->xfrm)) appendLine(out, doc_detail::extractTablePlainText(t->table));
    } else if (const auto* ph = elem.asPlaceholder()) {
        if (hitsFilter(ph->xfrm)) appendLine(out, ph->label);
    } else if (const auto* grp = elem.asGroup()) {
        if (depth >= kMaxGroupDepth || grp->children.empty() ||
            (grp->childCoord.w <= 1e-4f && grp->childCoord.h <= 1e-4f)) {
            return;
        }
        const float sx = (grp->childCoord.w > 1e-4f) ? (grp->xfrm.w / grp->childCoord.w) : 1.f;
        const float sy = (grp->childCoord.h > 1e-4f) ? (grp->xfrm.h / grp->childCoord.h) : 1.f;
        const Mat3x2 groupMat = Mat3x2::translate(-grp->childCoord.x, -grp->childCoord.y) *
                                Mat3x2::scaleAbout(sx, sy, Point{ 0.f, 0.f }) *
                                buildGeomTransform(grp->xfrm) * parentMat;
        for (const auto& child : grp->children) collectElementText(child, groupMat, depth + 1, filterRect, out);
    }
}

}  // namespace

void paintSlide(Canvas& c, const pptx::Presentation& pres, const pptx::Slide& slide, size_t slideIdx,
                const Rect& targetRect, SlidePaintMode mode, PptxViewState& st) {
    if (targetRect.empty()) return;
    // 主题基准字体家族变化时自动失效排版与缩字缓存
    const FontSpec bf = Tok::font(Tk::kFontBase);
    const std::wstring fam = bf.family ? std::wstring(bf.family) : std::wstring{};
    if (st.cachedBaseFontFamily != fam) {
        st.cachedBaseFontFamily = fam;
        st.autofitCache.clear();
        st.textLayoutCache.clear();
        st.tableLayoutCache.clear();
    }
    const float slideW = (pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f;
    const float slideH = (pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f;
    const float scaleX = targetRect.w / slideW;
    const float scaleY = targetRect.h / slideH;
    const float renderScale = targetRect.w / std::max(1.f, slideW);

    // 统一在幻灯片逻辑坐标系 [0, slideW] × [0, slideH] 内纯矢量绘制，外层一次性裁剪与缩放映射
    c.pushClip(targetRect);
    c.pushTransform(Mat3x2::scaleAbout(scaleX, scaleY, Point{ 0.f, 0.f }) *
                    Mat3x2::translate(targetRect.x, targetRect.y));
    paintBackground(c, slide.background, Rect{ 0.f, 0.f, slideW, slideH }, mode, st);
    const PaintCtx ctx{ slideIdx, mode, renderScale, &st };
    auto paintList = [&](const std::vector<pptx::SlideElement>& list, uint64_t seed) {
        for (size_t i = 0u; i < list.size(); ++i) {
            paintElementRecursive(c, list[i], mixPathHash(seed, i), 0, false, false, ctx);
        }
    };
    if (slide.masterDecor) paintList(*slide.masterDecor, kSeedMasterDecor);
    if (slide.layoutDecor) paintList(*slide.layoutDecor, kSeedLayoutDecor);
    paintList(slide.elements, kSeedSlideElems);
    c.popTransform();
    c.popClip();
}

std::wstring extractSlidePlainText(const pptx::Slide& slide, const Rect* filterSlideRect) {
    std::wstring out;
    const Mat3x2 identity;
    auto collectList = [&](const std::vector<pptx::SlideElement>& list) {
        for (const auto& elem : list) collectElementText(elem, identity, 0, filterSlideRect, out);
    };
    if (slide.masterDecor) collectList(*slide.masterDecor);
    if (slide.layoutDecor) collectList(*slide.layoutDecor);
    collectList(slide.elements);
    return out;
}

float computeFitScale(const pptx::Presentation& pres, const Rect& viewport, float padDip) noexcept {
    const float slideW = (pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f;
    const float slideH = (pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f;
    const float availW = std::max(32.f, viewport.w - padDip * 2.f);
    const float availH = std::max(32.f, viewport.h - padDip * 2.f);
    return std::clamp(std::min(availW / slideW, availH / slideH), 0.1f, kMaxZoom);
}

float effectiveSlideScale(const pptx::Presentation& pres, const PptxViewState& st, const Rect& viewport) noexcept {
    return st.fitMode ? computeFitScale(pres, viewport) : std::clamp(st.zoom, kMinZoom, kMaxZoom);
}

void clampCanvasScroll(const pptx::Presentation& pres, PptxViewState& st, const Rect& viewport) noexcept {
    const float scale = effectiveSlideScale(pres, st, viewport);
    const float contentW = ((pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f) * scale + kCanvasPad * 2.f;
    const float contentH = ((pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f) * scale + kCanvasPad * 2.f;
    st.scrollX = std::clamp(st.scrollX, 0.f, std::max(0.f, contentW - viewport.w));
    st.scrollY = std::clamp(st.scrollY, 0.f, std::max(0.f, contentH - viewport.h));
}

Rect computeSlideWindowRect(const pptx::Presentation& pres, const PptxViewState& st, const Rect& viewport) noexcept {
    const float scale = effectiveSlideScale(pres, st, viewport);
    const float slideW = ((pres.slideWidthDip > 1.f) ? pres.slideWidthDip : 960.f) * scale;
    const float slideH = ((pres.slideHeightDip > 1.f) ? pres.slideHeightDip : 540.f) * scale;
    const float baseX = (slideW + kCanvasPad * 2.f <= viewport.w)
                            ? (viewport.x + (viewport.w - slideW) * 0.5f)
                            : (viewport.x + kCanvasPad - st.scrollX);
    const float baseY = (slideH + kCanvasPad * 2.f <= viewport.h)
                            ? (viewport.y + (viewport.h - slideH) * 0.5f)
                            : (viewport.y + kCanvasPad - st.scrollY);
    return Rect{ baseX, baseY, slideW, slideH };
}

}  // namespace el::ui::pptx_detail
