// PowerPoint (.pptx) 纯 C++20 只读演示文稿模型与加载接口（零 UI 与平台头依赖，与 el_docx 零耦合）。
#pragma once

#include "el/base.h"
#include "el/ooxml/media_store.h"
#include "el/ooxml/rich_doc.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace el::pptx {

struct Transform2D {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
    float rotationDeg = 0.f;
    bool flipH = false;  // ECMA-376: 仅翻转几何路径与图片，不翻转文本
    bool flipV = false;
};

struct FillStyle {
    enum class Kind : uint8_t { None = 0, Solid, LinearGradient, Picture };
    Kind kind = Kind::None;
    uint32_t colorArgb = 0;
    float gradAngleDeg = 0.f;
    std::vector<std::pair<float, uint32_t>> gradStops;  // pos ∈ [0, 1], ARGB
    uint32_t mediaId = 0;
};

enum class StrokeDash : uint8_t {
    Solid = 0,
    Dash = 1,
    Dot = 2,
    DashDot = 3,
};

enum class ArrowKind : uint8_t {
    None = 0,
    Triangle = 1,
    Stealth = 2,
    Open = 3,
    Oval = 4,
};

struct StrokeStyle {
    uint32_t colorArgb = 0;
    float widthDip = 0.f;
    StrokeDash dash = StrokeDash::Solid;
    ArrowKind headArrow = ArrowKind::None;
    ArrowKind tailArrow = ArrowKind::None;

    bool visible() const noexcept { return widthDip > 0.f && (colorArgb & 0xFF000000u) != 0u; }
};

struct SlideTextBody {
    ooxml::DocVAlign vAlign = ooxml::DocVAlign::Top;
    float padLeft = 9.6f;
    float padRight = 9.6f;
    float padTop = 4.8f;
    float padBottom = 4.8f;
    bool wrap = true;
    bool normAutofit = false;      // 启用后若文本超出框高，UI 层按需二分缩字并缓存
    float fontScale = 1.f;         // 来自 a:normAutofit fontScale（默认 1.0）
    float lineReduction = 0.f;     // 来自 a:normAutofit lnSpcReduction（默认 0.0）
    std::vector<ooxml::ParagraphBlock> paragraphs;
};

struct CustomPathCmd {
    enum class Op : uint8_t { MoveTo = 0, LineTo, CubicTo, QuadTo, Close };
    Op op = Op::MoveTo;
    float pts[6] = {};
};

struct ShapeElement {
    Transform2D xfrm;
    std::string prstGeom;            // 如 "rect", "roundRect", "ellipse", "rightArrow"
    std::vector<float> adjustValues; // a:avLst 归一化调节参数（如圆角比例）
    std::vector<CustomPathCmd> customPath;
    float customCoordW = 0.f;
    float customCoordH = 0.f;
    FillStyle fill;
    StrokeStyle stroke;
    bool hasShadow = false;
    std::optional<SlideTextBody> textBody;
};

struct PictureElement {
    Transform2D xfrm;
    uint32_t mediaId = 0;
    float cropL = 0.f;               // a:srcRect 比例（允许负值表示留白外扩）
    float cropT = 0.f;
    float cropR = 0.f;
    float cropB = 0.f;
    float opacity = 1.f;
    std::string clipGeom;            // 继承或直接指定的裁剪几何（rect / roundRect / ellipse / 其他预设几何）
    std::vector<float> clipAdjustValues;
    StrokeStyle stroke;
};

struct TableElement {
    Transform2D xfrm;
    ooxml::TableBlock table;
};

struct PlaceholderElement {
    Transform2D xfrm;
    std::wstring label;              // 未支持对象占位提示（如 "嵌入式图表" / "SmartArt"）
};

struct SlideElement;

struct GroupElement {
    Transform2D xfrm;                // 群组外框
    Rect childCoord{};               // chOff / chExt 子坐标系
    std::vector<SlideElement> children;
};

enum class ElementKind : uint8_t {
    Shape = 0,
    Picture = 1,
    Table = 2,
    Group = 3,
    Placeholder = 4,
};

// 按 variant 承载五类幻灯片图元（兼容 /GR- 零 RTTI），避免每节点携带全部五类成员导致内存膨胀
struct SlideElement {
    std::variant<ShapeElement, PictureElement, TableElement, GroupElement, PlaceholderElement> data;

    ElementKind kind() const noexcept { return static_cast<ElementKind>(data.index()); }

    static SlideElement makeShape(ShapeElement s) { return SlideElement{ std::move(s) }; }
    static SlideElement makePicture(PictureElement p) { return SlideElement{ std::move(p) }; }
    static SlideElement makeTable(TableElement t) { return SlideElement{ std::move(t) }; }
    static SlideElement makeGroup(GroupElement g) { return SlideElement{ std::move(g) }; }
    static SlideElement makePlaceholder(PlaceholderElement ph) { return SlideElement{ std::move(ph) }; }

    const ShapeElement* asShape() const noexcept { return std::get_if<ShapeElement>(&data); }
    ShapeElement* asShape() noexcept { return std::get_if<ShapeElement>(&data); }
    const PictureElement* asPicture() const noexcept { return std::get_if<PictureElement>(&data); }
    PictureElement* asPicture() noexcept { return std::get_if<PictureElement>(&data); }
    const TableElement* asTable() const noexcept { return std::get_if<TableElement>(&data); }
    TableElement* asTable() noexcept { return std::get_if<TableElement>(&data); }
    const GroupElement* asGroup() const noexcept { return std::get_if<GroupElement>(&data); }
    GroupElement* asGroup() noexcept { return std::get_if<GroupElement>(&data); }
    const PlaceholderElement* asPlaceholder() const noexcept { return std::get_if<PlaceholderElement>(&data); }
    PlaceholderElement* asPlaceholder() noexcept { return std::get_if<PlaceholderElement>(&data); }
};

struct Slide {
    uint32_t index = 0;              // 0-based
    bool hidden = false;
    FillStyle background;
    // 母版与版式共享只读装饰图元（百页文稿零拷贝），渲染序：masterDecor -> layoutDecor -> elements
    std::shared_ptr<const std::vector<SlideElement>> masterDecor;
    std::shared_ptr<const std::vector<SlideElement>> layoutDecor;
    std::vector<SlideElement> elements;
    std::wstring notesText;
};

struct Presentation {
    std::wstring title;
    float slideWidthDip = 960.f;     // 默认 16:9 逻辑宽
    float slideHeightDip = 540.f;    // 默认 16:9 逻辑高
    std::vector<Slide> slides;
    std::shared_ptr<ooxml::MediaStore> media;

    static bool parsePptx(std::span<const uint8_t> bytes,
                          Presentation* out,
                          const ooxml::LoadOptions& opt = {},
                          std::string* outError = nullptr);

    static bool loadPptxFile(const std::wstring& path,
                             Presentation* out,
                             const ooxml::LoadOptions& opt = {},
                             std::string* outError = nullptr);

    bool empty() const noexcept { return slides.empty(); }
};

}  // namespace el::pptx
