// Markdown 声明式组件实现：
// 1) 两级缓存：UseMemo 增量维护 CompiledDocument（前缀零拷贝复用）；段落级 InlineFlowLayout 按 (hash, width, font) 缓存，亮暗切换零重排；
// 2) 全原生渲染：CommonMark + GFM + KaTeX 公式（el_math）+ Mermaid 图表（el_mermaid，预览/代码切换、全屏、无损 SVG 导出、100ms 流式防闪烁节流）+ 增强 CodeBlock（吸顶/折叠/限高/自定义按钮）+ codeXRender；
// 3) 跨段落文档级连贯拖选 + Ctrl+C 整篇拼接复制 + 段落内真图片渲染 + 自定义安全标签点击 + 零节点膨胀流式词元淡入。
#include "el/widgets/markdown.h"

#include "code_internal.h"
#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/image.h"
#include "el/ui/file_dialog.h"
#include "el/widgets/button.h"
#include "el/widgets/display.h"
#include "el/widgets/formula.h"
#include "el/widgets/image.h"
#include "el/widgets/interaction.h"
#include "el/widgets/mermaid.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "utf.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace el::ui {

const MarkdownLocale& markdownLocaleZhCN() {
    static const MarkdownLocale kZh{
        .codeExpand = L"展开",
        .codeCollapse = L"折叠",
        .codeCopy = L"复制",
        .codeCopied = L"已复制",
        .mermaidPreview = L"预览",
        .mermaidCode = L"代码",
        .mermaidZoomIn = L"放大",
        .mermaidZoomOut = L"缩小",
        .mermaidReset = L"重置",
        .mermaidFullscreen = L"全屏",
        .mermaidExport = L"导出 SVG",
        .mermaidLoading = L"图表生成中…",
        .closeFullscreen = L"关闭全屏",
    };
    return kZh;
}

const MarkdownLocale& markdownLocaleEnUS() {
    static const MarkdownLocale kEn{
        .codeExpand = L"Expand",
        .codeCollapse = L"Collapse",
        .codeCopy = L"Copy",
        .codeCopied = L"Copied",
        .mermaidPreview = L"Preview",
        .mermaidCode = L"Code",
        .mermaidZoomIn = L"Zoom In",
        .mermaidZoomOut = L"Zoom Out",
        .mermaidReset = L"Reset",
        .mermaidFullscreen = L"Fullscreen",
        .mermaidExport = L"Export SVG",
        .mermaidLoading = L"Rendering diagram...",
        .closeFullscreen = L"Close",
    };
    return kEn;
}

#if defined(EL_HAS_MARKDOWN)
namespace {

MarkdownLocale resolveLocale(const MarkdownLocale* ov) {
    const MarkdownLocale& base = markdownLocaleZhCN();
    if (!ov) return base;
    MarkdownLocale out = base;
    if (!ov->codeExpand.empty()) out.codeExpand = ov->codeExpand;
    if (!ov->codeCollapse.empty()) out.codeCollapse = ov->codeCollapse;
    if (!ov->codeCopy.empty()) out.codeCopy = ov->codeCopy;
    if (!ov->codeCopied.empty()) out.codeCopied = ov->codeCopied;
    if (!ov->mermaidPreview.empty()) out.mermaidPreview = ov->mermaidPreview;
    if (!ov->mermaidCode.empty()) out.mermaidCode = ov->mermaidCode;
    if (!ov->mermaidZoomIn.empty()) out.mermaidZoomIn = ov->mermaidZoomIn;
    if (!ov->mermaidZoomOut.empty()) out.mermaidZoomOut = ov->mermaidZoomOut;
    if (!ov->mermaidReset.empty()) out.mermaidReset = ov->mermaidReset;
    if (!ov->mermaidFullscreen.empty()) out.mermaidFullscreen = ov->mermaidFullscreen;
    if (!ov->mermaidExport.empty()) out.mermaidExport = ov->mermaidExport;
    if (!ov->mermaidLoading.empty()) out.mermaidLoading = ov->mermaidLoading;
    if (!ov->closeFullscreen.empty()) out.closeFullscreen = ov->closeFullscreen;
    return out;
}

markdown::InlineCodeHighlighter makeInlineCodeHighlighter() {
    return [](std::wstring_view code, std::wstring_view langHint) -> std::vector<markdown::InlineCodeSpan> {
        std::vector<markdown::InlineCodeSpan> out;
        if (code.empty()) return out;
        const std::wstring langStr(langHint.begin(), langHint.end());
        const CodeLanguage& lang = detail::findLanguage(langStr.c_str());
        auto scanned = detail::scanCode(std::wstring(code.begin(), code.end()), lang);
        if (!scanned || scanned->empty()) return out;
        for (const auto& sp : (*scanned)[0]) {
            markdown::InlineCodeTone tone = markdown::InlineCodeTone::Plain;
            switch (sp.kind) {
                case CodeToken::Keyword:
                case CodeToken::ControlKeyword: tone = markdown::InlineCodeTone::Keyword; break;
                case CodeToken::Type: tone = markdown::InlineCodeTone::Type; break;
                case CodeToken::String: tone = markdown::InlineCodeTone::String; break;
                case CodeToken::Number: tone = markdown::InlineCodeTone::Number; break;
                case CodeToken::Comment: tone = markdown::InlineCodeTone::Comment; break;
                case CodeToken::Function: tone = markdown::InlineCodeTone::Function; break;
                case CodeToken::Property: tone = markdown::InlineCodeTone::Property; break;
                case CodeToken::Preproc:
                case CodeToken::Macro: tone = markdown::InlineCodeTone::Preproc; break;
                default: tone = markdown::InlineCodeTone::Plain; break;
            }
            out.push_back(markdown::InlineCodeSpan{ tone, sp.text });
        }
        return out;
    };
}

markdown::InlineImageResolver makeInlineImageResolver(std::function<ImageHandle(std::wstring_view)> loader) {
    return [loader = std::move(loader)](std::wstring_view url, Size* natOut) -> ImageRef {
        ImageStore* store = imagesOrNull();
        if (!store || url.empty()) return ImageRef{};
        if (loader) {
            ImageHandle h = loader(url);
            if (h.valid()) {
                if (natOut) *natOut = Size{ h.width, h.height };
                return store->acquireHandle(h);
            }
        }
        // 本地文件路径直连 ImageStore（远程 http/https 无 loader 时跳过避免报错）
        if (url.rfind(L"http://", 0) == 0 || url.rfind(L"https://", 0) == 0) return ImageRef{};
        const std::wstring path(url.begin(), url.end());
        const ImageInfo info = store->info(path);
        if (info.failed) return ImageRef{};
        const ImageRef ref = store->acquire(path, ImageRequest{ 240.f, 48.f });
        if (ref.valid() && natOut) {
            const ImageInfo after = store->info(path);
            *natOut = Size{ after.decodedWidth > 0.f ? after.decodedWidth : after.width,
                            after.decodedHeight > 0.f ? after.decodedHeight : after.height };
        }
        return ref;
    };
}

// ---------------- 组件级持久缓存 + 跨段选区 + Mermaid 100ms 节流探测 ----------------

struct RichParaVisual;
struct RichParaCache;

struct DocSelectionEntry {
    int order = 0;
    std::weak_ptr<RichParaVisual> vis;
    std::weak_ptr<RichParaCache> cache;
};

struct DocSelection {
    bool selecting = false;
    int fromOrder = -1;
    int fromIdx = 0;
    int toOrder = -1;
    int toIdx = 0;
    std::vector<DocSelectionEntry> entries;

    void clear() {
        selecting = false;
        fromOrder = toOrder = -1;
        fromIdx = toIdx = 0;
    }

    bool active() const {
        return fromOrder >= 0 && toOrder >= 0 && (fromOrder != toOrder || fromIdx != toIdx);
    }

    void normalizedRangeFor(int order, int textLen, int* outFrom, int* outTo) const {
        *outFrom = -1;
        *outTo = -1;
        if (!active()) return;
        const bool forward = (fromOrder < toOrder) || (fromOrder == toOrder && fromIdx <= toIdx);
        const int loO = forward ? fromOrder : toOrder;
        const int hiO = forward ? toOrder : fromOrder;
        const int loI = forward ? fromIdx : toIdx;
        const int hiI = forward ? toIdx : fromIdx;
        if (order < loO || order > hiO) return;
        *outFrom = (order == loO) ? std::clamp(loI, 0, textLen) : 0;
        *outTo = (order == hiO) ? std::clamp(hiI, 0, textLen) : textLen;
    }
};

struct MermaidProbeEntry {
    uint64_t codeHash = 0;
    double lastProbeMs = -1000.0;
    bool lastOk = false;
    bool pendingTick = false;
    std::wstring lastValidCode;
};

struct DocCache {
    std::wstring lastSource;
    markdown::ParseOptions lastOpt{};
    markdown::CompiledDocument doc;
    MarkdownStats lastStats{};
    bool valid = false;
    bool hadBaseline = false;

    std::vector<markdown::ArrivalSpan> arrivals;
    std::unordered_set<uint64_t> knownTopBlocks;
    std::unordered_set<uint64_t> enterAnimatedBlocks;
    uint64_t activeCaretBlockId = 0;
    std::unordered_map<uint64_t, MermaidProbeEntry> mermaidProbes;
    DocSelection sel;
};

uint64_t resolveLastCaretBlockId(const std::vector<std::shared_ptr<const markdown::MdBlock>>& blocks) {
    for (auto it = blocks.rbegin(); it != blocks.rend(); ++it) {
        const auto& b = **it;
        if (b.kind == markdown::MdBlock::Kind::List || b.kind == markdown::MdBlock::Kind::Blockquote) {
            if (const uint64_t nested = resolveLastCaretBlockId(b.children); nested != 0) return nested;
        }
        if (b.kind == markdown::MdBlock::Kind::ListItem) {
            if (const uint64_t nested = resolveLastCaretBlockId(b.children); nested != 0) return nested;
            if (!b.inlines.empty()) return b.stableId;
        }
        if (b.kind == markdown::MdBlock::Kind::Paragraph || b.kind == markdown::MdBlock::Kind::Heading ||
            b.kind == markdown::MdBlock::Kind::CodeBlock) {
            return b.stableId;
        }
    }
    return 0;
}

bool sameParseOpt(const markdown::ParseOptions& a, const markdown::ParseOptions& b) {
    return a.enableGfm == b.enableGfm && a.enableLatex == b.enableLatex &&
           a.enableBreaks == b.enableBreaks && a.allowHtml == b.allowHtml &&
           a.sanitize == b.sanitize && a.parseFrontmatter == b.parseFrontmatter &&
           a.streamingAutoClose == b.streamingAutoClose;
}

// 组合块键：把 stableId 与块类型绑定，避免段落流式变形为表格/标题/代码块时 Hook 槽位与入场动画键跨类型串位
uint64_t makeBlockSlotKey(const markdown::MdBlock& b) {
    return (b.stableId << 4) | static_cast<uint64_t>(b.kind);
}

bool ensureDocumentCompiled(DocCache& cache, std::wstring_view src, const markdown::ParseOptions& opt,
                            bool recordArrivals, bool streaming) {
    if (cache.valid && sameParseOpt(cache.lastOpt, opt) && cache.lastSource == src) {
        return false;
    }

    const double nowMs = animationNowMs();
    const bool isAppend = cache.valid && src.size() > cache.lastSource.size() &&
                          src.compare(0, cache.lastSource.size(), cache.lastSource) == 0;
    const bool allowAnim = recordArrivals && !isReducedMotion();
    if (allowAnim) {
        std::erase_if(cache.arrivals, [nowMs](const markdown::ArrivalSpan& a) {
            return (nowMs - a.appearMs) > 420.0;
        });
        if (isAppend) {
            const size_t s0 = cache.lastSource.size();
            const size_t s1 = src.size();
            // 将 35ms 内连续抵达的紧邻片段归并至同一波浪时间桶，兼顾丝滑渐变与分段上限
            if (!cache.arrivals.empty() && cache.arrivals.back().endOffset == s0 &&
                (nowMs - cache.arrivals.back().appearMs) < 35.0) {
                cache.arrivals.back().endOffset = s1;
            } else {
                cache.arrivals.push_back(markdown::ArrivalSpan{
                    .startOffset = s0,
                    .endOffset = s1,
                    .appearMs = nowMs,
                });
            }
        } else {
            cache.arrivals.clear();
        }
    } else {
        cache.arrivals.clear();
    }

    const auto t0 = std::chrono::steady_clock::now();
    if (cache.valid && sameParseOpt(cache.lastOpt, opt)) {
        const size_t knownPrefix = isAppend ? cache.lastSource.size() : std::wstring_view::npos;
        cache.doc = markdown::compileMarkdownIncremental(cache.doc, cache.lastSource, src, opt, knownPrefix);
    } else {
        cache.doc = markdown::compileMarkdown(src, opt);
    }
    const auto t1 = std::chrono::steady_clock::now();

    if (!isAppend) {
        cache.knownTopBlocks.clear();
        cache.enterAnimatedBlocks.clear();
        cache.hadBaseline = !src.empty() && !streaming;
    }
    for (const auto& blk : cache.doc.blocks) {
        const uint64_t slotKey = makeBlockSlotKey(*blk);
        const bool isNew = cache.knownTopBlocks.insert(slotKey).second;
        if (isNew && streaming && allowAnim && cache.hadBaseline &&
            blk->kind != markdown::MdBlock::Kind::Paragraph) {
            cache.enterAnimatedBlocks.insert(slotKey);
        }
    }
    if (!cache.doc.blocks.empty() || src.empty()) {
        cache.hadBaseline = true;
    }
    cache.activeCaretBlockId = resolveLastCaretBlockId(cache.doc.blocks);

    cache.lastSource.assign(src.begin(), src.end());
    cache.lastOpt = opt;
    cache.valid = true;
    cache.lastStats = MarkdownStats{
        .sourceLength = cache.doc.sourceLength,
        .topBlocks = cache.doc.blocks.size(),
        .totalBlocks = cache.doc.totalBlocks,
        .reusedBlocks = cache.doc.reusedBlocks,
        .compileMs = std::chrono::duration<double, std::milli>(t1 - t0).count(),
    };
    return true;
}

// ---------------- 富文本段落原语（支持跨段拖选 + 精确字符选区 + 行内真图 + 标签点击） ----------------

struct RichParaCache {
    uint64_t hash = 0;
    float width = -1.f;
    float fontSize = 0.f;
    int fontWeight = 400;
    bool enableLatex = true;
    bool enableInlineCodeHl = false;
    bool compact = false;
    bool proseCleanStyle = false;
    bool hasCodeLinkResolver = false;
    uint64_t codeLinkResolverKey = 0;
    uint64_t imageVersion = 0;
    uint64_t inlinesHash = 0;
    std::vector<markdown::MdInline> inlines;  // 仅在哈希变化时更新，避免已冻结段落每帧深拷贝
    markdown::InlineFlowLayout flow;
    bool caretPulsePending = false;

    std::wstring hoveredUrl;
    std::wstring hoveredTag;
    CursorShape hoveredCursor = CursorShape::Arrow;
};

struct RichParaVisual : VisualBase {
    uint64_t contentHash = 0;
    int docOrder = 0;
    FontSpec baseFont{};
    FontSpec monoFont{};
    float lineHeightScale = 1.65f;
    markdown::MdAlign align = markdown::MdAlign::None;
    bool enableLatex = true;
    bool enableInlineCodeHighlight = false;
    bool selectable = true;
    bool animate = false;
    bool showStreamingCaret = false;
    bool mutedText = false;
    bool compact = false;
    bool proseCleanStyle = false;
    bool fillWidth = false;
    std::wstring codeThemeLight;
    std::wstring codeThemeDark;
    const std::vector<markdown::ArrivalSpan>* arrivals = nullptr;
    markdown::InlineCodeHighlighter codeHighlighter;
    markdown::InlineImageResolver imageResolver;
    markdown::InlineCodeLinkResolver codeLinkResolver;
    uint64_t codeLinkResolverKey = 0;
    uint64_t imageVersion = 0;
    std::shared_ptr<RichParaCache> cache;
    std::shared_ptr<DocCache> docCache;
};

markdown::InlinePaintPalette buildInlinePalette(bool dark, bool mutedText, bool compact, bool proseCleanStyle,
                                                const CodeTheme& codeTheme) {
    markdown::InlinePaintPalette p;
    const Color primary = Tok::color(Tk::kColorPrimary);
    if (compact) {
        // 紧凑次级排版：统一使用三级灰（对齐原版 MarkdownText .compact），避免与主回复抢夺视觉层级
        const Color tertiary = Tok::color(Tk::kColorTextPlaceholder);
        p.text = tertiary;
        p.textMuted = tertiary;
        p.link = tertiary;
        p.linkHover = Tok::color(Tk::kColorTextSecondary);
        p.codeText = tertiary;
        p.codeBg = dark ? Color(0x14FFFFFFu) : Color(0x08000000u);
        p.codeBorder = Color(0u);
        p.markBg = dark ? Color(0x33FACC15u) : Color(0x55FEF08Au);
        p.markText = tertiary;
        p.kbdBg = dark ? Color(0xFF282C34u) : Color(0xFFF8F9FAu);
        p.kbdBorder = dark ? Color(0xFF3E4451u) : Color(0xFFDCE1E8u);
        p.kbdText = tertiary;
        p.selectionBg = primary.withAlpha(dark ? 0.36f : 0.22f);
        p.tagBg = dark ? Color(0x14FFFFFFu) : Color(0x08000000u);
        p.tagText = tertiary;
        p.tagBorder = Color(0u);
        p.tagHoverBg = dark ? Color(0x20FFFFFFu) : Color(0x0E000000u);
        p.tagHoverText = Tok::color(Tk::kColorTextSecondary);
        p.tokKeyword = tertiary;
        p.tokType = tertiary;
        p.tokString = tertiary;
        p.tokNumber = tertiary;
        p.tokComment = tertiary;
        p.tokFunction = tertiary;
        p.tokProperty = tertiary;
        p.tokPreproc = tertiary;
        return p;
    }
    p.text = mutedText ? Tok::color(Tk::kColorTextSecondary) : Tok::color(Tk::kColorTextPrimary);
    p.textMuted = Tok::color(Tk::kColorTextPlaceholder);
    p.link = primary;
    p.linkHover = dark ? primary.mix(Color(0xFFFFFFFFu), 0.24f) : primary.mix(Color(0xFF000000u), 0.18f);
    p.codeText = dark ? Color(0xFFE6EDF3u) : Color(0xFF24292Fu);
    if (proseCleanStyle) {
        p.codeBg = dark ? Tok::color(Tk::kColorBgCard).mix(Color(0xFFFFFFFFu), 0.08f)
                        : Tok::color(Tk::kColorBgPage);
        p.codeBorder = Tok::color(Tk::kColorBorderLight);
        p.codeRadius = 8.f;
        p.codeBorderWidth = 0.5f;
    } else {
        p.codeBg = dark ? Color(0x18FFFFFFu) : Color(0x0A000000u);
        p.codeBorder = Color(0u);
    }
    p.markBg = dark ? Color(0x55FACC15u) : Color(0x88FEF08Au);
    p.markText = p.text;
    p.kbdBg = dark ? Color(0xFF282C34u) : Color(0xFFF8F9FAu);
    p.kbdBorder = dark ? Color(0xFF3E4451u) : Color(0xFFDCE1E8u);
    p.kbdText = p.text;
    p.selectionBg = primary.withAlpha(dark ? 0.36f : 0.22f);
    p.tagBg = primary.withAlpha(dark ? 0.16f : 0.08f);
    p.tagText = dark ? primary.mix(Color(0xFFFFFFFFu), 0.36f) : primary.mix(Color(0xFF000000u), 0.18f);
    p.tagBorder = Color(0u);
    p.tagHoverBg = primary.withAlpha(dark ? 0.26f : 0.14f);
    p.tagHoverText = dark ? Color(0xFFFFFFFFu) : primary.mix(Color(0xFF000000u), 0.28f);
    p.tokKeyword = codeTheme.keyword;
    p.tokType = codeTheme.type;
    p.tokString = codeTheme.string;
    p.tokNumber = codeTheme.number;
    p.tokComment = codeTheme.comment;
    p.tokFunction = codeTheme.function;
    p.tokProperty = codeTheme.property;
    p.tokPreproc = codeTheme.preproc;
    return p;
}

const markdown::InlineFlowLayout& ensureFlow(const RichParaVisual& v, float availW) {
    const float normW = (isFinite(availW) && availW > 1.f) ? std::floor(availW) : kInfinity;
    auto& c = *v.cache;
    const bool hasResolver = static_cast<bool>(v.codeLinkResolver);
    const bool sameW = (!isFinite(normW) && !isFinite(c.width)) ||
                       (isFinite(normW) && isFinite(c.width) && std::fabs(c.width - normW) < 1.f);
    const bool singleLineFits = (c.flow.valid() && c.flow.lineCount <= 1 && isFinite(normW) &&
                                 c.flow.width <= normW + 0.5f && (!isFinite(c.width) || c.width >= normW - 0.5f));
    if (c.flow.valid() && c.hash == v.contentHash && (sameW || singleLineFits) &&
        std::fabs(c.fontSize - v.baseFont.size) < 0.05f && c.fontWeight == v.baseFont.weight &&
        c.enableLatex == v.enableLatex && c.enableInlineCodeHl == v.enableInlineCodeHighlight &&
        c.compact == v.compact && c.proseCleanStyle == v.proseCleanStyle &&
        c.hasCodeLinkResolver == hasResolver && c.codeLinkResolverKey == v.codeLinkResolverKey &&
        c.imageVersion == v.imageVersion) {
        return c.flow;
    }

    markdown::InlineLayoutOptions opt;
    opt.maxWidth = normW;
    opt.baseFont = v.baseFont;
    opt.monoFont = v.monoFont;
    opt.lineHeightScale = v.lineHeightScale;
    opt.enableLatex = v.enableLatex;
    opt.enableInlineCodeHighlight = v.enableInlineCodeHighlight;
    opt.shaper = shaperOrNull();
    opt.codeHighlighter = v.codeHighlighter;
    opt.imageResolver = v.imageResolver;
    opt.codeLinkResolver = v.codeLinkResolver;
    opt.boldWeight = v.proseCleanStyle ? 600 : 700;

    c.flow = markdown::layoutInlines(c.inlines, opt);
    c.hash = v.contentHash;
    c.width = normW;
    c.fontSize = v.baseFont.size;
    c.fontWeight = v.baseFont.weight;
    c.enableLatex = v.enableLatex;
    c.enableInlineCodeHl = v.enableInlineCodeHighlight;
    c.compact = v.compact;
    c.proseCleanStyle = v.proseCleanStyle;
    c.hasCodeLinkResolver = hasResolver;
    c.codeLinkResolverKey = v.codeLinkResolverKey;
    c.imageVersion = v.imageVersion;
    return c.flow;
}

Size measureRichPara(const void* raw, const Constraints& c) {
    const auto& v = *static_cast<const RichParaVisual*>(raw);
    const float availW = c.availableWidth(kInfinity);
    const auto& flow = ensureFlow(v, availW);
    // 声明 fillMaxWidth 时返回完整可用宽度，确保居中/右对齐生效且绘制期宽度与测量期严格一致，避免二次折行溢出
    const float w = (isFinite(c.maxW) && v.fillWidth)
                        ? c.maxW
                        : (isFinite(c.maxW) ? std::min(c.maxW, std::ceil(std::max(flow.width, 1.f)))
                                            : std::ceil(flow.width));
    return { w, std::max(flow.height, v.baseFont.size * 1.25f) };
}

Point alignedOriginOf(const RichParaVisual& v, const markdown::InlineFlowLayout& flow) {
    float x = v.content.x;
    if (v.align == markdown::MdAlign::Center && v.content.w > flow.width) {
        x += (v.content.w - flow.width) * 0.5f;
    } else if (v.align == markdown::MdAlign::Right && v.content.w > flow.width) {
        x += (v.content.w - flow.width);
    }
    return { x, v.content.y };
}

void drawRichPara(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const RichParaVisual*>(raw);
    TextShaper* ts = shaperOrNull();
    if (!ts) return;

    const float availW = v.content.w > 1.f ? v.content.w : kInfinity;
    const auto& flow = ensureFlow(v, availW);
    const Point origin = alignedOriginOf(v, flow);

    int selFrom = -1, selTo = -1;
    if (v.docCache) {
        v.docCache->sel.normalizedRangeFor(v.docOrder, static_cast<int>(flow.flatText.size()), &selFrom, &selTo);
    }

    bool needsNext = false;
    bool needsCaretPulse = false;
    markdown::InlinePaintState pst;
    pst.hoveredUrl = v.cache->hoveredUrl;
    pst.hoveredTag = v.cache->hoveredTag;
    pst.selFrom = selFrom;
    pst.selTo = selTo;
    pst.animate = v.animate;
    pst.nowMs = animationNowMs();
    pst.arrivals = v.arrivals;
    pst.needsNextFrame = &needsNext;
    pst.needsCaretPulse = &needsCaretPulse;
    pst.imageResolver = v.imageResolver;
    pst.showStreamingCaret = v.showStreamingCaret;
    pst.caretColor = Tok::color(Tk::kColorPrimary);
    if (v.content.w > 1.f) pst.caretMaxX = v.content.right();

    const bool dark = Theme::current().dark();
    const wchar_t* themeName = dark ? (v.codeThemeDark.empty() ? nullptr : v.codeThemeDark.c_str())
                                    : (v.codeThemeLight.empty() ? nullptr : v.codeThemeLight.c_str());
    const markdown::InlinePaintPalette palette =
        buildInlinePalette(dark, v.mutedText, v.compact, v.proseCleanStyle, FindCodeTheme(themeName));

    markdown::paintInlineFlow(canvas, *ts, flow, origin, palette, pst);
    if (needsNext) {
        requestPaintFrame();
    } else if (needsCaretPulse && v.cache && !v.cache->caretPulsePending) {
        // 纯呼吸光标按 ~30fps 节流并仅标脏当前段落局部矩形，避免退化为整窗重绘与卸载余波
        v.cache->caretPulsePending = true;
        std::weak_ptr<RichParaCache> weakCache = v.cache;
        const Rect dirtyRect = v.bounds;
        postDelayed(0.033, [weakCache, dirtyRect] {
            if (auto c = weakCache.lock()) {
                c->caretPulsePending = false;
                requestPaintRect(dirtyRect);
            }
        });
    }
}

// 跨段拖选定位：在文档级已注册段落中按窗口坐标查找最近落点
bool locateDocSelectionPoint(const DocSelection& sel, Point winPos, int* outOrder, int* outIdx) {
    TextShaper* ts = shaperOrNull();
    float bestDist = kInfinity;
    bool found = false;
    for (const auto& entry : sel.entries) {
        auto v = entry.vis.lock();
        auto c = entry.cache.lock();
        if (!v || !c || !c->flow.valid() || v->bounds.empty()) continue;
        const Rect& r = v->bounds;
        float dy = 0.f;
        if (winPos.y < r.y) dy = r.y - winPos.y;
        else if (winPos.y > r.bottom()) dy = winPos.y - r.bottom();
        float dx = 0.f;
        if (winPos.x < r.x) dx = r.x - winPos.x;
        else if (winPos.x > r.right()) dx = winPos.x - r.right();
        const float dist = dy * 4.f + dx;
        if (dist < bestDist) {
            const Point origin = alignedOriginOf(*v, c->flow);
            const Point local{ winPos.x - origin.x, winPos.y - origin.y };
            const auto hit = markdown::hitTestInlineFlow(c->flow, local, ts);
            if (hit.hit) {
                bestDist = dist;
                *outOrder = entry.order;
                *outIdx = hit.flatIndex;
                found = true;
            }
        }
    }
    return found;
}

std::wstring collectDocSelectionText(const DocSelection& sel) {
    if (!sel.active()) return {};
    std::wstring out;
    for (const auto& entry : sel.entries) {
        auto c = entry.cache.lock();
        if (!c || !c->flow.valid()) continue;
        int from = -1, to = -1;
        sel.normalizedRangeFor(entry.order, static_cast<int>(c->flow.flatText.size()), &from, &to);
        if (from < 0 || to <= from) continue;
        if (!out.empty()) out.push_back(L'\n');
        out.append(c->flow.flatText, static_cast<size_t>(from), static_cast<size_t>(to - from));
    }
    return out;
}

Rect collectDocSelectionBounds(const DocSelection& sel) {
    if (!sel.active()) return Rect{};
    bool has = false;
    float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
    for (const auto& entry : sel.entries) {
        auto v = entry.vis.lock();
        auto c = entry.cache.lock();
        if (!v || !c || !c->flow.valid()) continue;
        int from = -1, to = -1;
        sel.normalizedRangeFor(entry.order, static_cast<int>(c->flow.flatText.size()), &from, &to);
        if (from < 0 || to <= from) continue;
        const Point origin = alignedOriginOf(*v, c->flow);
        const std::vector<Rect> rects = markdown::inlineSelectionRects(c->flow, from, to, shaperOrNull());
        for (const Rect& lr : rects) {
            const Rect r{ origin.x + lr.x, origin.y + lr.y, lr.w, lr.h };
            if (r.empty()) continue;
            if (!has) {
                x0 = r.x; y0 = r.y; x1 = r.right(); y1 = r.bottom();
                has = true;
            } else {
                x0 = std::min(x0, r.x);
                y0 = std::min(y0, r.y);
                x1 = std::max(x1, r.right());
                y1 = std::max(y1, r.bottom());
            }
        }
    }
    return has ? Rect{ x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0) } : Rect{};
}

uint64_t hashInlineList(const std::vector<markdown::MdInline>& list) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(list.size());
    for (const auto& it : list) {
        mix(static_cast<uint64_t>(it.kind));
        mix(static_cast<uint64_t>(it.style));
        for (wchar_t c : it.text) mix(static_cast<uint64_t>(c));
        for (wchar_t c : it.url) mix(static_cast<uint64_t>(c));
    }
    return h;
}

void EmitRichParagraph(const std::vector<markdown::MdInline>& inlines, uint64_t contentHash,
                       const FontSpec& baseFont, float lineHeightScale, markdown::MdAlign align,
                       bool mutedText, const MarkdownProps& props, const std::shared_ptr<DocCache>& docCache,
                       const CodeTheme& codeTheme, const markdown::InlineCodeHighlighter& hl,
                       const markdown::InlineImageResolver& imgRes, Modifier m = {},
                       bool showStreamingCaret = false) {
    auto cache = UseMemo<std::shared_ptr<RichParaCache>>(1, [] { return std::make_shared<RichParaCache>(); });

    const int docOrder = static_cast<int>(docCache->sel.entries.size());

    const uint64_t resolvedHash = contentHash != 0 ? contentHash : hashInlineList(inlines);
    if (cache->inlinesHash != resolvedHash || (cache->inlines.empty() && !inlines.empty())) {
        cache->inlines = inlines;
        cache->inlinesHash = resolvedHash;
    }

    auto vis = std::make_shared<RichParaVisual>();
    vis->contentHash = resolvedHash;
    vis->docOrder = docOrder;
    vis->baseFont = baseFont;
    vis->monoFont = Tok::font(Tk::kFontMono);
    vis->monoFont.size = props.compact ? baseFont.size : std::max(10.f, baseFont.size * 0.88f);
    vis->lineHeightScale = lineHeightScale;
    vis->align = align;
    vis->enableLatex = props.enableLatex;
    vis->enableInlineCodeHighlight = !props.compact && props.enableInlineCodeHighlight;
    vis->selectable = props.selectable;
    vis->animate = props.enableAnimate && !isReducedMotion();
    vis->showStreamingCaret = showStreamingCaret && !isReducedMotion();
    vis->mutedText = mutedText;
    vis->compact = props.compact;
    vis->proseCleanStyle = props.proseCleanStyle;
    vis->fillWidth = (m.set & kModFillWidth) != 0;
    if (props.codeThemeLight && *props.codeThemeLight) vis->codeThemeLight = props.codeThemeLight;
    if (props.codeThemeDark && *props.codeThemeDark) vis->codeThemeDark = props.codeThemeDark;
    vis->arrivals = props.enableAnimate ? &docCache->arrivals : nullptr;
    (void)codeTheme;
    if (vis->enableInlineCodeHighlight) {
        vis->codeHighlighter = hl;
    }
    vis->imageResolver = imgRes;
    vis->imageVersion = props.imageVersion;
    if (!props.streaming && props.inlineCodeLinkResolver) {
        vis->codeLinkResolver = props.inlineCodeLinkResolver;
        vis->codeLinkResolverKey = props.inlineCodeResolverKey;
    }
    vis->cache = cache;
    vis->docCache = docCache;

    docCache->sel.entries.push_back(DocSelectionEntry{ docOrder, vis, cache });

    auto onLink = props.onLinkClick;
    auto onLinkCtx = props.onLinkContextMenu;
    auto onTag = props.onHtmlTagClick;
    auto onSelChange = props.onSelectionChange;
    const bool sanitize = props.sanitize;
    const bool selectable = props.selectable;
    const bool customCursor = (m.set & kModCursor) != 0;
    std::weak_ptr<RichParaVisual> weakVis = vis;

    EmitSpec spec;
    spec.kind = ComponentKind::Markdown;
    spec.visual = vis;
    spec.measure = measureRichPara;
    spec.draw = drawRichPara;
    spec.hitTestable = true;
    spec.focusable = selectable;
    spec.customFocusRing = true;
    spec.onEvent = [cache, docCache, weakVis, docOrder, onLink, onLinkCtx, onTag, onSelChange, sanitize, selectable,
                    customCursor](Event& e) -> bool {
        auto v = weakVis.lock();
        if (!v || !cache->flow.valid()) return false;
        const Point origin = alignedOriginOf(*v, cache->flow);
        // 统一转为与 v->content 同坐标系的布局坐标，避免 DockSpace translate 祖先导致链接与拖选偏移
        const Point absPos = e.layoutPos();
        const Point local{ absPos.x - origin.x, absPos.y - origin.y };

        // 按命中区域动态切换指针：链接/可点击标签用 Hand，实际文本用 IBeam，空白区回落默认 Arrow
        auto updateHoverAndCursor = [&](const markdown::InlineHitResult& hit) {
            const std::wstring nextUrl = hit.isLink ? hit.url : std::wstring{};
            const std::wstring nextTag = (hit.isHtmlTag && onTag) ? hit.tagName : std::wstring{};
            CursorShape nextCursor = CursorShape::Arrow;
            if (docCache->sel.selecting) {
                nextCursor = CursorShape::IBeam;
            } else if (!nextUrl.empty() || !nextTag.empty()) {
                nextCursor = CursorShape::Hand;
            } else if (selectable && hit.onItem && !hit.isImage) {
                nextCursor = CursorShape::IBeam;
            }
            cache->hoveredCursor = nextCursor;
            if (!customCursor) {
                if (Window* win = currentWindow()) win->setCursor(nextCursor);
            }
            if (nextUrl != cache->hoveredUrl || nextTag != cache->hoveredTag) {
                cache->hoveredUrl = nextUrl;
                cache->hoveredTag = nextTag;
                requestPaintFrame();
            }
        };

        switch (e.type) {
            case EventType::PointerEnter: {
                const auto hit = markdown::hitTestInlineFlow(cache->flow, local, shaperOrNull());
                updateHoverAndCursor(hit);
                return false;
            }
            case EventType::PointerMove: {
                if (docCache->sel.selecting) {
                    cache->hoveredCursor = CursorShape::IBeam;
                    if (!customCursor) {
                        if (Window* win = currentWindow()) win->setCursor(CursorShape::IBeam);
                    }
                    int nextOrder = docOrder, nextIdx = 0;
                    if (locateDocSelectionPoint(docCache->sel, absPos, &nextOrder, &nextIdx)) {
                        if (nextOrder != docCache->sel.toOrder || nextIdx != docCache->sel.toIdx) {
                            docCache->sel.toOrder = nextOrder;
                            docCache->sel.toIdx = nextIdx;
                            requestRedraw();
                        }
                    }
                    return true;
                }
                const auto hit = markdown::hitTestInlineFlow(cache->flow, local, shaperOrNull());
                updateHoverAndCursor(hit);
                return false;
            }
            case EventType::PointerLeave: {
                cache->hoveredCursor = CursorShape::Arrow;
                if (!cache->hoveredUrl.empty() || !cache->hoveredTag.empty()) {
                    cache->hoveredUrl.clear();
                    cache->hoveredTag.clear();
                    requestPaintFrame();
                }
                return false;
            }
            case EventType::PointerDown: {
                if (e.button == 1 && onLinkCtx) {
                    const auto hit = markdown::hitTestInlineFlow(cache->flow, local, shaperOrNull());
                    if (hit.isLink && !hit.url.empty()) {
                        onLinkCtx(hit.url, e.windowPos);
                        e.stop();
                        return true;
                    }
                    return false;
                }
                if (e.button != 0) return false;
                const auto hit = markdown::hitTestInlineFlow(cache->flow, local, shaperOrNull());
                if (hit.isLink && !hit.url.empty()) {
                    const std::wstring url = hit.url;
                    if (onLink) {
                        onLink(url);
                    } else if (!sanitize || markdown::isSafeUrl(url)) {
                        if (Platform* p = platformOrNull()) p->openUrl(url);
                    }
                    e.stop();
                    return true;
                }
                if (hit.isHtmlTag && onTag) {
                    onTag(hit.tagName, hit.title);
                    e.stop();
                    return true;
                }
                if (selectable && hit.hit) {
                    docCache->sel.selecting = true;
                    docCache->sel.fromOrder = docOrder;
                    docCache->sel.fromIdx = hit.flatIndex;
                    docCache->sel.toOrder = docOrder;
                    docCache->sel.toIdx = hit.flatIndex;
                    cache->hoveredCursor = CursorShape::IBeam;
                    if (!customCursor) {
                        if (Window* win = currentWindow()) win->setCursor(CursorShape::IBeam);
                    }
                    requestRedraw();
                    e.stop();
                    return true;
                }
                return false;
            }
            case EventType::PointerUp: {
                if (docCache->sel.selecting) {
                    docCache->sel.selecting = false;
                    if (!docCache->sel.active()) {
                        docCache->sel.clear();
                        requestRedraw();
                        if (onSelChange) onSelChange(L"", Rect{});
                    } else if (onSelChange) {
                        const std::wstring picked = collectDocSelectionText(docCache->sel);
                        const Rect selBox = collectDocSelectionBounds(docCache->sel);
                        onSelChange(picked, selBox);
                    }
                    const auto hit = markdown::hitTestInlineFlow(cache->flow, local, shaperOrNull());
                    updateHoverAndCursor(hit);
                    e.stop();
                    return true;
                }
                return false;
            }
            case EventType::KeyDown: {
                if (e.ctrl && (e.vk == Key::kC || e.vk == 'C') && docCache->sel.active()) {
                    const std::wstring copied = collectDocSelectionText(docCache->sel);
                    if (!copied.empty()) {
                        if (Platform* p = platformOrNull()) p->setClipboardText(copied);
                        e.stop();
                        return true;
                    }
                }
                if (e.ctrl && (e.vk == Key::kA || e.vk == 'A') && selectable && !docCache->sel.entries.empty()) {
                    docCache->sel.fromOrder = 0;
                    docCache->sel.fromIdx = 0;
                    const auto& last = docCache->sel.entries.back();
                    docCache->sel.toOrder = last.order;
                    if (auto lc = last.cache.lock()) {
                        docCache->sel.toIdx = static_cast<int>(lc->flow.flatText.size());
                    }
                    requestRedraw();
                    if (onSelChange) {
                        const std::wstring picked = collectDocSelectionText(docCache->sel);
                        const Rect selBox = collectDocSelectionBounds(docCache->sel);
                        onSelChange(picked, selBox);
                    }
                    e.stop();
                    return true;
                }
                return false;
            }
            case EventType::FocusOut: {
                if (docCache->sel.active() || docCache->sel.selecting) {
                    docCache->sel.clear();
                    requestRedraw();
                    if (onSelChange) onSelChange(L"", Rect{});
                }
                return false;
            }
            default:
                return false;
        }
    };

    if (!customCursor && cache->hoveredCursor != CursorShape::Arrow) {
        m.cursorShape(cache->hoveredCursor);
    }
    Emit(spec, std::move(m));
}

// ---------------- Mermaid 交互外壳（预览/代码切换 + 无损 SVG 导出 + 全屏 + 100ms 流式节流） ----------------

void EmitMermaidBlock(const markdown::MdBlock& block, const MarkdownProps& props, const MarkdownLocale& loc,
                      const std::shared_ptr<DocCache>& docCache) {
    auto showCode = UseState<bool>(false);
    auto copied = UseState<bool>(false);
    auto fullscreen = UseState<bool>(false);

    const bool dark = Theme::current().dark();
    const Color border = Tok::color(Tk::kColorBorderLight);
    const Color headerBg = dark ? Color(0xFF242426u) : Color(0xFFF6F8FAu);
    const Color cardBg = Tok::color(Tk::kColorBgCard);
    const float rad = Tok::number(Tk::kRadiusLg);

    // P0-3: 按 (stableId, contentHash) 缓存探测结果 + 100ms 节流，消除流式期间每帧重复编译
    std::wstring displayCode = block.code;
    bool showLoadingState = false;
#if defined(EL_HAS_MERMAID)
    auto& probe = docCache->mermaidProbes[block.stableId];
    if (props.streaming || !block.closed) {
        const double nowMs = animationNowMs();
        const bool codeChanged = (probe.codeHash != block.contentHash);
        const bool throttleReady = (nowMs - probe.lastProbeMs) >= 100.0 || block.closed;
        if (codeChanged && throttleReady) {
            mermaid::CompileOptions opt;
            opt.shaper = shaperOrNull();
            auto res = mermaid::compileDiagram(block.code, opt);
            probe.codeHash = block.contentHash;
            probe.lastProbeMs = nowMs;
            probe.lastOk = res.ok;
            probe.pendingTick = false;
            if (res.ok) probe.lastValidCode = block.code;
        } else if (codeChanged && !probe.pendingTick) {
            probe.pendingTick = true;
            postDelayed(0.11, [docCache, id = block.stableId] {
                auto it = docCache->mermaidProbes.find(id);
                if (it != docCache->mermaidProbes.end()) {
                    it->second.pendingTick = false;
                    requestCompose();
                }
            });
        }
        if (probe.lastOk && !probe.lastValidCode.empty()) {
            displayCode = probe.lastValidCode;
        } else if (!probe.lastValidCode.empty()) {
            displayCode = probe.lastValidCode;
        } else {
            showLoadingState = true;
        }
    } else {
        probe.codeHash = block.contentHash;
        probe.lastOk = true;
        probe.lastValidCode = block.code;
    }
#endif

    const std::wstring rawCode = block.code;
    const wchar_t* codeThemeName = dark ? props.codeThemeDark : props.codeThemeLight;
    auto onExportCb = props.onMermaidExport;

    Column(Mod().fillMaxWidth().background(cardBg).border(border, 1.f).radius(rad).clipContent(true), [&] {
        Row(Mod().fillMaxWidth()
                .padding(12.f, 6.f)
                .background(headerBg)
                .alignItems(Align::Center)
                .justifyContent(Justify::SpaceBetween),
            [&] {
                Row(Mod().padding(2.f).gapSize(2.f).radius(6.f)
                        .background(dark ? Color(0x18FFFFFFu) : Color(0x10000000u)),
                    [&] {
                        auto segBtn = [&](const std::wstring& label, bool active, std::function<void()> onTap) {
                            const Color bg = active ? (dark ? Color(0xFF343740u) : Color(0xFFFFFFFFu)) : Color(0u);
                            FontSpec sf = Tok::font(Tk::kFontBase);
                            sf.size = 12.f;
                            sf.weight = active ? 600 : 400;
                            Box(Mod().padding(10.f, 4.f).radius(4.f).background(bg).cursorShape(CursorShape::Hand),
                                makeClickHandler(std::move(onTap)), [&] {
                                    Text(TextProps{ .content = label,
                                                    .color = active ? Tk::kColorTextPrimary : Tk::kColorTextSecondary,
                                                    .fontSpec = &sf },
                                         Mod().padding(0.f));
                                });
                        };
                        segBtn(loc.mermaidPreview, !showCode.get(), [showCode] { showCode.set(false); });
                        segBtn(loc.mermaidCode, showCode.get(), [showCode] { showCode.set(true); });
                    });

                Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                    if (props.mermaidActions) {
                        for (const auto& act : *props.mermaidActions) {
                            auto fn = act.onClick;
                            Button(ButtonProps{
                                .label = act.label.empty() ? act.key : act.label,
                                .size = ControlSize::Sm,
                                .disabled = act.disabled,
                                .onClick = [fn, rawCode, showCode] {
                                    if (fn) fn(rawCode, showCode.peek());
                                },
                            });
                        }
                    }
                    Button(ButtonProps{
                        .label = copied.get() ? loc.codeCopied : loc.codeCopy,
                        .size = ControlSize::Sm,
                        .onClick = [rawCode, copied] {
                            if (Platform* p = platformOrNull()) p->setClipboardText(rawCode);
                            copied.set(true);
                            postDelayed(1.6, [copied] {
                                if (copied.valid() && copied.peek()) copied.set(false);
                            });
                        },
                    });
                    if (!showCode.get()) {
#if defined(EL_HAS_MERMAID)
                        Button(ButtonProps{
                            .label = loc.mermaidExport,
                            .size = ControlSize::Sm,
                            .onClick = [displayCode, rawCode, dark, onExportCb] {
                                TextShaper* ts = shaperOrNull();
                                if (!ts) return;
                                mermaid::CompileOptions opt;
                                opt.shaper = ts;
                                opt.uiFont = Tok::font(Tk::kFontBase);
                                auto compiled = mermaid::compileDiagram(displayCode, opt);
                                if (!compiled.ok || mermaid::isChartBridgeType(compiled.type)) return;
                                const std::string svgUtf8 =
                                    mermaid::exportDiagramSvg(compiled, *ts, mermaid::defaultPalette(dark));
                                if (svgUtf8.empty()) return;
                                if (onExportCb) {
                                    onExportCb(el::detail::utf8ToWide(svgUtf8), rawCode);
                                    return;
                                }
                                auto paths = showFileDialog(FileDialogOptions{
                                    .mode = FileDialogMode::SaveFile,
                                    .filters = { { L"SVG 矢量图 (*.svg)", L".svg" } },
                                    .title = L"导出 Mermaid 矢量图 (SVG)",
                                    .defaultName = L"mermaid-diagram.svg",
                                });
                                if (!paths.empty()) {
                                    std::ofstream ofs(el::detail::pathFromWide(paths[0]), std::ios::binary);
                                    if (ofs) ofs.write(svgUtf8.data(), static_cast<std::streamsize>(svgUtf8.size()));
                                }
                            },
                        });
#endif
                        Button(ButtonProps{
                            .label = loc.mermaidFullscreen,
                            .size = ControlSize::Sm,
                            .onClick = [fullscreen] { fullscreen.set(true); },
                        });
                    }
                });
            });

        Box(Mod().fillMaxWidth().fixedHeight(1.f).background(border));

        if (showCode.get()) {
            CodeBlock(CodeBlockProps{
                          .code = block.code,
                          .language = L"text",
                          .theme = codeThemeName,
                          .showLineNumbers = props.enableCodeLineNumber,
                          .fontSize = std::max(12.f, props.fontSize - 1.f),
                          .lineHeight = std::max(18.f, props.fontSize * 1.38f),
                          .framed = false,
                          .showHeader = false,
                          .showCopy = false,
                          .enableHighlight = props.enableCodeHighlight,
                          .lineNumberStart = props.codeLineNumberStart,
                          .maxHeight = props.codeMaxHeight,
                      },
                      Mod().fillMaxWidth());
        } else if (showLoadingState) {
            Row(Mod().fillMaxWidth()
                    .fixedHeight(140.f)
                    .alignItems(Align::Center)
                    .justifyContent(Justify::Center),
                [&] {
                    Text(TextProps{ .content = loc.mermaidLoading, .color = Tk::kColorTextSecondary });
                });
        } else {
#if defined(EL_HAS_MERMAID)
            Mermaid(MermaidProps{
                        .code = displayCode,
                        .framed = false,
                        .interactive = true,
                        .ctrlWheelZoom = props.mermaidCtrlWheelZoom,
                        .fitToView = true,
                        .showToolbar = true,
                        .showErrorDetail = !props.streaming,
                    },
                    Mod().fillMaxWidth().fixedHeight(props.mermaidHeight));
#else
            CodeBlock(CodeBlockProps{ .code = block.code, .language = L"text", .framed = false }, Mod().fillMaxWidth());
#endif
        }
    });

    Dialog(DialogProps{
               .title = loc.mermaidPreview,
               .width = 960.f,
               .onClose = [fullscreen] { fullscreen.set(false); },
               .closeOnClickModal = true,
               .destroyOnClose = true,
           },
           [&] {
#if defined(EL_HAS_MERMAID)
               Mermaid(MermaidProps{
                           .code = displayCode,
                           .framed = true,
                           .interactive = true,
                           .ctrlWheelZoom = false,
                           .fitToView = true,
                           .showToolbar = true,
                       },
                       Mod().fillMaxWidth().fixedHeight(560.f));
#endif
           },
           fullscreen.get(),
           [fullscreen, loc] {
               Button(ButtonProps{
                   .label = loc.closeFullscreen,
                   .type = ButtonType::Primary,
                   .onClick = [fullscreen] { fullscreen.set(false); },
               });
           });
}

// ---------------- 递归块级渲染 ----------------

void EmitBlock(const markdown::MdBlock& block, const MarkdownProps& props, const MarkdownLocale& loc,
               const std::shared_ptr<DocCache>& docCache, const CodeTheme& codeTheme,
               const markdown::InlineCodeHighlighter& hl, const markdown::InlineImageResolver& imgRes,
               float stickyTopY, int listDepth, bool inQuote);

void EmitBlockList(const std::vector<std::shared_ptr<const markdown::MdBlock>>& blocks, const MarkdownProps& props,
                   const MarkdownLocale& loc, const std::shared_ptr<DocCache>& docCache, const CodeTheme& codeTheme,
                   const markdown::InlineCodeHighlighter& hl, const markdown::InlineImageResolver& imgRes,
                   float stickyTopY, int listDepth, bool inQuote, float gap) {
    Column(Mod().fillMaxWidth().gapSize(gap), [&] {
        for (const auto& b : blocks) {
            Key(makeBlockSlotKey(*b), [&] {
                EmitBlock(*b, props, loc, docCache, codeTheme, hl, imgRes, stickyTopY, listDepth, inQuote);
            });
        }
    });
}

struct TableCellExtent {
    float prefW = 0.f;  // 单行自然宽度（含单元格水平内边距）
    float minW = 0.f;   // 最小可读宽度（照顾短表头与不可拆原子片段）
};

struct TableFrameVisual : VisualBase {
    Color borderColor{ 0u };
    float radius = 6.f;
    State<float> viewportW;
};

void layoutTableFrame(const VisualBase& raw, Size size) {
    const auto& v = static_cast<const TableFrameVisual&>(raw);
    if (size.w > 1.f && v.viewportW.valid() && std::fabs(v.viewportW.peek() - size.w) > 0.5f) {
        v.viewportW.set(size.w);
    }
}

void drawTableFrameBorder(const void* raw, Canvas& canvas) {
    const auto& v = *static_cast<const TableFrameVisual*>(raw);
    if (v.borderColor.a() == 0 || v.bounds.empty()) return;
    canvas.strokeRoundRect(v.bounds, v.radius, v.borderColor, 1.f);
}

// 估算单元格自然宽与最小可读宽（用于按真实容器宽度分配列宽与按需启用横向滚动）
TableCellExtent estimateCellExtent(const std::vector<markdown::MdInline>& cell, float fontSize, bool isHeader,
                                   float cellPadH) {
    const float kCellPadH = cellPadH;
    const float scale = isHeader ? 1.06f : 1.0f;
    float pref = 0.f;
    float maxAtom = 0.f;

    auto measureTextApprox = [&](std::wstring_view s, float fz) -> float {
        float w = 0.f;
        for (size_t i = 0; i < s.size(); ++i) {
            const uint32_t cp = static_cast<uint32_t>(s[i]);
            if (sizeof(wchar_t) == 2 && cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < s.size()) {
                w += fz * 1.12f;
                ++i;
            } else if (cp >= 0x2E80u || (cp >= 0x2600u && cp <= 0x27BFu)) {
                w += fz * 1.04f;
            } else {
                w += fz * 0.58f;
            }
        }
        return w;
    };

    for (const auto& inl : cell) {
        if (inl.kind == markdown::MdInline::Kind::Math) {
            const float mw = std::clamp(static_cast<float>(inl.text.size()) * fontSize * 0.52f + 28.f, 44.f, 260.f);
            pref += mw;
            maxAtom = std::max(maxAtom, std::min(mw, 220.f));
        } else if (inl.kind == markdown::MdInline::Kind::Code || (inl.style & markdown::kStyleCode) != 0) {
            const float cw = measureTextApprox(inl.text, fontSize * 0.90f) + 14.f;
            pref += cw;
            maxAtom = std::max(maxAtom, std::min(cw, 200.f));
        } else if (inl.kind == markdown::MdInline::Kind::HtmlTag || (inl.style & markdown::kStyleKbd) != 0) {
            const float tw = measureTextApprox(inl.text, fontSize * 0.88f) + 14.f;
            pref += tw;
            maxAtom = std::max(maxAtom, std::min(tw, 160.f));
        } else {
            const float tw = measureTextApprox(inl.text, fontSize * scale);
            pref += tw;
            // 扫描最长连续非空白 ASCII 词段，避免窄列下英文单词被过早拆碎
            float curWord = 0.f;
            for (size_t i = 0; i < inl.text.size(); ++i) {
                const uint32_t cp = static_cast<uint32_t>(inl.text[i]);
                if (cp == L' ' || cp == L'\t' || cp >= 0x2E80u) {
                    maxAtom = std::max(maxAtom, std::min(curWord, 128.f));
                    curWord = 0.f;
                } else {
                    curWord += fontSize * scale * 0.58f;
                }
            }
            maxAtom = std::max(maxAtom, std::min(curWord, 128.f));
        }
    }

    TableCellExtent ext;
    ext.prefW = std::ceil(pref + kCellPadH);
    const float headerFloor = isHeader ? std::min(ext.prefW, 148.f) : 0.f;
    ext.minW = std::ceil(std::max({ 72.f, maxAtom + kCellPadH, headerFloor }));
    return ext;
}

struct TableColCache {
    uint64_t hash = 0;
    size_t cols = 0;
    float tableFs = 0.f;
    float cellPadH = 0.f;
    std::vector<float> colMin;
    std::vector<float> colPref;
    float sumMin = 0.f;
    float sumPref = 0.f;
};

void EmitTableBlock(const markdown::MdBlock& block, const MarkdownProps& props,
                    const std::shared_ptr<DocCache>& docCache, const CodeTheme& codeTheme,
                    const markdown::InlineCodeHighlighter& hl, const markdown::InlineImageResolver& imgRes) {
    const size_t cols = block.tableAligns.size();
    if (cols == 0) return;

    auto viewportW = UseState<float>(0.f);
    auto colCache = UseMemo<std::shared_ptr<TableColCache>>(2, [] { return std::make_shared<TableColCache>(); });

    const bool cleanTable = props.proseCleanStyle && !props.compact;
    const float cellPadX = props.compact ? 8.f : (cleanTable ? 16.f : 12.f);
    const float cellPadY = props.compact ? 4.f : (cleanTable ? 10.f : 9.f);
    const float cellPadH = cellPadX * 2.f;

    // 表格采用次级字号（compact 模式保持同字号），列宽估算与实际绘制统一使用 tableFs
    const float tableFs = props.compact
                              ? props.fontSize
                              : ((props.fontSize <= 14.f) ? std::max(10.f, props.fontSize - 1.f)
                                                          : std::max(12.f, props.fontSize - 2.f));

    // 按内容哈希与排版参数缓存列宽估算，避免已冻结表格每帧重扫 32 行单元格
    if (colCache->hash != block.contentHash || colCache->cols != cols ||
        std::fabs(colCache->tableFs - tableFs) > 0.05f || std::fabs(colCache->cellPadH - cellPadH) > 0.05f) {
        colCache->colMin.assign(cols, 72.f);
        colCache->colPref.assign(cols, 72.f);
        for (size_t c = 0; c < cols; ++c) {
            if (c < block.tableHeader.size()) {
                const TableCellExtent ext = estimateCellExtent(block.tableHeader[c], tableFs, true, cellPadH);
                colCache->colMin[c] = std::max(colCache->colMin[c], ext.minW);
                colCache->colPref[c] = std::max(colCache->colPref[c], ext.prefW);
            }
        }
        const size_t sampleRows = std::min<size_t>(block.tableRows.size(), 32);
        for (size_t r = 0; r < sampleRows; ++r) {
            for (size_t c = 0; c < cols && c < block.tableRows[r].size(); ++c) {
                const TableCellExtent ext = estimateCellExtent(block.tableRows[r][c], tableFs, false, cellPadH);
                colCache->colMin[c] = std::max(colCache->colMin[c], ext.minW);
                colCache->colPref[c] = std::max(colCache->colPref[c], ext.prefW);
            }
        }

        float sMin = 0.f;
        float sPref = 0.f;
        for (size_t c = 0; c < cols; ++c) {
            colCache->colPref[c] = std::clamp(colCache->colPref[c], colCache->colMin[c], 440.f);
            sMin += colCache->colMin[c];
            sPref += colCache->colPref[c];
        }
        colCache->sumMin = sMin;
        colCache->sumPref = sPref;
        colCache->hash = block.contentHash;
        colCache->cols = cols;
        colCache->tableFs = tableFs;
        colCache->cellPadH = cellPadH;
    }

    const auto& colMin = colCache->colMin;
    const auto& colPref = colCache->colPref;
    const float sumMin = colCache->sumMin;
    const float sumPref = colCache->sumPref;

    const float dividerTotal = cleanTable ? 0.f : static_cast<float>(cols > 1 ? cols - 1 : 0);
    const float minTableW = std::ceil(sumMin) + dividerTotal;
    const float availW = viewportW.get();
    const bool needScroll = (availW > 1.f) ? (minTableW > availW + 0.5f) : (minTableW > 740.f);
    const float targetTableW = needScroll ? minTableW : (availW > 1.f ? std::floor(availW) : minTableW);

    // 将目标总宽（扣除垂直边框后）按整数像素精确分配到各列，杜绝亚像素缝隙与末列被裁
    const float targetCellsW = std::max(static_cast<float>(cols) * 40.f, targetTableW - dividerTotal);
    std::vector<float> colW(cols, 72.f);
    if (needScroll || targetCellsW <= sumMin + 0.5f) {
        for (size_t c = 0; c < cols; ++c) colW[c] = std::floor(colMin[c]);
    } else {
        const float extra = targetCellsW - sumMin;
        const float prefNeed = std::max(0.f, sumPref - sumMin);
        for (size_t c = 0; c < cols; ++c) {
            float w = colMin[c];
            if (prefNeed > 0.5f) {
                const float growRoom = colPref[c] - colMin[c];
                const float take = std::min(extra, prefNeed);
                w += take * (growRoom / prefNeed);
            }
            if (extra > prefNeed && sumPref > 0.5f) {
                w += (extra - prefNeed) * (colPref[c] / sumPref);
            }
            colW[c] = std::floor(w);
        }
    }
    float assignedSum = 0.f;
    size_t widestCol = 0;
    for (size_t c = 0; c < cols; ++c) {
        assignedSum += colW[c];
        if (colW[c] >= colW[widestCol]) widestCol = c;
    }
    const float rem = std::round(targetCellsW - assignedSum);
    if (rem > 0.f) colW[widestCol] += rem;
    const float exactTableW = assignedSum + std::max(0.f, rem) + dividerTotal;

    const bool dark = Theme::current().dark();
    const Color outerBorder = Tok::color(Tk::kColorBorderBase);
    const Color innerBorder = dark ? Tok::color(Tk::kColorBorderBase)
                                   : Tok::color(Tk::kColorBorderBase).mix(Tok::color(Tk::kColorBorderLight), 0.35f);
    const Color headerBg = cleanTable ? Color(0u) : (dark ? Color(0xFF1F232Bu) : Color(0xFFF6F8FAu));
    const Color stripeBg = cleanTable ? Color(0u) : (dark ? Color(0x0BFFFFFFu) : Color(0x05000000u));
    const Color cardBg = cleanTable ? Color(0u) : Tok::color(Tk::kColorBgCard);

    FontSpec headFont = Tok::font(Tk::kFontBase);
    headFont.size = tableFs;
    headFont.weight = cleanTable ? 500 : 600;

    FontSpec bodyFont = Tok::font(Tk::kFontBase);
    bodyFont.size = tableFs;
    bodyFont.weight = 400;

    auto frameVis = std::make_shared<TableFrameVisual>();
    frameVis->borderColor = cleanTable ? Color(0u) : outerBorder;
    frameVis->radius = cleanTable ? 0.f : 6.f;
    frameVis->viewportW = viewportW;

    // 外层卡片负责探测真实视口宽，并在所有子项与滚动条绘制完后通过 drawOver 描绘外框，避免表头/斑马底色盖住边框
    EmitSpec frameSpec;
    frameSpec.kind = ComponentKind::Box;
    frameSpec.layout = LayoutKind::Column;
    frameSpec.visual = frameVis;
    frameSpec.onLayout = layoutTableFrame;
    if (!cleanTable) frameSpec.drawOver = drawTableFrameBorder;
    frameSpec.hitTestable = true;

    const float rowRuleH = cleanTable ? 0.5f : 1.f;
    Modifier frameMod = Mod().fillMaxWidth();
    if (!cleanTable) frameMod.background(cardBg).radius(6.f).clipContent(true);
    Emit(frameSpec, std::move(frameMod), [&] {
        // 恒定挂接水平 Scroll：内容未超宽时自动无滚动条且滚轮直通外层；超宽或窗口缩窄时无缝启用横向滚动且不丢失单元格缓存
        Scroll(ScrollProps{ .axis = Orientation::Horizontal, .showBar = true }, Mod().fillMaxWidth(), [&] {
            Column(Mod().fixedWidth(exactTableW), [&] {
                Row(Mod().fillMaxWidth().alignItems(Align::Stretch).background(headerBg), [&] {
                    for (size_t c = 0; c < cols; ++c) {
                        Key(c, [&] {
                            if (!cleanTable && c > 0) Box(Mod().fixedWidth(1.f).fillMaxHeight().background(innerBorder));
                            Box(Mod().fixedWidth(colW[c])
                                    .padding(cellPadX, cellPadY)
                                    .justifyContent(Justify::Center)
                                    .clipContent(true),
                                [&] {
                                    if (c < block.tableHeader.size()) {
                                        EmitRichParagraph(block.tableHeader[c], 0, headFont, 1.45f, block.tableAligns[c],
                                                          false, props, docCache, codeTheme, hl, imgRes,
                                                          Mod().fillMaxWidth());
                                    }
                                });
                        });
                    }
                });

                const size_t rowCount = block.tableRows.size();
                for (size_t r = 0; r < rowCount; ++r) {
                    Key(r + 1, [&] {
                        const Color sepColor = (r == 0) ? outerBorder : (cleanTable ? Tok::color(Tk::kColorBorderLight) : innerBorder);
                        Box(Mod().fillMaxWidth().fixedHeight(rowRuleH).background(sepColor));
                        const Color rowBg = (!cleanTable && (r % 2 == 1)) ? stripeBg : Color(0u);
                        // 开启横向滚动时为末行预留 6px 底距，防止底边半透明滚动条滑块压住末行文字
                        const float padBottom = (needScroll && r + 1 == rowCount) ? (cellPadY + 6.f) : cellPadY;
                        Row(Mod().fillMaxWidth().alignItems(Align::Stretch).background(rowBg), [&] {
                            for (size_t c = 0; c < cols; ++c) {
                                Key(c, [&] {
                                    if (!cleanTable && c > 0) Box(Mod().fixedWidth(1.f).fillMaxHeight().background(innerBorder));
                                    Box(Mod().fixedWidth(colW[c])
                                            .padding(cellPadX, cellPadY, cellPadX, padBottom)
                                            .justifyContent(Justify::Center)
                                            .clipContent(true),
                                        [&] {
                                            if (c < block.tableRows[r].size()) {
                                                EmitRichParagraph(block.tableRows[r][c], 0, bodyFont, 1.5f,
                                                                  block.tableAligns[c], false, props, docCache, codeTheme, hl,
                                                                  imgRes, Mod().fillMaxWidth());
                                            }
                                        });
                                });
                            }
                        });
                    });
                }
            });
        });
    });
}

void EmitTaskIcon(bool checked) {
    PaintBox(PaintBoxProps{
        .measure = [](const Constraints&) { return Size{ 16.f, 16.f }; },
        .paint = [checked](Canvas& c, const Rect& r) {
            const Color primary = Tok::color(Tk::kColorPrimary);
            const Color border = checked ? primary : Tok::color(Tk::kColorBorderBase);
            const Rect box{ r.x + 1.f, r.y + 1.f, 14.f, 14.f };
            if (checked) {
                c.fillRoundRect(box, 3.5f, primary);
                Path p;
                p.moveTo(box.x + 3.2f, box.y + 7.2f);
                p.lineTo(box.x + 6.0f, box.y + 10.0f);
                p.lineTo(box.x + 10.8f, box.y + 4.4f);
                c.strokePath(p, Color(0xFFFFFFFFu), 1.8f);
            } else {
                c.strokeRoundRect(box, 3.5f, border, 1.2f);
            }
        },
    });
}

void EmitBulletIcon(int depth, bool compact) {
    PaintBox(PaintBoxProps{
        .measure = [](const Constraints&) { return Size{ 14.f, 18.f }; },
        .paint = [depth, compact](Canvas& c, const Rect& r) {
            const Color fg = Tok::color(compact ? Tk::kColorTextPlaceholder : Tk::kColorTextSecondary);
            const float cx = r.x + r.w * 0.5f;
            const float cy = r.y + r.h * 0.5f;
            const Rect dot{ cx - 2.6f, cy - 2.6f, 5.2f, 5.2f };
            if (depth % 3 == 0) {
                c.fillEllipse(dot, fg);
            } else if (depth % 3 == 1) {
                c.strokeRoundRect(dot, 2.6f, fg, 1.2f);
            } else {
                c.fillRect(Rect{ cx - 2.2f, cy - 2.2f, 4.4f, 4.4f }, fg);
            }
        },
    });
}

void EmitBlock(const markdown::MdBlock& block, const MarkdownProps& props, const MarkdownLocale& loc,
               const std::shared_ptr<DocCache>& docCache, const CodeTheme& codeTheme,
               const markdown::InlineCodeHighlighter& hl, const markdown::InlineImageResolver& imgRes,
               float stickyTopY, int listDepth, bool inQuote) {
    const bool dark = Theme::current().dark();
    if (props.customBlockRenderer) {
        MarkdownRenderContext rctx{ .dark = dark, .fontSize = props.fontSize, .streaming = props.streaming };
        if (props.customBlockRenderer(block, rctx)) return;
    }

    FontSpec bodyFont = Tok::font(Tk::kFontBase);
    bodyFont.size = props.fontSize;
    const bool caretHere = props.streaming && props.showStreamingCaret && !isReducedMotion() &&
                           docCache && (block.stableId == docCache->activeCaretBlockId);

    switch (block.kind) {
        case markdown::MdBlock::Kind::Heading: {
            if (props.compact) {
                // 紧凑模式：标题保持正文同字号、加粗 600、无下划线，仅保留轻微上距
                FontSpec hf = bodyFont;
                hf.size = props.fontSize;
                hf.weight = 600;
                Box(Mod().fillMaxWidth().padding(0.f, 4.f, 0.f, 0.f), [&] {
                    EmitRichParagraph(block.inlines, block.contentHash, hf, props.lineHeightScale, block.align, false,
                                      props, docCache, codeTheme, hl, imgRes, Mod().fillMaxWidth(), caretHere);
                });
                break;
            }
            const int lvl = std::clamp(block.headingLevel, 1, 6);
            if (props.proseCleanStyle) {
                // 清爽正文模式标题字阶（紧凑标题阶梯、无 H1/H2 底横线）
                static constexpr float kBaseSize[6] = { 21.f, 19.f, 18.f, 14.f, 14.f, 14.f };
                static constexpr float kBaseLh[6]   = { 30.f, 28.f, 26.f, 24.f, 24.f, 24.f };
                const float delta = props.fontSize - 14.f;
                FontSpec hf = bodyFont;
                hf.size = std::max(10.f, kBaseSize[lvl - 1] + delta);
                hf.weight = (lvl <= 3) ? 700 : 600;
                const float lhScale = std::max(1.2f, (kBaseLh[lvl - 1] + delta) / hf.size);
                const float topPad = (lvl <= 3) ? 16.f : 0.f;
                Box(Mod().fillMaxWidth().padding(0.f, topPad, 0.f, 0.f), [&] {
                    EmitRichParagraph(block.inlines, block.contentHash, hf, lhScale, block.align, false, props,
                                      docCache, codeTheme, hl, imgRes, Mod().fillMaxWidth(), caretHere);
                });
                break;
            }
            static constexpr float kScale[6] = { 1.72f, 1.42f, 1.22f, 1.08f, 0.96f, 0.90f };
            FontSpec hf = bodyFont;
            hf.size = std::round(props.fontSize * kScale[lvl - 1]);
            hf.weight = (lvl <= 4) ? 700 : 600;

            Column(Mod().fillMaxWidth().padding(0.f, lvl <= 2 ? 6.f : 3.f, 0.f, 0.f).gapSize(6.f), [&] {
                EmitRichParagraph(block.inlines, block.contentHash, hf, 1.35f, block.align, lvl == 6, props, docCache,
                                  codeTheme, hl, imgRes, Mod().fillMaxWidth(), caretHere);
                if (lvl <= 2) {
                    Box(Mod().fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLight)));
                }
            });
            break;
        }

        case markdown::MdBlock::Kind::Paragraph: {
            if (block.inlines.size() == 1 && block.inlines[0].kind == markdown::MdInline::Kind::Image) {
                const auto& img = block.inlines[0];
                ImageHandle handle{};
                if (props.imageLoader) handle = props.imageLoader(img.url);
                Column(Mod().fillMaxWidth().gapSize(4.f), [&] {
                    ImageProps ip;
                    ip.src = img.url;
                    ip.handle = handle;
                    ip.alt = img.text;
                    ip.fit = ImageFit::ScaleDown;
                    const float imgRad = props.proseCleanStyle ? 12.f : 6.f;
                    const bool imgClickable = props.onImageClick && (handle.valid() || (!props.imageLoader && !img.url.empty()));
                    if (imgClickable) {
                        const std::wstring urlCopy = img.url;
                        const std::wstring altCopy = img.text;
                        EmitSpec ispec;
                        ispec.kind = ComponentKind::Box;
                        ispec.layout = LayoutKind::Stack;
                        ispec.hitTestable = true;
                        ispec.focusable = true;
                        ispec.onEvent = makeActivatableHandler([cb = props.onImageClick, urlCopy, altCopy] {
                            if (cb) cb(urlCopy, altCopy);
                        });
                        Emit(ispec, Mod().cursorShape(CursorShape::Hand).radius(imgRad),
                             [&] { Image(ip, Mod().maxSize(720.f, 360.f).radius(imgRad)); });
                    } else {
                        Image(ip, Mod().maxSize(720.f, 360.f).radius(imgRad));
                    }
                    if (!img.text.empty()) {
                        FontSpec cap = bodyFont;
                        cap.size = std::max(11.f, props.fontSize - 2.f);
                        Text(TextProps{ .content = img.text, .color = Tk::kColorTextSecondary, .fontSpec = &cap });
                    }
                });
                break;
            }
            EmitRichParagraph(block.inlines, block.contentHash, bodyFont, props.lineHeightScale, block.align, inQuote,
                              props, docCache, codeTheme, hl, imgRes, Mod().fillMaxWidth(), caretHere);
            break;
        }

        case markdown::MdBlock::Kind::CodeBlock: {
            if (props.codeXRender && !block.language.empty()) {
                auto it = props.codeXRender->find(block.language);
                if (it != props.codeXRender->end() && it->second) {
                    MarkdownCodeContext cctx{
                        .code = block.code,
                        .language = block.language,
                        .infoString = block.infoString,
                        .closed = block.closed,
                        .dark = dark,
                    };
                    it->second(cctx);
                    break;
                }
            }

            if (block.language == L"mermaid" && props.enableMermaid) {
                EmitMermaidBlock(block, props, loc, docCache);
                break;
            }

            const wchar_t* themeName = dark ? props.codeThemeDark : props.codeThemeLight;
            const wchar_t* langPtr = block.language.empty() ? L"text" : block.language.c_str();
            const float codeFs = props.codeFontSize > 0.f ? props.codeFontSize : std::max(12.f, props.fontSize - 1.f);
            const float codeLh = props.codeFontSize > 0.f ? (codeFs + 8.f) : std::max(18.f, props.fontSize * 1.42f);
            CodeBlock(CodeBlockProps{
                          .code = block.code,
                          .language = langPtr,
                          .theme = themeName,
                          .showLineNumbers = !props.compact && props.enableCodeLineNumber,
                          .fontSize = codeFs,
                          .lineHeight = codeLh,
                          .framed = true,
                          .showHeader = !props.compact && props.showCodeBlockHeader,
                          .showCopy = true,
                          .enableHighlight = !props.compact && props.enableCodeHighlight,
                          .lineNumberStart = props.codeLineNumberStart,
                          .collapsible = !props.compact && props.enableCodeCollapse,
                          .maxHeight = props.codeMaxHeight,
                          .actions = props.codeBlockActions,
                          .copyLabel = loc.codeCopy.c_str(),
                          .copiedLabel = loc.codeCopied.c_str(),
                          .stickyHeader = !props.compact && props.stickyCodeBlockHeader,
                          .stickyTopY = stickyTopY,
                          .streaming = props.streaming,
                          .animateNewLines = props.enableAnimate && props.streaming && !isReducedMotion(),
                          .showStreamingCaret = caretHere,
                      },
                      Mod().fillMaxWidth());
            break;
        }

        case markdown::MdBlock::Kind::MathBlock: {
#if defined(EL_HAS_MATH)
            if (props.enableLatex) {
                const Color mathBg = dark ? Color(0x0DFFFFFFu) : Color(0x06000000u);
                // 流式未闭合的块级公式暂以等宽源码预览，待 $$ / \] 闭合后切真公式，避免半截 LaTeX 报错闪烁
                if (props.streaming && !block.closed) {
                    FontSpec mf = Tok::font(Tk::kFontMono);
                    mf.size = std::max(12.f, props.fontSize - 1.f);
                    Box(Mod().fillMaxWidth().padding(14.f, 10.f).radius(6.f).background(mathBg), [&] {
                        Text(TextProps{ .content = block.code, .color = Tk::kColorTextSecondary, .wrap = true, .fontSpec = &mf },
                             Mod().fillMaxWidth());
                    });
                    break;
                }
                Box(Mod().fillMaxWidth().padding(14.f, 10.f).radius(6.f).background(mathBg), [&] {
                    Formula(FormulaProps{
                                .latex = block.code,
                                .displayMode = true,
                                .fontSize = props.fontSize,
                                .wrap = true,
                                .copyable = true,
                                .align = Align::Center,
                            },
                            Mod().fillMaxWidth());
                });
                break;
            }
#endif
            CodeBlock(CodeBlockProps{
                          .code = block.code,
                          .language = L"text",
                          .showLineNumbers = false,
                          .showHeader = false,
                          .enableHighlight = false,
                      },
                      Mod().fillMaxWidth());
            break;
        }

        case markdown::MdBlock::Kind::Blockquote: {
            if (props.compact || props.proseCleanStyle) {
                const float padLeft = props.compact ? 8.f : 14.f;
                const float innerGap = props.compact ? 4.f : std::max(8.f, props.blockGap * 0.75f);
                const Color barColor = props.compact ? Tok::color(Tk::kColorTextPlaceholder).withAlpha(0.45f)
                                                     : Tok::color(Tk::kColorTextPlaceholder);
                Row(Mod().fillMaxWidth(), [&] {
                    Box(Mod().fixedWidth(2.f).fillMaxHeight().background(barColor));
                    Box(Mod().growWeight(1.f).padding(padLeft, 0.f, 0.f, 0.f), [&] {
                        EmitBlockList(block.children, props, loc, docCache, codeTheme, hl, imgRes, stickyTopY,
                                      listDepth, true, innerGap);
                    });
                });
                break;
            }
            const Color accent = Tok::color(Tk::kColorPrimary).withAlpha(0.65f);
            const Color qBg = dark ? Color(0x10FFFFFFu) : Color(0x07000000u);
            Row(Mod().fillMaxWidth().background(qBg).radius(6.f).clipContent(true), [&] {
                Box(Mod().fixedWidth(3.5f).fillMaxHeight().background(accent));
                Box(Mod().growWeight(1.f).padding(14.f, 10.f), [&] {
                    EmitBlockList(block.children, props, loc, docCache, codeTheme, hl, imgRes, stickyTopY, listDepth,
                                  true, std::max(6.f, props.blockGap * 0.7f));
                });
            });
            break;
        }

        case markdown::MdBlock::Kind::List: {
            const float listGap = props.compact ? 2.f : 6.f;
            const float itemGap = props.compact ? 4.f : 6.f;
            Column(Mod().fillMaxWidth().gapSize(listGap), [&] {
                for (size_t idx = 0; idx < block.children.size(); ++idx) {
                    const auto& item = *block.children[idx];
                    Key(item.stableId, [&] {
                        Row(Mod().fillMaxWidth().gapSize(props.compact ? 6.f : 8.f).alignItems(Align::Start), [&] {
                            Box(Mod().padding(0.f, props.compact ? 1.f : 3.f, 0.f, 0.f), [&] {
                                if (item.isTask) {
                                    EmitTaskIcon(item.taskChecked);
                                } else if (block.ordered) {
                                    FontSpec nf = bodyFont;
                                    nf.tabularNums = true;
                                    nf.lineHeight = props.fontSize * props.lineHeightScale;
                                    const std::wstring num =
                                        std::to_wstring(block.listStart + static_cast<int>(idx)) + L".";
                                    Text(TextProps{ .content = num,
                                                    .color = props.compact ? Tk::kColorTextPlaceholder
                                                                           : Tk::kColorTextSecondary,
                                                    .fontSpec = &nf },
                                         Mod().minSize(18.f, 0.f));
                                } else {
                                    EmitBulletIcon(listDepth, props.compact);
                                }
                            });

                            Column(Mod().growWeight(1.f).gapSize(itemGap), [&] {
                                if (!item.inlines.empty()) {
                                    const bool itemCaret = props.streaming && props.showStreamingCaret &&
                                                           !isReducedMotion() && docCache &&
                                                           (item.stableId == docCache->activeCaretBlockId);
                                    EmitRichParagraph(item.inlines, item.contentHash, bodyFont, props.lineHeightScale,
                                                      markdown::MdAlign::None, item.isTask && item.taskChecked, props,
                                                      docCache, codeTheme, hl, imgRes, Mod().fillMaxWidth(), itemCaret);
                                }
                                if (!item.children.empty()) {
                                    EmitBlockList(item.children, props, loc, docCache, codeTheme, hl, imgRes,
                                                  stickyTopY, listDepth + 1, inQuote, itemGap);
                                }
                            });
                        });
                    });
                }
            });
            break;
        }

        case markdown::MdBlock::Kind::Table: {
            EmitTableBlock(block, props, docCache, codeTheme, hl, imgRes);
            break;
        }

        case markdown::MdBlock::Kind::ThematicBreak: {
            Box(Mod().fillMaxWidth().padding(0.f, props.compact ? 4.f : 6.f), [&] {
                Box(Mod().fillMaxWidth().fixedHeight(props.compact ? 0.5f : 1.f).background(Tok::color(Tk::kColorBorderLight)));
            });
            break;
        }

        case markdown::MdBlock::Kind::Details: {
            auto open = UseState<bool>(block.defaultOpen);
            const Color border = Tok::color(Tk::kColorBorderLight);
            const Color headBg = dark ? Color(0x14FFFFFFu) : Color(0x08000000u);
            Column(Mod().fillMaxWidth().border(border, 1.f).radius(6.f).clipContent(true), [&] {
                Row(Mod().fillMaxWidth()
                        .padding(12.f, 8.f)
                        .gapSize(8.f)
                        .background(headBg)
                        .alignItems(Align::Center)
                        .cursorShape(CursorShape::Hand),
                    makeClickHandler([open] { open.set(!open.peek()); }), [&] {
                        FontSpec sf = bodyFont;
                        sf.weight = 600;
                        Text(TextProps{ .content = open.get() ? L"▾" : L"▸",
                                        .color = Tk::kColorTextSecondary,
                                        .fontSpec = &sf });
                        Text(TextProps{ .content = block.summary, .color = Tk::kColorTextPrimary, .fontSpec = &sf });
                    });
                if (open.get() && !block.children.empty()) {
                    Box(Mod().fillMaxWidth().fixedHeight(1.f).background(border));
                    Box(Mod().fillMaxWidth().padding(14.f, 10.f), [&] {
                        EmitBlockList(block.children, props, loc, docCache, codeTheme, hl, imgRes, stickyTopY,
                                      listDepth, inQuote, 8.f);
                    });
                }
            });
            break;
        }

        default:
            break;
    }
}

}  // namespace

void Markdown(const MarkdownProps& props, Modifier m) {
    auto docCache = UseMemo<std::shared_ptr<DocCache>>(1, [] { return std::make_shared<DocCache>(); });
    auto inlineHl = UseMemo<markdown::InlineCodeHighlighter>(2, [] { return makeInlineCodeHighlighter(); });
    auto imgRes = makeInlineImageResolver(props.imageLoader);

    markdown::ParseOptions opt;
    opt.enableGfm = props.enableGfm;
    opt.enableLatex = props.enableLatex;
    opt.enableBreaks = props.enableBreaks;
    opt.allowHtml = props.allowHtml;
    opt.sanitize = props.sanitize;
    opt.parseFrontmatter = props.enableFrontmatter;
    opt.streamingAutoClose = props.streaming && props.streamingAutoClose;

    const bool changed = ensureDocumentCompiled(*docCache, props.markdown, opt, props.enableAnimate, props.streaming);
    if (changed && props.onCompiled) {
        props.onCompiled(docCache->lastStats);
    }

    // 每帧重建当前文档阅读序的段落注册表（用于跨段落连贯拖选与 Ctrl+C 复制）
    docCache->sel.entries.clear();

    // 解析吸顶基准 Y（若传入外层 Scroll 节点引用则精确取其视口上沿）
    float stickyTopY = 0.f;
    if (props.stickyCodeBlockHeader && props.scrollContainer.valid()) {
        Rect sr{};
        if (nodeRect(props.scrollContainer, &sr)) stickyTopY = sr.y;
    }

    const MarkdownLocale loc = resolveLocale(props.locale);
    const bool dark = Theme::current().dark();
    const CodeTheme& codeTheme = FindCodeTheme(dark ? props.codeThemeDark : props.codeThemeLight);

    Modifier rootMod = std::move(m);
    if (!(rootMod.set & kModGap)) rootMod.gapSize(props.blockGap);

    Column(std::move(rootMod), [&] {
        if (!docCache->doc.frontmatterFields.empty()) {
            const Color cardBg = dark ? Color(0xFF1A1E29u) : Color(0xFFF8FAFCu);
            const Color cardBorder = Tok::color(Tk::kColorBorderBase);
            const float fmSize = std::max(11.f, props.fontSize - 1.5f);
            FontSpec keyFont = Tok::font(Tk::kFontBase);
            keyFont.size = fmSize;
            keyFont.weight = 600;
            FontSpec valFont = Tok::font(Tk::kFontBase);
            valFont.size = fmSize;
            Column(Mod().padding(Edges{ 12.f, 10.f, 12.f, 10.f })
                        .gapSize(5.f)
                        .background(cardBg)
                        .border(cardBorder, 1.f)
                        .radius(Tok::number(Tk::kRadiusMd)),
                   [&] {
                       for (const auto& [k, v] : docCache->doc.frontmatterFields) {
                           Row(Mod().gapSize(10.f).alignItems(Align::Start), [&] {
                               Text(TextProps{ .content = k,
                                               .color = Tk::kColorTextSecondary,
                                               .ellipsis = true,
                                               .wrap = false,
                                               .fontSpec = &keyFont },
                                    Mod().fixedWidth(96.f));
                               Text(TextProps{ .content = v,
                                               .color = Tk::kColorTextPrimary,
                                               .wrap = true,
                                               .fontSpec = &valFont },
                                    Mod().growWeight(1.f));
                           });
                       }
                   });
        }
        for (const auto& blk : docCache->doc.blocks) {
            const uint64_t slotKey = makeBlockSlotKey(*blk);
            Key(slotKey, [&] {
                // 保持固定 Box 外壳拓扑，避免动画收敛时卸载/重建 CodeBlock/Mermaid/Details 子树状态
                const bool animEnter = props.enableAnimate && props.animateBlockEnter && !isReducedMotion() &&
                                       docCache->enterAnimatedBlocks.contains(slotKey);
                TweenOptions enterOpt;
                enterOpt.durationMs = 190;
                enterOpt.curve = Curve(Easing::EmphasizedDecel);
                enterOpt.affectsLayout = false;
                enterOpt.animateOnMount = animEnter;
                enterOpt.initialValue = animEnter ? 0.f : 1.f;
                const float t = UseTweenFloat(1.f, enterOpt);
                Modifier wrapMod = Mod().fillMaxWidth();
                if (t < 0.999f) {
                    wrapMod.opacity(t).translate(0.f, (1.f - t) * 5.f);
                }
                Box(std::move(wrapMod), [&] {
                    EmitBlock(*blk, props, loc, docCache, codeTheme, inlineHl, imgRes, stickyTopY, 0, false);
                });
            });
        }
    });
}

void MarkdownUtf8(std::string_view markdownUtf8, Modifier m) {
    const std::wstring wide = el::detail::utf8ToWide(markdownUtf8);
    Markdown(MarkdownProps{ .markdown = wide }, std::move(m));
}

#else

void Markdown(const MarkdownProps& props, Modifier m) {
    Text(TextProps{ .content = props.markdown, .wrap = true }, std::move(m));
}

void MarkdownUtf8(std::string_view markdownUtf8, Modifier m) {
    const std::wstring wide = el::detail::utf8ToWide(markdownUtf8);
    Text(TextProps{ .content = wide, .wrap = true }, std::move(m));
}

#endif

}  // namespace el::ui
