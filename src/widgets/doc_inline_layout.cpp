// Word / PPT 共享多段富文本行折行器、选区命中、公式/行内图混排与绘制原语实现。
#include "doc_inline_layout.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#if defined(EL_HAS_MATH)
#include "el/math/formula.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace el::ui::doc_detail {
namespace {

using ooxml::DocHAlign;
using ooxml::DocUnderline;
using ooxml::InlineItem;
using ooxml::InlineKind;
using ooxml::ParagraphBlock;
using ooxml::RunStyle;

inline bool isHighSurrogate(wchar_t ch) noexcept { return ch >= 0xD800 && ch <= 0xDBFF; }
inline bool isLowSurrogate(wchar_t ch) noexcept { return ch >= 0xDC00 && ch <= 0xDFFF; }

inline size_t codePointUnitLen(const std::wstring& s, size_t offset) noexcept {
    return (offset + 1u < s.size() && isHighSurrogate(s[offset]) && isLowSurrogate(s[offset + 1u])) ? 2u : 1u;
}

inline uint32_t decodeCodePoint(const std::wstring& s, size_t offset, size_t* outStep) noexcept {
    if (offset + 1u < s.size() && isHighSurrogate(s[offset]) && isLowSurrogate(s[offset + 1u])) {
        *outStep = 2u;
        return 0x10000u + ((static_cast<uint32_t>(s[offset] - 0xD800) << 10) |
                           static_cast<uint32_t>(s[offset + 1u] - 0xDC00));
    }
    *outStep = 1u;
    return static_cast<uint32_t>(s[offset]);
}

// 判断码点是否属于东亚 CJK 区间（含全角符号、假名、谚文及代理对扩展区）
inline bool isCjkCodePoint(uint32_t cp) noexcept {
    return (cp >= 0x2E80u && cp <= 0x9FFFu) || (cp >= 0xAC00u && cp <= 0xD7AFu) ||
           (cp >= 0xF900u && cp <= 0xFAFFu) || (cp >= 0xFF00u && cp <= 0xFFEFu) ||
           (cp >= 0x20000u && cp <= 0x3FFFFu);
}

inline bool isAsciiWordChar(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
           (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-';
}

float calcFontDip(const RunStyle& st, float scale) noexcept {
    const float pt = (st.sizePt > 0.f) ? st.sizePt : 10.5f;
    float dip = pt * (96.f / 72.f) * scale;
    if (st.vertAlign != 0) dip *= 0.72f;
    return std::clamp(dip, 0.5f, 256.f);
}

// 在局部栈构造 FontSpec（familyOwner 为空时回退 baseFont.family，绝不跨容器保存 c_str()）
FontSpec makeLocalFont(const FontSpec& baseFont, const std::wstring& familyOwner,
                       float sizeDip, int weight, bool italic) noexcept {
    FontSpec fs = baseFont;
    fs.family = familyOwner.empty() ? baseFont.family : familyOwner.c_str();
    fs.size = std::clamp(sizeDip, 1.f, 256.f);
    fs.weight = weight;
    fs.italic = italic;
    fs.lineHeight = 0.f;
    fs.letterSpacing = 0.f;
    fs.tabularNums = false;
    return fs;
}

TextMetrics measureTextSafe(TextShaper* ts, const std::wstring& text, const FontSpec& fs, bool skipTiny) {
    if (text.empty()) return TextMetrics{ 0.f, fs.size * 1.2f, fs.size * 0.92f, 1 };
    if (!ts || (skipTiny && fs.size < 2.2f)) {
        return TextMetrics{ static_cast<float>(text.size()) * fs.size * 0.56f, fs.size * 1.2f, fs.size * 0.92f, 1 };
    }
    return ts->measure(text, fs, kInfinity, false);
}

struct ScriptChunk {
    std::wstring text;
    std::wstring fontFamily;
};

enum class ScriptKind : uint8_t { Neutral = 0, Latin = 1, Cjk = 2 };

ScriptKind classifyCodePoint(uint32_t cp) noexcept {
    if (isCjkCodePoint(cp)) return ScriptKind::Cjk;
    // 空白、数字及通用标点/引号/破折号视为中立字符，继承相邻强脚本避免无谓切段
    if (cp <= 0x20u || (cp >= '0' && cp <= '9') ||
        (cp >= 0x21u && cp <= 0x2Fu) || (cp >= 0x3Au && cp <= 0x40u) ||
        (cp >= 0x5Bu && cp <= 0x60u) || (cp >= 0x7Bu && cp <= 0x7Eu) ||
        (cp >= 0x2000u && cp <= 0x206Fu)) {
        return ScriptKind::Neutral;
    }
    return ScriptKind::Latin;
}

// 按 CJK / Latin 双脚本切分文本：中立字符继承相邻强脚本，避免中文句中遇空格/标点/数字反复切段
std::vector<ScriptChunk> splitByScript(const std::wstring& text, const RunStyle& style) {
    std::vector<ScriptChunk> chunks;
    if (text.empty()) return chunks;
    if (style.eastAsiaFamily.empty() || style.family == style.eastAsiaFamily) {
        chunks.push_back(ScriptChunk{ text, !style.family.empty() ? style.family : style.eastAsiaFamily });
        return chunks;
    }
    // 探测首个强脚本方向作为开头中立字符的默认归属
    bool curCjk = false;
    for (size_t k = 0; k < text.size();) {
        size_t st = 1u;
        const ScriptKind sk = classifyCodePoint(decodeCodePoint(text, k, &st));
        if (sk != ScriptKind::Neutral) { curCjk = (sk == ScriptKind::Cjk); break; }
        k += st;
    }
    size_t start = 0u;
    for (size_t i = 0; i < text.size();) {
        size_t step = 1u;
        const ScriptKind sk = classifyCodePoint(decodeCodePoint(text, i, &step));
        if (sk != ScriptKind::Neutral) {
            const bool nextCjk = (sk == ScriptKind::Cjk);
            if (nextCjk != curCjk && i > start) {
                chunks.push_back(ScriptChunk{ text.substr(start, i - start),
                                              curCjk ? style.eastAsiaFamily : style.family });
                start = i;
            }
            curCjk = nextCjk;
        }
        i += step;
    }
    if (start < text.size()) {
        chunks.push_back(ScriptChunk{ text.substr(start), curCjk ? style.eastAsiaFamily : style.family });
    }
    return chunks;
}

#if defined(EL_HAS_MATH)
// 线程局部小型公式编译缓存（绑定 TextShaper::cacheEpoch()，DPI 切换或全局清缓存时自动失效）
math::CompiledFormula compileFormulaCached(const std::wstring& latex, float fontSizeDip,
                                           float maxWidth, TextShaper* ts, const FontSpec& fallbackFont) {
    struct Entry {
        std::wstring latex;
        std::wstring uiFamily;
        uint64_t shaperEpoch = 0;
        int fontSizeCenti = 0;
        int maxWidthInt = 0;
        math::CompiledFormula compiled;
    };
    thread_local std::vector<Entry> cache;
    const uint64_t epoch = ts ? ts->cacheEpoch() : 0ull;
    if (!cache.empty() && cache.front().shaperEpoch != epoch) cache.clear();
    const std::wstring fam = fallbackFont.family ? std::wstring(fallbackFont.family) : std::wstring{};
    const int sizeKey = static_cast<int>(std::lround(fontSizeDip * 100.f));
    const int widthKey = isFinite(maxWidth) ? static_cast<int>(std::lround(maxWidth)) : -1;

    for (const Entry& e : cache) {
        if (e.shaperEpoch == epoch && e.fontSizeCenti == sizeKey && e.maxWidthInt == widthKey &&
            e.latex == latex && e.uiFamily == fam) {
            return e.compiled;
        }
    }
    math::CompileOptions co;
    co.displayMode = false;
    co.baseFontSize = std::clamp(fontSizeDip, 4.f, 128.f);
    co.maxWidth = isFinite(maxWidth) ? std::max(16.f, maxWidth) : kInfinity;
    co.shaper = ts;
    co.fallbackUiFont = fallbackFont;
    math::CompiledFormula compiled = math::compileFormula(latex, co);
    if (cache.size() >= 64u) cache.erase(cache.begin());
    cache.push_back(Entry{ latex, fam, epoch, sizeKey, widthKey, compiled });
    return compiled;
}
#endif

// 检测列表标记是否包含 CJK 字符以优先选用东亚字体
bool containsCjk(std::wstring_view s) noexcept {
    for (wchar_t ch : s) {
        const uint32_t u = static_cast<uint32_t>(ch);
        if ((u >= 0x3000u && u <= 0x9FFFu) || (u >= 0xF900u && u <= 0xFAFFu) || (u >= 0xFF00u && u <= 0xFFEFu)) {
            return true;
        }
    }
    return false;
}

}  // namespace

LaidOutParagraph layoutParagraph(const ParagraphBlock& para, const InlineLayoutConfig& opt) {
    LaidOutParagraph out;
    const float scale = std::max(0.05f, opt.scale);
    TextShaper* ts = shaperOrNull();
    const FontSpec baseFont = Tok::font(Tk::kFontBase);
    const FontSpec monoFont = Tok::font(Tk::kFontMono);

    // 预计算列表标记宽度：当 indentLeftDip 为 0 或小于标记宽时自动抬高正文左起点，防止编号与文字重叠
    float markerMeasuredW = 0.f;
    if (!para.listMarker.empty()) {
        const RunStyle& ms = (para.markerStyle.sizePt > 0.f)
            ? para.markerStyle
            : (!para.inlines.empty() ? para.inlines.front().style : para.markerStyle);
        const float mDip = calcFontDip(ms, scale);
        const bool cjkMarker = containsCjk(para.listMarker);
        const std::wstring& mFam = cjkMarker
            ? (!ms.eastAsiaFamily.empty() ? ms.eastAsiaFamily : ms.family)
            : (!ms.family.empty() ? ms.family : ms.eastAsiaFamily);
        const FontSpec mFs = makeLocalFont(baseFont, mFam, mDip, ms.bold ? 700 : 400, ms.italic);
        markerMeasuredW = measureTextSafe(ts, para.listMarker, mFs, false).width;
    }

    const float rawIndentL = std::max(0.f, para.style.indentLeftDip * scale);
    const float minMarkerIndent = para.listMarker.empty() ? 0.f : (markerMeasuredW + 6.f * scale);
    const float indentL = std::max(rawIndentL, std::min(minMarkerIndent, std::max(0.f, opt.maxWidth * 0.45f)));
    const float indentR = std::max(0.f, para.style.indentRightDip * scale);
    // 有底纹或任意方向边框时提供合理内边距，避免引用块文字贴死边框线
    const bool hasShading = (para.style.shadingArgb != 0u);
    const float boxPadL = (!para.style.border.left.empty())
                              ? std::max(para.style.border.left.spaceDip, 10.f) * scale
                              : (hasShading ? 8.f * scale : 0.f);
    const float boxPadR = (!para.style.border.right.empty())
                              ? std::max(para.style.border.right.spaceDip, 10.f) * scale
                              : (hasShading ? 8.f * scale : 0.f);
    const float boxPadV = (hasShading || !para.style.border.empty()) ? 5.f * scale : 0.f;

    out.boxX = indentL;
    out.boxW = std::max(8.f, opt.maxWidth - indentL - indentR);
    out.boxPadV = boxPadV;
    out.contentX = indentL + boxPadL;
    out.contentW = std::max(8.f, out.boxW - boxPadL - boxPadR);

    // 存在列表标记时首行正文贴齐 contentX，标记右对齐排于左侧；有边框时不探出左框外
    const float minFirstOff = (boxPadL > 0.f) ? 0.f : -indentL;
    const float firstLineOff = para.listMarker.empty()
        ? std::clamp(para.style.firstLineIndentDip * scale, minFirstOff,
                     std::max(0.f, out.contentW - 16.f))
        : 0.f;
    struct LineAcc {
        float maxAscent = 0.f;
        float maxDescent = 0.f;
        float textLineH = 0.f;
        bool hardEnded = false;
    };
    out.lines.emplace_back();
    std::vector<LineAcc> lineAccs(1u);

    auto lineStartOff = [&](size_t li) -> float { return (li == 0u) ? firstLineOff : 0.f; };
    auto curLineMaxW = [&]() -> float { return std::max(8.f, out.contentW - lineStartOff(out.lines.size() - 1u)); };
    auto startNewLine = [&](bool hard) {
        lineAccs.back().hardEnded = hard;
        out.lines.emplace_back();
        lineAccs.emplace_back();
    };
    auto pushSeg = [&](LaidOutSeg seg) {
        LaidOutLine& ln = out.lines.back();
        LineAcc& acc = lineAccs.back();
        seg.x = ln.width;
        ln.width += seg.width;
        const float asc = (seg.kind == InlineKind::Image) ? seg.height : seg.baseline;
        const float desc = (seg.kind == InlineKind::Image) ? 0.f : std::max(0.f, seg.height - seg.baseline);
        acc.maxAscent = std::max(acc.maxAscent, asc);
        acc.maxDescent = std::max(acc.maxDescent, desc);
        if (seg.kind != InlineKind::Image) acc.textLineH = std::max(acc.textLineH, seg.height);
        ln.height = std::max(ln.height, seg.height);
        ln.maxBaseline = std::max(ln.maxBaseline, asc);
        ln.segs.push_back(std::move(seg));
    };

    RunStyle defStyle;
    if (!para.inlines.empty()) defStyle = para.inlines.front().style;
    else if (!para.listMarker.empty()) defStyle = para.markerStyle;
    else if (para.emptyLineSizePt > 0.f) defStyle.sizePt = para.emptyLineSizePt;
    const float defDip = calcFontDip(defStyle, scale);
    const FontSpec defFs = makeLocalFont(baseFont, defStyle.family, defDip, defStyle.bold ? 700 : 400, defStyle.italic);
    const TextMetrics defTm = measureTextSafe(ts, L"Ag", defFs, false);
    const float defLineH = std::max(defTm.height, defDip * 1.15f);
    const float defBase = (defTm.baseline > 0.f) ? defTm.baseline : defDip * 0.9f;

    auto layoutTextPiece = [&](const std::wstring& piece, const std::wstring& family,
                               const InlineItem& item, const FontSpec& fs, float fontDip, size_t plainStart) {
        if (piece.empty()) return;
        const TextMetrics fullM = measureTextSafe(ts, piece, fs, false);
        auto makeSeg = [&](std::wstring text, const TextMetrics& m, size_t pOff) {
            LaidOutSeg seg;
            seg.kind = InlineKind::Text;
            seg.plainOffset = pOff;
            seg.plainLen = text.size();
            seg.text = std::move(text);
            seg.fontFamily = family;
            seg.hyperlinkUrl = item.hyperlinkUrl;
            seg.fontSizeDip = fontDip;
            seg.fontWeight = item.style.bold ? 700 : 400;
            seg.italic = item.style.italic;
            seg.strike = item.style.strike;
            seg.underline = item.style.underline;
            seg.vertAlign = item.style.vertAlign;
            seg.colorArgb = item.style.colorArgb;
            seg.highlightArgb = item.style.highlightArgb;
            seg.width = m.width;
            seg.height = std::max(m.height, fontDip * 1.08f);
            seg.baseline = (m.baseline > 0.f) ? m.baseline : fontDip * 0.9f;
            return seg;
        };

        if (!opt.wrap || curLineMaxW() <= 8.f || out.lines.back().width + fullM.width <= curLineMaxW() + 0.5f) {
            pushSeg(makeSeg(piece, fullM, plainStart));
            return;
        }

        size_t offset = 0u;
        while (offset < piece.size()) {
            // 软换行后的新行首跳过前导空格，避免次行出现视觉缩进错位
            if (out.lines.back().segs.empty() && offset > 0u) {
                while (offset < piece.size() && piece[offset] == L' ') ++offset;
                if (offset >= piece.size()) break;
            }
            const size_t minStep = codePointUnitLen(piece, offset);
            if (out.lines.back().width > 0.f) {
                const float rem = curLineMaxW() - out.lines.back().width;
                if (measureTextSafe(ts, piece.substr(offset, minStep), fs, false).width > rem + 0.5f) {
                    startNewLine(false);
                    continue;
                }
            }
            const float remW = std::max(8.f, curLineMaxW() - out.lines.back().width);
            if (offset == 0u && fullM.width <= remW + 0.5f) {
                pushSeg(makeSeg(piece, fullM, plainStart));
                break;
            }
            // UTF-16 代理对安全二分查找可装入当前行剩余宽度的最大前缀
            size_t lo = minStep, hi = piece.size() - offset, best = minStep;
            while (lo <= hi) {
                const size_t mid = lo + (hi - lo) / 2u;
                size_t cand = mid;
                if (offset + cand < piece.size() &&
                    isHighSurrogate(piece[offset + cand - 1u]) && isLowSurrogate(piece[offset + cand])) {
                    cand = (mid > lo) ? (mid - 1u) : (mid + 1u);
                }
                if (measureTextSafe(ts, piece.substr(offset, cand), fs, false).width <= remW + 0.5f) {
                    best = cand;
                    lo = cand + 1u;
                } else {
                    hi = (cand <= mid) ? (cand - 1u) : (mid - 1u);
                }
            }
            // 英文单词边界保护：若非行首且首词放不下则整体移到下一行，否则回退到词边界
            if (offset + best < piece.size() && best > minStep &&
                isAsciiWordChar(piece[offset + best - 1u]) && isAsciiWordChar(piece[offset + best])) {
                size_t back = best;
                while (back > minStep && isAsciiWordChar(piece[offset + back - 1u])) --back;
                if (back > minStep) {
                    best = back;
                } else if (out.lines.back().width > 0.f) {
                    startNewLine(false);
                    continue;
                }
            }
            std::wstring chunk = piece.substr(offset, best);
            const TextMetrics cm = measureTextSafe(ts, chunk, fs, false);
            pushSeg(makeSeg(std::move(chunk), cm, plainStart + offset));
            offset += best;
            if (offset < piece.size()) startNewLine(false);
        }
    };

    for (const InlineItem& item : para.inlines) {
        const float fontDip = calcFontDip(item.style, scale);
        switch (item.kind) {
            case InlineKind::Text: {
                for (size_t pos = 0u; pos <= item.text.size();) {
                    const size_t nl = item.text.find(L'\n', pos);
                    const size_t end = (nl == std::wstring::npos) ? item.text.size() : nl;
                    if (end > pos) {
                        for (const ScriptChunk& sc : splitByScript(item.text.substr(pos, end - pos), item.style)) {
                            const size_t pOff = out.plainText.size();
                            out.plainText += sc.text;
                            const FontSpec fs = makeLocalFont(baseFont, sc.fontFamily, fontDip,
                                                              item.style.bold ? 700 : 400, item.style.italic);
                            layoutTextPiece(sc.text, sc.fontFamily, item, fs, fontDip, pOff);
                        }
                    }
                    if (nl == std::wstring::npos) break;
                    out.plainText.push_back(L'\n');
                    startNewLine(true);
                    pos = nl + 1u;
                }
                break;
            }
            case InlineKind::Tab: {
                const size_t pOff = out.plainText.size();
                out.plainText.push_back(L'\t');
                const float tabStep = 32.f * scale;
                const float curPos = lineStartOff(out.lines.size() - 1u) + out.lines.back().width;
                const float tabW = std::max(4.f * scale, (std::floor(curPos / tabStep) + 1.f) * tabStep - curPos);
                LaidOutSeg seg;
                seg.kind = InlineKind::Tab;
                seg.text = L"\t";
                seg.fontSizeDip = fontDip;
                seg.width = tabW;
                seg.height = std::max(defLineH, fontDip * 1.15f);
                seg.baseline = std::max(defBase, fontDip * 0.9f);
                seg.plainOffset = pOff;
                seg.plainLen = 1u;
                pushSeg(std::move(seg));
                break;
            }
            case InlineKind::LineBreak: {
                out.plainText.push_back(L'\n');
                if (out.lines.back().height <= 0.f) {
                    out.lines.back().height = std::max(defLineH, fontDip * 1.15f);
                    out.lines.back().maxBaseline = std::max(defBase, fontDip * 0.9f);
                }
                startNewLine(true);
                break;
            }
            case InlineKind::Image: {
                float imgW = (item.widthDip > 0.f ? item.widthDip : 64.f) * scale;
                float imgH = (item.heightDip > 0.f ? item.heightDip : 48.f) * scale;
                if (imgW > out.contentW && out.contentW > 8.f) {
                    imgH *= (out.contentW / imgW);
                    imgW = out.contentW;
                }
                if (opt.wrap && out.lines.back().width > 0.f && out.lines.back().width + imgW > curLineMaxW() + 0.5f) {
                    startNewLine(false);
                }
                LaidOutSeg seg;
                seg.kind = InlineKind::Image;
                seg.hyperlinkUrl = item.hyperlinkUrl;
                seg.mediaId = item.mediaId;
                seg.width = imgW;
                seg.height = imgH;
                seg.baseline = imgH;
                seg.plainOffset = out.plainText.size();
                pushSeg(std::move(seg));
                break;
            }
            case InlineKind::Math: {
                const size_t pOff = out.plainText.size();
                out.plainText += item.text;
                float segW = 0.f, segH = 0.f, segBase = 0.f;
                bool measuredByMath = false;
#if defined(EL_HAS_MATH)
                if (fontDip >= 2.2f) {
                    const math::CompiledFormula cf = compileFormulaCached(
                        item.text, fontDip, opt.wrap ? out.contentW : kInfinity, ts, baseFont);
                    if (cf.ok) {
                        segW = cf.metrics.width + 4.f * scale;
                        segH = std::max(fontDip, cf.metrics.totalHeight()) + 2.f * scale;
                        segBase = cf.metrics.baseline + 1.f * scale;
                        measuredByMath = true;
                    }
                }
#endif
                if (!measuredByMath) {
                    const FontSpec mfs = makeLocalFont(monoFont, std::wstring{}, fontDip * 0.92f, 400, true);
                    const TextMetrics tm = measureTextSafe(
                        ts, item.text.empty() ? std::wstring(L"[Math]") : item.text, mfs, false);
                    segW = std::min(out.contentW, tm.width + 8.f * scale);
                    segH = tm.height + 4.f * scale;
                    segBase = tm.baseline + 2.f * scale;
                }
                if (opt.wrap && out.lines.back().width > 0.f && out.lines.back().width + segW > curLineMaxW() + 0.5f) {
                    startNewLine(false);
                }
                LaidOutSeg seg;
                seg.kind = InlineKind::Math;
                seg.text = item.text;
                seg.hyperlinkUrl = item.hyperlinkUrl;
                seg.fontSizeDip = fontDip;
                seg.colorArgb = item.style.colorArgb;
                seg.highlightArgb = item.style.highlightArgb;
                seg.width = segW;
                seg.height = segH;
                seg.baseline = segBase;
                seg.plainOffset = pOff;
                seg.plainLen = item.text.size();
                pushSeg(std::move(seg));
                break;
            }
            case InlineKind::Placeholder: {
                const size_t pOff = out.plainText.size();
                out.plainText += item.text;
                const std::wstring label = item.text.empty() ? std::wstring(L"[Object]") : item.text;
                const FontSpec pfs = makeLocalFont(baseFont, std::wstring{}, fontDip * 0.88f, 400, false);
                const TextMetrics tm = measureTextSafe(ts, label, pfs, false);
                float segW = (item.widthDip > 0.f) ? (item.widthDip * scale) : (tm.width + 12.f * scale);
                const float segH = (item.heightDip > 0.f) ? (item.heightDip * scale) : (tm.height + 4.f * scale);
                if (segW > out.contentW && out.contentW > 8.f) segW = out.contentW;
                if (opt.wrap && out.lines.back().width > 0.f && out.lines.back().width + segW > curLineMaxW() + 0.5f) {
                    startNewLine(false);
                }
                LaidOutSeg seg;
                seg.kind = InlineKind::Placeholder;
                seg.text = label;
                seg.hyperlinkUrl = item.hyperlinkUrl;
                seg.fontSizeDip = fontDip * 0.88f;
                seg.width = segW;
                seg.height = segH;
                seg.baseline = std::min(segH, tm.baseline + (segH - tm.height) * 0.5f);
                seg.plainOffset = pOff;
                seg.plainLen = item.text.size();
                pushSeg(std::move(seg));
                break;
            }
        }
    }

    // 计算行距（仅对纯文本行高乘以行距倍率，行内图按 maxAscent+maxDescent 排布防止巨幅留白与降部裁切）
    const float spaceBefore = std::max(0.f, para.style.spaceBeforeDip * scale);
    const float spaceAfter = std::max(0.f, para.style.spaceAfterDip * scale);
    const float lineFactor = std::max(0.5f, para.style.lineHeightFactor *
                                                (1.f - std::clamp(opt.lineReduction, 0.f, 0.5f)));
    float curY = spaceBefore + out.boxPadV;
    float firstLineAlignOff = 0.f;
    for (size_t li = 0; li < out.lines.size(); ++li) {
        LaidOutLine& ln = out.lines[li];
        const LineAcc& acc = lineAccs[li];
        const float rawAsc = (acc.maxAscent > 0.f) ? acc.maxAscent : defBase;
        const float rawDesc = (acc.maxAscent > 0.f) ? acc.maxDescent : std::max(0.f, defLineH - defBase);
        const float rawContentH = std::max(1.f, rawAsc + rawDesc);
        const float baseTextH = (acc.textLineH > 0.f) ? acc.textLineH : (ln.segs.empty() ? defLineH : 0.f);
        float lineH = std::max(rawContentH, baseTextH * lineFactor);
        if (para.style.exactLineDip > 0.f) {
            const float exH = para.style.exactLineDip * scale;
            lineH = para.style.lineRuleExact ? exH : std::max(lineH, exH);
        }
        ln.height = std::max(1.f, lineH);
        ln.maxBaseline = std::max(0.f, rawAsc + (ln.height - rawContentH) * 0.5f);
        ln.y = curY;
        curY += ln.height;

        const float startOff = lineStartOff(li);
        const float availW = std::max(0.f, out.contentW - startOff);
        float alignOff = 0.f;
        if (para.style.align == DocHAlign::Center) alignOff = std::max(0.f, (availW - ln.width) * 0.5f);
        else if (para.style.align == DocHAlign::Right) alignOff = std::max(0.f, availW - ln.width);
        if (li == 0u) firstLineAlignOff = alignOff;

        // 两端对齐仅在显式空白边界的相邻片段间分配间距，绝不在 H+₂+O / 混排紧邻片段间硬插缝隙
        if (para.style.align == DocHAlign::Justify && li + 1u < out.lines.size() &&
            !acc.hardEnded && ln.segs.size() > 1u && ln.width < availW - 1.f) {
            auto isSpaceBoundary = [&](size_t idx) -> bool {
                const auto& a = ln.segs[idx - 1u];
                const auto& b = ln.segs[idx];
                const bool aSp = (a.kind == InlineKind::Text && !a.text.empty() && a.text.back() == L' ');
                const bool bSp = (b.kind == InlineKind::Text && !b.text.empty() && b.text.front() == L' ');
                return aSp || bSp;
            };
            size_t gapCount = 0u;
            for (size_t si = 1u; si < ln.segs.size(); ++si) {
                if (isSpaceBoundary(si)) ++gapCount;
            }
            const float gap = (gapCount > 0u)
                                  ? std::min(12.f * scale, (availW - ln.width) / static_cast<float>(gapCount))
                                  : 0.f;
            float accGap = 0.f;
            for (size_t si = 0; si < ln.segs.size(); ++si) {
                if (si > 0u && gap > 0.f && isSpaceBoundary(si)) accGap += gap;
                ln.segs[si].x += startOff + alignOff + accGap;
            }
            ln.width += accGap;
        } else {
            for (size_t si = 0; si < ln.segs.size(); ++si) {
                ln.segs[si].x += startOff + alignOff;
            }
        }
    }
    out.totalHeight = curY + out.boxPadV + spaceAfter;

    // 列表标记紧随首行对齐位置右对齐贴近正文左缘（居中/右对齐 PPT 列表同步跟随）
    if (!para.listMarker.empty()) {
        out.markerX = std::max(0.f, out.boxX + firstLineAlignOff - 6.f * scale - markerMeasuredW);
        out.markerBaseline = out.lines.empty() ? (spaceBefore + out.boxPadV + defBase)
                                               : (out.lines[0].y + out.lines[0].maxBaseline);
    }
    return out;
}

void paintParagraph(Canvas& c, const ParagraphBlock& para, const LaidOutParagraph& laid,
                    Point origin, const InlinePaintStyle& opt, DocMediaCache* mediaCache,
                    size_t selStart, size_t selEnd, Color selFill) {
    const float scale = std::max(0.05f, opt.scale);
    const float renderScale = std::max(0.02f, opt.renderScale);
    TextShaper* ts = shaperOrNull();
    const FontSpec baseFont = Tok::font(Tk::kFontBase);
    const FontSpec monoFont = Tok::font(Tk::kFontMono);

    // 1. 段落底纹与边框（按暗色表面联动适配底纹并推算局部背景色）
    const float spaceBefore = std::max(0.f, para.style.spaceBeforeDip * scale);
    const float spaceAfter = std::max(0.f, para.style.spaceAfterDip * scale);
    const Rect bodyBox{ origin.x + laid.boxX, origin.y + spaceBefore,
                        laid.boxW, std::max(0.f, laid.totalHeight - spaceBefore - spaceAfter) };
    Color paraBg = opt.surfaceBg;
    if (para.style.shadingArgb != 0u && !bodyBox.empty()) {
        const Color shd = adaptDocBackgroundColor(para.style.shadingArgb, opt.surfaceBg, opt.darkAdaptive);
        c.fillRect(bodyBox, shd);
        paraBg = blendDocColorOver(shd, opt.surfaceBg);
    }
    if (!para.style.border.empty() && !bodyBox.empty()) {
        drawDocParagraphBorder(c, bodyBox, para.style.border, opt.defaultTextColor.withAlpha(0.35f),
                               opt.surfaceBg, opt.darkAdaptive, scale);
    }

    // 2. 列表标记（位于 bodyBox 外侧，背景以 opt.surfaceBg 为准）
    if (!para.listMarker.empty() && ts != nullptr) {
        const RunStyle& ms = (para.markerStyle.sizePt > 0.f)
            ? para.markerStyle
            : (!para.inlines.empty() ? para.inlines.front().style : para.markerStyle);
        const float mDip = calcFontDip(ms, scale);
        if (!opt.skipTinyText || (mDip * renderScale) >= 2.2f) {
            const bool cjkMarker = containsCjk(para.listMarker);
            const std::wstring& mFam = cjkMarker
                ? (!ms.eastAsiaFamily.empty() ? ms.eastAsiaFamily : ms.family)
                : (!ms.family.empty() ? ms.family : ms.eastAsiaFamily);
            const FontSpec mFs = makeLocalFont(baseFont, mFam, mDip, ms.bold ? 700 : 400, ms.italic);
            if (const TextLayout* mLay = ts->layout(para.listMarker, mFs, kInfinity, false, false)) {
                const Color mCol = (ms.colorArgb != 0u)
                    ? adaptDocTextColor(ms.colorArgb, opt.surfaceBg, opt.defaultTextColor, opt.darkAdaptive)
                    : (opt.darkAdaptive ? adaptDocTextColor(0xFF1F2329u, opt.surfaceBg, opt.defaultTextColor, true)
                                        : opt.defaultTextColor);
                c.drawText(*mLay, Point{ std::floor(origin.x + laid.markerX),
                                         std::floor(origin.y + laid.markerBaseline - mLay->baseline()) }, mCol);
            }
        }
    }

    const size_t s0 = std::min(selStart, selEnd);
    const size_t s1 = std::max(selStart, selEnd);
    const bool hasSel = (s1 > s0);

    // 3. 逐行绘制高亮底色、选区矩形、正文、装饰线、行内图、公式与占位框
    for (const LaidOutLine& ln : laid.lines) {
        const float lineY = origin.y + ln.y;
        for (const LaidOutSeg& seg : ln.segs) {
            const float segX = origin.x + laid.contentX + seg.x;
            const float vOff = (seg.vertAlign > 0) ? (-0.35f * ln.height)
                                                   : ((seg.vertAlign < 0) ? (0.18f * ln.height) : 0.f);
            const float segY = lineY + (ln.maxBaseline - seg.baseline) + vOff;

            Color segBg = paraBg;
            if (seg.highlightArgb != 0u && seg.width > 0.f) {
                // 字符底纹/行内灰底走暗色背景适配（高饱和荧光黄/青原样保留）
                const Color hl = adaptDocBackgroundColor(seg.highlightArgb, paraBg, opt.darkAdaptive);
                c.fillRect(Rect{ segX, lineY, seg.width, ln.height }, hl);
                segBg = blendDocColorOver(hl, paraBg);
            }
            const bool segSel = hasSel && seg.plainLen > 0u &&
                                (s0 < seg.plainOffset + seg.plainLen) && (s1 > seg.plainOffset);
            const size_t ov0 = segSel ? (std::max(s0, seg.plainOffset) - seg.plainOffset) : 0u;
            const size_t ov1 = segSel ? (std::min(s1, seg.plainOffset + seg.plainLen) - seg.plainOffset) : 0u;

            switch (seg.kind) {
                case InlineKind::Text: {
                    if (opt.skipTinyText && (seg.fontSizeDip * renderScale) < 2.2f) {
                        if (segSel) c.fillRect(Rect{ segX, lineY, seg.width, ln.height }, selFill);
                        break;
                    }
                    if (!ts || seg.text.empty()) break;
                    // 绘制瞬间在局部栈 FontSpec 绑定 seg.fontFamily.c_str()，绝不跨段缓存 TextLayout*
                    const FontSpec drawFs = makeLocalFont(baseFont, seg.fontFamily, seg.fontSizeDip,
                                                          seg.fontWeight, seg.italic);
                    const TextLayout* lay = ts->layout(seg.text, drawFs, kInfinity, false, false);
                    if (!lay) break;
                    if (segSel) {
                        for (const Rect& sr : ts->selectionRects(*lay, static_cast<int>(ov0), static_cast<int>(ov1))) {
                            if (sr.w > 0.f) c.fillRect(Rect{ segX + sr.x, lineY, sr.w, ln.height }, selFill);
                        }
                    }
                    const Color fg = (seg.colorArgb != 0u)
                        ? adaptDocTextColor(seg.colorArgb, segBg, opt.defaultTextColor, opt.darkAdaptive)
                        : (!seg.hyperlinkUrl.empty()
                               ? (opt.darkAdaptive ? adaptDocTextColor(0xFF1D4ED8u, segBg, opt.linkColor, true)
                                                   : opt.linkColor)
                               : (opt.darkAdaptive ? adaptDocTextColor(0xFF1F2329u, segBg, opt.defaultTextColor, true)
                                                   : opt.defaultTextColor));
                    const float rx = std::floor(segX);
                    const float ry = std::floor(segY);
                    c.drawText(*lay, Point{ rx, ry }, fg);
                    const DocUnderline effU = (seg.underline != DocUnderline::None)
                        ? seg.underline
                        : (!seg.hyperlinkUrl.empty() ? DocUnderline::Single : DocUnderline::None);
                    drawDocTextDecorations(c, *lay, seg.fontSizeDip, rx, ry, fg, seg.strike, effU, scale);
                    break;
                }
                case InlineKind::Tab:
                case InlineKind::LineBreak:
                    if (segSel && seg.width > 0.f) c.fillRect(Rect{ segX, lineY, seg.width, ln.height }, selFill);
                    break;
                case InlineKind::Image: {
                    const Rect dst{ std::floor(segX), std::floor(lineY + ln.maxBaseline - seg.height),
                                    seg.width, seg.height };
                    if (dst.empty()) break;
                    const ResolvedMedia rm = (mediaCache && seg.mediaId != 0u)
                        ? mediaCache->acquire(seg.mediaId)
                        : ResolvedMedia{};
                    if (rm.valid()) DocMediaCache::draw(c, rm, dst);
                    else drawDocImagePlaceholder(c, dst, opt.placeholderBg, opt.placeholderFg);
                    break;
                }
                case InlineKind::Math: {
                    if (segSel) c.fillRect(Rect{ segX, lineY, seg.width, ln.height }, selFill);
                    const Color fg = (seg.colorArgb != 0u)
                        ? adaptDocTextColor(seg.colorArgb, segBg, opt.defaultTextColor, opt.darkAdaptive)
                        : (opt.darkAdaptive ? adaptDocTextColor(0xFF1F2329u, segBg, opt.defaultTextColor, true)
                                            : opt.defaultTextColor);
                    bool painted = false;
#if defined(EL_HAS_MATH)
                    if (ts != nullptr && (!opt.skipTinyText || (seg.fontSizeDip * renderScale) >= 2.2f)) {
                        const math::CompiledFormula cf = compileFormulaCached(
                            seg.text, seg.fontSizeDip, opt.wrap ? laid.contentW : kInfinity, ts, baseFont);
                        if (cf.ok) {
                            math::paintFormula(c, *ts, cf,
                                               Point{ std::floor(segX + 2.f * scale), std::floor(segY + 1.f * scale) },
                                               fg, baseFont);
                            painted = true;
                        }
                    }
#endif
                    if (!painted) {
                        const Rect pill{ std::floor(segX), std::floor(segY), seg.width, seg.height };
                        const FontSpec mfs = makeLocalFont(monoFont, std::wstring{}, seg.fontSizeDip * 0.92f, 400, true);
                        drawDocPillLabel(c, ts, pill, seg.text.empty() ? std::wstring(L"[Math]") : seg.text,
                                         mfs, opt.placeholderBg, opt.placeholderFg, scale);
                    }
                    break;
                }
                case InlineKind::Placeholder: {
                    if (segSel) c.fillRect(Rect{ segX, lineY, seg.width, ln.height }, selFill);
                    const Rect pill{ std::floor(segX), std::floor(segY), seg.width, seg.height };
                    const FontSpec pfs = makeLocalFont(baseFont, std::wstring{}, seg.fontSizeDip, 400, false);
                    drawDocPillLabel(c, ts, pill, seg.text, pfs, opt.placeholderBg, opt.placeholderFg, scale);
                    break;
                }
            }
        }
    }
}

size_t hitTestParagraph(const LaidOutParagraph& laid, Point localPos) {
    if (laid.lines.empty()) return 0u;
    size_t targetLine = laid.lines.size() - 1u;
    if (localPos.y < laid.lines.front().y) {
        targetLine = 0u;
    } else {
        for (size_t i = 0; i < laid.lines.size(); ++i) {
            if (localPos.y < laid.lines[i].y + laid.lines[i].height) {
                targetLine = i;
                break;
            }
        }
    }
    const LaidOutLine& ln = laid.lines[targetLine];
    if (ln.segs.empty()) {
        for (size_t i = targetLine; i > 0u; --i) {
            if (!laid.lines[i - 1u].segs.empty()) {
                const LaidOutSeg& prev = laid.lines[i - 1u].segs.back();
                return std::min(laid.plainText.size(), prev.plainOffset + prev.plainLen);
            }
        }
        return 0u;
    }
    const float relX = localPos.x - laid.contentX;
    if (relX <= ln.segs.front().x) return std::min(laid.plainText.size(), ln.segs.front().plainOffset);

    TextShaper* ts = shaperOrNull();
    const FontSpec baseFont = Tok::font(Tk::kFontBase);
    for (const LaidOutSeg& seg : ln.segs) {
        if (relX < seg.x + seg.width) {
            if (seg.kind == InlineKind::Text && !seg.text.empty() && ts != nullptr) {
                const FontSpec fs = makeLocalFont(baseFont, seg.fontFamily, seg.fontSizeDip,
                                                  seg.fontWeight, seg.italic);
                if (const TextLayout* lay = ts->layout(seg.text, fs, kInfinity, false, false)) {
                    const int idx = std::clamp(ts->hitTest(*lay, Point{ relX - seg.x, seg.height * 0.5f }),
                                               0, static_cast<int>(seg.plainLen));
                    return std::min(laid.plainText.size(), seg.plainOffset + static_cast<size_t>(idx));
                }
            }
            const size_t pos = (relX < seg.x + seg.width * 0.5f) ? seg.plainOffset : (seg.plainOffset + seg.plainLen);
            return std::min(laid.plainText.size(), pos);
        }
    }
    const LaidOutSeg& last = ln.segs.back();
    return std::min(laid.plainText.size(), last.plainOffset + last.plainLen);
}

bool hitTestParagraphLink(const LaidOutParagraph& laid, Point localPos, std::wstring* outUrl) {
    const float relX = localPos.x - laid.contentX;
    for (const LaidOutLine& ln : laid.lines) {
        if (localPos.y < ln.y || localPos.y >= ln.y + ln.height) continue;
        for (const LaidOutSeg& seg : ln.segs) {
            if (!seg.hyperlinkUrl.empty() && relX >= seg.x && relX < seg.x + seg.width) {
                if (outUrl != nullptr) *outUrl = seg.hyperlinkUrl;
                return true;
            }
        }
        break;
    }
    return false;
}

std::wstring extractParagraphPlainText(const ParagraphBlock& para) {
    std::wstring out;
    for (const InlineItem& item : para.inlines) {
        switch (item.kind) {
            case InlineKind::Text:
            case InlineKind::Math:
            case InlineKind::Placeholder: out += item.text; break;
            case InlineKind::Tab: out.push_back(L'\t'); break;
            case InlineKind::LineBreak: out.push_back(L'\n'); break;
            case InlineKind::Image: break;
        }
    }
    return out;
}

}  // namespace el::ui::doc_detail
