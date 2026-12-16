// OOXML 主题色板 (theme1.xml) 与样式表 (styles.xml) 解析器。
#pragma once

#include "el/spreadsheet/style.h"
#include "xml_cursor.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::spreadsheet::detail {

struct XfEntry {
    uint32_t styleId = 0;
    int numFmtId = 0;
};

struct XlsxStyleContext {
    // 12 槽位主题色（0:lt1, 1:dk1, 2:lt2, 3:dk2, 4..9:accent1..6, 10:hlink, 11:folHlink）
    std::array<uint32_t, 12> themeColors{};
    std::unordered_map<int, std::string> customNumFmts;
    std::vector<XfEntry> cellXfs;

    XlsxStyleContext();

    // 根据 XML 属性原文解析颜色（rgb > theme+tint > indexed > auto）
    uint32_t resolveColorAttrs(std::string_view rawAttrs) const noexcept;
    // 查询 numFmtId 对应的自定义格式串（内置格式返回空串）
    std::string_view findCustomNumFmt(int numFmtId) const noexcept;
};

// 解析 xl/theme/theme1.xml 覆盖默认主题色板
void parseThemeXml(std::string_view xml, XlsxStyleContext* ctx);

// 解析 xl/styles.xml（支持 cellStyleXfs 继承、apply* 标志与 gradientFill），写入 StyleTable
void parseStylesXml(std::string_view xml, XlsxStyleContext* ctx, StyleTable* styles);

// 对 0xAARRGGBB 应用 OOXML 标准 HSL tint 亮度偏移（tint ∈ [-1.0, 1.0]）
uint32_t applyColorTint(uint32_t argb, double tint) noexcept;

// 解析 <rPr> 或 <font> 内部字体子节点（styles.xml 与 sharedStrings 富文本共用）
RichFontOverride parseFontSubtree(el::ooxml::XmlCursor& cur, std::string_view endTag, const XlsxStyleContext& ctx);

}  // namespace el::spreadsheet::detail
