// Word 文档阅读器（DocumentView）独立展示页：
// 展示原生 .docx 加载、自适应白纸/主题阅读表面、1/2/3 级大纲跳转、拉丁+中文富文本混排、
// 多级编号与中文序号列表、横纵合并条件表头表格、OMML->LaTeX 数学公式以及显式分页双页卡片。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/docx/document.h"
#include "el/ui/file_dialog.h"
#include "el/widgets/button.h"
#include "el/widgets/display.h"
#include "el/widgets/docx_viewer.h"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace showcase {

std::shared_ptr<el::docx::Document> buildDocxDemoDocument() {
    using namespace el::docx;
    using namespace el::ooxml;

    auto doc = std::make_shared<Document>();
    doc->title = L"elcpp 原生 Word (.docx) 渲染引擎技术白皮书";
    doc->pageSpec.pageWidthDip = 794.f;
    doc->pageSpec.pageHeightDip = 1123.f;
    doc->pageSpec.marginTop = 68.f;
    doc->pageSpec.marginBottom = 68.f;
    doc->pageSpec.marginLeft = 72.f;
    doc->pageSpec.marginRight = 72.f;
    doc->pageSpec.headerSummary = L"elcpp Native Office Engine · Word (.docx) 渲染示范";
    doc->pageSpec.footerSummary = L"零外部依赖 · C++20 跨平台原生排版";

    auto baseRun = [](float pt = 10.5f, uint32_t col = 0u, bool bold = false, bool italic = false) {
        RunStyle rs;
        rs.family = L"Segoe UI";
        rs.eastAsiaFamily = L"Microsoft YaHei UI";
        rs.sizePt = pt;
        rs.colorArgb = col;
        rs.bold = bold;
        rs.italic = italic;
        return rs;
    };

    auto makeText = [](std::wstring text, RunStyle st, std::wstring url = {}) {
        InlineItem item;
        item.kind = InlineKind::Text;
        item.text = std::move(text);
        item.style = std::move(st);
        item.hyperlinkUrl = std::move(url);
        return item;
    };

    auto pushHeading = [&](uint8_t level, const std::wstring& title) {
        ParagraphBlock para;
        para.style.outlineLevel = level;
        para.style.spaceBeforeDip = (level == 1u) ? 14.f : ((level == 2u) ? 12.f : 8.f);
        para.style.spaceAfterDip = (level == 1u) ? 8.f : 5.f;
        para.style.lineHeightFactor = 1.25f;
        const float pt = (level == 1u) ? 16.5f : ((level == 2u) ? 13.f : 11.2f);
        const uint32_t col = (level == 1u) ? 0xFF1F4E79u : ((level == 2u) ? 0xFF2F5597u : 0xFF334155u);
        if (level == 1u) {
            para.style.border.bottom = DocBorderEdge{ DocBorderStyle::Thin, 1.f, 0xFFCBD5E1u };
        }
        para.inlines.push_back(makeText(title, baseRun(pt, col, true)));
        const size_t idx = doc->blocks.size();
        doc->blocks.push_back(DocBlock::makeParagraph(std::move(para)));
        doc->outline.push_back(OutlineEntry{ level, idx, title });
    };

    auto pushPara = [&](ParagraphBlock para) {
        doc->blocks.push_back(DocBlock::makeParagraph(std::move(para)));
    };

    // ==================== 第一页：文档封面标题、富文本、多级列表与复杂表格 ====================
    {
        ParagraphBlock banner;
        banner.style.align = DocHAlign::Center;
        banner.style.spaceBeforeDip = 2.f;
        banner.style.spaceAfterDip = 4.f;
        banner.inlines.push_back(
            makeText(L"elcpp 原生 Word 文档引擎高保真排版示范", baseRun(19.f, 0xFF0F172Au, true)));
        pushPara(std::move(banner));

        ParagraphBlock sub;
        sub.style.align = DocHAlign::Center;
        sub.style.spaceAfterDip = 12.f;
        sub.inlines.push_back(
            makeText(L"OOXML 流式解析 · 双脚本混排 · 块与行两级虚拟化 · OMML 公式转写",
                     baseRun(9.5f, 0xFF64748Bu, false, true)));
        pushPara(std::move(sub));
    }

    pushHeading(1, L"一、核心富文本与双脚本混排能力");

    {
        ParagraphBlock p;
        p.style.align = DocHAlign::Justify;
        p.style.firstLineIndentDip = 24.f;
        p.style.spaceAfterDip = 7.f;
        p.style.lineHeightFactor = 1.32f;

        p.inlines.push_back(makeText(L"本引擎直接从 ZIP 归档中流式解析 ", baseRun()));
        p.inlines.push_back(makeText(L"WordprocessingML (.docx)", baseRun(10.5f, 0xFF1D4ED8u, true)));
        p.inlines.push_back(makeText(L" 样式继承链，自动按 CJK 与 Latin 脚本切换字体族，完整还原 ", baseRun()));
        p.inlines.push_back(makeText(L"加粗强调", baseRun(10.5f, 0u, true)));
        p.inlines.push_back(makeText(L"、", baseRun()));
        p.inlines.push_back(makeText(L"斜体注释", baseRun(10.5f, 0xFF475569u, false, true)));
        p.inlines.push_back(makeText(L"、", baseRun()));

        RunStyle hi = baseRun(10.5f, 0xFF1E293Bu, true);
        hi.highlightArgb = 0xFFFEF08Au;
        p.inlines.push_back(makeText(L"荧光高亮底纹", hi));
        p.inlines.push_back(makeText(L"、", baseRun()));

        RunStyle dbl = baseRun(10.5f, 0xFF1F4E79u);
        dbl.underline = DocUnderline::Double;
        p.inlines.push_back(makeText(L"双下划线标注", dbl));
        p.inlines.push_back(makeText(L"、", baseRun()));

        RunStyle del = baseRun(10.5f, 0xFF94A3B8u);
        del.strike = true;
        p.inlines.push_back(makeText(L"历史修订删除线", del));
        p.inlines.push_back(makeText(L"，以及化学式 H", baseRun()));

        RunStyle subSt = baseRun(10.5f);
        subSt.vertAlign = -1;
        p.inlines.push_back(makeText(L"2", subSt));
        p.inlines.push_back(makeText(L"O 与幂次表达 E = mc", baseRun()));

        RunStyle supSt = baseRun(10.5f);
        supSt.vertAlign = +1;
        p.inlines.push_back(makeText(L"2", supSt));
        p.inlines.push_back(makeText(L"。详情可查阅 ", baseRun()));
        p.inlines.push_back(makeText(L"OOXML ISO/IEC 29500 规范",
                                     baseRun(10.5f, 0u, false, false),
                                     L"https://learn.microsoft.com/en-us/openspecs/office_standards/ms-docx/"));
        p.inlines.push_back(makeText(L"（支持鼠标悬停手型光标与点击回调）。", baseRun()));
        pushPara(std::move(p));
    }

    // 段落引用块（底纹 + 左粗边框）
    {
        ParagraphBlock quote;
        quote.style.indentLeftDip = 18.f;
        quote.style.indentRightDip = 12.f;
        quote.style.spaceBeforeDip = 4.f;
        quote.style.spaceAfterDip = 8.f;
        quote.style.lineHeightFactor = 1.28f;
        quote.style.shadingArgb = 0x102F5597u;
        quote.style.border.left = DocBorderEdge{ DocBorderStyle::Thick, 3.f, 0xFF2F5597u };
        quote.inlines.push_back(
            makeText(L"提示：拖动鼠标可跨段落及表格选区，按 Ctrl+C 复制纯文本与表格 TSV；"
                     L"支持 Ctrl+滚轮（50%–200%）缩放与 Ctrl+0 一键复位。",
                     baseRun(10.f, 0xFF334155u, false, true)));
        pushPara(std::move(quote));
    }

    pushHeading(2, L"1.1 多级编号与中文序号列表");

    auto pushListItem = [&](const std::wstring& marker, float indentDip, const std::wstring& text) {
        ParagraphBlock p;
        p.style.indentLeftDip = indentDip;
        p.style.spaceAfterDip = 4.f;
        p.style.lineHeightFactor = 1.25f;
        p.listMarker = marker;
        p.markerStyle = baseRun(10.5f, 0xFF2F5597u, true);
        p.inlines.push_back(makeText(text, baseRun()));
        pushPara(std::move(p));
    };

    pushListItem(L"一、", 28.f, L"状态与媒体隔离：图像句柄由组件实例级 DocMediaCache 独占管理，跨窗口关闭零悬垂。");
    pushListItem(L"1.1.", 50.f, L"懒解码策略：MediaStore 仅在图片进入视口时按 ZIP 偏移单条解压，千图文档毫秒级首屏。");
    pushListItem(L"1.2.", 50.f, L"零裸指针缓存：折行片段仅保存稳定字体名与几何偏移，绘制期实时构造栈上 FontSpec。");
    pushListItem(L"二、", 28.f, L"自适应阅读表面：宽视口居中呈现白纸阴影卡片，窄分栏自动收窄边距铺满容器。");
    pushListItem(L"•", 50.f, L"支持经典白纸深墨模式与跟随应用暗/浅色主题模式无缝切换。");

    pushHeading(2, L"1.2 条件表头与横纵合并表格");

    {
        TableBlock tb;
        tb.align = DocHAlign::Center;
        tb.colWidthsDip = { 126.f, 138.f, 124.f, 240.f };
        tb.tableBorders.top = DocBorderEdge{ DocBorderStyle::Medium, 1.5f, 0xFF1F4E79u };
        tb.tableBorders.bottom = DocBorderEdge{ DocBorderStyle::Double, 1.5f, 0xFF1F4E79u };
        tb.tableBorders.left = DocBorderEdge{ DocBorderStyle::Thin, 1.f, 0xFFCBD5E1u };
        tb.tableBorders.right = DocBorderEdge{ DocBorderStyle::Thin, 1.f, 0xFFCBD5E1u };
        tb.insideH = DocBorderEdge{ DocBorderStyle::Thin, 1.f, 0xFFCBD5E1u };
        tb.insideV = DocBorderEdge{ DocBorderStyle::Thin, 1.f, 0xFFE2E8F0u };

        auto makeCell = [&](std::wstring text, RunStyle rs, DocHAlign ha, DocVAlign va,
                            uint32_t bg = 0u, uint16_t cSpan = 1u, uint16_t rSpan = 1u) {
            TableCell cell;
            cell.colSpan = cSpan;
            cell.rowSpan = rSpan;
            cell.bgArgb = bg;
            cell.vAlign = va;
            cell.padTop = 6.f;
            cell.padBottom = 6.f;
            cell.padLeft = 8.f;
            cell.padRight = 8.f;
            ParagraphBlock p;
            p.style.align = ha;
            p.style.spaceAfterDip = 0.f;
            p.inlines.push_back(makeText(std::move(text), std::move(rs)));
            cell.paragraphs.push_back(std::move(p));
            return cell;
        };

        auto makeCont = [] {
            TableCell c;
            c.mergedContinuation = true;
            return c;
        };

        // 第 0 行：跨 4 列深蓝主题表头
        TableRow r0;
        r0.isHeader = true;
        r0.minHeightDip = 30.f;
        r0.cells.push_back(makeCell(L"elcpp 原生文档引擎关键模块性能基准（横纵合并示例）",
                                    baseRun(10.5f, 0xFFFFFFFFu, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFF1F4E79u, 4u, 1u));
        r0.cells.push_back(makeCont());
        r0.cells.push_back(makeCont());
        r0.cells.push_back(makeCont());
        tb.rows.push_back(std::move(r0));

        // 第 1 行：列标题
        TableRow r1;
        r1.isHeader = true;
        r1.minHeightDip = 26.f;
        const wchar_t* headers[] = { L"引擎分层", L"子模块", L"目标复杂度", L"关键实现要点" };
        for (const wchar_t* h : headers) {
            TableCell hc = makeCell(h, baseRun(9.5f, 0xFF1F4E79u, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFFD9E1F2u);
            hc.border.bottom = DocBorderEdge{ DocBorderStyle::Medium, 1.5f, 0xFF2F5597u };
            r1.cells.push_back(std::move(hc));
        }
        tb.rows.push_back(std::move(r1));

        // 第 2–3 行：第 0 列纵向合并 2 行
        TableRow r2;
        r2.cells.push_back(makeCell(L"解析层\n(el_ooxml / el_docx)", baseRun(9.5f, 0xFF1F4E79u, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFFF1F5F9u, 1u, 2u));
        r2.cells.push_back(makeCell(L"ZIP 流式解压与安全配额", baseRun(9.5f, 0xFF1F2329u),
                                    DocHAlign::Left, DocVAlign::Middle));
        r2.cells.push_back(makeCell(L"O(N) 线性扫描", baseRun(9.5f, 0xFF166534u, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFFDCFCE7u));
        r2.cells.push_back(makeCell(L"复用仓内 stb_image.h raw deflate 轻量解包，防范解压炸弹与路径穿越。", baseRun(9.5f, 0xFF334155u),
                                    DocHAlign::Left, DocVAlign::Middle));
        tb.rows.push_back(std::move(r2));

        TableRow r3;
        r3.cells.push_back(makeCont());
        r3.cells.push_back(makeCell(L"OMML 数学公式转写", baseRun(9.5f, 0xFF1F2329u),
                                    DocHAlign::Left, DocVAlign::Middle, 0xFFF8FAFCu));
        r3.cells.push_back(makeCell(L"O(Nodes) 递归", baseRun(9.5f, 0xFF1D4ED8u, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFFDBEAFEu));
        r3.cells.push_back(makeCell(L"将 Word m:oMath 节点直接转写为 LaTeX 交由 el_math 排版。",
                                    baseRun(9.5f, 0xFF334155u), DocHAlign::Left, DocVAlign::Middle, 0xFFF8FAFCu));
        tb.rows.push_back(std::move(r3));

        // 第 4 行：渲染层总结（横跨 2 列说明）
        TableRow r4;
        r4.cells.push_back(makeCell(L"渲染层\n(DocumentView)", baseRun(9.5f, 0xFF1F4E79u, true),
                                    DocHAlign::Center, DocVAlign::Middle, 0xFFF1F5F9u));
        r4.cells.push_back(makeCell(L"块级 + 表格行级虚拟化", baseRun(9.5f, 0xFF1F2329u, true),
                                    DocHAlign::Left, DocVAlign::Middle));
        r4.cells.push_back(makeCell(L"O(log N + log R) 可见裁剪：仅绘制视口命中的块与表格行。",
                                    baseRun(9.5f, 0xFF334155u), DocHAlign::Left, DocVAlign::Middle, 0u, 2u, 1u));
        r4.cells.push_back(makeCont());
        tb.rows.push_back(std::move(r4));

        doc->blocks.push_back(DocBlock::makeTable(std::move(tb)));
    }

    // ==================== 显式分页符：拆分为第二页独立白纸卡片 ====================
    doc->blocks.push_back(DocBlock::makePageBreak());

    // ==================== 第二页：OMML -> LaTeX 数学公式与工程架构说明 ====================
    pushHeading(1, L"二、OMML 数学公式原生渲染（第二页）");

    {
        ParagraphBlock p;
        p.style.spaceAfterDip = 8.f;
        p.style.lineHeightFactor = 1.30f;
        p.inlines.push_back(
            makeText(L"当 Word 文档包含原生公式对象（", baseRun()));
        p.inlines.push_back(makeText(L"m:oMath / m:oMathPara", baseRun(10.f, 0xFF7C3AEDu, true)));
        p.inlines.push_back(
            makeText(L"）时，解析器会将其无缝转写为标准 LaTeX 源码并直接复用 elcpp 原生公式引擎渲染：", baseRun()));
        pushPara(std::move(p));
    }

    pushHeading(3, L"2.1 一元二次方程求根公式");
    {
        ParagraphBlock mp;
        mp.style.align = DocHAlign::Center;
        mp.style.spaceBeforeDip = 6.f;
        mp.style.spaceAfterDip = 10.f;
        mp.style.shadingArgb = 0x0A1D4ED8u;
        InlineItem mathItem;
        mathItem.kind = InlineKind::Math;
        mathItem.text = L"x = \\frac{-b \\pm \\sqrt{b^2 - 4ac}}{2a}";
        mathItem.style = baseRun(13.f, 0xFF0F172Au);
        mp.inlines.push_back(std::move(mathItem));
        pushPara(std::move(mp));
    }

    pushHeading(3, L"2.2 高斯积分与正态分布归一化恒等式");
    {
        ParagraphBlock mp;
        mp.style.align = DocHAlign::Center;
        mp.style.spaceBeforeDip = 6.f;
        mp.style.spaceAfterDip = 10.f;
        mp.style.shadingArgb = 0x0A0F766Eu;
        InlineItem mathItem;
        mathItem.kind = InlineKind::Math;
        mathItem.text = L"\\int_{-\\infty}^{+\\infty} e^{-x^2}\\,dx = \\sqrt{\\pi}";
        mathItem.style = baseRun(13.f, 0xFF0F172Au);
        mp.inlines.push_back(std::move(mathItem));
        pushPara(std::move(mp));
    }

    {
        DocBlock hr;
        hr.kind = BlockKind::HorizontalRule;
        doc->blocks.push_back(std::move(hr));
    }

    pushHeading(2, L"2.3 键盘与交互快捷键速查");
    pushListItem(L"•", 28.f, L"左侧目录抽屉：点击任意 1/2/3 级标题平滑滚动定位，并自动夹紧最大滚动边界。");
    pushListItem(L"•", 28.f, L"缩放与复位：支持工具栏 − / 100% / + 按钮、Ctrl+滚轮（50%–200%）及 Ctrl+0 快捷复位。");
    pushListItem(L"•", 28.f, L"选区与复制：鼠标拖选跨段落与表格文本，Ctrl+A 全选、Ctrl+C 复制纯文本与表格 TSV。");

    return doc;
}

namespace {

void demoDocxView() {
    auto defaultDoc = UseMemo<std::shared_ptr<docx::Document>>(1, [] { return buildDocxDemoDocument(); });
    auto customDoc = UseState<std::shared_ptr<docx::Document>>(nullptr);
    auto paperWhite = UseState<bool>(true);
    auto statusText = UseState<std::wstring>(
        L"内置双页演示文档 · 支持大纲平滑跳转 / Ctrl+滚轮缩放 / 跨段与表格拖选 Ctrl+C / 本地 .docx 直开");

    const bool isPaper = paperWhite.get();
    const auto activeDoc = customDoc.get() ? customDoc.get() : defaultDoc;

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button(ButtonProps{
                .label = L"打开本地 .docx 文件",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [customDoc, statusText] {
                    FileDialogOptions opt;
                    opt.mode = FileDialogMode::OpenFile;
                    opt.multiple = false;
                    opt.title = L"选择 Word (.docx) 文档";
                    opt.filters = {
                        FileFilter{ L"Word 文档 (*.docx)", L".docx" },
                    };
                    const auto picked = showFileDialog(opt);
                    if (picked.empty()) return;

                    const std::wstring& path = picked.front();
                    auto nextDoc = std::make_shared<docx::Document>();
                    std::string err;
                    const auto t0 = std::chrono::steady_clock::now();
                    const bool ok = docx::Document::loadDocxFile(path, nextDoc.get(), {}, &err);
                    const double ms = std::chrono::duration<double, std::milli>(
                                          std::chrono::steady_clock::now() - t0)
                                          .count();
                    if (!ok) {
                        statusText.set(L"加载失败：" + widen(err.c_str()));
                        return;
                    }
                    size_t paraCount = 0u;
                    size_t tableCount = 0u;
                    for (const auto& blk : nextDoc->blocks) {
                        if (blk.kind == docx::BlockKind::Paragraph) ++paraCount;
                        else if (blk.kind == docx::BlockKind::Table) ++tableCount;
                    }
                    const size_t mediaCount = nextDoc->media ? nextDoc->media->count() : 0u;
                    wchar_t buf[192];
                    std::swprintf(buf, std::size(buf),
                                  L"已加载（%.2f ms · %zu 段落 · %zu 表格 · %zu 大纲 · %zu 媒体资源）",
                                  ms, paraCount, tableCount, nextDoc->outline.size(), mediaCount);
                    customDoc.set(std::move(nextDoc));
                    statusText.set(buf);
                },
            });
            Button(ButtonProps{
                .label = L"恢复内置演示文档",
                .size = ControlSize::Sm,
                .onClick = [customDoc, statusText] {
                    customDoc.set(nullptr);
                    statusText.set(
                        L"已恢复内置双页演示文档（含 1/2/3 级大纲、富文本、合并表格、LaTeX 公式与分页卡片）");
                },
            });
            Button(ButtonProps{
                .label = L"经典白纸",
                .type = isPaper ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [paperWhite] { paperWhite.set(true); },
                .plain = isPaper,
            });
            Button(ButtonProps{
                .label = L"跟随主题",
                .type = !isPaper ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [paperWhite] { paperWhite.set(false); },
                .plain = !isPaper,
            });
        });

        StyledText(statusText.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);

        DocumentView(
            DocumentViewProps{
                .document = activeDoc,
                .paperWhite = isPaper,
                .showToolbar = true,
                .showOutline = true,
                .allowZoom = true,
                .onOpenLink = [statusText](const std::wstring& url) {
                    statusText.set(L"触发超链接回调：" + url);
                },
            },
            Mod().fillMaxWidth().fixedHeight(520.f));
    });
}

const Example kDocxExamples[] = {
    { "原生 Word (.docx) 高保真阅读、本地文件直开与两级虚拟化排版",
      "零外部依赖解析 OOXML 段落样式、拉丁/东亚双脚本字体、多级编号列表、横纵合并表格与 OMML 数学公式，支持宽视口白纸分页阴影、窄容器铺满阅读、大纲平滑跳转与跨块复制。",
      demoDocxView,
      R"cpp(auto doc = std::make_shared<docx::Document>();
docx::Document::loadDocxFile(L"spec.docx", doc.get());
DocumentView(DocumentViewProps{
    .document = doc,
    .paperWhite = true,
    .showToolbar = true,
    .showOutline = true,
    .allowZoom = true,
    .onOpenLink = [](const std::wstring& url) {
        platform().openUrl(url);
    },
});)cpp" },
};

const ApiRow kDocxProps[] = {
    { "document", "std::shared_ptr<docx::Document>", "nullptr", "Word 文档数据模型（支持 loadDocxFile / parseDocx）" },
    { "paperWhite", "bool", "true", "true = 经典白纸深墨文档质感；false = 跟随当前应用浅/暗色主题" },
    { "showToolbar", "bool", "true", "是否显示顶部轻量工具栏（目录抽屉开关、标题、段落/页数统计与缩放复位）" },
    { "showOutline", "bool", "false", "初始是否展开左侧大纲目录抽屉（窄容器自动折叠以保障正文阅读区）" },
    { "allowZoom", "bool", "true", "是否启用工具栏缩放按钮、Ctrl+滚轮（50%–200%）与 Ctrl+0 复位" },
    { "onOpenLink", "std::function<void(const std::wstring&)>", "空", "点击文档正文或表格中的超链接时触发（未设置时调用平台默认打开）" },
};

}  // namespace

void RegisterDocx(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "docx-viewer",
        .group = "文档",
        .title = "Word 文档阅读器",
        .desc = "零外部依赖原生 .docx 解析、自适应白纸/主题表面、块级与表格行级两级虚拟化、大纲目录跳转与跨块选区复制。",
        .examples = kDocxExamples,
        .exampleCount = std::size(kDocxExamples),
        .props = kDocxProps,
        .propCount = std::size(kDocxProps),
        .status = "新增",
    });
}

}  // namespace showcase
