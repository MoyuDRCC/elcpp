// Java 结构化 Doc IR 格式化器：支持包/导入分组、注解排版、泛型消歧、Javadoc 对齐、Lambda/流式链与注释保真。
#include "fmt_java_internal.h"

#include <algorithm>
#include <string>
#include <vector>

namespace el::format::detail {

namespace {

bool isJavaCommentTok(const JavaToken& tk) {
    return tk.kind == JavaTokKind::LineComment || tk.kind == JavaTokKind::BlockComment ||
           tk.kind == JavaTokKind::Javadoc;
}

bool hasNewlineInJavaText(std::string_view s) {
    return s.find('\n') != std::string_view::npos;
}

bool isJavaWordLike(const JavaToken& tk) {
    return tk.kind == JavaTokKind::Identifier || tk.kind == JavaTokKind::Keyword ||
           tk.kind == JavaTokKind::Number;
}

bool isJavaBinarySpaceOp(std::string_view op) {
    return op != "++" && op != "--" && op != "..." && op != "::" && op != "!" && op != "~";
}

bool isJavaUnaryPrefixPrev(const JavaToken* prev) {
    if (!prev) return true;
    if (prev->kind == JavaTokKind::Punct) {
        return prev->text == "(" || prev->text == "[" || prev->text == "{" ||
               prev->text == "," || prev->text == ";" || prev->text == ":" || prev->text == "?";
    }
    if (prev->kind == JavaTokKind::Operator) {
        return prev->text != "++" && prev->text != "--";
    }
    if (prev->kind == JavaTokKind::Keyword) {
        return prev->text == "return" || prev->text == "throw" || prev->text == "case" ||
               prev->text == "yield" || prev->text == "new" || prev->text == "else" ||
               prev->text == "assert" || prev->text == "instanceof";
    }
    return false;
}

class JavaFormatter {
public:
    JavaFormatter(const std::vector<JavaToken>& tokens, const FormatOptions& opts)
        : toks_(tokens), opts_(opts), arena_(tokens.size() * 24 + 128) {
        buildMatchTable();
    }

    DocId buildRoot(DocArena*& outArena) {
        outArena = &arena_;
        DocId body = formatStatementList(0, toks_.size() - 1, false, true);
        return (body == kInvalidDoc) ? arena_.text("") : body;
    }

private:
    const std::vector<JavaToken>& toks_;
    const FormatOptions& opts_;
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
            if (tk.kind == JavaTokKind::Punct) {
                if (tk.text == "(" || tk.text == "[" || tk.text == "{") {
                    stack.push_back(i);
                } else if ((tk.text == ")" || tk.text == "]" || tk.text == "}") && !stack.empty()) {
                    const size_t open = stack.back();
                    stack.pop_back();
                    matchClose_[open] = i;
                    matchOpen_[i] = open;
                }
            }
        }
    }

    size_t nextSig(size_t i, size_t limit) const {
        while (i < limit && isJavaCommentTok(toks_[i])) ++i;
        return i;
    }

    const JavaToken* prevSigInRange(size_t i, size_t lower) const {
        while (i > lower) {
            --i;
            if (!isJavaCommentTok(toks_[i])) return &toks_[i];
        }
        return nullptr;
    }

    size_t prevSigIdxInRange(size_t i, size_t lower) const {
        while (i > lower) {
            --i;
            if (!isJavaCommentTok(toks_[i])) return i;
        }
        return toks_.size();
    }

    // 探测 Java 泛型 `<...>` 闭合位置；区别于比较运算符 `a < b`
    size_t findJavaGenericClose(size_t ltIdx, size_t limit) const {
        if (ltIdx >= limit || toks_[ltIdx].kind != JavaTokKind::Operator || toks_[ltIdx].text != "<") {
            return toks_.size();
        }
        const size_t pIdx = prevSigIdxInRange(ltIdx, 0);
        if (pIdx < toks_.size()) {
            const JavaToken& prev = toks_[pIdx];
            const bool okPrev =
                prev.kind == JavaTokKind::Identifier ||
                (prev.kind == JavaTokKind::Punct && (prev.text == "." || prev.text == "]" || prev.text == ">")) ||
                (prev.kind == JavaTokKind::Keyword &&
                 (prev.text == "public" || prev.text == "protected" || prev.text == "private" ||
                  prev.text == "static" || prev.text == "final" || prev.text == "abstract" ||
                  prev.text == "default" || prev.text == "synchronized" || prev.text == "native" ||
                  prev.text == "class" || prev.text == "interface" || prev.text == "record" ||
                  prev.text == "extends" || prev.text == "implements"));
            if (!okPrev) return toks_.size();
        }

        int depth = 1;
        size_t i = ltIdx + 1;
        while (i < limit && depth > 0) {
            const auto& tk = toks_[i];
            if (tk.kind == JavaTokKind::Punct) {
                if (tk.text == "(" || tk.text == "[" || tk.text == "{") {
                    i = (matchClose_[i] < limit) ? (matchClose_[i] + 1) : (i + 1);
                    continue;
                }
                if (tk.text == ";" || tk.text == ":") return toks_.size();
            } else if (tk.kind == JavaTokKind::Operator) {
                if (tk.text == "&&" || tk.text == "||" || tk.text == "==" || tk.text == "!=" ||
                    tk.text == "<=" || tk.text == ">=" || tk.text == "=" || tk.text == "+" ||
                    tk.text == "-" || tk.text == "*" || tk.text == "/" || tk.text == "%" ||
                    tk.text == "!" || tk.text == "->") {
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

    bool isArrayInitializerBrace(size_t braceIdx, size_t rangeStart) const {
        const size_t pIdx = prevSigIdxInRange(braceIdx, rangeStart);
        if (pIdx >= toks_.size()) return false;
        const JavaToken& prev = toks_[pIdx];
        if (prev.kind == JavaTokKind::Operator && prev.text == "=") return true;
        if (prev.kind == JavaTokKind::Punct &&
            (prev.text == "]" || prev.text == "," || prev.text == "(" || prev.text == "{")) {
            return true;
        }
        return false;
    }

    DocId formatComment(const JavaToken& cmt) {
        if (cmt.kind != JavaTokKind::Javadoc || !hasNewlineInJavaText(cmt.text)) {
            return arena_.text(cmt.text);
        }
        // 多行 Javadoc 规范化：`/**` 后逐行对齐 ` * ...` 并随当前块缩进
        std::vector<std::string_view> lines;
        const std::string_view raw = cmt.text;
        size_t pos = 0;
        while (pos <= raw.size()) {
            const size_t nl = raw.find('\n', pos);
            if (nl == std::string_view::npos) {
                lines.push_back(raw.substr(pos));
                break;
            }
            lines.push_back(raw.substr(pos, nl - pos));
            pos = nl + 1;
        }
        std::vector<DocId> docs;
        for (size_t li = 0; li < lines.size(); ++li) {
            if (li > 0) docs.push_back(arena_.hardline());
            std::string_view t = trimAscii(lines[li]);
            if (li == 0) {
                docs.push_back(arena_.text(t));
            } else if (t.rfind("*/", 0) == 0 || t == "*") {
                docs.push_back(arena_.text(" " + std::string(t)));
            } else if (!t.empty() && t.front() == '*') {
                docs.push_back(arena_.text(" " + std::string(t)));
            } else {
                docs.push_back(arena_.text(" * " + std::string(t)));
            }
        }
        return arena_.concatVec(docs);
    }

    void appendTrailingLineComment(size_t& cur, size_t limit, std::vector<DocId>& docs) {
        if (cur < limit && isJavaCommentTok(toks_[cur]) && !toks_[cur].hadNewlineBefore) {
            const JavaToken& cmt = toks_[cur];
            const size_t after = cur + 1;
            const bool followedByNlOrEnd = (after >= limit) || toks_[after].hadNewlineBefore;
            if (cmt.kind == JavaTokKind::LineComment) {
                docs.push_back(arena_.lineSuffix(arena_.text(" " + cmt.text)));
                ++cur;
            } else if (followedByNlOrEnd && !hasNewlineInJavaText(cmt.text)) {
                docs.push_back(arena_.lineSuffix(arena_.text(" " + cmt.text)));
                ++cur;
            }
        }
    }

    DocId formatDelimited(size_t openIdx, size_t closeIdx, bool spaceInside, bool forceBreak) {
        const std::string& openCh = toks_[openIdx].text;
        const std::string& closeCh = toks_[closeIdx].text;

        bool hasAnyItem = false;
        bool mustBreak = forceBreak;
        for (size_t i = openIdx + 1; i < closeIdx; ++i) {
            if (toks_[i].kind == JavaTokKind::LineComment || hasNewlineInJavaText(toks_[i].text)) {
                mustBreak = true;
            }
            if (toks_[i].kind == JavaTokKind::BlockComment || toks_[i].kind == JavaTokKind::Javadoc) {
                if (toks_[i].hadNewlineBefore || (i + 1 < closeIdx && toks_[i + 1].hadNewlineBefore)) {
                    mustBreak = true;
                }
            }
            if (!isJavaCommentTok(toks_[i])) hasAnyItem = true;
        }

        if (!hasAnyItem && !mustBreak) {
            std::vector<DocId> inner;
            for (size_t i = openIdx + 1; i < closeIdx; ++i) inner.push_back(arena_.text(toks_[i].text));
            if (inner.empty()) return arena_.text(openCh + closeCh);
            return arena_.concat({ arena_.text(openCh), arena_.concatVec(inner), arena_.text(closeCh) });
        }

        if (!hasAnyItem && mustBreak) {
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

        struct Segment {
            size_t start;
            size_t end;
            bool hasComma = false;
            size_t commaIdx = 0;
        };
        std::vector<Segment> segs;
        size_t segStart = openIdx + 1;
        size_t i = openIdx + 1;
        while (i < closeIdx) {
            const auto& tk = toks_[i];
            if (tk.kind == JavaTokKind::Punct && (tk.text == "(" || tk.text == "[" || tk.text == "{")) {
                i = (matchClose_[i] < closeIdx) ? (matchClose_[i] + 1) : (i + 1);
                continue;
            }
            if (tk.kind == JavaTokKind::Operator && tk.text == "<") {
                const size_t gc = findJavaGenericClose(i, closeIdx);
                if (gc < closeIdx) {
                    i = gc + 1;
                    continue;
                }
            }
            if (tk.kind == JavaTokKind::Punct && tk.text == ",") {
                segs.push_back(Segment{ segStart, i, true, i });
                segStart = i + 1;
            }
            ++i;
        }
        if (segStart < closeIdx) {
            bool hasCode = false;
            for (size_t k = segStart; k < closeIdx; ++k) {
                if (!isJavaCommentTok(toks_[k])) {
                    hasCode = true;
                    break;
                }
            }
            if (hasCode || segs.empty()) {
                segs.push_back(Segment{ segStart, closeIdx, false, 0 });
            } else if (!segs.empty()) {
                segs.back().end = closeIdx;
            }
        }

        std::vector<DocId> bodyParts;
        for (size_t si = 0; si < segs.size(); ++si) {
            Segment& seg = segs[si];
            if (si > 0) {
                if (toks_[seg.start].blankLineBefore) bodyParts.push_back(arena_.hardline());
                bodyParts.push_back(arena_.line());
            }
            const bool isLast = (si + 1 == segs.size());
            const bool trailingCommentAfterComma = seg.hasComma && seg.end > seg.commaIdx + 1;
            const size_t exprEnd = trailingCommentAfterComma ? seg.commaIdx : seg.end;

            DocId itemDoc = formatExprRange(seg.start, exprEnd, true);
            std::vector<DocId> itemSeq;
            if (itemDoc != kInvalidDoc) itemSeq.push_back(itemDoc);
            if (!isLast) itemSeq.push_back(arena_.text(","));
            if (seg.hasComma) {
                size_t cPos = seg.commaIdx + 1;
                const size_t nextLim = (!isLast) ? segs[si + 1].end : closeIdx;
                while (cPos < nextLim && isJavaCommentTok(toks_[cPos]) && !toks_[cPos].hadNewlineBefore) {
                    if (toks_[cPos].kind == JavaTokKind::LineComment) {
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
                        if (isJavaCommentTok(toks_[cPos])) {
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
        DocId inner = formatStatementList(openIdx + 1, closeIdx, isSwitchBody, false);
        if (inner == kInvalidDoc) return arena_.text("{}");
        return arena_.concat({
            arena_.text("{"),
            arena_.indent(arena_.concat({ arena_.hardline(), inner })),
            arena_.hardline(),
            arena_.text("}"),
        });
    }

    DocId formatExprRange(size_t start, size_t end, bool allowLeadingComments) {
        if (start >= end) return kInvalidDoc;

        // 统计顶层 `.ident(` 链式调用段数；若 >= 2 段且非注解/import，使用可折行链式分组
        if (!allowLeadingComments || start < end) {
            std::vector<size_t> chainDots;
            bool allowChainSplit = true;
            for (size_t k = start; k < end;) {
                const auto& tk = toks_[k];
                if (tk.kind == JavaTokKind::Punct && (tk.text == "(" || tk.text == "[" || tk.text == "{")) {
                    k = (matchClose_[k] < end) ? (matchClose_[k] + 1) : (k + 1);
                    continue;
                }
                if (tk.kind == JavaTokKind::Operator && tk.text == "<") {
                    const size_t gc = findJavaGenericClose(k, end);
                    if (gc < end) {
                        k = gc + 1;
                        continue;
                    }
                }
                if (tk.kind == JavaTokKind::Keyword &&
                    (tk.text == "import" || tk.text == "package" || tk.text == "class" ||
                     tk.text == "interface" || tk.text == "enum" || tk.text == "record")) {
                    allowChainSplit = false;
                    break;
                }
                if (tk.kind == JavaTokKind::Operator && tk.text == "=") {
                    // 等号右侧交由递归子表达式，不把 `a = x.y().z()` 整体当作纯链
                    allowChainSplit = false;
                    break;
                }
                if (tk.kind == JavaTokKind::Punct && tk.text == "." && k > start) {
                    const size_t nxId = nextSig(k + 1, end);
                    if (nxId < end && toks_[nxId].kind == JavaTokKind::Identifier) {
                        const size_t nxParen = nextSig(nxId + 1, end);
                        if (nxParen < end && toks_[nxParen].kind == JavaTokKind::Punct &&
                            toks_[nxParen].text == "(") {
                            chainDots.push_back(k);
                        }
                    }
                }
                ++k;
            }
            if (allowChainSplit && chainDots.size() >= 2 && chainDots[0] > start) {
                // 检测链中是否已人为换行，若是则强制折行保持可读
                bool anyNl = false;
                for (size_t d : chainDots) {
                    if (toks_[d].hadNewlineBefore) {
                        anyNl = true;
                        break;
                    }
                }
                std::vector<DocId> chainParts;
                DocId head = formatExprRangeRaw(start, chainDots[0], allowLeadingComments);
                if (head != kInvalidDoc) chainParts.push_back(head);
                std::vector<DocId> tail;
                for (size_t ci = 0; ci < chainDots.size(); ++ci) {
                    const size_t segStart = chainDots[ci];
                    const size_t segEnd = (ci + 1 < chainDots.size()) ? chainDots[ci + 1] : end;
                    tail.push_back(arena_.softline());
                    DocId segDoc = formatExprRangeRaw(segStart, segEnd, true);
                    if (segDoc != kInvalidDoc) tail.push_back(segDoc);
                }
                chainParts.push_back(arena_.indent(arena_.concatVec(tail)));
                return arena_.group(arena_.concatVec(chainParts), anyNl);
            }
        }
        return formatExprRangeRaw(start, end, allowLeadingComments);
    }

    DocId formatExprRangeRaw(size_t start, size_t end, bool allowLeadingComments) {
        if (start >= end) return kInvalidDoc;
        std::vector<DocId> out;
        size_t i = start;
        int angleDepth = 0;
        const JavaToken* lastCode = nullptr;

        if (!allowLeadingComments) {
            while (i < end && isJavaCommentTok(toks_[i])) ++i;
        }

        while (i < end) {
            if (isJavaCommentTok(toks_[i])) {
                while (i < end && isJavaCommentTok(toks_[i])) {
                    const JavaToken& cmt = toks_[i];
                    if (cmt.hadNewlineBefore || out.empty()) {
                        if (!out.empty()) {
                            if (cmt.blankLineBefore) out.push_back(arena_.hardline());
                            out.push_back(arena_.hardline());
                        }
                        out.push_back(formatComment(cmt));
                        if ((cmt.kind == JavaTokKind::LineComment || cmt.kind == JavaTokKind::Javadoc) &&
                            i + 1 < end) {
                            out.push_back(arena_.hardline());
                        }
                    } else {
                        if (!out.empty() && lastCode &&
                            !(lastCode->kind == JavaTokKind::Punct &&
                              (lastCode->text == "(" || lastCode->text == "["))) {
                            out.push_back(arena_.text(" "));
                        }
                        out.push_back(formatComment(cmt));
                        if (cmt.kind == JavaTokKind::LineComment && i + 1 < end) {
                            out.push_back(arena_.hardline());
                        } else if (i + 1 < end && !isJavaCommentTok(toks_[i + 1])) {
                            out.push_back(arena_.text(" "));
                        }
                    }
                    ++i;
                }
                continue;
            }

            const JavaToken& tk = toks_[i];

            // '(' ... ')'
            if (tk.kind == JavaTokKind::Punct && tk.text == "(" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                if (lastCode) {
                    if (lastCode->kind == JavaTokKind::Keyword &&
                        (lastCode->text == "if" || lastCode->text == "for" || lastCode->text == "while" ||
                         lastCode->text == "switch" || lastCode->text == "catch" ||
                         lastCode->text == "synchronized" || lastCode->text == "try" ||
                         lastCode->text == "return" || lastCode->text == "throw" ||
                         lastCode->text == "assert")) {
                        out.push_back(arena_.text(" "));
                    } else if (lastCode->kind == JavaTokKind::Operator && isJavaBinarySpaceOp(lastCode->text)) {
                        out.push_back(arena_.text(" "));
                    } else if (lastCode->kind == JavaTokKind::Punct &&
                               (lastCode->text == ":" || lastCode->text == "," || lastCode->text == "?")) {
                        out.push_back(arena_.text(" "));
                    }
                }
                // `try (res1; res2)` 资源列表
                bool hasSemiInside = false;
                for (size_t k = i + 1; k < cIdx; ++k) {
                    if (toks_[k].kind == JavaTokKind::Punct &&
                        (toks_[k].text == "(" || toks_[k].text == "[" || toks_[k].text == "{")) {
                        k = (matchClose_[k] < cIdx) ? matchClose_[k] : k;
                        continue;
                    }
                    if (toks_[k].kind == JavaTokKind::Punct && toks_[k].text == ";") {
                        hasSemiInside = true;
                        break;
                    }
                }
                if (hasSemiInside) {
                    std::vector<DocId> resParts;
                    resParts.push_back(arena_.text("("));
                    size_t segS = i + 1;
                    bool firstSeg = true;
                    for (size_t k = i + 1; k <= cIdx; ++k) {
                        if (k < cIdx && toks_[k].kind == JavaTokKind::Punct &&
                            (toks_[k].text == "(" || toks_[k].text == "[" || toks_[k].text == "{")) {
                            k = (matchClose_[k] < cIdx) ? matchClose_[k] : k;
                            continue;
                        }
                        if (k == cIdx || (toks_[k].kind == JavaTokKind::Punct && toks_[k].text == ";")) {
                            DocId sd = formatExprRange(segS, k, true);
                            if (sd != kInvalidDoc) {
                                if (!firstSeg) resParts.push_back(arena_.line());
                                resParts.push_back(sd);
                                if (k < cIdx) resParts.push_back(arena_.text(";"));
                                firstSeg = false;
                            }
                            segS = k + 1;
                        }
                    }
                    resParts.push_back(arena_.text(")"));
                    out.push_back(arena_.group(arena_.concatVec(resParts)));
                } else {
                    out.push_back(formatDelimited(i, cIdx, false, false));
                }
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // '[' ... ']'
            if (tk.kind == JavaTokKind::Punct && tk.text == "[" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                if (lastCode && lastCode->kind == JavaTokKind::Operator && isJavaBinarySpaceOp(lastCode->text)) {
                    out.push_back(arena_.text(" "));
                }
                out.push_back(formatDelimited(i, cIdx, false, false));
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // '{' ... '}'
            if (tk.kind == JavaTokKind::Punct && tk.text == "{" && matchClose_[i] < end) {
                const size_t cIdx = matchClose_[i];
                if (lastCode && !(lastCode->kind == JavaTokKind::Punct && (lastCode->text == "(" || lastCode->text == "["))) {
                    out.push_back(arena_.text(" "));
                }
                if (isArrayInitializerBrace(i, start)) {
                    out.push_back(formatDelimited(i, cIdx, true, false));
                } else {
                    const bool isSw = lastCode && lastCode->kind == JavaTokKind::Punct && lastCode->text == ")" &&
                                      matchOpen_[i - 1] < toks_.size() &&
                                      prevSigInRange(matchOpen_[i - 1], start) &&
                                      prevSigInRange(matchOpen_[i - 1], start)->text == "switch";
                    out.push_back(formatBraceBlock(i, cIdx, isSw));
                }
                lastCode = &toks_[cIdx];
                i = cIdx + 1;
                continue;
            }

            // Java 泛型 `<`
            if (tk.kind == JavaTokKind::Operator && tk.text == "<") {
                const size_t gc = findJavaGenericClose(i, end);
                if (gc < end) {
                    if (lastCode && lastCode->kind == JavaTokKind::Keyword &&
                        (lastCode->text == "public" || lastCode->text == "protected" ||
                         lastCode->text == "private" || lastCode->text == "static" ||
                         lastCode->text == "final" || lastCode->text == "abstract" ||
                         lastCode->text == "default" || lastCode->text == "synchronized")) {
                        out.push_back(arena_.text(" "));
                    }
                    ++angleDepth;
                    out.push_back(arena_.text("<"));
                    lastCode = &tk;
                    ++i;
                    continue;
                }
            }
            if (angleDepth > 0 && tk.kind == JavaTokKind::Operator &&
                (tk.text == ">" || tk.text == ">>" || tk.text == ">>>")) {
                const int consume = std::min(angleDepth, static_cast<int>(tk.text.size()));
                angleDepth -= consume;
                out.push_back(arena_.text(tk.text.substr(0, static_cast<size_t>(consume))));
                if (consume < static_cast<int>(tk.text.size())) {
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
                if (tk.kind == JavaTokKind::Punct) {
                    if (c == "?") {
                        // 泛型通配符 `<? extends T>` 在 `<` 或 `,` 后无前置多余空格，三元 `a ? b : c` 加空格
                        needSpaceBefore = (angleDepth == 0);
                    } else if (c == ":") {
                        needSpaceBefore = true;
                    } else {
                        needSpaceBefore = false;
                    }
                } else if (tk.kind == JavaTokKind::Operator) {
                    if (c == "++" || c == "--" || c == "!" || c == "~" || c == "::" || c == "...") {
                        needSpaceBefore = false;
                    } else if ((c == "+" || c == "-") && isJavaUnaryPrefixPrev(lastCode)) {
                        needSpaceBefore = (lastCode->kind == JavaTokKind::Keyword) ||
                                          (lastCode->kind == JavaTokKind::Operator && p == c);
                    } else if (c == "<" && angleDepth > 0) {
                        needSpaceBefore = false;
                    } else {
                        needSpaceBefore = true;
                    }
                } else {
                    if (lastCode->kind == JavaTokKind::Punct) {
                        needSpaceBefore = (p == "," || p == ":" || (p == "?" && angleDepth > 0) ||
                                           (p == "?" && angleDepth == 0) || p == ")");
                    } else if (lastCode->kind == JavaTokKind::Operator) {
                        if (p == "!" || p == "~" || p == "::") {
                            needSpaceBefore = false;
                        } else if ((p == "+" || p == "-") &&
                                   isJavaUnaryPrefixPrev(prevSigInRange(i - 1, start))) {
                            needSpaceBefore = false;
                        } else if (p == "++" || p == "--") {
                            needSpaceBefore = isJavaWordLike(tk);
                        } else if (p == "<" && angleDepth > 0) {
                            needSpaceBefore = false;
                        } else if ((p == ">" || p == ">>" || p == ">>>") && angleDepth == 0) {
                            needSpaceBefore = true;
                        } else {
                            needSpaceBefore = true;
                        }
                    } else {
                        needSpaceBefore = true;
                    }
                }
            }

            if (needSpaceBefore) out.push_back(arena_.text(" "));
            out.push_back(arena_.text(tk.text));
            lastCode = &tk;
            ++i;
        }
        return out.empty() ? kInvalidDoc : arena_.concatVec(out);
    }

    DocId formatStatementList(size_t start, size_t end, bool isSwitchBody, bool isTopLevel) {
        std::vector<DocId> stmts;
        size_t cur = start;
        int prevTopKind = 0;  // 0=none, 1=package, 2=import, 3=other

        while (cur < end) {
            while (cur < end && isJavaCommentTok(toks_[cur])) {
                if (!stmts.empty()) {
                    if (toks_[cur].blankLineBefore) stmts.push_back(arena_.hardline());
                    stmts.push_back(arena_.hardline());
                }
                stmts.push_back(formatComment(toks_[cur]));
                ++cur;
            }
            if (cur >= end) break;

            if (toks_[cur].kind == JavaTokKind::Punct && toks_[cur].text == ";") {
                if (!stmts.empty()) stmts.push_back(arena_.hardline());
                stmts.push_back(arena_.text(";"));
                ++cur;
                continue;
            }

            // 顶层 package / import 自动空行分组
            int curTopKind = 3;
            if (isTopLevel && toks_[cur].kind == JavaTokKind::Keyword) {
                if (toks_[cur].text == "package") curTopKind = 1;
                else if (toks_[cur].text == "import") curTopKind = 2;
            }

            if (!stmts.empty()) {
                const bool needGroupBlank =
                    isTopLevel && ((prevTopKind == 1 && curTopKind != 1) ||
                                   (prevTopKind == 2 && curTopKind != 2));
                if (needGroupBlank || toks_[cur].blankLineBefore) stmts.push_back(arena_.hardline());
                stmts.push_back(arena_.hardline());
            }

            // 独立注解行：`@Override` / `@Entity(name = "x")`，排除 `@interface` 类型声明
            if (toks_[cur].kind == JavaTokKind::Punct && toks_[cur].text == "@") {
                const size_t afterAt = nextSig(cur + 1, end);
                if (afterAt < end && !(toks_[afterAt].kind == JavaTokKind::Keyword &&
                                       toks_[afterAt].text == "interface")) {
                    size_t aEnd = afterAt + 1;
                    while (aEnd + 1 < end && toks_[aEnd].kind == JavaTokKind::Punct && toks_[aEnd].text == ".") {
                        aEnd += 2;
                    }
                    const size_t maybeLp = nextSig(aEnd, end);
                    if (maybeLp < end && toks_[maybeLp].kind == JavaTokKind::Punct &&
                        toks_[maybeLp].text == "(" && matchClose_[maybeLp] < end) {
                        aEnd = matchClose_[maybeLp] + 1;
                    }
                    std::vector<DocId> annoParts;
                    DocId annoDoc = formatExprRange(cur, aEnd, true);
                    if (annoDoc != kInvalidDoc) annoParts.push_back(annoDoc);
                    cur = aEnd;
                    appendTrailingLineComment(cur, end, annoParts);
                    stmts.push_back(arena_.concatVec(annoParts));
                    if (isTopLevel) prevTopKind = curTopKind;
                    continue;
                }
            }

            // switch case / default
            if (isSwitchBody && toks_[cur].kind == JavaTokKind::Keyword &&
                (toks_[cur].text == "case" || toks_[cur].text == "default")) {
                size_t delimPos = cur + 1;
                bool isArrowCase = false;
                while (delimPos < end) {
                    if (toks_[delimPos].kind == JavaTokKind::Punct) {
                        if (toks_[delimPos].text == "(" || toks_[delimPos].text == "[" ||
                            toks_[delimPos].text == "{") {
                            delimPos = (matchClose_[delimPos] < end) ? (matchClose_[delimPos] + 1) : (delimPos + 1);
                            continue;
                        }
                        if (toks_[delimPos].text == ":") break;
                    } else if (toks_[delimPos].kind == JavaTokKind::Operator && toks_[delimPos].text == "->") {
                        isArrowCase = true;
                        break;
                    }
                    ++delimPos;
                }
                if (isArrowCase) {
                    // Java 14+ `case X -> ...;` 或 `case X -> { ... }`
                    size_t stmtEnd = delimPos + 1;
                    while (stmtEnd < end) {
                        if (toks_[stmtEnd].kind == JavaTokKind::Punct && toks_[stmtEnd].text == ";") {
                            ++stmtEnd;
                            break;
                        }
                        if (toks_[stmtEnd].kind == JavaTokKind::Punct && toks_[stmtEnd].text == "{" &&
                            matchClose_[stmtEnd] < end) {
                            stmtEnd = matchClose_[stmtEnd] + 1;
                            break;
                        }
                        ++stmtEnd;
                    }
                    std::vector<DocId> parts;
                    DocId arrowStmt = formatExprRange(cur, stmtEnd, true);
                    if (arrowStmt != kInvalidDoc) parts.push_back(arrowStmt);
                    cur = stmtEnd;
                    appendTrailingLineComment(cur, end, parts);
                    stmts.push_back(arena_.concatVec(parts));
                    continue;
                }

                std::vector<DocId> caseHdr;
                if (toks_[cur].text == "case") {
                    caseHdr.push_back(arena_.text("case "));
                    DocId cond = formatExprRange(cur + 1, delimPos, true);
                    if (cond != kInvalidDoc) caseHdr.push_back(cond);
                } else {
                    caseHdr.push_back(arena_.text("default"));
                }
                caseHdr.push_back(arena_.text(":"));
                cur = (delimPos < end) ? (delimPos + 1) : end;
                appendTrailingLineComment(cur, end, caseHdr);

                size_t subEnd = cur;
                while (subEnd < end) {
                    if (toks_[subEnd].kind == JavaTokKind::Punct &&
                        (toks_[subEnd].text == "(" || toks_[subEnd].text == "[" || toks_[subEnd].text == "{")) {
                        subEnd = (matchClose_[subEnd] < end) ? (matchClose_[subEnd] + 1) : (subEnd + 1);
                        continue;
                    }
                    if (toks_[subEnd].kind == JavaTokKind::Keyword &&
                        (toks_[subEnd].text == "case" || toks_[subEnd].text == "default")) {
                        break;
                    }
                    ++subEnd;
                }
                DocId subBody = formatStatementList(cur, subEnd, false, false);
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

            // 常规语句/声明边界扫描（到 `;` 或块结束 `}`）
            size_t stmtEnd = cur;
            bool endedBySemi = false;
            bool endedByBlock = false;
            while (stmtEnd < end) {
                const auto& t = toks_[stmtEnd];
                if (isJavaCommentTok(t)) {
                    ++stmtEnd;
                    continue;
                }
                if (t.kind == JavaTokKind::Punct && t.text == ";") {
                    endedBySemi = true;
                    break;
                }
                if (t.kind == JavaTokKind::Punct && (t.text == "(" || t.text == "[")) {
                    stmtEnd = (matchClose_[stmtEnd] < end) ? (matchClose_[stmtEnd] + 1) : (stmtEnd + 1);
                    continue;
                }
                if (t.kind == JavaTokKind::Punct && t.text == "{") {
                    const size_t closeB = (matchClose_[stmtEnd] < end) ? matchClose_[stmtEnd] : stmtEnd;
                    if (!isArrayInitializerBrace(stmtEnd, cur)) {
                        const size_t after = nextSig(closeB + 1, end);
                        const bool continuesBlock =
                            after < end && toks_[after].kind == JavaTokKind::Keyword &&
                            (toks_[after].text == "else" || toks_[after].text == "catch" ||
                             toks_[after].text == "finally" || toks_[after].text == "while");
                        if (!continuesBlock) {
                            stmtEnd = closeB + 1;
                            endedByBlock = true;
                            break;
                        }
                    }
                    stmtEnd = closeB + 1;
                    continue;
                }
                if (t.kind == JavaTokKind::Keyword && t.text == "for") {
                    const size_t lp = nextSig(stmtEnd + 1, end);
                    if (lp < end && toks_[lp].text == "(" && matchClose_[lp] < end) {
                        stmtEnd = matchClose_[lp] + 1;
                        continue;
                    }
                }
                ++stmtEnd;
            }

            std::vector<DocId> stmtParts;
            DocId sd = formatSingleStatement(cur, stmtEnd);
            if (sd != kInvalidDoc) stmtParts.push_back(sd);
            if (endedBySemi) {
                stmtParts.push_back(arena_.text(";"));
                cur = stmtEnd + 1;
            } else {
                cur = stmtEnd;
                (void)endedByBlock;
            }
            appendTrailingLineComment(cur, end, stmtParts);
            stmts.push_back(arena_.concatVec(stmtParts));
            if (isTopLevel) prevTopKind = curTopKind;
        }
        return stmts.empty() ? kInvalidDoc : arena_.concatVec(stmts);
    }

    DocId formatSingleStatement(size_t start, size_t end) {
        if (start < end && toks_[start].kind == JavaTokKind::Keyword && toks_[start].text == "for") {
            const size_t lp = nextSig(start + 1, end);
            if (lp < end && toks_[lp].text == "(" && matchClose_[lp] < end) {
                const size_t rp = matchClose_[lp];
                std::vector<DocId> hdr;
                hdr.push_back(arena_.text("for ("));
                std::vector<size_t> semis;
                for (size_t k = lp + 1; k < rp; ++k) {
                    if (toks_[k].kind == JavaTokKind::Punct &&
                        (toks_[k].text == "(" || toks_[k].text == "[" || toks_[k].text == "{")) {
                        k = (matchClose_[k] < rp) ? matchClose_[k] : k;
                        continue;
                    }
                    if (toks_[k].kind == JavaTokKind::Punct && toks_[k].text == ";") semis.push_back(k);
                }
                if (semis.size() == 2) {
                    DocId p1 = formatExprRange(lp + 1, semis[0], true);
                    DocId p2 = formatExprRange(semis[0] + 1, semis[1], true);
                    DocId p3 = formatExprRange(semis[1] + 1, rp, true);
                    if (p1 != kInvalidDoc) hdr.push_back(p1);
                    hdr.push_back(arena_.text(p2 != kInvalidDoc ? "; " : ";"));
                    if (p2 != kInvalidDoc) hdr.push_back(p2);
                    hdr.push_back(arena_.text(p3 != kInvalidDoc ? "; " : ";"));
                    if (p3 != kInvalidDoc) hdr.push_back(p3);
                } else {
                    DocId inside = formatExprRange(lp + 1, rp, true);
                    if (inside != kInvalidDoc) hdr.push_back(inside);
                }
                hdr.push_back(arena_.text(")"));
                if (rp + 1 < end) {
                    DocId tail = formatExprRange(rp + 1, end, true);
                    if (tail != kInvalidDoc) {
                        hdr.push_back(arena_.text(" "));
                        hdr.push_back(tail);
                    }
                }
                return arena_.concatVec(hdr);
            }
        }
        return formatExprRange(start, end, true);
    }
};

}  // namespace

FormatResult formatJava(std::string_view text, const FormatOptions& opts) {
    const std::string norm = normalizeLf(stripUtf8Bom(text));
    std::vector<JavaToken> tokens;
    FormatResult err;
    if (!lexJavaTokens(norm, tokens, err)) return err;

    bool hasAny = false;
    for (const auto& tk : tokens) {
        if (tk.kind != JavaTokKind::Eof) {
            hasAny = true;
            break;
        }
    }
    if (!hasAny) return { true, "", 0, 0, {} };

    JavaFormatter fmt(tokens, opts);
    DocArena* arena = nullptr;
    const DocId root = fmt.buildRoot(arena);
    const DocId withTrailingNl = arena->concat({ root, arena->hardline() });

    FormatResult res;
    res.ok = true;
    res.formatted = printDoc(*arena, withTrailingNl, opts, text);
    return res;
}

}  // namespace el::format::detail
