// 电子表格享元样式池、数据模型、分轴增量前缀和与 RFC 4180 CSV/TSV 解析实现。
#include "el/spreadsheet/workbook.h"

#include "utf.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>

namespace el::spreadsheet {
namespace {

size_t hashCombine(size_t h, size_t v) noexcept {
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

size_t hashFloat(float f) noexcept {
    if (f == 0.f) f = 0.f;  // 归一化 -0.f 为 +0.f
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    return std::hash<uint32_t>{}(bits);
}

size_t hashEdge(const BorderEdge& e) noexcept {
    return hashCombine(static_cast<size_t>(e.style), static_cast<size_t>(e.argb));
}

size_t hashStyle(const CellStyle& s) noexcept {
    size_t h = std::hash<std::wstring>{}(s.font.family);
    h = hashCombine(h, hashFloat(s.font.sizePt));
    h = hashCombine(h, s.font.colorArgb);
    h = hashCombine(h, (static_cast<size_t>(s.font.bold) << 0) |
                           (static_cast<size_t>(s.font.italic) << 1) |
                           (static_cast<size_t>(s.font.strike) << 2) |
                           (static_cast<size_t>(s.font.underline) << 3));
    h = hashCombine(h, s.bgArgb);
    h = hashCombine(h, hashEdge(s.border.top));
    h = hashCombine(h, hashEdge(s.border.bottom));
    h = hashCombine(h, hashEdge(s.border.left));
    h = hashCombine(h, hashEdge(s.border.right));
    h = hashCombine(h, (static_cast<size_t>(s.hAlign) << 0) |
                           (static_cast<size_t>(s.vAlign) << 4) |
                           (static_cast<size_t>(s.wrapText) << 8) |
                           (static_cast<size_t>(s.indent) << 12));
    h = hashCombine(h, static_cast<size_t>(static_cast<uint16_t>(s.textRotation)));
    h = hashCombine(h, std::hash<std::wstring>{}(s.numFmtCode));
    return h;
}

bool looksNumeric(std::wstring_view s) {
    if (s.empty()) return false;
    size_t i = 0;
    while (i < s.size() && std::iswspace(s[i])) ++i;
    if (i >= s.size()) return false;
    if (s[i] == L'+' || s[i] == L'-' || s[i] == L'$' || s[i] == L'¥') ++i;
    int digits = 0;
    int dots = 0;
    for (; i < s.size(); ++i) {
        const wchar_t c = s[i];
        if (c >= L'0' && c <= L'9') {
            ++digits;
        } else if (c == L'.') {
            if (++dots > 1) return false;
        } else if (c == L',' || c == L'%' || c == L' ') {
            continue;
        } else {
            return false;
        }
    }
    return digits > 0;
}

char sniffDelimiter(std::string_view data) {
    int commas = 0, tabs = 0, semis = 0;
    bool inQuote = false;
    const size_t lim = std::min<size_t>(data.size(), 4096);
    for (size_t i = 0; i < lim; ++i) {
        const char c = data[i];
        if (c == '"') inQuote = !inQuote;
        else if (!inQuote) {
            if (c == ',') ++commas;
            else if (c == '\t') ++tabs;
            else if (c == ';') ++semis;
            else if (c == '\n') break;
        }
    }
    if (tabs >= commas && tabs >= semis && tabs > 0) return '\t';
    if (semis > commas && semis > 0) return ';';
    return ',';
}

void appendEscapedTsvField(std::wstring& dst, std::wstring_view src) {
    bool needsQuote = false;
    for (wchar_t ch : src) {
        if (ch == L'\t' || ch == L'\n' || ch == L'\r' || ch == L'"') {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) {
        dst.append(src);
        return;
    }
    dst.push_back(L'"');
    for (wchar_t ch : src) {
        if (ch == L'"') dst.push_back(L'"');
        dst.push_back(ch);
    }
    dst.push_back(L'"');
}

}  // namespace

StyleTable::StyleTable() {
    clear();
}

void StyleTable::clear() {
    styles_.clear();
    buckets_.clear();
    CellStyle def;
    const size_t h = hashStyle(def);
    styles_.push_back(std::move(def));
    buckets_[h].push_back(0u);
}

uint32_t StyleTable::intern(CellStyle style) {
    const size_t h = hashStyle(style);
    auto& bucket = buckets_[h];
    for (uint32_t id : bucket) {
        if (styles_[id] == style) return id;
    }
    const uint32_t id = static_cast<uint32_t>(styles_.size());
    styles_.push_back(std::move(style));
    bucket.push_back(id);
    return id;
}

const CellStyle& StyleTable::get(uint32_t id) const noexcept {
    return id < styles_.size() ? styles_[id] : styles_[0];
}

void Sheet::setCell(int r, int c, Cell cell) {
    if (r < 0 || c < 0) return;
    if (r + 1 > rows) {
        rows = r + 1;
        ++rowMetricsRev;
    }
    if (c + 1 > cols) {
        cols = c + 1;
        ++colMetricsRev;
    }
    cells[cellKey(r, c)] = std::move(cell);
}

void Sheet::setText(int r, int c, std::wstring text, uint32_t styleId) {
    Cell cell;
    cell.valueType = text.empty() ? CellValueType::Empty
                                  : (looksNumeric(text) ? CellValueType::Number : CellValueType::String);
    cell.text = std::move(text);
    cell.styleId = styleId;
    setCell(r, c, std::move(cell));
}

void Sheet::setFormula(int r, int c, std::wstring formula) {
    if (r < 0 || c < 0) return;
    const uint64_t k = cellKey(r, c);
    if (formula.empty()) formulas.erase(k);
    else formulas[k] = std::move(formula);
}

const Cell* Sheet::findCell(int r, int c) const {
    auto it = cells.find(cellKey(r, c));
    return it == cells.end() ? nullptr : &it->second;
}

const std::wstring* Sheet::findFormula(int r, int c) const {
    if (formulas.empty()) return nullptr;
    auto it = formulas.find(cellKey(r, c));
    return it == formulas.end() ? nullptr : &it->second;
}

const std::vector<RichTextRun>* Sheet::findRichText(int r, int c) const {
    if (richTexts.empty()) return nullptr;
    auto it = richTexts.find(cellKey(r, c));
    return it == richTexts.end() ? nullptr : &it->second;
}

uint32_t Sheet::resolveStyleId(int r, int c, const Cell* cell) const {
    const Cell* target = cell ? cell : findCell(r, c);
    if (target && target->styleId != 0) return target->styleId;
    if (!rowStyles.empty()) {
        if (auto rit = rowStyles.find(r); rit != rowStyles.end() && rit->second != 0) return rit->second;
    }
    if (!colStyles.empty()) {
        if (auto cit = colStyles.find(c); cit != colStyles.end() && cit->second != 0) return cit->second;
    }
    return defaultStyleId;
}

float Sheet::rowHeight(int r) const {
    if (r >= 0 && static_cast<size_t>(r) < rowHeights.size()) {
        const float h = rowHeights[static_cast<size_t>(r)];
        if (h >= 0.f) return h;
    }
    return defaultRowHeight;
}

float Sheet::colWidth(int c) const {
    if (c >= 0 && static_cast<size_t>(c) < colWidths.size()) {
        const float w = colWidths[static_cast<size_t>(c)];
        if (w >= 0.f) return w;
    }
    return defaultColWidth;
}

void Sheet::setRowHeight(int r, float h, bool expandBounds) {
    if (r < 0) return;
    if (static_cast<size_t>(r) >= rowHeights.size()) {
        rowHeights.resize(static_cast<size_t>(r) + 1u, -1.f);
    }
    rowHeights[static_cast<size_t>(r)] = h < 0.f ? -1.f : h;
    if (expandBounds && r + 1 > rows) rows = r + 1;
    ++rowMetricsRev;
}

void Sheet::setColWidth(int c, float w, bool expandBounds) {
    if (c < 0) return;
    if (static_cast<size_t>(c) >= colWidths.size()) {
        colWidths.resize(static_cast<size_t>(c) + 1u, -1.f);
    }
    colWidths[static_cast<size_t>(c)] = w < 0.f ? -1.f : w;
    if (expandBounds && c + 1 > cols) cols = c + 1;
    ++colMetricsRev;
}

void Sheet::setRowHidden(int r, bool hide, bool expandBounds) {
    if (r < 0) return;
    if (hide) {
        setRowHeight(r, 0.f, expandBounds);
    } else if (isRowHidden(r)) {
        setRowHeight(r, -1.f, expandBounds);
    }
}

void Sheet::setColHidden(int c, bool hide, bool expandBounds) {
    if (c < 0) return;
    if (hide) {
        setColWidth(c, 0.f, expandBounds);
    } else if (isColHidden(c)) {
        setColWidth(c, -1.f, expandBounds);
    }
}

bool Sheet::isRowHidden(int r) const {
    return r >= 0 && static_cast<size_t>(r) < rowHeights.size() &&
           rowHeights[static_cast<size_t>(r)] == 0.f;
}

bool Sheet::isColHidden(int c) const {
    return c >= 0 && static_cast<size_t>(c) < colWidths.size() &&
           colWidths[static_cast<size_t>(c)] == 0.f;
}

void Sheet::addMerge(int r0, int c0, int r1, int c1) {
    if (r0 > r1) std::swap(r0, r1);
    if (c0 > c1) std::swap(c0, c1);
    if (r0 < 0 || c0 < 0 || (r0 == r1 && c0 == c1)) return;
    const int64_t spanR = static_cast<int64_t>(r1) - r0 + 1;
    const int64_t spanC = static_cast<int64_t>(c1) - c0 + 1;
    if (spanR <= 0 || spanC <= 0 || spanR > 65536 || spanC > 65536 ||
        static_cast<uint64_t>(spanR) * static_cast<uint64_t>(spanC) > 65536ull) {
        return;
    }

    // 若外部直接修改过 merges 导致索引失步，先补建 mergeIndex 确保 O(span) 判重有效
    if (builtMergeRev != mergeRev) {
        mergeIndex.clear();
        for (size_t i = 0; i < merges.size(); ++i) {
            const auto& m = merges[i];
            for (int r = m.r0; r <= m.r1; ++r) {
                for (int c = m.c0; c <= m.c1; ++c) {
                    mergeIndex[cellKey(r, c)] = i;
                }
            }
        }
        builtMergeRev = mergeRev;
    }

    for (int r = r0; r <= r1; ++r) {
        for (int c = c0; c <= c1; ++c) {
            if (mergeIndex.contains(cellKey(r, c))) return;
        }
    }
    const size_t idx = merges.size();
    merges.push_back(MergedRange{ r0, c0, r1, c1 });
    for (int r = r0; r <= r1; ++r) {
        for (int c = c0; c <= c1; ++c) {
            mergeIndex[cellKey(r, c)] = idx;
        }
    }
    if (r1 + 1 > rows) {
        rows = r1 + 1;
        ++rowMetricsRev;
    }
    if (c1 + 1 > cols) {
        cols = c1 + 1;
        ++colMetricsRev;
    }
}

const MergedRange* Sheet::findMerge(int r, int c) const {
    if (merges.empty() || r < 0 || c < 0) return nullptr;
    if (!mergeIndex.empty()) {
        auto it = mergeIndex.find(cellKey(r, c));
        if (it != mergeIndex.end() && it->second < merges.size()) {
            return &merges[it->second];
        }
        return nullptr;
    }
    for (const auto& m : merges) {
        if (m.contains(r, c)) return &m;
    }
    return nullptr;
}

void Sheet::rebuildMetrics() {
    ++rowMetricsRev;
    ++colMetricsRev;
    ++mergeRev;
    ensureMetrics();
}

void Sheet::ensureMetrics() {
    const int nRows = std::max(0, rows);
    const int nCols = std::max(0, cols);

    if (builtRowRev != rowMetricsRev || rowOffsets.size() != static_cast<size_t>(nRows) + 1u) {
        rowOffsets.resize(static_cast<size_t>(nRows) + 1u);
        double accY = 0.0;
        rowOffsets[0] = 0.f;
        for (int r = 0; r < nRows; ++r) {
            accY += static_cast<double>(rowHeight(r));
            rowOffsets[static_cast<size_t>(r + 1)] = static_cast<float>(accY);
        }
        builtRowRev = rowMetricsRev;
    }

    if (builtColRev != colMetricsRev || colOffsets.size() != static_cast<size_t>(nCols) + 1u) {
        colOffsets.resize(static_cast<size_t>(nCols) + 1u);
        double accX = 0.0;
        colOffsets[0] = 0.f;
        for (int c = 0; c < nCols; ++c) {
            accX += static_cast<double>(colWidth(c));
            colOffsets[static_cast<size_t>(c + 1)] = static_cast<float>(accX);
        }
        builtColRev = colMetricsRev;
    }

    if (builtMergeRev != mergeRev || (!merges.empty() && mergeIndex.empty())) {
        mergeIndex.clear();
        for (size_t idx = 0; idx < merges.size(); ++idx) {
            const auto& m = merges[idx];
            const uint64_t span =
                static_cast<uint64_t>(std::max(0, m.r1 - m.r0 + 1)) *
                static_cast<uint64_t>(std::max(0, m.c1 - m.c0 + 1));
            if (span > 65536ull) continue;
            for (int r = m.r0; r <= m.r1; ++r) {
                for (int c = m.c0; c <= m.c1; ++c) {
                    mergeIndex[cellKey(r, c)] = idx;
                }
            }
        }
        builtMergeRev = mergeRev;
    }
}

int Sheet::rowAtY(float y) const {
    if (rows <= 0 || rowOffsets.size() < 2 || y < 0.f || y >= rowOffsets.back()) return -1;
    auto it = std::upper_bound(rowOffsets.begin(), rowOffsets.end(), y);
    if (it == rowOffsets.begin() || it == rowOffsets.end()) return -1;
    return std::clamp(static_cast<int>(it - rowOffsets.begin()) - 1, 0, rows - 1);
}

int Sheet::colAtX(float x) const {
    if (cols <= 0 || colOffsets.size() < 2 || x < 0.f || x >= colOffsets.back()) return -1;
    auto it = std::upper_bound(colOffsets.begin(), colOffsets.end(), x);
    if (it == colOffsets.begin() || it == colOffsets.end()) return -1;
    return std::clamp(static_cast<int>(it - colOffsets.begin()) - 1, 0, cols - 1);
}

std::wstring Sheet::formatSelectionTsv(int r0, int c0, int r1, int c1) const {
    if (rows <= 0 || cols <= 0) return {};
    if (r0 > r1) std::swap(r0, r1);
    if (c0 > c1) std::swap(c0, c1);
    r0 = std::clamp(r0, 0, rows - 1);
    r1 = std::clamp(r1, 0, rows - 1);
    c0 = std::clamp(c0, 0, cols - 1);
    c1 = std::clamp(c1, 0, cols - 1);

    bool expanded = !merges.empty();
    while (expanded) {
        expanded = false;
        for (const auto& m : merges) {
            const bool hit = !(r1 < m.r0 || r0 > m.r1 || c1 < m.c0 || c0 > m.c1);
            if (hit) {
                if (m.r0 < r0) { r0 = std::max(0, m.r0); expanded = true; }
                if (m.r1 > r1) { r1 = std::min(rows - 1, m.r1); expanded = true; }
                if (m.c0 < c0) { c0 = std::max(0, m.c0); expanded = true; }
                if (m.c1 > c1) { c1 = std::min(cols - 1, m.c1); expanded = true; }
            }
        }
    }

    std::wstring out;
    bool firstRow = true;
    for (int r = r0; r <= r1; ++r) {
        if (isRowHidden(r)) continue;
        if (!firstRow) out.push_back(L'\n');
        firstRow = false;
        bool firstCol = true;
        for (int c = c0; c <= c1; ++c) {
            if (isColHidden(c)) continue;
            if (!firstCol) out.push_back(L'\t');
            firstCol = false;
            if (const Cell* cell = findCell(r, c)) {
                appendEscapedTsvField(out, cell->text);
            }
        }
    }
    return out;
}

std::wstring Sheet::colLabel(int col) {
    std::wstring s;
    int n = col + 1;
    while (n > 0) {
        --n;
        s.push_back(static_cast<wchar_t>(L'A' + (n % 26)));
        n /= 26;
    }
    std::reverse(s.begin(), s.end());
    return s;
}

std::wstring Sheet::cellAddress(int r, int c) {
    return colLabel(c) + std::to_wstring(r + 1);
}

bool Workbook::parseCsv(std::string_view utf8, Workbook* out, const CsvOptions& opt, std::wstring sheetName) {
    if (!out) return false;
    *out = Workbook{};
    out->origin = SheetOrigin::Plain;
    if (utf8.size() > opt.maxBytes) utf8 = utf8.substr(0, opt.maxBytes);
    if (utf8.size() >= 3 && static_cast<uint8_t>(utf8[0]) == 0xEF && static_cast<uint8_t>(utf8[1]) == 0xBB &&
        static_cast<uint8_t>(utf8[2]) == 0xBF) {
        utf8.remove_prefix(3);
    }

    CellStyle hdrStyle;
    hdrStyle.font.bold = true;
    hdrStyle.vAlign = VAlign::Middle;
    const uint32_t hdrStyleId = out->styles.intern(std::move(hdrStyle));

    CellStyle bodyStyle;
    bodyStyle.vAlign = VAlign::Middle;
    const uint32_t bodyStyleId = out->styles.intern(std::move(bodyStyle));

    const char delim = opt.delimiter ? opt.delimiter : sniffDelimiter(utf8);
    Sheet sheet;
    sheet.name = std::move(sheetName);
    sheet.defaultRowHeight = 28.f;
    sheet.defaultColWidth = 112.f;
    sheet.defaultStyleId = bodyStyleId;
    if (opt.firstRowHeader) sheet.frozenRows = 1;

    int row = 0;
    int col = 0;
    std::string field;
    field.reserve(64);
    bool inQuote = false;
    std::vector<int> colMaxChars;

    auto commitField = [&] {
        if (row < opt.maxRows && col < opt.maxCols) {
            if (!field.empty()) {
                std::wstring w = el::detail::utf8ToWide(field);
                if (static_cast<size_t>(col) >= colMaxChars.size()) {
                    colMaxChars.resize(static_cast<size_t>(col) + 1u, 6);
                }
                colMaxChars[static_cast<size_t>(col)] =
                    std::max(colMaxChars[static_cast<size_t>(col)], static_cast<int>(std::min<size_t>(w.size(), 36u)));
                const bool isHeader = (opt.firstRowHeader && row == 0);
                Cell cell;
                cell.valueType = (!isHeader && looksNumeric(w)) ? CellValueType::Number : CellValueType::String;
                cell.text = std::move(w);
                cell.styleId = isHeader ? hdrStyleId : bodyStyleId;
                sheet.setCell(row, col, std::move(cell));
            } else {
                if (row + 1 > sheet.rows) sheet.rows = row + 1;
                if (col + 1 > sheet.cols) sheet.cols = col + 1;
            }
        }
        field.clear();
        ++col;
    };

    for (size_t i = 0; i < utf8.size(); ++i) {
        const char ch = utf8[i];
        if (inQuote) {
            if (ch == '"') {
                if (i + 1 < utf8.size() && utf8[i + 1] == '"') {
                    field.push_back('"');
                    ++i;
                } else {
                    inQuote = false;
                }
            } else {
                field.push_back(ch);
            }
            continue;
        }
        if (ch == '"' && field.empty()) {
            inQuote = true;
        } else if (ch == delim) {
            commitField();
        } else if (ch == '\r') {
            if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            commitField();
            ++row;
            col = 0;
            if (row >= opt.maxRows) break;
        } else if (ch == '\n') {
            commitField();
            ++row;
            col = 0;
            if (row >= opt.maxRows) break;
        } else {
            field.push_back(ch);
        }
    }
    if (!field.empty() || col > 0) commitField();

    sheet.colWidths.resize(static_cast<size_t>(sheet.cols), sheet.defaultColWidth);
    for (int c = 0; c < sheet.cols; ++c) {
        const int chars = (static_cast<size_t>(c) < colMaxChars.size()) ? colMaxChars[static_cast<size_t>(c)] : 8;
        sheet.colWidths[static_cast<size_t>(c)] = std::clamp(chars * 9.5f + 26.f, 76.f, 260.f);
    }
    sheet.rebuildMetrics();
    out->sheets.push_back(std::move(sheet));
    out->activeSheet = 0;
    return true;
}

bool Workbook::loadCsvFile(const std::wstring& path, Workbook* out, const CsvOptions& opt) {
    if (!out || path.empty()) return false;
    std::error_code ec;
    const std::filesystem::path fp = el::detail::pathFromWide(path);
    const auto sz = std::filesystem::file_size(fp, ec);
    if (ec || sz == 0 || sz > opt.maxBytes) return false;
    std::ifstream in(fp, std::ios::binary);
    if (!in) return false;
    std::string buf(static_cast<size_t>(sz), '\0');
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    buf.resize(static_cast<size_t>(in.gcount()));
    return parseCsv(buf, out, opt, fp.stem().wstring());
}

}  // namespace el::spreadsheet
