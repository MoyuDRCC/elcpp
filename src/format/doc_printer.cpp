// Wadler-Lindig 线性时间最优折行 Doc IR 打印引擎与中心格式化注册表。
#include "el/format/doc.h"
#include "el/format/formatter.h"
#include "format_internal.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace el::format {

DocArena::DocArena(size_t reserveBytes) {
    if (reserveBytes > 0) {
        nodes_.reserve(std::max<size_t>(64, reserveBytes / 4));
        childPool_.reserve(std::max<size_t>(64, reserveBytes / 4));
        textPool_.reserve(reserveBytes);
    }
}

DocId DocArena::text(std::string_view s) {
    DocNode n;
    n.kind = DocKind::Text;
    n.start = static_cast<uint32_t>(textPool_.size());
    n.value = static_cast<int32_t>(s.size());
    textPool_.append(s);
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::concat(std::initializer_list<DocId> items) {
    DocNode n;
    n.kind = DocKind::Concat;
    n.start = static_cast<uint32_t>(childPool_.size());
    for (DocId id : items) {
        if (id != kInvalidDoc) {
            childPool_.push_back(id);
            ++n.count;
        }
    }
    if (n.count == 0) return text("");
    if (n.count == 1) return childPool_[n.start];
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::concatVec(const std::vector<DocId>& items) {
    DocNode n;
    n.kind = DocKind::Concat;
    n.start = static_cast<uint32_t>(childPool_.size());
    for (DocId id : items) {
        if (id != kInvalidDoc) {
            childPool_.push_back(id);
            ++n.count;
        }
    }
    if (n.count == 0) return text("");
    if (n.count == 1) return childPool_[n.start];
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::indent(DocId child) {
    if (child == kInvalidDoc) return text("");
    DocNode n;
    n.kind = DocKind::Indent;
    n.childA = child;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::dedent(DocId child) {
    if (child == kInvalidDoc) return text("");
    DocNode n;
    n.kind = DocKind::Dedent;
    n.childA = child;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::align(int spaces, DocId child) {
    if (child == kInvalidDoc) return text("");
    DocNode n;
    n.kind = DocKind::Align;
    n.value = spaces;
    n.childA = child;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::group(DocId child, bool shouldBreak) {
    if (child == kInvalidDoc) return text("");
    DocNode n;
    n.kind = DocKind::Group;
    n.flag = shouldBreak;
    n.childA = child;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::fill(const std::vector<DocId>& parts) {
    DocNode n;
    n.kind = DocKind::Fill;
    n.start = static_cast<uint32_t>(childPool_.size());
    for (DocId id : parts) {
        if (id != kInvalidDoc) {
            childPool_.push_back(id);
            ++n.count;
        }
    }
    if (n.count == 0) return text("");
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::ifBreak(DocId breakDoc, DocId flatDoc) {
    DocNode n;
    n.kind = DocKind::IfBreak;
    n.childA = breakDoc;
    n.childB = flatDoc;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

DocId DocArena::line() {
    if (lineId_ == kInvalidDoc) {
        DocNode n;
        n.kind = DocKind::Line;
        lineId_ = static_cast<DocId>(nodes_.size());
        nodes_.push_back(n);
    }
    return lineId_;
}

DocId DocArena::softline() {
    if (softlineId_ == kInvalidDoc) {
        DocNode n;
        n.kind = DocKind::SoftLine;
        softlineId_ = static_cast<DocId>(nodes_.size());
        nodes_.push_back(n);
    }
    return softlineId_;
}

DocId DocArena::hardline() {
    if (hardlineId_ == kInvalidDoc) {
        DocNode n;
        n.kind = DocKind::HardLine;
        hardlineId_ = static_cast<DocId>(nodes_.size());
        nodes_.push_back(n);
    }
    return hardlineId_;
}

DocId DocArena::lineSuffix(DocId child) {
    if (child == kInvalidDoc) return text("");
    DocNode n;
    n.kind = DocKind::LineSuffix;
    n.childA = child;
    const DocId id = static_cast<DocId>(nodes_.size());
    nodes_.push_back(n);
    return id;
}

namespace {

enum class Mode : uint8_t { Flat = 0, Break };

struct PrintCmd {
    int indentCols = 0;
    int alignSpaces = 0;
    Mode mode = Mode::Break;
    DocId doc = kInvalidDoc;
    int fillNextIdx = -1;
};

// 前瞻判定以 Flat 展开当前指令序列是否能在 widthBudget 内落完（遇到 HardLine 判为不适合单行）
bool fitsLine(const DocArena& arena, DocId doc, int startIndent, int startAlign, Mode startMode,
              int remainingCols, std::vector<PrintCmd>& scratch,
              const std::vector<PrintCmd>& outerStack) {
    scratch.clear();
    scratch.push_back(PrintCmd{ startIndent, startAlign, startMode, doc, -1 });
    const auto& nodes = arena.nodes();
    const auto& pool = arena.childPool();
    int outerIdx = static_cast<int>(outerStack.size()) - 1;

    while (remainingCols >= 0) {
        PrintCmd cmd;
        if (!scratch.empty()) {
            cmd = scratch.back();
            scratch.pop_back();
        } else if (outerIdx >= 0) {
            cmd = outerStack[static_cast<size_t>(outerIdx--)];
        } else {
            return true;
        }
        if (cmd.doc == kInvalidDoc || cmd.doc >= nodes.size()) continue;
        const DocNode& n = nodes[cmd.doc];

        switch (n.kind) {
            case DocKind::Text: {
                const std::string_view s = arena.textSlice(n);
                const size_t nl = s.find('\n');
                if (nl != std::string_view::npos) {
                    if (cmd.mode == Mode::Flat) return false;
                    remainingCols -= detail::utf8DisplayWidth(s.substr(0, nl));
                    return remainingCols >= 0;
                }
                remainingCols -= detail::utf8DisplayWidth(s);
                break;
            }
            case DocKind::Concat:
            case DocKind::Fill: {
                const uint32_t start = cmd.fillNextIdx > 0 ? static_cast<uint32_t>(cmd.fillNextIdx) : 0u;
                for (uint32_t i = n.count; i > start; --i) {
                    scratch.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, pool[n.start + i - 1], -1 });
                }
                break;
            }
            case DocKind::Indent:
                scratch.push_back(PrintCmd{ cmd.indentCols + 1, cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::Dedent:
                scratch.push_back(PrintCmd{ std::max(0, cmd.indentCols - 1), cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::Align:
                scratch.push_back(PrintCmd{ cmd.indentCols, std::max(0, cmd.alignSpaces + n.value), cmd.mode, n.childA, -1 });
                break;
            case DocKind::Group:
                if (n.flag) return false;
                scratch.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::IfBreak:
                scratch.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode,
                                            cmd.mode == Mode::Break ? n.childA : n.childB, -1 });
                break;
            case DocKind::Line:
                if (cmd.mode == Mode::Flat) --remainingCols;
                else return true;
                break;
            case DocKind::SoftLine:
                if (cmd.mode == Mode::Break) return true;
                break;
            case DocKind::HardLine:
                if (cmd.mode == Mode::Flat) return false;
                return true;
            case DocKind::LineSuffix:
                break;
        }
    }
    return false;
}

void trimTrailingHorizontalWs(std::string& out) {
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
}

void appendIndentStr(std::string& out, int indentUnits, int extraAlignSpaces, int tabWidth, bool useTabs) {
    if (useTabs) {
        if (indentUnits > 0) out.append(static_cast<size_t>(indentUnits), '\t');
        if (extraAlignSpaces > 0) out.append(static_cast<size_t>(extraAlignSpaces), ' ');
    } else {
        const int total = indentUnits * std::max(1, tabWidth) + extraAlignSpaces;
        if (total > 0) out.append(static_cast<size_t>(total), ' ');
    }
}

bool detectSourceCrlf(std::string_view src) {
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == '\n') return i > 0 && src[i - 1] == '\r';
    }
    return false;
}

}  // namespace

std::string printDoc(const DocArena& arena, DocId root, const FormatOptions& opts,
                     std::string_view sourceForAutoEol) {
    if (root == kInvalidDoc || arena.nodes().empty()) return {};

    const int tabW = std::max(1, opts.tabWidth);
    const int printW = std::max(20, opts.printWidth);
    const auto& nodes = arena.nodes();
    const auto& pool = arena.childPool();

    std::string out;
    out.reserve(nodes.size() * 4);
    int pos = 0;
    std::vector<PrintCmd> stack;
    std::vector<PrintCmd> fitScratch;
    std::vector<PrintCmd> suffixes;

    stack.push_back(PrintCmd{ 0, 0, Mode::Break, root, -1 });

    auto emitNewline = [&](int indentCols, int alignSpaces) {
        trimTrailingHorizontalWs(out);
        out.push_back('\n');
        appendIndentStr(out, indentCols, alignSpaces, tabW, opts.useTabs);
        pos = indentCols * tabW + alignSpaces;
    };

    while (!stack.empty() || !suffixes.empty()) {
        if (stack.empty()) {
            for (auto it = suffixes.rbegin(); it != suffixes.rend(); ++it) stack.push_back(*it);
            suffixes.clear();
            continue;
        }
        const PrintCmd cmd = stack.back();
        stack.pop_back();
        if (cmd.doc == kInvalidDoc || cmd.doc >= nodes.size()) continue;
        const DocNode& n = nodes[cmd.doc];

        switch (n.kind) {
            case DocKind::Text: {
                const std::string_view s = arena.textSlice(n);
                out.append(s);
                const size_t lastNl = s.rfind('\n');
                if (lastNl == std::string_view::npos) pos += detail::utf8DisplayWidth(s);
                else pos = detail::utf8DisplayWidth(s.substr(lastNl + 1));
                break;
            }
            case DocKind::Concat: {
                for (uint32_t i = n.count; i > 0; --i) {
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, pool[n.start + i - 1], -1 });
                }
                break;
            }
            case DocKind::Fill: {
                if (n.count == 0) break;
                if (cmd.fillNextIdx < 0) {
                    if (n.count > 1) {
                        stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, cmd.doc, 1 });
                    }
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, Mode::Flat, pool[n.start], -1 });
                    break;
                }
                const uint32_t sepIdx = static_cast<uint32_t>(cmd.fillNextIdx);
                if (sepIdx >= n.count) break;
                const DocId sepDoc = pool[n.start + sepIdx];
                const bool hasNext = (sepIdx + 1 < n.count);
                if (sepIdx + 2 < n.count) {
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, cmd.doc,
                                              static_cast<int>(sepIdx + 2) });
                }
                Mode sepMode = Mode::Break;
                if (hasNext) {
                    const DocId nextContent = pool[n.start + sepIdx + 1];
                    const std::vector<PrintCmd> tail{
                        PrintCmd{ cmd.indentCols, cmd.alignSpaces, Mode::Flat, nextContent, -1 }
                    };
                    if (fitsLine(arena, sepDoc, cmd.indentCols, cmd.alignSpaces, Mode::Flat,
                                 printW - pos, fitScratch, tail)) {
                        sepMode = Mode::Flat;
                    }
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, sepMode, nextContent, -1 });
                }
                stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, sepMode, sepDoc, -1 });
                break;
            }
            case DocKind::Indent:
                stack.push_back(PrintCmd{ cmd.indentCols + 1, cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::Dedent:
                stack.push_back(PrintCmd{ std::max(0, cmd.indentCols - 1), cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::Align:
                stack.push_back(PrintCmd{ cmd.indentCols, std::max(0, cmd.alignSpaces + n.value), cmd.mode, n.childA, -1 });
                break;
            case DocKind::Group: {
                const bool mustBreak = n.flag;
                if (!mustBreak &&
                    fitsLine(arena, n.childA, cmd.indentCols, cmd.alignSpaces, Mode::Flat,
                             printW - pos, fitScratch, stack)) {
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, Mode::Flat, n.childA, -1 });
                } else {
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, Mode::Break, n.childA, -1 });
                }
                break;
            }
            case DocKind::IfBreak:
                stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode,
                                          cmd.mode == Mode::Break ? n.childA : n.childB, -1 });
                break;
            case DocKind::LineSuffix:
                suffixes.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, cmd.mode, n.childA, -1 });
                break;
            case DocKind::Line:
                if (cmd.mode == Mode::Flat) {
                    out.push_back(' ');
                    ++pos;
                    break;
                }
                [[fallthrough]];
            case DocKind::SoftLine:
                if (cmd.mode == Mode::Flat) break;
                [[fallthrough]];
            case DocKind::HardLine:
                if (!suffixes.empty()) {
                    // 先排空行尾附注再换行，避免行尾注释错位到下一行
                    stack.push_back(PrintCmd{ cmd.indentCols, cmd.alignSpaces, Mode::Break, cmd.doc, -1 });
                    for (auto it = suffixes.rbegin(); it != suffixes.rend(); ++it) stack.push_back(*it);
                    suffixes.clear();
                } else {
                    emitNewline(cmd.indentCols, cmd.alignSpaces);
                }
                break;
        }
    }

    const bool useCrlf = (opts.endOfLine == EndOfLine::CRLF) ||
                         (opts.endOfLine == EndOfLine::Auto && detectSourceCrlf(sourceForAutoEol));
    if (!useCrlf) return out;

    std::string crlf;
    crlf.reserve(out.size() + out.size() / 16 + 8);
    for (char c : out) {
        if (c == '\n') crlf.push_back('\r');
        crlf.push_back(c);
    }
    return crlf;
}

namespace {

std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}

std::unordered_map<std::string, FormatterFn>& customRegistry() {
    static std::unordered_map<std::string, FormatterFn> reg;
    return reg;
}

bool isBuiltinLanguage(std::string_view lowerLang) {
    return lowerLang == "json" || lowerLang == "jsonc" || lowerLang == "xml" ||
           lowerLang == "sql" || lowerLang == "mysql" || lowerLang == "postgres" ||
           lowerLang == "postgresql" || lowerLang == "oracle" || lowerLang == "css" ||
           lowerLang == "scss" || lowerLang == "html" || lowerLang == "vue" ||
           lowerLang == "sfc" || lowerLang == "js" || lowerLang == "javascript" ||
           lowerLang == "ts" || lowerLang == "typescript" || lowerLang == "java";
}

}  // namespace

void RegisterFormatter(std::string_view language, FormatterFn fn) {
    if (language.empty()) return;
    std::lock_guard<std::mutex> lk(registryMutex());
    const std::string key = detail::toLowerAscii(language);
    if (!fn) customRegistry().erase(key);
    else customRegistry()[key] = std::move(fn);
}

bool HasFormatter(std::string_view language) {
    if (language.empty()) return false;
    const std::string key = detail::toLowerAscii(language);
    {
        std::lock_guard<std::mutex> lk(registryMutex());
        if (customRegistry().find(key) != customRegistry().end()) return true;
    }
    return isBuiltinLanguage(key);
}

FormatResult formatDocument(std::string_view language, std::string_view text, const FormatOptions& opts) {
    const std::string key = detail::toLowerAscii(language);
    FormatterFn customFn;
    {
        std::lock_guard<std::mutex> lk(registryMutex());
        auto it = customRegistry().find(key);
        if (it != customRegistry().end()) customFn = it->second;
    }
    if (customFn) return customFn(text, opts);

    if (key == "json") return detail::formatJson(text, opts, false);
    if (key == "jsonc") return detail::formatJson(text, opts, true);
    if (key == "xml") return detail::formatXml(text, opts);
    if (key == "sql" || key == "mysql" || key == "postgres" || key == "postgresql" || key == "oracle") {
        FormatOptions sqlOpts = opts;
        if (key == "mysql") sqlOpts.sql.dialect = SqlDialect::MySQL;
        else if (key == "oracle") sqlOpts.sql.dialect = SqlDialect::Oracle;
        else if (key == "postgres" || key == "postgresql") sqlOpts.sql.dialect = SqlDialect::PostgreSQL;
        return detail::formatSql(text, sqlOpts);
    }
    if (key == "css") return detail::formatCss(text, opts, false);
    if (key == "scss") return detail::formatCss(text, opts, true);
    if (key == "html") return detail::formatHtml(text, opts, false);
    if (key == "vue" || key == "sfc") return detail::formatHtml(text, opts, true);
    if (key == "js" || key == "javascript") return detail::formatJs(text, opts, false);
    if (key == "ts" || key == "typescript") return detail::formatJs(text, opts, true);
    if (key == "java") return detail::formatJava(text, opts);

    return { false, {}, 0, 0, "Unsupported language: " + std::string(language) };
}

}  // namespace el::format
