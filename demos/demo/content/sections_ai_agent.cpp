// AI Agent 专题与核心新组件展示页：
// 1) AI Agent 分类：RichComposer 富输入组合框 / Agent Workbench 三栏一体化工作台（DockSpace + TextShimmer + Frontmatter + flashLine + Chord 快捷键）
// 2) 通用组件分类：DockSpace（导航）/ KeybindingRecorder（表单）/ PdfViewer（文档）/ SpreadsheetView（文档）/ SVG & 交互图像（基础）/ NativeWebView & Airspace（其它）
#include "content/catalog.h"
#include "content/demo_support.h"
#include "el/core/shortcut.h"
#include "el/dock/model.h"
#include "el/gfx/image.h"
#include "el/pdf/document.h"
#if !defined(EL_NO_SPREADSHEET)
#include "el/spreadsheet/workbook.h"
#endif
#include "el/widgets/code_editor.h"
#include "el/widgets/display.h"
#include "el/widgets/dock_space.h"
#include "el/widgets/image.h"
#include "el/widgets/markdown.h"
#include "el/widgets/pdf_viewer.h"
#include "el/widgets/rich_composer.h"
#include "el/widgets/shortcut_recorder.h"
#if !defined(EL_NO_SPREADSHEET)
#include "el/widgets/spreadsheet.h"
#endif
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
#if !defined(EL_NO_SPREADSHEET)
    auto workbook = UseMemo<std::shared_ptr<spreadsheet::Workbook>>(4, [] { return buildSpreadsheetDemoWorkbook(); });
#else
    const int workbook = 0;
#endif

    auto dockModel = UseMemo<std::shared_ptr<dock::DockModel>>(5, [] {
        auto dm = std::make_shared<dock::DockModel>();
        dock::TabId tCode = dm->openContent(L"code", L"agent_core.cpp", L"agent_core.cpp", L"file-code", true, true);
        dm->openContent(L"pdf", L"spec", L"架构规范.pdf", L"file-text", true, true);
        dm->openContent(L"sheet", L"bench", L"季度报表.xlsx", L"table", true, true);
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
#if !defined(EL_NO_SPREADSHEET)
                            SpreadsheetView(SpreadsheetViewProps{ .workbook = workbook }, Mod().fillMaxSize());
#else
                            (void)workbook;
                            Box(Mod().fillMaxSize().padding(16.f), [] {
                                Text(L"el_spreadsheet 已裁剪 (EL_ENABLE_SPREADSHEET=OFF)");
                            });
#endif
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
// 6. 基础 — 静态 SVG 矢量文档 + 内联交互缩放平移 + ImageStore 预算监控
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
// 8. 其它 — NativeWebView 交互沙箱、GPU 虚拟视口、双向通信与无 Airspace 合成
// ============================================================

std::wstring buildWebViewSandboxHtml(bool dark) {
    const wchar_t* themeAttr = dark ? L"dark" : L"light";
    return std::wstring(
        L"<!doctype html><html lang='zh-CN' data-theme='") + themeAttr + L"'><head><meta charset='utf-8'/>"
        L"<title>elcpp NativeWebView 交互沙箱</title><style>"
        L":root{color-scheme:light;--bg:#f4f7fb;--card:#ffffff;--card2:#f1f5f9;--bd:#e2e8f0;--fg:#0f172a;--sub:#475569;--acc:#2563eb;--acc2:#1d4ed8;}"
        L"html[data-theme='dark']{color-scheme:dark;--bg:#0e121b;--card:#151b28;--card2:#1b2334;--bd:#263147;--fg:#e2e8f0;--sub:#94a3b8;--acc:#3b82f6;--acc2:#2563eb;}"
        L"*{box-sizing:border-box;}"
        L"body{margin:0;padding:18px 20px 28px;font-family:'Segoe UI','Microsoft YaHei',sans-serif;background:var(--bg);color:var(--fg);line-height:1.55;}"
        L".hero{display:flex;justify-content:space-between;align-items:center;gap:12px;flex-wrap:wrap;margin-bottom:14px;}"
        L".title{font-size:16px;font-weight:700;margin:0;display:flex;align-items:center;gap:8px;}"
        L".dot{width:8px;height:8px;border-radius:50%;background:#10b981;box-shadow:0 0 0 3px rgba(16,185,129,.22);}"
        L".meta{font-family:Consolas,monospace;font-size:12px;color:var(--sub);background:var(--card);border:1px solid var(--bd);padding:4px 10px;border-radius:999px;}"
        L".stats{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:10px;margin-bottom:14px;}"
        L".stat{background:var(--card);border:1px solid var(--bd);border-radius:10px;padding:10px 12px;}"
        L".stat .k{font-size:11px;color:var(--sub);margin-bottom:2px;}"
        L".stat .v{font-size:18px;font-weight:700;font-family:Consolas,monospace;color:var(--acc);}"
        L".card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px 16px;margin-bottom:12px;}"
        L".card h4{margin:0 0 6px;font-size:13.5px;}"
        L".desc{margin:0 0 12px;font-size:12.5px;color:var(--sub);}"
        L".row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;}"
        L"button,select,input{padding:6px 12px;border-radius:7px;border:1px solid var(--bd);background:var(--card2);color:var(--fg);font-size:12.5px;outline:none;}"
        L"button{cursor:pointer;font-weight:500;transition:opacity .15s,transform .1s;}"
        L"button:active{transform:scale(.98);}"
        L"button.primary{background:var(--acc);border-color:var(--acc);color:#fff;}"
        L"button.primary:hover{background:var(--acc2);}"
        L".swatch{width:20px;height:20px;border-radius:50%;padding:0;border:2px solid transparent;}"
        L".swatch.on{border-color:var(--fg);}"
        L".log{margin-top:10px;padding:10px 12px;border-radius:8px;background:var(--card2);border:1px solid var(--bd);font-family:Consolas,monospace;font-size:12px;color:var(--sub);max-height:110px;overflow:auto;}"
        L".log div{padding:2px 0;border-bottom:1px dashed rgba(148,163,184,.18);}"
        L".log div:last-child{border-bottom:none;}"
        L".pill{display:inline-block;padding:1px 6px;border-radius:4px;font-size:11px;margin-right:6px;background:rgba(59,130,246,.16);color:var(--acc);}"
        L".scroll-zone{display:grid;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));gap:10px;}"
        L".mini{background:var(--card2);border:1px solid var(--bd);border-radius:9px;padding:10px 12px;font-size:12px;color:var(--sub);}"
        L".mini b{display:block;color:var(--fg);margin-bottom:3px;}"
        L"</style></head><body>"
        L"<div class='hero'><h3 class='title'><span class='dot'></span>NativeWebView 实时交互沙箱</h3>"
        L"<span class='meta' id='vp'>--</span></div>"
        L"<div class='stats'>"
        L"<div class='stat'><div class='k'>JS → C++ 发送</div><div class='v' id='tx'>0</div></div>"
        L"<div class='stat'><div class='k'>C++ → JS 接收</div><div class='v' id='rx'>0</div></div>"
        L"<div class='stat'><div class='k'>当前强调色</div><div class='v' id='accentName'>Blue</div></div>"
        L"</div>"
        L"<div class='card'><h4>双向消息与原生控件验证</h4>"
        L"<p class='desc'>点击按钮通过 window.chrome.webview.postMessage 与 C++ 实时通信，同时验证原生 &lt;select&gt; 弹层定位与 Tab 焦点穿梭。</p>"
        L"<div class='row'>"
        L"<button class='primary' id='sendBtn'>向 C++ 发送消息</button>"
        L"<select id='sel'><option>方案 A · DComp 无 Airspace 合成</option><option>方案 B · GPU 虚拟视口缩放</option><option>方案 C · 焦点与快捷键协同</option></select>"
        L"<button class='swatch on' data-c='#3b82f6' data-n='Blue' style='background:#3b82f6' title='蓝色'></button>"
        L"<button class='swatch' data-c='#10b981' data-n='Emerald' style='background:#10b981' title='翠绿'></button>"
        L"<button class='swatch' data-c='#8b5cf6' data-n='Violet' style='background:#8b5cf6' title='紫罗兰'></button>"
        L"<button class='swatch' data-c='#f59e0b' data-n='Amber' style='background:#f59e0b' title='琥珀'></button>"
        L"</div><div class='log' id='log'><div><span class='pill'>READY</span>已就绪，点击上方按钮或从 C++ 控制栏发送消息…</div></div></div>"
        L"<div class='card'><h4>内部滚轮与滚动穿透测试区</h4>"
        L"<p class='desc'>向下滚动本页以验证滚轮在网页内部平滑滚动；开启上方「滚轮穿透」后滚轮将直接驱动外层页面。</p>"
        L"<div class='scroll-zone'>"
        L"<div class='mini'><b>零 Airspace 叠层</b>上方开启「半透明叠层」或「模态弹窗」，原生 UI 直接合成于活网页之上。</div>"
        L"<div class='mini'><b>GPU 虚拟视口</b>切换「平板 768 / 手机 390」观察上方视口读数与响应式栅格实时重排。</div>"
        L"<div class='mini'><b>双端焦点协同</b>按 Tab 可在网页输入框与下方 C++ 焦点穿梭框之间无缝切换。</div>"
        L"</div></div>"
        L"<script>"
        L"let tx=0,rx=0;const log=document.getElementById('log');"
        L"function appendLog(tag,text){const d=document.createElement('div');d.innerHTML='<span class=\"pill\">'+tag+'</span>'+text;log.prepend(d);while(log.children.length>12)log.lastChild.remove();}"
        L"function syncVp(){document.getElementById('vp').textContent=window.innerWidth+'×'+window.innerHeight+' · DPR '+window.devicePixelRatio.toFixed(2);}"
        L"window.addEventListener('resize',syncVp);syncVp();"
        L"window.__setElcppTheme=(isDark)=>{document.documentElement.setAttribute('data-theme',isDark?'dark':'light');};"
        L"function send(payload){tx++;document.getElementById('tx').textContent=tx;"
        L"if(window.chrome&&window.chrome.webview){window.chrome.webview.postMessage(payload);}"
        L"appendLog('JS→C++',JSON.stringify(payload));}"
        L"document.getElementById('sendBtn').onclick=()=>send({type:'web-ping',seq:tx+1,option:document.getElementById('sel').value,vp:window.innerWidth+'x'+window.innerHeight});"
        L"document.querySelectorAll('.swatch').forEach(b=>b.onclick=()=>{"
        L"document.querySelectorAll('.swatch').forEach(x=>x.classList.remove('on'));b.classList.add('on');"
        L"document.documentElement.style.setProperty('--acc',b.dataset.c);document.documentElement.style.setProperty('--acc2',b.dataset.c);"
        L"document.getElementById('accentName').textContent=b.dataset.n;send({type:'accent',color:b.dataset.n});});"
        L"if(window.chrome&&window.chrome.webview){window.chrome.webview.addEventListener('message',e=>{"
        L"rx++;document.getElementById('rx').textContent=rx;appendLog('C++→JS',typeof e.data==='string'?e.data:JSON.stringify(e.data));});}"
        L"</script></body></html>";
}

std::wstring buildWebViewResponsiveHtml(bool dark) {
    const wchar_t* themeAttr = dark ? L"dark" : L"light";
    return std::wstring(
        L"<!doctype html><html lang='zh-CN' data-theme='") + themeAttr + L"'><head><meta charset='utf-8'/>"
        L"<title>响应式设备预览看板</title><style>"
        L":root{color-scheme:light;--bg:#f8fafc;--card:#fff;--bd:#e2e8f0;--fg:#0f172a;--sub:#64748b;--acc:#2563eb;}"
        L"html[data-theme='dark']{color-scheme:dark;--bg:#0d111a;--card:#141a26;--bd:#232e43;--fg:#e2e8f0;--sub:#94a3b8;--acc:#38bdf8;}"
        L"*{box-sizing:border-box;}body{margin:0;padding:18px;font-family:'Segoe UI','Microsoft YaHei',sans-serif;background:var(--bg);color:var(--fg);}"
        L".bar{display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:14px;}"
        L".badge{padding:4px 10px;border-radius:999px;font-size:12px;font-weight:600;background:rgba(56,189,248,.16);color:var(--acc);}"
        L".grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:12px;margin-bottom:14px;}"
        L"@media(max-width:780px){.grid{grid-template-columns:repeat(2,minmax(0,1fr));}}"
        L"@media(max-width:480px){.grid{grid-template-columns:1fr;}}"
        L".kpi{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px;}"
        L".kpi .l{font-size:12px;color:var(--sub);}.kpi .n{font-size:22px;font-weight:700;margin-top:4px;font-family:Consolas,monospace;}"
        L".chart{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px;}"
        L"svg{width:100%;height:130px;display:block;}"
        L"</style></head><body>"
        L"<div class='bar'><div><strong style='font-size:16px;'>GPU 虚拟视口响应式看板</strong>"
        L"<div style='font-size:12px;color:var(--sub);'>切换「自适应 / 平板 768 / 手机 390」实时触发 CSS Media Query</div></div>"
        L"<span class='badge' id='bp'>Desktop</span></div>"
        L"<div class='grid'>"
        L"<div class='kpi'><div class='l'>首屏合成帧率</div><div class='n' style='color:#10b981'>120 FPS</div></div>"
        L"<div class='kpi'><div class='l'>逻辑 CSS 视口</div><div class='n' id='sz'>--</div></div>"
        L"<div class='kpi'><div class='l'>合成模式</div><div class='n' style='color:var(--acc)'>DComp</div></div>"
        L"</div>"
        L"<div class='chart'><div style='font-size:12.5px;color:var(--sub);margin-bottom:8px;'>实时矢量趋势（WebView2 硬件光栅）</div>"
        L"<svg viewBox='0 0 400 110' preserveAspectRatio='none'>"
        L"<defs><linearGradient id='g' x1='0' y1='0' x2='0' y2='1'><stop offset='0%' stop-color='#38bdf8' stop-opacity='.38'/><stop offset='100%' stop-color='#38bdf8' stop-opacity='0'/></linearGradient></defs>"
        L"<path d='M0,88 C45,82 70,54 115,60 C165,66 195,28 245,34 C295,40 330,18 400,14 L400,110 L0,110 Z' fill='url(#g)'/>"
        L"<path d='M0,88 C45,82 70,54 115,60 C165,66 195,28 245,34 C295,40 330,18 400,14' fill='none' stroke='#38bdf8' stroke-width='3' stroke-linecap='round'/>"
        L"</svg></div>"
        L"<script>"
        L"window.__setElcppTheme=(d)=>document.documentElement.setAttribute('data-theme',d?'dark':'light');"
        L"function upd(){const w=window.innerWidth,h=window.innerHeight;document.getElementById('sz').textContent=w+'×'+h;"
        L"document.getElementById('bp').textContent=w<=480?'Mobile (<=480px)':(w<=780?'Tablet (<=780px)':'Desktop (>780px)');}"
        L"window.addEventListener('resize',upd);upd();"
        L"</script></body></html>";
}

void demoNativeWebView() {
    const bool isDark = Theme::current().dark();
    auto ctrl = UseMemo<std::shared_ptr<WebViewController>>(1, [] { return WebViewController::create(); });
    auto pagePreset = UseState<int>(0);      // 0: 交互沙箱 / 1: 响应式看板 / 2: example.com
    auto viewportPreset = UseState<int>(0);  // 0: 自适应 / 1: 平板 768x1024 / 2: 手机 390x844
    auto zoomPct = UseState<int>(100);
    auto roundedClip = UseState<bool>(true);
    auto scrollThru = UseState<bool>(false);
    auto overlayCardOpen = UseState<bool>(false);
    auto modalOpen = UseState<bool>(false);
    auto occludedState = UseState<bool>(false);
    auto readyText = UseState<std::wstring>(L"初始化中…");
    auto pageTitle = UseState<std::wstring>(L"elcpp NativeWebView 交互沙箱");
    auto lastMsg = UseState<std::wstring>(L"暂无消息");
    auto lastEval = UseState<std::wstring>(L"-");
    auto customPayload = UseState<std::wstring>(L"Hello from elcpp C++");
    auto focusProbe = UseState<std::wstring>(L"");
    auto msgSeq = UseState<int>(0);

    // 切换亮/暗主题时实时通知内联网页同步样式，避免无谓重载闪烁
    UseEffect(static_cast<uint64_t>(isDark ? 2u : 1u), [ctrl, isDark] {
        ctrl->evalJs(isDark ? L"window.__setElcppTheme && window.__setElcppTheme(true)"
                            : L"window.__setElcppTheme && window.__setElcppTheme(false)");
    });

    WebViewVirtualViewport vp{};
    if (viewportPreset.get() == 1) {
        vp.width = 768;
        vp.height = 1024;
    } else if (viewportPreset.get() == 2) {
        vp.width = 390;
        vp.height = 844;
    }

    static const std::vector<SegmentedOption> kPageOpts = {
        { L"0", L"交互沙箱" },
        { L"1", L"响应式看板" },
        { L"2", L"example.com" },
    };
    static const std::vector<SegmentedOption> kViewportOpts = {
        { L"0", L"自适应" },
        { L"1", L"平板 768" },
        { L"2", L"手机 390" },
    };
    static const std::vector<SegmentedOption> kZoomOpts = {
        { L"75", L"75%" },
        { L"100", L"100%" },
        { L"125", L"125%" },
    };

    const std::wstring& initialHtml = UseMemo<std::wstring>(2, [isDark] { return buildWebViewSandboxHtml(isDark); });
    const float cornerRad = roundedClip.get() ? 14.f : 0.f;

    Column(Mod().fillMaxWidth().gapSize(12.f), [&] {
        // 1. 顶部场景切换与运行时状态条
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
            Segmented({ .value = std::to_wstring(pagePreset.get()),
                        .options = &kPageOpts,
                        .size = ControlSize::Sm,
                        .onChange = [ctrl, pagePreset, isDark](std::wstring v) {
                            const int idx = (v == L"1") ? 1 : (v == L"2" ? 2 : 0);
                            pagePreset.set(idx);
                            if (idx == 0) ctrl->setHtml(buildWebViewSandboxHtml(isDark));
                            else if (idx == 1) ctrl->setHtml(buildWebViewResponsiveHtml(isDark));
                            else ctrl->navigate(L"https://example.com");
                        } });
            Box(Mod().growWeight(1.f));
            Tag({ .text = readyText.get(), .type = ctrl->isAvailable() ? 1 : 2 });
            Tag({ .text = ctrl->isCompositionMode() ? L"DComp 无 Airspace" : L"HWND 兼容",
                  .type = ctrl->isCompositionMode() ? 1 : 0 });
            if (occludedState.get()) {
                Tag({ .text = L"快照避让中", .type = 2 });
            }
        });

        // 2. 视口仿真、缩放与叠加特性控制栏
        Row(Mod().fillMaxWidth().padding(10.f, 8.f).gapSize(10.f).alignItems(Align::Center).wrapItems(true)
                 .radius(8.f).background(Tok::color(Tk::kColorBgPage))
                 .border(Tok::color(Tk::kColorBorderLight), 1.f),
            [&] {
                Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                    StyledText(L"视口", makeFont(Tk::kFontSizeXs, 500), Tk::kColorTextSecondary);
                    Segmented({ .value = std::to_wstring(viewportPreset.get()),
                                .options = &kViewportOpts,
                                .size = ControlSize::Sm,
                                .onChange = [viewportPreset](std::wstring v) {
                                    viewportPreset.set(v == L"1" ? 1 : (v == L"2" ? 2 : 0));
                                } });
                });
                Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
                    StyledText(L"缩放", makeFont(Tk::kFontSizeXs, 500), Tk::kColorTextSecondary);
                    Segmented({ .value = std::to_wstring(zoomPct.get()),
                                .options = &kZoomOpts,
                                .size = ControlSize::Sm,
                                .onChange = [ctrl, zoomPct](std::wstring v) {
                                    const int next = (v == L"75") ? 75 : (v == L"125" ? 125 : 100);
                                    zoomPct.set(next);
                                    ctrl->setZoomFactor(static_cast<double>(next) / 100.0);
                                } });
                });
                Box(Mod().growWeight(1.f));
                Button(ButtonProps{
                    .label = roundedClip.get() ? L"圆角 14px" : L"直角 0px",
                    .size = ControlSize::Sm,
                    .onClick = [roundedClip] { roundedClip.set(!roundedClip.peek()); },
                });
                Button(ButtonProps{
                    .label = scrollThru.get() ? L"滚轮: 穿透外层" : L"滚轮: 网页内部",
                    .size = ControlSize::Sm,
                    .onClick = [scrollThru] { scrollThru.set(!scrollThru.peek()); },
                });
                Button(ButtonProps{
                    .label = overlayCardOpen.get() ? L"收起叠层" : L"半透明叠层",
                    .type = overlayCardOpen.get() ? ButtonType::Primary : ButtonType::Default,
                    .size = ControlSize::Sm,
                    .onClick = [overlayCardOpen] { overlayCardOpen.set(!overlayCardOpen.peek()); },
                });
                Button(ButtonProps{
                    .label = L"模态弹窗",
                    .size = ControlSize::Sm,
                    .onClick = [modalOpen] { modalOpen.set(true); },
                });
            });

        // 3. 浏览器主舞台（460px 充裕可视高度；不给外层传 radius+clipContent 避免离屏层吞掉 DComp 挖洞）
        Stack(Mod().fillMaxWidth().fixedHeight(460.f), [&] {
            NativeWebView(
                NativeWebViewProps{
                    .html = initialHtml,
                    .controller = ctrl,
                    .showToolbar = true,
                    .editableAddressBar = true,
                    .devTools = true,
                    .zoomFactor = static_cast<double>(zoomPct.get()) / 100.0,
                    .virtualViewport = vp,
                    .airspaceAutoHide = true,
                    .composition = true,
                    .cornerRadius = cornerRad,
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
                Mod().fillMaxSize());

            if (overlayCardOpen.get()) {
                // 直接合成于活 WebView2 视觉之上的半透明悬浮卡片（零闪烁、不穿透鼠标）
                Box(Mod().padding(20.f, 56.f, 20.f, 20.f).alignItems(Align::Start), [&] {
                    Column(Mod().fixedWidth(310.f).padding(14.f).gapSize(8.f).radius(12.f)
                               .background(Tok::color(Tk::kColorBgCard).withAlpha(0.90f))
                               .border(Tok::color(Tk::kColorPrimary).withAlpha(0.65f), 1.f),
                           [&] {
                               StyledText(L"DComp 无 Airspace 半透明叠层",
                                          makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                               StyledText(L"直接叠加在活网页上方：点击被本层正常拦截不穿透底层，网页仍保持实时响应与动画。",
                                          makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary, Mod(), Align::Start, 0);
                               Row(Mod().gapSize(6.f), [&] {
                                   Button(ButtonProps{
                                       .label = L"向网页发送测试消息",
                                       .type = ButtonType::Primary,
                                       .size = ControlSize::Sm,
                                       .onClick = [ctrl, msgSeq] {
                                           const int next = msgSeq.peek() + 1;
                                           msgSeq.set(next);
                                           ctrl->postMessage(L"{\"from\":\"Overlay\",\"seq\":" +
                                                             std::to_wstring(next) + L",\"note\":\"来自原生悬浮层\"}");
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

        // 4. C++ ↔ JS 双向通信与焦点穿梭调试面板
        Column(Mod().fillMaxWidth().padding(12.f, 10.f).gapSize(8.f).radius(8.f)
                    .background(Tok::color(Tk::kColorBgPage))
                    .border(Tok::color(Tk::kColorBorderLight), 1.f),
               [&] {
                   Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center).wrapItems(true), [&] {
                       Input(InputProps{
                                 .value = customPayload.get(),
                                 .placeholder = L"输入要发送到网页的消息内容…",
                                 .onChange = [customPayload](std::wstring v) { customPayload.set(std::move(v)); },
                                 .size = ControlSize::Sm,
                             },
                             Mod().growWeight(1.2f));
                       Button(ButtonProps{
                           .label = L"C++ → 网页发消息",
                           .type = ButtonType::Primary,
                           .size = ControlSize::Sm,
                           .onClick = [ctrl, msgSeq, customPayload] {
                               const int next = msgSeq.peek() + 1;
                               msgSeq.set(next);
                               std::wstring text = customPayload.peek();
                               if (text.empty()) text = L"Ping from elcpp";
                               std::wstring escaped;
                               for (wchar_t ch : text) {
                                   if (ch == L'\\' || ch == L'"') escaped.push_back(L'\\');
                                   escaped.push_back(ch);
                               }
                               ctrl->postMessage(L"{\"from\":\"elcpp\",\"seq\":" + std::to_wstring(next) +
                                                 L",\"text\":\"" + escaped + L"\"}");
                           },
                       });
                       Button(ButtonProps{
                           .label = L"evalJs 读视口",
                           .size = ControlSize::Sm,
                           .onClick = [ctrl, lastEval] {
                               ctrl->evalJs(L"document.title + ' (' + window.innerWidth + 'x' + window.innerHeight + ')'",
                                            [lastEval](const std::wstring& res) { lastEval.set(res); });
                           },
                       });
                       Input(InputProps{
                                 .value = focusProbe.get(),
                                 .placeholder = L"焦点穿梭框 (Tab)",
                                 .onChange = [focusProbe](std::wstring v) { focusProbe.set(std::move(v)); },
                                 .size = ControlSize::Sm,
                             },
                             Mod().fixedWidth(170.f));
                   });
                   Row(Mod().fillMaxWidth().gapSize(14.f).alignItems(Align::Center).wrapItems(true), [&] {
                       StyledText(L"标题: " + pageTitle.get(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                       StyledText(L"evalJs: " + lastEval.get(), makeMono(11.5f), Tk::kColorTextSecondary);
                       StyledText(L"最近消息: " + lastMsg.get(), makeMono(11.5f), Tk::kColorPrimary,
                                  Mod().growWeight(1.f));
                   });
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
                           makeFont(Tk::kFontSizeSm, 400), Tk::kColorTextRegular, Mod(), Align::Start, 0);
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

const ApiRow kWebViewProps[] = {
    { "url", "wstring_view", "\"\"", "目标导航 URL（html 为空且变化时自动导航）" },
    { "html", "wstring_view", "\"\"", "内联 HTML 字符串（非空时优先于 url 渲染）" },
    { "controller", "shared_ptr<WebViewController>", "nullptr", "外部持久化控制器（evalJs / postMessage / CDP / 离线保活）" },
    { "showToolbar", "bool", "true", "是否显示内建前进/后退/刷新与地址栏" },
    { "editableAddressBar", "bool", "true", "地址栏是否支持编辑 URL 并回车导航" },
    { "devTools", "bool", "false", "是否允许开发者工具并在工具栏显示入口" },
    { "zoomFactor", "double", "1.0", "页面缩放系数（0.25 ~ 5.0）" },
    { "virtualViewport", "WebViewVirtualViewport", "{0, 0}", "GPU 虚拟视口仿真尺寸（如 768×1024 平板 / 390×844 手机）" },
    { "composition", "bool", "true", "硬件 D2D 下优先启用 DirectComposition 无 Airspace 合成宿主" },
    { "cornerRadius", "float", "0", "活网页裁剪圆角半径（DIP）" },
    { "scrollToContainer", "bool", "false", "true 时滚轮穿透给外层 Scroll 容器" },
    { "airspaceAutoHide", "bool", "true", "HWND 兼容模式下浮层遮挡时自动快照避让" },
};

const ApiRow kWebViewEvents[] = {
    { "onReady", "void(bool, const wstring&)", "-", "底层 WebView2 宿主初始化就绪或回退状态通知" },
    { "onUrlChanged", "void(const wstring&)", "-", "当前页面 URL 变更回调" },
    { "onTitleChanged", "void(const wstring&)", "-", "当前页面标题变更回调" },
    { "onMessage", "void(const wstring&)", "-", "接收网页 window.chrome.webview.postMessage 发送的 JSON" },
    { "onNavigationFailed", "void(const wstring&, int, const wstring&)", "-", "页面导航失败错误回调" },
    { "onAirspaceChange", "void(bool)", "-", "HWND 模式下进入/退出快照避让态通知" },
};

const Example kWebViewExamples[] = {
    { "NativeWebView 交互沙箱、虚拟视口与无 Airspace 合成",
      "集成内联主题同步沙箱、响应式设备仿真（平板/手机 GPU 缩放）、双向 JS↔C++ 消息调试、可编辑地址栏、DevTools 与半透明原生叠层验证。",
      demoNativeWebView,
      R"cpp(auto ctrl = WebViewController::create();
NativeWebView(NativeWebViewProps{
    .html = htmlContent,
    .controller = ctrl,
    .showToolbar = true,
    .editableAddressBar = true,
    .devTools = true,
    .virtualViewport = { .width = 390, .height = 844 },
    .composition = true,
    .cornerRadius = 14.f,
    .onMessage = [&](const std::wstring& json) { ... },
});
ctrl->evalJs(L"document.title", [&](const std::wstring& title) { ... });
ctrl->postMessage(L"{\"from\":\"elcpp\",\"text\":\"Hello\"}");)cpp" },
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
        .desc = "Windows 接入 Edge WebView2（DirectComposition 无 Airspace 合成、GPU 虚拟视口仿真与 JS↔C++ 双向通信）。",
        .examples = kWebViewExamples,
        .exampleCount = std::size(kWebViewExamples),
        .props = kWebViewProps,
        .propCount = std::size(kWebViewProps),
        .events = kWebViewEvents,
        .eventCount = std::size(kWebViewEvents),
        .status = "新增",
    });
}

}  // namespace showcase
