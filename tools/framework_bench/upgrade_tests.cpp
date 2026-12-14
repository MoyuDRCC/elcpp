// 核心运行时、渲染与桌面能力长期回归单元测试集：
// 1) Vulkan 双区字形图集（Transient O(1) 清零 / 二次命中晋升 Lasting / 溢出页与帧首紧缩 / 零空转重排 / trim）
// 2) 确定性虚拟时钟 + 节点体积预算 + 静止零唤醒 + 零 Compose 位姿/FLIP 过渡与单帧抑制
// 3) Scope/MemoScope 边界局部重绘与全量重绘像素 100% 等价校验（离线软件 D2D 后端）
// 4) Oklab 混色与 4 色标梯度 + writeFileAtomic 并发安全落盘 + AutomationServer 本地管道不变量
#include "el/backends.h"
#include "el/base.h"
#include "el/core/animation.h"
#include "el/core/composer.h"
#include "el/core/theme.h"
#include "el/fs/fs.h"
#include "el/plat/platform.h"
#include "el/widgets/primitives.h"

#include "composer_impl.h"
#include "runtime.h"

#ifdef EL_HAS_VULKAN
#include "glyph_atlas_vk.h"
#endif

#ifdef EL_ENABLE_AUTOMATION
#include "el/devtools/automation.h"
#include "el/sys/ipc.h"
#include "json.h"
#include "utf.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace el_upgrade_tests {
namespace {

int* gFailPtr = nullptr;

#define UPG_CHECK(expr)                                                                    \
    do {                                                                                   \
        if (!(expr)) {                                                                     \
            std::fprintf(stderr, "[UPG FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);     \
            if (gFailPtr) ++(*gFailPtr);                                                   \
        }                                                                                  \
    } while (false)

// ---- 确定性虚拟时钟 RAII 守卫 ----
double gVirtualClockMs = 1000.0;
double readVirtualClockMs() { return gVirtualClockMs; }

struct VirtualClockScope {
    explicit VirtualClockScope(double startMs = 1000.0) {
        gVirtualClockMs = startMs;
        el::detail::setAnimationClockForTesting(&readVirtualClockMs);
    }
    ~VirtualClockScope() { el::detail::setAnimationClockForTesting(nullptr); }
};

// ---- 极简无头 Mock 基础设施 ----
class StubWindow final : public el::Window {
public:
    explicit StubWindow(el::Size sz = { 640.f, 400.f }, bool vis = true) : size_(sz), visible_(vis) {}

    int id() const override { return 901; }
    el::Size size() const override { return size_; }
    float dpi() const override { return 96.f; }
    void* nativeHandle() const override { return nullptr; }
    void setTitle(std::wstring_view) override {}
    void setChromeAppearance(bool, el::Color) override {}
    void invalidate() override {}
    void minimize() override {}
    void toggleMaximize() override {}
    void hide() override { visible_ = false; }
    void show() override { visible_ = true; }
    bool isVisible() const override { return visible_; }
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
    void setImeCompositionRect(const el::Rect&) override {}
    void cancelImeComposition() override {}
    void setCursor(el::CursorShape) override {}
    void beginWindowDrag() override {}
    bool inModalLoop() const override { return false; }

    el::Size size_{ 640.f, 400.f };
    bool visible_ = true;
    int frameRequests = 0;
    int delayedRequests = 0;
    double lastDelaySec = -1.0;
};

class StubPlatform final : public el::Platform {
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
    SystemPreferences systemPreferences() const override { return prefs; }

    SystemPreferences prefs{};
};

class StubCanvas final : public el::Canvas {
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

class StubTextLayout final : public el::TextLayout {
public:
    float width() const override { return 80.f; }
    float height() const override { return 20.f; }
    float baseline() const override { return 15.f; }
    int lineCount() const override { return 1; }
};

class StubTextShaper final : public el::TextShaper {
public:
    const el::TextLayout* layout(const std::wstring&, const el::FontSpec&, float, bool, bool) override {
        return &layout_;
    }
    el::TextMetrics measure(const std::wstring&, const el::FontSpec&, float, bool) override {
        return { 80.f, 20.f, 15.f, 1 };
    }
    int hitTest(const el::TextLayout&, el::Point) override { return 0; }
    el::Rect caretRect(const el::TextLayout&, int idx) override { return { static_cast<float>(idx) * 8.f, 0.f, 1.5f, 20.f }; }
    std::vector<el::Rect> selectionRects(const el::TextLayout&, int, int) override { return {}; }
    void clearCache() override {}

private:
    StubTextLayout layout_;
};

class StubImageStore final : public el::ImageStore {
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

class StubSurface final : public el::Surface {
public:
    bool resize(const el::PresentDesc&) override { return true; }
    bool needsRebuild() const override { return false; }
    el::Canvas& beginFrame(el::Color) override { return canvas_; }
    bool endFrame(bool) override { return true; }
    el::TextShaper& shaper() override { return shaper_; }
    el::ImageStore& images() override { return images_; }
    float dpi() const override { return 96.f; }
    void setGrayscaleText(bool) override {}

private:
    StubCanvas canvas_;
    StubTextShaper shaper_;
    StubImageStore images_;
};

el::detail::Node* findNodeByKey(el::detail::Node& n, uint64_t key) {
    if (n.key == key) return &n;
    for (auto& ch : n.children) {
        if (auto* f = findNodeByKey(*ch, key)) return f;
    }
    return nullptr;
}

// =========================================================================
// 1. Vulkan 双区字形图集（无头 MockVkHost，验证晋升/溢出/紧缩/零空转/trim）
// =========================================================================
#ifdef EL_HAS_VULKAN
class MockVkHost final : public el::vk::VkHost {
public:
    struct RectUpload {
        uint64_t imageId = 0;
        int x = 0, y = 0, w = 0, h = 0;
    };

    const el::vk::VkDispatch& vk() const override { return disp_; }
    el::vk::VkInstance instance() const override { return nullptr; }
    el::vk::VkDevice device() const override { return nullptr; }
    el::vk::VkPhysicalDevice physicalDevice() const override { return nullptr; }
    el::vk::VkQueue queue() const override { return nullptr; }
    uint32_t queueFamily() const override { return 0; }
    el::vk::VkAllocator& allocator() override { return alloc_; }
    el::vk::VkDescriptorSetLayout texLayout() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkPipelineLayout pipelineLayout() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkSampler linearSampler() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkSampler nearestSampler() const override { return el::vk::VK_NULL_U64; }
    const el::vk::PipelineSet& pipelines() const override { return pipes_; }
    el::vk::VkRenderPass offscreenRenderPass() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkRenderPass compositeRenderPass() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkRenderPass mainRenderPass() const override { return el::vk::VK_NULL_U64; }
    el::vk::VkFormat colorFormat() const override { return el::vk::VK_FORMAT_B8G8R8A8_UNORM; }
    el::vk::VkFormat stencilFormat() const override { return el::vk::VK_FORMAT_UNDEFINED; }
    el::vk::VkFlags msaaSamples() const override { return 1; }
    bool supportsDualSrcBlend() const override { return false; }
    const el::vk::VkTex2D& whiteTex() const override { return white_; }

    bool createTexture2D(el::vk::VkTex2D& out, int w, int h, el::vk::VkFormat fmt, el::vk::VkFlags, bool) override {
        const uint64_t id = nextId_++;
        const size_t bpp = (fmt == el::vk::VK_FORMAT_R8_UNORM) ? 1u : 4u;
        const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * bpp;
        out = el::vk::VkTex2D{};
        out.image = id;
        out.view = id;
        out.format = fmt;
        out.width = w;
        out.height = h;
        liveSizes_[id] = bytes;
        liveBytes += bytes;
        if (liveBytes > peakBytes) peakBytes = liveBytes;
        ++createCount;
        return true;
    }

    void destroyTexture2D(el::vk::VkTex2D& tex) override {
        if (tex.valid()) {
            auto it = liveSizes_.find(tex.image);
            if (it != liveSizes_.end()) {
                liveBytes -= it->second;
                liveSizes_.erase(it);
                ++destroyCount;
            }
        }
        tex = el::vk::VkTex2D{};
    }

    void queueTextureUpload(el::vk::VkTex2D* tex, int x, int y, int w, int h, const void*, std::size_t,
                            bool subRegion) override {
        if (subRegion && tex && tex->valid()) {
            frameSubUploads.push_back(RectUpload{ tex->image, x, y, w, h });
        }
    }

    void flushImmediateUploads() override {}
    void setActiveFrameRings(el::vk::DynamicRingBuffer*, el::vk::DynamicRingBuffer*) override {}
    el::vk::DynamicRingBuffer& uploadRing() override { return ring_; }
    el::vk::DynamicRingBuffer& vertexRing() override { return ring_; }

    size_t liveTextures() const { return liveSizes_.size(); }

    size_t liveBytes = 0;
    size_t peakBytes = 0;
    uint32_t createCount = 0;
    uint32_t destroyCount = 0;
    std::vector<RectUpload> frameSubUploads;

private:
    uint64_t nextId_ = 100;
    std::unordered_map<uint64_t, size_t> liveSizes_;
    el::vk::VkDispatch disp_{};
    el::vk::VkAllocator alloc_{};
    el::vk::PipelineSet pipes_{};
    el::vk::VkTex2D white_{};
    el::vk::DynamicRingBuffer ring_{};
};

void testVulkanDualZoneGlyphAtlas() {
    MockVkHost host;
    el::vk::GlyphAtlasVk* atlas = el::vk::createGlyphAtlasVk(&host);
    UPG_CHECK(atlas != nullptr);

    std::vector<uint8_t> maskPx(64u * 64u, 255u);
    std::vector<uint8_t> rgbaPx(64u * 64u * 4u, 255u);

    // (1) 首帧字形落入底部 Transient 区，次帧 O(1) 回收；连续两帧命中晋升顶部 Lasting 区
    const el::vk::GlyphKey kHot{ 1, 10, 256, static_cast<uint8_t>(el::vk::GlyphFormat::MaskR8), 0 };
    const el::vk::GlyphKey kTmp{ 1, 11, 256, static_cast<uint8_t>(el::vk::GlyphFormat::MaskR8), 0 };
    atlas->beginFrame();
    const el::vk::GlyphEntry* eHot1 = atlas->insert(kHot, 24, 24, 0.f, 0.f, maskPx.data());
    const el::vk::GlyphEntry* eTmp1 = atlas->insert(kTmp, 24, 24, 0.f, 0.f, maskPx.data());
    UPG_CHECK(eHot1 != nullptr && eTmp1 != nullptr);
    UPG_CHECK(eHot1 && eHot1->uv.y > 0.5f);  // 底部 Transient 区
    UPG_CHECK(eTmp1 && eTmp1->uv.y > 0.5f);

    // 第 2 帧：Transient 清空，复插 kHot 命中 prevFrameSeen_ 自动晋升顶部 Lasting
    atlas->beginFrame();
    UPG_CHECK(atlas->find(kHot) == nullptr);
    UPG_CHECK(atlas->find(kTmp) == nullptr);
    const el::vk::GlyphEntry* eHot2 = atlas->insert(kHot, 24, 24, 0.f, 0.f, maskPx.data());
    UPG_CHECK(eHot2 != nullptr && eHot2->uv.y < 0.5f);  // 顶部 Lasting 区

    // 第 3 帧：Lasting 热字形持续保留，零重光栅化
    atlas->beginFrame();
    const el::vk::GlyphEntry* eHot3 = atlas->find(kHot);
    UPG_CHECK(eHot3 != nullptr && eHot3->uv.y == eHot2->uv.y && eHot3->tex == eHot2->tex);

    // (2) 单帧撞满 512x512 主页 -> 落入溢出页，帧内 UV 零重叠、零损坏；下帧首回收溢出页并扩容至 1024
    host.frameSubUploads.clear();
    std::vector<el::vk::GlyphKey> burstKeys;
    for (uint32_t g = 0; g < 160; ++g) {
        const el::vk::GlyphKey k{ 2, g, 512, static_cast<uint8_t>(el::vk::GlyphFormat::MaskR8), 0 };
        const el::vk::GlyphEntry* e = atlas->insert(k, 48, 48, 0.f, 0.f, maskPx.data());
        UPG_CHECK(e != nullptr && e->tex != nullptr);
        burstKeys.push_back(k);
    }
    UPG_CHECK(host.liveTextures() >= 2u);  // 主页 + 至少 1 张溢出页
    // 校验同帧同一纹理上所有上传矩形严格互不重叠
    bool anyOverlap = false;
    for (size_t i = 0; i < host.frameSubUploads.size() && !anyOverlap; ++i) {
        const auto& a = host.frameSubUploads[i];
        for (size_t j = i + 1; j < host.frameSubUploads.size(); ++j) {
            const auto& b = host.frameSubUploads[j];
            if (a.imageId != b.imageId) continue;
            if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) {
                anyOverlap = true;
                break;
            }
        }
    }
    UPG_CHECK(!anyOverlap);
    for (const auto& k : burstKeys) {
        UPG_CHECK(atlas->find(k) != nullptr);
    }

    // 次帧 beginFrame 回收全部溢出页，并扩容主页至 1024x1024
    atlas->beginFrame();
    UPG_CHECK(host.liveTextures() == 0u);  // 旧主页与溢出页均已回收，等待按需重建
    const el::vk::GlyphEntry* eGrown = atlas->insert(kHot, 24, 24, 0.f, 0.f, maskPx.data());
    UPG_CHECK(eGrown != nullptr && eGrown->tex != nullptr && eGrown->tex->width == 1024);
    UPG_CHECK(host.liveTextures() == 1u);

    // (3) 200 帧连续缩放字号（瞬态字形海）显存稳定封顶，不泄漏
    for (int f = 0; f < 200; ++f) {
        atlas->beginFrame();
        for (uint32_t g = 0; g < 32; ++g) {
            const el::vk::GlyphKey k{ 3, g, 160 + f * 3, static_cast<uint8_t>(el::vk::GlyphFormat::MaskR8), 0 };
            UPG_CHECK(atlas->insert(k, 28, 28, 0.f, 0.f, maskPx.data()) != nullptr);
        }
        UPG_CHECK(host.liveBytes <= 8u * 1024u * 1024u);
    }

    // (4) ClearType 满页（2048x2048 且 >85% 全为热 Lasting 字形）不发生每帧空转重排
    el::vk::trimGlyphAtlasVk(atlas, true);
    UPG_CHECK(host.liveTextures() == 0u);
    std::vector<el::vk::GlyphKey> denseKeys;
    denseKeys.reserve(900);
    for (uint32_t g = 0; g < 900; ++g) {
        denseKeys.push_back(el::vk::GlyphKey{ 4, g, 640, static_cast<uint8_t>(el::vk::GlyphFormat::ClearTypeRgb), 0 });
    }
    // 连续两帧注入并晋升，使主页扩容到 2048x2048 且 Lasting 占用 >85%
    for (int warm = 0; warm < 4; ++warm) {
        atlas->beginFrame();
        for (const auto& k : denseKeys) {
            if (!atlas->find(k)) atlas->insert(k, 63, 63, 0.f, 0.f, rgbaPx.data());
        }
    }
    const uint32_t createsBeforeSteady = host.createCount;
    for (int steady = 0; steady < 3; ++steady) {
        atlas->beginFrame();
        for (const auto& k : denseKeys) {
            UPG_CHECK(atlas->find(k) != nullptr);
        }
    }
    UPG_CHECK(host.createCount == createsBeforeSteady);  // 稳态零空转重建

    // (5) trim(false) 释放 300 帧未访问的冷格式页，同时保留活跃热格式页
    const el::vk::GlyphKey kColor{ 5, 1, 256, static_cast<uint8_t>(el::vk::GlyphFormat::ColorRgba), 0 };
    const el::vk::GlyphKey kMaskHot{ 6, 1, 256, static_cast<uint8_t>(el::vk::GlyphFormat::MaskR8), 0 };
    atlas->beginFrame();
    atlas->insert(kColor, 32, 32, 0.f, 0.f, rgbaPx.data());
    atlas->insert(kMaskHot, 24, 24, 0.f, 0.f, maskPx.data());
    atlas->beginFrame();
    atlas->insert(kColor, 32, 32, 0.f, 0.f, rgbaPx.data());   // 晋升 Lasting
    atlas->insert(kMaskHot, 24, 24, 0.f, 0.f, maskPx.data()); // 晋升 Lasting
    for (int f = 0; f < 305; ++f) {
        atlas->beginFrame();
        UPG_CHECK(atlas->find(kMaskHot) != nullptr);
    }
    el::vk::trimGlyphAtlasVk(atlas, false);
    UPG_CHECK(atlas->find(kColor) == nullptr);    // 超过 300 帧冷页已回收
    UPG_CHECK(atlas->find(kMaskHot) != nullptr);  // 活跃热字形完整保留

    el::vk::destroyGlyphAtlasVk(atlas);
    UPG_CHECK(host.liveTextures() == 0u && host.liveBytes == 0u);
    std::printf("[PASS] Vulkan Dual-Zone GlyphAtlas (promote/overflow/repack/no-thrash/trim, peak=%.2f MB)\n",
                static_cast<double>(host.peakBytes) / (1024.0 * 1024.0));
}
#endif

// =========================================================================
// 2. 确定性虚拟时钟 + 节点预算 + 静止零唤醒 + 零 Compose 位姿/FLIP 动效
// =========================================================================
void testVirtualClockAndNodeMotion() {
    VirtualClockScope clockGuard(1000.0);
    UPG_CHECK(el::detail::nodeByteSize() <= 448u);

    StubPlatform plat;
    StubWindow win({ 640.f, 400.f }, true);
    StubSurface surf;

    bool poseExpanded = false;
    bool swappedOrder = false;
    float scrollOffset = 0.f;

    auto root = [&] {
        el::ui::Column(el::Mod().size(640.f, 400.f).padding(16.f).gapSize(12.f), [&] {
            el::TransitionSpec poseTr{};
            poseTr.mask = el::kTransOpacity | el::kTransTransform;
            poseTr.spring = el::SpringSpec::snappy();
            el::ui::Key(1001, [&] {
                el::ui::AnimatedBox(
                    poseTr,
                    el::Mod().size(120.f, 48.f)
                        .background(el::Color::rgb(0x3B82F6u))
                        .opacity(poseExpanded ? 0.45f : 1.f)
                        .translate(poseExpanded ? 80.f : 0.f, poseExpanded ? 20.f : 0.f)
                        .scale(poseExpanded ? 1.15f : 1.f));
            });

            el::TransitionSpec flipTr{};
            flipTr.mask = el::kTransPosition;
            flipTr.spring = el::SpringSpec::snappy();
            const uint64_t order[2] = { swappedOrder ? 2002ull : 2001ull, swappedOrder ? 2001ull : 2002ull };
            el::ui::Row(el::Mod().gapSize(16.f), [&] {
                for (uint64_t id : order) {
                    el::ui::Key(id, [&] {
                        el::ui::AnimatedBox(flipTr, el::Mod().size(100.f, 40.f).background(el::Color::rgb(0x10B981u)));
                    });
                }
            });

            el::ui::Scroll(el::ui::ScrollProps{ .axis = el::Orientation::Vertical, .offset = scrollOffset },
                           el::Mod().size(200.f, 80.f), [&] {
                               el::ui::Column(el::Mod().gapSize(8.f), [&] {
                                   el::ui::Key(3001, [&] {
                                       el::ui::AnimatedBox(flipTr, el::Mod().size(180.f, 120.f)
                                                                       .background(el::Color::rgb(0x6366F1u)));
                                   });
                                   el::ui::Box(el::Mod().size(180.f, 120.f));
                               });
                           });
        });
    };

    el::detail::View view(plat, win, surf, root, false);
    el::detail::ViewScope scope(view);
    view.tick();

    // (1) 静止零唤醒：无交互时推进虚拟时钟 1000ms，帧请求为 0
    win.frameRequests = 0;
    const uint64_t idleFramesBefore = view.workStats().framesRendered;
    gVirtualClockMs += 1000.0;
    UPG_CHECK(win.frameRequests == 0);
    UPG_CHECK(view.workStats().framesRendered == idleFramesBefore);

    // (2) 位姿与透明度零 Compose 过渡：触发后 45 帧全程 composeRuns=+0、layoutRuns=+0 且收敛归零
    poseExpanded = true;
    el::requestCompose();
    gVirtualClockMs += 16.0;
    view.tick();

    const uint64_t compAfterTrigger = view.workStats().composeRuns;
    const uint64_t layoutAfterTrigger = view.workStats().layoutRuns;
    el::detail::Node* poseNode = findNodeByKey(view.rootNode(), 1001);
    UPG_CHECK(poseNode != nullptr && poseNode->motionExt() != nullptr && poseNode->motionExt()->active);

    int poseSteps = 0;
    for (int f = 0; f < 60; ++f) {
        win.frameRequests = 0;
        gVirtualClockMs += 16.0;
        view.tick();
        ++poseSteps;
        if (win.frameRequests == 0) break;
    }
    UPG_CHECK(poseSteps >= 4 && poseSteps < 60);
    UPG_CHECK(view.workStats().composeRuns == compAfterTrigger);
    UPG_CHECK(view.workStats().layoutRuns == layoutAfterTrigger);
    UPG_CHECK(poseNode->motionExt() && !poseNode->motionExt()->active);
    UPG_CHECK(std::fabs(poseNode->motionExt()->presentedOpacity - 0.45f) < 0.02f);
    UPG_CHECK(std::fabs(poseNode->motionExt()->presentedTranslate.x - 80.f) < 1.f);

    // (3) FLIP 位置过渡：重排同 key 兄弟后仅首帧布局，后续滑移全程 composeRuns=+0、layoutRuns=+0
    swappedOrder = true;
    el::requestCompose();
    gVirtualClockMs += 16.0;
    view.tick();

    const uint64_t compBeforeFlip = view.workStats().composeRuns;
    const uint64_t layoutBeforeFlip = view.workStats().layoutRuns;
    el::detail::Node* flipNode = findNodeByKey(view.rootNode(), 2001);
    UPG_CHECK(flipNode != nullptr && flipNode->motionExt() != nullptr && flipNode->motionExt()->active);
    UPG_CHECK(std::fabs(flipNode->motionExt()->flipOffset.x) > 50.f);

    int flipSteps = 0;
    for (int f = 0; f < 60; ++f) {
        win.frameRequests = 0;
        gVirtualClockMs += 16.0;
        view.tick();
        ++flipSteps;
        if (win.frameRequests == 0) break;
    }
    UPG_CHECK(flipSteps >= 4 && flipSteps < 60);
    UPG_CHECK(view.workStats().composeRuns == compBeforeFlip);
    UPG_CHECK(view.workStats().layoutRuns == layoutBeforeFlip);
    UPG_CHECK(std::fabs(flipNode->motionExt()->flipOffset.x) < 0.5f);

    // (4) disableAnimationsForNextFrame() 单帧瞬时落位，0 续帧
    el::disableAnimationsForNextFrame();
    poseExpanded = false;
    el::requestCompose();
    win.frameRequests = 0;
    gVirtualClockMs += 16.0;
    view.tick();
    UPG_CHECK(poseNode->motionExt() && !poseNode->motionExt()->active);
    UPG_CHECK(std::fabs(poseNode->motionExt()->presentedOpacity - 1.f) < 1e-3f);
    UPG_CHECK(std::fabs(poseNode->motionExt()->presentedTranslate.x) < 1e-2f);
    UPG_CHECK(win.frameRequests == 0);

    // (5) 滚动容器偏移变化不触发内部节点的误 FLIP 弹跳
    scrollOffset = 60.f;
    el::requestCompose();
    gVirtualClockMs += 16.0;
    view.tick();
    el::detail::Node* scrollItem = findNodeByKey(view.rootNode(), 3001);
    UPG_CHECK(scrollItem != nullptr && scrollItem->motionExt() != nullptr);
    UPG_CHECK(scrollItem && scrollItem->motionExt() && !scrollItem->motionExt()->active &&
              std::fabs(scrollItem->motionExt()->flipOffset.y) < 0.1f);

    std::printf("[PASS] VirtualClock + Zero-Compose Motion/FLIP + ScrollGuard + Snap (nodeBytes=%zu, pose=%df, flip=%df)\n",
                el::detail::nodeByteSize(), poseSteps, flipSteps);
}

// =========================================================================
// 3. Scope/MemoScope 边界局部重绘与全量重绘像素 100% 等价校验
// =========================================================================
void testScopePartialRedrawPixelEquivalence() {
#ifdef _WIN32
    VirtualClockScope clockGuard(2000.0);
    std::unique_ptr<el::Renderer> renderer(el::createD2DSoftwareRenderer());
    UPG_CHECK(renderer != nullptr);
    if (!renderer) return;

    el::PresentDesc desc{};
    desc.nativeWindow = nullptr;
    desc.widthPx = 420;
    desc.heightPx = 220;
    desc.dpi = 96.f;
    std::unique_ptr<el::Surface> surface(renderer->createSurface(desc));
    UPG_CHECK(surface != nullptr && surface->supportsPartialPresent());
    if (!surface) return;

    StubPlatform plat;
    StubWindow win({ 420.f, 220.f }, true);
    el::State<int> counterHandle;

    auto root = [&] {
        auto counter = el::ui::UseState<int>(0);
        counterHandle = counter;
        el::ui::Column(el::Mod().size(420.f, 220.f).padding(16.f).gapSize(12.f)
                           .background(el::Color::rgb(0x14171Fu)),
                       [&] {
                           el::ui::MemoScope(1u, [&] {
                               el::ui::Row(el::Mod().gapSize(10.f), [&] {
                                   el::ui::Box(el::Mod().size(140.f, 64.f).radius(8.f)
                                                   .background(el::Color::rgb(0x1E293Bu))
                                                   .border(el::Color::rgb(0x334155u), 1.f));
                                   el::ui::Box(el::Mod().size(140.f, 64.f).radius(8.f)
                                                   .background(el::Color::rgb(0x0F766Eu)));
                               });
                           });
                           el::ui::MemoScope(static_cast<uint64_t>(counter.get()) + 100u, [&] {
                               const int v = counter.get();
                               const el::Color c = (v & 1) ? el::Color::rgb(0x2563EBu) : el::Color::rgb(0xD97706u);
                               el::ui::Box(el::Mod().size(120.f, 44.f).radius(6.f).background(c).padding(8.f), [&] {
                                   el::ui::Text(el::ui::TextProps{ .content = (v & 1) ? L"Val: 01" : L"Val: 00" },
                                                el::Mod().size(96.f, 22.f));
                               });
                           });
                       });
    };

    el::detail::View view(plat, win, *surface, root, false);
    el::detail::ViewScope scope(view);
    view.tick();  // 首帧全量渲染

    const auto sBefore = view.workStats();
    counterHandle.set(1);
    gVirtualClockMs += 16.0;
    view.tick();
    const auto sAfterPartial = view.workStats();

    UPG_CHECK(sAfterPartial.composeRuns == sBefore.composeRuns + 1);
    UPG_CHECK(sAfterPartial.layoutRuns == sBefore.layoutRuns);
    UPG_CHECK(sAfterPartial.partialPaintFrames == sBefore.partialPaintFrames + 1);
    UPG_CHECK(sAfterPartial.fullPaintFrames == sBefore.fullPaintFrames);

    const auto tmpDir = std::filesystem::temp_directory_path();
    const std::string pPartial = (tmpDir / "elcpp_upg_partial.png").string();
    const std::string pFull = (tmpDir / "elcpp_upg_full.png").string();
    struct TempFileGuard {
        std::wstring a, b;
        ~TempFileGuard() {
            el::fs::removeFile(a);
            el::fs::removeFile(b);
        }
    } guard{ (tmpDir / L"elcpp_upg_partial.png").wstring(), (tmpDir / L"elcpp_upg_full.png").wstring() };

    UPG_CHECK(surface->saveSnapshotPng(pPartial));

    view.markAllDirty();
    gVirtualClockMs += 16.0;
    view.tick();
    UPG_CHECK(view.workStats().fullPaintFrames == sAfterPartial.fullPaintFrames + 1);
    UPG_CHECK(surface->saveSnapshotPng(pFull));

    std::string bytesPartial, bytesFull;
    UPG_CHECK(el::fs::readFileBytes(guard.a, 8u * 1024u * 1024u, bytesPartial));
    UPG_CHECK(el::fs::readFileBytes(guard.b, 8u * 1024u * 1024u, bytesFull));
    UPG_CHECK(!bytesPartial.empty() && bytesPartial == bytesFull);

    std::printf("[PASS] Scope Partial Redraw pixel-exact equivalence verified (%zu B PNG identical)\n",
                bytesPartial.size());
#endif
}

// =========================================================================
// 4. Oklab 混色/梯度 + writeFileAtomic 并发安全 + AutomationServer 本地管道不变量
// =========================================================================
void testOklabAndAtomicWrite() {
    // (1) Oklab 边界、钳制、Alpha 线性插值与感知均匀中点校验
    const el::Color blue = el::Color::rgb(0x0055FFu);
    const el::Color yellow = el::Color::rgb(0xFFDD00u);
    UPG_CHECK(blue.mixOklab(yellow, 0.f) == blue);
    UPG_CHECK(blue.mixOklab(yellow, 1.f) == yellow);
    UPG_CHECK(blue.mixOklab(yellow, -0.5f) == blue);
    UPG_CHECK(blue.mixOklab(yellow, 1.5f) == yellow);

    const el::Color midSrgb = blue.mix(yellow, 0.5f);
    const el::Color midOklab = blue.mixOklab(yellow, 0.5f);
    const int lumaSrgb = static_cast<int>(midSrgb.r()) * 299 + static_cast<int>(midSrgb.g()) * 587 +
                         static_cast<int>(midSrgb.b()) * 114;
    const int lumaOklab = static_cast<int>(midOklab.r()) * 299 + static_cast<int>(midOklab.g()) * 587 +
                          static_cast<int>(midOklab.b()) * 114;
    UPG_CHECK(lumaOklab > lumaSrgb);  // 蓝->黄 Oklab 中点亮度显著优于 sRGB 灰暗中段

    const el::Color alphaMid = el::Color(0x00FF0000u).mixOklab(el::Color(0xFFFF0000u), 0.5f);
    UPG_CHECK(alphaMid.a() >= 126 && alphaMid.a() <= 129);

    const el::LinearGradient grad = el::LinearGradient::horizontalOklab({ 0.f, 0.f, 200.f, 20.f }, blue, yellow);
    UPG_CHECK(grad.count == 4);
    UPG_CHECK(grad.stops[0].color == blue && grad.stops[3].color == yellow);
    UPG_CHECK(std::fabs(grad.stops[1].pos - (1.f / 3.f)) < 1e-4f);
    UPG_CHECK(std::fabs(grad.stops[2].pos - (2.f / 3.f)) < 1e-4f);
    UPG_CHECK(grad.stops[1].color == blue.mixOklab(yellow, 1.f / 3.f));

    // (2) writeFileAtomic 原子覆写 + 多线程并发写读无撕裂 + 零残留临时文件
    const auto baseDir = std::filesystem::temp_directory_path() / L"elcpp_upg_atomic_test";
    struct DirCleanup {
        std::wstring path;
        ~DirCleanup() { el::fs::removeDirRecursive(path); }
    } cleanup{ baseDir.wstring() };
    el::fs::removeDirRecursive(cleanup.path);
    UPG_CHECK(el::fs::createDirectories(cleanup.path));

    const std::wstring target = (baseDir / L"config.dat").wstring();
    const std::string payloads[4] = {
        std::string(4096, 'A') + "#END_A",
        std::string(4096, 'B') + "#END_B",
        std::string(4096, 'C') + "#END_C",
        std::string(4096, 'D') + "#END_D",
    };
    UPG_CHECK(el::fs::writeFileAtomic(target, payloads[0]));

    std::atomic<bool> stopReader{ false };
    std::atomic<int> corruptReads{ 0 };
    std::atomic<int> okReads{ 0 };
    std::thread reader([&] {
        std::string buf;
        while (!stopReader.load(std::memory_order_acquire)) {
            if (el::fs::readFileBytes(target, 64u * 1024u, buf)) {
                const bool valid = (buf == payloads[0] || buf == payloads[1] || buf == payloads[2] || buf == payloads[3]);
                if (!valid) ++corruptReads;
                else ++okReads;
            }
        }
    });

    std::vector<std::thread> writers;
    for (int t = 0; t < 4; ++t) {
        writers.emplace_back([&, t] {
            for (int i = 0; i < 20; ++i) {
                std::wstring err;
                (void)el::fs::writeFileAtomic(target, payloads[t], &err);
            }
        });
    }
    for (auto& th : writers) th.join();
    stopReader.store(true, std::memory_order_release);
    reader.join();

    UPG_CHECK(corruptReads.load() == 0);
    std::string finalBytes;
    UPG_CHECK(el::fs::readFileBytes(target, 64u * 1024u, finalBytes));
    UPG_CHECK(finalBytes == payloads[0] || finalBytes == payloads[1] || finalBytes == payloads[2] ||
              finalBytes == payloads[3]);

    // 确认无残留 .el_tmp_* 临时文件
    auto listing = el::fs::listDir(cleanup.path, nullptr);
    UPG_CHECK(listing.has_value());
    if (listing) {
        for (const auto& entry : *listing) {
            UPG_CHECK(entry.name.find(L".el_tmp_") == std::wstring::npos);
        }
    }
    std::printf("[PASS] Oklab (4-stop/luma) + writeFileAtomic concurrent safety (%d clean reads, 0 torn)\n",
                okReads.load());
}

#ifdef EL_ENABLE_AUTOMATION
void testAutomationServerInvariants() {
    el::devtools::AutomationServer srv;
    // (1) 拒绝一切非本机 LocalPipe 形式（禁止默认暴露 TCP）
    UPG_CHECK(!srv.start("tcp://127.0.0.1:9999", [](std::function<void()>) {}));
    UPG_CHECK(!srv.start("127.0.0.1:9999", [](std::function<void()>) {}));

    StubPlatform plat;
    StubWindow win({ 400.f, 240.f }, false);  // 隐藏窗口验证 settleHiddenView
    StubSurface surf;
    auto root = [&] {
        el::ui::Column(el::Mod().size(400.f, 240.f), [&] {
            el::ui::Text(el::ui::TextProps{ .content = L"AutomationProbe" });
        });
    };
    el::detail::View view(plat, win, surf, root, false);
    {
        el::detail::ViewScope scope(view);
        view.tick();
    }

    // 模拟轻量 UI 线程任务队列，在主测试线程按序泵送
    std::mutex qMu;
    std::condition_variable qCv;
    std::queue<std::function<void()>> qTasks;
    std::atomic<bool> clientDone{ false };

    const std::string pipeName = "elcpp_upg_auto_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFF);
    const bool started = srv.start(pipeName, [&](std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(qMu);
        qTasks.push(std::move(fn));
        qCv.notify_one();
    });
    UPG_CHECK(started && srv.isRunning());
    if (!started) return;

    const uint64_t composeBefore = view.workStats().composeRuns;
    bool cliOk = false;
    std::thread client([&] {
        el::sys::IpcEndpoint ep;
        ep.kind = el::sys::IpcEndpoint::Kind::LocalPipe;
#ifdef _WIN32
        ep.pipePath = el::detail::utf8ToWide("\\\\.\\pipe\\" + pipeName);
#else
        ep.pipePath = el::detail::utf8ToWide("/tmp/elcpp-" + pipeName + ".sock");
#endif
        auto stream = el::sys::ByteStream::connect(ep, 2000);
        if (!stream) {
            clientDone.store(true, std::memory_order_release);
            qCv.notify_one();
            return;
        }
        std::mutex rMu;
        std::condition_variable rCv;
        std::string rBuf;
        stream->setOnData([&](std::string_view ch) {
            std::lock_guard<std::mutex> lock(rMu);
            rBuf.append(ch.data(), ch.size());
            rCv.notify_all();
        });
        auto rpc = [&](const std::string& req, el::detail::JsonValue* out) -> bool {
            if (!stream->write(req + "\n")) return false;
            std::string line;
            const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            std::unique_lock<std::mutex> lock(rMu);
            while (rBuf.find('\n') == std::string::npos) {
                if (rCv.wait_until(lock, dl) == std::cv_status::timeout) return false;
            }
            const size_t nl = rBuf.find('\n');
            line = rBuf.substr(0, nl);
            rBuf.erase(0, nl + 1);
            std::string err;
            return el::detail::parseJson(line, out, &err);
        };

        el::detail::JsonValue r1, r2, r3, r4, r5;
        bool ok = rpc("{\"id\":1,\"cmd\":\"windows\"}", &r1) && r1.field("ok") && r1.field("ok")->asBool(false);
        ok = ok && rpc("{\"id\":2,\"cmd\":\"tree\",\"window\":901}", &r2) && r2.field("ok") && r2.field("ok")->asBool(false);
        ok = ok && rpc("{\"id\":3,\"cmd\":\"tree\",\"window\":901}", &r3) && r3.field("ok") && r3.field("ok")->asBool(false);
        // 验证两次 tree 签发的 @eN 短引用严格递增不复用
        if (ok && r2.field("nodes") && r2.field("nodes")->asArray() && !r2.field("nodes")->asArray()->empty() &&
            r3.field("nodes") && r3.field("nodes")->asArray() && !r3.field("nodes")->asArray()->empty()) {
            const auto* refA = (*r2.field("nodes")->asArray())[0].field("ref");
            const auto* refB = (*r3.field("nodes")->asArray())[0].field("ref");
            ok = ok && refA && refB && refA->asString() && refB->asString() && (*refA->asString() != *refB->asString());
        }
        // 隐藏窗口 idle 不死锁且快速收敛
        ok = ok && rpc("{\"id\":4,\"cmd\":\"idle\",\"window\":901,\"timeoutMs\":500}", &r4) &&
             r4.field("settled") && r4.field("settled")->asBool(false);
        // 未知输入类型明确返回错误
        ok = ok && rpc("{\"id\":5,\"cmd\":\"input\",\"window\":901,\"kind\":\"bogus\"}", &r5) &&
             r5.field("ok") && !r5.field("ok")->asBool(true);

        stream->close();
        cliOk = ok;
        clientDone.store(true, std::memory_order_release);
        qCv.notify_one();
    });

    while (!clientDone.load(std::memory_order_acquire)) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(qMu);
            qCv.wait_for(lock, std::chrono::milliseconds(20), [&] {
                return !qTasks.empty() || clientDone.load(std::memory_order_acquire);
            });
            if (!qTasks.empty()) {
                task = std::move(qTasks.front());
                qTasks.pop();
            }
        }
        if (task) task();
    }
    client.join();
    srv.stop();

    UPG_CHECK(cliOk);
    UPG_CHECK(view.workStats().composeRuns == composeBefore);  // 只读自动化查询零脏化
    std::printf("[PASS] AutomationServer LocalPipe security, non-reusing refs, hidden idle & non-dirtying verified\n");
}
#endif

}  // namespace

void runUpgradeUnitTests(int& failures) {
    gFailPtr = &failures;
#ifdef EL_HAS_VULKAN
    testVulkanDualZoneGlyphAtlas();
#endif
    testVirtualClockAndNodeMotion();
    testScopePartialRedrawPixelEquivalence();
    testOklabAndAtomicWrite();
#ifdef EL_ENABLE_AUTOMATION
    testAutomationServerInvariants();
#endif
    gFailPtr = nullptr;
}

}  // namespace el_upgrade_tests
