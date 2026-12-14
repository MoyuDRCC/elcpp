// 模糊自动补全打分器（对标 CodeMirror 6 @codemirror/autocomplete/src/filter.ts）。
#include "el/editor/document.h"
#include "editor_internal.h"

#include <algorithm>
#include <unordered_set>

namespace el::editor {

namespace {

bool isUpperAscii(char c) { return c >= 'A' && c <= 'Z'; }
bool isLowerAscii(char c) { return c >= 'a' && c <= 'z'; }
bool isWordBoundary(std::string_view s, size_t idx) {
    if (idx == 0) return true;
    const char prev = s[idx - 1];
    const char cur = s[idx];
    if (prev == '_' || prev == '-' || prev == '.' || prev == '/' || prev == ':') return true;
    if (isLowerAscii(prev) && isUpperAscii(cur)) return true;  // camelCase 边界
    return false;
}

}  // namespace

// CM6 FuzzyMatcher 风格打分：前缀匹配 > 连续子串/驼峰边界 > 分散子序列，并输出高亮区间
bool fuzzyMatch(std::string_view pattern, std::string_view candidate, int& outScore,
                std::vector<size_t>& outMatchedRanges) {
    outMatchedRanges.clear();
    if (pattern.empty()) {
        outScore = 0;
        return true;
    }
    if (pattern.size() > candidate.size()) return false;

    // 1. 精确大小写前缀快路径（最高分）
    if (candidate.substr(0, pattern.size()) == pattern) {
        outScore = 200 - static_cast<int>(candidate.size() - pattern.size());
        outMatchedRanges = { 0, pattern.size() };
        return true;
    }

    // 2. 大小写不敏感前缀次高分
    if (detail::asciiEqualsIgnoreCase(candidate.substr(0, pattern.size()), pattern)) {
        outScore = 150 - static_cast<int>(candidate.size() - pattern.size());
        outMatchedRanges = { 0, pattern.size() };
        return true;
    }

    // 3. 逆向求每个模式字符允许的最晚候选位置（64 字符以内走栈数组零堆分配）
    size_t stackMaxPos[64]{};
    std::vector<size_t> heapMaxPos;
    size_t* maxPos = stackMaxPos;
    if (pattern.size() > 64) {
        heapMaxPos.assign(pattern.size(), 0);
        maxPos = heapMaxPos.data();
    }
    {
        size_t backCi = candidate.size();
        for (size_t r = pattern.size(); r > 0; --r) {
            const char pCh = detail::asciiLowerChar(pattern[r - 1]);
            bool found = false;
            while (backCi > 0) {
                --backCi;
                if (detail::asciiLowerChar(candidate[backCi]) == pCh) {
                    maxPos[r - 1] = backCi;
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        }
    }

    // 4. 在合法上界约束内的贪心 + 边界优先子序列打分
    size_t pi = 0;
    size_t ci = 0;
    int score = 0;
    size_t lastMatchEnd = SIZE_MAX;

    while (pi < pattern.size() && ci < candidate.size()) {
        const char pCh = detail::asciiLowerChar(pattern[pi]);
        const size_t upper = maxPos[pi];
        size_t bestIdx = std::string_view::npos;
        int bestLocalScore = -100000;
        for (size_t k = ci; k <= upper; ++k) {
            if (detail::asciiLowerChar(candidate[k]) != pCh) continue;
            int local = 0;
            if (k == lastMatchEnd) local += 35;            // 连续命中奖励
            if (isWordBoundary(candidate, k)) local += 25; // 驼峰 / 下划线词首奖励
            if (candidate[k] == pattern[pi]) local += 5;   // 精确大小写奖励
            local -= static_cast<int>(k - ci);             // 距离惩罚
            if (local > bestLocalScore) {
                bestLocalScore = local;
                bestIdx = k;
                if (k == lastMatchEnd) break;
            }
            if (k - ci > 24 && bestIdx != std::string_view::npos) break;
        }
        if (bestIdx == std::string_view::npos) return false;

        score += bestLocalScore;
        if (!outMatchedRanges.empty() && outMatchedRanges.back() == bestIdx) {
            outMatchedRanges.back() = bestIdx + 1;
        } else {
            outMatchedRanges.push_back(bestIdx);
            outMatchedRanges.push_back(bestIdx + 1);
        }
        lastMatchEnd = bestIdx + 1;
        ci = bestIdx + 1;
        ++pi;
    }

    if (pi < pattern.size()) return false;
    outScore = score - static_cast<int>(candidate.size() - pattern.size());
    return true;
}

namespace {

constexpr int kFinalTabstopRank = 1000000;
constexpr int kMaxSnippetIndex = 99999;

void parseSnippetInner(std::string_view tmpl, std::string& outText, std::vector<SnippetTabstop>& outStops,
                       int depth) {
    size_t i = 0;
    while (i < tmpl.size()) {
        if (tmpl[i] == '\\' && i + 1 < tmpl.size() &&
            (tmpl[i + 1] == '$' || tmpl[i + 1] == '}' || tmpl[i + 1] == '\\')) {
            outText.push_back(tmpl[i + 1]);
            i += 2;
            continue;
        }
        if (tmpl[i] == '$' && i + 1 < tmpl.size()) {
            if (tmpl[i + 1] == '{') {
                size_t p = i + 2;
                int idx = 0;
                bool hasDigit = false;
                bool overflow = false;
                while (p < tmpl.size() && tmpl[p] >= '0' && tmpl[p] <= '9') {
                    hasDigit = true;
                    if (idx <= kMaxSnippetIndex / 10) {
                        idx = idx * 10 + (tmpl[p] - '0');
                        if (idx > kMaxSnippetIndex) overflow = true;
                    } else {
                        overflow = true;
                    }
                    ++p;
                }
                if (hasDigit && !overflow && p < tmpl.size() && (tmpl[p] == '}' || tmpl[p] == ':')) {
                    const size_t startOff = outText.size();
                    if (tmpl[p] == ':') {
                        ++p;
                        const size_t bodyStart = p;
                        int braceDepth = 1;
                        while (p < tmpl.size() && braceDepth > 0) {
                            if (tmpl[p] == '\\' && p + 1 < tmpl.size()) {
                                p += 2;
                                continue;
                            }
                            if (tmpl[p] == '{') {
                                ++braceDepth;
                                ++p;
                            } else if (tmpl[p] == '}') {
                                --braceDepth;
                                ++p;
                            } else {
                                ++p;
                            }
                        }
                        if (braceDepth == 0) {
                            const std::string_view inner = tmpl.substr(bodyStart, (p - 1) - bodyStart);
                            if (depth < 8) {
                                parseSnippetInner(inner, outText, outStops, depth + 1);
                            } else {
                                outText.append(inner);
                            }
                            outStops.push_back(SnippetTabstop{ idx, startOff, outText.size() });
                            i = p;
                            continue;
                        }
                    } else {
                        ++p;
                        outStops.push_back(SnippetTabstop{ idx, startOff, outText.size() });
                        i = p;
                        continue;
                    }
                }
            } else if (tmpl[i + 1] >= '0' && tmpl[i + 1] <= '9') {
                size_t p = i + 1;
                int idx = 0;
                bool overflow = false;
                while (p < tmpl.size() && tmpl[p] >= '0' && tmpl[p] <= '9') {
                    if (idx <= kMaxSnippetIndex / 10) {
                        idx = idx * 10 + (tmpl[p] - '0');
                        if (idx > kMaxSnippetIndex) overflow = true;
                    } else {
                        overflow = true;
                    }
                    ++p;
                }
                if (!overflow) {
                    const size_t off = outText.size();
                    outStops.push_back(SnippetTabstop{ idx, off, off });
                    i = p;
                    continue;
                }
            }
        }
        outText.push_back(tmpl[i++]);
    }
}

}  // namespace

ExpandedSnippet parseSnippet(std::string_view tmpl) {
    ExpandedSnippet res;
    res.text.reserve(tmpl.size());
    parseSnippetInner(tmpl, res.text, res.stops, 0);

    std::stable_sort(res.stops.begin(), res.stops.end(), [](const SnippetTabstop& a, const SnippetTabstop& b) {
        const int ka = (a.index == 0) ? kFinalTabstopRank : a.index;
        const int kb = (b.index == 0) ? kFinalTabstopRank : b.index;
        return ka < kb;
    });
    return res;
}

}  // namespace el::editor
