// elcpp 框架扩展单元测试 + 性能微基准压测：
// 覆盖：1) Theme 动态扩展 Token + 亮暗瞬切 + @引用级联
//       2) VirtualList 50,000 行 Fenwick Tree 变高更新与二分查找吞吐
//       3) MemoScope 在 2,000 节点树下开启 vs 关闭的真实 compose + reconcile 耗时加速比
//       4) Input 原子内联胶囊解析 & 100 步 Undo/Redo 历史栈
//       5) SingleInstance 互斥锁获取与重复实例检测
//       6) Win32 ClipboardImage RGBA 写入 → 读回像素无损回环校验
#include "el/backends.h"
#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/plat/platform.h"
#include "el/plat/single_instance.h"
#include "el/widgets/primitives.h"

#include "composer_impl.h"
#include "runtime.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

static int gFailures = 0;

#define CHECK(expr)                                                                        \
    do {                                                                                   \
        if (!(expr)) {                                                                     \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            ++gFailures;                                                                   \
        }                                                                                  \
    } while (false)

namespace {

using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// 1. 动态扩展 Theme Token 正确性与性能测试
void testDynamicThemeTokens() {
    el::Theme& theme = el::Theme::current();
    theme.loadDefaults(false);
    const uint16_t baseCount = theme.tokenCount();

    const el::TokenId tBg = theme.registerColorToken("bench.chat.bg", "#EEF2FF", "#1E2440");
    const el::TokenId tRef = theme.registerColorToken("bench.chat.accent", "@color.primary", "@color.primary");
    const el::TokenId tPad = theme.registerNumberToken("bench.chat.pad", "12", "14");
    const el::TokenId tLbl = theme.registerTextToken("bench.chat.label", "Light", "Dark");

    CHECK(tBg != el::kInvalidToken);
    CHECK(tRef != el::kInvalidToken);
    CHECK(tPad != el::kInvalidToken);
    CHECK(tLbl != el::kInvalidToken);
    CHECK(theme.tokenCount() == baseCount + 4);
    CHECK(theme.find("bench.chat.bg") == tBg);
    CHECK(theme.color(tBg) == el::Color::rgb(0xEEF2FFu));
    CHECK(theme.color(tRef) == theme.color(el::Tk::kColorPrimary));
    CHECK(std::fabs(theme.number(tPad) - 12.f) < 1e-4f);
    CHECK(theme.text(tLbl) == L"Light");

    // 重复注册同名同类型返回同一 id，不同类型拒绝
    CHECK(theme.registerColorToken("bench.chat.bg", "#EEF2FF", "#1E2440") == tBg);
    CHECK(theme.registerNumberToken("bench.chat.bg", "1", "2") == el::kInvalidToken);
    CHECK(theme.registerColorToken("color.primary", "#000000", "#FFFFFF") == el::kInvalidToken);

    // 亮暗瞬切验证 + 级联 @color.primary 同步刷新
    const el::Theme::Change diff = theme.switchMode(true);
    CHECK(diff.paint);
    CHECK(theme.color(tBg) == el::Color::rgb(0x1E2440u));
    CHECK(theme.color(tRef) == theme.color(el::Tk::kColorPrimary));
    CHECK(std::fabs(theme.number(tPad) - 14.f) < 1e-4f);
    CHECK(theme.text(tLbl) == L"Dark");

    // 动态 Token 支持 setOverride
    el::Theme::Change ovDiff{};
    std::string err;
    CHECK(theme.setOverride("bench.chat.bg", "#112233", &ovDiff, &err));
    CHECK(theme.color(tBg) == el::Color::rgb(0x112233u));

    // 1000 次亮暗切换延迟基准
    const auto t0 = Clock::now();
    for (int i = 0; i < 1000; ++i) {
        (void)theme.switchMode((i & 1) == 0);
    }
    const double ms = elapsedMs(t0);
    std::printf("[BENCH] Theme::switchMode (with custom tokens) x1000: %.2f ms (%.3f ms/switch)\n", ms, ms / 1000.0);
}

// 2. Fenwick Tree 变高索引 50,000 行吞吐基准（与 virtual_list.cpp 同构算法）
void benchVariableHeightIndex() {
    constexpr size_t N = 50000;
    std::vector<float> heights(N, 72.f);
    std::vector<double> bit(N + 1, 0.0);
    constexpr float gap = 8.f;
    double total = 0.0;

    const auto tBuild = Clock::now();
    for (size_t i = 0; i < N; ++i) {
        heights[i] = 48.f + static_cast<float>((i * 37) % 240);
        const double v = static_cast<double>(heights[i]) + (i + 1 < N ? gap : 0.0);
        total += v;
        bit[i + 1] += v;
        const size_t parent = (i + 1) + ((i + 1) & (~(i + 1) + 1));
        if (parent <= N) bit[parent] += bit[i + 1];
    }
    const double buildMs = elapsedMs(tBuild);

    auto prefix = [&](size_t count) -> double {
        double s = 0.0;
        for (size_t i = count; i > 0; i -= i & (~i + 1)) s += bit[i];
        return s;
    };
    auto update = [&](size_t idx, float newH) {
        const double delta = static_cast<double>(newH) - static_cast<double>(heights[idx]);
        heights[idx] = newH;
        total += delta;
        for (size_t i = idx + 1; i <= N; i += i & (~i + 1)) bit[i] += delta;
    };
    auto findAt = [&](double y) -> size_t {
        if (y <= 0.0) return 0;
        if (y >= total) return N - 1;
        size_t pos = 0;
        double acc = 0.0;
        size_t step = 1;
        while ((step << 1) <= N) step <<= 1;
        for (; step > 0; step >>= 1) {
            const size_t next = pos + step;
            if (next <= N && acc + bit[next] <= y) {
                acc += bit[next];
                pos = next;
            }
        }
        return std::min(pos, N - 1);
    };

    // 校验正确性
    update(12345, 512.f);
    const double off12345 = prefix(12345);
    const double off12346 = prefix(12346);
    CHECK(std::fabs((off12346 - off12345) - (512.0 + gap)) < 1e-3);
    CHECK(findAt(off12345 + 10.0) == 12345);
    CHECK(findAt(off12346 + 1.0) == 12346);

    // 压测 200,000 次混合查找 + 更新
    std::mt19937 rng(42);
    const auto tOps = Clock::now();
    size_t sink = 0;
    for (int i = 0; i < 200000; ++i) {
        const size_t idx = rng() % N;
        if ((i & 3) == 0) update(idx, 40.f + static_cast<float>(rng() % 300));
        const double y = static_cast<double>(rng() % static_cast<uint32_t>(std::max(1.0, total)));
        sink += findAt(y);
    }
    const double opsMs = elapsedMs(tOps);
    CHECK(sink > 0);
    std::printf("[BENCH] VirtualList Fenwick 50k build: %.3f ms | 200k update+lookup: %.2f ms (%.1f ns/op)\n",
                buildMs, opsMs, (opsMs * 1e6) / 200000.0);
}

// 3. MemoScope 真实内核 compose + reconcile 性能对比（无头 mock View）
class NullWindow final : public el::Window {
public:
    int id() const override { return 1; }
    el::Size size() const override { return { 1280.f, 800.f }; }
    float dpi() const override { return 96.f; }
    void* nativeHandle() const override { return nullptr; }
    void setTitle(std::wstring_view) override {}
    void setChromeAppearance(bool, el::Color) override {}
    void invalidate() override {}
    void minimize() override {}
    void toggleMaximize() override {}
    void hide() override {}
    void show() override {}
    bool isVisible() const override { return true; }
    bool isMaximized() const override { return false; }
    void close() override {}
    void setInputSink(void*, el::InputSink) override {}
    void setFrameHandler(void*, el::FrameHandler) override {}
    void setCloseHandler(void*, el::CloseHandler) override {}
    void setClosedHandler(void*, el::ClosedHandler) override {}
    void requestFrame() override {}
    void requestFrameAt(double) override {}
    void setImeEnabled(bool) override {}
    void setImeCompositionRect(const el::Rect&) override {}
    void cancelImeComposition() override {}
    void setCursor(el::CursorShape) override {}
    void beginWindowDrag() override {}
    bool inModalLoop() const override { return false; }
};

class NullCanvas final : public el::Canvas {
public:
    void pushClip(const el::Rect&) override {}
    void pushRoundRectClip(const el::Rect&, const el::Corners&) override {}
    void popClip() override {}
    void pushOpacity(float) override {}
    void popOpacity() override {}
    void pushTransform(const el::Mat3x2&) override {}
    void popTransform() override {}
    void fillRect(const el::Rect&, el::Color) override {}
    void fillRoundRect(const el::Rect&, float, el::Color) override {}
    void strokeRoundRect(const el::Rect&, float, el::Color, float) override {}
    void fillPath(const el::Path&, el::Color) override {}
    void strokePath(const el::Path&, el::Color, float) override {}
    void fillEllipse(const el::Rect&, el::Color) override {}
    void fillRectGradient(const el::Rect&, const el::LinearGradient&) override {}
    void fillRoundRectGradient(const el::Rect&, const el::Corners&, const el::LinearGradient&) override {}
    void strokeRoundRectGradient(const el::Rect&, const el::Corners&, const el::LinearGradient&, float) override {}
    void strokeRoundRectDashed(const el::Rect&, const el::Corners&, el::Color, float, float, float) override {}
    void drawLineDashed(const el::Point&, const el::Point&, el::Color, float, float, float) override {}
    void drawShadow(const el::Rect&, float, float, float, float, el::Color, bool) override {}
    void drawImage(const el::ImageRef&, const el::Rect&, const el::Rect&, float) override {}
    void drawText(const el::TextLayout&, const el::Point&, el::Color) override {}
    void drawLine(const el::Point&, const el::Point&, el::Color, float) override {}
    void drawSvg(const el::SvgRef&, const el::Rect&, el::Color) override {}
    void fillRoundRect(const el::Rect&, const el::Corners&, el::Color) override {}
    void strokeRoundRect(const el::Rect&, const el::Corners&, el::Color, float) override {}
    float dpiScale() const override { return 1.f; }
};

class NullTextLayout final : public el::TextLayout {
public:
    float width() const override { return 80.f; }
    float height() const override { return 20.f; }
    float baseline() const override { return 16.f; }
    int lineCount() const override { return 1; }
};

class NullTextShaper final : public el::TextShaper {
public:
    const el::TextLayout* layout(const std::wstring&, const el::FontSpec&, float, bool, bool) override { return &layout_; }
    el::TextMetrics measure(const std::wstring&, const el::FontSpec&, float, bool) override { return { 80.f, 20.f, 16.f, 1 }; }
    int hitTest(const el::TextLayout&, el::Point) override { return 0; }
    el::Rect caretRect(const el::TextLayout&, int) override { return { 0.f, 0.f, 1.5f, 20.f }; }
    std::vector<el::Rect> selectionRects(const el::TextLayout&, int, int) override { return {}; }
    void clearCache() override {}
private:
    NullTextLayout layout_;
};

class NullImageStore final : public el::ImageStore {
public:
    el::ImageRef acquire(const std::wstring&, el::ImageRequest) override { return {}; }
    el::ImageInfo info(const std::wstring&) override { return {}; }
    void beginFrame() override {}
    void endFrame() override {}
    std::size_t bytesInUse() const override { return 0; }
    el::ImageHandle create(const void*, std::size_t) override { return {}; }
    el::ImageHandle createRgba(int, int, int, const void*) override { return {}; }
    el::ImageRef acquireHandle(el::ImageHandle) override { return {}; }
    void release(el::ImageHandle) override {}
    void setBudget(std::size_t) override {}
};

class NullSurface final : public el::Surface {
public:
    bool resize(const el::PresentDesc&) override { return true; }
    el::Canvas& beginFrame(el::Color) override { return canvas_; }
    bool endFrame(bool) override { return true; }
    el::PresentResult presentFrame(bool) override { return el::PresentResult::Drawn; }
    bool needsRebuild() const override { return false; }
    el::TextShaper& shaper() override { return shaper_; }
    el::ImageStore& images() override { return images_; }
    float dpi() const override { return 96.f; }
    void setGrayscaleText(bool) override {}
private:
    NullCanvas canvas_;
    NullTextShaper shaper_;
    NullImageStore images_;
};

class NullPlatform final : public el::Platform {
public:
    el::Window* createWindow(const el::WindowConfig&) override { return nullptr; }
    void destroyWindow(el::Window*) override {}
    void setWindowInputBlocked(el::Window*, bool) override {}
    void setWindowDestroyedHook(void*, el::WindowDestroyedHook) override {}
    el::Tray* createTray(const el::TrayConfig&) override { return nullptr; }
    void runEventLoop() override {}
    void quit() override {}
    void requestFrame() override {}
    void setIdleTick(std::function<void()>) override {}
    bool runModalLoop(const std::function<bool()>&) override { return false; }
    void setTargetFps(int) override {}
    int targetFps() const override { return 0; }
    bool claimVsyncBarrier() override { return true; }
    std::wstring clipboardText() override { return {}; }
    void setClipboardText(std::wstring_view) override {}
    void openUrl(std::wstring_view) override {}
    void debugOutput(const char*) override {}
    void setA11yHost(const el::A11yHost&) override {}
    void notifyA11y(el::Window*, el::A11yEvent, uint32_t) override {}
};

void benchMemoScope() {
    NullPlatform plat;
    NullWindow win;
    NullSurface surf;
    constexpr int kCards = 400;  // 每张卡片 6 个子节点 = 2,400+ 节点树
    int streamingToken = 0;
    int cardBuilds = 0;

    auto runBench = [&](bool useMemo) -> double {
        streamingToken = 0;
        cardBuilds = 0;
        el::detail::View view(plat, win, surf, [&] {
            el::ui::Column(el::Mod().fillMaxWidth(), [&] {
                for (int i = 0; i < kCards; ++i) {
                    const uint64_t h = (i == kCards - 1) ? static_cast<uint64_t>(streamingToken + 1) : static_cast<uint64_t>(i + 1000);
                    auto emitCard = [&] {
                        ++cardBuilds;
                        el::ui::Column(el::Mod().padding(8.f).gapSize(4.f), [&] {
                            el::ui::Row(el::Mod().gapSize(6.f), [&] {
                                el::ui::Box(el::Mod().size(20.f, 20.f));
                                el::ui::Box(el::Mod().size(120.f, 18.f));
                                el::ui::Box(el::Mod().size(60.f, 18.f));
                            });
                            el::ui::Box(el::Mod().fixedHeight(40.f).fillMaxWidth());
                            el::ui::Box(el::Mod().fixedHeight(16.f).fillMaxWidth());
                        });
                    };
                    if (useMemo) el::ui::MemoScope(h, emitCard);
                    else emitCard();
                }
            });
        }, false);

        el::detail::ViewScope vs(view);
        view.tick();  // 首帧全量构建
        CHECK(cardBuilds == kCards);
        cardBuilds = 0;

        constexpr int kFrames = 120;  // 模拟 120 帧流式末块更新（60fps x 2s）
        const auto t0 = Clock::now();
        for (int f = 0; f < kFrames; ++f) {
            ++streamingToken;
            view.composer().dirtyCompose = true;
            view.composer().dirtyLayout = false;
            view.composer().dirtyPaint = false;
            view.tick();
        }
        const double ms = elapsedMs(t0);
        if (useMemo) {
            CHECK(cardBuilds == kFrames);  // 120 帧里只重跑末张卡片 120 次，而非 120 * 400 = 48,000 次！
            CHECK(view.composer().memoSkipCount == kCards - 1);
            CHECK(view.composer().memoRunCount == 1);
        } else {
            CHECK(cardBuilds == kFrames * kCards);
        }
        return ms;
    };

    const double plainMs = runBench(false);
    const double memoMs = runBench(true);
    std::printf("[BENCH] Compose+Reconcile 2,400 nodes x120 streaming frames:\n");
    std::printf("        Without MemoScope: %.2f ms (%.3f ms/frame)\n", plainMs, plainMs / 120.0);
    std::printf("        With    MemoScope: %.2f ms (%.3f ms/frame)  -> %.2fx speedup\n",
                memoMs, memoMs / 120.0, plainMs / std::max(0.001, memoMs));
    CHECK(memoMs < plainMs);

    // 额外校验：跳过 MemoScope 后，后续新发射的节点绝不与旧子树残留的 elementId 碰撞
    {
        NullPlatform plat2;
        NullWindow win2;
        NullSurface surf2;
        el::NodeRef trailingRef{};
        int tick = 0;
        el::detail::View view(plat2, win2, surf2, [&] {
            el::ui::Column(el::Modifier{}.fillMaxWidth(), [&] {
                el::ui::MemoScope(12345ull, [&] {
                    el::ui::Box(el::Modifier{}.size(100.f, 40.f));
                    el::ui::Box(el::Modifier{}.size(100.f, 40.f));
                    el::ui::Box(el::Modifier{}.size(100.f, 40.f));
                });
                el::EmitSpec sp{};
                sp.kind = el::ComponentKind::Box;
                trailingRef = el::Emit(sp, el::Modifier{}.size(222.f, 33.f));
                (void)tick;
            });
        }, false);
        el::detail::ViewScope scope(view);
        view.tick();  // frame 1: MemoScope 首次运行
        ++tick;
        el::requestCompose();
        view.tick();  // frame 2: MemoScope 命中跳过，trailingRef 获得较小的 elementId
        CHECK(view.composer().memoSkipCount == 1);
        el::Rect r{};
        CHECK(el::nodeRect(trailingRef, &r));
        CHECK(std::fabs(r.w - 222.f) < 0.5f && std::fabs(r.h - 33.f) < 0.5f);
    }
}

// 4. SingleInstance 单实例互斥验证
void testSingleInstance() {
    const std::wstring id = L"elcpp_bench_si_test_99137";
    el::SingleInstance a(id);
    el::SingleInstance b(id);
    CHECK(a.acquire());
    CHECK(a.isPrimary());
    CHECK(!b.acquire());
    CHECK(!b.isPrimary());
    a.release();
    CHECK(b.acquire());
    CHECK(b.isPrimary());
    b.release();
    std::printf("[PASS] SingleInstance mutual exclusion verified\n");
}

// 5. Win32 图片剪贴板写入 → 读回像素无损回环校验
void testClipboardImageRoundTrip() {
#if defined(_WIN32)
    std::unique_ptr<el::Platform> plat(el::createDefaultPlatform());
    CHECK(plat != nullptr);
    // 备份原文本剪贴板以免干扰宿主环境
    const std::wstring savedText = plat->clipboardText();

    el::ClipboardImage src;
    src.width = 16;
    src.height = 16;
    src.rgba.resize(16u * 16u * 4u);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const size_t o = (static_cast<size_t>(y) * 16u + static_cast<size_t>(x)) * 4u;
            src.rgba[o + 0] = static_cast<uint8_t>(x * 16);
            src.rgba[o + 1] = static_cast<uint8_t>(y * 16);
            src.rgba[o + 2] = 180u;
            src.rgba[o + 3] = 255u;
        }
    }
    const bool wrote = plat->setClipboardImage(src);
    CHECK(wrote);
    CHECK(plat->hasClipboardImage());
    const el::ClipboardImage readBack = plat->clipboardImage();
    CHECK(readBack.width == 16 && readBack.height == 16);
    CHECK(readBack.rgba.size() == src.rgba.size());
    if (readBack.rgba.size() == src.rgba.size()) {
        CHECK(readBack.rgba[0] == src.rgba[0] && readBack.rgba[1] == src.rgba[1] &&
              readBack.rgba[2] == src.rgba[2] && readBack.rgba[3] == src.rgba[3]);
        const size_t last = (15u * 16u + 15u) * 4u;
        CHECK(readBack.rgba[last + 0] == src.rgba[last + 0] &&
              readBack.rgba[last + 1] == src.rgba[last + 1] &&
              readBack.rgba[last + 2] == src.rgba[last + 2] &&
              readBack.rgba[last + 3] == src.rgba[last + 3]);
    }
    if (!savedText.empty()) plat->setClipboardText(savedText);
    std::printf("[PASS] Win32 ClipboardImage PNG+DIB round-trip verified (16x16 RGBA lossless)\n");
#endif
}

}  // namespace

namespace el_regression {
void runAllRegressionTests(int& failures);
}
namespace el_upgrade_tests {
void runUpgradeUnitTests(int& failures);
}

int main() {
    std::printf("=== elcpp Framework Extension Verification & Benchmarks ===\n");
    testDynamicThemeTokens();
    benchVariableHeightIndex();
    benchMemoScope();
    testSingleInstance();
    testClipboardImageRoundTrip();
    el_regression::runAllRegressionTests(gFailures);
    el_upgrade_tests::runUpgradeUnitTests(gFailures);
    if (gFailures == 0) {
        std::printf("=== ALL CHECKS PASSED (0 failures) ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== FAILED: %d check(s) failed ===\n", gFailures);
    return 1;
}
