// 行级 Myers Diff + 行内精细差异算法实现（纯 C++20，零外部依赖）。
#include "el/editor/diff.h"
#include "editor_internal.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace el::editor {

namespace {

std::vector<std::string> splitLinesNorm(std::string_view utf8) {
    std::vector<std::string> out;
    if (utf8.empty()) return out;
    size_t start = 0;
    for (size_t i = 0; i < utf8.size(); ++i) {
        const char c = utf8[i];
        if (c == '\r' || c == '\n') {
            out.emplace_back(utf8.data() + start, i - start);
            if (c == '\r' && i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
            start = i + 1;
        }
    }
    if (start < utf8.size()) {
        out.emplace_back(utf8.data() + start, utf8.size() - start);
    }
    return out;
}

std::string_view trimTrailingWs(std::string_view s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

uint64_t hashLineForDiff(std::string_view s, bool ignoreAllWs, bool ignoreTrailWs) {
    if (!ignoreAllWs) {
        return detail::fnv1a64(ignoreTrailWs ? trimTrailingWs(s) : s);
    }
    // 忽略全部空白时跳过空格与制表符，流式计算 FNV-1a（零临时堆分配）
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        if (c == ' ' || c == '\t') continue;
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

bool linesEqualForDiff(std::string_view a, std::string_view b, bool ignoreAllWs, bool ignoreTrailWs) {
    if (!ignoreAllWs) {
        return ignoreTrailWs ? (trimTrailingWs(a) == trimTrailingWs(b)) : (a == b);
    }
    size_t i = 0;
    size_t j = 0;
    while (true) {
        while (i < a.size() && (a[i] == ' ' || a[i] == '\t')) ++i;
        while (j < b.size() && (b[j] == ' ' || b[j] == '\t')) ++j;
        if (i == a.size() || j == b.size()) return i == a.size() && j == b.size();
        if (a[i] != b[j]) return false;
        ++i;
        ++j;
    }
}

struct EditOp {
    enum Kind : uint8_t { Equal, Delete, Insert } kind = Equal;
    size_t leftIdx = 0;
    size_t rightIdx = 0;
};

// 标准 Myers O((N+M)D) 行级最短编辑脚本（配合前后公共段剥离与最大编辑距离护栏）
std::vector<EditOp> runMyers(const std::vector<uint64_t>& aHash, const std::vector<uint64_t>& bHash,
                             const std::vector<std::string>& aLines, const std::vector<std::string>& bLines,
                             bool ignoreAllWs, bool ignoreTrailWs, size_t maxD) {
    const size_t n = aHash.size();
    const size_t m = bHash.size();

    auto eqLine = [&](size_t i, size_t j) -> bool {
        if (aHash[i] != bHash[j]) return false;
        return linesEqualForDiff(aLines[i], bLines[j], ignoreAllWs, ignoreTrailWs);
    };

    // 1. 剥离公共前缀与公共后缀（大幅压缩实际差分规模）
    size_t prefix = 0;
    while (prefix < n && prefix < m && eqLine(prefix, prefix)) ++prefix;
    size_t suffix = 0;
    while (suffix < (n - prefix) && suffix < (m - prefix) &&
           eqLine(n - 1 - suffix, m - 1 - suffix)) {
        ++suffix;
    }

    std::vector<EditOp> result;
    result.reserve(n + m);
    for (size_t i = 0; i < prefix; ++i) {
        result.push_back(EditOp{ EditOp::Equal, i, i });
    }

    const size_t subN = n - prefix - suffix;
    const size_t subM = m - prefix - suffix;

    if (subN == 0) {
        for (size_t j = 0; j < subM; ++j) result.push_back(EditOp{ EditOp::Insert, 0, prefix + j });
    } else if (subM == 0) {
        for (size_t i = 0; i < subN; ++i) result.push_back(EditOp{ EditOp::Delete, prefix + i, 0 });
    } else if (maxD == 0) {
        for (size_t i = 0; i < subN; ++i) result.push_back(EditOp{ EditOp::Delete, prefix + i, 0 });
        for (size_t j = 0; j < subM; ++j) result.push_back(EditOp{ EditOp::Insert, 0, prefix + j });
    } else {
        // 紧凑对角线切片追踪：第 d 步仅记录 k ∈ [-d..d] (步长 2，共 d+1 个 int)，单次追踪预算控制在 8 MB 内
        constexpr size_t kHardMaxMyersSteps = 2048;
        const size_t maxSteps = std::min({ subN + subM, maxD, kHardMaxMyersSteps });
        const int offset = static_cast<int>(maxSteps) + 1;
        std::vector<int> v(2 * maxSteps + 3, 0);
        std::vector<int> traceFlat;
        std::vector<size_t> traceRowOff;
        traceRowOff.reserve(maxSteps + 1);
        traceFlat.reserve(std::min<size_t>((maxSteps + 1) * (maxSteps + 2) / 2, 262144));
        bool solved = false;
        size_t finalD = 0;

        for (size_t d = 0; d <= maxSteps; ++d) {
            const int di = static_cast<int>(d);
            // 仅保存进入本轮前需要被回溯查询的 [-(di+1) .. +(di+1)] 同奇偶对角线值（d==0 无需回溯）
            traceRowOff.push_back(traceFlat.size());
            if (d > 0) {
                for (int k = -(di - 1); k <= (di - 1); k += 2) {
                    traceFlat.push_back(v[static_cast<size_t>(offset + k)]);
                }
            }
            for (int k = -di; k <= di; k += 2) {
                int x = 0;
                if (k == -di || (k != di && v[static_cast<size_t>(offset + k - 1)] <
                                              v[static_cast<size_t>(offset + k + 1)])) {
                    x = v[static_cast<size_t>(offset + k + 1)];
                } else {
                    x = v[static_cast<size_t>(offset + k - 1)] + 1;
                }
                int y = x - k;
                while (x < static_cast<int>(subN) && y < static_cast<int>(subM) &&
                       eqLine(prefix + static_cast<size_t>(x), prefix + static_cast<size_t>(y))) {
                    ++x;
                    ++y;
                }
                v[static_cast<size_t>(offset + k)] = x;
                if (x >= static_cast<int>(subN) && y >= static_cast<int>(subM)) {
                    solved = true;
                    finalD = d;
                    break;
                }
            }
            if (solved) break;
        }

        if (solved) {
            auto prevAt = [&](int d, int prevK) -> int {
                // 在第 d 步之前保存的是 k ∈ [-(d-1) .. +(d-1)] 步长 2 的切片
                const size_t base = traceRowOff[static_cast<size_t>(d)];
                const size_t idx = static_cast<size_t>((prevK + (d - 1)) / 2);
                return traceFlat[base + idx];
            };
            std::vector<EditOp> mid;
            int x = static_cast<int>(subN);
            int y = static_cast<int>(subM);
            for (int d = static_cast<int>(finalD); d > 0; --d) {
                const int k = x - y;
                int prevK = 0;
                if (k == -d || (k != d && prevAt(d, k - 1) < prevAt(d, k + 1))) {
                    prevK = k + 1;
                } else {
                    prevK = k - 1;
                }
                const int prevX = prevAt(d, prevK);
                const int prevY = prevX - prevK;

                while (x > prevX && y > prevY) {
                    --x;
                    --y;
                    mid.push_back(EditOp{ EditOp::Equal, prefix + static_cast<size_t>(x),
                                          prefix + static_cast<size_t>(y) });
                }
                if (x == prevX) {
                    --y;
                    mid.push_back(EditOp{ EditOp::Insert, 0, prefix + static_cast<size_t>(y) });
                } else {
                    --x;
                    mid.push_back(EditOp{ EditOp::Delete, prefix + static_cast<size_t>(x), 0 });
                }
            }
            while (x > 0 && y > 0) {
                --x;
                --y;
                mid.push_back(EditOp{ EditOp::Equal, prefix + static_cast<size_t>(x),
                                      prefix + static_cast<size_t>(y) });
            }
            std::reverse(mid.begin(), mid.end());
            result.insert(result.end(), mid.begin(), mid.end());
        } else {
            for (size_t i = 0; i < subN; ++i) result.push_back(EditOp{ EditOp::Delete, prefix + i, 0 });
            for (size_t j = 0; j < subM; ++j) result.push_back(EditOp{ EditOp::Insert, 0, prefix + j });
        }
    }

    for (size_t s = 0; s < suffix; ++s) {
        result.push_back(EditOp{ EditOp::Equal, n - suffix + s, m - suffix + s });
    }
    return result;
}

// 将单行切分为 UTF-8 词/字符 Token 以便做精致且不劈开多字节字符的行内差异对比
struct InlineTok {
    uint32_t from = 0;
    uint32_t to = 0;
    uint64_t hash = 0;
};

std::vector<InlineTok> tokenizeForInlineDiff(std::string_view line) {
    std::vector<InlineTok> toks;
    size_t i = 0;
    while (i < line.size()) {
        const size_t start = i;
        const unsigned char b = static_cast<unsigned char>(line[i]);
        if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '_') {
            while (i < line.size()) {
                const unsigned char c = static_cast<unsigned char>(line[i]);
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) break;
                ++i;
            }
        } else if (b == ' ' || b == '\t') {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        } else {
            i = detail::nextUtf8InStr(line, i);
        }
        toks.push_back(InlineTok{ static_cast<uint32_t>(start), static_cast<uint32_t>(i),
                                  detail::fnv1a64(line.substr(start, i - start)) });
    }
    return toks;
}

void pushMergedSpan(std::vector<InlineDiffSpan>& out, uint32_t from, uint32_t to) {
    if (from >= to) return;
    if (!out.empty() && out.back().to == from) {
        out.back().to = to;
    } else {
        out.push_back(InlineDiffSpan{ from, to });
    }
}

}  // namespace

void computeInlineDiff(std::string_view leftLine, std::string_view rightLine,
                       std::vector<InlineDiffSpan>& outLeft, std::vector<InlineDiffSpan>& outRight) {
    outLeft.clear();
    outRight.clear();
    if (leftLine == rightLine) return;

    const auto a = tokenizeForInlineDiff(leftLine);
    const auto b = tokenizeForInlineDiff(rightLine);
    const size_t n = a.size();
    const size_t m = b.size();

    // 剥离前后相同 Token
    size_t pre = 0;
    while (pre < n && pre < m && a[pre].hash == b[pre].hash &&
           leftLine.substr(a[pre].from, a[pre].to - a[pre].from) ==
               rightLine.substr(b[pre].from, b[pre].to - b[pre].from)) {
        ++pre;
    }
    size_t suf = 0;
    while (suf < (n - pre) && suf < (m - pre) &&
           a[n - 1 - suf].hash == b[m - 1 - suf].hash &&
           leftLine.substr(a[n - 1 - suf].from, a[n - 1 - suf].to - a[n - 1 - suf].from) ==
               rightLine.substr(b[m - 1 - suf].from, b[m - 1 - suf].to - b[m - 1 - suf].from)) {
        ++suf;
    }

    const size_t subN = n - pre - suf;
    const size_t subM = m - pre - suf;
    if (subN == 0 && subM == 0) return;

    // 较短中段用精确 DP LCS 标出每一处细粒度变更；超长行退化为整段中段高亮
    if (subN > 0 && subM > 0 && subN * subM <= 16384) {
        const size_t cols = subM + 1;
        std::vector<uint16_t> dp((subN + 1) * cols, 0);
        for (size_t i = subN; i > 0; --i) {
            for (size_t j = subM; j > 0; --j) {
                const auto& ta = a[pre + i - 1];
                const auto& tb = b[pre + j - 1];
                const bool same = (ta.hash == tb.hash) &&
                                  (leftLine.substr(ta.from, ta.to - ta.from) ==
                                   rightLine.substr(tb.from, tb.to - tb.from));
                if (same) {
                    dp[(i - 1) * cols + (j - 1)] = static_cast<uint16_t>(dp[i * cols + j] + 1);
                } else {
                    dp[(i - 1) * cols + (j - 1)] =
                        std::max(dp[i * cols + (j - 1)], dp[(i - 1) * cols + j]);
                }
            }
        }
        size_t i = 0;
        size_t j = 0;
        while (i < subN || j < subM) {
            if (i < subN && j < subM) {
                const auto& ta = a[pre + i];
                const auto& tb = b[pre + j];
                const bool same = (ta.hash == tb.hash) &&
                                  (leftLine.substr(ta.from, ta.to - ta.from) ==
                                   rightLine.substr(tb.from, tb.to - tb.from));
                if (same) {
                    ++i;
                    ++j;
                    continue;
                }
            }
            if (i < subN && (j == subM || dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)])) {
                pushMergedSpan(outLeft, a[pre + i].from, a[pre + i].to);
                ++i;
            } else {
                pushMergedSpan(outRight, b[pre + j].from, b[pre + j].to);
                ++j;
            }
        }
        return;
    }

    if (subN > 0) {
        pushMergedSpan(outLeft, a[pre].from, a[n - suf - 1].to);
    }
    if (subM > 0) {
        pushMergedSpan(outRight, b[pre].from, b[m - suf - 1].to);
    }
}

DiffResult computeDiff(std::string_view leftUtf8, std::string_view rightUtf8, const DiffOptions& opt) {
    DiffResult res;
    const auto leftLines = splitLinesNorm(leftUtf8);
    const auto rightLines = splitLinesNorm(rightUtf8);

    std::vector<uint64_t> leftHashes(leftLines.size());
    std::vector<uint64_t> rightHashes(rightLines.size());
    for (size_t i = 0; i < leftLines.size(); ++i) {
        leftHashes[i] = hashLineForDiff(leftLines[i], opt.ignoreWhitespace, opt.ignoreTrailingWhitespace);
    }
    for (size_t j = 0; j < rightLines.size(); ++j) {
        rightHashes[j] = hashLineForDiff(rightLines[j], opt.ignoreWhitespace, opt.ignoreTrailingWhitespace);
    }

    const auto ops = runMyers(leftHashes, rightHashes, leftLines, rightLines, opt.ignoreWhitespace,
                              opt.ignoreTrailingWhitespace, opt.maxMyersEditDistance);

    // 将连续的 Delete + Insert 配对为 Modified 行（双栏并排展示更直观），多余行以 Removed / Added 对齐
    size_t idx = 0;
    while (idx < ops.size()) {
        if (ops[idx].kind == EditOp::Equal) {
            DiffRow row;
            row.kind = DiffRowKind::Equal;
            row.leftLine = ops[idx].leftIdx + 1;
            row.rightLine = ops[idx].rightIdx + 1;
            row.leftText = leftLines[ops[idx].leftIdx];
            row.rightText = rightLines[ops[idx].rightIdx];
            res.rows.push_back(std::move(row));
            ++res.equalLines;
            ++idx;
            continue;
        }

        const size_t hunkStart = res.rows.size();
        std::vector<size_t> delIdx;
        std::vector<size_t> insIdx;
        while (idx < ops.size() && ops[idx].kind != EditOp::Equal) {
            if (ops[idx].kind == EditOp::Delete) delIdx.push_back(ops[idx].leftIdx);
            else insIdx.push_back(ops[idx].rightIdx);
            ++idx;
        }

        const size_t paired = std::min(delIdx.size(), insIdx.size());
        for (size_t k = 0; k < paired; ++k) {
            DiffRow row;
            row.kind = DiffRowKind::Modified;
            row.leftLine = delIdx[k] + 1;
            row.rightLine = insIdx[k] + 1;
            row.leftText = leftLines[delIdx[k]];
            row.rightText = rightLines[insIdx[k]];
            if (opt.computeInlineDiff) {
                computeInlineDiff(row.leftText, row.rightText, row.leftInline, row.rightInline);
            }
            res.rows.push_back(std::move(row));
            ++res.modifiedLines;
        }
        for (size_t k = paired; k < delIdx.size(); ++k) {
            DiffRow row;
            row.kind = DiffRowKind::Removed;
            row.leftLine = delIdx[k] + 1;
            row.leftText = leftLines[delIdx[k]];
            res.rows.push_back(std::move(row));
            ++res.removedLines;
        }
        for (size_t k = paired; k < insIdx.size(); ++k) {
            DiffRow row;
            row.kind = DiffRowKind::Added;
            row.rightLine = insIdx[k] + 1;
            row.rightText = rightLines[insIdx[k]];
            res.rows.push_back(std::move(row));
            ++res.addedLines;
        }
        if (res.rows.size() > hunkStart) {
            res.hunks.push_back(DiffHunk{ hunkStart, res.rows.size() });
        }
    }
    return res;
}

namespace {

struct SidePatch {
    size_t baseFrom = 0;
    size_t baseTo = 0;
    size_t sideFrom = 0;
    size_t sideTo = 0;
};

std::vector<SidePatch> extractPatches(const std::vector<EditOp>& ops, size_t baseCount, size_t sideCount) {
    std::vector<SidePatch> patches;
    size_t b = 0;
    size_t s = 0;
    size_t i = 0;
    while (i < ops.size()) {
        if (ops[i].kind == EditOp::Equal) {
            ++b;
            ++s;
            ++i;
            continue;
        }
        SidePatch p{ b, b, s, s };
        while (i < ops.size() && ops[i].kind != EditOp::Equal) {
            if (ops[i].kind == EditOp::Delete) ++b;
            else ++s;
            ++i;
        }
        p.baseTo = std::min(b, baseCount);
        p.sideTo = std::min(s, sideCount);
        patches.push_back(p);
    }
    return patches;
}

void buildSideLinesForSpan(size_t spanStart, size_t spanEnd,
                           const std::vector<std::string>& baseLines,
                           const std::vector<std::string>& sideLines,
                           const std::vector<SidePatch>& patches,
                           size_t pBegin, size_t pEnd,
                           std::vector<std::string>& outLines,
                           size_t& outSideFrom, size_t& outSideTo) {
    outLines.clear();
    if (pBegin >= pEnd) {
        for (size_t b = spanStart; b < spanEnd; ++b) outLines.push_back(baseLines[b]);
        outSideFrom = 0;
        outSideTo = 0;
        return;
    }
    const size_t firstPatchSideStart = patches[pBegin].sideFrom;
    const size_t prefixEqual = patches[pBegin].baseFrom - spanStart;
    outSideFrom = firstPatchSideStart >= prefixEqual ? (firstPatchSideStart - prefixEqual) : 0;

    size_t curB = spanStart;
    for (size_t pi = pBegin; pi < pEnd; ++pi) {
        const SidePatch& p = patches[pi];
        while (curB < p.baseFrom) {
            outLines.push_back(baseLines[curB++]);
        }
        for (size_t si = p.sideFrom; si < p.sideTo; ++si) {
            outLines.push_back(sideLines[si]);
        }
        curB = p.baseTo;
    }
    while (curB < spanEnd) {
        outLines.push_back(baseLines[curB++]);
    }
    const size_t suffixEqual = spanEnd - patches[pEnd - 1].baseTo;
    outSideTo = patches[pEnd - 1].sideTo + suffixEqual;
}

}  // namespace

std::string MergeResult::mergedUtf8() const {
    std::string out;
    bool first = true;
    for (const auto& h : hunks) {
        for (const auto& line : h.resolvedLines) {
            if (!first) out.push_back('\n');
            out += line;
            first = false;
        }
    }
    return out;
}

MergeResult computeMerge3Way(std::string_view baseUtf8, std::string_view localUtf8,
                             std::string_view remoteUtf8, const DiffOptions& opt) {
    MergeResult result;
    const auto baseLines = splitLinesNorm(baseUtf8);
    const auto localLines = splitLinesNorm(localUtf8);
    const auto remoteLines = splitLinesNorm(remoteUtf8);

    auto hashVec = [&](const std::vector<std::string>& lines) {
        std::vector<uint64_t> hs(lines.size());
        for (size_t i = 0; i < lines.size(); ++i) {
            hs[i] = hashLineForDiff(lines[i], opt.ignoreWhitespace, opt.ignoreTrailingWhitespace);
        }
        return hs;
    };

    const auto baseH = hashVec(baseLines);
    const auto localH = hashVec(localLines);
    const auto remoteH = hashVec(remoteLines);

    const auto opsL = runMyers(baseH, localH, baseLines, localLines, opt.ignoreWhitespace,
                               opt.ignoreTrailingWhitespace, opt.maxMyersEditDistance);
    const auto opsR = runMyers(baseH, remoteH, baseLines, remoteLines, opt.ignoreWhitespace,
                               opt.ignoreTrailingWhitespace, opt.maxMyersEditDistance);

    const auto patchesL = extractPatches(opsL, baseLines.size(), localLines.size());
    const auto patchesR = extractPatches(opsR, baseLines.size(), remoteLines.size());

    size_t bPos = 0;
    size_t lIdx = 0;
    size_t rIdx = 0;
    size_t lLineCursor = 0;
    size_t rLineCursor = 0;

    auto emitCommonUntil = [&](size_t targetB) {
        if (targetB <= bPos) return;
        MergeHunk h;
        h.kind = MergeHunkKind::Common;
        h.baseFrom = bPos + 1;
        h.baseTo = targetB + 1;
        h.localFrom = lLineCursor + 1;
        h.localTo = lLineCursor + (targetB - bPos) + 1;
        h.remoteFrom = rLineCursor + 1;
        h.remoteTo = rLineCursor + (targetB - bPos) + 1;
        for (size_t b = bPos; b < targetB; ++b) {
            h.baseLines.push_back(baseLines[b]);
            h.localLines.push_back(baseLines[b]);
            h.remoteLines.push_back(baseLines[b]);
            h.resolvedLines.push_back(baseLines[b]);
        }
        lLineCursor += (targetB - bPos);
        rLineCursor += (targetB - bPos);
        bPos = targetB;
        result.hunks.push_back(std::move(h));
    };

    while (lIdx < patchesL.size() || rIdx < patchesR.size()) {
        size_t nextB = baseLines.size();
        if (lIdx < patchesL.size()) nextB = std::min(nextB, patchesL[lIdx].baseFrom);
        if (rIdx < patchesR.size()) nextB = std::min(nextB, patchesR[rIdx].baseFrom);
        emitCommonUntil(nextB);

        size_t spanStart = nextB;
        size_t spanEnd = nextB;
        const size_t lStart = lIdx;
        const size_t rStart = rIdx;
        bool grew = true;
        while (grew) {
            grew = false;
            auto overlaps = [&](const SidePatch& p) {
                if (spanStart == spanEnd && p.baseFrom == p.baseTo) return p.baseFrom == spanStart;
                if (p.baseFrom == p.baseTo) return p.baseFrom >= spanStart && p.baseFrom <= spanEnd;
                return p.baseFrom < spanEnd || (lIdx == lStart && rIdx == rStart && p.baseFrom == spanStart);
            };
            while (lIdx < patchesL.size() && overlaps(patchesL[lIdx])) {
                spanEnd = std::max(spanEnd, patchesL[lIdx].baseTo);
                ++lIdx;
                grew = true;
            }
            while (rIdx < patchesR.size() && overlaps(patchesR[rIdx])) {
                spanEnd = std::max(spanEnd, patchesR[rIdx].baseTo);
                ++rIdx;
                grew = true;
            }
        }

        MergeHunk h;
        h.baseFrom = spanStart + 1;
        h.baseTo = spanEnd + 1;
        for (size_t b = spanStart; b < spanEnd; ++b) h.baseLines.push_back(baseLines[b]);

        size_t lsFrom = 0, lsTo = 0, rsFrom = 0, rsTo = 0;
        buildSideLinesForSpan(spanStart, spanEnd, baseLines, localLines, patchesL, lStart, lIdx,
                              h.localLines, lsFrom, lsTo);
        buildSideLinesForSpan(spanStart, spanEnd, baseLines, remoteLines, patchesR, rStart, rIdx,
                              h.remoteLines, rsFrom, rsTo);

        const bool hasL = (lIdx > lStart);
        const bool hasR = (rIdx > rStart);
        if (hasL) {
            h.localFrom = lsFrom + 1;
            h.localTo = lsTo + 1;
            lLineCursor = lsTo;
        } else {
            h.localFrom = lLineCursor + 1;
            h.localTo = lLineCursor + h.localLines.size() + 1;
            lLineCursor += h.localLines.size();
        }
        if (hasR) {
            h.remoteFrom = rsFrom + 1;
            h.remoteTo = rsTo + 1;
            rLineCursor = rsTo;
        } else {
            h.remoteFrom = rLineCursor + 1;
            h.remoteTo = rLineCursor + h.remoteLines.size() + 1;
            rLineCursor += h.remoteLines.size();
        }

        if (hasL && !hasR) {
            h.kind = MergeHunkKind::LocalChange;
            h.resolvedLines = h.localLines;
            bPos = spanEnd;
            result.hunks.push_back(std::move(h));
        } else if (!hasL && hasR) {
            h.kind = MergeHunkKind::RemoteChange;
            h.resolvedLines = h.remoteLines;
            bPos = spanEnd;
            result.hunks.push_back(std::move(h));
        } else if (h.localLines == h.remoteLines) {
            h.kind = MergeHunkKind::BothEqual;
            h.resolvedLines = h.localLines;
            bPos = spanEnd;
            result.hunks.push_back(std::move(h));
        } else if (h.baseLines.size() == h.localLines.size() && h.baseLines.size() == h.remoteLines.size() &&
                   h.baseLines.size() > 1) {
            // 同行数连续修改块按逐行比较拆分，消除“相邻行各改各的/同改某行”导致的伪冲突
            const size_t cnt = h.baseLines.size();
            auto kindAt = [&](size_t k) -> MergeHunkKind {
                const bool lChg = (h.localLines[k] != h.baseLines[k]);
                const bool rChg = (h.remoteLines[k] != h.baseLines[k]);
                if (!lChg && !rChg) return MergeHunkKind::Common;
                if (lChg && !rChg) return MergeHunkKind::LocalChange;
                if (!lChg && rChg) return MergeHunkKind::RemoteChange;
                if (h.localLines[k] == h.remoteLines[k]) return MergeHunkKind::BothEqual;
                return MergeHunkKind::Conflict;
            };
            size_t k = 0;
            while (k < cnt) {
                const MergeHunkKind subKind = kindAt(k);
                size_t kEnd = k + 1;
                while (kEnd < cnt && kindAt(kEnd) == subKind) ++kEnd;

                MergeHunk sub;
                sub.kind = subKind;
                sub.baseFrom = h.baseFrom + k;
                sub.baseTo = h.baseFrom + kEnd;
                sub.localFrom = h.localFrom + k;
                sub.localTo = h.localFrom + kEnd;
                sub.remoteFrom = h.remoteFrom + k;
                sub.remoteTo = h.remoteFrom + kEnd;
                for (size_t idx = k; idx < kEnd; ++idx) {
                    sub.baseLines.push_back(h.baseLines[idx]);
                    sub.localLines.push_back(h.localLines[idx]);
                    sub.remoteLines.push_back(h.remoteLines[idx]);
                }
                if (subKind == MergeHunkKind::LocalChange || subKind == MergeHunkKind::BothEqual ||
                    subKind == MergeHunkKind::Common) {
                    sub.resolvedLines = sub.localLines;
                } else if (subKind == MergeHunkKind::RemoteChange) {
                    sub.resolvedLines = sub.remoteLines;
                } else {
                    ++result.conflictCount;
                    sub.resolvedLines.push_back("<<<<<<< LOCAL");
                    sub.resolvedLines.insert(sub.resolvedLines.end(), sub.localLines.begin(), sub.localLines.end());
                    sub.resolvedLines.push_back("=======");
                    sub.resolvedLines.insert(sub.resolvedLines.end(), sub.remoteLines.begin(), sub.remoteLines.end());
                    sub.resolvedLines.push_back(">>>>>>> REMOTE");
                }
                result.hunks.push_back(std::move(sub));
                k = kEnd;
            }
            bPos = spanEnd;
        } else {
            h.kind = MergeHunkKind::Conflict;
            ++result.conflictCount;
            h.resolvedLines.push_back("<<<<<<< LOCAL");
            h.resolvedLines.insert(h.resolvedLines.end(), h.localLines.begin(), h.localLines.end());
            h.resolvedLines.push_back("=======");
            h.resolvedLines.insert(h.resolvedLines.end(), h.remoteLines.begin(), h.remoteLines.end());
            h.resolvedLines.push_back(">>>>>>> REMOTE");
            bPos = spanEnd;
            result.hunks.push_back(std::move(h));
        }
    }

    emitCommonUntil(baseLines.size());
    return result;
}

}  // namespace el::editor
