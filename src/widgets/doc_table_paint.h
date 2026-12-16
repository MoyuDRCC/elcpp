// Word / PPT 共享文档表格两遍排版与行级虚拟化渲染原语（零耦合 el_docx / el_pptx，仅依赖 el::ooxml）。
#pragma once

#include "doc_inline_layout.h"
#include "el/ooxml/rich_doc.h"

#include <string>
#include <vector>

namespace el::ui::doc_detail {

struct LaidOutCell {
    size_t row = 0;
    size_t col = 0;
    std::vector<LaidOutParagraph> paragraphs;
    float contentHeight = 0.f;
};

struct LaidOutTable {
    std::vector<float> colWidths;   // 已适配可用宽度的列宽数组
    std::vector<float> colOffsets;  // 长度 = colCount + 1
    std::vector<float> rowOffsets;  // 长度 = rowCount + 1（支持行级虚拟化裁剪）
    std::vector<LaidOutCell> cells; // 与各非 continuation 单元格一一对应
    std::vector<size_t> cellIndex;  // row * colCount + col -> cells 下标（SIZE_MAX 表示无效）
    size_t colCount = 0;
    float totalWidth = 0.f;
    float totalHeight = 0.f;
};

struct TablePaintOptions {
    InlinePaintStyle inlineStyle;
    Color defaultBorderColor{ 0xFFCBD5E1u };
    float clipTopLocal = -1e9f;     // 相对表格顶边的可见区顶 Y（行级虚拟化裁剪）
    float clipBottomLocal = 1e9f;   // 相对表格顶边的可见区底 Y
};

// 计算表格列宽、逐单元格段落折行与行高前缀和（支持横纵合并单元格）
LaidOutTable layoutTable(const ooxml::TableBlock& table,
                         float availWidth,
                         const InlineLayoutConfig& inlineCfg);

// 按可见行区间三遍绘制表格（填充 -> 共享边优先级边框 -> 单元格文本与媒体）
void paintTable(Canvas& c,
                const ooxml::TableBlock& table,
                const LaidOutTable& laid,
                Point origin,
                const TablePaintOptions& opt,
                DocMediaCache* mediaCache);

// 提取表格 TSV 文本（用于文档区域复制）
std::wstring extractTablePlainText(const ooxml::TableBlock& table);

}  // namespace el::ui::doc_detail
