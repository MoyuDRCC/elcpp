// 编辑器完整状态、事务、撤销历史、搜索替换、模糊补全、高度树与 EditorModel 门面。
// 纯 C++20，零平台头，无 RTTI。
#pragma once

#include "el/editor/change.h"
#include "el/editor/decoration.h"
#include "el/editor/language.h"
#include "el/editor/selection.h"
#include "el/editor/text.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace el::editor {

// ---------------- 配置与行尾元信息 ----------------

enum class LineEnding : uint8_t { LF = 0, CRLF = 1 };

LineEnding detectLineEnding(std::string_view utf8);

struct EditorConfig {
    std::string language = "cpp";
    int tabSize = 4;
    bool insertSpaces = true;
    bool autoCloseBrackets = true;
    bool autoIndent = true;
    bool readOnly = false;
    LineEnding lineEnding = LineEnding::LF;
    int maxHistoryDepth = 200;
    size_t maxHistoryBytes = 16u * 1024u * 1024u;  // 16 MB 历史内存上限
    double historyGroupDelayMs = 500.0;            // 500ms 连续输入自动合并为同组撤销
};

// 外部语义着色片段（LSP / AST 解析结果按版本注入，增量映射跟随编辑）
struct SemanticToken {
    size_t from = 0;
    size_t to = 0;
    TokenKind kind = TokenKind::Plain;
    uint8_t style = kStyleNone;
    uint32_t fgColor = 0;  // 0 表示沿用主题对应 TokenKind 配色
};

using FoldRangeProvider = std::function<std::optional<FoldRange>(const Text& doc, size_t oneBasedLine, int tabSize)>;
using AllFoldRangesProvider = std::function<std::vector<FoldRange>(const Text& doc, int tabSize)>;
using StickyScopeProvider =
    std::function<std::vector<StickyScopeLine>(const Text& doc, size_t topVisibleLogicalLine, int maxDepth, int tabSize)>;

// ---------------- 诊断（Lint） ----------------

struct Diagnostic {
    enum class Severity : uint8_t { Error = 0, Warning = 1, Info = 2, Hint = 3 };
    size_t from = 0;
    size_t to = 0;
    Severity severity = Severity::Error;
    std::string message;
    std::string source;
};

// ---------------- 查找与替换（Search） ----------------

struct SearchOptions {
    std::string query;
    std::string replacement;
    bool caseSensitive = false;
    bool wholeWord = false;
    bool regex = false;
    bool preserveCase = false;
    bool inSelection = false;
    size_t rangeFrom = 0;
    size_t rangeTo = 0;
};

struct SearchMatch {
    size_t from = 0;
    size_t to = 0;
};

struct SearchResult {
    std::vector<SearchMatch> matches;
    std::string regexError;  // 正则语法错误时非空，绝不抛异常崩溃
    bool truncated = false;  // 命中数量达到上限（50,000）时标记
};

SearchResult searchDocument(const Text& doc, const SearchOptions& opt, size_t maxMatches = 50000);
std::vector<SearchMatch> searchMatchesInRange(const Text& doc, const SearchOptions& opt,
                                              size_t fromByte, size_t toByte, size_t maxMatches = 2000);

// ---------------- 自动补全（Autocomplete + CM6 FuzzyMatcher） ----------------

struct TextEditRange {
    size_t from = 0;
    size_t to = 0;
    std::string newText;
};

struct CompletionItem {
    std::string label;
    std::string insertText;                      // 空则使用 label
    std::string detail;                          // 右侧签名或类型说明
    std::string kind;                            // "keyword" / "type" / "func" / "var" / "snippet" / "const"
    int boost = 0;
    std::string filterText;                      // 空则按 label 匹配（用于含前导空格/修饰符的 LSP 补全项）
    std::string sortText;                        // 空则按 label 排序
    std::string documentation;                   // 侧边文档预览栏正文
    bool isSnippet = false;                      // true 时解析 $1/${1:arg} Tabstop 占位
    bool preselect = false;                      // 服务端首选标记
    bool deprecated = false;                     // 删除线展示
    uint64_t userData = 0;                       // 业务侧透传标识（供延迟文档解析定位原项）
    std::optional<TextEditRange> replaceRange;   // 非空时覆盖默认 [prefixFrom, pos] 替换区间
    std::vector<TextEditRange> additionalEdits;  // 接受补全时同事务应用的附加编辑（如自动导包）
};

struct ScoredCompletion {
    CompletionItem item;
    int score = 0;
    // 命中字符在 label 中的起止区间 [from0, to0, from1, to1, ...]，供弹窗加粗/着色高亮
    std::vector<size_t> matchedRanges;
};

// 对标 CodeMirror 6 @codemirror/autocomplete/src/filter.ts 模糊打分
bool fuzzyMatch(std::string_view pattern, std::string_view candidate, int& outScore,
                std::vector<size_t>& outMatchedRanges);

// Snippet 占位符（支持 ${1:placeholder}、$1、$0 及转义 \$ / \}）
struct SnippetTabstop {
    int index = 0;       // 0 表示最终落点 $0，1..N 按升序跳转
    size_t from = 0;     // 相对展开后文本起点的字节偏移
    size_t to = 0;
};

struct ExpandedSnippet {
    std::string text;
    std::vector<SnippetTabstop> stops;  // 已按跳转顺序排序（1, 2, ..., N, 0）
    bool hasTabstops() const { return !stops.empty(); }
};

ExpandedSnippet parseSnippet(std::string_view tmpl);

struct CompletionContext {
    const Text* doc = nullptr;
    size_t pos = 0;
    size_t prefixFrom = 0;
    std::string prefix;
    bool explicitTrigger = false;
    char triggerChar = '\0';
};

using CompletionProvider =
    std::function<void(const CompletionContext& ctx, std::vector<CompletionItem>& out)>;

// ---------------- 事务与撤销历史（Transaction & History） ----------------

enum class HistoryIsolation : uint8_t { None = 0, Before = 1, After = 2, Full = 3 };

struct TransactionSpec {
    std::vector<ChangeSpec> changes;
    std::optional<EditorSelection> selection;
    bool addToHistory = true;
    HistoryIsolation isolateHistory = HistoryIsolation::None;
    std::string userEvent;     // 如 "input.type" / "delete.backward" / "input.paste" / "undo" / "redo"
    double timestampMs = 0.0;  // 0 表示自动取单调时钟
    bool scrollIntoView = true;
};

struct EditorState {
    Text doc;
    EditorSelection selection;
    RangeSet foldedRanges;
    RangeSet customDecorations;
    RangeSet semanticTokens;
    std::vector<Diagnostic> diagnostics;
    LineEnding lineEnding = LineEnding::LF;
    uint64_t revision = 1;
    uint64_t docRevision = 1;
    uint64_t foldRevision = 1;
    uint64_t semanticRevision = 1;
    uint64_t customDecoRevision = 1;
};

struct Transaction {
    const EditorState* startState = nullptr;
    ChangeSet changes;
    EditorSelection newSelection;
    bool docChanged = false;
    bool selectionSet = false;
    bool addToHistory = true;
    HistoryIsolation isolateHistory = HistoryIsolation::None;
    std::string userEvent;
    double timestampMs = 0.0;
};

class HistoryState {
public:
    HistoryState() = default;

    void clear();
    void record(const Transaction& tr, const Text& docBefore, const EditorSelection& selBefore,
                int maxDepth, size_t maxBytes, double groupDelayMs);

    bool canUndo() const { return !done_.empty(); }
    bool canRedo() const { return !undone_.empty(); }
    size_t undoDepth() const { return done_.size(); }
    size_t redoDepth() const { return undone_.size(); }
    size_t approxMemoryBytes() const { return doneBytes_ + undoneBytes_; }

    struct PopResult {
        ChangeSet changes;
        EditorSelection selection;
    };

    std::optional<PopResult> popUndo(const Text& currentDoc, const EditorSelection& currentSel,
                                     int maxDepth, size_t maxBytes);
    std::optional<PopResult> popRedo(const Text& currentDoc, const EditorSelection& currentSel,
                                     int maxDepth, size_t maxBytes);

private:
    struct Entry {
        ChangeSet changes;            // 从目标态恢复到历史态所需的逆变更集
        EditorSelection selection;    // 恢复后的选区
        double timestampMs = 0.0;
        std::string userEvent;
        bool isolated = false;
        size_t bytes = 0;
        size_t lastEditFrom = 0;      // 最近一次编辑在新文档中的起止偏移（用于相邻性合并判定）
        size_t lastEditTo = 0;
        bool hasEditSpan = false;
    };

    void trimToBudget(std::deque<Entry>& stack, size_t& stackBytes, int maxDepth, size_t maxBytes);

    std::deque<Entry> done_;
    std::deque<Entry> undone_;
    size_t doneBytes_ = 0;
    size_t undoneBytes_ = 0;
};

// ---------------- 视口高度与折叠/软换行映射（HeightMap） ----------------

struct VisualLineRef {
    size_t logicalLine = 1;    // 1-based 逻辑行号
    size_t visualIndex = 0;    // 0-based 全局视觉行号
    uint16_t subLine = 0;      // 软换行时的行内子行号（0 表示首行）
    size_t byteFrom = 0;       // 该视觉行对应的文档字节起点
    size_t byteTo = 0;         // 该视觉行对应的文档字节终点
    bool hasFoldPlaceholder = false;
    size_t foldFromByte = 0;
    size_t foldToByte = 0;
    size_t foldEndLogicalLine = 0;
    size_t foldEndLineToByte = 0;
};

// 维护「文档逻辑行 + 折叠区间 + 可选软换行 + 离散内联块间隙」到视觉行/像素 Y 的高效双向映射
class HeightMap {
public:
    struct BlockGap {
        uint64_t id = 0;
        size_t afterLogicalLine = 0;  // 1-based 逻辑行号之后（0 表示首行之前）
        float height = 0.f;
        size_t beforeVisualLine = 0;  // 内部缓存：位于该 0-based 视觉行之前
    };

    void rebuild(const Text& doc, const RangeSet& foldedRanges, bool wordWrap, int wrapCols, int tabSize,
                 const RangeSet* customDecorations = nullptr);
    void setLineHeight(float lineHeight);

    void setGap(uint64_t id, size_t afterLogicalLine, float height);
    bool removeGap(uint64_t id);
    void clearGaps();
    const std::vector<BlockGap>& gaps() const { return gaps_; }
    float yForVisualLine(size_t visIdx) const;
    float yForGap(uint64_t id) const;

    float lineHeight() const { return lineHeight_; }
    size_t totalVisualLines() const { return totalVisualLines_; }
    float totalHeight() const { return static_cast<float>(totalVisualLines_) * lineHeight_ + totalGapHeight_; }

    // 像素 Y → 视觉行号（0-based）
    size_t visualLineAtY(float y) const;
    // 视觉行号（0-based）→ 逻辑行描述
    VisualLineRef visualLineInfo(const Text& doc, size_t visualIndex) const;
    // 逻辑行（1-based）→ 首个对应视觉行号（若该逻辑行被折叠隐藏，返回所属折叠头行）
    size_t visualLineForLogical(size_t oneBasedLogicalLine) const;
    // 文档字节偏移 → 精确视觉行号（考虑软换行与折叠）
    size_t visualLineForPos(const Text& doc, size_t bytePos) const;
    // 判定逻辑行是否完全被折叠隐藏
    bool isLineHidden(size_t oneBasedLogicalLine) const;

    // 枚举可视像素区间 [topY, bottomY] 内的所有视觉行
    void forEachVisibleLine(const Text& doc, float topY, float bottomY,
                            const std::function<void(const VisualLineRef&)>& fn) const;

private:
    struct FoldSpan {
        size_t startLine = 0;   // 折叠头所在 1-based 行
        size_t endLine = 0;     // 折叠尾所在 1-based 行（(startLine, endLine] 均被隐藏）
        size_t fromByte = 0;
        size_t toByte = 0;
        size_t hiddenBefore = 0; // 本折叠区间之前累计已隐藏的逻辑行数
    };

    struct WrapLineMeta {
        size_t logicalLine = 0;
        size_t prefixVisual = 0;   // 该可见逻辑行之前的累计视觉行数
        uint32_t subLineCount = 1;
        std::vector<uint32_t> subLineOffsets;  // 行内相对字节切分点 [0, off1, ..., lineLen]
    };

    void sortAndComputeGapVisuals();

    float lineHeight_ = 20.f;
    bool wordWrap_ = false;
    int wrapCols_ = 80;
    int tabSize_ = 4;
    size_t logicalLineCount_ = 1;
    size_t totalVisualLines_ = 1;
    float totalGapHeight_ = 0.f;
    std::vector<FoldSpan> folds_;
    // 非换行模式仅存 folds_ 实现 O(log F) 零拷贝映射；换行模式构建可见逻辑行前缀和
    std::vector<WrapLineMeta> wrapMeta_;
    std::vector<BlockGap> gaps_;
};

// ---------------- 标准编辑命令 ----------------

enum class EditorCommand : uint8_t {
    MoveLeft, MoveRight, MoveUp, MoveDown,
    SelectLeft, SelectRight, SelectUp, SelectDown,
    MoveWordLeft, MoveWordRight, SelectWordLeft, SelectWordRight,
    MoveLineStart, MoveLineEnd, SelectLineStart, SelectLineEnd,
    MoveDocStart, MoveDocEnd, SelectDocStart, SelectDocEnd,
    PageUp, PageDown, SelectPageUp, SelectPageDown,
    SelectAll,
    DeleteBackward, DeleteForward, DeleteWordBackward, DeleteWordForward,
    DeleteLine,
    InsertNewlineAndIndent,
    IndentMore, IndentLess,
    ToggleLineComment,
    MoveLineUp, MoveLineDown,
    CopyLineUp, CopyLineDown,
    DuplicateLineOrSelection,
    SelectNextOccurrence,
    SelectPreviousOccurrence,
    SelectAllOccurrences,
    AddCaretAbove,
    AddCaretBelow,
    JoinLines,
    ToggleBlockComment,
    JumpToMatchingBracket,
    Undo, Redo,
};

// ---------------- 顶层门面：EditorModel ----------------

class EditorModel {
public:
    explicit EditorModel(std::string_view initialUtf8 = {}, const EditorConfig& config = {});

    // ---- 事务与文本读写 ----
    void dispatch(const TransactionSpec& spec);
    void setText(std::string_view utf8);
    void setTextWide(std::wstring_view wide);
    std::string textUtf8() const;
    std::wstring textWide() const;
    LineEnding lineEnding() const { return state_.lineEnding; }
    void setLineEnding(LineEnding le);
    std::string exportTextWithLineEnding() const;

    // 便捷编辑入口
    void insertText(std::string_view utf8, bool autoPair = true);
    void pasteText(std::string_view utf8);
    std::string selectedTextUtf8(bool copyWholeLineIfEmpty = true) const;
    std::string cutSelectedTextUtf8(bool cutWholeLineIfEmpty = true);
    bool executeCommand(EditorCommand cmd, int pageLines = 24);

    // ---- 配置与只读状态 ----
    const EditorConfig& config() const { return config_; }
    void setConfig(const EditorConfig& cfg);
    void setLanguage(std::string_view languageName);
    void setReadOnly(bool readOnly) { config_.readOnly = readOnly; }
    void setTabSize(int tabSize);

    const EditorState& state() const { return state_; }
    const Text& doc() const { return state_.doc; }
    const EditorSelection& selection() const { return state_.selection; }
    uint64_t version() const { return state_.revision; }
    uint64_t docVersion() const { return state_.docRevision; }
    uint64_t foldVersion() const { return state_.foldRevision; }
    uint64_t semanticVersion() const { return state_.semanticRevision; }
    uint64_t customDecoVersion() const { return state_.customDecoRevision; }
    size_t lineCount() const { return state_.doc.lines(); }
    LineInfo line(size_t oneBasedLine) const { return state_.doc.line(oneBasedLine); }
    LineInfo lineAt(size_t bytePos) const { return state_.doc.lineAt(bytePos); }

    // ---- 撤销/重做 ----
    bool undo();
    bool redo();
    bool canUndo() const { return history_.canUndo(); }
    bool canRedo() const { return history_.canRedo(); }
    size_t undoDepth() const { return history_.undoDepth(); }
    size_t redoDepth() const { return history_.redoDepth(); }
    void clearHistory() { history_.clear(); }

    // ---- 语法高亮 / 括号匹配 / 折叠 ----
    SyntaxHighlighter& highlighter() { return highlighter_; }
    const SyntaxHighlighter& highlighter() const { return highlighter_; }
    BracketMatch activeBracketMatch();

    bool isLineFolded(size_t oneBasedLine) const;
    bool toggleFoldAtLine(size_t oneBasedLine);
    bool foldAtLine(size_t oneBasedLine);
    bool unfoldAtLine(size_t oneBasedLine);
    void foldAll();
    void unfoldAll();

    // ---- 诊断、外部语义着色、AST 折叠/作用域扩展与自定义装饰 ----
    void setDiagnostics(std::vector<Diagnostic> diagnostics);
    const std::vector<Diagnostic>& diagnostics() const { return state_.diagnostics; }
    void setCustomDecorations(RangeSet decos);
    // expectedDocRevision == 0 表示无条件写入；非 0 时与当前 docRevision 不一致则忽略过时分析结果并返回 false
    bool setSemanticTokens(RangeSet tokens, uint64_t expectedDocRevision = 0);
    bool setSemanticTokens(const std::vector<SemanticToken>& tokens, uint64_t expectedDocRevision = 0);
    void clearSemanticTokens();
    const RangeSet& semanticTokens() const { return state_.semanticTokens; }
    void setFoldProviders(FoldRangeProvider single, AllFoldRangesProvider all = {});
    void setStickyScopeProvider(StickyScopeProvider provider);
    std::optional<FoldRange> queryFoldableAtLine(size_t oneBasedLine);
    std::vector<StickyScopeLine> queryStickyScopes(size_t topVisibleLogicalLine, int maxDepth = 3);

    // ---- 查找与替换 ----
    SearchResult search(const SearchOptions& opt) const;
    bool replaceCurrent(const SearchOptions& opt, const SearchMatch& match);
    size_t replaceAll(const SearchOptions& opt);

    // ---- 自动补全 ----
    void setCompletionProvider(CompletionProvider provider);
    std::vector<ScoredCompletion> computeCompletions(size_t bytePos, bool explicitTrigger,
                                                     size_t* outReplaceFrom = nullptr,
                                                     size_t maxResults = 50,
                                                     char triggerChar = '\0') const;

    // ---- 回调（兼容单槽 API + 支持多视图独立订阅令牌） ----
    void setOnChange(std::function<void(const EditorModel&)> cb) { onChange_ = std::move(cb); }
    void setOnSelectionChange(std::function<void(const EditorModel&)> cb) { onSelectionChange_ = std::move(cb); }
    void setOnSave(std::function<void()> cb) { onSave_ = std::move(cb); }
    uint64_t addChangeListener(std::function<void(const EditorModel&, const ChangeDesc*)> cb);
    void removeChangeListener(uint64_t token);
    void triggerSave() const {
        if (onSave_) onSave_();
    }

private:
    bool unfoldTouchedBy(size_t from, size_t to);
    void applyDocumentTransition(Text nextDoc, EditorSelection nextSel, const ChangeSet& changes,
                                 bool docChanged, bool notifyChange);

    struct ChangeListener {
        uint64_t token = 0;
        std::function<void(const EditorModel&, const ChangeDesc*)> cb;
    };

    EditorConfig config_;
    EditorState state_;
    HistoryState history_;
    SyntaxHighlighter highlighter_;
    CompletionProvider completionProvider_;
    std::function<void(const EditorModel&)> onChange_;
    std::function<void(const EditorModel&)> onSelectionChange_;
    std::function<void()> onSave_;
    FoldRangeProvider foldProvider_;
    AllFoldRangesProvider allFoldProvider_;
    StickyScopeProvider stickyScopeProvider_;
    std::vector<ChangeListener> changeListeners_;
    uint64_t nextListenerToken_ = 1;
};

// 大只读文件按页索引与滑窗读取适配器（零平台头，不把数百 MB 全量装入 Text Rope）
class PagedFileAdapter {
public:
    using ChunkReader = std::function<std::string(uint64_t byteOffset, size_t maxBytes)>;

    PagedFileAdapter() = default;
    PagedFileAdapter(uint64_t totalBytes, ChunkReader reader, size_t pageBytes = 256u * 1024u);

    void reset(uint64_t totalBytes, ChunkReader reader, size_t pageBytes = 256u * 1024u);
    void indexUpToLine(size_t targetOneBasedLine);
    size_t indexedLines() const { return lineOffsets_.size() > 1 ? lineOffsets_.size() - 1 : 1; }
    bool fullyIndexed() const { return indexedEnd_ >= totalBytes_; }

    // 读取以 startLine 为起点的连续 lineCount 行（用于只读模式快速切换窗口）
    std::string readLineWindow(size_t startOneBasedLine, size_t lineCount, size_t* outActualStart = nullptr);

private:
    uint64_t totalBytes_ = 0;
    size_t pageBytes_ = 256u * 1024u;
    ChunkReader reader_;
    std::vector<uint64_t> lineOffsets_{ 0 };  // 1-based 行 i 的文件起始偏移 = lineOffsets_[i - 1]
    uint64_t indexedEnd_ = 0;
};

}  // namespace el::editor
