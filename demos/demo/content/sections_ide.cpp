// 组件规范 · IDE 工作台与编辑器增强套件：
// 1) DesktopMenuBar / ActionToolbar / Breadcrumb 同级下拉 / StatusBar 进度条；
// 2) WorkspaceDock（四边 ToolWindow Stripe + ToolMode::Float 浮窗 + DockSpace）+ CommandPalette 全局命令面板；
// 3) Tree 导轨线与 F2 行内重命名 + Table 单/双击行内编辑；
// 4) CodeEditor 可编程 Gutter/Peek 预览 + CodeMergeView 三路合并对比。
#include "content/catalog.h"
#include "content/demo_support.h"
#include "ui/primitives.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace showcase {
namespace {

// ---------------- 示例 1：IDE 顶栏菜单 + 工具栏 + 面包屑下拉 + 状态栏 ----------------

void demoMenuToolbarAndStatusBar() {
    auto lastAction = UseState<std::wstring>(L"就绪 · 点击菜单、工具栏或状态栏交互");
    auto activePath = UseState<std::wstring>(L"workspace_dock.cpp");
    auto wordWrap = UseState<bool>(false);
    auto indexing = UseState<bool>(true);

    // 顶栏菜单树（含子菜单与快捷键右对齐提示）
    static const std::vector<MenuBarItem> kMenuItems = {
        { L"file", L"文件", L"", L"", 0, false, false, false, false, {
            { L"file.new", L"新建文件", L"file-plus", L"Ctrl+N" },
            { L"file.open", L"打开项目...", L"folder-open", L"Ctrl+O" },
            { L"file.save", L"保存全部", L"save", L"Ctrl+Shift+S", 0, false, false, false, true },
        }, {} },
        { L"edit", L"编辑", L"", L"", 0, false, false, false, false, {
            { L"edit.undo", L"撤销", L"rotate-ccw", L"Ctrl+Z" },
            { L"edit.find", L"全局替换", L"search", L"Ctrl+Shift+H", 0, false, false, false, true, {
                { L"edit.find.sym", L"查找符号", L"", L"Ctrl+Alt+O" },
                { L"edit.find.act", L"查找操作", L"", L"Ctrl+Shift+A" },
            }, {} },
        }, {} },
        { L"run", L"构建与调试", L"", L"", 0, false, false, false, false, {
            { L"run.build", L"构建目标", L"rocket", L"Ctrl+F9" },
            { L"run.debug", L"启动调试", L"bug", L"Shift+F9" },
        }, {} },
    };

    const std::vector<ToolbarItem> toolbarItems = {
        { .key = L"tb.save", .kind = ToolbarItemKind::Button, .label = L"保存", .iconName = L"save",
          .tooltip = L"保存当前缓冲 (Ctrl+S)" },
        { .key = L"tb.sep1", .kind = ToolbarItemKind::Separator },
        { .key = L"tb.wrap", .kind = ToolbarItemKind::Toggle, .label = L"自动换行", .iconName = L"align-left",
          .tooltip = L"切换软换行", .checked = wordWrap.get(), .showLabel = true },
        { .key = L"tb.run", .kind = ToolbarItemKind::SplitButton, .label = L"运行", .iconName = L"play",
          .tooltip = L"运行或选择构建配置", .showLabel = true,
          .dropdownItems = {
              { .key = L"cfg.rel", .label = L"win-x64-release", .iconName = L"rocket" },
              { .key = L"cfg.linux", .label = L"cross-linux-x64-release", .iconName = L"terminal" },
          },
          .onDropdownCommand = [lastAction](std::wstring cmd) {
              lastAction.set(L"切换构建配置 -> " + cmd);
          } },
        { .key = L"tb.sp", .kind = ToolbarItemKind::Spacer },
        { .key = L"tb.index", .kind = ToolbarItemKind::Toggle, .label = L"后台索引动画", .iconName = L"refresh",
          .tooltip = L"切换 StatusBar 不确定态进度条", .checked = indexing.get(), .showLabel = true },
    };

    const std::vector<BreadcrumbItem> crumbs = {
        { L"elcpp" },
        { L"src" },
        { L"widgets" },
        { activePath.get() },
    };

    const std::vector<StatusItem> statusItems = {
        { .key = L"git", .text = L"main", .iconName = L"git-branch", .tooltip = L"切换 Git 分支",
          .align = StatusItemAlign::Left },
        { .key = L"diag", .text = L"0 Err  0 Warn", .iconName = L"check-circle", .align = StatusItemAlign::Left },
        { .key = L"idx", .text = indexing.get() ? L"符号索引中..." : L"索引完成",
          .tooltip = L"点击切换后台任务进度状态", .align = StatusItemAlign::Right,
          .progress = indexing.get(), .progressValue = -1.f },
        { .key = L"pos", .text = L"Ln 42, Col 16", .align = StatusItemAlign::Right },
        { .key = L"enc", .text = L"UTF-8 · LF", .align = StatusItemAlign::Right },
    };

    Column(Mod().fillMaxWidth().gapSize(6.f), [&] {
        // 1) 桌面顶栏菜单 + 动作工具栏
        Column(Mod().fillMaxWidth()
                    .background(Tok::color(Tk::kColorBgCard))
                    .border(Tok::color(Tk::kColorBorderBase), 1.f)
                    .radius(Tok::number(Tk::kRadiusMd))
                    .clipContent(),
               [&] {
                   DesktopMenuBar(DesktopMenuBarProps{
                       .items = &kMenuItems,
                       .onCommand = [lastAction](const std::wstring& key) {
                           lastAction.set(L"MenuBar 触发指令: " + key);
                       },
                   }, Mod().fillMaxWidth().padding(Edges{ 6.f, 0.f, 6.f, 0.f }));

                   Box(Mod().fillMaxWidth().fixedHeight(1.f).background(Tok::color(Tk::kColorBorderBase)));

                   ActionToolbar(ActionToolbarProps{
                       .items = &toolbarItems,
                       .onAction = [lastAction, wordWrap, indexing](const std::wstring& key) mutable {
                           if (key == L"tb.wrap") wordWrap.set(!wordWrap.peek());
                           else if (key == L"tb.index") indexing.set(!indexing.peek());
                           lastAction.set(L"Toolbar 动作: " + key);
                       },
                   }, Mod().fillMaxWidth());
               });

        // 2) 同级下拉面包屑导航
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            Breadcrumb(BreadcrumbProps{
                .items = &crumbs,
                .separatorIcon = L"chevron-right",
                .onClick = [lastAction](size_t idx) {
                    lastAction.set(L"定位路径第 " + std::to_wstring(idx + 1) + L" 级");
                },
                .onFetchMenu = [](size_t idx) -> std::vector<DropdownItem> {
                    if (idx == 2) {
                        return {
                            { .key = L"widgets", .label = L"widgets/", .iconName = L"folder" },
                            { .key = L"dock", .label = L"dock/", .iconName = L"folder" },
                            { .key = L"editor", .label = L"editor/", .iconName = L"folder" },
                        };
                    }
                    if (idx == 3) {
                        return {
                            { .key = L"workspace_dock.cpp", .label = L"workspace_dock.cpp", .iconName = L"file-code" },
                            { .key = L"command_palette.cpp", .label = L"command_palette.cpp", .iconName = L"file-code" },
                            { .key = L"menu_bar.cpp", .label = L"menu_bar.cpp", .iconName = L"file-code" },
                        };
                    }
                    return {};
                },
                .onSelectMenu = [activePath, lastAction](size_t idx, std::wstring cmd) mutable {
                    if (idx == 3) activePath.set(cmd);
                    lastAction.set(L"Breadcrumb 下拉跳转: " + cmd);
                },
            });
            Box(Mod().growWeight(1.f));
            StyledText(lastAction.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        // 3) 底部 StatusBar（演示 showTopBorder=false 与右键 onContextMenu）
        StatusBar(StatusBarProps{
            .items = &statusItems,
            .showTopBorder = false,
            .onItemClick = [lastAction, indexing](const std::wstring& key) mutable {
                if (key == L"idx") indexing.set(!indexing.peek());
                lastAction.set(L"StatusBar 点击: " + key);
            },
            .onContextMenu = [lastAction](Point pt) mutable {
                lastAction.set(L"StatusBar 右键菜单坐标: (" + std::to_wstring(static_cast<int>(pt.x)) + L", " +
                               std::to_wstring(static_cast<int>(pt.y)) + L")");
            },
        }, Mod().fillMaxWidth()
                .border(Tok::color(Tk::kColorBorderBase), 1.f)
                .radius(Tok::number(Tk::kRadiusSm)));
    });
}

// ---------------- 示例 2：WorkspaceDock 工作台 + Float 工具窗 + CommandPalette ----------------

#if !defined(EL_NO_DOCK)
std::shared_ptr<dock::WorkspaceDockModel> createDemoWorkspaceModel() {
    auto ws = std::make_shared<dock::WorkspaceDockModel>();
    ws->registerTool({ L"project", L"Project", L"folder-tree", L"Alt+1", dock::ToolAnchor::Left, dock::ToolSlot::Primary,
                       dock::ToolMode::DockedPinned, true, {} });
    ws->registerTool({ L"outline", L"Outline", L"list", L"Alt+7", dock::ToolAnchor::Left, dock::ToolSlot::Secondary,
                       dock::ToolMode::DockedUnpinned, false, {} });
    ws->registerTool({ L"terminal", L"Run & Log", L"terminal", L"Alt+4", dock::ToolAnchor::Bottom, dock::ToolSlot::Primary,
                       dock::ToolMode::DockedPinned, true, {} });
    ws->registerTool({ L"inspector", L"Float Inspector", L"sliders", L"", dock::ToolAnchor::Right, dock::ToolSlot::Primary,
                       dock::ToolMode::Float, false, Rect{ 120.f, 36.f, 270.f, 185.f } });
    ws->setEdgeExtent(dock::ToolAnchor::Left, 210.f);
    ws->setEdgeExtent(dock::ToolAnchor::Bottom, 110.f);
    const auto t1 = ws->editorArea().openContent(L"file", L"workspace.cpp", L"workspace.cpp", L"file-code", true, true);
    ws->editorArea().setTabPinned(t1, true);
    ws->editorArea().setTabTitleColor(t1, Color(0xFF60A5FAu));
    ws->editorArea().openContent(L"file", L"menu_bar.cpp", L"menu_bar.cpp", L"file-code", true, true);
    ws->editorArea().openContent(L"file", L"code_merge.cpp", L"code_merge.cpp", L"file-code", true, true);
    return ws;
}
#endif

void demoWorkspaceDockAndPalette() {
#if !defined(EL_NO_DOCK)
    auto wsState = UseStateInit<std::shared_ptr<dock::WorkspaceDockModel>>([] { return createDemoWorkspaceModel(); });
    auto ws = wsState.get();
    auto paletteOpen = UseState<bool>(false);
    auto paletteScope = UseState<std::string>("all");
    auto selectedCmd = UseState<std::wstring>(L"点击上方按钮打开 CommandPalette (支持驼峰模糊匹配、作用域与预览)");

    static const std::vector<CommandScope> kScopes = {
        { "all", L"All", L"Tab" },
        { "files", L"Files", L"" },
        { "actions", L"Actions", L"" },
    };
    static const std::vector<CommandCandidate> kCommands = {
        { L"open.ws", L"WorkspaceDock.cpp", L"src/widgets/workspace_dock.cpp", L"file-code", L"", "files", 6 },
        { L"open.cp", L"CommandPalette.cpp", L"src/widgets/command_palette.cpp", L"file-code", L"", "files", 5 },
        { L"open.cm", L"CodeMergeView", L"src/widgets/code_merge.cpp", L"git-branch", L"", "files", 4 },
        { L"act.float", L"Toggle Float Inspector", L"WorkspaceDock · ToolMode::Float", L"app-window", L"Ctrl+Shift+I",
          "actions", 3 },
        { L"act.split", L"Split Editor Right", L"DockSpace · LayoutSplit", L"columns", L"Ctrl+\\", "actions", 2 },
    };

    static const std::vector<TreeNode> kProjNodes = {
        { L"src", L"src", L"folder", {
            { L"src/dock", L"dock", L"folder", {
                { L"src/dock/ws", L"workspace.cpp", L"file-code", {}, false, true, false, false, L"M",
                  Color(0xFF3B82F6u) },
            } },
            { L"src/widgets", L"widgets", L"folder", {
                { L"src/widgets/mb", L"menu_bar.cpp", L"file-code", {}, false, true },
                { L"src/widgets/cp", L"command_palette.cpp", L"file-code", {}, false, true, false, false, L"A",
                  Color(0xFF22C55Eu) },
            } },
        } },
    };
    static const std::vector<std::wstring> kDefaultExp = { L"src", L"src/dock", L"src/widgets" };

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = L"打开 CommandPalette",
                .type = ButtonType::Primary,
                .size = ControlSize::Sm,
                .onClick = [paletteOpen]() mutable { paletteOpen.set(true); },
            });
            Button(ButtonProps{
                .label = L"切换 Float 浮窗",
                .type = ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [ws]() { ws->toggleTool(L"inspector"); },
            });
            StyledText(selectedCmd.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        WorkspaceDock(WorkspaceDockProps{
            .model = ws,
            .renderTool = [&](const dock::ToolWindowItem& tool) {
                if (tool.id == L"project") {
                    Tree(TreeProps{
                        .data = &kProjNodes,
                        .defaultExpandedKeys = &kDefaultExp,
                        .indent = 16.f,
                        .highlightCurrent = true,
                        .onNodeClick = [ws](const TreeNode& n) {
                            if (n.isLeaf) ws->editorArea().openContent(L"file", n.label, n.label, L"file-code", true, true);
                        },
                    }, Mod().fillMaxSize().padding(Edges{ 4.f, 4.f, 4.f, 4.f }));
                } else if (tool.id == L"terminal") {
                    Column(Mod().fillMaxSize().padding(Edges{ 10.f, 8.f, 10.f, 8.f }).gapSize(4.f), [&] {
                        StyledText(L"[sys_test] ALL SYS TESTS PASSED!", makeMono(11.5f), Tk::kColorSuccess);
                        StyledText(L"[framework_bench] === ALL CHECKS PASSED (0 failures) ===",
                                   makeMono(11.5f), Tk::kColorTextSecondary);
                    });
                } else {
                    Column(Mod().fillMaxSize().padding(Edges{ 10.f, 8.f, 10.f, 8.f }).gapSize(4.f), [&] {
                        StyledText(L"ToolMode::Float 独立浮动工具窗", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                        StyledText(L"支持拖动标题栏移动、拖右/底/右下角实时缩放，以及 Stripe 跨边拖拽。",
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                    });
                }
            },
            .renderToolHeaderActions = [selectedCmd](const dock::ToolWindowItem& tool) {
                if (tool.id == L"project") {
                    Tooltip(TooltipProps{ .text = L"定位当前打开文件", .placement = Placement::BelowCenter }, [&] {
                        Button(ButtonProps{
                            .label = L"",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .onClick = [selectedCmd]() mutable {
                                selectedCmd.set(L"工具窗标题栏动作：刷新 Project 树");
                            },
                            .iconName = L"refresh",
                        }, Mod().size(22.f, 22.f));
                    });
                }
            },
            .editorProps = {
                .renderTab = [&](const dock::DockTab& tab, bool) {
                    Column(Mod().fillMaxSize().padding(Edges{ 14.f, 12.f, 14.f, 12.f }).gapSize(6.f), [&] {
                        StyledText((L"编辑区页签: " + tab.title + (tab.pinned ? L"  [已固定]" : L"")).c_str(),
                                   makeFont(Tk::kFontSizeBase, 600), Tk::kColorTextPrimary);
                        StyledText(L"右键页签可固定/取消固定或触发自定义命令；固定页签聚拢左侧且「关闭其他」自动跳过。",
                                   makeFont(Tk::kFontSizeSm), Tk::kColorTextSecondary);
                    });
                },
                .buildTabContextMenu = [](const dock::DockTab&, std::vector<DropdownItem>& items) {
                    items.push_back(DropdownItem{ .key = L"copy_path", .label = L"复制相对路径", .divided = true });
                },
                .onTabContextCommand = [selectedCmd](const dock::DockTab& tab, std::wstring_view cmd) mutable {
                    if (cmd == L"copy_path") {
                        selectedCmd.set(L"自定义标签右键命令 -> src/" + tab.title);
                    }
                },
            },
        }, Mod().fillMaxWidth()
                .fixedHeight(330.f)
                .border(Tok::color(Tk::kColorBorderBase), 1.f)
                .radius(Tok::number(Tk::kRadiusMd))
                .clipContent());

        CommandPalette(CommandPaletteProps{
            .open = paletteOpen.get(),
            .scopes = &kScopes,
            .activeScopeId = paletteScope.get(),
            .onScopeChange = [paletteScope](const std::string& id) mutable { paletteScope.set(id); },
            .items = &kCommands,
            .onSelect = [paletteOpen, selectedCmd, ws](const CommandCandidate& item) mutable {
                paletteOpen.set(false);
                selectedCmd.set(L"选中命令: " + item.title + L" (" + item.id + L")");
                if (item.id == L"act.float") ws->toggleTool(L"inspector");
            },
            .onDismiss = [paletteOpen]() mutable { paletteOpen.set(false); },
            .previewSlot = [](const CommandCandidate& active) {
                Column(Mod().padding(Edges{ 10.f, 10.f, 10.f, 10.f }).gapSize(6.f), [&] {
                    StyledText(active.title.c_str(), makeFont(Tk::kFontSizeSm, 600), Tk::kColorTextPrimary);
                    StyledText(active.subtitle.c_str(), makeMono(11.f), Tk::kColorTextSecondary);
                    StyledText(L"提示：支持 ↑/↓、Tab 切换作用域，Enter 执行。",
                               makeFont(Tk::kFontSizeXs), Tk::kColorTextPlaceholder);
                });
            },
        });
    });
#endif
}

// ---------------- 示例 3：Tree 导轨线与 F2 重命名 + Table 行内单元格编辑 ----------------

void demoTreeGuidesAndTableInlineEdit() {
    auto status = UseState<std::wstring>(L"点击右侧表格单元编辑并按 Enter 提交，或在左侧树按 F2 重命名");
    auto treeVer = UseState<uint64_t>(1);
    auto treeNodes = UseState<std::vector<TreeNode>>({
        { L"root", L"FlashStudio", L"folder", {
            { L"core", L"runtime.cpp", L"file-code", {}, false, true, false, false, L"M", Color(0xFF3B82F6u) },
            { L"ui", L"workspace_dock.cpp", L"file-code", {}, false, true },
        } },
    });
    static const std::vector<std::wstring> kExp = { L"root" };

    auto kvRows = UseState<std::vector<std::pair<std::wstring, std::wstring>>>({
        { L"build.preset", L"win-x64-release" },
        { L"editor.tabSize", L"4" },
        { L"dock.floatMode", L"enabled" },
    });
    static const std::vector<TableColumn> kCols = {
        { .title = L"配置项 (Key)", .width = 160.f, .grow = 0.f },
        { .title = L"值 (单击行内编辑)", .width = -1.f, .grow = 1.f, .editKind = TableCellEditKind::Text },
    };

    const auto& curRows = kvRows.get();
    Row(Mod().fillMaxWidth().gapSize(12.f), [&] {
        // 左栏：带缩进导轨线与 F2 行内重命名的 Tree
        Column(Mod().growWeight(1.f).gapSize(6.f), [&] {
            StyledText(L"Tree 导轨线 + F2 行内重命名 + 后缀标注", makeFont(Tk::kFontSizeXs, 600),
                       Tk::kColorTextSecondary);
            Tree(TreeProps{
                .data = &treeNodes.get(),
                .defaultExpandedKeys = &kExp,
                .showCheckbox = true,
                .highlightCurrent = true,
                .dataVersion = treeVer.get(),
                .allowRename = [](const TreeNode& n) { return n.isLeaf; },
                .onRename = [treeNodes, treeVer, status](const std::wstring& key, const std::wstring& next) mutable {
                    auto& list = treeNodes.mutate();
                    for (auto& c : list[0].children) {
                        if (c.key == key) c.label = next;
                    }
                    treeNodes.touch();
                    treeVer.set(treeVer.peek() + 1);
                    status.set(L"Tree 重命名 [" + key + L"] -> " + next);
                },
            }, Mod().fillMaxWidth()
                    .fixedHeight(160.f)
                    .padding(Edges{ 6.f, 6.f, 6.f, 6.f })
                    .border(Tok::color(Tk::kColorBorderBase), 1.f)
                    .radius(Tok::number(Tk::kRadiusMd)));
        });

        // 右栏：单击即进入编辑态的 Table
        Column(Mod().growWeight(1.3f).gapSize(6.f), [&] {
            StyledText(status.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorPrimary);
            Table(TableProps{
                .columns = &kCols,
                .rowCount = curRows.size(),
                .cellText = [kvRows](size_t r, size_t c) -> std::wstring {
                    const auto& row = kvRows.peek()[r];
                    return c == 0 ? row.first : row.second;
                },
                .border = true,
                .onCellEditCommit = [kvRows, status](size_t r, size_t, std::wstring val) mutable {
                    std::wstring keyName;
                    auto& rows = kvRows.mutate();
                    if (r < rows.size()) {
                        keyName = rows[r].first;
                        rows[r].second = val;
                    }
                    kvRows.touch();
                    status.set(L"Table 已提交 [" + keyName + L"] = " + val);
                },
                .editOnSingleClick = true,
            }, Mod().fillMaxWidth().fixedHeight(160.f));
        });
    });
}

// ---------------- 示例 4：双击修饰键快捷键录制 + 全量系统偏好实时感知与 ChromeThemeMode ----------------

void demoShortcutDoubleTapAndChromeMode() {
    auto searchEverywhereKey = UseState<KeyChord>(KeyChord{ KeyStroke{ Key::kShift, false, false, false }, {}, true });
    auto chromeMode = UseState<int>(0);  // 0=FollowTheme, 1=ForceDark, 2=ForceLight
    auto prefsTick = UseState<int>(0);
    (void)prefsTick.get();

    // 订阅系统偏好变化：OS 切换深浅色/强调色/高对比度/动画/透明度/文字缩放时自动触发刷新
    UseEffectCleanup(1ull, [prefsTick]() mutable {
        platform().setSystemPreferencesChangedHandler([prefsTick](const Platform::SystemPreferences&) mutable {
            prefsTick.set(prefsTick.get() + 1);
        });
        return [] {
            if (Platform* p = platformOrNull()) p->setSystemPreferencesChangedHandler(nullptr);
        };
    });

    const Platform::SystemPreferences prefs = platform().systemPreferences();
    wchar_t scaleBuf[32];
    std::swprintf(scaleBuf, 32, L"%.0f%%", prefs.textScale * 100.f);
    wchar_t accentBuf[32];
    if (prefs.accentColor.a() > 0) {
        std::swprintf(accentBuf, 32, L"#%02X%02X%02X",
                      prefs.accentColor.r(), prefs.accentColor.g(), prefs.accentColor.b());
    } else {
        std::swprintf(accentBuf, 32, L"未提供");
    }

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(12.f).alignItems(Align::Center), [&] {
            StyledText(L"Search Everywhere (支持 Double Shift):", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
            KeybindingRecorder(KeybindingRecorderProps{
                .value = searchEverywhereKey.get(),
                .placeholder = L"点击后双击 Shift 或按组合键",
                .allowChord = true,
                .allowDoubleTap = true,
                .onChange = [searchEverywhereKey](KeyChord next) mutable { searchEverywhereKey.set(next); },
            });
        });

        // 全量系统偏好实时看板（Platform::systemPreferences()）
        Box(Mod().fillMaxWidth().padding(10.f, 8.f).radius(6.f)
                .background(Tok::color(Tk::kColorBgCard))
                .border(Tok::color(Tk::kColorBorderBase), 1.f),
            [&] {
                Column(Mod().fillMaxWidth().gapSize(6.f), [&] {
                    Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
                        StyledText(L"OS 系统偏好实时面板", makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
                        if (prefs.accentColor.a() > 0) {
                            Box(Mod().size(12.f, 12.f).radius(3.f).background(prefs.accentColor)
                                    .border(Tok::color(Tk::kColorBorderBase), 1.f));
                        }
                        StyledText(std::wstring(L"强调色 ") + accentBuf, makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        Box(Mod().growWeight(1.f));
                        StyledText(L"标题栏 Chrome 模式:", makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        const wchar_t* labels[3] = { L"跟随主题", L"强制深色", L"强制浅色" };
                        const ChromeThemeMode modes[3] = {
                            ChromeThemeMode::FollowTheme, ChromeThemeMode::ForceDark, ChromeThemeMode::ForceLight
                        };
                        for (int i = 0; i < 3; ++i) {
                            Button(ButtonProps{
                                .label = labels[i],
                                .type = (chromeMode.get() == i) ? ButtonType::Primary : ButtonType::Default,
                                .size = ControlSize::Sm,
                                .onClick = [chromeMode, i, mode = modes[i]]() mutable {
                                    chromeMode.set(i);
                                    window().setChromeThemeMode(mode);
                                    const bool dark = resolveChromeDark(mode, Theme::current().dark());
                                    window().setChromeAppearance(dark, Tok::color(Tk::kColorBgPage));
                                },
                            });
                        }
                    });
                    Row(Mod().fillMaxWidth().gapSize(12.f).wrapItems(true).alignItems(Align::Center), [&] {
                        StyledText(prefs.darkTheme ? L"外观：深色 (Dark)" : L"外观：浅色 (Light)",
                                   makeFont(Tk::kFontSizeXs, 600), Tk::kColorPrimary);
                        StyledText(prefs.reduceMotion ? L"减弱动效：开启" : L"减弱动效：关闭",
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        StyledText(prefs.highContrast ? L"高对比度：开启" : L"高对比度：关闭",
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        StyledText(prefs.reduceTransparency ? L"减弱透明：开启" : L"减弱透明：关闭",
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                        StyledText(std::wstring(L"文字缩放：") + scaleBuf,
                                   makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
                    });
                });
            });
    });
}

// ---------------- 示例 5：CodeEditor 深度 IDE 能力（流式 Inlay / Blame Gutter / Hover Popover / 补全文档） ----------------

void demoCodeIdeExtensions() {
#if !defined(EL_NO_EDITOR)
    auto breakpoints = UseState<std::vector<size_t>>({ 3 });
    auto showPeek = UseState<bool>(false);
    auto wordWrap = UseState<bool>(false);
    auto showBlame = UseState<bool>(true);
    auto statusText = UseState<std::wstring>(L"悬停变量查看 Popover 文档；按 Ctrl+Space 体验补全侧边文档与自动补头文件；Ctrl+D 复制行");
    auto hoverOpen = UseState<bool>(false);
    auto hoverRect = UseState<Rect>(Rect{});
    auto hoverTitle = UseState<std::wstring>(L"");
    auto hoverBody = UseState<std::wstring>(L"");
    auto quickFixOpen = UseState<bool>(false);
    auto quickFixRect = UseState<Rect>(Rect{});

    auto ctrl = UseMemo<std::shared_ptr<CodeEditorController>>(0, [] { return CodeEditorController::create(); });
    auto model = UseMemo<std::shared_ptr<editor::EditorModel>>(1, [] {
        editor::EditorConfig cfg;
        cfg.language = "cpp";
        auto m = std::make_shared<editor::EditorModel>(
            "#include \"math.h\"\n"
            "int computeTotal(int base, int delta) {\n"
            "    int sum = base + delta;\n"
            "    return sum > 0 ? sum : 0;\n"
            "}\n"
            "int entryPoint() {\n"
            "    auto total = computeTotal(10, 32);\n"
            "    return total;\n"
            "}\n",
            cfg);

        // 注入 kStyleInlineFlow 行内流式 Inlay Hint（参数提示 side=-1 贴合实参前，类型提示 side=+1 贴合变量后）
        auto makeFlowInlay = [&](size_t offset, std::string text, int16_t side) {
            editor::Decoration d = editor::Decoration::widget(std::move(text), side);
            d.styleFlags |= editor::kStyleInlineFlow;
            return editor::DecorationRange{ offset, offset, std::move(d) };
        };
        const std::string src = m->textUtf8();
        std::vector<editor::DecorationRange> decos;
        if (const size_t p1 = src.find("10, 32"); p1 != std::string::npos) {
            decos.push_back(makeFlowInlay(p1, "base:", -1));
            decos.push_back(makeFlowInlay(p1 + 4, "delta:", -1));
        }
        if (const size_t p2 = src.find("total ="); p2 != std::string::npos) {
            decos.push_back(makeFlowInlay(p2 + 5, ": int", 1));
        }
        m->setCustomDecorations(editor::RangeSet::of(std::move(decos), true));

        // 演示升级版 Autocomplete：filterText / preselect / documentation / additionalEdits
        m->setCompletionProvider([](const editor::CompletionContext&, std::vector<editor::CompletionItem>& items) {
            editor::CompletionItem c1;
            c1.label = "std::clamp";
            c1.detail = "<algorithm>";
            c1.documentation = "将值钳制在 [lo, hi] 区间内。选中后自动在文件顶部追加 #include <algorithm>。";
            c1.insertText = "std::clamp(${1:sum}, ${2:0}, ${3:100})";
            c1.isSnippet = true;
            c1.preselect = true;
            c1.additionalEdits.push_back(editor::TextEditRange{ 0, 0, "#include <algorithm>\n" });
            items.push_back(std::move(c1));

            editor::CompletionItem c2;
            c2.label = "computeTotal";
            c2.detail = "int(int base, int delta)";
            c2.documentation = "计算基准值与增量之和并保证非负。";
            c2.insertText = "computeTotal(${1:base}, ${2:delta})";
            c2.isSnippet = true;
            items.push_back(std::move(c2));
        });
        return m;
    });

    // 同行多 GutterMarker 叠加演示：第 3 行同时挂载红点断点 + 绿色执行箭头
    std::vector<GutterMarker> markers;
    for (size_t ln : breakpoints.get()) {
        markers.push_back(GutterMarker{ ln, L"", Color(0xFFE05252u), L"Breakpoint", 1 });
    }
    markers.push_back(GutterMarker{ 3, L"play", Color(0xFF22C55Eu), L"Current Frame", 2 });

    const CodePeekOverlay peek{
        .afterLogicalLine = 3,
        .height = 50.f,
        .content = []() {
            Row(Mod().fillMaxSize()
                     .background(Tok::color(Tk::kColorBgHover))
                     .border(Tok::color(Tk::kColorPrimary), 1.f)
                     .radius(Tok::number(Tk::kRadiusSm))
                     .padding(Edges{ 10.f, 8.f, 10.f, 8.f })
                     .gapSize(8.f)
                     .alignItems(Align::Center),
                [&] {
                    Icon(IconProps{ .size = 15.f, .color = Tk::kColorPrimary, .name = L"eye" });
                    StyledText(L"Peek 定义预览：int computeTotal(int base, int delta)  // include/el/math.h:18",
                               makeMono(11.5f), Tk::kColorTextPrimary);
                });
        },
    };

    Column(Mod().fillMaxWidth().gapSize(8.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(6.f).alignItems(Align::Center), [&] {
            Button(ButtonProps{
                .label = showBlame.get() ? L"隐藏 Blame 列" : L"显示 Blame 列",
                .type = showBlame.get() ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [showBlame]() mutable { showBlame.set(!showBlame.peek()); },
            });
            Button(ButtonProps{
                .label = wordWrap.get() ? L"关闭软换行" : L"软换行 + Inlay",
                .size = ControlSize::Sm,
                .onClick = [wordWrap]() mutable { wordWrap.set(!wordWrap.peek()); },
            });
            Button(ButtonProps{
                .label = showPeek.get() ? L"隐藏 Peek" : L"第 3 行 Peek",
                .size = ControlSize::Sm,
                .onClick = [showPeek]() mutable { showPeek.set(!showPeek.peek()); },
            });
            Button(ButtonProps{
                .label = L"光标 Popover",
                .size = ControlSize::Sm,
                .onClick = [ctrl, quickFixOpen, quickFixRect]() mutable {
                    quickFixRect.set(ctrl->caretScreenRect());
                    quickFixOpen.set(true);
                },
            });
            Button(ButtonProps{
                .label = L"复制行",
                .size = ControlSize::Sm,
                .onClick = [ctrl]() { ctrl->executeCommand(editor::EditorCommand::DuplicateLineOrSelection); },
            });
            Button(ButtonProps{
                .label = L"块注释",
                .size = ControlSize::Sm,
                .onClick = [ctrl]() { ctrl->executeCommand(editor::EditorCommand::ToggleBlockComment); },
            });
        });
        StyledText(statusText.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);

        CodeEditor(CodeEditorProps{
            .model = model,
            .wordWrap = wordWrap.get(),
            .controller = ctrl,
            .lineDiffProvider = [](size_t line) {
                if (line == 3) return GutterDiffKind::Modified;
                if (line == 7) return GutterDiffKind::Added;
                return GutterDiffKind::None;
            },
            .gutterMarkers = &markers,
            .onGutterClick = [breakpoints](size_t line, int) mutable {
                auto& bps = breakpoints.mutate();
                auto it = std::find(bps.begin(), bps.end(), line);
                if (it != bps.end()) bps.erase(it);
                else bps.push_back(line);
                breakpoints.touch();
            },
            .peekOverlay = showPeek.get() ? &peek : nullptr,
            .onKeyDown = [statusText](const Event& e, CodeEditorController& c) mutable -> bool {
                if (e.ctrl && !e.shift && e.vk == Key::kD) {
                    c.executeCommand(editor::EditorCommand::DuplicateLineOrSelection);
                    statusText.set(L"onKeyDown 接管 Ctrl+D -> DuplicateLineOrSelection");
                    return true;
                }
                if (e.ctrl && e.shift && e.vk == Key::kOemSlash) {
                    c.executeCommand(editor::EditorCommand::ToggleBlockComment);
                    statusText.set(L"onKeyDown 接管 Ctrl+Shift+/ -> ToggleBlockComment");
                    return true;
                }
                return false;
            },
            .hoverDelayMs = 260,
            .onHover = [model, hoverOpen, hoverRect, hoverTitle, hoverBody](const CodeEditorHoverEvent& ev) mutable {
                if (ev.leaving || ev.line == 0) {
                    if (hoverOpen.peek()) hoverOpen.set(false);
                    return;
                }
                const auto li = model->line(ev.line);
                const size_t rel = (ev.byteOffset >= li.from) ? std::min(ev.byteOffset - li.from, li.text.size()) : 0;
                auto isWord = [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
                };
                size_t ws = rel;
                while (ws > 0 && isWord(li.text[ws - 1])) --ws;
                size_t we = rel;
                while (we < li.text.size() && isWord(li.text[we])) ++we;
                if (we <= ws) {
                    if (hoverOpen.peek()) hoverOpen.set(false);
                    return;
                }
                const std::string sym = li.text.substr(ws, we - ws);
                hoverRect.set(Rect{ ev.screenDip.x, ev.screenDip.y, 12.f, 20.f });
                hoverTitle.set(std::wstring(sym.begin(), sym.end()));
                hoverBody.set(L"Line " + std::to_wstring(ev.line) + L", Col " + std::to_wstring(ev.col) +
                              L" · 由 CodeEditor::onHover + Popover(rect) 零重叠定位呈现");
                hoverOpen.set(true);
            },
            .annotationGutterWidth = showBlame.get() ? 98.f : 0.f,
            .annotationProvider = [](size_t line) -> std::optional<GutterAnnotation> {
                static const GutterAnnotation kBlame[] = {
                    { .line = 0, .text = L"alice · 2d", .fgColor = Color(0xFF64748Bu), .bgColor = Color(0u), .tag = 101 },
                    { .line = 0, .text = L"bob · 5h", .fgColor = Color(0xFF60A5FAu), .bgColor = Color(0x143B82F6u), .tag = 102 },
                    { .line = 0, .text = L"carol · now", .fgColor = Color(0xFF4ADE80u), .bgColor = Color(0x1422C55Eu), .tag = 103 },
                };
                GutterAnnotation ga = kBlame[(line - 1) % 3];
                ga.line = line;
                return ga;
            },
            .onAnnotationClick = [statusText](size_t line, uint64_t tag) mutable {
                statusText.set(L"点击第 " + std::to_wstring(line) + L" 行 Blame 提交记录 #" + std::to_wstring(tag));
            },
        }, Mod().fillMaxWidth().fixedHeight(225.f));

        // 悬停文档 Popover（复用矩形锚点重载）
        const bool isHoverOpen = hoverOpen.get();
        Popover(PopoverProps{
            .title = hoverTitle.get(),
            .placement = Placement::AboveStart,
            .open = &isHoverOpen,
            .onOpenChange = [hoverOpen](bool o) mutable { hoverOpen.set(o); },
            .autoClose = false,
            .maxWidth = 320.f,
        }, hoverRect.get(), [&] {
            StyledText(hoverBody.get().c_str(), makeFont(Tk::kFontSizeXs), Tk::kColorTextSecondary);
        });

        // 光标锚定 QuickFix Popover（caretScreenRect() + Popover(rect)）
        const bool isQfOpen = quickFixOpen.get();
        Popover(PopoverProps{
            .title = L"Quick Fix (Alt+Enter)",
            .placement = Placement::BelowStart,
            .open = &isQfOpen,
            .onOpenChange = [quickFixOpen](bool o) mutable { quickFixOpen.set(o); },
            .autoFocus = true,
        }, quickFixRect.get(), [&] {
            Column(Mod().gapSize(4.f), [&] {
                Button(ButtonProps{
                    .label = L"合并下一行 (JoinLines)",
                    .type = ButtonType::Text,
                    .size = ControlSize::Sm,
                    .onClick = [ctrl, quickFixOpen]() mutable {
                        ctrl->executeCommand(editor::EditorCommand::JoinLines);
                        quickFixOpen.set(false);
                    },
                });
                Button(ButtonProps{
                    .label = L"切换块注释 (ToggleBlockComment)",
                    .type = ButtonType::Text,
                    .size = ControlSize::Sm,
                    .onClick = [ctrl, quickFixOpen]() mutable {
                        ctrl->executeCommand(editor::EditorCommand::ToggleBlockComment);
                        quickFixOpen.set(false);
                    },
                });
            });
        });
    });
#endif
}

// ---------------- 示例 6：CodeEditableDiffView 可编辑双栏对比 & 增量三路合并 CodeMergeView ----------------

void demoEditableDiffAndIncrementalMerge() {
#if !defined(EL_NO_EDITOR)
    auto ignoreWs = UseState<bool>(false);
    auto mergeCtrl = UseMemo<std::shared_ptr<CodeMergeController>>(0, [] { return CodeMergeController::create(); });
    auto workingModel = UseMemo<std::shared_ptr<editor::EditorModel>>(1, [] {
        editor::EditorConfig cfg;
        cfg.language = "cpp";
        return std::make_shared<editor::EditorModel>(
            "struct BuildConfig {\n"
            "    int workers = 8;\n"
            "    bool lto = true;\n"
            "    bool warningsAsErrors = true;\n"
            "    int timeoutSec = 45;\n"
            "};\n",
            cfg);
    });

    static const wchar_t* kHeadText =
        L"struct BuildConfig {\n"
        L"    int workers = 4;\n"
        L"    bool lto = false;\n"
        L"    int timeoutSec = 30;\n"
        L"};\n";

    static const wchar_t* kBase =
        L"struct ServerConfig {\n"
        L"    int workers = 4;\n"
        L"    bool keepAlive = true;\n"
        L"    int timeout = 30;\n"
        L"};\n";
    static const wchar_t* kLocal =
        L"struct ServerConfig {\n"
        L"    int workers = 8;\n"
        L"    bool keepAlive = true;\n"
        L"    int timeout = 45;\n"
        L"};\n";
    static const wchar_t* kRemote =
        L"struct ServerConfig {\n"
        L"    int workers = 16;\n"
        L"    bool keepAlive = true;\n"
        L"    int timeout = 60;\n"
        L"};\n";

    Column(Mod().fillMaxWidth().gapSize(10.f), [&] {
        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            StyledText(L"CodeEditableDiffView（右侧实时编辑，点击中间 » 单事务还原并支持 Ctrl+Z）",
                       makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
            Box(Mod().growWeight(1.f));
            Button(ButtonProps{
                .label = ignoreWs.get() ? L"忽略空白: 开" : L"忽略空白: 关",
                .type = ignoreWs.get() ? ButtonType::Primary : ButtonType::Default,
                .size = ControlSize::Sm,
                .onClick = [ignoreWs]() mutable { ignoreWs.set(!ignoreWs.peek()); },
            });
        });

        CodeEditableDiffView(CodeEditableDiffProps{
            .leftText = kHeadText,
            .rightModel = workingModel,
            .leftTitle = L"HEAD (只读)",
            .rightTitle = L"Working Tree (实时可编辑)",
            .ignoreWhitespace = ignoreWs.get(),
        }, Mod().fillMaxWidth().fixedHeight(195.f));

        Row(Mod().fillMaxWidth().gapSize(8.f).alignItems(Align::Center), [&] {
            StyledText(L"CodeMergeView 增量局部裁决（手工编辑不被覆盖 + CodeMergeController 状态查询）",
                       makeFont(Tk::kFontSizeXs, 600), Tk::kColorTextPrimary);
            Box(Mod().growWeight(1.f));
            const bool hasMarkers = mergeCtrl->hasConflictMarkers();
            const std::wstring badge = L"未解冲突 " + std::to_wstring(mergeCtrl->unresolvedConflicts()) + L"/" +
                                       std::to_wstring(mergeCtrl->totalConflicts()) +
                                       (hasMarkers ? L" · 含冲突标记" : L" · 已清理标记");
            StyledText(badge.c_str(), makeFont(Tk::kFontSizeXs, 600),
                       hasMarkers ? Tk::kColorWarning : Tk::kColorSuccess);
        });

        CodeMergeView(CodeMergeProps{
            .baseText = kBase,
            .localText = kLocal,
            .remoteText = kRemote,
            .controller = mergeCtrl,
        }, Mod().fillMaxWidth().fixedHeight(215.f));
    });
#endif
}

const Example kIdeWorkbenchExamples[] = {
    { "桌面菜单栏、组合工具栏、面包屑同级下拉与状态栏",
      "展示 DesktopMenuBar 多级下拉、ActionToolbar (Toggle/SplitButton/Spacer)、Breadcrumb 同级跳转菜单及 StatusBar（无顶边线/右键菜单/进度动画）。",
      demoMenuToolbarAndStatusBar,
      "DesktopMenuBar({ .items = &menus, .onCommand = onCmd });\n"
      "ActionToolbar({ .items = &tools, .onAction = onAct });\n"
      "StatusBar({ .items = &statusItems, .showTopBorder = false, .onContextMenu = onCtx });" },
    { "WorkspaceDock 四边工具窗（标题动作槽/Float 缩放/固定页签）与 CommandPalette",
      "演示单行工具窗标题动作槽、DockedUnpinned 自动收起、ToolMode::Float 边缘缩放、DockTab::pinned 固定页签与自定义右键菜单。",
      demoWorkspaceDockAndPalette,
      "ws->editorArea().setTabPinned(tabId, true);\n"
      "WorkspaceDock({ .model = ws, .renderToolHeaderActions = ..., .editorProps = { .buildTabContextMenu = ... } });" },
    { "Tree 层级导轨线/行内重命名与 Table 单元格内联编辑",
      "左栏支持缩进参考线与 F2 原地重命名，右栏展示 TableCellEditKind::Text 单击原地编辑提交。",
      demoTreeGuidesAndTableInlineEdit,
      "Tree({ .data = &nodes, .allowRename = ..., .onRename = ... });\n"
      "Table({ .columns = &cols, .editOnSingleClick = true, .onCellEditCommit = ... });" },
    { "双击修饰键快捷键录制（Double Shift）与全量 OS 系统偏好 / ChromeThemeMode",
      "演示 KeybindingRecorder::allowDoubleTap 录制双击修饰键，以及 Platform::systemPreferences() 实时感知深浅色/强调色/无障碍偏好与 Window::setChromeThemeMode()。",
      demoShortcutDoubleTapAndChromeMode,
      "KeybindingRecorder({ .allowDoubleTap = true, .onChange = onChord });\n"
      "const auto prefs = platform().systemPreferences();\n"
      "window().setChromeThemeMode(ChromeThemeMode::FollowTheme);" },
};

const ApiRow kIdeWorkbenchProps[] = {
    { "DesktopMenuBarProps::items", "const vector<MenuBarItem>*", "空", "顶栏及多级下拉菜单树，支持快捷键右对齐与键盘方向键导航" },
    { "ActionToolbarProps::items", "const vector<ToolbarItem>*", "空", "Button / Toggle / SplitButton / Separator / Spacer 五合一工具栏" },
    { "CommandPaletteProps::open / scopes", "bool / const vector*", "false", "支持驼峰/子序列匹配高亮、Tab 切分页与右侧预览插槽" },
    { "StatusBarProps::showTopBorder / onContextMenu", "bool / fn(Point)", "true / 空", "控制顶边分隔线显示并支持状态栏右键定制菜单" },
    { "WorkspaceDockProps::renderToolHeaderActions", "fn(const ToolWindowItem&)", "空", "在 28px 单行工具窗标题栏内联注入自定义图标动作按钮" },
    { "DockModel::setTabPinned / buildTabContextMenu", "bool / fn(tab, items)", "false / 空", "固定页签聚拢左侧且批量关闭跳过，支持业务扩展右键菜单" },
    { "KeybindingRecorderProps::allowDoubleTap", "bool", "false", "开启纯修饰键双击录制（如 Double Shift / Double Ctrl）" },
    { "WindowConfig::chromeThemeMode", "ChromeThemeMode", "FollowTheme", "窗口标题栏明暗策略（跟随主题 / 强制深色 / 强制浅色）" },
};

const Example kCodeMergeExamples[] = {
    { "流式 Inlay Hint、同步 Blame Gutter、Hover/光标 Popover 与升级补全",
      "演示 kStyleInlineFlow 行内推开布局与软换行、同号多 GutterMarker 叠加、annotationProvider Blame 列、onHover+Popover(rect) 悬停文档及 onKeyDown 命令扩展。",
      demoCodeIdeExtensions,
      "deco.styleFlags |= editor::kStyleInlineFlow;\n"
      "CodeEditor({ .annotationGutterWidth = 98.f, .annotationProvider = blameFn, .onHover = hoverFn, .onKeyDown = keyFn });\n"
      "Popover(popProps, ctrl->caretScreenRect(), quickFixSlot);" },
    { "CodeEditableDiffView 可编辑双栏对比 & 增量三路合并 CodeMergeView",
      "上方右侧直接绑定 EditorModel 实时编辑并支持中间 » 单事务还原与忽略空白；下方增量局部事务裁决冲突，保留手工修改并通过 CodeMergeController 查询标记。",
      demoEditableDiffAndIncrementalMerge,
      "CodeEditableDiffView({ .leftText = head, .rightModel = workingModel, .ignoreWhitespace = true });\n"
      "CodeMergeView({ .baseText = b, .localText = l, .remoteText = r, .controller = mergeCtrl });" },
};

const ApiRow kCodeMergeProps[] = {
    { "Decoration::styleFlags (kStyleInlineFlow)", "uint8_t", "0", "置位后 Widget 装饰作为行内流式占位推开源码并参与软换行与命中测试" },
    { "CodeEditorProps::onKeyDown", "fn(Event&, Controller&)->bool", "空", "焦点在编辑区且非 IME 态优先回调，支持宿主自定义快捷键与 executeCommand" },
    { "CodeEditorProps::onHover / annotationProvider", "fn / fn(size_t)", "空", "内置防抖悬停定位与同步折叠/软换行/Peek 对齐的 Blame 注解列" },
    { "CodeEditorController::caretScreenRect", "Rect()", "-", "返回主光标窗口客户区矩形，直接对接 Popover(props, anchorRect, content)" },
    { "CodeEditableDiffProps::rightModel", "shared_ptr<EditorModel>", "空", "右侧实时可编辑双栏对比视图，中间 » 按钮支持 Ctrl+Z 撤销还原" },
    { "CodeMergeProps::controller", "shared_ptr<CodeMergeController>", "空", "查询未解决冲突数、残留冲突标记并局部事务裁决，保留手工编辑" },
};

const char* const kIdeTokens[] = {
    "color.primary", "color.bg.card", "color.border.base", "radius.md",
};

}  // namespace

void RegisterIde(std::vector<DocSection>* out) {
    out->push_back(DocSection{
        .id = "ide-workbench",
        .group = "导航",
        .title = "开发工作台",
        .desc = "面向现代桌面 IDE 的核心壳层套件：DesktopMenuBar、ActionToolbar、CommandPalette、StatusBar、WorkspaceDock (Float) 与表格/树增强。",
        .intro = "聚合桌面 IDE 与现代工作台所需的高频壳层交互控件，全部使用纯 C++20 声明式 UI 实现，无缝融入亮/暗主题与多窗口拖放体系。",
        .points = "WorkspaceDock 四边 Stripe 工具窗、DockedUnpinned 抽屉与可拖拽 ToolMode::Float 浮窗\n"
                  "DesktopMenuBar 完整方向键与回车导航、ActionToolbar 工具栏与 Breadcrumb 同级下拉\n"
                  "CommandPalette 驼峰匹配高亮、作用域过滤及滚动跟随，StatusBar 支持不定态进度动画\n"
                  "Tree 层级导轨线/行尾标注/F2 重命名与 Table 单击行内编辑",
        .examples = kIdeWorkbenchExamples,
        .exampleCount = std::size(kIdeWorkbenchExamples),
        .props = kIdeWorkbenchProps,
        .propCount = std::size(kIdeWorkbenchProps),
        .tokens = kIdeTokens,
        .tokenCount = std::size(kIdeTokens),
        .status = "新增",
    });

    out->push_back(DocSection{
        .id = "ide-code-merge",
        .group = "文档",
        .title = "代码合并与对比",
        .desc = "代码编辑器 IDE 扩展能力展示：可编程 GutterMarker、Git Diff 竖条、CodePeekOverlay 行内预览与三路合并视图 CodeMergeView。",
        .intro = "在原有 CodeEditor 内核之上提供结构化的 IDE 扩展槽位与 LCS 三路合并算法，满足断点调试、定义内联预览与 Git 冲突解决场景。",
        .points = "CodeEditor 扩展：lineDiffProvider、gutterMarkers、onGutterClick 与 BlockGap 驱动的 CodePeekOverlay\n"
                  "CodeMergeView：基于 computeMerge3Way 的 Base / Local / Result / Remote 三路冲突对比与实时编辑",
        .examples = kCodeMergeExamples,
        .exampleCount = std::size(kCodeMergeExamples),
        .props = kCodeMergeProps,
        .propCount = std::size(kCodeMergeProps),
        .tokens = kIdeTokens,
        .tokenCount = std::size(kIdeTokens),
        .status = "新增",
    });
}

}  // namespace showcase
