// AI Agent 专题与核心新组件展示页：
// 1) AI Agent 分类：RichComposer 富输入组合框 / Agent Workbench 三栏一体化工作台（DockSpace + TextShimmer + Frontmatter + flashLine + Chord 快捷键）
// 2) 通用组件分类：DockSpace（导航）/ KeybindingRecorder（表单）/ PdfViewer（文档）/ SpreadsheetView（文档）/ SVG & 交互图像（基础）/ NativeWebView & Airspace（其它）
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/core/shortcut.h"
#include "el/dock/model.h"
#include "el/gfx/image.h"
#include "el/pdf/document.h"
#include "el/spreadsheet/workbook.h"
#include "el/widgets/code_editor.h"
#include "el/widgets/display.h"
#include "el/widgets/dock_space.h"
#include "el/widgets/image.h"
#include "el/widgets/markdown.h"
#include "el/widgets/pdf_viewer.h"
#include "el/widgets/rich_composer.h"
#include "el/widgets/shortcut_recorder.h"
#include "el/widgets/spreadsheet.h"
#include "el/widgets/terminal.h"
#include "el/widgets/webview.h"

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace showcase {
namespace {

// ---- 公共演示数据构造 ----

std::shared_ptr<spreadsheet::Workbook> buildDemoWorkbook() {
    auto wb = std::make_shared<spreadsheet::Workbook>();

    // Sheet 1: 冻结表头 + 合并标题 + 公式栏演示
    {
        spreadsheet::Sheet s;
        s.name = L"性能基准汇总";
        s.frozenRows = 2;
        s.frozenCols = 1;
        s.colWidths = { 164.f, 118.f, 118.f, 118.f, 148.f, 180.f };
        s.addMerge(0, 0, 0, 5);
        spreadsheet::Cell title;
        title.text = L"elcpp Native AI Agent Framework — 2026 Q4 性能与资源基准表";
        title.bold = true;
        title.align = spreadsheet::CellAlign::Center;
        title.bgArgb = 0x223B82F6u;
        s.setCell(0, 0, title);

        const wchar_t* headers[] = { L"核心模块", L"Win D2D (ms)", L"Win Vulkan (ms)", L"Linux Cairo (ms)", L"常驻内存 (MB)",
                                     L"备注" };
        for (int c = 0; c < 6; ++c) s.setText(1, c, headers[c], true);

        struct RowDef {
            const wchar_t* mod;
            const wchar_t* d2d;
            const wchar_t* vk;
            const wchar_t* cairo;
            const wchar_t* mem;
            const wchar_t* formula;
            const wchar_t* note;
        };
        const RowDef rows[] = {
            { L"el_dock (DockSpace)", L"0.42", L"0.31", L"0.68", L"1.2", L"=AVG(B3:D3)", L"支持 keepMounted 零重建" },
            { L"el_spreadsheet (100K行)", L"0.85", L"0.62", L"1.24", L"8.4", L"=B4*0.73", L"O(log N) 二分可见区裁剪" },
            { L"el_pdf (异步光栅)", L"0.38", L"0.29", L"0.55", L"14.0", L"=MIN(B5:D5)", L"16M 像素硬上限 + LRU" },
            { L"el_markdown (增量)", L"0.51", L"0.39", L"0.81", L"2.1", L"=SUM(B3:B6)", L"支持 YAML Frontmatter 卡片" },
            { L"el_terminal (VT500)", L"0.34", L"0.26", L"0.61", L"3.8", L"=B7+C7", L"10K 滚回 + 双缓冲零抖动" },
            { L"el_editor (PieceTree)", L"0.49", L"0.35", L"0.77", L"4.6", L"=B8*1.0", L"支持 flashLine 跳转闪光" },
            { L"RichComposer", L"0.22", L"0.18", L"0.37", L"0.8", L"=MAX(B3:B9)", L"@ / 胶囊 + 粘贴图片 + 拖放" },
            { L"Idle 静止态", L"0.00", L"0.00", L"0.00", L"24.5", L"=0", L"0% CPU / 0 帧唤醒" },
        };
        for (int i = 0; i < 8; ++i) {
            const int r = i + 2;
            s.setText(r, 0, rows[i].mod, true);
            s.setText(r, 1, rows[i].d2d);
            s.setText(r, 2, rows[i].vk);
            s.setText(r, 3, rows[i].cairo);
            spreadsheet::Cell memCell;
            memCell.text = rows[i].mem;
            memCell.formula = rows[i].formula;
            memCell.numeric = true;
            s.setCell(r, 4, memCell);
            s.setText(r, 5, rows[i].note);
        }
        s.rebuildMetrics();
        wb->sheets.push_back(std::move(s));
    }

    // Sheet 2: 20,000 行大数据压力测试表（验证二维虚拟化滚动零卡顿）
    {
        spreadsheet::Sheet big;
        big.name = L"20,000行日志压测";
        big.frozenRows = 1;
        big.frozenCols = 1;
        big.colWidths = { 84.f, 150.f, 110.f, 96.f, 110.f, 220.f };
        big.setText(0, 0, L"ID", true);
        big.setText(0, 1, L"Task Name", true);
        big.setText(0, 2, L"Latency (ms)", true);
        big.setText(0, 3, L"Tokens", true);
        big.setText(0, 4, L"Status", true);
        big.setText(0, 5, L"Trace Summary", true);
        big.rows = 20001;
        big.cols = 6;
        // 填充前 120 行 + 稀疏关键里程碑行（验证稀疏存储内存极低，同时滚到底部仍有真实数据）
        for (int r = 1; r <= 120; ++r) {
            big.setText(r, 0, L"#" + std::to_wstring(r));
            big.setText(r, 1, L"agent-step-" + std::to_wstring(r));
            big.setText(r, 2, std::to_wstring(12 + (r * 7) % 180) + L".4");
            big.setText(r, 3, std::to_wstring(240 + (r * 53) % 4200));
            big.setText(r, 4, (r % 9 == 0) ? L"Cached" : L"OK");
            big.setText(r, 5, L"Virtual viewport row " + std::to_wstring(r) + L" · Ctrl+C copies TSV");
        }
        for (int r : { 5000, 10000, 15000, 19999, 20000 }) {
            big.setText(r, 0, L"#" + std::to_wstring(r));
            big.setText(r, 1, L"milestone-" + std::to_wstring(r));
            big.setText(r, 2, L"0.41");
            big.setText(r, 3, L"2048");
            big.setText(r, 4, L"Verified");
            big.setText(r, 5, L"20,000-row virtualized grid bottom reach verified!");
        }
        big.rebuildMetrics();
        wb->sheets.push_back(std::move(big));
    }
    return wb;
}

const char* kDemoSvgArchitecture = R"svg(
<svg viewBox="0 0 420 220" width="420" height="220" xmlns="http://www.w3.org/2000/svg">
  <rect x="8" y="8" width="404" height="204" rx="14" fill="#0F172A" stroke="#334155" stroke-width="2"/>
  <g transform="translate(24, 24)">
    <rect x="0" y="0" width="112" height="62" rx="10" fill="#1E3A8A" stroke="#60A5FA" stroke-width="2"/>
    <circle cx="24" cy="31" r="11" fill="#38BDF8"/>
    <path d="M46 24 H96 M46 38 H84" stroke="#E0F2FE" stroke-width="3"/>
    <rect x="148" y="0" width="112" height="62" rx="10" fill="#064E3B" stroke="#34D399" stroke-width="2"/>
    <polygon points="172,18 186,44 158,44" fill="#34D399"/>
    <path d="M196 24 H244 M196 38 H232" stroke="#D1FAE5" stroke-width="3"/>
    <rect x="296" y="0" width="76" height="62" rx="10" fill="#312E81" stroke="#818CF8" stroke-width="2"/>
    <circle cx="334" cy="31" r="16" fill="none" stroke="#A5B4FC" stroke-width="3"/>
    <path d="M112 31 L148 31 M260 31 L296 31" stroke="#94A3B8" stroke-width="2"/>
  </g>
  <g transform="translate(24, 118)">
    <rect x="0" y="0" width="372" height="68" rx="10" fill="#1E293B" stroke="#475569" stroke-width="1.5"/>
    <path d="M24 48 Q84 8 144 36 T264 26 T348 42" fill="none" stroke="#38BDF8" stroke-width="3"/>
    <path d="M24 52 C80 28 160 54 228 24 S312 18 348 34" fill="none" stroke="#A78BFA" stroke-width="2.5"/>
    <circle cx="144" cy="36" r="5" fill="#38BDF8"/>
    <circle cx="264" cy="26" r="5" fill="#34D399"/>
    <circle cx="348" cy="42" r="5" fill="#F59E0B"/>
  </g>
</svg>
)svg";

const wchar_t* kSampleCodeSnippet =
    L"// elcpp Native AI Agent Core — 跳转到指定行并柔和闪光\n"
    L"#include \"el/ui.h\"\n"
    L"#include \"el/dock/model.h\"\n\n"
    L"namespace agent {\n\n"
    L"void dispatchToolCall(const std::wstring& tool, int targetLine) {\n"
    L"    // 1. 验证安全沙箱路径与参数边界\n"
    L"    if (tool.empty()) return;\n"
    L"    // 2. 通过 DockSpace::openContent 去重打开对应源码标签\n"
    L"    // 3. 调用 CodeEditorController::flashLine(targetLine) 温和闪光引导视线\n"
    L"    el::logMessage(el::LogLevel::Info, \"agent\", \"jump to line %d\", targetLine);\n"
    L"}\n\n"
    L"int main() {\n"
    L"    el::App app;\n"
    L"    return app.run();\n"
    L"}\n\n"
    L"}  // namespace agent\n";

const wchar_t* kSampleFrontmatterMd =
    L"---\n"
    L"title: elcpp Agent Skill Spec\n"
    L"model: deepseek-reasoner\n"
    L"sandbox: workspace-write\n"
    L"status: verified\n"
    L"---\n\n"
    L"### 技能执行摘要\n\n"
    L"上方卡片由 `el_markdown` 原生解析 YAML Frontmatter 自动渲染，无需额外业务胶水代码。\n\n"
    L"- 支持 **GFM 表格**、**LaTeX 公式** $O(\\log N)$ 与流式增量编译\n"
    L"- 点击右侧按钮可触发 `CodeEditor::flashLine(11)` 柔和定位闪光\n";

// ============================================================
// 1. AI Agent — RichComposer 富输入组合框
// ============================================================

void demoRichComposerBasic() {
    auto textState = UseState<std::wstring>(L"请帮我审查 @src/dock/model.cpp 并运行 /test 验证布局树回退。");
    auto submitMode = UseState<ComposerSubmitMode>(ComposerSubmitMode::EnterToSend);
    auto attachments = UseState<std::vector<std::wstring>>({ L"architecture.pdf", L"metrics.csv", L"screenshot.png" });
    auto eventLog = UseState<std::wstring>(L"就绪：输入 @ 或 / 唤起补全，按 Enter 发送，支持拖入文件与粘贴图片。");

    static const std::vector<MentionItem> kMentions = {
        { L"1", L"src/dock/model.cpp", L"DockModel 布局引擎" },
        { L"2", L"src/core/shortcut.cpp", L"ShortcutManager 快捷键" },
        { L"3", L"src/widgets/rich_composer.cpp", L"RichComposer 富输入框" },
        { L"4", L"test", L"运行全部单元测试" },
        { L"5", L"plan", L"进入分步规划模式" },
        { L"6", L"compact", L"压缩当前会话上下文" },
    };

    const auto atts = attachments.get();
    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        RichComposerProps rp;
        rp.value = textState.get();
        rp.placeholder = L"输入任务指令…（输入 @ 引用文件，输入 / 触发命令）";
        rp.submitMode = submitMode.get();
        rp.suggestions = [](std::wstring_view q) -> std::vector<MentionItem> {
            if (q.empty()) return kMentions;
            std::vector<MentionItem> res;
            for (const auto& item : kMentions) {
                if (item.label.find(q) != std::wstring::npos || item.description.find(q) != std::wstring::npos) {
                    res.push_back(item);
                }
            }
            return res;
        };
        rp.onChange = [textState](const std::wstring& v) { textState.set(v); };
        rp.onSend = [textState, eventLog] {
            const std::wstring v = textState.peek();
            if (v.empty()) return;
            eventLog.set(L"已发送：" + v);
            textState.set(L"");
        };
        rp.onChipClick = [eventLog](int, std::wstring_view chip) {
            eventLog.set(L"点击了内联胶囊：" + std::wstring(chip));
        };
        rp.onChipRemove = [eventLog](std::wstring_view chip) {
            eventLog.set(L"移除了内联胶囊：" + std::wstring(chip));
        };
        rp.onDropFiles = [attachments, eventLog](const std::vector<std::wstring>& files) {
            auto next = attachments.peek();
            for (const auto& f : files) next.push_back(f);
            attachments.set(std::move(next));
            eventLog.set(L"拖入 " + std::to_wstring(files.size()) + L" 个文件作为附件");
        };
        rp.onPasteImage = [attachments, eventLog](const ClipboardImage& img) -> bool {
            auto next = attachments.peek();
            next.push_back(L"pasted_" + std::to_wstring(img.width) + L"x" + std::to_wstring(img.height) + L".png");
            attachments.set(std::move(next));
            eventLog.set(L"捕获剪贴板图片：" + std::to_wstring(img.width) + L"×" + std::to_wstring(img.height));
            return true;
        };
        rp.header = [&] {
            Row(Mod().fillMaxWidth().justifyContent(Justify::SpaceBetween).alignItems(Align::Center), [&] {
                Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                    Tag({ .text = L"DeepSeek Native Agent", .type = 0 });
                    Tag({ .text = L"Workspace-Write", .type = 1 });
                });
                Button(ButtonProps{
                    .label = submitMode.get() == ComposerSubmitMode::EnterToSend ? L"发送键: Enter" : L"发送键: Ctrl+Enter",
                    .type = ButtonType::Text,
                    .size = ControlSize::Sm,
                    .onClick = [submitMode] {
                        submitMode.set(submitMode.peek() == ComposerSubmitMode::EnterToSend
                                           ? ComposerSubmitMode::CtrlEnterToSend
                                           : ComposerSubmitMode::EnterToSend);
                    },
                });
            });
        };
        rp.attachments = [&] {
            if (atts.empty()) return;
            Row(Mod().gapSize(6.f).wrapItems(true), [&] {
                for (size_t i = 0; i < atts.size(); ++i) {
                    Tag({ .text = atts[i],
                          .type = 4,
                          .closable = true,
                          .onClose = [attachments, i] {
                              auto next = attachments.peek();
                              if (i < next.size()) next.erase(next.begin() + static_cast<ptrdiff_t>(i));
                              attachments.set(std::move(next));
                          } });
                }
            });
        };
        rp.footerLeft = [&] {
            Button(ButtonProps{
                .label = L"+ 添加附件",
                .type = ButtonType::Text,
                .size = ControlSize::Sm,
                .onClick = [attachments] {
                    auto next = attachments.peek();
                    next.push_back(L"context_" + std::to_wstring(next.size() + 1) + L".md");
                    attachments.set(std::move(next));
                },
            });
            Button(ButtonProps{
                .label = L"插入 @引用",
                .type = ButtonType::Text,
                .size = ControlSize::Sm,
                .onClick = [textState] { textState.set(textState.peek() + L" @src/core/shortcut.cpp "); },
            });
        };
        rp.footerRight = [&] {
            Button(ButtonProps{
                .label = L"发送指令",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [textState, eventLog] {
                    const std::wstring v = textState.peek();
                    if (!v.empty()) {
                        eventLog.set(L"已发送：" + v);
                        textState.set(L"");
                    }
                },
            });
        };

        RichComposer(rp, Mod().fillMaxWidth());
        StyledText(eventLog.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);
    });
}

// ============================================================
// 2. AI Agent — 一体化三栏 Agent Workbench（集成 DockSpace + Shimmer + Frontmatter + flashLine + Chord）
// ============================================================

void demoAgentWorkbench() {
    // 默认以静止就绪态进入，确保无操作时 0% CPU/GPU；点击按钮或按 Ctrl+K B 可随时演示扫光动画
    auto thinking = UseState<bool>(false);
    auto chordStatus = UseState<std::wstring>(L"全局和弦热键就绪：按 Ctrl+K 再按 B 切换思考态，按 Ctrl+K 再按 J 定位代码第 11 行");
    auto composerText = UseState<std::wstring>(L"请检查 @src/dock/model.cpp 的 keepMounted 保活逻辑");

#if !defined(EL_NO_EDITOR)
    auto editorCtrl = UseMemo<std::shared_ptr<CodeEditorController>>(1, [] {
        return CodeEditorController::create();
    });
#else
    struct StubEditorCtrl {
        void flashLine(size_t, int, int, bool) const {}
    };
    auto editorCtrl = std::make_shared<StubEditorCtrl>();
#endif
    auto termModel = UseMemo<std::shared_ptr<terminal::TerminalModel>>(2, [] {
        terminal::TerminalOptions opt;
        opt.cols = 80;
        opt.rows = 18;
        auto m = std::make_shared<terminal::TerminalModel>(opt);
        const char* banner =
            "\x1b[1;36melcpp-agent@workstation\x1b[0m:\x1b[1;34m~/elcpp\x1b[0m$ cmake --build build/win-x64-release\r\n"
            "\x1b[32m[100%] Built target el_dock, el_spreadsheet, el_pdf, el_demo\x1b[0m\r\n"
            "\x1b[33m> keepMounted active: 切标签、分栏或浮出本终端均不会丢失输出历史\x1b[0m\r\n"
            "$ ";
        m->write(banner);
        m->flushAllSync();
        return m;
    });
    auto pdfDoc = UseMemo<std::shared_ptr<pdf::PdfDocument>>(3, [] {
        return pdf::PdfDocument::createDemoDocument(L"elcpp Native Agent Architecture");
    });
    auto workbook = UseMemo<std::shared_ptr<spreadsheet::Workbook>>(4, [] { return buildDemoWorkbook(); });

    auto dockModel = UseMemo<std::shared_ptr<dock::DockModel>>(5, [] {
        auto dm = std::make_shared<dock::DockModel>();
        dock::TabId tCode = dm->openContent(L"code", L"agent_core.cpp", L"agent_core.cpp", L"file-code", true, true);
        dm->openContent(L"pdf", L"spec", L"架构规范.pdf", L"file-text", true, true);
        dm->openContent(L"sheet", L"bench", L"基准数据.csv", L"table", true, true);
        dock::TabId tTerm = dm->openContent(L"term", L"build", L"构建终端", L"terminal", true, true);
        if (auto p = dm->ownerPaneOf(tCode); p.valid()) {
            dm->splitPaneWithTab(p, Orientation::Vertical, tTerm, true);
            dm->activateTab(tCode);
        }
        return dm;
    });

    // 注册两个双键和弦全局快捷键（卸载时自动注销）
    UseEffectCleanup(101, [thinking, chordStatus, editorCtrl, dockModel] {
        if (ShortcutManager* sm = shortcutsOrNull()) {
            sm->upsertBinding(ShortcutBinding{
                .commandId = "demo.agent.toggleThinking",
                .chord = { KeyStroke{ 'K', true, false, false }, KeyStroke{ 'B', false, false, false } },
                .priority = ShortcutPriority::CaptureGlobal,
                .onTrigger = [thinking, chordStatus] {
                    const bool next = !thinking.peek();
                    thinking.set(next);
                    chordStatus.set(next ? L"和弦 Ctrl+K B 触发：已开启 TextShimmer 思考扫光"
                                         : L"和弦 Ctrl+K B 触发：已关闭 TextShimmer（0% 空闲 CPU）");
                },
            });
            sm->upsertBinding(ShortcutBinding{
                .commandId = "demo.agent.flashLine11",
                .chord = { KeyStroke{ 'K', true, false, false }, KeyStroke{ 'J', false, false, false } },
                .priority = ShortcutPriority::CaptureGlobal,
                .onTrigger = [editorCtrl, dockModel, chordStatus] {
                    dockModel->openContent(L"code", L"agent_core.cpp", L"agent_core.cpp", L"file-code", true, true);
                    editorCtrl->flashLine(11, 600, 1400, true);
                    chordStatus.set(L"和弦 Ctrl+K J 触发：已聚焦代码窗格并闪光高亮第 11 行");
                },
            });
        }
        return [] {
            if (ShortcutManager* sm = shortcutsOrNull()) {
                sm->removeBinding("demo.agent.toggleThinking");
                sm->removeBinding("demo.agent.flashLine11");
            }
        };
    });

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        // 顶部状态联动栏
        Row(Mod().fillMaxWidth().justifyContent(Justify::SpaceBetween).alignItems(Align::Center).gapSize(8.f), [&] {
            Row(Mod().gapSize(10.f).alignItems(Align::Center), [&] {
                TextShimmer(TextShimmerProps{
                    .text = thinking.get() ? L"✦ DeepSeek Agent 正在分析代码库与工具输出…" : L"✓ Agent 已就绪（静止态 0% CPU）",
                    .active = thinking.get(),
                });
            });
            Row(Mod().gapSize(6.f), [&] {
                Button(ButtonProps{
                    .label = thinking.get() ? L"暂停思考动画" : L"开启思考动画",
                    .size = ControlSize::Sm,
                    .onClick = [thinking] { thinking.set(!thinking.peek()); },
                });
                Button(ButtonProps{
                    .label = L"定位第 11 行 (flashLine)",
                    .type = ButtonType::Primary,
                    .size = ControlSize::Sm,
                    .onClick = [editorCtrl, dockModel] {
                        dockModel->openContent(L"code", L"agent_core.cpp", L"agent_core.cpp", L"file-code", true, true);
                        editorCtrl->flashLine(11, 600, 1400, true);
                    },
                });
                Button(ButtonProps{
                    .label = L"向终端写入日志",
                    .size = ControlSize::Sm,
                    .onClick = [termModel] {
                        termModel->write("\x1b[32m[agent] verified dock keepMounted + flashLine OK\x1b[0m\r\n$ ");
                        termModel->flushAllSync();
                        requestRedraw();
                    },
                });
            });
        });

        StyledText(chordStatus.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);

        // 主体左右分栏：左侧对话流（Markdown Frontmatter + RichComposer），右侧 DockSpace 工作区
        Row(Mod().fillMaxWidth().fixedHeight(520.f).gapSize(10.f), [&] {
            // 左侧：Agent 对话 + 富输入框
            Column(Mod().fixedWidth(330.f).fillMaxHeight().padding(10.f).gapSize(8.f)
                       .background(Tok::color(Tk::kColorBgCard))
                       .border(Tok::color(Tk::kColorBorderBase), 1.f)
                       .radius(Tok::number(Tk::kRadiusMd)),
                   [&] {
                       Scroll(ScrollProps{ .showBar = true }, Mod().growWeight(1.f).fillMaxWidth(), [&] {
                           Markdown(MarkdownProps{
                               .markdown = kSampleFrontmatterMd,
                               .enableFrontmatter = true,
                           });
                       });
                       RichComposer(RichComposerProps{
                           .value = composerText.get(),
                           .placeholder = L"继续向 Agent 提问…",
                           .minLines = 2,
                           .maxLines = 4,
                           .onChange = [composerText](const std::wstring& v) { composerText.set(v); },
                           .onSend = [composerText, termModel] {
                               const std::wstring v = composerText.peek();
                               if (!v.empty()) {
                                   termModel->write("\x1b[36m[user prompt dispatched]\x1b[0m\r\n$ ");
                                   termModel->flushAllSync();
                                   composerText.set(L"");
                               }
                           },
                           .footerRight = [&] {
                               Button(ButtonProps{
                                   .label = L"执行",
                                   .type = ButtonType::Primary,
                                   .size = ControlSize::Sm,
                                   .onClick = [composerText, termModel] {
                                       if (!composerText.peek().empty()) {
                                           termModel->write("\x1b[36m[agent task queued]\x1b[0m\r\n$ ");
                                           termModel->flushAllSync();
                                           composerText.set(L"");
                                       }
                                   },
                               });
                           },
                       });
                   });

            // 右侧：DockSpace 递归分栏工作区（承载 CodeEditor / PdfViewer / Spreadsheet / Terminal）
            DockSpace(
                DockSpaceProps{
                    .model = dockModel,
                    .renderTab = [editorCtrl, termModel, pdfDoc, workbook](const dock::DockTab& tab, bool /*active*/) {
                        if (tab.kind == L"code") {
#if !defined(EL_NO_EDITOR)
                            CodeEditor(CodeEditorProps{ .initialValue = kSampleCodeSnippet,
                                                        .language = L"cpp",
                                                        .controller = editorCtrl },
                                       Mod().fillMaxSize());
#else
                            Box(Mod().fillMaxSize().padding(16.f), [] {
                                Text(L"el_editor 已裁剪 (EL_ENABLE_EDITOR=OFF)");
                            });
#endif
                        } else if (tab.kind == L"pdf") {
                            PdfViewer(PdfViewerProps{ .document = pdfDoc, .initialZoom = 0.72f }, Mod().fillMaxSize());
                        } else if (tab.kind == L"sheet") {
                            SpreadsheetView(SpreadsheetViewProps{ .workbook = workbook }, Mod().fillMaxSize());
                        } else if (tab.kind == L"term") {
                            Terminal(TerminalProps{ .model = termModel, .readOnly = true }, Mod().fillMaxSize());
                        } else {
                            Box(Mod().fillMaxSize().padding(16.f), [&] {
                                StyledText(L"自定义标签页：" + tab.title, makeFont(Tk::kFontSizeSm, 500),
                                           Tk::kColorTextSecondary);
                            });
                        }
                    },
                    .onAddTab = [dockModel](dock::PaneId) {
                        static int seq = 1;
                        dockModel->openContent(L"note", std::to_wstring(seq), L"笔记 #" + std::to_wstring(seq),
                                               L"file-text", true, true);
                        ++seq;
                    },
                },
                Mod().growWeight(1.f).fillMaxHeight().radius(Tok::number(Tk::kRadiusMd))
                    .border(Tok::color(Tk::kColorBorderBase), 1.f));
        });
    });
}

// ============================================================
// 3. 导航 — DockSpace 独立演示
// ============================================================

void demoDockSpaceStandalone() {
    auto dm = UseMemo<std::shared_ptr<dock::DockModel>>(1, [] {
        auto m = std::make_shared<dock::DockModel>();
        dock::TabId t1 = m->openContent(L"pane", L"counter-a", L"保活计数器 A", L"cpu", true, true);
        dock::TabId t2 = m->openContent(L"pane", L"counter-b", L"保活计数器 B", L"layers", true, true);
        m->openContent(L"pane", L"notes", L"拖拽说明", L"book-open", true, true);
        if (auto p = m->ownerPaneOf(t1); p.valid()) {
            m->splitPaneWithTab(p, Orientation::Horizontal, t2, true);
        }
        return m;
    });

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = L"+ 新增保活标签",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [dm] {
                    static int idx = 1;
                    dm->openContent(L"pane", L"extra-" + std::to_wstring(idx), L"面板 #" + std::to_wstring(idx),
                                    L"package", true, true);
                    ++idx;
                },
            });
            Button(ButtonProps{
                .label = L"撤销布局 (Undo)",
                .size = ControlSize::Sm,
                .disabled = !dm->canUndo(),
                .onClick = [dm] { dm->undo(); },
            });
            Button(ButtonProps{
                .label = L"重做布局 (Redo)",
                .size = ControlSize::Sm,
                .disabled = !dm->canRedo(),
                .onClick = [dm] { dm->redo(); },
            });
            StyledText(L"提示：拖拽任意标签到窗格四边可分栏，拖出边界或点「浮出」可浮窗，计数器状态 100% 保留。",
                       makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);
        });

        DockSpace(
            DockSpaceProps{
                .model = dm,
                .renderTab = [](const dock::DockTab& tab, bool /*active*/) {
                    auto count = UseState<int>(0);
                    Column(Mod().fillMaxSize().padding(16.f).gapSize(10.f), [&] {
                        StyledText(tab.title, makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
                        StyledText(L"当前组件内部 UseState 计数：" + std::to_wstring(count.get()) +
                                       L"（切标签 / 分栏 / 浮出 / 停靠回主区均不归零！）",
                                   makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);
                        Row(Mod().gapSize(8.f), [&] {
                            Button(ButtonProps{
                                .label = L"+1 验证状态保活",
                                .type = ButtonType::Primary,
                                .size = ControlSize::Sm,
                                .onClick = [count] { count.set(count.peek() + 1); },
                            });
                            Button(ButtonProps{
                                .label = L"归零",
                                .size = ControlSize::Sm,
                                .onClick = [count] { count.set(0); },
                            });
                        });
                    });
                },
            },
            Mod().fillMaxWidth().fixedHeight(340.f).border(Tok::color(Tk::kColorBorderBase), 1.f)
                .radius(Tok::number(Tk::kRadiusMd)));
    });
}

// ============================================================
// 4. 表单 — KeybindingRecorder 快捷键录制与冲突检测
// ============================================================

void demoShortcutRecorder() {
    auto cmdPalette = UseState<KeyChord>(KeyChord{ KeyStroke{ 'P', true, true, false }, {} });
    auto splitChord = UseState<KeyChord>(KeyChord{ KeyStroke{ 'K', true, false, false },
                                                   KeyStroke{ 'S', false, false, false } });
    auto lastAction = UseState<std::wstring>(L"点击上方录制框并按下任意组合键或双键和弦（如 Ctrl+K 然后 S）");

    const bool conflict = cmdPalette.get().valid() && cmdPalette.get() == splitChord.get();

    Column(Mod().fillMaxWidth().gapSize(12.f), [&] {
        Row(Mod().gapSize(16.f).alignItems(Align::Center), [&] {
            StyledText(L"命令面板（单键绑定）：", makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary,
                       Mod().fixedWidth(160.f));
            KeybindingRecorder(KeybindingRecorderProps{
                .value = cmdPalette.get(),
                .allowChord = true,
                .conflictText = conflict ? L"与「分栏快捷键」存在绑定冲突！" : L"",
                .onChange = [cmdPalette, lastAction](const KeyChord& c) {
                    cmdPalette.set(c);
                    lastAction.set(L"已更新「命令面板」为：" + (c.valid() ? ShortcutManager::formatChord(c) : L"(空)"));
                },
            });
        });
        Row(Mod().gapSize(16.f).alignItems(Align::Center), [&] {
            StyledText(L"分栏切换（双键和弦）：", makeFont(Tk::kFontSizeSm, 500), Tk::kColorTextPrimary,
                       Mod().fixedWidth(160.f));
            KeybindingRecorder(KeybindingRecorderProps{
                .value = splitChord.get(),
                .allowChord = true,
                .conflictText = conflict ? L"与「命令面板」存在绑定冲突！" : L"",
                .onChange = [splitChord, lastAction](const KeyChord& c) {
                    splitChord.set(c);
                    lastAction.set(L"已更新「分栏切换」为：" + (c.valid() ? ShortcutManager::formatChord(c) : L"(空)"));
                },
            });
        });
        StyledText(lastAction.get(), makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);
    });
}

// ============================================================
// 5. 文档 — PdfViewer 异步多页阅读器
// ============================================================

void demoPdfViewer() {
    auto doc = UseMemo<std::shared_ptr<pdf::PdfDocument>>(1, [] {
        return pdf::PdfDocument::createDemoDocument(L"elcpp Native PDF Engine Spec");
    });
    PdfViewer(PdfViewerProps{ .document = doc, .initialZoom = 0.85f }, Mod().fillMaxWidth().fixedHeight(460.f));
}

// ============================================================
// 6. 文档 — SpreadsheetView 二维虚拟电子表格
// ============================================================

void demoSpreadsheetView() {
    auto wb = UseMemo<std::shared_ptr<spreadsheet::Workbook>>(1, [] { return buildDemoWorkbook(); });
    SpreadsheetView(SpreadsheetViewProps{ .workbook = wb }, Mod().fillMaxWidth().fixedHeight(400.f));
}

// ============================================================
// 7. 基础 — 静态 SVG 矢量文档 + 内联交互缩放平移 + ImageStore 预算监控
// ============================================================

void demoSvgAndInteractiveImage() {
    ImageStoreStats st{};
    if (ImageStore* store = imagesOrNull()) st = store->stats();

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().gapSize(8.f).alignItems(Align::Center), [&] {
            Tag({ .text = L"静态 SVG 零依赖矢量引擎", .type = 0 });
            Tag({ .text = L"ImageStore: " + std::to_wstring(st.bytesInUse / 1024u) + L" KB / " +
                              std::to_wstring(st.budget / (1024u * 1024u)) + L" MB",
                  .type = 4 });
            StyledText(L"滚轮缩放 · 左键拖拽平移 · 双击复位 100%", makeFont(Tk::kFontSizeXs, 400),
                       Tk::kColorTextSecondary);
        });
        Image(ImageProps{
                  .fit = ImageFit::Contain,
                  .svgContent = kDemoSvgArchitecture,
                  .interactive = true,
              },
              Mod().fillMaxWidth().fixedHeight(250.f).radius(10.f).border(Tok::color(Tk::kColorBorderBase), 1.f));
    });
}

// ============================================================
// 8. 其它 — NativeWebView 完整交互、JS 双向通信、缩放、焦点与 Airspace 避让
// ============================================================

const std::wstring& demoWebViewHtml() {
    static const std::wstring kHtml =
        L"<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'/>"
        L"<title>elcpp NativeWebView 交互演示</title>"
        L"<style>"
        L"body{margin:0;padding:16px 20px;font-family:'Segoe UI','Microsoft YaHei',sans-serif;"
        L"background:#f8fafc;color:#1e293b;line-height:1.6;}"
        L".card{background:#fff;border:1px solid #e2e8f0;border-radius:10px;padding:14px 16px;margin-bottom:12px;}"
        L"h3{margin:0 0 6px;font-size:16px;color:#0f172a;}"
        L"p{margin:0 0 10px;font-size:13px;color:#475569;}"
        L".row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;}"
        L"button,select{padding:6px 12px;border-radius:6px;border:1px solid #cbd5e1;background:#fff;"
        L"color:#0f172a;font-size:13px;cursor:pointer;}"
        L"button.primary{background:#2563eb;color:#fff;border-color:#2563eb;}"
        L"button.primary:hover{background:#1d4ed8;}"
        L"#log{margin-top:10px;padding:8px 10px;border-radius:6px;background:#f1f5f9;"
        L"font-family:Consolas,monospace;font-size:12px;color:#334155;min-height:22px;}"
        L"</style></head><body>"
        L"<div class='card'><h3>NativeWebView 双向通信与原生控件验证</h3>"
        L"<p>支持可编辑地址栏、滚动裁剪、父窗移动同步、焦点回收、evalJs 返回值与 Airspace 快照避让。</p>"
        L"<div class='row'>"
        L"<button class='primary' id='sendBtn'>向 C++ 发送 WebMessage</button>"
        L"<select id='sel'><option>原生下拉选项 A（拖动父窗验证跟随）</option>"
        L"<option>原生下拉选项 B</option><option>原生下拉选项 C</option></select>"
        L"</div><div id='log'>等待来自宿主的消息…</div></div>"
        L"<script>"
        L"let n=0;"
        L"const log=document.getElementById('log');"
        L"document.getElementById('sendBtn').onclick=()=>{"
        L"  n++;const payload={type:'web-ping',count:n,selected:document.getElementById('sel').value};"
        L"  if(window.chrome&&window.chrome.webview){window.chrome.webview.postMessage(payload);}"
        L"  log.textContent='已发送到 C++: '+JSON.stringify(payload);"
        L"};"
        L"if(window.chrome&&window.chrome.webview){"
        L"  window.chrome.webview.addEventListener('message',e=>{"
        L"    log.textContent='收到 C++ 消息: '+JSON.stringify(e.data);"
        L"  });"
        L"}"
        L"</script></body></html>";
    return kHtml;
}

void demoNativeWebView() {
    auto ctrl = UseMemo<std::shared_ptr<WebViewController>>(1, [] { return WebViewController::create(); });
    auto modalOpen = UseState<bool>(false);
    auto overlayCardOpen = UseState<bool>(false);
    auto roundedClip = UseState<bool>(true);
    auto scrollThru = UseState<bool>(false);
    auto occludedState = UseState<bool>(false);
    auto devToolsOn = UseState<bool>(true);
    auto zoomPct = UseState<int>(100);
    auto readyText = UseState<std::wstring>(L"初始化中…");
    auto pageTitle = UseState<std::wstring>(L"-");
    auto lastMsg = UseState<std::wstring>(L"暂无消息");
    auto lastEval = UseState<std::wstring>(L"-");
    auto focusProbe = UseState<std::wstring>(L"");
    auto msgSeq = UseState<int>(0);

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center).wrapItems(true), [&] {
            Button(ButtonProps{
                .label = L"内联交互页",
                .size = ControlSize::Sm,
                .onClick = [ctrl] { ctrl->setHtml(demoWebViewHtml()); },
            });
            Button(ButtonProps{
                .label = L"加载 example.com",
                .size = ControlSize::Sm,
                .onClick = [ctrl] { ctrl->navigate(L"https://example.com"); },
            });
            Button(ButtonProps{
                .label = L"C++ → 网页发消息",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [ctrl, msgSeq] {
                    const int next = msgSeq.peek() + 1;
                    msgSeq.set(next);
                    ctrl->postMessage(L"{\"from\":\"elcpp\",\"seq\":" + std::to_wstring(next) +
                                      L",\"text\":\"Hello from Native C++\"}");
                },
            });
            Button(ButtonProps{
                .label = L"evalJs 读标题",
                .size = ControlSize::Sm,
                .onClick = [ctrl, lastEval] {
                    ctrl->evalJs(L"document.title", [lastEval](const std::wstring& res) { lastEval.set(res); });
                },
            });
            Button(ButtonProps{
                .label = L"缩放 " + std::to_wstring(zoomPct.get()) + L"%",
                .size = ControlSize::Sm,
                .onClick = [ctrl, zoomPct] {
                    const int cur = zoomPct.peek();
                    const int next = (cur == 100) ? 125 : (cur == 125 ? 75 : 100);
                    zoomPct.set(next);
                    ctrl->setZoomFactor(static_cast<double>(next) / 100.0);
                },
            });
            Button(ButtonProps{
                .label = devToolsOn.get() ? L"关闭 DevTools" : L"开启 DevTools",
                .size = ControlSize::Sm,
                .onClick = [devToolsOn] { devToolsOn.set(!devToolsOn.peek()); },
            });
            Button(ButtonProps{
                .label = overlayCardOpen.get() ? L"收起半透明叠加面板" : L"半透明面板叠在活网页上",
                .type = overlayCardOpen.get() ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [overlayCardOpen] { overlayCardOpen.set(!overlayCardOpen.peek()); },
            });
            Button(ButtonProps{
                .label = roundedClip.get() ? L"圆角裁剪: 18px" : L"圆角裁剪: 0px",
                .size = ControlSize::Sm,
                .onClick = [roundedClip] { roundedClip.set(!roundedClip.peek()); },
            });
            Button(ButtonProps{
                .label = scrollThru.get() ? L"滚轮: 穿透外层 Scroll" : L"滚轮: 滚动网页内部",
                .size = ControlSize::Sm,
                .onClick = [scrollThru] { scrollThru.set(!scrollThru.peek()); },
            });
            Button(ButtonProps{
                .label = L"模态对话框叠加",
                .type = ButtonType::Warning,
                .size = ControlSize::Sm,
                .onClick = [modalOpen] { modalOpen.set(true); },
            });
        });

        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Tag({ .text = L"后端: " + readyText.get(), .type = ctrl->isAvailable() ? 1 : 2 });
            Tag({ .text = ctrl->isCompositionMode() ? L"宿主: DComp 无 Airspace 合成"
                                                    : L"宿主: HWND 兼容模式",
                  .type = ctrl->isCompositionMode() ? 1 : 0 });
            Tag({ .text = occludedState.get() ? L"Airspace: 快照避让" : L"Airspace: 实时显示",
                  .type = occludedState.get() ? 2 : 1 });
            Input(InputProps{
                      .value = focusProbe.get(),
                      .placeholder = L"焦点穿梭测试框（Tab / 点击验证）",
                      .onChange = [focusProbe](std::wstring v) { focusProbe.set(std::move(v)); },
                      .size = ControlSize::Sm,
                  },
                  Mod().growWeight(1.f));
        });

        StyledText(L"标题: " + pageTitle.get() + L"  |  evalJs: " + lastEval.get() + L"  |  最近消息: " + lastMsg.get(),
                   makeFont(Tk::kFontSizeXs, 400), Tk::kColorTextSecondary);

        Stack(Mod().fillMaxWidth().fixedHeight(340.f), [&] {
            NativeWebView(
                NativeWebViewProps{
                    .html = demoWebViewHtml(),
                    .controller = ctrl,
                    .showToolbar = true,
                    .editableAddressBar = true,
                    .devTools = devToolsOn.get(),
                    .zoomFactor = static_cast<double>(zoomPct.get()) / 100.0,
                    .airspaceAutoHide = true,
                    .composition = true,
                    .cornerRadius = roundedClip.get() ? 18.f : 0.f,
                    .scrollToContainer = scrollThru.get(),
                    .onTitleChanged = [pageTitle](const std::wstring& t) { pageTitle.set(t.empty() ? L"-" : t); },
                    .onNavigationFailed = [lastMsg](const std::wstring& u, int, const std::wstring& err) {
                        lastMsg.set(L"[导航失败] " + err + L" (" + u + L")");
                    },
                    .onMessage = [lastMsg](const std::wstring& json) { lastMsg.set(json); },
                    .onReady = [ctrl, readyText](bool ready, const std::wstring& status) {
                        readyText.set(ready ? ctrl->backendName() : status);
                    },
                    .onAirspaceChange = [occludedState](bool occ) { occludedState.set(occ); },
                },
                Mod().fillMaxSize().radius(roundedClip.get() ? 18.f : 0.f));

            if (overlayCardOpen.get()) {
                // 直接叠加在活 WebView2 上方的半透明下拉面板（零闪烁、灰度抗锯齿保护、不穿透鼠标）
                Box(Mod().padding(20.f, 56.f, 20.f, 20.f).alignItems(Align::Start), [&] {
                    Column(Mod().fixedWidth(300.f).padding(14.f).gapSize(8.f).radius(12.f)
                               .background(Tok::color(Tk::kColorBgCard).withAlpha(0.86f))
                               .border(Tok::color(Tk::kColorPrimary).withAlpha(0.65f), 1.f),
                           [&] {
                               StyledText(L"无 Airspace 半透明叠加层",
                                          makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                               StyledText(L"直接合成在活 WebView2 视觉之上：挖洞区文字自动切换灰度抗锯齿，外侧保持 ClearType，点击不穿透网页。",
                                          makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                               Row(Mod().gapSize(6.f), [&] {
                                   Button(ButtonProps{
                                       .label = L"向网页发送测试消息",
                                       .type = ButtonType::Primary,
                                       .size = ControlSize::Sm,
                                       .onClick = [ctrl, msgSeq] {
                                           const int next = msgSeq.peek() + 1;
                                           msgSeq.set(next);
                                           ctrl->postMessage(L"{\"from\":\"Overlay\",\"seq\":" +
                                                             std::to_wstring(next) + L"}");
                                       },
                                   });
                                   Button(ButtonProps{
                                       .label = L"收起",
                                       .size = ControlSize::Sm,
                                       .onClick = [overlayCardOpen] { overlayCardOpen.set(false); },
                                   });
                               });
                           });
                });
            }
        });

        Dialog(
            DialogProps{
                .title = L"覆盖层叠加验证",
                .width = 420.f,
                .onClose = [modalOpen] { modalOpen.set(false); },
            },
            [&] {
                StyledText(ctrl->isCompositionMode()
                               ? L"当前处于 DComp 无 Airspace 合成模式：本模态对话框直接叠加在活 WebView2 上方，无需隐藏网页或退回静态截图。"
                               : L"当前处于 HWND 兼容模式：帧末同步已自动捕获快照占位并隐藏原生子窗口，关闭后自动恢复。",
                           makeFont(Tk::kFontSizeSm, 400), Tk::kColorTextRegular);
            },
            modalOpen.get(),
            [&] {
                Button(ButtonProps{
                    .label = L"关闭对话框",
                    .type = ButtonType::Primary,
                    .onClick = [modalOpen] { modalOpen.set(false); },
                });
            });
    });
}

// ---- 示例数组与 API 声明 ----

const Example kRichComposerExamples[] = {
    { "多模态 AI 对话输入组合框",
      "集成顶部模式槽、可删除附件条、无边框 Mention (@ / 原子胶囊 + 补全弹层)、Enter/Ctrl+Enter 切换、文件拖放与图片粘贴。",
      demoRichComposerBasic,
      R"cpp(RichComposer(RichComposerProps{
    .value = text,
    .submitMode = ComposerSubmitMode::EnterToSend,
    .suggestions = &items,
    .onChange = ..., .onSend = ..., .onPasteImage = ..., .onDropFiles = ...,
});)cpp" },
};

const Example kWorkbenchExamples[] = {
    { "三栏原生 AI Agent 工作台集成沙箱",
      "左侧 Markdown Frontmatter + TextShimmer 思考扫光 + RichComposer；右侧 DockSpace 承载 CodeEditor (flashLine) / PdfViewer / SpreadsheetView / Terminal，全量 keepMounted 与双键和弦热键 (Ctrl+K B / Ctrl+K J) 联调。",
      demoAgentWorkbench,
      R"cpp(DockSpace(DockSpaceProps{
    .model = dockModel,
    .renderTab = [&](const dock::DockTab& tab, bool active) { /* 稳定 Key 保活 */ }
});)cpp" },
};

const Example kDockExamples[] = {
    { "递归分栏、拖拽停靠、浮窗与 keepMounted 状态保活",
      "演示拖拽标签四边分栏、浮出与停靠回主区、Undo/Redo 布局快照，以及组件 UseState 跨分栏/浮窗 100% 零丢失。",
      demoDockSpaceStandalone,
      R"cpp(auto model = std::make_shared<dock::DockModel>();
model->openContent(L"code:main.cpp", L"main.cpp", L"file-code", true);
DockSpace(DockSpaceProps{ .model = model, .renderTab = ... });)cpp" },
};

const Example kShortcutExamples[] = {
    { "快捷键录制与双键和弦冲突检测",
      "录制态自动调用 ShortcutManager::setRecording(true) 屏蔽全局热键，支持 Ctrl+K S 双键和弦、Escape 取消与冲突标红。",
      demoShortcutRecorder,
      R"cpp(KeybindingRecorder(KeybindingRecorderProps{
    .value = chord, .allowChord = true, .conflictText = err, .onChange = ...
});)cpp" },
};

const Example kPdfExamples[] = {
    { "多页异步光栅 PDF 阅读器",
      "后台单工作线程异步光栅化 + 16M 像素硬封顶 + LRU 纹理缓存 + Ctrl+滚轮缩放 + 拖选文本 Ctrl+C 复制；放入 pdfium.dll / libpdfium.so 即可无缝启用完整 PDFium。",
      demoPdfViewer,
      R"cpp(auto doc = pdf::PdfDocument::openFile(L"spec.pdf");
PdfViewer(PdfViewerProps{ .document = doc, .initialZoom = 1.0f });)cpp" },
};

const Example kSheetExamples[] = {
    { "冻结行列、合并单元格与 20,000 行虚拟电子表格",
      "支持冻结顶行/左列、合并单元格、顶部公式栏、多工作表切换、键盘导航与选区 Ctrl+C 导出 Excel 兼容 TSV。",
      demoSpreadsheetView,
      R"cpp(auto wb = std::make_shared<spreadsheet::Workbook>();
spreadsheet::Workbook::loadCsvFile(L"data.csv", wb.get());
SpreadsheetView(SpreadsheetViewProps{ .workbook = wb });)cpp" },
};

const Example kSvgImageExamples[] = {
    { "零依赖静态 SVG 矢量文档与内联交互缩放平移",
      "直接将 <svg> 解析为 Path 经三后端 Canvas 原生矢量绘制（高 DPI 锐利无锯齿），同时开启 interactive 滚轮缩放与拖拽平移。",
      demoSvgAndInteractiveImage,
      R"cpp(Image(ImageProps{
    .fit = ImageFit::Contain,
    .svgContent = svgXml,
    .interactive = true,
});)cpp" },
};

const Example kWebViewExamples[] = {
    { "NativeWebView 完整交互与 Airspace 自动避让",
      "Windows 接入 Edge WebView2（支持可编辑地址栏、滚动裁剪、父窗移动同步、焦点回收、evalJs/postMessage 双向通信、缩放、DevTools 与快照避让）；Linux 保留安全占位模式。",
      demoNativeWebView,
      R"cpp(auto ctrl = WebViewController::create();
NativeWebView(NativeWebViewProps{
    .html = htmlContent,
    .controller = ctrl,
    .editableAddressBar = true,
    .devTools = true,
    .airspaceAutoHide = true,
    .onMessage = [&](const std::wstring& json) { ... },
});
ctrl->evalJs(L"document.title", [&](const std::wstring& title) { ... });
ctrl->postMessage(L"{\"from\":\"elcpp\"}");)cpp" },
};

}  // namespace

void RegisterAiAgent(std::vector<DocSection>* out) {
    // AI Agent 分类
    out->push_back(DocSection{
        .id = "rich-composer",
        .group = "智能体",
        .title = "富输入组合框",
        .desc = "专为 AI 对话与多模态任务打造的一体化输入框：附件条、@ / 胶囊补全、拖放文件与粘贴图片。",
        .examples = kRichComposerExamples,
        .exampleCount = std::size(kRichComposerExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "agent-workbench",
        .group = "智能体",
        .title = "智能体工作台",
        .desc = "端到端集成沙箱：DockSpace + RichComposer + TextShimmer + Frontmatter + flashLine + 双键和弦快捷键。",
        .examples = kWorkbenchExamples,
        .exampleCount = std::size(kWorkbenchExamples),
        .status = "新增",
    });

    // 通用组件分类（保持正交归位）
    out->push_back(DocSection{
        .id = "dock-space",
        .group = "导航",
        .title = "分栏停靠工作区",
        .desc = "递归分栏树、拖拽四边停靠预览、浮窗拖动缩放、Undo/Redo 与 keepMounted 状态保活。",
        .examples = kDockExamples,
        .exampleCount = std::size(kDockExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "shortcut-recorder",
        .group = "表单",
        .title = "快捷键录制器",
        .desc = "联动内核 ShortcutManager，支持捕获/冒泡分层、双键和弦录制、超时落定与冲突警示。",
        .examples = kShortcutExamples,
        .exampleCount = std::size(kShortcutExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "pdf-viewer",
        .group = "文档",
        .title = "便携文档阅读器",
        .desc = "运行时动态加载 PDFium + 内置矢量回退后端，后台单工作线程异步光栅与文本拖选复制。",
        .examples = kPdfExamples,
        .exampleCount = std::size(kPdfExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "spreadsheet",
        .group = "文档",
        .title = "电子表格",
        .desc = "十万级单元格二维虚拟网格、RFC 4180 CSV/TSV 解析、冻结行列、合并单元格与 TSV 复制。",
        .examples = kSheetExamples,
        .exampleCount = std::size(kSheetExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "svg-image",
        .group = "基础",
        .title = "矢量图像",
        .desc = "零外部依赖静态 SVG 矢量绘制、多帧 GIF 播放、内联滚轮缩放平移与 ImageStore 预算观测。",
        .examples = kSvgImageExamples,
        .exampleCount = std::size(kSvgImageExamples),
        .status = "新增",
    });
    out->push_back(DocSection{
        .id = "webview",
        .group = "其它",
        .title = "原生网页视图",
        .desc = "运行时动态探测 WebView2 / WebKitGTK，联动 hasActiveOverlayIntersecting() 实现 Airspace 避让。",
        .examples = kWebViewExamples,
        .exampleCount = std::size(kWebViewExamples),
        .status = "新增",
    });
}

}  // namespace showcase
