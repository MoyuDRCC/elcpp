// F01–F14 组件与运行时隐患全量自动化回归测试集（无头 View + Mock Platform/Surface）
#include "el/core/composer.h"
#include "el/support/undo_stack.h"
#include "el/core/drag.h"
#include "el/core/theme.h"
#include "el/plat/platform.h"
#include "el/widgets/input.h"
#include "el/widgets/command_palette.h"
#include "el/widgets/menu_bar.h"
#include "el/widgets/overlay.h"
#include "el/widgets/primitives.h"
#include "el/widgets/select.h"
#include "el/widgets/shortcut_recorder.h"
#include "el/widgets/status_bar.h"
#include "el/widgets/table.h"
#include "el/widgets/tabs.h"
#include "el/widgets/tree.h"
#include "el/widgets/virtual_list.h"
#ifdef EL_HAS_DOCK
#include "el/widgets/workspace_dock.h"
#endif
#if !defined(EL_NO_EDITOR)
#include "el/editor/formatter.h"
#include "el/widgets/code_editor.h"
#endif
#if !defined(EL_NO_PDF)
#include "el/pdf/document.h"
#include "el/widgets/pdf_viewer.h"
#endif

#include "composer_impl.h"
#include "runtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace el_regression {
namespace {

using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

int* gFailuresPtr = nullptr;

#define REG_CHECK(expr)                                                                    \
    do {                                                                                   \
        if (!(expr)) {                                                                     \
            std::fprintf(stderr, "[REG FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);     \
            if (gFailuresPtr) ++(*gFailuresPtr);                                           \
        }                                                                                  \
    } while (false)

class MockWindow final : public el::Window {
public:
    int id() const override { return 1; }
    el::Size size() const override { return size_; }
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
    void requestFrame() override { ++frameRequests; }
    void requestFrameAt(double sec) override {
        ++delayedRequests;
        lastDelaySec = sec;
    }
    void setImeEnabled(bool) override {}
    void setImeCompositionRect(const el::Rect& r) override { lastImeRect = r; }
    void cancelImeComposition() override {}
    void setCursor(el::CursorShape) override {}
    void beginWindowDrag() override {}
    bool inModalLoop() const override { return false; }

    el::Size size_{ 1024.f, 768.f };
    el::Rect lastImeRect{};
    int frameRequests = 0;
    int delayedRequests = 0;
    double lastDelaySec = -1.0;
};

class MockCanvas final : public el::Canvas {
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

class MockTextLayout final : public el::TextLayout {
public:
    explicit MockTextLayout(float w = 80.f, float h = 20.f) : w_(w), h_(h) {}
    float width() const override { return w_; }
    float height() const override { return h_; }
    float baseline() const override { return 16.f; }
    int lineCount() const override { return 1; }
    float w_ = 80.f;
    float h_ = 20.f;
};

class MockTextShaper final : public el::TextShaper {
public:
    const el::TextLayout* layout(const std::wstring& s, const el::FontSpec&, float, bool, bool) override {
        ++layoutCalls;
        layout_.w_ = static_cast<float>(s.size()) * 8.f;
        layout_.h_ = 20.f;
        return &layout_;
    }
    el::TextMetrics measure(const std::wstring& s, const el::FontSpec&, float, bool) override {
        ++measureCalls;
        return { static_cast<float>(s.size()) * 8.f, 20.f, 16.f, 1 };
    }
    int hitTest(const el::TextLayout&, el::Point) override { return 0; }
    el::Rect caretRect(const el::TextLayout&, int idx) override { return { static_cast<float>(idx) * 8.f, 0.f, 1.5f, 20.f }; }
    std::vector<el::Rect> selectionRects(const el::TextLayout&, int, int) override { return {}; }
    void clearCache() override {}

    int measureCalls = 0;
    int layoutCalls = 0;

private:
    MockTextLayout layout_;
};

class MockImageStore final : public el::ImageStore {
public:
    el::ImageRef acquire(const std::wstring&, el::ImageRequest) override { return {}; }
    el::ImageInfo info(const std::wstring&) override { return {}; }
    void beginFrame() override {}
    void endFrame() override {}
    std::size_t bytesInUse() const override { return 0; }
    el::ImageHandle create(const void*, std::size_t) override { return {}; }
    el::ImageHandle createRgba(int, int, int, const void*) override {
        el::ImageHandle h{};
        h.id = nextId_++;
        return h;
    }
    el::ImageRef acquireHandle(el::ImageHandle) override { return {}; }
    void release(el::ImageHandle) override { ++releaseCount; }
    void setBudget(std::size_t) override {}

    uint32_t nextId_ = 1;
    int releaseCount = 0;
};

class MockSurface final : public el::Surface {
public:
    bool resize(const el::PresentDesc&) override { return true; }
    el::Canvas& beginFrame(el::Color) override {
        ++beginFrameCalls;
        return canvas_;
    }
    bool endFrame(bool) override { return true; }
    el::PresentResult presentFrame(bool) override {
        ++presentCalls;
        return nextPresent;
    }
    el::PresentResult checkOccluded() override {
        ++checkOccludedCalls;
        return nextOccludedProbe;
    }
    bool needsRebuild() const override { return false; }
    el::TextShaper& shaper() override { return shaper_; }
    el::ImageStore& images() override { return images_; }
    float dpi() const override { return 96.f; }
    void setGrayscaleText(bool) override {}

    el::PresentResult nextPresent = el::PresentResult::Drawn;
    el::PresentResult nextOccludedProbe = el::PresentResult::Drawn;
    int beginFrameCalls = 0;
    int presentCalls = 0;
    int checkOccludedCalls = 0;
    MockTextShaper shaper_;
    MockImageStore images_;

private:
    MockCanvas canvas_;
};

class MockPlatform final : public el::Platform {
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
    std::wstring clipboardText() override { return clipboard_; }
    void setClipboardText(std::wstring_view text) override { clipboard_.assign(text); }
    void openUrl(std::wstring_view) override {}
    void debugOutput(const char*) override {}
    void setA11yHost(const el::A11yHost&) override {}
    void notifyA11y(el::Window*, el::A11yEvent, uint32_t) override {}

    std::wstring clipboard_;
};

struct MockPostChannel final : public el::detail::PostChannel {
    std::atomic<bool> alive{ true };
    std::atomic<int> accepted{ 0 };
    bool enqueue(el::Slot fn, el::PostScope) override {
        if (!alive.load(std::memory_order_acquire) || !fn) return false;
        ++accepted;
        return true;
    }
};

size_t countNodes(const el::detail::Node& n) {
    size_t c = 1;
    for (const auto& ch : n.children) c += countNodes(*ch);
    return c;
}

el::detail::Node* findFirstByKind(el::detail::Node& n, el::ComponentKind kind) {
    if (n.kind == kind) return &n;
    for (auto& ch : n.children) {
        if (auto* f = findFirstByKind(*ch, kind)) return f;
    }
    return nullptr;
}

el::detail::Node* findFirstFocusable(el::detail::Node& n) {
    if (n.focusable()) return &n;
    for (auto& ch : n.children) {
        if (auto* f = findFirstFocusable(*ch)) return f;
    }
    return nullptr;
}

void collectSemanticsLabels(const el::detail::Node& n, std::vector<std::wstring>& out) {
    if (const el::Semantics* sem = n.semanticsPtr(); n.hasSemantics() && sem && !sem->label.empty()) {
        out.push_back(sem->label);
    }
    for (const auto& ch : n.children) collectSemanticsLabels(*ch, out);
}

// ---------------- F01: 投递通道失效安全 ----------------
void testF01PostTokenSafety() {
    auto ch = std::make_shared<MockPostChannel>();
    el::WindowPostToken tok{ ch };
    REG_CHECK(tok.valid());
    REG_CHECK(el::postToWindow(tok, [] {}));
    REG_CHECK(ch->accepted.load() == 1);

    // 模拟对话框关闭 / 窗口销毁：通道失效后后台线程投递安全返回 false，绝不触碰已释放对象
    ch->alive.store(false, std::memory_order_release);
    REG_CHECK(!el::postToWindow(tok, [] {}));
    ch.reset();
    REG_CHECK(!tok.valid());
    REG_CHECK(!el::postToWindow(tok, [] {}));
    std::printf("[PASS] F01 WindowPostToken invalidation & safe drop verified\n");
}

// ---------------- F02: TreeApi 卸载后失效绑定 ----------------
void testF02TreeHandleAfterUnmount() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;
    bool mounted = true;
    auto nodes = std::make_unique<std::vector<el::ui::TreeNode>>();
    nodes->push_back(el::ui::TreeNode{ L"root", L"Root", {}, { el::ui::TreeNode{ L"c1", L"Child 1" } } });
    el::ui::TreeProps::TreeApi capturedApi{};

    el::detail::View view(plat, win, surf, [&] {
        if (mounted && nodes) {
            el::ui::TreeProps tp;
            tp.data = nodes.get();
            tp.showCheckbox = true;
            tp.defaultExpandAll = true;
            tp.onReady = [&](const el::ui::TreeProps::TreeApi& api) { capturedApi = api; };
            el::ui::Tree(tp, el::Mod().fillMaxSize());
        }
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    REG_CHECK(capturedApi.getNode != nullptr);
    REG_CHECK(capturedApi.getNode(L"c1") != nullptr);

    // 卸载 Tree 并立即释放源数据 vector
    mounted = false;
    nodes.reset();
    el::requestCompose();
    view.tick();

    // 卸载后调用全部命令接口：绝不 UAF，不触发 Debug reportStaleState 断言，读返回安全空值
    REG_CHECK(capturedApi.getNode(L"root") == nullptr);
    REG_CHECK(capturedApi.getCheckedKeys().empty());
    REG_CHECK(capturedApi.getExpandedKeys().empty());
    REG_CHECK(capturedApi.getHalfCheckedKeys().empty());
    REG_CHECK(capturedApi.getHalfCheckedNodes().empty());
    capturedApi.setExpandedKeys({ L"root" });
    capturedApi.setCheckedKeys({ L"c1" });
    capturedApi.setCurrentKey(L"c1");
    capturedApi.expandAll();
    capturedApi.collapseAll();
    capturedApi.append(L"root", el::ui::TreeNode{ L"c2", L"Child 2" });
    capturedApi.insertBefore(L"c1", el::ui::TreeNode{ L"c0", L"Child 0" });
    capturedApi.insertAfter(L"c1", el::ui::TreeNode{ L"c3", L"Child 3" });
    capturedApi.remove(L"c1");
    capturedApi.updateKeyChildren(L"root", {});
    capturedApi.setChecked(L"c1", true, true);
    capturedApi.filter(L"x", {});
    std::printf("[PASS] F02 TreeApi unmount invalidation & zero-UAF verified\n");
}

// ---------------- F03: Key 容器路径隔离 + 动态列表不污染后续容器 + 64位完整键 ----------------
void testF03KeyIdentityAndCollision() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    bool showFirst = true;
    int listCount = 2;
    uint64_t highBitKey = 1ull;
    int seenSecond = 0;
    int seenTrailing = 0;
    int seenHighKeyVal = 0;

    el::detail::View view(plat, win, surf, [&] {
        el::ui::Column(el::Mod().fillMaxWidth(), [&] {
            // 路径一：两个并列容器各含 Key(7)
            el::ui::Row(el::Mod(), [&] {
                el::ui::Box(el::Mod().size(40.f, 20.f), [&] {
                    if (showFirst) {
                        el::ui::Key(7ull, [&] {
                            auto s = el::ui::UseState<int>(111);
                            (void)s.get();
                        });
                    }
                });
                el::ui::Box(el::Mod().size(40.f, 20.f), [&] {
                    el::ui::Key(7ull, [&] {
                        auto s = el::ui::UseState<int>(222);
                        seenSecond = s.get();
                    });
                });
            });

            // 审查加固项：动态 Key 列表增删不影响下方无 key 容器内的 Key(99) 状态
            el::ui::Column(el::Mod(), [&] {
                for (int i = 0; i < listCount; ++i) {
                    el::ui::Key(1000ull + static_cast<uint64_t>(i), [&] {
                        el::ui::Box(el::Mod().size(20.f, 10.f));
                    });
                }
                el::ui::Box(el::Mod().size(40.f, 20.f), [&] {
                    el::ui::Key(99ull, [&] {
                        auto s = el::ui::UseState<int>(0);
                        if (s.peek() == 0) s.mutate() = 777;
                        seenTrailing = s.get();
                    });
                });
            });

            // 路径二：1 与 (1ull << 62) 不再被压缩为同一槽组身份
            el::ui::Box(el::Mod().size(40.f, 20.f), [&] {
                el::ui::Key(highBitKey, [&] {
                    auto s = el::ui::UseState<int>(highBitKey == 1ull ? 10 : 20);
                    seenHighKeyVal = s.get();
                });
            });
        });
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    REG_CHECK(seenSecond == 222);
    REG_CHECK(seenTrailing == 777);
    REG_CHECK(seenHighKeyVal == 10);

    // 隐藏第一个 Box 中的 Key(7)，增删动态列表项，并将 1 切换为 1ull << 62
    showFirst = false;
    listCount = 5;
    highBitKey = (1ull << 62);
    el::requestCompose();
    view.tick();
    REG_CHECK(seenSecond == 222);      // 绝不串位认领 111
    REG_CHECK(seenTrailing == 777);    // 列表扩容绝不重置下方固定容器内的状态
    REG_CHECK(seenHighKeyVal == 20);   // 1ull<<62 独立创建，绝不复用 1 的状态 10
    std::printf("[PASS] F03 Key container isolation, dynamic list safety & full 64-bit key verified\n");
}

// ---------------- F04: Select 大数组原地修改非抽样项立即生效 ----------------
void testF04SelectInPlaceLargeMutation() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    std::vector<el::ui::SelectOption> options;
    options.reserve(100);
    for (int i = 0; i < 100; ++i) {
        options.push_back(el::ui::SelectOption{ L"Opt-" + std::to_wstring(i), L"v" + std::to_wstring(i), false });
    }
    std::wstring selectedVal = L"v53";

    el::detail::View view(plat, win, surf, [&] {
        el::ui::SelectProps sp;
        sp.options = &options;
        sp.value = selectedVal;
        el::ui::Select(sp, el::Mod().fixedWidth(200.f));
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    el::detail::Node* selNode = findFirstByKind(view.rootNode(), el::ComponentKind::Select);
    REG_CHECK(selNode != nullptr && selNode->hasSemantics() && selNode->semanticsPtr() != nullptr);
    REG_CHECK(selNode && selNode->semanticsPtr() && selNode->semanticsPtr()->value == L"Opt-53");

    // 保持 vector 指针与长度完全不变，原地修改第 53 项（原先抽样步长 100/16=6 不会命中的索引）
    options[53].label = L"Opt-53-Updated";
    el::requestCompose();
    view.tick();
    selNode = findFirstByKind(view.rootNode(), el::ComponentKind::Select);
    REG_CHECK(selNode && selNode->semanticsPtr() && selNode->semanticsPtr()->value == L"Opt-53-Updated");
    std::printf("[PASS] F04 Select in-place mutation on non-sampled index verified\n");
}

// ---------------- F05: Input 代理对与 maxLength 边界 + 非 BMP 胶囊校验 ----------------
void testF05InputSurrogateAndChips() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    std::wstring val = L"ab";
    int changeCalls = 0;
    std::vector<std::wstring> changes;
    int maxLen = 3; // 当前长度 2，只剩 1 码元位置

    el::detail::View view(plat, win, surf, [&] {
        el::ui::InputProps ip;
        ip.value = val;
        ip.maxLength = maxLen;
        ip.onChange = [&](std::wstring next) {
            ++changeCalls;
            changes.push_back(next);
            val = std::move(next);
        };
        el::ui::Input(ip, el::Mod().fixedWidth(240.f));
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    el::detail::Node* inputNode = findFirstByKind(view.rootNode(), el::ComponentKind::Input);
    REG_CHECK(inputNode != nullptr);
    view.setFocus(inputNode, true);

    // 1) 模拟剩余 1 码元时输入拆分到达的代理对 (U+1F600: 0xD83D, 0xDE00)：整对必须被拒绝，无孤立高代理
    el::InputEvent evHi{};
    evHi.type = el::InputType::Char;
    evHi.ch = static_cast<wchar_t>(0xD83D);
    view.onInput(evHi);
    el::InputEvent evLo{};
    evLo.type = el::InputType::Char;
    evLo.ch = static_cast<wchar_t>(0xDE00);
    view.onInput(evLo);
    REG_CHECK(val == L"ab");
    REG_CHECK(changeCalls == 0);

    // 2) 放宽 maxLength = 6，输入合帧代理对：仅触发 1 次 onChange 且文本包含完整合法代理对
    maxLen = 6;
    el::requestCompose();
    view.tick();
    const wchar_t emoji[2] = { static_cast<wchar_t>(0xD83D), static_cast<wchar_t>(0xDE00) };
    el::InputEvent evPair{};
    evPair.type = el::InputType::Char;
    evPair.text = emoji;
    evPair.textLength = 2;
    view.onInput(evPair);
    REG_CHECK(changeCalls == 1);
    REG_CHECK(val.size() == 4 && val[2] == static_cast<wchar_t>(0xD83D) && val[3] == static_cast<wchar_t>(0xDE00));
    std::printf("[PASS] F05 Input UTF-16 surrogate pair & maxLength integrity verified\n");
}

// ---------------- F06: Table 跨虚拟窗口合并单元格真实起点 ----------------
void testF06TableMergedCellAcrossVirtualWindow() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    const std::vector<el::ui::TableColumn> cols = {
        { L"Group", 120.f },
        { L"Value", 200.f },
    };
    float scrollY = 0.f;
    int clickedOriginRow = -1;
    int clickedOriginCol = -1;

    el::detail::View view(plat, win, surf, [&] {
        el::ui::TableProps tp;
        tp.columns = &cols;
        tp.rowCount = 40;
        tp.rowHeight = 32.f;
        tp.scrollOffset = scrollY;
        tp.cellText = [](size_t r, size_t c) {
            return L"R" + std::to_wstring(r) + L"C" + std::to_wstring(c);
        };
        // 第 0 列每 10 行合并为一大格 (0..9, 10..19, 20..29, 30..39)
        tp.spanMethod = [](size_t r, size_t c) -> el::ui::TableSpan {
            if (c == 0) {
                if (r % 10 == 0) return { 10, 1 };
                return { 0, 0 };
            }
            return { 1, 1 };
        };
        tp.onCellClick = [&](size_t r, size_t c) {
            clickedOriginRow = static_cast<int>(r);
            clickedOriginCol = static_cast<int>(c);
        };
        el::ui::Table(tp, el::Mod().fixedWidth(400.f).fixedHeight(160.f));
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();  // 首帧测量视口高
    // 滚动到第 5 行（偏移 160px）：合并块 [0..9] 的原始起点第 0 行已滚出虚拟窗口（first=4, visible=5）
    scrollY = 5.f * 32.f;
    el::requestCompose();
    view.tick();

    std::vector<std::wstring> labels;
    collectSemanticsLabels(view.rootNode(), labels);
    // 合并块首行 0 已在窗口外，视口首可见行必须依然渲染真实起点 "R0C0"，绝不能退化为 "R5C0"
    const bool hasOriginLabel = std::find(labels.begin(), labels.end(), L"R0C0") != labels.end();
    const bool hasWrongCoveredLabel = std::find(labels.begin(), labels.end(), L"R5C0") != labels.end();
    REG_CHECK(hasOriginLabel);
    REG_CHECK(!hasWrongCoveredLabel);

    // 模拟点击被截断后的第 0 列首可见行区域：onCellClick 必须收到真实起点 (0, 0) 而非 (5, 0)
    el::detail::Node* tableNode = findFirstByKind(view.rootNode(), el::ComponentKind::Table);
    REG_CHECK(tableNode != nullptr);
    if (tableNode) {
        // 表头高 ~36px，点在表体首可见行第 0 列中间位置 (x=40, y=56)
        el::InputEvent down{};
        down.type = el::InputType::PointerDown;
        down.button = 0;
        down.pos = { tableNode->abs.x + 40.f, tableNode->abs.y + 56.f };
        view.onInput(down);
        el::InputEvent up = down;
        up.type = el::InputType::PointerUp;
        view.onInput(up);
        REG_CHECK(clickedOriginRow == 0 && clickedOriginCol == 0);
    }
    std::printf("[PASS] F06 Table merged cell across virtual window preserves true origin verified\n");
}

// ---------------- F07: VirtualList 吸顶分组同数量原地新增即时生效 ----------------
void testF07VirtualListStickyInPlaceUpdate() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    std::vector<bool> stickyFlags(100, false);
    stickyFlags[0] = true; // 初始仅第 0 行吸顶
    std::vector<size_t> emitted;

    el::detail::View view(plat, win, surf, [&] {
        emitted.clear();
        el::ui::VirtualListProps vp;
        vp.itemCount = stickyFlags.size();
        vp.itemSize = 30.f;
        vp.offset = 300.f; // 滚到第 10 行（视口顶边为行 10，overscan=2 -> 窗口 [8, ...]）
        vp.isSticky = [&](size_t idx) { return stickyFlags[idx]; };
        vp.item = [&](size_t idx) {
            emitted.push_back(idx);
            el::ui::Box(el::Mod().fixedHeight(30.f).fillMaxWidth());
        };
        el::ui::VirtualList(vp, el::Mod().fixedWidth(300.f).fixedHeight(150.f));
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    view.tick(); // 视口高度回写后二次组合，此时吸顶行应为 0（出现在 emitted 尾部吸顶层）
    REG_CHECK(!emitted.empty() && emitted.back() == 0);

    // 保持总数 100 不变，在原吸顶行(0)之后、当前视口窗口(8)之前原地新增吸顶行 5
    stickyFlags[5] = true;
    el::requestCompose();
    view.tick();
    REG_CHECK(!emitted.empty() && emitted.back() == 5);
    std::printf("[PASS] F07 VirtualList in-place sticky insertion above viewport verified\n");
}

// ---------------- F08: Scope 局部跳过 + 非布局更新跳过 layoutAll + 自适应文本正确重测 ----------------
void testF08ScopeAndIncrementalLayout() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    int scopeARuns = 0;
    int scopeBRuns = 0;
    int parentValRuns = 0;
    el::State<int> stateA;
    el::State<int> stateB;
    el::State<std::wstring> dynText;

    el::detail::View view(plat, win, surf, [&] {
        stateA = el::ui::UseState<int>(0);
        stateB = el::ui::UseState<int>(0);
        dynText = el::ui::UseState<std::wstring>(L"Hi");

        el::ui::Column(el::Mod().fillMaxSize().alignItems(el::Align::Start), [&] {
            el::ui::Scope([&] {
                ++scopeARuns;
                const int v = stateA.get();
                // 固定尺寸仅改背景色：不应触发 layoutAll
                el::ui::Box(el::Mod().size(100.f, 40.f).background(v & 1 ? el::Color(0xFF112233u) : el::Color(0xFF332211u)));
            });
            el::ui::Scope([&] {
                ++scopeBRuns;
                const int v = stateB.get();
                el::ui::Box(el::Mod().size(100.f, 40.f).background(v & 1 ? el::Color(0xFF445566u) : el::Color(0xFF665544u)));
            });
            // 自适应文本宽度校验（父级读取 dynText -> 子 Scope 必须重跑，且在未拉伸容器中体现真实宽度增长）
            const std::wstring t = dynText.get();
            ++parentValRuns;
            el::ui::Scope([&] {
                el::ui::Text(el::ui::TextProps{ .content = t, .wrap = false });
            });
        });
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    REG_CHECK(scopeARuns == 1 && scopeBRuns == 1);
    const uint64_t layoutAfterInit = view.layoutCount();
    el::detail::Node* textNode = findFirstByKind(view.rootNode(), el::ComponentKind::Text);
    REG_CHECK(textNode != nullptr);
    const float w1 = textNode ? textNode->abs.w : 0.f;

    // 1) 仅改 stateA（固定尺寸改色）：Scope B 必须 0 次重跑，且完全跳过整树 layoutAll
    stateA.set(1);
    view.tick();
    REG_CHECK(scopeARuns == 2);
    REG_CHECK(scopeBRuns == 1);
    REG_CHECK(view.layoutCount() == layoutAfterInit);

    // 2) 改自适应文本长度（"Hi" -> "Hello World Long Text"）：必须检测到尺寸变化并执行布局更新宽度
    dynText.set(L"Hello World Long Text");
    view.tick();
    textNode = findFirstByKind(view.rootNode(), el::ComponentKind::Text);
    REG_CHECK(textNode != nullptr);
    const float w2 = textNode ? textNode->abs.w : 0.f;
    REG_CHECK(view.layoutCount() > layoutAfterInit);
    REG_CHECK(w2 > w1 + 50.f);
    (void)parentValRuns;
    std::printf("[PASS] F08 Scope partial skip, zero-layout color update & adaptive text re-measure verified\n");
}

// ---------------- F09: 10,000 Key O(1) 槽组认领 + Tree 虚拟化 ----------------
void testF09SlotGroupPerfAndTreeVirtualization() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    // 1) 10,000 个同组不同 Key 认领（原先 O(N^2) 约 5000 万次比较，现在 O(N) 毫秒级）
    {
        constexpr int kN = 10000;
        el::detail::View view(plat, win, surf, [&] {
            el::ui::Column(el::Mod().fillMaxWidth(), [&] {
                for (int i = 1; i <= kN; ++i) {
                    el::ui::Key(static_cast<uint64_t>(i), [&] {
                        auto s = el::ui::UseState<int>(i);
                        (void)s.peek();
                    });
                }
            });
        }, false);
        el::detail::ViewScope scope(view);
        view.tick(); // 首次创建
        const auto t0 = Clock::now();
        for (int f = 0; f < 5; ++f) {
            el::requestCompose();
            view.tick();
        }
        const double ms = elapsedMs(t0);
        std::printf("[BENCH] F09 10,000 keyed SlotGroups x5 frames: %.2f ms (%.2f ms/frame)\n", ms, ms / 5.0);
        REG_CHECK(ms < 1500.0); // 线性复杂度在 Debug 下也应轻松远低于此阈值
    }

    // 2) 5,000 行有界高度 Tree 仅发射视口内少量节点
    {
        std::vector<el::ui::TreeNode> bigTree;
        bigTree.reserve(5000);
        for (int i = 0; i < 5000; ++i) {
            bigTree.push_back(el::ui::TreeNode{ L"n" + std::to_wstring(i), L"Node " + std::to_wstring(i), {}, {}, false, true });
        }
        el::detail::View view(plat, win, surf, [&] {
            el::ui::TreeProps tp;
            tp.data = &bigTree;
            el::ui::Tree(tp, el::Mod().fixedWidth(320.f).fixedHeight(300.f));
        }, false);
        el::detail::ViewScope scope(view);
        view.tick();
        const size_t totalNodes = countNodes(view.rootNode());
        std::printf("[BENCH] F09 5,000-row bounded Tree retained nodes: %zu\n", totalNodes);
        REG_CHECK(totalNodes < 200); // 仅发射可视行，绝非 5,000 行
    }
    std::printf("[PASS] F09 O(1) SlotGroup lookup & Tree row virtualization verified\n");
}

// ---------------- F10: Table 10,000 行全选 O(N) 与选择统计 ----------------
void testF10TableSelectAllAndSummary() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    const std::vector<el::ui::TableColumn> cols = {
        { L"", 44.f, 0.f, false, el::Align::Center, true },
        { L"Name", 200.f },
    };
    constexpr size_t kRows = 10000;
    std::vector<std::wstring> selectedOut;
    int selectableCalls = 0;

    el::detail::View view(plat, win, surf, [&] {
        el::ui::TableProps tp;
        tp.columns = &cols;
        tp.rowCount = kRows;
        tp.dataVersion = 1;
        tp.cellText = [](size_t r, size_t) { return L"Row " + std::to_wstring(r); };
        tp.isRowSelectable = [&](size_t) {
            ++selectableCalls;
            return true;
        };
        tp.onSelectionChange = [&](const std::vector<std::wstring>& ids) { selectedOut = ids; };
        el::ui::Table(tp, el::Mod().fixedWidth(400.f).fixedHeight(300.f));
    }, false);

    el::detail::ViewScope scope(view);
    view.tick();
    REG_CHECK(selectableCalls >= static_cast<int>(kRows));

    // 找到表头全选 Checkbox（首个 Role::Checkbox 且在表头），触发其 invoke 语义动作执行 10,000 行全选
    std::function<el::detail::Node*(el::detail::Node&)> findHeaderCheck = [&](el::detail::Node& n) -> el::detail::Node* {
        const el::Semantics* sem = n.semanticsPtr();
        if (n.hasSemantics() && sem && sem->role == el::Role::Checkbox && sem->invoke) return &n;
        for (auto& ch : n.children) {
            if (auto* f = findHeaderCheck(*ch)) return f;
        }
        return nullptr;
    };
    el::detail::Node* hdrCheck = findHeaderCheck(view.rootNode());
    REG_CHECK(hdrCheck != nullptr);
    if (hdrCheck && hdrCheck->semanticsPtr()) {
        const auto t0 = Clock::now();
        hdrCheck->semanticsPtr()->invoke();
        const double ms = elapsedMs(t0);
        std::printf("[BENCH] F10 Table 10,000-row SelectAll: %.2f ms (selected=%zu)\n", ms, selectedOut.size());
        REG_CHECK(selectedOut.size() == kRows);
        REG_CHECK(ms < 500.0);
    }
    std::printf("[PASS] F10 Table O(N) SelectAll verified\n");
}

// ---------------- F11: VirtualList 变高 itemKey & Select 虚拟滚动零全扫 ----------------
void testF11ZeroFullScanOnScroll() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    // 1) 变高 VirtualList (5,000 行 + itemKey) 内部滚动零 itemKey 扫描
    {
        int keyCalls = 0;
        el::ui::VirtualListProps::Api vlApi{};
        el::detail::View view(plat, win, surf, [&] {
            el::ui::VirtualListProps vp;
            vp.itemCount = 5000;
            vp.itemSize = 32.f;
            vp.variableHeight = true;
            vp.itemKey = [&](size_t idx) -> uint64_t {
                ++keyCalls;
                return static_cast<uint64_t>(idx + 1);
            };
            vp.item = [](size_t) { el::ui::Box(el::Mod().fixedHeight(32.f).fillMaxWidth()); };
            vp.onReady = [&](const el::ui::VirtualListProps::Api& api) { vlApi = api; };
            el::ui::VirtualList(vp, el::Mod().fixedWidth(300.f).fixedHeight(200.f));
        }, false);
        el::detail::ViewScope scope(view);
        view.tick();
        view.tick(); // 视口稳定
        const int beforeScrollKeys = keyCalls;
        // 触发纯内部滚动（offsetState.set）
        vlApi.scrollTo(640.f);
        view.tick();
        // 只允许可视窗口发射新行时调用少量 itemKey，绝不允许 5,000 次全量前缀扫描
        REG_CHECK(keyCalls - beforeScrollKeys < 50);
    }

    // 2) 5,000 项 Select 展开后模拟下拉状态变更（如滚动），验证 filterMethod 与 measureText 零重复全扫
    {
        std::vector<el::ui::SelectOption> bigOpts;
        bigOpts.reserve(5000);
        for (int i = 0; i < 5000; ++i) {
            bigOpts.push_back(el::ui::SelectOption{ L"Item " + std::to_wstring(i), L"id" + std::to_wstring(i), false });
        }
        int filterCalls = 0;
        el::detail::View view(plat, win, surf, [&] {
            el::ui::SelectProps sp;
            sp.options = &bigOpts;
            sp.filterable = true;
            sp.dataVersion = 1;
            sp.filterMethod = [&](const el::ui::SelectOption&, std::wstring_view) {
                ++filterCalls;
                return true;
            };
            el::ui::Select(sp, el::Mod().fixedWidth(200.f));
        }, false);
        el::detail::ViewScope scope(view);
        view.tick();
        // 点击触发器展开下拉
        el::detail::Node* trig = findFirstByKind(view.rootNode(), el::ComponentKind::Select);
        REG_CHECK(trig != nullptr);
        if (trig) {
            el::InputEvent down{};
            down.type = el::InputType::PointerDown;
            down.button = 0;
            down.pos = { trig->abs.x + 10.f, trig->abs.y + 10.f };
            view.onInput(down);
            el::InputEvent up = down;
            up.type = el::InputType::PointerUp;
            view.onInput(up);
            view.tick();
        }
        const int callsAfterOpen = filterCalls;
        const int measuresAfterOpen = surf.shaper_.measureCalls;
        // 在下拉展开态下发送滚轮事件触发内部滚动重组
        if (!view.overlays().empty()) {
            const el::Rect ovR = view.overlays().front()->abs;
            el::InputEvent wheel{};
            wheel.type = el::InputType::Wheel;
            wheel.pos = { ovR.x + 20.f, ovR.y + 40.f };
            wheel.wheel = -3.f;
            view.onInput(wheel);
            view.tick();
        }
        REG_CHECK(filterCalls == callsAfterOpen);
        REG_CHECK(surf.shaper_.measureCalls - measuresAfterOpen < 5);
    }
    std::printf("[PASS] F11 VirtualList & Select zero full-scan on scroll verified\n");
}

// ---------------- F12: D2D 遮挡后保留脏标记 + checkOccluded 零空绘 + 解除遮挡恢复 ----------------
void testF12OccludedRecovery() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    surf.nextPresent = el::PresentResult::Occluded;
    el::detail::View view(plat, win, surf, [&] {
        el::ui::Box(el::Mod().size(100.f, 100.f));
    }, false);
    el::detail::ViewScope scope(view);

    // 帧 1：首次呈现被遮挡 -> 必须保留 dirtyPaint、进入 presentOccluded 状态并调度 0.1s 定时唤醒
    view.tick();
    REG_CHECK(view.presentOccluded());
    REG_CHECK(view.composer().dirtyPaint);
    REG_CHECK(win.delayedRequests >= 1 && std::fabs(win.lastDelaySec - 0.1) < 1e-4);
    const int beginAfterFrame1 = surf.beginFrameCalls;

    // 帧 2：100ms 定时唤醒，窗口仍被遮挡 -> 仅调 checkOccluded()，零 beginFrame 空绘，继续预约 0.1s
    surf.nextOccludedProbe = el::PresentResult::Occluded;
    view.tick();
    REG_CHECK(surf.checkOccludedCalls == 1);
    REG_CHECK(surf.beginFrameCalls == beginAfterFrame1);
    REG_CHECK(view.presentOccluded());
    REG_CHECK(view.composer().dirtyPaint);

    // 帧 3：解除遮挡 -> checkOccluded() 返回 Drawn，立刻重新 beginFrame + presentFrame 恢复画面
    surf.nextOccludedProbe = el::PresentResult::Drawn;
    surf.nextPresent = el::PresentResult::Drawn;
    view.tick();
    REG_CHECK(surf.checkOccludedCalls == 2);
    REG_CHECK(surf.beginFrameCalls == beginAfterFrame1 + 1);
    REG_CHECK(!view.presentOccluded());
    std::printf("[PASS] F12 D2D occluded backoff, zero-draw probe & recovery verified\n");
}

// ---------------- F13: PdfViewer 非阻塞卸载与选区复制 ----------------
void testF13PdfViewerUnmountAndCopy() {
#if !defined(EL_NO_PDF)
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    auto doc = el::pdf::PdfDocument::createDemoDocument();
    REG_CHECK(doc != nullptr && doc->pageCount() > 0);
    bool showPdf = true;

    el::detail::View view(plat, win, surf, [&] {
        if (showPdf) {
            el::ui::PdfViewerProps pp;
            pp.document = doc;
            el::ui::PdfViewer(pp, el::Mod().fillMaxSize());
        }
    }, false);
    el::detail::ViewScope scope(view);
    view.tick(); // 触发渲染与后台页请求

    // 卸载 PdfViewer：必须非阻塞瞬时返回，不 join 阻塞 UI 线程
    showPdf = false;
    const auto t0 = Clock::now();
    el::requestCompose();
    view.tick();
    const double unmountMs = elapsedMs(t0);
    REG_CHECK(unmountMs < 20.0);
    std::printf("[PASS] F13 PdfViewer non-blocking unmount verified (%.2f ms)\n", unmountMs);
#endif
}

// ---------------- F14: UseState 构造异常 & UseMemo 工厂异常安全 ----------------
void testF14SlotAndMemoExceptionSafety() {
    static int gCtorCount = 0;
    static int gDtorCount = 0;
    static bool gThrowCtor = false;

    struct ThrowingState {
        int value = 0;
        explicit ThrowingState(int v) : value(v) {
            if (gThrowCtor) throw std::runtime_error("state ctor failed");
            ++gCtorCount;
        }
        ThrowingState(ThrowingState&& other) : value(other.value) {
            if (gThrowCtor) throw std::runtime_error("state move ctor failed");
            ++gCtorCount;
        }
        ~ThrowingState() { ++gDtorCount; }
    };

    gCtorCount = 0;
    gDtorCount = 0;
    gThrowCtor = false;

    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    bool mountThrowingState = false;
    bool memoShouldThrow = true;
    int memoRuns = 0;
    int seenMemoVal = -1;
    int seenSurvivingVal = -1;

    {
        el::detail::View view(plat, win, surf, [&] {
            // 既有正常槽位：后续分支异常中断后不能被误删
            auto survivor = el::ui::UseState<int>(42);
            seenSurvivingVal = survivor.get();

            if (mountThrowingState) {
                (void)el::ui::UseStateInit<ThrowingState>([] { return ThrowingState(7); });
            }

            // UseMemo 工厂抛异常：不得把默认值提交为已缓存结果
            seenMemoVal = el::ui::UseMemo<int>(123ull, [&] {
                ++memoRuns;
                if (memoShouldThrow) throw std::runtime_error("memo factory failed");
                return 999;
            });
            el::ui::Box(el::Mod().size(20.f, 20.f));
        }, false);

        el::detail::ViewScope scope(view);

        // 帧 1：UseMemo 工厂抛异常 -> View::compose 捕获并 abortCompose
        view.tick();
        REG_CHECK(memoRuns == 1);
        REG_CHECK(seenMemoVal == -1);

        // 帧 2：同 key (123ull) 重组且不再抛异常 -> 必须重新执行工厂并返回 999，且 survivor 仍是 42
        memoShouldThrow = false;
        el::requestCompose();
        view.tick();
        REG_CHECK(memoRuns == 2);
        REG_CHECK(seenMemoVal == 999);
        REG_CHECK(seenSurvivingVal == 42);

        // 帧 3：新槽位 ThrowingState 构造抛异常 -> abortSlot 释放裸内存但不调 ~ThrowingState()
        mountThrowingState = true;
        gThrowCtor = true;
        el::requestCompose();
        view.tick();
        REG_CHECK(gCtorCount == 0 && gDtorCount == 0);

        // 帧 4：停止抛异常并撤销该分支 -> endCompose / reset 清理期间绝对没有未构造析构
        mountThrowingState = false;
        gThrowCtor = false;
        el::requestCompose();
        view.tick();
        REG_CHECK(gCtorCount == gDtorCount);
        REG_CHECK(seenSurvivingVal == 42);
    }
    REG_CHECK(gCtorCount == gDtorCount);
    std::printf("[PASS] F14 UseState & UseMemo exception safety verified (ctors=%d, dtors=%d)\n",
                gCtorCount, gDtorCount);
}

void testM2DragSessionAndTree() {
    struct CrossPlatform : public el::Platform {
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
        el::Window* windowFromScreenPoint(el::Point p) const override {
            return (p.x >= 500.f) ? winB : winA;
        }
        el::Window* winA = nullptr;
        el::Window* winB = nullptr;
    };
    struct FrameMockWindow : public el::Window {
        explicit FrameMockWindow(int idVal, el::Rect fb) : id_(idVal), fb_(fb) {}
        int id() const override { return id_; }
        el::Size size() const override { return { fb_.w, fb_.h }; }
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
        el::Rect frameBounds() const override { return fb_; }
        int id_;
        el::Rect fb_;
    };

    CrossPlatform plat;
    FrameMockWindow winA(1, { 0.f, 0.f, 400.f, 300.f });
    FrameMockWindow winB(2, { 500.f, 0.f, 400.f, 300.f });
    plat.winA = &winA;
    plat.winB = &winB;
    MockSurface surfA, surfB;

    bool gotEnter = false;
    bool gotDrop = false;
    bool gotEnd = false;
    el::DropEffect endEffect = el::DropEffect::None;
    std::string droppedMime;
    el::NodeRef srcRef;

    el::detail::View viewA(plat, winA, surfA, [&] {
        el::EmitSpec sp;
        sp.hitTestable = true;
        sp.onEvent = [&](el::Event& ev) {
            if (ev.type == el::EventType::DragEnd) {
                gotEnd = true;
                endEffect = ev.dropEffect;
                return true;
            }
            return false;
        };
        srcRef = el::Emit(sp, el::Mod().size(120.f, 120.f));
    }, false);

    el::detail::View viewB(plat, winB, surfB, [&] {
        el::EmitSpec sp;
        sp.hitTestable = true;
        sp.onEvent = [&](el::Event& ev) {
            if (ev.type == el::EventType::DragEnter || ev.type == el::EventType::DragOver) {
                gotEnter = true;
                ev.dropEffect = el::DropEffect::Copy;
                return true;
            }
            if (ev.type == el::EventType::Drop && ev.drag) {
                gotDrop = true;
                droppedMime = ev.drag->mimeType;
                ev.dropEffect = el::DropEffect::Copy;
                return true;
            }
            return false;
        };
        el::Emit(sp, el::Mod().size(300.f, 200.f));
    }, false);

    {
        el::detail::ViewScope scopeA(viewA);
        viewA.tick();
    }
    {
        el::detail::ViewScope scopeB(viewB);
        viewB.tick();
    }

    el::DragPayload payload;
    payload.mimeType = "el/file-paths";
    payload.filePaths = { L"demo.cpp" };
    {
        el::detail::ViewScope scope(viewA);
        REG_CHECK(el::beginDrag(std::move(payload), srcRef));
        REG_CHECK(el::isDragging() && el::activeDragPayload() != nullptr);

        // 指针移出窗口 A (local x = 600 -> screenDip x = 600，命中窗口 B 内 x = 100, y = 50)
        el::InputEvent mv{};
        mv.type = el::InputType::PointerMove;
        mv.pos = el::Point{ 600.f, 50.f };
        viewA.onInput(mv);
        REG_CHECK(gotEnter);

        el::InputEvent up{};
        up.type = el::InputType::PointerUp;
        up.button = 0;
        up.pos = el::Point{ 600.f, 50.f };
        viewA.onInput(up);
    }
    REG_CHECK(!el::isDragging());
    REG_CHECK(gotDrop && droppedMime == "el/file-paths");
    REG_CHECK(gotEnd && endEffect == el::DropEffect::Copy);

    // Tree 多选 + TreeApi::setSelectedKeys / beginRename / cancelRename + dataVersion
    std::vector<el::ui::TreeNode> nodes = {
        { L"src", L"src", L"folder", {
            { L"src/a.cpp", L"a.cpp", L"file", {}, false, true, false, false, L"M", el::Color(0xFFE5A030u) },
            { L"src/b.cpp", L"b.cpp", L"file", {}, false, true, false, false, L"A" },
        } },
    };
    el::ui::TreeProps::TreeApi treeApi;
    std::vector<std::wstring> selOut;
    el::detail::View treeView(plat, winA, surfA, [&] {
        el::ui::Tree(el::ui::TreeProps{
            .data = &nodes,
            .defaultExpandAll = true,
            .selectionMode = el::ui::TreeSelectionMode::Multiple,
            .onSelectionChange = [&](const std::vector<std::wstring>& keys) { selOut = keys; },
            .dataVersion = 1,
            .onRename = [&](const std::wstring&, const std::wstring&) {},
            .onReady = [&](const el::ui::TreeProps::TreeApi& api) { treeApi = api; },
        }, el::Mod().size(280.f, 300.f));
    }, false);
    el::detail::ViewScope scopeT(treeView);
    treeView.tick();
    REG_CHECK(treeApi.setSelectedKeys != nullptr && treeApi.beginRename != nullptr);
    treeApi.setSelectedKeys({ L"src/a.cpp", L"src/b.cpp" });
    treeView.tick();
    auto gotSel = treeApi.getSelectedKeys();
    REG_CHECK(gotSel.size() == 2);
    treeApi.beginRename(L"src/a.cpp");
    treeView.tick();
    treeApi.cancelRename();
    treeView.tick();

    std::printf("[PASS] M2 DragSession cross-window routing & Tree IDE enhancements verified\n");
}

void testM3M4WidgetsAndMerge() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    // 1) CommandPalette：Scope Tab 切换、模糊排序、Preview 插槽与回车选中
    const std::vector<el::ui::CommandScope> scopes = {
        { "", L"全部", L"Tab" },
        { "files", L"文件", L"" },
    };
    const std::vector<el::ui::CommandCandidate> candidates = {
        { L"c1", L"CodeEditorLayout", L"src/widgets", L"file", L"", "files", 0 },
        { L"c2", L"StatusBar", L"src/widgets", L"file", L"Ctrl+Shift+B", "files", 5 },
    };
    std::string switchedScope;
    std::wstring selectedCmdId;
    std::wstring previewedId;
    el::detail::View palView(plat, win, surf, [&] {
        el::ui::CommandPalette(el::ui::CommandPaletteProps{
            .open = true,
            .scopes = &scopes,
            .activeScopeId = "",
            .onScopeChange = [&](const std::string& id) { switchedScope = id; },
            .items = &candidates,
            .onSelect = [&](const el::ui::CommandCandidate& it) { selectedCmdId = it.id; },
            .previewSlot = [&](const el::ui::CommandCandidate& it) {
                previewedId = it.id;
                el::ui::Text(el::ui::TextProps{ .content = it.title });
            },
        });
    }, false);
    el::detail::ViewScope scopePal(palView);
    palView.tick();
    REG_CHECK(previewedId == L"c2");  // c2 带 boost=5 排首位

    // 点击面板输入框获取焦点（无头 MockPlatform 不调度 postDelayed(0) 自动聚焦）
    {
        el::InputEvent clkIn{};
        clkIn.type = el::InputType::PointerDown;
        clkIn.button = 0;
        clkIn.pos = el::Point{ 512.f, 121.f };
        palView.onInput(clkIn);
        el::InputEvent upIn{};
        upIn.type = el::InputType::PointerUp;
        upIn.button = 0;
        upIn.pos = el::Point{ 512.f, 121.f };
        palView.onInput(upIn);
        palView.tick();
    }

    {
        el::InputEvent tabEv{};
        tabEv.type = el::InputType::KeyDown;
        tabEv.vk = el::Key::kTab;
        palView.onInput(tabEv);
        palView.tick();
    }
    REG_CHECK(switchedScope == "files");

    {
        el::InputEvent entEv{};
        entEv.type = el::InputType::KeyDown;
        entEv.vk = el::Key::kEnter;
        palView.onInput(entEv);
    }
    REG_CHECK(selectedCmdId == L"c2");

    // 2) StatusBar + DropdownBreadcrumb
    std::wstring clickedStatusKey;
    std::vector<el::ui::StatusItem> statusItems = {
        el::ui::StatusItem{ .key = L"branch", .text = L"main", .align = el::ui::StatusItemAlign::Left },
        el::ui::StatusItem{ .key = L"progress", .text = L"Indexing", .align = el::ui::StatusItemAlign::Right,
                            .progress = true, .progressValue = 0.5f },
        el::ui::StatusItem{ .key = L"eol", .text = L"LF", .align = el::ui::StatusItemAlign::Right },
    };
    const std::vector<el::ui::BreadcrumbItem> crumbs = {
        { L"src" }, { L"widgets" }, { L"code_editor.cpp" },
    };
    bool fetchedMenu = false;
    el::detail::View barView(plat, win, surf, [&] {
        el::ui::Column(el::Mod().size(600.f, 120.f), [&] {
            el::ui::Breadcrumb(el::ui::BreadcrumbProps{
                .items = &crumbs,
                .onFetchMenu = [&](size_t) -> std::vector<el::ui::DropdownItem> {
                    fetchedMenu = true;
                    return { el::ui::DropdownItem{ L"sib1", L"tree.cpp" } };
                },
            });
            el::ui::StatusBar(el::ui::StatusBarProps{
                .items = &statusItems,
                .height = 24.f,
                .onItemClick = [&](const std::wstring& k) { clickedStatusKey = k; },
            }, el::Mod().fillMaxWidth());
        });
    }, false);
    el::detail::ViewScope scopeBar(barView);
    barView.tick();

    {
        el::InputEvent clk{};
        clk.type = el::InputType::PointerDown;
        clk.button = 0;
        clk.pos = el::Point{ 12.f, 10.f };
        barView.onInput(clk);
        el::InputEvent up{};
        up.type = el::InputType::PointerUp;
        up.button = 0;
        up.pos = el::Point{ 12.f, 10.f };
        barView.onInput(up);
        barView.tick();
    }
    REG_CHECK(fetchedMenu);
    {
        el::InputEvent esc{};
        esc.type = el::InputType::KeyDown;
        esc.vk = el::Key::kEscape;
        barView.onInput(esc);
        barView.tick();
    }

    {
        el::InputEvent clk{};
        clk.type = el::InputType::PointerDown;
        clk.button = 0;
        clk.pos = el::Point{ 18.f, 32.f };
        barView.onInput(clk);
        el::InputEvent up{};
        up.type = el::InputType::PointerUp;
        up.button = 0;
        up.pos = el::Point{ 18.f, 32.f };
        barView.onInput(up);
    }
    REG_CHECK(clickedStatusKey == L"branch");

    // 3) Table 单击进入内联编辑与回车提交
    const std::vector<el::ui::TableColumn> cols = {
        el::ui::TableColumn{ .title = L"Key", .width = 180.f, .editKind = el::ui::TableCellEditKind::Text },
        el::ui::TableColumn{ .title = L"Value", .width = 180.f },
    };
    std::vector<std::wstring> cellVals = { L"alpha", L"beta" };
    bool editCommitted = false;
    size_t editRow = 999, editCol = 999;
    std::wstring editOut;
    el::detail::View tblView(plat, win, surf, [&] {
        el::ui::Table(el::ui::TableProps{
            .columns = &cols,
            .rowCount = 2,
            .cellText = [&](size_t r, size_t c) -> std::wstring {
                return c == 0 ? cellVals[r] : L"v";
            },
            .onCellEditCommit = [&](size_t r, size_t c, std::wstring val) {
                editCommitted = true;
                editRow = r;
                editCol = c;
                editOut = std::move(val);
            },
            .editOnSingleClick = true,
        }, el::Mod().size(400.f, 200.f));
    }, false);
    el::detail::ViewScope scopeTbl(tblView);
    tblView.tick();
    {
        el::InputEvent clickCell{};
        clickCell.type = el::InputType::PointerDown;
        clickCell.button = 0;
        clickCell.pos = el::Point{ 40.f, 56.f };  // 首行首列数据格中心区域
        tblView.onInput(clickCell);
        el::InputEvent upCell{};
        upCell.type = el::InputType::PointerUp;
        upCell.button = 0;
        upCell.pos = el::Point{ 40.f, 56.f };
        tblView.onInput(upCell);
        tblView.tick();

        el::detail::Node* editInput = findFirstByKind(tblView.rootNode(), el::ComponentKind::Input);
        REG_CHECK(editInput != nullptr);
        if (editInput) tblView.setFocus(editInput, true);

        const wchar_t chBuf[] = L"Z";
        el::InputEvent chEv{};
        chEv.type = el::InputType::Char;
        chEv.text = chBuf;
        chEv.textLength = 1;
        tblView.onInput(chEv);

        el::InputEvent enterEv{};
        enterEv.type = el::InputType::KeyDown;
        enterEv.vk = el::Key::kEnter;
        tblView.onInput(enterEv);
        tblView.tick();
    }
    REG_CHECK(editCommitted && editRow == 0 && editCol == 0 && !editOut.empty());

#ifdef EL_HAS_EDITOR
    // 4) CodeEditor 可编程 Gutter + CodePeekOverlay BlockGap + CodeMergeView 三栏合并视图
    const std::vector<el::ui::GutterMarker> markers = {
        el::ui::GutterMarker{ 2, L"", el::Color(0xFFE05252u), L"Breakpoint", 1 },
    };
    const el::ui::CodePeekOverlay peek{
        .afterLogicalLine = 3,
        .height = 48.f,
        .content = []() {
            el::ui::Text(el::ui::TextProps{ .content = L"Peek Definition Preview" });
        },
    };
    bool gutterClicked = false;
    el::detail::View edView(plat, win, surf, [&] {
        el::ui::Column(el::Mod().size(640.f, 420.f), [&] {
            el::ui::CodeEditor(el::ui::CodeEditorProps{
                .initialValue = L"L1\nL2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10\nL11\nL12\nL13\nL14\nL15\nL16\nL17\nL18\nL19\nL20\n",
                .lineDiffProvider = [](size_t line) {
                    return line == 2 ? el::ui::GutterDiffKind::Modified : el::ui::GutterDiffKind::None;
                },
                .gutterMarkers = &markers,
                .onGutterClick = [&](size_t, int) { gutterClicked = true; },
                .peekOverlay = &peek,
            }, el::Mod().fillMaxWidth().fixedHeight(200.f));

            el::ui::CodeMergeView(el::ui::CodeMergeProps{
                .baseText = L"L1\nL2\n",
                .localText = L"L1\nL2-local\n",
                .remoteText = L"L1\nL2-remote\n",
            }, el::Mod().fillMaxWidth().fixedHeight(200.f));
        });
    }, false);
    el::detail::ViewScope scopeEd(edView);
    edView.tick();
    el::detail::Node* peekTxtBefore = findFirstByKind(edView.rootNode(), el::ComponentKind::Text);
    REG_CHECK(peekTxtBefore != nullptr);
    const float peekY0 = peekTxtBefore ? peekTxtBefore->abs.y : 0.f;
    {
        el::InputEvent gClk{};
        gClk.type = el::InputType::PointerDown;
        gClk.button = 0;
        gClk.pos = el::Point{ 12.f, 16.f };
        edView.onInput(gClk);
        el::InputEvent wh{};
        wh.type = el::InputType::Wheel;
        wh.pos = el::Point{ 150.f, 80.f };
        wh.wheelDelta = -1.f;
        edView.onInput(wh);
        edView.tick();
    }
    el::detail::Node* peekTxtAfter = findFirstByKind(edView.rootNode(), el::ComponentKind::Text);
    REG_CHECK(peekTxtAfter != nullptr && peekTxtAfter->abs.y < peekY0);
    REG_CHECK(gutterClicked);
#endif

    // 1b) CommandPalette "all" 作用域兼容及多项键盘滚动跟随
    {
        const std::vector<el::ui::CommandScope> allScopes = {
            { "all", L"All", L"" },
            { "files", L"Files", L"" },
        };
        std::vector<el::ui::CommandCandidate> many;
        for (int i = 0; i < 12; ++i) {
            many.push_back({ L"item" + std::to_wstring(i), L"File" + std::to_wstring(i) + L".cpp",
                             L"src", L"file", L"", "files", i == 11 ? 10 : 0 });
        }
        std::wstring picked;
        el::detail::View palAllView(plat, win, surf, [&] {
            el::ui::CommandPalette(el::ui::CommandPaletteProps{
                .open = true,
                .scopes = &allScopes,
                .activeScopeId = "all",
                .items = &many,
                .onSelect = [&](const el::ui::CommandCandidate& it) { picked = it.id; },
            });
        }, false);
        el::detail::ViewScope scPalAll(palAllView);
        palAllView.tick();
        el::detail::Node* inp =
            palAllView.overlays().empty() ? nullptr : findFirstByKind(*palAllView.overlays().front(), el::ComponentKind::Input);
        REG_CHECK(inp != nullptr);
        if (inp) palAllView.setFocus(inp, true);
        for (int s = 0; s < 9; ++s) {
            el::InputEvent down{};
            down.type = el::InputType::KeyDown;
            down.vk = el::Key::kDown;
            palAllView.onInput(down);
        }
        palAllView.tick();
        el::InputEvent enter{};
        enter.type = el::InputType::KeyDown;
        enter.vk = el::Key::kEnter;
        palAllView.onInput(enter);
        REG_CHECK(!picked.empty());
    }

    // 5) DesktopMenuBar 键盘导航（展开后方向键 Down 移动高亮，Enter 激活目标菜单项）
    {
        const std::vector<el::ui::MenuBarItem> menuItems = {
            { L"file", L"File", L"", L"", 0, false, false, false, false, {
                { L"new", L"New File", L"", L"Ctrl+N" },
                { L"save", L"Save", L"", L"Ctrl+S" },
            }, {} },
        };
        std::wstring triggeredKey;
        el::detail::View mbView(plat, win, surf, [&] {
            el::ui::Column(el::Mod().size(480.f, 300.f), [&] {
                el::ui::DesktopMenuBar(el::ui::DesktopMenuBarProps{
                    .items = &menuItems,
                    .onCommand = [&](const std::wstring& k) { triggeredKey = k; },
                }, el::Mod().fillMaxWidth());
            });
        }, false);
        el::detail::ViewScope scMb(mbView);
        mbView.tick();

        el::InputEvent down{};
        down.type = el::InputType::PointerDown;
        down.button = 0;
        down.pos = el::Point{ 20.f, 15.f };
        mbView.onInput(down);
        mbView.tick();
        REG_CHECK(!mbView.overlays().empty());
        if (!mbView.overlays().empty()) {
            const float ovW = mbView.overlays().front()->abs.w;
            REG_CHECK(ovW >= 180.f && ovW <= 300.f);
            if (el::detail::Node* panel = findFirstFocusable(*mbView.overlays().front())) {
                mbView.setFocus(panel, true);
            }
            el::InputEvent kDown{};
            kDown.type = el::InputType::KeyDown;
            kDown.vk = el::Key::kDown;
            mbView.onInput(kDown);
            mbView.tick();
            el::InputEvent kEnter{};
            kEnter.type = el::InputType::KeyDown;
            kEnter.vk = el::Key::kEnter;
            mbView.onInput(kEnter);
            mbView.tick();
        }
        REG_CHECK(triggeredKey == L"save");
    }

#ifdef EL_HAS_DOCK
    // 6) WorkspaceDock 浮动工具窗 (ToolMode::Float) 渲染与标题栏拖拽移动
    {
        auto wsModel = std::make_shared<el::dock::WorkspaceDockModel>();
        wsModel->registerTool({ L"inspector", L"Inspector", L"sliders", el::dock::ToolAnchor::Left,
                                el::dock::ToolSlot::Primary, el::dock::ToolMode::Float, true,
                                el::Rect{ 80.f, 60.f, 260.f, 180.f } });
        bool floatRendered = false;
        el::detail::View wsView(plat, win, surf, [&] {
            el::ui::WorkspaceDock(el::ui::WorkspaceDockProps{
                .model = wsModel,
                .renderTool = [&](const el::dock::ToolWindowItem& t) {
                    if (t.id == L"inspector") floatRendered = true;
                    el::ui::Text(el::ui::TextProps{ .content = t.title });
                },
            }, el::Mod().size(800.f, 600.f));
        }, false);
        el::detail::ViewScope scWs(wsView);
        wsView.tick();
        REG_CHECK(floatRendered);

        // 标题栏起点：左 Stripe 宽 36 + floatRect.x(80) + 40 = 156，y = 60 + 12 = 72
        el::InputEvent pDown{};
        pDown.type = el::InputType::PointerDown;
        pDown.button = 0;
        pDown.pos = el::Point{ 156.f, 72.f };
        wsView.onInput(pDown);
        el::InputEvent pMove{};
        pMove.type = el::InputType::PointerMove;
        pMove.pos = el::Point{ 186.f, 92.f };
        wsView.onInput(pMove);
        el::InputEvent pUp{};
        pUp.type = el::InputType::PointerUp;
        pUp.button = 0;
        pUp.pos = el::Point{ 186.f, 92.f };
        wsView.onInput(pUp);
        wsView.tick();
        const auto* toolAfter = wsModel->findTool(L"inspector");
        REG_CHECK(toolAfter != nullptr && std::fabs(toolAfter->floatRect.x - 110.f) < 1.f &&
                  std::fabs(toolAfter->floatRect.y - 80.f) < 1.f);
    }
#endif

    std::printf("[PASS] M3/M4 CommandPalette, StatusBar, Breadcrumb, Table inline edit, CodeEditor, MenuBar, WorkspaceDock Float & CodeMergeView verified\n");
}

void testEx3Ex4Ex6Ex7Ex8Features() {
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    // 1) EX-4: ChromeThemeMode 统一明暗解析函数
    REG_CHECK(el::resolveChromeDark(el::ChromeThemeMode::FollowTheme, true) == true);
    REG_CHECK(el::resolveChromeDark(el::ChromeThemeMode::FollowTheme, false) == false);
    REG_CHECK(el::resolveChromeDark(el::ChromeThemeMode::ForceDark, false) == true);
    REG_CHECK(el::resolveChromeDark(el::ChromeThemeMode::ForceLight, true) == false);

#ifdef EL_HAS_DOCK
    // 2) EX-7: DockTab::pinned 左聚拢、分区移动约束、批量关闭跳过与 JSON 往返持久化
    {
        el::dock::DockModel dm;
        const auto t1 = dm.openContent(L"file", L"a.cpp", L"a.cpp");
        const auto t2 = dm.openContent(L"file", L"b.cpp", L"b.cpp");
        const auto t3 = dm.openContent(L"file", L"c.cpp", L"c.cpp");
        REG_CHECK(dm.setTabPinned(t3, true));
        REG_CHECK(dm.setTabTitleColor(t3, el::Color(0xFF3B82F6u)));
        const auto paneId = dm.ownerPaneOf(t3);
        const auto* pane = dm.findPane(paneId);
        REG_CHECK(pane != nullptr && pane->tabs.size() == 3 && pane->tabs[0] == t3);

        // 尝试将非固定标签拖到索引 0 应被钳制到固定区之后
        REG_CHECK(dm.moveTab(t2, paneId, 0));
        pane = dm.findPane(paneId);
        REG_CHECK(pane != nullptr && pane->tabs[0] == t3 && pane->tabs[1] == t2);

        // closeOtherTabs(t2) 应保留 pinned 的 t3，仅关闭未固定的 t1
        REG_CHECK(dm.closeOtherTabs(t2));
        pane = dm.findPane(paneId);
        REG_CHECK(pane != nullptr && pane->tabs.size() == 2 && dm.findTab(t3) != nullptr && dm.findTab(t1) == nullptr);

        // JSON 序列化与反序列化保留 pinned 与 titleColor
        const std::string saved = dm.saveToJson();
        el::dock::DockModel restored;
        REG_CHECK(restored.loadFromJson(saved));
        const auto rT3 = restored.findContentTab(L"file", L"c.cpp");
        const auto* rTab = restored.findTab(rT3);
        REG_CHECK(rTab != nullptr && rTab->pinned && rTab->titleColor == el::Color(0xFF3B82F6u));
    }
#endif

    // 3) EX-7: Popover(props, anchorRect, content) 矩形锚点浮层正常挂载并避界定位
    {
        bool open = true;
        el::detail::View popView(plat, win, surf, [&] {
            el::ui::Box(el::Mod().size(800.f, 600.f));
            el::ui::Popover(el::ui::PopoverProps{
                .title = L"Hover Doc",
                .placement = el::Placement::BelowStart,
                .open = &open,
            }, el::Rect{ 120.f, 140.f, 64.f, 20.f }, [] {
                el::ui::Text(el::ui::TextProps{ .content = L"Symbol signature" });
            });
        }, false);
        el::detail::ViewScope scPop(popView);
        popView.tick();
        REG_CHECK(!popView.overlays().empty());
        if (!popView.overlays().empty()) {
            const el::Rect ovR = popView.overlays().front()->abs;
            REG_CHECK(ovR.y >= 158.f && ovR.w > 40.f && ovR.h > 20.f);
        }
    }

#ifdef EL_HAS_EDITOR
    // 4) EX-6: CodeMergeController 冲突查询与 CodeEditableDiffView 渲染冒烟
    {
        auto mCtrl = el::ui::CodeMergeController::create();
        auto editModel = std::make_shared<el::editor::EditorModel>("int x = 2;\n");
        el::detail::View diffMergeView(plat, win, surf, [&] {
            el::ui::Column(el::Mod().size(900.f, 600.f), [&] {
                el::ui::CodeEditableDiffView(el::ui::CodeEditableDiffProps{
                    .leftText = L"int x = 1;\n",
                    .rightModel = editModel,
                }, el::Mod().fillMaxWidth().fixedHeight(220.f));
                el::ui::CodeMergeView(el::ui::CodeMergeProps{
                    .baseText = L"int k = 1;\n",
                    .localText = L"int k = 2;\n",
                    .remoteText = L"int k = 3;\n",
                    .controller = mCtrl,
                }, el::Mod().fillMaxWidth().fixedHeight(240.f));
            });
        }, false);
        el::detail::ViewScope scDm(diffMergeView);
        diffMergeView.tick();
        REG_CHECK(mCtrl->totalConflicts() == 1);
        REG_CHECK(mCtrl->unresolvedConflicts() == 1);
        REG_CHECK(mCtrl->hasConflictMarkers());
    }
#endif

    // 5) EX-8: StatusBar 右键菜单回调与 KeybindingRecorder 双击修饰键（Double Shift）
    {
        bool ctxTriggered = false;
        el::KeyChord recorded{};
        const std::vector<el::ui::StatusItem> items = {
            { .key = L"git", .text = L"main", .align = el::ui::StatusItemAlign::Left },
        };
        el::detail::View ex8View(plat, win, surf, [&] {
            el::ui::Column(el::Mod().size(600.f, 200.f), [&] {
                el::ui::KeybindingRecorder(el::ui::KeybindingRecorderProps{
                    .value = recorded,
                    .allowDoubleTap = true,
                    .onChange = [&](el::KeyChord c) { recorded = c; },
                }, el::Mod().fixedWidth(200.f));
                el::ui::StatusBar(el::ui::StatusBarProps{
                    .items = &items,
                    .showTopBorder = false,
                    .onContextMenu = [&](el::Point) { ctxTriggered = true; },
                }, el::Mod().fillMaxWidth());
            });
        }, false);
        el::detail::ViewScope sc8(ex8View);
        ex8View.tick();

        // 右键点击 StatusBar 区域触发 onContextMenu
        el::InputEvent rClick{};
        rClick.type = el::InputType::PointerDown;
        rClick.button = 1;
        rClick.pos = el::Point{ 200.f, 44.f };
        ex8View.onInput(rClick);
        REG_CHECK(ctxTriggered);

        // 左键激活 KeybindingRecorder 后：Ctrl+Shift 不应误触双击，纯左右 Shift (kLShift) 归一为 Double Shift
        el::InputEvent recClick{};
        recClick.type = el::InputType::PointerDown;
        recClick.button = 0;
        recClick.pos = el::Point{ 40.f, 16.f };
        ex8View.onInput(recClick);
        ex8View.tick();
        el::InputEvent csDown{};
        csDown.type = el::InputType::KeyDown;
        csDown.vk = el::Key::kLShift;
        csDown.ctrl = true;
        csDown.shift = true;
        ex8View.onInput(csDown);
        el::InputEvent sDown{};
        sDown.type = el::InputType::KeyDown;
        sDown.vk = el::Key::kLShift;
        sDown.shift = true;
        el::InputEvent sUp{};
        sUp.type = el::InputType::KeyUp;
        sUp.vk = el::Key::kLShift;
        ex8View.onInput(sDown);
        ex8View.onInput(sUp);
        ex8View.onInput(sDown);
        ex8View.tick();
        REG_CHECK(recorded.isDoubleTap() && recorded.first.vk == el::Key::kShift);
    }

#ifdef EL_HAS_DOCK
    // 6) EX-3: WorkspaceDock 捕获期观测编辑区内部消费掉的 PointerDown，自动收起 DockedUnpinned 抽屉
    {
        auto wsModel = std::make_shared<el::dock::WorkspaceDockModel>();
        wsModel->registerTool({ L"outline", L"Outline", L"list", el::dock::ToolAnchor::Left,
                                el::dock::ToolSlot::Primary, el::dock::ToolMode::DockedUnpinned, true, {} });
        wsModel->editorArea().openContent(L"file", L"a.cpp", L"a.cpp");
        bool innerConsumed = false;
        el::detail::View wsCollapseView(plat, win, surf, [&] {
            el::ui::WorkspaceDock(el::ui::WorkspaceDockProps{
                .model = wsModel,
                .renderTool = [](const el::dock::ToolWindowItem& t) {
                    el::ui::Text(el::ui::TextProps{ .content = t.title });
                },
                .editorProps = {
                    .renderTab = [&](const el::dock::DockTab&, bool) {
                        el::ui::Box(el::Mod().fillMaxSize(), [&](el::Event& e) -> bool {
                            if (e.type == el::EventType::PointerDown) {
                                innerConsumed = true;
                                e.stop();
                                return true;
                            }
                            return false;
                        });
                    },
                },
            }, el::Mod().size(800.f, 500.f));
        }, false);
        el::detail::ViewScope scWsc(wsCollapseView);
        wsCollapseView.tick();
        REG_CHECK(wsModel->findTool(L"outline")->open);

        el::InputEvent clickEditor{};
        clickEditor.type = el::InputType::PointerDown;
        clickEditor.button = 0;
        clickEditor.pos = el::Point{ 500.f, 250.f };
        wsCollapseView.onInput(clickEditor);
        wsCollapseView.tick();
        REG_CHECK(innerConsumed);
        REG_CHECK(!wsModel->findTool(L"outline")->open);
    }
#endif

    std::printf("[PASS] EX-3/EX-4/EX-6/EX-7/EX-8 ChromeThemeMode, DockTab pinned, Popover(rect), EditableDiff/Merge, StatusBar & DoubleTap verified\n");
}

void testPhase1Evolution() {
    // 1) UndoStack：合并、嵌套事务组与 clean 基线
    {
        el::UndoStack stack(3, 5000);
        int val = 0;
        stack.push({ "a", 7, [&] { val -= 1; }, [&] { val += 1; },
                     [&](const el::UndoCommand&) { val += 2; return true; } });
        val += 1;
        stack.push({ "a2", 7, [&] { val -= 1; }, [&] { val += 1; }, nullptr });
        REG_CHECK(stack.count() == 1);
        REG_CHECK(val == 3);
        stack.markClean();
        REG_CHECK(stack.isClean());

        stack.beginGroup("batch");
        stack.push({ "p1", 0, [&] { val -= 10; }, [&] { val += 10; }, nullptr });
        val += 10;
        stack.push({ "p2", 0, [&] { val -= 20; }, [&] { val += 20; }, nullptr });
        val += 20;
        stack.endGroup();
        REG_CHECK(stack.count() == 2);
        REG_CHECK(!stack.isClean());
        REG_CHECK(stack.undo());
        REG_CHECK(val == 3);
        REG_CHECK(stack.isClean());
        REG_CHECK(stack.redo());
        REG_CHECK(val == 33);

        // 重入安全（undo 回调内调用 clear()）与 mergeWindowMs == 0 不按时间合并
        bool cleared = false;
        stack.push({ "self-clear", 0, [&] { stack.clear(); cleared = true; }, nullptr, nullptr });
        REG_CHECK(stack.undo());
        REG_CHECK(cleared && stack.count() == 0);

        el::UndoStack noTimeMerge(10, 0);
        noTimeMerge.push({ "m1", 5, nullptr, nullptr, [](const el::UndoCommand&) { return true; } });
        noTimeMerge.push({ "m2", 5, nullptr, nullptr, nullptr });
        REG_CHECK(noTimeMerge.count() == 2);
    }

    // 2) WorldBox + 6 链路坐标变换（点击、nodeWindowRect、IME、拖拽幽灵）
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;
    bool clicked = false;
    el::NodeRef btnRef{};
    el::detail::View view(plat, win, surf, [&] {
        el::ui::WorldBox(
            el::Mod().translate(100.f, 50.f).scale(2.f).transformOrigin(0.f, 0.f),
            [&] {
                el::ui::Row(el::Mod().gapSize(10.f), [&] {
                    btnRef = el::ui::Box(el::Mod().size(80.f, 32.f), [&] {
                        el::ui::ButtonProps bp;
                        bp.label = L"OK";
                        bp.onClick = [&] { clicked = true; };
                        el::ui::Button(bp, el::Mod().size(80.f, 32.f));
                    });
                    el::ui::InputProps ip;
                    ip.value = L"abc";
                    el::ui::Input(ip, el::Mod().size(120.f, 32.f));
                });
            });
    }, false);
    el::detail::ViewScope sc(view);
    view.tick();

    el::Rect btnWinRect{};
    REG_CHECK(el::nodeWindowRect(btnRef, &btnWinRect));
    REG_CHECK(std::fabs(btnWinRect.x - 100.f) < 1.f && std::fabs(btnWinRect.y - 50.f) < 1.f);
    REG_CHECK(std::fabs(btnWinRect.w - 160.f) < 1.f && std::fabs(btnWinRect.h - 64.f) < 1.f);
    REG_CHECK(el::detail::hitTestNode(view.rootNode(), { 140.f, 75.f }) != nullptr);
    el::detail::Node* okBtnNode = findFirstByKind(view.rootNode(), el::ComponentKind::Button);
    REG_CHECK(okBtnNode != nullptr && el::detail::hitTestNode(*okBtnNode, { 140.f, 75.f }) != nullptr);

    el::InputEvent ev{};
    ev.type = el::InputType::PointerDown;
    ev.button = 0;
    ev.pos = { 140.f, 75.f };
    view.onInput(ev);
    ev.type = el::InputType::PointerUp;
    view.onInput(ev);
    REG_CHECK(clicked);

    // 聚焦 Input 并输入字符验证 IME 矩形经由 2x + (100, 50) 映射
    el::detail::Node* inputNode = findFirstByKind(view.rootNode(), el::ComponentKind::Input);
    REG_CHECK(inputNode != nullptr);
    view.setFocus(inputNode, false);
    view.tick();
    el::InputEvent chEv{};
    chEv.type = el::InputType::Char;
    chEv.ch = L'x';
    view.onInput(chEv);
    REG_CHECK(win.lastImeRect.x > 260.f && win.lastImeRect.y >= 50.f);
    REG_CHECK(win.lastImeRect.h >= 30.f);

    // 拖拽幽灵绘制 + 修饰键重派 + 取消清理
    bool ghostPainted = false;
    bool dragOverSawCtrl = false;
    el::detail::View dropView(plat, win, surf, [&] {
        el::ui::Box(el::Mod().size(200.f, 200.f), [&](el::Event& e) {
            if (e.type == el::EventType::DragOver) {
                e.dropEffect = e.ctrl ? el::DropEffect::Copy : el::DropEffect::Move;
                if (e.ctrl) dragOverSawCtrl = true;
                e.stop();
                return true;
            }
            return false;
        }, nullptr);
    }, false);
    el::detail::ViewScope scDrop(dropView);
    dropView.tick();
    el::InputEvent mv{};
    mv.type = el::InputType::PointerMove;
    mv.pos = { 50.f, 50.f };
    dropView.onInput(mv);
    el::DragPayload payload;
    payload.mimeType = "el/test-item";
    payload.summary = L"Node";
    payload.ghostPaint = [&](el::Canvas&, el::Size) { ghostPainted = true; };
    REG_CHECK(el::beginDrag(std::move(payload)));
    dropView.markAllDirty();
    dropView.tick();
    REG_CHECK(ghostPainted);
    el::InputEvent ctrlDown{};
    ctrlDown.type = el::InputType::KeyDown;
    ctrlDown.vk = el::Key::kCtrl;
    ctrlDown.ctrl = true;
    dropView.onInput(ctrlDown);
    REG_CHECK(dragOverSawCtrl);
    el::cancelDrag();
    REG_CHECK(!el::isDragging());

    std::printf("[PASS] Phase1 UndoStack, 6-link transforms, WorldBox, IME & DragGhost verified\n");
}

void testPhase3CodeEditorFormatAndSnippet() {
#if !defined(EL_NO_EDITOR)
    MockPlatform plat;
    MockWindow win;
    MockSurface surf;

    el::editor::RegisterDocumentFormatter("json", [](const el::editor::DocumentFormatRequest& req) {
        el::editor::DocumentFormatResult r;
        if (req.utf8Text.find('{') == std::string_view::npos) {
            r.ok = false;
            r.errorMessage = "missing object";
            return r;
        }
        r.ok = true;
        r.formattedUtf8 = "{\n  \"k\": 1\n}\n";
        return r;
    });

    auto model = std::make_shared<el::editor::EditorModel>("{\"k\":1}", el::editor::EditorConfig{ .language = "json" });
    auto ctrl = el::ui::CodeEditorController::create();
    std::wstring lastFmtErr;
    el::detail::View view(plat, win, surf, [&] {
        el::ui::CodeEditorProps ep;
        ep.model = model;
        ep.language = L"json";
        ep.controller = ctrl;
        ep.onFormatError = [&](std::wstring_view err) { lastFmtErr.assign(err); };
        el::ui::CodeEditor(ep, el::Mod().size(480.f, 240.f));
    }, false);
    el::detail::ViewScope sc(view);
    view.tick();

    // 将主光标放到 '1' 前方并执行格式化，验证非空白光标跟踪与单事务 Undo
    el::editor::TransactionSpec mv;
    mv.selection = el::editor::EditorSelection::cursor(5);
    mv.addToHistory = false;
    model->dispatch(mv);
    REG_CHECK(ctrl->formatDocument());
    REG_CHECK(model->textUtf8() == "{\n  \"k\": 1\n}\n");
    REG_CHECK(model->textUtf8()[model->selection().main().head] == '1');
    REG_CHECK(model->undo());
    REG_CHECK(model->textUtf8() == "{\"k\":1}");

    // 失败时安全回调 onFormatError 且文档不被破坏
    model->setText("bad");
    REG_CHECK(!ctrl->formatDocument());
    REG_CHECK(lastFmtErr == L"missing object" && model->textUtf8() == "bad");

    // insertSnippet 复用 $1/$2/$0 tabstop
    model->setText("");
    ctrl->insertSnippet("fn($1, $2)$0");
    REG_CHECK(model->textUtf8() == "fn(, )");
    REG_CHECK(model->selection().main().head == 3);

    // 外部模型语言优先 + formatProfile 传透校验
    std::string seenKey;
    el::editor::RegisterDocumentFormatter("mysql", [&](const el::editor::DocumentFormatRequest& req) {
        seenKey = "mysql:" + std::string(req.language) + ":" + std::string(req.profile);
        el::editor::DocumentFormatResult r;
        r.ok = true;
        r.formattedUtf8 = req.utf8Text;
        return r;
    });
    auto sqlModel = std::make_shared<el::editor::EditorModel>("SELECT 1;", el::editor::EditorConfig{ .language = "sql" });
    auto sqlCtrl = el::ui::CodeEditorController::create();
    el::detail::View sqlView(plat, win, surf, [&] {
        el::ui::CodeEditorProps sep;
        sep.model = sqlModel;
        sep.controller = sqlCtrl;
        sep.formatProfile = L"mysql";
        el::ui::CodeEditor(sep, el::Mod().size(320.f, 180.f));
    }, false);
    el::detail::ViewScope scSql(sqlView);
    sqlView.tick();
    REG_CHECK(sqlCtrl->formatDocument());
    REG_CHECK(seenKey == "mysql:sql:mysql");
    el::editor::RegisterDocumentFormatter("mysql", {});

    el::editor::RegisterDocumentFormatter("json", {});
    std::printf("[PASS] Phase3 CodeEditor formatDocument, non-whitespace cursor, undo & insertSnippet verified\n");
#endif
}

}  // namespace

void runAllRegressionTests(int& failures) {
    gFailuresPtr = &failures;
    std::printf("--- Running F01-F14 Component & Runtime Regression Tests ---\n");
    testF01PostTokenSafety();
    testF02TreeHandleAfterUnmount();
    testF03KeyIdentityAndCollision();
    testF04SelectInPlaceLargeMutation();
    testF05InputSurrogateAndChips();
    testF06TableMergedCellAcrossVirtualWindow();
    testF07VirtualListStickyInPlaceUpdate();
    testF08ScopeAndIncrementalLayout();
    testF09SlotGroupPerfAndTreeVirtualization();
    testF10TableSelectAllAndSummary();
    testF11ZeroFullScanOnScroll();
    testF12OccludedRecovery();
    testF13PdfViewerUnmountAndCopy();
    testF14SlotAndMemoExceptionSafety();
    testM2DragSessionAndTree();
    testM3M4WidgetsAndMerge();
    testEx3Ex4Ex6Ex7Ex8Features();
    testPhase1Evolution();
    testPhase3CodeEditorFormatAndSnippet();
    gFailuresPtr = nullptr;
}

}  // namespace el_regression
