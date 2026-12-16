// el_spreadsheet 核心单元测试：享元样式/隐藏行列、ZIP/配额、XML 游标、主题色/样式表、数字与日期格式化、端到端 XLSX 解析与合并边框归并。
#include "el/spreadsheet/workbook.h"

#include "number_format.h"
#include "xlsx_styles.h"
#include "xml_cursor.h"
#include "zip_inflate.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int gFailCount = 0;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);                  \
            ++gFailCount;                                                                           \
        }                                                                                           \
    } while (0)

struct ZipBuildEntry {
    std::string name;
    std::string data;
    uint16_t method = 0;               // 0=Stored, 8=Deflate（data 为原始或压缩字节）
    uint32_t declaredUncompSize = 0;   // 0 时默认等于 data.size()
    bool zeroLocalSizes = false;       // 模拟 Data Descriptor (Local Header size=0)
};

void pushLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void pushLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

// 构造合法 ZIP 字节流（无需外部压缩库，可构造 Stored、预压缩 Deflate 与 Data Descriptor 边界用例）
std::vector<uint8_t> buildZipArchive(const std::vector<ZipBuildEntry>& entries) {
    std::vector<uint8_t> out;
    std::vector<uint32_t> offsets;
    offsets.reserve(entries.size());

    for (const auto& e : entries) {
        offsets.push_back(static_cast<uint32_t>(out.size()));
        const uint32_t compSz = static_cast<uint32_t>(e.data.size());
        const uint32_t uncompSz = e.declaredUncompSize > 0 ? e.declaredUncompSize : compSz;
        pushLe32(out, 0x04034B50u);
        pushLe16(out, 20);
        pushLe16(out, e.zeroLocalSizes ? 0x0008u : 0x0000u);
        pushLe16(out, e.method);
        pushLe16(out, 0);
        pushLe16(out, 0);
        pushLe32(out, 0);
        pushLe32(out, e.zeroLocalSizes ? 0u : compSz);
        pushLe32(out, e.zeroLocalSizes ? 0u : uncompSz);
        pushLe16(out, static_cast<uint16_t>(e.name.size()));
        pushLe16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.data.begin(), e.data.end());
    }

    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        const uint32_t compSz = static_cast<uint32_t>(e.data.size());
        const uint32_t uncompSz = e.declaredUncompSize > 0 ? e.declaredUncompSize : compSz;
        pushLe32(out, 0x02014B50u);
        pushLe16(out, 20);
        pushLe16(out, 20);
        pushLe16(out, e.zeroLocalSizes ? 0x0008u : 0x0000u);
        pushLe16(out, e.method);
        pushLe16(out, 0);
        pushLe16(out, 0);
        pushLe32(out, 0);
        pushLe32(out, compSz);
        pushLe32(out, uncompSz);
        pushLe16(out, static_cast<uint16_t>(e.name.size()));
        pushLe16(out, 0);
        pushLe16(out, 0);
        pushLe16(out, 0);
        pushLe16(out, 0);
        pushLe32(out, 0);
        pushLe32(out, offsets[i]);
        out.insert(out.end(), e.name.begin(), e.name.end());
    }
    const uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdOffset;

    pushLe32(out, 0x06054B50u);
    pushLe16(out, 0);
    pushLe16(out, 0);
    pushLe16(out, static_cast<uint16_t>(entries.size()));
    pushLe16(out, static_cast<uint16_t>(entries.size()));
    pushLe32(out, cdSize);
    pushLe32(out, cdOffset);
    pushLe16(out, 0);
    return out;
}

void testStyleTableAndHiddenMetrics() {
    using namespace el::spreadsheet;
    StyleTable table;
    CHECK(table.size() == 1u);

    CellStyle a;
    a.font.bold = true;
    a.bgArgb = 0xFFFFF2CCu;
    a.border.bottom = { BorderStyle::Medium, 0xFF1F4E79u };
    const uint32_t id1 = table.intern(a);
    const uint32_t id2 = table.intern(a);
    CHECK(id1 == id2 && id1 == 1u);

    CellStyle b = a;
    b.font.italic = true;
    const uint32_t id3 = table.intern(b);
    CHECK(id3 == 2u && table.size() == 3u);

    // 隐藏行/列前缀和与二分命中（含首行隐藏、中间连续隐藏）
    Sheet sh;
    sh.rows = 5;
    sh.cols = 4;
    sh.defaultRowHeight = 20.f;
    sh.defaultColWidth = 50.f;
    sh.setRowHidden(0, true);
    sh.setRowHidden(2, true);
    sh.setRowHidden(3, true);
    sh.setColHidden(1, true);
    sh.rebuildMetrics();

    CHECK(sh.isRowHidden(0) && !sh.isRowHidden(1) && sh.isRowHidden(2));
    CHECK(std::fabs(sh.totalHeight() - 40.f) < 0.01f);
    CHECK(std::fabs(sh.totalWidth() - 150.f) < 0.01f);
    CHECK(sh.rowAtY(0.f) == 1);
    CHECK(sh.rowAtY(19.9f) == 1);
    CHECK(sh.rowAtY(20.f) == 4);
    CHECK(sh.colAtX(49.f) == 0);
    CHECK(sh.colAtX(50.f) == 2);

    // 新建表未调 ensureMetrics 时，addMerge 须正确拦截重叠合并区；ensureMetrics 后新增同样生效
    Sheet mergeSh;
    mergeSh.rows = 4;
    mergeSh.cols = 4;
    mergeSh.addMerge(0, 0, 1, 1);
    mergeSh.addMerge(1, 1, 2, 2);  // 与 (0,0)-(1,1) 在 (1,1) 重叠，须被拒绝
    CHECK(mergeSh.merges.size() == 1u);
    mergeSh.ensureMetrics();
    CHECK(mergeSh.findMerge(1, 1) != nullptr && mergeSh.findMerge(1, 1)->r0 == 0);
    mergeSh.addMerge(2, 2, 3, 3);
    mergeSh.ensureMetrics();
    CHECK(mergeSh.findMerge(3, 3) != nullptr && mergeSh.findMerge(3, 3)->r0 == 2);

    // RFC 4180 多行 TSV 转义与 10 万行性能回归
    Sheet tsvSh;
    tsvSh.setText(0, 0, L"Line1\nLine2");
    tsvSh.setText(0, 1, L"He said \"Hi\"");
    tsvSh.rebuildMetrics();
    CHECK(tsvSh.formatSelectionTsv(0, 0, 0, 1) == L"\"Line1\nLine2\"\t\"He said \"\"Hi\"\"\"");

    auto t0 = std::chrono::steady_clock::now();
    Sheet big;
    big.rows = 100000;
    big.cols = 12;
    big.rebuildMetrics();
    int acc = 0;
    for (int i = 0; i < 10000; ++i) {
        acc += big.rowAtY(static_cast<float>((i * 277) % 2400000));
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(acc > 0 && ms < 100.0);
    std::printf("[PASS] StyleTable, hidden row/col metrics & 100K-row perf (%.2f ms)\n", ms);
}

void testZipInflateAndQuota() {
    using namespace el::spreadsheet::detail;

    // 1. Stored + Data Descriptor (Local Header size=0)
    // 2. Deflate 预置 raw deflate 块（"hello xlsx" 的标准静态未压缩/固定哈夫曼 RFC 1951 字节流）
    // 原始文本 "hello xlsx" (10 字节) 采用 RFC 1951 stored block: BFINAL=1, BTYPE=00 -> 0x01, LEN=10, NLEN=~10
    std::string rawDeflate;
    rawDeflate.push_back(static_cast<char>(0x01));
    rawDeflate.push_back(static_cast<char>(0x0A));
    rawDeflate.push_back(static_cast<char>(0x00));
    rawDeflate.push_back(static_cast<char>(0xF5));
    rawDeflate.push_back(static_cast<char>(0xFF));
    rawDeflate.append("hello xlsx");

    const auto zip = buildZipArchive({
        { "plain.txt", "abc123", 0, 6, true },
        { "compressed.txt", rawDeflate, 8, 10, false },
    });

    std::unordered_map<std::string, ZipEntryMeta> entries;
    std::string err;
    CHECK(indexZipArchive(zip, ZipQuota{}, &entries, &err));
    CHECK(entries.size() == 2u);

    std::string out1, out2;
    CHECK(extractZipEntry(zip, entries["plain.txt"], 1024, &out1, &err));
    CHECK(out1 == "abc123");
    CHECK(extractZipEntry(zip, entries["compressed.txt"], 1024, &out2, &err));
    CHECK(out2 == "hello xlsx");

    // 截断与配额炸弹拦截
    std::vector<uint8_t> truncated(zip.begin(), zip.begin() + 10);
    CHECK(!indexZipArchive(truncated, ZipQuota{}, &entries, &err));

    ZipQuota tightQuota;
    tightQuota.maxUncompressedTotal = 8;
    CHECK(!indexZipArchive(zip, tightQuota, &entries, &err));

    // 畸形 Zip64 EOCD Locator 偏移溢出防越界读回归
    std::vector<uint8_t> badZ64;
    pushLe32(badZ64, 0x07064B50u);  // Zip64 EOCD Locator
    pushLe32(badZ64, 0);
    pushLe32(badZ64, 0xFFFFFFF0u);  // z64Off low -> 0xFFFFFFFFFFFFFFF0 (加 56 会回绕)
    pushLe32(badZ64, 0xFFFFFFFFu);  // z64Off high
    pushLe32(badZ64, 1);
    pushLe32(badZ64, 0x06054B50u);  // EOCD 触发 Zip64 路径
    pushLe16(badZ64, 0);
    pushLe16(badZ64, 0);
    pushLe16(badZ64, 0xFFFFu);
    pushLe16(badZ64, 0xFFFFu);
    pushLe32(badZ64, 0xFFFFFFFFu);
    pushLe32(badZ64, 0xFFFFFFFFu);
    pushLe16(badZ64, 0);
    CHECK(!indexZipArchive(badZ64, ZipQuota{}, &entries, &err));
    std::printf("[PASS] ZIP Central Directory, Data Descriptor, raw deflate & quota guard\n");
}

void testXmlCursor() {
    using namespace el::spreadsheet::detail;
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<!-- comment <ignored/> -->"
        "<x:root r:id=\"rId1\" label=\"A &amp; B &#x4E2D;\">"
        "<x:t>Line1_x000A_Line2_x000D_</x:t>"
        "<x:c><![CDATA[<raw>&not_entity;]]></x:c>"
        "</x:root>";

    XmlCursor cur(xml);
    XmlToken tok;
    CHECK(cur.next(&tok) && tok.kind == XmlEventKind::StartTag && tok.name == "root");
    CHECK(getXmlAttr(tok.rawAttrs, "id") == "rId1");
    CHECK(getXmlAttr(tok.rawAttrs, "label") == "A & B \xE4\xB8\xAD");

    CHECK(cur.next(&tok) && tok.kind == XmlEventKind::StartTag && tok.name == "t");
    CHECK(cur.readElementText("t", true) == "Line1\nLine2");

    CHECK(cur.next(&tok) && tok.kind == XmlEventKind::StartTag && tok.name == "c");
    CHECK(cur.readElementText("c", true) == "<raw>&not_entity;");
    CHECK(decodeXmlText("_xD83D__xDE80_", true) == "\xF0\x9F\x9A\x80");
    std::printf("[PASS] XmlCursor (comments, CDATA, namespace strip, entities & _xHHHH_)\n");
}

void testXlsxStylesAndTheme() {
    using namespace el::spreadsheet;
    using namespace el::spreadsheet::detail;

    XlsxStyleContext ctx;
    const std::string themeXml =
        "<a:theme><a:themeElements><a:clrScheme name=\"Test\">"
        "<a:dk1><a:sysClr val=\"windowText\" lastClr=\"112233\"/></a:dk1>"
        "<a:lt1><a:sysClr val=\"window\" lastClr=\"FAFAFA\"/></a:lt1>"
        "<a:accent1><a:srgbClr val=\"4472C4\"/></a:accent1>"
        "</a:clrScheme></a:themeElements></a:theme>";
    parseThemeXml(themeXml, &ctx);
    CHECK(ctx.themeColors[0] == 0xFFFAFAFAu);
    CHECK(ctx.themeColors[1] == 0xFF112233u);
    CHECK(ctx.themeColors[4] == 0xFF4472C4u);

    // 验证正/负 tint 方向与 indexed=64/65 回退
    const uint32_t lighter = applyColorTint(0xFF4472C4u, 0.5);
    const uint32_t darker = applyColorTint(0xFF4472C4u, -0.5);
    CHECK(((lighter >> 16) & 0xFFu) > 0x44u);
    CHECK(((darker >> 16) & 0xFFu) < 0x44u);
    CHECK(ctx.resolveColorAttrs("indexed=\"64\"") == 0u);
    CHECK(ctx.resolveColorAttrs("indexed=\"2\"") == 0xFFFF0000u);

    const std::string stylesXml =
        "<styleSheet>"
        "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"&quot;¥&quot;#,##0.00;[Red](&quot;¥&quot;#,##0.00)\"/></numFmts>"
        "<fonts count=\"2\">"
        "  <font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
        "  <font><b/><i/><strike/><u val=\"double\"/><sz val=\"14\"/><color theme=\"4\" tint=\"-0.25\"/><name val=\"Arial\"/></font>"
        "</fonts>"
        "<fills count=\"4\">"
        "  <fill><patternFill patternType=\"none\"/></fill>"
        "  <fill><patternFill patternType=\"gray125\"/></fill>"
        "  <fill><patternFill patternType=\"solid\"><fgColor rgb=\"FFFFF2CC\"/></patternFill></fill>"
        "  <fill><gradientFill degree=\"90\"><stop position=\"0\"><color rgb=\"FF1E3A8A\"/></stop><stop position=\"1\"><color rgb=\"FF3B82F6\"/></stop></gradientFill></fill>"
        "</fills>"
        "<borders count=\"2\">"
        "  <border/>"
        "  <border><top style=\"thin\"><color rgb=\"FF000000\"/></top><bottom style=\"double\"><color theme=\"4\"/></bottom></border>"
        "</borders>"
        "<cellStyleXfs count=\"2\">"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"0\"/>"
        "  <xf fontId=\"1\" fillId=\"3\" borderId=\"1\" numFmtId=\"164\">"
        "    <alignment horizontal=\"right\" vertical=\"top\" wrapText=\"1\" indent=\"1\"/>"
        "  </xf>"
        "</cellStyleXfs>"
        "<cellXfs count=\"4\">"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"0\" xfId=\"0\"/>"
        "  <xf fontId=\"1\" fillId=\"2\" borderId=\"1\" numFmtId=\"164\" xfId=\"0\">"
        "    <alignment horizontal=\"center\" vertical=\"center\" wrapText=\"1\" indent=\"2\" textRotation=\"135\"/>"
        "  </xf>"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"0\" xfId=\"1\" applyFont=\"0\" applyFill=\"0\" applyBorder=\"0\" applyNumberFormat=\"0\" applyAlignment=\"0\"/>"
        "  <xf xfId=\"1\"><alignment horizontal=\"center\"/></xf>"
        "</cellXfs>"
        "</styleSheet>";

    StyleTable st;
    parseStylesXml(stylesXml, &ctx, &st);
    CHECK(ctx.cellXfs.size() == 4u);
    const CellStyle& cs = st.get(ctx.cellXfs[1].styleId);
    CHECK(cs.font.bold && cs.font.italic && cs.font.strike);
    CHECK(cs.font.underline == UnderlineStyle::Double);
    CHECK(std::fabs(cs.font.sizePt - 14.f) < 0.01f);
    CHECK(cs.font.family == L"Arial");
    CHECK(cs.bgArgb == 0xFFFFF2CCu);
    CHECK(cs.border.top.style == BorderStyle::Thin);
    CHECK(cs.border.bottom.style == BorderStyle::Double && cs.border.bottom.argb == 0xFF4472C4u);
    CHECK(cs.hAlign == HAlign::Center && cs.vAlign == VAlign::Middle);
    CHECK(cs.wrapText && cs.indent == 2 && cs.textRotation == -45);
    const CellStyle& inherited = st.get(ctx.cellXfs[2].styleId);
    CHECK(inherited.font.bold && inherited.bgArgb == 0xFF1E3A8Au && inherited.border.bottom.style == BorderStyle::Double);
    CHECK(inherited.hAlign == HAlign::Right && inherited.vAlign == VAlign::Top && inherited.wrapText && inherited.indent == 1);
    CHECK(ctx.cellXfs[2].numFmtId == 164);
    const CellStyle& partialOverride = st.get(ctx.cellXfs[3].styleId);
    CHECK(partialOverride.font.bold && partialOverride.bgArgb == 0xFF1E3A8Au);
    CHECK(partialOverride.hAlign == HAlign::Center && partialOverride.vAlign == VAlign::Top && partialOverride.wrapText);
    std::printf("[PASS] Theme palette, HLS tint, 64-color indexed & styles.xml parsing\n");
}

void testNumberAndDateFormatting() {
    using namespace el::spreadsheet::detail;

    // 数值：千分位、小数、百分比、科学计数法、四段式与 [Red] 条件色
    CHECK(formatExcelNumber(1234567.89, 4, "", false).text == L"1,234,567.89");
    CHECK(formatExcelNumber(0.156, 10, "", false).text == L"15.60%");
    CHECK(formatExcelNumber(1234.5, 11, "", false).text == L"1.23E+03");

    const auto negRed = formatExcelNumber(-42.5, 164, "[$¥-804]#,##0.00;[Red]([$¥-804]#,##0.00);\"-\"", false);
    CHECK(negRed.text == L"(¥42.50)");
    CHECK(negRed.overrideFgArgb == 0xFFC00000u);

    const auto zeroDash = formatExcelNumber(0.0, 164, "#,##0.00;[Red](#,##0.00);\"-\"", false);
    CHECK(zeroDash.text == L"-");

    // 1900 日期序列号边界：59=1900-02-28，60=1900-02-29(假闰日)，61=1900-03-01，45658=2025-01-01
    CHECK(formatExcelNumber(59.0, 14, "", false).text == L"1900-02-28");
    CHECK(formatExcelNumber(60.0, 14, "", false).text == L"1900-02-29");
    CHECK(formatExcelNumber(61.0, 14, "", false).text == L"1900-03-01");
    const auto d2025 = formatExcelNumber(45658.0, 14, "", false);
    CHECK(d2025.isDate && d2025.text == L"2025-01-01");

    // 1904 日期纪元：0 = 1904-01-01
    CHECK(formatExcelNumber(0.0, 14, "", true).text == L"1904-01-01");

    // 月份 vs 分钟上下文区分（含中文定界符与引号内 's'）、小数秒、@ 文本格式、负零、# 零值与条件分段
    CHECK(formatExcelNumber(45658.5215277778, 0, "yyyy-mm-dd hh:mm:ss", false).text == L"2025-01-01 12:31:00");
    CHECK(formatExcelNumber(45658.5215277778, 0, "mm\" sales\"", false).text == L"01 sales");
    CHECK(formatExcelNumber(45658.5215277778, 0, "mm\"\xE5\x88\x86\xE9\x92\x9F\"ss\"\xE7\xA7\x92\"", false).text == L"31分钟00秒");
    CHECK(formatExcelNumber(0.0014525463, 47, "", false).text == L"02:05.5");
    CHECK(formatExcelNumber(1.5, 46, "", false).text == L"36:00:00");
    CHECK(formatExcelNumber(12345.0, 49, "", false).text == L"12345");
    CHECK(formatExcelNumber(-0.001, 2, "", false).text == L"0.00");
    CHECK(formatExcelNumber(0.0, 0, "#,###", false).text == L"");
    CHECK(formatExcelNumber(0.5, 0, "#.00", false).text == L".50");
    const auto condNeg = formatExcelNumber(-5.0, 0, "[<0][Red]0.0;[>100]#,##0;0", false);
    CHECK(condNeg.text == L"-5.0" && condNeg.overrideFgArgb == 0xFFC00000u);
    const auto condParen = formatExcelNumber(-100.0, 0, "[<0](#,##0);#,##0", false);
    CHECK(condParen.text == L"(100)");
    // NumberFormatCache 预编译复用一致性校验
    NumberFormatCache fmtCache;
    CHECK(applyCompiledNumberFormat(1234567.89, fmtCache.get(4, ""), false).text == L"1,234,567.89");
    CHECK(applyCompiledNumberFormat(-42.5, fmtCache.get(164, "[$¥-804]#,##0.00;[Red]([$¥-804]#,##0.00);\"-\""), false).text == L"(¥42.50)");
    CHECK(applyCompiledNumberFormat(45658.0, fmtCache.get(14, ""), false).text == L"2025-01-01");
    const auto badDate = formatExcelNumber(-10.0, 14, "", false);
    CHECK(!badDate.isDate && badDate.text == L"-10");
    std::printf("[PASS] Excel number/currency/conditional-color & 1900/1904 date formatting\n");
}

void testEndToEndXlsxAndMergeBorders() {
    using namespace el::spreadsheet;

    const std::string workbookXml =
        "<workbook xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheets>"
        "  <sheet name=\"HiddenMeta\" sheetId=\"1\" state=\"hidden\" r:id=\"rId1\"/>"
        "  <sheet name=\"Q4Report\" sheetId=\"2\" r:id=\"rId2\"/>"
        "</sheets></workbook>";

    const std::string relsXml =
        "<Relationships>"
        "  <Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "  <Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/>"
        "  <Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "  <Relationship Id=\"rId4\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
        "</Relationships>";

    const std::string stylesXml =
        "<styleSheet>"
        "<fonts count=\"2\">"
        "  <font><sz val=\"11\"/></font>"
        "  <font><b/><sz val=\"12\"/><color rgb=\"FF1F4E79\"/></font>"
        "</fonts>"
        "<fills count=\"3\">"
        "  <fill><patternFill patternType=\"none\"/></fill>"
        "  <fill><patternFill patternType=\"gray125\"/></fill>"
        "  <fill><patternFill patternType=\"solid\"><fgColor rgb=\"FFD9E1F2\"/></patternFill></fill>"
        "</fills>"
        "<borders count=\"4\">"
        "  <border/>"
        "  <border><top style=\"thin\"/><left style=\"thin\"/></border>"
        "  <border><bottom style=\"thick\"><color rgb=\"FF1F4E79\"/></bottom></border>"
        "  <border><right style=\"medium\"><color rgb=\"FF008000\"/></right></border>"
        "</borders>"
        "<cellXfs count=\"5\">"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"0\"/>"
        "  <xf fontId=\"1\" fillId=\"2\" borderId=\"1\" numFmtId=\"0\"/>"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"2\" numFmtId=\"0\"/>"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"3\" numFmtId=\"0\"/>"
        "  <xf fontId=\"0\" fillId=\"0\" borderId=\"0\" numFmtId=\"10\"/>"
        "</cellXfs></styleSheet>";

    // 共享字符串含普通串、富文本串与注音 <rPh>（注音须被跳过）
    const std::string sharedStringsXml =
        "<sst count=\"2\" uniqueCount=\"2\">"
        "  <si><t>标题</t><rPh sb=\"0\" eb=\"2\"><t>IGNORED</t></rPh></si>"
        "  <si>"
        "    <r><rPr><b/><color rgb=\"FFFF0000\"/></rPr><t>Red</t></r>"
        "    <r><rPr><i/></rPr><t>Note</t></r>"
        "  </si>"
        "</sst>";

    const std::string sheet1Xml = "<worksheet><sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c></row></sheetData></worksheet>";

    // sheet2: tabColor、showGridLines="0"、冻结 1 行 1 列、合并 A1:C2（底边在 A2..C2，右边在 C1..C2）、
    // 保留带底色空单元格 B3、省略 r 属性的顺序单元格、公式缓存值
    const std::string sheet2Xml =
        "<worksheet>"
        "<sheetPr><tabColor rgb=\"FF3B82F6\"/></sheetPr>"
        "<sheetViews><sheetView showGridLines=\"0\"><pane xSplit=\"1\" ySplit=\"1\" state=\"frozen\"/></sheetView></sheetViews>"
        "<cols><col min=\"1\" max=\"1\" width=\"20\"/><col min=\"2\" max=\"2\" width=\"12\" hidden=\"1\"/><col min=\"4\" max=\"16384\" hidden=\"1\"/></cols>"
        "<sheetData>"
        "  <row r=\"1\" ht=\"24\" customHeight=\"1\">"
        "    <c r=\"A1\" t=\"s\" s=\"1\"><v>0</v></c>"
        "    <c r=\"C1\" s=\"3\"/>"
        "  </row>"
        "  <row r=\"2\">"
        "    <c r=\"A2\" s=\"2\"/>"
        "    <c r=\"C2\" s=\"3\"/>"
        "  </row>"
        "  <row r=\"3\">"
        "    <c r=\"A3\" t=\"s\"><v>1</v></c>"
        "    <c s=\"1\"/>"
        "    <c s=\"4\"><f t=\"shared\" si=\"0\">A3+$B$1+C$3</f><v>0.25</v></c>"
        "  </row>"
        "  <row r=\"4\">"
        "    <c r=\"A4\" t=\"d\"><v>2025-05-01</v></c>"
        "    <c r=\"C4\" s=\"4\"><f t=\"shared\" si=\"0\"/><v>0.5</v></c>"
        "  </row>"
        "</sheetData>"
        "<mergeCells count=\"1\"><mergeCell ref=\"A1:C2\"/></mergeCells>"
        "</worksheet>";

    const auto zip = buildZipArchive({
        { "xl/workbook.xml", workbookXml },
        { "xl/_rels/workbook.xml.rels", relsXml },
        { "xl/styles.xml", stylesXml },
        { "xl/sharedStrings.xml", sharedStringsXml },
        { "xl/worksheets/sheet1.xml", sheet1Xml },
        { "xl/worksheets/sheet2.xml", sheet2Xml },
    });

    Workbook wb;
    std::string err;
    CHECK(Workbook::parseXlsx(zip, &wb, XlsxOptions{}, &err));
    CHECK(wb.origin == SheetOrigin::Xlsx);
    CHECK(wb.sheets.size() == 2u);
    CHECK(wb.sheets[0].hidden);
    CHECK(wb.activeSheet == 1u);

    const Sheet& sh = wb.sheets[1];
    CHECK(sh.name == L"Q4Report");
    CHECK(sh.tabColorArgb == 0xFF3B82F6u);
    CHECK(!sh.showGridLines);
    CHECK(sh.frozenRows == 1 && sh.frozenCols == 1);
    CHECK(sh.cols == 3);  // <col min="4" max="16384" hidden="1"/> 不得把 3 列表撑大
    CHECK(sh.isColHidden(1) && !sh.isColHidden(0));

    // A1: 注音跳过 + 合并区四边边框归并（top=thin, left=thin, bottom=thick, right=medium）
    const Cell* a1 = sh.findCell(0, 0);
    CHECK(a1 && a1->text == L"标题");
    const CellStyle& a1St = wb.styles.get(a1->styleId);
    CHECK(a1St.bgArgb == 0xFFD9E1F2u);
    CHECK(a1St.border.top.style == BorderStyle::Thin);
    CHECK(a1St.border.left.style == BorderStyle::Thin);
    CHECK(a1St.border.bottom.style == BorderStyle::Thick && a1St.border.bottom.argb == 0xFF1F4E79u);
    CHECK(a1St.border.right.style == BorderStyle::Medium && a1St.border.right.argb == 0xFF008000u);

    // A3: 富文本共享字符串（出现 <rPr> 时未写出的 italic/bold 显式置 false，不继承单元格字体）
    const Cell* a3 = sh.findCell(2, 0);
    CHECK(a3 && a3->text == L"RedNote");
    const auto* runs = sh.findRichText(2, 0);
    CHECK(runs && runs->size() == 2u && (*runs)[0].font.bold.value_or(false) &&
          !(*runs)[0].font.italic.value_or(true) && (*runs)[0].font.colorArgb == 0xFFFF0000u);
    CHECK((*runs)[1].font.italic.value_or(false) && !(*runs)[1].font.bold.value_or(true) && (*runs)[1].text == L"Note");

    // B3: 省略 r 属性且带底色的空单元格被保留
    const Cell* b3 = sh.findCell(2, 1);
    CHECK(b3 && b3->text.empty() && wb.styles.get(b3->styleId).bgArgb == 0xFFD9E1F2u);

    // C3 & C4: 共享公式主格与从属自闭合格按行列偏移重写相对引用（绝对引用 $B$1 与 C$3 行号锁定保持不变）
    const Cell* c3 = sh.findCell(2, 2);
    const std::wstring* f3 = sh.findFormula(2, 2);
    CHECK(c3 && f3 && *f3 == L"=A3+$B$1+C$3" && c3->text == L"25.00%" && c3->isNumeric());
    const Cell* a4 = sh.findCell(3, 0);
    CHECK(a4 && a4->valueType == CellValueType::Date && a4->text == L"2025-05-01");
    const Cell* c4 = sh.findCell(3, 2);
    const std::wstring* f4 = sh.findFormula(3, 2);
    CHECK(c4 && f4 && *f4 == L"=A4+$B$1+C$3" && c4->text == L"50.00%");
    std::printf("[PASS] End-to-end XLSX parsing, rich text, styled blanks & merge border reconciliation\n");
}

}  // namespace

int main() {
    testStyleTableAndHiddenMetrics();
    testZipInflateAndQuota();
    testXmlCursor();
    testXlsxStylesAndTheme();
    testNumberAndDateFormatting();
    testEndToEndXlsxAndMergeBorders();

    if (gFailCount > 0) {
        std::fprintf(stderr, "spreadsheet_test FAILED (%d assertions failed)\n", gFailCount);
        return 1;
    }
    std::printf("ALL spreadsheet_test PASSED!\n");
    return 0;
}
