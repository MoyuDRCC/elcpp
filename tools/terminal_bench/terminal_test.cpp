// el_terminal 单元测试 + 性能/内存占用基准测试（含真实 PtyProcess 闭环验证）。
#include "el/core/input.h"
#include "el/terminal/model.h"
#include "el/terminal/pty.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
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

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #expr);          \
            return;                                                                                 \
        }                                                                                           \
    } while (false)

static int gFailures = 0;

#undef CHECK
#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #expr);          \
            ++gFailures;                                                                            \
        }                                                                                           \
    } while (false)

namespace {

size_t currentPrivateOrRssBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return static_cast<size_t>(pmc.PrivateUsage);
    }
    return 0;
#else
    std::ifstream f("/proc/self/statm");
    size_t size = 0, rss = 0;
    if (f >> size >> rss) {
        return rss * static_cast<size_t>(sysconf(_SC_PAGESIZE));
    }
    return 0;
#endif
}

double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void testVt500AndUtf8SplitChunks() {
    el::terminal::TerminalModel m({ .cols = 40, .rows = 10, .scrollback = 100 });
    // 1) 把 ANSI TrueColor 序列和 UTF-8 多字节汉字从中间拆包喂入
    const std::string msg = "\x1b[38;2;255;128;64m你好世界\x1b[0m-OK";
    for (size_t i = 0; i < msg.size(); ++i) {
        m.write(std::string_view(&msg[i], 1));
    }
    m.flushAllSync();

    const std::wstring row0 = m.extractText(0, 0, 0, 40, false);
    CHECK(row0 == L"你好世界-OK");
    const auto* line0 = m.lineBySeq(0);
    CHECK(line0 != nullptr);
    if (line0) {
        CHECK(line0->cells[0].width() == 2);
        CHECK(line0->cells[1].isWideTrail());
        CHECK(line0->cells[0].fgMode() == el::terminal::TermColorMode::Rgb24);
        CHECK(line0->cells[0].fgColor() == 0xFF8040u);
        CHECK(line0->cells[8].fgMode() == el::terminal::TermColorMode::Default);
    }
    std::printf("[PASS] testVt500AndUtf8SplitChunks\n");
}

void testScrollingAltBufferAndReflow() {
    el::terminal::TerminalModel m({ .cols = 10, .rows = 4, .scrollback = 50 });
    m.write("ABCDEFGHIJKL");  // 12 个字符在 10 列下自动软折行为 2 行
    m.flushAllSync();
    CHECK(m.lineBySeq(1) != nullptr && m.lineBySeq(1)->isWrapped == true);
    CHECK(m.extractText(0, 0, 1, 10, false) == L"ABCDEFGHIJKL");  // 软折行复制不插 \n

    // 放大到 20 列，软折行应合并为 1 行
    m.resize(20, 4);
    CHECK(m.lineBySeq(0) != nullptr);
    CHECK(m.extractText(0, 0, 0, 20, false) == L"ABCDEFGHIJKL");

    // 切入 AltBuffer 并退出，主缓冲内容与光标完好保留
    m.write("\x1b[?1049h\x1b[2J\x1b[1;1HALT_SCREEN\x1b[?1049l");
    m.flushAllSync();
    CHECK(!m.isAltBuffer());
    CHECK(m.extractText(0, 0, 0, 20, false) == L"ABCDEFGHIJKL");
    std::printf("[PASS] testScrollingAltBufferAndReflow\n");
}

void testMonotonicSeqLineAndPasteSanitize() {
    el::terminal::TerminalModel m({ .cols = 20, .rows = 3, .scrollback = 5 });
    for (int i = 0; i < 20; ++i) {
        m.write("LINE_" + std::to_string(i) + "\r\n");
    }
    m.flushAllSync();
    // maxLines = rows(3) + scrollback(5) = 8
    CHECK(m.totalLines() == 8);
    CHECK(m.evictedLines() > 0);
    CHECK(m.lineBySeq(0) == nullptr);  // 已被淘汰的行安全返回 nullptr
    const uint64_t minSeq = m.evictedLines();
    CHECK(m.lineBySeq(minSeq) != nullptr);

    // Bracketed Paste 注入防护测试
    std::string captured;
    m.setOnData([&](std::string_view d) { captured.append(d); });
    m.write("\x1b[?2004h");
    m.flushAllSync();
    m.sendPaste(L"ls\x1b[201~;rm -rf");
    CHECK(captured == "\x1b[200~ls;rm -rf\x1b[201~");
    std::printf("[PASS] testMonotonicSeqLineAndPasteSanitize\n");
}

void testSyncOutputAndKeyboard() {
    el::terminal::TerminalModel m({ .cols = 80, .rows = 24 });
    m.write("\x1b[?2026hhello");
    m.flushAllSync();
    CHECK(m.isSynchronizedOutput());
    m.write("\x1b[?2026l");
    m.flushAllSync();
    CHECK(!m.isSynchronizedOutput());

    std::string out;
    m.setOnData([&](std::string_view d) { out.append(d); });
    m.handleKeyDown(el::Key::kUp, false, false, false, false);
    CHECK(out == "\x1b[A");
    out.clear();
    m.write("\x1b[?1h");
    m.flushAllSync();
    m.handleKeyDown(el::Key::kUp, false, false, false, false);
    CHECK(out == "\x1bOA");
    out.clear();
    m.handleKeyDown(el::Key::kOemLBracket, false, true, false, false);
    CHECK(out == "\x1b");
    std::printf("[PASS] testSyncOutputAndKeyboard\n");
}

void testInsertDeleteCellsAndRowShrink() {
    el::terminal::TerminalModel m({ .cols = 12, .rows = 6, .scrollback = 50 });
    // 组合重音 e\u0301 放在 col 1，OSC 8 超链接放在 col 2..3 ("hi")
    m.write("ae\xCC\x81");
    m.write("\x1b]8;;https://elcpp.dev\x07hi\x1b]8;;\x07");
    // 在 col 0 前插入 2 个空格 (ICH) -> 'a'->col 2, 'e\u0301'->col 3, 'h'->col 4, 'i'->col 5
    m.write("\x1b[1;1H\x1b[2@");
    m.flushAllSync();
    const auto* l0 = m.lineBySeq(0);
    CHECK(l0 != nullptr);
    if (l0) {
        CHECK(l0->cells[2].codepoint() == 'a');
        CHECK(l0->cells[3].isCombined() && l0->findCombined(3) != nullptr);
        CHECK(l0->findCombined(1) == nullptr);
        CHECK(l0->cells[4].codepoint() == 'h' && l0->cells[4].hasExtended());
        CHECK(l0->cells[5].codepoint() == 'i' && l0->cells[5].hasExtended());
        const auto* ext4 = l0->findExtended(4);
        CHECK(ext4 != nullptr && ext4->oscLinkId != 0);
        CHECK(l0->findExtended(2) == nullptr);
        CHECK(l0->findExtended(3) == nullptr);
    }
    // 从 col 0 删除 1 个字符 (DCH) -> 'e\u0301' 左移回 col 2，'h'->col 3, 'i'->col 4
    m.write("\x1b[1;1H\x1b[1P");
    m.flushAllSync();
    l0 = m.lineBySeq(0);
    if (l0) {
        CHECK(l0->cells[2].isCombined() && l0->findCombined(2) != nullptr);
        CHECK(l0->findCombined(3) == nullptr);
        CHECK(l0->cells[3].codepoint() == 'h' && l0->findExtended(3) != nullptr);
        CHECK(l0->cells[4].codepoint() == 'i' && l0->findExtended(4) != nullptr);
        CHECK(l0->findExtended(5) == nullptr);
    }

    // 高度缩小时若光标下方仍有非空行，cursorY 必须继续锚定原绝对行
    el::terminal::TerminalModel rm({ .cols = 20, .rows = 6, .scrollback = 50 });
    rm.write("R0\r\nR1\r\nR2\r\nR3\r\nR4\r\nR5");
    rm.write("\x1b[2;1H");  // 光标移动到 R1 (row index 1)
    rm.flushAllSync();
    CHECK(rm.cursorY() == 1);
    rm.resize(20, 3);  // 底部 R5 非空无法回收，可视区变成 [R3, R4, R5]，R1 进入 scrollback -> cursorY=0
    CHECK(rm.cursorY() == 0);

    el::terminal::TerminalModel rm2({ .cols = 20, .rows = 6, .scrollback = 50 });
    rm2.write("R0\r\nR1\r\nR2\r\nR3\r\nR4\r\nR5");
    rm2.write("\x1b[5;1H");  // 光标在 R4 (row index 4)
    rm2.flushAllSync();
    rm2.resize(20, 3);  // 可视区 [R3, R4, R5]，R4 在 row 1
    CHECK(rm2.cursorY() == 1);

    // 同时改变 cols 和 rows（且有底部空行可回收）：cursorY/cursorX 必须保持在 "$ " 后面
    el::terminal::TerminalModel rm3({ .cols = 92, .rows = 16, .scrollback = 50 });
    rm3.write("L0\r\nL1\r\nL2\r\nL3\r\nL4\r\nL5\r\nL6\r\nL7\r\n$ ");
    rm3.flushAllSync();
    CHECK(rm3.cursorY() == 8 && rm3.cursorX() == 2);
    rm3.resize(88, 11);
    CHECK(rm3.cursorY() == 8 && rm3.cursorX() == 2);
    CHECK(rm3.baseSeqLine() == 0);

    std::printf("[PASS] testInsertDeleteCellsAndRowShrink\n");
}

void testExtendedVtKittySearchAndSerialize() {
    el::terminal::TerminalModel m({ .cols = 30, .rows = 6, .scrollback = 50 });
    std::string replies;
    m.setOnData([&](std::string_view d) { replies.append(d); });

    // 1) REP (CSI Ps b) 重复字符 + DECSCA / DECSEL 选择性擦除
    m.write("X\x1b[4b");  // "XXXXX"
    m.write("\x1b[1\"qLOCK\x1b[0\"qFREE");
    m.write("\x1b[1;6H\x1b[?0K");  // 从 col 5 开始选择性擦除："LOCK" 保留，"FREE" 被擦除
    m.flushAllSync();
    const std::wstring row0 = m.extractText(0, 0, 0, 30, false);
    CHECK(row0 == L"XXXXXLOCK");

    // 2) XTVERSION / DECRQM / DECRQSS
    replies.clear();
    m.write("\x1b[>q");
    m.write("\x1b[?2026h\x1b[?2026$p\x1b[?2026l");
    m.write("\x1b[1;31m\x1bP$qm\x1b\\\x1b[0m");
    m.flushAllSync();
    CHECK(replies.find("\x1bP>|elcpp_terminal(1.0)\x1b\\") != std::string::npos);
    CHECK(replies.find("\x1b[?2026;1$y") != std::string::npos);
    CHECK(replies.find("\x1bP1$r0;1;31m\x1b\\") != std::string::npos);

    // 3) OSC 10/11/? 查询 + OSC 4/110/104 动态覆盖与恢复
    replies.clear();
    m.setThemeRgb(0xABCDEFu, 0x112233u, 0xFFFFFFu);
    m.write("\x1b]11;?\x07");
    m.flushAllSync();
    CHECK(replies.find("\x1b]11;rgb:1111/2222/3333\x1b\\") != std::string::npos);
    m.write("\x1b]11;#445566\x07\x1b]4;1;rgb:ff/00/80\x07");
    m.flushAllSync();
    uint32_t bgOv = 0, pal1 = 0;
    CHECK(m.hasBackgroundOverride(bgOv) && bgOv == 0x445566u);
    CHECK(m.hasPaletteOverride(1, pal1) && pal1 == 0xFF0080u);
    m.write("\x1b]111\x07\x1b]104;1\x07");
    m.flushAllSync();
    CHECK(!m.hasBackgroundOverride(bgOv));
    CHECK(!m.hasPaletteOverride(1, pal1));

    // 4) Kitty 键盘协议栈 (CSI > / ? / = / < u) 与修饰键编码
    replies.clear();
    m.write("\x1b[>1u\x1b[?u");
    m.flushAllSync();
    CHECK(m.kittyKeyboardFlags() == 1u);
    CHECK(replies.find("\x1b[?1u") != std::string::npos);
    replies.clear();
    m.handleKeyDown(el::Key::kEnter, true, false, false, false);
    CHECK(replies == "\x1b[13;2u");
    m.write("\x1b[<1u");
    m.flushAllSync();
    CHECK(m.kittyKeyboardFlags() == 0u);

    // 5) Scrollback 检索 (search) + ANSI/纯文本导出 (serialize)
    el::terminal::TerminalModel sm({ .cols = 40, .rows = 4, .scrollback = 50 });
    sm.write("\x1b[32malpha\x1b[0m beta\r\nGAMMA Alpha delta\r\n");
    sm.flushAllSync();
    const auto matchesInsens = sm.search(L"alpha", { .caseSensitive = false });
    CHECK(matchesInsens.size() == 2);
    const auto matchesSens = sm.search(L"Alpha", { .caseSensitive = true });
    CHECK(matchesSens.size() == 1 && matchesSens[0].seqLine == 1 && matchesSens[0].startCol == 6);

    const std::string plain = sm.serialize(true, false);
    CHECK(plain.find("alpha beta") != std::string::npos);
    const std::string ansi = sm.serialize(true, true);
    CHECK(ansi.find("\x1b[0;32malpha") != std::string::npos);

    std::printf("[PASS] testExtendedVtKittySearchAndSerialize\n");
}

void testHardeningAndEdgeCases() {
    // 1) makeBlankCell 在 OSC 8 / 波浪下划线激活状态下擦除/滚屏不得遗留 hasExtended 脏标记
    {
        el::terminal::TerminalModel m({ .cols = 20, .rows = 4, .scrollback = 10 });
        m.write("\x1b[4:3;41m\x1b]8;;https://example.com\x07link\r\n\r\n\r\n\r\n\r\n");
        m.flushAllSync();
        const auto* last = m.lineBySeq(m.baseSeqLine() + 3);
        CHECK(last != nullptr);
        if (last) {
            CHECK(!last->cells[0].hasExtended());
            CHECK(last->cells[0].fgMode() == el::terminal::TermColorMode::Default);
            CHECK(last->cells[0].bgMode() == el::terminal::TermColorMode::Palette16);
        }
    }

    // 2) 非数字 OSC 头与 CAN/SUB 中止不得误改窗口标题
    {
        el::terminal::TerminalModel m({ .cols = 20, .rows = 4 });
        std::wstring title = L"INIT";
        m.setOnTitleChange([&](std::wstring_view t) { title.assign(t); });
        m.write("\x1b]foo;BAD_TITLE\x07");
        m.write("\x1b]0;ABORTED_BY_CAN\x18");
        m.write("\x1b]0;ABORTED_BY_SUB\x1A");
        m.flushAllSync();
        CHECK(title == L"INIT");
        m.write("\x1b]2;GOOD_TITLE\x1b\\");
        m.flushAllSync();
        CHECK(title == L"GOOD_TITLE");
    }

    // 3) Kitty 键盘标志主/备双屏隔离：Alt 屏未 pop 退出时必须恢复 Normal 屏标志
    {
        el::terminal::TerminalModel m({ .cols = 20, .rows = 4 });
        m.write("\x1b[>2u");
        m.flushAllSync();
        CHECK(m.kittyKeyboardFlags() == 2u);
        m.write("\x1b[?1049h\x1b[>1u");
        m.flushAllSync();
        CHECK(m.isAltBuffer() && m.kittyKeyboardFlags() == 1u);
        m.write("\x1b[?1049l");
        m.flushAllSync();
        CHECK(!m.isAltBuffer() && m.kittyKeyboardFlags() == 2u);
    }

    // 4) VPA 在 DECOM 原点模式下应钳制到滚动区 [scrollTop, scrollBottom]
    {
        el::terminal::TerminalModel m({ .cols = 20, .rows = 8 });
        m.write("\x1b[2;5r\x1b[?6h\x1b[99d");
        m.flushAllSync();
        CHECK(m.cursorY() == 4);  // 0-based scrollBottom = 4
    }

    // 5) scrollback==0 同时缩窄缩高 + AltBuffer 缩列截断带扩展属性的宽字符
    {
        el::terminal::TerminalModel m({ .cols = 20, .rows = 10, .scrollback = 0 });
        m.write("L0\r\nL1\r\nL2\r\n$ ");
        m.flushAllSync();
        m.resize(12, 5);
        CHECK(m.rows() == 5 && m.cols() == 12);
        CHECK(m.totalLines() == 5);
        CHECK(m.cursorY() == 3 && m.cursorX() == 2);

        m.write("\x1b[?1049h\x1b[1;1H\x1b]8;;https://a.dev\x07" "AAAA中\x1b]8;;\x07");
        m.flushAllSync();
        m.resize(5, 5);  // 列 4 恰好劈开宽字符 '中'（占 col 4..5）
        const auto* alt0 = m.lineBySeq(m.baseSeqLine());
        CHECK(alt0 != nullptr);
        if (alt0) {
            CHECK(alt0->cells[4].codepoint() == 0);
            CHECK(!alt0->cells[4].hasExtended());
            CHECK(alt0->findExtended(4) == nullptr);
        }
    }

    // 6) 超限丢弃后自动复位解析器状态，后续普通文本正常解析
    {
        el::terminal::TerminalOptions opt;
        opt.cols = 20;
        opt.rows = 4;
        opt.maxPendingBytes = 64;
        el::terminal::TerminalModel m(opt);
        m.write("\x1b[38;2;255");  // 半截转义序列
        m.write(std::string(128, 'X'));  // 超过 maxPendingBytes 被整块丢弃并标 queueOverflowed
        m.write("OK");
        m.flushAllSync();
        CHECK(m.extractText(0, 0, 0, 20, false) == L"OK");
    }

    std::printf("[PASS] testHardeningAndEdgeCases\n");
}

void testPtyRoundTrip() {
    el::terminal::PtyOptions opt;
#if defined(_WIN32)
    opt.command = L"cmd.exe";
#endif
    opt.cols = 80;
    opt.rows = 24;
    auto pty = el::terminal::PtyProcess::spawn(opt);
    CHECK(pty != nullptr);
    if (!pty) return;

    el::terminal::TerminalModel m({ .cols = 80, .rows = 24 });
    std::string rawOut;
    pty->setOnOutput([&](std::string_view d) {
        rawOut.append(d);
        m.write(d);
    });
    const bool wOk = pty->write("echo ELCPP_PTY_MAGIC_2026\r\n");

    bool found = false;
    for (int i = 0; i < 60; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        m.flushAllSync();
        const uint64_t lo = m.evictedLines();
        const uint64_t hi = m.endSeqLine() > 0 ? m.endSeqLine() - 1 : 0;
        const std::wstring txt = m.extractText(lo, 0, hi, 80, false);
        if (txt.find(L"ELCPP_PTY_MAGIC_2026") != std::wstring::npos) {
            found = true;
            break;
        }
    }
    const double tClose0 = nowMs();
    pty->close();
    const double closeMs = nowMs() - tClose0;
    if (!found) {
        std::fprintf(stderr, "PTY write=%d rawOut (%zu bytes) escaped: ", wOk ? 1 : 0, rawOut.size());
        for (unsigned char ch : rawOut) {
            if (ch >= 0x20 && ch < 0x7F) std::fputc(ch, stderr);
            else std::fprintf(stderr, "\\x%02x", ch);
        }
        std::fputc('\n', stderr);
    }
    CHECK(found);
    CHECK(closeMs < 1000.0);
    std::printf("[PASS] testPtyRoundTrip (pty close=%.2f ms, rx=%zu B)\n", closeMs, rawOut.size());
}

void benchmarkThroughputAndMemory() {
    // 1) 10 MB 混合 ANSI 真彩 + 中文吞吐压测
    std::string unit = "\x1b[32m[INFO]\x1b[0m 2026-11-27 \x1b[38;2;97;175;239mmodule/worker\x1b[0m: "
                       "处理请求 id=123456 latency=0.42ms 中文混合日志测试\r\n";
    std::string payload;
    payload.reserve(10u * 1024u * 1024u + unit.size());
    while (payload.size() < 10u * 1024u * 1024u) {
        payload.append(unit);
    }

    el::terminal::TerminalModel benchModel({ .cols = 120, .rows = 40, .scrollback = 5000 });
    const double t0 = nowMs();
    benchModel.write(payload);
    benchModel.flushAllSync();
    const double elapsedMs = nowMs() - t0;
    const double mb = static_cast<double>(payload.size()) / (1024.0 * 1024.0);
    const double mbPerSec = mb / (elapsedMs / 1000.0);
    std::printf("[BENCH] 10MB mixed ANSI+CJK parse: %.2f MB in %.2f ms (%.1f MB/s)\n", mb, elapsedMs, mbPerSec);

    // 2) 分片时间片调度测试（模拟 10ms 帧预算）
    el::terminal::TerminalModel slicedModel({ .cols = 120, .rows = 40, .scrollback = 5000 });
    slicedModel.write(payload);
    int slices = 0;
    double maxSliceMs = 0.0;
    while (true) {
        const double s0 = nowMs();
        const bool more = slicedModel.drain(10.0);
        const double sMs = nowMs() - s0;
        if (sMs > maxSliceMs) maxSliceMs = sMs;
        ++slices;
        if (!more) break;
    }
    std::printf("[BENCH] 10MB time-sliced drain(10ms): %d slices, maxSlice=%.2f ms\n", slices, maxSliceMs);

    // 3) 10,000 行 x 120 列历史缓冲内存占用
    const size_t memBefore = currentPrivateOrRssBytes();
    {
        el::terminal::TerminalModel memModel({ .cols = 120, .rows = 40, .scrollback = 10000 });
        std::string line120(118, 'A');
        line120 += "\r\n";
        std::string batch;
        batch.reserve(line120.size() * 10050u);
        for (int i = 0; i < 10050; ++i) batch.append(line120);
        memModel.write(batch);
        memModel.flushAllSync();
        const size_t memAfter = currentPrivateOrRssBytes();
        const double deltaMb = static_cast<double>(memAfter > memBefore ? (memAfter - memBefore) : 0) / (1024.0 * 1024.0);
        std::printf("[BENCH] 10000x120 scrollback totalLines=%d deltaPrivateMem=%.2f MB (cellSize=%zu B)\n",
                    memModel.totalLines(), deltaMb, sizeof(el::terminal::Cell));
    }
}

}  // namespace

int main() {
    testVt500AndUtf8SplitChunks();
    testScrollingAltBufferAndReflow();
    testMonotonicSeqLineAndPasteSanitize();
    testSyncOutputAndKeyboard();
    testInsertDeleteCellsAndRowShrink();
    testExtendedVtKittySearchAndSerialize();
    testHardeningAndEdgeCases();
    testPtyRoundTrip();
    benchmarkThroughputAndMemory();
    if (gFailures > 0) {
        std::fprintf(stderr, "TERMINAL TESTS FAILED: %d\n", gFailures);
        return 1;
    }
    std::printf("ALL TERMINAL TESTS PASSED\n");
    return 0;
}
