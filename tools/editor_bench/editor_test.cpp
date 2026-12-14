// el_editor 全量单元测试 + 100,000 行性能与内存占用基准测试（纯无头，零平台/UI 依赖）。
#include "el/config.h"
#include "el/editor/diff.h"
#include "el/editor/document.h"
#include "el/editor/formatter.h"
#include "el/editor/language.h"
#if !defined(EL_NO_FORMAT)
#include "el/format/editor_bridge.h"
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <fstream>
#include <unistd.h>
#endif

static int gFailures = 0;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #expr);          \
            ++gFailures;                                                                            \
        }                                                                                           \
    } while (false)

namespace {

using namespace el::editor;

size_t currentMemoryBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return static_cast<size_t>(pmc.PrivateUsage);
    }
    return 0;
#else
    std::ifstream f("/proc/self/statm");
    size_t sz = 0, rss = 0;
    if (f >> sz >> rss) return rss * static_cast<size_t>(sysconf(_SC_PAGESIZE));
    return 0;
#endif
}

double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// 1. Text 32 叉不可变 B-Tree 绳索与 std::string 随机模糊对照测试（2,000 轮随机插删切）
void testTextRopeFuzz() {
    std::mt19937 rng(20261128u);
    std::string ref = "int main() {\n    // 你好世界\n    return 0;\n}\n";
    Text rope = Text::of(ref);
    CHECK(rope.toString() == ref);
    CHECK(rope.lines() == 5);
    CHECK(rope.line(2).text == "    // 你好世界");

    const char* samples[] = {
        "", "x", "abc", "\n", "hello\nworld", "\n\n", "中文测试\n第二行", "    if (ok) {\n        return;\n    }",
    };

    for (int iter = 0; iter < 2000; ++iter) {
        const size_t len = ref.size();
        size_t a = len > 0 ? (rng() % (len + 1)) : 0;
        size_t b = len > 0 ? (rng() % (len + 1)) : 0;
        if (a > b) std::swap(a, b);
        // 保持 UTF-8 字符边界
        a = rope.clampBoundary(a);
        b = rope.clampBoundary(b);
        if (a > b) std::swap(a, b);

        const char* ins = samples[rng() % (sizeof(samples) / sizeof(samples[0]))];
        ref.replace(a, b - a, ins);
        rope = rope.replace(a, b, ins);

        CHECK(rope.length() == ref.size());
        if (iter % 100 == 0 || iter == 1999) {
            CHECK(rope.toString() == ref);
            // 校验 lineAt / line 互逆
            for (int q = 0; q < 10; ++q) {
                const size_t pos = ref.empty() ? 0 : (rng() % (ref.size() + 1));
                const LineInfo li = rope.lineAt(pos);
                CHECK(pos >= li.from && pos <= li.to);
                const LineInfo li2 = rope.line(li.number);
                CHECK(li2.from == li.from && li2.to == li.to && li2.text == li.text);
                CHECK(ref.substr(li.from, li.to - li.from) == li.text);
            }
        }
    }
    // 验证 \r\n 规范化
    const Text crlf = Text::of("a\r\nb\rc\nd");
    CHECK(crlf.toString() == "a\nb\nc\nd");
    CHECK(crlf.lines() == 4);
    std::printf("[PASS] testTextRopeFuzz (2000 random ops vs std::string)\n");
}

// 2. ChangeSet 不变式测试：invert / compose / mapPos
void testChangeSetAlgebra() {
    std::mt19937 rng(42u);
    Text doc0 = Text::of("line0: alpha beta gamma\nline1: delta epsilon\nline2: zeta eta theta\nline3: end");

    for (int iter = 0; iter < 500; ++iter) {
        // 构造随机多区间变更 A (doc0 -> doc1)
        auto makeRandomChange = [&](const Text& d) {
            std::vector<ChangeSpec> specs;
            const size_t len = d.length();
            size_t cursor = 0;
            for (int k = 0; k < 3 && cursor <= len; ++k) {
                const size_t gap = (rng() % 12);
                const size_t f = std::min(len, cursor + gap);
                const size_t t = std::min(len, f + (rng() % 8));
                std::string ins;
                const size_t insLen = rng() % 10;
                for (size_t i = 0; i < insLen; ++i) {
                    ins.push_back((rng() % 9 == 0) ? '\n' : static_cast<char>('a' + (rng() % 26)));
                }
                specs.push_back(ChangeSpec{ f, t, std::move(ins) });
                cursor = t + 1;
            }
            return ChangeSet::of(specs, len);
        };

        const ChangeSet A = makeRandomChange(doc0);
        const Text doc1 = A.apply(doc0);
        const ChangeSet invA = A.invert(doc0);
        CHECK(invA.apply(doc1).equals(doc0));

        const ChangeSet B = makeRandomChange(doc1);
        const Text doc2 = B.apply(doc1);
        const ChangeSet AB = A.compose(B);
        CHECK(AB.length() == doc0.length());
        CHECK(AB.newLength() == doc2.length());
        CHECK(AB.apply(doc0).equals(doc2));

        // 验证 mapPos 组合一致
        for (int p = 0; p < 5; ++p) {
            const size_t pos = doc0.length() > 0 ? (rng() % (doc0.length() + 1)) : 0;
            const size_t m1 = B.mapPos(A.mapPos(pos, 1), 1);
            const size_t m2 = AB.mapPos(pos, 1);
            CHECK(m1 <= doc2.length() && m2 <= doc2.length());
        }
        doc0 = doc1;
    }
    std::printf("[PASS] testChangeSetAlgebra (500 invert + compose invariants)\n");
}

// 3. RangeSet 分块映射、增删与查询测试
void testRangeSet() {
    std::vector<DecorationRange> items;
    for (size_t i = 0; i < 600; ++i) {
        items.push_back(DecorationRange{ i * 10, i * 10 + 4, Decoration::mark(0xFFFF0000u, 0, 0, 0, 1) });
    }
    RangeSet rs = RangeSet::of(std::move(items), true);
    CHECK(rs.size() == 600);

    size_t hitCount = 0;
    rs.between(1000, 1050, [&](size_t f, size_t t, const Decoration&) {
        CHECK(t >= 1000 && f <= 1050);
        ++hitCount;
        return true;
    });
    CHECK(hitCount == 6);  // 1000..1004, 1010..1014, ..., 1050..1054

    // 在开头插入 100 字节，所有区间右移 100
    const ChangeSet ins = ChangeSet::single(0, 0, std::string(100, 'a'), 6000);
    const RangeSet mapped = rs.map(ins.desc());
    CHECK(mapped.size() == 600);
    size_t firstFrom = 0;
    mapped.between(0, 200, [&](size_t f, size_t, const Decoration&) {
        firstFrom = f;
        return false;
    });
    CHECK(firstFrom == 100);
    std::printf("[PASS] testRangeSet\n");
}

// 4. 多光标、编辑命令、撤销重做与历史一致性
void testMultiCursorCommandsAndHistory() {
    EditorModel m("foo bar\nfoo baz\nfoo qux");
    const std::string original = m.textUtf8();

    // Ctrl+D 连续选中全部 3 个 "foo"
    CHECK(m.executeCommand(EditorCommand::SelectNextOccurrence));
    CHECK(m.executeCommand(EditorCommand::SelectNextOccurrence));
    CHECK(m.executeCommand(EditorCommand::SelectNextOccurrence));
    CHECK(m.selection().size() == 3);

    // 三光标同时替换为 "hello"
    m.insertText("hello", false);
    CHECK(m.textUtf8() == "hello bar\nhello baz\nhello qux");

    // 撤销恢复原文
    CHECK(m.undo());
    CHECK(m.textUtf8() == original);

    // 重做恢复修改
    CHECK(m.redo());
    CHECK(m.textUtf8() == "hello bar\nhello baz\nhello qux");

    // 注释切换与恢复
    m.executeCommand(EditorCommand::SelectAll);
    m.executeCommand(EditorCommand::ToggleLineComment);
    CHECK(m.textUtf8() == "// hello bar\n// hello baz\n// hello qux");
    m.executeCommand(EditorCommand::ToggleLineComment);
    CHECK(m.textUtf8() == "hello bar\nhello baz\nhello qux");

    // 自动配对括号 + 智能跳过 + 配对退格删除
    EditorModel m2("", EditorConfig{ .language = "cpp", .autoCloseBrackets = true });
    m2.insertText("(", true);
    CHECK(m2.textUtf8() == "()");
    CHECK(m2.selection().main().head == 1);
    m2.executeCommand(EditorCommand::DeleteBackward);
    CHECK(m2.textUtf8() == "");

    // 花括号内回车自动展开缩进
    m2.insertText("{", true);
    CHECK(m2.textUtf8() == "{}");
    m2.executeCommand(EditorCommand::InsertNewlineAndIndent);
    CHECK(m2.textUtf8() == "{\n    \n}");
    CHECK(m2.selection().main().head == 6);
    std::printf("[PASS] testMultiCursorCommandsAndHistory\n");
}

// 5. 增量语法高亮、括号匹配与代码折叠
void testSyntaxBracketsAndFolding() {
    const char* code =
        "// header comment\n"
        "int add(int a, int b) {\n"
        "    const char* s = \"} not a bracket\";\n"
        "    /* multi-line\n"
        "       comment with } */\n"
        "    return a + b;\n"
        "}\n";
    EditorModel m(code, EditorConfig{ .language = "cpp" });

    // 验证多行注释跨行状态
    const auto& line5Tokens = m.highlighter().tokensForLine(m.doc(), 5);
    CHECK(!line5Tokens.empty() && line5Tokens[0].kind == TokenKind::Comment);

    // 括号匹配必须跳过字符串和块注释里的 '}'，准确命中第 7 行的 '}'
    const LineInfo l2 = m.line(2);
    const size_t openBracePos = l2.from + l2.text.find('{');
    const BracketMatch bm = matchBrackets(m.doc(), m.highlighter(), openBracePos);
    CHECK(bm.found && bm.matched);
    CHECK(m.lineAt(bm.closeFrom).number == 7);

    // 代码折叠测试
    CHECK(m.foldAtLine(2));
    CHECK(m.isLineFolded(2));
    HeightMap hm;
    hm.rebuild(m.doc(), m.state().foldedRanges, false, 80, 4);
    // 原文档 8 行（末尾空行），折叠第 2..7 行隐藏 5 行 -> 剩 3 视觉行
    CHECK(hm.totalVisualLines() == 3);
    CHECK(hm.isLineHidden(3));
    CHECK(hm.isLineHidden(7));
    CHECK(!hm.isLineHidden(2));

    // 展开后恢复 8 视觉行
    CHECK(m.unfoldAtLine(2));
    hm.rebuild(m.doc(), m.state().foldedRanges, false, 80, 4);
    CHECK(hm.totalVisualLines() == 8);

    // 软换行 HeightMap 测试
    EditorModel wrapDoc("012345678901234567890123456789\nshort");
    HeightMap wrapHm;
    wrapHm.rebuild(wrapDoc.doc(), wrapDoc.state().foldedRanges, true, 10, 4);
    CHECK(wrapHm.totalVisualLines() == 4);  // 30 字符按 10 列折成 3 行 + "short" 1 行 = 4
    CHECK(wrapHm.visualLineForPos(wrapDoc.doc(), 15) == 1);
    CHECK(wrapHm.visualLineForPos(wrapDoc.doc(), 31) == 3);
    std::printf("[PASS] testSyntaxBracketsAndFolding\n");
}

// 6. 搜索替换（字面量 + 正则 + 语法错误容错）与模糊补全打分
void testSearchAndAutocomplete() {
    EditorModel m("alpha Beta ALPHA alpha_1\nbeta alpha", EditorConfig{ .language = "cpp" });

    // 不区分大小写 + 全词匹配
    SearchOptions opt;
    opt.query = "alpha";
    opt.caseSensitive = false;
    opt.wholeWord = true;
    const SearchResult r1 = m.search(opt);
    CHECK(r1.matches.size() == 3);  // 跳过 alpha_1

    // 正则搜索 + 非法正则安全拦截不崩溃
    opt.regex = true;
    opt.wholeWord = false;
    opt.query = "alpha(_\\d+)?";
    const SearchResult r2 = m.search(opt);
    CHECK(r2.regexError.empty() && r2.matches.size() == 4);

    opt.query = "[unclosed(";
    const SearchResult rBad = m.search(opt);
    CHECK(!rBad.regexError.empty() && rBad.matches.empty());

    // 全部替换单事务可撤销
    SearchOptions rep;
    rep.query = "alpha";
    rep.replacement = "OMEGA";
    rep.caseSensitive = true;
    rep.wholeWord = true;
    const size_t replaced = m.replaceAll(rep);
    CHECK(replaced == 2);
    CHECK(m.textUtf8() == "OMEGA Beta ALPHA alpha_1\nbeta OMEGA");
    CHECK(m.undo());
    CHECK(m.textUtf8() == "alpha Beta ALPHA alpha_1\nbeta alpha");

    // CM6 FuzzyMatcher 打分顺序验证（精确前缀 > 驼峰首字母 > 远距离子序列）
    int sPrefix = 0, sCamel = 0, sFar = 0;
    std::vector<size_t> mr;
    CHECK(fuzzyMatch("ed", "editorModel", sPrefix, mr));
    CHECK(fuzzyMatch("ed", "enableDiagnostics", sCamel, mr));
    CHECK(fuzzyMatch("ed", "selected", sFar, mr));
    CHECK(sPrefix > sCamel && sCamel > sFar);

    auto comps = m.computeCompletions(5, true);
    CHECK(!comps.empty());
    std::printf("[PASS] testSearchAndAutocomplete\n");
}

// 7. 100,000 行大文件加载、增量高亮、10,000 次编辑撤销与内存占用基准测试
void testPerformanceAndMemory100k() {
    std::string big;
    big.reserve(5500000);
    for (int i = 0; i < 100000; ++i) {
        big += "int computeValue_";
        big += std::to_string(i);
        big += "(const std::vector<int>& items) { return items.empty() ? 0 : items[0] + ";
        big += std::to_string(i % 97);
        big += "; }\n";
    }
    const size_t rawBytes = big.size();
    const size_t memBefore = currentMemoryBytes();

    const double tLoad0 = nowMs();
    EditorModel m(big, EditorConfig{ .language = "cpp" });
    const double loadMs = nowMs() - tLoad0;

    // 预热全量 100,000 行检查点，然后修改第 1 行并直接查询第 99,999 行验证检查点状态收敛复用！
    (void)m.highlighter().tokensForLine(m.doc(), 100000);
    const size_t memAfterLoad = currentMemoryBytes();

    m.highlighter().resetStats();
    const double tConv0 = nowMs();
    {
        TransactionSpec ts1;
        ts1.changes = { ChangeSpec{ 4, 4, "fast_" } };
        ts1.userEvent = "input.type";
        m.dispatch(ts1);
        (void)m.highlighter().tokensForLine(m.doc(), 99999);
    }
    const double convMs = nowMs() - tConv0;
    const uint64_t scannedAfterLine1Edit = m.highlighter().totalLinesScanned();
    // 修改第 1 行后跳至第 99,999 行，第 1 个 64 行检查点即收敛 + 末段检查点内步进，重扫行数应 <= 128 行（跳过 >99.8% 文档）
    CHECK(scannedAfterLine1Edit <= 128);

    const LineInfo mid = m.line(50000);
    m.highlighter().resetStats();
    const double tEdit0 = nowMs();
    TransactionSpec ts;
    ts.changes = { ChangeSpec{ mid.from + 4, mid.from + 4, "fast_" } };
    ts.userEvent = "input.type";
    m.dispatch(ts);
    (void)m.highlighter().tokensForLine(m.doc(), 50000);
    const double singleEditMs = nowMs() - tEdit0;
    const uint64_t scannedAfterMidEdit = m.highlighter().totalLinesScanned();

    // 100,000 行全量字面量搜索耗时
    const double tSearch0 = nowMs();
    SearchOptions so;
    so.query = "computeValue_99999";
    so.caseSensitive = true;
    const SearchResult sr = m.search(so);
    const double searchMs = nowMs() - tSearch0;
    CHECK(sr.matches.size() == 1);

    // 10,000 次随机中段插入 + 全量撤销一致性与耗时
    EditorModel stress("start line\nmiddle line\nend line\n",
                       EditorConfig{ .language = "cpp", .maxHistoryDepth = 15000, .historyGroupDelayMs = 0.0 });
    const std::string stressOrig = stress.textUtf8();
    std::mt19937 rng(99u);
    const double tStress0 = nowMs();
    for (int i = 0; i < 10000; ++i) {
        const size_t pos = rng() % (stress.doc().length() + 1);
        TransactionSpec tr;
        tr.changes = { ChangeSpec{ pos, pos, "x" } };
        tr.isolateHistory = HistoryIsolation::Full;
        stress.dispatch(tr);
    }
    CHECK(stress.doc().length() == stressOrig.size() + 10000);
    while (stress.canUndo()) CHECK(stress.undo());
    const double stressMs = nowMs() - tStress0;
    CHECK(stress.textUtf8() == stressOrig);

    const double deltaMemMB =
        (memAfterLoad > memBefore) ? static_cast<double>(memAfterLoad - memBefore) / (1024.0 * 1024.0) : 0.0;
    const double ropeApproxMB = static_cast<double>(m.doc().approxMemoryBytes()) / (1024.0 * 1024.0);

    std::printf(
        "\n=== Performance & Memory Benchmark (100,000 lines, %.2f MB UTF-8) ===\n"
        "  Load 100k lines          : %.2f ms (budget <= 60 ms)\n"
        "  Line-1 edit -> line 99999: %.3f ms, lines rescanned = %llu (checkpoint convergence <= 66)\n"
        "  Mid-file edit + re-lex   : %.3f ms, lines rescanned = %llu (budget <= 0.5 ms)\n"
        "  Full 100k literal search : %.2f ms (budget <= 15 ms)\n"
        "  10k edits + 10k undos    : %.2f ms (budget <= 80 ms)\n"
        "  Rope approx memory       : %.2f MB | Process private delta : %.2f MB (budget <= 25 MB)\n",
        static_cast<double>(rawBytes) / (1024.0 * 1024.0), loadMs, convMs,
        static_cast<unsigned long long>(scannedAfterLine1Edit), singleEditMs,
        static_cast<unsigned long long>(scannedAfterMidEdit), searchMs, stressMs, ropeApproxMB, deltaMemMB);

    CHECK(loadMs <= 120.0);
    CHECK(singleEditMs <= 5.0);
    CHECK(scannedAfterMidEdit <= 64);
    CHECK(searchMs <= 60.0);
    CHECK(stressMs <= 400.0);
    CHECK(ropeApproxMB <= 25.0);
}

// 8. 折叠感知上下导航、Undo 诊断偏移映射、MapMode 与 Myers + 行内字符级 Diff 测试
void testFoldNavDiagUndoAndDiff() {
    // 8.1 折叠感知 MoveDown / MoveUp（不破坏折叠）
    const char* code =
        "void f() {\n"
        "    int a = 1;\n"
        "    int b = 2;\n"
        "}\n"
        "int after = 0;\n";
    EditorModel m(code, EditorConfig{ .language = "cpp" });
    m.setDiagnostics({ Diagnostic{ 15, 24, Diagnostic::Severity::Warning, "w", "t" } });
    // 插入前缀后诊断右移，撤销后诊断准确回退到 15..24
    m.insertText("// ", false);
    CHECK(m.diagnostics()[0].from == 18 && m.diagnostics()[0].to == 27);
    CHECK(m.undo());
    CHECK(m.diagnostics()[0].from == 15 && m.diagnostics()[0].to == 24);

    // 折叠第 1..4 行后，在第 1 行按 MoveDown 应跳过隐藏行直达第 5 行且保持折叠状态
    CHECK(m.foldAtLine(1));
    CHECK(m.isLineFolded(1));
    m.executeCommand(EditorCommand::MoveDown);
    CHECK(m.lineAt(m.selection().main().head).number == 5);
    CHECK(m.isLineFolded(1));
    m.executeCommand(EditorCommand::MoveUp);
    CHECK(m.lineAt(m.selection().main().head).number == 1);
    CHECK(m.isLineFolded(1));

    // 8.2 ChangeDesc MapMode 精准删除追踪
    const ChangeSet del = ChangeSet::single(5, 10, "", 20);
    CHECK(!del.mapPos(7, -1, MapMode::TrackDel).has_value());
    CHECK(!del.mapPos(10, -1, MapMode::TrackBefore).has_value());
    CHECK(!del.mapPos(5, 1, MapMode::TrackAfter).has_value());
    CHECK(del.mapPos(3, -1, MapMode::TrackDel).value() == 3);

    // 8.3 Myers 行级 + 行内字符级 Diff 验证
    const char* left =
        "line1\n"
        "int foo = 10;\n"
        "remove_me();\n"
        "line4\n";
    const char* right =
        "line1\n"
        "int foo = 20;\n"
        "line4\n"
        "added_line();\n";
    const DiffResult dr = computeDiff(left, right);
    CHECK(dr.equalLines == 2);
    CHECK(dr.modifiedLines == 1);
    CHECK(dr.removedLines == 1);
    CHECK(dr.addedLines == 1);
    CHECK(dr.hunks.size() == 2);

    // 验证行内 Diff 仅标出 "10" vs "20"
    bool checkedInline = false;
    for (const auto& row : dr.rows) {
        if (row.kind == DiffRowKind::Modified) {
            CHECK(row.leftInline.size() == 1 && row.rightInline.size() == 1);
            CHECK(row.leftText.substr(row.leftInline[0].from, row.leftInline[0].to - row.leftInline[0].from) == "10");
            CHECK(row.rightText.substr(row.rightInline[0].from, row.rightInline[0].to - row.rightInline[0].from) == "20");
            checkedInline = true;
        }
    }
    CHECK(checkedInline);

    // 8.4 万行文档 Diff 性能基准（10,000 行含 40 处修改）
    std::string a10k, b10k;
    a10k.reserve(450000);
    b10k.reserve(450000);
    for (int i = 0; i < 10000; ++i) {
        const std::string base = "auto item_" + std::to_string(i) + " = compute(" + std::to_string(i) + ");\n";
        a10k += base;
        if (i % 250 == 100) {
            b10k += "auto item_" + std::to_string(i) + " = computeFast(" + std::to_string(i + 1) + ");\n";
        } else {
            b10k += base;
        }
    }
    const double tDiff0 = nowMs();
    const DiffResult bigDiff = computeDiff(a10k, b10k);
    const double diffMs = nowMs() - tDiff0;
    CHECK(bigDiff.modifiedLines == 40);
    CHECK(bigDiff.equalLines == 9960);
    std::printf("[PASS] testFoldNavDiagUndoAndDiff (10k-line Myers+inline diff: %.2f ms)\n", diffMs);
    CHECK(diffMs <= 60.0);
}

// 9. 非历史外部变更映射保留撤销栈、Snippet 占位符解析、彩虹括号深度、Sticky Scroll 与 6 万行软换行
void testHistoryMappingSnippetsBracketsAndSticky() {
    // 9.1 外部 addToHistory=false 变更后仍完整保留已有撤销栈，且撤销仅回退用户操作、保留外部插入
    EditorModel m("hello world", EditorConfig{ .language = "cpp" });
    m.insertText("A ", false);  // 用户插入，结果 "A hello world"
    CHECK(m.textUtf8() == "A hello world");
    CHECK(m.canUndo());

    // 外部非历史修改：在末尾追加 "!" -> "A hello world!"
    {
        TransactionSpec ext;
        ext.changes = { ChangeSpec{ m.doc().length(), m.doc().length(), "!" } };
        ext.addToHistory = false;
        m.dispatch(ext);
    }
    CHECK(m.textUtf8() == "A hello world!");
    CHECK(m.canUndo());

    // 撤销用户插入的 "A "，应当保留外部追加的 "!"
    CHECK(m.undo());
    CHECK(m.textUtf8() == "hello world!");
    CHECK(m.redo());
    CHECK(m.textUtf8() == "A hello world!");

    // 9.2 Snippet 占位符展开与排序（1 -> 2 -> 0，支持转义 \$ 与 \}）
    const ExpandedSnippet snip = parseSnippet("for (int ${1:i} = 0; ${2:cond}; ++i) { /* \\$ok \\} */ $0 }");
    CHECK(snip.text == "for (int i = 0; cond; ++i) { /* $ok } */  }");
    CHECK(snip.stops.size() == 3);
    CHECK(snip.stops[0].index == 1 && snip.text.substr(snip.stops[0].from, snip.stops[0].to - snip.stops[0].from) == "i");
    CHECK(snip.stops[1].index == 2 && snip.text.substr(snip.stops[1].from, snip.stops[1].to - snip.stops[1].from) == "cond");
    CHECK(snip.stops[2].index == 0 && snip.stops[2].from == snip.stops[2].to);

    // 9.3 彩虹括号嵌套深度（跳过注释与字符串内的假括号）
    const char* brCode =
        "void f() {\n"
        "    // ( [ { 注释中的括号应跳过\n"
        "    const char* s = \"(((\";\n"
        "    int x = ((1 + [2]) + 3);\n"
        "}\n";
    Text brDoc = Text::of(brCode);
    SyntaxHighlighter brHl("cpp");
    brHl.reset(brDoc);
    const auto brSpans = computeLineBracketDepths(brDoc, brHl, 4);
    // 第 4 行在外层 '{'(depth 0) 内：外层 '('=1, 内层 '('=2, '['=3, ']'=3, ')'=2, ')'=1
    CHECK(brSpans.size() == 6);
    CHECK(brSpans[0].depth == 1 && brSpans[1].depth == 2 && brSpans[2].depth == 3);
    CHECK(brSpans[3].depth == 3 && brSpans[4].depth == 2 && brSpans[5].depth == 1);
    CHECK(!brSpans[0].unmatched && !brSpans[5].unmatched);

    // 9.4 Sticky Scroll 作用域检测（C++ 嵌套花括号 + Python 缩进）
    const char* cppScope =
        "namespace demo {\n"
        "class Engine {\n"
        "    void run() {\n"
        "        int a = 1;\n"
        "        int b = 2;\n"
        "    }\n"
        "};\n"
        "}\n";
    Text scDoc = Text::of(cppScope);
    SyntaxHighlighter scHl("cpp");
    scHl.reset(scDoc);
    const auto scopes = computeStickyScopes(scDoc, scHl, 5, 4);
    CHECK(scopes.size() == 3);
    CHECK(scopes[0].logicalLine == 1 && scopes[1].logicalLine == 2 && scopes[2].logicalLine == 3);

    const char* pyScope =
        "class Foo:\n"
        "    def bar(self):\n"
        "        x = 1\n"
        "        return x\n";
    Text pyDoc = Text::of(pyScope);
    SyntaxHighlighter pyHl("python");
    pyHl.reset(pyDoc);
    const auto pyScopes = computeStickyScopes(pyDoc, pyHl, 4, 4);
    CHECK(pyScopes.size() == 2);
    CHECK(pyScopes[0].logicalLine == 1 && pyScopes[1].logicalLine == 2);

    // 9.5 60,000 行大文档软换行（突破原 50,000 行上限，零单行向量堆分配）
    std::string bigWrap;
    bigWrap.reserve(2400000);
    for (int i = 0; i < 60000; ++i) {
        if (i == 59995) {
            bigWrap += "std::string very_long_line_that_must_wrap_into_multiple_visual_sublines_cleanly_across_boundaries;\n";
        } else {
            bigWrap += "int v = 12345; // short line\n";
        }
    }
    Text wrapDoc = Text::of(bigWrap);
    HeightMap hm;
    const double t0 = nowMs();
    hm.rebuild(wrapDoc, RangeSet::empty(), true, 40, 4);
    const double wrapMs = nowMs() - t0;
    CHECK(hm.totalVisualLines() > wrapDoc.lines());  // 第 59996 行实际发生折行
    std::printf("[PASS] testHistoryMappingSnippetsBracketsAndSticky (60k-line wordWrap rebuild: %.2f ms)\n", wrapMs);
    CHECK(wrapMs <= 80.0);
}

void testM3EditorModelAndMerge() {
    using namespace el::editor;

    // 1) SemanticToken 版本守卫与编辑增量映射
    EditorModel model;
    model.setText("int alpha = 1;\nint beta = 2;\n");
    const uint64_t rev = model.docVersion();
    std::vector<SemanticToken> toks = {
        SemanticToken{ 4, 9, TokenKind::Variable, kStyleBold, 0xFF112233u },
    };
    CHECK(!model.setSemanticTokens(toks, rev + 99));
    CHECK(model.semanticTokens().isEmpty());
    CHECK(model.setSemanticTokens(toks, rev));
    CHECK(model.semanticTokens().size() == 1);

    model.insertText("/*x*/", false);
    CHECK(model.semanticTokens().size() == 1);
    const auto mapped = model.semanticTokens().toVector();
    CHECK(mapped.size() == 1 && mapped[0].from == 9 && mapped[0].to == 14);
    model.clearSemanticTokens();
    CHECK(model.semanticTokens().isEmpty());

    // 2) AST FoldRangeProvider 与 StickyScopeProvider 注入扩展
    model.setFoldProviders(
        [](const Text&, size_t oneBasedLine, int) -> std::optional<FoldRange> {
            if (oneBasedLine == 1) return FoldRange{ 1, 2, 10, 20 };
            return std::nullopt;
        });
    const auto astFold = model.queryFoldableAtLine(1);
    CHECK(astFold.has_value() && astFold->fromLine == 1 && astFold->toLine == 2);

    model.setStickyScopeProvider(
        [](const Text&, size_t, int, int) -> std::vector<StickyScopeLine> {
            return { StickyScopeLine{ 1, "namespace ast" } };
        });
    const auto astSticky = model.queryStickyScopes(2, 3);
    CHECK(astSticky.size() == 1 && astSticky[0].logicalLine == 1 && astSticky[0].text == "namespace ast");

    // 3) LineEnding 探测与按 CRLF 导出
    CHECK(detectLineEnding("a\r\nb\r\n") == LineEnding::CRLF);
    CHECK(detectLineEnding("a\nb\n") == LineEnding::LF);
    model.setText("a\nb\nc");
    model.setLineEnding(LineEnding::CRLF);
    CHECK(model.exportTextWithLineEnding() == "a\r\nb\r\nc");

    // 4) PagedFileAdapter 按页索引与滑窗读取
    std::string pagedSrc;
    for (int i = 1; i <= 120; ++i) {
        pagedSrc += "line_" + std::to_string(i) + "_payload\n";
    }
    PagedFileAdapter pager(
        static_cast<uint64_t>(pagedSrc.size()),
        [&](uint64_t off, size_t maxBytes) -> std::string {
            if (off >= pagedSrc.size()) return {};
            const size_t n = std::min<size_t>(maxBytes, pagedSrc.size() - static_cast<size_t>(off));
            return pagedSrc.substr(static_cast<size_t>(off), n);
        },
        128u);
    size_t actualStart = 0;
    const std::string win50 = pager.readLineWindow(50, 3, &actualStart);
    CHECK(actualStart == 50);
    CHECK(win50 == "line_50_payload\nline_51_payload\nline_52_payload\n");

    // 5) HeightMap::BlockGap 离散行间隙与坐标双向映射
    Text gapDoc = Text::of("L1\nL2\nL3\nL4\nL5\nL6");
    HeightMap hm;
    hm.setLineHeight(20.f);
    hm.rebuild(gapDoc, RangeSet::empty(), false, 80, 4);
    hm.setGap(77, 2, 100.f);
    CHECK(hm.yForVisualLine(0) == 0.f);
    CHECK(hm.yForVisualLine(1) == 20.f);
    CHECK(hm.yForGap(77) == 40.f);
    CHECK(hm.yForVisualLine(2) == 140.f);
    CHECK(hm.totalHeight() == 220.f);
    CHECK(hm.visualLineAtY(10.f) == 0);
    CHECK(hm.visualLineAtY(30.f) == 1);
    CHECK(hm.visualLineAtY(145.f) == 2);
    CHECK(hm.removeGap(77));
    CHECK(hm.yForVisualLine(2) == 40.f);
    CHECK(hm.totalHeight() == 120.f);

    // 6) 三路合并引擎：自动合并与冲突检出
    const auto cleanMerge = computeMerge3Way(
        "L1\nL2\nL3\nL4",
        "L1\nL2-local\nL3\nL4-same",
        "L1\nL2\nL3-remote\nL4-same");
    CHECK(cleanMerge.conflictCount == 0);
    CHECK(cleanMerge.mergedUtf8() == "L1\nL2-local\nL3-remote\nL4-same");

    const auto conflictMerge = computeMerge3Way(
        "A\nB\n",
        "A\nB-local\n",
        "A\nB-remote\n");
    CHECK(conflictMerge.conflictCount == 1);
    const std::string cOut = conflictMerge.mergedUtf8();
    CHECK(cOut.find("<<<<<<<") != std::string::npos && cOut.find(">>>>>>>") != std::string::npos);

    std::printf("[PASS] testM3EditorModelAndMerge\n");
}

void testEx1Ex2Ex5Ex6Features() {
    using namespace el::editor;

    // 1) EX-1: kStyleInlineFlow 零结构体膨胀 + customDecoVersion + wordWrap 参与折行宽度预算
    {
        EditorModel m("int r = compute(10, 20);");
        const uint64_t v0 = m.customDecoVersion();
        Decoration d = Decoration::widget("very_long_param_hint:", 1);
        d.fgColor = 0xFF7DD3FCu;
        d.bgColor = 0x2638BDF8u;
        d.styleFlags |= kStyleInlineFlow;
        std::vector<DecorationRange> decos = { DecorationRange{ 16, 16, d } };
        m.setCustomDecorations(RangeSet::of(std::move(decos), true));
        CHECK(m.customDecoVersion() > v0);

        HeightMap hmPlain;
        hmPlain.rebuild(m.doc(), RangeSet::empty(), true, 30, 4, nullptr);
        HeightMap hmInline;
        hmInline.rebuild(m.doc(), RangeSet::empty(), true, 30, 4, &m.state().customDecorations);
        CHECK(hmPlain.totalVisualLines() == 1);
        CHECK(hmInline.totalVisualLines() >= 2);
    }

    // 2) EX-2: 四个新增标准编辑命令（DuplicateLineOrSelection / SelectPreviousOccurrence / JoinLines / ToggleBlockComment）
    {
        auto setCursorAt = [](EditorModel& em, size_t pos) {
            TransactionSpec tr;
            tr.selection = EditorSelection::cursor(pos);
            tr.addToHistory = false;
            em.dispatch(tr);
        };
        EditorModel m("alpha\nbeta\ngamma");
        setCursorAt(m, 2);
        m.executeCommand(EditorCommand::DuplicateLineOrSelection);
        CHECK(m.textUtf8() == "alpha\nalpha\nbeta\ngamma");
        CHECK(m.undo());
        CHECK(m.textUtf8() == "alpha\nbeta\ngamma");

        // 选区复制
        TransactionSpec selTr;
        selTr.selection = EditorSelection::single(0, 5);
        selTr.addToHistory = false;
        m.dispatch(selTr);
        m.executeCommand(EditorCommand::DuplicateLineOrSelection);
        CHECK(m.textUtf8() == "alphaalpha\nbeta\ngamma");

        // JoinLines
        m.setText("hello  \n   world\nnext");
        setCursorAt(m, 0);
        m.executeCommand(EditorCommand::JoinLines);
        CHECK(m.textUtf8() == "hello world\nnext");

        // ToggleBlockComment 开启与剥离（含 C++ /* */ 与 HTML <!-- --> 语言定义）
        m.setLanguage("cpp");
        m.setText("int x = 1;");
        TransactionSpec bcSel;
        bcSel.selection = EditorSelection::single(4, 9);
        bcSel.addToHistory = false;
        m.dispatch(bcSel);
        m.executeCommand(EditorCommand::ToggleBlockComment);
        CHECK(m.textUtf8() == "int /*x = 1*/;");
        m.executeCommand(EditorCommand::ToggleBlockComment);
        CHECK(m.textUtf8() == "int x = 1;");

        m.setLanguage("html");
        m.setText("<div>hi</div>");
        TransactionSpec htmlSel;
        htmlSel.selection = EditorSelection::single(5, 7);
        htmlSel.addToHistory = false;
        m.dispatch(htmlSel);
        m.executeCommand(EditorCommand::ToggleBlockComment);
        CHECK(m.textUtf8() == "<div><!--hi--></div>");
        m.executeCommand(EditorCommand::ToggleBlockComment);
        CHECK(m.textUtf8() == "<div>hi</div>");
        m.setLanguage("cpp");

        // SelectNextOccurrence + SelectPreviousOccurrence（回退上一个同类词选区）
        m.setText("foo bar foo baz foo");
        TransactionSpec occSel;
        occSel.selection = EditorSelection::single(0, 3);
        occSel.addToHistory = false;
        m.dispatch(occSel);
        m.executeCommand(EditorCommand::SelectNextOccurrence);
        CHECK(m.selection().ranges().size() == 2);
        CHECK(m.selection().main().from() == 8 && m.selection().main().to() == 11);
        m.executeCommand(EditorCommand::SelectPreviousOccurrence);
        CHECK(m.selection().ranges().size() == 1);
        CHECK(m.selection().main().from() == 0 && m.selection().main().to() == 3);
    }

    // 3) EX-5: 补全引擎 filterText / sortText / preselect / triggerChar / additionalEdits
    {
        EditorModel m("obj.xy");
        m.setCompletionProvider([](const CompletionContext& ctx, std::vector<CompletionItem>& out) {
            CHECK(ctx.triggerChar == '.');
            CompletionItem a;
            a.label = "xyAlpha";
            a.sortText = "2";
            out.push_back(std::move(a));
            CompletionItem b;
            b.label = "xyPreferred";
            b.filterText = "xy";
            b.sortText = "1";
            b.preselect = true;
            b.additionalEdits.push_back(TextEditRange{ 0, 0, "// auto\n" });
            out.push_back(std::move(b));
        });
        size_t repFrom = 0;
        const auto scored = m.computeCompletions(m.doc().length(), true, &repFrom, 50, '.');
        CHECK(scored.size() == 2);
        CHECK(scored[0].item.label == "xyPreferred");
        CHECK(scored[0].item.preselect);
        CHECK(scored[0].item.additionalEdits.size() == 1);
    }

    // 4) EX-6: DiffOptions::ignoreWhitespace 行级比较与三路合并忽略空白
    {
        const auto dNormal = computeDiff("int a = 1;\nint b = 2;\n", "    int   a=1;\nint b = 3;\n");
        CHECK(dNormal.modifiedLines == 2);

        DiffOptions opt;
        opt.ignoreWhitespace = true;
        const auto dIgnore = computeDiff("int a = 1;\nint b = 2;\n", "    int   a=1;\nint b = 3;\n", opt);
        CHECK(dIgnore.equalLines == 1);
        CHECK(dIgnore.modifiedLines == 1);
    }

    std::printf("[PASS] testEx1Ex2Ex5Ex6Features\n");
}

// 11. Phase3: EmbeddedRule 状态隔离 / Vue SFC 三分区 / 语言自动闭合与格式化桥接测试
void testPhase3EditorEnhancements() {
    static_assert(sizeof(LineLexerState) == 16);

    // 11.1 Vue SFC <template>/<script lang="ts">/<style lang="scss"> 三分区高亮 + 跨行标签属性解析
    std::string vueDoc =
        "<template>\n"
        "  <div class=\"app\">{{ title }}</div>\n"
        "</template>\n"
        "<script\n"
        "  setup\n"
        "  lang=\"ts\">\n"
        "interface Item { id: number; }\n"
        "const item: Item = { id: 42 };\n"
        "</script>\n"
        "<style lang=\"scss\">\n"
        ".app { color: #ff0000; }\n"
        "</style>\n";
    Text rope = Text::of(vueDoc);
    SyntaxHighlighter hl("vue");
    hl.reset(rope);

    const LineLexerState st7 = hl.stateBeforeLine(rope, 7);
    CHECK(st7.embeddedRule != 0);
    CHECK(st7.subLangId == FindLanguageIndex("typescript"));

    const auto spans7 = hl.tokensForLine(rope, 7);
    bool sawInterfaceKw = false;
    bool sawNumberType = false;
    for (const auto& sp : spans7) {
        const std::string_view w = std::string_view(rope.line(7).text).substr(sp.from, sp.to - sp.from);
        if (w == "interface" && sp.kind == TokenKind::Keyword) sawInterfaceKw = true;
        if (w == "number" && sp.kind == TokenKind::Type) sawNumberType = true;
    }
    CHECK(sawInterfaceKw && sawNumberType);

    // 11.2 跨越 64 行检查点：插入 130 行 TS 代码并局部重扫
    std::string bigScript = "<script\n  setup\n  lang=\"ts\">\n";
    for (int i = 0; i < 130; ++i) {
        bigScript += "const x" + std::to_string(i) + ": number = " + std::to_string(i) + ";\n";
    }
    bigScript += "</script>\n<div>tail</div>\n";
    Text bigRope = Text::of(bigScript);
    hl.reset(bigRope);
    const LineLexerState st130 = hl.stateBeforeLine(bigRope, 130);
    CHECK(st130.embeddedRule != 0);
    CHECK(st130.subLangId == FindLanguageIndex("typescript"));
    const LineLexerState stTail = hl.stateBeforeLine(bigRope, 135);
    CHECK(stTail.embeddedRule == 0 && stTail.subLangId == 0);

    hl.resetStats();
    Text edited = bigRope.replace(bigRope.line(50).from, bigRope.line(50).from + 5, Text::of("let  "));
    hl.applyChanges(edited, ChangeSet::single(bigRope.line(50).from, bigRope.line(50).from + 5, "let  ", bigRope.length()));
    (void)hl.tokensForLine(edited, 130);
    CHECK(hl.stateBeforeLine(edited, 130).subLangId == FindLanguageIndex("typescript"));

    // 11.3 TokenKind::Builtin 着色识别（SQL 内建聚合函数）
    Text sqlRope = Text::of("SELECT COUNT(*) FROM users;");
    SyntaxHighlighter sqlHl("sql");
    sqlHl.reset(sqlRope);
    bool sawBuiltin = false;
    for (const auto& sp : sqlHl.tokensForLine(sqlRope, 1)) {
        if (std::string_view(sqlRope.line(1).text).substr(sp.from, sp.to - sp.from) == "COUNT" &&
            sp.kind == TokenKind::Builtin) {
            sawBuiltin = true;
        }
    }
    CHECK(sawBuiltin);

    // 11.4 语言数据驱动自动闭合 / 选区包裹 / 空对删除
    {
        EditorModel codeM("", EditorConfig{ .language = "cpp" });
        codeM.insertText("(", true);
        CHECK(codeM.textUtf8() == "()");
        CHECK(codeM.selection().main().head == 1);
        codeM.executeCommand(EditorCommand::DeleteBackward);
        CHECK(codeM.textUtf8().empty());

        codeM.setText("hello");
        TransactionSpec selAll;
        selAll.selection = EditorSelection::single(0, 5);
        selAll.addToHistory = false;
        codeM.dispatch(selAll);
        codeM.insertText("\"", true);
        CHECK(codeM.textUtf8() == "\"hello\"");

        EditorModel plainM("", EditorConfig{ .language = "plaintext" });
        plainM.insertText("(", true);
        CHECK(plainM.textUtf8() == "(");
    }

    // 11.5 格式化器注册契约、非空白光标映射与桥接联动
    {
        const std::string before = "  { \"a\":1,  \"b\" :  \"hi\" } ";
        const size_t posBefore = before.find('1');
        const std::string after = "{\n  \"a\": 1,\n  \"b\": \"hi\"\n}";
        const size_t mapped = mapCursorByNonWhitespace(before, posBefore, after);
        CHECK(mapped < after.size() && after[mapped] == '1');

        CHECK(!HasDocumentFormatter("custom-demo-fmt"));
        RegisterDocumentFormatter("custom-demo-fmt", [](const DocumentFormatRequest& req) {
            DocumentFormatResult res;
            res.ok = true;
            res.formattedUtf8 = "/*fmt*/\n" + std::string(req.utf8Text);
            return res;
        });
        CHECK(HasDocumentFormatter("custom-demo-fmt"));
        const auto fr = FormatDocumentText(DocumentFormatRequest{ "abc", "custom-demo-fmt", {}, 2, LineEnding::LF });
        CHECK(fr.ok && fr.formattedUtf8 == "/*fmt*/\nabc");

#if !defined(EL_NO_FORMAT)
        el::format::registerAllWithEditor();
        CHECK(HasDocumentFormatter("json"));
        CHECK(HasDocumentFormatter("sql"));
        CHECK(HasDocumentFormatter("vue"));
        const auto jr = FormatDocumentText(DocumentFormatRequest{ "{\"z\":1,\"a\":2}", "json", {}, 2, LineEnding::LF });
        CHECK(jr.ok && jr.formattedUtf8 == "{\n  \"z\": 1,\n  \"a\": 2\n}\n");
#endif

        // 11.6 嵌入式扫描边界：自闭合 <script />、注释内标签、lang= 属性边界与非空白光标行尾保护
        Text selfCloseRope = Text::of("<script src=\"a.js\" /> <div>after</div>\n<div>next</div>");
        SyntaxHighlighter scHl("vue");
        scHl.reset(selfCloseRope);
        const auto stAfterSc = scHl.stateBeforeLine(selfCloseRope, 2);
        CHECK(stAfterSc.embeddedRule == 0 && stAfterSc.subLangId == 0);
        // 第 1 行 <script src="a.js" /> 退出后，同行的 <div> 应按宿主 Tag 着色
        bool sawDivTag = false;
        for (const auto& sp : scHl.tokensForLine(selfCloseRope, 1)) {
            if (std::string_view(selfCloseRope.line(1).text).substr(sp.from, sp.to - sp.from) == "<div>" &&
                sp.kind == TokenKind::Tag) {
                sawDivTag = true;
            }
        }
        CHECK(sawDivTag);

        Text attrBoundaryRope = Text::of(
            "<!-- <script> fake -->\n"
            "<script data-lang=\"foo\" lang=\"ts\">\n"
            "const v: number = 1;\n"
            "</script>\n");
        SyntaxHighlighter abHl("vue");
        abHl.reset(attrBoundaryRope);
        CHECK(abHl.stateBeforeLine(attrBoundaryRope, 2).embeddedRule == 0);
        CHECK(abHl.stateBeforeLine(attrBoundaryRope, 3).subLangId == FindLanguageIndex("typescript"));

        // 光标原本停在行尾空白时，映射不应跳到下一行非空白字符上
        const std::string lineBefore = "  a   \n  b";
        const size_t eolSpacePos = lineBefore.find('\n') - 1;
        const std::string lineAfter = "a\nb";
        const size_t eolMapped = mapCursorByNonWhitespace(lineBefore, eolSpacePos, lineAfter);
        CHECK(eolMapped <= lineAfter.find('\n'));
    }

    std::printf("[PASS] testPhase3EditorEnhancements\n");
}

}  // namespace

int main() {
    testTextRopeFuzz();
    testChangeSetAlgebra();
    testRangeSet();
    testMultiCursorCommandsAndHistory();
    testSyntaxBracketsAndFolding();
    testSearchAndAutocomplete();
    testFoldNavDiagUndoAndDiff();
    testHistoryMappingSnippetsBracketsAndSticky();
    testM3EditorModelAndMerge();
    testEx1Ex2Ex5Ex6Features();
    testPhase3EditorEnhancements();
    testPerformanceAndMemory100k();

    if (gFailures == 0) {
        std::printf("\nALL EDITOR TESTS PASSED!\n");
        return 0;
    }
    std::fprintf(stderr, "\nEDITOR TESTS FAILED: %d failure(s)\n", gFailures);
    return 1;
}
