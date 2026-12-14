// 段落级富文本行内流排版与绘制器（InlineFlowLayout）：
// 1) CJK/英文混排自动折行 + 超长无空格词元字符级硬断行（overflow-wrap: anywhere）；
// 2) 折行后自动合并同行同样式相邻文本 run（大幅降低 drawText 次数与 TextShaper 缓存淘汰压力）；
// 3) 支持粗体/斜体/删除线/下划线/上标下标/高光/按键胶囊、行内代码词法着色、行内真图片、el_math 行内公式基线对齐；
// 4) 支持 O(log L) 精确字符命中测试、段内选区与零节点膨胀流式词元淡入动画。
#include "md_internal.h"

#if defined(EL_HAS_MATH)
#include "el/math/formula.h"
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace el::markdown {
namespace {

using detail::isAsciiAlnum;
using detail::isAsciiSpace;
using detail::isCjkCodepoint;

struct CodePiece {
    InlineCodeTone tone = InlineCodeTone::Plain;
    std::wstring text;
    float xOffset = 0.f;
    float width = 0.f;
};

struct FlowItem {
    enum class Kind : uint8_t {
        Text = 0,
        Code,
        Math,
        HtmlTag,
        InlineImage,
        ImagePlaceholder,
    };

    Kind kind = Kind::Text;
    uint16_t style = kStyleNone;
    std::wstring text;
    std::wstring url;
    std::wstring title;
    std::wstring tagName;
    Color customColor{ 0u };
    FontSpec font{};
    size_t sourceOffset = 0;
    size_t sourceEnd = 0;

    // 在 flatText 中的字符区间 [flatStart, flatEnd)
    int flatStart = 0;
    int flatEnd = 0;

    // 排版后的局部几何（相对段落左上角）
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
    float ascent = 0.f;
    float descent = 0.f;
    float padX = 0.f;
    float baselineShift = 0.f;
    float textOffsetY = 0.f;

    // InlineImage 自然尺寸（用于 drawImage 源矩形）
    Size imageNatural{};

    std::vector<CodePiece> codePieces;
#if defined(EL_HAS_MATH)
    math::CompiledFormula mathFormula;
#endif
};

struct FlowLine {
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
    float baseline = 0.f;
    size_t itemBegin = 0;
    size_t itemEnd = 0;
};

}  // namespace

struct InlineFlowLayout::Impl {
    std::vector<FlowItem> items;
    std::vector<FlowLine> lines;
    FontSpec baseFont{};
};

namespace {

FontSpec resolveItemFont(const FontSpec& base, const FontSpec& mono, uint16_t style, bool isCode, bool isTag,
                         int boldWeight = 700) {
    FontSpec f = isCode ? mono : base;
    if (isCode) {
        f.size = mono.size > 0.f ? mono.size : std::max(10.f, base.size * 0.88f);
    } else if (isTag) {
        f.size = std::max(10.f, base.size * 0.82f);
        f.weight = std::max(f.weight, 500);
    }
    if ((style & kStyleKbd) != 0) {
        f.family = mono.family;
        f.size = std::max(10.f, base.size * 0.84f);
        f.weight = 500;
    }
    if ((style & kStyleBold) != 0) f.weight = boldWeight;
    if ((style & kStyleItalic) != 0) f.italic = true;
    if ((style & (kStyleSub | kStyleSup)) != 0) {
        f.size = std::max(9.f, f.size * 0.72f);
    }
    f.lineHeight = 0.f;
    return f;
}

struct SingleCharMeasureKey {
    uint64_t shaperEpoch = 0;
    uint64_t fontHash = 0;
    uint32_t ch = 0;
    bool operator==(const SingleCharMeasureKey& o) const = default;
};

struct SingleCharMeasureKeyHash {
    size_t operator()(const SingleCharMeasureKey& k) const noexcept {
        uint64_t h = k.fontHash ^ (static_cast<uint64_t>(k.ch) * 0x9E3779B97F4A7C15ull);
        h ^= k.shaperEpoch * 0xBF58476D1CE4E5B9ull;
        h ^= (h >> 33);
        h *= 0xff51afd7ed558ccdull;
        return static_cast<size_t>(h ^ (h >> 33));
    }
};

uint64_t hashFontSpec(const FontSpec& f) {
    uint64_t h = detail::hashWide(f.family);
    h = detail::fnvMix(h, static_cast<uint64_t>(std::round(f.size * 100.f)));
    h = detail::fnvMix(h, static_cast<uint64_t>(f.weight));
    h = detail::fnvMix(h, f.italic ? 1u : 0u);
    return h;
}

TextMetrics measureRun(TextShaper* shaper, const std::wstring& s, const FontSpec& font) {
    if (s.empty()) {
        const float h = font.size * 1.25f;
        return TextMetrics{ 0.f, h, font.size * 0.95f, 1 };
    }
    if (shaper) {
        // CJK 流式排版会频繁逐字测宽：按 shaper->cacheEpoch() 做线程局部定容缓存，DPI/字体变更时自动失效
        if (s.size() == 1) {
            thread_local std::unordered_map<SingleCharMeasureKey, TextMetrics, SingleCharMeasureKeyHash> glyphCache;
            const SingleCharMeasureKey key{ shaper->cacheEpoch(), hashFontSpec(font), static_cast<uint32_t>(s[0]) };
            if (auto it = glyphCache.find(key); it != glyphCache.end()) {
                return it->second;
            }
            TextMetrics m = shaper->measure(s, font, kInfinity, false);
            if (m.height <= 0.f) m.height = font.size * 1.25f;
            if (m.baseline <= 0.f) m.baseline = m.height * 0.78f;
            if (glyphCache.size() >= 4096) glyphCache.clear();
            glyphCache.emplace(key, m);
            return m;
        }
        TextMetrics m = shaper->measure(s, font, kInfinity, false);
        if (m.height <= 0.f) m.height = font.size * 1.25f;
        if (m.baseline <= 0.f) m.baseline = m.height * 0.78f;
        return m;
    }
    float w = 0.f;
    for (wchar_t c : s) {
        w += isCjkCodepoint(static_cast<uint32_t>(c)) ? font.size : (font.size * 0.56f);
    }
    return TextMetrics{ w, font.size * 1.25f, font.size * 0.96f, 1 };
}

// 胶囊垂直几何：按字形光学中心（baseline - 0.34*em）在胶囊内部居中，
// 并将整个胶囊中心对齐到正文光学中心（lineBaseline - 0.35*baseEm），消除文字偏低与整体下沉。
void applyPillMetrics(FlowItem& it, float textH, float textBaseline, float baseFontSize) {
    const float pillH = std::round(std::max({ it.font.size + 5.f, textH + 1.f, baseFontSize * 1.36f }));
    const float glyphCenter = textBaseline - 0.34f * it.font.size;
    it.textOffsetY = pillH * 0.5f - glyphCenter;
    const float lineCenterAboveBase = 0.35f * baseFontSize;
    it.height = pillH;
    it.ascent = lineCenterAboveBase + pillH * 0.5f;
    it.descent = std::max(0.f, pillH - it.ascent);
}

void splitTextTokens(std::wstring_view text, size_t baseSrcOffset,
                     std::vector<std::pair<std::wstring, size_t>>& out) {
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const wchar_t c = text[i];
        const size_t start = i;
        if (isAsciiSpace(c)) {
            while (i < n && isAsciiSpace(text[i])) ++i;
            out.emplace_back(std::wstring(text.substr(start, i - start)), baseSrcOffset + start);
            continue;
        }
        const uint32_t cp = static_cast<uint32_t>(c);
        if (sizeof(wchar_t) == 2 && cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < n) {
            out.emplace_back(std::wstring(text.substr(start, 2)), baseSrcOffset + start);
            i += 2;
            continue;
        }
        if (isCjkCodepoint(cp) || cp >= 0x2000u) {
            ++i;
            out.emplace_back(std::wstring(text.substr(start, 1)), baseSrcOffset + start);
            continue;
        }
        while (i < n) {
            const wchar_t cc = text[i];
            const uint32_t ccp = static_cast<uint32_t>(cc);
            if (isAsciiSpace(cc) || isCjkCodepoint(ccp) || ccp >= 0x2000u) break;
            if (sizeof(wchar_t) == 2 && ccp >= 0xD800u && ccp <= 0xDBFFu) break;
            ++i;
            if (cc == L'-' || cc == L'/' || cc == L',' || cc == L'.' || cc == L';') break;
        }
        if (i == start) ++i;
        out.emplace_back(std::wstring(text.substr(start, i - start)), baseSrcOffset + start);
    }
}

bool isAllAsciiSpaces(std::wstring_view s) {
    if (s.empty()) return false;
    for (wchar_t c : s) {
        if (c != L' ') return false;
    }
    return true;
}

// 两个同行普通 Text 片段是否可无损合并为单个 TextRun（大幅减少 drawText 次数与 Layout 缓存槽位占用）
bool canMergeTextItems(const FlowItem& a, const FlowItem& b) {
    if (a.kind != FlowItem::Kind::Text || b.kind != FlowItem::Kind::Text) return false;
    if ((a.style & kStyleKbd) != 0 || (b.style & kStyleKbd) != 0) return false;
    if (a.style != b.style) return false;
    if (a.url != b.url) return false;
    if (a.customColor.argb != b.customColor.argb) return false;
    if (a.baselineShift != b.baselineShift) return false;
    if (!(a.font == b.font)) return false;
    if (a.flatEnd != b.flatStart) return false;
    if (a.sourceEnd != b.sourceOffset) return false;
    return true;
}

// 超宽无空格词元（长 URL / 窄列长标识符）按 maxAvail 二分硬断行（overflow-wrap: anywhere）
size_t fitPrefixLength(TextShaper* shaper, std::wstring_view text, const FontSpec& font, float maxAvail) {
    if (text.size() <= 1) return text.size();
    size_t lo = 1;
    size_t hi = text.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo + 1) / 2;
        const float w = measureRun(shaper, std::wstring(text.substr(0, mid)), font).width;
        if (w <= maxAvail) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    // 避免劈开 UTF-16 代理对
    if (sizeof(wchar_t) == 2 && lo < text.size()) {
        const uint32_t tail = static_cast<uint32_t>(text[lo - 1]);
        if (tail >= 0xD800u && tail <= 0xDBFFu) {
            if (lo + 1 <= text.size()) ++lo;
        }
    }
    return std::max<size_t>(1, lo);
}

Color resolveCodeToneColor(InlineCodeTone tone, const InlinePaintPalette& p) {
    auto pick = [&](Color c) { return c.a() > 0 ? c : p.codeText; };
    switch (tone) {
        case InlineCodeTone::Keyword: return pick(p.tokKeyword);
        case InlineCodeTone::Type: return pick(p.tokType);
        case InlineCodeTone::String: return pick(p.tokString);
        case InlineCodeTone::Number: return pick(p.tokNumber);
        case InlineCodeTone::Comment: return pick(p.tokComment);
        case InlineCodeTone::Function: return pick(p.tokFunction);
        case InlineCodeTone::Property: return pick(p.tokProperty);
        case InlineCodeTone::Preproc: return pick(p.tokPreproc);
        default: return p.codeText;
    }
}

float evalEaseOutAlpha(double ageMs, double durationMs, bool* needsNextFrame) {
    if (ageMs <= 0.0) {
        if (needsNextFrame) *needsNextFrame = true;
        return 0.06f;
    }
    if (ageMs < durationMs) {
        if (needsNextFrame) *needsNextFrame = true;
        const float t = static_cast<float>(ageMs / durationMs);
        const float inv = 1.f - std::clamp(t, 0.f, 1.f);
        return std::clamp(1.f - inv * inv * inv, 0.06f, 1.f);
    }
    return 1.f;
}

float arrivalAlphaFor(size_t offset, const InlinePaintState& state) {
    if (!state.animate || !state.arrivals || state.arrivals->empty() || state.animateDurationMs <= 1.0) {
        return 1.f;
    }
    for (auto it = state.arrivals->rbegin(); it != state.arrivals->rend(); ++it) {
        if (offset >= it->startOffset && offset < it->endOffset) {
            return evalEaseOutAlpha(state.nowMs - it->appearMs, state.animateDurationMs, state.needsNextFrame);
        }
    }
    return 1.f;
}

struct AlphaSlice {
    size_t charBegin = 0;
    size_t charEnd = 0;
    float alpha = 1.f;
};

// 收集单个合并文本 run 与所有活跃流式时间桶的交集切片（静态段零开销返回 false，活跃段最多切分 4 段）
bool collectAlphaSlices(size_t srcStart, size_t srcEnd, size_t textLen, const InlinePaintState& state,
                        std::vector<AlphaSlice>& out) {
    out.clear();
    if (!state.animate || !state.arrivals || state.arrivals->empty() || state.animateDurationMs <= 1.0 ||
        srcEnd <= srcStart || textLen == 0) {
        return false;
    }

    struct RawSeg {
        size_t s0;
        size_t s1;
        float alpha;
    };
    RawSeg active[8];
    size_t activeCount = 0;

    for (const auto& sp : *state.arrivals) {
        if (sp.endOffset <= srcStart || sp.startOffset >= srcEnd) continue;
        const double age = state.nowMs - sp.appearMs;
        if (age >= state.animateDurationMs) continue;
        const float a = evalEaseOutAlpha(age, state.animateDurationMs, state.needsNextFrame);
        const size_t lo = std::max(srcStart, sp.startOffset);
        const size_t hi = std::min(srcEnd, sp.endOffset);
        if (lo >= hi) continue;
        if (activeCount < 8) {
            active[activeCount++] = RawSeg{ lo, hi, a };
        } else {
            active[activeCount - 1].s1 = std::max(active[activeCount - 1].s1, hi);
            active[activeCount - 1].alpha = std::min(active[activeCount - 1].alpha, a);
        }
    }
    if (activeCount == 0) return false;

    auto toCharIdx = [&](size_t srcPos) -> size_t {
        if (srcPos <= srcStart) return 0;
        if (srcPos >= srcEnd) return textLen;
        return std::min(textLen, srcPos - srcStart);
    };

    size_t cursor = 0;
    for (size_t i = 0; i < activeCount; ++i) {
        const size_t c0 = toCharIdx(active[i].s0);
        const size_t c1 = toCharIdx(active[i].s1);
        if (c0 > cursor) {
            out.push_back(AlphaSlice{ cursor, c0, 1.f });
        }
        if (c1 > std::max(cursor, c0)) {
            out.push_back(AlphaSlice{ std::max(cursor, c0), c1, active[i].alpha });
            cursor = c1;
        }
    }
    if (cursor < textLen) {
        out.push_back(AlphaSlice{ cursor, textLen, 1.f });
    }
    // 合并相邻近似透明度片段，降低单行 pushClip 次数
    if (out.size() > 1) {
        size_t w = 0;
        for (size_t r = 1; r < out.size(); ++r) {
            if (std::fabs(out[w].alpha - out[r].alpha) < 0.03f) {
                out[w].charEnd = out[r].charEnd;
                out[w].alpha = (out[w].alpha + out[r].alpha) * 0.5f;
            } else {
                out[++w] = out[r];
            }
        }
        out.resize(w + 1);
    }
    return out.size() > 1 || (!out.empty() && out[0].alpha < 0.999f);
}

// 复用同一份已缓存 TextLayout，按精确 caretRect 水平裁剪分段着色绘制（零离屏层、零 TextShaper 缓存污染）
void drawSlicedTextRun(Canvas& canvas, TextShaper& shaper, const TextLayout& tl, Point pos, float itemH, Color fg,
                       const std::vector<AlphaSlice>& slices) {
    const float totalW = tl.width();
    const float clipTop = pos.y - 3.f;
    const float clipH = itemH + 6.f;
    const size_t n = slices.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& sl = slices[i];
        const float x0 = (sl.charBegin == 0) ? -2.f : shaper.caretRect(tl, static_cast<int>(sl.charBegin)).x;
        const float x1 = (i + 1 == n) ? (totalW + 4.f) : shaper.caretRect(tl, static_cast<int>(sl.charEnd)).x;
        if (x1 <= x0 + 0.1f) continue;
        canvas.pushClip(Rect{ pos.x + x0, clipTop, x1 - x0, clipH });
        canvas.drawText(tl, pos, fg.scaleAlpha(sl.alpha));
        canvas.popClip();
    }
}

}  // namespace

InlineFlowLayout layoutInlines(const std::vector<MdInline>& inlines, const InlineLayoutOptions& opt) {
    auto impl = std::make_shared<InlineFlowLayout::Impl>();
    impl->baseFont = opt.baseFont;

    const float limitW = (isFinite(opt.maxWidth) && opt.maxWidth > 1.f) ? opt.maxWidth : kInfinity;
    const float minLineH = std::max(opt.baseFont.size * opt.lineHeightScale, opt.baseFont.size * 1.25f);
    const float defaultAscent = opt.baseFont.size * 0.96f;
    const float defaultDescent = std::max(3.f, opt.baseFont.size * 0.28f);

    std::wstring flatText;
    size_t mathCount = 0;

    struct RawEntry {
        bool hardBreak = false;
        FlowItem item;
    };
    std::vector<RawEntry> entries;
    entries.reserve(inlines.size() * 2);

    for (const auto& inl : inlines) {
        if (inl.kind == MdInline::Kind::HardBreak) {
            entries.push_back(RawEntry{ true, {} });
            flatText.push_back(L'\n');
            continue;
        }
        if (inl.kind == MdInline::Kind::SoftBreak) {
            FlowItem sp;
            sp.kind = FlowItem::Kind::Text;
            sp.style = inl.style;
            sp.text = L" ";
            sp.font = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, false, false, opt.boldWeight);
            sp.sourceOffset = inl.sourceOffset;
            sp.sourceEnd = inl.sourceOffset + 1;
            const TextMetrics m = measureRun(opt.shaper, sp.text, sp.font);
            sp.width = m.width;
            sp.height = m.height;
            sp.ascent = m.baseline;
            sp.descent = std::max(0.f, m.height - m.baseline);
            entries.push_back(RawEntry{ false, std::move(sp) });
            continue;
        }
        if (inl.kind == MdInline::Kind::Math) {
            FlowItem it;
            it.kind = FlowItem::Kind::Math;
            it.style = inl.style;
            it.text = inl.text;
            it.sourceOffset = inl.sourceOffset;
            it.sourceEnd = inl.sourceOffset + inl.text.size() + 2;
            it.font = opt.baseFont;
#if defined(EL_HAS_MATH)
            if (opt.enableLatex) {
                math::CompileOptions mopt;
                mopt.displayMode = false;
                mopt.baseFontSize = opt.baseFont.size;
                mopt.maxWidth = limitW;
                mopt.shaper = opt.shaper;
                mopt.fallbackUiFont = opt.baseFont;
                it.mathFormula = math::compileFormula(inl.text, mopt);
                if (it.mathFormula.ok) {
                    it.padX = 2.f;
                    it.width = it.mathFormula.metrics.width + it.padX * 2.f;
                    it.height = it.mathFormula.metrics.totalHeight();
                    it.ascent = std::max(it.mathFormula.metrics.baseline, it.mathFormula.metrics.height);
                    it.descent = std::max(0.f, it.mathFormula.metrics.depth);
                    ++mathCount;
                    entries.push_back(RawEntry{ false, std::move(it) });
                    continue;
                }
            }
#endif
            it.kind = FlowItem::Kind::Code;
            it.font = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, true, false, opt.boldWeight);
            it.padX = 5.5f;
            const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
            it.width = m.width + it.padX * 2.f;
            applyPillMetrics(it, m.height, m.baseline, opt.baseFont.size);
            entries.push_back(RawEntry{ false, std::move(it) });
            continue;
        }
        if (inl.kind == MdInline::Kind::Code || (inl.style & kStyleCode) != 0) {
            FlowItem it;
            it.kind = FlowItem::Kind::Code;
            it.style = inl.style;
            it.text = inl.text;
            it.url = inl.url;
            if (it.url.empty() && opt.codeLinkResolver) {
                it.url = opt.codeLinkResolver(inl.text);
            }
            it.title = inl.title;
            it.customColor = inl.customColor;
            it.sourceOffset = inl.sourceOffset;
            it.sourceEnd = inl.sourceOffset + inl.text.size() + 2;
            it.font = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, true, false, opt.boldWeight);
            it.padX = 5.5f;

            float totalW = 0.f;
            float maxH = 0.f;
            float maxBase = 0.f;
            bool hasMetrics = false;
            // 已绑定链接的行内代码按整体绘制，跳过词法切分避免路径被拆碎
            if (it.url.empty() && opt.enableInlineCodeHighlight && opt.codeHighlighter) {
                auto spans = opt.codeHighlighter(inl.text, opt.inlineCodeLang);
                it.codePieces.reserve(spans.size());
                for (auto& sp : spans) {
                    const TextMetrics pm = measureRun(opt.shaper, sp.text, it.font);
                    it.codePieces.push_back(CodePiece{ sp.tone, std::move(sp.text), totalW, pm.width });
                    totalW += pm.width;
                    maxH = hasMetrics ? std::max(maxH, pm.height) : pm.height;
                    maxBase = hasMetrics ? std::max(maxBase, pm.baseline) : pm.baseline;
                    hasMetrics = true;
                }
            } else {
                const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
                totalW = m.width;
                maxH = m.height;
                maxBase = m.baseline;
                hasMetrics = true;
            }
            if (!hasMetrics) {
                maxH = it.font.size * 1.25f;
                maxBase = it.font.size * 0.94f;
            }
            it.width = totalW + it.padX * 2.f;
            applyPillMetrics(it, maxH, maxBase, opt.baseFont.size);
            entries.push_back(RawEntry{ false, std::move(it) });
            continue;
        }
        if (inl.kind == MdInline::Kind::HtmlTag) {
            FlowItem it;
            it.kind = FlowItem::Kind::HtmlTag;
            it.style = inl.style;
            it.text = inl.text.empty() ? inl.tagName : inl.text;
            it.tagName = inl.tagName;
            it.customColor = inl.customColor;
            it.sourceOffset = inl.sourceOffset;
            it.sourceEnd = inl.sourceOffset + it.text.size();
            it.font = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, false, true, opt.boldWeight);
            it.padX = 6.f;
            const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
            it.width = m.width + it.padX * 2.f;
            applyPillMetrics(it, m.height, m.baseline, opt.baseFont.size);
            entries.push_back(RawEntry{ false, std::move(it) });
            continue;
        }
        if (inl.kind == MdInline::Kind::Image) {
            // 优先通过 imageResolver 解析行内真图片；未就绪或加载失败时优雅回退为 [alt] 胶囊
            Size nat{};
            ImageRef imgRef{};
            if (opt.imageResolver && !inl.url.empty()) {
                imgRef = opt.imageResolver(inl.url, &nat);
            }
            if (imgRef.valid() && nat.w > 0.f && nat.h > 0.f) {
                const float maxImgH = std::max(22.f, opt.baseFont.size * 1.85f);
                const float maxImgW = isFinite(limitW) ? std::min(limitW, 240.f) : 240.f;
                const float scale = std::min({ 1.f, maxImgH / nat.h, maxImgW / nat.w });
                const float dw = std::max(12.f, std::round(nat.w * scale));
                const float dh = std::max(12.f, std::round(nat.h * scale));
                FlowItem it;
                it.kind = FlowItem::Kind::InlineImage;
                it.style = inl.style;
                it.text = inl.text;
                it.url = inl.url;
                it.title = inl.title;
                it.sourceOffset = inl.sourceOffset;
                it.sourceEnd = inl.sourceOffset + inl.text.size();
                it.padX = 2.f;
                it.width = dw + it.padX * 2.f;
                it.height = dh;
                it.ascent = dh - 2.f;
                it.descent = 2.f;
                it.imageNatural = nat;
                entries.push_back(RawEntry{ false, std::move(it) });
                continue;
            }

            FlowItem it;
            it.kind = FlowItem::Kind::ImagePlaceholder;
            it.style = inl.style;
            it.text = inl.text.empty() ? L"[图片]" : (L"[" + inl.text + L"]");
            it.url = inl.url;
            it.title = inl.title;
            it.sourceOffset = inl.sourceOffset;
            it.sourceEnd = inl.sourceOffset + it.text.size();
            it.font = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, false, true, opt.boldWeight);
            it.padX = 6.f;
            const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
            it.width = m.width + it.padX * 2.f;
            applyPillMetrics(it, m.height, m.baseline, opt.baseFont.size);
            entries.push_back(RawEntry{ false, std::move(it) });
            continue;
        }

        const bool isKbd = (inl.style & kStyleKbd) != 0;
        const FontSpec itemFont = resolveItemFont(opt.baseFont, opt.monoFont, inl.style, false, false, opt.boldWeight);
        const float shift = (inl.style & kStyleSup) ? (-opt.baseFont.size * 0.28f)
                          : (inl.style & kStyleSub) ? (opt.baseFont.size * 0.22f)
                                                    : 0.f;
        if (isKbd) {
            FlowItem it;
            it.kind = FlowItem::Kind::Text;
            it.style = inl.style;
            it.text = inl.text;
            it.url = inl.url;
            it.title = inl.title;
            it.customColor = inl.customColor;
            it.font = itemFont;
            it.sourceOffset = inl.sourceOffset;
            it.sourceEnd = inl.sourceOffset + inl.text.size();
            it.padX = 6.f;
            it.baselineShift = shift;
            const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
            it.width = m.width + it.padX * 2.f;
            applyPillMetrics(it, m.height, m.baseline, opt.baseFont.size);
            entries.push_back(RawEntry{ false, std::move(it) });
            continue;
        }

        std::vector<std::pair<std::wstring, size_t>> tokens;
        splitTextTokens(inl.text, inl.sourceOffset, tokens);
        for (auto& [tok, srcOff] : tokens) {
            FlowItem it;
            it.kind = FlowItem::Kind::Text;
            it.style = inl.style;
            it.text = std::move(tok);
            it.url = inl.url;
            it.title = inl.title;
            it.customColor = inl.customColor;
            it.font = itemFont;
            it.sourceOffset = srcOff;
            it.sourceEnd = srcOff + it.text.size();
            it.baselineShift = shift;
            const TextMetrics m = measureRun(opt.shaper, it.text, it.font);
            it.width = m.width;
            it.height = m.height;
            it.ascent = std::max(0.f, m.baseline - shift);
            it.descent = std::max(0.f, (m.height - m.baseline) + shift);
            entries.push_back(RawEntry{ false, std::move(it) });
        }
    }

    // 2. 贪心折行 + 超宽词元字符级硬断行 + 同行同样式 run 合并 + 精确基线对齐
    float curX = 0.f;
    float curY = 0.f;
    float maxLineWidth = 0.f;
    size_t lineItemBegin = 0;

    auto finishLine = [&](bool allowEmpty) {
        size_t lineItemEnd = impl->items.size();
        if (lineItemEnd == lineItemBegin && !allowEmpty) return;

        // 合并同行同样式相邻普通文本 run，消除中文逐字 drawText 并显著降低 TextShaper 缓存压力
        if (lineItemEnd > lineItemBegin + 1) {
            size_t writeIdx = lineItemBegin;
            for (size_t readIdx = lineItemBegin + 1; readIdx < lineItemEnd; ++readIdx) {
                auto& dst = impl->items[writeIdx];
                auto& src = impl->items[readIdx];
                if (canMergeTextItems(dst, src)) {
                    dst.text.append(src.text);
                    dst.flatEnd = src.flatEnd;
                    dst.sourceEnd = src.sourceEnd;
                    dst.width += src.width;
                    dst.height = std::max(dst.height, src.height);
                    dst.ascent = std::max(dst.ascent, src.ascent);
                    dst.descent = std::max(dst.descent, src.descent);
                } else {
                    ++writeIdx;
                    if (writeIdx != readIdx) impl->items[writeIdx] = std::move(src);
                }
            }
            impl->items.resize(writeIdx + 1);
            lineItemEnd = impl->items.size();

            // 合并后用完整 run 重测精确宽度并刷新同行 X 坐标，保证字距/连字精准无缝
            float rx = 0.f;
            for (size_t k = lineItemBegin; k < lineItemEnd; ++k) {
                auto& it = impl->items[k];
                it.x = rx;
                if (it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 && it.text.size() > 1) {
                    const TextMetrics rm = measureRun(opt.shaper, it.text, it.font);
                    it.width = rm.width;
                    it.height = rm.height;
                    it.ascent = std::max(0.f, rm.baseline - it.baselineShift);
                    it.descent = std::max(0.f, (rm.height - rm.baseline) + it.baselineShift);
                }
                rx += it.width;
            }
        }

        float ascent = defaultAscent;
        float descent = defaultDescent;
        float lineW = 0.f;
        for (size_t k = lineItemBegin; k < lineItemEnd; ++k) {
            const auto& it = impl->items[k];
            ascent = std::max(ascent, it.ascent);
            descent = std::max(descent, it.descent);
            lineW = std::max(lineW, it.x + it.width);
        }
        const float rawH = ascent + descent;
        const float lineH = std::max(minLineH, rawH + 2.f);
        const float extraLead = std::max(0.f, (lineH - rawH) * 0.5f);
        const float lineBaseline = extraLead + ascent;

        for (size_t k = lineItemBegin; k < lineItemEnd; ++k) {
            auto& it = impl->items[k];
            if (it.kind == FlowItem::Kind::Math || it.kind == FlowItem::Kind::InlineImage) {
                it.y = curY + lineBaseline - it.ascent;
            } else {
                const float itemBase = (it.height - it.descent);
                it.y = curY + lineBaseline - itemBase + it.baselineShift;
            }
        }

        impl->lines.push_back(FlowLine{
            .y = curY,
            .width = lineW,
            .height = lineH,
            .baseline = lineBaseline,
            .itemBegin = lineItemBegin,
            .itemEnd = lineItemEnd,
        });
        maxLineWidth = std::max(maxLineWidth, lineW);
        curY += lineH;
        curX = 0.f;
        lineItemBegin = lineItemEnd;
    };

    auto pushAtomicItem = [&](FlowItem&& it) {
        it.flatStart = static_cast<int>(flatText.size());
        flatText.append(it.text);
        it.flatEnd = static_cast<int>(flatText.size());
        it.x = curX;
        curX += it.width;
        impl->items.push_back(std::move(it));
    };

    for (auto& entry : entries) {
        if (entry.hardBreak) {
            finishLine(true);
            continue;
        }
        FlowItem& it = entry.item;

        if (curX == 0.f && it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 &&
            it.url.empty() && isAllAsciiSpaces(it.text) && !impl->lines.empty()) {
            continue;
        }

        if (curX > 0.f && isFinite(limitW) && (curX + it.width > limitW + 0.5f)) {
            finishLine(false);
            if (it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 &&
                it.url.empty() && isAllAsciiSpaces(it.text)) {
                continue;
            }
        }

        // 超长无空格词元（长 URL / 窄列长标识符）字符级硬断行，杜绝溢出右边界
        if (isFinite(limitW) && limitW > 20.f && it.width > limitW + 0.5f &&
            it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 && it.text.size() > 1) {
            std::wstring remaining = std::move(it.text);
            size_t curSrc = it.sourceOffset;
            while (!remaining.empty()) {
                const float avail = std::max(20.f, limitW - curX);
                const size_t take = fitPrefixLength(opt.shaper, remaining, it.font, avail);
                FlowItem slice = it;
                slice.text = remaining.substr(0, take);
                slice.sourceOffset = curSrc;
                slice.sourceEnd = curSrc + take;
                const TextMetrics sm = measureRun(opt.shaper, slice.text, slice.font);
                slice.width = sm.width;
                slice.height = sm.height;
                slice.ascent = std::max(0.f, sm.baseline - slice.baselineShift);
                slice.descent = std::max(0.f, (sm.height - sm.baseline) + slice.baselineShift);
                pushAtomicItem(std::move(slice));
                curSrc += take;
                remaining.erase(0, take);
                if (!remaining.empty()) finishLine(false);
            }
            continue;
        }

        // 超宽行内代码胶囊在窄列/窄容器内同样支持字符级硬断行，防止单元格内容横向溢出
        if (isFinite(limitW) && limitW > 36.f && it.width > limitW + 0.5f &&
            it.kind == FlowItem::Kind::Code && it.text.size() > 1) {
            std::wstring remaining = std::move(it.text);
            size_t curSrc = it.sourceOffset;
            while (!remaining.empty()) {
                const float innerAvail = std::max(16.f, limitW - curX - it.padX * 2.f);
                const size_t take = fitPrefixLength(opt.shaper, remaining, it.font, innerAvail);
                FlowItem slice = it;
                slice.codePieces.clear();
                slice.text = remaining.substr(0, take);
                slice.sourceOffset = curSrc;
                slice.sourceEnd = curSrc + take;
                const TextMetrics sm = measureRun(opt.shaper, slice.text, slice.font);
                slice.width = sm.width + slice.padX * 2.f;
                applyPillMetrics(slice, sm.height, sm.baseline, opt.baseFont.size);
                pushAtomicItem(std::move(slice));
                curSrc += take;
                remaining.erase(0, take);
                if (!remaining.empty()) finishLine(false);
            }
            continue;
        }

        pushAtomicItem(std::move(it));
    }

    if (impl->items.size() > lineItemBegin || impl->lines.empty()) {
        finishLine(true);
    }

    InlineFlowLayout out;
    out.width = maxLineWidth;
    out.height = curY;
    out.lineCount = static_cast<int>(impl->lines.size());
    out.itemCount = impl->items.size();
    out.mathCount = mathCount;
    out.flatText = std::move(flatText);
    out.impl = std::move(impl);
    return out;
}

void paintInlineFlow(Canvas& canvas, TextShaper& shaper, const InlineFlowLayout& flow, Point topLeft,
                     const InlinePaintPalette& palette, const InlinePaintState& state) {
    if (!flow.impl) return;
    const auto& impl = *flow.impl;

    // 1. 绘制选区背景
    if (state.selFrom >= 0 && state.selTo >= 0 && state.selFrom != state.selTo) {
        const auto rects = inlineSelectionRects(flow, state.selFrom, state.selTo, &shaper);
        for (const Rect& r : rects) {
            canvas.fillRect(Rect{ topLeft.x + r.x, topLeft.y + r.y, r.w, r.h }, palette.selectionBg);
        }
    }

    // 2. 逐行逐项绘制（纯 Per-Color Alpha + Clip 复用 TextLayout，零离屏 RenderPass）
    std::vector<AlphaSlice> slices;
    slices.reserve(6);
    for (const auto& line : impl.lines) {
        const float lineBaseY = topLeft.y + line.y + line.baseline;
        for (size_t k = line.itemBegin; k < line.itemEnd; ++k) {
            const auto& it = impl.items[k];
            const float drawX = topLeft.x + it.x;
            const float drawY = topLeft.y + it.y;
            const bool isLink = !it.url.empty() && it.kind != FlowItem::Kind::InlineImage &&
                                it.kind != FlowItem::Kind::ImagePlaceholder;
            const bool linkHovered = isLink && !state.hoveredUrl.empty() && state.hoveredUrl == it.url;

            const bool isPlainText = (it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0);
            const bool hasMultiSlice = isPlainText &&
                                       collectAlphaSlices(it.sourceOffset, it.sourceEnd, it.text.size(), state, slices);
            const float wholeAlpha = hasMultiSlice ? 1.f : arrivalAlphaFor(it.sourceOffset, state);

            if (it.kind == FlowItem::Kind::Math) {
#if defined(EL_HAS_MATH)
                if (it.mathFormula.ok) {
                    const Color fg = (it.customColor.a() > 0 ? it.customColor
                                    : isLink ? (linkHovered ? palette.linkHover : palette.link)
                                             : palette.text)
                                         .scaleAlpha(wholeAlpha);
                    math::paintFormula(canvas, shaper, it.mathFormula, Point{ drawX + it.padX, drawY }, fg,
                                       impl.baseFont);
                }
#endif
            } else if (it.kind == FlowItem::Kind::InlineImage) {
                Size nat = it.imageNatural;
                ImageRef imgRef{};
                if (state.imageResolver) imgRef = state.imageResolver(it.url, &nat);
                const Rect dst{ drawX + it.padX, drawY, std::max(1.f, it.width - it.padX * 2.f), it.height };
                if (imgRef.valid() && nat.w > 0.f && nat.h > 0.f) {
                    canvas.drawImage(imgRef, dst, Rect{ 0.f, 0.f, nat.w, nat.h }, wholeAlpha);
                } else {
                    canvas.fillRoundRect(dst, 4.f, palette.tagBg.scaleAlpha(wholeAlpha));
                }
            } else if (it.kind == FlowItem::Kind::Code) {
                const Rect pill{ drawX, drawY, it.width, it.height };
                const Color pillBg = ((isLink && linkHovered) ? palette.link.withAlpha(0.12f) : palette.codeBg)
                                         .scaleAlpha(wholeAlpha);
                const Color pillBorder = palette.codeBorder.scaleAlpha(wholeAlpha);
                const float pillRad = palette.codeRadius > 0.f ? palette.codeRadius : 4.f;
                canvas.fillRoundRect(pill, pillRad, pillBg);
                if (pillBorder.a() > 0) {
                    canvas.strokeRoundRect(pill, pillRad, pillBorder, std::max(0.5f, palette.codeBorderWidth));
                }
                const float textY = drawY + it.textOffsetY;
                if (!it.codePieces.empty()) {
                    for (const auto& pc : it.codePieces) {
                        if (pc.text.empty()) continue;
                        if (const TextLayout* tl = shaper.layout(pc.text, it.font, kInfinity, false, false)) {
                            const Color c = (isLink ? (linkHovered ? palette.linkHover : palette.link)
                                                    : resolveCodeToneColor(pc.tone, palette))
                                                .scaleAlpha(wholeAlpha);
                            canvas.drawText(*tl, Point{ drawX + it.padX + pc.xOffset, textY }, c);
                        }
                    }
                } else if (const TextLayout* tl = shaper.layout(it.text, it.font, kInfinity, false, false)) {
                    const Color c = (isLink ? (linkHovered ? palette.linkHover : palette.link) : palette.codeText)
                                        .scaleAlpha(wholeAlpha);
                    canvas.drawText(*tl, Point{ drawX + it.padX, textY }, c);
                }
                if (isLink && linkHovered) {
                    const float uy = drawY + it.height - 2.f;
                    canvas.drawLine(Point{ drawX + it.padX, uy }, Point{ drawX + it.width - it.padX, uy },
                                    palette.linkHover.scaleAlpha(wholeAlpha), 1.f);
                }
            } else if (it.kind == FlowItem::Kind::HtmlTag || it.kind == FlowItem::Kind::ImagePlaceholder) {
                const bool tagHovered = (it.kind == FlowItem::Kind::HtmlTag && !state.hoveredTag.empty() &&
                                         state.hoveredTag == it.tagName);
                const Rect pill{ drawX, drawY, it.width, it.height };
                const Color pillBg = (tagHovered
                                          ? (palette.tagHoverBg.a() > 0 ? palette.tagHoverBg : palette.tagBg)
                                          : palette.tagBg)
                                         .scaleAlpha(wholeAlpha);
                canvas.fillRoundRect(pill, 4.f, pillBg);
                if (palette.tagBorder.a() > 0) {
                    canvas.strokeRoundRect(pill, 4.f, palette.tagBorder.scaleAlpha(wholeAlpha), 1.f);
                }
                if (const TextLayout* tl = shaper.layout(it.text, it.font, kInfinity, false, false)) {
                    const Color c = (it.customColor.a() > 0
                                         ? it.customColor
                                         : (tagHovered && palette.tagHoverText.a() > 0 ? palette.tagHoverText
                                                                                       : palette.tagText))
                                        .scaleAlpha(wholeAlpha);
                    canvas.drawText(*tl, Point{ drawX + it.padX, drawY + it.textOffsetY }, c);
                }
            } else {
                const float decoAlpha = hasMultiSlice ? slices.back().alpha : wholeAlpha;
                if ((it.style & kStyleKbd) != 0) {
                    const Rect pill{ drawX, drawY, it.width, it.height };
                    canvas.fillRoundRect(pill, 4.f, palette.kbdBg.scaleAlpha(wholeAlpha));
                    canvas.strokeRoundRect(pill, 4.f, palette.kbdBorder.scaleAlpha(wholeAlpha), 1.f);
                    canvas.drawLine(Point{ pill.x + 3.f, pill.bottom() }, Point{ pill.right() - 3.f, pill.bottom() },
                                    palette.kbdBorder.scaleAlpha(wholeAlpha), 1.5f);
                } else if ((it.style & kStyleMark) != 0) {
                    canvas.fillRoundRect(Rect{ drawX, drawY, it.width, it.height }, 2.f,
                                         palette.markBg.scaleAlpha(decoAlpha));
                }

                Color fg = palette.text;
                if (it.customColor.a() > 0) fg = it.customColor;
                else if (isLink) fg = linkHovered ? palette.linkHover : palette.link;
                else if ((it.style & kStyleKbd) != 0) fg = palette.kbdText;
                else if ((it.style & kStyleMark) != 0 && palette.markText.a() > 0) fg = palette.markText;
                else if ((it.style & kStyleStrike) != 0) fg = palette.textMuted;

                const float textX = drawX + it.padX;
                const float textY = drawY + ((it.style & kStyleKbd) ? it.textOffsetY : 0.f);

                if (const TextLayout* tl = shaper.layout(it.text, it.font, kInfinity, false, false)) {
                    if (hasMultiSlice && slices.size() > 1) {
                        drawSlicedTextRun(canvas, shaper, *tl, Point{ textX, textY }, it.height, fg, slices);
                    } else {
                        const float singleAlpha = hasMultiSlice ? slices[0].alpha : wholeAlpha;
                        canvas.drawText(*tl, Point{ textX, textY }, fg.scaleAlpha(singleAlpha));
                    }
                }

                if ((it.style & kStyleUnderline) != 0 || linkHovered) {
                    const float uy = lineBaseY + it.baselineShift + 2.f;
                    canvas.drawLine(Point{ drawX, uy }, Point{ drawX + it.width, uy }, fg.scaleAlpha(decoAlpha), 1.f);
                }
                if ((it.style & kStyleStrike) != 0) {
                    const float sy = drawY + it.height * 0.52f;
                    canvas.drawLine(Point{ drawX, sy }, Point{ drawX + it.width, sy }, fg.scaleAlpha(decoAlpha), 1.f);
                }
            }
        }
    }

    // 3. 流式输出末尾柔和呼吸圆点光标（纯绘制期驱动，零布局重排）
    if (state.showStreamingCaret && !impl.lines.empty()) {
        const auto& lastLine = impl.lines.back();
        const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(state.nowMs) * 0.0056f);
        const float coreAlpha = 0.42f + 0.53f * pulse;
        const float haloAlpha = 0.10f + 0.14f * pulse;
        const float dotD = std::clamp(impl.baseFont.size * 0.40f, 5.f, 7.f);
        const float haloD = dotD + 5.f + 2.f * pulse;
        float cx = topLeft.x + lastLine.width + dotD * 0.5f + 4.f;
        if (isFinite(state.caretMaxX)) {
            cx = std::min(cx, state.caretMaxX - haloD * 0.5f);
        }
        const float cy = topLeft.y + lastLine.y + lastLine.baseline - impl.baseFont.size * 0.34f;
        const Color baseCol = state.caretColor.a() > 0 ? state.caretColor : palette.link;
        canvas.fillEllipse(Rect{ cx - haloD * 0.5f, cy - haloD * 0.5f, haloD, haloD },
                           baseCol.withAlpha(haloAlpha));
        canvas.fillEllipse(Rect{ cx - dotD * 0.5f, cy - dotD * 0.5f, dotD, dotD },
                           baseCol.withAlpha(coreAlpha));
        if (state.needsCaretPulse) {
            *state.needsCaretPulse = true;
        } else if (state.needsNextFrame) {
            *state.needsNextFrame = true;
        }
    }
}

InlineHitResult hitTestInlineFlow(const InlineFlowLayout& flow, Point localPos, TextShaper* shaper) {
    InlineHitResult res;
    if (!flow.impl || flow.impl->lines.empty()) return res;
    const auto& impl = *flow.impl;

    size_t lo = 0;
    size_t hi = impl.lines.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (localPos.y < impl.lines[mid].y + impl.lines[mid].height) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    if (lo >= impl.lines.size()) lo = impl.lines.size() - 1;
    const auto& line = impl.lines[lo];
    if (localPos.y < line.y - 6.f || localPos.y > line.y + line.height + 6.f) {
        // 跨段拖选越过首尾行时仍给出合法钳制索引
        if (localPos.y < impl.lines.front().y) {
            res.hit = true;
            res.flatIndex = 0;
        } else if (localPos.y > impl.lines.back().y + impl.lines.back().height) {
            res.hit = true;
            res.flatIndex = static_cast<int>(flow.flatText.size());
        }
        return res;
    }

    const bool inLineVertical = (localPos.y >= line.y && localPos.y <= line.y + line.height);

    for (size_t k = line.itemBegin; k < line.itemEnd; ++k) {
        const auto& it = impl.items[k];
        if (localPos.x >= it.x && localPos.x <= it.x + it.width) {
            res.hit = true;
            res.itemRect = Rect{ it.x, it.y, it.width, it.height };
            const int len = std::max(0, it.flatEnd - it.flatStart);
            if (shaper && it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 && len > 1) {
                if (const TextLayout* tl = shaper->layout(it.text, it.font, kInfinity, false, false)) {
                    const int localIdx = std::clamp(shaper->hitTest(*tl, Point{ localPos.x - it.x, 4.f }), 0, len);
                    res.flatIndex = it.flatStart + localIdx;
                } else {
                    res.flatIndex = it.flatStart;
                }
            } else if (len > 0 && it.width > 0.5f) {
                const float ratio = std::clamp((localPos.x - it.x) / it.width, 0.f, 1.f);
                res.flatIndex = it.flatStart + static_cast<int>(std::lround(ratio * static_cast<float>(len)));
            } else {
                res.flatIndex = it.flatStart;
            }
            // 仅当指针垂直落在行内范围时才判定为命中元素，避免越过首尾行容差区误触链接或显示文本光标
            if (inLineVertical) {
                res.onItem = true;
                if (!it.url.empty() && it.kind != FlowItem::Kind::ImagePlaceholder &&
                    it.kind != FlowItem::Kind::InlineImage) {
                    res.isLink = true;
                    res.url = it.url;
                    res.title = it.title;
                } else if (it.kind == FlowItem::Kind::ImagePlaceholder || it.kind == FlowItem::Kind::InlineImage) {
                    res.isImage = true;
                    res.url = it.url;
                    res.title = it.title;
                } else if (it.kind == FlowItem::Kind::HtmlTag) {
                    res.isHtmlTag = true;
                    res.tagName = it.tagName;
                    res.title = it.text;
                }
            }
            return res;
        }
    }

    if (line.itemEnd > line.itemBegin) {
        res.hit = true;
        if (localPos.x < impl.items[line.itemBegin].x) {
            res.flatIndex = impl.items[line.itemBegin].flatStart;
        } else {
            res.flatIndex = impl.items[line.itemEnd - 1].flatEnd;
        }
    }
    return res;
}

std::vector<Rect> inlineSelectionRects(const InlineFlowLayout& flow, int from, int to, TextShaper* shaper) {
    std::vector<Rect> out;
    if (!flow.impl) return out;
    const int lo = std::min(from, to);
    const int hi = std::max(from, to);
    if (hi <= lo) return out;

    const auto& impl = *flow.impl;
    for (const auto& line : impl.lines) {
        float minX = kInfinity;
        float maxX = -kInfinity;
        for (size_t k = line.itemBegin; k < line.itemEnd; ++k) {
            const auto& it = impl.items[k];
            if (it.flatEnd <= lo || it.flatStart >= hi) continue;
            const int len = std::max(1, it.flatEnd - it.flatStart);
            const int s0 = std::max(lo, it.flatStart) - it.flatStart;
            const int s1 = std::min(hi, it.flatEnd) - it.flatStart;
            float x0 = it.x;
            float x1 = it.x + it.width;
            if (s0 > 0 || s1 < len) {
                if (shaper && it.kind == FlowItem::Kind::Text && (it.style & kStyleKbd) == 0 && len > 1) {
                    if (const TextLayout* tl = shaper->layout(it.text, it.font, kInfinity, false, false)) {
                        const auto rects = shaper->selectionRects(*tl, s0, s1);
                        if (!rects.empty()) {
                            x0 = it.x + rects.front().x;
                            x1 = it.x + rects.back().right();
                        }
                    }
                } else {
                    x0 = it.x + it.width * (static_cast<float>(s0) / static_cast<float>(len));
                    x1 = it.x + it.width * (static_cast<float>(s1) / static_cast<float>(len));
                }
            }
            minX = std::min(minX, x0);
            maxX = std::max(maxX, x1);
        }
        if (maxX > minX) {
            out.push_back(Rect{ minX, line.y + 1.f, maxX - minX, std::max(1.f, line.height - 2.f) });
        }
    }
    return out;
}

}  // namespace el::markdown
