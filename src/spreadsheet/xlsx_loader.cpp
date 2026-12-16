// OOXML (.xlsx) 工作簿完整解析器：多表/隐藏表/标签色/共享富文本/行列数字格式继承/ISO日期/共享公式平移/合并边框归并。
#include "el/spreadsheet/workbook.h"

#include "number_format.h"
#include "utf.h"
#include "xlsx_styles.h"
#include "xml_cursor.h"
#include "zip_inflate.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace el::spreadsheet {
namespace {

using namespace detail;

struct SharedStringItem {
    std::wstring plain;
    std::vector<RichTextRun> runs;
};

struct ColDefRange {
    int cMin = 0;
    int cMax = 0;
    double width = -1.0;
    bool hidden = false;
    int xfIdx = -1;
};

struct SharedFormulaMaster {
    int masterR = 0;
    int masterC = 0;
    std::string formula;
};

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        if (ch == '\\') ch = '/';
        else if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

std::string resolveZipRelPath(std::string_view baseDir, std::string_view target) {
    std::string raw;
    if (!target.empty() && (target.front() == '/' || target.front() == '\\')) {
        raw.assign(target.substr(1));
    } else if (!baseDir.empty()) {
        raw.reserve(baseDir.size() + 1 + target.size());
        raw.append(baseDir);
        if (raw.back() != '/') raw.push_back('/');
        raw.append(target);
    } else {
        raw.assign(target);
    }

    std::vector<std::string> parts;
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && (raw[i] == '/' || raw[i] == '\\')) ++i;
        if (i >= raw.size()) break;
        size_t j = i;
        while (j < raw.size() && raw[j] != '/' && raw[j] != '\\') ++j;
        const std::string_view seg(raw.data() + i, j - i);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (seg != ".") {
            parts.emplace_back(seg);
        }
        i = j;
    }

    std::string out;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.push_back('/');
        out.append(parts[k]);
    }
    return toLowerAscii(std::move(out));
}

bool parseA1Address(std::string_view a1, int* outRow, int* outCol) noexcept {
    size_t i = 0;
    if (i < a1.size() && a1[i] == '$') ++i;
    int64_t col = 0;
    int letters = 0;
    while (i < a1.size() && std::isalpha(static_cast<unsigned char>(a1[i]))) {
        const int d = std::toupper(static_cast<unsigned char>(a1[i])) - 'A' + 1;
        col = col * 26 + d;
        if (col > 16384) return false;
        ++letters;
        ++i;
    }
    if (letters == 0) return false;
    if (i < a1.size() && a1[i] == '$') ++i;
    int64_t row = 0;
    int digits = 0;
    while (i < a1.size() && std::isdigit(static_cast<unsigned char>(a1[i]))) {
        row = row * 10 + (a1[i] - '0');
        if (row > 1048576) return false;
        ++digits;
        ++i;
    }
    if (digits == 0 || row <= 0 || col <= 0) return false;
    *outRow = static_cast<int>(row - 1);
    *outCol = static_cast<int>(col - 1);
    return true;
}

int parseIntAttrRaw(std::string_view rawAttrs, std::string_view name, int fallback = 0) noexcept {
    std::string_view s;
    if (!readXmlAttrRaw(rawAttrs, name, &s) || s.empty()) return fallback;
    int v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return (ec == std::errc{} && ptr == s.data() + s.size()) ? v : fallback;
}

double parseDoubleAttrRaw(std::string_view rawAttrs, std::string_view name, double fallback = 0.0) noexcept {
    std::string_view s;
    if (!readXmlAttrRaw(rawAttrs, name, &s) || s.empty()) return fallback;
    double v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return (ec == std::errc{} && ptr == s.data() + s.size()) ? v : fallback;
}

bool isAttrTrue(std::string_view v) noexcept {
    return v == "1" || v == "true" || v == "TRUE";
}

float excelColWidthToDip(double w) noexcept {
    if (!(w > 0.0)) return 0.f;
    const double px = std::floor((256.0 * w + 18.0) / 256.0 * 7.0) + 5.0;
    return static_cast<float>(std::clamp(px, 16.0, 640.0));
}

float excelRowHeightToDip(double pt) noexcept {
    if (!(pt > 0.0)) return 0.f;
    return static_cast<float>(std::clamp(pt * (96.0 / 72.0), 12.0, 600.0));
}

bool parseIsoDateToSerial(std::string_view iso, bool date1904, double* outSerial) noexcept {
    if (iso.size() < 10u || iso[4] != '-' || iso[7] != '-') return false;
    int y = 0, m = 0, d = 0, hh = 0, mm = 0, ss = 0;
    auto parse2 = [](std::string_view sv, int* out) {
        const auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), *out);
        return ec == std::errc{} && p == sv.data() + sv.size();
    };
    if (!parse2(iso.substr(0, 4), &y) || !parse2(iso.substr(5, 2), &m) || !parse2(iso.substr(8, 2), &d)) {
        return false;
    }
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    if (iso.size() >= 19u && (iso[10] == 'T' || iso[10] == ' ')) {
        parse2(iso.substr(11, 2), &hh);
        parse2(iso.substr(14, 2), &mm);
        parse2(iso.substr(17, 2), &ss);
    }

    const int64_t target = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    int64_t serialDays = 0;
    if (date1904) {
        serialDays = target - daysFromCivil(1904, 1, 1);
    } else {
        serialDays = target - daysFromCivil(1899, 12, 31);
        if (serialDays >= 60) ++serialDays;
    }
    *outSerial = static_cast<double>(serialDays) + (hh * 3600 + mm * 60 + ss) / 86400.0;
    return true;
}

std::string colIndexToAscii(int col) {
    std::string s;
    int n = col + 1;
    while (n > 0) {
        --n;
        s.push_back(static_cast<char>('A' + (n % 26)));
        n /= 26;
    }
    std::reverse(s.begin(), s.end());
    return s;
}

// 按行列偏移平移共享公式中的相对 A1 单元格引用（保留 $ 绝对引用、字符串字面量与函数名）
std::string shiftSharedFormula(std::string_view formula, int dRow, int dCol) {
    if (dRow == 0 && dCol == 0) return std::string(formula);
    std::string out;
    out.reserve(formula.size() + 8u);
    bool inStr = false;
    bool inSheetQuote = false;
    const size_t n = formula.size();

    for (size_t i = 0; i < n;) {
        const char ch = formula[i];
        if (inStr) {
            out.push_back(ch);
            if (ch == '"') {
                if (i + 1 < n && formula[i + 1] == '"') { out.push_back(formula[i + 1]); i += 2; continue; }
                inStr = false;
            }
            ++i;
            continue;
        }
        if (inSheetQuote) {
            out.push_back(ch);
            if (ch == '\'') {
                if (i + 1 < n && formula[i + 1] == '\'') { out.push_back(formula[i + 1]); i += 2; continue; }
                inSheetQuote = false;
            }
            ++i;
            continue;
        }
        if (ch == '"') { inStr = true; out.push_back(ch); ++i; continue; }
        if (ch == '\'') { inSheetQuote = true; out.push_back(ch); ++i; continue; }

        // 单元格引用前置边界：不能紧接在标识符字符之后
        const bool prevIdent =
            (i > 0) && (std::isalnum(static_cast<unsigned char>(formula[i - 1])) || formula[i - 1] == '_');
        if (!prevIdent && (ch == '$' || std::isalpha(static_cast<unsigned char>(ch)))) {
            size_t p = i;
            const bool absCol = (p < n && formula[p] == '$');
            if (absCol) ++p;
            const size_t colStart = p;
            int colVal = 0;
            while (p < n && std::isalpha(static_cast<unsigned char>(formula[p])) && (p - colStart) < 3u) {
                colVal = colVal * 26 + (std::toupper(static_cast<unsigned char>(formula[p])) - 'A' + 1);
                ++p;
            }
            const size_t colLen = p - colStart;
            const bool absRow = (colLen > 0 && p < n && formula[p] == '$');
            if (absRow) ++p;
            const size_t rowStart = p;
            int rowVal = 0;
            while (p < n && std::isdigit(static_cast<unsigned char>(formula[p])) && (p - rowStart) < 7u) {
                rowVal = rowVal * 10 + (formula[p] - '0');
                ++p;
            }
            const size_t rowLen = p - rowStart;
            const bool nextIdent = (p < n) && (std::isalnum(static_cast<unsigned char>(formula[p])) ||
                                               formula[p] == '_' || formula[p] == '(' || formula[p] == '!');
            if (colLen > 0 && rowLen > 0 && !nextIdent && colVal >= 1 && colVal <= 16384 &&
                rowVal >= 1 && rowVal <= 1048576) {
                const int newCol = absCol ? (colVal - 1) : std::clamp((colVal - 1) + dCol, 0, 16383);
                const int newRow = absRow ? (rowVal - 1) : std::clamp((rowVal - 1) + dRow, 0, 1048575);
                if (absCol) out.push_back('$');
                out.append(colIndexToAscii(newCol));
                if (absRow) out.push_back('$');
                out.append(std::to_string(newRow + 1));
                i = p;
                continue;
            }
        }
        out.push_back(ch);
        ++i;
    }
    return out;
}

SharedStringItem parseRichOrPlainContainer(XmlCursor& cur,
                                           std::string_view endTag,
                                           const XlsxStyleContext& styleCtx) {
    SharedStringItem item;
    std::string plainU8;
    bool hasRichRun = false;
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::EndTag && tok.name == endTag) break;
        if (tok.kind == XmlEventKind::StartTag && tok.name == "rPh") {
            cur.skipElement("rPh");
            continue;
        }
        if (tok.kind == XmlEventKind::StartTag && tok.name == "t") {
            plainU8 += cur.readElementText("t", true);
        } else if (tok.kind == XmlEventKind::StartTag && tok.name == "r") {
            RichFontOverride rFont;
            bool hasRPr = false;
            std::string rText;
            while (cur.next(&tok)) {
                if (tok.kind == XmlEventKind::EndTag && tok.name == "r") break;
                if (tok.kind == XmlEventKind::StartTag && tok.name == "rPr") {
                    hasRPr = true;
                    rFont = parseFontSubtree(cur, "rPr", styleCtx);
                    // ECMA-376 §18.4.7: 出现 <rPr> 时未显式声明的装饰开关默认为关闭，不继承单元格字体
                    if (!rFont.bold.has_value()) rFont.bold = false;
                    if (!rFont.italic.has_value()) rFont.italic = false;
                    if (!rFont.strike.has_value()) rFont.strike = false;
                    if (!rFont.underline.has_value()) rFont.underline = UnderlineStyle::None;
                } else if (tok.kind == XmlEventKind::EmptyTag && tok.name == "rPr") {
                    hasRPr = true;
                    rFont.bold = false;
                    rFont.italic = false;
                    rFont.strike = false;
                    rFont.underline = UnderlineStyle::None;
                } else if (tok.kind == XmlEventKind::StartTag && tok.name == "t") {
                    rText += cur.readElementText("t", true);
                }
            }
            if (!rText.empty()) {
                plainU8 += rText;
                if (hasRPr) hasRichRun = true;
                item.runs.push_back(RichTextRun{ el::detail::utf8ToWide(rText), std::move(rFont) });
            }
        }
    }
    item.plain = el::detail::utf8ToWide(plainU8);
    if (!hasRichRun) item.runs.clear();
    return item;
}

std::vector<SharedStringItem> parseSharedStrings(std::string_view xml, const XlsxStyleContext& styleCtx) {
    std::vector<SharedStringItem> out;
    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind == XmlEventKind::StartTag && tok.name == "si") {
            out.push_back(parseRichOrPlainContainer(cur, "si", styleCtx));
        } else if (tok.kind == XmlEventKind::EmptyTag && tok.name == "si") {
            out.emplace_back();
        }
    }
    return out;
}

void pickStrongerEdge(BorderEdge& dst, const BorderEdge& cand) noexcept {
    if (borderPriority(cand.style) > borderPriority(dst.style)) dst = cand;
}

void reconcileMergeBorders(Sheet& sheet, StyleTable& styles) {
    for (const auto& m : sheet.merges) {
        BorderEdge topEdge, bottomEdge, leftEdge, rightEdge;
        for (int c = m.c0; c <= m.c1; ++c) {
            pickStrongerEdge(topEdge, styles.get(sheet.resolveStyleId(m.r0, c)).border.top);
            pickStrongerEdge(bottomEdge, styles.get(sheet.resolveStyleId(m.r1, c)).border.bottom);
        }
        for (int r = m.r0; r <= m.r1; ++r) {
            pickStrongerEdge(leftEdge, styles.get(sheet.resolveStyleId(r, m.c0)).border.left);
            pickStrongerEdge(rightEdge, styles.get(sheet.resolveStyleId(r, m.c1)).border.right);
        }
        const uint64_t aKey = Sheet::cellKey(m.r0, m.c0);
        const Cell* existing = sheet.findCell(m.r0, m.c0);
        const uint32_t baseSid = sheet.resolveStyleId(m.r0, m.c0, existing);
        const CellStyle& baseSt = styles.get(baseSid);
        if (topEdge == baseSt.border.top && bottomEdge == baseSt.border.bottom &&
            leftEdge == baseSt.border.left && rightEdge == baseSt.border.right) {
            continue;
        }

        Cell& anchor = sheet.cells[aKey];
        CellStyle mergedStyle = baseSt;
        mergedStyle.border.top = topEdge;
        mergedStyle.border.bottom = bottomEdge;
        mergedStyle.border.left = leftEdge;
        mergedStyle.border.right = rightEdge;
        anchor.styleId = styles.intern(std::move(mergedStyle));
    }
}

Sheet parseWorksheet(std::string_view xml,
                     std::wstring name,
                     bool hidden,
                     const XlsxOptions& opt,
                     const XlsxStyleContext& styleCtx,
                     NumberFormatCache& fmtCache,
                     const std::vector<SharedStringItem>& sharedStrings,
                     bool date1904,
                     StyleTable& styles) {
    Sheet sheet;
    sheet.name = std::move(name);
    sheet.hidden = hidden;
    sheet.defaultRowHeight = 20.f;
    sheet.defaultColWidth = 88.f;
    sheet.defaultStyleId = styleCtx.cellXfs.empty() ? 0u : styleCtx.cellXfs[0].styleId;

    auto xfToStyleId = [&](int xf) -> uint32_t {
        if (xf >= 0 && static_cast<size_t>(xf) < styleCtx.cellXfs.size()) {
            return styleCtx.cellXfs[static_cast<size_t>(xf)].styleId;
        }
        return sheet.defaultStyleId;
    };
    auto xfToNumFmtId = [&](int xf) -> int {
        if (xf >= 0 && static_cast<size_t>(xf) < styleCtx.cellXfs.size()) {
            return styleCtx.cellXfs[static_cast<size_t>(xf)].numFmtId;
        }
        return 0;
    };

    std::vector<ColDefRange> colDefs;
    std::vector<int> colXfLut;  // O(1) 列默认 xf 查找表
    std::unordered_map<int, SharedFormulaMaster> sharedFormulas;

    int curRowIdx = -1;
    int curRowXf = -1;
    int nextColIdx = 0;

    XmlCursor cur(xml);
    XmlToken tok;
    while (cur.next(&tok)) {
        if (tok.kind != XmlEventKind::StartTag && tok.kind != XmlEventKind::EmptyTag) continue;

        if (tok.name == "dimension") {
            // 依据 <dimension ref="A1:H50000"/> 预分配 cells 哈希桶，降低大表 rehash 次数
            std::string_view ref;
            if (readXmlAttrRaw(tok.rawAttrs, "ref", &ref)) {
                const size_t colon = ref.find(':');
                if (colon != std::string_view::npos) {
                    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
                    if (parseA1Address(ref.substr(0, colon), &r0, &c0) &&
                        parseA1Address(ref.substr(colon + 1), &r1, &c1)) {
                        const uint64_t est = static_cast<uint64_t>(std::max(1, r1 - r0 + 1)) *
                                             static_cast<uint64_t>(std::max(1, c1 - c0 + 1));
                        sheet.cells.reserve(static_cast<size_t>(std::min<uint64_t>(est, 500000ull)));
                    }
                }
            }
        } else if (tok.name == "tabColor") {
            sheet.tabColorArgb = styleCtx.resolveColorAttrs(tok.rawAttrs);
        } else if (tok.name == "sheetView") {
            std::string_view sg;
            if (readXmlAttrRaw(tok.rawAttrs, "showGridLines", &sg) && !sg.empty()) {
                sheet.showGridLines = isAttrTrue(sg);
            }
        } else if (tok.name == "pane") {
            std::string_view state;
            if (readXmlAttrRaw(tok.rawAttrs, "state", &state) &&
                (state == "frozen" || state == "frozenSplit")) {
                sheet.frozenCols = std::clamp(parseIntAttrRaw(tok.rawAttrs, "xSplit", 0), 0, opt.maxCols);
                sheet.frozenRows = std::clamp(parseIntAttrRaw(tok.rawAttrs, "ySplit", 0), 0, opt.maxRows);
            }
        } else if (tok.name == "sheetFormatPr") {
            const double dh = parseDoubleAttrRaw(tok.rawAttrs, "defaultRowHeight", 0.0);
            if (dh > 0.0) sheet.defaultRowHeight = excelRowHeightToDip(dh);
            const double dw = parseDoubleAttrRaw(tok.rawAttrs, "defaultColWidth", 0.0);
            if (dw > 0.0) sheet.defaultColWidth = excelColWidthToDip(dw);
        } else if (tok.name == "col") {
            ColDefRange cd;
            cd.cMin = std::max(0, parseIntAttrRaw(tok.rawAttrs, "min", 0) - 1);
            cd.cMax = std::min(parseIntAttrRaw(tok.rawAttrs, "max", 0) - 1, opt.maxCols - 1);
            std::string_view hid;
            cd.hidden = readXmlAttrRaw(tok.rawAttrs, "hidden", &hid) && isAttrTrue(hid);
            cd.width = parseDoubleAttrRaw(tok.rawAttrs, "width", -1.0);
            cd.xfIdx = parseIntAttrRaw(tok.rawAttrs, "style", -1);
            if (cd.cMin <= cd.cMax) {
                colDefs.push_back(cd);
                if (cd.xfIdx >= 0) {
                    const int lutMax = std::min(cd.cMax, opt.maxCols - 1);
                    if (static_cast<size_t>(lutMax + 1) > colXfLut.size()) {
                        colXfLut.resize(static_cast<size_t>(lutMax + 1), -1);
                    }
                    for (int c = cd.cMin; c <= lutMax; ++c) colXfLut[static_cast<size_t>(c)] = cd.xfIdx;
                }
            }
        } else if (tok.name == "row") {
            const int explicitR = parseIntAttrRaw(tok.rawAttrs, "r", -1);
            curRowIdx = (explicitR > 0) ? (explicitR - 1) : (curRowIdx + 1);
            curRowXf = -1;
            nextColIdx = 0;
            if (curRowIdx < 0 || curRowIdx >= opt.maxRows) {
                if (tok.kind == XmlEventKind::StartTag) cur.skipElement("row");
                continue;
            }
            std::string_view rawFlag;
            const bool isHidden = readXmlAttrRaw(tok.rawAttrs, "hidden", &rawFlag) && isAttrTrue(rawFlag);
            const double ht = parseDoubleAttrRaw(tok.rawAttrs, "ht", -1.0);
            const bool customHt = readXmlAttrRaw(tok.rawAttrs, "customHeight", &rawFlag) && isAttrTrue(rawFlag);
            if (isHidden) {
                sheet.setRowHidden(curRowIdx, true, false);
                sheet.customRowHeights.insert(curRowIdx);
            } else if (ht > 0.0) {
                sheet.setRowHeight(curRowIdx, excelRowHeightToDip(ht), false);
                if (customHt) sheet.customRowHeights.insert(curRowIdx);
            }
            if (readXmlAttrRaw(tok.rawAttrs, "customFormat", &rawFlag) && isAttrTrue(rawFlag)) {
                const int rXf = parseIntAttrRaw(tok.rawAttrs, "s", -1);
                if (rXf >= 0) {
                    curRowXf = rXf;
                    const uint32_t sid = xfToStyleId(rXf);
                    if (sid != 0) sheet.rowStyles[curRowIdx] = sid;
                }
            }
        } else if (tok.name == "c") {
            int r = curRowIdx;
            int c = nextColIdx;
            std::string_view ref;
            if (readXmlAttrRaw(tok.rawAttrs, "r", &ref) && !ref.empty() && parseA1Address(ref, &r, &c)) {
                curRowIdx = r;
            }
            nextColIdx = c + 1;
            if (r < 0 || r >= opt.maxRows || c < 0 || c >= opt.maxCols) {
                if (tok.kind == XmlEventKind::StartTag) cur.skipElement("c");
                continue;
            }

            std::string_view cellType;
            readXmlAttrRaw(tok.rawAttrs, "t", &cellType);
            const int cellXf = parseIntAttrRaw(tok.rawAttrs, "s", -1);
            int effXf = cellXf;
            if (effXf < 0) effXf = curRowXf;
            if (effXf < 0 && static_cast<size_t>(c) < colXfLut.size()) effXf = colXfLut[static_cast<size_t>(c)];
            const uint32_t cellSid = (cellXf >= 0) ? xfToStyleId(cellXf) : 0u;
            const int numFmtId = (effXf >= 0) ? xfToNumFmtId(effXf) : xfToNumFmtId(0);

            std::string rawVal;
            std::string rawFormula;
            SharedStringItem inlineItem;
            bool hasInline = false;

            if (tok.kind == XmlEventKind::StartTag) {
                XmlToken ct;
                while (cur.next(&ct)) {
                    if (ct.kind == XmlEventKind::EndTag && ct.name == "c") break;
                    if (ct.kind == XmlEventKind::StartTag || ct.kind == XmlEventKind::EmptyTag) {
                        if (ct.name == "v" && ct.kind == XmlEventKind::StartTag) {
                            rawVal = cur.readElementText("v", true);
                        } else if (ct.name == "f") {
                            std::string_view fType;
                            readXmlAttrRaw(ct.rawAttrs, "t", &fType);
                            const int si = parseIntAttrRaw(ct.rawAttrs, "si", -1);
                            std::string fText = (ct.kind == XmlEventKind::StartTag)
                                                    ? cur.readElementText("f", true)
                                                    : std::string();
                            if (fType == "shared" && si >= 0) {
                                if (!fText.empty()) {
                                    sharedFormulas[si] = SharedFormulaMaster{ r, c, fText };
                                    rawFormula = std::move(fText);
                                } else if (auto sit = sharedFormulas.find(si); sit != sharedFormulas.end()) {
                                    rawFormula = shiftSharedFormula(
                                        sit->second.formula, r - sit->second.masterR, c - sit->second.masterC);
                                }
                            } else {
                                rawFormula = std::move(fText);
                            }
                        } else if (ct.name == "is" && ct.kind == XmlEventKind::StartTag) {
                            inlineItem = parseRichOrPlainContainer(cur, "is", styleCtx);
                            hasInline = true;
                        }
                    }
                }
            }

            Cell cell;
            cell.styleId = cellSid;
            std::wstring formulaW;
            if (!rawFormula.empty()) {
                formulaW = rawFormula.starts_with('=') ? el::detail::utf8ToWide(rawFormula)
                                                       : (L"=" + el::detail::utf8ToWide(rawFormula));
            }

            std::vector<RichTextRun> richRuns;
            if (cellType == "s") {
                size_t idx = 0;
                const auto [ptr, ec] = std::from_chars(rawVal.data(), rawVal.data() + rawVal.size(), idx);
                if (ec == std::errc{} && ptr == rawVal.data() + rawVal.size() && idx < sharedStrings.size()) {
                    cell.text = sharedStrings[idx].plain;
                    richRuns = sharedStrings[idx].runs;
                }
                cell.valueType = CellValueType::String;
            } else if (cellType == "inlineStr") {
                if (hasInline) {
                    cell.text = std::move(inlineItem.plain);
                    richRuns = std::move(inlineItem.runs);
                }
                cell.valueType = CellValueType::String;
            } else if (cellType == "b") {
                cell.text = isAttrTrue(rawVal) ? L"TRUE" : L"FALSE";
                cell.valueType = CellValueType::Boolean;
            } else if (cellType == "e") {
                cell.text = el::detail::utf8ToWide(rawVal);
                cell.valueType = CellValueType::Error;
            } else if (cellType == "str") {
                cell.text = el::detail::utf8ToWide(rawVal);
                cell.valueType = CellValueType::String;
            } else if (cellType == "d" && !rawVal.empty()) {
                double serial = 0.0;
                if (parseIsoDateToSerial(rawVal, date1904, &serial)) {
                    const int dateFmt = (numFmtId == 0) ? 14 : numFmtId;
                    const CompiledNumFormat& plan = fmtCache.get(dateFmt, styleCtx.findCustomNumFmt(dateFmt));
                    FormattedNumber fn = applyCompiledNumberFormat(serial, plan, date1904);
                    cell.text = std::move(fn.text);
                    cell.overrideFgArgb = fn.overrideFgArgb;
                    cell.valueType = CellValueType::Date;
                } else {
                    cell.text = el::detail::utf8ToWide(rawVal);
                    cell.valueType = CellValueType::Date;
                }
            } else if (!rawVal.empty()) {
                double num = 0.0;
                const auto [ptr, ec] = std::from_chars(rawVal.data(), rawVal.data() + rawVal.size(), num);
                if (ec == std::errc{} && ptr == rawVal.data() + rawVal.size()) {
                    const CompiledNumFormat& plan = fmtCache.get(numFmtId, styleCtx.findCustomNumFmt(numFmtId));
                    FormattedNumber fn = applyCompiledNumberFormat(num, plan, date1904);
                    cell.text = std::move(fn.text);
                    cell.overrideFgArgb = fn.overrideFgArgb;
                    cell.valueType = fn.isDate ? CellValueType::Date : CellValueType::Number;
                } else {
                    cell.text = el::detail::utf8ToWide(rawVal);
                    cell.valueType = CellValueType::String;
                }
            }

            const bool keepStyledBlank = (cellSid != 0 && styles.get(cellSid).hasVisualBox());
            if (!cell.text.empty() || !formulaW.empty() || keepStyledBlank) {
                sheet.setCell(r, c, std::move(cell));
                if (!formulaW.empty()) sheet.setFormula(r, c, std::move(formulaW));
                if (!richRuns.empty()) sheet.richTexts[Sheet::cellKey(r, c)] = std::move(richRuns);
            }
        } else if (tok.name == "mergeCell") {
            std::string_view ref;
            if (readXmlAttrRaw(tok.rawAttrs, "ref", &ref)) {
                const size_t colon = ref.find(':');
                if (colon != std::string_view::npos) {
                    int r0 = 0, c0 = 0, r1 = 0, c1 = 0;
                    if (parseA1Address(ref.substr(0, colon), &r0, &c0) &&
                        parseA1Address(ref.substr(colon + 1), &r1, &c1)) {
                        if (r0 < opt.maxRows && c0 < opt.maxCols) {
                            sheet.addMerge(r0, c0, std::min(r1, opt.maxRows - 1), std::min(c1, opt.maxCols - 1));
                        }
                    }
                }
            }
        }
    }

    if (sheet.rows <= 0) sheet.rows = 1;
    if (sheet.cols <= 0) sheet.cols = 1;

    for (const ColDefRange& cd : colDefs) {
        const int hi = std::min(cd.cMax, sheet.cols - 1);
        const uint32_t sid = (cd.xfIdx >= 0) ? xfToStyleId(cd.xfIdx) : 0u;
        for (int c = cd.cMin; c <= hi; ++c) {
            if (cd.hidden) sheet.setColHidden(c, true, false);
            else if (cd.width > 0.0) sheet.setColWidth(c, excelColWidthToDip(cd.width), false);
            if (sid != 0) sheet.colStyles[c] = sid;
        }
    }

    reconcileMergeBorders(sheet, styles);
    sheet.rebuildMetrics();
    return sheet;
}

}  // namespace

bool Workbook::parseXlsx(std::span<const uint8_t> bytes,
                         Workbook* out,
                         const XlsxOptions& opt,
                         std::string* outError) {
    if (!out) {
        if (outError) *outError = "Null output workbook";
        return false;
    }
    *out = Workbook{};
    out->origin = SheetOrigin::Xlsx;

    ZipQuota quota;
    quota.maxEntries = opt.maxZipEntries;
    quota.maxSingleEntryBytes = opt.maxFileBytes;
    quota.maxUncompressedTotal = opt.maxUncompressedBytes;

    std::unordered_map<std::string, ZipEntryMeta> entries;
    if (!indexZipArchive(bytes, quota, &entries, outError)) return false;

    auto extractByName = [&](std::string_view name, std::string* dst) -> bool {
        const std::string key = toLowerAscii(std::string(name));
        auto it = entries.find(key);
        if (it == entries.end()) return false;
        return extractZipEntry(bytes, it->second, opt.maxFileBytes, dst, outError);
    };

    std::string wbPath = "xl/workbook.xml";
    if (std::string rootRels; extractByName("_rels/.rels", &rootRels)) {
        XmlCursor rc(rootRels);
        XmlToken rt;
        while (rc.next(&rt)) {
            if ((rt.kind == XmlEventKind::StartTag || rt.kind == XmlEventKind::EmptyTag) &&
                rt.name == "Relationship") {
                const std::string type = getXmlAttr(rt.rawAttrs, "Type");
                const std::string target = getXmlAttr(rt.rawAttrs, "Target");
                if (!target.empty() && type.find("officeDocument") != std::string::npos) {
                    wbPath = resolveZipRelPath("", target);
                    break;
                }
            }
        }
    }

    std::string wbXml;
    if (!extractByName(wbPath, &wbXml)) {
        if (outError && outError->empty()) *outError = "Missing workbook XML";
        return false;
    }

    const size_t slash = wbPath.rfind('/');
    const std::string wbDir = (slash == std::string::npos) ? std::string() : wbPath.substr(0, slash);
    const std::string wbFile = (slash == std::string::npos) ? wbPath : wbPath.substr(slash + 1);
    const std::string wbRelsPath = wbDir.empty() ? ("_rels/" + wbFile + ".rels")
                                                 : (wbDir + "/_rels/" + wbFile + ".rels");

    std::unordered_map<std::string, std::string> relTargets;
    std::string themePath = resolveZipRelPath(wbDir, "theme/theme1.xml");
    std::string stylesPath = resolveZipRelPath(wbDir, "styles.xml");
    std::string sharedPath = resolveZipRelPath(wbDir, "sharedStrings.xml");
    if (std::string relXml; extractByName(wbRelsPath, &relXml)) {
        XmlCursor rc(relXml);
        XmlToken rt;
        while (rc.next(&rt)) {
            if ((rt.kind == XmlEventKind::StartTag || rt.kind == XmlEventKind::EmptyTag) &&
                rt.name == "Relationship") {
                const std::string id = getXmlAttr(rt.rawAttrs, "Id");
                const std::string type = getXmlAttr(rt.rawAttrs, "Type");
                const std::string target = getXmlAttr(rt.rawAttrs, "Target");
                if (target.empty()) continue;
                const std::string resolved = resolveZipRelPath(wbDir, target);
                if (!id.empty()) relTargets[id] = resolved;
                if (type.find("/theme") != std::string::npos) themePath = resolved;
                else if (type.find("/styles") != std::string::npos) stylesPath = resolved;
                else if (type.find("/sharedStrings") != std::string::npos) sharedPath = resolved;
            }
        }
    }

    XlsxStyleContext styleCtx;
    if (std::string themeXml; extractByName(themePath, &themeXml)) {
        parseThemeXml(themeXml, &styleCtx);
    }
    if (std::string stylesXml; extractByName(stylesPath, &stylesXml)) {
        parseStylesXml(stylesXml, &styleCtx, &out->styles);
    }
    NumberFormatCache fmtCache;

    std::vector<SharedStringItem> sharedStrings;
    if (std::string ssXml; extractByName(sharedPath, &ssXml)) {
        sharedStrings = parseSharedStrings(ssXml, styleCtx);
    }

    struct SheetDecl {
        std::wstring name;
        std::string zipPath;
        bool hidden = false;
    };
    std::vector<SheetDecl> decls;
    {
        XmlCursor wc(wbXml);
        XmlToken wt;
        int ord = 1;
        while (wc.next(&wt)) {
            if (wt.kind != XmlEventKind::StartTag && wt.kind != XmlEventKind::EmptyTag) continue;
            if (wt.name == "workbookPr") {
                out->date1904 = isAttrTrue(getXmlAttr(wt.rawAttrs, "date1904"));
            } else if (wt.name == "sheet") {
                std::string sname = getXmlAttr(wt.rawAttrs, "name");
                const std::string rid = getXmlAttr(wt.rawAttrs, "id");
                const std::string state = getXmlAttr(wt.rawAttrs, "state");
                if (sname.empty()) sname = "Sheet" + std::to_string(ord);
                std::string zpath;
                if (auto it = relTargets.find(rid); it != relTargets.end()) zpath = it->second;
                else zpath = resolveZipRelPath(wbDir, "worksheets/sheet" + std::to_string(ord) + ".xml");
                decls.push_back(SheetDecl{
                    el::detail::utf8ToWide(sname),
                    std::move(zpath),
                    (state == "hidden" || state == "veryHidden"),
                });
                ++ord;
            }
        }
    }

    for (const auto& sd : decls) {
        std::string sheetXml;
        if (!extractByName(sd.zipPath, &sheetXml)) continue;
        out->sheets.push_back(parseWorksheet(sheetXml, sd.name, sd.hidden, opt, styleCtx, fmtCache,
                                             sharedStrings, out->date1904, out->styles));
    }

    out->activeSheet = 0;
    for (size_t i = 0; i < out->sheets.size(); ++i) {
        if (!out->sheets[i].hidden) {
            out->activeSheet = i;
            break;
        }
    }
    return !out->sheets.empty();
}

bool Workbook::loadXlsxFile(const std::wstring& path,
                            Workbook* out,
                            const XlsxOptions& opt,
                            std::string* outError) {
    if (!out || path.empty()) {
        if (outError) *outError = "Invalid path or output workbook";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path fp = el::detail::pathFromWide(path);
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec || sz == 0) {
        if (outError) *outError = "Cannot stat or empty .xlsx file";
        return false;
    }
    if (sz > opt.maxFileBytes) {
        if (outError) *outError = ".xlsx file exceeds maxFileBytes limit";
        return false;
    }
    std::ifstream ifs(fp, std::ios::binary);
    if (!ifs) {
        if (outError) *outError = "Cannot open .xlsx file";
        return false;
    }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz))) {
        if (outError) *outError = "Failed reading .xlsx file";
        return false;
    }
    return parseXlsx(buf, out, opt, outError);
}

}  // namespace el::spreadsheet
