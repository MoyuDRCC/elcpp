// 电子表格（SpreadsheetView）独立展示页：
// 展示原生 .xlsx / .csv 加载、纸面/主题模式切换、StyleTable 享元样式、富文本与 Emoji 换行撑高、
// 多线型四边边框、条件色负括号、旋转/删除线/双下划线/缩进、隐藏行列、跨格溢出与 20,000 行虚拟滚动。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/spreadsheet/workbook.h"
#include "el/ui/file_dialog.h"
#include "el/widgets/button.h"
#include "el/widgets/display.h"
#include "el/widgets/spreadsheet.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

namespace showcase {

std::shared_ptr<spreadsheet::Workbook> buildSpreadsheetDemoWorkbook() {
    using namespace spreadsheet;
    auto wb = std::make_shared<Workbook>();
    wb->origin = SheetOrigin::Xlsx;

    // 统一通过 StyleTable 享元池注册演示样式
    CellStyle titleSt;
    titleSt.font = { L"Microsoft YaHei UI", 13.f, 0xFFFFFFFFu, true, false, false, UnderlineStyle::None };
    titleSt.bgArgb = 0xFF2F5597u;
    titleSt.hAlign = HAlign::Center;
    titleSt.vAlign = VAlign::Middle;
    const uint32_t titleSid = wb->styles.intern(titleSt);

    CellStyle hdrSt;
    hdrSt.font = { L"Microsoft YaHei UI", 10.f, 0xFF1F4E79u, true, false, false, UnderlineStyle::None };
    hdrSt.bgArgb = 0xFFD9E1F2u;
    hdrSt.hAlign = HAlign::Center;
    hdrSt.vAlign = VAlign::Middle;
    hdrSt.wrapText = true;
    using BS = spreadsheet::BorderStyle;
    hdrSt.border.top = { BS::Medium, 0xFF2F5597u };
    hdrSt.border.bottom = { BS::Medium, 0xFF2F5597u };
    hdrSt.border.left = { BS::Thin, 0xFF94A3B8u };
    hdrSt.border.right = { BS::Thin, 0xFF94A3B8u };
    const uint32_t hdrSid = wb->styles.intern(hdrSt);

    CellBorder thinBox;
    thinBox.top = thinBox.bottom = thinBox.left = thinBox.right = { BS::Thin, 0xFFCBD5E1u };

    CellStyle textSt;
    textSt.font = { L"Microsoft YaHei UI", 10.f, 0xFF1F2329u };
    textSt.hAlign = HAlign::Left;
    textSt.vAlign = VAlign::Middle;
    textSt.border = thinBox;
    const uint32_t textSid = wb->styles.intern(textSt);

    CellStyle dateSt = textSt;
    dateSt.hAlign = HAlign::Center;
    const uint32_t dateSid = wb->styles.intern(dateSt);

    CellStyle numSt = textSt;
    numSt.hAlign = HAlign::Right;
    const uint32_t numSid = wb->styles.intern(numSt);

    CellStyle badgeSt = textSt;
    badgeSt.font.bold = true;
    badgeSt.font.colorArgb = 0xFF166534u;
    badgeSt.bgArgb = 0xFFDCFCE7u;
    badgeSt.hAlign = HAlign::Center;
    const uint32_t badgeSid = wb->styles.intern(badgeSt);

    CellStyle wrapNoteSt = textSt;
    wrapNoteSt.font.italic = true;
    wrapNoteSt.font.colorArgb = 0xFF475569u;
    wrapNoteSt.vAlign = VAlign::Top;
    wrapNoteSt.wrapText = true;
    const uint32_t wrapNoteSid = wb->styles.intern(wrapNoteSt);

    CellStyle strikeSt = textSt;
    strikeSt.font.strike = true;
    strikeSt.font.colorArgb = 0xFF94A3B8u;
    strikeSt.indent = 2;
    const uint32_t strikeSid = wb->styles.intern(strikeSt);

    CellStyle totalSt;
    totalSt.font = { L"Microsoft YaHei UI", 10.f, 0xFF1F4E79u, true, false, false, UnderlineStyle::Double };
    totalSt.bgArgb = 0xFFF8FAFCu;
    totalSt.hAlign = HAlign::Right;
    totalSt.vAlign = VAlign::Middle;
    totalSt.border.top = { BS::Thin, 0xFF1F4E79u };
    totalSt.border.bottom = { BS::Double, 0xFF1F4E79u };
    totalSt.border.left = { BS::Thin, 0xFFCBD5E1u };
    totalSt.border.right = { BS::Thin, 0xFFCBD5E1u };
    const uint32_t totalSid = wb->styles.intern(totalSt);

    CellStyle rotSt;
    rotSt.font = { L"Microsoft YaHei UI", 10.f, 0xFF1F4E79u, true };
    rotSt.bgArgb = 0xFFFFF7EDu;
    rotSt.hAlign = HAlign::Center;
    rotSt.vAlign = VAlign::Middle;
    rotSt.textRotation = 45;
    rotSt.border.top = { BS::Thick, 0xFFEA580Cu };
    rotSt.border.bottom = { BS::Dotted, 0xFFEA580Cu };
    rotSt.border.left = { BS::Dashed, 0xFFEA580Cu };
    rotSt.border.right = { BS::Dashed, 0xFFEA580Cu };
    const uint32_t rotSid = wb->styles.intern(rotSt);

    // Sheet 1: 财务季度报表（全面展示冻结、合并、多线型边框、条件色负值、富文本+Emoji撑高、隐藏行、旋转与溢出）
    {
        Sheet s;
        s.name = L"财务季度报表";
        s.tabColorArgb = 0xFF2F5597u;
        s.frozenRows = 2;
        s.frozenCols = 1;
        s.defaultRowHeight = 26.f;
        s.colWidths = { 136.f, 84.f, 102.f, 102.f, 62.f, 72.f, 212.f };
        s.setRowHeight(0, 38.f);
        s.setRowHeight(1, 32.f);
        s.customRowHeights.insert(0);
        s.customRowHeights.insert(1);
        s.addMerge(0, 0, 0, 6);
        s.setText(0, 0, L"2026 Q4 区域经营分析与现金流汇总表（elcpp 原生高保真电子表格）", titleSid);

        const wchar_t* hdrs[] = { L"区域 / 业务线", L"签约日期", L"营业收入", L"净现金流", L"毛利率", L"状态",
                                  L"经营备注（自动换行与富文本）" };
        for (int c = 0; c < 7; ++c) s.setText(1, c, hdrs[c], hdrSid);

        auto putNum = [&](int r, int c, std::wstring txt, uint32_t sid, uint32_t fg = 0) {
            Cell cell;
            cell.text = std::move(txt);
            cell.valueType = CellValueType::Number;
            cell.styleId = sid;
            cell.overrideFgArgb = fg;
            s.setCell(r, c, std::move(cell));
        };

        // 第 3 行：富文本 + 大字号 + Emoji 代理对自动换行撑高
        s.setText(2, 0, L"华东大区 · 核心云平台", textSid);
        s.setText(2, 1, L"2026/10/01", dateSid);
        putNum(2, 2, L"¥1,284,500.50", numSid);
        putNum(2, 3, L"¥412,800.00", numSid);
        putNum(2, 4, L"64.2%", numSid);
        s.setText(2, 5, L"超额达标", badgeSid);
        s.setText(2, 6, L"🚀 重点提示：Q4 大客户续约率提升至 96.4% 📊，回款周期缩短 12 天。", wrapNoteSid);
        std::vector<RichTextRun> richRuns;
        RichTextRun r0;
        r0.text = L"🚀 重点提示：";
        r0.font.family = L"Arial";
        r0.font.sizePt = 13.f;
        r0.font.colorArgb = 0xFF1D4ED8u;
        r0.font.bold = true;
        r0.font.italic = false;
        RichTextRun r1;
        r1.text = L"Q4 大客户续约率提升至 ";
        r1.font.colorArgb = 0xFF1F2329u;
        r1.font.bold = false;
        r1.font.italic = false;
        RichTextRun r2;
        r2.text = L"96.4% 📊";
        r2.font.sizePt = 12.f;
        r2.font.colorArgb = 0xFF15803Du;
        r2.font.bold = true;
        r2.font.italic = false;
        RichTextRun r3;
        r3.text = L"，回款周期缩短 12 天。";
        r3.font.colorArgb = 0xFF64748Bu;
        r3.font.bold = false;
        r3.font.italic = true;
        richRuns.push_back(std::move(r0));
        richRuns.push_back(std::move(r1));
        richRuns.push_back(std::move(r2));
        richRuns.push_back(std::move(r3));
        s.richTexts[Sheet::cellKey(2, 6)] = std::move(richRuns);

        // 第 4 行：红字负括号条件色 + 纯文本自动换行撑高
        s.setText(3, 0, L"华南大区 · 智能终端", textSid);
        s.setText(3, 1, L"2026/10/25", dateSid);
        putNum(3, 2, L"¥895,200.00", numSid);
        putNum(3, 3, L"(¥128,450.75)", numSid, 0xFFC00000u);
        putNum(3, 4, L"41.8%", numSid);
        s.setText(3, 5, L"需关注回款", textSid);
        s.setText(3, 6, L"自动换行惰性撑高：行高未锁定时，视口内超宽说明文本自动按列宽折行并撑高行高。", wrapNoteSid);

        // 第 5 行：常规高毛利项
        s.setText(4, 0, L"华北大区 · 企业研发套件", textSid);
        s.setText(4, 1, L"2026/11/25", dateSid);
        putNum(4, 2, L"¥2,150,000.00", numSid);
        putNum(4, 3, L"¥980,120.25", numSid);
        putNum(4, 4, L"73.5%", numSid);
        s.setText(4, 5, L"超额达标", badgeSid);
        s.setText(4, 6, L"企业年框交付顺利，毛利率创年度新高。", textSid);

        // 第 6 行：删除线 + 缩进 2 级 + 零值横杠
        s.setText(5, 0, L"旧版遗留外包（已剥离）", strikeSid);
        s.setText(5, 1, L"2026/06/27", dateSid);
        putNum(5, 2, L"-", numSid);
        putNum(5, 3, L"(¥35,000.00)", numSid, 0xFFC00000u);
        putNum(5, 4, L"0.0%", numSid);
        s.setText(5, 5, L"已归档", strikeSid);
        s.setText(5, 6, L"", textSid);

        // 第 7 行：隐藏行（验证行号跳号 6 -> 8 与键盘导航跳过）
        s.setRowHidden(6, true);
        s.setText(6, 0, L"隐藏草稿行", textSid);

        // 第 8 行：合计行（双下划线 + 会计双底线边框 + 公式展示）
        s.setRowHeight(7, 32.f);
        s.customRowHeights.insert(7);
        s.setText(7, 0, L"季度合计", totalSid);
        s.setText(7, 1, L"", totalSid);
        putNum(7, 2, L"¥4,329,700.50", totalSid);
        s.setFormula(7, 2, L"=SUM(C3:C6)");
        putNum(7, 3, L"¥1,229,469.50", totalSid);
        s.setFormula(7, 3, L"=SUM(D3:D6)");
        putNum(7, 4, L"59.8%", numSid);
        s.setFormula(7, 4, L"=AVERAGE(E3:E5)");
        s.setText(7, 5, L"超额达标", badgeSid);
        s.setText(7, 6, L"选中 C8/D8/E8 可在顶部公式栏查看原始公式", textSid);

        // 第 10 行：45° 旋转 + 粗/虚/点复合边框 + 单行跨空邻格向右溢出
        s.setRowHeight(9, 60.f);
        s.customRowHeights.insert(9);
        s.setText(9, 0, L"45° 旋转", rotSid);
        s.setText(9, 1, L"超宽单行跨格溢出 —— 当 B10 右侧邻格为空且无遮挡边框时，文本自动跨列展示并精准擦除竖网格线");

        s.rebuildMetrics();
        wb->sheets.push_back(std::move(s));
    }

    // Sheet 2: 20,000 行虚拟化压测表
    {
        Sheet big;
        big.name = L"20,000行压测";
        big.tabColorArgb = 0xFF10B981u;
        big.frozenRows = 1;
        big.frozenCols = 1;
        big.colWidths = { 84.f, 156.f, 114.f, 96.f, 108.f, 240.f };
        const wchar_t* cols[] = { L"ID", L"Task Name", L"Latency (ms)", L"Tokens", L"Status", L"Trace Summary" };
        for (int c = 0; c < 6; ++c) big.setText(0, c, cols[c], hdrSid);
        big.rows = 20001;
        big.cols = 6;
        for (int r = 1; r <= 120; ++r) {
            big.setText(r, 0, L"#" + std::to_wstring(r), textSid);
            big.setText(r, 1, L"agent-step-" + std::to_wstring(r), textSid);
            big.setText(r, 2, std::to_wstring(12 + (r * 7) % 180) + L".4", numSid);
            big.setText(r, 3, std::to_wstring(240 + (r * 53) % 4200), numSid);
            big.setText(r, 4, (r % 9 == 0) ? L"Cached" : L"OK", (r % 9 == 0) ? textSid : badgeSid);
            big.setText(r, 5, L"Virtual viewport row " + std::to_wstring(r) + L" · Ctrl+C copies TSV", textSid);
        }
        for (int r : { 5000, 10000, 15000, 19999, 20000 }) {
            big.setText(r, 0, L"#" + std::to_wstring(r), textSid);
            big.setText(r, 1, L"milestone-" + std::to_wstring(r), textSid);
            big.setText(r, 2, L"0.41", numSid);
            big.setText(r, 3, L"2048", numSid);
            big.setText(r, 4, L"Verified", badgeSid);
            big.setText(r, 5, L"20,000-row virtualized grid bottom reach verified!", textSid);
        }
        big.rebuildMetrics();
        wb->sheets.push_back(std::move(big));
    }

    // Sheet 3: 隐藏工作表（验证标签栏自动跳过隐藏表）
    {
        Sheet hiddenSh;
        hiddenSh.name = L"HiddenMeta";
        hiddenSh.hidden = true;
        hiddenSh.setText(0, 0, L"Internal metadata");
        hiddenSh.rebuildMetrics();
        wb->sheets.push_back(std::move(hiddenSh));
    }

    return wb;
}

namespace {

bool endsWithInsensitive(const std::wstring& s, const wchar_t* suffix) {
    const std::wstring suf(suffix);
    if (s.size() < suf.size()) return false;
    const size_t off = s.size() - suf.size();
    for (size_t i = 0; i < suf.size(); ++i) {
        if (std::towlower(s[off + i]) != std::towlower(suf[i])) return false;
    }
    return true;
}

void demoSpreadsheetView() {
    auto defaultWb = UseMemo<std::shared_ptr<spreadsheet::Workbook>>(1, [] { return buildSpreadsheetDemoWorkbook(); });
    auto customWb = UseState<std::shared_ptr<spreadsheet::Workbook>>(nullptr);
    auto surfaceMode = UseState<SpreadsheetSurfaceMode>(SpreadsheetSurfaceMode::Auto);
    auto statusText = UseState<std::wstring>(
        L"内置演示表 · 支持 Ctrl+滚轮缩放 / Ctrl+0 复位 / 双击列边自适应 / 整行整列选区 / Ctrl+C 复制 TSV");

    const SpreadsheetSurfaceMode curMode = surfaceMode.get();
    const auto activeWb = customWb.get() ? customWb.get() : defaultWb;

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button(ButtonProps{
                .label = L"打开本地 .xlsx / .csv",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [customWb, statusText] {
                    FileDialogOptions opt;
                    opt.mode = FileDialogMode::OpenFile;
                    opt.multiple = false;
                    opt.title = L"选择 Excel (.xlsx) 或 CSV/TSV 文件";
                    opt.filters = {
                        FileFilter{ L"电子表格 (*.xlsx, *.csv, *.tsv)", L".xlsx,.csv,.tsv" },
                    };
                    const auto picked = showFileDialog(opt);
                    if (picked.empty()) return;

                    const std::wstring& path = picked.front();
                    auto nextWb = std::make_shared<spreadsheet::Workbook>();
                    std::string err;
                    const auto t0 = std::chrono::steady_clock::now();
                    bool ok = false;
                    if (endsWithInsensitive(path, L".xlsx")) {
                        ok = spreadsheet::Workbook::loadXlsxFile(path, nextWb.get(), {}, &err);
                    } else {
                        spreadsheet::CsvOptions csvOpt;
                        if (endsWithInsensitive(path, L".tsv")) csvOpt.delimiter = L'\t';
                        ok = spreadsheet::Workbook::loadCsvFile(path, nextWb.get(), csvOpt);
                        if (!ok) err = "Unable to read CSV/TSV file";
                    }
                    const double ms = std::chrono::duration<double, std::milli>(
                                          std::chrono::steady_clock::now() - t0)
                                          .count();
                    if (!ok) {
                        std::wstring werr(err.begin(), err.end());
                        statusText.set(L"加载失败：" + werr);
                        return;
                    }
                    wchar_t buf[160];
                    const auto* cur = nextWb->currentSheet();
                    std::swprintf(buf, std::size(buf),
                                  L"已加载（%.2f ms · %zu 工作表 · %zu 享元样式 · 当前表 %d 行 × %d 列）",
                                  ms, nextWb->sheets.size(), nextWb->styles.size(),
                                  cur ? cur->rows : 0, cur ? cur->cols : 0);
                    customWb.set(std::move(nextWb));
                    statusText.set(buf);
                },
            });
            Button(ButtonProps{
                .label = L"恢复内置演示表",
                .size = ControlSize::Sm,
                .onClick = [customWb, statusText] {
                    customWb.set(nullptr);
                    statusText.set(L"已恢复内置高保真演示表（含富文本、条件色、复合边框、旋转、隐藏行与 20,000 行压测）");
                },
            });
            Button(ButtonProps{
                .label = L"自动纸面",
                .type = (curMode == SpreadsheetSurfaceMode::Auto) ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [surfaceMode] { surfaceMode.set(SpreadsheetSurfaceMode::Auto); },
                .plain = (curMode == SpreadsheetSurfaceMode::Auto),
            });
            Button(ButtonProps{
                .label = L"固定白纸",
                .type = (curMode == SpreadsheetSurfaceMode::Paper) ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [surfaceMode] { surfaceMode.set(SpreadsheetSurfaceMode::Paper); },
                .plain = (curMode == SpreadsheetSurfaceMode::Paper),
            });
            Button(ButtonProps{
                .label = L"跟随主题",
                .type = (curMode == SpreadsheetSurfaceMode::Theme) ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [surfaceMode] { surfaceMode.set(SpreadsheetSurfaceMode::Theme); },
                .plain = (curMode == SpreadsheetSurfaceMode::Theme),
            });
        });

        StyledText(statusText.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);

        SpreadsheetView(
            SpreadsheetViewProps{
                .workbook = activeWb,
                .showFormulaBar = true,
                .showSheetTabs = true,
                .showGridLines = true,
                .allowZoom = true,
                .allowResizeHeaders = true,
                .surfaceMode = curMode,
            },
            Mod().fillMaxWidth().fixedHeight(460.f));
    });
}

const Example kSheetExamples[] = {
    { "原生高保真 Excel (.xlsx) 渲染、本地文件预览与 20,000 行虚拟网格",
      "零外部依赖解析 OOXML 样式/主题色/数字与日期格式/富文本/合并边框/隐藏行列，支持白纸与主题切换、Ctrl+滚轮缩放、拖拽/双击自适应列宽、整行整列选区与 TSV 复制。",
      demoSpreadsheetView,
      R"cpp(auto wb = std::make_shared<spreadsheet::Workbook>();
spreadsheet::Workbook::loadXlsxFile(L"report.xlsx", wb.get());
SpreadsheetView(SpreadsheetViewProps{
    .workbook = wb,
    .allowZoom = true,
    .allowResizeHeaders = true,
    .surfaceMode = SpreadsheetSurfaceMode::Auto,
});)cpp" },
};

const ApiRow kSheetProps[] = {
    { "workbook", "std::shared_ptr<spreadsheet::Workbook>", "nullptr", "工作簿数据模型（支持 loadXlsxFile / loadCsvFile）" },
    { "showFormulaBar", "bool", "true", "是否显示顶部单元格地址、公式/值、缩放复位与行列统计栏" },
    { "showSheetTabs", "bool", "true", "是否显示底部横向可滚动多工作表标签栏（自动跳过隐藏表并显示 tabColor）" },
    { "showGridLines", "bool", "true", "是否显示默认网格线（与工作表 showGridLines 联动）" },
    { "allowZoom", "bool", "true", "是否启用 Ctrl+滚轮缩放（50%–200%）与 Ctrl+0 复位" },
    { "allowResizeHeaders", "bool", "true", "是否启用表头分隔线拖拽调宽/调高与双击自适应列宽" },
    { "surfaceMode", "SpreadsheetSurfaceMode", "Auto", "底色模式：Auto（.xlsx 用白纸，CSV 跟随主题）/ Paper / Theme" },
    { "onSheetChange", "std::function<void(size_t)>", "空", "切换工作表标签时触发" },
    { "onSelectionChange", "std::function<void(int, int)>", "空", "活动单元格或选区变化时触发" },
};

}  // namespace

void RegisterSpreadsheet(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "spreadsheet",
        .group = "文档",
        .title = "电子表格",
        .desc = "零外部依赖原生 .xlsx / CSV 解析、享元样式与富文本高保真三遍渲染、缩放调宽与十万级虚拟二维网格。",
        .examples = kSheetExamples,
        .exampleCount = std::size(kSheetExamples),
        .props = kSheetProps,
        .propCount = std::size(kSheetProps),
        .status = "新增",
    });
}

}  // namespace showcase
