// Word / PPT 共享文档绘制原语：暗色表面对比度适配、单/双/虚线边框、文本装饰线与占位框。
#pragma once

#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"
#include "el/ooxml/rich_doc.h"

#include <string>

namespace el::ui::doc_detail {

// 暗色阅读表面颜色工具（blendOver 与暗色底纹/文字联动适配）
Color blendDocColorOver(Color fg, Color bg) noexcept;
Color adaptDocBackgroundColor(uint32_t argb, Color surfaceBg, bool darkAdaptive) noexcept;
Color adaptDocTextColor(uint32_t argb, Color localBg, Color defaultTextColor, bool darkAdaptive) noexcept;

// 绘制单条文档/表格边框（支持暗色表面自适应、虚线/点线/双线与半像素对齐）
void drawDocBorderEdge(Canvas& c,
                       Point a,
                       Point b,
                       const ooxml::DocBorderEdge& edge,
                       Color defaultCol,
                       Color surfaceBg,
                       bool darkAdaptive,
                       bool horizontal,
                       float scale);

// 绘制段落四边边框
void drawDocParagraphBorder(Canvas& c,
                            const Rect& r,
                            const ooxml::DocBorder& border,
                            Color defaultCol,
                            Color surfaceBg,
                            bool darkAdaptive,
                            float scale);

// 绘制文本删除线与单/双/虚下划线（零堆分配，按 fontSizeDip 比例缩放线宽与位置）
void drawDocTextDecorations(Canvas& c,
                            const TextLayout& layout,
                            float fontSizeDip,
                            float rx,
                            float ry,
                            Color fg,
                            bool strike,
                            ooxml::DocUnderline underline,
                            float scale);

// 绘制缺失位图占位框与内联胶囊标签
void drawDocImagePlaceholder(Canvas& c, const Rect& r, Color bg, Color fg);
void drawDocPillLabel(Canvas& c,
                      TextShaper* ts,
                      const Rect& r,
                      const std::wstring& label,
                      const FontSpec& fs,
                      Color bg,
                      Color fg,
                      float scale);

}  // namespace el::ui::doc_detail
