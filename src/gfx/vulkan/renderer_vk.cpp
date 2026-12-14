// Renderer 的轻量 Vulkan 实现：进程级设备、管线集、缓存、9-slice 阴影与资源生命周期托管。
#include "el/backends.h"
#include "el/core/log.h"
#include "shadow_blur.h"
#include "vk_internal.h"
#include "vk_shaders_spv.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace el::vk {

// surface_vk.cpp 入口
Surface* createSurfaceVk(VkHost* host, Renderer* owner, std::vector<Surface*>& surfaceList, const PresentDesc& desc);
void notifySurfaceDeviceLost(Surface* surface);
void syncSurfaceGrayscale(Surface* surface, bool grayscale);
void trimSurfaceVk(Surface* surface, bool aggressive);

namespace {

constexpr uint32_t kDescPoolChunk = 256u;
constexpr uint32_t kRetireFramesDelay = 3u;

bool hasExt(const std::vector<VkExtensionProperties>& list, const char* name) {
    for (const auto& e : list) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

std::string pipelineCacheFilePath(uint32_t vendorId, uint32_t deviceId, const uint8_t uuid[16]) {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::temp_directory_path(ec);
    if (ec || base.empty()) return {};
    char name[96];
    std::snprintf(name, sizeof(name), "elcpp_vk_%04x_%04x_%02x%02x%02x%02x.bin", vendorId, deviceId,
                  uuid[0], uuid[1], uuid[2], uuid[3]);
    return (base / name).string();
}

}  // namespace

class RendererVulkan final : public Renderer, public VkHost {
public:
    explicit RendererVulkan(bool allowSoftware) : allowSoftware_(allowSoftware) {}

    ~RendererVulkan() override { shutdown(); }

    bool initialize();

    // ---- Renderer 接口 ----
    const char* backendName() const override { return "vulkan"; }
    Surface* createSurface(const PresentDesc& desc) override;
    void setGrayscaleText(bool grayscale) override;
    void clearTextCache() override;
    bool deviceLost() const override { return deviceLost_; }
    void trim(bool aggressive = false) override;

    void markDeviceLost() { deviceLost_ = true; }
    void unregisterSurface(Surface* s) {
        surfaces_.erase(std::remove(surfaces_.begin(), surfaces_.end(), s), surfaces_.end());
    }
    void bumpFrameAndDrainRetired();

    // ---- VkHost 接口 ----
    const VkDispatch& vk() const override { return vk_; }
    VkInstance instance() const override { return instance_; }
    VkDevice device() const override { return device_; }
    VkPhysicalDevice physicalDevice() const override { return phys_; }
    VkQueue queue() const override { return queue_; }
    uint32_t queueFamily() const override { return queueFamily_; }
    VkAllocator& allocator() override { return allocator_; }
    VkDescriptorSetLayout texLayout() const override { return texLayout_; }
    VkPipelineLayout pipelineLayout() const override { return pipelineLayout_; }
    VkSampler linearSampler() const override { return linearSampler_; }
    VkSampler nearestSampler() const override { return nearestSampler_; }
    const PipelineSet& pipelines() const override { return pipelines_; }
    VkRenderPass offscreenRenderPass() const override { return offscreenRenderPass_; }
    VkRenderPass compositeRenderPass() const override { return compositeRenderPass_; }
    VkRenderPass mainRenderPass() const override { return mainRenderPass_; }
    VkFormat colorFormat() const override { return colorFormat_; }
    VkFormat stencilFormat() const override { return stencilFormat_; }
    VkFlags msaaSamples() const override { return msaaSamples_; }
    bool supportsDualSrcBlend() const override { return dualSrcBlend_; }
    const VkTex2D& whiteTex() const override { return whiteTex_; }

    bool createTexture2D(VkTex2D& out, int w, int h, VkFormat fmt, VkFlags extraUsage, bool nearest = false) override;
    void destroyTexture2D(VkTex2D& tex) override;
    void queueTextureUpload(VkTex2D* tex, int x, int y, int w, int h, const void* data, std::size_t bytes,
                            bool subRegion) override;
    void flushImmediateUploads() override;
    void setActiveFrameRings(DynamicRingBuffer* upload, DynamicRingBuffer* vertex) override {
        activeUploadRing_ = upload;
        activeVertexRing_ = vertex;
    }
    DynamicRingBuffer& uploadRing() override { return activeUploadRing_ ? *activeUploadRing_ : sharedUploadRing_; }
    DynamicRingBuffer& vertexRing() override { return activeVertexRing_ ? *activeVertexRing_ : sharedVertexRing_; }

    void flushQueuedUploadsToCmd(VkCommandBuffer cmd);

private:
    struct RetiredTex {
        VkTex2D tex;
        uint64_t readyFrame = 0;
    };
    struct PendingUpload {
        VkTex2D* tex = nullptr;
        VkBuffer srcBuffer = VK_NULL_U64;
        int x = 0, y = 0, w = 0, h = 0;
        VkDeviceSize offset = 0;
        bool subRegion = false;
    };

    bool selectPhysicalDevice();
    bool createDeviceAndQueues();
    bool createDescriptorInfra();
    bool createRenderPasses();
    bool createPipelines();
    bool createWhiteTexture();
    VkDescriptorSet allocTexDescriptor(VkDescriptorPool* outPool);
    void loadPipelineCache();
    void savePipelineCache();
    void destroyTexImmediate(VkTex2D& tex);
    void shutdown();

    bool allowSoftware_ = false;
    bool initialized_ = false;
    bool deviceLost_ = false;
    bool dualSrcBlend_ = false;
    uint64_t globalFrame_ = 0;

    VkDispatch vk_{};
    VkInstance instance_ = nullptr;
    VkPhysicalDevice phys_ = nullptr;
    VkPhysicalDeviceProperties physProps_{};
    VkDevice device_ = nullptr;
    VkQueue queue_ = nullptr;
    uint32_t queueFamily_ = 0;
    VkFormat colorFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkFormat stencilFormat_ = VK_FORMAT_S8_UINT;
    VkFlags msaaSamples_ = VK_SAMPLE_COUNT_4_BIT;

    VkAllocator allocator_;
    DynamicRingBuffer sharedUploadRing_;
    DynamicRingBuffer sharedVertexRing_;
    DynamicRingBuffer* activeUploadRing_ = nullptr;
    DynamicRingBuffer* activeVertexRing_ = nullptr;

    VkCommandPool immPool_ = VK_NULL_U64;
    VkCommandBuffer immCmd_ = nullptr;
    VkFence immFence_ = VK_NULL_U64;

    VkDescriptorSetLayout texLayout_ = VK_NULL_U64;
    VkPipelineLayout pipelineLayout_ = VK_NULL_U64;
    VkPipelineCache pipelineCache_ = VK_NULL_U64;
    VkSampler linearSampler_ = VK_NULL_U64;
    VkSampler nearestSampler_ = VK_NULL_U64;
    VkRenderPass mainRenderPass_ = VK_NULL_U64;
    VkRenderPass offscreenRenderPass_ = VK_NULL_U64;
    VkRenderPass compositeRenderPass_ = VK_NULL_U64;
    PipelineSet pipelines_{};
    VkTex2D whiteTex_{};

    struct PoolNode {
        VkDescriptorPool pool = VK_NULL_U64;
        uint32_t allocated = 0;
    };
    std::vector<PoolNode> descPools_;
    std::vector<RetiredTex> retired_;
    std::vector<PendingUpload> pendingUploads_;
    std::vector<Surface*> surfaces_;
};

bool RendererVulkan::initialize() {
    if (initialized_) return true;
    if (!vk_.loadLibrary()) return false;

    uint32_t extCount = 0;
    if (vk_.enumerateInstanceExtensionProperties(nullptr, &extCount, nullptr) != VK_SUCCESS || extCount == 0) {
        vk_.unload();
        return false;
    }
    std::vector<VkExtensionProperties> exts(extCount);
    vk_.enumerateInstanceExtensionProperties(nullptr, &extCount, exts.data());

#if defined(_WIN32)
    constexpr const char* kPlatSurfaceExt = "VK_KHR_win32_surface";
#else
    constexpr const char* kPlatSurfaceExt = "VK_KHR_xlib_surface";
#endif
    if (!hasExt(exts, "VK_KHR_surface") || !hasExt(exts, kPlatSurfaceExt)) {
        vk_.unload();
        return false;
    }

    const char* enabledExts[] = { "VK_KHR_surface", kPlatSurfaceExt };
    VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "elcpp", 1, "elcpp_vk", 1, makeApiVersion(1, 1, 0) };
    VkInstanceCreateInfo ici{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 2, enabledExts };
    if (vk_.createInstance(&ici, nullptr, &instance_) != VK_SUCCESS || !instance_) {
        vk_.unload();
        return false;
    }
    if (!vk_.loadInstance(instance_)) {
        shutdown();
        return false;
    }
    if (!selectPhysicalDevice() || !createDeviceAndQueues()) {
        shutdown();
        return false;
    }

    allocator_.init(&vk_, phys_, device_);
    sharedUploadRing_.init(&vk_, &allocator_, device_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 64ull * 1024ull);
    sharedVertexRing_.init(&vk_, &allocator_, device_, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 64ull * 1024ull);

    if (!createDescriptorInfra() || !createRenderPasses() || !createPipelines() || !createWhiteTexture()) {
        shutdown();
        return false;
    }

    initialized_ = true;
    logMessage(LogLevel::Info, "gfx  ", "vulkan initialized | gpu=%s dualSrcBlend=%d msaa=%u",
               physProps_.deviceName, dualSrcBlend_ ? 1 : 0, static_cast<unsigned>(msaaSamples_));
    return true;
}

bool RendererVulkan::selectPhysicalDevice() {
    uint32_t count = 0;
    if (vk_.enumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS || count == 0) return false;
    std::vector<VkPhysicalDevice> devices(count);
    vk_.enumeratePhysicalDevices(instance_, &count, devices.data());

    auto scoreOf = [&](VkPhysicalDevice pd, uint32_t& outQueue) -> int {
        VkPhysicalDeviceProperties p{};
        vk_.getPhysicalDeviceProperties(pd, &p);
        if (p.apiVersion < makeApiVersion(1, 0, 0)) return -1;
        if (!allowSoftware_ && p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) return -1;

        uint32_t devExtCount = 0;
        vk_.enumerateDeviceExtensionProperties(pd, nullptr, &devExtCount, nullptr);
        std::vector<VkExtensionProperties> dexts(devExtCount);
        if (devExtCount) vk_.enumerateDeviceExtensionProperties(pd, nullptr, &devExtCount, dexts.data());
        if (!hasExt(dexts, "VK_KHR_swapchain")) return -1;

        uint32_t qCount = 0;
        vk_.getPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qCount);
        vk_.getPhysicalDeviceQueueFamilyProperties(pd, &qCount, qf.data());
        uint32_t foundQ = UINT32_MAX;
        for (uint32_t qi = 0; qi < qCount; ++qi) {
            if ((qf[qi].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
                foundQ = qi;
                break;
            }
        }
        if (foundQ == UINT32_MAX) return -1;
        outQueue = foundQ;

        switch (p.deviceType) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 1000;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 500;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 200;
            case VK_PHYSICAL_DEVICE_TYPE_CPU: return 50;
            default: return 100;
        }
    };

    int bestScore = -1;
    VkPhysicalDevice bestPd = nullptr;
    uint32_t bestQ = 0;
    for (VkPhysicalDevice pd : devices) {
        uint32_t q = 0;
        const int s = scoreOf(pd, q);
        if (s > bestScore) {
            bestScore = s;
            bestPd = pd;
            bestQ = q;
        }
    }
    if (!bestPd) return false;
    phys_ = bestPd;
    queueFamily_ = bestQ;
    vk_.getPhysicalDeviceProperties(phys_, &physProps_);

    // 探测 Stencil 格式（AMD 常用 S8_UINT 或 D32_SFLOAT_S8_UINT，不支持 D24_S8）与 4x MSAA 支持度
    const VkFormat stencilCandidates[] = {
        VK_FORMAT_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT
    };
    stencilFormat_ = VK_FORMAT_UNDEFINED;
    for (VkFormat f : stencilCandidates) {
        VkFormatProperties fp{};
        vk_.getPhysicalDeviceFormatProperties(phys_, f, &fp);
        if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) {
            stencilFormat_ = f;
            break;
        }
    }
    if (stencilFormat_ == VK_FORMAT_UNDEFINED) return false;

    const bool has4x = (physProps_.limits.framebufferColorSampleCounts & VK_SAMPLE_COUNT_4_BIT) != 0 &&
                       (physProps_.limits.framebufferStencilSampleCounts & VK_SAMPLE_COUNT_4_BIT) != 0;
    msaaSamples_ = has4x ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    return true;
}

bool RendererVulkan::createDeviceAndQueues() {
    VkPhysicalDeviceFeatures avail{};
    vk_.getPhysicalDeviceFeatures(phys_, &avail);
    dualSrcBlend_ = (avail.dualSrcBlend == VK_TRUE);

    VkPhysicalDeviceFeatures enabled{};
    if (dualSrcBlend_) enabled.dualSrcBlend = VK_TRUE;

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, queueFamily_, 1, &prio };
    const char* devExts[] = { "VK_KHR_swapchain" };
    VkDeviceCreateInfo dci{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci, 0, nullptr, 1, devExts, &enabled };
    if (vk_.createDevice(phys_, &dci, nullptr, &device_) != VK_SUCCESS || !device_) return false;
    if (!vk_.loadDevice(device_)) return false;
    vk_.getDeviceQueue(device_, queueFamily_, 0, &queue_);

    VkCommandPoolCreateInfo cpci{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                  VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queueFamily_ };
    if (vk_.createCommandPool(device_, &cpci, nullptr, &immPool_) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cbai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, immPool_,
                                      VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    if (vk_.allocateCommandBuffers(device_, &cbai, &immCmd_) != VK_SUCCESS) return false;
    VkFenceCreateInfo fci{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
    if (vk_.createFence(device_, &fci, nullptr, &immFence_) != VK_SUCCESS) return false;

    loadPipelineCache();
    return true;
}

void RendererVulkan::loadPipelineCache() {
    const std::string path = pipelineCacheFilePath(physProps_.vendorID, physProps_.deviceID, physProps_.pipelineCacheUUID);
    std::vector<uint8_t> data;
    if (!path.empty()) {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (in.is_open()) {
            const auto sz = in.tellg();
            if (sz > 0 && sz < 16 * 1024 * 1024) {
                data.resize(static_cast<size_t>(sz));
                in.seekg(0);
                in.read(reinterpret_cast<char*>(data.data()), sz);
            }
        }
    }
    VkPipelineCacheCreateInfo pcci{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, nullptr, 0, data.size(),
                                    data.empty() ? nullptr : data.data() };
    vk_.createPipelineCache(device_, &pcci, nullptr, &pipelineCache_);
}

void RendererVulkan::savePipelineCache() {
    if (pipelineCache_ == VK_NULL_U64) return;
    std::size_t sz = 0;
    if (vk_.getPipelineCacheData(device_, pipelineCache_, &sz, nullptr) != VK_SUCCESS || sz == 0) return;
    std::vector<uint8_t> data(sz);
    if (vk_.getPipelineCacheData(device_, pipelineCache_, &sz, data.data()) != VK_SUCCESS) return;
    const std::string path = pipelineCacheFilePath(physProps_.vendorID, physProps_.deviceID, physProps_.pipelineCacheUUID);
    if (!path.empty()) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (out.is_open()) out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(sz));
    }
}

bool RendererVulkan::createDescriptorInfra() {
    VkDescriptorSetLayoutBinding bind{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo dslci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &bind };
    if (vk_.createDescriptorSetLayout(device_, &dslci, nullptr, &texLayout_) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 96 };
    VkPipelineLayoutCreateInfo plci{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &texLayout_, 1, &pcr };
    if (vk_.createPipelineLayout(device_, &plci, nullptr, &pipelineLayout_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo lsci{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, nullptr, 0,
                              VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, 0.f, VK_FALSE, 1.f, VK_FALSE, VK_COMPARE_OP_NEVER,
                              0.f, 0.f, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE };
    if (vk_.createSampler(device_, &lsci, nullptr, &linearSampler_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo nsci = lsci;
    nsci.magFilter = VK_FILTER_NEAREST;
    nsci.minFilter = VK_FILTER_NEAREST;
    if (vk_.createSampler(device_, &nsci, nullptr, &nearestSampler_) != VK_SUCCESS) return false;
    return true;
}

bool RendererVulkan::createRenderPasses() {
    // 主窗口 RenderPass：直接 1x 输出到 Swapchain，省去全屏 4x MSAA 颜色与模板附件的显存常驻
    VkAttachmentDescription mainAtt{ 0, colorFormat_, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                     VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                     VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
    VkAttachmentReference mainCref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription mainSub{ 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &mainCref, nullptr, nullptr, 0, nullptr };
    VkSubpassDependency mainDep{ VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_DEPENDENCY_BY_REGION_BIT };
    VkRenderPassCreateInfo mainRpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &mainAtt, 1, &mainSub, 1, &mainDep };

    auto buildOffscreenPass = [&](VkRenderPass& out) -> bool {
        // 上一帧或早先 Pass 读过 resolved 纹理后转回 ATTACHMENT 时，须等 FRAGMENT_SHADER 完成读取
        const VkSubpassDependency deps[2]{
            { VK_SUBPASS_EXTERNAL, 0,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                  VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_DEPENDENCY_BY_REGION_BIT },
            { 0, VK_SUBPASS_EXTERNAL,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_DEPENDENCY_BY_REGION_BIT },
        };
        if (msaaSamples_ == VK_SAMPLE_COUNT_4_BIT) {
            VkAttachmentDescription atts[3]{
                { 0, colorFormat_, VK_SAMPLE_COUNT_4_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                  VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
                { 0, stencilFormat_, VK_SAMPLE_COUNT_4_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                  VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
                { 0, colorFormat_, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                  VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            };
            VkAttachmentReference cref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
            VkAttachmentReference dsref{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
            VkAttachmentReference rref{ 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
            VkSubpassDescription sub{ 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &cref, &rref, &dsref, 0, nullptr };
            VkRenderPassCreateInfo rpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 3, atts, 1, &sub, 2, deps };
            return vk_.createRenderPass(device_, &rpci, nullptr, &out) == VK_SUCCESS;
        }
        VkAttachmentDescription atts[2]{
            { 0, colorFormat_, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
              VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { 0, stencilFormat_, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
              VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
        };
        VkAttachmentReference cref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkAttachmentReference dsref{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sub{ 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &cref, nullptr, &dsref, 0, nullptr };
        VkRenderPassCreateInfo rpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 2, atts, 1, &sub, 2, deps };
        return vk_.createRenderPass(device_, &rpci, nullptr, &out) == VK_SUCCESS;
    };

    VkAttachmentDescription compAtt{ 0, colorFormat_, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD,
                                     VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                     VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkAttachmentReference compRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription compSub{ 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &compRef, nullptr, nullptr, 0, nullptr };
    VkSubpassDependency compDeps[2]{
        { VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT },
        { 0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
          VK_DEPENDENCY_BY_REGION_BIT },
    };
    VkRenderPassCreateInfo compRpci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &compAtt, 1, &compSub, 2, compDeps };

    return vk_.createRenderPass(device_, &mainRpci, nullptr, &mainRenderPass_) == VK_SUCCESS &&
           buildOffscreenPass(offscreenRenderPass_) &&
           vk_.createRenderPass(device_, &compRpci, nullptr, &compositeRenderPass_) == VK_SUCCESS;
}

bool RendererVulkan::createPipelines() {
    auto makeMod = [&](const uint32_t* words, std::size_t bytes) -> VkShaderModule {
        VkShaderModuleCreateInfo ci{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, words };
        VkShaderModule m = VK_NULL_U64;
        if (vk_.createShaderModule(device_, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_U64;
        return m;
    };

    VkShaderModule vsQuad = makeMod(kSdfQuadVertSpv, sizeof(kSdfQuadVertSpv));
    VkShaderModule fsQuad = makeMod(kSdfQuadFragSpv, sizeof(kSdfQuadFragSpv));
    VkShaderModule fsCt   = dualSrcBlend_ ? makeMod(kGlyphClearFragSpv, sizeof(kGlyphClearFragSpv)) : VK_NULL_U64;
    VkShaderModule vsSt   = makeMod(kPathStencilVertSpv, sizeof(kPathStencilVertSpv));
    VkShaderModule fsEmp  = makeMod(kEmptyFragSpv, sizeof(kEmptyFragSpv));
    VkShaderModule vsSol  = makeMod(kPathSolidVertSpv, sizeof(kPathSolidVertSpv));
    VkShaderModule fsSol  = makeMod(kPathSolidFragSpv, sizeof(kPathSolidFragSpv));

    auto destroyMods = [&] {
        for (VkShaderModule m : { vsQuad, fsQuad, fsCt, vsSt, fsEmp, vsSol, fsSol }) {
            if (m != VK_NULL_U64) vk_.destroyShaderModule(device_, m, nullptr);
        }
    };
    if (!vsQuad || !fsQuad || !vsSt || !fsEmp || !vsSol || !fsSol || (dualSrcBlend_ && !fsCt)) {
        destroyMods();
        return false;
    }

    VkVertexInputAttributeDescription quadAttrs[14]{};
    for (uint32_t i = 0; i < 14; ++i) quadAttrs[i] = { i, 0, VK_FORMAT_R32G32B32A32_SFLOAT, i * 16 };
    VkVertexInputBindingDescription quadBind{ 0, sizeof(SdfInstance), VK_VERTEX_INPUT_RATE_INSTANCE };
    VkPipelineVertexInputStateCreateInfo viQuad{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0,
                                                 1, &quadBind, 14, quadAttrs };

    VkVertexInputBindingDescription posBind{ 0, sizeof(Point), VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription posAttr{ 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 };
    VkPipelineVertexInputStateCreateInfo viPos{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0,
                                                1, &posBind, 1, &posAttr };

    VkPipelineInputAssemblyStateCreateInfo iaStrip{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                   nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_FALSE };
    VkPipelineInputAssemblyStateCreateInfo iaTri{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE };
    VkPipelineViewportStateCreateInfo vp{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr };
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, nullptr, 0,
                                               VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE,
                                               VK_FRONT_FACE_CLOCKWISE, VK_FALSE, 0.f, 0.f, 0.f, 1.f };
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0,
                                             msaaSamples_, VK_FALSE, 1.f, nullptr, VK_FALSE, VK_FALSE };
    VkDynamicState dyns[2]{ VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyns };

    VkPipelineDepthStencilStateCreateInfo dsOff{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, nullptr, 0,
                                                 VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_FALSE, VK_FALSE,
                                                 {}, {}, 0.f, 1.f };
    // Stencil 缠绕数写入：正面递增、背面递减，低 8 位全权服务于当前路径 Pass
    VkPipelineDepthStencilStateCreateInfo dsWrite{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, nullptr, 0,
                                                   VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_FALSE, VK_TRUE,
                                                   { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, 0u },
                                                   { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, 0u },
                                                   0.f, 1.f };
    // EvenOdd 奇偶填充 Stencil 写入：每次三角形覆盖按位翻转，奇数次非零、偶数次归零，复用同一 Cover 管线着色并清零
    VkPipelineDepthStencilStateCreateInfo dsWriteEvenOdd{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, nullptr, 0,
                                                          VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_FALSE, VK_TRUE,
                                                          { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, 0u },
                                                          { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFFu, 0xFFu, 0u },
                                                          0.f, 1.f };
    // Cover Pass：非零即填充并在通过或失败时顺手清零 Stencil，确保紧接下一个路径干净独立
    VkPipelineDepthStencilStateCreateInfo dsCover{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, nullptr, 0,
                                                   VK_FALSE, VK_FALSE, VK_COMPARE_OP_ALWAYS, VK_FALSE, VK_TRUE,
                                                   { VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, VK_COMPARE_OP_NOT_EQUAL, 0xFFu, 0xFFu, 0u },
                                                   { VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, VK_COMPARE_OP_NOT_EQUAL, 0xFFu, 0xFFu, 0u },
                                                   0.f, 1.f };

    VkPipelineColorBlendAttachmentState cbPremul{ VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
                                                  VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_COLOR_COMPONENT_ALL };
    VkPipelineColorBlendAttachmentState cbDestOut{ VK_TRUE, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
                                                   VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_COLOR_COMPONENT_ALL };
    VkPipelineColorBlendAttachmentState cbDual{ VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR, VK_BLEND_OP_ADD,
                                                VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA, VK_BLEND_OP_ADD, VK_COLOR_COMPONENT_ALL };
    VkPipelineColorBlendAttachmentState cbNoWrite{ VK_FALSE, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD,
                                                   VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 0u };

    auto buildPipe = [&](VkShaderModule v, VkShaderModule f, const VkPipelineVertexInputStateCreateInfo* vi,
                         const VkPipelineInputAssemblyStateCreateInfo* ia,
                         const VkPipelineDepthStencilStateCreateInfo* ds,
                         const VkPipelineColorBlendAttachmentState* cba,
                         VkRenderPass targetRp, VkFlags samples) -> VkPipeline {
        VkPipelineShaderStageCreateInfo st[2]{
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, v, "main", nullptr },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, f, "main", nullptr },
        };
        VkPipelineMultisampleStateCreateInfo msCustom = ms;
        msCustom.rasterizationSamples = samples;
        VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0,
                                                VK_FALSE, VK_LOGIC_OP_COPY, 1, cba, { 0.f, 0.f, 0.f, 0.f } };
        VkGraphicsPipelineCreateInfo gp{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, nullptr, 0, 2, st, vi, ia,
                                         nullptr, &vp, &rs, &msCustom, ds, &cb, &dyn, pipelineLayout_, targetRp, 0,
                                         VK_NULL_U64, -1 };
        VkPipeline out = VK_NULL_U64;
        if (vk_.createGraphicsPipelines(device_, pipelineCache_, 1, &gp, nullptr, &out) != VK_SUCCESS) return VK_NULL_U64;
        return out;
    };

    pipelines_.uberPremul = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsOff, &cbPremul, mainRenderPass_, VK_SAMPLE_COUNT_1_BIT);
    pipelines_.uberDestOut = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsOff, &cbDestOut, mainRenderPass_, VK_SAMPLE_COUNT_1_BIT);
    if (dualSrcBlend_) pipelines_.glyphClearType = buildPipe(vsQuad, fsCt, &viQuad, &iaStrip, &dsOff, &cbDual, mainRenderPass_, VK_SAMPLE_COUNT_1_BIT);
    pipelines_.uberPremul1x = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsOff, &cbPremul, compositeRenderPass_, VK_SAMPLE_COUNT_1_BIT);
    pipelines_.uberPremulOffscreen = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsOff, &cbPremul, offscreenRenderPass_, msaaSamples_);
    pipelines_.uberDestOutOffscreen = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsOff, &cbDestOut, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathStencil = buildPipe(vsSt, fsEmp, &viPos, &iaTri, &dsWrite, &cbNoWrite, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathStencilEvenOdd = buildPipe(vsSt, fsEmp, &viPos, &iaTri, &dsWriteEvenOdd, &cbNoWrite, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathCover = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsCover, &cbPremul, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathCoverDestOut = buildPipe(vsQuad, fsQuad, &viQuad, &iaStrip, &dsCover, &cbDestOut, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathSolid = buildPipe(vsSol, fsSol, &viPos, &iaTri, &dsOff, &cbPremul, offscreenRenderPass_, msaaSamples_);
    pipelines_.pathSolidDestOut = buildPipe(vsSol, fsSol, &viPos, &iaTri, &dsOff, &cbDestOut, offscreenRenderPass_, msaaSamples_);

    destroyMods();
    return pipelines_.uberPremul && pipelines_.uberDestOut && pipelines_.uberPremul1x &&
           pipelines_.uberPremulOffscreen && pipelines_.uberDestOutOffscreen && pipelines_.pathStencil &&
           pipelines_.pathStencilEvenOdd && pipelines_.pathCover && pipelines_.pathCoverDestOut && pipelines_.pathSolid &&
           pipelines_.pathSolidDestOut && (!dualSrcBlend_ || pipelines_.glyphClearType);
}

VkDescriptorSet RendererVulkan::allocTexDescriptor(VkDescriptorPool* outPool) {
    if (outPool) *outPool = VK_NULL_U64;
    for (PoolNode& node : descPools_) {
        if (node.allocated < kDescPoolChunk) {
            VkDescriptorSetAllocateInfo dsai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                              node.pool, 1, &texLayout_ };
            VkDescriptorSet ds = VK_NULL_U64;
            if (vk_.allocateDescriptorSets(device_, &dsai, &ds) == VK_SUCCESS) {
                ++node.allocated;
                if (outPool) *outPool = node.pool;
                return ds;
            }
        }
    }
    VkDescriptorPoolSize psz{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kDescPoolChunk };
    VkDescriptorPoolCreateInfo dpci{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr,
                                     VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, kDescPoolChunk, 1, &psz };
    VkDescriptorPool pool = VK_NULL_U64;
    if (vk_.createDescriptorPool(device_, &dpci, nullptr, &pool) != VK_SUCCESS) return VK_NULL_U64;
    descPools_.push_back(PoolNode{ pool, 0 });
    VkDescriptorSetAllocateInfo dsai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &texLayout_ };
    VkDescriptorSet ds = VK_NULL_U64;
    if (vk_.allocateDescriptorSets(device_, &dsai, &ds) != VK_SUCCESS) return VK_NULL_U64;
    descPools_.back().allocated = 1;
    if (outPool) *outPool = pool;
    return ds;
}

bool RendererVulkan::createTexture2D(VkTex2D& out, int w, int h, VkFormat fmt, VkFlags extraUsage, bool nearest) {
    out = VkTex2D{};
    if (w <= 0 || h <= 0) return false;
    VkImageCreateInfo ici{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D, fmt,
                           { static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1u }, 1u, 1u,
                           VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                           VK_IMAGE_USAGE_SAMPLED_BIT | extraUsage, VK_SHARING_MODE_EXCLUSIVE,
                           0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED };
    if (vk_.createImage(device_, &ici, nullptr, &out.image) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vk_.getImageMemoryRequirements(device_, out.image, &req);
    out.mem = allocator_.alloc(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!out.mem.valid() || vk_.bindImageMemory(device_, out.image, out.mem.memory, out.mem.offset) != VK_SUCCESS) {
        destroyTexImmediate(out);
        return false;
    }

    VkImageViewCreateInfo vci{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, out.image, VK_IMAGE_VIEW_TYPE_2D, fmt,
                               { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                 VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY },
                               { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vk_.createImageView(device_, &vci, nullptr, &out.view) != VK_SUCCESS) {
        destroyTexImmediate(out);
        return false;
    }

    out.descSet = allocTexDescriptor(&out.descPool);
    if (out.descSet == VK_NULL_U64) {
        destroyTexImmediate(out);
        return false;
    }
    VkDescriptorImageInfo dii{ nearest ? nearestSampler_ : linearSampler_, out.view,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wds{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, out.descSet, 0, 0, 1,
                              VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii, nullptr, nullptr };
    vk_.updateDescriptorSets(device_, 1, &wds, 0, nullptr);

    out.format = fmt;
    out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    out.width = w;
    out.height = h;
    out.generation = 1;
    return true;
}

void RendererVulkan::destroyTexImmediate(VkTex2D& tex) {
    if (device_) {
        if (tex.descSet != VK_NULL_U64 && tex.descPool != VK_NULL_U64) {
            if (vk_.freeDescriptorSets(device_, tex.descPool, 1, &tex.descSet) == VK_SUCCESS) {
                for (PoolNode& p : descPools_) {
                    if (p.pool == tex.descPool && p.allocated > 0) {
                        --p.allocated;
                        break;
                    }
                }
            }
        }
        if (tex.view != VK_NULL_U64) vk_.destroyImageView(device_, tex.view, nullptr);
        if (tex.image != VK_NULL_U64) vk_.destroyImage(device_, tex.image, nullptr);
    }
    allocator_.free(tex.mem);
    tex = VkTex2D{};
}

void RendererVulkan::destroyTexture2D(VkTex2D& tex) {
    if (!tex.valid()) {
        tex = VkTex2D{};
        return;
    }
    // 将正在使用的未完成挂载上传一起取消标记（如果正好在本帧被删除）
    pendingUploads_.erase(
        std::remove_if(pendingUploads_.begin(), pendingUploads_.end(),
                       [&](const PendingUpload& u) { return u.tex == &tex; }),
        pendingUploads_.end());
    retired_.push_back(RetiredTex{ tex, globalFrame_ + kRetireFramesDelay });
    tex = VkTex2D{};
}

void RendererVulkan::queueTextureUpload(VkTex2D* tex, int x, int y, int w, int h, const void* data, std::size_t bytes,
                                        bool subRegion) {
    if (!tex || !tex->valid() || !data || bytes == 0 || w <= 0 || h <= 0) return;
    DynamicRingBuffer& ring = uploadRing();
    DynamicRingBuffer::Slice slice = ring.allocate(bytes, 4);
    if (!slice.valid()) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "queueTextureUpload: upload ring exhausted (%zu bytes)", bytes);
        return;
    }
    std::memcpy(slice.cpuPtr, data, bytes);
    pendingUploads_.push_back(PendingUpload{ tex, slice.buffer, x, y, w, h, slice.offset, subRegion });
    // 若不在窗口出帧上下文中（例如 ImageStore::create()），立即异步提交并同步完成
    if (activeUploadRing_ == nullptr && initialized_) flushImmediateUploads();
}

void RendererVulkan::flushQueuedUploadsToCmd(VkCommandBuffer cmd) {
    if (pendingUploads_.empty()) return;

    for (const PendingUpload& up : pendingUploads_) {
        if (!up.tex || !up.tex->valid() || up.srcBuffer == VK_NULL_U64) continue;
        VkTex2D& tex = *up.tex;
        if (tex.layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            const VkImageLayout oldL = tex.layout;
            const VkFlags srcStage = (oldL == VK_IMAGE_LAYOUT_UNDEFINED)
                                         ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                                         : (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
            const VkFlags srcAccess = (oldL == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ? VK_ACCESS_SHADER_READ_BIT : 0u;
            VkImageMemoryBarrier bar{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, srcAccess,
                                      VK_ACCESS_TRANSFER_WRITE_BIT, oldL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, tex.image,
                                      { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vk_.cmdPipelineBarrier(cmd, srcStage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &bar);
            tex.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        }
        VkBufferImageCopy region{
            up.offset, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            { up.x, up.y, 0 }, { static_cast<uint32_t>(up.w), static_cast<uint32_t>(up.h), 1u }
        };
        vk_.cmdCopyBufferToImage(cmd, up.srcBuffer, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }

    // 统一将本批目标转回 SHADER_READ_ONLY_OPTIMAL
    for (const PendingUpload& up : pendingUploads_) {
        if (!up.tex || !up.tex->valid()) continue;
        VkTex2D& tex = *up.tex;
        if (tex.layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            VkImageMemoryBarrier bar{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                      VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                                      VK_QUEUE_FAMILY_IGNORED, tex.image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vk_.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                   0, 0, nullptr, 0, nullptr, 1, &bar);
            tex.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    pendingUploads_.clear();
}

void RendererVulkan::flushImmediateUploads() {
    if (pendingUploads_.empty() || !device_) return;
    vk_.resetCommandBuffer(immCmd_, 0);
    VkCommandBufferBeginInfo cbi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                  VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk_.beginCommandBuffer(immCmd_, &cbi);
    flushQueuedUploadsToCmd(immCmd_);
    vk_.endCommandBuffer(immCmd_);
    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &immCmd_, 0, nullptr };
    vk_.resetFences(device_, 1, &immFence_);
    vk_.queueSubmit(queue_, 1, &si, immFence_);
    vk_.waitForFences(device_, 1, &immFence_, VK_TRUE, UINT64_MAX);
    sharedUploadRing_.resetFrame();
}

bool RendererVulkan::createWhiteTexture() {
    if (!createTexture2D(whiteTex_, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT, true)) {
        return false;
    }
    const uint32_t whitePixel = 0xFFFFFFFFu;
    queueTextureUpload(&whiteTex_, 0, 0, 1, 1, &whitePixel, sizeof(whitePixel), false);
    flushImmediateUploads();
    return true;
}

void RendererVulkan::bumpFrameAndDrainRetired() {
    ++globalFrame_;
    for (size_t i = 0; i < retired_.size();) {
        if (globalFrame_ >= retired_[i].readyFrame) {
            destroyTexImmediate(retired_[i].tex);
            retired_.erase(retired_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

Surface* RendererVulkan::createSurface(const PresentDesc& desc) {
    if (!initialized_ || deviceLost_) return nullptr;
    return createSurfaceVk(this, this, surfaces_, desc);
}

void RendererVulkan::setGrayscaleText(bool grayscale) {
    for (Surface* s : surfaces_) syncSurfaceGrayscale(s, grayscale);
}

void RendererVulkan::clearTextCache() {
    for (Surface* s : surfaces_) s->shaper().clearCache();
}

void RendererVulkan::trim(bool aggressive) {
    if (!device_) return;
    if (aggressive) vk_.deviceWaitIdle(device_);
    for (Surface* s : surfaces_) trimSurfaceVk(s, aggressive);
    for (size_t i = 0; i < retired_.size();) {
        if (aggressive || globalFrame_ >= retired_[i].readyFrame) {
            destroyTexImmediate(retired_[i].tex);
            retired_.erase(retired_.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    if (aggressive) {
        sharedUploadRing_.shrinkTo(64ull * 1024ull);
        sharedVertexRing_.shrinkTo(64ull * 1024ull);
    }
    allocator_.trim();
}

void RendererVulkan::shutdown() {
    if (device_) {
        vk_.deviceWaitIdle(device_);
        savePipelineCache();
        for (auto& rt : retired_) destroyTexImmediate(rt.tex);
        retired_.clear();
        destroyTexImmediate(whiteTex_);
        sharedUploadRing_.destroy();
        sharedVertexRing_.destroy();

        auto killPipe = [&](VkPipeline& p) {
            if (p != VK_NULL_U64) vk_.destroyPipeline(device_, p, nullptr);
            p = VK_NULL_U64;
        };
        killPipe(pipelines_.uberPremul);
        killPipe(pipelines_.uberDestOut);
        killPipe(pipelines_.glyphClearType);
        killPipe(pipelines_.uberPremul1x);
        killPipe(pipelines_.uberPremulOffscreen);
        killPipe(pipelines_.uberDestOutOffscreen);
        killPipe(pipelines_.pathStencil);
        killPipe(pipelines_.pathStencilEvenOdd);
        killPipe(pipelines_.pathCover);
        killPipe(pipelines_.pathCoverDestOut);
        killPipe(pipelines_.pathSolid);
        killPipe(pipelines_.pathSolidDestOut);

        if (mainRenderPass_ != VK_NULL_U64) vk_.destroyRenderPass(device_, mainRenderPass_, nullptr);
        if (offscreenRenderPass_ != VK_NULL_U64) vk_.destroyRenderPass(device_, offscreenRenderPass_, nullptr);
        if (compositeRenderPass_ != VK_NULL_U64) vk_.destroyRenderPass(device_, compositeRenderPass_, nullptr);
        if (pipelineCache_ != VK_NULL_U64) vk_.destroyPipelineCache(device_, pipelineCache_, nullptr);
        if (pipelineLayout_ != VK_NULL_U64) vk_.destroyPipelineLayout(device_, pipelineLayout_, nullptr);
        if (texLayout_ != VK_NULL_U64) vk_.destroyDescriptorSetLayout(device_, texLayout_, nullptr);
        if (linearSampler_ != VK_NULL_U64) vk_.destroySampler(device_, linearSampler_, nullptr);
        if (nearestSampler_ != VK_NULL_U64) vk_.destroySampler(device_, nearestSampler_, nullptr);
        for (PoolNode& p : descPools_) {
            if (p.pool != VK_NULL_U64) vk_.destroyDescriptorPool(device_, p.pool, nullptr);
        }
        descPools_.clear();
        if (immFence_ != VK_NULL_U64) vk_.destroyFence(device_, immFence_, nullptr);
        if (immPool_ != VK_NULL_U64) vk_.destroyCommandPool(device_, immPool_, nullptr);
        allocator_.shutdown();
        vk_.destroyDevice(device_, nullptr);
        device_ = nullptr;
    }
    if (instance_) {
        vk_.destroyInstance(instance_, nullptr);
        instance_ = nullptr;
    }
    vk_.unload();
    initialized_ = false;
}

// 供 surface_vk 触发整队列 upload flush 的内部桥
void flushRendererUploadsToCmd(VkHost* host, VkCommandBuffer cmd) {
    static_cast<RendererVulkan*>(host)->flushQueuedUploadsToCmd(cmd);
}

void notifyRendererFrameTick(VkHost* host) {
    static_cast<RendererVulkan*>(host)->bumpFrameAndDrainRetired();
}

void markRendererDeviceLost(Renderer* owner) {
    static_cast<RendererVulkan*>(owner)->markDeviceLost();
}

void detachSurfaceFromRenderer(Renderer* owner, Surface* surface) {
    static_cast<RendererVulkan*>(owner)->unregisterSurface(surface);
}

}  // namespace el::vk

el::Renderer* el::createVulkanRenderer(bool allowSoftware) {
    auto* r = new el::vk::RendererVulkan(allowSoftware);
    if (!r->initialize()) {
        delete r;
        return nullptr;
    }
    return r;
}
