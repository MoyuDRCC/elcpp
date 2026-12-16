// PowerPoint 表格样式表 (ppt/tableStyles.xml) 与 <a:tbl> 解析器（含表头防白底白字兜底与配额校验）。
#pragma once

#include "el/ooxml/rich_doc.h"
#include "pptx_master.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace el::pptx {

struct PptxTablePartStyle {
    std::optional<uint32_t> fillArgb;
    std::optional<uint32_t> fontColorArgb;
    std::optional<bool> bold;
    ooxml::DocBorder border;
    ooxml::DocBorderEdge insideH;
    ooxml::DocBorderEdge insideV;
};

struct PptxTableStyleDef {
    PptxTablePartStyle wholeTbl;
    PptxTablePartStyle firstRow;
    PptxTablePartStyle lastRow;
    PptxTablePartStyle band1H;
    PptxTablePartStyle band2H;
    PptxTablePartStyle band1V;
    PptxTablePartStyle band2V;
    PptxTablePartStyle firstCol;
    PptxTablePartStyle lastCol;
};

// 解析 ppt/tableStyles.xml 到 styleId (小写 GUID) -> 样式定义映射表
void parseTableStylesXml(std::string_view xml,
                         const ooxml::ThemePalette& theme,
                         const ooxml::ColorAliasMap* clrMap,
                         PptxTableStyleMap* out);

// 解析 <a:tbl> 为 TableBlock（含按需 tableStyles 级联、网格列宽补齐、合并跨度与显式无填充/无边框语义）
void parseTableNode(ooxml::XmlCursor& cur, const PptxParseContext& ctx, ooxml::TableBlock* out);

}  // namespace el::pptx
