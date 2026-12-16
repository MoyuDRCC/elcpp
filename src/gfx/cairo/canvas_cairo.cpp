// Canvas 的 Cairo 实现：独立状态栈（抗交错压栈）、行→列矩阵转置、像素对齐、9-slice 柔化阴影、5 层镂空图标。
#include "el/core/log.h"
#include "el/gfx/canvas.h"
#include "duotone_icons.h"
#include "icon_layers.h"
#include "shadow_blur.h"
#include "text_layout_pango.h"

#include <cairo/cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::detail {
namespace {

constexpr size_t kShadowCacheLimit = 32;
constexpr size_t kIconMaskCacheLimit = 256;
constexpr float kIconSpace = 24.f;
constexpr float kDuotoneSpace = 16.f;
constexpr float kIconSubtleAlpha = 0.16f;
constexpr double kPi = 3.14159265358979323846;

// 行向量约定下的矩阵复合：p' = p * a * b（与 canvas_d2d.cpp 一致）
Mat3x2 multiply(const Mat3x2& a, const Mat3x2& b) {
    Mat3x2 m;
    m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
    m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
    m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
    m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
    m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
    m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
    return m;
}

bool isIdentity(const Mat3x2& m) {
    return m.m11 == 1.f && m.m12 == 0.f && m.m21 == 0.f && m.m22 == 1.f && m.dx == 0.f && m.dy == 0.f;
}

// 行向量 Mat3x2 → 列向量 cairo_matrix_t（m12/m21 转置，外层左乘 dpiScale）
cairo_matrix_t toCairoMatrix(const Mat3x2& m, float scale) {
    cairo_matrix_t cm;
    cm.xx = static_cast<double>(m.m11 * scale);
    cm.yx = static_cast<double>(m.m12 * scale);
    cm.xy = static_cast<double>(m.m21 * scale);
    cm.yy = static_cast<double>(m.m22 * scale);
    cm.x0 = static_cast<double>(m.dx * scale);
    cm.y0 = static_cast<double>(m.dy * scale);
    return cm;
}

void setColor(cairo_t* cr, Color c, float alphaMul = 1.f) {
    cairo_set_source_rgba(cr, static_cast<double>(c.r()) / 255.0, static_cast<double>(c.g()) / 255.0,
                          static_cast<double>(c.b()) / 255.0,
                          (static_cast<double>(c.a()) / 255.0) * static_cast<double>(alphaMul));
}

void emitPath(cairo_t* cr, const Path& path) {
    cairo_new_path(cr);
    for (const Path::Cmd& cmd : path.cmds()) {
        switch (cmd.kind) {
            case Path::Kind::MoveTo:
                cairo_move_to(cr, cmd.pts[0].x, cmd.pts[0].y);
                break;
            case Path::Kind::LineTo:
                cairo_line_to(cr, cmd.pts[0].x, cmd.pts[0].y);
                break;
            case Path::Kind::CubicTo:
                cairo_curve_to(cr, cmd.pts[0].x, cmd.pts[0].y, cmd.pts[1].x, cmd.pts[1].y, cmd.pts[2].x, cmd.pts[2].y);
                break;
            case Path::Kind::Close:
                cairo_close_path(cr);
                break;
        }
    }
}

void emitRoundRectPath(cairo_t* cr, const Rect& r, const Corners& radii) {
    const float w = std::max(0.f, r.w);
    const float h = std::max(0.f, r.h);
    const float limit = std::min(w, h) * 0.5f;
    const double tl = std::min(std::max(0.f, radii.tl), limit);
    const double tr = std::min(std::max(0.f, radii.tr), limit);
    const double br = std::min(std::max(0.f, radii.br), limit);
    const double bl = std::min(std::max(0.f, radii.bl), limit);
    const double x0 = r.x;
    const double y0 = r.y;
    const double x1 = r.x + w;
    const double y1 = r.y + h;

    cairo_new_path(cr);
    if (tl <= 0.0 && tr <= 0.0 && br <= 0.0 && bl <= 0.0) {
        cairo_rectangle(cr, x0, y0, w, h);
        return;
    }
    cairo_move_to(cr, x0 + tl, y0);
    cairo_line_to(cr, x1 - tr, y0);
    if (tr > 0.0) cairo_arc(cr, x1 - tr, y0 + tr, tr, -kPi * 0.5, 0.0);
    cairo_line_to(cr, x1, y1 - br);
    if (br > 0.0) cairo_arc(cr, x1 - br, y1 - br, br, 0.0, kPi * 0.5);
    cairo_line_to(cr, x0 + bl, y1);
    if (bl > 0.0) cairo_arc(cr, x0 + bl, y1 - bl, bl, kPi * 0.5, kPi);
    cairo_line_to(cr, x0, y0 + tl);
    if (tl > 0.0) cairo_arc(cr, x0 + tl, y0 + tl, tl, kPi, kPi * 1.5);
    cairo_close_path(cr);
}

cairo_pattern_t* createLinearPattern(const LinearGradient& grad) {
    if (grad.count == 0) return nullptr;
    cairo_pattern_t* pat = cairo_pattern_create_linear(grad.start.x, grad.start.y, grad.end.x, grad.end.y);
    if (!pat) return nullptr;
    for (uint8_t i = 0; i < grad.count && i < 4; ++i) {
        const Color c = grad.stops[i].color;
        cairo_pattern_add_color_stop_rgba(pat, static_cast<double>(grad.stops[i].pos),
                                          static_cast<double>(c.r()) / 255.0, static_cast<double>(c.g()) / 255.0,
                                          static_cast<double>(c.b()) / 255.0, static_cast<double>(c.a()) / 255.0);
    }
    return pat;
}

struct ClipRecord {
    bool round = false;
    bool hasPath = false;
    Rect rect;
    Corners radii;
    Path path;
    Mat3x2 transform;
    int groupDepth = 0;
};

struct ShadowTileKey {
    int radiusQ = 0;
    int blurQ = 0;
    uint32_t rgb = 0;
    bool operator==(const ShadowTileKey& o) const {
        return radiusQ == o.radiusQ && blurQ == o.blurQ && rgb == o.rgb;
    }
};

struct ShadowTileKeyHash {
    size_t operator()(const ShadowTileKey& k) const {
        size_t h = static_cast<size_t>(k.radiusQ) * 2654435761u;
        h ^= static_cast<size_t>(k.blurQ) * 2246822519u + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h ^ (static_cast<size_t>(k.rgb) * 3266489917u);
    }
};

struct ShadowTileCairo {
    std::vector<uint32_t> pixels;  // Cairo 表面借用该缓冲，析构顺序先 surface 后 vector
    cairo_surface_t* surface = nullptr;
    int side = 0;
    int corner = 0;
    int pad = 0;

    ~ShadowTileCairo() {
        if (surface) cairo_surface_destroy(surface);
    }
    ShadowTileCairo() = default;
    ShadowTileCairo(const ShadowTileCairo&) = delete;
    ShadowTileCairo& operator=(const ShadowTileCairo&) = delete;
    ShadowTileCairo(ShadowTileCairo&& o) noexcept
        : pixels(std::move(o.pixels)), surface(o.surface), side(o.side), corner(o.corner), pad(o.pad) {
        o.surface = nullptr;
    }
    ShadowTileCairo& operator=(ShadowTileCairo&& o) noexcept {
        if (this != &o) {
            if (surface) cairo_surface_destroy(surface);
            pixels = std::move(o.pixels);
            surface = o.surface;
            side = o.side;
            corner = o.corner;
            pad = o.pad;
            o.surface = nullptr;
        }
        return *this;
    }
};

struct IconMaskKey {
    std::wstring name;
    int sizePx = 0;
    bool operator==(const IconMaskKey& o) const { return sizePx == o.sizePx && name == o.name; }
};

struct IconMaskKeyHash {
    size_t operator()(const IconMaskKey& k) const {
        size_t h = 1469598103934665603ull;
        for (wchar_t c : k.name) {
            h ^= static_cast<size_t>(c);
            h *= 1099511628211ull;
        }
        return h ^ (static_cast<size_t>(k.sizePx) * 2654435761u);
    }
};

struct IconMaskEntry {
    IconMaskKey key;
    cairo_surface_t* alphaMask = nullptr;  // CAIRO_FORMAT_A8，含 5 层镂空合成结果

    ~IconMaskEntry() {
        if (alphaMask) cairo_surface_destroy(alphaMask);
    }
    IconMaskEntry(IconMaskKey k, cairo_surface_t* m) : key(std::move(k)), alphaMask(m) {}
    IconMaskEntry(const IconMaskEntry&) = delete;
    IconMaskEntry& operator=(const IconMaskEntry&) = delete;
};

struct DuotoneMaskPiece {
    cairo_surface_t* alphaMask = nullptr;
    uint8_t tone = 0;
};

struct DuotoneMaskEntry {
    IconMaskKey key;
    std::vector<DuotoneMaskPiece> pieces;

    ~DuotoneMaskEntry() {
        for (DuotoneMaskPiece& p : pieces) {
            if (p.alphaMask) cairo_surface_destroy(p.alphaMask);
        }
    }
    explicit DuotoneMaskEntry(IconMaskKey k) : key(std::move(k)) {}
    DuotoneMaskEntry(const DuotoneMaskEntry&) = delete;
    DuotoneMaskEntry& operator=(const DuotoneMaskEntry&) = delete;
};

}  // namespace

class CanvasCairo final : public Canvas {
public:
    CanvasCairo(float dpi, bool grayscaleText) : scale_(dpi / 96.f), grayscaleText_(grayscaleText) {
        transformStack_.push_back(Mat3x2{});
    }

    ~CanvasCairo() override {
        clearCaches();
        if (cr_) cairo_destroy(cr_);
    }

    // 每帧绑定到当前后缓冲 surface，清空旧帧状态栈并按 clearColor 清屏
    void beginOnSurface(cairo_surface_t* surface, float dpi, Color clearColor) {
        if (cr_) {
            cairo_destroy(cr_);
            cr_ = nullptr;
        }
        const float nextScale = dpi > 0.f ? (dpi / 96.f) : 1.f;
        if (std::fabs(nextScale - scale_) > 1e-4f) {
            iconMasks_.clear();
            iconMaskIndex_.clear();
        }
        scale_ = nextScale;
        cr_ = cairo_create(surface);
        cairo_set_antialias(cr_, CAIRO_ANTIALIAS_DEFAULT);
        cairo_set_line_cap(cr_, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr_, CAIRO_LINE_JOIN_ROUND);

        transformStack_.clear();
        transformStack_.push_back(Mat3x2{});
        clipStack_.clear();
        opacityStack_.clear();
        groupDepth_ = 0;

        cairo_save(cr_);
        cairo_identity_matrix(cr_);
        cairo_set_operator(cr_, CAIRO_OPERATOR_SOURCE);
        setColor(cr_, clearColor, 1.f);
        cairo_paint(cr_);
        cairo_restore(cr_);

        applyCurrentMatrix();
        applyFontOptions();
    }

    void endFrame() {
        if (cr_) {
            cairo_destroy(cr_);
            cr_ = nullptr;
        }
    }

    void setGrayscaleText(bool grayscale) {
        grayscaleText_ = grayscale;
        if (cr_) applyFontOptions();
    }

    void clearCaches() {
        shadowTiles_.clear();
        iconMasks_.clear();
        iconMaskIndex_.clear();
    }

    // ---- 状态栈（三条独立，抗交错压栈） ----

    void pushClip(const Rect& r) override {
        if (!cr_) return;
        const Rect snapped = snapRect(r);
        clipStack_.push_back(ClipRecord{ false, false, snapped, Corners{}, Path{}, transformStack_.back(), groupDepth_ });
        cairo_new_path(cr_);
        cairo_rectangle(cr_, snapped.x, snapped.y, std::max(0.f, snapped.w), std::max(0.f, snapped.h));
        cairo_clip(cr_);
    }

    void pushRoundRectClip(const Rect& r, const Corners& radii) override {
        if (!cr_) return;
        const Rect snapped = snapRect(r);
        clipStack_.push_back(ClipRecord{ true, false, snapped, radii, Path{}, transformStack_.back(), groupDepth_ });
        emitRoundRectPath(cr_, snapped, radii);
        cairo_clip(cr_);
    }

    void pushPathClip(const Path& path, const Rect& bounds) override {
        if (!cr_) return;
        if (path.empty()) {
            pushClip(bounds);
            return;
        }
        clipStack_.push_back(ClipRecord{ false, true, bounds, Corners{}, path, transformStack_.back(), groupDepth_ });
        const bool evenOdd = (path.fillRule() == FillRule::EvenOdd);
        if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_EVEN_ODD);
        emitPath(cr_, path);
        cairo_clip(cr_);
        if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
    }

    void popClip() override {
        if (!cr_ || clipStack_.empty()) return;
        clipStack_.pop_back();
        rebuildCurrentGroupClips();
    }

    void pushOpacity(float opacity) override {
        pushOpacity(opacity, Rect{});
    }

    void pushOpacity(float opacity, const Rect& bounds) override {
        if (!cr_) return;
        const bool bounded = std::isfinite(bounds.x) && std::isfinite(bounds.y) &&
                             std::isfinite(bounds.w) && std::isfinite(bounds.h) &&
                             bounds.w > 0.f && bounds.h > 0.f;
        if (bounded) {
            // 先按紧致边界裁切再 cairo_push_group，使离屏图像表面仅覆盖目标区域而非整窗
            cairo_save(cr_);
            cairo_new_path(cr_);
            cairo_rectangle(cr_, bounds.x, bounds.y, bounds.w, bounds.h);
            cairo_clip(cr_);
        }
        opacityStack_.push_back(OpacityEntry{ std::clamp(opacity, 0.f, 1.f), bounded });
        ++groupDepth_;
        cairo_push_group(cr_);
        applyCurrentMatrix();
    }

    void popOpacity() override {
        if (!cr_ || opacityStack_.empty()) return;
        const OpacityEntry entry = opacityStack_.back();
        opacityStack_.pop_back();
        --groupDepth_;
        cairo_pattern_t* group = cairo_pop_group(cr_);
        if (entry.bounded) cairo_restore(cr_);
        // 交错压栈保护：恢复外层逻辑裁剪后再合成源组（源模式矩阵已锁定在设备坐标不受影响）
        rebuildCurrentGroupClips();
        cairo_set_source(cr_, group);
        cairo_pattern_destroy(group);
        cairo_paint_with_alpha(cr_, static_cast<double>(entry.alpha));
    }

    void pushTransform(const Mat3x2& m) override {
        transformStack_.push_back(multiply(m, transformStack_.back()));
        if (cr_) applyCurrentMatrix();
    }

    void popTransform() override {
        if (transformStack_.size() > 1) transformStack_.pop_back();
        if (cr_) applyCurrentMatrix();
    }

    // ---- 几何 ----

    void fillRect(const Rect& r, Color color) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
        const Rect s = snapRect(r);
        cairo_new_path(cr_);
        cairo_rectangle(cr_, s.x, s.y, s.w, s.h);
        setColor(cr_, color);
        cairo_fill(cr_);
    }

    void fillRoundRect(const Rect& r, float radius, Color color) override {
        fillRoundRect(r, Corners(radius), color);
    }

    void fillRoundRect(const Rect& r, const Corners& radii, Color color) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
        emitRoundRectPath(cr_, snapRect(r), radii);
        setColor(cr_, color);
        cairo_fill(cr_);
    }

    void strokeRoundRect(const Rect& r, float radius, Color color, float width) override {
        strokeRoundRect(r, Corners(radius), color, width);
    }

    void strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || width <= 0.f || color.a() == 0) return;
        const float inset = width * 0.5f;
        const Corners inner{
            radii.tl > 0.f ? std::max(0.f, radii.tl - inset) : 0.f,
            radii.tr > 0.f ? std::max(0.f, radii.tr - inset) : 0.f,
            radii.br > 0.f ? std::max(0.f, radii.br - inset) : 0.f,
            radii.bl > 0.f ? std::max(0.f, radii.bl - inset) : 0.f,
        };
        emitRoundRectPath(cr_, strokeRect(r, width), inner);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
    }

    void fillPath(const Path& path, Color color) override {
        if (!cr_ || path.empty() || color.a() == 0) return;
        emitPath(cr_, path);
        const bool evenOdd = (path.fillRule() == FillRule::EvenOdd);
        cairo_set_fill_rule(cr_, evenOdd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
        setColor(cr_, color);
        cairo_fill(cr_);
        if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
    }

    void strokePath(const Path& path, Color color, float width) override {
        if (!cr_ || path.empty() || width <= 0.f || color.a() == 0) return;
        emitPath(cr_, path);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
    }

    void fillPathGradient(const Path& path, const LinearGradient& grad) override {
        if (!cr_ || path.empty() || grad.count == 0) return;
        cairo_pattern_t* pat = createLinearPattern(grad);
        if (!pat) return;
        emitPath(cr_, path);
        const bool evenOdd = (path.fillRule() == FillRule::EvenOdd);
        cairo_set_fill_rule(cr_, evenOdd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
        cairo_set_source(cr_, pat);
        cairo_fill(cr_);
        if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
        cairo_pattern_destroy(pat);
    }

    void strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) override {
        if (!cr_ || path.empty() || width <= 0.f || color.a() == 0) return;
        cairo_save(cr_);
        const double dashes[2] = { std::max(0.5, static_cast<double>(dashLen)),
                                   std::max(0.5, static_cast<double>(gapLen)) };
        cairo_set_dash(cr_, dashes, 2, 0.0);
        cairo_set_line_cap(cr_, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr_, CAIRO_LINE_JOIN_ROUND);
        emitPath(cr_, path);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
        cairo_restore(cr_);
    }

    void fillEllipse(const Rect& r, Color color) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
        const Rect s = snapRect(r);
        cairo_save(cr_);
        cairo_translate(cr_, s.x + s.w * 0.5, s.y + s.h * 0.5);
        cairo_scale(cr_, s.w * 0.5, s.h * 0.5);
        cairo_new_path(cr_);
        cairo_arc(cr_, 0.0, 0.0, 1.0, 0.0, 2.0 * kPi);
        cairo_restore(cr_);
        setColor(cr_, color);
        cairo_fill(cr_);
    }

    void fillRectGradient(const Rect& r, const LinearGradient& grad) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || grad.count == 0) return;
        cairo_pattern_t* pat = createLinearPattern(grad);
        if (!pat) return;
        const Rect s = snapRect(r);
        cairo_new_path(cr_);
        cairo_rectangle(cr_, s.x, s.y, s.w, s.h);
        cairo_set_source(cr_, pat);
        cairo_fill(cr_);
        cairo_pattern_destroy(pat);
    }

    void fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || grad.count == 0) return;
        cairo_pattern_t* pat = createLinearPattern(grad);
        if (!pat) return;
        emitRoundRectPath(cr_, snapRect(r), radii);
        cairo_set_source(cr_, pat);
        cairo_fill(cr_);
        cairo_pattern_destroy(pat);
    }

    void strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad,
                                 float width) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || width <= 0.f || grad.count == 0) return;
        cairo_pattern_t* pat = createLinearPattern(grad);
        if (!pat) return;
        const Rect sr = strokeRect(r, width);
        const float inset = std::max(0.f, sr.x - snapRect(r).x);
        const Corners adj{ std::max(0.f, radii.tl - inset), std::max(0.f, radii.tr - inset),
                           std::max(0.f, radii.br - inset), std::max(0.f, radii.bl - inset) };
        emitRoundRectPath(cr_, sr, adj);
        cairo_set_source(cr_, pat);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
        cairo_pattern_destroy(pat);
    }

    void strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width, float dashLen,
                               float gapLen) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || width <= 0.f || color.a() == 0) return;
        cairo_save(cr_);
        const double dashes[2] = { std::max(0.5, static_cast<double>(dashLen)),
                                   std::max(0.5, static_cast<double>(gapLen)) };
        cairo_set_dash(cr_, dashes, 2, 0.0);
        cairo_set_line_cap(cr_, CAIRO_LINE_CAP_BUTT);
        emitRoundRectPath(cr_, strokeRect(r, width), radii);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
        cairo_restore(cr_);
    }

    void drawLineDashed(const Point& a, const Point& b, Color color, float width, float dashLen,
                        float gapLen) override {
        if (!cr_ || width <= 0.f || color.a() == 0) return;
        Point p0 = a, p1 = b;
        snapLineEndpoints(p0, p1, width);
        cairo_save(cr_);
        const double dashes[2] = { std::max(0.5, static_cast<double>(dashLen)),
                                   std::max(0.5, static_cast<double>(gapLen)) };
        cairo_set_dash(cr_, dashes, 2, 0.0);
        cairo_set_line_cap(cr_, CAIRO_LINE_CAP_BUTT);
        cairo_new_path(cr_);
        cairo_move_to(cr_, p0.x, p0.y);
        cairo_line_to(cr_, p1.x, p1.y);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
        cairo_restore(cr_);
    }

    void drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                    bool opaqueCaster = false) override {
        if (!cr_ || r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
        const double alpha = static_cast<double>(color.a()) / 255.0;
        const Rect box = r.offset(0.f, offsetY).inset(-spread);
        if (box.w <= 0.f || box.h <= 0.f) return;
        const float rad = std::min(std::max(0.f, radius + spread), std::min(box.w, box.h) * 0.5f);
        const ShadowTileCairo* tile = shadowTile(rad, blur, color.argb);
        if (!tile || !tile->surface) return;

        const float pad = static_cast<float>(tile->pad);
        const float dstL = box.x - pad;
        const float dstT = box.y - pad;
        const float dstR = box.right() + pad;
        const float dstB = box.bottom() + pad;
        const float dstW = dstR - dstL;
        const float dstH = dstB - dstT;
        const float srcS = static_cast<float>(tile->side);
        const float srcC = static_cast<float>(tile->corner);
        const float dstCx = std::min(srcC, dstW * 0.5f);
        const float dstCy = std::min(srcC, dstH * 0.5f);
        const float sx[4] = { 0.f, srcC, srcS - srcC, srcS };
        const float sy[4] = { 0.f, srcC, srcS - srcC, srcS };
        float dx[4] = { dstL, dstL + dstCx, dstR - dstCx, dstR };
        float dy[4] = { dstT, dstT + dstCy, dstB - dstCy, dstB };
        if (identityTransform()) {
            for (int i = 0; i < 4; ++i) {
                dx[i] = std::round(dx[i] * scale_) / scale_;
                dy[i] = std::round(dy[i] * scale_) / scale_;
            }
        }

        // 非实底投影按主体真实圆角轮廓做奇偶规则外侧裁剪（内缩 0.5 DIP），防止半透明/毛玻璃浮层内缘透出阴影；
        // 实底卡片紧接着会覆盖内部，直接跳过昂贵的路径裁剪
        cairo_save(cr_);
        const Rect cutR = r.inset(0.5f);
        if (!opaqueCaster && cutR.w > 0.f && cutR.h > 0.f) {
            const float cutRad = std::min(std::max(0.f, radius - 0.5f), std::min(cutR.w, cutR.h) * 0.5f);
            emitRoundRectPath(cr_, cutR, Corners(cutRad));
            cairo_rectangle(cr_, dstL, dstT, dstW, dstH);
            cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_EVEN_ODD);
            cairo_clip(cr_);
            cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
        }

        for (int row = 0; row < 3; ++row) {
            const float swH = sy[row + 1] - sy[row];
            const float dwH = dy[row + 1] - dy[row];
            if (dwH <= 0.f || swH <= 0.f) continue;
            for (int col = 0; col < 3; ++col) {
                const float swW = sx[col + 1] - sx[col];
                const float dwW = dx[col + 1] - dx[col];
                if (dwW <= 0.f || swW <= 0.f) continue;

                cairo_save(cr_);
                // 9-slice 内部接缝禁用边缘抗锯齿裁剪，彻底消除半像素细缝
                cairo_set_antialias(cr_, CAIRO_ANTIALIAS_NONE);
                cairo_new_path(cr_);
                cairo_rectangle(cr_, dx[col], dy[row], dwW, dwH);
                cairo_clip(cr_);

                cairo_translate(cr_, dx[col], dy[row]);
                cairo_scale(cr_, static_cast<double>(dwW) / swW, static_cast<double>(dwH) / swH);
                cairo_set_source_surface(cr_, tile->surface, -sx[col], -sy[row]);
                cairo_pattern_t* pat = cairo_get_source(cr_);
                cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
                cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
                cairo_paint_with_alpha(cr_, alpha);
                cairo_restore(cr_);
            }
        }
        cairo_restore(cr_);
    }

    void drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) override {
        if (!cr_ || !img.valid() || dst.w <= 0.f || dst.h <= 0.f || opacity <= 0.f) return;
        auto* surf = static_cast<cairo_surface_t*>(img.resource);
        const int imgW = cairo_image_surface_get_width(surf);
        const int imgH = cairo_image_surface_get_height(surf);
        if (imgW <= 0 || imgH <= 0) return;

        const Rect target = snapRect(dst);
        const Rect source = src.empty() ? Rect{ 0.f, 0.f, static_cast<float>(imgW), static_cast<float>(imgH) } : src;
        if (source.w <= 0.f || source.h <= 0.f) return;

        cairo_save(cr_);
        cairo_new_path(cr_);
        cairo_rectangle(cr_, target.x, target.y, target.w, target.h);
        cairo_clip(cr_);

        cairo_translate(cr_, target.x, target.y);
        cairo_scale(cr_, static_cast<double>(target.w) / source.w, static_cast<double>(target.h) / source.h);
        cairo_set_source_surface(cr_, surf, -source.x, -source.y);
        cairo_pattern_t* pat = cairo_get_source(cr_);
        cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
        cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
        cairo_paint_with_alpha(cr_, static_cast<double>(std::clamp(opacity, 0.f, 1.f)));
        cairo_restore(cr_);
    }

    void drawText(const TextLayout& layout, const Point& pos, Color color) override {
        if (!cr_ || color.a() == 0) return;
        const TextLayoutPango& tl = asLayoutPango(layout);
        if (!tl.native()) return;
        float x = pos.x;
        float y = pos.y + tl.topOffset();
        if (identityTransform()) {
            x = std::round(x * scale_) / scale_;
            y = std::round(y * scale_) / scale_;
        }
        cairo_save(cr_);
        setColor(cr_, color);
        cairo_move_to(cr_, x, y);
        // 严禁调用 pango_cairo_update_layout：它会把当前 cr_ 的 CTM（含旋转/缩放动画）写回共享的 PangoContext
        pango_cairo_show_layout(cr_, tl.native());
        cairo_restore(cr_);
    }

    void drawLine(const Point& a, const Point& b, Color color, float width) override {
        if (!cr_ || width <= 0.f || color.a() == 0) return;
        Point p0 = a, p1 = b;
        snapLineEndpoints(p0, p1, width);
        cairo_new_path(cr_);
        cairo_move_to(cr_, p0.x, p0.y);
        cairo_line_to(cr_, p1.x, p1.y);
        setColor(cr_, color);
        cairo_set_line_width(cr_, width);
        cairo_stroke(cr_);
    }

    void drawSvg(const SvgRef& svg, const Rect& dst, Color color) override {
        if (!cr_ || dst.w <= 0.f || dst.h <= 0.f || color.a() == 0) return;
        if (!svg.name || !*svg.name) return;
        if (svg.style == IconStyle::Duotone) {
            drawDuotoneSvg(svg, dst, color);
            return;
        }

        const float minSide = std::min(dst.w, dst.h);
        const int sizePx = std::max(1, static_cast<int>(std::lround(minSide * scale_)));
        cairo_surface_t* mask = iconMask(svg.name, minSide, sizePx);
        if (!mask) {
            logMessage(LogLevel::Warn, "gfx  ", "unknown icon | code=6002");
            fillRect(Rect{ dst.x + (dst.w - minSide) * 0.5f, dst.y + (dst.h - minSide) * 0.5f, minSide, minSide },
                     color);
            return;
        }
        float tx = dst.x + (dst.w - minSide) * 0.5f;
        float ty = dst.y + (dst.h - minSide) * 0.5f;
        if (identityTransform()) {
            tx = std::round(tx * scale_) / scale_;
            ty = std::round(ty * scale_) / scale_;
        }
        cairo_save(cr_);
        cairo_translate(cr_, tx, ty);
        const double invScale = static_cast<double>(minSide) / static_cast<double>(sizePx);
        cairo_scale(cr_, invScale, invScale);
        setColor(cr_, color);
        cairo_mask_surface(cr_, mask, 0.0, 0.0);
        cairo_restore(cr_);
    }

    float dpiScale() const override { return scale_; }

private:
    bool identityTransform() const { return isIdentity(transformStack_.back()); }

    Rect snapRect(const Rect& r) const {
        if (!identityTransform()) return r;
        const float x0 = std::round(r.x * scale_) / scale_;
        const float y0 = std::round(r.y * scale_) / scale_;
        const float x1 = std::round(r.right() * scale_) / scale_;
        const float y1 = std::round(r.bottom() * scale_) / scale_;
        return Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) };
    }

    Rect strokeRect(const Rect& r, float width) const {
        const Rect base = snapRect(r);
        const float inset = width * 0.5f;
        return Rect{ base.x + inset, base.y + inset, std::max(0.f, base.w - width), std::max(0.f, base.h - width) };
    }

    void snapLineEndpoints(Point& p0, Point& p1, float width) const {
        if (!identityTransform()) return;
        const int physW = std::max(1, static_cast<int>(std::lround(width * scale_)));
        const float offset = (physW & 1) ? (0.5f / scale_) : 0.f;
        if (p0.y == p1.y) {
            const float y = std::round(p0.y * scale_) / scale_ + offset;
            p0 = { std::round(p0.x * scale_) / scale_, y };
            p1 = { std::round(p1.x * scale_) / scale_, y };
        } else if (p0.x == p1.x) {
            const float x = std::round(p0.x * scale_) / scale_ + offset;
            p0 = { x, std::round(p0.y * scale_) / scale_ };
            p1 = { x, std::round(p1.y * scale_) / scale_ };
        } else {
            p0 = { std::round(p0.x * scale_) / scale_, std::round(p0.y * scale_) / scale_ };
            p1 = { std::round(p1.x * scale_) / scale_, std::round(p1.y * scale_) / scale_ };
        }
    }

    void applyCurrentMatrix() {
        const cairo_matrix_t cm = toCairoMatrix(transformStack_.back(), scale_);
        cairo_set_matrix(cr_, &cm);
    }

    void applyFontOptions() {
        cairo_font_options_t* opts = cairo_font_options_create();
        cairo_font_options_set_antialias(opts, grayscaleText_ ? CAIRO_ANTIALIAS_GRAY : CAIRO_ANTIALIAS_SUBPIXEL);
        if (!grayscaleText_) cairo_font_options_set_subpixel_order(opts, CAIRO_SUBPIXEL_ORDER_RGB);
        cairo_font_options_set_hint_style(opts, CAIRO_HINT_STYLE_SLIGHT);
        cairo_font_options_set_hint_metrics(opts, CAIRO_HINT_METRICS_ON);
        cairo_set_font_options(cr_, opts);
        cairo_font_options_destroy(opts);
    }

    void rebuildCurrentGroupClips() {
        cairo_reset_clip(cr_);
        for (const ClipRecord& clip : clipStack_) {
            if (clip.groupDepth < groupDepth_) continue;
            const cairo_matrix_t cm = toCairoMatrix(clip.transform, scale_);
            cairo_set_matrix(cr_, &cm);
            if (clip.hasPath) {
                const bool evenOdd = (clip.path.fillRule() == FillRule::EvenOdd);
                if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_EVEN_ODD);
                emitPath(cr_, clip.path);
                cairo_clip(cr_);
                if (evenOdd) cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_WINDING);
                continue;
            } else if (clip.round) {
                emitRoundRectPath(cr_, clip.rect, clip.radii);
            } else {
                cairo_new_path(cr_);
                cairo_rectangle(cr_, clip.rect.x, clip.rect.y, std::max(0.f, clip.rect.w),
                                std::max(0.f, clip.rect.h));
            }
            cairo_clip(cr_);
        }
        applyCurrentMatrix();
    }

    const ShadowTileCairo* shadowTile(float radius, float blur, uint32_t rgb) {
        const float clampedR = std::clamp(radius, 0.f, 48.f);
        const float clampedB = std::clamp(blur, 1.f, 36.f);
        const ShadowTileKey key{ static_cast<int>(std::lround(clampedR * 2.f)),
                                 static_cast<int>(std::lround(clampedB * 2.f)), rgb & 0x00FFFFFFu };
        const auto it = shadowTiles_.find(key);
        if (it != shadowTiles_.end()) return &it->second;
        if (shadowTiles_.size() >= kShadowCacheLimit) shadowTiles_.clear();

        ShadowPixels generated = generateShadowPixels(static_cast<float>(key.radiusQ) * 0.5f,
                                                      static_cast<float>(key.blurQ) * 0.5f, key.rgb);
        ShadowTileCairo tile;
        tile.pixels = std::move(generated.bgraPremul);
        tile.side = generated.side;
        tile.corner = generated.corner;
        tile.pad = generated.pad;
        auto [inserted, _] = shadowTiles_.emplace(key, std::move(tile));
        ShadowTileCairo& stored = inserted->second;
        stored.surface = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(stored.pixels.data()),
                                                             CAIRO_FORMAT_ARGB32, stored.side, stored.side,
                                                             stored.side * 4);
        if (!stored.surface || cairo_surface_status(stored.surface) != CAIRO_STATUS_SUCCESS) {
            if (stored.surface) {
                cairo_surface_destroy(stored.surface);
                stored.surface = nullptr;
            }
            return nullptr;
        }
        return &stored;
    }

    // 5 层图标离屏光栅化为 A8 alpha 掩码（完整支持 cutout / cutoutStroke 布尔镂空与光学线宽补偿）
    cairo_surface_t* iconMask(const wchar_t* name, float minSideDip, int sizePx) {
        IconMaskKey key{ std::wstring(name), sizePx };
        const auto hit = iconMaskIndex_.find(key);
        if (hit != iconMaskIndex_.end()) {
            iconMasks_.splice(iconMasks_.begin(), iconMasks_, hit->second);
            return hit->second->alphaMask;
        }

        IconLayers layers;
        if (!lookupIconLayers(name, &layers)) return nullptr;

        cairo_surface_t* mask = cairo_image_surface_create(CAIRO_FORMAT_A8, sizePx, sizePx);
        if (!mask || cairo_surface_status(mask) != CAIRO_STATUS_SUCCESS) {
            if (mask) cairo_surface_destroy(mask);
            return nullptr;
        }
        cairo_t* mcr = cairo_create(mask);
        cairo_set_antialias(mcr, CAIRO_ANTIALIAS_BEST);
        cairo_set_line_cap(mcr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(mcr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_fill_rule(mcr, CAIRO_FILL_RULE_WINDING);
        const double k = static_cast<double>(sizePx) / static_cast<double>(kIconSpace);
        cairo_scale(mcr, k, k);

        // 1. 衬底（16% alpha）
        if (!layers.subtleFill.empty()) {
            emitPath(mcr, layers.subtleFill);
            cairo_set_source_rgba(mcr, 1.0, 1.0, 1.0, kIconSubtleAlpha);
            cairo_fill(mcr);
        }
        // 2. 主体填充 + cutout / cutoutStroke 布尔挖孔
        if (!layers.fill.empty()) {
            const bool hasCutout = !layers.cutout.empty() || !layers.cutoutStroke.empty();
            if (hasCutout) {
                cairo_push_group_with_content(mcr, CAIRO_CONTENT_ALPHA);
                emitPath(mcr, layers.fill);
                cairo_set_source_rgba(mcr, 1.0, 1.0, 1.0, 1.0);
                cairo_fill(mcr);
                cairo_set_operator(mcr, CAIRO_OPERATOR_DEST_OUT);
                if (!layers.cutout.empty()) {
                    emitPath(mcr, layers.cutout);
                    cairo_fill(mcr);
                }
                if (!layers.cutoutStroke.empty()) {
                    emitPath(mcr, layers.cutoutStroke);
                    cairo_set_line_width(mcr, layers.cutoutStrokeWidth);
                    cairo_stroke(mcr);
                }
                cairo_pop_group_to_source(mcr);
                cairo_set_operator(mcr, CAIRO_OPERATOR_OVER);
                cairo_paint(mcr);
            } else {
                emitPath(mcr, layers.fill);
                cairo_set_source_rgba(mcr, 1.0, 1.0, 1.0, 1.0);
                cairo_fill(mcr);
            }
        }
        // 3. 描边层（小尺寸光学线宽补偿）
        if (!layers.stroke.empty()) {
            const float opticalBoost =
                minSideDip < 20.f ? std::clamp(1.f + (20.f - minSideDip) * 0.025f, 1.f, 1.32f) : 1.f;
            emitPath(mcr, layers.stroke);
            cairo_set_source_rgba(mcr, 1.0, 1.0, 1.0, 1.0);
            cairo_set_line_width(mcr, static_cast<double>(layers.strokeWidth * opticalBoost));
            cairo_stroke(mcr);
        }
        cairo_destroy(mcr);

        if (iconMasks_.size() >= kIconMaskCacheLimit) {
            iconMaskIndex_.erase(iconMasks_.back().key);
            iconMasks_.pop_back();
        }
        iconMasks_.emplace_front(std::move(key), mask);
        iconMaskIndex_[iconMasks_.front().key] = iconMasks_.begin();
        return mask;
    }

    static double measureCairoPathLength(cairo_t* cr) {
        cairo_path_t* flat = cairo_copy_path_flat(cr);
        if (!flat) return 0.0;
        double len = 0.0;
        double cx = 0.0, cy = 0.0, sx = 0.0, sy = 0.0;
        for (int i = 0; i < flat->num_data; i += flat->data[i].header.length) {
            cairo_path_data_t* d = &flat->data[i];
            switch (d->header.type) {
                case CAIRO_PATH_MOVE_TO:
                    cx = sx = d[1].point.x;
                    cy = sy = d[1].point.y;
                    break;
                case CAIRO_PATH_LINE_TO:
                    len += std::hypot(d[1].point.x - cx, d[1].point.y - cy);
                    cx = d[1].point.x;
                    cy = d[1].point.y;
                    break;
                case CAIRO_PATH_CLOSE_PATH:
                    len += std::hypot(sx - cx, sy - cy);
                    cx = sx;
                    cy = sy;
                    break;
                default:
                    break;
            }
        }
        cairo_path_destroy(flat);
        return len;
    }

    static void renderDuotoneLayerAlpha(cairo_t* cr, const DuotoneLayer& L, float fitScale, float strokeProgress) {
        cairo_save(cr);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);

        if (L.clipCount > 0) {
            Path clipPath;
            appendDuotoneCmds(clipPath, L.clipOffset, L.clipCount);
            emitPath(cr, clipPath);
            cairo_clip(cr);
        }

        const bool hasCut = L.cutCount > 0;
        if (hasCut) {
            cairo_push_group_with_content(cr, CAIRO_CONTENT_ALPHA);
        }

        Path basePath;
        appendDuotoneCmds(basePath, L.cmdOffset, L.cmdCount);
        emitPath(cr, basePath);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
        if (L.strokeWidth > 0.f) {
            cairo_set_line_width(cr, static_cast<double>(L.strokeWidth / fitScale));
            if (strokeProgress < 0.995f) {
                const double totalLen = measureCairoPathLength(cr);
                if (totalLen > 0.0 && strokeProgress >= 0.01f) {
                    const double dashes[2] = { totalLen * strokeProgress, totalLen * 2.0 };
                    cairo_set_dash(cr, dashes, 2, 0.0);
                    cairo_stroke(cr);
                }
            } else {
                cairo_stroke(cr);
            }
        } else {
            cairo_fill(cr);
        }

        if (hasCut) {
            cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
            for (uint16_t ci = 0; ci < L.cutCount; ++ci) {
                const DuotoneCut& cut = kDuotoneCuts[L.cutOffset + ci];
                Path cutPath;
                appendDuotoneCmds(cutPath, cut.cmdOffset, cut.cmdCount);
                emitPath(cr, cutPath);
                if (cut.strokeWidth > 0.f) {
                    cairo_set_line_width(cr, static_cast<double>(cut.strokeWidth / fitScale));
                    cairo_stroke(cr);
                } else {
                    cairo_fill(cr);
                }
            }
            cairo_pop_group_to_source(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            cairo_paint(cr);
        }

        cairo_restore(cr);
    }

    static void eraseDuotoneGap(cairo_t* cr, const DuotoneLayer& L, float fitScale) {
        if (L.gap <= 0.f) return;
        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
        Path basePath;
        appendDuotoneCmds(basePath, L.cmdOffset, L.cmdCount);
        emitPath(cr, basePath);
        if (L.strokeWidth > 0.f) {
            cairo_set_line_width(cr, static_cast<double>((L.strokeWidth + L.gap * 2.f) / fitScale));
            cairo_stroke(cr);
        } else {
            cairo_fill_preserve(cr);
            cairo_set_line_width(cr, static_cast<double>((L.gap * 2.f) / fitScale));
            cairo_stroke(cr);
        }
        cairo_restore(cr);
    }

    const DuotoneMaskEntry* duotoneMaskEntry(const wchar_t* name, int sizePx) {
        IconMaskKey key{ std::wstring(name), sizePx };
        const auto hit = duotoneMaskIndex_.find(key);
        if (hit != duotoneMaskIndex_.end()) {
            duotoneMasks_.splice(duotoneMasks_.begin(), duotoneMasks_, hit->second);
            return &(*hit->second);
        }

        const DuotoneIconDef* def = lookupDuotoneIcon(name);
        if (!def) return nullptr;

        const float fitScale = def->scale > 0.f ? def->scale : 1.f;
        const double pxScale = static_cast<double>(sizePx) / static_cast<double>(kDuotoneSpace);

        struct TempPiece {
            cairo_surface_t* surf = nullptr;
            uint8_t tone = 0;
            uint8_t partId = 0;
        };
        std::vector<TempPiece> temp;
        temp.reserve(def->layerCount);

        for (uint16_t i = 0; i < def->layerCount; ++i) {
            const DuotoneLayer& L = kDuotoneLayers[def->layerOffset + i];
            if (L.motionOnly) continue;

            if (L.gap > 0.f) {
                for (TempPiece& prev : temp) {
                    if (prev.partId == L.partId || !prev.surf) continue;
                    cairo_t* pcr = cairo_create(prev.surf);
                    cairo_set_antialias(pcr, CAIRO_ANTIALIAS_BEST);
                    cairo_scale(pcr, pxScale, pxScale);
                    if (fitScale != 1.f) {
                        cairo_translate(pcr, 8.0, 8.0);
                        cairo_scale(pcr, fitScale, fitScale);
                        cairo_translate(pcr, -8.0, -8.0);
                    }
                    eraseDuotoneGap(pcr, L, fitScale);
                    cairo_destroy(pcr);
                }
            }

            cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_A8, sizePx, sizePx);
            if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
                if (surf) cairo_surface_destroy(surf);
                continue;
            }
            cairo_t* mcr = cairo_create(surf);
            cairo_set_antialias(mcr, CAIRO_ANTIALIAS_BEST);
            cairo_scale(mcr, pxScale, pxScale);
            if (fitScale != 1.f) {
                cairo_translate(mcr, 8.0, 8.0);
                cairo_scale(mcr, fitScale, fitScale);
                cairo_translate(mcr, -8.0, -8.0);
            }
            renderDuotoneLayerAlpha(mcr, L, fitScale, 1.f);
            cairo_destroy(mcr);
            temp.push_back(TempPiece{ surf, L.tone, L.partId });
        }

        if (duotoneMasks_.size() >= kIconMaskCacheLimit) {
            duotoneMaskIndex_.erase(duotoneMasks_.back().key);
            duotoneMasks_.pop_back();
        }
        duotoneMasks_.emplace_front(std::move(key));
        DuotoneMaskEntry& entry = duotoneMasks_.front();
        duotoneMaskIndex_[entry.key] = duotoneMasks_.begin();

        for (TempPiece& tp : temp) {
            entry.pieces.push_back(DuotoneMaskPiece{ tp.surf, tp.tone });
        }
        return &entry;
    }

    void drawDuotoneSvg(const SvgRef& svg, const Rect& dst, Color color) {
        const float minSide = std::min(dst.w, dst.h);
        const Color secondary = svg.secondaryColor.a() > 0
                                    ? svg.secondaryColor
                                    : deriveDuotoneSecondary(color, Color::rgb(0xFFFFFF), 0.4f);

        float tx = dst.x + (dst.w - minSide) * 0.5f;
        float ty = dst.y + (dst.h - minSide) * 0.5f;
        if (identityTransform()) {
            tx = std::round(tx * scale_) / scale_;
            ty = std::round(ty * scale_) / scale_;
        }

        const float anim = std::clamp(svg.animProgress, 0.f, 1.f);
        const DuotoneIconDef* def = lookupDuotoneIcon(svg.name);
        if (!def) {
            logMessage(LogLevel::Warn, "gfx  ", "unknown duotone icon | code=6002");
            fillRect(Rect{ dst.x + (dst.w - minSide) * 0.5f, dst.y + (dst.h - minSide) * 0.5f, minSide, minSide },
                     color);
            return;
        }

        if (anim <= 0.001f || def->moveCount == 0) {
            const int sizePx = std::max(1, static_cast<int>(std::lround(minSide * scale_)));
            const DuotoneMaskEntry* entry = duotoneMaskEntry(svg.name, sizePx);
            if (!entry) return;
            cairo_save(cr_);
            cairo_translate(cr_, tx, ty);
            const double invScale = static_cast<double>(minSide) / static_cast<double>(sizePx);
            cairo_scale(cr_, invScale, invScale);
            for (const DuotoneMaskPiece& piece : entry->pieces) {
                const Color paint = piece.tone == 0 ? color : secondary;
                if (paint.a() == 0 || !piece.alphaMask) continue;
                setColor(cr_, paint);
                cairo_mask_surface(cr_, piece.alphaMask, 0.0, 0.0);
            }
            cairo_restore(cr_);
            return;
        }

        // 动态姿态：按图层逐一离屏遮罩合成并支持相对 gap 裁切
        auto isSingular = [](const Mat3x2& m) {
            return std::fabs(m.m11 * m.m22 - m.m12 * m.m21) < 1e-5f;
        };
        const DuotonePose allPose = evalDuotonePose(*def, -1, anim, svg.animReturning);
        if (allPose.opacity <= 0.005f || isSingular(allPose.transform)) return;

        const float fitScale = def->scale > 0.f ? def->scale : 1.f;
        const double k = static_cast<double>(minSide) / static_cast<double>(kDuotoneSpace);
        std::vector<DuotonePose> poses(def->layerCount);
        for (uint16_t i = 0; i < def->layerCount; ++i) {
            poses[i] = evalDuotonePose(*def, static_cast<int16_t>(i), anim, svg.animReturning);
        }

        cairo_save(cr_);
        cairo_translate(cr_, tx, ty);
        cairo_scale(cr_, k, k);
        if (fitScale != 1.f) {
            cairo_translate(cr_, 8.0, 8.0);
            cairo_scale(cr_, fitScale, fitScale);
            cairo_translate(cr_, -8.0, -8.0);
        }
        const cairo_matrix_t allM = toCairoMatrix(allPose.transform, 1.f);
        cairo_transform(cr_, &allM);

        for (uint16_t i = 0; i < def->layerCount; ++i) {
            const DuotoneLayer& L = kDuotoneLayers[def->layerOffset + i];
            const DuotonePose& lp = poses[i];
            const float opacity = lp.opacity * allPose.opacity;
            if (opacity <= 0.005f || isSingular(lp.transform)) continue;

            const Color paint = L.tone == 0 ? color : secondary;
            if (paint.a() == 0) continue;

            cairo_push_group_with_content(cr_, CAIRO_CONTENT_ALPHA);
            cairo_save(cr_);
            const cairo_matrix_t lm = toCairoMatrix(lp.transform, 1.f);
            cairo_transform(cr_, &lm);
            renderDuotoneLayerAlpha(cr_, L, fitScale, lp.hasStrokeProgress ? lp.strokeProgress : 1.f);
            cairo_restore(cr_);

            for (uint16_t j = i + 1; j < def->layerCount; ++j) {
                const DuotoneLayer& U = kDuotoneLayers[def->layerOffset + j];
                if (U.gap <= 0.f || U.partId == L.partId || poses[j].opacity <= 0.15f ||
                    isSingular(poses[j].transform)) {
                    continue;
                }
                cairo_save(cr_);
                const cairo_matrix_t um = toCairoMatrix(poses[j].transform, 1.f);
                cairo_transform(cr_, &um);
                eraseDuotoneGap(cr_, U, fitScale);
                cairo_restore(cr_);
            }

            cairo_pattern_t* alphaPat = cairo_pop_group(cr_);
            if (alphaPat) {
                setColor(cr_, paint, opacity);
                cairo_mask(cr_, alphaPat);
                cairo_pattern_destroy(alphaPat);
            }
        }
        cairo_restore(cr_);
    }

    struct OpacityEntry {
        float alpha = 1.f;
        bool bounded = false;
    };
    cairo_t* cr_ = nullptr;
    float scale_ = 1.f;
    bool grayscaleText_ = false;
    int groupDepth_ = 0;
    std::vector<Mat3x2> transformStack_;
    std::vector<ClipRecord> clipStack_;
    std::vector<OpacityEntry> opacityStack_;
    std::unordered_map<ShadowTileKey, ShadowTileCairo, ShadowTileKeyHash> shadowTiles_;
    std::list<IconMaskEntry> iconMasks_;
    std::unordered_map<IconMaskKey, std::list<IconMaskEntry>::iterator, IconMaskKeyHash> iconMaskIndex_;
    std::list<DuotoneMaskEntry> duotoneMasks_;
    std::unordered_map<IconMaskKey, std::list<DuotoneMaskEntry>::iterator, IconMaskKeyHash> duotoneMaskIndex_;
};

Canvas* createCanvasCairo(float dpi, bool grayscaleText) { return new CanvasCairo(dpi, grayscaleText); }
void beginCanvasCairoFrame(Canvas* canvas, cairo_surface_t* surface, float dpi, Color clearColor) {
    static_cast<CanvasCairo*>(canvas)->beginOnSurface(surface, dpi, clearColor);
}
void endCanvasCairoFrame(Canvas* canvas) { static_cast<CanvasCairo*>(canvas)->endFrame(); }
void setCanvasCairoGrayscale(Canvas* canvas, bool grayscale) {
    static_cast<CanvasCairo*>(canvas)->setGrayscaleText(grayscale);
}

}  // namespace el::detail
