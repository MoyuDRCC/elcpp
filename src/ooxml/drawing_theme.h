// DrawingML 公共主题色板 (theme1.xml)、字体方案与完整颜色变换管线（Excel / Word / PPT 共用）。
#pragma once

#include "ooxml_text_util.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::ooxml {

class XmlCursor;

// theme1.xml a:fmtScheme 内预定义的填充样式槽位（支持纯色与线性渐变，含 phClr 占位替换）
struct ThemeFillStyleDef {
    enum class Kind : uint8_t { None = 0, Solid, LinearGradient };
    Kind kind = Kind::None;
    // phClr 占位槽：非空时在实例化时按调用方传入 phClr 再次套用修饰（此处存原始未替换/已解方案色）
    bool usesPhClr = false;
    uint32_t colorArgb = 0;
    float gradAngleDeg = 0.f;
    struct Stop {
        float pos = 0.f;
        bool usesPhClr = false;
        uint32_t colorArgb = 0;
        double tintRatio = -1.0;  // >= 0 表示针对 phClr 施加 DrawingML tint
        double shadeRatio = -1.0; // >= 0 表示针对 phClr 施加 DrawingML shade
        double lumMod = 1.0;
        double lumOff = 0.0;
        double satMod = 1.0;
        double alphaRatio = 1.0;
    };
    std::vector<Stop> stops;
};

struct ThemePalette {
    // 12 槽位主题色（0:lt1, 1:dk1, 2:lt2, 3:dk2, 4..9:accent1..6, 10:hlink, 11:folHlink）
    std::array<uint32_t, 12> colors{};
    std::wstring majorLatinFont = L"Calibri Light";
    std::wstring majorEastAsiaFont = L"Microsoft YaHei";
    std::wstring minorLatinFont = L"Calibri";
    std::wstring minorEastAsiaFont = L"Microsoft YaHei";
    // fmtScheme 的 fillStyleLst (1-based idx 1..N) 与 bgFillStyleLst (1-based idx 1001..1000+N)
    std::vector<ThemeFillStyleDef> fillStyles;
    std::vector<ThemeFillStyleDef> bgFillStyles;

    ThemePalette();
};

// slideMaster 的 <p:clrMap> 别名映射（透明哈希，find(string_view) 零分配真正 noexcept）
using ColorAliasMap = std::unordered_map<std::string, std::string, TransparentStringHash, TransparentStringEq>;

// 解析 theme1.xml 的 clrScheme 与 fontScheme
void parseThemeXml(std::string_view xml, ThemePalette* out);

// 解析 6/8 位十六进制 RGB/ARGB 颜色串（可选前导 '#'）
bool parseHexRgbColor(std::string_view hex, uint32_t* outArgb) noexcept;

// 解析 OOXML 预设命名色（如 "black", "white", "red", "cornflowerBlue" 等）
bool parsePresetColor(std::string_view name, uint32_t* outArgb) noexcept;

// 按主题槽位名解析基色（支持 clrMap 别名与 phClr 占位色）
uint32_t resolveSchemeColor(std::string_view schemeName,
                            const ThemePalette& theme,
                            const ColorAliasMap* clrMap = nullptr,
                            uint32_t phClr = 0) noexcept;

// OOXML 标准颜色变换算子
uint32_t applyColorTint(uint32_t argb, double tint) noexcept;          // SpreadsheetML HSL 亮度 tint
uint32_t applyDrawingTint(uint32_t argb, double tintRatio) noexcept;   // DrawingML RGB 通道向白混合 (val/100000)
uint32_t applyColorShade(uint32_t argb, double shade) noexcept;
uint32_t applyColorLumModOff(uint32_t argb, double lumMod, double lumOff) noexcept;
uint32_t applyColorSatModOff(uint32_t argb, double satMod, double satOff) noexcept;
uint32_t applyColorHueMod(uint32_t argb, double hueMod) noexcept;
uint32_t applyColorAlpha(uint32_t argb, double alphaRatio) noexcept;

// 解析 DrawingML 颜色子节点（srgbClr / schemeClr / prstClr / sysClr 及其 tint/shade/lumMod/lumOff/alpha 子修饰）
// 调用方处于 colorContainer（如 solidFill / gs / ln）内部，或直接传入颜色节点起始 token
uint32_t parseDrawingColorToken(XmlCursor& cur,
                                std::string_view tagName,
                                std::string_view rawAttrs,
                                bool isEmptyTag,
                                const ThemePalette& theme,
                                const ColorAliasMap* clrMap = nullptr,
                                uint32_t phClr = 0);

// 在父容器（如 <a:solidFill> 或 <a:gs>）内扫描并解析首个颜色节点直至匹配 endTag
uint32_t parseDrawingColorInContainer(XmlCursor& cur,
                                      std::string_view containerEndTag,
                                      const ThemePalette& theme,
                                      const ColorAliasMap* clrMap = nullptr,
                                      uint32_t phClr = 0);

}  // namespace el::ooxml
