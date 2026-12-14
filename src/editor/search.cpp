// 查找与替换引擎（字面量快路径 + 异常保护安全正则 + 全词边界校验）。
#include "el/editor/document.h"
#include "editor_internal.h"

#include <algorithm>
#include <regex>

namespace el::editor {

namespace {

bool checkWholeWord(std::string_view text, size_t pos, size_t len) {
    if (pos > 0) {
        const size_t prev = detail::prevUtf8InStr(text, pos);
        if (classifyCodepoint(detail::decodeUtf8(text, prev)) == CharCategory::Word) return false;
    }
    if (pos + len < text.size()) {
        if (classifyCodepoint(detail::decodeUtf8(text, pos + len)) == CharCategory::Word) return false;
    }
    return true;
}

size_t findLiteralInLine(std::string_view line, std::string_view needle, size_t start, bool caseSensitive) {
    if (needle.empty() || start + needle.size() > line.size()) return std::string_view::npos;
    if (caseSensitive) {
        return line.find(needle, start);
    }
    const char firstLower = detail::asciiLowerChar(needle[0]);
    const size_t limit = line.size() - needle.size();
    for (size_t i = start; i <= limit; ++i) {
        if (detail::asciiLowerChar(line[i]) != firstLower) continue;
        bool ok = true;
        for (size_t k = 1; k < needle.size(); ++k) {
            if (detail::asciiLowerChar(line[i + k]) != detail::asciiLowerChar(needle[k])) {
                ok = false;
                break;
            }
        }
        if (ok) return i;
    }
    return std::string_view::npos;
}

bool isValidUtf8MatchSpan(std::string_view text, size_t pos, size_t len) {
    if (pos + len > text.size()) return false;
    return detail::clampUtf8BoundaryInStr(text, pos) == pos &&
           detail::clampUtf8BoundaryInStr(text, pos + len) == (pos + len);
}

const std::regex* compileCachedRegex(const std::string& query, bool caseSensitive, std::string* outErr) {
    struct RegexCache {
        std::string query;
        bool caseSensitive = false;
        bool valid = false;
        std::string error;
        std::regex re;
    };
    thread_local RegexCache cache;
    if (cache.query == query && cache.caseSensitive == caseSensitive && (cache.valid || !cache.error.empty())) {
        if (!cache.valid && outErr) *outErr = cache.error;
        return cache.valid ? &cache.re : nullptr;
    }
    cache.query = query;
    cache.caseSensitive = caseSensitive;
    cache.valid = false;
    cache.error.clear();
    try {
        auto flags = std::regex_constants::ECMAScript;
        if (!caseSensitive) flags |= std::regex_constants::icase;
        cache.re.assign(query, flags);
        cache.valid = true;
        return &cache.re;
    } catch (const std::regex_error& ex) {
        cache.error = ex.what();
        if (outErr) *outErr = cache.error;
        return nullptr;
    } catch (...) {
        cache.error = "invalid regular expression";
        if (outErr) *outErr = cache.error;
        return nullptr;
    }
}

}  // namespace

SearchResult searchDocument(const Text& doc, const SearchOptions& opt, size_t maxMatches) {
    SearchResult res;
    if (opt.query.empty() || doc.isEmpty()) return res;
    if (opt.inSelection && opt.rangeTo > opt.rangeFrom) {
        if (opt.regex && !compileCachedRegex(opt.query, opt.caseSensitive, &res.regexError)) {
            return res;
        }
        res.matches = searchMatchesInRange(doc, opt, opt.rangeFrom, opt.rangeTo, maxMatches);
        res.truncated = (res.matches.size() >= maxMatches);
        return res;
    }

    // 1. 正则模式（缓存编译 + 单行 16 KB 护栏 + UTF-8 码点边界对齐 + 时间预算防灾难性回溯）
    if (opt.regex) {
        const std::regex* re = compileCachedRegex(opt.query, opt.caseSensitive, &res.regexError);
        if (!re) return res;

        constexpr size_t kMaxRegexLineBytes = 16384;
        const double startMs = detail::monotonicMs();
        constexpr double kMaxRegexBudgetMs = 250.0;
        doc.forEachLine(1, doc.lines(), [&](const LineInfo& li) {
            if (li.text.empty() || li.text.size() > kMaxRegexLineBytes) return true;
            if ((li.number & 63u) == 0 && (detail::monotonicMs() - startMs) > kMaxRegexBudgetMs) {
                res.truncated = true;
                return false;
            }
            try {
                auto begin = std::sregex_iterator(li.text.begin(), li.text.end(), *re);
                auto end = std::sregex_iterator();
                for (auto it = begin; it != end; ++it) {
                    const size_t pos = static_cast<size_t>(it->position());
                    const size_t len = static_cast<size_t>(it->length());
                    if (len == 0 || !isValidUtf8MatchSpan(li.text, pos, len)) continue;
                    if (opt.wholeWord && !checkWholeWord(li.text, pos, len)) continue;
                    res.matches.push_back(SearchMatch{ li.from + pos, li.from + pos + len });
                    if (res.matches.size() >= maxMatches) {
                        res.truncated = true;
                        return false;
                    }
                }
            } catch (...) {
                // 单行回溯超限安全跳过，不崩溃
            }
            return true;
        });
        return res;
    }

    // 2. 跨行字面量（查询本身包含 '\n'）
    if (opt.query.find('\n') != std::string::npos) {
        const std::string full = doc.toString();
        size_t pos = 0;
        while (pos < full.size()) {
            const size_t found = findLiteralInLine(full, opt.query, pos, opt.caseSensitive);
            if (found == std::string_view::npos) break;
            if (!opt.wholeWord || checkWholeWord(full, found, opt.query.size())) {
                res.matches.push_back(SearchMatch{ found, found + opt.query.size() });
                if (res.matches.size() >= maxMatches) {
                    res.truncated = true;
                    break;
                }
            }
            pos = found + std::max<size_t>(1, opt.query.size());
        }
        return res;
    }

    // 3. 单行字面量快路径（直接流式遍历 B-Tree 叶子行，零整文拷贝）
    doc.forEachLine(1, doc.lines(), [&](const LineInfo& li) {
        if (li.text.size() < opt.query.size()) return true;
        size_t pos = 0;
        while (pos + opt.query.size() <= li.text.size()) {
            const size_t found = findLiteralInLine(li.text, opt.query, pos, opt.caseSensitive);
            if (found == std::string_view::npos) break;
            if (!opt.wholeWord || checkWholeWord(li.text, found, opt.query.size())) {
                res.matches.push_back(SearchMatch{ li.from + found, li.from + found + opt.query.size() });
                if (res.matches.size() >= maxMatches) {
                    res.truncated = true;
                    return false;
                }
            }
            pos = found + std::max<size_t>(1, opt.query.size());
        }
        return true;
    });
    return res;
}

std::vector<SearchMatch> searchMatchesInRange(const Text& doc, const SearchOptions& opt,
                                              size_t fromByte, size_t toByte, size_t maxMatches) {
    std::vector<SearchMatch> out;
    if (opt.query.empty() || doc.isEmpty() || fromByte >= toByte) return out;
    fromByte = std::min(fromByte, doc.length());
    toByte = std::min(toByte, doc.length());

    const size_t startLine = doc.lineAt(fromByte).number;
    const size_t endLine = doc.lineAt(toByte).number;

    if (opt.regex) {
        const std::regex* re = compileCachedRegex(opt.query, opt.caseSensitive, nullptr);
        if (!re) return out;
        doc.forEachLine(startLine, endLine, [&](const LineInfo& li) {
            if (li.text.empty() || li.text.size() > 16384) return true;
            try {
                for (auto it = std::sregex_iterator(li.text.begin(), li.text.end(), *re), end = std::sregex_iterator();
                     it != end; ++it) {
                    const size_t pos = static_cast<size_t>(it->position());
                    const size_t len = static_cast<size_t>(it->length());
                    if (len == 0 || !isValidUtf8MatchSpan(li.text, pos, len)) continue;
                    if (opt.wholeWord && !checkWholeWord(li.text, pos, len)) continue;
                    const size_t mFrom = li.from + pos;
                    const size_t mTo = mFrom + len;
                    if (mTo >= fromByte && mFrom <= toByte) {
                        out.push_back(SearchMatch{ mFrom, mTo });
                        if (out.size() >= maxMatches) return false;
                    }
                }
            } catch (...) {}
            return true;
        });
        return out;
    }

    if (opt.query.find('\n') != std::string::npos) {
        const size_t extFrom = fromByte > 0 ? doc.prevChar(fromByte) : 0;
        const size_t extTo = toByte < doc.length() ? doc.nextChar(toByte) : doc.length();
        const std::string slice = doc.sliceString(extFrom, extTo);
        size_t pos = fromByte - extFrom;
        while (pos + opt.query.size() <= slice.size()) {
            const size_t found = findLiteralInLine(slice, opt.query, pos, opt.caseSensitive);
            if (found == std::string_view::npos) break;
            if (!opt.wholeWord || checkWholeWord(slice, found, opt.query.size())) {
                const size_t mFrom = extFrom + found;
                const size_t mTo = mFrom + opt.query.size();
                if (mTo >= fromByte && mFrom <= toByte) {
                    out.push_back(SearchMatch{ mFrom, mTo });
                    if (out.size() >= maxMatches) break;
                }
            }
            pos = found + std::max<size_t>(1, opt.query.size());
        }
        return out;
    }

    doc.forEachLine(startLine, endLine, [&](const LineInfo& li) {
        if (li.text.size() < opt.query.size()) return true;
        size_t pos = 0;
        while (pos + opt.query.size() <= li.text.size()) {
            const size_t found = findLiteralInLine(li.text, opt.query, pos, opt.caseSensitive);
            if (found == std::string_view::npos) break;
            if (!opt.wholeWord || checkWholeWord(li.text, found, opt.query.size())) {
                const size_t mFrom = li.from + found;
                const size_t mTo = mFrom + opt.query.size();
                if (mTo >= fromByte && mFrom <= toByte) {
                    out.push_back(SearchMatch{ mFrom, mTo });
                    if (out.size() >= maxMatches) return false;
                }
            }
            pos = found + std::max<size_t>(1, opt.query.size());
        }
        return true;
    });
    return out;
}

}  // namespace el::editor
