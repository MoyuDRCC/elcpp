// 绘制接口：只回答"画什么"，不回答"用什么画"。
// 18 个方法分四组：状态栈 6 个、几何 6 个、图像与文本 2 个、线/图标/四角圆角 4 个（03 §2）。
#pragma once

#include "el/base.h"
#include "el/gfx/path.h"

namespace el {

class TextLayout;

// 图标风格：Outline 为 24×24 线性/衬底图标，Duotone 为 16×16 双色面性图标
enum class IconStyle : uint8_t {
    Outline = 0,
    Duotone = 1,
};

// 资源句柄：不拥有资源，实际加载与缓存在后端
struct ImageRef {
    void* resource = nullptr;
    bool valid() const { return resource != nullptr; }
};
struct SvgRef {
    const wchar_t* name = nullptr;  // 图标名（字符串 token 解析结果）
    IconStyle style = IconStyle::Outline;
    Color secondaryColor = Color(0u);  // Duotone 辅色；a()==0 时由主色按浅色背景 40% 叠加自动推导
    float animProgress = 0.f;          // Duotone 悬停动效进度 [0, 1]（0 为静态姿态）
    bool animReturning = false;        // true 表示从悬停态平滑退回静止态（单调缓出，无过冲）
    bool valid() const { return name != nullptr; }
};

class Canvas {
public:
    virtual ~Canvas() = default;

    // 状态栈：三个成对的栈，精确映射到 D2D 的 Clip / Layer / Transform
    virtual void pushClip(const Rect& r) = 0;
    virtual void pushRoundRectClip(const Rect& r, const Corners& radii) = 0;
    void pushRoundRectClip(const Rect& r, float radius) { pushRoundRectClip(r, Corners(radius)); }
    // 任意闭合矢量路径裁剪（椭圆、菱形、箭头与自定义形状图元及旋转表单元格裁剪；默认回退矩形裁剪）
    virtual void pushPathClip(const Path& path, const Rect& bounds) {
        (void)path;
        pushClip(bounds);
    }
    virtual void popClip() = 0;
    virtual void pushOpacity(float opacity) = 0;
    // 带内容边界的透明度分组：后端按紧致边界分配离屏层，避免小浮层申请整窗离屏表面
    virtual void pushOpacity(float opacity, const Rect& bounds) {
        (void)bounds;
        pushOpacity(opacity);
    }
    virtual void popOpacity() = 0;
    virtual void pushTransform(const Mat3x2& m) = 0;
    virtual void popTransform() = 0;

    // 几何
    virtual void fillRect(const Rect& r, Color color) = 0;
    virtual void fillRoundRect(const Rect& r, float radius, Color color) = 0;
    virtual void strokeRoundRect(const Rect& r, float radius, Color color, float width) = 0;
    virtual void fillPath(const Path& path, Color color) = 0;
    virtual void strokePath(const Path& path, Color color, float width) = 0;
    // 路径渐变填充与虚线路径描边（折线面积渐变、虚线折线与参考线使用；基类提供回退以兼容自定义后端）
    virtual void fillPathGradient(const Path& path, const LinearGradient& grad) {
        if (grad.count > 0) fillPath(path, grad.stops[0].color);
    }
    virtual void strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) {
        (void)dashLen;
        (void)gapLen;
        strokePath(path, color, width);
    }
    virtual void fillEllipse(const Rect& r, Color color) = 0;

    // 渐变与虚线、真实柔化阴影（为高级按钮受光、高光描边、真圆角阴影、进度条/骨架屏提供原生支撑）
    virtual void fillRectGradient(const Rect& r, const LinearGradient& grad) = 0;
    virtual void fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) = 0;
    void fillRoundRectGradient(const Rect& r, float radius, const LinearGradient& grad) {
        fillRoundRectGradient(r, Corners(radius), grad);
    }
    virtual void strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad,
                                         float width) = 0;
    void strokeRoundRectGradient(const Rect& r, float radius, const LinearGradient& grad, float width) {
        strokeRoundRectGradient(r, Corners(radius), grad, width);
    }
    virtual void strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                                       float dashLen, float gapLen) = 0;
    virtual void drawLineDashed(const Point& a, const Point& b, Color color, float width,
                                float dashLen, float gapLen) = 0;
    // 9-slice 高斯模糊投影：blur 为模糊半径（DIP），spread 为外扩量（DIP）；
    // opaqueCaster=true 表示调用方紧接着会用不透明实底覆盖 r 内部，后端可跳过外圈挖空与离屏层切换
    virtual void drawShadow(const Rect& r, float radius, float blur, float spread, float offsetY, Color color,
                            bool opaqueCaster = false) = 0;
    // 浮层背景毛玻璃（采样背后已绘内容做高斯模糊 + 饱和度增强 + 半透色调叠加；不支持模糊的后端自动回退至半透纯色填充）
    virtual void fillBackdropBlur(const Rect& r, float radius, float blurSigma, float saturate, Color tint) {
        (void)blurSigma;
        (void)saturate;
        fillRoundRect(r, radius, tint);
    }
    // 在压入透明度离屏层或绘制投影前预捕获主背板区域快照，使透明动画层内的 fillBackdropBlur 也能渲染连续真毛玻璃
    virtual bool beginBackdropScope(const Rect& worldDipBounds, float blurMarginDip = 56.f) {
        (void)worldDipBounds;
        (void)blurMarginDip;
        return false;
    }
    // 结束背板快照作用域，返回作用域内是否实际调用过 fillBackdropBlur
    virtual bool endBackdropScope() { return false; }
    // 查询并重置最近一次绘制中是否调用过 fillBackdropBlur
    virtual bool takeBackdropBlurUsed() { return false; }
    // 透明挖洞：在预乘合成 UI 层清零圆角矩形区域 Alpha，使底层 DComp 原生宿主（如 WebView2）透出；
    // 非合成后端安全为空操作。
    virtual void punchHole(const Rect& r, const Corners& radii, float opacity = 1.f) {
        (void)r;
        (void)radii;
        (void)opacity;
    }

    // 图像与文本
    virtual void drawImage(const ImageRef& img, const Rect& dst, const Rect& src, float opacity) = 0;
    virtual void drawText(const TextLayout& layout, const Point& pos, Color color) = 0;

    // 线（分割线、表格边框高频使用）
    virtual void drawLine(const Point& a, const Point& b, Color color, float width) = 0;

    // 矢量图标
    virtual void drawSvg(const SvgRef& svg, const Rect& dst, Color color) = 0;

    // 四角独立圆角
    virtual void fillRoundRect(const Rect& r, const Corners& radii, Color color) = 0;
    virtual void strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) = 0;

    // 一屏内的文本对齐偏移（组件用它把文本放进行中线），后端不做额外处理
    virtual float dpiScale() const = 0;
};

}  // namespace el
