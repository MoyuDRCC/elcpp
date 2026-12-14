// Surface 的 Vulkan 实现：每窗口 Swapchain、4x MSAA Color + Stencil、Frames-in-Flight 与资源回收。
#include "vk_internal.h"
#include "el/core/log.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include "../common/linux_present.h"
#endif

#include <algorithm>
#include <vector>

namespace el::vk {

// renderer_vk.cpp 内部桥
void flushRendererUploadsToCmd(VkHost* host, VkCommandBuffer cmd);
void notifyRendererFrameTick(VkHost* host);
void markRendererDeviceLost(Renderer* owner);
void detachSurfaceFromRenderer(Renderer* owner, Surface* surface);

class SurfaceVulkan final : public Surface {
public:
    SurfaceVulkan(VkHost* host, Renderer* owner, std::vector<Surface*>& list)
        : host_(host), owner_(owner), list_(list) {
        atlas_ = createGlyphAtlasVk(host_);
        shaper_ = createTextShaperVk(96.f, atlas_);
        images_ = createImageStoreVk(host_);
        canvas_ = createCanvasVk(host_, shaper_, atlas_, 96.f, false);
        list_.push_back(this);
    }

    ~SurfaceVulkan() override {
        detachSurfaceFromRenderer(owner_, this);
        cleanupAll();
        destroyCanvasVk(canvas_);
        delete shaper_;
        destroyImageStoreVk(images_);
        destroyGlyphAtlasVk(atlas_);
    }

    bool resize(const PresentDesc& desc) override;
    bool needsRebuild() const override { return owner_->deviceLost() || surfaceLost_; }
    Canvas& beginFrame(Color clearColor) override;
    bool endFrame(bool vsync = true) override { return presentFrame(vsync) != PresentResult::DeviceLost; }
    PresentResult presentFrame(bool vsync = true) override;
    TextShaper& shaper() override { return *shaper_; }
    ImageStore& images() override { return *images_; }
    float dpi() const override { return dpi_; }
    void setGrayscaleText(bool grayscale) override;
    void trim(bool aggressive = false) override;

private:
    struct FrameSlot {
        VkCommandPool pool = VK_NULL_U64;
        VkCommandBuffer cmd = nullptr;
        VkSemaphore imageAvail = VK_NULL_U64;
        VkFence inFlight = VK_NULL_U64;
        DynamicRingBuffer uploadRing;
        DynamicRingBuffer vertexRing;
    };

    bool ensureSyncAndPools();
    bool createVkSurface(void* nativeWindow);
    bool rebuildSwapchain(uint32_t w, uint32_t h, bool vsync);
    void destroySwapchain();
    void cleanupAll();

    VkHost* host_ = nullptr;
    Renderer* owner_ = nullptr;
    std::vector<Surface*>& list_;

    GlyphAtlasVk* atlas_ = nullptr;
    TextShaper* shaper_ = nullptr;
    ImageStore* images_ = nullptr;
    Canvas* canvas_ = nullptr;

    void* nativeWindow_ = nullptr;
    VkSurfaceKHR vkSurface_ = VK_NULL_U64;
    VkSwapchainKHR swapchain_ = VK_NULL_U64;
    std::vector<VkImage> swapImages_;
    std::vector<VkImageView> swapViews_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> renderDone_;

    FrameSlot frames_[kMaxFramesInFlight]{};
    uint32_t frameCursor_ = 0;
    uint32_t acquiredImageIndex_ = 0;
    Color clearColor_{};
    bool frameActive_ = false;
    bool occluded_ = false;
    bool surfaceLost_ = false;
    bool currentVsync_ = false;
    bool wantVsync_ = false;

    uint32_t widthPx_ = 0;
    uint32_t heightPx_ = 0;
    uint32_t pendingWidthPx_ = 0;
    uint32_t pendingHeightPx_ = 0;
    float dpi_ = 96.f;
    bool grayscale_ = false;
};

bool SurfaceVulkan::ensureSyncAndPools() {
    if (frames_[0].pool != VK_NULL_U64) return true;
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        FrameSlot& f = frames_[i];
        VkCommandPoolCreateInfo cpci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                      VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, host_->queueFamily() };
        if (vk.createCommandPool(dev, &cpci, nullptr, &f.pool) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo cbai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, f.pool,
                                          VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
        if (vk.allocateCommandBuffers(dev, &cbai, &f.cmd) != VK_SUCCESS) return false;
        VkSemaphoreCreateInfo sci{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0 };
        VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
        if (vk.createSemaphore(dev, &sci, nullptr, &f.imageAvail) != VK_SUCCESS ||
            vk.createFence(dev, &fci, nullptr, &f.inFlight) != VK_SUCCESS) {
            return false;
        }
        f.uploadRing.init(&vk, &host_->allocator(), dev, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 64ull * 1024ull);
        f.vertexRing.init(&vk, &host_->allocator(), dev, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 256ull * 1024ull);
    }
    return true;
}

bool SurfaceVulkan::createVkSurface(void* nativeWindow) {
    if (vkSurface_ != VK_NULL_U64) return true;
    const VkDispatch& vk = host_->vk();
    VkInstance inst = host_->instance();
    if (!nativeWindow || !inst) return false;

#if defined(_WIN32)
    if (!vk.createWin32SurfaceKHR) return false;
    VkWin32SurfaceCreateInfoKHR wci{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                                     GetModuleHandleW(nullptr), nativeWindow };
    if (vk.createWin32SurfaceKHR(inst, &wci, nullptr, &vkSurface_) != VK_SUCCESS) return false;
#else
    if (!vk.createXlibSurfaceKHR) return false;
    auto* target = static_cast<el::detail::LinuxPresentTarget*>(nativeWindow);
    void* dpy = target->nativeDisplay();
    const unsigned long xid = target->nativeX11Window();
    if (!dpy || !xid) return false;
    VkXlibSurfaceCreateInfoKHR xci{ VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, nullptr, 0, dpy, xid };
    if (vk.createXlibSurfaceKHR(inst, &xci, nullptr, &vkSurface_) != VK_SUCCESS) return false;
#endif

    VkBool32 supported = VK_FALSE;
    vk.getPhysicalDeviceSurfaceSupportKHR(host_->physicalDevice(), host_->queueFamily(), vkSurface_, &supported);
    if (supported != VK_TRUE) {
        vk.destroySurfaceKHR(inst, vkSurface_, nullptr);
        vkSurface_ = VK_NULL_U64;
        return false;
    }
    return true;
}

void SurfaceVulkan::destroySwapchain() {
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    if (!dev) return;
    vk.deviceWaitIdle(dev);
    for (VkSemaphore sem : renderDone_) {
        if (sem != VK_NULL_U64) vk.destroySemaphore(dev, sem, nullptr);
    }
    renderDone_.clear();
    for (VkFramebuffer fb : framebuffers_) {
        if (fb != VK_NULL_U64) vk.destroyFramebuffer(dev, fb, nullptr);
    }
    framebuffers_.clear();
    for (VkImageView iv : swapViews_) {
        if (iv != VK_NULL_U64) vk.destroyImageView(dev, iv, nullptr);
    }
    swapViews_.clear();
    swapImages_.clear();
    if (swapchain_ != VK_NULL_U64) {
        vk.destroySwapchainKHR(dev, swapchain_, nullptr);
        swapchain_ = VK_NULL_U64;
    }
}

bool SurfaceVulkan::rebuildSwapchain(uint32_t w, uint32_t h, bool vsync) {
    if (!vkSurface_ || w == 0 || h == 0) return false;
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    VkPhysicalDevice pd = host_->physicalDevice();
    vk.deviceWaitIdle(dev);

    VkSurfaceCapabilitiesKHR caps{};
    if (vk.getPhysicalDeviceSurfaceCapabilitiesKHR(pd, vkSurface_, &caps) != VK_SUCCESS) return false;
    uint32_t extW = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent.width : w;
    uint32_t extH = caps.currentExtent.height != UINT32_MAX ? caps.currentExtent.height : h;
    extW = std::clamp(extW, caps.minImageExtent.width, caps.maxImageExtent.width);
    extH = std::clamp(extH, caps.minImageExtent.height, caps.maxImageExtent.height);
    if (extW == 0 || extH == 0) {
        occluded_ = true;
        return true;
    }

    uint32_t fmtCount = 0;
    vk.getPhysicalDeviceSurfaceFormatsKHR(pd, vkSurface_, &fmtCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(fmtCount);
    if (fmtCount) vk.getPhysicalDeviceSurfaceFormatsKHR(pd, vkSurface_, &fmtCount, formats.data());
    bool foundFmt = false;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    for (const auto& f : formats) {
        if (f.format == host_->colorFormat() && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            colorSpace = f.colorSpace;
            foundFmt = true;
            break;
        }
    }
    if (!foundFmt) return false;

    uint32_t pmCount = 0;
    vk.getPhysicalDeviceSurfacePresentModesKHR(pd, vkSurface_, &pmCount, nullptr);
    std::vector<VkPresentModeKHR> modes(pmCount);
    if (pmCount) vk.getPhysicalDeviceSurfacePresentModesKHR(pd, vkSurface_, &pmCount, modes.data());
    VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        for (VkPresentModeKHR m : modes) {
            if (m == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosenMode = m;
                break;
            }
#if defined(_WIN32)
            // Windows 窗口经 DWM 强制合成无撕裂；不支持 MAILBOX 时可用 IMMEDIATE 配合平台刷新率门闸；
            // Linux X11 无合成器时 IMMEDIATE 会撕裂，故保留无撕裂的 FIFO
            if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) chosenMode = m;
#endif
        }
    }

    uint32_t imgCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount > 0) imgCount = std::min(imgCount, caps.maxImageCount);
    const VkFlags alphaFlag = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                  ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                  : 1u;

    const VkSwapchainKHR oldSwap = swapchain_;
    VkSwapchainCreateInfoKHR sci{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, vkSurface_, imgCount,
                                  host_->colorFormat(), colorSpace, { extW, extH }, 1u,
                                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr,
                                  caps.currentTransform, alphaFlag, chosenMode, VK_TRUE, oldSwap };
    VkSwapchainKHR newSwap = VK_NULL_U64;
    if (vk.createSwapchainKHR(dev, &sci, nullptr, &newSwap) != VK_SUCCESS) return false;

    for (VkSemaphore sem : renderDone_) {
        if (sem != VK_NULL_U64) vk.destroySemaphore(dev, sem, nullptr);
    }
    renderDone_.clear();
    for (VkFramebuffer fb : framebuffers_) {
        if (fb != VK_NULL_U64) vk.destroyFramebuffer(dev, fb, nullptr);
    }
    framebuffers_.clear();
    for (VkImageView iv : swapViews_) {
        if (iv != VK_NULL_U64) vk.destroyImageView(dev, iv, nullptr);
    }
    swapViews_.clear();
    swapImages_.clear();
    if (oldSwap != VK_NULL_U64) vk.destroySwapchainKHR(dev, oldSwap, nullptr);
    swapchain_ = newSwap;

    uint32_t actualImgs = 0;
    vk.getSwapchainImagesKHR(dev, swapchain_, &actualImgs, nullptr);
    swapImages_.resize(actualImgs);
    vk.getSwapchainImagesKHR(dev, swapchain_, &actualImgs, swapImages_.data());
    renderDone_.resize(actualImgs, VK_NULL_U64);
    VkSemaphoreCreateInfo semCi{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0 };
    for (uint32_t i = 0; i < actualImgs; ++i) {
        if (vk.createSemaphore(dev, &semCi, nullptr, &renderDone_[i]) != VK_SUCCESS) {
            destroySwapchain();
            return false;
        }
    }
    swapViews_.resize(actualImgs, VK_NULL_U64);
    for (uint32_t i = 0; i < actualImgs; ++i) {
        VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, swapImages_[i],
                                   VK_IMAGE_VIEW_TYPE_2D, host_->colorFormat(),
                                   { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                     VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY },
                                   { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (vk.createImageView(dev, &vci, nullptr, &swapViews_[i]) != VK_SUCCESS) {
            destroySwapchain();
            return false;
        }
    }

    framebuffers_.resize(actualImgs, VK_NULL_U64);
    for (uint32_t i = 0; i < actualImgs; ++i) {
        VkFramebufferCreateInfo fbci{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0,
                                      host_->mainRenderPass(), 1u, &swapViews_[i], extW, extH, 1u };
        if (vk.createFramebuffer(dev, &fbci, nullptr, &framebuffers_[i]) != VK_SUCCESS) {
            destroySwapchain();
            return false;
        }
    }

    widthPx_ = extW;
    heightPx_ = extH;
    currentVsync_ = vsync;
    wantVsync_ = vsync;
    occluded_ = false;
    surfaceLost_ = false;
    return true;
}

bool SurfaceVulkan::resize(const PresentDesc& desc) {
    if (!desc.nativeWindow) return false;
    if (nativeWindow_ != desc.nativeWindow) {
        destroySwapchain();
        if (vkSurface_ != VK_NULL_U64) {
            host_->vk().destroySurfaceKHR(host_->instance(), vkSurface_, nullptr);
            vkSurface_ = VK_NULL_U64;
        }
        nativeWindow_ = desc.nativeWindow;
    }

    const float newDpi = desc.dpi > 0.f ? desc.dpi : 96.f;
    if (newDpi != dpi_) {
        dpi_ = newDpi;
        setShaperVkDpi(shaper_, dpi_);
    }

    if (!ensureSyncAndPools() || !createVkSurface(nativeWindow_)) return false;
    if (desc.widthPx <= 0 || desc.heightPx <= 0) {
        widthPx_ = 0;
        heightPx_ = 0;
        pendingWidthPx_ = 0;
        pendingHeightPx_ = 0;
        occluded_ = true;
        destroySwapchain();
        return true;
    }
    const uint32_t reqW = static_cast<uint32_t>(desc.widthPx);
    const uint32_t reqH = static_cast<uint32_t>(desc.heightPx);
    pendingWidthPx_ = reqW;
    pendingHeightPx_ = reqH;
    if (swapchain_ != VK_NULL_U64 && !surfaceLost_ && widthPx_ == reqW && heightPx_ == reqH) return true;
    if (!rebuildSwapchain(reqW, reqH, wantVsync_)) {
        // 未映射或刚创建的隐藏窗口可能暂无法建立交换链：保持 occluded_ 并在首次可见帧惰性重建
        occluded_ = true;
        return true;
    }
    return true;
}

Canvas& SurfaceVulkan::beginFrame(Color clearColor) {
    clearColor_ = clearColor;
    frameActive_ = false;
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    FrameSlot& f = frames_[frameCursor_];

    if (occluded_ || swapchain_ == VK_NULL_U64 || widthPx_ == 0 || heightPx_ == 0) {
        const uint32_t targetW = pendingWidthPx_ > 0 ? pendingWidthPx_ : widthPx_;
        const uint32_t targetH = pendingHeightPx_ > 0 ? pendingHeightPx_ : heightPx_;
        if (nativeWindow_ && targetW > 0 && targetH > 0 && !rebuildSwapchain(targetW, targetH, wantVsync_)) {
            occluded_ = true;
        }
    }
    if (occluded_ || swapchain_ == VK_NULL_U64) {
        beginCanvasVkFrame(canvas_, static_cast<int>(std::max(1u, widthPx_)),
                           static_cast<int>(std::max(1u, heightPx_)), dpi_, clearColor);
        return *canvas_;
    }

    vk.waitForFences(dev, 1, &f.inFlight, VK_TRUE, UINT64_MAX);
    f.uploadRing.resetFrame();
    f.vertexRing.resetFrame();
    notifyRendererFrameTick(host_);
    host_->setActiveFrameRings(&f.uploadRing, &f.vertexRing);

    VkResult acq = vk.acquireNextImageKHR(dev, swapchain_, UINT64_MAX, f.imageAvail, VK_NULL_U64, &acquiredImageIndex_);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        if (!rebuildSwapchain(widthPx_, heightPx_, wantVsync_) || occluded_ || swapchain_ == VK_NULL_U64) {
            host_->setActiveFrameRings(nullptr, nullptr);
            beginCanvasVkFrame(canvas_, static_cast<int>(std::max(1u, widthPx_)),
                               static_cast<int>(std::max(1u, heightPx_)), dpi_, clearColor);
            return *canvas_;
        }
        acq = vk.acquireNextImageKHR(dev, swapchain_, UINT64_MAX, f.imageAvail, VK_NULL_U64, &acquiredImageIndex_);
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        surfaceLost_ = true;
        host_->setActiveFrameRings(nullptr, nullptr);
        beginCanvasVkFrame(canvas_, static_cast<int>(std::max(1u, widthPx_)),
                           static_cast<int>(std::max(1u, heightPx_)), dpi_, clearColor);
        return *canvas_;
    }

    frameActive_ = true;
    beginGlyphAtlasFrame(atlas_);
    images_->beginFrame();
    beginCanvasVkFrame(canvas_, static_cast<int>(widthPx_), static_cast<int>(heightPx_), dpi_, clearColor);
    return *canvas_;
}

PresentResult SurfaceVulkan::presentFrame(bool vsync) {
    wantVsync_ = vsync;
    if (!frameActive_ || acquiredImageIndex_ >= framebuffers_.size() || acquiredImageIndex_ >= renderDone_.size()) {
        host_->setActiveFrameRings(nullptr, nullptr);
        return occluded_ ? PresentResult::Occluded : PresentResult::DeviceLost;
    }

    images_->endFrame();
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    FrameSlot& f = frames_[frameCursor_];

    vk.resetCommandBuffer(f.cmd, 0);
    VkCommandBufferBeginInfo cbi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                  VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk.beginCommandBuffer(f.cmd, &cbi);
    flushRendererUploadsToCmd(host_, f.cmd);
    recordCanvasVkFrame(canvas_, f.cmd, framebuffers_[acquiredImageIndex_], widthPx_, heightPx_, clearColor_);
    vk.endCommandBuffer(f.cmd);

    host_->setActiveFrameRings(nullptr, nullptr);
    vk.resetFences(dev, 1, &f.inFlight);

    VkSemaphore renderDone = renderDone_[acquiredImageIndex_];
    const VkFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &f.imageAvail, &waitStage, 1, &f.cmd, 1, &renderDone };
    const VkResult sub = vk.queueSubmit(host_->queue(), 1, &si, f.inFlight);
    frameActive_ = false;
    if (sub == VK_ERROR_DEVICE_LOST) {
        markRendererDeviceLost(owner_);
        return PresentResult::DeviceLost;
    }

    VkPresentInfoKHR pi{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &renderDone, 1, &swapchain_,
                         &acquiredImageIndex_, nullptr };
    const VkResult pr = vk.queuePresentKHR(host_->queue(), &pi);
    frameCursor_ = (frameCursor_ + 1u) % kMaxFramesInFlight;

    if (pr == VK_ERROR_DEVICE_LOST) {
        markRendererDeviceLost(owner_);
        return PresentResult::DeviceLost;
    }
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_ERROR_SURFACE_LOST_KHR) {
        // 交由视图在下一拍统一重建，避免同帧内连续两次 deviceWaitIdle + rebuildSwapchain
        surfaceLost_ = true;
        return PresentResult::DeviceLost;
    }
    if (pr == VK_SUBOPTIMAL_KHR || wantVsync_ != currentVsync_) {
        // 拖拽缩放期间尺寸仍在变化，标记重建留到下帧 resize 合并执行，不阻塞当前 Present
        surfaceLost_ = true;
    }
    return PresentResult::Drawn;
}

void SurfaceVulkan::setGrayscaleText(bool grayscale) {
    if (grayscale == grayscale_) return;
    grayscale_ = grayscale;
    setShaperVkGrayscale(shaper_, grayscale);
    resetCanvasVk(canvas_, dpi_, grayscale_);
}

void SurfaceVulkan::trim(bool aggressive) {
    if (frameActive_) return;
    if (VkDevice dev = host_->device()) {
        const VkDispatch& vk = host_->vk();
        for (const auto& f : frames_) {
            if (f.inFlight != VK_NULL_U64) vk.waitForFences(dev, 1, &f.inFlight, VK_TRUE, UINT64_MAX);
        }
    }
    if (shaper_) {
        shaper_->trimCache(aggressive ? 0u : 256u, aggressive ? 0u : 256ull * 1024ull);
    }
    trimGlyphAtlasVk(atlas_, aggressive);
    trimCanvasVk(canvas_, aggressive);
    for (auto& f : frames_) {
        f.uploadRing.resetFrame();
        f.vertexRing.resetFrame();
        f.uploadRing.shrinkTo(64ull * 1024ull);
        f.vertexRing.shrinkTo(256ull * 1024ull);
    }
    host_->allocator().trim();
}

void SurfaceVulkan::cleanupAll() {
    destroySwapchain();
    const VkDispatch& vk = host_->vk();
    VkDevice dev = host_->device();
    for (auto& f : frames_) {
        f.uploadRing.destroy();
        f.vertexRing.destroy();
        if (dev) {
            if (f.inFlight != VK_NULL_U64) vk.destroyFence(dev, f.inFlight, nullptr);
            if (f.imageAvail != VK_NULL_U64) vk.destroySemaphore(dev, f.imageAvail, nullptr);
            if (f.pool != VK_NULL_U64) vk.destroyCommandPool(dev, f.pool, nullptr);
        }
        f = FrameSlot{};
    }
    if (vkSurface_ != VK_NULL_U64 && host_->instance()) {
        vk.destroySurfaceKHR(host_->instance(), vkSurface_, nullptr);
        vkSurface_ = VK_NULL_U64;
    }
}

Surface* createSurfaceVk(VkHost* host, Renderer* owner, std::vector<Surface*>& surfaceList, const PresentDesc& desc) {
    auto* s = new SurfaceVulkan(host, owner, surfaceList);
    if (!s->resize(desc)) {
        delete s;
        return nullptr;
    }
    return s;
}

void syncSurfaceGrayscale(Surface* surface, bool grayscale) {
    static_cast<SurfaceVulkan*>(surface)->setGrayscaleText(grayscale);
}

void trimSurfaceVk(Surface* surface, bool aggressive) {
    static_cast<SurfaceVulkan*>(surface)->trim(aggressive);
}

}  // namespace el::vk
