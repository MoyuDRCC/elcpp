// OOXML 共享只读文档排版数据模型（Word / PowerPoint 通用值语义结构，零 UI 与平台依赖）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace el::ooxml {

// 通用加载安全配额（防止 ZIP 炸弹与超大规模恶意文档）
struct LoadOptions {
    size_t maxArchiveBytes = 128u * 1024u * 1024u;
    size_t maxUncompressedTotal = 256u * 1024u * 1024u;
    size_t maxSingleEntryBytes = 64u * 1024u * 1024u;
    size_t maxEntries = 8192u;
    size_t maxParagraphs = 100'000u;
    size_t maxTableCells = 200'000u;
    size_t maxSlides = 500u;
};

// 文档边框线型（优先级递增，便于共享边归并）
enum class DocBorderStyle : uint8_t {
    None = 0,
    Dotted = 1,
    Dashed = 2,
    Thin = 3,
    Medium = 4,
    Thick = 5,
    Double = 6,
};

struct DocBorderEdge {
    DocBorderStyle style = DocBorderStyle::None;
    float widthDip = 0.f;      // <= 0 时按 style 推算默认线宽
    uint32_t colorArgb = 0;    // 0 表示默认边框色
    float spaceDip = 0.f;      // 段落边框内边距（来自 w:pBdr 的 w:space）
    bool explicitNone = false; // true 表示显式隐藏边框（w:val="none"/"nil"），禁止回落到表级默认边
    bool isExplicit = false;   // true 表示单元格直接声明的边框（优先于表级 insideH/insideV 默认灰线）

    bool empty() const noexcept { return style == DocBorderStyle::None; }
    bool operator==(const DocBorderEdge&) const = default;
};

inline uint8_t docBorderPriority(DocBorderStyle s) noexcept {
    return static_cast<uint8_t>(s);
}

struct DocBorder {
    DocBorderEdge top;
    DocBorderEdge bottom;
    DocBorderEdge left;
    DocBorderEdge right;

    bool empty() const noexcept {
        return top.empty() && bottom.empty() && left.empty() && right.empty();
    }
    bool operator==(const DocBorder&) const = default;
};

enum class DocHAlign : uint8_t {
    Left = 0,
    Center = 1,
    Right = 2,
    Justify = 3,
};

enum class DocVAlign : uint8_t {
    Top = 0,
    Middle = 1,
    Bottom = 2,
};

enum class DocUnderline : uint8_t {
    None = 0,
    Single = 1,
    Double = 2,
    Dashed = 3,
};

// 内联字符样式（支持拉丁/东亚双字体分离与上下标、荧光底纹）
struct RunStyle {
    std::wstring family;           // 拉丁字体名（空表示回退默认字体）
    std::wstring eastAsiaFamily;   // 东亚字体名（中文等 CJK 优先使用）
    float sizePt = 10.5f;          // 字号（pt）
    uint32_t colorArgb = 0;        // 0 表示使用表面默认正文色
    uint32_t highlightArgb = 0;    // 字符荧光高亮/底纹色，0 表示无
    bool bold = false;
    bool italic = false;
    bool strike = false;
    DocUnderline underline = DocUnderline::None;
    int8_t vertAlign = 0;          // -1=下标, 0=常规, +1=上标

    bool operator==(const RunStyle&) const = default;
};

// 段落版式属性
struct ParagraphStyle {
    DocHAlign align = DocHAlign::Left;
    float spaceBeforeDip = 0.f;
    float spaceAfterDip = 6.f;
    float lineHeightFactor = 1.18f;  // 多倍行距倍率
    float exactLineDip = 0.f;        // > 0 时启用固定或最小行高
    bool lineRuleExact = false;      // true=固定行高，false=最小行高
    float indentLeftDip = 0.f;
    float indentRightDip = 0.f;
    float firstLineIndentDip = 0.f;  // 正值=首行缩进，负值=悬挂缩进
    uint32_t shadingArgb = 0;        // 段落底纹，0 表示透明
    DocBorder border;                // 段落边框（引用块、标题下划线等）
    uint8_t outlineLevel = 0;        // 1..6 对应 Heading 1..6，0 表示正文
};

enum class InlineKind : uint8_t {
    Text = 0,
    Tab = 1,
    LineBreak = 2,
    Image = 3,
    Math = 4,
    Placeholder = 5,
};

// 段落内联元素（纯文本、制表符、软换行、内嵌图、LaTeX 公式或降级占位）
struct InlineItem {
    InlineKind kind = InlineKind::Text;
    std::wstring text;             // Text / Placeholder 文案 / Math 的 LaTeX 源码
    std::wstring hyperlinkUrl;     // 非空表示可点击外链
    RunStyle style;
    uint32_t mediaId = 0;          // kind == Image 时的惰性媒体 ID（0 无效）
    float widthDip = 0.f;          // 图片或占位框目标宽（DIP）
    float heightDip = 0.f;         // 图片或占位框目标高（DIP）
};

struct ParagraphBlock {
    ParagraphStyle style;
    std::wstring listMarker;       // 预计算完成的列表序号或项目符号（如 "1.2."、"一、"、"•"）
    RunStyle markerStyle;
    std::vector<InlineItem> inlines;
    std::wstring bookmarkId;
    float emptyLineSizePt = 0.f;   // 空段落字号（如 PPT <a:endParaRPr>），> 0 时用于空行高度
    bool pageBreakBefore = false;
};

struct TableCell {
    uint16_t colSpan = 1;
    uint16_t rowSpan = 1;
    bool mergedContinuation = false;  // true 表示该位置被上方或左侧合并格覆盖
    bool explicitNoFill = false;      // true 表示单元格显式声明无底色（<a:noFill/>），禁止被表样式回填
    uint32_t bgArgb = 0;
    DocBorder border;
    DocVAlign vAlign = DocVAlign::Top;
    float padTop = 4.f;
    float padBottom = 4.f;
    float padLeft = 7.f;
    float padRight = 7.f;
    std::vector<ParagraphBlock> paragraphs;
};

struct TableRow {
    float minHeightDip = 0.f;
    bool isHeader = false;
    std::vector<TableCell> cells;
};

struct TableBlock {
    std::vector<float> colWidthsDip;  // tblGrid / a:gridCol 原始列宽（窄容器内等比缩放）
    DocHAlign align = DocHAlign::Left;
    DocBorder tableBorders;           // 表级默认外框
    DocBorderEdge insideH;            // 表级默认内部水平线
    DocBorderEdge insideV;            // 表级默认内部垂直线
    std::vector<TableRow> rows;
};

}  // namespace el::ooxml
