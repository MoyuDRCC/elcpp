// CommonMark + GFM + LaTeX + 安全 HTML 子集块级解析器（纯 C++20，零外部依赖）。
#include "md_internal.h"

#include <algorithm>
#include <cwctype>

namespace el::markdown::detail {
namespace {

struct LineSlice {
    std::wstring_view text;   // 不含 \r / \n
    size_t start = 0;         // 在当前输入串中的起始索引
    size_t end = 0;           // 含换行符之后的索引
};

std::vector<LineSlice> splitLines(std::wstring_view src) {
    std::vector<LineSlice> lines;
    size_t pos = 0;
    const size_t n = src.size();
    while (pos < n) {
        size_t nl = src.find(L'\n', pos);
        if (nl == std::wstring_view::npos) {
            std::wstring_view raw = src.substr(pos);
            if (!raw.empty() && raw.back() == L'\r') raw.remove_suffix(1);
            lines.push_back(LineSlice{ raw, pos, n });
            break;
        }
        size_t len = nl - pos;
        if (len > 0 && src[pos + len - 1] == L'\r') --len;
        lines.push_back(LineSlice{ src.substr(pos, len), pos, nl + 1 });
        pos = nl + 1;
    }
    return lines;
}

size_t countLeadingSpaces(std::wstring_view s, size_t* outCols = nullptr) {
    size_t i = 0;
    size_t cols = 0;
    while (i < s.size()) {
        if (s[i] == L' ') {
            ++cols;
            ++i;
        } else if (s[i] == L'\t') {
            cols += 4 - (cols % 4);
            ++i;
        } else {
            break;
        }
    }
    if (outCols) *outCols = cols;
    return i;
}

std::wstring_view stripIndentCols(std::wstring_view s, size_t maxCols) {
    size_t i = 0;
    size_t cols = 0;
    while (i < s.size() && cols < maxCols) {
        if (s[i] == L' ') {
            ++cols;
            ++i;
        } else if (s[i] == L'\t') {
            cols += 4 - (cols % 4);
            ++i;
        } else {
            break;
        }
    }
    return s.substr(i);
}

bool isBlankLine(std::wstring_view s) {
    for (wchar_t c : s) {
        if (c != L' ' && c != L'\t' && c != L'\r') return false;
    }
    return true;
}

// 围栏代码开始：3 个以上 ` 或 ~
bool matchFenceOpen(std::wstring_view line, wchar_t* fenceChar, size_t* fenceLen,
                    std::wstring_view* infoOut, size_t* indentOut) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size()) return false;
    const wchar_t ch = line[pos];
    if (ch != L'`' && ch != L'~') return false;
    size_t k = pos;
    while (k < line.size() && line[k] == ch) ++k;
    const size_t len = k - pos;
    if (len < 3) return false;
    const std::wstring_view info = trimSpaces(line.substr(k));
    // CommonMark: 反引号围栏的 info string 不能包含反引号
    if (ch == L'`' && info.find(L'`') != std::wstring_view::npos) return false;
    *fenceChar = ch;
    *fenceLen = len;
    *infoOut = info;
    *indentOut = cols;
    return true;
}

bool matchFenceClose(std::wstring_view line, wchar_t fenceChar, size_t fenceLen) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size() || line[pos] != fenceChar) return false;
    size_t k = pos;
    while (k < line.size() && line[k] == fenceChar) ++k;
    if (k - pos < fenceLen) return false;
    return isBlankLine(line.substr(k));
}

// 分割线：--- / *** / ___
bool isThematicBreak(std::wstring_view line) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size()) return false;
    const wchar_t marker = line[pos];
    if (marker != L'-' && marker != L'*' && marker != L'_') return false;
    int count = 0;
    for (size_t i = pos; i < line.size(); ++i) {
        if (line[i] == marker) {
            ++count;
        } else if (line[i] != L' ' && line[i] != L'\t') {
            return false;
        }
    }
    return count >= 3;
}

// ATX 标题：# .. ######
bool matchAtxHeading(std::wstring_view line, int* levelOut, std::wstring_view* contentOut, size_t* contentRelOffset) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size() || line[pos] != L'#') return false;
    size_t k = pos;
    while (k < line.size() && line[k] == L'#' && (k - pos) < 6) ++k;
    const int level = static_cast<int>(k - pos);
    if (k < line.size() && line[k] != L' ' && line[k] != L'\t') return false;
    while (k < line.size() && (line[k] == L' ' || line[k] == L'\t')) ++k;
    std::wstring_view body = line.substr(k);
    // 去掉尾部空白与可选闭合 ###
    while (!body.empty() && (body.back() == L' ' || body.back() == L'\t')) body.remove_suffix(1);
    size_t endHashes = body.size();
    while (endHashes > 0 && body[endHashes - 1] == L'#') --endHashes;
    if (endHashes < body.size() && (endHashes == 0 || body[endHashes - 1] == L' ' || body[endHashes - 1] == L'\t')) {
        body = body.substr(0, endHashes);
        while (!body.empty() && (body.back() == L' ' || body.back() == L'\t')) body.remove_suffix(1);
    }
    *levelOut = level;
    *contentOut = body;
    *contentRelOffset = k;
    return true;
}

// Setext 标题下划线：=== 或 ---
int matchSetextUnderline(std::wstring_view line) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size()) return 0;
    const wchar_t ch = line[pos];
    if (ch != L'=' && ch != L'-') return 0;
    size_t k = pos;
    while (k < line.size() && line[k] == ch) ++k;
    if (k - pos < 1) return 0;
    if (!isBlankLine(line.substr(k))) return 0;
    return (ch == L'=') ? 1 : 2;
}

// 列表项标记匹配
struct ListMarker {
    bool ordered = false;
    int startNum = 1;
    wchar_t bullet = 0;       // '-' / '*' / '+' 或 '.' / ')'
    size_t markerIndent = 0;  // 标记前缩进列数
    size_t contentIndent = 0; // 内容起始列数
    size_t contentPos = 0;    // 在原行中的字符索引
};

bool matchListMarker(std::wstring_view line, ListMarker* out) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size()) return false;

    const wchar_t ch = line[pos];
    if (ch == L'-' || ch == L'*' || ch == L'+') {
        if (pos + 1 < line.size() && line[pos + 1] != L' ' && line[pos + 1] != L'\t') return false;
        size_t after = pos + 1;
        size_t spaces = 0;
        while (after < line.size() && (line[after] == L' ' || line[after] == L'\t')) {
            spaces += (line[after] == L'\t') ? 4 : 1;
            ++after;
        }
        out->ordered = false;
        out->startNum = 1;
        out->bullet = ch;
        out->markerIndent = cols;
        out->contentIndent = cols + 1 + std::max<size_t>(1, std::min<size_t>(spaces, 4));
        out->contentPos = after;
        return true;
    }

    if (isAsciiDigit(ch)) {
        size_t k = pos;
        int num = 0;
        while (k < line.size() && isAsciiDigit(line[k]) && (k - pos) < 9) {
            num = num * 10 + (line[k] - L'0');
            ++k;
        }
        if (k >= line.size() || (line[k] != L'.' && line[k] != L')')) return false;
        const wchar_t delim = line[k++];
        if (k < line.size() && line[k] != L' ' && line[k] != L'\t') return false;
        size_t spaces = 0;
        while (k < line.size() && (line[k] == L' ' || line[k] == L'\t')) {
            spaces += (line[k] == L'\t') ? 4 : 1;
            ++k;
        }
        out->ordered = true;
        out->startNum = num;
        out->bullet = delim;
        out->markerIndent = cols;
        out->contentIndent = cols + (k - pos);
        if (spaces == 0) out->contentIndent += 1;
        out->contentPos = k;
        return true;
    }
    return false;
}

bool matchBlockquote(std::wstring_view line, std::wstring_view* restOut) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size() || line[pos] != L'>') return false;
    size_t after = pos + 1;
    if (after < line.size() && line[after] == L' ') ++after;
    *restOut = line.substr(after);
    return true;
}

// 拆分 GFM 表格行（尊重行内代码 `...` 与反斜杠转义 \|）
struct TableCellSlice {
    std::wstring_view text;
    size_t relOffset = 0;  // 单元格去除前导空白后在原始行内的精确字符偏移
};

std::vector<TableCellSlice> splitTableCells(std::wstring_view line) {
    const wchar_t* const lineBase = line.data();
    std::wstring_view s = trimSpaces(line);
    if (!s.empty() && s.front() == L'|') s.remove_prefix(1);
    if (!s.empty() && s.back() == L'|') {
        // 确认末尾 | 未被转义
        size_t bs = 0;
        for (size_t k = s.size() - 1; k > 0 && s[k - 1] == L'\\'; --k) ++bs;
        if ((bs % 2) == 0) s.remove_suffix(1);
    }

    auto makeSlice = [&](std::wstring_view raw) -> TableCellSlice {
        const std::wstring_view t = trimSpaces(raw);
        const size_t rel = t.empty() ? static_cast<size_t>(raw.data() - lineBase)
                                     : static_cast<size_t>(t.data() - lineBase);
        return TableCellSlice{ t, rel };
    };

    std::vector<TableCellSlice> cells;
    size_t start = 0;
    bool inCode = false;
    size_t codeTicks = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && !inCode && i + 1 < s.size()) {
            ++i;
            continue;
        }
        if (s[i] == L'`') {
            size_t k = i;
            while (k < s.size() && s[k] == L'`') ++k;
            const size_t len = k - i;
            if (!inCode) {
                inCode = true;
                codeTicks = len;
            } else if (len == codeTicks) {
                inCode = false;
            }
            i = k - 1;
            continue;
        }
        if (s[i] == L'|' && !inCode) {
            cells.push_back(makeSlice(s.substr(start, i - start)));
            start = i + 1;
        }
    }
    cells.push_back(makeSlice(s.substr(start)));
    return cells;
}

bool parseTableDelimiterRow(std::wstring_view line, std::vector<MdAlign>& alignsOut) {
    if (line.find(L'|') == std::wstring_view::npos && line.find(L'-') == std::wstring_view::npos) return false;
    const auto cells = splitTableCells(line);
    if (cells.empty()) return false;
    alignsOut.clear();
    alignsOut.reserve(cells.size());
    for (const auto& cellSlice : cells) {
        const std::wstring_view cell = cellSlice.text;
        if (cell.empty()) return false;
        const bool leftColon = (cell.front() == L':');
        const bool rightColon = (cell.back() == L':');
        size_t b = leftColon ? 1 : 0;
        size_t e = rightColon ? (cell.size() - 1) : cell.size();
        if (e <= b) return false;
        for (size_t k = b; k < e; ++k) {
            if (cell[k] != L'-') return false;
        }
        if (leftColon && rightColon) {
            alignsOut.push_back(MdAlign::Center);
        } else if (rightColon) {
            alignsOut.push_back(MdAlign::Right);
        } else if (leftColon) {
            alignsOut.push_back(MdAlign::Left);
        } else {
            alignsOut.push_back(MdAlign::None);
        }
    }
    return true;
}

std::wstring unescapeTablePipe(std::wstring_view cell) {
    std::wstring out;
    out.reserve(cell.size());
    for (size_t i = 0; i < cell.size(); ++i) {
        if (cell[i] == L'\\' && i + 1 < cell.size() && cell[i + 1] == L'|') {
            out.push_back(L'|');
            ++i;
        } else {
            out.push_back(cell[i]);
        }
    }
    return out;
}

// 块级数学公式起点：$$ 或 \[
bool matchMathBlockStart(std::wstring_view line, bool* isBracket, std::wstring_view* rest) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos + 1 >= line.size()) return false;
    if (line[pos] == L'$' && line[pos + 1] == L'$') {
        *isBracket = false;
        *rest = line.substr(pos + 2);
        return true;
    }
    if (line[pos] == L'\\' && line[pos + 1] == L'[') {
        *isBracket = true;
        *rest = line.substr(pos + 2);
        return true;
    }
    return false;
}

// 检查是否是可打断段落的块起点
bool isBlockInterrupt(const std::vector<LineSlice>& lines, size_t idx, const ParseOptions& opt) {
    const std::wstring_view line = lines[idx].text;
    if (isBlankLine(line)) return true;

    wchar_t fc = 0;
    size_t fl = 0, fi = 0;
    std::wstring_view info;
    if (matchFenceOpen(line, &fc, &fl, &info, &fi)) return true;

    int hl = 0;
    size_t rel = 0;
    std::wstring_view hc;
    if (matchAtxHeading(line, &hl, &hc, &rel)) return true;

    if (isThematicBreak(line)) return true;

    std::wstring_view bqRest;
    if (matchBlockquote(line, &bqRest)) return true;

    ListMarker lm;
    if (matchListMarker(line, &lm)) {
        // CommonMark: 只有起始编号为 1 的有序列表或非空无序列表才能打断段落
        if (!lm.ordered || lm.startNum == 1) return true;
    }

    if (opt.enableLatex) {
        bool isBr = false;
        std::wstring_view mr;
        if (matchMathBlockStart(line, &isBr, &mr)) return true;
    }

    if (opt.enableGfm && idx + 1 < lines.size() && line.find(L'|') != std::wstring_view::npos) {
        std::vector<MdAlign> aligns;
        if (parseTableDelimiterRow(lines[idx + 1].text, aligns)) return true;
    }

    if (opt.allowHtml) {
        std::wstring low = toLowerAscii(trimSpaces(line));
        if (low.rfind(L"<details", 0) == 0 || low.rfind(L"<hr", 0) == 0 ||
            low.rfind(L"<script", 0) == 0 || low.rfind(L"<style", 0) == 0 ||
            low.rfind(L"<iframe", 0) == 0) {
            return true;
        }
    }
    return false;
}

// 匹配引用式链接定义：[label]: url "title"
bool matchLinkDefinition(std::wstring_view line, std::wstring* labelOut, MdLinkDef* defOut) {
    size_t cols = 0;
    const size_t pos = countLeadingSpaces(line, &cols);
    if (cols > 3 || pos >= line.size() || line[pos] != L'[') return false;
    const size_t close = line.find(L"]:", pos + 1);
    if (close == std::wstring_view::npos || close == pos + 1) return false;
    const std::wstring_view rawLabel = line.substr(pos + 1, close - (pos + 1));
    if (rawLabel.find(L'[') != std::wstring_view::npos || rawLabel.find(L']') != std::wstring_view::npos) return false;

    std::wstring_view rest = trimSpaces(line.substr(close + 2));
    if (rest.empty()) return false;

    std::wstring_view url;
    if (rest.front() == L'<') {
        const size_t gt = rest.find(L'>');
        if (gt == std::wstring_view::npos) return false;
        url = rest.substr(1, gt - 1);
        rest = trimSpaces(rest.substr(gt + 1));
    } else {
        size_t sp = 0;
        while (sp < rest.size() && !isAsciiSpace(rest[sp])) ++sp;
        url = rest.substr(0, sp);
        rest = trimSpaces(rest.substr(sp));
    }
    if (url.empty()) return false;

    std::wstring title;
    if (rest.size() >= 2 && ((rest.front() == L'"' && rest.back() == L'"') ||
                             (rest.front() == L'\'' && rest.back() == L'\'') ||
                             (rest.front() == L'(' && rest.back() == L')'))) {
        title = decodeHtmlEntities(rest.substr(1, rest.size() - 2));
    }
    *labelOut = normalizeLinkLabel(rawLabel);
    defOut->url = decodeHtmlEntities(url);
    defOut->title = std::move(title);
    return !labelOut->empty();
}

// 检测危险 HTML 块（<script> / <style> / <iframe>），sanitize 开启时直接跳过
bool matchDangerousHtmlOpen(std::wstring_view line, std::wstring* closeTagOut) {
    const std::wstring low = toLowerAscii(trimSpaces(line));
    static constexpr const wchar_t* kTags[] = { L"script", L"style", L"iframe" };
    for (const wchar_t* tag : kTags) {
        const std::wstring prefix = std::wstring(L"<") + tag;
        if (low.rfind(prefix, 0) == 0) {
            const size_t after = prefix.size();
            if (after == low.size() || low[after] == L'>' || isAsciiSpace(low[after]) || low[after] == L'/') {
                *closeTagOut = std::wstring(L"</") + tag + L">";
                return true;
            }
        }
    }
    return false;
}

uint64_t computeBlockHash(const MdBlock& b) {
    uint64_t h = 14695981039346656037ull;
    h = fnvMix(h, static_cast<uint64_t>(b.kind));
    h = fnvMix(h, static_cast<uint64_t>(b.headingLevel));
    h = fnvMix(h, static_cast<uint64_t>(b.ordered ? 1 : 0));
    h = fnvMix(h, static_cast<uint64_t>(b.listStart));
    h = fnvMix(h, static_cast<uint64_t>(b.isTask ? 1 : 0));
    h = fnvMix(h, static_cast<uint64_t>(b.taskChecked ? 1 : 0));
    h = fnvMix(h, static_cast<uint64_t>(b.closed ? 1 : 0));
    h = hashWide(b.language, h);
    h = hashWide(b.code, h);
    h = hashWide(b.summary, h);
    for (const auto& inl : b.inlines) {
        h = fnvMix(h, static_cast<uint64_t>(inl.kind));
        h = fnvMix(h, static_cast<uint64_t>(inl.style));
        h = hashWide(inl.text, h);
        h = hashWide(inl.url, h);
        h = hashWide(inl.tagName, h);
    }
    for (const auto& ch : b.children) {
        h = fnvMix(h, ch->contentHash);
    }
    for (const auto align : b.tableAligns) {
        h = fnvMix(h, static_cast<uint64_t>(align));
    }
    for (const auto& cell : b.tableHeader) {
        h = fnvMix(h, cell.size());
        for (const auto& inl : cell) {
            h = fnvMix(h, static_cast<uint64_t>(inl.kind));
            h = fnvMix(h, static_cast<uint64_t>(inl.style));
            h = hashWide(inl.text, h);
            h = hashWide(inl.url, h);
            h = hashWide(inl.tagName, h);
        }
    }
    for (const auto& row : b.tableRows) {
        h = fnvMix(h, row.size());
        for (const auto& cell : row) {
            h = fnvMix(h, cell.size());
            for (const auto& inl : cell) {
                h = fnvMix(h, static_cast<uint64_t>(inl.kind));
                h = fnvMix(h, static_cast<uint64_t>(inl.style));
                h = hashWide(inl.text, h);
                h = hashWide(inl.url, h);
                h = hashWide(inl.tagName, h);
            }
        }
    }
    return h;
}

}  // namespace

void scanLinkDefinitions(std::wstring_view src, std::unordered_map<std::wstring, MdLinkDef>& out) {
    const auto lines = splitLines(src);
    bool inFence = false;
    wchar_t fenceChar = 0;
    size_t fenceLen = 0;
    for (const auto& line : lines) {
        if (inFence) {
            if (matchFenceClose(line.text, fenceChar, fenceLen)) inFence = false;
            continue;
        }
        size_t fi = 0;
        std::wstring_view info;
        if (matchFenceOpen(line.text, &fenceChar, &fenceLen, &info, &fi)) {
            inFence = true;
            continue;
        }
        std::wstring label;
        MdLinkDef def;
        if (matchLinkDefinition(line.text, &label, &def)) {
            out.try_emplace(std::move(label), std::move(def));
        }
    }
}

void parseBlocks(std::wstring_view src, size_t baseOffset, int depth, BlockParseContext& ctx,
                 std::vector<std::shared_ptr<const MdBlock>>& out) {
    if (depth > ctx.opt.maxNestingDepth) {
        auto p = std::make_shared<MdBlock>();
        p->kind = MdBlock::Kind::Paragraph;
        p->stableId = ctx.nextStableId++;
        p->sourceStart = baseOffset;
        p->sourceEnd = baseOffset + src.size();
        p->closed = true;
        parseInlines(trimAllSpace(src), baseOffset, ctx.opt, ctx.linkDefs, p->inlines);
        p->contentHash = computeBlockHash(*p);
        out.push_back(std::move(p));
        return;
    }

    const auto lines = splitLines(src);
    const size_t n = lines.size();
    size_t i = 0;

    auto emit = [&](std::shared_ptr<MdBlock> b) {
        b->stableId = ctx.nextStableId++;
        b->contentHash = computeBlockHash(*b);
        out.push_back(std::move(b));
        ++ctx.blockCount;
    };

    while (i < n) {
        if (ctx.blockCount >= ctx.opt.maxBlocks) {
            ctx.truncated = true;
            break;
        }

        const std::wstring_view line = lines[i].text;
        if (isBlankLine(line)) {
            ++i;
            continue;
        }

        // 跳过独立的引用式链接定义行
        {
            std::wstring lbl;
            MdLinkDef def;
            if (matchLinkDefinition(line, &lbl, &def)) {
                ++i;
                continue;
            }
        }

        // 0. 危险 HTML 块剥离（sanitize 开启时）
        if (ctx.opt.sanitize) {
            std::wstring closeTag;
            if (matchDangerousHtmlOpen(line, &closeTag)) {
                const std::wstring lowLine = toLowerAscii(line);
                if (lowLine.find(closeTag) == std::wstring::npos) {
                    ++i;
                    while (i < n && toLowerAscii(lines[i].text).find(closeTag) == std::wstring::npos) ++i;
                }
                if (i < n) ++i;
                continue;
            }
        }

        // 1. 围栏代码块（``` / ~~~）
        {
            wchar_t fChar = 0;
            size_t fLen = 0, fIndent = 0;
            std::wstring_view info;
            if (matchFenceOpen(line, &fChar, &fLen, &info, &fIndent)) {
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::CodeBlock;
                b->sourceStart = baseOffset + lines[i].start;
                b->infoString.assign(info.begin(), info.end());
                // 提取首个单词作为语言标识
                size_t sp = 0;
                while (sp < info.size() && !isAsciiSpace(info[sp])) ++sp;
                b->language = toLowerAscii(info.substr(0, sp));
                ++i;

                std::wstring code;
                bool closed = false;
                bool firstCodeLine = true;
                while (i < n) {
                    if (matchFenceClose(lines[i].text, fChar, fLen)) {
                        closed = true;
                        b->sourceEnd = baseOffset + lines[i].end;
                        ++i;
                        break;
                    }
                    if (!firstCodeLine) code.push_back(L'\n');
                    firstCodeLine = false;
                    std::wstring_view stripped = stripIndentCols(lines[i].text, fIndent);
                    code.append(stripped.begin(), stripped.end());
                    ++i;
                }
                if (!closed) b->sourceEnd = baseOffset + (n > 0 ? lines.back().end : 0);
                b->code = std::move(code);
                b->closed = closed;
                emit(std::move(b));
                continue;
            }
        }

        // 2. 块级数学公式（$$ ... $$ 或 \[ ... \]）
        if (ctx.opt.enableLatex) {
            bool isBracket = false;
            std::wstring_view rest;
            if (matchMathBlockStart(line, &isBracket, &rest)) {
                const std::wstring_view closeTok = isBracket ? std::wstring_view(L"\\]") : std::wstring_view(L"$$");
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::MathBlock;
                b->sourceStart = baseOffset + lines[i].start;

                const size_t sameClose = rest.find(closeTok);
                if (sameClose != std::wstring_view::npos) {
                    const std::wstring_view inner = trimSpaces(rest.substr(0, sameClose));
                    b->code.assign(inner.begin(), inner.end());
                    b->sourceEnd = baseOffset + lines[i].end;
                    b->closed = true;
                    ++i;
                } else {
                    std::wstring expr;
                    const std::wstring_view firstPart = trimSpaces(rest);
                    if (!firstPart.empty()) expr.append(firstPart.begin(), firstPart.end());
                    ++i;
                    bool closed = false;
                    while (i < n) {
                        const size_t cp = lines[i].text.find(closeTok);
                        if (cp != std::wstring_view::npos) {
                            const std::wstring_view tail = trimSpaces(lines[i].text.substr(0, cp));
                            if (!tail.empty()) {
                                if (!expr.empty()) expr.push_back(L'\n');
                                expr.append(tail.begin(), tail.end());
                            }
                            b->sourceEnd = baseOffset + lines[i].end;
                            closed = true;
                            ++i;
                            break;
                        }
                        if (!expr.empty()) expr.push_back(L'\n');
                        expr.append(lines[i].text.begin(), lines[i].text.end());
                        ++i;
                    }
                    if (!closed) b->sourceEnd = baseOffset + (n > 0 ? lines.back().end : 0);
                    b->code = std::move(expr);
                    b->closed = closed;
                }
                emit(std::move(b));
                continue;
            }
        }

        // 3. ATX 标题
        {
            int level = 0;
            size_t rel = 0;
            std::wstring_view hBody;
            if (matchAtxHeading(line, &level, &hBody, &rel)) {
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::Heading;
                b->headingLevel = level;
                b->sourceStart = baseOffset + lines[i].start;
                b->sourceEnd = baseOffset + lines[i].end;
                b->closed = (lines[i].end < src.size() || (!src.empty() && src.back() == L'\n'));
                const bool tailAuto = ctx.opt.streamingAutoClose && !b->closed && (b->sourceEnd >= ctx.totalSourceLength);
                parseInlines(hBody, baseOffset + lines[i].start + rel, ctx.opt, ctx.linkDefs, b->inlines, tailAuto);
                ++i;
                emit(std::move(b));
                continue;
            }
        }

        // 4. 分割线
        if (isThematicBreak(line)) {
            auto b = std::make_shared<MdBlock>();
            b->kind = MdBlock::Kind::ThematicBreak;
            b->sourceStart = baseOffset + lines[i].start;
            b->sourceEnd = baseOffset + lines[i].end;
            b->closed = true;
            ++i;
            emit(std::move(b));
            continue;
        }

        // 5. 安全 HTML 块（<details> / <hr> / <div align="...">）
        if (ctx.opt.allowHtml) {
            const std::wstring trimmedLow = toLowerAscii(trimSpaces(line));
            if (trimmedLow.rfind(L"<hr", 0) == 0 && trimmedLow.find(L'>') != std::wstring::npos) {
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::ThematicBreak;
                b->sourceStart = baseOffset + lines[i].start;
                b->sourceEnd = baseOffset + lines[i].end;
                b->closed = true;
                ++i;
                emit(std::move(b));
                continue;
            }
            if (trimmedLow.rfind(L"<details", 0) == 0) {
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::Details;
                b->sourceStart = baseOffset + lines[i].start;
                b->defaultOpen = (trimmedLow.find(L"open") != std::wstring::npos);
                b->summary = L"详情";
                ++i;

                std::wstring inner;
                size_t innerStart = (i < n) ? (baseOffset + lines[i].start) : b->sourceStart;
                bool closed = false;
                while (i < n) {
                    const std::wstring lowCur = toLowerAscii(trimSpaces(lines[i].text));
                    if (lowCur.rfind(L"</details>", 0) == 0) {
                        b->sourceEnd = baseOffset + lines[i].end;
                        closed = true;
                        ++i;
                        break;
                    }
                    const size_t sumOpen = lowCur.find(L"<summary");
                    if (sumOpen != std::wstring::npos && b->summary == L"详情") {
                        const std::wstring_view rawLine = trimSpaces(lines[i].text);
                        const size_t gt = rawLine.find(L'>', sumOpen);
                        const size_t sumClose = lowCur.find(L"</summary>");
                        if (gt != std::wstring_view::npos && sumClose != std::wstring::npos && sumClose > gt) {
                            b->summary = decodeHtmlEntities(trimSpaces(rawLine.substr(gt + 1, sumClose - (gt + 1))));
                            ++i;
                            continue;
                        }
                    }
                    if (!inner.empty()) inner.push_back(L'\n');
                    inner.append(lines[i].text.begin(), lines[i].text.end());
                    ++i;
                }
                if (!closed) b->sourceEnd = baseOffset + (n > 0 ? lines.back().end : 0);
                b->closed = closed;
                if (!inner.empty()) {
                    parseBlocks(inner, innerStart, depth + 1, ctx, b->children);
                }
                emit(std::move(b));
                continue;
            }
        }

        // 6. 引用块（>）
        {
            std::wstring_view bqRest;
            if (matchBlockquote(line, &bqRest)) {
                auto b = std::make_shared<MdBlock>();
                b->kind = MdBlock::Kind::Blockquote;
                b->sourceStart = baseOffset + lines[i].start;
                const size_t innerBase = baseOffset + lines[i].start;
                std::wstring inner;
                while (i < n) {
                    std::wstring_view r;
                    if (matchBlockquote(lines[i].text, &r)) {
                        if (!inner.empty()) inner.push_back(L'\n');
                        inner.append(r.begin(), r.end());
                        b->sourceEnd = baseOffset + lines[i].end;
                        ++i;
                    } else {
                        break;
                    }
                }
                b->closed = (i < n);
                parseBlocks(inner, innerBase, depth + 1, ctx, b->children);
                emit(std::move(b));
                continue;
            }
        }

        // 7. 有序 / 无序列表（含嵌套与 GFM 任务列表）
        {
            ListMarker first;
            if (matchListMarker(line, &first)) {
                auto list = std::make_shared<MdBlock>();
                list->kind = MdBlock::Kind::List;
                list->ordered = first.ordered;
                list->listStart = first.startNum;
                list->sourceStart = baseOffset + lines[i].start;

                while (i < n) {
                    ListMarker cur;
                    if (!matchListMarker(lines[i].text, &cur) || cur.ordered != first.ordered ||
                        (!first.ordered && cur.bullet != first.bullet) ||
                        cur.markerIndent > first.markerIndent + 3) {
                        break;
                    }

                    auto item = std::make_shared<MdBlock>();
                    item->kind = MdBlock::Kind::ListItem;
                    item->ordered = cur.ordered;
                    item->sourceStart = baseOffset + lines[i].start;
                    const size_t itemContentBase = baseOffset + lines[i].start + cur.contentPos;

                    std::wstring_view firstText = lines[i].text.substr(cur.contentPos);
                    // GFM 任务列表前缀：[ ] / [x] / [X]
                    if (ctx.opt.enableGfm && firstText.size() >= 3 && firstText[0] == L'[' &&
                        (firstText[1] == L' ' || firstText[1] == L'x' || firstText[1] == L'X') &&
                        firstText[2] == L']' && (firstText.size() == 3 || firstText[3] == L' ' || firstText[3] == L'\t')) {
                        item->isTask = true;
                        item->taskChecked = (firstText[1] == L'x' || firstText[1] == L'X');
                        firstText = trimSpaces(firstText.substr(3));
                    }

                    std::wstring itemBody(firstText.begin(), firstText.end());
                    item->sourceEnd = baseOffset + lines[i].end;
                    ++i;

                    // 收集属于当前列表项的缩进续行与嵌套子块
                    while (i < n) {
                        if (isBlankLine(lines[i].text)) {
                            // 看下一条非空行是否仍缩进在当前项下
                            size_t peek = i + 1;
                            while (peek < n && isBlankLine(lines[peek].text)) ++peek;
                            if (peek >= n) break;
                            size_t pCols = 0;
                            countLeadingSpaces(lines[peek].text, &pCols);
                            if (pCols >= cur.contentIndent) {
                                itemBody.push_back(L'\n');
                                ++i;
                                continue;
                            }
                            break;
                        }
                        size_t lCols = 0;
                        countLeadingSpaces(lines[i].text, &lCols);
                        if (lCols >= cur.contentIndent) {
                            itemBody.push_back(L'\n');
                            const std::wstring_view stripped = stripIndentCols(lines[i].text, cur.contentIndent);
                            itemBody.append(stripped.begin(), stripped.end());
                            item->sourceEnd = baseOffset + lines[i].end;
                            ++i;
                            continue;
                        }
                        // 同级新列表项或其他块打断
                        ListMarker nextLm;
                        if (matchListMarker(lines[i].text, &nextLm) || isBlockInterrupt(lines, i, ctx.opt)) {
                            break;
                        }
                        // 惰性续行（紧跟当前项的普通文本）
                        itemBody.push_back(L'\n');
                        itemBody.append(lines[i].text.begin(), lines[i].text.end());
                        item->sourceEnd = baseOffset + lines[i].end;
                        ++i;
                    }

                    // 判断列表项是否仅含简单单段文本，避免额外包裹层
                    std::vector<std::shared_ptr<const MdBlock>> itemBlocks;
                    parseBlocks(itemBody, itemContentBase, depth + 1, ctx, itemBlocks);
                    if (itemBlocks.size() == 1 && itemBlocks[0]->kind == MdBlock::Kind::Paragraph) {
                        item->inlines = itemBlocks[0]->inlines;
                    } else if (!itemBlocks.empty() && itemBlocks[0]->kind == MdBlock::Kind::Paragraph) {
                        item->inlines = itemBlocks[0]->inlines;
                        for (size_t k = 1; k < itemBlocks.size(); ++k) item->children.push_back(itemBlocks[k]);
                    } else {
                        item->children = std::move(itemBlocks);
                    }
                    item->closed = (i < n);
                    item->stableId = ctx.nextStableId++;
                    item->contentHash = computeBlockHash(*item);
                    list->sourceEnd = item->sourceEnd;
                    list->children.push_back(std::move(item));

                    // 允许项间单个空行（松散列表）
                    if (i < n && isBlankLine(lines[i].text)) {
                        size_t peek = i + 1;
                        while (peek < n && isBlankLine(lines[peek].text)) ++peek;
                        ListMarker nextLm;
                        if (peek < n && matchListMarker(lines[peek].text, &nextLm) &&
                            nextLm.ordered == first.ordered &&
                            (first.ordered || nextLm.bullet == first.bullet) &&
                            nextLm.markerIndent <= first.markerIndent + 3) {
                            i = peek;
                        } else {
                            break;
                        }
                    }
                }
                list->closed = (i < n);
                emit(std::move(list));
                continue;
            }
        }

        // 8. GFM 表格（header + delimiter row）
        if (ctx.opt.enableGfm && i + 1 < n && line.find(L'|') != std::wstring_view::npos) {
            std::vector<MdAlign> aligns;
            if (parseTableDelimiterRow(lines[i + 1].text, aligns)) {
                auto headerCells = splitTableCells(line);
                if (headerCells.size() == aligns.size() || !aligns.empty()) {
                    const size_t colCount = std::min(aligns.size(), ctx.opt.maxTableCols);
                    aligns.resize(colCount);

                    auto tbl = std::make_shared<MdBlock>();
                    tbl->kind = MdBlock::Kind::Table;
                    tbl->sourceStart = baseOffset + lines[i].start;
                    tbl->tableAligns = std::move(aligns);
                    tbl->tableHeader.resize(colCount);
                    for (size_t c = 0; c < colCount; ++c) {
                        if (c < headerCells.size()) {
                            const std::wstring clean = unescapeTablePipe(headerCells[c].text);
                            parseInlines(clean, baseOffset + lines[i].start + headerCells[c].relOffset, ctx.opt,
                                         ctx.linkDefs, tbl->tableHeader[c]);
                        }
                    }
                    tbl->sourceEnd = baseOffset + lines[i + 1].end;
                    i += 2;

                    while (i < n && !isBlankLine(lines[i].text)) {
                        if (lines[i].text.find(L'|') == std::wstring_view::npos) break;
                        // 防止被后续标题/围栏/列表意外吸收
                        wchar_t fc = 0;
                        size_t fl = 0, fi = 0;
                        std::wstring_view fInfo;
                        if (matchFenceOpen(lines[i].text, &fc, &fl, &fInfo, &fi)) break;

                        const auto rowCells = splitTableCells(lines[i].text);
                        std::vector<std::vector<MdInline>> parsedRow(colCount);
                        for (size_t c = 0; c < colCount; ++c) {
                            if (c < rowCells.size()) {
                                const std::wstring clean = unescapeTablePipe(rowCells[c].text);
                                const bool tailAuto = ctx.opt.streamingAutoClose && (i + 1 == n) &&
                                                      (c + 1 == rowCells.size()) &&
                                                      (baseOffset + lines[i].end >= ctx.totalSourceLength);
                                parseInlines(clean, baseOffset + lines[i].start + rowCells[c].relOffset, ctx.opt,
                                             ctx.linkDefs, parsedRow[c], tailAuto);
                            }
                        }
                        tbl->tableRows.push_back(std::move(parsedRow));
                        tbl->sourceEnd = baseOffset + lines[i].end;
                        ++i;
                    }
                    tbl->closed = (i < n);
                    emit(std::move(tbl));
                    continue;
                }
            }
        }

        // 9. 普通段落（同时检测 Setext 标题下划线）
        {
            const size_t paraStartLine = i;
            const size_t paraStartOff = baseOffset + lines[i].start;
            std::wstring paraText;
            int setextLevel = 0;

            while (i < n) {
                if (i > paraStartLine) {
                    const int sLvl = matchSetextUnderline(lines[i].text);
                    if (sLvl > 0) {
                        setextLevel = sLvl;
                        ++i;
                        break;
                    }
                    if (isBlockInterrupt(lines, i, ctx.opt)) break;
                }
                if (!paraText.empty()) paraText.push_back(L'\n');
                paraText.append(trimSpaces(lines[i].text).begin(), trimSpaces(lines[i].text).end());
                ++i;
            }

            auto b = std::make_shared<MdBlock>();
            b->sourceStart = paraStartOff;
            b->sourceEnd = baseOffset + lines[i - 1].end;
            b->closed = (setextLevel > 0) || (i < n);
            if (setextLevel > 0) {
                b->kind = MdBlock::Kind::Heading;
                b->headingLevel = setextLevel;
            } else {
                b->kind = MdBlock::Kind::Paragraph;
            }
            const bool tailAuto = ctx.opt.streamingAutoClose && !b->closed && (b->sourceEnd >= ctx.totalSourceLength);
            parseInlines(paraText, paraStartOff, ctx.opt, ctx.linkDefs, b->inlines, tailAuto);
            emit(std::move(b));
        }
    }
}

}  // namespace el::markdown::detail
