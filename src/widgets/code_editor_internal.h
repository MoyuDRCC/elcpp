// CodeEditor 与 CodeDiffView 内部共享状态、排版缓存与 UTF-8/Tab 几何工具。
#pragma once

#include "code_scrollbar.h"
#include "el/core/animation.h"
#include "el/widgets/code_editor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::ui::detail {

inline constexpr float kEditorPadY = 6.f;
inline constexpr float kEditorCodePadLeft = 8.f;

inline int codepointColsInEditor(uint32_t cp) {
    if ((cp >= 0x1100u && cp <= 0x115Fu) || (cp >= 0x2E80u && cp <= 0xA4CFu) ||
        (cp >= 0xAC00u && cp <= 0xD7A3u) || (cp >= 0xF900u && cp <= 0xFAFFu) ||
        (cp >= 0xFE10u && cp <= 0xFE6Fu) || (cp >= 0xFF00u && cp <= 0xFF60u) ||
        (cp >= 0xFFE0u && cp <= 0xFFE6u) || (cp >= 0x1F300u && cp <= 0x1FAFFu)) {
        return 2;
    }
    return 1;
}

inline uint32_t decodeUtf8Editor(std::string_view s, size_t pos, size_t* outLen = nullptr) {
    if (pos >= s.size()) {
        if (outLen) *outLen = 0;
        return 0;
    }
    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80u) {
        if (outLen) *outLen = 1;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6) | static_cast<uint32_t>(b1 & 0x3Fu);
        if ((b1 & 0xC0u) == 0x80u && cp >= 0x80u) {
            if (outLen) *outLen = 2;
            return cp;
        }
    } else if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        const unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
                            (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
                            static_cast<uint32_t>(b2 & 0x3Fu);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && cp >= 0x800u && (cp < 0xD800u || cp > 0xDFFFu)) {
            if (outLen) *outLen = 3;
            return cp;
        }
    } else if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const unsigned char b1 = static_cast<unsigned char>(s[pos + 1]);
        const unsigned char b2 = static_cast<unsigned char>(s[pos + 2]);
        const unsigned char b3 = static_cast<unsigned char>(s[pos + 3]);
        const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18) |
                            (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                            (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
                            static_cast<uint32_t>(b3 & 0x3Fu);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u &&
            cp >= 0x10000u && cp <= 0x10FFFFu) {
            if (outLen) *outLen = 4;
            return cp;
        }
    }
    if (outLen) *outLen = 1;
    return 0xFFFDu;
}

inline int advanceVisualColsInUtf8(std::string_view utf8, int startCol, int tabSize) {
    int col = startCol;
    size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == '\t') {
            col += tabSize - (col % tabSize);
            ++i;
            continue;
        }
        size_t len = 1;
        const uint32_t cp = decodeUtf8Editor(utf8, i, &len);
        col += codepointColsInEditor(cp);
        i += len;
    }
    return col;
}

inline size_t byteOffsetForVisualCol(std::string_view lineText, int targetCol, int tabSize,
                                     int* outActualCol = nullptr) {
    int col = 0;
    size_t i = 0;
    while (i < lineText.size() && col < targetCol) {
        const unsigned char b0 = static_cast<unsigned char>(lineText[i]);
        if (b0 == '\t') {
            const int step = tabSize - (col % tabSize);
            if (col + step > targetCol) break;
            col += step;
            ++i;
            continue;
        }
        size_t len = 1;
        const uint32_t cp = decodeUtf8Editor(lineText, i, &len);
        const int w = codepointColsInEditor(cp);
        if (col + w > targetCol) break;
        col += w;
        i += len;
    }
    if (outActualCol) *outActualCol = col;
    return i;
}

// 展开 UTF-8 子串中的 Tab 为空格，并同步构建 byteToWide / wideToByte 双向映射与 Tab 区间表
inline void expandUtf8ToWideWithMap(std::string_view utf8, int startCol, int tabSize, std::wstring& outWide,
                                    std::vector<int>& byteToWide, std::vector<size_t>& wideToByte,
                                    std::vector<std::pair<int, int>>* tabWideSpans = nullptr,
                                    int* outEndCol = nullptr) {
    outWide.clear();
    outWide.reserve(utf8.size());
    byteToWide.assign(utf8.size() + 1, 0);
    wideToByte.clear();
    wideToByte.reserve(utf8.size() + 1);
    if (tabWideSpans) tabWideSpans->clear();

    int col = startCol;
    size_t i = 0;
    while (i < utf8.size()) {
        const int wStart = static_cast<int>(outWide.size());
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 == '\t') {
            byteToWide[i] = wStart;
            const int spaces = tabSize - (col % tabSize);
            for (int s = 0; s < spaces; ++s) {
                outWide.push_back(L' ');
                wideToByte.push_back(i);
            }
            if (tabWideSpans) tabWideSpans->emplace_back(wStart, wStart + spaces);
            col += spaces;
            ++i;
            continue;
        }
        size_t len = 1;
        uint32_t cp = decodeUtf8Editor(utf8, i, &len);
        for (size_t k = 0; k < len; ++k) byteToWide[i + k] = wStart;
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp <= 0xFFFFu) {
                outWide.push_back(static_cast<wchar_t>(cp));
                wideToByte.push_back(i);
            } else {
                cp -= 0x10000u;
                outWide.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
                wideToByte.push_back(i);
                outWide.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
                wideToByte.push_back(i);
            }
        } else {
            outWide.push_back(static_cast<wchar_t>(cp));
            wideToByte.push_back(i);
        }
        col += codepointColsInEditor(cp);
        i += len;
    }
    byteToWide[utf8.size()] = static_cast<int>(outWide.size());
    wideToByte.push_back(utf8.size());
    if (outEndCol) *outEndCol = col;
}

inline Color resolveEditorTokenColor(editor::TokenKind kind, const CodeEditorTheme& t) {
    switch (kind) {
        case editor::TokenKind::Keyword: return t.keyword;
        case editor::TokenKind::ControlKeyword: return t.controlKeyword;
        case editor::TokenKind::Type: return t.type;
        case editor::TokenKind::Function: return t.function;
        case editor::TokenKind::Property: return t.property;
        case editor::TokenKind::Variable: return t.variable;
        case editor::TokenKind::Constant: return t.constant;
        case editor::TokenKind::String:
        case editor::TokenKind::Escape: return t.string;
        case editor::TokenKind::Comment: return t.comment;
        case editor::TokenKind::Number: return t.number;
        case editor::TokenKind::Operator: return t.op;
        case editor::TokenKind::Punct: return t.punct;
        case editor::TokenKind::Preproc: return t.preproc;
        case editor::TokenKind::Macro: return t.macro;
        case editor::TokenKind::Tag: return t.tag;
        case editor::TokenKind::Attribute: return t.attribute;
        case editor::TokenKind::Heading: return t.heading;
        case editor::TokenKind::Link: return t.link;
        case editor::TokenKind::Builtin: return t.builtin.a() > 0 ? t.builtin : t.type;
        case editor::TokenKind::Plain:
        default: return t.plain;
    }
}

struct CachedTokenRun {
    float x = 0.f;
    editor::TokenKind kind = editor::TokenKind::Plain;
    uint8_t style = 0;
    int8_t bracketDepth = -1;  // -1=普通Token, 0..5=彩虹括号嵌套层, 6=未匹配括号
    uint32_t semanticFgColor = 0;  // 非 0 时覆盖主题配色（外部 LSP 语义配色）
    std::unique_ptr<TextLayout> layout;
};

struct HitDecorationRect {
    Rect rect;
    size_t offset = 0;
    editor::Decoration deco;
};

// 行内流式占位挂件缓存（推开后续源码并参与正反向像素↔字节坐标映射）
struct CachedInlineWidget {
    size_t relByte = 0;          // 相对逻辑行首的字节偏移
    int16_t startSide = 0;
    float baseX = 0.f;           // 挂件插入前的逻辑文本 X（不含后续行内偏移）
    float x = 0.f;               // 药丸绘制左缘 X（含之前所有行内挂件的累计推挤量 + 左边距）
    float pillW = 0.f;           // 药丸自身像素宽
    float advance = 0.f;         // 占据的总水平步进（pillW + 左右外边距）
    std::wstring text;
    editor::Decoration deco;
};

struct CachedVisualLine {
    uint64_t keyHash = 0;
    size_t subRelStartByte = 0;   // 本视觉子行起点（相对逻辑行首字节）
    int subStartCol = 0;          // 本视觉子行起始视觉列
    size_t windowStartByte = 0;   // 水平裁剪窗口起点（相对逻辑行首字节）
    size_t windowEndByte = 0;     // 水平裁剪窗口终点（相对逻辑行首字节）
    int windowEndCol = 0;         // 水平裁剪窗口终点视觉列
    float windowOriginX = 0.f;
    std::wstring expandedWide;
    std::vector<int> byteToWide;
    std::vector<size_t> wideToByte;
    std::vector<std::pair<int, int>> tabWideSpans;
    std::unique_ptr<TextLayout> baseLayout;
    std::vector<CachedTokenRun> runs;
    std::vector<CachedInlineWidget> inlineWidgets;
    float totalInlineAdvance = 0.f;
    float lineWidth = 0.f;
    uint64_t lastUsedTick = 0;
};

struct CodeEditorViewState {
    std::shared_ptr<editor::EditorModel> model;
    bool ownsModel = false;
    bool initialized = false;

    // 高度树与缓存版本号
    editor::HeightMap heightMap;
    uint64_t heightMapRev = 0;
    bool heightMapWrap = false;
    int heightMapWrapCols = 0;
    int heightMapTabSize = 4;
    float heightMapLineHeight = 20.f;

    // 字体与等宽单元格度量（使用 Theme 驻留族名指针，跨帧与全局 LRU 安全）
    const wchar_t* resolvedFont = nullptr;
    std::wstring requestedFamily;
    float cellW = 7.8f;
    float fontSize = 13.f;
    float dpiScale = 1.f;
    uint64_t fontEpoch = 1;

    // 模型多视图安全变更订阅令牌
    uint64_t modelListenerToken = 0;
    editor::EditorModel* boundListenerModel = nullptr;

    // 滚动与交互状态
    float scrollX = 0.f;
    float scrollY = 0.f;
    float targetScrollX = 0.f;
    float targetScrollY = 0.f;
    float scrollVelX = 0.f;
    float scrollVelY = 0.f;
    bool hasTargetScrollX = false;
    bool hasTargetScrollY = false;
    double lastScrollAnimMs = 0.0;
    float maxContentWidth = 0.f;
    uint64_t maxWidthRev = 0;
    float zoomDelta = 0.f;
    bool focused = false;
    bool caretVisible = true;
    uint64_t blinkSeq = 0;
    bool blinkTimerPending = false;
    bool pendingScrollToCaret = false;
    float caretDrawX = -1.f;
    float caretDrawY = -1.f;
    double caretAnimLastMs = 0.0;
    size_t caretDrawDocRev = 0;

    // 指针拖拽与双击/三击
    bool draggingText = false;
    bool draggingColumn = false;
    CodeScrollBarAxis vBar;
    CodeScrollBarAxis hBar;
    bool draggingMinimap = false;
    Rect lastMinimapRect{};
    size_t colAnchorLine = 1;
    int colAnchorCol = 0;
    size_t colHeadLine = 1;
    int colHeadCol = 0;
    bool colBlockActive = false;
    bool columnSelectionMode = false;
    bool lastPropColumnSelectionMode = false;
    double lastClickMs = 0.0;
    Point lastClickPos{};
    int clickCount = 0;
    int hoverGutterLine = -1;
    bool hoverIntentionBulb = false;
    Rect lastIntentionBulbRect{};
    size_t intentionBulbLineSince = 0;
    double intentionBulbSetMs = 0.0;
    int hoverStickyIdx = -1;
    size_t ctrlHoverWordFrom = 0;
    size_t ctrlHoverWordTo = 0;
    std::vector<std::wstring> searchHistory;

    // IME
    std::wstring composition;
    wchar_t pendingHighSurrogate = 0;

    // 可视行本地排版缓存与词法复用缓冲
    std::unordered_map<uint64_t, CachedVisualLine> lineCache;
    std::vector<editor::TokenSpan> scratchTokens;
    std::vector<editor::TokenSpan> minimapTokens;
    uint64_t cacheTick = 0;

    // 查找 / 替换 / 跳转行浮层
    bool searchOpen = false;
    bool replaceOpen = false;
    bool gotoLineOpen = false;
    bool pendingSearchFocus = false;
    bool pendingGotoFocus = false;
    editor::SearchOptions searchOpt;
    editor::SearchResult searchRes;
    int activeMatchIdx = -1;
    uint64_t searchBuiltRev = 0;
    std::wstring searchQueryWide;
    std::wstring replaceWide;
    std::wstring gotoLineWide;

    // 自动补全浮层
    bool acOpen = false;
    uint64_t acGeneration = 0;
    size_t acReplaceFrom = 0;
    std::vector<editor::ScoredCompletion> acItems;
    int acSelected = 0;
    int acResolvedIdx = -1;
    Rect acCaretWindowRect{};

    // 鼠标停驻悬停与视口变更防抖状态
    uint64_t hoverTicket = 0;
    bool hoverActive = false;
    Point hoverPendingWinPos{};
    Point hoverPendingLocalPos{};
    uint64_t visRangeTicket = 0;
    size_t lastVisibleFirstLine = 0;
    size_t lastVisibleLastLine = 0;
    size_t pendingVisFirstLine = 0;
    size_t pendingVisLastLine = 0;

    // 诊断悬停气泡
    bool diagTipOpen = false;
    editor::Diagnostic hoverDiag{};
    Point diagTipPos{};
    size_t hoverDiagIndex = SIZE_MAX;

    // 右键上下文菜单
    bool ctxMenuOpen = false;
    Point ctxMenuPos{};
    size_t ctxMenuLine = 1;
    int ctxMenuHover = -1;

    // Snippet 占位符跳转会话
    bool snippetActive = false;
    std::vector<std::pair<size_t, size_t>> snippetStops;
    size_t snippetStopIdx = 0;

    // Sticky Scroll 作用域缓存
    uint64_t stickyCacheRev = 0;
    size_t stickyCacheTopLine = 0;
    std::vector<editor::StickyScopeLine> stickyScopes;
    Rect lastStickyRect{};

    // 跳转行短暂高亮带（支持首帧布局完成后延迟消费）
    size_t flashLine = 0;
    double flashStartMs = 0.0;
    int flashHoldMs = 600;
    int flashFadeMs = 1400;
    size_t pendingFlashLine = 0;
    bool pendingFlashCenter = true;

    // 回调与配置快照
    std::function<void(std::wstring_view)> onChange;
    std::function<void()> onSave;
    std::function<void(size_t line, size_t col, size_t cursorCount)> onCursorChange;
    std::function<void(const std::vector<std::wstring>&)> onDropFiles;
    std::function<GutterDiffKind(size_t oneBasedLine)> lineDiffProvider;
    std::vector<GutterMarker> gutterMarkers;
    std::function<void(size_t oneBasedLine, int columnKind)> onGutterClick;
    std::function<bool(size_t oneBasedLine, const GutterMarker& marker, Rect anchorRect)> onGutterMarkerClick;
    std::function<bool(size_t oneBasedLine, int columnKind, Rect anchorRect)> onGutterContextMenu;
    // 视图独占装饰层（不污染共享 EditorModel::customDecorations，供 EditableDiff 高亮等场景使用）
    editor::RangeSet viewDecorations;
    size_t lineNumberStart = 1;
    std::function<void(size_t offset, const editor::Decoration& deco)> onWidgetClick;
    std::function<void(size_t offset, const editor::Decoration& deco)> onLinkClick;
    std::function<bool(const Event& e, CodeEditorController& ctrl)> onKeyDown;
    std::weak_ptr<CodeEditorController> boundController;
    int hoverDelayMs = 300;
    std::function<void(const CodeEditorHoverEvent&)> onHover;
    std::function<void(size_t firstLine, size_t lastLine)> onVisibleRangeChanged;
    float annotationGutterWidth = 0.f;
    std::function<std::optional<GutterAnnotation>(size_t oneBasedLine)> annotationProvider;
    std::function<void(size_t oneBasedLine, uint64_t tag)> onAnnotationClick;
    std::function<bool(size_t oneBasedLine, uint64_t tag, Rect anchorRect)> onAnnotationContextMenu;
    bool showCompletionDocs = true;
    std::function<void(const editor::CompletionItem&, std::function<void(std::string)>)> onResolveCompletionDoc;
    std::function<void(const editor::CompletionItem&,
                       std::function<void(std::string, std::vector<editor::TextEditRange>)>)>
        onResolveCompletionFull;
    IntentionBulb intentionBulb{};
    std::function<void(size_t oneBasedLine, Rect anchorRect)> onIntentionBulbClick;
    // 内部垂直滚动同步钩子（供 CodeEditableDiffView 零延迟同步左右卷动与中间 Hunk 栏）
    std::function<void(float)> onScrollYChangedInternal;
    size_t peekLine = 0;
    float peekHeight = 0.f;
    std::vector<HitDecorationRect> frameWidgets;
    std::vector<HitDecorationRect> frameLinks;
    bool cursorBlinkEnabled = true;
    bool smoothScrolling = true;
    bool smoothCaret = true;
    int rightMarginColumn = 0;
    bool ctrlClickLink = false;
    std::function<void(size_t oneBasedLine, size_t oneBasedCol)> onSymbolClick;
    std::function<void(std::string_view copiedUtf8)> onCopyText;
    std::function<void(bool enabled)> onColumnSelectionModeChanged;
    bool wordWrap = false;
    bool readOnly = false;
    bool enableSearch = true;
    bool enableAutocomplete = true;
    bool bracketPairColorization = true;
    int tabSize = 4;
    float baseFontSize = 13.f;
    float lineHeight = 20.f;
    NodeRef lastNodeRef{};
    Rect lastBounds{};
    Rect lastCodeArea{};
    float lastGutterW = 54.f;
    std::string languageName = "cpp";
    std::string formatProfile;
    std::function<void(std::wstring_view)> onFormatError;
    std::vector<EditorContextAction> contextActions;
};

struct CodeEditorVisual : VisualBase {
    std::shared_ptr<CodeEditorViewState> st;
    CodeEditorTheme theme;
    bool followSystemTheme = true;
    std::wstring fontFamily = L"Cascadia Mono";
    float fontSize = 13.f;
    float lineHeight = 20.f;
    bool framed = true;
    bool showLineNumbers = true;
    bool showFoldGutter = true;
    bool showIndentGuides = true;
    bool highlightActiveLine = true;
    bool highlightBracketMatch = true;
    bool highlightSelectionMatches = true;
    bool showWhitespace = false;
    bool showMinimap = false;
    float minimapWidth = 84.f;
    bool bracketPairColorization = true;
    bool stickyScroll = false;
    bool showOverviewRuler = true;
    int rightMarginColumn = 0;
};

// 排版、命中测试与滚动控制（定义于 code_editor_layout.cpp）
double editorMonotonicMs();
FontSpec makeEditorMonoFont(const wchar_t* family, float size, int weight = 400, bool italic = false);
void ensureEditorMonoMetrics(CodeEditorViewState& st, std::wstring_view requestedFamily, float fontSize, float dpiScale);
void ensureEditorHeightMap(CodeEditorViewState& st, float codeAreaW);
float computeEditorGutterWidth(const CodeEditorViewState& st, bool showLineNumbers, bool showFoldGutter,
                               bool hasMarkers = false, bool hasDiffBar = false, float annotationW = 0.f,
                               bool reserveBulbSlot = false);
constexpr uint64_t kActionGutterMarkerTagMin = 100ull;
inline bool hasDualGutterMarkers(const std::vector<GutterMarker>& markers) {
    bool hasBase = false;
    bool hasAction = false;
    for (const auto& m : markers) {
        if (m.tag >= kActionGutterMarkerTagMin) hasAction = true;
        else hasBase = true;
        if (hasBase && hasAction) return true;
    }
    return false;
}
bool dispatchGutterMarkerClick(const CodeEditorViewState& st, size_t oneBasedLine, float winX, float rowY);
bool dispatchGutterContextMenu(CodeEditorViewState& st, bool showFoldGutter, Point winPos);
const CachedVisualLine& getOrBuildEditorVisualLine(CodeEditorViewState& st, const editor::VisualLineRef& vref,
                                                   const editor::LineInfo& li, float viewW, bool isSticky = false);
float xForByteInVisualLine(const CachedVisualLine& cached, const editor::LineInfo& li, size_t bytePos,
                           int tabSize, float cellW);
size_t hitTestEditorDocPos(CodeEditorViewState& st, Point localPos, size_t* outLogicalLine = nullptr,
                           int* outVisualCol = nullptr);
Rect editorCaretLocalRectForPos(CodeEditorViewState& st, size_t bytePos);
void syncEditorImePosition(CodeEditorViewState& st);
Size measureCodeEditor(const void* raw, const Constraints& c);
void ensurePrimaryCaretVisible(CodeEditorViewState& st);
void scrollEditorToLine(CodeEditorViewState& st, size_t oneBasedLine, bool center);
bool applyEditorZoom(CodeEditorViewState& st, float baseFontSize, float stepDelta, bool reset = false);
void restartCaretBlink(const std::shared_ptr<CodeEditorViewState>& st);
bool handleCodeEditorKeyDown(const std::shared_ptr<CodeEditorViewState>& st, float baseFontSize, Event& e);
void applyColumnBoxSelection(CodeEditorViewState& st, size_t anchorLine, int anchorCol, size_t headLine, int headCol);
bool setEditorColumnSelectionMode(CodeEditorViewState& st, bool enabled, bool notify = true);

// 绘制入口（定义于 code_editor_paint.cpp）
void drawCodeEditor(const void* raw, Canvas& c);

// 浮层辅助（定义于 code_editor_overlays.cpp）
void refreshSearchResults(CodeEditorViewState& st, bool jumpToNearest);
void jumpToSearchMatch(CodeEditorViewState& st, int delta);
void triggerAutocomplete(CodeEditorViewState& st, bool explicitTrigger, char triggerChar = '\0');
bool commitAutocomplete(CodeEditorViewState& st);
bool advanceSnippetStop(CodeEditorViewState& st, int delta);
void emitCodeEditorOverlays(const std::shared_ptr<CodeEditorViewState>& st, NodeRef editorNode,
                            const CodeEditorTheme& theme);

// 控制器扩展操作与属性同步（定义于 code_editor_controller.cpp）
void syncCodeEditorExtraProps(CodeEditorViewState& st, const CodeEditorProps& props);
bool formatCodeEditorDocument(CodeEditorViewState& st);
void insertCodeEditorSnippet(CodeEditorViewState& st, std::string_view snippet);
bool hasActiveDocumentFormatter(const CodeEditorViewState& st);

// CodeDiffView 与 CodeEditableDiffView 共享的控制器目标接口
struct CodeDiffTarget {
    virtual ~CodeDiffTarget() = default;
    virtual size_t diffHunkCount() const = 0;
    virtual int diffActiveHunkIndex() const = 0;
    virtual bool diffJumpToHunk(size_t index) = 0;
    virtual bool diffStepHunk(int delta) = 0;
};

}  // namespace el::ui::detail
