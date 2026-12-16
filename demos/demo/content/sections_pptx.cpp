// PPT 演示文稿阅读器（SlideDeckView）独立展示页：
// 展示原生 .pptx 本地文件加载、纯矢量高清主画布与虚拟化缩略图、线性渐变封面、
// GroupElement 群组坐标映射、ECMA-376 翻转不倒字、合并表头数据表与占位降级卡片。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/pptx/presentation.h"
#include "el/ui/file_dialog.h"
#include "el/widgets/button.h"
#include "el/widgets/display.h"
#include "el/widgets/pptx_viewer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace showcase {

namespace {

using namespace el::ooxml;
using namespace el::pptx;

ParagraphBlock makePara(std::wstring text,
                        float sizePt,
                        uint32_t colorArgb,
                        bool bold = false,
                        DocHAlign align = DocHAlign::Left,
                        float spaceAfter = 6.f,
                        std::wstring marker = {}) {
    ParagraphBlock p;
    p.style.align = align;
    p.style.spaceAfterDip = spaceAfter;
    p.style.lineHeightFactor = 1.25f;
    if (!marker.empty()) {
        p.listMarker = std::move(marker);
        p.markerStyle.sizePt = sizePt;
        p.markerStyle.colorArgb = colorArgb;
        p.markerStyle.bold = true;
        p.style.indentLeftDip = 18.f;
        p.style.firstLineIndentDip = -14.f;
    }
    InlineItem item;
    item.kind = InlineKind::Text;
    item.text = std::move(text);
    item.style.family = L"Segoe UI";
    item.style.eastAsiaFamily = L"Microsoft YaHei UI";
    item.style.sizePt = sizePt;
    item.style.colorArgb = colorArgb;
    item.style.bold = bold;
    p.inlines.push_back(std::move(item));
    return p;
}

ShapeElement makeShape(Transform2D xfrm, std::string geom, FillStyle fill, StrokeStyle stroke = {}) {
    ShapeElement s;
    s.xfrm = xfrm;
    s.prstGeom = std::move(geom);
    s.fill = std::move(fill);
    s.stroke = stroke;
    return s;
}

FillStyle solidFill(uint32_t argb) {
    FillStyle f;
    f.kind = FillStyle::Kind::Solid;
    f.colorArgb = argb;
    return f;
}

FillStyle linearGrad(float angleDeg, std::vector<std::pair<float, uint32_t>> stops) {
    FillStyle f;
    f.kind = FillStyle::Kind::LinearGradient;
    f.gradAngleDeg = angleDeg;
    f.gradStops = std::move(stops);
    return f;
}

SlideElement makeConnector(float x,
                           float y,
                           float w,
                           float h,
                           uint32_t colorArgb,
                           float widthDip,
                           StrokeDash dash,
                           ArrowKind tailArrow,
                           ArrowKind headArrow = ArrowKind::None) {
    ShapeElement s;
    s.xfrm = { x, y, w, h };
    s.prstGeom = "line";
    s.stroke = { colorArgb, widthDip, dash, headArrow, tailArrow };
    return SlideElement::makeShape(std::move(s));
}

void addSlideHeader(Slide& s, std::wstring title, std::wstring tag) {
    // 顶部细装饰条与标题行
    s.elements.push_back(SlideElement::makeShape(makeShape(
        { 0.f, 0.f, 960.f, 6.f }, "rect",
        linearGrad(0.f, { { 0.f, 0xFF1D4ED8u }, { 0.55f, 0xFF0EA5E9u }, { 1.f, 0xFF14B8A6u } }))));

    auto hdr = makeShape({ 44.f, 24.f, 680.f, 44.f }, "rect", {});
    SlideTextBody tb;
    tb.vAlign = DocVAlign::Middle;
    tb.padLeft = 0.f;
    tb.paragraphs.push_back(makePara(std::move(title), 22.f, 0xFF0F172Au, true, DocHAlign::Left, 0.f));
    hdr.textBody = std::move(tb);
    s.elements.push_back(SlideElement::makeShape(std::move(hdr)));

    auto badge = makeShape({ 772.f, 30.f, 144.f, 28.f }, "roundRect", solidFill(0xFFE0F2FEu));
    badge.adjustValues = { 0.45f };
    SlideTextBody btb;
    btb.vAlign = DocVAlign::Middle;
    btb.padLeft = 6.f;
    btb.padRight = 6.f;
    btb.padTop = 2.f;
    btb.padBottom = 2.f;
    btb.paragraphs.push_back(makePara(std::move(tag), 10.f, 0xFF0369A1u, true, DocHAlign::Center, 0.f));
    badge.textBody = std::move(btb);
    s.elements.push_back(SlideElement::makeShape(std::move(badge)));

    s.elements.push_back(makeConnector(44.f, 76.f, 872.f, 0.f, 0xFFE2E8F0u, 1.f, StrokeDash::Solid, ArrowKind::None));
}

}  // namespace

std::shared_ptr<pptx::Presentation> buildPptxDemoPresentation() {
    using namespace el::ooxml;
    using namespace el::pptx;
    auto pres = std::make_shared<Presentation>();
    pres->title = L"elcpp 原生 PowerPoint 矢量引擎演示文稿";
    pres->slideWidthDip = 960.f;
    pres->slideHeightDip = 540.f;

    // ------------------------------------------------------------------
    // Slide 1: 深蓝线性渐变封面页 + 几何装饰 + 副标题 + 演讲者备注
    // ------------------------------------------------------------------
    {
        Slide s;
        s.index = 0;
        s.background = linearGrad(
            135.f, { { 0.f, 0xFF0B1938u }, { 0.52f, 0xFF17376Eu }, { 1.f, 0xFF1E40AFu } });

        // 右上半透明装饰圆与光环
        s.elements.push_back(SlideElement::makeShape(makeShape({ 670.f, -90.f, 360.f, 360.f }, "ellipse", solidFill(0x1638BDF8u))));
        s.elements.push_back(SlideElement::makeShape(makeShape(
            { 735.f, -25.f, 230.f, 230.f }, "ellipse", {}, { 0x3838BDF8u, 2.f, StrokeDash::Dash })));

        // 左下自定义路径斜切装饰多边形（验证 customPath 缩放渲染）
        {
            ShapeElement poly;
            poly.xfrm = { 0.f, 412.f, 960.f, 128.f };
            poly.customCoordW = 960.f;
            poly.customCoordH = 128.f;
            poly.customPath = {
                { CustomPathCmd::Op::MoveTo, { 0.f, 48.f } },
                { CustomPathCmd::Op::LineTo, { 540.f, 0.f } },
                { CustomPathCmd::Op::LineTo, { 960.f, 64.f } },
                { CustomPathCmd::Op::LineTo, { 960.f, 128.f } },
                { CustomPathCmd::Op::LineTo, { 0.f, 128.f } },
                { CustomPathCmd::Op::Close, {} },
            };
            poly.fill = linearGrad(0.f, { { 0.f, 0x260EA5E9u }, { 1.f, 0x1038BDF8u } });
            s.elements.push_back(SlideElement::makeShape(std::move(poly)));
        }

        // 标题上方青色胶囊装饰条
        auto accentBar = makeShape(
            { 76.f, 132.f, 84.f, 7.f }, "roundRect",
            linearGrad(0.f, { { 0.f, 0xFF38BDF8u }, { 1.f, 0xFF2DD4BFu } }));
        accentBar.adjustValues = { 0.5f };
        s.elements.push_back(SlideElement::makeShape(std::move(accentBar)));

        // 封面主标题
        auto titleBox = makeShape({ 72.f, 156.f, 720.f, 126.f }, "rect", {});
        SlideTextBody titleTb;
        titleTb.vAlign = DocVAlign::Top;
        titleTb.paragraphs.push_back(
            makePara(L"elcpp 原生 Office 矢量渲染引擎", 36.f, 0xFFFFFFFFu, true, DocHAlign::Left, 10.f));
        titleTb.paragraphs.push_back(makePara(
            L"零外部依赖 OOXML 解析 · 纯矢量图形管线 · GPU 高保真直绘",
            16.f, 0xFFBAE6FDu, false, DocHAlign::Left, 0.f));
        titleBox.textBody = std::move(titleTb);
        s.elements.push_back(SlideElement::makeShape(std::move(titleBox)));

        // 底部亮点标签
        const wchar_t* pills[] = { L"C++20 零 RTTI", L"ECMA-376 标准", L"虚拟化矢量缩略图", L"高 DPI 清晰缩放" };
        for (int i = 0; i < 4; ++i) {
            auto pill = makeShape(
                { 76.f + static_cast<float>(i) * 168.f, 344.f, 152.f, 34.f }, "roundRect",
                solidFill(0x26FFFFFFu), { 0x44FFFFFFu, 1.f, StrokeDash::Solid });
            pill.adjustValues = { 0.45f };
            SlideTextBody ptb;
            ptb.vAlign = DocVAlign::Middle;
            ptb.paragraphs.push_back(makePara(pills[i], 10.5f, 0xFFF1F5F9u, true, DocHAlign::Center, 0.f));
            pill.textBody = std::move(ptb);
            s.elements.push_back(SlideElement::makeShape(std::move(pill)));
        }

        auto footer = makeShape({ 76.f, 468.f, 800.f, 34.f }, "rect", {});
        SlideTextBody ftb;
        ftb.vAlign = DocVAlign::Middle;
        ftb.paragraphs.push_back(
            makePara(L"2026 · 桌面级原生声明式 UI 框架 · SlideDeckView 演示", 11.f, 0xFFCBD5E1u, false, DocHAlign::Left, 0.f));
        footer.textBody = std::move(ftb);
        s.elements.push_back(SlideElement::makeShape(std::move(footer)));

        s.notesText =
            L"开场备注：\n"
            L"1. 本页展示了多色标线性渐变背景、自定义多边形路径与半透明矢量装饰元素。\n"
            L"2. 支持键盘方向键 / PageUp / PageDown / Home / End 快速切页，Ctrl+滚轮可 50%–300% 无损矢量放大。\n"
            L"3. 按 Ctrl+C 可一键复制当前页或框选区域内的全部纯文本内容。";
        pres->slides.push_back(std::move(s));
    }

    // ------------------------------------------------------------------
    // Slide 2: 系统架构图页（GroupElement 群组映射 + 连接箭头 + 翻转不倒字）
    // ------------------------------------------------------------------
    {
        Slide s;
        s.index = 1;
        s.background = linearGrad(180.f, { { 0.f, 0xFFF8FAFCu }, { 1.f, 0xFFF1F5F9u } });
        addSlideHeader(s, L"分层架构：群组坐标映射与矢量管线", L"Architecture");

        // 群组元素：子坐标系 [0, 0, 1000, 320] 映射至画布 [44, 104, 872, 260]
        GroupElement grp;
        grp.xfrm = { 44.f, 104.f, 872.f, 260.f };
        grp.childCoord = { 0.f, 0.f, 1000.f, 320.f };

        struct StageCard {
            float x;
            uint32_t accent;
            uint32_t tint;
            const wchar_t* title;
            const wchar_t* body;
        };
        const StageCard stages[] = {
            { 0.f, 0xFF2563EBu, 0xFFEFF6FFu, L"1. OOXML 流式解析",
              L"内置轻量 ZIP 索引 + SAX XML 扫描器，解析主题色表、母版继承链、预设几何路径与惰性媒体句柄。" },
            { 355.f, 0xFF0891B2u, 0xFFECFEFFu, L"2. 共享富文本与表格引擎",
              L"复用 doc_inline_layout 与 doc_table_paint，支持 CJK/Latin 双字体切分、合并单元格与 normAutofit 缓存缩字。" },
            { 710.f, 0xFF059669u, 0xFFECFDF5u, L"3. 纯矢量 GPU 渲染",
              L"直接输出 Canvas 路径/渐变/虚线/箭头原语，主画布与左侧虚拟化缩略图共用同一套高保真渲染管线。" },
        };

        for (const auto& sc : stages) {
            auto card = makeShape({ sc.x, 12.f, 290.f, 250.f }, "roundRect", solidFill(0xFFFFFFFFu),
                                  { 0xFFCBD5E1u, 1.25f, StrokeDash::Solid });
            card.adjustValues = { 0.08f };
            card.hasShadow = true;
            grp.children.push_back(SlideElement::makeShape(std::move(card)));

            auto topBand = makeShape({ sc.x + 14.f, 26.f, 262.f, 44.f }, "roundRect", solidFill(sc.tint));
            topBand.adjustValues = { 0.2f };
            SlideTextBody htb;
            htb.vAlign = DocVAlign::Middle;
            htb.paragraphs.push_back(makePara(sc.title, 13.5f, sc.accent, true, DocHAlign::Center, 0.f));
            topBand.textBody = std::move(htb);
            grp.children.push_back(SlideElement::makeShape(std::move(topBand)));

            auto bodyBox = makeShape({ sc.x + 16.f, 84.f, 258.f, 162.f }, "rect", {});
            SlideTextBody btb;
            btb.vAlign = DocVAlign::Top;
            btb.normAutofit = true;
            btb.paragraphs.push_back(makePara(sc.body, 12.5f, 0xFF334155u, false, DocHAlign::Left, 4.f));
            bodyBox.textBody = std::move(btb);
            grp.children.push_back(SlideElement::makeShape(std::move(bodyBox)));
        }

        // 卡片之间的实线正向箭头与底部虚线回流箭头
        grp.children.push_back(
            makeConnector(292.f, 136.f, 60.f, 0.f, 0xFF2563EBu, 2.5f, StrokeDash::Solid, ArrowKind::Triangle));
        grp.children.push_back(
            makeConnector(647.f, 136.f, 60.f, 0.f, 0xFF0891B2u, 2.5f, StrokeDash::Solid, ArrowKind::Stealth));
        grp.children.push_back(makeConnector(
            145.f, 296.f, 710.f, 0.f, 0xFF64748Bu, 1.8f, StrokeDash::Dash, ArrowKind::None, ArrowKind::Open));

        s.elements.push_back(SlideElement::makeGroup(std::move(grp)));

        // 底部验证 ECMA-376 翻转图形不倒字：rightArrow + flipH=true（图形朝左，内部文本依然正向！）
        auto flippedBanner = makeShape(
            { 44.f, 410.f, 872.f, 88.f }, "rightArrow",
            linearGrad(0.f, { { 0.f, 0xFF1E3A8Au }, { 1.f, 0xFF0284C7u } }));
        flippedBanner.xfrm.flipH = true;
        flippedBanner.hasShadow = true;
        SlideTextBody ftb;
        ftb.vAlign = DocVAlign::Middle;
        ftb.padLeft = 64.f;
        ftb.padRight = 32.f;
        ftb.paragraphs.push_back(makePara(
            L"ECMA-376 翻转不倒字验证：此箭头设置了 flipH = true（几何向左翻转），但框内文字仅施加平移与旋转，严禁镜像倒字！",
            13.f, 0xFFFFFFFFu, true, DocHAlign::Center, 0.f));
        flippedBanner.textBody = std::move(ftb);
        s.elements.push_back(SlideElement::makeShape(std::move(flippedBanner)));

        s.notesText =
            L"架构讲解要点：\n"
            L"• 上方三张架构卡片与连接箭头被封装在一个 GroupElement 内，通过 childCoord [0,0,1000,320] 精确映射到画布坐标。\n"
            L"• 下方深蓝箭头显式设置了 flipH=true，几何轮廓向左指，而文本严格遵循 ECMA-376 规范保持正向可读。";
        pres->slides.push_back(std::move(s));
    }

    // ------------------------------------------------------------------
    // Slide 3: 数据对比表格页（合并表头 + 斑马纹 + 四边边框 + 多段要点列表）
    // ------------------------------------------------------------------
    {
        Slide s;
        s.index = 2;
        s.background = solidFill(0xFFFFFFFFu);
        addSlideHeader(s, L"性能与渲染保真度对比评估", L"Benchmark");

        // 左侧数据表（TableElement）
        TableElement te;
        te.xfrm = { 44.f, 102.f, 540.f, 380.f };
        auto& tbl = te.table;
        tbl.colWidthsDip = { 170.f, 120.f, 120.f, 130.f };
        const DocBorderEdge outerEdge{ DocBorderStyle::Medium, 1.5f, 0xFF1E3A8Au };
        const DocBorderEdge innerEdge{ DocBorderStyle::Thin, 1.f, 0xFFCBD5E1u };
        tbl.tableBorders = { outerEdge, outerEdge, outerEdge, outerEdge };
        tbl.insideH = innerEdge;
        tbl.insideV = innerEdge;

        auto makeCell = [](std::wstring txt,
                           float pt,
                           uint32_t fg,
                           uint32_t bg,
                           bool bold,
                           DocHAlign ha,
                           uint16_t colSpan = 1,
                           bool cont = false) {
            TableCell c;
            c.colSpan = colSpan;
            c.mergedContinuation = cont;
            c.bgArgb = bg;
            c.vAlign = DocVAlign::Middle;
            c.padTop = 7.f;
            c.padBottom = 7.f;
            c.padLeft = 10.f;
            c.padRight = 10.f;
            if (!cont) {
                c.paragraphs.push_back(makePara(std::move(txt), pt, fg, bold, ha, 0.f));
            }
            return c;
        };

        // 第 0 行：跨列合并表头
        {
            TableRow r0;
            r0.isHeader = true;
            r0.minHeightDip = 38.f;
            r0.cells.push_back(makeCell(L"评估维度", 11.f, 0xFFFFFFFFu, 0xFF1E3A8Au, true, DocHAlign::Left));
            r0.cells.push_back(
                makeCell(L"elcpp 原生矢量引擎（合并表头）", 11.f, 0xFFFFFFFFu, 0xFF1D4ED8u, true, DocHAlign::Center, 2));
            r0.cells.push_back(makeCell(L"", 11.f, 0, 0xFF1D4ED8u, false, DocHAlign::Center, 1, true));
            r0.cells.push_back(makeCell(L"传统位图转码", 11.f, 0xFFFFFFFFu, 0xFF334155u, true, DocHAlign::Center));
            tbl.rows.push_back(std::move(r0));
        }
        // 第 1 行：二级列标题
        {
            TableRow r1;
            r1.isHeader = true;
            r1.minHeightDip = 32.f;
            r1.cells.push_back(makeCell(L"指标项", 10.f, 0xFF1E3A8Au, 0xFFDBEAFEu, true, DocHAlign::Left));
            r1.cells.push_back(makeCell(L"主画布", 10.f, 0xFF1E3A8Au, 0xFFDBEAFEu, true, DocHAlign::Right));
            r1.cells.push_back(makeCell(L"缩略图栏", 10.f, 0xFF1E3A8Au, 0xFFDBEAFEu, true, DocHAlign::Right));
            r1.cells.push_back(makeCell(L"外部渲染进程", 10.f, 0xFF334155u, 0xFFE2E8F0u, true, DocHAlign::Right));
            tbl.rows.push_back(std::move(r1));
        }

        struct MetricRow {
            const wchar_t* name;
            const wchar_t* mainVal;
            const wchar_t* thumbVal;
            const wchar_t* legacyVal;
        };
        const MetricRow rows[] = {
            { L"冷启动首帧耗时", L"14 ms", L"3.2 ms", L"680 ms" },
            { L"300% 缩放清晰度", L"无限矢量锐利", L"实时重绘", L"明显锯齿模糊" },
            { L"常驻内存开销", L"~18 MB", L"共享零位图", L"~240 MB" },
            { L"动态媒体解码策略", L"按需懒解码", L"512px 限边", L"全量预解压" },
            { L"外部依赖体积", L"0 KB", L"0 KB", L"> 120 MB" },
        };
        for (size_t i = 0u; i < std::size(rows); ++i) {
            TableRow tr;
            tr.minHeightDip = 36.f;
            const uint32_t rowBg = (i % 2u == 1u) ? 0xFFF8FAFCu : 0xFFFFFFFFu;
            tr.cells.push_back(makeCell(rows[i].name, 10.5f, 0xFF0F172Au, rowBg, true, DocHAlign::Left));
            tr.cells.push_back(makeCell(rows[i].mainVal, 10.5f, 0xFF059669u, rowBg, true, DocHAlign::Right));
            tr.cells.push_back(makeCell(rows[i].thumbVal, 10.5f, 0xFF0369A1u, rowBg, false, DocHAlign::Right));
            tr.cells.push_back(makeCell(rows[i].legacyVal, 10.5f, 0xFF64748Bu, rowBg, false, DocHAlign::Right));
            tbl.rows.push_back(std::move(tr));
        }
        s.elements.push_back(SlideElement::makeTable(std::move(te)));

        // 右侧多段要点列表卡片
        auto listCard = makeShape({ 604.f, 102.f, 312.f, 380.f }, "roundRect", solidFill(0xFFF8FAFCu),
                                  { 0xFFE2E8F0u, 1.f, StrokeDash::Solid });
        listCard.adjustValues = { 0.05f };
        SlideTextBody ltb;
        ltb.vAlign = DocVAlign::Top;
        ltb.padLeft = 18.f;
        ltb.padRight = 16.f;
        ltb.padTop = 18.f;
        ltb.paragraphs.push_back(makePara(L"核心工程要点", 15.f, 0xFF0F172Au, true, DocHAlign::Left, 12.f));
        ltb.paragraphs.push_back(
            makePara(L"共享边优先级边框归并：合并单元格外框与内部网格线零双线重叠。", 11.5f, 0xFF334155u, false, DocHAlign::Left, 10.f, L"•"));
        ltb.paragraphs.push_back(
            makePara(L"实例级 DocMediaCache：跨窗口切换自动校验 ImageStore，彻底杜绝 ABA 悬垂句柄。", 11.5f, 0xFF334155u, false, DocHAlign::Left, 10.f, L"•"));
        ltb.paragraphs.push_back(
            makePara(L"缩略图零位图缓存：只虚拟绘制可见 6–8 张，切页与缩放丝滑无卡顿。", 11.5f, 0xFF334155u, false, DocHAlign::Left, 10.f, L"•"));
        ltb.paragraphs.push_back(
            makePara(L"可拖选复制：主画布左键框选任意区域，按 Ctrl+C 即刻复制对应文本与表格 TSV。", 11.5f, 0xFF334155u, false, DocHAlign::Left, 0.f, L"•"));
        listCard.textBody = std::move(ltb);
        s.elements.push_back(SlideElement::makeShape(std::move(listCard)));

        s.notesText =
            L"表格页备注：左侧表格与 Word 阅读器复用同一套 doc_table_paint 两遍布局引擎，保证列宽自适应与合并表头一致。";
        pres->slides.push_back(std::move(s));
    }

    // ------------------------------------------------------------------
    // Slide 4: 双栏对比与占位降级演示页（PlaceholderElement + 旋转徽章）
    // ------------------------------------------------------------------
    {
        Slide s;
        s.index = 3;
        s.background = linearGrad(160.f, { { 0.f, 0xFFFFFFFFu }, { 1.f, 0xFFF1F5F9u } });
        addSlideHeader(s, L"双栏对比与未支持对象优雅降级", L"Fallback");

        // 左栏：原生矢量特性卡片
        auto leftCard = makeShape({ 44.f, 104.f, 420.f, 386.f }, "roundRect", solidFill(0xFFFFFFFFu),
                                  { 0xFFCBD5E1u, 1.f, StrokeDash::Solid });
        leftCard.adjustValues = { 0.05f };
        leftCard.hasShadow = true;
        s.elements.push_back(SlideElement::makeShape(std::move(leftCard)));

        auto leftHdr = makeShape({ 44.f, 104.f, 420.f, 48.f }, "roundRect",
                                 linearGrad(0.f, { { 0.f, 0xFF0F766Eu }, { 1.f, 0xFF14B8A6u } }));
        leftHdr.adjustValues = { 0.16f };
        SlideTextBody lhtb;
        lhtb.vAlign = DocVAlign::Middle;
        lhtb.paragraphs.push_back(makePara(L"已完整覆盖的高频 PPT 特性", 14.f, 0xFFFFFFFFu, true, DocHAlign::Center, 0.f));
        leftHdr.textBody = std::move(lhtb);
        s.elements.push_back(SlideElement::makeShape(std::move(leftHdr)));

        auto leftBody = makeShape({ 60.f, 166.f, 388.f, 308.f }, "rect", {});
        SlideTextBody lbtb;
        lbtb.paragraphs.push_back(
            makePara(L"母版 / 版式 / 主题色继承与背景分层解析", 12.f, 0xFF1E293Bu, false, DocHAlign::Left, 10.f, L"1."));
        lbtb.paragraphs.push_back(
            makePara(L"预设几何 + 自定义路径（支持二次/三次贝塞尔曲线）", 12.f, 0xFF1E293Bu, false, DocHAlign::Left, 10.f, L"2."));
        lbtb.paragraphs.push_back(
            makePara(L"图片裁剪 srcRect、透明度、圆角/真椭圆及任意矢量裁切", 12.f, 0xFF1E293Bu, false, DocHAlign::Left, 10.f, L"3."));
        lbtb.paragraphs.push_back(
            makePara(L"嵌套群组（≤16 层保护）与 a:normAutofit 缓存缩字", 12.f, 0xFF1E293Bu, false, DocHAlign::Left, 10.f, L"4."));
        lbtb.paragraphs.push_back(
            makePara(L"过滤隐藏幻灯片、窄屏自动折叠缩略图与演讲者备注", 12.f, 0xFF1E293Bu, false, DocHAlign::Left, 0.f, L"5."));
        leftBody.textBody = std::move(lbtb);
        s.elements.push_back(SlideElement::makeShape(std::move(leftBody)));

        // 右栏：语义占位降级演示（PlaceholderElement）
        auto rightCard = makeShape({ 496.f, 104.f, 420.f, 386.f }, "roundRect", solidFill(0xFFFFFFFFu),
                                   { 0xFFCBD5E1u, 1.f, StrokeDash::Solid });
        rightCard.adjustValues = { 0.05f };
        rightCard.hasShadow = true;
        s.elements.push_back(SlideElement::makeShape(std::move(rightCard)));

        auto rightTitle = makeShape({ 516.f, 120.f, 380.f, 34.f }, "rect", {});
        SlideTextBody rttb;
        rttb.paragraphs.push_back(makePara(L"复杂外部对象语义占位降级", 14.f, 0xFF0F172Au, true, DocHAlign::Left, 0.f));
        rightTitle.textBody = std::move(rttb);
        s.elements.push_back(SlideElement::makeShape(std::move(rightTitle)));

        s.elements.push_back(SlideElement::makePlaceholder(
            PlaceholderElement{ { 516.f, 166.f, 380.f, 140.f }, L"嵌入式图表（Chart 占位预览）" }));
        s.elements.push_back(SlideElement::makePlaceholder(
            PlaceholderElement{ { 516.f, 322.f, 380.f, 146.f }, L"SmartArt / OLE 嵌入式对象占位" }));

        // 右上角旋转徽章（rotationDeg = 12°）
        auto rotBadge = makeShape(
            { 772.f, 84.f, 152.f, 40.f }, "roundRect",
            linearGrad(45.f, { { 0.f, 0xFFF59E0Bu }, { 1.f, 0xFFEA580Cu } }),
            { 0xFFFFFFFFu, 2.f, StrokeDash::Solid });
        rotBadge.xfrm.rotationDeg = 12.f;
        rotBadge.adjustValues = { 0.45f };
        rotBadge.hasShadow = true;
        SlideTextBody rotTb;
        rotTb.vAlign = DocVAlign::Middle;
        rotTb.paragraphs.push_back(makePara(L"旋转 12° 徽章", 11.f, 0xFFFFFFFFu, true, DocHAlign::Center, 0.f));
        rotBadge.textBody = std::move(rotTb);
        s.elements.push_back(SlideElement::makeShape(std::move(rotBadge)));

        s.notesText =
            L"收尾备注：当真实 .pptx 包含 SmartArt、嵌入式 OLE 或复杂图表时，解析器生成 PlaceholderElement 在原位绘制柔和虚线提示框，确保整页版式完整不崩塌。";
        pres->slides.push_back(std::move(s));
    }

    return pres;
}

namespace {

void demoPptxViewer() {
    auto defaultPres = UseMemo<std::shared_ptr<pptx::Presentation>>(1, [] { return buildPptxDemoPresentation(); });
    auto customPres = UseState<std::shared_ptr<pptx::Presentation>>(nullptr);
    auto activeSlideIdx = UseState<size_t>(0u);
    auto statusText = UseState<std::wstring>(
        L"内置 4 页 16:9 演示文稿 · 支持键盘方向键/滚轮翻页、Ctrl+滚轮无损缩放、左键框选与 Ctrl+C 复制、底部一键展开演讲者备注");

    const auto activePres = customPres.get() ? customPres.get() : defaultPres;
    const size_t totalSlides = activePres ? activePres->slides.size() : 0u;
    const size_t curSlide = (totalSlides > 0u) ? std::min(activeSlideIdx.get(), totalSlides - 1u) : 0u;

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button(ButtonProps{
                .label = L"打开本地 .pptx 文件",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [customPres, activeSlideIdx, statusText] {
                    FileDialogOptions opt;
                    opt.mode = FileDialogMode::OpenFile;
                    opt.multiple = false;
                    opt.title = L"选择 PowerPoint 演示文稿 (.pptx)";
                    opt.filters = {
                        FileFilter{ L"PowerPoint 演示文稿 (*.pptx)", L".pptx" },
                    };
                    const auto picked = showFileDialog(opt);
                    if (picked.empty()) return;

                    auto nextPres = std::make_shared<pptx::Presentation>();
                    std::string err;
                    const auto t0 = std::chrono::steady_clock::now();
                    const bool ok = pptx::Presentation::loadPptxFile(picked.front(), nextPres.get(), {}, &err);
                    const double ms = std::chrono::duration<double, std::milli>(
                                          std::chrono::steady_clock::now() - t0)
                                          .count();
                    if (!ok) {
                        statusText.set(L"加载失败：" + widen(err.c_str()));
                        return;
                    }
                    size_t visibleCount = 0u;
                    size_t firstVisibleIdx = 0u;
                    bool foundVisible = false;
                    for (size_t i = 0u; i < nextPres->slides.size(); ++i) {
                        if (!nextPres->slides[i].hidden) {
                            if (!foundVisible) {
                                firstVisibleIdx = i;
                                foundVisible = true;
                            }
                            ++visibleCount;
                        }
                    }
                    const size_t mediaCount = nextPres->media ? nextPres->media->count() : 0u;
                    wchar_t buf[180];
                    std::swprintf(buf, std::size(buf),
                                  L"已加载（%.2f ms · 共 %zu 页 / 可见 %zu 页 · 逻辑画布 %.0f×%.0f · 媒体 %zu 项）",
                                  ms, nextPres->slides.size(), visibleCount,
                                  nextPres->slideWidthDip, nextPres->slideHeightDip, mediaCount);
                    customPres.set(std::move(nextPres));
                    activeSlideIdx.set(firstVisibleIdx);
                    statusText.set(buf);
                },
            });

            Button(ButtonProps{
                .label = L"恢复内置演示文稿",
                .size = ControlSize::Sm,
                .onClick = [customPres, activeSlideIdx, statusText] {
                    customPres.set(nullptr);
                    activeSlideIdx.set(0u);
                    statusText.set(
                        L"已恢复内置 4 页高保真演示文稿（渐变封面、群组架构与翻转不倒字、合并表格与占位降级卡片）");
                },
            });

            if (totalSlides > 0u) {
                const std::wstring readout =
                    L"onSlideChange：当前第 " + std::to_wstring(curSlide + 1u) + L" / " + std::to_wstring(totalSlides) + L" 页";
                Tag(TagProps{ .text = readout, .type = 4, .size = ControlSize::Sm });
            }
        });

        StyledText(statusText.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);

        SlideDeckView(
            SlideDeckViewProps{
                .presentation = activePres,
                .showThumbnails = true,
                .showNotes = true,
                .showControls = true,
                .allowZoom = true,
                .onSlideChange = [activeSlideIdx](size_t slideIndex) { activeSlideIdx.set(slideIndex); },
            },
            Mod().fillMaxWidth().fixedHeight(520.f));
    });
}

const Example kPptxExamples[] = {
    { "原生高保真 PowerPoint (.pptx) 纯矢量阅读器与本地文件预览",
      "零外部依赖解析 .pptx 幻灯片、渐变与自定义几何、群组坐标映射、ECMA-376 翻转不倒字、数据表与占位卡片；支持虚拟化纯矢量缩略图、适应画布/Ctrl+滚轮无损缩放、键盘翻页、选区复制与演讲者备注。",
      demoPptxViewer,
      R"cpp(auto pres = std::make_shared<pptx::Presentation>();
pptx::Presentation::loadPptxFile(L"deck.pptx", pres.get());
SlideDeckView(SlideDeckViewProps{
    .presentation = pres,
    .showThumbnails = true,
    .showNotes = true,
    .showControls = true,
    .allowZoom = true,
}, Mod().fillMaxWidth().fixedHeight(520.f));)cpp" },
};

const ApiRow kPptxProps[] = {
    { "presentation", "std::shared_ptr<pptx::Presentation>", "nullptr",
      "演示文稿只读模型（支持 Presentation::loadPptxFile / parsePptx）" },
    { "showThumbnails", "bool", "true",
      "是否允许显示左侧纯矢量虚拟缩略图栏（容器宽 < 640 DIP 时自动初始折叠）" },
    { "showNotes", "bool", "true",
      "是否在当前页包含 notesText 时允许底部一键展开/折叠演讲者备注面板" },
    { "showControls", "bool", "true",
      "是否显示底部页码翻页、缩略图切换、备注开关与适应画布/缩放工具条" },
    { "allowZoom", "bool", "true",
      "是否启用 Ctrl+滚轮与工具条缩放（50%–300%），放大溢出时自动出现平滑叠加滚动条" },
    { "onSlideChange", "std::function<void(size_t)>", "空",
      "切换当前幻灯片时触发，参数为 0-based 真实幻灯片索引" },
};

}  // namespace

void RegisterPptx(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "pptx-viewer",
        .group = "文档",
        .title = "PPT 演示文稿阅读器",
        .desc = "零外部依赖原生 .pptx 解析与纯矢量高保真幻灯片阅读组件，支持虚拟化缩略图、无损缩放与演讲者备注。",
        .examples = kPptxExamples,
        .exampleCount = std::size(kPptxExamples),
        .props = kPptxProps,
        .propCount = std::size(kPptxProps),
        .status = "新增",
    });
}

}  // namespace showcase
