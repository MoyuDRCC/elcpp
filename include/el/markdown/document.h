// Markdown 原生引擎公开接口（纯 C++20，零平台头，无 RTTI）：
// 1) CommonMark + GFM + LaTeX + 安全 HTML 子集解析为不可变块级 AST，支持 AI 流式顶层块增量复用；
// 2) 段落级富文本行内流排版（InlineFlowLayout）：支持图文/行内代码/超链接/删除线/上标下标/按键胶囊与 el_math 公式基线混排。
#pragma once

#include "el/base.h"
#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::markdown {

// ---------------- 解析选项与护栏 ----------------

struct ParseOptions {
    bool enableGfm = true;             // 表格、删除线（~~）、任务列表、自动链接
    bool enableLatex = true;           // 行内 $...$ / \(...\) 与块级 $$...$$ / \[...\]
    bool enableBreaks = true;          // 软换行转为显式换行（对应 remark-breaks）
    bool allowHtml = false;            // 允许常用安全 HTML 文档标签子集
    bool sanitize = true;              // 开启安全清洗（过滤危险标签与危险 URL 协议）
    size_t maxInputBytes = 524288;     // 单次最大字符数护栏（512K）
    size_t maxBlocks = 4096;           // 最大块数护栏
    int maxNestingDepth = 16;          // 最大递归嵌套深度
    size_t maxTableCols = 64;          // 单表最大列数
    bool parseFrontmatter = false;     // 解析文档开头 YAML Frontmatter（--- ... ---）为结构化键值列表
    bool streamingAutoClose = false;   // 流式输出时对末尾未闭合行内标记做虚拟闭合，消除 **/`/[ 闪烁跳变
};

enum class MdAlign : uint8_t {
    None = 0,
    Left,
    Center,
    Right,
};

enum MdStyleBit : uint16_t {
    kStyleNone = 0,
    kStyleBold = 1u << 0,
    kStyleItalic = 1u << 1,
    kStyleStrike = 1u << 2,
    kStyleUnderline = 1u << 3,
    kStyleCode = 1u << 4,
    kStyleMark = 1u << 5,
    kStyleKbd = 1u << 6,
    kStyleSub = 1u << 7,
    kStyleSup = 1u << 8,
};

struct MdInline {
    enum class Kind : uint8_t {
        Text = 0,
        SoftBreak,
        HardBreak,
        Code,
        Math,
        Link,
        Image,
        HtmlTag,      // 自定义安全行内标签（如 <tip>角标</tip>）
    };

    Kind kind = Kind::Text;
    uint16_t style = kStyleNone;
    std::wstring text;            // 正文 / 代码 / LaTeX / alt / 标签文本
    std::wstring url;             // Link href / Image src
    std::wstring title;           // 可选 title 提示
    std::wstring tagName;         // HtmlTag 标签名（小写）
    Color customColor{ 0u };      // alpha > 0 时覆写前景色（如 <span style="color:#...">）
    size_t sourceOffset = 0;      // 在原始 Markdown 中的起始偏移（用于流式淡入动画）
};

struct MdLinkDef {
    std::wstring url;
    std::wstring title;
};

struct MdBlock {
    enum class Kind : uint8_t {
        Heading = 0,
        Paragraph,
        CodeBlock,
        MathBlock,
        Blockquote,
        List,
        ListItem,
        Table,
        ThematicBreak,
        Details,
        HtmlBlock,
    };

    Kind kind = Kind::Paragraph;
    uint64_t stableId = 0;        // 跨帧稳定身份（流式追加时前序块 ID 恒定）
    uint64_t contentHash = 0;     // 内容哈希（段落排版缓存键）
    size_t sourceStart = 0;       // 在原文中的起止偏移 [sourceStart, sourceEnd)
    size_t sourceEnd = 0;
    bool closed = true;           // 流式增量关键标记：是否已语法闭合

    int headingLevel = 0;         // Heading: 1..6
    MdAlign align = MdAlign::None;

    // CodeBlock / MathBlock
    std::wstring language;        // 小写语言名（如 L"typescript", L"mermaid"）
    std::wstring infoString;      // 围栏完整 info 串
    std::wstring code;            // 代码块 / 数学块原始源码

    // List / ListItem
    bool ordered = false;
    int listStart = 1;
    bool isTask = false;
    bool taskChecked = false;

    // Details (<details><summary>...</summary>...</details>)
    std::wstring summary;
    bool defaultOpen = false;

    // Table
    std::vector<MdAlign> tableAligns;
    std::vector<std::vector<MdInline>> tableHeader;
    std::vector<std::vector<std::vector<MdInline>>> tableRows;

    // 段落 / 标题 / 列表项行内内容与嵌套子块
    std::vector<MdInline> inlines;
    std::vector<std::shared_ptr<const MdBlock>> children;
};

struct CompiledDocument {
    std::vector<std::shared_ptr<const MdBlock>> blocks;
    std::unordered_map<std::wstring, MdLinkDef> linkDefs;
    ParseOptions options{};
    size_t sourceLength = 0;
    size_t totalBlocks = 0;
    size_t reusedBlocks = 0;      // 增量编译本次零拷贝复用的顶层块数
    bool truncated = false;       // 是否触及 maxInputBytes / maxBlocks 护栏
    // YAML Frontmatter（仅 parseFrontmatter=true 且首行闭合块合法时非空）
    std::vector<std::pair<std::wstring, std::wstring>> frontmatterFields;
    std::wstring frontmatterRaw;
    size_t bodyOffset = 0;        // 剥离 Frontmatter 后的正文起始偏移
};

// 安全 URL 协议校验（允许 http/https/mailto/锚点/相对路径，拦截 javascript:/vbscript:/data:text/html 等）
bool isSafeUrl(std::wstring_view url);

// 全量与增量编译接口（宽字符 / UTF-8；失败不抛异常）
CompiledDocument compileMarkdown(std::wstring_view markdown, const ParseOptions& opt = {});
CompiledDocument compileMarkdownUtf8(std::string_view markdownUtf8, const ParseOptions& opt = {});
// 增量编译：复用前序已安全隔离的顶层块，仅重编尾部变动区（knownCommonPrefix 非 npos 时复用调用方已算前缀）
CompiledDocument compileMarkdownIncremental(const CompiledDocument& prev, std::wstring_view prevMarkdown,
                                            std::wstring_view markdown, const ParseOptions& opt = {},
                                            size_t knownCommonPrefix = std::wstring_view::npos);

// ---------------- 段落级富文本行内流排版与绘制 ----------------

// 行内代码语法着色片段（由组件层经回调注入，保持 el_markdown 零 widgets 依赖）
enum class InlineCodeTone : uint8_t {
    Plain = 0,
    Keyword,
    Type,
    String,
    Number,
    Comment,
    Function,
    Property,
    Preproc,
};

struct InlineCodeSpan {
    InlineCodeTone tone = InlineCodeTone::Plain;
    std::wstring text;
};

using InlineCodeHighlighter =
    std::function<std::vector<InlineCodeSpan>(std::wstring_view code, std::wstring_view langHint)>;

// 行内图片解析回调：返回有效 ImageRef 时直接在段落基线上绘制真图（可选回填自然尺寸）
using InlineImageResolver =
    std::function<ImageRef(std::wstring_view url, Size* naturalSizeOut)>;

// 行内代码链接解析回调：对独立行内代码返回目标 URL（空串表示保持普通行内代码）
using InlineCodeLinkResolver =
    std::function<std::wstring(std::wstring_view code)>;

struct InlineLayoutOptions {
    float maxWidth = kInfinity;
    FontSpec baseFont{};
    FontSpec monoFont{};
    float lineHeightScale = 1.6f;
    bool enableLatex = true;
    bool enableInlineCodeHighlight = false;
    std::wstring_view inlineCodeLang = L"ts";
    TextShaper* shaper = nullptr;
    InlineCodeHighlighter codeHighlighter;
    InlineImageResolver imageResolver;
    InlineCodeLinkResolver codeLinkResolver;
    int boldWeight = 700;
};

struct InlinePaintPalette {
    Color text;
    Color textMuted;
    Color link;
    Color linkHover;
    Color codeText;
    Color codeBg;
    Color codeBorder;
    Color markBg;
    Color markText;
    Color kbdBg;
    Color kbdBorder;
    Color kbdText;
    Color selectionBg;
    Color tagBg;
    Color tagText;
    Color tagBorder;
    Color tagHoverBg{ 0u };
    Color tagHoverText{ 0u };
    // 行内代码词法色（alpha==0 时回落 codeText）
    Color tokKeyword{ 0u };
    Color tokType{ 0u };
    Color tokString{ 0u };
    Color tokNumber{ 0u };
    Color tokComment{ 0u };
    Color tokFunction{ 0u };
    Color tokProperty{ 0u };
    Color tokPreproc{ 0u };
    float codeRadius = 4.f;
    float codeBorderWidth = 1.f;
};

// 流式词元到达时间片：只保留最近数百毫秒内新到达区间
struct ArrivalSpan {
    size_t startOffset = 0;
    size_t endOffset = 0;
    double appearMs = 0.0;
};

struct InlinePaintState {
    std::wstring_view hoveredUrl;
    std::wstring_view hoveredTag;
    int selFrom = -1;             // 在 flow.flatText 中的选区起止（UTF-16/32 索引）
    int selTo = -1;
    bool animate = false;
    double nowMs = 0.0;
    double animateDurationMs = 240.0;
    const std::vector<ArrivalSpan>* arrivals = nullptr;
    bool* needsNextFrame = nullptr;  // 若存在尚未淡入完毕的词元则置 true（需全帧率驱动）
    bool* needsCaretPulse = nullptr; // 仅呼吸光标需要驱动时置 true（可按 30fps 节流）
    InlineImageResolver imageResolver;
    bool showStreamingCaret = false; // 流式输出末尾呼吸光标（绘制期驱动，零布局重排）
    Color caretColor{ 0u };          // 光标颜色（alpha==0 时回落主色/文本色）
    float caretMaxX = kInfinity;     // 光标水平右界上限（防止满行时圆点被父容器裁成半圆）
};

struct InlineHitResult {
    bool hit = false;             // 存在有效字符索引（用于拖选起止与跨段钳制）
    bool onItem = false;          // 指针实际落在可见行内元素矩形内（用于区分空白区与文字区光标）
    int flatIndex = 0;            // 命中字符在 flatText 中的索引
    bool isLink = false;
    bool isImage = false;
    bool isHtmlTag = false;
    std::wstring url;
    std::wstring title;
    std::wstring tagName;
    Rect itemRect{};
};

struct InlineFlowLayout {
    float width = 0.f;
    float height = 0.f;
    int lineCount = 0;
    size_t itemCount = 0;         // 合并优化后的实际绘制项数量（可用于诊断缓存压力）
    size_t mathCount = 0;
    std::wstring flatText;        // 用于划词复制的纯文本投影

    struct Impl;
    std::shared_ptr<const Impl> impl;

    bool valid() const { return impl != nullptr; }
};

InlineFlowLayout layoutInlines(const std::vector<MdInline>& inlines, const InlineLayoutOptions& opt);

void paintInlineFlow(Canvas& canvas, TextShaper& shaper, const InlineFlowLayout& flow, Point topLeft,
                     const InlinePaintPalette& palette, const InlinePaintState& state = {});

InlineHitResult hitTestInlineFlow(const InlineFlowLayout& flow, Point localPos, TextShaper* shaper = nullptr);

std::vector<Rect> inlineSelectionRects(const InlineFlowLayout& flow, int from, int to, TextShaper* shaper = nullptr);

}  // namespace el::markdown
