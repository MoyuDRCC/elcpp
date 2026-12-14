// 轻量级 Vulkan 显存分页分配器与每帧动态 Ring Buffer：零第三方 VMA 依赖。
#pragma once

#include "vk_loader.h"

#include <cstdint>
#include <vector>

namespace el::vk {

struct MemoryBlock {
    VkDeviceMemory memory = VK_NULL_U64;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    uint32_t pageId = UINT32_MAX;
    void* mapped = nullptr;

    bool valid() const { return memory != VK_NULL_U64; }
};

class VkAllocator {
public:
    void init(const VkDispatch* vk, VkPhysicalDevice phys, VkDevice dev, VkDeviceSize pageSize = 2ull * 1024ull * 1024ull);
    void shutdown();

    MemoryBlock alloc(const VkMemoryRequirements& req, VkFlags requiredProps, VkFlags preferredProps = 0);
    void free(const MemoryBlock& block);
    void trim();

    uint32_t findMemoryType(uint32_t typeBits, VkFlags props) const;
    VkDeviceSize totalAllocatedBytes() const { return totalPageBytes_; }

private:
    struct Span {
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
    };
    struct Page {
        VkDeviceMemory memory = VK_NULL_U64;
        uint32_t memoryType = 0;
        VkDeviceSize size = 0;
        void* mapped = nullptr;
        bool hostVisible = false;
        bool dedicated = false;
        std::vector<Span> freeSpans;
        std::size_t liveAllocs = 0;
    };

    const VkDispatch* vk_ = nullptr;
    VkDevice dev_ = nullptr;
    VkPhysicalDeviceMemoryProperties memProps_{};
    VkDeviceSize pageSize_ = 2ull * 1024ull * 1024ull;
    VkDeviceSize totalPageBytes_ = 0;
    std::vector<Page> pages_;
};

// 每帧动态只写 Host-Visible 缓冲：按 Frames-in-Flight 轮转使用，支持空闲收缩
class DynamicRingBuffer {
public:
    struct Slice {
        VkBuffer buffer = VK_NULL_U64;
        VkDeviceSize offset = 0;
        void* cpuPtr = nullptr;
        bool valid() const { return buffer != VK_NULL_U64 && cpuPtr != nullptr; }
    };

    void init(const VkDispatch* vk, VkAllocator* alloc, VkDevice dev, VkFlags usage, VkDeviceSize initialCap = 64ull * 1024ull);
    void destroy();
    void resetFrame();
    Slice allocate(VkDeviceSize size, VkDeviceSize alignment = 16);
    void shrinkTo(VkDeviceSize targetCap);

private:
    bool ensureCapacity(VkDeviceSize minCap);

    const VkDispatch* vk_ = nullptr;
    VkAllocator* alloc_ = nullptr;
    VkDevice dev_ = nullptr;
    VkFlags usage_ = 0;
    VkDeviceSize initialCap_ = 0;

    VkBuffer buffer_ = VK_NULL_U64;
    MemoryBlock mem_{};
    VkDeviceSize capacity_ = 0;
    VkDeviceSize head_ = 0;
    std::vector<std::pair<VkBuffer, MemoryBlock>> retired_;
};

}  // namespace el::vk
