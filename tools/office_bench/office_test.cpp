// el_ooxml / el_docx / el_pptx 核心引擎单元测试：
// 覆盖 .rels/主题色/MediaStore 懒解压、Word 样式级联与防环/多级中文编号/合并条件表格/OMML转LaTeX/嵌套表拍平、
// PPTX 三层母版继承/群组仿射变换/预设与自定义几何/翻转与表格备注，以及大数据量解析性能验证。
#include "el/config.h"
#include "el/ooxml/media_store.h"
#include "el/ooxml/rich_doc.h"
#include "drawing_theme.h"
#include "media_store_builder.h"
#include "relationships.h"
#include "xml_cursor.h"
#include "zip_archive.h"

#if !defined(EL_NO_DOCX)
#include "el/docx/document.h"
#include "docx_omml.h"
#endif

#if !defined(EL_NO_PPTX)
#include "el/pptx/presentation.h"
#include "pptx_geometry.h"
#endif

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

// 轻量 STORE 模式 ZIP 打包器（用于纯内存构造测试用 .docx / .pptx 包，零外部依赖）
uint32_t crc32Bytes(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

void pushU16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void pushU32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<char>((v >> 16) & 0xFFu));
    out.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

std::string buildZip(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string out;
    std::string central;
    for (const auto& [name, content] : entries) {
        const uint32_t offset = static_cast<uint32_t>(out.size());
        const uint32_t crc = crc32Bytes(reinterpret_cast<const uint8_t*>(content.data()), content.size());
        const uint32_t sz = static_cast<uint32_t>(content.size());
        const uint16_t nlen = static_cast<uint16_t>(name.size());

        pushU32(out, 0x04034B50u);
        pushU16(out, 20u);
        pushU16(out, 0u);
        pushU16(out, 0u);  // STORE
        pushU16(out, 0u);
        pushU16(out, 0u);
        pushU32(out, crc);
        pushU32(out, sz);
        pushU32(out, sz);
        pushU16(out, nlen);
        pushU16(out, 0u);
        out.append(name);
        out.append(content);

        pushU32(central, 0x02014B50u);
        pushU16(central, 20u);
        pushU16(central, 20u);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU32(central, crc);
        pushU32(central, sz);
        pushU32(central, sz);
        pushU16(central, nlen);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU16(central, 0u);
        pushU32(central, 0u);
        pushU32(central, offset);
        central.append(name);
    }

    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    const uint32_t cdSize = static_cast<uint32_t>(central.size());
    out.append(central);

    pushU32(out, 0x06054B50u);
    pushU16(out, 0u);
    pushU16(out, 0u);
    pushU16(out, static_cast<uint16_t>(entries.size()));
    pushU16(out, static_cast<uint16_t>(entries.size()));
    pushU32(out, cdSize);
    pushU32(out, cdOffset);
    pushU16(out, 0u);
    return out;
}

std::string makeTinyPng2x3() {
    static const uint8_t kPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02,
        0x00, 0x00, 0x00, 0x03,
        0x08, 0x02, 0x00, 0x00, 0x00,
        0x12, 0x34, 0x56, 0x78
    };
    return std::string(reinterpret_cast<const char*>(kPng), sizeof(kPng));
}

void testOoxmlCore() {
    using namespace el::ooxml;

    // 1) .rels 路径规范化、%20 百分号解码与外部链接
    CHECK(normalizePartPath("ppt/slides/", "../media/Image1.PNG") == "ppt/media/image1.png");
    CHECK(relsPathForPart("word/document.xml") == "word/_rels/document.xml.rels");
    const std::string relsXml =
        R"(<?xml version="1.0"?>
        <Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="../media/my%20pic.png"/>
          <Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="https://example.com" TargetMode="External"/>
        </Relationships>)";
    auto rels = parseRelationships(relsXml, "word/slides/");
    CHECK(rels.size() == 2);
    const auto* r1 = rels.findRel("rId1");
    const auto* r2 = rels.findRel("rId2");
    CHECK(r1 != nullptr && r1->target == "word/media/my pic.png" && !r1->external);
    CHECK(r2 != nullptr && r2->external && r2->target == "https://example.com");
    // 保序验证与孤立代理对过滤
    CHECK(rels.items.size() == 2u && rels.items[0].id == "rId1" && rels.items[1].id == "rId2");
    CHECK(decodeXmlText("A&#xD800;B", false) == "AB");
    uint32_t transparentHex = 0xFFFFFFFFu;
    CHECK(parseHexRgbColor("00FFFFFF", &transparentHex) && transparentHex == 0x00FFFFFFu);

    // 2) DrawingML 主题色与颜色变换
    ThemePalette theme;
    const std::string themeXml =
        R"(<a:theme xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
          <a:themeElements>
            <a:clrScheme name="Custom">
              <a:dk1><a:srgbClr val="102030"/></a:dk1>
              <a:lt1><a:srgbClr val="FAFAFA"/></a:lt1>
              <a:accent1><a:srgbClr val="2B579A"/></a:accent1>
            </a:clrScheme>
            <a:fontScheme name="CustomFonts">
              <a:majorFont><a:latin typeface="Segoe UI"/><a:ea typeface="Microsoft YaHei"/></a:majorFont>
              <a:minorFont><a:latin typeface="Calibri"/><a:ea typeface="SimSun"/></a:minorFont>
            </a:fontScheme>
          </a:themeElements>
        </a:theme>)";
    parseThemeXml(themeXml, &theme);
    CHECK(theme.colors[1] == 0xFF102030u);
    CHECK(theme.colors[0] == 0xFFFAFAFAu);
    CHECK(theme.colors[4] == 0xFF2B579Au);
    CHECK(theme.majorLatinFont == L"Segoe UI");
    CHECK(theme.minorEastAsiaFont == L"SimSun");
    const uint32_t alphaColor = applyColorAlpha(0xFF2B579Au, 0.5);
    CHECK(((alphaColor >> 24) & 0xFFu) >= 127u && ((alphaColor >> 24) & 0xFFu) <= 128u);
    const uint32_t tintColor = applyColorTint(0xFF000000u, 0.5);
    CHECK(((tintColor >> 16) & 0xFFu) >= 127u);
    // hueMod 在 [0, 1) 归一化色相空间取模：蓝 (h=2/3) * 1.5 -> h=0.0 (红)
    const uint32_t hueModCol = applyColorHueMod(0xFF0000FFu, 1.5);
    CHECK(((hueModCol >> 16) & 0xFFu) >= 250u && (hueModCol & 0xFFu) <= 5u);

    // 3) MediaStore 内存模式与文件模式懒提取
    const std::string png = makeTinyPng2x3();
    const std::string zipBytes = buildZip({{"word/media/image1.png", png}});
    const std::span<const uint8_t> zipSpan(reinterpret_cast<const uint8_t*>(zipBytes.data()), zipBytes.size());

    ZipEntryMap entries;
    CHECK(indexZipArchive(zipSpan, {}, &entries));

    auto memBuilder = MediaStoreBuilder::createForMemory(zipSpan, entries);
    const uint32_t id1 = memBuilder.registerPart("word/media/image1.png");
    const uint32_t idDup = memBuilder.registerPart("word/media/image1.png");
    CHECK(id1 != 0u && id1 == idDup);
    auto memStore = memBuilder.finish();
    CHECK(memStore != nullptr && memStore->count() == 1);
    CHECK(memStore->kind(id1) == MediaKind::Png);
    std::vector<uint8_t> raw;
    CHECK(memStore->extract(id1, &raw));
    CHECK(raw.size() == png.size() && std::memcmp(raw.data(), png.data(), png.size()) == 0);

    const auto tmpPath = std::filesystem::temp_directory_path() / "elcpp_office_test_media.zip";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        ofs.write(zipBytes.data(), static_cast<std::streamsize>(zipBytes.size()));
    }
    ZipFileReader fileReader;
    CHECK(fileReader.open(tmpPath.wstring(), 1024u * 1024u, {}));
    auto fileBuilder = MediaStoreBuilder::createForFile(fileReader);
    const uint32_t fid = fileBuilder.registerPart("word/media/image1.png");
    auto fileStore = fileBuilder.finish();
    CHECK(fileStore != nullptr && fid != 0u);
    std::vector<uint8_t> fRaw;
    CHECK(fileStore->extract(fid, &fRaw));
    CHECK(fRaw.size() == png.size() && std::memcmp(fRaw.data(), png.data(), png.size()) == 0);
    fileStore.reset();
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
}

#if !defined(EL_NO_DOCX)
void testDocxEngine() {
    using namespace el::docx;
    using namespace el::ooxml;

    // 1) OMML -> LaTeX 覆盖分式、上下标、根号、求和
    {
        const std::string omml =
            R"(<m:oMath xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math">
              <m:nary>
                <m:naryPr><m:chr m:val="∑"/></m:naryPr>
                <m:sub><m:r><m:t>i=1</m:t></m:r></m:sub>
                <m:sup><m:r><m:t>n</m:t></m:r></m:sup>
                <m:e>
                  <m:f>
                    <m:num><m:sSup><m:e><m:r><m:t>x</m:t></m:r></m:e><m:sup><m:r><m:t>2</m:t></m:r></m:sup></m:sSup></m:num>
                    <m:den><m:rad><m:e><m:r><m:t>n</m:t></m:r></m:e></m:rad></m:den>
                  </m:f>
                </m:e>
              </m:nary>
            </m:oMath>)";
        XmlCursor cur(omml);
        XmlToken tok;
        CHECK(cur.next(&tok) && tok.kind == XmlEventKind::StartTag);
        const std::wstring latex = parseOmmlToLatex(cur, "oMath");
        CHECK(latex.find(L"\\sum") != std::wstring::npos);
        CHECK(latex.find(L"\\frac") != std::wstring::npos);
        CHECK(latex.find(L"\\sqrt") != std::wstring::npos);
    }

    // 2) 完整 .docx 包解析：样式级联 + 环路保护 + 中文/多级编号 + 合并条件表格 + 嵌套表拍平 + 图片 + 超链接 + OMML + 分页
    const std::string stylesXml =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
          <w:docDefaults>
            <w:rPrDefault><w:rPr><w:sz w:val="22"/><w:color w:val="222222"/></w:rPr></w:rPrDefault>
          </w:docDefaults>
          <w:style w:type="paragraph" w:styleId="Heading1">
            <w:name w:val="heading 1"/>
            <w:pPr><w:outlineLvl w:val="0"/><w:spacing w:before="240" w:after="120"/></w:pPr>
            <w:rPr><w:b/><w:sz w:val="36"/><w:color w:val="1F4E79"/></w:rPr>
          </w:style>
          <w:style w:type="paragraph" w:styleId="CycleA">
            <w:basedOn w:val="CycleB"/>
            <w:rPr><w:i/></w:rPr>
          </w:style>
          <w:style w:type="paragraph" w:styleId="CycleB">
            <w:basedOn w:val="CycleA"/>
          </w:style>
          <w:style w:type="table" w:styleId="GridAccent">
            <w:tblStylePr w:type="firstRow">
              <w:tcPr><w:shd w:fill="2B579A"/></w:tcPr>
              <w:rPr><w:b/><w:color w:val="FFFFFF"/></w:rPr>
            </w:tblStylePr>
            <w:tblStylePr w:type="band1Horz">
              <w:tcPr><w:shd w:fill="EEF4FB"/></w:tcPr>
            </w:tblStylePr>
          </w:style>
        </w:styles>)";

    const std::string numberingXml =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <w:numbering xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
          <w:abstractNum w:abstractNumId="1">
            <w:lvl w:ilvl="0">
              <w:start w:val="1"/>
              <w:numFmt w:val="chineseCountingThousand"/>
              <w:lvlText w:val="%1、"/>
            </w:lvl>
            <w:lvl w:ilvl="1">
              <w:start w:val="1"/>
              <w:numFmt w:val="decimal"/>
              <w:lvlText w:val="%1.%2"/>
            </w:lvl>
          </w:abstractNum>
          <w:num w:numId="10">
            <w:abstractNumId w:val="1"/>
          </w:num>
        </w:numbering>)";

    const std::string docRels =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rIdStyle" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles" Target="styles.xml"/>
          <Relationship Id="rIdNum" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering" Target="numbering.xml"/>
          <Relationship Id="rIdImg" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/chart.png"/>
          <Relationship Id="rIdLink" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="https://deepseek.com" TargetMode="External"/>
        </Relationships>)";

    const std::string docXml =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"
                    xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"
                    xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
                    xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"
                    xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math">
          <w:body>
            <w:p>
              <w:pPr><w:pStyle w:val="Heading1"/></w:pPr>
              <w:r><w:t>架构总览</w:t></w:r>
            </w:p>
            <w:p>
              <w:pPr><w:pStyle w:val="CycleA"/></w:pPr>
              <w:r><w:t>防环样式验证</w:t></w:r>
              <w:hyperlink r:id="rIdLink"><w:r><w:t>官网链接</w:t></w:r></w:hyperlink>
            </w:p>
            <w:p>
              <w:pPr><w:numPr><w:ilvl w:val="0"/><w:numId w:val="10"/></w:numPr></w:pPr>
              <w:r><w:t>第一条中文编号</w:t></w:r>
            </w:p>
            <w:p>
              <w:pPr><w:numPr><w:ilvl w:val="1"/><w:numId w:val="10"/></w:numPr></w:pPr>
              <w:r><w:t>二级子编号</w:t></w:r>
            </w:p>
            <w:p>
              <m:oMathPara><m:oMath><m:f><m:num><m:r><m:t>a</m:t></m:r></m:num><m:den><m:r><m:t>b</m:t></m:r></m:den></m:f></m:oMath></m:oMathPara>
            </w:p>
            <w:p>
              <w:r>
                <w:drawing>
                  <wp:inline>
                    <wp:extent cx="1905000" cy="952500"/>
                    <a:graphic><a:graphicData><pic:pic xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture">
                      <pic:blipFill><a:blip r:embed="rIdImg"/></pic:blipFill>
                    </pic:pic></a:graphicData></a:graphic>
                  </wp:inline>
                </w:drawing>
              </w:r>
            </w:p>
            <w:tbl>
              <w:tblPr>
                <w:tblStyle w:val="GridAccent"/>
                <w:tblLook w:firstRow="1" w:noHBand="0"/>
              </w:tblPr>
              <w:tblGrid><w:gridCol w:w="3000"/><w:gridCol w:w="3000"/></w:tblGrid>
              <w:tr>
                <w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr><w:p><w:r><w:t>合并表头</w:t></w:r></w:p></w:tc>
              </w:tr>
              <w:tr>
                <w:tc><w:tcPr><w:vMerge w:val="restart"/></w:tcPr><w:p><w:r><w:t>纵合并</w:t></w:r></w:p></w:tc>
                <w:tc>
                  <w:tbl><w:tr><w:tc><w:p><w:r><w:t>嵌套单元</w:t></w:r></w:p></w:tc></w:tr></w:tbl>
                </w:tc>
              </w:tr>
              <w:tr>
                <w:tc><w:tcPr><w:vMerge/></w:tcPr><w:p/></w:tc>
                <w:tc><w:p><w:r><w:t>第三行右列</w:t></w:r></w:p></w:tc>
              </w:tr>
            </w:tbl>
            <w:p><w:r><w:br w:type="page"/></w:r></w:p>
            <w:p><w:r><w:t>第二页正文</w:t></w:r></w:p>
            <w:sectPr>
              <w:pgSz w:w="11906" w:h="16838"/>
              <w:pgMar w:top="1440" w:right="1440" w:bottom="1440" w:left="1440"/>
            </w:sectPr>
          </w:body>
        </w:document>)";

    const std::string docxBytes = buildZip({
        {"word/document.xml", docXml},
        {"word/_rels/document.xml.rels", docRels},
        {"word/styles.xml", stylesXml},
        {"word/numbering.xml", numberingXml},
        {"word/media/chart.png", makeTinyPng2x3()},
    });

    Document doc;
    std::string err;
    const bool ok = Document::parseDocx(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(docxBytes.data()), docxBytes.size()),
        &doc, {}, &err);
    CHECK(ok && err.empty());
    CHECK(!doc.outline.empty() && doc.outline[0].level == 1 && doc.outline[0].title == L"架构总览");
    CHECK(std::fabs(doc.pageSpec.pageWidthDip - 793.73f) < 2.f);

    bool foundCycleItalic = false;
    bool foundHyperlink = false;
    bool foundChineseNum = false;
    bool foundSubNum = false;
    bool foundFormula = false;
    bool foundImage = false;
    bool foundTable = false;
    bool foundPageBreak = false;

    for (const auto& blk : doc.blocks) {
        if (blk.kind == BlockKind::Paragraph) {
            const auto* para = blk.asParagraph();
            CHECK(para != nullptr);
            if (!para) continue;
            if (para->listMarker == L"一、") foundChineseNum = true;
            if (para->listMarker.find(L".1") != std::wstring::npos) foundSubNum = true;
            for (const auto& it : para->inlines) {
                if (it.text == L"防环样式验证" && it.style.italic) foundCycleItalic = true;
                if (it.text == L"官网链接" && it.hyperlinkUrl == L"https://deepseek.com") foundHyperlink = true;
                if (it.kind == InlineKind::Math && it.text.find(L"\\frac") != std::wstring::npos) foundFormula = true;
                if (it.kind == InlineKind::Image && it.mediaId != 0u) foundImage = true;
            }
        } else if (blk.kind == BlockKind::Table) {
            const auto* tbl = blk.asTable();
            CHECK(tbl != nullptr);
            if (!tbl) continue;
            foundTable = true;
            CHECK(tbl->rows.size() == 3);
            CHECK(tbl->rows[0].cells[0].colSpan == 2);
            CHECK(tbl->rows[0].cells[0].bgArgb == 0xFF2B579Au);
            CHECK(tbl->rows[1].cells[0].rowSpan == 2);
            CHECK(tbl->rows[2].cells[0].mergedContinuation);
            bool hasNestedText = false;
            for (const auto& p : tbl->rows[1].cells[1].paragraphs) {
                for (const auto& it : p.inlines) {
                    if (it.text.find(L"嵌套单元") != std::wstring::npos) hasNestedText = true;
                }
            }
            CHECK(hasNestedText);
        } else if (blk.kind == BlockKind::PageBreak) {
            foundPageBreak = true;
        }
    }
    CHECK(foundCycleItalic);
    CHECK(foundHyperlink);
    CHECK(foundChineseNum);
    CHECK(foundSubNum);
    CHECK(foundFormula);
    CHECK(foundImage);
    CHECK(foundTable);
    CHECK(foundPageBreak);

    // 2.5) 回归验证：非连续分节符、explicitNone、pPr/rPr 不污染正文、OMML eqArr 对齐 & 与 \sin、字面 _x0041_
    const std::string edgeDocXml = R"(<?xml version="1.0" encoding="UTF-8"?>
        <w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"
                    xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math">
          <w:body>
            <w:p>
              <w:pPr><w:rPr><w:b/><w:color w:val="FF0000"/></w:rPr><w:sectPr><w:pgSz w:w="11906" w:h="16838"/></w:sectPr></w:pPr>
              <w:r><w:t>literal_x0041_keep</w:t></w:r>
              <m:oMath><m:eqArr><m:e><m:func><m:fName><m:r><m:t>sin</m:t></m:r></m:fName><m:e><m:r><m:t>x</m:t></m:r></m:e></m:func><m:r><m:t>&amp;=1</m:t></m:r></m:e></m:eqArr></m:oMath>
            </w:p>
            <w:tbl>
              <w:tblPr><w:tblBorders><w:top w:val="single" w:sz="4" w:color="000000"/></w:tblBorders></w:tblPr>
              <w:tr><w:tc><w:tcPr><w:tcBorders><w:top w:val="none"/></w:tcBorders></w:tcPr>
                <w:p><w:r><w:t>NoTopBorder</w:t></w:r></w:p></w:tc></w:tr>
            </w:tbl>
          </w:body>
        </w:document>)";
    const std::string edgeDocx = buildZip({{"word/document.xml", edgeDocXml}});
    Document edgeDoc;
    CHECK(Document::parseDocx(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(edgeDocx.data()), edgeDocx.size()),
        &edgeDoc));
    CHECK(edgeDoc.blocks.size() == 3);
    const auto* ep0 = edgeDoc.blocks[0].asParagraph();
    CHECK(ep0 != nullptr && ep0->inlines.size() == 2 &&
          ep0->inlines[0].text == L"literal_x0041_keep" && !ep0->inlines[0].style.bold &&
          ep0->inlines[0].style.colorArgb == 0u);
    CHECK(ep0 && ep0->inlines[1].kind == InlineKind::Math &&
          ep0->inlines[1].text.find(L"\\sin") != std::wstring::npos &&
          ep0->inlines[1].text.find(L"&=1") != std::wstring::npos);
    CHECK(edgeDoc.blocks[1].kind == BlockKind::PageBreak);
    const auto* et2 = edgeDoc.blocks[2].asTable();
    CHECK(et2 != nullptr && et2->rows[0].cells[0].border.top.explicitNone);

    // 3) 2000 段落性能基准测试
    std::string bigBody = R"(<?xml version="1.0" encoding="UTF-8"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>)";
    bigBody.reserve(256 * 1024);
    for (int i = 0; i < 2000; ++i) {
        bigBody += "<w:p><w:r><w:t>性能压测段落第 ";
        bigBody += std::to_string(i);
        bigBody += " 条内容，验证零 DOM 拷贝流式解析速度。</w:t></w:r></w:p>";
    }
    bigBody += "</w:body></w:document>";
    const std::string bigDocx = buildZip({{"word/document.xml", bigBody}});
    Document bigDoc;
    const auto t0 = std::chrono::steady_clock::now();
    const bool bigOk = Document::parseDocx(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bigDocx.data()), bigDocx.size()),
        &bigDoc);
    const auto dtMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(bigOk && bigDoc.blocks.size() == 2000);
    std::printf("[PERF] el_docx 2000 paragraphs: %.2f ms\n", dtMs);
}
#endif

#if !defined(EL_NO_PPTX)
void testPptxEngine() {
    using namespace el::pptx;
    using namespace el::ooxml;

    // 1) 预设几何与自定义几何变换
    auto rr = buildPresetGeometry("roundRect", {0.2f}, 200.f, 100.f);
    CHECK(!rr.empty());
    auto arrow = buildPresetGeometry("rightArrow", {}, 160.f, 60.f);
    CHECK(arrow.size() >= 7);

    std::vector<CustomPathCmd> rawCmds = {
        {CustomPathCmd::Op::MoveTo, {0.f, 0.f, 0.f, 0.f, 0.f, 0.f}},
        {CustomPathCmd::Op::LineTo, {100.f, 50.f, 0.f, 0.f, 0.f, 0.f}},
        {CustomPathCmd::Op::Close, {0.f, 0.f, 0.f, 0.f, 0.f, 0.f}},
    };
    auto scaled = transformCustomPath(rawCmds, 100.f, 50.f, 300.f, 150.f);
    CHECK(scaled.size() == 3 && std::fabs(scaled[1].pts[0] - 300.f) < 0.01f && std::fabs(scaled[1].pts[1] - 150.f) < 0.01f);

    // 2) 完整 .pptx 包解析：三层母版继承 + txStyles + grpSp 仿射 + 翻转 + normAutofit + 图片裁剪 + 表格 + 备注 + SmartArt 降级
    const std::string presXml =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <p:presentation xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
                        xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
                        xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
          <p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rIdM1"/></p:sldMasterIdLst>
          <p:sldIdLst><p:sldId id="256" r:id="rIdS1"/></p:sldIdLst>
          <p:sldSz cx="12192000" cy="6858000"/>
          <p:defaultTextStyle>
            <a:lvl1pPr><a:defRPr sz="1600"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill></a:defRPr></a:lvl1pPr>
          </p:defaultTextStyle>
        </p:presentation>)";

    const std::string presRels =
        R"(<?xml version="1.0" encoding="UTF-8"?>
        <Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rIdM1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster" Target="slideMasters/slideMaster1.xml"/>
          <Relationship Id="rIdS1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide" Target="slides/slide1.xml"/>
          <Relationship Id="rIdT1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme" Target="theme/theme1.xml"/>
        </Relationships>)";

    const std::string themeXml =
        R"(<a:theme xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
          <a:themeElements><a:clrScheme name="Deck">
            <a:dk1><a:srgbClr val="111827"/></a:dk1>
            <a:lt1><a:srgbClr val="FFFFFF"/></a:lt1>
            <a:accent1><a:srgbClr val="2563EB"/></a:accent1>
          </a:clrScheme></a:themeElements>
        </a:theme>)";

    const std::string masterXml =
        R"(<p:sldMaster xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
                        xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
          <p:cSld>
            <p:bg><p:bgPr><a:solidFill><a:srgbClr val="F8FAFC"/></a:solidFill></p:bgPr></p:bg>
            <p:spTree/>
          </p:cSld>
          <p:clrMap bg1="lt1" tx1="dk1" accent1="accent1"/>
          <p:txStyles>
            <p:titleStyle><a:lvl1pPr><a:defRPr sz="3600" b="1"><a:solidFill><a:schemeClr val="accent1"/></a:solidFill></a:defRPr></a:lvl1pPr></p:titleStyle>
            <p:bodyStyle><a:lvl1pPr><a:buChar char="•"/><a:defRPr sz="2000"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill></a:defRPr></a:lvl1pPr></p:bodyStyle>
            <p:otherStyle><a:lvl1pPr><a:defRPr sz="1600"><a:solidFill><a:schemeClr val="tx1"/></a:solidFill></a:defRPr></a:lvl1pPr></p:otherStyle>
          </p:txStyles>
        </p:sldMaster>)";

    const std::string masterRels =
        R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rIdT" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/theme" Target="../theme/theme1.xml"/>
        </Relationships>)";

    const std::string layoutXml =
        R"(<p:sldLayout xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
                        xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
          <p:cSld><p:spTree>
            <p:sp>
              <p:nvSpPr><p:cNvPr id="2" name="TitlePh"/><p:cNvSpPr/><p:nvPr><p:ph type="title"/></p:nvPr></p:nvSpPr>
              <p:spPr><a:xfrm><a:off x="914400" y="457200"/><a:ext cx="9144000" cy="914400"/></a:xfrm></p:spPr>
            </p:sp>
            <p:sp>
              <p:nvSpPr><p:cNvPr id="3" name="BodyPh"/><p:cNvSpPr/><p:nvPr><p:ph type="body" idx="1"/></p:nvPr></p:nvSpPr>
              <p:spPr><a:xfrm><a:off x="914400" y="1500000"/><a:ext cx="9144000" cy="914400"/></a:xfrm></p:spPr>
            </p:sp>
          </p:spTree></p:cSld>
        </p:sldLayout>)";

    const std::string layoutRels =
        R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rIdM" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideMaster" Target="../slideMasters/slideMaster1.xml"/>
        </Relationships>)";

    const std::string slide1Rels =
        R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
          <Relationship Id="rIdL" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slideLayout" Target="../slideLayouts/slideLayout1.xml"/>
          <Relationship Id="rIdImg" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="../media/hero.png"/>
          <Relationship Id="rIdNotes" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/notesSlide" Target="../notesSlides/notesSlide1.xml"/>
        </Relationships>)";

    const std::string slide1Xml =
        R"(<p:sld xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
                  xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
                  xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
          <p:cSld><p:spTree>
            <p:sp>
              <p:nvSpPr><p:cNvPr id="2" name="Title"/><p:cNvSpPr/><p:nvPr><p:ph type="title"/></p:nvPr></p:nvSpPr>
              <p:spPr/>
              <p:txBody><a:bodyPr><a:normAutofit fontScale="85000"/></a:bodyPr><a:p><a:r><a:t>季度技术汇报</a:t></a:r></a:p></p:txBody>
            </p:sp>
            <p:sp>
              <p:nvSpPr><p:cNvPr id="3" name="BodyByIdxOnly"/><p:cNvSpPr/><p:nvPr><p:ph idx="1"/></p:nvPr></p:nvSpPr>
              <p:spPr/>
              <p:txBody><a:bodyPr/><a:p><a:r><a:t>idx_x0041_body</a:t></a:r></a:p></p:txBody>
            </p:sp>
            <p:sp>
              <p:nvSpPr><p:cNvPr id="4" name="StyledBtn"/><p:cNvSpPr/><p:nvPr/></p:nvSpPr>
              <p:spPr><a:xfrm><a:off x="914400" y="2500000"/><a:ext cx="1828800" cy="457200"/></a:xfrm><a:prstGeom prst="roundRect"/><a:solidFill><a:schemeClr val="accent1"/></a:solidFill></p:spPr>
              <p:style><a:fontRef idx="minor"><a:schemeClr val="lt1"/></a:fontRef></p:style>
              <p:txBody><a:bodyPr/><a:p><a:r><a:t>白字按钮</a:t></a:r></a:p><a:p><a:endParaRPr sz="2800"/></a:p></p:txBody>
            </p:sp>
            <p:cxnSp>
              <p:nvCxnSpPr><p:cNvPr id="5" name="Cxn1"/><p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr>
              <p:spPr><a:xfrm><a:off x="2800000" y="2700000"/><a:ext cx="914400" cy="0"/></a:xfrm><a:prstGeom prst="line"/><a:ln w="25400"><a:tailEnd type="triangle"/></a:ln></p:spPr>
              <p:style><a:lnRef idx="1"><a:schemeClr val="accent1"/></a:lnRef></p:style>
            </p:cxnSp>
            <p:grpSp>
              <p:nvGrpSpPr><p:cNvPr id="10" name="Group1"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>
              <p:grpSpPr>
                <a:xfrm><a:off x="914400" y="1828800"/><a:ext cx="3657600" cy="1828800"/>
                        <a:chOff x="0" y="0"/><a:chExt cx="1828800" cy="914400"/></a:xfrm>
              </p:grpSpPr>
              <p:sp>
                <p:nvSpPr><p:cNvPr id="11" name="Arrow"/><p:cNvSpPr/><p:nvPr/></p:nvSpPr>
                <p:spPr>
                  <a:xfrm flipH="1"><a:off x="914400" y="0"/><a:ext cx="914400" cy="914400"/></a:xfrm>
                  <a:prstGeom prst="rightArrow"/>
                  <a:solidFill><a:schemeClr val="accent1"/></a:solidFill>
                </p:spPr>
                <p:txBody><a:bodyPr/><a:p><a:r><a:t>反转图形</a:t></a:r></a:p></p:txBody>
              </p:sp>
            </p:grpSp>
            <p:pic>
              <p:nvPicPr><p:cNvPr id="20" name="Hero"/><p:cNvPicPr/><p:nvPr/></p:nvPicPr>
              <p:blipFill><a:blip r:embed="rIdImg"/><a:srcRect l="10000" t="0" r="10000" b="0"/></p:blipFill>
              <p:spPr><a:xfrm><a:off x="5486400" y="1828800"/><a:ext cx="2743200" cy="1828800"/></a:xfrm></p:spPr>
            </p:pic>
            <p:graphicFrame>
              <p:nvGraphicFramePr><p:cNvPr id="30" name="Metrics"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>
              <p:xfrm><a:off x="914400" y="4000000"/><a:ext cx="5486400" cy="1371600"/></p:xfrm>
              <a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/table">
                <a:tbl>
                  <a:tblPr firstRow="1" bandRow="1"><a:tableStyleId>{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}</a:tableStyleId></a:tblPr>
                  <a:tblGrid><a:gridCol w="2743200"/><a:gridCol w="2743200"/></a:tblGrid>
                  <a:tr h="685800">
                    <a:tc gridSpan="2"><a:txBody><a:p><a:r><a:t>指标表</a:t></a:r></a:p></a:txBody></a:tc>
                    <a:tc hMerge="1"/>
                  </a:tr>
                </a:tbl>
              </a:graphicData></a:graphic>
            </p:graphicFrame>
            <p:graphicFrame>
              <p:nvGraphicFramePr><p:cNvPr id="31" name="Chart1"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>
              <p:xfrm><a:off x="6800000" y="4000000"/><a:ext cx="2743200" cy="1371600"/></p:xfrm>
              <a:graphic><a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/chart"/></a:graphic>
            </p:graphicFrame>
          </p:spTree></p:cSld>
        </p:sld>)";

    const std::string notes1Xml =
        R"(<p:notes xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
                    xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
          <p:cSld><p:spTree><p:sp>
            <p:nvSpPr><p:cNvPr id="2" name="Notes"/><p:cNvSpPr/><p:nvPr><p:ph type="body"/></p:nvPr></p:nvSpPr>
            <p:txBody><a:p><a:r><a:t>演讲者备注：重点展示性能数据。</a:t></a:r></a:p></p:txBody>
          </p:sp></p:spTree></p:cSld>
        </p:notes>)";

    const std::string pptxBytes = buildZip({
        {"ppt/presentation.xml", presXml},
        {"ppt/_rels/presentation.xml.rels", presRels},
        {"ppt/theme/theme1.xml", themeXml},
        {"ppt/slideMasters/slideMaster1.xml", masterXml},
        {"ppt/slideMasters/_rels/slideMaster1.xml.rels", masterRels},
        {"ppt/slideLayouts/slideLayout1.xml", layoutXml},
        {"ppt/slideLayouts/_rels/slideLayout1.xml.rels", layoutRels},
        {"ppt/slides/slide1.xml", slide1Xml},
        {"ppt/slides/_rels/slide1.xml.rels", slide1Rels},
        {"ppt/notesSlides/notesSlide1.xml", notes1Xml},
        {"ppt/media/hero.png", makeTinyPng2x3()},
    });

    Presentation deck;
    std::string err;
    const bool ok = Presentation::parsePptx(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(pptxBytes.data()), pptxBytes.size()),
        &deck, {}, &err);
    CHECK(ok && err.empty());
    CHECK(deck.slides.size() == 1);
    CHECK(std::fabs(deck.slideWidthDip - 1280.f) < 2.f);
    CHECK(std::fabs(deck.slideHeightDip - 720.f) < 2.f);

    const auto& slide = deck.slides[0];
    CHECK(slide.background.kind == FillStyle::Kind::Solid && slide.background.colorArgb == 0xFFF8FAFCu);
    CHECK(slide.notesText.find(L"演讲者备注") != std::wstring::npos);

    bool foundTitleInherited = false;
    bool foundBodyIdxInherited = false;
    bool foundStyledBtnWhite = false;
    bool foundCxnArrowColored = false;
    bool foundGroup = false;
    bool foundPicCrop = false;
    bool foundTable = false;
    bool foundChartPlaceholder = false;
    for (const auto& elem : slide.elements) {
        if (const auto* sh = elem.asShape()) {
            if (sh->stroke.tailArrow == ArrowKind::Triangle && sh->stroke.colorArgb == 0xFF2563EBu && sh->stroke.widthDip > 1.5f) {
                foundCxnArrowColored = true;
            }
            if (sh->textBody && !sh->textBody->paragraphs.empty()) {
                const auto& p0 = sh->textBody->paragraphs[0];
                if (!p0.inlines.empty() && p0.inlines[0].text == L"季度技术汇报") {
                    CHECK(sh->xfrm.w > 500.f);
                    CHECK(std::fabs(p0.inlines[0].style.sizePt - 36.f) < 0.5f);
                    CHECK(p0.inlines[0].style.colorArgb == 0xFF2563EBu);
                    CHECK(std::fabs(sh->textBody->fontScale - 0.85f) < 0.01f);
                    foundTitleInherited = true;
                } else if (!p0.inlines.empty() && p0.inlines[0].text == L"idx_x0041_body") {
                    CHECK(std::fabs(p0.inlines[0].style.sizePt - 20.f) < 0.5f);
                    foundBodyIdxInherited = true;
                } else if (!p0.inlines.empty() && p0.inlines[0].text == L"白字按钮") {
                    CHECK(p0.inlines[0].style.colorArgb == 0xFFFFFFFFu);
                    CHECK(sh->textBody->paragraphs.size() == 2u &&
                          std::fabs(sh->textBody->paragraphs[1].emptyLineSizePt - 28.f) < 0.5f);
                    foundStyledBtnWhite = true;
                }
            }
        } else if (const auto* grp = elem.asGroup()) {
            foundGroup = true;
            CHECK(grp->children.size() == 1);
            CHECK(grp->children[0].asShape() != nullptr && grp->children[0].asShape()->xfrm.flipH);
            CHECK(grp->childCoord.w > 0.f);
        } else if (const auto* pic = elem.asPicture()) {
            foundPicCrop = (pic->mediaId != 0u && std::fabs(pic->cropL - 0.1f) < 0.01f);
        } else if (const auto* tbl = elem.asTable()) {
            const auto& c0 = tbl->table.rows[0].cells[0];
            foundTable = (!tbl->table.rows.empty() &&
                          c0.colSpan == 2 &&
                          c0.bgArgb == 0xFF2563EBu &&
                          !c0.paragraphs.empty() && c0.paragraphs[0].listMarker.empty() &&
                          !c0.paragraphs[0].inlines.empty() &&
                          c0.paragraphs[0].inlines[0].style.colorArgb == 0xFFFFFFFFu);
        } else if (elem.asPlaceholder() != nullptr) {
            foundChartPlaceholder = true;
        }
    }
    CHECK(foundTitleInherited);
    CHECK(foundBodyIdxInherited);
    CHECK(foundStyledBtnWhite);
    CHECK(foundCxnArrowColored);
    CHECK(foundGroup);
    CHECK(foundPicCrop);
    CHECK(foundTable);
    CHECK(foundChartPlaceholder);
}
#endif

}  // namespace

int main() {
    testOoxmlCore();
#if !defined(EL_NO_DOCX)
    testDocxEngine();
#endif
#if !defined(EL_NO_PPTX)
    testPptxEngine();
#endif
    std::printf("office_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
