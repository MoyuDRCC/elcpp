// 电子表格数据模型与 RFC 4180 CSV/TSV 解析实现。
#include "el/spreadsheet/workbook.h"

#include "utf.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>

namespace el::spreadsheet {
namespace {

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

}  // namespace

void Sheet::setCell(int r, int c, Cell cell) {
    if (r < 0 || c < 0) return;
    if (r + 1 > rows) {
        rows = r + 1;
        ++metricsRev;
    }
    if (c + 1 > cols) {
        cols = c + 1;
        ++metricsRev;
    }
    if (cell.align == CellAlign::Auto && cell.numeric) cell.align = CellAlign::Right;
    cells[cellKey(r, c)] = std::move(cell);
}

void Sheet::setText(int r, int c, std::wstring text, bool bold) {
    Cell cell;
    cell.numeric = !bold && looksNumeric(text);
    cell.text = std::move(text);
    cell.bold = bold;
    setCell(r, c, std::move(cell));
}

const Cell* Sheet::findCell(int r, int c) const {
    auto it = cells.find(cellKey(r, c));
    return it == cells.end() ? nullptr : &it->second;
}

float Sheet::rowHeight(int r) const {
    if (r >= 0 && static_cast<size_t>(r) < rowHeights.size() && rowHeights[static_cast<size_t>(r)] > 0.f) {
        return rowHeights[static_cast<size_t>(r)];
    }
    return defaultRowHeight;
}

float Sheet::colWidth(int c) const {
    if (c >= 0 && static_cast<size_t>(c) < colWidths.size() && colWidths[static_cast<size_t>(c)] > 0.f) {
        return colWidths[static_cast<size_t>(c)];
    }
    return defaultColWidth;
}

void Sheet::setRowHeight(int r, float h) {
    if (r < 0) return;
    if (static_cast<size_t>(r) >= rowHeights.size()) {
        rowHeights.resize(static_cast<size_t>(r) + 1u, 0.f);
    }
    rowHeights[static_cast<size_t>(r)] = std::max(0.f, h);
    if (r + 1 > rows) rows = r + 1;
    ++metricsRev;
}

void Sheet::setColWidth(int c, float w) {
    if (c < 0) return;
    if (static_cast<size_t>(c) >= colWidths.size()) {
        colWidths.resize(static_cast<size_t>(c) + 1u, 0.f);
    }
    colWidths[static_cast<size_t>(c)] = std::max(0.f, w);
    if (c + 1 > cols) cols = c + 1;
    ++metricsRev;
}

void Sheet::addMerge(int r0, int c0, int r1, int c1) {
    if (r0 > r1) std::swap(r0, r1);
    if (c0 > c1) std::swap(c0, c1);
    if (r0 < 0 || c0 < 0 || (r0 == r1 && c0 == c1)) return;
    const uint64_t spanCells =
        static_cast<uint64_t>(r1 - r0 + 1) * static_cast<uint64_t>(c1 - c0 + 1);
    if (spanCells > 65536ull) return;
    for (const auto& m : merges) {
        const bool disjoint = (r1 < m.r0 || r0 > m.r1 || c1 < m.c0 || c0 > m.c1);
        if (!disjoint) return;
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
        ++metricsRev;
    }
    if (c1 + 1 > cols) {
        cols = c1 + 1;
        ++metricsRev;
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
    const int nRows = std::max(0, rows);
    const int nCols = std::max(0, cols);
    rowOffsets.resize(static_cast<size_t>(nRows) + 1u);
    double accY = 0.0;
    rowOffsets[0] = 0.f;
    for (int r = 0; r < nRows; ++r) {
        accY += static_cast<double>(rowHeight(r));
        rowOffsets[static_cast<size_t>(r + 1)] = static_cast<float>(accY);
    }
    colOffsets.resize(static_cast<size_t>(nCols) + 1u);
    double accX = 0.0;
    colOffsets[0] = 0.f;
    for (int c = 0; c < nCols; ++c) {
        accX += static_cast<double>(colWidth(c));
        colOffsets[static_cast<size_t>(c + 1)] = static_cast<float>(accX);
    }

    mergeIndex.clear();
    if (!merges.empty()) {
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
    }
    builtMetricsRev = metricsRev;
}

void Sheet::ensureMetrics() {
    if (builtMetricsRev != metricsRev ||
        rowOffsets.size() != static_cast<size_t>(std::max(0, rows)) + 1u ||
        colOffsets.size() != static_cast<size_t>(std::max(0, cols)) + 1u ||
        (!merges.empty() && mergeIndex.empty())) {
        rebuildMetrics();
    }
}

int Sheet::rowAtY(float y) const {
    if (rows <= 0 || rowOffsets.size() < 2 || y < 0.f || y >= rowOffsets.back()) return -1;
    auto it = std::upper_bound(rowOffsets.begin(), rowOffsets.end(), y);
    if (it == rowOffsets.begin()) return 0;
    const int idx = static_cast<int>(it - rowOffsets.begin()) - 1;
    return std::clamp(idx, 0, rows - 1);
}

int Sheet::colAtX(float x) const {
    if (cols <= 0 || colOffsets.size() < 2 || x < 0.f || x >= colOffsets.back()) return -1;
    auto it = std::upper_bound(colOffsets.begin(), colOffsets.end(), x);
    if (it == colOffsets.begin()) return 0;
    const int idx = static_cast<int>(it - colOffsets.begin()) - 1;
    return std::clamp(idx, 0, cols - 1);
}

std::wstring Sheet::formatSelectionTsv(int r0, int c0, int r1, int c1) const {
    if (rows <= 0 || cols <= 0) return {};
    if (r0 > r1) std::swap(r0, r1);
    if (c0 > c1) std::swap(c0, c1);
    r0 = std::clamp(r0, 0, rows - 1);
    r1 = std::clamp(r1, 0, rows - 1);
    c0 = std::clamp(c0, 0, cols - 1);
    c1 = std::clamp(c1, 0, cols - 1);

    // 迭代扩展与选区相交的合并单元格，确保部分框选合并区时完整保留左上锚点文本
    bool expanded = !merges.empty();
    while (expanded) {
        expanded = false;
        for (const auto& m : merges) {
            const bool hit = !(r1 < m.r0 || r0 > m.r1 || c1 < m.c0 || c0 > m.c1);
            if (hit) {
                if (m.r0 < r0) {
                    r0 = std::max(0, m.r0);
                    expanded = true;
                }
                if (m.r1 > r1) {
                    r1 = std::min(rows - 1, m.r1);
                    expanded = true;
                }
                if (m.c0 < c0) {
                    c0 = std::max(0, m.c0);
                    expanded = true;
                }
                if (m.c1 > c1) {
                    c1 = std::min(cols - 1, m.c1);
                    expanded = true;
                }
            }
        }
    }

    std::wstring out;
    for (int r = r0; r <= r1; ++r) {
        if (r > r0) out.push_back(L'\n');
        for (int c = c0; c <= c1; ++c) {
            if (c > c0) out.push_back(L'\t');
            if (const Cell* cell = findCell(r, c)) out += cell->text;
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
    if (utf8.size() > opt.maxBytes) utf8 = utf8.substr(0, opt.maxBytes);
    // 跳过 UTF-8 BOM
    if (utf8.size() >= 3 && static_cast<uint8_t>(utf8[0]) == 0xEF && static_cast<uint8_t>(utf8[1]) == 0xBB &&
        static_cast<uint8_t>(utf8[2]) == 0xBF) {
        utf8.remove_prefix(3);
    }

    const char delim = opt.delimiter ? opt.delimiter : sniffDelimiter(utf8);
    Sheet sheet;
    sheet.name = std::move(sheetName);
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
                if (static_cast<size_t>(col) >= colMaxChars.size()) colMaxChars.resize(static_cast<size_t>(col) + 1u, 6);
                colMaxChars[static_cast<size_t>(col)] =
                    std::max(colMaxChars[static_cast<size_t>(col)], static_cast<int>(std::min<size_t>(w.size(), 36u)));
                const bool isHeader = (opt.firstRowHeader && row == 0);
                sheet.setText(row, col, std::move(w), isHeader);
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
    const std::filesystem::path fp(path);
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
