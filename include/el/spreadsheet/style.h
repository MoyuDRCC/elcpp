// 电子表格享元样式模型：字体、填充、四边边框、对齐、三态富文本片段与样式池。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::spreadsheet {

enum class HAlign : uint8_t { Auto = 0, Left, Center, Right, Fill, Justify };
enum class VAlign : uint8_t { Bottom = 0, Middle, Top };

enum class BorderStyle : uint8_t {
    None = 0,
    Hair,
    Thin,
    Medium,
    Thick,
    Dashed,
    Dotted,
    Double,
};

enum class UnderlineStyle : uint8_t { None = 0, Single, Double };

// 返回边框线型视觉优先级（相邻单元格共享边取更强线型）
inline constexpr uint8_t borderPriority(BorderStyle s) noexcept {
    switch (s) {
        case BorderStyle::None: return 0;
        case BorderStyle::Hair: return 1;
        case BorderStyle::Dotted: return 2;
        case BorderStyle::Dashed: return 3;
        case BorderStyle::Thin: return 4;
        case BorderStyle::Medium: return 5;
        case BorderStyle::Thick: return 6;
        case BorderStyle::Double: return 7;
    }
    return 0;
}

struct BorderEdge {
    BorderStyle style = BorderStyle::None;
    uint32_t argb = 0;  // 0 表示默认边框色

    bool empty() const noexcept { return style == BorderStyle::None; }
    bool operator==(const BorderEdge&) const = default;
};

struct CellBorder {
    BorderEdge top;
    BorderEdge bottom;
    BorderEdge left;
    BorderEdge right;

    bool empty() const noexcept {
        return top.empty() && bottom.empty() && left.empty() && right.empty();
    }
    bool operator==(const CellBorder&) const = default;
};

struct CellFont {
    std::wstring family;     // 空表示默认字体；由 StyleTable 持久拥有，指针稳定
    float sizePt = 0.f;      // 0 表示默认字号（11pt）
    uint32_t colorArgb = 0;  // 0 表示自动前景色
    bool bold = false;
    bool italic = false;
    bool strike = false;
    UnderlineStyle underline = UnderlineStyle::None;

    bool operator==(const CellFont&) const = default;
};

// 富文本片段增量样式（支持三态覆写，例如在粗体单元格中对局部取消加粗）
struct RichFontOverride {
    std::wstring family;
    float sizePt = 0.f;
    uint32_t colorArgb = 0;
    std::optional<bool> bold;
    std::optional<bool> italic;
    std::optional<bool> strike;
    std::optional<UnderlineStyle> underline;

    CellFont applyTo(const CellFont& base) const {
        CellFont out = base;
        if (!family.empty()) out.family = family;
        if (sizePt > 0.f) out.sizePt = sizePt;
        if (colorArgb != 0) out.colorArgb = colorArgb;
        if (bold.has_value()) out.bold = *bold;
        if (italic.has_value()) out.italic = *italic;
        if (strike.has_value()) out.strike = *strike;
        if (underline.has_value()) out.underline = *underline;
        return out;
    }
};

struct CellStyle {
    CellFont font;
    uint32_t bgArgb = 0;       // 实心或近似背景色；0 表示无填充
    CellBorder border;
    HAlign hAlign = HAlign::Auto;
    VAlign vAlign = VAlign::Bottom;
    bool wrapText = false;
    uint8_t indent = 0;        // 缩进级数（每级约 8 DIP）
    int16_t textRotation = 0;  // -90..90 度；255 表示竖排文字
    std::wstring numFmtCode;   // 原始或内置数字格式串

    bool hasVisualBox() const noexcept { return bgArgb != 0 || !border.empty(); }
    bool operator==(const CellStyle&) const = default;
};

// 富文本片段（挂载于 Sheet::richTexts 稀疏表，普通单元格零额外开销）
struct RichTextRun {
    std::wstring text;
    RichFontOverride font;
};

// 享元样式表：索引 0 恒为默认 CellStyle，按结构哈希自动去重
class StyleTable {
public:
    StyleTable();

    uint32_t intern(CellStyle style);
    const CellStyle& get(uint32_t id) const noexcept;
    size_t size() const noexcept { return styles_.size(); }
    void clear();

private:
    std::vector<CellStyle> styles_;
    std::unordered_map<size_t, std::vector<uint32_t>> buckets_;
};

}  // namespace el::spreadsheet
