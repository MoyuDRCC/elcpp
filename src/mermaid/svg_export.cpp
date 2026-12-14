// Mermaid 无损矢量 SVG 导出器：实现纯 C++20 SvgCanvas + RecordingTextShaper，
// 直接重放 paintDiagram 输出标准 UTF-8 SVG（覆盖 6 类原生图表与内嵌 el_math 公式，零平台头）。
#include "el/mermaid/diagram.h"
#include "utf.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::mermaid {
namespace {

std::string fmtNum(float v) {
    if (std::fabs(v) < 1e-4f) v = 0.f;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(v));
    std::string s(buf);
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string fmtColor(Color c) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r(), c.g(), c.b());
    return buf;
}

std::string fmtOpacityAttr(const char* name, Color c, float extraAlpha = 1.f) {
    const float a = (static_cast<float>(c.a()) / 255.f) * extraAlpha;
    if (a >= 0.995f) return {};
    return std::string(" ") + name + "=\"" + fmtNum(a) + "\"";
}

std::string escapeXml(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char ch : s) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string pathToSvgD(const Path& path) {
    std::string d;
    d.reserve(path.cmds().size() * 20);
    for (const auto& cmd : path.cmds()) {
        switch (cmd.kind) {
            case Path::Kind::MoveTo:
                d += "M" + fmtNum(cmd.pts[0].x) + " " + fmtNum(cmd.pts[0].y) + " ";
                break;
            case Path::Kind::LineTo:
                d += "L" + fmtNum(cmd.pts[0].x) + " " + fmtNum(cmd.pts[0].y) + " ";
                break;
            case Path::Kind::CubicTo:
                d += "C" + fmtNum(cmd.pts[0].x) + " " + fmtNum(cmd.pts[0].y) + "," +
                     fmtNum(cmd.pts[1].x) + " " + fmtNum(cmd.pts[1].y) + "," +
                     fmtNum(cmd.pts[2].x) + " " + fmtNum(cmd.pts[2].y) + " ";
                break;
            case Path::Kind::Close:
                d += "Z ";
                break;
        }
    }
    return d;
}

struct RecordedText {
    std::wstring text;
    FontSpec font;
    float baseline = 0.f;
};

// 薄代理 TextShaper：保持 100% 真实排版度量，同时记录每次 layout 的原始串与字体供 SvgCanvas 输出 <text>
class RecordingTextShaper final : public TextShaper {
public:
    explicit RecordingTextShaper(TextShaper& inner) : inner_(inner) {}

    const TextLayout* layout(const std::wstring& text, const FontSpec& font, float maxWidth,
                             bool wrap, bool ellipsis) override {
        const TextLayout* tl = inner_.layout(text, font, maxWidth, wrap, ellipsis);
        if (tl) {
            records_[tl] = RecordedText{ text, font, tl->baseline() };
        }
        return tl;
    }

    TextMetrics measure(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap) override {
        return inner_.measure(text, font, maxWidth, wrap);
    }
    int hitTest(const TextLayout& layout, Point p) override { return inner_.hitTest(layout, p); }
    Rect caretRect(const TextLayout& layout, int index) override { return inner_.caretRect(layout, index); }
    std::vector<Rect> selectionRects(const TextLayout& layout, int from, int to) override {
        return inner_.selectionRects(layout, from, to);
    }
    void clearCache() override {
        records_.clear();
        inner_.clearCache();
    }

    const RecordedText* find(const TextLayout* tl) const {
        auto it = records_.find(tl);
        return it == records_.end() ? nullptr : &it->second;
    }

private:
    TextShaper& inner_;
    std::unordered_map<const TextLayout*, RecordedText> records_;
};

class SvgCanvas final : public Canvas {
public:
    explicit SvgCanvas(const RecordingTextShaper& rec) : rec_(rec) {}

    std::string body;

    void pushClip(const Rect& r) override {
        const int id = ++clipId_;
        defs_ += "<clipPath id=\"c" + std::to_string(id) + "\"><rect x=\"" + fmtNum(r.x) + "\" y=\"" +
                 fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) + "\" height=\"" + fmtNum(r.h) + "\"/></clipPath>\n";
        body += "<g clip-path=\"url(#c" + std::to_string(id) + ")\">\n";
    }
    void pushRoundRectClip(const Rect& r, const Corners& radii) override {
        const int id = ++clipId_;
        defs_ += "<clipPath id=\"c" + std::to_string(id) + "\"><rect x=\"" + fmtNum(r.x) + "\" y=\"" +
                 fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) + "\" height=\"" + fmtNum(r.h) + "\" rx=\"" +
                 fmtNum(radii.tl) + "\"/></clipPath>\n";
        body += "<g clip-path=\"url(#c" + std::to_string(id) + ")\">\n";
    }
    void popClip() override { body += "</g>\n"; }
    void pushOpacity(float opacity) override {
        body += "<g opacity=\"" + fmtNum(opacity) + "\">\n";
    }
    void popOpacity() override { body += "</g>\n"; }
    void pushTransform(const Mat3x2& m) override {
        body += "<g transform=\"matrix(" + fmtNum(m.m11) + " " + fmtNum(m.m12) + " " + fmtNum(m.m21) + " " +
                fmtNum(m.m22) + " " + fmtNum(m.dx) + " " + fmtNum(m.dy) + ")\">\n";
    }
    void popTransform() override { body += "</g>\n"; }

    void fillRect(const Rect& r, Color color) override {
        if (color.a() == 0 || r.empty()) return;
        body += "<rect x=\"" + fmtNum(r.x) + "\" y=\"" + fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) +
                "\" height=\"" + fmtNum(r.h) + "\" fill=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("fill-opacity", color) + "/>\n";
    }
    void fillRoundRect(const Rect& r, float radius, Color color) override {
        fillRoundRect(r, Corners(radius), color);
    }
    void fillRoundRect(const Rect& r, const Corners& radii, Color color) override {
        if (color.a() == 0 || r.empty()) return;
        body += "<rect x=\"" + fmtNum(r.x) + "\" y=\"" + fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) +
                "\" height=\"" + fmtNum(r.h) + "\" rx=\"" + fmtNum(radii.tl) + "\" fill=\"" + fmtColor(color) +
                "\"" + fmtOpacityAttr("fill-opacity", color) + "/>\n";
    }
    void strokeRoundRect(const Rect& r, float radius, Color color, float width) override {
        strokeRoundRect(r, Corners(radius), color, width);
    }
    void strokeRoundRect(const Rect& r, const Corners& radii, Color color, float width) override {
        if (color.a() == 0 || r.empty() || width <= 0.f) return;
        body += "<rect x=\"" + fmtNum(r.x) + "\" y=\"" + fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) +
                "\" height=\"" + fmtNum(r.h) + "\" rx=\"" + fmtNum(radii.tl) + "\" fill=\"none\" stroke=\"" +
                fmtColor(color) + "\"" + fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" +
                fmtNum(width) + "\"/>\n";
    }
    void strokeRoundRectDashed(const Rect& r, const Corners& radii, Color color, float width,
                               float dashLen, float gapLen) override {
        if (color.a() == 0 || r.empty() || width <= 0.f) return;
        body += "<rect x=\"" + fmtNum(r.x) + "\" y=\"" + fmtNum(r.y) + "\" width=\"" + fmtNum(r.w) +
                "\" height=\"" + fmtNum(r.h) + "\" rx=\"" + fmtNum(radii.tl) + "\" fill=\"none\" stroke=\"" +
                fmtColor(color) + "\"" + fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" +
                fmtNum(width) + "\" stroke-dasharray=\"" + fmtNum(dashLen) + " " + fmtNum(gapLen) + "\"/>\n";
    }
    void fillPath(const Path& path, Color color) override {
        if (color.a() == 0 || path.empty()) return;
        body += "<path d=\"" + pathToSvgD(path) + "\" fill=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("fill-opacity", color) + "/>\n";
    }
    void strokePath(const Path& path, Color color, float width) override {
        if (color.a() == 0 || path.empty() || width <= 0.f) return;
        body += "<path d=\"" + pathToSvgD(path) + "\" fill=\"none\" stroke=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" + fmtNum(width) +
                "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
    }
    void strokePathDashed(const Path& path, Color color, float width, float dashLen, float gapLen) override {
        if (color.a() == 0 || path.empty() || width <= 0.f) return;
        body += "<path d=\"" + pathToSvgD(path) + "\" fill=\"none\" stroke=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" + fmtNum(width) +
                "\" stroke-dasharray=\"" + fmtNum(dashLen) + " " + fmtNum(gapLen) +
                "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
    }
    void fillEllipse(const Rect& r, Color color) override {
        if (color.a() == 0 || r.empty()) return;
        body += "<ellipse cx=\"" + fmtNum(r.x + r.w * 0.5f) + "\" cy=\"" + fmtNum(r.y + r.h * 0.5f) +
                "\" rx=\"" + fmtNum(r.w * 0.5f) + "\" ry=\"" + fmtNum(r.h * 0.5f) + "\" fill=\"" +
                fmtColor(color) + "\"" + fmtOpacityAttr("fill-opacity", color) + "/>\n";
    }
    void fillRectGradient(const Rect& r, const LinearGradient& grad) override {
        if (grad.count > 0) fillRect(r, grad.stops[0].color);
    }
    void fillRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad) override {
        if (grad.count > 0) fillRoundRect(r, radii, grad.stops[0].color);
    }
    void strokeRoundRectGradient(const Rect& r, const Corners& radii, const LinearGradient& grad,
                                 float width) override {
        if (grad.count > 0) strokeRoundRect(r, radii, grad.stops[0].color, width);
    }
    void drawLine(const Point& a, const Point& b, Color color, float width) override {
        if (color.a() == 0 || width <= 0.f) return;
        body += "<line x1=\"" + fmtNum(a.x) + "\" y1=\"" + fmtNum(a.y) + "\" x2=\"" + fmtNum(b.x) +
                "\" y2=\"" + fmtNum(b.y) + "\" stroke=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" + fmtNum(width) +
                "\" stroke-linecap=\"round\"/>\n";
    }
    void drawLineDashed(const Point& a, const Point& b, Color color, float width, float dashLen, float gapLen) override {
        if (color.a() == 0 || width <= 0.f) return;
        body += "<line x1=\"" + fmtNum(a.x) + "\" y1=\"" + fmtNum(a.y) + "\" x2=\"" + fmtNum(b.x) +
                "\" y2=\"" + fmtNum(b.y) + "\" stroke=\"" + fmtColor(color) + "\"" +
                fmtOpacityAttr("stroke-opacity", color) + " stroke-width=\"" + fmtNum(width) +
                "\" stroke-dasharray=\"" + fmtNum(dashLen) + " " + fmtNum(gapLen) + "\"/>\n";
    }
    void drawShadow(const Rect&, float, float, float, float, Color, bool) override {}
    void drawImage(const ImageRef&, const Rect&, const Rect&, float) override {}
    void drawSvg(const SvgRef&, const Rect&, Color) override {}

    void drawText(const TextLayout& layout, const Point& pos, Color color) override {
        if (color.a() == 0) return;
        const RecordedText* rec = rec_.find(&layout);
        if (!rec || rec->text.empty()) return;
        const std::string utf8 = el::detail::wideToUtf8(rec->text);
        const std::string fam = (rec->font.family && *rec->font.family)
                                    ? escapeXml(el::detail::wideToUtf8(rec->font.family))
                                    : std::string("sans-serif");
        const float baselineY = pos.y + (rec->baseline > 0.f ? rec->baseline : rec->font.size * 0.85f);
        body += "<text x=\"" + fmtNum(pos.x) + "\" y=\"" + fmtNum(baselineY) + "\" font-family=\"" + fam +
                ", sans-serif\" font-size=\"" + fmtNum(rec->font.size) + "\"";
        if (rec->font.weight != 400) body += " font-weight=\"" + std::to_string(rec->font.weight) + "\"";
        if (rec->font.italic) body += " font-style=\"italic\"";
        body += " fill=\"" + fmtColor(color) + "\"" + fmtOpacityAttr("fill-opacity", color) + ">" +
                escapeXml(utf8) + "</text>\n";
    }

    float dpiScale() const override { return 1.f; }
    const std::string& defs() const { return defs_; }

private:
    const RecordingTextShaper& rec_;
    std::string defs_;
    int clipId_ = 0;
};

}  // namespace

std::string exportDiagramSvg(const CompiledDiagram& diagram, TextShaper& shaper,
                             const MermaidPalette& palette, float padding) {
    if (!diagram.ok || !diagram.impl || diagram.width <= 0.f || diagram.height <= 0.f) {
        return {};
    }
    const float pad = std::max(0.f, padding);
    const float totalW = diagram.width + pad * 2.f;
    const float totalH = diagram.height + pad * 2.f;

    RecordingTextShaper recorder(shaper);
    SvgCanvas svg(recorder);

    svg.fillRect(Rect{ 0.f, 0.f, totalW, totalH }, palette.canvasBg);
    svg.pushTransform(Mat3x2::translate(pad, pad));
    paintDiagram(svg, recorder, diagram, palette, PaintState{});
    svg.popTransform();

    std::string out;
    out.reserve(svg.body.size() + svg.defs().size() + 256);
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + fmtNum(totalW) + "\" height=\"" + fmtNum(totalH) +
           "\" viewBox=\"0 0 " + fmtNum(totalW) + " " + fmtNum(totalH) + "\">\n";
    if (!svg.defs().empty()) {
        out += "<defs>\n" + svg.defs() + "</defs>\n";
    }
    out += svg.body;
    out += "</svg>\n";
    return out;
}

}  // namespace el::mermaid
