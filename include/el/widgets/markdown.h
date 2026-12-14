// Markdown 声明式组件：
// 1) CommonMark + GFM（表格/任务列表/删除线/自动链接）+ 原生 KaTeX 公式（el_math）+ 原生 Mermaid（el_mermaid）
// 2) 代码块高亮/折叠/起始行号/最大高度滚动/自定义操作 + codeXRender 自定义语言分发
// 3) AI 流式顶层块增量编译 + 零节点膨胀词元淡入动效 + 亮暗主题零重编瞬切 + 国际化
#pragma once

#include "el/core/composer.h"
#include "el/gfx/image.h"
#include "el/markdown/document.h"
#include "el/widgets/code.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::ui {

// 内置 UI 文案（空字段回落默认中文，支持局部覆写）
struct MarkdownLocale {
    std::wstring codeExpand;      // 默认 L"展开代码"
    std::wstring codeCollapse;    // 默认 L"折叠代码"
    std::wstring codeCopy;        // 默认 L"复制"
    std::wstring codeCopied;      // 默认 L"已复制"
    std::wstring mermaidPreview;  // 默认 L"预览"
    std::wstring mermaidCode;     // 默认 L"代码"
    std::wstring mermaidZoomIn;   // 默认 L"放大"
    std::wstring mermaidZoomOut;  // 默认 L"缩小"
    std::wstring mermaidReset;    // 默认 L"重置"
    std::wstring mermaidFullscreen; // 默认 L"全屏"
    std::wstring mermaidExport;   // 默认 L"导出 SVG"
    std::wstring mermaidLoading;  // 默认 L"图表生成中…"
    std::wstring closeFullscreen; // 默认 L"关闭"
};

const MarkdownLocale& markdownLocaleZhCN();
const MarkdownLocale& markdownLocaleEnUS();

struct MarkdownMermaidAction {
    std::wstring key;
    std::wstring label;
    bool disabled = false;
    std::function<void(std::wstring_view rawCode, bool showingCode)> onClick;
};

struct MarkdownCodeContext {
    std::wstring_view code;
    std::wstring_view language;
    std::wstring_view infoString;
    bool closed = true;           // 流式模式下标志围栏是否已闭合
    bool dark = false;
};

struct MarkdownRenderContext {
    bool dark = false;
    float fontSize = 14.f;
    bool streaming = false;
};

struct MarkdownStats {
    size_t sourceLength = 0;
    size_t topBlocks = 0;
    size_t totalBlocks = 0;
    size_t reusedBlocks = 0;      // 本次增量编译复用的前序顶层块数
    double compileMs = 0.0;       // 本次编译耗时（毫秒）
};

struct MarkdownProps {
    std::wstring_view markdown;

    // 语法与渲染开关
    bool enableGfm = true;
    bool enableLatex = true;
    bool enableBreaks = true;
    bool enableCodeHighlight = true;         // 启用围栏代码块语法高亮
    bool enableInlineCodeHighlight = false;  // 启用行内代码（`...`）词法高亮（默认关闭，避免路径/命令被误着色）
    bool enableMermaid = true;
    bool allowHtml = false;
    bool sanitize = true;

    // 流式渲染与交互
    bool enableAnimate = false;       // 流式多段波浪淡入动画（零离屏层、零节点膨胀，结束后 0 CPU）
    bool streaming = false;           // 提示当前正在流式吐字（开启 Mermaid 防闪烁与增量优化）
    bool showStreamingCaret = false;  // 流式末尾柔和呼吸光标（仅 streaming=true 时绘制）
    bool streamingAutoClose = true;   // streaming=true 时虚拟闭合末尾未闭合行内标记，消除 **/`/[ 闪烁
    bool animateBlockEnter = true;    // enableAnimate && streaming 时新顶层块轻柔入场
    bool selectable = true;           // 支持段落拖选与 Ctrl+C 复制

    // 排版参数
    float fontSize = 14.f;
    float codeFontSize = 0.f;         // >0 时围栏代码块显式采用该字号，否则按 fontSize - 1 自动推导
    float lineHeightScale = 1.65f;
    float blockGap = 12.f;

    // 代码块配置（复用并增强 ui::CodeBlock）
    bool showCodeBlockHeader = true;
    bool stickyCodeBlockHeader = false;
    NodeRef scrollContainer{};        // 可选：外层 Scroll 节点引用，用于 stickyCodeBlockHeader 精确吸顶定位
    bool enableCodeCollapse = true;
    bool enableCodeLineNumber = true;
    int codeLineNumberStart = 1;
    float codeMaxHeight = 0.f;        // >0 时代码块内部纵向滚动
    const wchar_t* codeThemeLight = nullptr;  // 空则跟随 vs
    const wchar_t* codeThemeDark = nullptr;   // 空则跟随 vs-dark
    const std::vector<CodeBlockAction>* codeBlockActions = nullptr;

    // Mermaid 配置
    float mermaidHeight = 320.f;
    bool mermaidCtrlWheelZoom = true;
    const std::vector<MarkdownMermaidAction>* mermaidActions = nullptr;

    // 国际化（空则用中文默认；局部非空字段覆盖默认中文）
    const MarkdownLocale* locale = nullptr;

    // 扩展定制钩子（自定义语言块渲染 / 块级覆写 / 图片加载 / 交互事件）
    const std::unordered_map<std::wstring, std::function<void(const MarkdownCodeContext&)>>* codeXRender = nullptr;
    std::function<bool(const markdown::MdBlock& block, const MarkdownRenderContext& ctx)> customBlockRenderer;
    std::function<ImageHandle(std::wstring_view url)> imageLoader;
    uint64_t imageVersion = 0;  // 异步图片加载完成时递增，触发行内图片段落排版缓存失效
    std::function<void(std::wstring_view url)> onLinkClick;
    std::function<void(std::wstring_view url, Point windowPos)> onLinkContextMenu;
    // 独立行内代码链接解析器（返回非空 URL 时将其渲染为可点击链接并复用 onLinkClick；streaming=true 时自动跳过）
    std::function<std::wstring(std::wstring_view code)> inlineCodeLinkResolver;
    uint64_t inlineCodeResolverKey = 0;  // 外部候选集变化时递增，用于触发段落排版缓存失效
    std::function<void(std::wstring_view tagName, std::wstring_view text)> onHtmlTagClick;
    std::function<void(std::wstring_view svgUtf8, std::wstring_view rawMermaid)> onMermaidExport;
    std::function<void(const MarkdownStats& stats)> onCompiled;
    // 划词选区变化回调（抬起鼠标/全选/清空选区时触发）：返回所选纯文本与窗口坐标包围盒（空串表示清空），
    // 上层可直接配合 Overlay 弹出“引用 / 复制”浮动工具条。
    std::function<void(std::wstring_view selectedText, Rect selectionBounds)> onSelectionChange;
    // 文档开头 YAML Frontmatter 解析与键值卡片展示（适合文档预览器场景）
    bool enableFrontmatter = false;
    // 紧凑弱化排版（思考过程等次级正文：统一三级灰着色、标题不放大、收紧段距与列表间距）
    bool compact = false;
    // 简洁编辑排版风格（无 H1/H2 底横线、无竖线/斑马纹极简表格、2px 灰条引用块、行内代码 0.5px 描边与 600 加粗）
    bool proseCleanStyle = false;
    // 独立图片块点击回调（用于接入灯箱预览）
    std::function<void(std::wstring_view url, std::wstring_view alt)> onImageClick;
};

void Markdown(const MarkdownProps& props, Modifier m = {});

inline void Markdown(std::wstring_view markdown, Modifier m = {}) {
    Markdown(MarkdownProps{ .markdown = markdown }, m);
}

void MarkdownUtf8(std::string_view markdownUtf8, Modifier m = {});

}  // namespace el::ui
