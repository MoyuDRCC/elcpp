// 富文本标签排版器：支持多行 (<br> / \n)、轻 Markdown (**粗体** / *斜体* / `代码`) 与 $$...$$ KaTeX 公式混排。
#include "mermaid_ir.h"

#include <algorithm>
#include <cmath>

namespace el::mermaid::detail {
namespace {

FontSpec fontForRun(const FontSpec& base, LabelRun::Kind kind) {
    FontSpec f = base;
    switch (kind) {
    case LabelRun::Kind::Bold:
        f.weight = 700;
        break;
    case LabelRun::Kind::Code:
        f.family = L"Consolas";
        f.size = std::max(10.f, base.size * 0.92f);
        break;
    case LabelRun::Kind::Italic:
    case LabelRun::Kind::Text:
    case LabelRun::Kind::Math:
    default:
        break;
    }
    return f;
}

// 将单行文本解析为 Text / Bold / Italic / Code / Math 片段（保留 $$...$$ 内原始反斜杠）
void tokenizeInlineRuns(std::wstring_view line, std::vector<LabelRun>& out) {
    const size_t n = line.size();
    size_t i = 0;
    std::wstring plainBuf;

    auto flushPlain = [&] {
        if (!plainBuf.empty()) {
            out.push_back(LabelRun{ .kind = LabelRun::Kind::Text, .text = std::move(plainBuf) });
            plainBuf.clear();
        }
    };

    while (i < n) {
        // 1. $$...$$ 数学公式（对齐 Mermaid katexRegex = /\$\$(.*?)\$\$/g）
        if (i + 1 < n && line[i] == L'$' && line[i + 1] == L'$') {
            const size_t close = line.find(L"$$", i + 2);
            if (close != std::wstring_view::npos && close > i + 2) {
                flushPlain();
                std::wstring latex(line.substr(i + 2, close - (i + 2)));
                out.push_back(LabelRun{ .kind = LabelRun::Kind::Math, .text = std::move(latex) });
                i = close + 2;
                continue;
            }
        }
        // 2. `inline code`
        if (line[i] == L'`') {
            const size_t close = line.find(L'`', i + 1);
            if (close != std::wstring_view::npos && close > i + 1) {
                flushPlain();
                out.push_back(LabelRun{ .kind = LabelRun::Kind::Code,
                                        .text = std::wstring(line.substr(i + 1, close - (i + 1))) });
                i = close + 1;
                continue;
            }
        }
        // 3. **bold**
        if (i + 1 < n && line[i] == L'*' && line[i + 1] == L'*') {
            const size_t close = line.find(L"**", i + 2);
            if (close != std::wstring_view::npos && close > i + 2) {
                flushPlain();
                out.push_back(LabelRun{ .kind = LabelRun::Kind::Bold,
                                        .text = std::wstring(line.substr(i + 2, close - (i + 2))) });
                i = close + 2;
                continue;
            }
        }
        // 4. *italic*（避免误匹配乘号两端空白）
        if (line[i] == L'*' && i + 1 < n && line[i + 1] != L' ' && line[i + 1] != L'*') {
            const size_t close = line.find(L'*', i + 1);
            if (close != std::wstring_view::npos && close > i + 1 && line[close - 1] != L' ') {
                flushPlain();
                out.push_back(LabelRun{ .kind = LabelRun::Kind::Italic,
                                        .text = std::wstring(line.substr(i + 1, close - (i + 1))) });
                i = close + 1;
                continue;
            }
        }
        plainBuf.push_back(line[i]);
        ++i;
    }
    flushPlain();
}

// 拆行：支持 \n、\r\n、字面量 \n（非公式区间内）、<br>、<br/>、<br />
std::vector<std::wstring> splitRichLines(std::wstring_view raw) {
    std::vector<std::wstring> lines;
    std::wstring cur;
    const size_t n = raw.size();
    bool inMath = false;

    for (size_t i = 0; i < n; ++i) {
        if (i + 1 < n && raw[i] == L'$' && raw[i + 1] == L'$') {
            inMath = !inMath;
            cur.append(L"$$");
            ++i;
            continue;
        }
        if (!inMath) {
            if (raw[i] == L'\r') {
                if (i + 1 < n && raw[i + 1] == L'\n') ++i;
                lines.push_back(std::move(cur));
                cur.clear();
                continue;
            }
            if (raw[i] == L'\n') {
                lines.push_back(std::move(cur));
                cur.clear();
                continue;
            }
            if (raw[i] == L'\\' && i + 1 < n && raw[i + 1] == L'n') {
                lines.push_back(std::move(cur));
                cur.clear();
                ++i;
                continue;
            }
            if (raw[i] == L'<') {
                // 匹配 <br>, <br/>, <br />（大小写不敏感）
                size_t j = i + 1;
                while (j < n && raw[j] == L' ') ++j;
                if (j + 1 < n && (raw[j] == L'b' || raw[j] == L'B') &&
                    (raw[j + 1] == L'r' || raw[j + 1] == L'R')) {
                    size_t k = j + 2;
                    while (k < n && (raw[k] == L' ' || raw[k] == L'/')) ++k;
                    if (k < n && raw[k] == L'>') {
                        lines.push_back(std::move(cur));
                        cur.clear();
                        i = k;
                        continue;
                    }
                }
            }
        }
        cur.push_back(raw[i]);
    }
    if (!cur.empty() || !lines.empty()) {
        lines.push_back(std::move(cur));
    }
    return lines;
}

TextMetrics measureFallback(const std::wstring& text, const FontSpec& font, float maxWidth,
                            bool wrap, TextShaper* shaper) {
    if (shaper) {
        return shaper->measure(text, font, maxWidth, wrap);
    }
    // 无 TextShaper 时的确定性纯 CPU 近似（用于无头单元测试）
    float w = 0.f;
    for (wchar_t ch : text) {
        w += (ch > 0x7F) ? font.size : font.size * 0.56f;
    }
    const float lineH = font.lineHeight > 0.f ? font.lineHeight : font.size * 1.35f;
    if (wrap && isFinite(maxWidth) && maxWidth > font.size && w > maxWidth) {
        const int lines = std::max(1, static_cast<int>(std::ceil(w / maxWidth)));
        return { maxWidth, lineH * static_cast<float>(lines), font.size * 0.85f, lines };
    }
    return { w, lineH, font.size * 0.85f, 1 };
}

}  // namespace

RichLabel buildRichLabel(std::wstring_view text, const FontSpec& baseFont, float maxWidth,
                         TextShaper* shaper) {
    RichLabel out;
    out.raw = decodeHtmlEntities(text);
    if (out.raw.empty()) return out;

    const float limitW = (isFinite(maxWidth) && maxWidth > 20.f) ? maxWidth : kInfinity;
    const auto rawLines = splitRichLines(out.raw);
    const float defaultLineH = baseFont.lineHeight > 0.f ? baseFont.lineHeight : baseFont.size * 1.38f;
    const float lineGap = 3.f;

    for (const std::wstring& rawLine : rawLines) {
        if (rawLine.empty()) {
            LabelLine emptyLine;
            emptyLine.height = defaultLineH * 0.65f;
            emptyLine.ascent = emptyLine.height * 0.8f;
            emptyLine.descent = emptyLine.height * 0.2f;
            out.lines.push_back(std::move(emptyLine));
            continue;
        }

        std::vector<LabelRun> runs;
        tokenizeInlineRuns(rawLine, runs);

        // 单纯文本行直接交由 TextShaper 走原生自动折行，中文/英文断行最精准
        if (runs.size() == 1 && runs[0].kind != LabelRun::Kind::Math) {
            auto& r = runs[0];
            const FontSpec rf = fontForRun(baseFont, r.kind);
            const TextMetrics tm = measureFallback(r.text, rf, limitW, isFinite(limitW), shaper);
            r.width = tm.width + (r.kind == LabelRun::Kind::Code ? 8.f : 0.f);
            r.height = std::max(defaultLineH, tm.height);
            r.ascent = tm.baseline > 0.f ? tm.baseline : r.height * 0.8f;
            r.descent = std::max(0.f, r.height - r.ascent);

            LabelLine ll;
            ll.width = r.width;
            ll.height = r.height;
            ll.ascent = r.ascent;
            ll.descent = r.descent;
            ll.runs.push_back(std::move(r));
            out.lines.push_back(std::move(ll));
            continue;
        }

        // 含公式或混排的逻辑行：逐段测量并按基线对齐
        const bool soloMath = (runs.size() == 1 && runs[0].kind == LabelRun::Kind::Math);
        LabelLine ll;
        for (auto& r : runs) {
            if (r.kind == LabelRun::Kind::Math) {
                ++out.formulaCount;
#if defined(EL_HAS_MATH)
                el::math::CompileOptions mopt;
                mopt.displayMode = soloMath;
                mopt.baseFontSize = baseFont.size;
                mopt.maxWidth = limitW;
                mopt.shaper = shaper;
                mopt.fallbackUiFont = baseFont;
                r.formula = el::math::compileFormula(r.text, mopt);
                if (r.formula.ok) {
                    r.width = r.formula.metrics.width;
                    r.ascent = std::max(r.formula.metrics.baseline, r.formula.metrics.height);
                    r.descent = std::max(0.f, r.formula.metrics.totalHeight() - r.ascent);
                    r.height = r.ascent + r.descent;
                } else {
                    const TextMetrics tm = measureFallback(r.text, baseFont, limitW, false, shaper);
                    r.width = tm.width;
                    r.height = std::max(defaultLineH, tm.height);
                    r.ascent = tm.baseline > 0.f ? tm.baseline : r.height * 0.8f;
                    r.descent = std::max(0.f, r.height - r.ascent);
                }
#else
                const TextMetrics tm = measureFallback(r.text, baseFont, limitW, false, shaper);
                r.width = tm.width;
                r.height = std::max(defaultLineH, tm.height);
                r.ascent = tm.baseline > 0.f ? tm.baseline : r.height * 0.8f;
                r.descent = std::max(0.f, r.height - r.ascent);
#endif
            } else {
                const FontSpec rf = fontForRun(baseFont, r.kind);
                const TextMetrics tm = measureFallback(r.text, rf, kInfinity, false, shaper);
                r.width = tm.width + (r.kind == LabelRun::Kind::Code ? 8.f : 0.f);
                r.height = std::max(defaultLineH, tm.height);
                r.ascent = tm.baseline > 0.f ? tm.baseline : r.height * 0.8f;
                r.descent = std::max(0.f, r.height - r.ascent);
            }
            ll.width += r.width;
            ll.ascent = std::max(ll.ascent, r.ascent);
            ll.descent = std::max(ll.descent, r.descent);
            ll.runs.push_back(std::move(r));
        }
        ll.height = std::max(defaultLineH, ll.ascent + ll.descent);
        out.lines.push_back(std::move(ll));
    }

    for (size_t i = 0; i < out.lines.size(); ++i) {
        out.width = std::max(out.width, out.lines[i].width);
        out.height += out.lines[i].height;
        if (i + 1 < out.lines.size()) out.height += lineGap;
    }
    return out;
}

void paintRichLabel(Canvas& canvas, TextShaper& shaper, const RichLabel& label,
                    const Rect& box, Color color, const FontSpec& baseFont, Align hAlign) {
    if (label.lines.empty()) return;

    const float lineGap = 3.f;
    float y = box.y + std::max(0.f, (box.h - label.height) * 0.5f);

    for (const auto& line : label.lines) {
        float x = box.x;
        if (hAlign == Align::Center) {
            x = box.x + (box.w - line.width) * 0.5f;
        } else if (hAlign == Align::End) {
            x = box.right() - line.width;
        }

        const bool singleTextWrap = (line.runs.size() == 1 && line.runs[0].kind != LabelRun::Kind::Math);
        for (const auto& r : line.runs) {
            if (r.kind == LabelRun::Kind::Math) {
#if defined(EL_HAS_MATH)
                if (r.formula.ok) {
                    const float ry = y + (line.ascent - r.ascent);
                    el::math::paintFormula(canvas, shaper, r.formula, Point{ x, ry }, color, baseFont);
                    x += r.width;
                    continue;
                }
#endif
                const TextLayout* tl = shaper.layout(r.text, baseFont, kInfinity, false, false);
                if (tl) {
                    const float ry = y + (line.ascent - r.ascent);
                    canvas.drawText(*tl, Point{ x, ry }, color);
                }
                x += r.width;
            } else {
                const FontSpec rf = fontForRun(baseFont, r.kind);
                if (r.kind == LabelRun::Kind::Code) {
                    const Rect pill{ x, y + 1.f, r.width, std::max(12.f, line.height - 2.f) };
                    canvas.fillRoundRect(pill, 3.f, color.withAlpha(0.10f));
                }
                const float padX = (r.kind == LabelRun::Kind::Code) ? 4.f : 0.f;
                const float maxW = singleTextWrap ? std::max(10.f, r.width + 1.f - padX * 2.f) : kInfinity;
                const TextLayout* tl = shaper.layout(r.text, rf, maxW, singleTextWrap, false);
                if (tl) {
                    const float ry = singleTextWrap ? y : (y + (line.ascent - r.ascent));
                    canvas.drawText(*tl, Point{ x + padX, ry }, color);
                }
                x += r.width;
            }
        }
        y += line.height + lineGap;
    }
}

}  // namespace el::mermaid::detail
