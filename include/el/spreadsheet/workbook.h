// 电子表格纯 C++20 数据模型与 RFC 4180 CSV/TSV 解析引擎（零 UI / 零平台依赖）。
// 支持冻结行列、合并单元格、前缀和 O(log N) 行列命中与十万级单元格高效虚拟视口。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::spreadsheet {

enum class CellAlign : uint8_t { Auto = 0, Left, Center, Right };

struct Cell {
    std::wstring text;       // 显示文本
    std::wstring formula;    // 可选公式原文（以 '=' 开头，在顶部公式栏展示）
    CellAlign align = CellAlign::Auto;
    bool bold = false;
    bool numeric = false;
    uint32_t bgArgb = 0;     // 0 表示默认背景
    uint32_t fgArgb = 0;     // 0 表示默认前景色
};

struct MergedRange {
    int r0 = 0;
    int c0 = 0;
    int r1 = 0;  // 闭区间 [r0..r1]
    int c1 = 0;  // 闭区间 [c0..c1]

    bool contains(int r, int c) const { return r >= r0 && r <= r1 && c >= c0 && c <= c1; }
    bool isAnchor(int r, int c) const { return r == r0 && c == c0; }
};

struct Sheet {
    std::wstring name = L"Sheet1";
    int rows = 0;
    int cols = 0;
    int frozenRows = 0;
    int frozenCols = 0;
    float defaultRowHeight = 28.f;
    float defaultColWidth = 112.f;

    std::vector<float> rowHeights;     // 可选，未填行取 defaultRowHeight
    std::vector<float> colWidths;      // 可选，未填列取 defaultColWidth
    std::vector<MergedRange> merges;

    // 稀疏键值存储（key = (uint64_t(row) << 32) | uint32_t(col)），空单元格零内存开销
    std::unordered_map<uint64_t, Cell> cells;

    // 前缀和与合并区索引缓存（rebuildMetrics() / ensureMetrics() 维护）
    std::vector<float> rowOffsets;     // 长度 = rows + 1
    std::vector<float> colOffsets;     // 长度 = cols + 1
    std::unordered_map<uint64_t, size_t> mergeIndex;
    uint64_t metricsRev = 1;
    uint64_t builtMetricsRev = 0;

    static constexpr uint64_t cellKey(int r, int c) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(r)) << 32) | static_cast<uint32_t>(c);
    }

    void setCell(int r, int c, Cell cell);
    void setText(int r, int c, std::wstring text, bool bold = false);
    const Cell* findCell(int r, int c) const;
    float rowHeight(int r) const;
    float colWidth(int c) const;
    void setRowHeight(int r, float h);
    void setColWidth(int c, float w);

    void addMerge(int r0, int c0, int r1, int c1);
    const MergedRange* findMerge(int r, int c) const;

    // 重建或按需同步行列前缀和与合并区哈希索引
    void rebuildMetrics();
    void ensureMetrics();
    float totalWidth() const { return colOffsets.empty() ? 0.f : colOffsets.back(); }
    float totalHeight() const { return rowOffsets.empty() ? 0.f : rowOffsets.back(); }

    // O(log N) 坐标转行/列索引（超出范围返回 -1）
    int rowAtY(float y) const;
    int colAtX(float x) const;

    // 导出选区为 Excel 兼容 TSV（供 Ctrl+C 复制）
    std::wstring formatSelectionTsv(int r0, int c0, int r1, int c1) const;

    // 列号转 Excel 字母标签（0 -> "A", 25 -> "Z", 26 -> "AA"）
    static std::wstring colLabel(int col);
    // 单元格地址（如 "B12"）
    static std::wstring cellAddress(int r, int c);
};

struct CsvOptions {
    char delimiter = 0;              // 0 = 自动嗅探 (',' / '\t' / ';')
    bool firstRowHeader = true;      // 自动将首行冻结并加粗
    int maxRows = 200000;
    int maxCols = 256;
    std::size_t maxBytes = 32u * 1024u * 1024u;
};

struct Workbook {
    std::vector<Sheet> sheets;
    size_t activeSheet = 0;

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
};

}  // namespace el::spreadsheet
