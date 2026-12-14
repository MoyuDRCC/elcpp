// CodeEditor 声明式组件接口：对接 el_editor 引擎，支持语法高亮、多光标、代码折叠、软换行、查找替换、自动补全与诊断。
#pragma once

#include "el/core/composer.h"
#include "el/editor/diff.h"
#include "el/editor/document.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

namespace detail {
struct CodeEditorViewState;
}  // namespace detail

// 可跨 DockSpace / 独立 OS 窗口迁移的编辑器视图会话（保活滚动偏移、查找状态与字号缩放）
class EditorViewSession {
public:
    EditorViewSession();
    ~EditorViewSession();
    static std::shared_ptr<EditorViewSession> create() { return std::make_shared<EditorViewSession>(); }
    const std::shared_ptr<detail::CodeEditorViewState>& state() const { return state_; }

private:
    std::shared_ptr<detail::CodeEditorViewState> state_;
};

// 外部程序化控制句柄：允许宿主工具栏/命令面板直接触发查找、替换、跳行、补全、滚动定位、聚焦与字号缩放
class CodeEditorController {
public:
    CodeEditorController() = default;
    static std::shared_ptr<CodeEditorController> create() { return std::make_shared<CodeEditorController>(); }

    void openSearch(bool withReplace = false);
    void closeSearch();
    void openGotoLine();
    void triggerAutocomplete();
    void executeCommand(editor::EditorCommand cmd, bool keepCaretVisible = true);
    void scrollToLine(size_t oneBasedLine, bool center = true);
    // 跳转至目标行并显示短暂高亮带（holdMs 停留后在 fadeMs 内平滑渐隐，零重组）
    void flashLine(size_t oneBasedLine, int holdMs = 600, int fadeMs = 1400, bool center = true);
    void focus();
    void zoomIn();
    void zoomOut();
    void resetZoom();
    float zoomDelta() const;
    bool formatDocument();
    void insertSnippet(std::string_view snippet);
    bool isColumnSelectionMode() const;
    void setColumnSelectionMode(bool enabled);
    bool toggleColumnSelectionMode();
    bool attached() const { return !view_.expired(); }
    // 屏幕几何与视口查询（窗口客户区 DIP，用于光标锚定 Popover 与视口按需分析）
    Rect caretScreenRect() const;
    Rect lineScreenRect(size_t oneBasedLine) const;
    std::pair<size_t, size_t> visibleLogicalLineRange() const;

    // 仅供 CodeEditor 内部绑定当前视图状态
    void bindView(const std::shared_ptr<detail::CodeEditorViewState>& view);

private:
    std::weak_ptr<detail::CodeEditorViewState> view_;
    size_t pendingFlashLine_ = 0;
    int pendingFlashHoldMs_ = 600;
    int pendingFlashFadeMs_ = 1400;
    bool pendingFlashCenter_ = true;
};

struct CodeEditorTheme {
    Color background{};
    Color gutterBg{};
    Color gutterBorder{};
    Color lineNumber{};
    Color activeLineNumber{};
    Color activeLineBg{};
    Color selectionBg{};
    Color inactiveSelectionBg{};
    Color searchMatchBg{};
    Color activeSearchMatchBg{};
    Color selectionMatchBg{};
    Color bracketMatchBg{};
    Color bracketMatchBorder{};
    Color indentGuide{};
    Color foldPillBg{};
    Color foldPillText{};
    Color caret{};
    Color whitespace{};
    // 语法 Token 配色
    Color plain{};
    Color keyword{};
    Color controlKeyword{};
    Color type{};
    Color function{};
    Color property{};
    Color variable{};
    Color constant{};
    Color string{};
    Color comment{};
    Color number{};
    Color op{};
    Color punct{};
    Color preproc{};
    Color macro{};
    Color tag{};
    Color attribute{};
    Color heading{};
    Color link{};
    Color builtin{ 0u };  // alpha==0 时回退至 type 配色
    // 诊断严重度配色
    Color diagError{};
    Color diagWarning{};
    Color diagInfo{};
    Color diagHint{};
    Color activeIndentGuide{ 0u };  // alpha==0 时自动提亮 indentGuide
    Color rightMargin{ 0u };        // alpha==0 时自动基于 indentGuide 推导
    Color vcsAdded{ 0u };           // alpha==0 时取 #3FB950
    Color vcsModified{ 0u };        // alpha==0 时取 #3574F0
    Color vcsDeleted{ 0u };         // alpha==0 时取中性灰 #6F737A
};

// 内置高对比度明/暗两套编辑器配色（与 elcpp 主题无缝衔接）
const CodeEditorTheme& defaultCodeEditorTheme(bool dark);

enum class GutterDiffKind : uint8_t { None = 0, Added, Modified, Deleted };

struct GutterMarker {
    size_t line = 0;          // 1-based 行号
    std::wstring iconName{};  // 为空时绘制默认实心圆点（如断点）
    Color color{ 0u };        // alpha == 0 时按 Tk::kColorDanger 着色
    std::wstring tooltip{};
    uint64_t tag = 0;
};

// 同步自定义注解 Gutter 列条目（随滚动/折叠/软换行/Peek 像素级对齐，用于 Git Blame / 覆盖率）
struct GutterAnnotation {
    size_t line = 0;          // 1-based 逻辑行号
    std::wstring text;
    Color fgColor{ 0u };      // alpha == 0 时取主题 lineNumber
    Color bgColor{ 0u };      // alpha > 0 时绘制热力图/注解底色
    std::wstring tooltip{};
    uint64_t tag = 0;
};

struct CodeEditorHoverEvent {
    size_t byteOffset = 0;
    size_t line = 0;          // 1-based 逻辑行号
    size_t col = 0;           // 1-based UTF-8 列号
    Point screenDip{};        // 窗口客户区 DIP 坐标，可直接作为 Popover 锚点
    bool leaving = false;     // true 表示指针离开代码区/滚动/按键，宿主应关闭悬停浮层
};

struct CodePeekOverlay {
    size_t afterLogicalLine = 0;  // 0 表示隐藏，>0 表示插在该 1-based 逻辑行下方
    float height = 160.f;
    Slot content;
};

// 意图操作 / 快速修复灯泡（显示在 Gutter 固定槽位，零代码水平抖动）
struct IntentionBulb {
    size_t line = 0;          // 1-based 逻辑行号，0 表示隐藏
    bool isQuickFix = false;  // true=红/橙快速修复灯泡，false=经典黄灯泡
    std::wstring tooltip{};   // 悬停提示文案
};

struct EditorContextAction {
    std::wstring label;
    std::wstring shortcutHint;
    std::function<bool()> when;
    std::function<void()> onTrigger;
};

struct CodeEditorProps {
    std::shared_ptr<editor::EditorModel> model;   // 为空时组件内部自动托管一份模型
    std::wstring_view initialValue;               // model 为空时的初始文档文本
    const wchar_t* language = L"cpp";             // 语言标识（cpp/rust/go/python/ts/js/json/sql/html/css/yaml/sh/md/cmake...）
    const wchar_t* fontFamily = L"Cascadia Mono"; // 自动探测等宽并回退 Consolas / Courier New
    float fontSize = 13.f;
    float lineHeight = 20.f;
    bool framed = true;
    bool readOnly = false;
    bool showLineNumbers = true;
    size_t lineNumberStart = 1;                   // 行号显示起始值（默认 1，供代码片段预览显示真实文件行号）
    bool showFoldGutter = true;
    bool showIndentGuides = true;
    bool highlightActiveLine = true;
    bool highlightBracketMatch = true;
    bool highlightSelectionMatches = true;
    bool showWhitespace = false;
    bool wordWrap = false;
    bool enableSearch = true;
    bool enableAutocomplete = true;
    bool cursorBlink = true;
    bool smoothScrolling = true;
    bool smoothCaret = true;
    int rightMarginColumn = 0;                    // >0 时绘制右侧列参考线（如 120）
    bool ctrlClickLink = false;                   // true 时按 IDEA 模式：Ctrl+Click 触发跳转定义，Alt+Shift+Click 添加多光标
    std::function<void(size_t oneBasedLine, size_t oneBasedCol)> onSymbolClick;
    std::function<void(std::string_view copiedUtf8)> onCopyText;
    int tabSize = 4;
    const CodeEditorTheme* theme = nullptr;       // 为空时自动跟随 Theme::current().dark()
    std::function<void(std::wstring_view)> onChange;
    std::function<void()> onSave;
    // 光标/选区变更回调（仅在订阅时触发，不影响默认零重组性能）
    std::function<void(size_t line, size_t col, size_t cursorCount)> onCursorChange;
    // 右侧代码缩略图（Minimap）：矢量色条直绘（0 TextShaper 开销），支持点击跳转与滑块拖拽
    bool showMinimap = false;
    float minimapWidth = 84.f;
    // 外部程序化控制句柄（可选，由 CodeEditorController::create() 创建）
    std::shared_ptr<CodeEditorController> controller;
    // 可选视图会话（用于标签跨窗口拖出/回嵌时保活滚动与交互状态）
    std::shared_ptr<EditorViewSession> session;
    // 文件拖放回调（窗口外拖入源码文件时触发）
    std::function<void(const std::vector<std::wstring>&)> onDropFiles;
    // 彩虹括号配对着色（按嵌套深度循环着色 ()[]{}）
    bool bracketPairColorization = true;
    // Sticky Scroll 顶部吸顶作用域（滚动时在视口顶部固定显示所属 namespace/class/函数头）
    bool stickyScroll = false;
    // 垂直滚动条概览标尺（显示诊断错误/警告、搜索命中与光标位置色条）
    bool showOverviewRuler = true;

    // ---- 可编程 IDE 扩展：Git Diff 条 / 断点图标栏 / Inlay Hint / 超链接 / 内联 Peek 缝隙 ----
    std::function<GutterDiffKind(size_t oneBasedLine)> lineDiffProvider;
    const std::vector<GutterMarker>* gutterMarkers = nullptr;
    // columnKind: 0=行号或标记列, 1=Git Diff 竖条, 2=折叠箭头
    std::function<void(size_t oneBasedLine, int columnKind)> onGutterClick;
    // 自定义 Action 标记点击（如 Run main/Test/Override，tag!=0）：返回 true 表示已消费，不触发行断点切换
    std::function<bool(size_t oneBasedLine, const GutterMarker& marker, Rect anchorRect)> onGutterMarkerClick;
    // Gutter 右键回调（返回 true 时阻止内置编辑区右键菜单，供宿主弹出断点配置等浮层）
    std::function<bool(size_t oneBasedLine, int columnKind, Rect anchorRect)> onGutterContextMenu;
    std::function<void(size_t offset, const editor::Decoration& deco)> onWidgetClick;
    std::function<void(size_t offset, const editor::Decoration& deco)> onLinkClick;
    const CodePeekOverlay* peekOverlay = nullptr;
    // 焦点位于编辑区且非 IME 组合态时在内置键位之前回调；返回 true 表示宿主已接管消费
    std::function<bool(const Event& e, CodeEditorController& ctrl)> onKeyDown;
    // 鼠标停驻悬停（内置 hoverDelayMs 防抖；滚动/按键/移出代码区自动发 leaving=true）
    int hoverDelayMs = 300;
    std::function<void(const CodeEditorHoverEvent&)> onHover;
    // 视口可见逻辑行范围变化通知（内置 150ms 防抖，用于按视口拉取 Inlay Hints / Semantic Tokens）
    std::function<void(size_t firstLine, size_t lastLine)> onVisibleRangeChanged;
    // 同步自定义注解 Gutter 列（>0 时在行号左侧绘制并随折叠/软换行/Peek 同步对齐）
    float annotationGutterWidth = 0.f;
    std::function<std::optional<GutterAnnotation>(size_t oneBasedLine)> annotationProvider;
    std::function<void(size_t oneBasedLine, uint64_t tag)> onAnnotationClick;
    std::function<bool(size_t oneBasedLine, uint64_t tag, Rect anchorRect)> onAnnotationContextMenu;
    // 补全侧边文档栏与延迟解析（对应 LSP completionItem/resolve）
    bool showCompletionDocs = true;
    std::function<void(const editor::CompletionItem& item, std::function<void(std::string resolvedDoc)> onResolved)>
        onResolveCompletionDoc;
    // 扩展补全延迟解析：可同时回填文档与附加编辑（如 #include 自动导入）
    std::function<void(const editor::CompletionItem& item,
                       std::function<void(std::string resolvedDoc, std::vector<editor::TextEditRange> resolvedEdits)>
                           onResolved)>
        onResolveCompletionFull;
    // 意图/快速修复灯泡（注册 onIntentionBulbClick 时固定预留 Gutter 槽位，切行零抖动）
    IntentionBulb intentionBulb{};
    std::function<void(size_t oneBasedLine, Rect anchorRect)> onIntentionBulbClick;
    // 列选择模式（Alt+Shift+Insert 切换）：开启后左键拖拽与 Shift+方向键按矩形块多光标选区
    bool columnSelectionMode = false;
    std::function<void(bool enabled)> onColumnSelectionModeChanged;

    // 格式化扩展与自定义右键动作（仅当已注册对应格式化器时才展示右键“格式化文档”）
    const wchar_t* formatProfile = nullptr;
    std::function<void(std::wstring_view error)> onFormatError;
    std::vector<EditorContextAction> contextActions;
};

void CodeEditor(const CodeEditorProps& props, Modifier m = {});

namespace detail {
struct CodeMergeState;
struct CodeDiffTarget;
}  // namespace detail

// 三路合并控制器：外部可查询未解决冲突数、残留冲突标记并驱动冲突导航
class CodeMergeController {
public:
    static std::shared_ptr<CodeMergeController> create() { return std::make_shared<CodeMergeController>(); }
    size_t totalConflicts() const;
    size_t unresolvedConflicts() const;
    bool hasConflictMarkers() const;  // 检测结果文档中是否残留 <<<<<<< / ======= / >>>>>>>
    std::wstring resultText() const;  // 读取当前结果编辑器实时完整文本（避免宿主草稿滞后）
    void jumpToNextConflict();
    void jumpToPrevConflict();
    void resolveAllLeft();
    void resolveAllRight();

    void bindState(std::weak_ptr<detail::CodeMergeState> st) { state_ = std::move(st); }

private:
    std::weak_ptr<detail::CodeMergeState> state_;
};

// 三路合并视图：Local（只读） | Result（可编辑结果） | Remote（只读）
struct CodeMergeProps {
    std::wstring_view baseText;
    std::wstring_view localText;
    std::wstring_view remoteText;
    const wchar_t* localTitle = L"本地更改 (Local)";
    const wchar_t* resultTitle = L"合并结果 (Result)";
    const wchar_t* remoteTitle = L"远端更改 (Remote)";
    const wchar_t* language = L"cpp";
    const wchar_t* fontFamily = L"Cascadia Mono";
    float fontSize = 12.5f;
    float lineHeight = 20.f;
    bool showLineNumbers = true;
    bool framed = true;
    bool showToolbar = true;
    int tabSize = 4;
    const CodeEditorTheme* theme = nullptr;
    std::function<void(std::wstring resultText)> onResultChange;
    std::shared_ptr<CodeMergeController> controller;
    // 工具栏末尾可选扩展插槽（如宿主自定义“应用合并结果”按钮）
    std::function<void()> toolbarTrailingSlot;
};

void CodeMergeView(const CodeMergeProps& props, Modifier m = {});

// 只读或可编辑双栏 Diff 的外部控制句柄：支持外部查询变更块数/当前块并跳转到上/下/指定 Hunk
class CodeDiffController {
public:
    static std::shared_ptr<CodeDiffController> create() { return std::make_shared<CodeDiffController>(); }

    size_t hunkCount() const;
    int activeHunkIndex() const;
    bool jumpToHunk(size_t index);
    bool nextHunk();
    bool prevHunk();

    void bindTarget(std::weak_ptr<detail::CodeDiffTarget> target) { target_ = std::move(target); }

private:
    std::weak_ptr<detail::CodeDiffTarget> target_;
};

// 只读代码对比视图：支持双栏并排（Side-by-Side）与统一单栏（Unified）、语法高亮、行内字符级差异高亮与上下文折叠
struct CodeDiffProps {
    std::wstring_view leftText;
    std::wstring_view rightText;
    const wchar_t* leftTitle = L"原文件";
    const wchar_t* rightTitle = L"修改后";
    const wchar_t* language = L"cpp";
    const wchar_t* fontFamily = L"Cascadia Mono";
    float fontSize = 12.5f;
    float lineHeight = 20.f;
    bool sideBySide = true;           // true=双栏并排，false=统一单栏
    bool collapseUnchanged = false;   // 折叠长段未变更代码为可点击展开条
    int contextLines = 3;             // 折叠时每个变更块前后保留的上下文行数
    bool ignoreWhitespace = false;    // 忽略全部空白字符差异
    bool showHeader = true;           // 顶栏显示文件名与 +新增/-删除/~修改 统计徽章
    bool showLineNumbers = true;
    bool framed = true;
    int tabSize = 4;
    const CodeEditorTheme* theme = nullptr;
    std::shared_ptr<CodeDiffController> controller;
};

void CodeDiffView(const CodeDiffProps& props, Modifier m = {});

// 可编辑双栏 Diff 的变更块动作回调参数
struct DiffHunkActionEvent {
    size_t hunkIndex = 0;
    size_t leftStartLine = 0;   // 1-based，左侧块首行（纯新增块为 0）
    size_t leftLineCount = 0;
    size_t rightStartLine = 0;  // 1-based，右侧块首行（纯删除块为插入基准行后）
    size_t rightLineCount = 0;
};

// 可编辑双栏 Diff 中间栏自定义 Hunk 按钮（如 Stage / Revert，最多 3 个）
struct DiffHunkButton {
    std::wstring key;       // 动作键（如 L"stage" / L"revert"）
    std::wstring iconName;  // 内置矢量图标名（如 L"plus" / L"undo-2"）
    std::wstring tooltip;   // 悬停提示文案
};

// 可编辑双栏代码对比视图：左只读基线 + 中间 Hunk 操作栏 + 右实时可编辑 CodeEditor
struct CodeEditableDiffProps {
    std::wstring_view leftText;
    std::shared_ptr<editor::EditorModel> rightModel;  // 直接绑定右侧可编辑模型，支持实时编辑与 Ctrl+Z
    const wchar_t* leftTitle = L"HEAD";
    const wchar_t* rightTitle = L"Working Tree";
    const wchar_t* language = L"cpp";
    const wchar_t* fontFamily = L"Cascadia Mono";
    float fontSize = 12.5f;
    float lineHeight = 20.f;
    bool ignoreWhitespace = false;
    bool showHeader = true;
    bool showLineNumbers = true;
    bool framed = true;
    bool readOnly = false;
    int tabSize = 4;
    const CodeEditorTheme* theme = nullptr;
    // 未提供时默认用单事务把左侧块内容覆写到 rightModel（支持 Ctrl+Z 撤销）
    std::function<void(const DiffHunkActionEvent&)> onApplyLeftToRight;
    // 可选：多动作 Hunk 按钮列表（为空时保持默认 ">>" 与 onApplyLeftToRight 行为）
    const std::vector<DiffHunkButton>* hunkButtons = nullptr;
    std::function<void(const DiffHunkActionEvent& ev, std::wstring_view actionKey)> onHunkButtonClick;
    // 右侧可编辑面板 Ctrl+S 保存回调
    std::function<void()> onSave;
    std::shared_ptr<CodeDiffController> controller;
    // Partial Commit（按行/按块勾选纳入提交）支持：在中间 Hunk 栏右侧绘制复选框并响应点击切换
    bool showIncludeCheckboxes = false;
    std::function<bool(size_t rightOneBasedLine)> isLineIncluded;
    std::function<bool(const DiffHunkActionEvent& ev)> isHunkIncluded;  // 纯删除块或块级模式勾选态查询
    std::function<void(size_t rightOneBasedLine)> onToggleLineIncluded;
    std::function<void(const DiffHunkActionEvent& ev)> onToggleHunkIncluded;
    // 右侧可编辑面板列选择模式联动
    bool columnSelectionMode = false;
    std::function<void(bool enabled)> onColumnSelectionModeChanged;
};

void CodeEditableDiffView(const CodeEditableDiffProps& props, Modifier m = {});

}  // namespace el::ui
