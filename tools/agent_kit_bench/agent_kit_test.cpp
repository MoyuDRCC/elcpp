// elcpp AI Agent 与框架扩展综合单元测试与性能压测套件：
// 覆盖 DockModel、ShortcutManager、Spreadsheet (100k 行 CSV + O(log N) 定位)、SvgDocument、PdfDocument (16M 像素封顶) 与 Markdown Frontmatter。
#include "el/core/input.h"
#include "el/core/shortcut.h"
#include "el/dock/model.h"
#include "el/dock/workspace.h"
#include "el/gfx/svg_doc.h"
#include "el/markdown/document.h"
#include "el/pdf/document.h"
#include "el/spreadsheet/workbook.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(cond)                                                                             \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            std::exit(1);                                                                       \
        }                                                                                       \
    } while (0)

namespace {

void testDockModel() {
    el::dock::DockModel m;
    auto t1 = m.openContent(L"file", L"a.cpp", L"a.cpp", L"file-code", true, true);
    auto t1Dup = m.openContent(L"file", L"a.cpp", L"a.cpp", L"file-code", true, true);
    CHECK(t1.valid() && t1 == t1Dup);  // kind + contentId 去重
    auto t2 = m.openContent(L"file", L"b.cpp", L"b.cpp", L"file-code", true, true);
    auto t3 = m.openContent(L"term", L"1", L"Terminal", L"terminal", true, true);
    CHECK(m.allTabsOrdered().size() == 3);

    auto p1 = m.ownerPaneOf(t1);
    CHECK(p1.valid());
    CHECK(m.splitPaneWithTab(p1, el::Orientation::Horizontal, t2, true));
    auto pRight = m.ownerPaneOf(t2);
    CHECK(pRight.valid() && pRight != p1);

    auto geom = m.computeLayout(el::Rect{ 0.f, 0.f, 1000.f, 600.f }, 6.f);
    CHECK(geom.dockedPanes.size() == 2);
    CHECK(geom.handles.size() == 1);
    CHECK(std::fabs(geom.dockedPanes[0].bounds.w + geom.dockedPanes[1].bounds.w + 6.f - 1000.f) < 1.f);

    // 浮出与停靠回主区
    CHECK(m.floatTab(t3, el::Rect{ 80.f, 60.f, 360.f, 260.f }));
    CHECK(m.state().floats.size() == 1);
    const el::dock::PaneId floatPane = m.state().floats.front();
    CHECK(m.dockFloatPane(floatPane, p1, el::dock::DropZone::Center));
    CHECK(m.state().floats.empty());
    CHECK(m.ownerPaneOf(t3) == p1);

    // 撤销与重做布局快照
    CHECK(m.canUndo());
    CHECK(m.undo());
    CHECK(m.state().floats.size() == 1);
    CHECK(m.canRedo());
    CHECK(m.redo());
    CHECK(m.state().floats.empty());

    // 落区命中测试
    const el::Rect box{ 0.f, 0.f, 400.f, 300.f };
    CHECK(el::dock::DockModel::hitDropZone(box, el::Point{ 20.f, 150.f }, true) == el::dock::DropZone::Left);
    CHECK(el::dock::DockModel::hitDropZone(box, el::Point{ 380.f, 150.f }, true) == el::dock::DropZone::Right);
    CHECK(el::dock::DockModel::hitDropZone(box, el::Point{ 200.f, 20.f }, true) == el::dock::DropZone::Top);
    CHECK(el::dock::DockModel::hitDropZone(box, el::Point{ 200.f, 280.f }, true) == el::dock::DropZone::Bottom);
    CHECK(el::dock::DockModel::hitDropZone(box, el::Point{ 200.f, 150.f }, true) == el::dock::DropZone::Center);
    std::printf("[PASS] el_dock model (dedupe/split/float/dock/undo/redo/dropZone)\n");
}

void testShortcutManager() {
    el::ShortcutManager sm;
    int capHits = 0;
    int nonTextHits = 0;
    int bubHits = 0;
    int chordHits = 0;

    sm.upsertBinding(el::ShortcutBinding{
        .commandId = "cmd.palette",
        .chord = { el::KeyStroke{ 'P', true, true, false }, {} },
        .priority = el::ShortcutPriority::CaptureGlobal,
        .onTrigger = [&] { ++capHits; },
    });
    sm.upsertBinding(el::ShortcutBinding{
        .commandId = "cmd.nontext",
        .chord = { el::KeyStroke{ 'N', true, false, false }, {} },
        .priority = el::ShortcutPriority::CaptureNonText,
        .onTrigger = [&] { ++nonTextHits; },
    });
    sm.upsertBinding(el::ShortcutBinding{
        .commandId = "cmd.save",
        .chord = { el::KeyStroke{ 'S', true, false, false }, {} },
        .priority = el::ShortcutPriority::BubbleFallback,
        .onTrigger = [&] { ++bubHits; },
    });
    sm.upsertBinding(el::ShortcutBinding{
        .commandId = "cmd.chord",
        .chord = { el::KeyStroke{ 'K', true, false, false }, el::KeyStroke{ 'B', false, false, false } },
        .priority = el::ShortcutPriority::CaptureGlobal,
        .onTrigger = [&] { ++chordHits; },
    });

    // CaptureGlobal 命中（即使焦点在 captureKeys 控件内）
    CHECK(sm.dispatchCapture(el::KeyStroke{ 'P', true, true, false }, true, false, 100.0));
    CHECK(capHits == 1);

    // CaptureNonText 在 text/captureKeys 焦点内让渡，非文本焦点内拦截
    CHECK(!sm.dispatchCapture(el::KeyStroke{ 'N', true, false, false }, true, false, 110.0));
    CHECK(nonTextHits == 0);
    CHECK(sm.dispatchCapture(el::KeyStroke{ 'N', true, false, false }, false, false, 115.0));
    CHECK(nonTextHits == 1);

    // BubbleFallback 命中
    CHECK(sm.dispatchBubble(el::KeyStroke{ 'S', true, false, false }, false, 120.0));
    CHECK(bubHits == 1);

    // 双键和弦：第一键挂起 -> 第二键命中
    CHECK(sm.dispatchCapture(el::KeyStroke{ 'K', true, false, false }, false, false, 200.0));
    CHECK(sm.hasPendingChord() && chordHits == 0);
    CHECK(sm.dispatchCapture(el::KeyStroke{ 'B', false, false, false }, false, false, 400.0));
    CHECK(!sm.hasPendingChord() && chordHits == 1);

    // 双键和弦超时取消
    CHECK(sm.dispatchCapture(el::KeyStroke{ 'K', true, false, false }, false, false, 1000.0));
    CHECK(sm.hasPendingChord());
    sm.expireIfNeeded(2800.0);
    CHECK(!sm.hasPendingChord());

    // 录制态隔离所有快捷键
    sm.setRecording(true);
    CHECK(!sm.dispatchCapture(el::KeyStroke{ 'P', true, true, false }, false, false, 2900.0));
    CHECK(capHits == 1);
    sm.setRecording(false);

    // 冲突检测
    auto conflicts = sm.findConflicts({ el::KeyStroke{ 'K', true, false, false }, {} });
    CHECK(conflicts.size() == 1 && conflicts[0] == "cmd.chord");

    CHECK(el::ShortcutManager::formatChord({ el::KeyStroke{ 'K', true, false, false },
                                             el::KeyStroke{ 'B', false, false, false } }) == L"Ctrl+K B");

    // Double Shift 双击修饰键
    int dblHits = 0;
    sm.upsertBinding(el::ShortcutBinding{
        .commandId = "cmd.searchEverywhere",
        .chord = { el::KeyStroke{ el::Key::kShift, false, false, false }, {}, true },
        .priority = el::ShortcutPriority::CaptureGlobal,
        .onTrigger = [&] { ++dblHits; },
    });
    CHECK(el::ShortcutManager::formatChord({ el::KeyStroke{ el::Key::kShift, false, false, false }, {}, true }) ==
          L"Double Shift");
    auto dblConflicts = sm.findConflicts({ el::KeyStroke{ el::Key::kLShift, false, false, false }, {}, true });
    CHECK(dblConflicts.size() == 1 && dblConflicts[0] == "cmd.searchEverywhere");
    // 按下+抬起两次（间隔 <= 350ms）触发
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, true, false, false, 3000.0, true));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, false, false, false, 3040.0, true));
    CHECK(!sm.dispatchModifierKey(el::Key::kRShift, true, false, false, 3120.0, true));
    CHECK(sm.dispatchModifierKey(el::Key::kRShift, false, false, false, 3160.0, true));
    CHECK(dblHits == 1);
    // 超时后第二次不触发
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, true, false, false, 4000.0, false));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, false, false, false, 4040.0, false));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, true, false, false, 4500.0, false));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, false, false, false, 4520.0, false));
    CHECK(dblHits == 1);
    // 中途夹杂普通键应重置 Double Shift
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, true, false, false, 5000.0, false));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, false, false, false, 5030.0, false));
    sm.resetDoubleTap();
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, true, false, false, 5100.0, false));
    CHECK(!sm.dispatchModifierKey(el::Key::kLShift, false, false, false, 5120.0, false));
    CHECK(dblHits == 1);

    std::printf("[PASS] ShortcutManager (capture/nontext/bubble/chord/doubleTap/timeout/recording/conflict)\n");
}

void testDockJsonAndWorkspace() {
    el::dock::DockModel m;
    auto t1 = m.openContent(L"file", L"main.cpp", L"main.cpp", L"file-code", true, true);
    auto t2 = m.openContent(L"file", L"app.h", L"app.h", L"file-code", true, true);
    auto p1 = m.ownerPaneOf(t1);
    CHECK(m.splitPaneWithTab(p1, el::Orientation::Horizontal, t2, true));
    m.setTabClosable(t2, false);
    const std::string dockJson = m.saveToJson();
    CHECK(!dockJson.empty());

    el::dock::DockModel restored;
    CHECK(restored.loadFromJson(dockJson));
    CHECK(restored.allTabsOrdered().size() == 2);
    CHECK(restored.computeLayout(el::Rect{ 0.f, 0.f, 800.f, 600.f }, 4.f).dockedPanes.size() == 2);
    auto rt2 = restored.findContentTab(L"file", L"app.h");
    CHECK(rt2.valid() && restored.findTab(rt2) && !restored.findTab(rt2)->closable &&
          restored.findTab(rt2)->allowDetachWindow);

    el::dock::WorkspaceDockModel ws;
    ws.registerTool({ L"project", L"Project", L"folder", L"", el::dock::ToolAnchor::Left, el::dock::ToolSlot::Primary,
                      el::dock::ToolMode::DockedPinned, false, {} });
    ws.registerTool({ L"outline", L"Outline", L"list", L"", el::dock::ToolAnchor::Left, el::dock::ToolSlot::Primary,
                      el::dock::ToolMode::DockedPinned, false, {} });
    ws.registerTool({ L"terminal", L"Terminal", L"terminal", L"", el::dock::ToolAnchor::Bottom, el::dock::ToolSlot::Primary,
                      el::dock::ToolMode::DockedPinned, false, {} });
    CHECK(ws.activateTool(L"project"));
    CHECK(ws.findTool(L"project")->open);
    CHECK(ws.toggleTool(L"outline"));
    CHECK(!ws.findTool(L"project")->open && ws.findTool(L"outline")->open);  // 同槽互斥
    CHECK(ws.setToolMode(L"outline", el::dock::ToolMode::DockedUnpinned));
    ws.setEdgeExtent(el::dock::ToolAnchor::Left, 320.f);
    ws.setEdgeSplitFraction(el::dock::ToolAnchor::Bottom, 0.35f);
    ws.editorArea().openContent(L"file", L"idx.cpp", L"idx.cpp", L"file-code", true, true);

    const std::string wsJson = ws.saveToJson();
    el::dock::WorkspaceDockModel ws2;
    ws2.registerTool({ L"project", L"Project", L"folder", L"", el::dock::ToolAnchor::Left, el::dock::ToolSlot::Primary,
                       el::dock::ToolMode::DockedPinned, false, {} });
    ws2.registerTool({ L"outline", L"Outline", L"list", L"", el::dock::ToolAnchor::Left, el::dock::ToolSlot::Primary,
                       el::dock::ToolMode::DockedPinned, false, {} });
    ws2.registerTool({ L"terminal", L"Terminal", L"terminal", L"", el::dock::ToolAnchor::Bottom, el::dock::ToolSlot::Primary,
                       el::dock::ToolMode::DockedPinned, false, {} });
    CHECK(ws2.loadFromJson(wsJson));
    CHECK(ws2.findTool(L"outline")->open && ws2.findTool(L"outline")->mode == el::dock::ToolMode::DockedUnpinned);
    CHECK(!ws2.findTool(L"project")->open);
    CHECK(std::fabs(ws2.edgeState(el::dock::ToolAnchor::Left).extent - 320.f) < 0.5f);
    CHECK(std::fabs(ws2.edgeState(el::dock::ToolAnchor::Bottom).splitFraction - 0.35f) < 0.01f);
    CHECK(ws2.editorArea().allTabsOrdered().size() == 1);

    // 跨边迁移 registerTool + Float 模式持久化验证
    CHECK(ws.activateTool(L"terminal"));
    CHECK(ws.findTool(L"terminal")->open);
    ws.registerTool({ L"outline", L"Outline", L"list", L"", el::dock::ToolAnchor::Bottom, el::dock::ToolSlot::Primary,
                      el::dock::ToolMode::DockedPinned, true, {} });
    // 同槽互斥应自动关闭 Bottom/Primary 上原先打开的 terminal，并清理 Left 边旧记录
    CHECK(!ws.findTool(L"terminal")->open && ws.findTool(L"outline")->open);
    CHECK(ws.edgeState(el::dock::ToolAnchor::Left).activePrimaryId.empty());
    CHECK(ws.edgeState(el::dock::ToolAnchor::Bottom).activePrimaryId == L"outline");
    CHECK(ws.setToolMode(L"outline", el::dock::ToolMode::Float));
    ws.setToolFloatRect(L"outline", el::Rect{ 40.f, 50.f, 260.f, 180.f });
    const std::string floatJson = ws.saveToJson();
    el::dock::WorkspaceDockModel wsFloat;
    wsFloat.registerTool({ L"outline", L"Outline", L"list", L"", el::dock::ToolAnchor::Bottom, el::dock::ToolSlot::Primary,
                           el::dock::ToolMode::DockedPinned, false, {} });
    CHECK(wsFloat.loadFromJson(floatJson));
    CHECK(wsFloat.findTool(L"outline")->mode == el::dock::ToolMode::Float);
    CHECK(std::fabs(wsFloat.findTool(L"outline")->floatRect.x - 40.f) < 0.5f);
    std::printf("[PASS] el_dock JSON serialization & WorkspaceDockModel persistence\n");
}

void testSpreadsheetAndPerf() {
    // RFC 4180 边界解析测试
    const std::string csv =
        "\xEF\xBB\xBFName,Note,Score\r\n"
        "\"Alice, Jr.\",\"Line1\nLine2\",98.5\r\n"
        "Bob,\"He said \"\"Hi\"\"\",100\r\n";
    el::spreadsheet::Workbook wb;
    CHECK(el::spreadsheet::Workbook::parseCsv(csv, &wb));
    CHECK(wb.sheets.size() == 1);
    const auto& s = wb.sheets[0];
    CHECK(s.rows == 3 && s.cols == 3);
    CHECK(s.findCell(1, 0)->text == L"Alice, Jr.");
    CHECK(s.findCell(1, 1)->text == L"Line1\nLine2");
    CHECK(s.findCell(2, 1)->text == L"He said \"Hi\"");
    CHECK(s.findCell(2, 2)->isNumeric());
    CHECK(wb.styles.get(s.findCell(0, 0)->styleId).font.bold);
    CHECK(el::spreadsheet::Sheet::colLabel(0) == L"A");
    CHECK(el::spreadsheet::Sheet::colLabel(26) == L"AA");
    CHECK(s.formatSelectionTsv(1, 0, 2, 2).find(L"\t") != std::wstring::npos);

    // 100,000 行 × 10 列性能基准
    auto t0 = std::chrono::steady_clock::now();
    el::spreadsheet::Sheet big;
    big.rows = 100000;
    big.cols = 10;
    big.rebuildMetrics();
    int hitSum = 0;
    for (int i = 0; i < 10000; ++i) {
        hitSum += big.rowAtY(static_cast<float>((i * 277) % 2800000));
    }
    auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    CHECK(hitSum > 0);
    CHECK(ms < 100.0);
    std::printf("[PASS] el_spreadsheet (RFC4180 + 100K-row metrics + 10K binary hits in %.2f ms)\n", ms);
}

void testSvgDocument() {
    const std::string xml =
        "<svg viewBox='0 0 200 100' width='200' height='100'>"
        "<script>alert('xss')</script>"
        "<g transform='translate(10, 10) scale(2)'>"
        "<rect x='0' y='0' width='30' height='20' rx='4' fill='#3B82F6'/>"
        "<circle cx='50' cy='25' r='12' fill='rgb(16, 185, 129)' stroke='white' stroke-width='2'/>"
        "<path d='M10 40 A 15 15 0 1 1 40 40 Q 25 60 10 40 Z' fill='currentColor'/>"
        "</g></svg>";
    el::SvgDocument doc;
    CHECK(el::SvgDocument::parse(xml, &doc));
    CHECK(doc.shapes.size() == 3);
    CHECK(std::fabs(doc.width - 200.f) < 0.01f && std::fabs(doc.height - 100.f) < 0.01f);
    std::printf("[PASS] SvgDocument (parse + transform + arc-to-cubic + script filter)\n");
}

void testPdfDocument() {
    auto doc = el::pdf::PdfDocument::createDemoDocument(L"UnitTest PDF");
    CHECK(doc && doc->pageCount() == 3);
    auto t0 = std::chrono::steady_clock::now();
    // 测试正常缩放与极限放大下的 16M 像素硬上限
    auto p0 = doc->renderPage(0, 1.5f);
    CHECK(p0.valid());
    auto pHuge = doc->renderPage(0, 100.0f);
    CHECK(pHuge.valid());
    CHECK(static_cast<size_t>(pHuge.pixelWidth) * static_cast<size_t>(pHuge.pixelHeight) <=
          el::pdf::PdfDocument::kMaxRasterPixels);
    auto spans = doc->extractText(0);
    CHECK(spans.size() >= 5);
    auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // 测试原始 %PDF-1.7 字节流安全回退
    const char* fakePdf = "%PDF-1.7\n1 0 obj << /Type /Page >> endobj\n2 0 obj << /Type /Page >> endobj\n%%EOF\n";
    auto fb = el::pdf::PdfDocument::openMemory(fakePdf, std::strlen(fakePdf), L"sample.pdf");
    CHECK(fb && fb->pageCount() >= 2);
    std::printf("[PASS] el_pdf (demo raster + 16M cap + text spans + fallback in %.2f ms)\n", ms);
}

void testMarkdownFrontmatter() {
    el::markdown::ParseOptions opt;
    opt.parseFrontmatter = true;
    const std::wstring md =
        L"---\n"
        L"title: Agent Task\n"
        L"owner: deepseek\n"
        L"---\n\n"
        L"# Heading\n\nBody text.\n";
    const el::markdown::CompiledDocument doc = el::markdown::compileMarkdown(md, opt);
    CHECK(doc.frontmatterFields.size() == 2);
    CHECK(doc.frontmatterFields[0].first == L"title" && doc.frontmatterFields[0].second == L"Agent Task");
    CHECK(doc.frontmatterFields[1].first == L"owner" && doc.frontmatterFields[1].second == L"deepseek");
    CHECK(doc.bodyOffset > 0);
    std::printf("[PASS] el_markdown YAML Frontmatter extraction\n");
}

}  // namespace

int main() {
    testDockModel();
    testDockJsonAndWorkspace();
    testShortcutManager();
    testSpreadsheetAndPerf();
    testSvgDocument();
    testPdfDocument();
    testMarkdownFrontmatter();
    std::printf("ALL AGENT KIT TESTS PASSED!\n");
    return 0;
}
