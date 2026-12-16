// Canvas 的 Direct2D 实现：状态栈映射、画刷/几何 LRU 缓存、像素对齐、文本与图标绘制（03 §2–§4、11 §7）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "el/core/log.h"
#include "el/gfx/canvas.h"
#include "duotone_icons.h"
#include "icon_layers.h"
#include "shadow_blur.h"
#include "text_layout_d2d.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::detail {

namespace {

constexpr size_t kBrushCacheLimit = 256;      // 画刷缓存上限（03 §4）
constexpr size_t kGradientCacheLimit = 64;    // 线性渐变画刷缓存上限（按停靠点复用，零每帧重建）
constexpr size_t kGeometryCacheLimit = 128;   // 复杂路径缓存上限（03 §4）
constexpr size_t kShadowCacheLimit = 32;      // 9-slice 高斯阴影贴图缓存上限
constexpr size_t kShadowMaskCacheLimit = 32;  // 阴影外圈挖空几何缓存上限（原点相对几何 + maskTransform 平移）
constexpr size_t kDashStyleCacheLimit = 16;   // 虚线笔触缓存上限
constexpr float kIconSpace = 24.f;            // 图标设计空间边长
constexpr float kDuotoneSpace = 16.f;         // 双色面性图标设计空间边长
constexpr float kIconSubtleAlpha = 0.16f;     // 多层图标衬底透明度

using Microsoft::WRL::ComPtr;

D2D1_COLOR_F toColorF(Color c) {
    return D2D1::ColorF(static_cast<float>(c.r()) / 255.f, static_cast<float>(c.g()) / 255.f,
                        static_cast<float>(c.b()) / 255.f, static_cast<float>(c.a()) / 255.f);
}

D2D1_MATRIX_3X2_F toMatrix(const Mat3x2& m) {
    return D2D1::Matrix3x2F(m.m11, m.m12, m.m21, m.m22, m.dx, m.dy);
}

// 行向量约定下的矩阵复合：p' = p * a * b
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

bool isSingularMat(const Mat3x2& m) {
    return std::fabs(m.m11 * m.m22 - m.m12 * m.m21) < 1e-6f;
}

Mat3x2 inverseMat(const Mat3x2& m) {
    const float det = m.m11 * m.m22 - m.m12 * m.m21;
    if (std::fabs(det) < 1e-8f) return Mat3x2{};
    const float invDet = 1.f / det;
    Mat3x2 r;
    r.m11 = m.m22 * invDet;
    r.m12 = -m.m12 * invDet;
    r.m21 = -m.m21 * invDet;
    r.m22 = m.m11 * invDet;
    r.dx = (m.m21 * m.dy - m.m22 * m.dx) * invDet;
    r.dy = (m.m12 * m.dx - m.m11 * m.dy) * invDet;
    return r;
}

bool uniformCorners(const Corners& c) { return c.tl == c.tr && c.tl == c.br && c.tl == c.bl; }

// 统一圆角半径按短边一半钳位，避免 D2D 将超大 radius（如 999px 胶囊）分别按宽/高截断而画出椭圆
float clampUniformRadius(const D2D1_RECT_F& rect, float r) {
    const float limit = std::max(0.f, std::min(rect.right - rect.left, rect.bottom - rect.top) * 0.5f);
    return std::clamp(r, 0.f, limit);
}

// 路径指令序列与填充规则的哈希（FNV-1a）：几何缓存联合取键，避免同轮廓不同填充规则撞缓存（03 §4）
uint64_t hashPath(const Path& path) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const void* data, size_t bytes) {
        const unsigned char* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    const FillRule rule = path.fillRule();
    mix(&rule, sizeof(rule));
    for (const Path::Cmd& cmd : path.cmds()) {
        mix(&cmd.kind, sizeof(cmd.kind));
        size_t points = 0;
        if (cmd.kind == Path::Kind::CubicTo) points = 3;
        else if (cmd.kind != Path::Kind::Close) points = 1;
        mix(cmd.pts, sizeof(Point) * points);
    }
    return h;
}

struct BrushKey {
    uint32_t argb = 0;
    float opacity = 1.f;
    bool operator==(const BrushKey& o) const { return argb == o.argb && opacity == o.opacity; }
};

struct BrushKeyHash {
    size_t operator()(const BrushKey& k) const {
        return (static_cast<size_t>(k.argb) * 2654435761u) ^ std::hash<float>{}(k.opacity);
    }
};

struct BrushEntry {
    BrushKey key;
    ComPtr<ID2D1SolidColorBrush> brush;
};

struct GeometryEntry {
    uint64_t key = 0;
    ComPtr<ID2D1PathGeometry> geometry;
};

struct CompiledIcon {
    ComPtr<ID2D1PathGeometry> subtle;
    ComPtr<ID2D1PathGeometry> solid;
    ComPtr<ID2D1PathGeometry> stroke;
    float strokeWidth = 1.85f;
};

struct CompiledDuotoneLayer {
    ComPtr<ID2D1PathGeometry> rawGeo;
    ComPtr<ID2D1PathGeometry> drawGeo;
    ComPtr<ID2D1PathGeometry> gapGeo;
    float strokeWidth = 0.f;
    mutable float rawLength = -1.f;
    uint8_t tone = 0;
    uint8_t partId = 0;
    bool motionOnly = false;
};

struct CompiledDuotonePiece {
    ComPtr<ID2D1PathGeometry> geo;
    uint8_t tone = 0;
};

struct CompiledDuotoneIcon {
    const DuotoneIconDef* def = nullptr;
    std::vector<CompiledDuotoneLayer> layers;
    std::vector<CompiledDuotonePiece> staticPieces;
};

struct ShadowTileKey {
    int radiusQ = 0;   // 0.5 DIP 量化
    int blurQ = 0;     // 0.5 DIP 量化
    uint32_t rgb = 0;  // 不含 alpha，绘制时通过 DrawBitmap opacity 着色，实现动画零重建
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

struct GradientKey {
    uint8_t count = 0;
    uint32_t colors[4]{};
    int posQ[4]{};  // 1/1000 量化
    bool operator==(const GradientKey& o) const {
        if (count != o.count) return false;
        for (uint8_t i = 0; i < count; ++i) {
            if (colors[i] != o.colors[i] || posQ[i] != o.posQ[i]) return false;
        }
        return true;
    }
};

struct GradientKeyHash {
    size_t operator()(const GradientKey& k) const {
        size_t h = static_cast<size_t>(k.count) * 2654435761u;
        for (uint8_t i = 0; i < k.count; ++i) {
            h ^= static_cast<size_t>(k.colors[i]) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= static_cast<size_t>(k.posQ[i]) + 0x9e3779b9u + (h << 6) + (h >> 2);
        }
        return h;
    }
};

struct ShadowMaskKey {
    int outLQ = 0, outTQ = 0, outRQ = 0, outBQ = 0;
    int cutWQ = 0, cutHQ = 0, cutRadQ = 0;
    bool operator==(const ShadowMaskKey& o) const = default;
};

struct ShadowMaskKeyHash {
    size_t operator()(const ShadowMaskKey& k) const {
        size_t h = static_cast<size_t>(k.outLQ) * 2654435761u;
        auto mix = [&](int v) { h ^= static_cast<size_t>(v) + 0x9e3779b9u + (h << 6) + (h >> 2); };
        mix(k.outTQ);
        mix(k.outRQ);
        mix(k.outBQ);
        mix(k.cutWQ);
        mix(k.cutHQ);
        mix(k.cutRadQ);
        return h;
    }
};

// 判定矩形 c 是否完全落在凸圆角矩形 (rr, rad) 内部：圆角矩形为凸集，当且仅当 c 的四个顶点均在其内
bool rectInsideRoundRect(const Rect& c, const Rect& rr, float rad) {
    if (c.x < rr.x || c.y < rr.y || c.right() > rr.right() || c.bottom() > rr.bottom()) return false;
    if (rad <= 0.01f) return true;
    const float ix0 = rr.x + rad;
    const float iy0 = rr.y + rad;
    const float ix1 = rr.right() - rad;
    const float iy1 = rr.bottom() - rad;
    const float r2 = rad * rad;
    auto ptInside = [&](float px, float py) -> bool {
        const float cx = std::clamp(px, ix0, ix1);
        const float cy = std::clamp(py, iy0, iy1);
        const float dx = px - cx;
        const float dy = py - cy;
        return (dx * dx + dy * dy) <= r2;
    };
    return ptInside(c.x, c.y) && ptInside(c.right(), c.y) &&
           ptInside(c.x, c.bottom()) && ptInside(c.right(), c.bottom());
}

struct ShadowTile {
    ComPtr<ID2D1Bitmap> bitmap;
    int side = 0;      // 位图边长（物理像素，1:1 DIP 网格）
    int corner = 0;    // 9-slice 四角切分尺寸（pad + radius）
    int pad = 0;       // 阴影向外扩散的边距
};

struct DashKey {
    int dashQ = 0;  // 0.1 倍率量化
    int gapQ = 0;
    bool operator==(const DashKey& o) const { return dashQ == o.dashQ && gapQ == o.gapQ; }
};

struct DashKeyHash {
    size_t operator()(const DashKey& k) const {
        return (static_cast<size_t>(k.dashQ) * 2654435761u) ^ (static_cast<size_t>(k.gapQ) * 2246822519u);
    }
};

// D2D 的裁剪与图层共用一个退栈顺序，交叉压栈会破坏状态，这里按压栈顺序记录
enum class StateKind : uint8_t { Clip, RoundClip, Layer, NoopLayer };

}  // namespace

class CanvasD2D final : public Canvas {
public:
    CanvasD2D(ID2D1RenderTarget* target, float dpi, bool grayscaleText);

    void pushClip(const Rect& r) override;
    void pushRoundRectClip(const Rect& r, const Corners& radii) override;
    void pushPathClip(const Path& path, const Rect& bounds) override;
    void popClip() override;
    void pushOpacity(float opacity) override;
    void pushOpacity(float opacity, const Rect& bounds) override;
    void popOpacity() override;
    void pushTransform(const Mat3x2& m) override;
    void popTransform() override;

    void fillRect(const Rect& r, Color color) override;
    void fillRoundRect(const Rect& r, float radius, Color color) override;
    void strokeRoundRect(const Rect& r, float radius, Color color, float width) override;
    void fillPath(const Path& path, Color color) override;
    void strokePath(const Path& path, Color color, float width) override;
    void fillPathGradient(const Path& path, const LinearGradient& grad) override;
    void strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) override;
    void fillEllipse(const Rect& r, Color color) override;

    void fillRectGradient(const Rect& r, const LinearGradient& grad) override;
    void fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) override;
    void strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad,
                                 float width) override;
    void strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                               float dashLen, float gapLen) override;
    void drawLineDashed(const Point& a, const Point& b, Color color, float width,
                        float dashLen, float gapLen) override;
    void drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                    bool opaqueCaster = false) override;
    void fillBackdropBlur(const Rect& r, float radius, float blurSigma, float saturate, Color tint) override;
    bool beginBackdropScope(const Rect& worldDipBounds, float blurMarginDip = 56.f) override;
    bool endBackdropScope() override;
    bool takeBackdropBlurUsed() override { return std::exchange(backdropBlurUsed_, false); }
    void punchHole(const Rect& r, const Corners& radii, float opacity = 1.f) override;

    void drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) override;
    void drawText(const TextLayout& layout, const Point& pos, Color color) override;

    void drawLine(const Point& a, const Point& b, Color color, float width) override;
    void drawSvg(const SvgRef& svg, const Rect& dst, Color color) override;

    void fillRoundRect(const Rect& r, const Corners& radii, Color color) override;
    void strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) override;

    float dpiScale() const override { return scale_; }

    // 每帧起始清空未配平的状态栈（栈由调用方成对使用，这里只负责兜住上一帧的残留）
    void resetState();
    // 记录当前帧/局部子趟的窗口逻辑裁剪区（供 drawShadow 等昂贵图元做零开销提前剔除）
    void setFrameClip(const Rect& clipDip) {
        frameClipDip_ = clipDip;
        hasFrameClip_ = !clipDip.empty();
        activeHoles_.clear();
        activeBackdrops_.clear();
    }
    void setCompositionPunchEnabled(bool enabled) { compositionPunchEnabled_ = enabled; }
    void setGrayscaleText(bool grayscale) { grayscaleText_ = grayscale; }
    // 切换目标位图或 DPI 时仅刷新目标绑定资源，保留工厂级几何与已编译矢量图标缓存
    void rebindTarget(ID2D1RenderTarget* target, float dpi);

    // 缓存命中率（诊断用）
    float brushHitRate() const {
        return brushLookups_ ? static_cast<float>(brushHits_) / static_cast<float>(brushLookups_) : 0.f;
    }
    float geometryHitRate() const {
        return geometryLookups_ ? static_cast<float>(geometryHits_) / static_cast<float>(geometryLookups_) : 0.f;
    }

private:
    bool identityTransform() const { return isIdentity(transform_.back()); }

    // 边界对齐到物理像素网格：左右/上下各自取整，宽度由差值得出（11 §7）
    D2D1_RECT_F snapRect(const Rect& r) const;
    // 描边矩形：描边完整落在边界内侧，1px 时中心线落到物理像素中心（11 §7）
    D2D1_RECT_F strokeRect(const Rect& r, float width) const;

    ID2D1SolidColorBrush* brush(Color color, float opacity);
    ID2D1LinearGradientBrush* linearBrush(const LinearGradient& grad);
    ID2D1StrokeStyle* dashedStyle(float dashLen, float gapLen, float width);
    const ShadowTile* shadowTile(float radius, float blur, uint32_t rgb);
    ID2D1PathGeometry* shadowExteriorMask(float relDstL, float relDstT, float relDstR, float relDstB,
                                          float cutW, float cutH, float cutRad);
    ID2D1PathGeometry* geometry(const Path& path);
    const CompiledIcon* iconGeometry(const wchar_t* name);
    const CompiledDuotoneIcon* duotoneIconGeometry(const wchar_t* name);
    void drawDuotoneSvg(const SvgRef& svg, const Rect& dst, Color color);
    ComPtr<ID2D1PathGeometry> buildGeometry(const Path& path,
                                            D2D1_FILL_MODE fillMode = D2D1_FILL_MODE_ALTERNATE) const;
    ComPtr<ID2D1PathGeometry> combineGeometry(ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) const;
    ComPtr<ID2D1PathGeometry> excludeGeometry(ID2D1Geometry* base, ID2D1Geometry* cut) const;
    ComPtr<ID2D1PathGeometry> widenGeometry(ID2D1Geometry* base, float width) const;
    ComPtr<ID2D1PathGeometry> roundRectPath(const D2D1_RECT_F& r, const Corners& radii) const;
    ID2D1Layer* acquireSwLayer();
    bool ensureBackdropBitmap(UINT32 copyW, UINT32 copyH, ID2D1Bitmap* targetBmp, FLOAT bmpDpiX, FLOAT bmpDpiY);

    ComPtr<ID2D1RenderTarget> dc_;
    ComPtr<ID2D1DeviceContext> dc11_;         // 硬件 D2D 1.1 上下文可用时走零分配内部层池
    std::vector<ComPtr<ID2D1Layer>> swLayers_; // WIC 软件 ID2D1RenderTarget 回退层池
    size_t swLayerDepth_ = 0;
    ComPtr<ID2D1Factory> factory_;
    ComPtr<ID2D1StrokeStyle> strokeStyle_;  // 圆头圆角，图标与折线描边共用
    float scale_ = 1.f;
    bool grayscaleText_ = false;

    std::vector<Mat3x2> transform_;  // [0] 恒等，末位为当前变换
    std::vector<StateKind> stateStack_;             // 裁剪与图层的压栈顺序，退栈必须按此逆序
    size_t layerDepth_ = 0;                         // 活动 D2D 离屏图层深度（圆角裁剪/透明度层内禁止 ClearType）
    bool compositionPunchEnabled_ = false;          // 预乘 DComp 层级模式下允许 punchHole 清零 Alpha
    std::vector<Rect> activeHoles_;                 // 本帧已挖洞区域（窗口空间 DIP），文字与之相交时自动切灰度抗锯齿
    std::vector<Rect> activeBackdrops_;             // 本帧已绘毛玻璃区域（窗口空间 DIP），其上文字统一灰度抗锯齿避免落地字重跳变

    std::list<BrushEntry> brushes_;  // 头为最近使用
    std::unordered_map<BrushKey, std::list<BrushEntry>::iterator, BrushKeyHash> brushIndex_;
    uint64_t brushLookups_ = 0;
    uint64_t brushHits_ = 0;

    std::list<GeometryEntry> geometries_;  // 头为最近使用
    std::unordered_map<uint64_t, std::list<GeometryEntry>::iterator> geometryIndex_;
    uint64_t geometryLookups_ = 0;
    uint64_t geometryHits_ = 0;

    std::unordered_map<std::wstring, CompiledIcon> icons_;
    std::unordered_map<std::wstring, CompiledDuotoneIcon> duotoneIcons_;
    std::unordered_map<DashKey, ComPtr<ID2D1StrokeStyle>, DashKeyHash> dashStyles_;
    std::unordered_map<ShadowTileKey, ShadowTile, ShadowTileKeyHash> shadowTiles_;
    std::unordered_map<GradientKey, ComPtr<ID2D1LinearGradientBrush>, GradientKeyHash> gradientBrushes_;
    std::unordered_map<ShadowMaskKey, ComPtr<ID2D1PathGeometry>, ShadowMaskKeyHash> shadowMasks_;
    Rect frameClipDip_{};
    bool hasFrameClip_ = false;
    ComPtr<ID2D1Bitmap1> backdropBmp_;
    UINT32 backdropW_ = 0;
    UINT32 backdropH_ = 0;
    bool backdropScopeActive_ = false;
    bool backdropScopeConsumed_ = false;
    bool backdropBlurUsed_ = false;
    int backdropPxL_ = 0;
    int backdropPxT_ = 0;
    int backdropPxR_ = 0;
    int backdropPxB_ = 0;
    float backdropScaleX_ = 1.f;
    float backdropScaleY_ = 1.f;
    ComPtr<ID2D1Effect> cropEffect_;
    ComPtr<ID2D1Effect> blurEffect_;
    ComPtr<ID2D1Effect> satEffect_;
};

CanvasD2D::CanvasD2D(ID2D1RenderTarget* target, float dpi, bool grayscaleText)
    : dc_(target), scale_(dpi / 96.f), grayscaleText_(grayscaleText), transform_(1) {
    dc_.As(&dc11_);
    dc_->GetFactory(&factory_);
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    // 折线与图标需要圆头圆角：直角连接在细线折角处会产生尖刺
    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f,
        D2D1_DASH_STYLE_SOLID, 0.f);
    factory_->CreateStrokeStyle(props, nullptr, 0, &strokeStyle_);
}

// ---- 状态栈 ----

void CanvasD2D::pushClip(const Rect& r) {
    // 轴上矩形裁剪用 ALIASED：对齐后的矩形恰好落在像素边界上，边缘不出现半透明缝
    dc_->PushAxisAlignedClip(snapRect(r), D2D1_ANTIALIAS_MODE_ALIASED);
    stateStack_.push_back(StateKind::Clip);
}

ID2D1Layer* CanvasD2D::acquireSwLayer() {
    if (swLayerDepth_ >= swLayers_.size()) {
        ComPtr<ID2D1Layer> created;
        if (FAILED(dc_->CreateLayer(nullptr, &created)) || !created) return nullptr;
        swLayers_.push_back(std::move(created));
    }
    return swLayers_[swLayerDepth_++].Get();
}

void CanvasD2D::pushRoundRectClip(const Rect& r, const Corners& radii) {
    const Mat3x2& curMat = transform_.back();
    const bool axisAligned = (std::fabs(curMat.m12) < 1e-4f && std::fabs(curMat.m21) < 1e-4f);
    const bool zeroRadii = (radii.tl <= 0.01f && radii.tr <= 0.01f && radii.br <= 0.01f && radii.bl <= 0.01f);
    if (zeroRadii && axisAligned) {
        pushClip(r);
        return;
    }
    const D2D1_RECT_F rect = snapRect(r);
    ComPtr<ID2D1Geometry> mask;
    if (zeroRadii) {
        ComPtr<ID2D1RectangleGeometry> rg;
        if (SUCCEEDED(factory_->CreateRectangleGeometry(rect, &rg))) mask = rg;
    } else if (uniformCorners(radii)) {
        const float limit = std::min(rect.right - rect.left, rect.bottom - rect.top) * 0.5f;
        const float rad = std::min(radii.tl, limit);
        ComPtr<ID2D1RoundedRectangleGeometry> rr;
        if (SUCCEEDED(factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(rect, rad, rad), &rr))) {
            mask = rr;
        }
    } else {
        mask = roundRectPath(rect, radii);
    }
    if (!mask) {
        pushClip(r);
        return;
    }
    if (dc11_) {
        // Direct2D 1.1：layer 传 nullptr 交由 D2D 内部层池复用离屏纹理，避免每帧新建/销毁 ID2D1Layer 导致显存/内存峰值暴涨
        const D2D1_LAYER_PARAMETERS1 params = D2D1::LayerParameters1(
            rect, mask.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.f, nullptr,
            D2D1_LAYER_OPTIONS1_NONE);
        dc11_->PushLayer(params, nullptr);
    } else if (ID2D1Layer* layer = acquireSwLayer()) {
        const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
            rect, mask.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.f, nullptr,
            D2D1_LAYER_OPTIONS_NONE);
        dc_->PushLayer(params, layer);
    } else {
        // D2D 1.0 WIC 目标向 PushLayer 传 nullptr 会失败，层创建失败时退回矩形裁剪以保持状态栈配平
        pushClip(r);
        return;
    }
    stateStack_.push_back(StateKind::RoundClip);
    ++layerDepth_;
}

void CanvasD2D::pushPathClip(const Path& path, const Rect& bounds) {
    if (path.empty()) {
        pushClip(bounds);
        return;
    }
    ID2D1PathGeometry* mask = geometry(path);
    if (!mask) {
        pushClip(bounds);
        return;
    }
    const D2D1_RECT_F rect = snapRect(bounds);
    if (dc11_) {
        const D2D1_LAYER_PARAMETERS1 params = D2D1::LayerParameters1(
            rect, mask, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.f, nullptr,
            D2D1_LAYER_OPTIONS1_NONE);
        dc11_->PushLayer(params, nullptr);
    } else if (ID2D1Layer* layer = acquireSwLayer()) {
        const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
            rect, mask, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 1.f, nullptr,
            D2D1_LAYER_OPTIONS_NONE);
        dc_->PushLayer(params, layer);
    } else {
        pushClip(bounds);
        return;
    }
    stateStack_.push_back(StateKind::RoundClip);
    ++layerDepth_;
}

void CanvasD2D::popClip() {
    EL_ASSERT(!stateStack_.empty() &&
              (stateStack_.back() == StateKind::Clip || stateStack_.back() == StateKind::RoundClip));
    if (stateStack_.empty()) return;
    const StateKind kind = stateStack_.back();
    stateStack_.pop_back();
    if (kind == StateKind::RoundClip) {
        dc_->PopLayer();
        if (layerDepth_ > 0) --layerDepth_;
        if (!dc11_ && swLayerDepth_ > 0) --swLayerDepth_;
    } else {
        dc_->PopAxisAlignedClip();
    }
}

void CanvasD2D::pushOpacity(float opacity) {
    pushOpacity(opacity, Rect{});
}

void CanvasD2D::pushOpacity(float opacity, const Rect& bounds) {
    const float clamped = std::clamp(opacity, 0.f, 1.f);
    const bool hasBounds = std::isfinite(bounds.x) && std::isfinite(bounds.y) &&
                           std::isfinite(bounds.w) && std::isfinite(bounds.h) &&
                           bounds.w > 0.f && bounds.h > 0.f;
    const D2D1_RECT_F contentBounds =
        hasBounds ? D2D1::RectF(bounds.x, bounds.y, bounds.right(), bounds.bottom()) : D2D1::InfiniteRect();
    if (dc11_) {
        // 整层按 opacity 混合回目标（03 §3）；layer 传 nullptr 复用 D2D 1.1 内部层池，
        // contentBounds 紧贴节点可视区域，避免弹层/动画期间为每个小控件分配整窗离屏纹理
        const D2D1_LAYER_PARAMETERS1 params = D2D1::LayerParameters1(
            contentBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), clamped, nullptr,
            D2D1_LAYER_OPTIONS1_NONE);
        dc11_->PushLayer(params, nullptr);
    } else if (ID2D1Layer* layer = acquireSwLayer()) {
        const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
            contentBounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), clamped, nullptr,
            D2D1_LAYER_OPTIONS_NONE);
        dc_->PushLayer(params, layer);
    } else {
        stateStack_.push_back(StateKind::NoopLayer);
        return;
    }
    stateStack_.push_back(StateKind::Layer);
    ++layerDepth_;
}

void CanvasD2D::popOpacity() {
    if (stateStack_.empty() ||
        (stateStack_.back() != StateKind::Layer && stateStack_.back() != StateKind::NoopLayer)) {
        EL_ASSERT(false);
        return;
    }
    const StateKind kind = stateStack_.back();
    stateStack_.pop_back();
    if (kind == StateKind::NoopLayer) return;
    dc_->PopLayer();
    if (layerDepth_ > 0) --layerDepth_;
    if (!dc11_ && swLayerDepth_ > 0) --swLayerDepth_;
}

void CanvasD2D::pushTransform(const Mat3x2& m) {
    // D2D 行向量乘法：先应用局部变换 m，再应用父级变换
    transform_.push_back(multiply(m, transform_.back()));
    dc_->SetTransform(toMatrix(transform_.back()));
}

void CanvasD2D::popTransform() {
    if (transform_.size() <= 1) {
        EL_ASSERT(false);
        return;
    }
    transform_.pop_back();
    dc_->SetTransform(toMatrix(transform_.back()));
}

void CanvasD2D::resetState() {
    for (auto it = stateStack_.rbegin(); it != stateStack_.rend(); ++it) {
        if (*it == StateKind::Clip) {
            dc_->PopAxisAlignedClip();
        } else if (*it != StateKind::NoopLayer) {
            dc_->PopLayer();
            if (!dc11_ && swLayerDepth_ > 0) --swLayerDepth_;
        }
    }
    stateStack_.clear();
    layerDepth_ = 0;
    transform_.resize(1);
    transform_[0] = Mat3x2{};
    dc_->SetTransform(D2D1::IdentityMatrix());
    hasFrameClip_ = false;
    activeHoles_.clear();
    activeBackdrops_.clear();
    backdropScopeActive_ = false;
    backdropScopeConsumed_ = false;
    backdropBlurUsed_ = false;
}

// ---- 像素对齐与缓存 ----

D2D1_RECT_F CanvasD2D::snapRect(const Rect& r) const {
    // pushTransform 之后不再对齐：旋转/缩放下对齐会抖动（11 §7）
    if (!identityTransform()) return D2D1::RectF(r.x, r.y, r.right(), r.bottom());
    const float s = scale_;
    return D2D1::RectF(std::round(r.x * s) / s, std::round(r.y * s) / s, std::round(r.right() * s) / s,
                       std::round(r.bottom() * s) / s);
}

D2D1_RECT_F CanvasD2D::strokeRect(const Rect& r, float width) const {
    D2D1_RECT_F f = snapRect(r);
    if (width <= 0.f) return f;
    // 描边向矩形内侧收半个线宽：100% 下 1px 落像素中心，200% 下 1 DIP(=2px) 落整像素边界，双倍屏零发虚
    const float inset = width * 0.5f;
    f.left += inset;
    f.top += inset;
    f.right -= inset;
    f.bottom -= inset;
    if (f.right < f.left) f.right = f.left;
    if (f.bottom < f.top) f.bottom = f.top;
    return f;
}

ID2D1LinearGradientBrush* CanvasD2D::linearBrush(const LinearGradient& grad) {
    if (grad.count < 2) return nullptr;
    const uint8_t n = std::min<uint8_t>(grad.count, 4);
    GradientKey key{};
    key.count = n;
    for (uint8_t i = 0; i < n; ++i) {
        key.colors[i] = grad.stops[i].color.argb;
        key.posQ[i] = static_cast<int>(std::lround(grad.stops[i].pos * 1000.f));
    }
    const auto it = gradientBrushes_.find(key);
    if (it != gradientBrushes_.end()) {
        ID2D1LinearGradientBrush* raw = it->second.Get();
        raw->SetStartPoint(D2D1::Point2F(grad.start.x, grad.start.y));
        raw->SetEndPoint(D2D1::Point2F(grad.end.x, grad.end.y));
        return raw;
    }
    if (gradientBrushes_.size() >= kGradientCacheLimit) gradientBrushes_.clear();

    D2D1_GRADIENT_STOP stops[4]{};
    for (uint8_t i = 0; i < n; ++i) {
        stops[i].position = grad.stops[i].pos;
        stops[i].color = toColorF(grad.stops[i].color);
    }
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(dc_->CreateGradientStopCollection(stops, n, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &coll))) {
        return nullptr;
    }
    ComPtr<ID2D1LinearGradientBrush> out;
    const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
        D2D1::Point2F(grad.start.x, grad.start.y), D2D1::Point2F(grad.end.x, grad.end.y));
    if (FAILED(dc_->CreateLinearGradientBrush(props, coll.Get(), &out))) return nullptr;
    ID2D1LinearGradientBrush* raw = out.Get();
    gradientBrushes_.emplace(key, std::move(out));
    return raw;
}

ID2D1PathGeometry* CanvasD2D::shadowExteriorMask(float relDstL, float relDstT, float relDstR, float relDstB,
                                                 float cutW, float cutH, float cutRad) {
    if (cutW <= 0.f || cutH <= 0.f) return nullptr;
    auto q4 = [](float v) -> int { return static_cast<int>(std::lround(v * 4.f)); };
    const ShadowMaskKey key{ q4(relDstL), q4(relDstT), q4(relDstR), q4(relDstB),
                             q4(cutW), q4(cutH), q4(cutRad) };
    if (auto it = shadowMasks_.find(key); it != shadowMasks_.end()) return it->second.Get();
    if (shadowMasks_.size() >= kShadowMaskCacheLimit) shadowMasks_.clear();

    const D2D1_RECT_F outerBounds = D2D1::RectF(
        static_cast<float>(key.outLQ) * 0.25f, static_cast<float>(key.outTQ) * 0.25f,
        static_cast<float>(key.outRQ) * 0.25f, static_cast<float>(key.outBQ) * 0.25f);
    const float cw = static_cast<float>(key.cutWQ) * 0.25f;
    const float ch = static_cast<float>(key.cutHQ) * 0.25f;
    const float cr = static_cast<float>(key.cutRadQ) * 0.25f;
    ComPtr<ID2D1RectangleGeometry> outerGeo;
    ComPtr<ID2D1RoundedRectangleGeometry> innerGeo;
    if (FAILED(factory_->CreateRectangleGeometry(outerBounds, &outerGeo)) ||
        FAILED(factory_->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, 0.5f + cw, 0.5f + ch), cr, cr), &innerGeo))) {
        return nullptr;
    }
    ComPtr<ID2D1PathGeometry> mask = excludeGeometry(outerGeo.Get(), innerGeo.Get());
    if (!mask) return nullptr;
    ID2D1PathGeometry* raw = mask.Get();
    shadowMasks_.emplace(key, std::move(mask));
    return raw;
}

ID2D1StrokeStyle* CanvasD2D::dashedStyle(float dashLen, float gapLen, float width) {
    const float w = std::max(0.5f, width);
    const float d = std::max(0.5f, dashLen) / w;
    const float g = std::max(0.5f, gapLen) / w;
    const DashKey key{ static_cast<int>(std::lround(d * 10.f)), static_cast<int>(std::lround(g * 10.f)) };
    const auto it = dashStyles_.find(key);
    if (it != dashStyles_.end()) return it->second.Get();
    if (dashStyles_.size() >= kDashStyleCacheLimit) dashStyles_.clear();
    const float dashes[2] = { d, g };
    const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f,
        D2D1_DASH_STYLE_CUSTOM, 0.f);
    ComPtr<ID2D1StrokeStyle> style;
    if (FAILED(factory_->CreateStrokeStyle(props, dashes, 2, &style))) return strokeStyle_.Get();
    ID2D1StrokeStyle* raw = style.Get();
    dashStyles_.emplace(key, std::move(style));
    return raw;
}

const ShadowTile* CanvasD2D::shadowTile(float radius, float blur, uint32_t rgb) {
    const float clampedR = std::clamp(radius, 0.f, 48.f);
    const float clampedB = std::clamp(blur, 1.f, 36.f);
    const ShadowTileKey key{ static_cast<int>(std::lround(clampedR * 2.f)),
                             static_cast<int>(std::lround(clampedB * 2.f)), rgb & 0x00FFFFFFu };
    const auto it = shadowTiles_.find(key);
    if (it != shadowTiles_.end()) return &it->second;
    if (shadowTiles_.size() >= kShadowCacheLimit) shadowTiles_.clear();

    // 可分离 2D 高斯模糊生成 9-slice 最小圆角矩形阴影位图（1px = 1 DIP，与 Cairo 后端共用生成器）
    const ShadowPixels generated =
        generateShadowPixels(static_cast<float>(key.radiusQ) * 0.5f, static_cast<float>(key.blurQ) * 0.5f, key.rgb);

    ComPtr<ID2D1Bitmap> bmp;
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    if (FAILED(dc_->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(generated.side), static_cast<UINT32>(generated.side)),
                                 generated.bgraPremul.data(), static_cast<UINT32>(generated.side * 4), &props, &bmp))) {
        return nullptr;
    }
    auto [inserted, _] =
        shadowTiles_.emplace(key, ShadowTile{ std::move(bmp), generated.side, generated.corner, generated.pad });
    return &inserted->second;
}

ID2D1SolidColorBrush* CanvasD2D::brush(Color color, float opacity) {
    ++brushLookups_;
    const BrushKey key{ color.argb, opacity };
    const auto it = brushIndex_.find(key);
    if (it != brushIndex_.end()) {
        ++brushHits_;
        brushes_.splice(brushes_.begin(), brushes_, it->second);
        return it->second->brush.Get();
    }
    ComPtr<ID2D1SolidColorBrush> created;
    if (FAILED(dc_->CreateSolidColorBrush(toColorF(color), &created)) || !created) return nullptr;
    if (opacity != 1.f) created->SetOpacity(opacity);
    if (brushes_.size() >= kBrushCacheLimit) {
        brushIndex_.erase(brushes_.back().key);
        brushes_.pop_back();
    }
    brushes_.push_front(BrushEntry{ key, created });
    brushIndex_[key] = brushes_.begin();
    return brushes_.front().brush.Get();
}

ID2D1PathGeometry* CanvasD2D::geometry(const Path& path) {
    ++geometryLookups_;
    const uint64_t key = hashPath(path);
    const auto it = geometryIndex_.find(key);
    if (it != geometryIndex_.end()) {
        ++geometryHits_;
        geometries_.splice(geometries_.begin(), geometries_, it->second);
        return it->second->geometry.Get();
    }
    const D2D1_FILL_MODE fillMode =
        path.fillRule() == FillRule::EvenOdd ? D2D1_FILL_MODE_ALTERNATE : D2D1_FILL_MODE_WINDING;
    ComPtr<ID2D1PathGeometry> created = buildGeometry(path, fillMode);
    if (!created) return nullptr;
    if (geometries_.size() >= kGeometryCacheLimit) {
        geometryIndex_.erase(geometries_.back().key);
        geometries_.pop_back();
    }
    geometries_.push_front(GeometryEntry{ key, created });
    geometryIndex_[key] = geometries_.begin();
    return geometries_.front().geometry.Get();
}

ComPtr<ID2D1PathGeometry> CanvasD2D::buildGeometry(const Path& path, D2D1_FILL_MODE fillMode) const {
    if (path.empty()) return nullptr;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory_->CreatePathGeometry(&geo))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return nullptr;
    sink->SetFillMode(fillMode);
    bool figureOpen = false;
    for (const Path::Cmd& cmd : path.cmds()) {
        switch (cmd.kind) {
            case Path::Kind::MoveTo:
                if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->BeginFigure(D2D1::Point2F(cmd.pts[0].x, cmd.pts[0].y), D2D1_FIGURE_BEGIN_FILLED);
                figureOpen = true;
                break;
            case Path::Kind::LineTo:
                if (figureOpen) sink->AddLine(D2D1::Point2F(cmd.pts[0].x, cmd.pts[0].y));
                break;
            case Path::Kind::CubicTo:
                if (figureOpen) {
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cmd.pts[0].x, cmd.pts[0].y),
                                                        D2D1::Point2F(cmd.pts[1].x, cmd.pts[1].y),
                                                        D2D1::Point2F(cmd.pts[2].x, cmd.pts[2].y)));
                }
                break;
            case Path::Kind::Close:
                if (figureOpen) {
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    figureOpen = false;
                }
                break;
        }
    }
    if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

ComPtr<ID2D1PathGeometry> CanvasD2D::combineGeometry(ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) const {
    if (!a || !b) return nullptr;
    ComPtr<ID2D1PathGeometry> out;
    if (FAILED(factory_->CreatePathGeometry(&out))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(out->Open(&sink))) return nullptr;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    const HRESULT hr = a->CombineWithGeometry(b, mode, nullptr, sink.Get());
    if (FAILED(hr) || FAILED(sink->Close())) return nullptr;
    return out;
}

ComPtr<ID2D1PathGeometry> CanvasD2D::excludeGeometry(ID2D1Geometry* base, ID2D1Geometry* cut) const {
    return combineGeometry(base, cut, D2D1_COMBINE_MODE_EXCLUDE);
}

ComPtr<ID2D1PathGeometry> CanvasD2D::widenGeometry(ID2D1Geometry* base, float width) const {
    if (!base || width <= 0.f) return nullptr;
    ComPtr<ID2D1PathGeometry> widened;
    ComPtr<ID2D1GeometrySink> wsink;
    if (FAILED(factory_->CreatePathGeometry(&widened)) || FAILED(widened->Open(&wsink))) return nullptr;
    wsink->SetFillMode(D2D1_FILL_MODE_WINDING);
    if (FAILED(base->Widen(width, strokeStyle_.Get(), nullptr, wsink.Get())) || FAILED(wsink->Close())) {
        return nullptr;
    }
    return widened;
}

const CompiledIcon* CanvasD2D::iconGeometry(const wchar_t* name) {
    if (!name || !*name) return nullptr;
    const std::wstring key(name);
    const auto it = icons_.find(key);
    if (it != icons_.end()) return &it->second;

    IconLayers layers;
    if (!lookupIconLayers(name, &layers)) return nullptr;

    CompiledIcon compiled;
    compiled.strokeWidth = layers.strokeWidth;
    if (!layers.subtleFill.empty()) {
        compiled.subtle = buildGeometry(layers.subtleFill, D2D1_FILL_MODE_WINDING);
    }
    if (!layers.fill.empty()) {
        ComPtr<ID2D1PathGeometry> solid = buildGeometry(layers.fill, D2D1_FILL_MODE_WINDING);
        if (solid && !layers.cutout.empty()) {
            if (ComPtr<ID2D1PathGeometry> cut = buildGeometry(layers.cutout, D2D1_FILL_MODE_WINDING)) {
                if (ComPtr<ID2D1PathGeometry> combined = excludeGeometry(solid.Get(), cut.Get())) {
                    solid = combined;
                }
            }
        }
        if (solid && !layers.cutoutStroke.empty()) {
            if (ComPtr<ID2D1PathGeometry> raw = buildGeometry(layers.cutoutStroke, D2D1_FILL_MODE_WINDING)) {
                ComPtr<ID2D1PathGeometry> widened;
                ComPtr<ID2D1GeometrySink> wsink;
                if (SUCCEEDED(factory_->CreatePathGeometry(&widened)) && SUCCEEDED(widened->Open(&wsink))) {
                    wsink->SetFillMode(D2D1_FILL_MODE_WINDING);
                    if (SUCCEEDED(raw->Widen(layers.cutoutStrokeWidth, strokeStyle_.Get(), nullptr, wsink.Get())) &&
                        SUCCEEDED(wsink->Close())) {
                        if (ComPtr<ID2D1PathGeometry> combined = excludeGeometry(solid.Get(), widened.Get())) {
                            solid = combined;
                        }
                    }
                }
            }
        }
        compiled.solid = solid;
    }
    if (!layers.stroke.empty()) {
        compiled.stroke = buildGeometry(layers.stroke);
    }
    auto [inserted, _] = icons_.emplace(key, std::move(compiled));
    return &inserted->second;
}

const CompiledDuotoneIcon* CanvasD2D::duotoneIconGeometry(const wchar_t* name) {
    if (!name || !*name) return nullptr;
    const std::wstring key(name);
    const auto it = duotoneIcons_.find(key);
    if (it != duotoneIcons_.end()) return &it->second;

    const DuotoneIconDef* def = lookupDuotoneIcon(name);
    if (!def) return nullptr;

    CompiledDuotoneIcon compiled;
    compiled.def = def;
    const float k = def->scale > 0.f ? def->scale : 1.f;
    compiled.layers.resize(def->layerCount);

    for (uint16_t i = 0; i < def->layerCount; ++i) {
        const DuotoneLayer& L = kDuotoneLayers[def->layerOffset + i];
        CompiledDuotoneLayer& cl = compiled.layers[i];
        cl.strokeWidth = L.strokeWidth;
        cl.tone = L.tone;
        cl.partId = L.partId;
        cl.motionOnly = L.motionOnly;

        Path basePath;
        appendDuotoneCmds(basePath, L.cmdOffset, L.cmdCount);
        cl.rawGeo = buildGeometry(basePath, D2D1_FILL_MODE_WINDING);
        if (!cl.rawGeo) continue;

        ComPtr<ID2D1PathGeometry> geo;
        if (L.strokeWidth > 0.f) {
            geo = widenGeometry(cl.rawGeo.Get(), L.strokeWidth / k);
        } else {
            geo = cl.rawGeo;
        }
        if (geo && L.clipCount > 0) {
            Path clipPath;
            appendDuotoneCmds(clipPath, L.clipOffset, L.clipCount);
            if (ComPtr<ID2D1PathGeometry> clipGeo = buildGeometry(clipPath, D2D1_FILL_MODE_WINDING)) {
                if (ComPtr<ID2D1PathGeometry> clipped = combineGeometry(geo.Get(), clipGeo.Get(), D2D1_COMBINE_MODE_INTERSECT)) {
                    geo = clipped;
                }
            }
        }
        for (uint16_t ci = 0; ci < L.cutCount && geo; ++ci) {
            const DuotoneCut& cut = kDuotoneCuts[L.cutOffset + ci];
            Path cutPath;
            appendDuotoneCmds(cutPath, cut.cmdOffset, cut.cmdCount);
            if (ComPtr<ID2D1PathGeometry> cutGeo = buildGeometry(cutPath, D2D1_FILL_MODE_WINDING)) {
                if (cut.strokeWidth > 0.f) {
                    cutGeo = widenGeometry(cutGeo.Get(), cut.strokeWidth / k);
                }
                if (cutGeo) {
                    if (ComPtr<ID2D1PathGeometry> excluded = excludeGeometry(geo.Get(), cutGeo.Get())) {
                        geo = excluded;
                    }
                }
            }
        }
        cl.drawGeo = geo;

        if (L.gap > 0.f) {
            if (L.strokeWidth > 0.f) {
                cl.gapGeo = widenGeometry(cl.rawGeo.Get(), (L.strokeWidth + L.gap * 2.f) / k);
            } else {
                ComPtr<ID2D1PathGeometry> widened = widenGeometry(cl.rawGeo.Get(), (L.gap * 2.f) / k);
                if (widened) {
                    cl.gapGeo = combineGeometry(cl.rawGeo.Get(), widened.Get(), D2D1_COMBINE_MODE_UNION);
                } else {
                    cl.gapGeo = cl.rawGeo;
                }
            }
        }
    }

    // 预烘焙静态可见层（跳过 motionOnly，并将上方不同 partId 的 gapGeo 扣除）
    for (uint16_t i = 0; i < def->layerCount; ++i) {
        const CompiledDuotoneLayer& cl = compiled.layers[i];
        if (cl.motionOnly || !cl.drawGeo) continue;
        ComPtr<ID2D1PathGeometry> pieceGeo = cl.drawGeo;
        for (uint16_t j = i + 1; j < def->layerCount && pieceGeo; ++j) {
            const CompiledDuotoneLayer& upper = compiled.layers[j];
            if (upper.motionOnly || !upper.gapGeo || upper.partId == cl.partId) continue;
            if (ComPtr<ID2D1PathGeometry> excluded = excludeGeometry(pieceGeo.Get(), upper.gapGeo.Get())) {
                pieceGeo = excluded;
            }
        }
        if (pieceGeo) {
            compiled.staticPieces.push_back(CompiledDuotonePiece{ std::move(pieceGeo), cl.tone });
        }
    }

    auto [inserted, _] = duotoneIcons_.emplace(key, std::move(compiled));
    return &inserted->second;
}

ComPtr<ID2D1PathGeometry> CanvasD2D::roundRectPath(const D2D1_RECT_F& r, const Corners& radii) const {
    // 半径不得超过短边一半，否则圆弧方向会翻折
    const float limit = std::min(r.right - r.left, r.bottom - r.top) * 0.5f;
    const float tl = std::min(radii.tl, limit);
    const float tr = std::min(radii.tr, limit);
    const float br = std::min(radii.br, limit);
    const float bl = std::min(radii.bl, limit);

    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory_->CreatePathGeometry(&geo))) return nullptr;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) return nullptr;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    const auto corner = [&sink](const D2D1_POINT_2F& end, float radius) {
        if (radius <= 0.f) {
            sink->AddLine(end);
            return;
        }
        sink->AddArc(D2D1::ArcSegment(end, D2D1::SizeF(radius, radius), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(D2D1::Point2F(r.left + tl, r.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r.right - tr, r.top));
    corner(D2D1::Point2F(r.right, r.top + tr), tr);
    sink->AddLine(D2D1::Point2F(r.right, r.bottom - br));
    corner(D2D1::Point2F(r.right - br, r.bottom), br);
    sink->AddLine(D2D1::Point2F(r.left + bl, r.bottom));
    corner(D2D1::Point2F(r.left, r.bottom - bl), bl);
    sink->AddLine(D2D1::Point2F(r.left, r.top + tl));
    corner(D2D1::Point2F(r.left + tl, r.top), tl);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    return geo;
}

// ---- 几何 ----

void CanvasD2D::fillRect(const Rect& r, Color color) { dc_->FillRectangle(snapRect(r), brush(color, 1.f)); }

void CanvasD2D::fillRoundRect(const Rect& r, float radius, Color color) {
    fillRoundRect(r, Corners(radius), color);
}

void CanvasD2D::fillRoundRect(const Rect& r, const Corners& radii, Color color) {
    const D2D1_RECT_F rect = snapRect(r);
    if (uniformCorners(radii)) {
        const float rad = clampUniformRadius(rect, radii.tl);
        dc_->FillRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), brush(color, 1.f));
        return;
    }
    // 四角不同：圆角矩形由 D2D 生成不了，用路径几何（不缓存，03 §4）
    const ComPtr<ID2D1PathGeometry> geo = roundRectPath(rect, radii);
    if (!geo) return;
    dc_->FillGeometry(geo.Get(), brush(color, 1.f));
}

void CanvasD2D::strokeRoundRect(const Rect& r, float radius, Color color, float width) {
    strokeRoundRect(r, Corners(radius), color, width);
}

void CanvasD2D::strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) {
    if (r.w <= 0.f || r.h <= 0.f || width <= 0.f || color.a() == 0) return;
    ID2D1SolidColorBrush* br = brush(color, 1.f);
    if (!br) return;
    const D2D1_RECT_F outerRect = snapRect(r);
    const D2D1_RECT_F rect = strokeRect(r, width);
    const float inset = width * 0.5f;
    if (uniformCorners(radii)) {
        const float outerRad = clampUniformRadius(outerRect, radii.tl);
        const float rad = clampUniformRadius(rect, outerRad > 0.f ? std::max(0.f, outerRad - inset) : 0.f);
        dc_->DrawRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), br, width);
        return;
    }
    const Corners inner{
        radii.tl > 0.f ? std::max(0.f, radii.tl - inset) : 0.f,
        radii.tr > 0.f ? std::max(0.f, radii.tr - inset) : 0.f,
        radii.br > 0.f ? std::max(0.f, radii.br - inset) : 0.f,
        radii.bl > 0.f ? std::max(0.f, radii.bl - inset) : 0.f,
    };
    const ComPtr<ID2D1PathGeometry> geo = roundRectPath(rect, inner);
    if (!geo) return;
    dc_->DrawGeometry(geo.Get(), br, width);
}

void CanvasD2D::fillPath(const Path& path, Color color) {
    ID2D1PathGeometry* geo = geometry(path);
    if (!geo) return;
    dc_->FillGeometry(geo, brush(color, 1.f));
}

void CanvasD2D::strokePath(const Path& path, Color color, float width) {
    ID2D1PathGeometry* geo = geometry(path);
    if (!geo) return;
    dc_->DrawGeometry(geo, brush(color, 1.f), width, strokeStyle_.Get());
}

void CanvasD2D::fillPathGradient(const Path& path, const LinearGradient& grad) {
    if (path.empty() || grad.count == 0) return;
    ID2D1PathGeometry* geo = geometry(path);
    if (!geo) return;
    ID2D1LinearGradientBrush* b = linearBrush(grad);
    if (!b) return;
    dc_->FillGeometry(geo, b);
}

void CanvasD2D::strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) {
    if (path.empty() || width <= 0.f || color.a() == 0) return;
    ID2D1PathGeometry* geo = geometry(path);
    if (!geo) return;
    dc_->DrawGeometry(geo, brush(color, 1.f), width, dashedStyle(dashLen, gapLen, width));
}

void CanvasD2D::fillEllipse(const Rect& r, Color color) {
    const D2D1_RECT_F rect = snapRect(r);
    const D2D1_ELLIPSE ellipse = D2D1::Ellipse(
        D2D1::Point2F((rect.left + rect.right) * 0.5f, (rect.top + rect.bottom) * 0.5f),
        (rect.right - rect.left) * 0.5f, (rect.bottom - rect.top) * 0.5f);
    dc_->FillEllipse(ellipse, brush(color, 1.f));
}

bool CanvasD2D::ensureBackdropBitmap(UINT32 copyW, UINT32 copyH, ID2D1Bitmap* targetBmp, FLOAT bmpDpiX, FLOAT bmpDpiY) {
    if (!dc11_ || !targetBmp || copyW == 0u || copyH == 0u) return false;
    const bool needShrink = backdropBmp_ &&
                            ((backdropW_ > copyW * 2u && backdropW_ > 512u) ||
                             (backdropH_ > copyH * 2u && backdropH_ > 512u));
    if (!backdropBmp_ || backdropW_ < copyW || backdropH_ < copyH || needShrink) {
        const UINT32 allocW = needShrink ? copyW : std::max(copyW, backdropW_);
        const UINT32 allocH = needShrink ? copyH : std::max(copyH, backdropH_);
        backdropBmp_.Reset();
        backdropW_ = 0u;
        backdropH_ = 0u;
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, targetBmp->GetPixelFormat(), bmpDpiX, bmpDpiY);
        if (FAILED(dc11_->CreateBitmap(D2D1::SizeU(allocW, allocH), nullptr, 0, &bp, &backdropBmp_)) || !backdropBmp_) {
            return false;
        }
        backdropW_ = allocW;
        backdropH_ = allocH;
    }
    return true;
}

bool CanvasD2D::beginBackdropScope(const Rect& worldDipBounds, float blurMarginDip) {
    if (!dc11_ || layerDepth_ > 0 || backdropScopeActive_ || worldDipBounds.empty()) return false;
    ComPtr<ID2D1Image> targetImg;
    dc11_->GetTarget(&targetImg);
    ComPtr<ID2D1Bitmap> targetBmp;
    if (!targetImg || FAILED(targetImg.As(&targetBmp)) || !targetBmp) return false;

    const D2D1_SIZE_U targetPx = targetBmp->GetPixelSize();
    FLOAT bmpDpiX = 96.f * scale_;
    FLOAT bmpDpiY = 96.f * scale_;
    targetBmp->GetDpi(&bmpDpiX, &bmpDpiY);
    const float bmpScaleX = (bmpDpiX > 0.f) ? (bmpDpiX / 96.f) : scale_;
    const float bmpScaleY = (bmpDpiY > 0.f) ? (bmpDpiY / 96.f) : scale_;

    const float marginDip = std::max(0.f, blurMarginDip);
    const int marginPxX = static_cast<int>(std::ceil(marginDip * bmpScaleX));
    const int marginPxY = static_cast<int>(std::ceil(marginDip * bmpScaleY));
    const int pxL = std::clamp(static_cast<int>(std::floor(worldDipBounds.x * bmpScaleX)) - marginPxX, 0, static_cast<int>(targetPx.width));
    const int pxT = std::clamp(static_cast<int>(std::floor(worldDipBounds.y * bmpScaleY)) - marginPxY, 0, static_cast<int>(targetPx.height));
    const int pxR = std::clamp(static_cast<int>(std::ceil(worldDipBounds.right() * bmpScaleX)) + marginPxX, 0, static_cast<int>(targetPx.width));
    const int pxB = std::clamp(static_cast<int>(std::ceil(worldDipBounds.bottom() * bmpScaleY)) + marginPxY, 0, static_cast<int>(targetPx.height));
    const UINT32 copyW = (pxR > pxL) ? static_cast<UINT32>(pxR - pxL) : 0u;
    const UINT32 copyH = (pxB > pxT) ? static_cast<UINT32>(pxB - pxT) : 0u;
    if (!ensureBackdropBitmap(copyW, copyH, targetBmp.Get(), bmpDpiX, bmpDpiY)) return false;

    if (FAILED(dc11_->Flush())) return false;
    const D2D1_POINT_2U dstPt = D2D1::Point2U(0, 0);
    const D2D1_RECT_U srcRc = D2D1::RectU(static_cast<UINT32>(pxL), static_cast<UINT32>(pxT),
                                          static_cast<UINT32>(pxR), static_cast<UINT32>(pxB));
    if (FAILED(backdropBmp_->CopyFromBitmap(&dstPt, targetBmp.Get(), &srcRc))) return false;

    backdropScopeActive_ = true;
    backdropScopeConsumed_ = false;
    backdropPxL_ = pxL;
    backdropPxT_ = pxT;
    backdropPxR_ = pxR;
    backdropPxB_ = pxB;
    backdropScaleX_ = bmpScaleX;
    backdropScaleY_ = bmpScaleY;
    return true;
}

bool CanvasD2D::endBackdropScope() {
    backdropScopeActive_ = false;
    return std::exchange(backdropScopeConsumed_, false);
}

void CanvasD2D::fillBackdropBlur(const Rect& r, float radius, float blurSigma, float saturate, Color tint) {
    if (r.w <= 0.f || r.h <= 0.f) return;
    if (blurSigma <= 0.5f) {
        fillRoundRect(r, radius, tint);
        return;
    }
    backdropBlurUsed_ = true;
    if (backdropScopeActive_) backdropScopeConsumed_ = true;

    // 计算当前世界变换下目标区域的逻辑包围盒，并登记毛玻璃区供内部文字保持一致灰度抗锯齿
    const Mat3x2& m = transform_.back();
    const Point p0 = m.transformPoint({ r.x, r.y });
    const Point p1 = m.transformPoint({ r.right(), r.y });
    const Point p2 = m.transformPoint({ r.right(), r.bottom() });
    const Point p3 = m.transformPoint({ r.x, r.bottom() });
    const float dipL = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float dipT = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float dipR = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float dipB = std::max({ p0.y, p1.y, p2.y, p3.y });
    if (dipR > dipL && dipB > dipT) {
        activeBackdrops_.push_back(Rect{ dipL, dipT, dipR - dipL, dipB - dipT });
    }

    // 仅在离屏图层内（layerDepth_ > 0）使用预捕获快照；主背板直绘时始终实时采样当前 targetBmp
    const bool useSnapshot = (layerDepth_ > 0) && backdropScopeActive_ && backdropBmp_ && dc11_;
    if (!dc11_ || (!useSnapshot && layerDepth_ > 0)) {
        // 无预捕获快照且位于离屏层内无法 Flush 拷贝主背板：轻微提浓磨砂底色回退
        Color fallbackTint = tint;
        if (layerDepth_ > 0 && tint.a() > 0u && tint.a() < 255u) {
            const float ta = static_cast<float>(tint.a()) / 255.f;
            fallbackTint = tint.withAlpha(std::clamp(ta + (1.f - ta) * 0.65f, ta, 0.94f));
        }
        fillRoundRect(r, radius, fallbackTint);
        return;
    }

    int drawPxL = 0;
    int drawPxT = 0;
    float bmpScaleX = scale_;
    float bmpScaleY = scale_;
    D2D1_RECT_F srcDip{};

    if (useSnapshot) {
        bmpScaleX = backdropScaleX_;
        bmpScaleY = backdropScaleY_;
        const int marginPxX = static_cast<int>(std::ceil(blurSigma * 3.f * bmpScaleX));
        const int marginPxY = static_cast<int>(std::ceil(blurSigma * 3.f * bmpScaleY));
        const int reqL = std::clamp(static_cast<int>(std::floor(dipL * bmpScaleX)) - marginPxX, backdropPxL_, backdropPxR_);
        const int reqT = std::clamp(static_cast<int>(std::floor(dipT * bmpScaleY)) - marginPxY, backdropPxT_, backdropPxB_);
        const int reqR = std::clamp(static_cast<int>(std::ceil(dipR * bmpScaleX)) + marginPxX, backdropPxL_, backdropPxR_);
        const int reqB = std::clamp(static_cast<int>(std::ceil(dipB * bmpScaleY)) + marginPxY, backdropPxT_, backdropPxB_);
        if (reqR <= reqL || reqB <= reqT) {
            fillRoundRect(r, radius, tint);
            return;
        }
        drawPxL = reqL;
        drawPxT = reqT;
        srcDip = D2D1::RectF(static_cast<float>(reqL - backdropPxL_) / bmpScaleX,
                             static_cast<float>(reqT - backdropPxT_) / bmpScaleY,
                             static_cast<float>(reqR - backdropPxL_) / bmpScaleX,
                             static_cast<float>(reqB - backdropPxT_) / bmpScaleY);
    } else {
        ComPtr<ID2D1Image> targetImg;
        dc11_->GetTarget(&targetImg);
        ComPtr<ID2D1Bitmap> targetBmp;
        if (!targetImg || FAILED(targetImg.As(&targetBmp)) || !targetBmp) {
            fillRoundRect(r, radius, tint);
            return;
        }
        const D2D1_SIZE_U targetPx = targetBmp->GetPixelSize();
        FLOAT bmpDpiX = 96.f * scale_;
        FLOAT bmpDpiY = 96.f * scale_;
        targetBmp->GetDpi(&bmpDpiX, &bmpDpiY);
        bmpScaleX = (bmpDpiX > 0.f) ? (bmpDpiX / 96.f) : scale_;
        bmpScaleY = (bmpDpiY > 0.f) ? (bmpDpiY / 96.f) : scale_;

        const int marginPxX = static_cast<int>(std::ceil(blurSigma * 3.f * bmpScaleX));
        const int marginPxY = static_cast<int>(std::ceil(blurSigma * 3.f * bmpScaleY));
        const int pxL = std::clamp(static_cast<int>(std::floor(dipL * bmpScaleX)) - marginPxX, 0, static_cast<int>(targetPx.width));
        const int pxT = std::clamp(static_cast<int>(std::floor(dipT * bmpScaleY)) - marginPxY, 0, static_cast<int>(targetPx.height));
        const int pxR = std::clamp(static_cast<int>(std::ceil(dipR * bmpScaleX)) + marginPxX, 0, static_cast<int>(targetPx.width));
        const int pxB = std::clamp(static_cast<int>(std::ceil(dipB * bmpScaleY)) + marginPxY, 0, static_cast<int>(targetPx.height));
        const UINT32 copyW = (pxR > pxL) ? static_cast<UINT32>(pxR - pxL) : 0u;
        const UINT32 copyH = (pxB > pxT) ? static_cast<UINT32>(pxB - pxT) : 0u;
        if (!ensureBackdropBitmap(copyW, copyH, targetBmp.Get(), bmpDpiX, bmpDpiY)) {
            fillRoundRect(r, radius, tint);
            return;
        }
        // 必须先冲洗当前 D2D 批处理命令，使 targetBmp 包含本帧已绘制的背景内容后再拷贝
        if (FAILED(dc11_->Flush())) {
            fillRoundRect(r, radius, tint);
            return;
        }
        const D2D1_POINT_2U dstPt = D2D1::Point2U(0, 0);
        const D2D1_RECT_U srcRc = D2D1::RectU(static_cast<UINT32>(pxL), static_cast<UINT32>(pxT),
                                              static_cast<UINT32>(pxR), static_cast<UINT32>(pxB));
        if (FAILED(backdropBmp_->CopyFromBitmap(&dstPt, targetBmp.Get(), &srcRc))) {
            fillRoundRect(r, radius, tint);
            return;
        }
        drawPxL = pxL;
        drawPxT = pxT;
        srcDip = D2D1::RectF(0.f, 0.f, static_cast<float>(copyW) / bmpScaleX, static_cast<float>(copyH) / bmpScaleY);
    }

    // 先按本次实际采样矩形裁剪，防止高斯模糊采样超出有效区域并读入历史显存残影
    if (!cropEffect_) {
        dc11_->CreateEffect(CLSID_D2D1Crop, &cropEffect_);
    }
    if (!blurEffect_) {
        if (FAILED(dc11_->CreateEffect(CLSID_D2D1GaussianBlur, &blurEffect_)) || !blurEffect_) {
            fillRoundRect(r, radius, tint);
            return;
        }
        blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
        blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    }
    if (cropEffect_) {
        cropEffect_->SetInput(0, backdropBmp_.Get());
        cropEffect_->SetValue(D2D1_CROP_PROP_RECT, srcDip);
        blurEffect_->SetInputEffect(0, cropEffect_.Get());
    } else {
        blurEffect_->SetInput(0, backdropBmp_.Get());
    }
    blurEffect_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blurSigma);

    ID2D1Image* outImg = nullptr;
    ComPtr<ID2D1Image> effOut;
    if (std::fabs(saturate - 1.f) > 0.02f) {
        if (!satEffect_) {
            dc11_->CreateEffect(CLSID_D2D1Saturation, &satEffect_);
        }
        if (satEffect_) {
            satEffect_->SetInputEffect(0, blurEffect_.Get());
            satEffect_->SetValue(D2D1_SATURATION_PROP_SATURATION, std::clamp(saturate, 0.f, 2.5f));
            satEffect_->GetOutput(&effOut);
            outImg = effOut.Get();
        }
    }
    if (!outImg) {
        blurEffect_->GetOutput(&effOut);
        outImg = effOut.Get();
    }

    pushRoundRectClip(r, Corners(radius));
    const Mat3x2 prev = transform_.back();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    const D2D1_POINT_2F drawPos = D2D1::Point2F(static_cast<float>(drawPxL) / bmpScaleX, static_cast<float>(drawPxT) / bmpScaleY);
    dc11_->DrawImage(outImg, &drawPos, &srcDip, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    dc_->SetTransform(toMatrix(prev));
    if (tint.a() > 0) fillRect(r, tint);
    popClip();
}

void CanvasD2D::fillRectGradient(const Rect& r, const LinearGradient& grad) {
    ID2D1LinearGradientBrush* b = linearBrush(grad);
    if (!b) return;
    dc_->FillRectangle(snapRect(r), b);
}

void CanvasD2D::fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) {
    ID2D1LinearGradientBrush* b = linearBrush(grad);
    if (!b) return;
    const D2D1_RECT_F rect = snapRect(r);
    if (uniformCorners(radii)) {
        const float rad = clampUniformRadius(rect, radii.tl);
        dc_->FillRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), b);
        return;
    }
    const ComPtr<ID2D1PathGeometry> geo = roundRectPath(rect, radii);
    if (!geo) return;
    dc_->FillGeometry(geo.Get(), b);
}

void CanvasD2D::strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad, float width) {
    ID2D1LinearGradientBrush* b = linearBrush(grad);
    if (!b) return;
    const D2D1_RECT_F outerRect = snapRect(r);
    const D2D1_RECT_F rect = strokeRect(r, width);
    if (uniformCorners(radii)) {
        const float inset = std::max(0.f, (rect.left - outerRect.left));
        const float outerRad = clampUniformRadius(outerRect, radii.tl);
        const float rad = clampUniformRadius(rect, std::max(0.f, outerRad - inset));
        dc_->DrawRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), b, width);
        return;
    }
    const ComPtr<ID2D1PathGeometry> geo = roundRectPath(rect, radii);
    if (!geo) return;
    dc_->DrawGeometry(geo.Get(), b, width);
}

void CanvasD2D::strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                                      float dashLen, float gapLen) {
    const D2D1_RECT_F rect = strokeRect(r, width);
    ID2D1StrokeStyle* style = dashedStyle(dashLen, gapLen, width);
    if (uniformCorners(radii)) {
        const float rad = clampUniformRadius(rect, radii.tl);
        dc_->DrawRoundedRectangle(D2D1::RoundedRect(rect, rad, rad), brush(color, 1.f), width, style);
        return;
    }
    const ComPtr<ID2D1PathGeometry> geo = roundRectPath(rect, radii);
    if (!geo) return;
    dc_->DrawGeometry(geo.Get(), brush(color, 1.f), width, style);
}

void CanvasD2D::drawLineDashed(const Point& a, const Point& b, Color color, float width,
                               float dashLen, float gapLen) {
    ID2D1SolidColorBrush* br = brush(color, 1.f);
    if (!br || width <= 0.f) return;
    Point p0 = a;
    Point p1 = b;
    if (identityTransform()) {
        const float s = scale_;
        const int physW = std::max(1, static_cast<int>(std::lround(width * s)));
        const float offset = (physW & 1) ? (0.5f / s) : 0.f;
        if (a.y == b.y) {
            const float y = std::round(a.y * s) / s + offset;
            p0 = { std::round(a.x * s) / s, y };
            p1 = { std::round(b.x * s) / s, y };
        } else if (a.x == b.x) {
            const float x = std::round(a.x * s) / s + offset;
            p0 = { x, std::round(a.y * s) / s };
            p1 = { x, std::round(b.y * s) / s };
        }
    }
    dc_->DrawLine(D2D1::Point2F(p0.x, p0.y), D2D1::Point2F(p1.x, p1.y), br, width,
                  dashedStyle(dashLen, gapLen, width));
}

void CanvasD2D::drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                           bool opaqueCaster) {
    if (r.w <= 0.f || r.h <= 0.f || color.a() == 0) return;
    const float alpha = static_cast<float>(color.a()) / 255.f;
    const Rect box = r.offset(0.f, offsetY).inset(-spread);
    if (box.w <= 0.f || box.h <= 0.f) return;
    const float rad = std::min(std::max(0.f, radius + spread), std::min(box.w, box.h) * 0.5f);
    const ShadowTile* tile = shadowTile(rad, blur, color.argb);
    if (!tile || !tile->bitmap) return;

    const float pad = static_cast<float>(tile->pad);
    const float dstL = box.x - pad;
    const float dstT = box.y - pad;
    const float dstR = box.right() + pad;
    const float dstB = box.bottom() + pad;
    const float dstW = dstR - dstL;
    const float dstH = dstB - dstT;

    const Rect cutR = r.inset(0.5f);
    const float cutRad = (cutR.w > 0.f && cutR.h > 0.f)
                             ? std::min(std::max(0.f, radius - 0.5f), std::min(cutR.w, cutR.h) * 0.5f)
                             : 0.f;

    // 局部重绘快路径剔除：脏区在投影包围盒外，或完全落在投影主体实心内部（如输入框光标呼吸/按钮转圈）时零开销跳过
    if (hasFrameClip_ && identityTransform()) {
        const Rect shadowRect{ dstL, dstT, dstW, dstH };
        if (shadowRect.intersect(frameClipDip_).empty()) return;
        if (cutR.w > 0.f && cutR.h > 0.f && rectInsideRoundRect(frameClipDip_, cutR, cutRad)) return;
    }

    const float srcS = static_cast<float>(tile->side);
    const float srcC = static_cast<float>(tile->corner);
    const float dstCx = std::min(srcC, dstW * 0.5f);
    const float dstCy = std::min(srcC, dstH * 0.5f);
    const float sx[4] = { 0.f, srcC, srcS - srcC, srcS };
    const float sy[4] = { 0.f, srcC, srcS - srcC, srcS };
    const float dx[4] = { dstL, dstL + dstCx, dstR - dstCx, dstR };
    const float dy[4] = { dstT, dstT + dstCy, dstB - dstCy, dstB };

    bool pushedLayer = false;
    bool pushedSwLayer = false;
    if (!opaqueCaster && cutR.w > 0.f && cutR.h > 0.f) {
        // 半透明/毛玻璃浮层复用原点相对的外圈挖空几何 + maskTransform 平移，避免每帧新建几何与布尔合并
        if (ID2D1PathGeometry* exteriorMask =
                shadowExteriorMask(dstL - r.x, dstT - r.y, dstR - r.x, dstB - r.y, cutR.w, cutR.h, cutRad)) {
            const D2D1_RECT_F outerBounds = D2D1::RectF(dstL, dstT, dstR, dstB);
            const D2D1_MATRIX_3X2_F maskXf = D2D1::Matrix3x2F::Translation(r.x, r.y);
            if (dc11_) {
                const D2D1_LAYER_PARAMETERS1 params = D2D1::LayerParameters1(
                    outerBounds, exteriorMask, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, maskXf, 1.f, nullptr,
                    D2D1_LAYER_OPTIONS1_NONE);
                dc11_->PushLayer(params, nullptr);
                pushedLayer = true;
            } else if (ID2D1Layer* layer = acquireSwLayer()) {
                const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
                    outerBounds, exteriorMask, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, maskXf, 1.f, nullptr,
                    D2D1_LAYER_OPTIONS_NONE);
                dc_->PushLayer(params, layer);
                pushedLayer = true;
                pushedSwLayer = true;
            }
        }
    }

    const bool centerCoveredByCaster =
        (opaqueCaster || pushedLayer) && (cutR.w > 0.f && cutR.h > 0.f) &&
        (dx[1] >= cutR.x && dx[2] <= cutR.right() && dy[1] >= cutR.y && dy[2] <= cutR.bottom());
    for (int row = 0; row < 3; ++row) {
        if (dy[row + 1] <= dy[row] || sy[row + 1] <= sy[row]) continue;
        for (int col = 0; col < 3; ++col) {
            if (row == 1 && col == 1 && centerCoveredByCaster) continue;
            if (dx[col + 1] <= dx[col] || sx[col + 1] <= sx[col]) continue;
            const D2D1_RECT_F srcRect = D2D1::RectF(sx[col], sy[row], sx[col + 1], sy[row + 1]);
            const D2D1_RECT_F dstRect = D2D1::RectF(dx[col], dy[row], dx[col + 1], dy[row + 1]);
            dc_->DrawBitmap(tile->bitmap.Get(), &dstRect, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRect);
        }
    }

    if (pushedLayer) {
        dc_->PopLayer();
        if (pushedSwLayer && swLayerDepth_ > 0) --swLayerDepth_;
    }
}

void CanvasD2D::drawLine(const Point& a, const Point& b, Color color, float width) {
    ID2D1SolidColorBrush* br = brush(color, 1.f);
    if (!br || width <= 0.f) return;
    Point p0 = a;
    Point p1 = b;
    if (identityTransform()) {
        // 奇数物理像素线宽偏移半像素落像素中心，偶数线宽落像素边，HiDPI 双倍屏不再发虚
        const float s = scale_;
        const int physW = std::max(1, static_cast<int>(std::lround(width * s)));
        const float offset = (physW & 1) ? (0.5f / s) : 0.f;
        const bool horizontal = a.y == b.y;
        const bool vertical = a.x == b.x;
        if (horizontal) {
            const float y = std::round(a.y * s) / s + offset;
            p0 = { std::round(a.x * s) / s, y };
            p1 = { std::round(b.x * s) / s, y };
        } else if (vertical) {
            const float x = std::round(a.x * s) / s + offset;
            p0 = { x, std::round(a.y * s) / s };
            p1 = { x, std::round(b.y * s) / s };
        } else {
            p0 = { std::round(a.x * s) / s, std::round(a.y * s) / s };
            p1 = { std::round(b.x * s) / s, std::round(b.y * s) / s };
        }
    }
    dc_->DrawLine(D2D1::Point2F(p0.x, p0.y), D2D1::Point2F(p1.x, p1.y), br, width);
}

// ---- 图像与文本 ----

void CanvasD2D::drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) {
    if (!img.valid()) return;
    // ImageRef 不拥有资源：resource 是图像后端交出的 IUnknown*，这里只取 ID2D1Bitmap
    ComPtr<ID2D1Bitmap> bitmap;
    if (FAILED(static_cast<IUnknown*>(img.resource)->QueryInterface(IID_PPV_ARGS(bitmap.GetAddressOf())))) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "image resource is not an ID2D1Bitmap");
        return;
    }
    const D2D1_RECT_F target = snapRect(dst);
    if (src.empty()) {
        dc_->DrawBitmap(bitmap.Get(), &target, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    const D2D1_RECT_F source = D2D1::RectF(src.x, src.y, src.right(), src.bottom());
    dc_->DrawBitmap(bitmap.Get(), &target, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
}

void CanvasD2D::punchHole(const Rect& r, const Corners& radii, float opacity) {
    if (!compositionPunchEnabled_ || !dc11_ || r.empty() || opacity <= 0.f) return;
    const D2D1_RECT_F dr = snapRect(r);
    const D2D1_PRIMITIVE_BLEND prevBlend = dc11_->GetPrimitiveBlend();
    // D2D1_PRIMITIVE_BLEND_COPY 直接以目标 Alpha=0 覆写圆角矩形像素，零离屏层开销且边缘抗锯齿平滑
    dc11_->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
    const float clearAlpha = std::clamp(1.f - opacity, 0.f, 1.f);
    ID2D1SolidColorBrush* br = brush(Color(0x00000000u).withAlpha(clearAlpha), 1.f);
    const float maxR = std::max({ radii.tl, radii.tr, radii.br, radii.bl });
    if (maxR <= 0.01f) {
        dc11_->FillRectangle(dr, br);
    } else if (radii.tl == radii.tr && radii.tl == radii.br && radii.tl == radii.bl) {
        const float cr = clampUniformRadius(dr, radii.tl);
        dc11_->FillRoundedRectangle(D2D1::RoundedRect(dr, cr, cr), br);
    } else if (auto path = roundRectPath(dr, radii)) {
        dc11_->FillGeometry(path.Get(), br);
    } else {
        dc11_->FillRectangle(dr, br);
    }
    dc11_->SetPrimitiveBlend(prevBlend);

    // 记录窗口空间下的活跃洞区（四角变换精确包围盒）：后续覆盖在其上的浮层文字自动切灰度抗锯齿，窗口其余实底区保留 ClearType
    const Mat3x2& m = transform_.back();
    const Point p0 = m.transformPoint(Point{ r.x, r.y });
    const Point p1 = m.transformPoint(Point{ r.right(), r.y });
    const Point p2 = m.transformPoint(Point{ r.right(), r.bottom() });
    const Point p3 = m.transformPoint(Point{ r.x, r.bottom() });
    const float minX = std::min({ p0.x, p1.x, p2.x, p3.x });
    const float minY = std::min({ p0.y, p1.y, p2.y, p3.y });
    const float maxX = std::max({ p0.x, p1.x, p2.x, p3.x });
    const float maxY = std::max({ p0.y, p1.y, p2.y, p3.y });
    activeHoles_.push_back(Rect{ minX, minY, std::max(0.f, maxX - minX), std::max(0.f, maxY - minY) });
}

void CanvasD2D::drawText(const TextLayout& layout, const Point& pos, Color color) {
    const TextLayoutD2D& text = asLayoutD2D(layout);
    // 亮色 ClearType、暗色灰度由主题决定（03 §8）；
    // 处于 D2D 离屏图层（圆角裁剪或透明度层）内，或文字落在本帧 punchHole 挖洞区上方时，
    // 目标表面含透明/半透明像素，ClearType 子像素混合会白化发虚，仅对该局部切换灰度抗锯齿。
    bool overTransparentSurface = false;
    if (!activeHoles_.empty() || !activeBackdrops_.empty()) {
        const Mat3x2& m = transform_.back();
        const Point p0 = m.transformPoint(pos);
        const Point p1 = m.transformPoint(Point{ pos.x + layout.width(), pos.y + layout.height() });
        const Rect tb{ std::min(p0.x, p1.x), std::min(p0.y, p1.y),
                       std::max(1.f, std::fabs(p1.x - p0.x)), std::max(1.f, std::fabs(p1.y - p0.y)) };
        for (const Rect& hole : activeHoles_) {
            if (!tb.intersect(hole).empty()) {
                overTransparentSurface = true;
                break;
            }
        }
        if (!overTransparentSurface) {
            for (const Rect& bd : activeBackdrops_) {
                if (!tb.intersect(bd).empty()) {
                    overTransparentSurface = true;
                    break;
                }
            }
        }
    }
    const bool idXf = identityTransform();
    const bool useGrayscale = grayscaleText_ || layerDepth_ > 0 || overTransparentSurface || !idXf;
    dc_->SetTextAntialiasMode(useGrayscale ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                                           : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    // 静止恒等变换下基线对齐物理像素避免发虚；缩放/平移动画期间关闭像素吸附，消除逐行跳格抖动
    const float x = idXf ? std::round(pos.x * scale_) / scale_ : pos.x;
    const float y = idXf ? std::round(pos.y * scale_) / scale_ : pos.y;
    D2D1_DRAW_TEXT_OPTIONS textOpts = D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT;
    if (!idXf) textOpts |= D2D1_DRAW_TEXT_OPTIONS_NO_SNAP;
    dc_->DrawTextLayout(D2D1::Point2F(x, y), text.native(), brush(color, 1.f), textOpts);
}

void CanvasD2D::drawDuotoneSvg(const SvgRef& svg, const Rect& dst, Color color) {
    const CompiledDuotoneIcon* icon = duotoneIconGeometry(svg.name);
    if (!icon || !icon->def) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "unknown duotone icon | code=6002 name=%ls",
                       svg.name != nullptr ? svg.name : L"(null)");
        const float side = std::min(dst.w, dst.h);
        fillRect(Rect{ dst.x + (dst.w - side) * 0.5f, dst.y + (dst.h - side) * 0.5f, side, side }, color);
        return;
    }

    const Color secondary = svg.secondaryColor.a() > 0
                                ? svg.secondaryColor
                                : deriveDuotoneSecondary(color, Color::rgb(0xFFFFFF), 0.4f);

    const float minSide = std::min(dst.w, dst.h);
    const float k = minSide / kDuotoneSpace;
    float tx = dst.x + (dst.w - kDuotoneSpace * k) * 0.5f;
    float ty = dst.y + (dst.h - kDuotoneSpace * k) * 0.5f;
    if (identityTransform()) {
        tx = std::round(tx * scale_) / scale_;
        ty = std::round(ty * scale_) / scale_;
    }

    const Mat3x2 fitMat = icon->def->scale != 1.f
                              ? Mat3x2::scaleAbout(icon->def->scale, icon->def->scale, { 8.f, 8.f })
                              : Mat3x2{};
    const Mat3x2 iconToDst{ k, 0.f, 0.f, k, tx, ty };
    const Mat3x2 previous = transform_.back();
    const Mat3x2 baseWorld = multiply(multiply(fitMat, iconToDst), previous);

    const float anim = std::clamp(svg.animProgress, 0.f, 1.f);
    if (anim <= 0.001f || icon->def->moveCount == 0) {
        dc_->SetTransform(toMatrix(baseWorld));
        for (const CompiledDuotonePiece& piece : icon->staticPieces) {
            const Color paint = piece.tone == 0 ? color : secondary;
            if (paint.a() == 0) continue;
            if (ID2D1SolidColorBrush* br = brush(paint, 1.f)) {
                dc_->FillGeometry(piece.geo.Get(), br);
            }
        }
        dc_->SetTransform(toMatrix(previous));
        return;
    }

    // 动态路径：逐层求值姿态与增量遮挡（保持与图层顺序一致的绘制与相对 gap 裁切）
    const DuotoneIconDef& def = *icon->def;
    const DuotonePose allPose = evalDuotonePose(def, -1, anim, svg.animReturning);
    if (allPose.opacity <= 0.005f || isSingularMat(allPose.transform)) return;

    std::vector<DuotonePose> poses(def.layerCount);
    for (uint16_t i = 0; i < def.layerCount; ++i) {
        poses[i] = evalDuotonePose(def, static_cast<int16_t>(i), anim, svg.animReturning);
    }

    const Mat3x2 allWorld = multiply(allPose.transform, baseWorld);
    const float fitScale = def.scale > 0.f ? def.scale : 1.f;

    for (uint16_t i = 0; i < def.layerCount; ++i) {
        const CompiledDuotoneLayer& cl = icon->layers[i];
        const DuotonePose& lp = poses[i];
        const float opacity = lp.opacity * allPose.opacity;
        if (opacity <= 0.005f || isSingularMat(lp.transform)) continue;

        const Color baseColor = cl.tone == 0 ? color : secondary;
        if (baseColor.a() == 0) continue;

        const Mat3x2 worldMat = multiply(lp.transform, allWorld);
        dc_->SetTransform(toMatrix(worldMat));

        if (cl.strokeWidth > 0.f && lp.hasStrokeProgress && lp.strokeProgress < 0.995f) {
            if (lp.strokeProgress < 0.01f || !cl.rawGeo) continue;
            if (cl.rawLength < 0.f) {
                float len = 0.f;
                if (SUCCEEDED(cl.rawGeo->ComputeLength(nullptr, &len))) cl.rawLength = len;
                else cl.rawLength = 0.f;
            }
            if (cl.rawLength <= 0.f) continue;
            const float sw = cl.strokeWidth / fitScale;
            const float dashes[2] = { (cl.rawLength * lp.strokeProgress) / sw, (cl.rawLength * 2.f) / sw };
            const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f,
                D2D1_DASH_STYLE_CUSTOM, 0.f);
            ComPtr<ID2D1StrokeStyle> dashStyle;
            if (SUCCEEDED(factory_->CreateStrokeStyle(props, dashes, 2, &dashStyle))) {
                if (ID2D1SolidColorBrush* br = brush(baseColor, opacity)) {
                    dc_->DrawGeometry(cl.rawGeo.Get(), br, sw, dashStyle.Get());
                }
            }
            continue;
        }

        if (!cl.drawGeo) continue;
        ComPtr<ID2D1Geometry> geo = cl.drawGeo;
        const Mat3x2 invSelf = inverseMat(lp.transform);
        for (uint16_t j = i + 1; j < def.layerCount && geo; ++j) {
            const CompiledDuotoneLayer& upper = icon->layers[j];
            if (!upper.gapGeo || upper.partId == cl.partId || poses[j].opacity <= 0.15f ||
                isSingularMat(poses[j].transform)) {
                continue;
            }
            const Mat3x2 rel = multiply(poses[j].transform, invSelf);
            ComPtr<ID2D1TransformedGeometry> tGap;
            if (SUCCEEDED(factory_->CreateTransformedGeometry(upper.gapGeo.Get(), toMatrix(rel), &tGap))) {
                if (ComPtr<ID2D1PathGeometry> excluded = excludeGeometry(geo.Get(), tGap.Get())) {
                    geo = excluded;
                }
            }
        }
        if (geo) {
            if (ID2D1SolidColorBrush* br = brush(baseColor, opacity)) {
                dc_->FillGeometry(geo.Get(), br);
            }
        }
    }

    dc_->SetTransform(toMatrix(previous));
}

void CanvasD2D::drawSvg(const SvgRef& svg, const Rect& dst, Color color) {
    if (dst.w <= 0.f || dst.h <= 0.f) return;
    if (svg.style == IconStyle::Duotone) {
        drawDuotoneSvg(svg, dst, color);
        return;
    }
    const CompiledIcon* icon = iconGeometry(svg.name);
    if (!icon) {
        // 6002 图标名不存在：画占位方块并告警（18 §2）
        el::logMessage(el::LogLevel::Warn, "gfx  ", "unknown icon | code=6002 name=%ls",
                       svg.name != nullptr ? svg.name : L"(null)");
        const float side = std::min(dst.w, dst.h);
        fillRect(Rect{ dst.x + (dst.w - side) * 0.5f, dst.y + (dst.h - side) * 0.5f, side, side }, color);
        return;
    }
    // 24x24 设计空间等比缩放到 dst 并居中，原点对齐到物理像素网格
    const float minSide = std::min(dst.w, dst.h);
    const float k = minSide / kIconSpace;
    float tx = dst.x + (dst.w - kIconSpace * k) * 0.5f;
    float ty = dst.y + (dst.h - kIconSpace * k) * 0.5f;
    if (identityTransform()) {
        tx = std::round(tx * scale_) / scale_;
        ty = std::round(ty * scale_) / scale_;
    }
    const Mat3x2 local{ k, 0.f, 0.f, k, tx, ty };
    const Mat3x2 previous = transform_.back();
    dc_->SetTransform(toMatrix(multiply(local, previous)));
    if (icon->subtle) {
        if (ID2D1SolidColorBrush* sb = brush(color, kIconSubtleAlpha)) {
            dc_->FillGeometry(icon->subtle.Get(), sb);
        }
    }
    if (icon->solid) {
        if (ID2D1SolidColorBrush* fb = brush(color, 1.f)) {
            dc_->FillGeometry(icon->solid.Get(), fb);
        }
    }
    if (icon->stroke) {
        if (ID2D1SolidColorBrush* kb = brush(color, 1.f)) {
            // 小尺寸光学线宽补偿：12~18px 下避免线宽线性缩到 <1px 发虚发淡
            const float opticalBoost = minSide < 20.f ? std::clamp(1.f + (20.f - minSide) * 0.025f, 1.f, 1.32f) : 1.f;
            dc_->DrawGeometry(icon->stroke.Get(), kb, icon->strokeWidth * opticalBoost, strokeStyle_.Get());
        }
    }
    dc_->SetTransform(toMatrix(previous));
}

void CanvasD2D::rebindTarget(ID2D1RenderTarget* target, float dpi) {
    dc_ = target;
    dc11_.Reset();
    if (dc_) {
        dc_.As(&dc11_);
        dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    scale_ = dpi / 96.f;
    brushes_.clear();
    brushIndex_.clear();
    gradientBrushes_.clear();
    shadowTiles_.clear();
    shadowMasks_.clear();
    hasFrameClip_ = false;
    activeHoles_.clear();
    activeBackdrops_.clear();
    backdropBmp_.Reset();
    backdropW_ = 0;
    backdropH_ = 0;
    backdropScopeActive_ = false;
    backdropScopeConsumed_ = false;
    backdropBlurUsed_ = false;
    cropEffect_.Reset();
    blurEffect_.Reset();
    satEffect_.Reset();
    swLayers_.clear();
    swLayerDepth_ = 0;
    stateStack_.clear();
    layerDepth_ = 0;
    transform_.assign(1, Mat3x2{});
}

// ---- 后端入口（renderer_d2d.cpp 有相同声明） ----

Canvas* createCanvasD2D(ID2D1RenderTarget* target, float dpi, bool grayscaleText) {
    return new CanvasD2D(target, dpi, grayscaleText);
}

void resetCanvasD2D(Canvas* canvas) { static_cast<CanvasD2D*>(canvas)->resetState(); }

void setCanvasFrameClipD2D(Canvas* canvas, const Rect& clipDip) {
    static_cast<CanvasD2D*>(canvas)->setFrameClip(clipDip);
}

void rebindCanvasD2D(Canvas* canvas, ID2D1RenderTarget* target, float dpi) {
    static_cast<CanvasD2D*>(canvas)->rebindTarget(target, dpi);
}

void setCanvasCompositionPunchD2D(Canvas* canvas, bool enabled) {
    static_cast<CanvasD2D*>(canvas)->setCompositionPunchEnabled(enabled);
}

void setCanvasGrayscaleTextD2D(Canvas* canvas, bool grayscale) {
    static_cast<CanvasD2D*>(canvas)->setGrayscaleText(grayscale);
}

}  // namespace el::detail
