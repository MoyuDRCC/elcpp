// 基础值类型：矩形、颜色、边距、对齐。全部为 POD，不分配，可逐位比较。
#pragma once

#include <cstdint>
#include <cmath>
#include <algorithm>

namespace el {

// 无界约束用大常量表示，不用 -1 之类哨兵（11 §1）
inline constexpr float kInfinity = 1e9f;

// 布局约束（02 §2）：父节点给子节点的尺寸上下界，max 为 kInfinity 表示不限。
// 自定义测量回调（PaintBox）与内核同一份定义，避免两套语义
struct Constraints {
    float minW = 0.f, minH = 0.f;
    float maxW = kInfinity, maxH = kInfinity;

    // 测量回调里解析"这一轴到底有多少可用空间"：父容器给了上限就用上限，无界时退回 min 与 fallback。
    // 自绘节点直接用 c.maxW 会得到 kInfinity 或 0，这是"界面一片空白"的常见成因（02 §2）
    float availableWidth(float fallback = 0.f) const {
        if (maxW < kInfinity * 0.5f) return maxW;
        return minW > 0.f ? minW : fallback;
    }
    float availableHeight(float fallback = 0.f) const {
        if (maxH < kInfinity * 0.5f) return maxH;
        return minH > 0.f ? minH : fallback;
    }
};

struct Point {
    float x = 0.f, y = 0.f;
};
struct Size {
    float w = 0.f, h = 0.f;
};

// 矩形语义为 [x, x+w) × [y, y+h)；布局全程浮点，取整只在绘制前（11 §7）
struct Rect {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;

    float right() const { return x + w; }
    float bottom() const { return y + h; }
    Point center() const { return { x + w * 0.5f, y + h * 0.5f }; }
    bool empty() const { return w <= 0.f || h <= 0.f; }
    bool contains(Point p) const { return p.x >= x && p.x < right() && p.y >= y && p.y < bottom(); }
    Rect offset(float dx, float dy) const { return { x + dx, y + dy, w, h }; }
    Rect inset(float d) const { return { x + d, y + d, w - 2 * d, h - 2 * d }; }
    Rect intersect(const Rect& o) const {
        const float l = std::max(x, o.x), t = std::max(y, o.y);
        const float r = std::min(right(), o.right()), b = std::min(bottom(), o.bottom());
        return { l, t, std::max(0.f, r - l), std::max(0.f, b - t) };
    }
    bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

struct Edges {
    float l = 0.f, t = 0.f, r = 0.f, b = 0.f;
    Edges() = default;
    Edges(float all) : l(all), t(all), r(all), b(all) {}
    Edges(float horizontal, float vertical) : l(horizontal), t(vertical), r(horizontal), b(vertical) {}
    Edges(float left, float top, float right, float bottom) : l(left), t(top), r(right), b(bottom) {}
    float horizontal() const { return l + r; }
    float vertical() const { return t + b; }
    bool operator==(const Edges& o) const { return l == o.l && t == o.t && r == o.r && b == o.b; }
};

// 8 位 ARGB；参与绘制期 token 解析，不做对象封装（03 §2）
struct Color {
    uint32_t argb = 0xFF000000u;

    constexpr Color() = default;
    constexpr explicit Color(uint32_t v) : argb(v) {}

    static constexpr Color rgb(uint32_t v) { return Color(v | 0xFF000000u); }
    static constexpr Color argbV(uint32_t a, uint32_t v) { return Color((a << 24) | (v & 0x00FFFFFFu)); }
    constexpr uint32_t r() const { return (argb >> 16) & 0xFF; }
    constexpr uint32_t g() const { return (argb >> 8) & 0xFF; }
    constexpr uint32_t b() const { return argb & 0xFF; }
    constexpr uint32_t a() const { return (argb >> 24) & 0xFF; }
    // 整体替换透明度：token 变体（如 color.primary@0.12）在解析期完成，绘制期只用结果
    constexpr Color withAlpha(float alpha) const {
        const uint32_t av = (uint32_t)(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
        return Color((argb & 0x00FFFFFFu) | (av << 24));
    }
    // 按比例缩放原有透明度：保留半透明主题 Token 自身 Alpha，避免覆写为实色
    constexpr Color scaleAlpha(float factor) const {
        const float scaled = (static_cast<float>(a()) / 255.f) * std::clamp(factor, 0.f, 1.f);
        const uint32_t av = static_cast<uint32_t>(std::clamp(scaled, 0.f, 1.f) * 255.f + 0.5f);
        return Color((argb & 0x00FFFFFFu) | (av << 24));
    }
    // 标准 Source-Over 合成至不透明底色：用于 DWM 窗口边框等仅接受不透明 RGB 的系统接口
    constexpr Color compositeOver(Color backdrop) const {
        if (a() >= 255u) return Color(argb | 0xFF000000u);
        const float sa = static_cast<float>(a()) / 255.f;
        const float inv = 1.f - sa;
        const auto blend = [sa, inv](uint32_t fg, uint32_t bg) -> uint32_t {
            return static_cast<uint32_t>(
                std::clamp(static_cast<float>(fg) * sa + static_cast<float>(bg) * inv, 0.f, 255.f) + 0.5f);
        };
        return Color(0xFF000000u | (blend(r(), backdrop.r()) << 16) | (blend(g(), backdrop.g()) << 8) |
                     blend(b(), backdrop.b()));
    }
    // 预乘 Alpha 线性混色（t=0 为自身，t=1 为 other）：
    // 对齐 CSS Color 4 规范，消除透明底/不透明实底与半透明悬停色插值时中段闪出深灰或黑边的问题
    constexpr Color mix(Color other, float t) const {
        const float k = std::clamp(t, 0.f, 1.f);
        if (k <= 0.f) return *this;
        if (k >= 1.f) return other;
        if (a() == other.a()) {
            const auto lerpCh = [k](uint32_t c0, uint32_t c1) -> uint32_t {
                return static_cast<uint32_t>(
                    static_cast<float>(c0) + (static_cast<float>(c1) - static_cast<float>(c0)) * k + 0.5f);
            };
            return Color((a() << 24) | (lerpCh(r(), other.r()) << 16) | (lerpCh(g(), other.g()) << 8) |
                         lerpCh(b(), other.b()));
        }
        const float a0 = static_cast<float>(a()) / 255.f;
        const float a1 = static_cast<float>(other.a()) / 255.f;
        const float w0 = a0 * (1.f - k);
        const float w1 = a1 * k;
        const float na = w0 + w1;
        if (na <= 1e-6f) return Color(0u);
        const float inv = 1.f / na;
        const auto premulCh = [w0, w1, inv](uint32_t c0, uint32_t c1) -> uint32_t {
            const float v = (static_cast<float>(c0) * w0 + static_cast<float>(c1) * w1) * inv;
            return static_cast<uint32_t>(std::clamp(v, 0.f, 255.f) + 0.5f);
        };
        const uint32_t outA = static_cast<uint32_t>(std::clamp(na, 0.f, 1.f) * 255.f + 0.5f);
        return Color((outA << 24) | (premulCh(r(), other.r()) << 16) | (premulCh(g(), other.g()) << 8) |
                     premulCh(b(), other.b()));
    }
    // 感知友好的 HSL 亮度微调（delta ∈ [-1, 1]）：避免 sRGB 直接混黑让暖色发脏
    Color adjustLightness(float delta) const {
        const float rf = static_cast<float>(r()) / 255.f;
        const float gf = static_cast<float>(g()) / 255.f;
        const float bf = static_cast<float>(b()) / 255.f;
        const float maxc = std::max({ rf, gf, bf });
        const float minc = std::min({ rf, gf, bf });
        const float d = maxc - minc;
        float h = 0.f, s = 0.f;
        float l = (maxc + minc) * 0.5f;
        if (d > 1e-5f) {
            s = l > 0.5f ? d / (2.f - maxc - minc) : d / (maxc + minc);
            if (maxc == rf) h = (gf - bf) / d + (gf < bf ? 6.f : 0.f);
            else if (maxc == gf) h = (bf - rf) / d + 2.f;
            else h = (rf - gf) / d + 4.f;
            h /= 6.f;
        }
        l = std::clamp(l + delta, 0.f, 1.f);
        auto hue2rgb = [](float p, float q, float t) {
            if (t < 0.f) t += 1.f;
            if (t > 1.f) t -= 1.f;
            if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
            if (t < 0.5f) return q;
            if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
            return p;
        };
        float nr = l, ng = l, nb = l;
        if (s > 1e-5f) {
            const float q = l < 0.5f ? l * (1.f + s) : l + s - l * s;
            const float p = 2.f * l - q;
            nr = hue2rgb(p, q, h + 1.f / 3.f);
            ng = hue2rgb(p, q, h);
            nb = hue2rgb(p, q, h - 1.f / 3.f);
        }
        const auto ch = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
        return Color((a() << 24) | (ch(nr) << 16) | (ch(ng) << 8) | ch(nb));
    }
    // 感知均匀 Oklab 混色（Björn Ottosson 公式）：在蓝→黄、红→青等互补色过渡中避免 sRGB 中段发灰发暗
    Color mixOklab(Color other, float t) const {
        t = std::clamp(t, 0.f, 1.f);
        if (t <= 0.f) return *this;
        if (t >= 1.f) return other;
        auto toLinear = [](uint32_t c8) -> float {
            const float s = static_cast<float>(c8) / 255.f;
            return s <= 0.04045f ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
        };
        auto toSrgb8 = [](float lin) -> uint32_t {
            const float c = std::clamp(lin, 0.f, 1.f);
            const float s = c <= 0.0031308f ? (12.92f * c) : (1.055f * std::pow(c, 1.f / 2.4f) - 0.055f);
            return static_cast<uint32_t>(std::clamp(s, 0.f, 1.f) * 255.f + 0.5f);
        };
        auto rgbToLab = [&](Color col, float& L, float& A, float& B) {
            const float r = toLinear(col.r());
            const float g = toLinear(col.g());
            const float b = toLinear(col.b());
            const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
            const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
            const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
            L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
            A = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
            B = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
        };
        float L0 = 0.f, a0 = 0.f, b0 = 0.f;
        float L1 = 0.f, a1 = 0.f, b1 = 0.f;
        rgbToLab(*this, L0, a0, b0);
        rgbToLab(other, L1, a1, b1);
        const float L = L0 + (L1 - L0) * t;
        const float A = a0 + (a1 - a0) * t;
        const float B = b0 + (b1 - b0) * t;
        const float l_ = L + 0.3963377774f * A + 0.2158037573f * B;
        const float m_ = L - 0.1055613458f * A - 0.0638541728f * B;
        const float s_ = L - 0.0894841775f * A - 1.2914855480f * B;
        const float l = l_ * l_ * l_;
        const float m = m_ * m_ * m_;
        const float s = s_ * s_ * s_;
        const float r = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
        const float g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
        const float b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
        const uint32_t na = static_cast<uint32_t>(
            std::clamp(static_cast<float>(a()) + (static_cast<float>(other.a()) - static_cast<float>(a())) * t,
                       0.f, 255.f) + 0.5f);
        return Color((na << 24) | (toSrgb8(r) << 16) | (toSrgb8(g) << 8) | toSrgb8(b));
    }
    constexpr bool operator==(const Color& o) const { return argb == o.argb; }
};

// 轻量线性渐变描述（零堆分配，最多 4 个色标，覆盖按钮受光、高光描边、进度条与骨架屏扫光）
struct GradientStop {
    float pos = 0.f;  // 0..1
    Color color;
};

struct LinearGradient {
    Point start{};
    Point end{};
    GradientStop stops[4]{};
    uint8_t count = 0;

    static LinearGradient vertical(const Rect& r, Color top, Color bottom) {
        LinearGradient g;
        g.start = { r.x, r.y };
        g.end = { r.x, r.bottom() };
        g.stops[0] = { 0.f, top };
        g.stops[1] = { 1.f, bottom };
        g.count = 2;
        return g;
    }
    static LinearGradient horizontal(const Rect& r, Color left, Color right) {
        LinearGradient g;
        g.start = { r.x, r.y };
        g.end = { r.right(), r.y };
        g.stops[0] = { 0.f, left };
        g.stops[1] = { 1.f, right };
        g.count = 2;
        return g;
    }
    // Oklab 感知均匀线性渐变：预展开为 4 个 Oklab 中间色标，D2D / Cairo / Vulkan 零改后端直接生效
    static LinearGradient oklab(Point startPt, Point endPt, Color c0, Color c1) {
        LinearGradient g;
        g.start = startPt;
        g.end = endPt;
        g.stops[0] = { 0.f, c0 };
        g.stops[1] = { 1.f / 3.f, c0.mixOklab(c1, 1.f / 3.f) };
        g.stops[2] = { 2.f / 3.f, c0.mixOklab(c1, 2.f / 3.f) };
        g.stops[3] = { 1.f, c1 };
        g.count = 4;
        return g;
    }
    static LinearGradient horizontalOklab(const Rect& r, Color left, Color right) {
        return oklab({ r.x, r.y }, { r.right(), r.y }, left, right);
    }
    static LinearGradient verticalOklab(const Rect& r, Color top, Color bottom) {
        return oklab({ r.x, r.y }, { r.x, r.bottom() }, top, bottom);
    }
};

// 四角独立圆角（卡片标题区、表头只圆上两角）
struct Corners {
    float tl = 0.f, tr = 0.f, br = 0.f, bl = 0.f;
    Corners() = default;
    explicit Corners(float all) : tl(all), tr(all), br(all), bl(all) {}
    Corners(float top, float bottom) : tl(top), tr(top), br(bottom), bl(bottom) {}
    Corners(float topLeft, float topRight, float bottomRight, float bottomLeft)
        : tl(topLeft), tr(topRight), br(bottomRight), bl(bottomLeft) {}
    bool operator==(const Corners& o) const { return tl == o.tl && tr == o.tr && br == o.br && bl == o.bl; }
};

enum class Align : uint8_t { Start, Center, End, Stretch };
enum class Justify : uint8_t { Start, Center, End, SpaceBetween };
enum class Orientation : uint8_t { Horizontal, Vertical };
enum class CursorShape : uint8_t {
    Arrow,
    IBeam,
    Hand,
    SizeWE,
    SizeNS,
    NotAllowed,
    Move,
    SizeNWSE,
    SizeNESW,
    Grab,
    Grabbing,
    ZoomIn
};

// 非拥有只读 RGBA8888 像素视图（非预乘，每行 width * 4 字节；保持 base.h 零 <vector> POD 约定）
struct RgbaImageView {
    const uint8_t* data = nullptr;
    int width = 0;
    int height = 0;

    bool empty() const { return !data || width <= 0 || height <= 0; }
};
// 控件尺寸档：24 / 32 / 40（08 §2）
enum class ControlSize : uint8_t { Sm, Md, Lg };

// 仿射矩阵（pushTransform 使用）：[m11 m12; m21 m22; dx dy]（行向量约定 p' = p * M）
struct Mat3x2 {
    float m11 = 1.f, m12 = 0.f, m21 = 0.f, m22 = 1.f, dx = 0.f, dy = 0.f;
    static Mat3x2 translate(float x, float y) { Mat3x2 m; m.dx = x; m.dy = y; return m; }
    static Mat3x2 scaleAbout(float sx, float sy, Point pivot) {
        Mat3x2 m;
        m.m11 = sx;
        m.m22 = sy;
        m.dx = pivot.x * (1.f - sx);
        m.dy = pivot.y * (1.f - sy);
        return m;
    }
    static Mat3x2 rotateAbout(float degrees, Point pivot) {
        const float rad = degrees * 3.14159265358979f / 180.f;
        const float cs = std::cos(rad);
        const float sn = std::sin(rad);
        Mat3x2 m;
        m.m11 = cs;
        m.m12 = sn;
        m.m21 = -sn;
        m.m22 = cs;
        m.dx = pivot.x - (cs * pivot.x - sn * pivot.y);
        m.dy = pivot.y - (sn * pivot.x + cs * pivot.y);
        return m;
    }
    Point transformPoint(Point p) const {
        return { p.x * m11 + p.y * m21 + dx, p.x * m12 + p.y * m22 + dy };
    }
    bool invert(Mat3x2* out) const {
        const float det = m11 * m22 - m12 * m21;
        if (std::fabs(det) < 1e-7f) return false;
        const float invDet = 1.f / det;
        Mat3x2 inv;
        inv.m11 = m22 * invDet;
        inv.m12 = -m12 * invDet;
        inv.m21 = -m21 * invDet;
        inv.m22 = m11 * invDet;
        inv.dx = -(dx * inv.m11 + dy * inv.m21);
        inv.dy = -(dx * inv.m12 + dy * inv.m22);
        if (out) *out = inv;
        return true;
    }
    Mat3x2 operator*(const Mat3x2& b) const {
        Mat3x2 m;
        m.m11 = m11 * b.m11 + m12 * b.m21;
        m.m12 = m11 * b.m12 + m12 * b.m22;
        m.m21 = m21 * b.m11 + m22 * b.m21;
        m.m22 = m21 * b.m12 + m22 * b.m22;
        m.dx = dx * b.m11 + dy * b.m21 + b.dx;
        m.dy = dx * b.m12 + dy * b.m22 + b.dy;
        return m;
    }
};

inline Size operator+(Size a, Size b) { return { a.w + b.w, a.h + b.h }; }
inline Rect operator+(Rect r, Point p) { return { r.x + p.x, r.y + p.y, r.w, r.h }; }
inline bool isFinite(float v) { return std::isfinite(v) && v < kInfinity * 0.5f && v > -kInfinity * 0.5f; }

}  // namespace el