// Word / PPT 共享多段富文本行折行器、选区命中、公式/行内图混排与绘制原语。
#pragma once

#include "doc_media_cache.h"
#include "doc_paint_primitives.h"
#include "el/core/composer.h"
#include "el/ooxml/rich_doc.h"

#include <cstdint>
#include <string>
#include <vector>

namespace el::ui::doc_detail {

// 单个已排版内联片段（不保存 TextLayout* 裸指针，彻底杜绝 LRU 淘汰悬垂）
struct LaidOutSeg {
    ooxml::InlineKind kind = ooxml::InlineKind::Text;
    std::wstring text;            // 文本片段或 LaTeX / 占位文案
    std::wstring fontFamily;      // 已按 CJK/Latin 脚本切分好的稳定字体名
    std::wstring hyperlinkUrl;
    float fontSizeDip = 14.f;
    int fontWeight = 400;
    bool italic = false;
    bool strike = false;
    ooxml::DocUnderline underline = ooxml::DocUnderline::None;
    int8_t vertAlign = 0;
    uint32_t colorArgb = 0;
    uint32_t highlightArgb = 0;
    uint32_t mediaId = 0;
    float x = 0.f;                // 相对段落内容区左上角 X
    float width = 0.f;
    float height = 0.f;
    float baseline = 0.f;
    size_t plainOffset = 0;       // 在段落扁平纯文本中的起始偏移（用于文本拖选）
    size_t plainLen = 0;
};

struct LaidOutLine {
    std::vector<LaidOutSeg> segs;
    float y = 0.f;                // 相对段落顶边（含段前距）
    float width = 0.f;
    float height = 0.f;
    float maxBaseline = 0.f;
};

struct LaidOutParagraph {
    std::vector<LaidOutLine> lines;
    std::wstring plainText;       // 供拖选复制与命中换算
    float contentX = 0.f;         // 段落文本内容区左起点（含缩进与边框/底纹内边距）
    float contentW = 0.f;         // 段落可用文本宽
    float boxX = 0.f;             // 段落底纹/边框外盒左起点
    float boxW = 0.f;             // 段落底纹/边框外盒宽
    float boxPadV = 0.f;          // 段落底纹/边框上下内边距
    float totalHeight = 0.f;      // 含段前/段后距的总高度
    float markerX = 0.f;          // 列表标记起始 X
    float markerBaseline = 0.f;
};

// 纯几何排版配置（与颜色/主题完全解耦，避免排版期构造虚假调色板）
struct InlineLayoutConfig {
    float maxWidth = 600.f;
    float scale = 1.f;            // 缩放倍率（含 zoom 与 PPT fontScale）
    float lineReduction = 0.f;    // PPT normAutofit 行距压缩比例 [0..0.5]
    bool wrap = true;
};

// 绘制期样式配置（颜色、暗色联动与真实屏幕缩放 renderScale）
struct InlinePaintStyle {
    float scale = 1.f;            // 逻辑字号倍率（与排版期一致）
    float renderScale = 1.f;      // 逻辑坐标到屏幕像素倍率（PPT 缩略图约 0.12，用于精准跳过极小字）
    Color defaultTextColor{ 0xFF1F2329u };
    Color surfaceBg{ 0xFFFFFFFFu };
    Color linkColor{ 0xFF2563EBu };
    Color placeholderBg{ 0x1864748Bu };
    Color placeholderFg{ 0xFF475569u };
    bool darkAdaptive = false;    // 暗色阅读表面联动对比度适配（防止暗底暗字与刺眼浅底纹）
    bool skipTinyText = false;    // 缩略图快路径：当 fontSizeDip * renderScale < 2.2 时跳过文字排版
    bool wrap = true;
};

// 排版单个段落（带脚本切分、UTF-16 代理对安全折行、行内图与条件 el_math 尺寸测量）
LaidOutParagraph layoutParagraph(const ooxml::ParagraphBlock& para,
                                 const InlineLayoutConfig& cfg);

// 绘制单个已排版段落（支持选区高亮 [selStart, selEnd) 与链接色、上下标、装饰线、行内图、公式）
void paintParagraph(Canvas& c,
                    const ooxml::ParagraphBlock& para,
                    const LaidOutParagraph& laid,
                    Point origin,
                    const InlinePaintStyle& style,
                    DocMediaCache* mediaCache,
                    size_t selStart = 0,
                    size_t selEnd = 0,
                    Color selFill = Color(0x383B82F6u));

// 命中测试：返回相对段落 plainText 的字符偏移（0..plainText.size()）
size_t hitTestParagraph(const LaidOutParagraph& laid, Point localPos);

// 查询指定局部点是否命中超链接，命中时写入 outUrl 并返回 true
bool hitTestParagraphLink(const LaidOutParagraph& laid, Point localPos, std::wstring* outUrl);

// 根据段落与选项提取扁平纯文本（用于快速全量复制）
std::wstring extractParagraphPlainText(const ooxml::ParagraphBlock& para);

}  // namespace el::ui::doc_detail
