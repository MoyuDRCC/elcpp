// SpreadsheetView 文本/富文本排版、换行高度测量、自适应列宽与跨格溢出绘制实现。
#include "spreadsheet_internal.h"

#include "el/core/theme.h"
#include "el/core/tokens.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace el::ui::spreadsheet_detail {
namespace {

using spreadsheet::Cell;
using spreadsheet::CellFont;
using spreadsheet::CellStyle;
using spreadsheet::CellValueType;
using spreadsheet::HAlign;
using spreadsheet::MergedRange;
using spreadsheet::RichTextRun;
using spreadsheet::Sheet;
using spreadsheet::UnderlineStyle;
using spreadsheet::VAlign;
using spreadsheet::Workbook;

inline bool isHighSurrogate(wchar_t ch) noexcept {
    return ch >= 0xD800 && ch <= 0xDBFF;
}

inline bool isLowSurrogate(wchar_t ch) noexcept {
    return ch >= 0xDC00 && ch <= 0xDFFF;
}

inline size_t codePointUnitLen(const std::wstring& s, size_t offset) noexcept {
    return (offset + 1 < s.size() && isHighSurrogate(s[offset]) && isLowSurrogate(s[offset + 1])) ? 2u : 1u;
}

float computeVerticalY(const Rect& inner, float contentH, VAlign vAlign) noexcept {
    if (contentH >= inner.h) return inner.y;
    switch (vAlign) {
        case VAlign::Top: return inner.y;
        case VAlign::Middle: return inner.y + (inner.h - contentH) * 0.5f;
        case VAlign::Bottom:
        default: return inner.bottom() - contentH;
    }
}

void drawTextDecorations(Canvas& c, const TextLayout& layout, int textLen, float rx, float ry,
                         Color fg, bool strike, UnderlineStyle underline) {
    if (textLen <= 0 || (!strike && underline == UnderlineStyle::None)) return;
    for (const Rect& r : shaper().selectionRects(layout, 0, textLen)) {
        if (r.w <= 0.5f || r.h <= 0.5f) continue;
        if (strike) {
            const float sy = std::floor(ry + r.y + r.h * 0.54f) + 0.5f;
            c.drawLine(Point{ rx + r.x, sy }, Point{ rx + r.right(), sy }, fg, 1.f);
        }
        if (underline == UnderlineStyle::Single) {
            const float uy = std::floor(ry + r.bottom() - 1.f) + 0.5f;
            c.drawLine(Point{ rx + r.x, uy }, Point{ rx + r.right(), uy }, fg, 1.f);
        } else if (underline == UnderlineStyle::Double) {
            const float uy1 = std::floor(ry + r.bottom() - 2.5f) + 0.5f;
            c.drawLine(Point{ rx + r.x, uy1 }, Point{ rx + r.right(), uy1 }, fg, 1.f);
            c.drawLine(Point{ rx + r.x, uy1 + 2.f }, Point{ rx + r.right(), uy1 + 2.f }, fg, 1.f);
        }
    }
}

struct FlatRichSeg {
    std::wstring text;
    std::wstring familyOwner;  // 仅保存字体名字符串，绝不提前缓存 c_str() 指针
    FontSpec font;
    Color color;
    bool strike = false;
    UnderlineStyle underline = UnderlineStyle::None;
    float width = 0.f;
    float height = 0.f;
    float baseline = 0.f;
};

struct RichLine {
    std::vector<FlatRichSeg> segs;
    float width = 0.f;
    float height = 0.f;
    float maxBaseline = 0.f;
};

// 统一富文本折行与行高计算（供绘制与惰性行高测量共用，保障代理对安全与行尾剩余空间填充）
std::vector<RichLine> buildRichLines(const std::vector<RichTextRun>& runs,
                                     const CellStyle& st,
                                     const FontSpec& baseFont,
                                     float wrapWidth,
                                     Color defaultFg,
                                     float zoom,
                                     bool storeSegs) {
    std::vector<RichLine> lines(1);
    const bool doWrap = st.wrapText && wrapWidth > 12.f;

    auto appendSeg = [&](RichLine& ln, std::wstring chunk, const CellFont& merged, const FontSpec& fs,
                         Color col, const TextMetrics& tm) {
        ln.width += tm.width;
        ln.height = std::max(ln.height, tm.height);
        ln.maxBaseline = std::max(ln.maxBaseline, tm.baseline);
        if (storeSegs) {
            FlatRichSeg seg;
            seg.text = std::move(chunk);
            seg.familyOwner = merged.family;
            seg.font = fs;
            seg.font.family = baseFont.family;  // 绘制阶段再绑定 seg.familyOwner.c_str()
            seg.color = col;
            seg.strike = merged.strike;
            seg.underline = merged.underline;
            seg.width = tm.width;
            seg.height = tm.height;
            seg.baseline = tm.baseline;
            ln.segs.push_back(std::move(seg));
        }
    };

    auto pushPiece = [&](std::wstring piece, const CellFont& merged, const FontSpec& fs, Color col) {
        if (piece.empty()) return;
        const TextMetrics fullM = shaper().measure(piece, fs, kInfinity, false);
        RichLine& curLn = lines.back();
        if (!doWrap || curLn.width + fullM.width <= wrapWidth + 0.5f) {
            appendSeg(curLn, std::move(piece), merged, fs, col, fullM);
            return;
        }

        size_t offset = 0;
        while (offset < piece.size()) {
            const size_t minStep = codePointUnitLen(piece, offset);
            // 若当前行已有内容且连首字符都放不下，先折至新行；否则优先填满当前行剩余宽度
            if (lines.back().width > 0.f) {
                const float rem = wrapWidth - lines.back().width;
                const TextMetrics firstM = shaper().measure(piece.substr(offset, minStep), fs, kInfinity, false);
                if (firstM.width > rem + 0.5f) lines.emplace_back();
            }

            RichLine& ln = lines.back();
            const float remW = std::max(8.f, wrapWidth - ln.width);
            const size_t remainLen = piece.size() - offset;
            if (offset == 0 && fullM.width <= remW + 0.5f) {
                appendSeg(ln, std::move(piece), merged, fs, col, fullM);
                break;
            }

            // 代理对安全的二分查找，找到能装入 remW 的最大前缀长度
            size_t lo = minStep;
            size_t hi = remainLen;
            size_t best = minStep;
            while (lo <= hi) {
                const size_t mid = lo + (hi - lo) / 2u;
                size_t cand = mid;
                if (offset + cand < piece.size() &&
                    isHighSurrogate(piece[offset + cand - 1]) &&
                    isLowSurrogate(piece[offset + cand])) {
                    cand = (mid > lo) ? (mid - 1u) : (mid + 1u);
                }
                const TextMetrics subM = shaper().measure(piece.substr(offset, cand), fs, kInfinity, false);
                if (subM.width <= remW + 0.5f) {
                    best = cand;
                    lo = cand + 1u;
                } else {
                    hi = (cand <= mid) ? (cand - 1u) : (mid - 1u);
                }
            }

            std::wstring chunk = piece.substr(offset, best);
            const TextMetrics cm = shaper().measure(chunk, fs, kInfinity, false);
            appendSeg(ln, std::move(chunk), merged, fs, col, cm);
            offset += best;
            if (offset < piece.size()) lines.emplace_back();
        }
    };

    for (const auto& run : runs) {
        const CellFont merged = run.font.applyTo(st.font);
        const FontSpec fs = makeFontSpec(merged, baseFont, zoom, false);
        const Color col = (merged.colorArgb != 0) ? Color(merged.colorArgb) : defaultFg;

        size_t pos = 0;
        while (pos <= run.text.size()) {
            const size_t nl = run.text.find(L'\n', pos);
            const size_t end = (nl == std::wstring::npos) ? run.text.size() : nl;
            if (end > pos) pushPiece(run.text.substr(pos, end - pos), merged, fs, col);
            if (nl == std::wstring::npos) break;
            lines.emplace_back();
            pos = nl + 1;
        }
    }

    const float fallbackLineH = baseFont.size * zoom * 1.25f;
    for (auto& ln : lines) {
        if (ln.height <= 0.f) ln.height = fallbackLineH;
    }
    return lines;
}

}  // namespace

FontSpec makeFontSpec(const CellFont& cf, const FontSpec& base, float zoom, bool tabularNums) {
    FontSpec fs = base;
    if (!cf.family.empty()) fs.family = cf.family.c_str();
    const float baseDip = (cf.sizePt > 0.f) ? (cf.sizePt * (96.f / 72.f)) : base.size;
    fs.size = std::clamp(baseDip * zoom, 6.f, 96.f);
    fs.weight = cf.bold ? 700 : 400;
    fs.italic = cf.italic;
    fs.tabularNums = tabularNums;
    return fs;
}

Align resolveHAlign(const CellStyle& st, const Cell& cell) noexcept {
    switch (st.hAlign) {
        case HAlign::Left:
        case HAlign::Fill:
        case HAlign::Justify: return Align::Start;
        case HAlign::Center: return Align::Center;
        case HAlign::Right: return Align::End;
        case HAlign::Auto:
        default:
            if (cell.isNumeric()) return Align::End;
            if (cell.valueType == CellValueType::Boolean || cell.valueType == CellValueType::Error) {
                return Align::Center;
            }
            return Align::Start;
    }
}

Rect makeTextInnerRect(const Rect& cellRect, Align hAl, uint8_t indent, float zoom) noexcept {
    const float padX = 6.f * zoom;
    const float padY = 2.f * zoom;
    const float indentPx = (hAl == Align::Center) ? 0.f : (static_cast<float>(indent) * 8.f * zoom);
    const float leftPad = padX + (hAl == Align::Start ? indentPx : 0.f);
    const float rightPad = padX + (hAl == Align::End ? indentPx : 0.f);
    return Rect{
        cellRect.x + leftPad,
        cellRect.y + padY,
        std::max(0.f, cellRect.w - leftPad - rightPad),
        std::max(0.f, cellRect.h - padY * 2.f),
    };
}

float measureCellWrapHeight(const Sheet& sh, int r, int col, const Cell& cell,
                            const CellStyle& st, const FontSpec& baseFont, float availW) {
    if (const auto* runs = sh.findRichText(r, col); runs && !runs->empty()) {
        const auto lines = buildRichLines(*runs, st, baseFont, availW, Color(0u), 1.f, false);
        float totalH = 0.f;
        for (const auto& ln : lines) totalH += ln.height;
        return std::min(totalH + 6.f, 320.f);
    }
    const FontSpec fs = makeFontSpec(st.font, baseFont, 1.f, cell.isNumeric());
    const TextMetrics tm = shaper().measure(cell.text, fs, st.wrapText ? availW : kInfinity, st.wrapText);
    return std::min(tm.height + 6.f, 320.f);
}

float measureAutoFitColWidth(const Workbook& wb, const Sheet& sh, int col) {
    FontSpec baseFont = Tok::font(Tk::kFontBase);
    baseFont.size = Tok::number(Tk::kFontSizeXs);
    float maxW = 48.f;
    const int limit = std::min(sh.rows, 2000);
    for (int r = 0; r < limit; ++r) {
        if (sh.isRowHidden(r)) continue;
        if (const auto* mg = sh.findMerge(r, col); mg && mg->c1 > mg->c0) continue;
        const Cell* cell = sh.findCell(r, col);
        if (!cell || cell->text.empty()) continue;
        const CellStyle& st = wb.styles.get(sh.resolveStyleId(r, col, cell));

        float contentW = 0.f;
        if (const auto* runs = sh.findRichText(r, col); runs && !runs->empty()) {
            // 富文本按显式换行统计每行各 run 之和，确保大字号 run 也能准确自适应
            CellStyle noWrapSt = st;
            noWrapSt.wrapText = false;
            const auto lines = buildRichLines(*runs, noWrapSt, baseFont, 0.f, Color(0u), 1.f, false);
            for (const auto& ln : lines) contentW = std::max(contentW, ln.width);
        } else {
            const FontSpec fs = makeFontSpec(st.font, baseFont, 1.f, cell->isNumeric());
            const TextMetrics tm = shaper().measure(cell->text, fs, kInfinity, false);
            contentW = tm.width;
        }
        const float w = contentW + 18.f + static_cast<float>(st.indent) * 8.f;
        if (w > maxW) maxW = w;
    }
    return std::clamp(maxW, 48.f, 480.f);
}

void drawRichCellText(Canvas& c,
                      const std::vector<RichTextRun>& runs,
                      const CellStyle& st,
                      const Cell& cell,
                      const FontSpec& baseFont,
                      const Rect& inner,
                      Color defaultFg,
                      float zoom) {
    const auto lines = buildRichLines(runs, st, baseFont, inner.w, defaultFg, zoom, true);
    float totalH = 0.f;
    for (const auto& ln : lines) totalH += ln.height;

    const Align hAl = resolveHAlign(st, cell);
    float curY = computeVerticalY(inner, totalH, st.vAlign);
    for (const auto& ln : lines) {
        float curX = inner.x;
        if (hAl == Align::Center) curX = inner.x + (inner.w - ln.width) * 0.5f;
        else if (hAl == Align::End) curX = inner.right() - ln.width;

        for (const auto& seg : ln.segs) {
            // 绘制瞬间绑定本地 FontSpec::family，彻底杜绝 vector 扩容/SSO 移动导致的悬垂指针
            FontSpec drawFs = seg.font;
            if (!seg.familyOwner.empty()) drawFs.family = seg.familyOwner.c_str();
            const TextLayout* layout = shaper().layout(seg.text, drawFs, kInfinity, false, false);
            if (!layout) {
                curX += seg.width;
                continue;
            }
            const float segY = curY + (ln.maxBaseline - seg.baseline);
            const float rx = std::floor(curX);
            const float ry = std::floor(segY);
            c.drawText(*layout, Point{ rx, ry }, seg.color);
            drawTextDecorations(c, *layout, static_cast<int>(seg.text.size()), rx, ry,
                                seg.color, seg.strike, seg.underline);
            curX += seg.width;
        }
        curY += ln.height;
    }
}

void drawPlainCellText(Canvas& c,
                       const Workbook& wb,
                       const Sheet& sh,
                       int anchorR,
                       int anchorC,
                       const MergedRange* mg,
                       const Cell& cell,
                       const CellStyle& st,
                       const FontSpec& baseFont,
                       const Rect& cellRect,
                       const Rect& regionClip,
                       int cStart,
                       int cEnd,
                       int fRows,
                       float dataX,
                       float offX,
                       const SurfacePalette& pal,
                       const SelectionBox& sel,
                       bool drawDefaultGrid,
                       float zoom) {
    const Color fg = (cell.overrideFgArgb != 0)
                         ? Color(cell.overrideFgArgb)
                         : (st.font.colorArgb != 0 ? Color(st.font.colorArgb) : pal.textDefault);
    const FontSpec fs = makeFontSpec(st.font, baseFont, zoom, cell.isNumeric());
    const Align hAl = resolveHAlign(st, cell);
    const Rect inner = makeTextInnerRect(cellRect, hAl, st.indent, zoom);
    if (inner.w <= 1.f || inner.h <= 1.f) return;

    // 竖排文字 (textRotation == 255)：按完整码点切分，保护 UTF-16 代理对（Emoji / CJK 扩展区）
    if (st.textRotation == 255) {
        std::wstring vert;
        vert.reserve(cell.text.size() * 2u);
        for (size_t i = 0; i < cell.text.size();) {
            if (i > 0) vert.push_back(L'\n');
            const size_t step = codePointUnitLen(cell.text, i);
            vert.append(cell.text, i, step);
            i += step;
        }
        const TextLayout* layout = shaper().layout(vert, fs, kInfinity, false, false);
        if (!layout) return;
        c.pushClip(cellRect.intersect(regionClip));
        const float rx = std::floor(inner.x + (inner.w - layout->width()) * 0.5f);
        const float ry = std::floor(computeVerticalY(inner, layout->height(), st.vAlign));
        c.drawText(*layout, Point{ rx, ry }, fg);
        c.popClip();
        return;
    }

    // 角度旋转文本 (-90..90 度)
    if (st.textRotation != 0) {
        const TextLayout* layout = shaper().layout(cell.text, fs, kInfinity, false, false);
        if (!layout) return;
        c.pushClip(cellRect.intersect(regionClip));
        const Point piv = cellRect.center();
        c.pushTransform(Mat3x2::rotateAbout(static_cast<float>(-st.textRotation), piv));
        const float rx = std::floor(piv.x - layout->width() * 0.5f);
        const float ry = std::floor(piv.y - layout->height() * 0.5f);
        c.drawText(*layout, Point{ rx, ry }, fg);
        drawTextDecorations(c, *layout, static_cast<int>(cell.text.size()), rx, ry,
                            fg, st.font.strike, st.font.underline);
        c.popTransform();
        c.popClip();
        return;
    }

    const bool hasExplicitNl = (cell.text.find(L'\n') != std::wstring::npos);
    if (st.wrapText || hasExplicitNl) {
        c.pushClip(cellRect.intersect(regionClip));
        if (hasExplicitNl && hAl != Align::Start && !st.wrapText) {
            std::vector<std::wstring> parts;
            std::vector<TextMetrics> metrics;
            float totalH = 0.f;
            size_t pos = 0;
            while (pos <= cell.text.size()) {
                const size_t nl = cell.text.find(L'\n', pos);
                const size_t end = (nl == std::wstring::npos) ? cell.text.size() : nl;
                std::wstring line = cell.text.substr(pos, end - pos);
                const TextMetrics tm = line.empty() ? TextMetrics{ 0.f, fs.size * 1.25f, fs.size, 1 }
                                                    : shaper().measure(line, fs, kInfinity, false);
                totalH += tm.height;
                parts.push_back(std::move(line));
                metrics.push_back(tm);
                if (nl == std::wstring::npos) break;
                pos = nl + 1;
            }
            float curY = computeVerticalY(inner, totalH, st.vAlign);
            for (size_t i = 0; i < parts.size(); ++i) {
                if (!parts[i].empty()) {
                    if (const TextLayout* lay = shaper().layout(parts[i], fs, kInfinity, false, false)) {
                        float rx = inner.x;
                        if (hAl == Align::Center) rx = inner.x + (inner.w - metrics[i].width) * 0.5f;
                        else if (hAl == Align::End) rx = inner.right() - metrics[i].width;
                        const float frx = std::floor(rx);
                        const float fry = std::floor(curY);
                        c.drawText(*lay, Point{ frx, fry }, fg);
                        drawTextDecorations(c, *lay, static_cast<int>(parts[i].size()), frx, fry,
                                            fg, st.font.strike, st.font.underline);
                    }
                }
                curY += metrics[i].height;
            }
            c.popClip();
            return;
        }

        const TextLayout* layout = shaper().layout(cell.text, fs, st.wrapText ? inner.w : kInfinity, st.wrapText, false);
        if (!layout) {
            c.popClip();
            return;
        }
        float rx = inner.x;
        if (hAl == Align::Center) rx = inner.x + (inner.w - layout->width()) * 0.5f;
        else if (hAl == Align::End) rx = inner.right() - layout->width();
        const float frx = std::floor(rx);
        const float fry = std::floor(computeVerticalY(inner, layout->height(), st.vAlign));
        c.drawText(*layout, Point{ frx, fry }, fg);
        drawTextDecorations(c, *layout, static_cast<int>(cell.text.size()), frx, fry,
                            fg, st.font.strike, st.font.underline);
        c.popClip();
        return;
    }

    // 单行非换行文本：数值/日期单元格禁止跨列溢出以防数据误读
    const TextLayout* single = shaper().layout(cell.text, fs, kInfinity, false, false);
    if (!single) return;

    Rect textClip = cellRect;
    const float textW = single->width();
    const float padX = 6.f * zoom;
    int spillC0 = anchorC;
    int spillC1 = anchorC;
    if (textW > inner.w + 0.5f && !mg && !cell.isNumeric()) {
        auto canSpillInto = [&](int nc) -> bool {
            if (nc < cStart || nc >= cEnd) return false;
            if (sh.isColHidden(nc) || sh.findMerge(anchorR, nc) != nullptr) return false;
            const Cell* nb = sh.findCell(anchorR, nc);
            if (nb && !nb->text.empty()) return false;
            const CellStyle& nbSt = wb.styles.get(sh.resolveStyleId(anchorR, nc, nb));
            if (nbSt.bgArgb != 0 || !nbSt.border.left.empty() || !nbSt.border.right.empty()) return false;
            return true;
        };
        if (hAl == Align::Start && st.border.right.empty()) {
            float limitRight = cellRect.right();
            for (int nc = anchorC + 1; nc < cEnd && limitRight - inner.x < textW + padX; ++nc) {
                if (!canSpillInto(nc)) break;
                limitRight = dataX + (sh.colOffsets[static_cast<size_t>(nc + 1)] - offX) * zoom;
                spillC1 = nc;
            }
            if (spillC1 > anchorC) textClip.w = limitRight - textClip.x;
        } else if (hAl == Align::End && st.border.left.empty()) {
            float limitLeft = cellRect.x;
            for (int nc = anchorC - 1; nc >= cStart && inner.right() - limitLeft < textW + padX; --nc) {
                if (!canSpillInto(nc)) break;
                limitLeft = dataX + (sh.colOffsets[static_cast<size_t>(nc)] - offX) * zoom;
                spillC0 = nc;
            }
            if (spillC0 < anchorC) {
                textClip.w += (textClip.x - limitLeft);
                textClip.x = limitLeft;
            }
        } else if (hAl == Align::Center && st.border.left.empty() && st.border.right.empty()) {
            const float halfNeed = (textW - inner.w) * 0.5f + padX;
            float limitLeft = cellRect.x;
            float limitRight = cellRect.right();
            for (int nc = anchorC - 1; nc >= cStart && (cellRect.x - limitLeft) < halfNeed; --nc) {
                if (!canSpillInto(nc)) break;
                limitLeft = dataX + (sh.colOffsets[static_cast<size_t>(nc)] - offX) * zoom;
                spillC0 = nc;
            }
            for (int nc = anchorC + 1; nc < cEnd && (limitRight - cellRect.right()) < halfNeed; --nc) {
                if (!canSpillInto(nc)) break;
                limitRight = dataX + (sh.colOffsets[static_cast<size_t>(nc + 1)] - offX) * zoom;
                spillC1 = nc;
            }
            if (spillC0 < anchorC || spillC1 > anchorC) {
                textClip.x = limitLeft;
                textClip.w = limitRight - limitLeft;
            }
        }
    }

    const Rect finalClip = textClip.intersect(regionClip);
    if (finalClip.empty()) return;

    c.pushClip(finalClip);
    // 仅擦除被溢出文本穿过的 2px 垂直网格线缝隙，不污染邻格底色也不挖空选区高亮
    if (drawDefaultGrid && (spillC0 < anchorC || spillC1 > anchorC)) {
        const float stripY = cellRect.y + 1.f;
        const float stripH = std::max(0.f, cellRect.h - 2.f);
        for (int bc = spillC0 + 1; bc <= spillC1; ++bc) {
            if (bc - 1 == anchorC && st.bgArgb != 0) continue;  // 源格有实底填充时 Pass 1 未绘右网格线
            const float bx = std::floor(dataX + (sh.colOffsets[static_cast<size_t>(bc)] - offX) * zoom) + 0.5f;
            // 带实底填充单元格向左溢出时仅擦除左邻侧 1px，避免侵入源格内部底色
            const bool clipRightHalf = (bc == anchorC && st.bgArgb != 0);
            const Rect strip{ bx - 1.f, stripY, clipRightHalf ? 1.f : 2.f, stripH };
            c.fillRect(strip, pal.canvasBg);
            if (!pal.paper) {
                if (anchorR < fRows && pal.frozenRowTint.a() > 0) c.fillRect(strip, pal.frozenRowTint);
                else if ((anchorR & 1) == 1 && pal.stripeTint.a() > 0) c.fillRect(strip, pal.stripeTint);
            }
            const bool selL = sel.contains(anchorR, bc - 1);
            const bool selR = !clipRightHalf && sel.contains(anchorR, bc);
            if (selL && selR) {
                c.fillRect(strip, pal.selFill);
            } else if (selL) {
                c.fillRect(Rect{ bx - 1.f, stripY, 1.f, stripH }, pal.selFill);
            } else if (selR) {
                c.fillRect(Rect{ bx, stripY, 1.f, stripH }, pal.selFill);
            }
        }
    }

    float rx = inner.x;
    if (hAl == Align::Center) rx = inner.x + (inner.w - textW) * 0.5f;
    else if (hAl == Align::End) rx = inner.right() - textW;
    const float frx = std::floor(rx);
    const float fry = std::floor(computeVerticalY(inner, single->height(), st.vAlign));
    c.drawText(*single, Point{ frx, fry }, fg);
    drawTextDecorations(c, *single, static_cast<int>(cell.text.size()), frx, fry,
                        fg, st.font.strike, st.font.underline);
    c.popClip();
}

}  // namespace el::ui::spreadsheet_detail
