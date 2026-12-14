// JS / TS 结构化 Doc IR 格式化器：支持 ES2022、TS 类型与泛型、链式调用折行、ASI 防护分号与注释保真。
#include "fmt_js_internal.h"

#include <algorithm>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

std::string formatStringQuote(std::string_view raw, bool singleQuote) {
    if (raw.size() < 2) return std::string(raw);
    const char oldQ = raw.front();
    const char newQ = singleQuote ? '\'' : '"';
    if (oldQ == newQ) return std::string(raw);

    const std::string_view body = raw.substr(1, raw.size() - 2);
    std::string out;
    out.reserve(raw.size() + 4);
    out.push_back(newQ);
    for (size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '\\' && i + 1 < body.size()) {
            const char nx = body[i + 1];
            if (nx == oldQ) {
                out.push_back(oldQ);
                ++i;
                continue;
            }
            out.push_back('\\');
            out.push_back(nx);
            ++i;
            continue;
        }
        if (c == newQ) out.push_back('\\');
        out.push_back(c);
    }
    out.push_back(newQ);
    return out;
}

bool isCommentTok(const JsToken& tk) {
    return tk.kind == JsTokKind::LineComment || tk.kind == JsTokKind::BlockComment;
}

bool hasNewlineInText(std::string_view s) {
    return s.find('\n') != std::string_view::npos;
}

bool isWordLike(const JsToken& tk) {
    if (tk.kind == JsTokKind::Identifier || tk.kind == JsTokKind::Keyword || tk.kind == JsTokKind::Number) {
        return true;
    }
    return false;
}

bool isBinarySpaceOp(std::string_view op) {
    return op != "++" && op != "--" && op != "..." && op != "?." && op != "!" && op != "~";
}

bool isExprEndTok(const JsToken& tk) {
    if (tk.kind == JsTokKind::Identifier || tk.kind == JsTokKind::Number ||
        tk.kind == JsTokKind::String || tk.kind == JsTokKind::TemplateNoSub ||
        tk.kind == JsTokKind::TemplateTail || tk.kind == JsTokKind::Regex) {
        return true;
    }
    if (tk.kind == JsTokKind::Punct) {
        return tk.text == ")" || tk.text == "]" || tk.text == "}";
    }
    if (tk.kind == JsTokKind::Operator) {
        return tk.text == "++" || tk.text == "--";
    }
    if (tk.kind == JsTokKind::Keyword) {
        return tk.text == "this" || tk.text == "super" || tk.text == "true" || tk.text == "false" ||
               tk.text == "null" || tk.text == "undefined" || tk.text == "any" || tk.text == "string" ||
               tk.text == "number" || tk.text == "boolean" || tk.text == "void" || tk.text == "never" ||
               tk.text == "unknown" || tk.text == "object" || tk.text == "symbol" || tk.text == "bigint" ||
               tk.text == "break" || tk.text == "continue" || tk.text == "return" || tk.text == "debugger";
    }
    return false;
}

bool isContinuationOpAfterNewline(const JsToken& tk) {
    if (tk.kind == JsTokKind::Punct) {
        return tk.text == "." || tk.text == "?" || tk.text == ":" || tk.text == "," ||
               tk.text == ";" || tk.text == ")" || tk.text == "]" || tk.text == "}";
    }
    if (tk.kind == JsTokKind::Operator) {
        return tk.text != "++" && tk.text != "--" && tk.text != "!" && tk.text != "~" &&
               tk.text != "+" && tk.text != "-" && tk.text != "...";
    }
    if (tk.kind == JsTokKind::Keyword) {
        return tk.text == "in" || tk.text == "of" || tk.text == "instanceof" || tk.text == "as" ||
               tk.text == "satisfies" || tk.text == "extends" || tk.text == "implements" ||
               tk.text == "from" || tk.text == "is";
    }
    return false;
}

bool isUnaryPrefixPrev(const JsToken* prev) {
    if (!prev) return true;
    if (prev->kind == JsTokKind::Punct) {
        return prev->text == "(" || prev->text == "[" || prev->text == "{" ||
               prev->text == "," || prev->text == ";" || prev->text == ":" || prev->text == "?";
    }
    if (prev->kind == JsTokKind::Operator) {
        return prev->text != "++" && prev->text != "--";
    }
    if (prev->kind == JsTokKind::TemplateHead || prev->kind == JsTokKind::TemplateMiddle) {
        return true;
    }
    if (prev->kind == JsTokKind::Keyword) {
        return prev->text == "return" || prev->text == "throw" || prev->text == "case" ||
               prev->text == "typeof" || prev->text == "void" || prev->text == "delete" ||
               prev->text == "await" || prev->text == "yield" || prev->text == "in" ||
               prev->text == "of" || prev->text == "new" || prev->text == "else" ||
               prev->text == "instanceof" || prev->text == "extends" || prev->text == "as";
    }
    return false;
}

bool isDangerousAsiStart(const JsToken& tk) {
    if (tk.kind == JsTokKind::Punct) return tk.text == "(" || tk.text == "[";
    if (tk.kind == JsTokKind::TemplateNoSub || tk.kind == JsTokKind::TemplateHead ||
        tk.kind == JsTokKind::Regex) {
        return true;
    }
    if (tk.kind == JsTokKind::Operator) {
        return tk.text == "+" || tk.text == "-" || tk.text == "++" || tk.text == "--" || tk.text == "/";
    }
    return false;
}

enum class BraceRole : uint8_t { Block = 0, ObjectOrPattern, ImportExport };

class JsFormatter {
public:
    JsFormatter(const std::vector<JsToken>& tokens, const FormatOptions& opts, bool isTs)
        : toks_(tokens), opts_(opts), isTs_(isTs), arena_(tokens.size() * 24 + 128) {
        buildMatchTable();
    }

    DocId buildRoot(DocArena*& outArena) {
        outArena = &arena_;
        std::vector<DocId> items;
        size_t pos = 0;
        if (pos < toks_.size() && toks_[pos].kind == JsTokKind::Hashbang) {
            items.push_back(arena_.text(toks_[pos].text));
            ++pos;
        }
        DocId body = formatStatementList(pos, toks_.size() - 1, false);
        if (body != kInvalidDoc) items.push_back(body);
        if (items.empty()) return arena_.text("");
        if (items.size() == 1) return items[0];
        return arena_.concat({ items[0], arena_.hardline(), items[1] });
    }

private:
    const std::vector<JsToken>& toks_;
    const FormatOptions& opts_;
    bool isTs_;
    DocArena arena_;
    std::vector<size_t> matchClose_;
    std::vector<size_t> matchOpen_;

    void buildMatchTable() {
        const size_t n = toks_.size();
        matchClose_.assign(n, n);
        matchOpen_.assign(n, n);
        std::vector<size_t> stack;
        for (size_t i = 0; i < n; ++i) {
            const auto& tk = toks_[i];
            if (tk.kind == JsTokKind::Punct) {
                if (tk.text == "(" || tk.text == "[" || tk.text == "{") {
                    stack.push_back(i);
                } else if ((tk.text == ")" || tk.text == "]" || tk.text == "}") && !stack.empty()) {
                    const size_t open = stack.back();
                    stack.pop_back();
                    matchClose_[open] = i;
                    matchOpen_[i] = open;
                }
            } else if (tk.kind == JsTokKind::TemplateHead) {
                stack.push_back(i);
            } else if (tk.kind == JsTokKind::TemplateMiddle && !stack.empty()) {
                const size_t open = stack.back();
                stack.pop_back();
                matchClose_[open] = i;
                matchOpen_[i] = open;
                stack.push_back(i);
            } else if (tk.kind == JsTokKind::TemplateTail && !stack.empty()) {
                const size_t open = stack.back();
                stack.pop_back();
                matchClose_[open] = i;
                matchOpen_[i] = open;
            }
        }
    }

    size_t nextSig(size_t i, size_t limit) const {
        while (i < limit && isCommentTok(toks_[i])) ++i;
        return i;
    }

    const JsToken* prevSigInRange(size_t i, size_t lower) const {
        while (i > lower) {
            --i;
            if (!isCommentTok(toks_[i])) return &toks_[i];
        }
        return nullptr;
    }

    size_t prevSigIdxInRange(size_t i, size_t lower) const {
        while (i > lower) {
            --i;
            if (!isCommentTok(toks_[i])) return i;
        }
        return toks_.size();
    }

    // 探测 TS 泛型闭合索引（支持 >> 拆分为两个闭合）；非泛型比较 `<` 返回 toks_.size()
    size_t findGenericClose(size_t ltIdx, size_t limit) const {
        if (!isTs_ || ltIdx >= limit || toks_[ltIdx].kind != JsTokKind::Operator || toks_[ltIdx].text != "<") {
            return toks_.size();
        }
        if (ltIdx == 0) return toks_.size();
        const size_t pIdx = prevSigIdxInRange(ltIdx, 0);
        if (pIdx >= toks_.size()) return toks_.size();
        const JsToken& prev = toks_[pIdx];
        const bool canOpenGeneric =
            prev.kind == JsTokKind::Identifier ||
            (prev.kind == JsTokKind::Punct && (prev.text == ")" || prev.text == "]")) ||
            (prev.kind == JsTokKind::Keyword &&
             (prev.text == "Array" || prev.text == "import" || prev.text == "extends" ||
              prev.text == "implements"));
        if (!canOpenGeneric) return toks_.size();

        int depth = 1;
        size_t i = ltIdx + 1;
        while (i < limit && depth > 0) {
            const auto& tk = toks_[i];
            if (tk.kind == JsTokKind::Punct) {
                if (tk.text == "(" || tk.text == "[" || tk.text == "{") {
                    i = (matchClose_[i] < limit) ? (matchClose_[i] + 1) : (i + 1);
                    continue;
                }
                if (tk.text == ";") return toks_.size();
            } else if (tk.kind == JsTokKind::Operator) {
                if (tk.text == "&&" || tk.text == "||" || tk.text == "??" ||
                    tk.text == "===" || tk.text == "!==" || tk.text == "==" || tk.text == "!=") {
                    return toks_.size();
                }
                if (tk.text == "<") {
                    ++depth;
                } else if (tk.text == ">") {
                    --depth;
                    if (depth == 0) return i;
                } else if (tk.text == ">>") {
                    depth -= 2;
                    if (depth <= 0) return i;
                } else if (tk.text == ">>>") {
                    depth -= 3;
                    if (depth <= 0) return i;
                }
            }
            ++i;
        }
        return toks_.size();
    }

    BraceRole classifyBrace(size_t braceIdx, size_t rangeStart, bool inImportExport) const {
        if (inImportExport) return BraceRole::ImportExport;
        const size_t closeIdx = matchClose_[braceIdx];
        const size_t pIdx = prevSigIdxInRange(braceIdx, rangeStart);
        if (pIdx >= toks_.size()) return BraceRole::Block;
        const JsToken& prev = toks_[pIdx];

        if (prev.kind == JsTokKind::Operator) {
            if (prev.text == "=>") return BraceRole::Block;
            if (prev.text == "=") {
                // interface / type Foo = { ... } 与对象赋值均按 Object/Type 字面量排版
                return BraceRole::ObjectOrPattern;
            }
            return BraceRole::ObjectOrPattern;
        }
        if (prev.kind == JsTokKind::Punct) {
            if (prev.text == "(" || prev.text == "[" || prev.text == "," ||
                prev.text == ":" || prev.text == "?") {
                return BraceRole::ObjectOrPattern;
            }
            if (prev.text == ")") return BraceRole::Block;
            if (prev.text == ";" || prev.text == "{" || prev.text == "}") return BraceRole::Block;
        }
        if (prev.kind == JsTokKind::Keyword) {
            const std::string_view k = prev.text;
            if (k == "const" || k == "let" || k == "var" || k == "return" || k == "throw" ||
                k == "yield" || k == "await" || k == "default" || k == "of" || k == "in") {
                return BraceRole::ObjectOrPattern;
            }
            if (k == "else" || k == "try" || k == "finally" || k == "do" || k == "static") {
                return BraceRole::Block;
            }
        }
        // class Foo { / interface Foo { / function f(): T { / switch () { 等
        if (closeIdx < toks_.size()) {
            const size_t after = nextSig(closeIdx + 1, toks_.size() - 1);
            if (after < toks_.size() && toks_[after].kind == JsTokKind::Operator && toks_[after].text == "=") {
                return BraceRole::ObjectOrPattern;  // 解构 `const { a } = ...`
            }
        }
        return BraceRole::Block;
    }

    std::string tokenTextNormalized(const JsToken& tk) const {
        if (tk.kind == JsTokKind::String) return formatStringQuote(tk.text, opts_.singleQuote);
        return tk.text;
    }

    // 收集末尾同一行上的行尾注释（返回是否吸收）
    void appendTrailingLineComment(size_t& cur, size_t limit, std::vector<DocId>& docs) {
        if (cur < limit && isCommentTok(toks_[cur]) && !toks_[cur].hadNewlineBefore) {
            const JsToken& cmt = toks_[cur];
            const size_t after = cur + 1;
            const bool followedByNlOrEnd = (after >= limit) || toks_[after].hadNewlineBefore;
            if (cmt.kind == JsTokKind::LineComment) {
                docs.push_back(arena_.lineSuffix(arena_.text(" " + cmt.text)));
                ++cur;
            } else if (followedByNlOrEnd && !hasNewlineInText(cmt.text)) {
                docs.push_back(arena_.lineSuffix(arena_.text(" " + cmt.text)));
                ++cur;
            }
        }
    }

    DocId formatComment(const JsToken& cmt) {
        return arena_.text(cmt.text);
    }

    // 格式化括号/方括号/对象花括号的逗号分隔项列表
    DocId formatDelimited(size_t openIdx, size_t closeIdx, bool spaceInside, bool allowTrailingComma,
                          bool forceBreak, bool inImportExport) {
        const std::string& openCh = toks_[openIdx].text;
        const std::string& closeCh = toks_[closeIdx].text;

        // 扫描内部顶层逗号分段与注释存在性
        bool hasAnyItem = false;
        bool mustBreak = forceBreak;
        for (size_t i = openIdx + 1; i < closeIdx; ++i) {
            if (toks_[i].kind == JsTokKind::LineComment || hasNewlineInText(toks_[i].text)) {
                mustBreak = true;
            }
            if (toks_[i].kind == JsTokKind::BlockComment) {
                if (toks_[i].hadNewlineBefore || (i + 1 < closeIdx && toks_[i + 1].hadNewlineBefore)) {
                    mustBreak = true;
                }
            }
            if (!isCommentTok(toks_[i])) hasAnyItem = true;
        }

        if (!hasAnyItem && !mustBreak) {
            // 空 () / [] / {}，可能只有单行块注释如 /* x */
            std::vector<DocId> inner;
            for (size_t i = openIdx + 1; i < closeIdx; ++i) inner.push_back(arena_.text(toks_[i].text));
            if (inner.empty()) return arena_.text(openCh + closeCh);
            return arena_.concat({ arena_.text(openCh), arena_.concatVec(inner), arena_.text(closeCh) });
        }

        if (!hasAnyItem && mustBreak) {
            // 仅含注释的空容器
            std::vector<DocId> cmtLines;
            for (size_t i = openIdx + 1; i < closeIdx; ++i) {
                if (!cmtLines.empty()) {
                    if (toks_[i].blankLineBefore) cmtLines.push_back(arena_.hardline());
                    cmtLines.push_back(arena_.hardline());
                }
                cmtLines.push_back(formatComment(toks_[i]));
            }
            return arena_.concat({
                arena_.text(openCh),
                arena_.indent(arena_.concat({ arena_.hardline(), arena_.concatVec(cmtLines) })),
                arena_.hardline(),
                arena_.text(closeCh),
            });
        }

        // 将 [openIdx+1, closeIdx) 按顶层 `,` 分段
        struct Segment {
            size_t start;
            size_t end;  // 不含 ','
            bool hasComma = false;
            size_t commaIdx = 0;
        };
        std::vector<Segment> segs;
        size_t segStart = openIdx + 1;
        size_t i = openIdx + 1;
        while (i < closeIdx) {
            const auto& tk = toks_[i];
            if (tk.kind == JsTokKind::Punct && (tk.text == "(" || tk.text == "[" || tk.text == "{")) {
                i = (matchClose_[i] < closeIdx) ? (matchClose_[i] + 1) : (i + 1);
                continue;
            }
            if (tk.kind == JsTokKind::TemplateHead) {
                while (i < closeIdx && toks_[i].kind != JsTokKind::TemplateTail) ++i;
                ++i;
                continue;
            }
            if (tk.kind == JsTokKind::Operator && tk.text == "<") {
                const size_t gc = findGenericClose(i, closeIdx);
                if (gc < closeIdx) {
                    i = gc + 1;
                    continue;
                }
            }
            if (tk.kind == JsTokKind::Punct && tk.text == ",") {
                segs.push_back(Segment{ segStart, i, true, i });
                segStart = i + 1;
            }
            ++i;
        }
        if (segStart < closeIdx) {
            // 检查末尾逗号后是否仅剩注释
            bool hasCode = false;
            for (size_t k = segStart; k < closeIdx; ++k) {
                if (!isCommentTok(toks_[k])) {
                    hasCode = true;
                    break;
                }
            }
            if (hasCode || segs.empty()) {
                segs.push_back(Segment{ segStart, closeIdx, false, 0 });
            } else if (!segs.empty()) {
                // 尾随注释归入最后一段末尾或附在后面
                segs.back().end = closeIdx;
                // 保留原有结构但不产生空段
            }
        }

        std::vector<DocId> bodyParts;
        for (size_t si = 0; si < segs.size(); ++si) {
            const Segment& seg = segs[si];
            if (si > 0) {
                if (toks_[seg.start].blankLineBefore) bodyParts.push_back(arena_.hardline());
                bodyParts.push_back(arena_.line());
            }
            const bool isLast = (si + 1 == segs.size());
            size_t exprEnd = seg.hasComma && seg.end == seg.commaIdx ? seg.commaIdx : seg.end;
            // 若尾随注释位于最后一个 ',' 之后，先只取 ',' 之前的表达式，逗号后再挂尾随注释
            const bool trailingCommentAfterComma = seg.hasComma && seg.end > seg.commaIdx + 1;
            if (trailingCommentAfterComma) exprEnd = seg.commaIdx;

            DocId itemDoc = formatExprRange(seg.start, exprEnd, true, inImportExport);
            std::vector<DocId> itemSeq;
            if (itemDoc != kInvalidDoc) itemSeq.push_back(itemDoc);
            if (!isLast) {
                itemSeq.push_back(arena_.text(","));
            } else if (allowTrailingComma && opts_.trailingComma == TrailingComma::All && segs.size() >= 1) {
                itemSeq.push_back(arena_.ifBreak(arena_.text(","), arena_.text("")));
            }
            if (seg.hasComma) {
                size_t cPos = seg.commaIdx + 1;
                const size_t nextLim = (!isLast) ? segs[si + 1].end : closeIdx;
                while (cPos < nextLim && isCommentTok(toks_[cPos]) && !toks_[cPos].hadNewlineBefore) {
                    if (toks_[cPos].kind == JsTokKind::LineComment) {
                        mustBreak = true;
                        itemSeq.push_back(arena_.lineSuffix(arena_.text(" " + toks_[cPos].text)));
                        ++cPos;
                    } else {
                        itemSeq.push_back(arena_.text(" " + toks_[cPos].text));
                        ++cPos;
                    }
                }
                if (!isLast) {
                    segs[si + 1].start = cPos;
                } else {
                    while (cPos < closeIdx) {
                        if (isCommentTok(toks_[cPos])) {
                            mustBreak = true;
                            itemSeq.push_back(arena_.hardline());
                            itemSeq.push_back(formatComment(toks_[cPos]));
                        }
                        ++cPos;
                    }
                }
            }
            bodyParts.push_back(arena_.concatVec(itemSeq));
        }

        const DocId edgeSep = spaceInside ? arena_.line() : arena_.softline();
        return arena_.group(
            arena_.concat({
                arena_.text(openCh),
                arena_.indent(arena_.concat({ edgeSep, arena_.concatVec(bodyParts) })),
                edgeSep,
                arena_.text(closeCh),
            }),
            mustBreak);
    }

    DocId formatBraceBlock(size_t openIdx, size_t closeIdx, bool isSwitchBody) {
        DocId inner = formatStatementList(openIdx + 1, closeIdx, isSwitchBody);
        if (inner == kInvalidDoc) return arena_.text("{}");
        return arena_.concat({
            arena_.text("{"),
            arena_.indent(arena_.concat({ arena_.hardline(), inner })),
            arena_.hardline(),
            arena_.text("}"),
        });
    }

    // 格式化连续的表达式区间 [start, end)
    DocId formatExprRange(size_t start, size_t end, bool allowLeadingComments, bool inImportExport) {
        if (start >= end) return kInvalidDoc;
        std::vector<DocId> out;
        size_t i = start;
        int angleDepth = 0;
        const JsToken* lastCode = nullptr;
        bool lastWasNewlineEmit = false;

        auto emitLeadingComments = [&](size_t& cur) {
            bool any = false;
            while (cur < end && isCommentTok(toks_[cur])) {
                const JsToken& cmt = toks_[cur];
                if (cmt.hadNewlineBefore || out.empty()) {
                    if (!out.empty()) {
                        if (cmt.blankLineBefore) out.push_back(arena_.hardline());
                        out.push_back(arena_.hardline());
                    }
                    out.push_back(formatComment(cmt));
                    lastWasNewlineEmit = (cmt.kind == JsTokKind::LineComment);
                    if (cmt.kind == JsTokKind::LineComment && cur + 1 < end) {
                        out.push_back(arena_.hardline());
                        lastWasNewlineEmit = true;
                    }
                    any = true;
                } else {
                    if (!out.empty() && lastCode &&
                        !(lastCode->kind == JsTokKind::Punct && (lastCode->text == "(" || lastCode->text == "["))) {
                        out.push_back(arena_.text(" "));
                    }
                    out.push_back(formatComment(cmt));
                    if (cmt.kind == JsTokKind::LineComment) {
                        if (cur + 1 < end) out.push_back(arena_.hardline());
                        lastWasNewlineEmit = true;
                    } else if (cur + 1 < end && !isCommentTok(toks_[cur + 1])) {
                        out.push_back(arena_.text(" "));
                    }
                    any = true;
                }
                ++cur;
            }
            return any;
        };

        if (!allowLeadingComments) {
            while (i < end && isCommentTok(toks_[i])) ++i;
        }

        // 先检测是否存在可折叠的链式 `.ident(...)` 序列（当处于顶层表达式、非 import 头部时）
        // 若出现 2 段以上 `.method(` 且总范围未跨越控制块，用局部缩进挂接 softline
        while (i < end) {
            if (isCommentTok(toks_[i])) {
                emitLeadingComments(i);
                continue;
            }

            const JsToken& tk = toks_[i];
            if (lastWasNewlineEmit) lastWasNewlineEmit = false;

            // ArrowParens 归一化：(x) => 或 x =>
            if (tk.kind == JsTokKind::Punct && tk.text == "(" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                const size_t after = nextSig(cIdx + 1, end);
                const bool beforeArrow = (after < end && toks_[after].kind == JsTokKind::Operator && toks_[after].text == "=>");
                if (beforeArrow && opts_.arrowParens == ArrowParens::Avoid) {
                    // 检查括号内是否仅有单个无注释标识符
                    if (cIdx == i + 2 && toks_[i + 1].kind == JsTokKind::Identifier &&
                        (!lastCode || lastCode->text != "async" || true)) {
                        const JsToken* pBefore = prevSigInRange(i, start);
                        const bool singleParamAllowed =
                            !pBefore || pBefore->text == "=" || pBefore->text == ":" ||
                            pBefore->text == "," || pBefore->text == "(" || pBefore->text == "[" ||
                            pBefore->text == "return" || pBefore->text == "=>" || pBefore->text == "?" ||
                            pBefore->text == "async";
                        if (singleParamAllowed) {
                            if (lastCode && isWordLike(*lastCode)) out.push_back(arena_.text(" "));
                            out.push_back(arena_.text(toks_[i + 1].text));
                            lastCode = &toks_[i + 1];
                            i = cIdx + 1;
                            continue;
                        }
                    }
                }
                // 普通括号分组
                if (lastCode) {
                    if (lastCode->kind == JsTokKind::Keyword &&
                        (lastCode->text == "if" || lastCode->text == "for" || lastCode->text == "while" ||
                         lastCode->text == "switch" || lastCode->text == "catch" || lastCode->text == "with" ||
                         lastCode->text == "return" || lastCode->text == "throw" || lastCode->text == "await" ||
                         lastCode->text == "yield" || lastCode->text == "typeof" || lastCode->text == "new")) {
                        out.push_back(arena_.text(" "));
                    } else if (lastCode->kind == JsTokKind::Operator && isBinarySpaceOp(lastCode->text)) {
                        out.push_back(arena_.text(" "));
                    } else if (lastCode->kind == JsTokKind::Punct &&
                               (lastCode->text == ":" || lastCode->text == "," || lastCode->text == "?")) {
                        out.push_back(arena_.text(" "));
                    }
                }
                out.push_back(formatDelimited(i, cIdx, false, true, false, inImportExport));
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // 裸单参箭头函数补括号：x => 变 (x) =>
            if (tk.kind == JsTokKind::Identifier && opts_.arrowParens == ArrowParens::Always) {
                const size_t nx = nextSig(i + 1, end);
                if (nx < end && toks_[nx].kind == JsTokKind::Operator && toks_[nx].text == "=>") {
                    if (lastCode && (isWordLike(*lastCode) ||
                                     (lastCode->kind == JsTokKind::Operator && isBinarySpaceOp(lastCode->text)) ||
                                     (lastCode->kind == JsTokKind::Punct &&
                                      (lastCode->text == ":" || lastCode->text == "," || lastCode->text == "?")))) {
                        out.push_back(arena_.text(" "));
                    }
                    out.push_back(arena_.text("(" + tk.text + ")"));
                    lastCode = &tk;
                    i = i + 1;
                    continue;
                }
            }

            // '[' ... ']'
            if (tk.kind == JsTokKind::Punct && tk.text == "[" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                if (lastCode &&
                    ((lastCode->kind == JsTokKind::Operator && isBinarySpaceOp(lastCode->text)) ||
                     (lastCode->kind == JsTokKind::Keyword &&
                      (lastCode->text == "return" || lastCode->text == "throw" || lastCode->text == "await" ||
                       lastCode->text == "yield" || lastCode->text == "of" || lastCode->text == "in" ||
                       lastCode->text == "export" || lastCode->text == "default")) ||
                     (lastCode->kind == JsTokKind::Punct &&
                      (lastCode->text == "," || lastCode->text == ":" || lastCode->text == "?")))) {
                    out.push_back(arena_.text(" "));
                }
                out.push_back(formatDelimited(i, cIdx, false, true, false, inImportExport));
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // '{' ... '}'
            if (tk.kind == JsTokKind::Punct && tk.text == "{" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                const BraceRole role = classifyBrace(i, start, inImportExport);
                if (lastCode && !(lastCode->kind == JsTokKind::Punct && (lastCode->text == "(" || lastCode->text == "["))) {
                    out.push_back(arena_.text(" "));
                }
                if (role == BraceRole::Block) {
                    const bool isSw = lastCode && lastCode->kind == JsTokKind::Punct && lastCode->text == ")" &&
                                      matchOpen_[i - 1] < toks_.size() &&
                                      prevSigInRange(matchOpen_[i - 1], start) &&
                                      prevSigInRange(matchOpen_[i - 1], start)->text == "switch";
                    out.push_back(formatBraceBlock(i, cIdx, isSw));
                } else {
                    out.push_back(formatDelimited(i, cIdx, true, role == BraceRole::ObjectOrPattern, false,
                                                  role == BraceRole::ImportExport));
                }
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // TemplateHead ... TemplateTail 插值拼接
            if (tk.kind == JsTokKind::TemplateHead) {
                if (lastCode &&
                    ((lastCode->kind == JsTokKind::Operator && isBinarySpaceOp(lastCode->text)) ||
                     (lastCode->kind == JsTokKind::Punct &&
                      (lastCode->text == ":" || lastCode->text == "," || lastCode->text == "?")) ||
                     (lastCode->kind == JsTokKind::Keyword &&
                      lastCode->text != "super" && lastCode->text != "this"))) {
                    out.push_back(arena_.text(" "));
                }
                out.push_back(arena_.text(tk.text));
                size_t cur = i + 1;
                while (cur < end) {
                    const size_t closeFrag = matchClose_[cur - 1];
                    if (closeFrag >= end) break;
                    DocId exprDoc = formatExprRange(cur, closeFrag, true, false);
                    if (exprDoc != kInvalidDoc) out.push_back(exprDoc);
                    out.push_back(arena_.text(toks_[closeFrag].text));
                    lastCode = &toks_[closeFrag];
                    cur = closeFrag + 1;
                    if (toks_[closeFrag].kind == JsTokKind::TemplateTail) break;
                }
                i = cur;
                continue;
            }

            // TS 泛型 `<`
            if (tk.kind == JsTokKind::Operator && tk.text == "<") {
                const size_t gc = findGenericClose(i, end);
                if (gc < end) {
                    ++angleDepth;
                    out.push_back(arena_.text("<"));
                    lastCode = &tk;
                    ++i;
                    continue;
                }
            }
            if (angleDepth > 0 && tk.kind == JsTokKind::Operator &&
                (tk.text == ">" || tk.text == ">>" || tk.text == ">>>")) {
                const int consume = std::min(angleDepth, static_cast<int>(tk.text.size()));
                angleDepth -= consume;
                out.push_back(arena_.text(tk.text.substr(0, static_cast<size_t>(consume))));
                if (consume < static_cast<int>(tk.text.size())) {
                    // 剩余 `>` 当普通运算符处理
                    out.push_back(arena_.text(" " + tk.text.substr(static_cast<size_t>(consume))));
                }
                lastCode = &tk;
                ++i;
                continue;
            }

            // 常规 token 间距决策
            bool needSpaceBefore = false;
            if (lastCode) {
                const std::string_view p = lastCode->text;
                const std::string_view c = tk.text;
                if (tk.kind == JsTokKind::Punct) {
                    if (c == "?" || c == ":") {
                        // 对象键值与 TS 类型注解 `k: v` 在 `:` 前不加空格，三元 `a ? b : c` 在 `?` 与 `:` 前加空格
                        if (c == "?") {
                            // TS 可选属性 `foo?: string` 不在 `?` 前加空格
                            const size_t nx = nextSig(i + 1, end);
                            const bool tsOpt = isTs_ && nx < end &&
                                               (toks_[nx].text == ":" || toks_[nx].text == "," ||
                                                toks_[nx].text == ")" || toks_[nx].text == ";");
                            needSpaceBefore = !tsOpt;
                        } else {
                            // `:`：若同组前面出现了三元 `?`（或简单判断：紧跟在逗号/左花括号/标识符后作属性标签 vs 三元）
                            // 检查同级是否出现过未被 `:` 配对的 `?`
                            int qBalance = 0;
                            for (size_t b = i; b > start;) {
                                --b;
                                if (toks_[b].kind == JsTokKind::Punct) {
                                    if (toks_[b].text == ")" || toks_[b].text == "]" || toks_[b].text == "}") {
                                        if (matchOpen_[b] >= start) {
                                            b = matchOpen_[b];
                                            continue;
                                        }
                                    }
                                    if (toks_[b].text == ":" || toks_[b].text == "," || toks_[b].text == ";") break;
                                    if (toks_[b].text == "?") {
                                        ++qBalance;
                                        break;
                                    }
                                }
                            }
                            needSpaceBefore = (qBalance > 0);
                        }
                    } else {
                        needSpaceBefore = false;
                    }
                } else if (tk.kind == JsTokKind::Operator) {
                    if (c == "++" || c == "--" || c == "!" || c == "~" || c == "?.") {
                        needSpaceBefore = false;
                    } else if (c == "...") {
                        needSpaceBefore = !(lastCode->kind == JsTokKind::Punct &&
                                            (p == "(" || p == "[" || p == "{"));
                    } else if ((c == "+" || c == "-") && isUnaryPrefixPrev(lastCode)) {
                        needSpaceBefore = (lastCode->kind == JsTokKind::Keyword) ||
                                          (lastCode->kind == JsTokKind::Operator && p == c);
                    } else if (c == "<" && angleDepth > 0) {
                        needSpaceBefore = false;
                    } else {
                        needSpaceBefore = true;
                    }
                } else {
                    // Identifier / Keyword / Literal / Regex / Template
                    if (lastCode->kind == JsTokKind::Punct) {
                        needSpaceBefore = (p == "," || p == ":" || p == "?" || p == ")");
                        if (p == ")" && (tk.kind == JsTokKind::Punct)) needSpaceBefore = false;
                    } else if (lastCode->kind == JsTokKind::Operator) {
                        if (p == "!" || p == "~" || p == "..." || p == "?.") {
                            needSpaceBefore = false;
                        } else if ((p == "+" || p == "-") &&
                                   isUnaryPrefixPrev(prevSigInRange(i - 1, start))) {
                            needSpaceBefore = false;
                        } else if (p == "++" || p == "--") {
                            needSpaceBefore = isWordLike(tk);
                        } else if (p == "<" && angleDepth > 0) {
                            needSpaceBefore = false;
                        } else if (p == ">" && angleDepth == 0) {
                            // 刚刚闭合泛型 `Foo<T> bar` 或 `a > b`
                            const size_t pIdx = prevSigIdxInRange(i, start);
                            if (pIdx > start && toks_[pIdx - 1].kind != JsTokKind::Punct &&
                                toks_[pIdx - 1].kind != JsTokKind::Operator) {
                                needSpaceBefore = true;
                            }
                        } else {
                            needSpaceBefore = true;
                        }
                    } else {
                        needSpaceBefore = true;
                    }
                }
            }

            if (needSpaceBefore) out.push_back(arena_.text(" "));
            out.push_back(arena_.text(tokenTextNormalized(tk)));
            lastCode = &tk;
            ++i;
        }
        return out.empty() ? kInvalidDoc : arena_.concatVec(out);
    }

    DocId formatStatementList(size_t start, size_t end, bool isSwitchBody) {
        std::vector<DocId> stmts;
        size_t cur = start;

        while (cur < end) {
            // 收集前导独立注释
            while (cur < end && isCommentTok(toks_[cur])) {
                if (!stmts.empty()) {
                    if (toks_[cur].blankLineBefore) stmts.push_back(arena_.hardline());
                    stmts.push_back(arena_.hardline());
                }
                stmts.push_back(formatComment(toks_[cur]));
                ++cur;
            }
            if (cur >= end) break;

            // 空分号语句 `;`
            if (toks_[cur].kind == JsTokKind::Punct && toks_[cur].text == ";") {
                if (!stmts.empty()) stmts.push_back(arena_.hardline());
                stmts.push_back(arena_.text(";"));
                ++cur;
                continue;
            }

            if (!stmts.empty()) {
                if (toks_[cur].blankLineBefore) stmts.push_back(arena_.hardline());
                stmts.push_back(arena_.hardline());
            }

            // switch 分支标签 `case x:` / `default:`
            if (isSwitchBody && toks_[cur].kind == JsTokKind::Keyword &&
                (toks_[cur].text == "case" || toks_[cur].text == "default")) {
                size_t colonPos = cur + 1;
                while (colonPos < end) {
                    if (toks_[colonPos].kind == JsTokKind::Punct) {
                        if (toks_[colonPos].text == "(" || toks_[colonPos].text == "[" ||
                            toks_[colonPos].text == "{") {
                            colonPos = (matchClose_[colonPos] < end) ? (matchClose_[colonPos] + 1) : (colonPos + 1);
                            continue;
                        }
                        if (toks_[colonPos].text == ":") break;
                    }
                    ++colonPos;
                }
                std::vector<DocId> caseHdr;
                if (toks_[cur].text == "case") {
                    caseHdr.push_back(arena_.text("case "));
                    DocId cond = formatExprRange(cur + 1, colonPos, true, false);
                    if (cond != kInvalidDoc) caseHdr.push_back(cond);
                } else {
                    caseHdr.push_back(arena_.text("default"));
                }
                caseHdr.push_back(arena_.text(":"));
                cur = (colonPos < end) ? (colonPos + 1) : end;
                appendTrailingLineComment(cur, end, caseHdr);

                // 收集到下一个 case / default / 块结束为止的子语句
                size_t subEnd = cur;
                while (subEnd < end) {
                    if (toks_[subEnd].kind == JsTokKind::Punct &&
                        (toks_[subEnd].text == "(" || toks_[subEnd].text == "[" || toks_[subEnd].text == "{")) {
                        subEnd = (matchClose_[subEnd] < end) ? (matchClose_[subEnd] + 1) : (subEnd + 1);
                        continue;
                    }
                    if (toks_[subEnd].kind == JsTokKind::Keyword &&
                        (toks_[subEnd].text == "case" || toks_[subEnd].text == "default")) {
                        break;
                    }
                    ++subEnd;
                }
                DocId subBody = formatStatementList(cur, subEnd, false);
                if (subBody != kInvalidDoc) {
                    stmts.push_back(arena_.concat({
                        arena_.concatVec(caseHdr),
                        arena_.indent(arena_.concat({ arena_.hardline(), subBody })),
                    }));
                } else {
                    stmts.push_back(arena_.concatVec(caseHdr));
                }
                cur = subEnd;
                continue;
            }

            // 识别当前语句是否为纯声明/控制块语句（这类语句以 `}` 自然结束，不额外补 `;`）
            const bool isBlockStmtHead = [&]() -> bool {
                size_t k = cur;
                if (k < end && toks_[k].kind == JsTokKind::Keyword &&
                    (toks_[k].text == "export" || toks_[k].text == "declare")) {
                    k = nextSig(k + 1, end);
                    if (k < end && toks_[k].kind == JsTokKind::Keyword && toks_[k].text == "default") {
                        k = nextSig(k + 1, end);
                    }
                }
                if (k < end && toks_[k].kind == JsTokKind::Keyword && toks_[k].text == "async") {
                    k = nextSig(k + 1, end);
                }
                if (k >= end) return false;
                if (toks_[k].kind == JsTokKind::Punct && toks_[k].text == "{") return true;
                if (toks_[k].kind == JsTokKind::Keyword) {
                    const std::string_view kw = toks_[k].text;
                    return kw == "if" || kw == "for" || kw == "while" || kw == "do" ||
                           kw == "switch" || kw == "try" || kw == "with" || kw == "function" ||
                           kw == "class" || kw == "interface" || kw == "enum" || kw == "namespace";
                }
                return false;
            }();

            // 识别当前语句边界（到 `;` / 控制块结束 `}` / ASI 换行）
            const bool inImpExp = toks_[cur].kind == JsTokKind::Keyword &&
                                  (toks_[cur].text == "import" || toks_[cur].text == "export");
            size_t stmtEnd = cur;
            bool endedBySemi = false;
            bool endedByBlock = false;
            const JsToken* lastSig = nullptr;

            while (stmtEnd < end) {
                const auto& t = toks_[stmtEnd];
                if (isCommentTok(t)) {
                    ++stmtEnd;
                    continue;
                }
                if (lastSig && t.hadNewlineBefore) {
                    if (lastSig->kind == JsTokKind::Keyword &&
                        (lastSig->text == "return" || lastSig->text == "throw" ||
                         lastSig->text == "break" || lastSig->text == "continue")) {
                        break;
                    }
                    if (isExprEndTok(*lastSig) && !isContinuationOpAfterNewline(t)) {
                        // 例外：do { ... } while (...) 与 if (...) ... else 与 try ... catch/finally
                        if (!(lastSig->text == "}" &&
                              (t.text == "else" || t.text == "catch" || t.text == "finally" ||
                               t.text == "while"))) {
                            break;
                        }
                    }
                }

                if (t.kind == JsTokKind::Punct && t.text == ";") {
                    endedBySemi = true;
                    break;
                }
                if (t.kind == JsTokKind::Punct && (t.text == "(" || t.text == "[")) {
                    stmtEnd = (matchClose_[stmtEnd] < end) ? matchClose_[stmtEnd] : stmtEnd;
                    lastSig = &toks_[stmtEnd];
                    ++stmtEnd;
                    continue;
                }
                if (t.kind == JsTokKind::Punct && t.text == "{") {
                    const BraceRole role = classifyBrace(stmtEnd, cur, inImpExp);
                    const size_t closeB = (matchClose_[stmtEnd] < end) ? matchClose_[stmtEnd] : stmtEnd;
                    if (role == BraceRole::Block && isBlockStmtHead) {
                        const size_t after = nextSig(closeB + 1, end);
                        const bool continuesBlock =
                            after < end && toks_[after].kind == JsTokKind::Keyword &&
                            (toks_[after].text == "else" || toks_[after].text == "catch" ||
                             toks_[after].text == "finally" || toks_[after].text == "while");
                        if (!continuesBlock) {
                            stmtEnd = closeB + 1;
                            endedByBlock = true;
                            break;
                        }
                    }
                    stmtEnd = closeB;
                    lastSig = &toks_[stmtEnd];
                    ++stmtEnd;
                    continue;
                }
                if (t.kind == JsTokKind::Keyword && t.text == "for") {
                    // `for (init; cond; upd)` 内部的分号不提前截断外层语句
                    const size_t lp = nextSig(stmtEnd + 1, end);
                    if (lp < end && toks_[lp].text == "(" && matchClose_[lp] < end) {
                        stmtEnd = matchClose_[lp];
                        lastSig = &toks_[stmtEnd];
                        ++stmtEnd;
                        continue;
                    }
                }
                lastSig = &t;
                ++stmtEnd;
            }

            // 若遇到控制结构结束后的多余 `;`，一并消费但不输出多余分号
            size_t consumeAfter = stmtEnd;
            if (endedBySemi) {
                consumeAfter = stmtEnd + 1;
            } else if (endedByBlock && stmtEnd < end && toks_[stmtEnd].kind == JsTokKind::Punct &&
                       toks_[stmtEnd].text == ";") {
                endedBySemi = true;
                consumeAfter = stmtEnd + 1;
            }

            // 处理 `for (a; b; c)` 头部分号格式化
            DocId stmtDoc = formatSingleStatement(cur, stmtEnd, inImpExp);
            std::vector<DocId> stmtParts;
            if (stmtDoc != kInvalidDoc) stmtParts.push_back(stmtDoc);

            if (!endedByBlock) {
                if (opts_.semi) {
                    stmtParts.push_back(arena_.text(";"));
                } else if (endedBySemi) {
                    const size_t nxSig = nextSig(consumeAfter, end);
                    if (nxSig < end && isDangerousAsiStart(toks_[nxSig])) {
                        stmtParts.push_back(arena_.text(";"));
                    }
                }
            }
            cur = consumeAfter;
            appendTrailingLineComment(cur, end, stmtParts);
            stmts.push_back(arena_.concatVec(stmtParts));
        }
        return stmts.empty() ? kInvalidDoc : arena_.concatVec(stmts);
    }

    DocId formatSingleStatement(size_t start, size_t end, bool inImpExp) {
        // 识别 `for (init; cond; step) body` 以正确排版圆括号内的两个 `;`
        if (start < end && toks_[start].kind == JsTokKind::Keyword && toks_[start].text == "for") {
            size_t lp = nextSig(start + 1, end);
            if (lp < end && toks_[lp].kind == JsTokKind::Keyword && toks_[lp].text == "await") {
                lp = nextSig(lp + 1, end);
            }
            if (lp < end && toks_[lp].text == "(" && matchClose_[lp] < end) {
                const size_t rp = matchClose_[lp];
                std::vector<DocId> hdr;
                hdr.push_back(formatExprRange(start, lp, true, false));
                hdr.push_back(arena_.text(" ("));
                // 扫描 rp 内分号
                std::vector<size_t> semis;
                for (size_t k = lp + 1; k < rp; ++k) {
                    if (toks_[k].kind == JsTokKind::Punct &&
                        (toks_[k].text == "(" || toks_[k].text == "[" || toks_[k].text == "{")) {
                        k = (matchClose_[k] < rp) ? matchClose_[k] : k;
                        continue;
                    }
                    if (toks_[k].kind == JsTokKind::Punct && toks_[k].text == ";") semis.push_back(k);
                }
                if (semis.size() == 2) {
                    DocId p1 = formatExprRange(lp + 1, semis[0], true, false);
                    DocId p2 = formatExprRange(semis[0] + 1, semis[1], true, false);
                    DocId p3 = formatExprRange(semis[1] + 1, rp, true, false);
                    if (p1 != kInvalidDoc) hdr.push_back(p1);
                    hdr.push_back(arena_.text(p2 != kInvalidDoc ? "; " : ";"));
                    if (p2 != kInvalidDoc) hdr.push_back(p2);
                    hdr.push_back(arena_.text(p3 != kInvalidDoc ? "; " : ";"));
                    if (p3 != kInvalidDoc) hdr.push_back(p3);
                } else {
                    DocId inside = formatExprRange(lp + 1, rp, true, false);
                    if (inside != kInvalidDoc) hdr.push_back(inside);
                }
                hdr.push_back(arena_.text(")"));
                if (rp + 1 < end) {
                    DocId tail = formatExprRange(rp + 1, end, true, false);
                    if (tail != kInvalidDoc) {
                        hdr.push_back(arena_.text(" "));
                        hdr.push_back(tail);
                    }
                }
                return arena_.concatVec(hdr);
            }
        }
        return formatExprRange(start, end, true, inImpExp);
    }
};

}  // namespace

FormatResult formatJs(std::string_view text, const FormatOptions& opts, bool isTypeScript) {
    const std::string norm = normalizeLf(stripUtf8Bom(text));
    std::vector<JsToken> tokens;
    FormatResult err;
    if (!lexJsTokens(norm, isTypeScript, tokens, err)) return err;

    bool hasCodeOrComment = false;
    for (const auto& tk : tokens) {
        if (tk.kind != JsTokKind::Eof) {
            hasCodeOrComment = true;
            break;
        }
    }
    if (!hasCodeOrComment) return { true, "", 0, 0, {} };

    JsFormatter fmt(tokens, opts, isTypeScript);
    DocArena* arena = nullptr;
    const DocId root = fmt.buildRoot(arena);
    const DocId withTrailingNl = arena->concat({ root, arena->hardline() });

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(*arena, withTrailingNl, opts, text);
    return res;
}

}  // namespace el::format::detail
