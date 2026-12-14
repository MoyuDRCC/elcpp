// 流式增量语言引擎（对标 CodeMirror 6 StreamLanguage + StringStream + 括号匹配 + 代码折叠 + 智能缩进）。
#pragma once

#include "el/editor/change.h"
#include "el/editor/text.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::editor {

enum class TokenKind : uint8_t {
    Plain = 0,
    Keyword,
    ControlKeyword,
    Type,
    Function,
    Property,
    Variable,
    Constant,
    String,
    Escape,
    Comment,
    Number,
    Operator,
    Punct,
    Preproc,
    Macro,
    Tag,
    Attribute,
    Heading,
    Link,
    Builtin,
};

struct TokenSpan {
    uint32_t from = 0;   // 行内 UTF-8 字节起始偏移
    uint32_t to = 0;     // 行内 UTF-8 字节结束偏移
    TokenKind kind = TokenKind::Plain;
    uint8_t style = 0;   // 可选 StyleFlag（如 Comment 斜体、Heading 粗体）
};

// 紧凑值类型行末词法状态（16 字节零堆分配）：每 64 行保存检查点，编辑后重扫至状态收敛即停
struct LineLexerState {
    uint8_t mode = 0;         // 0=正常, 1=块注释, 2=双引号多行串, 3=单引号多行串, 4=反引号串, 5=C++原始串, 6=XML标签, 7=MD围栏
    uint8_t subMode = 0;      // 细分状态（如预处理续行、模板插值层、三引号标记）
    uint16_t depth = 0;       // 嵌套块注释深度（Rust 等）或括号/插值深度
    uint32_t delimHash = 0;   // 原始字符串定界符哈希或 MD 围栏标记
    uint32_t aux = 0;         // 自定义解析器自由使用字段
    uint8_t embeddedRule = 0; // 0=宿主语言, 1..255=当前激活的 EmbeddedRule 1-based 槽位
    uint8_t hostMode = 0;     // 进入子语言前暂存宿主 mode（bit 7=跨行开放标签属性扫描）
    uint16_t subLangId = 0;   // 全局语言表 1-based 稳定索引（0=未指定）

    bool operator==(const LineLexerState& o) const {
        return mode == o.mode && subMode == o.subMode && depth == o.depth &&
               delimHash == o.delimHash && aux == o.aux &&
               embeddedRule == o.embeddedRule && hostMode == o.hostMode && subLangId == o.subLangId;
    }
    bool operator!=(const LineLexerState& o) const { return !(*this == o); }
};
static_assert(sizeof(LineLexerState) == 16);

// 声明式嵌入式子语言区块规则（用于宿主 mode==0 顶层区块，如 <script>/<style>/<%/模板块）
struct EmbeddedRule {
    std::string openDelimiter;
    std::string closeDelimiter;
    std::string defaultSubLang;
    bool matchOpenTagClose = false;  // true 时等待开放标签 '>' 出现后再切入子语言
    std::function<std::string(std::string_view openTag)> resolveSubLang;
};

// 单行字符流（对标 CodeMirror 6 StringStream，UTF-8 安全）
class StringStream {
public:
    explicit StringStream(std::string_view line) : line_(line) {}

    bool eol() const { return pos_ >= line_.size(); }
    bool sol() const { return pos_ == 0; }
    size_t pos() const { return pos_; }
    size_t start() const { return start_; }
    std::string_view line() const { return line_; }

    void advanceStart() { start_ = pos_; }
    std::string_view current() const { return line_.substr(start_, pos_ - start_); }

    char peek() const { return pos_ < line_.size() ? line_[pos_] : '\0'; }
    char next();
    bool eat(char ch);
    bool eatWhile(const std::function<bool(char)>& pred);
    bool eatSpace();
    void skipToEnd() { pos_ = line_.size(); }
    bool skipTo(char ch);
    bool match(std::string_view prefix, bool consume = true, bool caseInsensitive = false);
    void backUp(size_t n) { pos_ = (n > pos_) ? 0 : (pos_ - n); }

private:
    std::string_view line_;
    size_t start_ = 0;
    size_t pos_ = 0;
};

using CustomStreamTokenizer = std::function<TokenKind(StringStream&, LineLexerState&, uint8_t& outStyle)>;

struct LanguageDef {
    std::string name;
    std::string displayName;
    std::vector<std::string> aliases;
    std::string lineComment;
    std::string blockCommentOpen;
    std::string blockCommentClose;
    bool nestedBlockComments = false;
    bool singleQuoteString = false;
    bool backtickString = false;
    bool tripleQuoteString = false;
    bool charLiteral = false;
    bool rawCppString = false;
    bool stringPrefix = false;
    bool preprocessor = false;
    bool ignoreCase = false;
    bool cFamilyHeuristics = false;
    bool keyColonProperty = false;
    bool atDirective = false;
    bool shellVars = false;
    bool xmlTags = false;
    bool cssRules = false;
    bool markdownRules = false;
    bool indentFolding = false;  // Python / YAML 等基于缩进折叠
    std::vector<std::string> keywords;
    std::vector<std::string> controlKeywords;
    std::vector<std::string> types;
    std::vector<std::string> constants;
    std::vector<std::string> builtins;
    std::vector<EmbeddedRule> embeddedRules;
    std::vector<std::pair<std::string, std::string>> autoClosingPairs;
    std::vector<std::pair<std::string, std::string>> surroundingPairs;
    CustomStreamTokenizer customTokenizer;  // 非空时接管内置规则扫描
};

bool RegisterLanguage(LanguageDef def);
std::shared_ptr<const LanguageDef> FindLanguage(std::string_view name);
uint16_t FindLanguageIndex(std::string_view name);
std::shared_ptr<const LanguageDef> LanguageByIndex(uint16_t index);
std::vector<std::string> ListLanguages();

// 判定指定行内字节偏移是否处于注释、字符串字面量或带引号属性键中（二分查找 O(log N)）
bool isTokenMaskedAt(const std::vector<TokenSpan>& spans, size_t relPos, std::string_view lineText = {});

// 增量语法高亮引擎（64 行检查点 + 最近访问行 LRU Token 缓存 + 64 行括号栈检查点）
class SyntaxHighlighter {
public:
    static constexpr size_t kCheckpointStride = 64;

    explicit SyntaxHighlighter(std::string_view languageName = "plaintext");

    void setLanguage(std::string_view languageName);
    const LanguageDef& language() const { return *lang_; }

    void reset(const Text& doc);
    void applyChanges(const Text& newDoc, const ChangeDesc& changes);

    // 惰性增量推进并获取指定 1-based 行的着色片段（支持复用调用方 vector 容量的零分配重载）
    std::vector<TokenSpan> tokensForLine(const Text& doc, size_t oneBasedLine);
    void tokensForLine(const Text& doc, size_t oneBasedLine, std::vector<TokenSpan>& out);
    // 顺次瞬态分词与区间流式扫描（复用游标与输出缓冲，不写入 lineCache_，供缩略图/折叠/吸顶作用域大跨度扫描）
    void tokenizeLineTransient(const Text& doc, size_t oneBasedLine, std::vector<TokenSpan>& out);
    void scanLines(const Text& doc, size_t fromLine, size_t toLine,
                   const std::function<bool(const LineInfo& li, const std::vector<TokenSpan>& spans)>& visitor);
    uint64_t tokenSummaryHashForLine(const Text& doc, size_t oneBasedLine);
    LineLexerState stateBeforeLine(const Text& doc, size_t oneBasedLine);
    bool isCommentOrStringAt(const Text& doc, size_t bytePos);

    // 64 行检查点加速的括号嵌套栈查询（O(1) 均摊，供彩虹括号与行布局缓存键使用）
    std::string bracketStackBeforeLine(const Text& doc, size_t oneBasedLine);
    uint64_t bracketStateHashBeforeLine(const Text& doc, size_t oneBasedLine);

    // 统计信息（供性能测试验证增量收敛行为）
    uint64_t totalLinesScanned() const { return totalLinesScanned_; }
    void resetStats() { totalLinesScanned_ = 0; }

private:
    struct CachedLine {
        size_t lineNumber = 0;
        uint64_t lineHash = 0;
        uint64_t lastUsedTick = 0;
        LineLexerState startState;
        LineLexerState endState;
        std::vector<TokenSpan> spans;
    };

    const CachedLine& ensureCachedLine(const Text& doc, size_t oneBasedLine);
    const std::string& bracketStackRefBeforeLine(const Text& doc, size_t oneBasedLine);
    void ensureCheckpointsUpTo(const Text& doc, size_t targetCheckpointIdx);
    void tokenizeLine(std::string_view text, LineLexerState& state, std::vector<TokenSpan>& outSpans);
    void evictLineCacheIfNeeded(size_t protectLine);
    void advanceBracketStackOnLine(const Text& doc, size_t oneBasedLine, std::string& stack);

    std::shared_ptr<const LanguageDef> lang_;
    // checkpoints_[k] 表示第 (k * 64 + 1) 行之前的词法状态
    std::vector<LineLexerState> checkpoints_;
    size_t validCheckpointCount_ = 0;
    size_t cachedLineCount_ = 1;
    // 行数未变时的增量收敛脏区间：若重扫后与旧检查点状态一致，直接复用后续全部检查点
    size_t dirtyCheckpointStart_ = SIZE_MAX;
    size_t dirtyCheckpointUntil_ = 0;
    // 近期行缓存（LRU 半量淘汰，避免滚动与静态重绘重复词法扫描）
    std::unordered_map<size_t, CachedLine> lineCache_;
    uint64_t cacheTick_ = 0;
    uint64_t totalLinesScanned_ = 0;

    // 彩虹括号 64 行检查点与顺次行游标
    std::vector<std::string> bracketCheckpoints_;
    size_t lastBracketLine_ = 0;
    std::string lastBracketStack_;
    size_t streamNextLine_ = 0;
    LineLexerState streamState_{};
};

// ---------------- 语言辅助能力：括号匹配 / 代码折叠 / 智能缩进 ----------------

struct BracketMatch {
    bool found = false;
    bool matched = false;
    size_t openFrom = 0;
    size_t openTo = 0;
    size_t closeFrom = 0;
    size_t closeTo = 0;
};

BracketMatch matchBrackets(const Text& doc, SyntaxHighlighter& hl, size_t bytePos);

struct FoldRange {
    size_t fromLine = 0;  // 1-based 起始行（含折叠按钮）
    size_t toLine = 0;    // 1-based 结束行
    size_t fromPos = 0;   // 实际被隐藏替换的起始字节偏移（通常在 fromLine 末尾或 '{' 后）
    size_t toPos = 0;     // 实际被隐藏替换的结束字节偏移
};

std::optional<FoldRange> foldableAtLine(const Text& doc, SyntaxHighlighter& hl, size_t oneBasedLine, int tabSize = 4);
std::vector<FoldRange> allFoldableRanges(const Text& doc, SyntaxHighlighter& hl, size_t maxLinesToScan = 20000,
                                         int tabSize = 4);

// 计算在 bytePos 按 Enter 后的建议缩进列数（空格数）
int computeAutoIndent(const Text& doc, size_t bytePos, int tabSize);

// ---------------- 彩虹括号嵌套深度与 Sticky Scroll 吸顶作用域 ----------------

struct BracketColorSpan {
    uint32_t offset = 0;  // 行内字节偏移
    uint8_t depth = 0;    // 0-based 嵌套层级（供着色器循环取色）
    bool unmatched = false;
};

// 计算指定逻辑行内所有非注释/非字符串括号的嵌套深度（基于 64 行括号检查点，全文件一致且 O(1) 均摊）
std::vector<BracketColorSpan> computeLineBracketDepths(const Text& doc, SyntaxHighlighter& hl,
                                                       size_t oneBasedLine, int maxLookbackLines = 400);

struct StickyScopeLine {
    size_t logicalLine = 0;  // 1-based 作用域起始行号
    std::string text;        // 原始行文本（含缩进）
};

// 计算视口顶部行上方仍在生效的外层作用域头（如 namespace / class / struct / 函数声明），按由外到内排序
std::vector<StickyScopeLine> computeStickyScopes(const Text& doc, SyntaxHighlighter& hl,
                                                 size_t topVisibleLogicalLine, int maxDepth = 3,
                                                 int maxLookbackLines = 400, int tabSize = 4);

}  // namespace el::editor
