// 声明式嵌入式子语言分词调度器：宿/子状态隔离、跨行开放标签属性探测与 O(1) 状态恢复。
#include "el/editor/language.h"
#include "editor_internal.h"

#include <algorithm>
#include <vector>

namespace el::editor::detail {

namespace {

constexpr uint8_t kOpenTagScanningFlag = 0x80u;

size_t findDelimiter(std::string_view hay, size_t from, std::string_view needle, bool ignoreCase) {
    if (needle.empty() || from + needle.size() > hay.size()) return std::string_view::npos;
    for (size_t i = from; i + needle.size() <= hay.size(); ++i) {
        const std::string_view sub = hay.substr(i, needle.size());
        if (ignoreCase ? asciiEqualsIgnoreCase(sub, needle) : (sub == needle)) {
            return i;
        }
    }
    return std::string_view::npos;
}

bool isOpenDelimBoundary(std::string_view text, size_t pos, const EmbeddedRule& rule) {
    const size_t end = pos + rule.openDelimiter.size();
    if (!rule.matchOpenTagClose || end >= text.size()) return true;
    const char next = text[end];
    return next == ' ' || next == '\t' || next == '>' || next == '/' || next == '\r' || next == '\n';
}

size_t findTagCloseOutsideQuotes(std::string_view text, size_t from) {
    char quote = '\0';
    for (size_t i = from; i < text.size(); ++i) {
        const char c = text[i];
        if (quote != '\0') {
            if (c == '\\' && i + 1 < text.size()) {
                ++i;
            } else if (c == quote) {
                quote = '\0';
            }
        } else {
            if (c == '"' || c == '\'') quote = c;
            else if (c == '>') return i;
        }
    }
    return std::string_view::npos;
}

void appendShiftedSpans(std::vector<TokenSpan>& dst, const std::vector<TokenSpan>& src, size_t baseOffset) {
    const uint32_t shift = static_cast<uint32_t>(baseOffset);
    for (const auto& sp : src) {
        const uint32_t from = sp.from + shift;
        const uint32_t to = sp.to + shift;
        if (!dst.empty() && dst.back().kind == sp.kind && dst.back().style == sp.style &&
            dst.back().to == from) {
            dst.back().to = to;
        } else {
            dst.push_back(TokenSpan{ from, to, sp.kind, sp.style });
        }
    }
}

std::shared_ptr<const LanguageDef> resolveEmbeddedSubLang(const EmbeddedRule& rule, uint16_t subLangId) {
    if (subLangId != 0) {
        if (auto byId = LanguageByIndex(subLangId)) return byId;
    }
    return FindLanguage(rule.defaultSubLang);
}

}  // namespace

void tokenizeLineWithEmbedded(const LanguageDef& host, std::string_view text, LineLexerState& state,
                              std::vector<TokenSpan>& outSpans) {
    outSpans.clear();
    if (text.empty()) return;

    const bool ignoreCase = host.ignoreCase || host.xmlTags;
    std::vector<TokenSpan> scratch;
    size_t pos = 0;

    while (pos < text.size()) {
        // 状态 A：正在跨行扫描开放标签头部的属性区域（等待 '>' 出现）
        if (state.embeddedRule != 0 && (state.hostMode & kOpenTagScanningFlag) != 0) {
            const size_t ruleIdx = static_cast<size_t>(state.embeddedRule - 1);
            if (ruleIdx >= host.embeddedRules.size()) {
                state.embeddedRule = 0;
                state.hostMode = 0;
                state.subLangId = 0;
                continue;
            }
            const EmbeddedRule& rule = host.embeddedRules[ruleIdx];
            const size_t gtPos = findTagCloseOutsideQuotes(text, pos);
            const size_t endPos = (gtPos == std::string_view::npos) ? text.size() : (gtPos + 1);
            const std::string_view tagSeg = text.substr(pos, endPos - pos);

            if (rule.resolveSubLang) {
                const std::string resolved = rule.resolveSubLang(tagSeg);
                if (!resolved.empty()) {
                    const uint16_t idx = FindLanguageIndex(resolved);
                    if (idx != 0) state.subLangId = idx;
                }
            }

            LineLexerState hostTagState{};
            hostTagState.mode = state.hostMode & static_cast<uint8_t>(~kOpenTagScanningFlag);
            tokenizeSingleLanguageLine(host, tagSeg, hostTagState, scratch);
            appendShiftedSpans(outSpans, scratch, pos);

            if (gtPos == std::string_view::npos) {
                state.hostMode = static_cast<uint8_t>(hostTagState.mode | kOpenTagScanningFlag);
                state.mode = hostTagState.mode;
                pos = text.size();
                break;
            }

            // 遇到 '>'：若是 "/>" 自闭合标签则直接退回宿主，否则切换进隔离的子语言状态
            bool selfClosing = false;
            if (gtPos > pos) {
                size_t k = gtPos;
                while (k > pos && (text[k - 1] == ' ' || text[k - 1] == '\t' || text[k - 1] == '\r')) --k;
                if (k > pos && text[k - 1] == '/') selfClosing = true;
            }
            if (selfClosing) {
                state.mode = hostTagState.mode;
                state.hostMode = 0;
                state.embeddedRule = 0;
                state.subLangId = 0;
            } else {
                state.hostMode = hostTagState.mode;
                if (state.subLangId == 0 && !rule.defaultSubLang.empty()) {
                    state.subLangId = FindLanguageIndex(rule.defaultSubLang);
                }
                state.mode = 0;
            }
            state.subMode = 0;
            state.depth = 0;
            state.delimHash = 0;
            state.aux = 0;
            pos = gtPos + 1;
            continue;
        }

        // 状态 B：已进入嵌入式子语言区块，隔离使用子词法器直到遇见 closeDelimiter
        if (state.embeddedRule != 0) {
            const size_t ruleIdx = static_cast<size_t>(state.embeddedRule - 1);
            if (ruleIdx >= host.embeddedRules.size()) {
                state.embeddedRule = 0;
                state.hostMode = 0;
                state.subLangId = 0;
                continue;
            }
            const EmbeddedRule& rule = host.embeddedRules[ruleIdx];
            const size_t closePos = findDelimiter(text, pos, rule.closeDelimiter, ignoreCase);
            const size_t subEnd = (closePos == std::string_view::npos) ? text.size() : closePos;

            if (subEnd > pos) {
                const auto subLang = resolveEmbeddedSubLang(rule, state.subLangId);
                tokenizeSingleLanguageLine(*subLang, text.substr(pos, subEnd - pos), state, scratch);
                appendShiftedSpans(outSpans, scratch, pos);
            }

            if (closePos == std::string_view::npos) {
                pos = text.size();
                break;
            }

            // 还原宿主状态，由宿主分词闭合标签及后续内容
            state.mode = state.hostMode;
            state.hostMode = 0;
            state.embeddedRule = 0;
            state.subLangId = 0;
            state.subMode = 0;
            state.depth = 0;
            state.delimHash = 0;
            state.aux = 0;
            pos = closePos;
            continue;
        }

        // 状态 C：处于宿主语言态，仅在顶层模式（mode == 0）下探测最早的 EmbeddedRule 入口
        size_t bestOpen = std::string_view::npos;
        size_t bestRuleIdx = 0;
        for (size_t ri = 0; ri < host.embeddedRules.size() && ri < 254; ++ri) {
            const auto& r = host.embeddedRules[ri];
            if (r.openDelimiter.empty()) continue;
            size_t searchFrom = pos;
            while (searchFrom < text.size()) {
                const size_t found = findDelimiter(text, searchFrom, r.openDelimiter, ignoreCase);
                if (found == std::string_view::npos) break;
                if (isOpenDelimBoundary(text, found, r)) {
                    if (found < bestOpen) {
                        bestOpen = found;
                        bestRuleIdx = ri;
                    }
                    break;
                }
                searchFrom = found + 1;
            }
        }

        if (bestOpen == std::string_view::npos) {
            tokenizeSingleLanguageLine(host, text.substr(pos), state, scratch);
            appendShiftedSpans(outSpans, scratch, pos);
            pos = text.size();
            break;
        }

        if (bestOpen > pos) {
            LineLexerState prefixState = state;
            tokenizeSingleLanguageLine(host, text.substr(pos, bestOpen - pos), prefixState, scratch);
            if (prefixState.mode != 0) {
                // 注释或字符串内的疑似标签仅越过自身起始符号继续向右探测，不阻断同行后续真实标签
                const size_t skipLen = std::max<size_t>(1, host.embeddedRules[bestRuleIdx].openDelimiter.size());
                const size_t chunkEnd = std::min(text.size(), bestOpen + skipLen);
                tokenizeSingleLanguageLine(host, text.substr(pos, chunkEnd - pos), state, scratch);
                appendShiftedSpans(outSpans, scratch, pos);
                pos = chunkEnd;
                continue;
            }
            appendShiftedSpans(outSpans, scratch, pos);
            state = prefixState;
            pos = bestOpen;
        }

        if (state.mode != 0) {
            tokenizeSingleLanguageLine(host, text.substr(pos), state, scratch);
            appendShiftedSpans(outSpans, scratch, pos);
            pos = text.size();
            break;
        }

        const EmbeddedRule& matched = host.embeddedRules[bestRuleIdx];
        state.hostMode = state.mode;
        state.embeddedRule = static_cast<uint8_t>(bestRuleIdx + 1);
        state.subLangId = FindLanguageIndex(matched.defaultSubLang);

        if (matched.matchOpenTagClose) {
            state.hostMode = static_cast<uint8_t>(state.hostMode | kOpenTagScanningFlag);
            continue;
        }

        // 非标签界定符（如 "<%"）本身按 Punct/Keyword 着色后直接进入子语言
        const size_t delimLen = matched.openDelimiter.size();
        outSpans.push_back(TokenSpan{ static_cast<uint32_t>(pos), static_cast<uint32_t>(pos + delimLen),
                                      TokenKind::Punct, 0 });
        pos += delimLen;
        state.mode = 0;
        state.subMode = 0;
        state.depth = 0;
        state.delimHash = 0;
        state.aux = 0;
    }
}

}  // namespace el::editor::detail
