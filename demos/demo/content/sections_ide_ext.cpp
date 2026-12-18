// 组件规范 · IDE 深度交互扩展套件：
// 1) RichText 行内富文本（多色 ANSI / 圆角高亮胶囊 / 超链接与键盘聚焦 / 文本选择复制 / 折行与省略）；
// 2) Tree 过滤命中子串高亮、节点自定义前景色与键盘导航/激活；
// 3) Table 行拖拽重排（insertBeforeRow 语义）与键盘行导航；
// 4) CodeEditor 意图/快速修复灯泡（零抖动槽位）与 CodeEditableDiffView 多动作 Hunk 按钮；
// 5) WorkspaceDock 独立 OS 工具窗（ToolMode::Window）与 WorkspaceToolHeader 复用标题栏。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace showcase {
namespace {

// ---------------- 示例 1：RichText 行内富文本 ----------------

void demoRichTextShowcase() {
    auto clickedLink = UseState<std::wstring>(L"拖选文本 Ctrl+C 复制；Tab 聚焦链接后 Enter 激活");
    const bool dark = Theme::current().dark();
    const Color metaFg = dark ? Color(0xFF94A3B8u) : Color(0xFF64748Bu);
    const Color symFg = dark ? Color(0xFFFDE68Au) : Color(0xFFB45309u);
    const Color symBg = dark ? Color(0x38F59E0Bu) : Color(0x30F59E0Bu);
    const Color hitFg = dark ? Color(0xFF93C5FDu) : Color(0xFF1D4ED8u);
    const Color hitBg = dark ? Color(0x363B82F6u) : Color(0x283B82F6u);
    const Color linkFg = dark ? Color(0xFF38BDF8u) : Color(0xFF0284C7u);
    const Color okFg = dark ? Color(0xFF4ADE80u) : Color(0xFF15803Du);

    const std::vector<RichSpan> logLine1 = {
        { L"[15:24:08] ", metaFg },
        { L"ERROR", Color(0xFFFEF2F2u), Color(0xFFDC2626u), true },
        { L"  unresolved symbol ", Color(0u) },
        { L"CodeEditorProps", symFg, symBg, true },
        { L" at " },
        { L"src/widgets/code_editor.cpp:382", linkFg, Color(0u), false, false, false,
          L"src/widgets/code_editor.cpp:382" },
    };
    const std::vector<RichSpan> logLine2 = {
        { L"[15:24:09] ", metaFg },
        { L"PASS ", Color(0xFFDCFCE7u), Color(0xFF16A34Au), true },
        { L"  matched " },
        { L"RichText", hitFg, hitBg, true },
        { L" layout cache hit in " },
        { L"0.02 ms", okFg, Color(0u), true },
        { L" · see " },
        { L"include/el/widgets/rich_text.h:14", linkFg, Color(0u), false, true, false,
          L"include/el/widgets/rich_text.h:14" },
    };
    const std::vector<RichSpan> ellipsisLine = {
        { L"单行省略验证：", dark ? Color(0xFFF59E0Bu) : Color(0xFFB45309u), Color(0u), true },
        { L"这是一个超长行内富文本片段，用于演示 wrap=false 且 ellipsis=true 时自动在容器右边界优雅截断并补齐省略号，避免挤爆表格或工具窗行高。" },
    };
    auto skillSpan = [&](const wchar_t* text, const wchar_t* key) {
        RichSpan s;
        s.text = text;
        s.fg = linkFg;
        s.mono = true;
        s.weight = 500;
        s.linkKey = key;
        return s;
    };
    const std::vector<RichSpan> skillLine = {
        { L"技能引用：" },
        skillSpan(L"/reverse-skill-router", L"reverse-skill-router"),
        { L" 可再次出现 " },
        skillSpan(L"/reverse-skill-router", L"reverse-skill-router"),
        { L"，/unknown-skill 保持普通文本。" },
    };

    FontSpec mono = Tok::font(Tk::kFontBase);
    mono.size = 12.5f;

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Column(Mod().fillMaxWidth().padding(10.f).gapSize(6.f)
                    .background(Tok::color(Tk::kColorBgPage))
                    .border(Tok::color(Tk::kColorBorderBase), 1.f)
                    .radius(Tok::number(Tk::kRadiusMd)),
               [&] {
                   RichText(RichTextProps{
                       .spans = &logLine1,
                       .fontSpec = &mono,
                       .wrap = true,
                       .selectable = true,
                       .onLinkClick = [clickedLink](std::wstring_view key) mutable {
                           clickedLink.set(L"已跳转链接 -> " + std::wstring(key));
                       },
                   }, Mod().fillMaxWidth());

                   RichText(RichTextProps{
                       .spans = &logLine2,
                       .fontSpec = &mono,
                       .wrap = true,
                       .selectable = true,
                       .onLinkClick = [clickedLink](std::wstring_view key) mutable {
                           clickedLink.set(L"已跳转链接 -> " + std::wstring(key));
                       },
                   }, Mod().fillMaxWidth());

                   RichText(RichTextProps{
                       .spans = &skillLine,
                       .fontSpec = &mono,
                       .wrap = true,
                       .selectable = true,
                       .onLinkClick = [clickedLink](std::wstring_view key) mutable {
                           clickedLink.set(L"已触发技能 -> " + std::wstring(key));
                       },
                   }, Mod().fillMaxWidth());

                   Box(Mod().fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderLighter)));

                   RichText(RichTextProps{
                       .spans = &ellipsisLine,
                       .fontSpec = &mono,
                       .wrap = false,
                       .ellipsis = true,
                   }, Mod().fixedWidth(460.f));
               });

        StyledText(clickedLink.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
    });
}

// ---------------- 示例 2：Tree 过滤高亮/标签色/键盘激活 + Table 行拖拽重排/键盘导航 ----------------

void demoTreeFilterAndTableReorder() {
    auto filterText = UseState<std::wstring>(L"code");
    auto treeMsg = UseState<std::wstring>(L"支持 Up/Down/Left/Right/Enter 导航，当前过滤高亮 \"code\"");

    static const std::vector<TreeNode> kTreeData = {
        { L"src", L"src", L"folder", {
            { L"src/widgets", L"widgets", L"folder", {
                { L"w/code_editor", L"code_editor.cpp", L"file-code", {}, false, true, false, false,
                  L"M", Color(0xFF60A5FAu), Color(0xFF60A5FAu) },
                { L"w/code_diff", L"code_editable_diff.cpp", L"file-code", {}, false, true, false, false,
                  L"M", Color(0xFF60A5FAu), Color(0xFF60A5FAu) },
                { L"w/rich_text", L"rich_text.cpp", L"file-code", {}, false, true, false, false,
                  L"A", Color(0xFF4ADE80u), Color(0xFF4ADE80u) },
                { L"w/workspace_dock", L"workspace_dock.cpp", L"file-code", {}, false, true, false, false,
                  L"M", Color(0xFF60A5FAu), Color(0xFF60A5FAu) },
            } },
            { L"src/build", L"build_cache.tmp", L"file", {}, false, true, false, false,
              L"ignored", Color(0xFF94A3B8u), Color(0xFF94A3B8u) },
        } },
    };
    static const std::vector<std::wstring> kExp = { L"src", L"src/widgets" };

    struct StepItem {
        std::wstring id;
        std::wstring name;
        std::wstring stage;
    };
    auto steps = UseStateInit<std::vector<StepItem>>([] {
        return std::vector<StepItem>{
            { L"1", L"CMake Configure (win-x64)", L"Build" },
            { L"2", L"Compile el_widgets & el_sdk", L"Build" },
            { L"3", L"Run Performance Benchmarks", L"Verify" },
            { L"4", L"Capture D2DSoftware Screenshots", L"Verify" },
        };
    });
    auto selectedRow = UseState<int>(1);
    auto tableMsg = UseState<std::wstring>(L"按住行上下拖拽重排顺序，或聚焦后使用 Up/Down/Enter");

    static const std::vector<TableColumn> kCols = {
        { .title = L"#", .width = 40.f, .align = Align::Center },
        { .title = L"执行步骤（支持整行拖拽重排）", .grow = 1.f },
        { .title = L"阶段", .width = 80.f, .align = Align::Center },
    };

    Row(Mod().fillMaxWidth().gapSize(12.f), [&] {
        // 左栏：Tree 过滤高亮 + 节点色 + 键盘激活
        Column(Mod().growWeight(1.f).gapSize(6.f), [&] {
            Row(Mod().fillMaxWidth().gapSize(6.f).alignItems(Align::Center), [&] {
                Input(InputProps{
                    .value = filterText.get(),
                    .placeholder = L"输入过滤词高亮命中子串...",
                    .onChange = [filterText](std::wstring v) mutable { filterText.set(std::move(v)); },
                    .clearable = true,
                    .size = ControlSize::Sm,
                }, Mod().growWeight(1.f));
            });
            Box(Mod().fillMaxWidth().fixedHeight(175.f)
                     .background(Tok::color(Tk::kColorBgPage))
                     .border(Tok::color(Tk::kColorBorderBase), 1.f)
                     .radius(Tok::number(Tk::kRadiusMd))
                     .padding(4.f)
                     .clipContent(),
                [&] {
                    Tree(TreeProps{
                        .data = &kTreeData,
                        .defaultExpandedKeys = &kExp,
                        .indent = 16.f,
                        .highlightCurrent = true,
                        .filterText = filterText.get(),
                        .highlightFilterMatch = true,
                        .keyboardNavigation = true,
                        .onNodeActivate = [treeMsg](const TreeNode& n) mutable {
                            treeMsg.set(L"激活节点 (Enter/双击): " + n.label);
                        },
                    }, Mod().fillMaxSize());
                });
            StyledText(treeMsg.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        // 右栏：Table 行拖拽重排 + 键盘导航
        Column(Mod().growWeight(1.f).gapSize(6.f), [&] {
            const auto& curSteps = steps.get();
            Box(Mod().fillMaxWidth().fixedHeight(207.f)
                     .border(Tok::color(Tk::kColorBorderBase), 1.f)
                     .radius(Tok::number(Tk::kRadiusMd))
                     .clipContent(),
                [&] {
                    Table(TableProps{
                        .columns = &kCols,
                        .rowCount = curSteps.size(),
                        .cellText = [steps](size_t r, size_t c) -> std::wstring {
                            const auto& list = steps.peek();
                            if (r >= list.size()) return {};
                            if (c == 0) return std::to_wstring(r + 1);
                            if (c == 1) return list[r].name;
                            return list[r].stage;
                        },
                        .rowHeight = 32.f,
                        .striped = true,
                        .onRowClick = [selectedRow](size_t r) mutable { selectedRow.set(static_cast<int>(r)); },
                        .selectedRow = selectedRow.get(),
                        .rowDraggable = true,
                        .onRowReorder = [steps, selectedRow, tableMsg](size_t from, size_t insertBefore) mutable {
                            auto next = steps.peek();
                            if (from >= next.size() || insertBefore > next.size()) return;
                            auto item = next[from];
                            next.erase(next.begin() + static_cast<std::ptrdiff_t>(from));
                            const size_t dst = (insertBefore > from) ? (insertBefore - 1) : insertBefore;
                            next.insert(next.begin() + static_cast<std::ptrdiff_t>(dst), item);
                            steps.set(std::move(next));
                            selectedRow.set(static_cast<int>(dst));
                            tableMsg.set(L"已移动行 " + std::to_wstring(from + 1) + L" -> 位置 " +
                                         std::to_wstring(dst + 1));
                        },
                        .keyboardNavigation = true,
                        .onRowActivate = [steps, tableMsg](size_t r) mutable {
                            const auto& list = steps.peek();
                            if (r < list.size()) tableMsg.set(L"Enter 激活行: " + list[r].name);
                        },
                    }, Mod().fillMaxSize());
                });
            StyledText(tableMsg.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
    });
}

// ---------------- 示例 3：CodeEditor 意图灯泡 + CodeEditableDiffView 多动作 Hunk 按钮 ----------------

void demoCodeBulbAndMultiHunkDiff() {
#if !defined(EL_NO_EDITOR)
    auto bulbIsQuickFix = UseState<bool>(true);
    auto bulbLine = UseState<size_t>(4);
    auto actionMsg = UseState<std::wstring>(L"点击左侧行号旁的灯泡图标，或在下方 Diff 中间栏点击 Stage(+) / Revert(↩)");

    auto editorModel = UseStateInit<std::shared_ptr<editor::EditorModel>>([] {
        editor::EditorConfig cfg;
        cfg.language = "cpp";
        auto m = std::make_shared<editor::EditorModel>(
            "int computeLatency(const std::vector<int>& samples) {\n"
            "    int total = 0;\n"
            "    for (int v : samples) total += v;\n"
            "    return total / samples.size();  // Quick Fix: guard empty()\n"
            "}\n",
            cfg);
        m->setDiagnostics({
            editor::Diagnostic{ 122, 144, editor::Diagnostic::Severity::Error,
                                "Possible division by zero when samples.empty()", "clang-tidy" },
        });
        return m;
    });

    auto rightDiffModel = UseStateInit<std::shared_ptr<editor::EditorModel>>([] {
        editor::EditorConfig cfg;
        cfg.language = "cpp";
        return std::make_shared<editor::EditorModel>(
            "struct BuildConfig {\n"
            "    int jobs = 16;\n"
            "    bool ltcg = true;\n"
            "    bool verbose = true;\n"
            "};\n",
            cfg);
    });

    static const std::wstring kLeftDiff =
        L"struct BuildConfig {\n"
        L"    int jobs = 8;\n"
        L"    bool ltcg = false;\n"
        L"};\n";

    static const std::vector<GutterMarker> kMarkers = {
        { .line = 4, .color = Color(0xFFEF4444u), .tooltip = L"断点：Line 4" },
    };
    static const std::vector<DiffHunkButton> kHunkBtns = {
        { .key = L"stage", .iconName = L"plus", .tooltip = L"暂存此变更块 (Stage Hunk)" },
        { .key = L"revert", .iconName = L"undo-2", .tooltip = L"还原此变更块 (Revert Hunk)" },
    };

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = bulbIsQuickFix.get() ? L"切换为意图黄灯泡" : L"切换为修复红灯泡",
                .size = ControlSize::Sm,
                .onClick = [bulbIsQuickFix]() mutable { bulbIsQuickFix.set(!bulbIsQuickFix.peek()); },
            });
            Button(ButtonProps{
                .label = L"切换灯泡行 (2 / 4)",
                .size = ControlSize::Sm,
                .onClick = [bulbLine]() mutable { bulbLine.set(bulbLine.peek() == 4 ? 2 : 4); },
            });
            StyledText(actionMsg.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        CodeEditor(CodeEditorProps{
            .model = editorModel.get(),
            .language = L"cpp",
            .fontSize = 12.5f,
            .lineHeight = 20.f,
            .showFoldGutter = true,
            .lineDiffProvider = [](size_t ln) { return ln == 4 ? GutterDiffKind::Modified : GutterDiffKind::None; },
            .gutterMarkers = &kMarkers,
            .intentionBulb = IntentionBulb{
                .line = bulbLine.get(),
                .isQuickFix = bulbIsQuickFix.get(),
                .tooltip = bulbIsQuickFix.get() ? L"快速修复：添加 samples.empty() 判空保护 (Alt+Enter)"
                                                : L"意图操作：转换为 std::accumulate",
            },
            .onIntentionBulbClick = [actionMsg](size_t ln, Rect anchor) mutable {
                actionMsg.set(L"触发灯泡 Line " + std::to_wstring(ln) + L" (锚点 x=" +
                              std::to_wstring(static_cast<int>(anchor.x)) + L", y=" +
                              std::to_wstring(static_cast<int>(anchor.y)) + L")");
            },
        }, Mod().fillMaxWidth().fixedHeight(130.f));

        CodeEditableDiffView(CodeEditableDiffProps{
            .leftText = kLeftDiff,
            .rightModel = rightDiffModel.get(),
            .leftTitle = L"HEAD (Index)",
            .rightTitle = L"Working Tree (可编辑)",
            .language = L"cpp",
            .fontSize = 12.5f,
            .lineHeight = 20.f,
            .hunkButtons = &kHunkBtns,
            .onHunkButtonClick = [actionMsg](const DiffHunkActionEvent& ev, std::wstring_view key) mutable {
                actionMsg.set(L"Hunk #" + std::to_wstring(ev.hunkIndex + 1) + L" 执行动作: " +
                              std::wstring(key) + L" (右侧行 " + std::to_wstring(ev.rightStartLine) + L")");
            },
        }, Mod().fillMaxWidth().fixedHeight(175.f));
    });
#endif
}

// ---------------- 示例 4：WorkspaceDock 独立 OS 工具窗（ToolMode::Window）与 WorkspaceToolHeader ----------------

void demoWorkspaceDetachWindow() {
#if !defined(EL_NO_DOCK)
    auto wsState = UseStateInit<std::shared_ptr<dock::WorkspaceDockModel>>([] {
        auto ws = std::make_shared<dock::WorkspaceDockModel>();
        ws->registerTool({ L"console", L"Console", L"terminal", L"", dock::ToolAnchor::Bottom, dock::ToolSlot::Primary,
                           dock::ToolMode::DockedPinned, true, Rect{ 40.f, 24.f, 360.f, 210.f },
                           Rect{ 180.f, 140.f, 540.f, 340.f } });
        ws->registerTool({ L"problems", L"Problems", L"alert-circle", L"", dock::ToolAnchor::Left, dock::ToolSlot::Primary,
                           dock::ToolMode::DockedPinned, true, Rect{ 60.f, 36.f, 340.f, 210.f },
                           Rect{ 220.f, 180.f, 500.f, 340.f } });
        ws->setEdgeExtent(dock::ToolAnchor::Left, 216.f);
        ws->setEdgeExtent(dock::ToolAnchor::Bottom, 140.f);
        ws->editorArea().openContent(L"file", L"main.cpp", L"main.cpp", L"file-code", true, true);
        ws->editorArea().openContent(L"file", L"workspace.h", L"workspace.h", L"file-code", true, false);
        return ws;
    });
    auto ws = wsState.get();
    auto detachStatus = UseState<std::wstring>(L"点击工具窗齿轮菜单选“独立窗口”、点标题栏快捷按钮，或将左侧/底部条带按钮拖出工作区外分离");
    auto auxWindows = UseMemo<std::shared_ptr<std::unordered_map<std::wstring, Window*>>>(
        0, [] { return std::make_shared<std::unordered_map<std::wstring, Window*>>(); });

    // 主工作区与独立 OS 窗口共享同一套工具面板渲染逻辑，停靠/分离外观一致
    auto renderToolContent = [](const dock::ToolWindowItem& tool, bool detached) {
        Column(Mod().fillMaxSize().padding(12.f).gapSize(6.f), [&] {
            if (tool.id == L"problems") {
                StyledText(detached ? L"Problems · 独立 OS 工具窗（可拖标题栏移窗或双击最大化）"
                                    : L"Problems · 当前检测到 2 条诊断项",
                           makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                Text(TextProps{ .content = L"• [Warning] main.cpp:42 — 未使用的局部变量 tempCount",
                                .color = Tk::kColorWarning, .wrap = true });
                Text(TextProps{ .content = L"• [Info] workspace.h:18 — 工具窗已启用多播监听与独立窗口坐标持久化",
                                .color = Tk::kColorTextSecondary, .wrap = true });
            } else {
                StyledText(detached ? L"Console · 独立 OS 工具窗（齿轮菜单可一键停靠回主窗口）"
                                    : L"Console · 构建与运行输出",
                           makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                Text(TextProps{ .content = L"[16:20:01] [BUILD] el_core + el_widgets 编译完成 (0 errors, 0 warnings)",
                                .color = Tk::kColorSuccess, .wrap = true });
                Text(TextProps{ .content = L"[16:20:02] [RUN] WorkspaceDock 已就绪：支持左侧/底部条带拖拽换边或拖出分离",
                                .color = Tk::kColorTextSecondary, .wrap = true });
            }
        });
    };

    // 监听模型变更与本节卸载：若工具在主窗口被拖回停靠或关闭，自动回收对应独立窗口；切换演示页时关闭全部子窗
    UseEffectCleanup(reinterpret_cast<uint64_t>(ws.get()), [ws, auxWindows]() -> std::function<void()> {
        const uint64_t token = ws->addChangeListener([ws, auxWindows] {
            App* app = hostApp();
            for (auto it = auxWindows->begin(); it != auxWindows->end();) {
                const auto* t = ws->findTool(it->first);
                if (!t || !t->open || t->mode != dock::ToolMode::Window) {
                    Window* staleWin = it->second;
                    it = auxWindows->erase(it);
                    if (app && staleWin) app->closeWindowDeferred(staleWin);
                } else {
                    ++it;
                }
            }
        });
        return [ws, auxWindows, token] {
            ws->removeChangeListener(token);
            App* app = hostApp();
            for (auto& [_, w] : *auxWindows) {
                if (app && w) app->closeWindowDeferred(w);
            }
            auxWindows->clear();
        };
    });

    auto openDetachedTool = [ws, auxWindows, detachStatus, renderToolContent](
                                const dock::ToolWindowItem& tool, Point screenDip) mutable {
        App* app = hostApp();
        if (!app) {
            detachStatus.set(L"请求分离独立窗口: " + tool.title + L" (" + std::to_wstring(static_cast<int>(screenDip.x)) +
                             L", " + std::to_wstring(static_cast<int>(screenDip.y)) + L")");
            return;
        }
        auto it = auxWindows->find(tool.id);
        if (it != auxWindows->end() && it->second) {
            it->second->activate();
            return;
        }
        WindowConfig cfg;
        cfg.title = tool.title;
        cfg.size = Size{ std::max(380.f, tool.windowRect.w), std::max(280.f, tool.windowRect.h) };
        cfg.hasPosition = true;
        cfg.position = screenDip;
        cfg.customChrome = true;
        cfg.resizable = true;
        cfg.owner = currentWindow();
        const std::wstring idCopy = tool.id;
        Window* win = app->openWindow(cfg, [ws, auxWindows, idCopy, detachStatus, renderToolContent]() mutable {
            // 独立窗口被外部（如 Alt+F4 / 任务栏）销毁时自动清理指针并同步模型状态，杜绝 UAF
            UseEffectCleanup(0, [ws, auxWindows, idCopy]() -> std::function<void()> {
                return [ws, auxWindows, idCopy]() {
                    auxWindows->erase(idCopy);
                    if (const auto* t = ws->findTool(idCopy); t && t->mode == dock::ToolMode::Window && t->open) {
                        ws->closeTool(idCopy);
                    }
                };
            });
            auto closeSelfDeferred = [ws, auxWindows, idCopy]() {
                if (Window* cur = currentWindow()) {
                    ws->setToolWindowRect(idCopy, cur->frameBounds());
                    if (auxWindows->erase(idCopy) > 0) {
                        if (App* a = hostApp()) a->closeWindowDeferred(cur);
                        else cur->close();
                    }
                } else {
                    auxWindows->erase(idCopy);
                }
            };
            Column(Mod().fillMaxSize().background(Tok::color(Tk::kColorBgPage))
                        .border(Tok::color(Tk::kColorBorderBase), 1.f),
                   [&] {
                       WorkspaceToolHeader(WorkspaceToolHeaderProps{
                           .model = ws,
                           .toolId = idCopy,
                           .enableWindowDrag = true,
                           .onDockBack = [closeSelfDeferred, detachStatus](const dock::ToolWindowItem& t) mutable {
                               detachStatus.set(L"已停靠回主窗口: " + t.title);
                               closeSelfDeferred();
                           },
                           .onClose = [ws, idCopy, closeSelfDeferred, detachStatus](const dock::ToolWindowItem& t) mutable {
                               detachStatus.set(L"已关闭独立窗口: " + t.title);
                               closeSelfDeferred();
                               ws->closeTool(idCopy);
                           },
                       });
                       Box(Mod().growWeight(1.f).fillMaxWidth().clipContent(), [&] {
                           if (const auto* cur = ws->findTool(idCopy)) {
                               renderToolContent(*cur, true);
                           }
                       });
                   });
        });
        if (win) {
            (*auxWindows)[tool.id] = win;
            detachStatus.set(L"已分离为独立 OS 窗口: " + tool.title);
        }
    };

    DockSpaceProps editorProps;
    editorProps.renderTab = [](const dock::DockTab& tab, bool) {
        Column(Mod().fillMaxSize().padding(14.f).gapSize(6.f), [&] {
            if (tab.title == L"workspace.h") {
                StyledText(L"// workspace.h — WorkspaceDockModel 独立窗口接口预览",
                           makeFont(Tk::kFontSizeXs, 600), Tk::kColorPrimary);
                Text(TextProps{ .content = L"enum class ToolMode : uint8_t { DockedPinned, DockedUnpinned, Float, Window };",
                                .color = Tk::kColorTextPrimary, .wrap = true });
                Text(TextProps{ .content = L"bool setToolWindowRect(std::wstring_view id, const Rect& screenRect);",
                                .color = Tk::kColorTextSecondary, .wrap = true });
                Text(TextProps{ .content = L"uint64_t addChangeListener(std::function<void()> cb);",
                                .color = Tk::kColorTextSecondary, .wrap = true });
            } else {
                StyledText(L"// main.cpp — 关闭或分离底部 Console 后，中心编辑区会自动铺满剩余高度",
                           makeFont(Tk::kFontSizeXs, 600), Tk::kColorPrimary);
                Text(TextProps{ .content = L"int main() {", .color = Tk::kColorTextPrimary });
                Text(TextProps{ .content = L"    ws->setToolMode(L\"console\", dock::ToolMode::Window);",
                                .color = Tk::kColorTextSecondary, .wrap = true });
                Text(TextProps{ .content = L"    // 点击底部 Console 条带可置前独立窗；独立窗点齿轮选“停靠回主窗口”立即回归。",
                                .color = Tk::kColorTextSecondary, .wrap = true });
                Text(TextProps{ .content = L"    return app.run();", .color = Tk::kColorTextPrimary });
                Text(TextProps{ .content = L"}", .color = Tk::kColorTextPrimary });
            }
        });
    };

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            StyledText(detachStatus.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });
        WorkspaceDock(WorkspaceDockProps{
            .model = ws,
            .renderTool = [renderToolContent](const dock::ToolWindowItem& tool) {
                renderToolContent(tool, false);
            },
            .renderToolHeaderActions = [ws, openDetachedTool](const dock::ToolWindowItem& tool) mutable {
                Tooltip(TooltipProps{ .text = L"分离为独立 OS 窗口", .placement = Placement::BelowCenter }, [&] {
                    Button(ButtonProps{
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .onClick = [ws, id = tool.id, openDetachedTool]() mutable {
                            if (const auto* cur = ws->findTool(id)) {
                                Rect wr = cur->windowRect;
                                Point pt{ wr.x, wr.y };
                                if (wr.w <= 80.f || wr.h <= 80.f) {
                                    if (Window* w = currentWindow()) {
                                        const Rect fb = w->frameBounds();
                                        pt = Point{ fb.x + 120.f, fb.y + 100.f };
                                    }
                                }
                                ws->setToolMode(id, dock::ToolMode::Window);
                                ws->activateTool(id);
                                if (const auto* updated = ws->findTool(id)) {
                                    openDetachedTool(*updated, pt);
                                }
                            }
                        },
                        .iconName = L"external-link",
                    });
                });
            },
            .onDetachToolWindow = openDetachedTool,
            .onFocusToolWindow = [auxWindows, detachStatus, openDetachedTool](const dock::ToolWindowItem& t) mutable {
                auto it = auxWindows->find(t.id);
                if (it != auxWindows->end() && it->second) {
                    it->second->activate();
                    detachStatus.set(L"已置前激活独立窗口: " + t.title);
                } else {
                    Point pt{ t.windowRect.x, t.windowRect.y };
                    openDetachedTool(t, pt);
                }
            },
            .editorProps = std::move(editorProps),
            .editorEmptySlot = [] {
                Box(Mod().fillMaxSize().alignItems(Align::Center).justifyContent(Justify::Center), [] {
                    StyledText(L"中心编辑区 · 支持多播监听 addChangeListener 与独立工具窗",
                               makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
                });
            },
        }, Mod().fillMaxWidth().fixedHeight(380.f)
                .border(Tok::color(Tk::kColorBorderBase), 1.f)
                .radius(Tok::number(Tk::kRadiusMd)));
    });
#endif
}

const Example kIdeExtExamples[] = {
    { "RichText 轻量行内富文本（ANSI / 高亮胶囊 / 链接 / 选择复制 / 省略）",
      "单节点渲染多样式片段，支持等宽/字重覆盖、文本拖选复制、Tab 链接导航与悬停点状下划线。",
      demoRichTextShowcase,
      "RichText({ .spans = &spans, .wrap = true, .selectable = true, .onLinkClick = onLink });" },
    { "Tree 过滤高亮/标签色/键盘激活 & Table 行拖拽重排/键盘导航",
      "左侧 Tree 自动高亮过滤命中子串并应用自定义节点颜色；右侧 Table 支持按住行上下拖拽重排与方向键导航。",
      demoTreeFilterAndTableReorder,
      "Tree({ .data = &nodes, .filterText = q, .highlightFilterMatch = true, .onNodeActivate = onOpen });\n"
      "Table({ .columns = &cols, .rowDraggable = true, .onRowReorder = onMove, .keyboardNavigation = true });" },
    { "CodeEditor 意图/快速修复灯泡 & CodeEditableDiffView 多动作 Hunk 按钮",
      "上方编辑器预留独立无抖动灯泡槽位（不遮挡断点圆点）；下方可编辑 Diff 中间栏按按钮数自适应宽度并支持悬停提示。",
      demoCodeBulbAndMultiHunkDiff,
      "CodeEditor({ .intentionBulb = { .line = 4, .isQuickFix = true }, .onIntentionBulbClick = onBulb });\n"
      "CodeEditableDiffView({ .hunkButtons = &btns, .onHunkButtonClick = onHunk });" },
    { "WorkspaceDock 独立 OS 工具窗（ToolMode::Window）与 WorkspaceToolHeader",
      "支持多播监听 addChangeListener、工具窗齿轮切换独立 OS 窗口、条带拖出分离及 WorkspaceToolHeader 复用标题栏。",
      demoWorkspaceDetachWindow,
      "ws->addChangeListener(cb);\n"
      "WorkspaceDock({ .model = ws, .onDetachToolWindow = onDetach, .onFocusToolWindow = onFocus });\n"
      "WorkspaceToolHeader({ .model = ws, .toolId = id, .onDockBack = onDock });" },
};

const ApiRow kIdeExtProps[] = {
    { "RichTextProps::spans / selectable / onLinkClick", "const vector<RichSpan>* / bool / fn", "空 / false / 空", "行内富文本、拖选复制、链接点击与键盘聚焦；RichSpan 支持 mono/weight" },
    { "TreeNode::labelColor / TreeProps::highlightFilterMatch", "Color / bool", "0 / true", "自定义节点前景色并自动高亮过滤词命中子串" },
    { "TreeProps::keyboardNavigation / onNodeActivate", "bool / fn(TreeNode)", "true / 空", "方向键/Enter/双击激活节点，F2 重命名期间自动让出键盘" },
    { "TableProps::rowDraggable / onRowReorder", "bool / fn(from, insertBefore)", "false / 空", "4px 阈值整行拖拽重排（排序/筛选/树表自动禁用）" },
    { "CodeEditorProps::intentionBulb / onIntentionBulbClick", "IntentionBulb / fn", "空", "固定 Gutter 槽位绘制快速修复/意图灯泡，零水平抖动" },
    { "CodeEditableDiffProps::hunkButtons / onHunkButtonClick", "const vector* / fn", "空", "1-3 个自定义 Hunk 图标按钮与悬停提示，中间栏自适应宽度" },
    { "WorkspaceDockModel::addChangeListener / windowRect", "fn / Rect", "-", "多播变更监听与独立工具窗屏幕位置 JSON 持久化" },
    { "WorkspaceDockProps::onDetachToolWindow / WorkspaceToolHeader", "fn / 组件", "空", "齿轮或条带拖出分离为独立 OS 窗口，复用 28px 统一标题栏" },
};

const char* const kIdeExtTokens[] = {
    "color.primary", "color.bg.card", "color.border.base", "radius.md",
};

}  // namespace

void RegisterIdeExt(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "ide-extensions",
        .group = "导航",
        .title = "工作台交互扩展",
        .desc = "覆盖 RichText、Tree 过滤高亮、Table 行拖拽重排、CodeEditor 意图灯泡、多动作 Hunk Diff 及 WorkspaceDock 独立 OS 窗口。",
        .intro = "针对专业 IDE 场景补齐的五项高复用基础控件能力，均遵循单节点高性能绘制与零侵入向后兼容原则。",
        .points = "RichText：单节点本地布局缓存，支持多色 ANSI、高亮胶囊、文本选择复制与链接键盘导航\n"
                  "Tree & Table：过滤匹配子串高亮、节点着色、整行拖拽重排与完整键盘导航\n"
                  "CodeEditor & Diff：无抖动快速修复灯泡槽位与多动作 Hunk 图标按钮栏\n"
                  "WorkspaceDock：多播模型监听、独立 OS 工具窗分离与 WorkspaceToolHeader 复用",
        .examples = kIdeExtExamples,
        .exampleCount = std::size(kIdeExtExamples),
        .props = kIdeExtProps,
        .propCount = std::size(kIdeExtProps),
        .tokens = kIdeExtTokens,
        .tokenCount = std::size(kIdeExtTokens),
        .status = "新增",
    });
}

}  // namespace showcase
