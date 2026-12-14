// Markdown 编译总入口：全量编译、UTF-8 入口、安全 URL 过滤与 AI 流式顶层块增量编译。
#include "md_internal.h"
#include "utf.h"

#include <algorithm>

namespace el::markdown {
namespace {

using detail::BlockParseContext;
using detail::isAsciiSpace;
using detail::parseBlocks;
using detail::scanLinkDefinitions;
using detail::toLowerAscii;
using detail::trimAllSpace;

bool sameParseOptions(const ParseOptions& a, const ParseOptions& b) {
    return a.enableGfm == b.enableGfm && a.enableLatex == b.enableLatex &&
           a.enableBreaks == b.enableBreaks && a.allowHtml == b.allowHtml &&
           a.sanitize == b.sanitize && a.maxInputBytes == b.maxInputBytes &&
           a.maxBlocks == b.maxBlocks && a.maxNestingDepth == b.maxNestingDepth &&
           a.maxTableCols == b.maxTableCols && a.parseFrontmatter == b.parseFrontmatter &&
           a.streamingAutoClose == b.streamingAutoClose;
}

constexpr size_t kMaxFrontmatterChars = 8192u;

// 单遍轻量 YAML Frontmatter 剥离：限定前 8KB 且逐行校验键值映射，非合法映射行常数步退出
void extractFrontmatter(std::wstring_view src, CompiledDocument& doc) {
    if (src.size() < 4) return;
    size_t pos = (src[0] == 0xFEFF) ? 1u : 0u;
    const size_t nl = src.find(L'\n', pos);
    if (nl == std::wstring_view::npos) return;
    std::wstring_view firstLine = src.substr(pos, nl - pos);
    if (!firstLine.empty() && firstLine.back() == L'\r') firstLine.remove_suffix(1);
    if (trimAllSpace(firstLine) != L"---") return;

    const size_t bodyStart = nl + 1;
    const size_t scanLimit = std::min(src.size(), bodyStart + kMaxFrontmatterChars);
    std::vector<std::pair<std::wstring, std::wstring>> fields;
    size_t cur = bodyStart;

    while (cur < scanLimit) {
        const size_t end = src.find(L'\n', cur);
        const size_t lineEnd = (end == std::wstring_view::npos) ? src.size() : end;
        if (lineEnd - bodyStart > kMaxFrontmatterChars) return;
        std::wstring_view line = src.substr(cur, lineEnd - cur);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const std::wstring_view t = trimAllSpace(line);

        if (t == L"---" || t == L"...") {
            if (fields.empty()) return;
            doc.frontmatterFields = std::move(fields);
            doc.frontmatterRaw.assign(src.substr(bodyStart, cur - bodyStart));
            doc.bodyOffset = (end == std::wstring_view::npos) ? src.size() : (end + 1);
            return;
        }
        if (t.empty()) {
            // 紧接 "---" 后的空行代表标准分隔线 <hr>，直接退出
            if (fields.empty()) return;
        } else if (t[0] != L'#') {
            if ((line[0] == L' ' || line[0] == L'\t') && !fields.empty()) {
                if (!fields.back().second.empty()) fields.back().second += L"\n";
                fields.back().second += std::wstring(t);
            } else {
                const size_t colon = t.find(L':');
                if (colon == std::wstring_view::npos || colon == 0) return;
                std::wstring key(trimAllSpace(t.substr(0, colon)));
                if (key.empty()) return;
                std::wstring val(trimAllSpace(t.substr(colon + 1)));
                if (val.size() >= 2 && ((val.front() == L'"' && val.back() == L'"') ||
                                        (val.front() == L'\'' && val.back() == L'\''))) {
                    val = val.substr(1, val.size() - 2);
                }
                fields.emplace_back(std::move(key), std::move(val));
            }
        }
        if (end == std::wstring_view::npos) break;
        cur = end + 1;
    }
}

bool startsWithFrontmatterFence(std::wstring_view src) {
    if (src.size() < 3) return false;
    size_t pos = (src[0] == 0xFEFF) ? 1u : 0u;
    if (pos >= src.size()) return false;
    const size_t nl = src.find(L'\n', pos);
    std::wstring_view firstLine = (nl == std::wstring_view::npos) ? src.substr(pos) : src.substr(pos, nl - pos);
    if (!firstLine.empty() && firstLine.back() == L'\r') firstLine.remove_suffix(1);
    return trimAllSpace(firstLine) == L"---";
}

// 检查从 pos 开始的下一行（须完全落在 limit 之前）是否为空行，用于确认前序块已与后续内容完全语法隔离
bool hasBlankLineAfter(std::wstring_view src, size_t pos, size_t limit) {
    if (pos >= limit) return false;
    size_t i = pos;
    while (i < limit && (src[i] == L' ' || src[i] == L'\t' || src[i] == L'\r')) ++i;
    return i < limit && src[i] == L'\n';
}

// 判断前序顶层块是否已在语法上完全隔离，不会再被后续流式行吸收或变形
bool isBlockFreezeIsolated(const std::vector<std::shared_ptr<const MdBlock>>& blocks, size_t idx,
                           std::wstring_view bounded, size_t commonLen) {
    const auto& blk = *blocks[idx];
    switch (blk.kind) {
        case MdBlock::Kind::CodeBlock:
        case MdBlock::Kind::MathBlock:
        case MdBlock::Kind::ThematicBreak:
        case MdBlock::Kind::Details:
        case MdBlock::Kind::Heading:
            // 自闭合或单行结束即定型，不会被后续行合并
            return true;
        case MdBlock::Kind::Paragraph:
        case MdBlock::Kind::Table:
        case MdBlock::Kind::Blockquote: {
            // 需紧跟空行，或下一块已是明确不可合并的定界块（防止表格行/引用续行/Setext 标题撕裂）
            if (hasBlankLineAfter(bounded, blk.sourceEnd, commonLen)) return true;
            if (idx + 1 < blocks.size()) {
                const auto nk = blocks[idx + 1]->kind;
                return nk == MdBlock::Kind::Heading || nk == MdBlock::Kind::CodeBlock ||
                       nk == MdBlock::Kind::MathBlock || nk == MdBlock::Kind::ThematicBreak ||
                       nk == MdBlock::Kind::Details;
            }
            return false;
        }
        case MdBlock::Kind::List: {
            // 松散列表允许项间空行，仅当后继已有非段落/非列表的明确隔离块，或距末尾已间隔完整块时才冻结
            if (idx + 2 < blocks.size()) return true;
            if (idx + 1 < blocks.size()) {
                const auto nk = blocks[idx + 1]->kind;
                return nk != MdBlock::Kind::Paragraph && nk != MdBlock::Kind::List;
            }
            return false;
        }
        default:
            return false;
    }
}

size_t countAllBlocks(const std::vector<std::shared_ptr<const MdBlock>>& list) {
    size_t n = list.size();
    for (const auto& b : list) {
        n += countAllBlocks(b->children);
    }
    return n;
}

}  // namespace

bool isLineSuffixAfterColon(std::wstring_view tail) {
    if (tail.empty()) return false;
    size_t i = 0;
    while (i < tail.size() && detail::isAsciiDigit(tail[i])) ++i;
    if (i == 0) return false;
    if (i == tail.size()) return true;
    if (tail[i] != L':' && tail[i] != L'-') return false;
    ++i;
    const size_t secondStart = i;
    while (i < tail.size() && detail::isAsciiDigit(tail[i])) ++i;
    return i > secondStart && i == tail.size();
}

bool isSafeUrl(std::wstring_view url) {
    const std::wstring_view trimmed = trimAllSpace(url);
    if (trimmed.empty()) return false;
    // 站内锚点 / 相对路径 / Windows 盘符路径（如 C:\... 或 images/foo.png）
    if (trimmed[0] == L'#' || trimmed[0] == L'/' || trimmed[0] == L'.') return true;
    if (trimmed.size() >= 2 && detail::isAsciiAlpha(trimmed[0]) && trimmed[1] == L':') {
        if (trimmed.size() >= 3 && (trimmed[2] == L'\\' || trimmed[2] == L'/')) return true;
    }

    const size_t colon = trimmed.find(L':');
    if (colon == std::wstring_view::npos) return true;  // 无 scheme，相对路径

    // 在首个 ':' 之前如果已经出现 '/' / '\' / '?' / '#'，说明 ':' 属于路径段而非协议
    for (size_t i = 0; i < colon; ++i) {
        if (trimmed[i] == L'/' || trimmed[i] == L'\\' || trimmed[i] == L'?' || trimmed[i] == L'#') return true;
    }

    // 形如 main.cpp:42 / main.cpp:42:5 / main.cpp:42-50 的本地文件行号后缀
    if (colon > 0 && isLineSuffixAfterColon(trimmed.substr(colon + 1))) {
        return true;
    }

    const std::wstring scheme = toLowerAscii(trimmed.substr(0, colon));
    return scheme == L"http" || scheme == L"https" || scheme == L"mailto" || scheme == L"tel" || scheme == L"file";
}

CompiledDocument compileMarkdown(std::wstring_view markdown, const ParseOptions& opt) {
    CompiledDocument doc;
    doc.options = opt;

    std::wstring_view bounded = markdown;
    if (bounded.size() > opt.maxInputBytes) {
        bounded = bounded.substr(0, opt.maxInputBytes);
        doc.truncated = true;
    }
    doc.sourceLength = bounded.size();
    if (opt.parseFrontmatter) {
        extractFrontmatter(bounded, doc);
    }
    const std::wstring_view body = bounded.substr(doc.bodyOffset);

    scanLinkDefinitions(body, doc.linkDefs);

    BlockParseContext ctx{
        .opt = opt,
        .linkDefs = doc.linkDefs,
        .baseOffset = doc.bodyOffset,
        .totalSourceLength = doc.sourceLength,
        .blockCount = 0,
        .nextStableId = 1,
        .truncated = doc.truncated,
    };
    parseBlocks(body, doc.bodyOffset, 0, ctx, doc.blocks);
    doc.truncated = ctx.truncated;
    doc.totalBlocks = countAllBlocks(doc.blocks);
    return doc;
}

CompiledDocument compileMarkdownUtf8(std::string_view markdownUtf8, const ParseOptions& opt) {
    const std::wstring wide = el::detail::utf8ToWide(markdownUtf8);
    return compileMarkdown(wide, opt);
}

CompiledDocument compileMarkdownIncremental(const CompiledDocument& prev, std::wstring_view prevMarkdown,
                                            std::wstring_view markdown, const ParseOptions& opt,
                                            size_t knownCommonPrefix) {
    // 选项变更或前次为空 → 直接全量编译
    if (prev.blocks.empty() || !sameParseOptions(prev.options, opt) || prevMarkdown.empty()) {
        return compileMarkdown(markdown, opt);
    }

    std::wstring_view bounded = markdown;
    bool truncated = false;
    if (bounded.size() > opt.maxInputBytes) {
        bounded = bounded.substr(0, opt.maxInputBytes);
        truncated = true;
    }

    // 计算与上次原文的真实公共前缀长度（调用方已验证尾部追加时直接复用，避免 O(N) 重复扫描）
    const size_t minLen = std::min(prevMarkdown.size(), bounded.size());
    size_t commonLen = 0;
    if (knownCommonPrefix != std::wstring_view::npos && knownCommonPrefix <= minLen) {
        commonLen = knownCommonPrefix;
    } else {
        while (commonLen < minLen && prevMarkdown[commonLen] == bounded[commonLen]) {
            ++commonLen;
        }
    }
    if (commonLen == 0 || commonLen < prev.bodyOffset) {
        return compileMarkdown(bounded, opt);
    }

    // 流式首段正在接收 "--- ... ---" YAML Frontmatter：一旦闭合围栏抵达则立即切换全量提取元数据
    if (opt.parseFrontmatter && prev.bodyOffset == 0 && commonLen < kMaxFrontmatterChars &&
        startsWithFrontmatterFence(bounded)) {
        CompiledDocument fmProbe;
        extractFrontmatter(bounded, fmProbe);
        if (fmProbe.bodyOffset > 0) {
            return compileMarkdown(bounded, opt);
        }
    }

    // 保留所有已闭合、末尾换行且在语法上已完全隔离的前序顶层块（留出至少 1 个块作边界缓冲）
    size_t freezeCount = 0;
    size_t resumeOffset = 0;
    uint64_t nextStableId = 1;

    if (prev.blocks.size() >= 2) {
        const size_t candidateMax = prev.blocks.size() - 1;
        for (size_t i = 0; i < candidateMax; ++i) {
            const auto& blk = prev.blocks[i];
            if (!blk->closed || blk->sourceEnd > commonLen) {
                break;
            }
            if (blk->sourceEnd > 0 && bounded[blk->sourceEnd - 1] != L'\n') {
                break;
            }
            if (!isBlockFreezeIsolated(prev.blocks, i, bounded, commonLen)) {
                break;
            }
            freezeCount = i + 1;
            resumeOffset = blk->sourceEnd;
            nextStableId = std::max(nextStableId, blk->stableId + 1);
            std::function<void(const MdBlock&)> advanceId = [&](const MdBlock& node) {
                if (node.stableId >= nextStableId) nextStableId = node.stableId + 1;
                for (const auto& ch : node.children) advanceId(*ch);
            };
            advanceId(*blk);
        }
    }

    if (freezeCount == 0 || resumeOffset == 0 || resumeOffset < prev.bodyOffset) {
        return compileMarkdown(bounded, opt);
    }

    CompiledDocument doc;
    doc.options = opt;
    doc.sourceLength = bounded.size();
    doc.linkDefs = prev.linkDefs;
    doc.reusedBlocks = freezeCount;
    doc.truncated = truncated;
    doc.frontmatterFields = prev.frontmatterFields;
    doc.frontmatterRaw = prev.frontmatterRaw;
    doc.bodyOffset = prev.bodyOffset;

    // 扫描增量尾部可能新增或仍在流式补全的引用链接定义；一旦定义新增或 URL/title 变化，全量重编回填前序段落
    const std::wstring_view tail = bounded.substr(resumeOffset);
    std::unordered_map<std::wstring, MdLinkDef> tailDefs;
    scanLinkDefinitions(tail, tailDefs);
    for (const auto& [k, def] : tailDefs) {
        auto it = prev.linkDefs.find(k);
        if (it == prev.linkDefs.end() || it->second.url != def.url || it->second.title != def.title) {
            return compileMarkdown(bounded, opt);
        }
    }

    doc.blocks.reserve(freezeCount + 8);
    for (size_t i = 0; i < freezeCount; ++i) {
        doc.blocks.push_back(prev.blocks[i]);
    }

    BlockParseContext ctx{
        .opt = opt,
        .linkDefs = doc.linkDefs,
        .baseOffset = resumeOffset,
        .totalSourceLength = doc.sourceLength,
        .blockCount = freezeCount,
        .nextStableId = nextStableId,
        .truncated = truncated,
    };
    parseBlocks(tail, resumeOffset, 0, ctx, doc.blocks);
    doc.truncated = ctx.truncated;
    doc.totalBlocks = countAllBlocks(doc.blocks);
    return doc;
}

}  // namespace el::markdown
