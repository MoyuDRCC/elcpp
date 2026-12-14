// 零外部依赖静态 SVG 矢量文档解析与 Canvas 原生绘制引擎（不执行脚本、不加载外部资源）。
// 支持 <svg viewBox>、<g transform>、<path d>（含圆弧 A/a 转三次贝塞尔）、<rect>、<circle>、<ellipse>、<line>、<polyline>、<polygon>。
#pragma once

#include "el/base.h"
#include "el/gfx/canvas.h"
#include "el/gfx/path.h"

#include <string>
#include <string_view>
#include <vector>

namespace el {

struct SvgShape {
    Path path;
    Mat3x2 transform{};
    bool hasFill = true;
    bool fillCurrentColor = false;
    Color fillColor{ 0xFF000000u };
    float fillOpacity = 1.f;
    FillRule fillRule = FillRule::Winding;
    bool hasStroke = false;
    bool strokeCurrentColor = false;
    Color strokeColor{ 0u };
    float strokeWidth = 1.f;
    float strokeOpacity = 1.f;
    float opacity = 1.f;
};

struct SvgDocument {
    Rect viewBox{ 0.f, 0.f, 100.f, 100.f };
    float width = 100.f;
    float height = 100.f;
    std::vector<SvgShape> shapes;

    bool valid() const { return width > 0.f && height > 0.f && !shapes.empty(); }

    // 解析静态 SVG UTF-8 文本（带节点数 16384 / 嵌套深度 64 安全上限，自动忽略 <script>/<foreignObject>）
    static bool parse(std::string_view utf8Xml, SvgDocument* out);
    // 从本地路径加载静态 SVG 文件（最大 4MB）
    static bool loadFile(const std::wstring& path, SvgDocument* out);

    // 按 dst 矩形等比居中或直接铺满绘制到任意后端 Canvas（D2D / Cairo / Vulkan 一致）
    void paint(Canvas& canvas, const Rect& dst, Color currentColor = Color(0xFF000000u),
               bool preserveAspect = true) const;
};

}  // namespace el
