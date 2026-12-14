#include "vk_memory.h"

#include <algorithm>

namespace el::vk {
namespace {

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize align) {
    if (align <= 1) return v;
    const VkDeviceSize mask = align - 1;
    return (v + mask) & ~mask;
}

}  // namespace

void VkAllocator::init(const VkDispatch* vk, VkPhysicalDevice phys, VkDevice dev, VkDeviceSize pageSize) {
    vk_ = vk;
    dev_ = dev;
    pageSize_ = pageSize;
    totalPageBytes_ = 0;
    if (vk_ && phys) vk_->getPhysicalDeviceMemoryProperties(phys, &memProps_);
}

void VkAllocator::shutdown() {
    if (vk_ && dev_) {
        for (Page& p : pages_) {
            if (p.memory != VK_NULL_U64) {
                if (p.mapped) vk_->unmapMemory(dev_, p.memory);
                vk_->freeMemory(dev_, p.memory, nullptr);
            }
        }
    }
    pages_.clear();
    totalPageBytes_ = 0;
    dev_ = nullptr;
    vk_ = nullptr;
}

uint32_t VkAllocator::findMemoryType(uint32_t typeBits, VkFlags props) const {
    for (uint32_t i = 0; i < memProps_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 && (memProps_.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return UINT32_MAX;
}

MemoryBlock VkAllocator::alloc(const VkMemoryRequirements& req, VkFlags requiredProps, VkFlags preferredProps) {
    if (!vk_ || !dev_ || req.size == 0) return {};
    uint32_t typeIndex = preferredProps ? findMemoryType(req.memoryTypeBits, requiredProps | preferredProps) : UINT32_MAX;
    if (typeIndex == UINT32_MAX) typeIndex = findMemoryType(req.memoryTypeBits, requiredProps);
    if (typeIndex == UINT32_MAX) return {};

    const VkDeviceSize align = std::max<VkDeviceSize>(req.alignment, 16);
    const bool wantHost = (memProps_.memoryTypes[typeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;

    // 大资源独立分配页，避免污染常驻子页碎片；释放时立即还给系统
    if (req.size >= pageSize_ / 2) {
        VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, typeIndex };
        VkDeviceMemory mem = VK_NULL_U64;
        if (vk_->allocateMemory(dev_, &mai, nullptr, &mem) != VK_SUCCESS) return {};
        void* mapped = nullptr;
        if (wantHost && vk_->mapMemory(dev_, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vk_->freeMemory(dev_, mem, nullptr);
            return {};
        }
        uint32_t slot = UINT32_MAX;
        for (uint32_t i = 0; i < static_cast<uint32_t>(pages_.size()); ++i) {
            if (pages_[i].memory == VK_NULL_U64) {
                slot = i;
                break;
            }
        }
        if (slot == UINT32_MAX) {
            slot = static_cast<uint32_t>(pages_.size());
            pages_.push_back(Page{});
        }
        pages_[slot] = Page{ mem, typeIndex, req.size, mapped, wantHost, true, {}, 1 };
        totalPageBytes_ += req.size;
        return MemoryBlock{ mem, 0, req.size, slot, mapped };
    }

    auto tryPage = [&](uint32_t pid) -> MemoryBlock {
        Page& p = pages_[pid];
        if (p.memory == VK_NULL_U64 || p.memoryType != typeIndex) return {};
        for (size_t i = 0; i < p.freeSpans.size(); ++i) {
            const Span s = p.freeSpans[i];
            const VkDeviceSize aligned = alignUp(s.offset, align);
            const VkDeviceSize pad = aligned - s.offset;
            if (s.size < pad + req.size) continue;
            const VkDeviceSize rem = s.size - pad - req.size;
            p.freeSpans.erase(p.freeSpans.begin() + static_cast<ptrdiff_t>(i));
            if (pad > 0) p.freeSpans.push_back(Span{ s.offset, pad });
            if (rem > 0) p.freeSpans.push_back(Span{ aligned + req.size, rem });
            ++p.liveAllocs;
            void* mappedPtr = p.mapped ? static_cast<uint8_t*>(p.mapped) + aligned : nullptr;
            return MemoryBlock{ p.memory, aligned, req.size, pid, mappedPtr };
        }
        return {};
    };

    for (uint32_t i = 0; i < static_cast<uint32_t>(pages_.size()); ++i) {
        MemoryBlock b = tryPage(i);
        if (b.valid()) return b;
    }

    // 新建分页（或复用已释放的空槽）
    VkMemoryAllocateInfo mai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, pageSize_, typeIndex };
    VkDeviceMemory mem = VK_NULL_U64;
    if (vk_->allocateMemory(dev_, &mai, nullptr, &mem) != VK_SUCCESS) return {};
    void* mapped = nullptr;
    if (wantHost && vk_->mapMemory(dev_, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        vk_->freeMemory(dev_, mem, nullptr);
        return {};
    }
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < static_cast<uint32_t>(pages_.size()); ++i) {
        if (pages_[i].memory == VK_NULL_U64) {
            slot = i;
            break;
        }
    }
    if (slot == UINT32_MAX) {
        slot = static_cast<uint32_t>(pages_.size());
        pages_.push_back(Page{});
    }
    pages_[slot] = Page{ mem, typeIndex, pageSize_, mapped, wantHost, false, { Span{ 0, pageSize_ } }, 0 };
    totalPageBytes_ += pageSize_;
    return tryPage(slot);
}

void VkAllocator::free(const MemoryBlock& block) {
    if (!block.valid() || block.pageId >= pages_.size()) return;
    Page& p = pages_[block.pageId];
    if (p.memory == VK_NULL_U64) return;
    if (p.liveAllocs > 0) --p.liveAllocs;
    if (p.dedicated && p.liveAllocs == 0) {
        // 独立大页直接回收，不滞留空壳占用提交内存
        if (p.mapped) vk_->unmapMemory(dev_, p.memory);
        vk_->freeMemory(dev_, p.memory, nullptr);
        totalPageBytes_ -= p.size;
        p = Page{};
        return;
    }
    p.freeSpans.push_back(Span{ block.offset, block.size });
    std::sort(p.freeSpans.begin(), p.freeSpans.end(),
              [](const Span& a, const Span& b) { return a.offset < b.offset; });
    for (size_t i = 0; i + 1 < p.freeSpans.size();) {
        if (p.freeSpans[i].offset + p.freeSpans[i].size == p.freeSpans[i + 1].offset) {
            p.freeSpans[i].size += p.freeSpans[i + 1].size;
            p.freeSpans.erase(p.freeSpans.begin() + static_cast<ptrdiff_t>(i + 1));
        } else {
            ++i;
        }
    }
}

void VkAllocator::trim() {
    if (!vk_ || !dev_) return;
    for (Page& p : pages_) {
        if (p.memory != VK_NULL_U64 && p.liveAllocs == 0) {
            if (p.mapped) vk_->unmapMemory(dev_, p.memory);
            vk_->freeMemory(dev_, p.memory, nullptr);
            totalPageBytes_ -= p.size;
            p = Page{};
        }
    }
}

void DynamicRingBuffer::init(const VkDispatch* vk, VkAllocator* alloc, VkDevice dev, VkFlags usage,
                             VkDeviceSize initialCap) {
    vk_ = vk;
    alloc_ = alloc;
    dev_ = dev;
    usage_ = usage;
    initialCap_ = initialCap;
}

void DynamicRingBuffer::destroy() {
    if (vk_ && dev_ && alloc_) {
        for (auto& old : retired_) {
            if (old.first != VK_NULL_U64) vk_->destroyBuffer(dev_, old.first, nullptr);
            alloc_->free(old.second);
        }
        retired_.clear();
        if (buffer_ != VK_NULL_U64) vk_->destroyBuffer(dev_, buffer_, nullptr);
        alloc_->free(mem_);
    }
    buffer_ = VK_NULL_U64;
    mem_ = {};
    capacity_ = 0;
    head_ = 0;
}

void DynamicRingBuffer::resetFrame() {
    if (vk_ && dev_ && alloc_) {
        for (auto& old : retired_) {
            if (old.first != VK_NULL_U64) vk_->destroyBuffer(dev_, old.first, nullptr);
            alloc_->free(old.second);
        }
        retired_.clear();
    }
    head_ = 0;
}

bool DynamicRingBuffer::ensureCapacity(VkDeviceSize minCap) {
    if (buffer_ != VK_NULL_U64 && capacity_ >= minCap) return true;
    if (!vk_ || !dev_ || !alloc_) return false;
    const VkDeviceSize nextCap = std::max({ initialCap_, capacity_ * 2, alignUp(minCap, 4096) });
    VkBufferCreateInfo bci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, nextCap, usage_,
                            VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    VkBuffer buf = VK_NULL_U64;
    if (vk_->createBuffer(dev_, &bci, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vk_->getBufferMemoryRequirements(dev_, buf, &req);
    MemoryBlock mb = alloc_->alloc(
        req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!mb.valid()) {
        vk_->destroyBuffer(dev_, buf, nullptr);
        return false;
    }
    if (vk_->bindBufferMemory(dev_, buf, mb.memory, mb.offset) != VK_SUCCESS) {
        vk_->destroyBuffer(dev_, buf, nullptr);
        alloc_->free(mb);
        return false;
    }
    if (buffer_ != VK_NULL_U64) retired_.emplace_back(buffer_, mem_);
    buffer_ = buf;
    mem_ = mb;
    capacity_ = nextCap;
    head_ = 0;
    return true;
}

DynamicRingBuffer::Slice DynamicRingBuffer::allocate(VkDeviceSize size, VkDeviceSize alignment) {
    if (size == 0) return {};
    const VkDeviceSize off = alignUp(head_, alignment);
    if (off + size > capacity_) {
        if (!ensureCapacity(head_ + size + alignment)) return {};
        const VkDeviceSize newOff = alignUp(head_, alignment);
        head_ = newOff + size;
        return Slice{ buffer_, newOff, static_cast<uint8_t*>(mem_.mapped) + newOff };
    }
    head_ = off + size;
    return Slice{ buffer_, off, static_cast<uint8_t*>(mem_.mapped) + off };
}

void DynamicRingBuffer::shrinkTo(VkDeviceSize targetCap) {
    if (capacity_ <= targetCap || head_ > 0) return;
    if (buffer_ != VK_NULL_U64) {
        vk_->destroyBuffer(dev_, buffer_, nullptr);
        alloc_->free(mem_);
        buffer_ = VK_NULL_U64;
        mem_ = {};
        capacity_ = 0;
    }
    ensureCapacity(targetCap);
}

}  // namespace el::vk
