// 电子表格纯 C++20 数据模型、RFC 4180 CSV/TSV 解析与 OOXML (.xlsx) 解析引擎（零 UI / 零平台依赖）。
// 支持享元样式池、隐藏行列、冻结行列、合并单元格、分轴增量前缀和 O(log N) 命中与十万级虚拟视口。
#pragma once

#include "el/spreadsheet/style.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace el::spreadsheet {

enum class CellValueType : uint8_t { Empty = 0, String, Number, Boolean, Error, Date };

enum class SheetOrigin : uint8_t { Plain = 0, Xlsx };

// 紧凑单元格载荷（公式与富文本存放于 Sheet 稀疏表，降低百万级单元格常驻内存）
struct Cell {
    std::wstring text;            // 最终展示文本（已应用数字/日期格式化）
    uint32_t styleId = 0;         // 指向 Workbook::styles 的享元样式索引（0 表示沿继承链解析）
    uint32_t overrideFgArgb = 0;  // 数字格式条件色覆写（如 [Red] 负数红色）
    CellValueType valueType = CellValueType::Empty;

    bool isNumeric() const noexcept {
        return valueType == CellValueType::Number || valueType == CellValueType::Date;
    }
};

struct MergedRange {
    int r0 = 0;
    int c0 = 0;
    int r1 = 0;  // 闭区间 [r0..r1]
    int c1 = 0;  // 闭区间 [c0..c1]

    bool contains(int r, int c) const noexcept { return r >= r0 && r <= r1 && c >= c0 && c <= c1; }
    bool isAnchor(int r, int c) const noexcept { return r == r0 && c == c0; }
};

struct Sheet {
    std::wstring name = L"Sheet1";
    int rows = 0;
    int cols = 0;
    int frozenRows = 0;
    int frozenCols = 0;
    float defaultRowHeight = 24.f;
    float defaultColWidth = 88.f;
    uint32_t defaultStyleId = 0;  // 工作表默认样式（OOXML cellXfs[0]）
    bool hidden = false;          // 隐藏工作表（OOXML hidden / veryHidden）
    bool showGridLines = true;    // 表级网格线显示开关
    uint32_t tabColorArgb = 0;    // 工作表标签底边色条（0 表示无）

    // 行高 / 列宽约定：< 0.f 使用默认值，0.f 严格表示隐藏，> 0.f 为显式 DIP 尺寸
    std::vector<float> rowHeights;
    std::vector<float> colWidths;
    std::vector<MergedRange> merges;

    // 稀疏存储（key = (uint64_t(row) << 32) | uint32_t(col)）
    std::unordered_map<uint64_t, Cell> cells;
    std::unordered_map<uint64_t, std::wstring> formulas;
    std::unordered_map<uint64_t, std::vector<RichTextRun>> richTexts;
    // 行/列默认样式继承（cellStyle > rowStyle > colStyle > defaultStyleId）
    std::unordered_map<int, uint32_t> rowStyles;
    std::unordered_map<int, uint32_t> colStyles;
    // 文件显式锁定高度的行集合（不参与自动换行惰性撑高）
    std::unordered_set<int> customRowHeights;

    // 分轴前缀和与合并区索引缓存（行高变更不触发列前缀和与合并索引重建）
    std::vector<float> rowOffsets;  // 长度 = rows + 1
    std::vector<float> colOffsets;  // 长度 = cols + 1
    std::unordered_map<uint64_t, size_t> mergeIndex;
    uint64_t rowMetricsRev = 1;
    uint64_t colMetricsRev = 1;
    uint64_t mergeRev = 1;
    uint64_t builtRowRev = 0;
    uint64_t builtColRev = 0;
    uint64_t builtMergeRev = 1;

    static constexpr uint64_t cellKey(int r, int c) noexcept {
        return (static_cast<uint64_t>(static_cast<uint32_t>(r)) << 32) | static_cast<uint32_t>(c);
    }

    void setCell(int r, int c, Cell cell);
    void setText(int r, int c, std::wstring text, uint32_t styleId = 0);
    void setFormula(int r, int c, std::wstring formula);
    const Cell* findCell(int r, int c) const;
    const std::wstring* findFormula(int r, int c) const;
    const std::vector<RichTextRun>* findRichText(int r, int c) const;
    uint32_t resolveStyleId(int r, int c, const Cell* cell = nullptr) const;

    float rowHeight(int r) const;
    float colWidth(int c) const;
    void setRowHeight(int r, float h, bool expandBounds = true);
    void setColWidth(int c, float w, bool expandBounds = true);
    void setRowHidden(int r, bool hide, bool expandBounds = true);
    void setColHidden(int c, bool hide, bool expandBounds = true);
    bool isRowHidden(int r) const;
    bool isColHidden(int c) const;

    void addMerge(int r0, int c0, int r1, int c1);
    const MergedRange* findMerge(int r, int c) const;

    // 重建或按轴增量同步行列前缀和与合并区哈希索引
    void rebuildMetrics();
    void ensureMetrics();
    float totalWidth() const { return colOffsets.empty() ? 0.f : colOffsets.back(); }
    float totalHeight() const { return rowOffsets.empty() ? 0.f : rowOffsets.back(); }

    // O(log N) 坐标转行/列索引（天然跳过隐藏行/列；超出范围返回 -1）
    int rowAtY(float y) const;
    int colAtX(float x) const;

    // 导出选区为 Excel 兼容 RFC 4180 TSV（供 Ctrl+C 复制）
    std::wstring formatSelectionTsv(int r0, int c0, int r1, int c1) const;

    // 列号转 Excel 字母标签（0 -> "A", 25 -> "Z", 26 -> "AA"）
    static std::wstring colLabel(int col);
    // 单元格地址（如 "B12"）
    static std::wstring cellAddress(int r, int c);
};

struct CsvOptions {
    char delimiter = 0;          // 0 = 自动嗅探 (',' / '\t' / ';')
    bool firstRowHeader = true;  // 自动将首行冻结并加粗
    int maxRows = 200000;
    int maxCols = 256;
    std::size_t maxBytes = 32u * 1024u * 1024u;
};

struct XlsxOptions {
    int maxRows = 200000;
    int maxCols = 1024;
    std::size_t maxFileBytes = 64u * 1024u * 1024u;
    std::size_t maxUncompressedBytes = 128u * 1024u * 1024u;
    std::size_t maxZipEntries = 10000;
};

struct Workbook {
    std::vector<Sheet> sheets;
    StyleTable styles;
    size_t activeSheet = 0;
    SheetOrigin origin = SheetOrigin::Plain;
    bool date1904 = false;

    bool empty() const { return sheets.empty(); }
    Sheet* currentSheet() {
        return (!sheets.empty() && activeSheet < sheets.size()) ? &sheets[activeSheet] : nullptr;
    }
    const Sheet* currentSheet() const {
        return (!sheets.empty() && activeSheet < sheets.size()) ? &sheets[activeSheet] : nullptr;
    }

    static bool parseCsv(std::string_view utf8, Workbook* out, const CsvOptions& opt = {},
                         std::wstring sheetName = L"CSV");
    static bool loadCsvFile(const std::wstring& path, Workbook* out, const CsvOptions& opt = {});

    static bool parseXlsx(std::span<const uint8_t> bytes, Workbook* out, const XlsxOptions& opt = {},
                          std::string* outError = nullptr);
    static bool loadXlsxFile(const std::wstring& path, Workbook* out, const XlsxOptions& opt = {},
                             std::string* outError = nullptr);
};

}  // namespace el::spreadsheet
