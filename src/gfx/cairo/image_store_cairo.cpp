// 图像后端（Cairo + stb_image）：路径懒解码降采样 + 内存位图（EX-2）+ 32MB 共用 LRU 预算。
#include "el/core/log.h"
#include "el/gfx/image.h"
#include "utf.h"

#include <cairo/cairo.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <stb_image.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::detail {

static_assert(std::endian::native == std::endian::little, "elcpp Cairo ARGB32 packing assumes little-endian");

namespace {

constexpr std::size_t kByteBudget = 32u * 1024u * 1024u;
constexpr float kMaxDecodeSide = 4096.f;
constexpr float kScaleThreshold = 0.9f;

std::size_t bitmapBytes(float w, float h) {
    return static_cast<std::size_t>(std::max(0.f, w)) * static_cast<std::size_t>(std::max(0.f, h)) * 4u;
}

// 未预乘 RGBA8888 → Cairo 预乘 BGRA32（支持可选双线性降采样）
cairo_surface_t* createCairoSurfaceFromRgba(const uint8_t* src, int srcW, int srcH, int srcStride, int dstW,
                                            int dstH) {
    if (!src || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) return nullptr;
    const int strideIn = srcStride > 0 ? srcStride : srcW * 4;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dstW, dstH);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return nullptr;
    }
    cairo_surface_flush(surf);
    uint8_t* dstData = cairo_image_surface_get_data(surf);
    const int dstStride = cairo_image_surface_get_stride(surf);

    if (dstW == srcW && dstH == srcH) {
        for (int y = 0; y < dstH; ++y) {
            const uint8_t* sp = src + static_cast<size_t>(y) * static_cast<size_t>(strideIn);
            auto* dp = reinterpret_cast<uint32_t*>(dstData + static_cast<size_t>(y) * static_cast<size_t>(dstStride));
            for (int x = 0; x < dstW; ++x) {
                const uint32_t r = sp[x * 4 + 0];
                const uint32_t g = sp[x * 4 + 1];
                const uint32_t b = sp[x * 4 + 2];
                const uint32_t a = sp[x * 4 + 3];
                const uint32_t pr = (r * a + 127u) / 255u;
                const uint32_t pg = (g * a + 127u) / 255u;
                const uint32_t pb = (b * a + 127u) / 255u;
                dp[x] = (a << 24) | (pr << 16) | (pg << 8) | pb;
            }
        }
    } else {
        // 盒式区域平均降采样（在预乘空间混合避免暗边/亮边溢出）
        const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
        const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);
        for (int y = 0; y < dstH; ++y) {
            const int y0 = std::clamp(static_cast<int>(std::floor(y * scaleY)), 0, srcH - 1);
            const int y1 = std::clamp(static_cast<int>(std::ceil((y + 1) * scaleY)), y0 + 1, srcH);
            auto* dp = reinterpret_cast<uint32_t*>(dstData + static_cast<size_t>(y) * static_cast<size_t>(dstStride));
            for (int x = 0; x < dstW; ++x) {
                const int x0 = std::clamp(static_cast<int>(std::floor(x * scaleX)), 0, srcW - 1);
                const int x1 = std::clamp(static_cast<int>(std::ceil((x + 1) * scaleX)), x0 + 1, srcW);
                uint64_t sumA = 0, sumR = 0, sumG = 0, sumB = 0, count = 0;
                for (int sy = y0; sy < y1; ++sy) {
                    const uint8_t* sp = src + static_cast<size_t>(sy) * static_cast<size_t>(strideIn);
                    for (int sx = x0; sx < x1; ++sx) {
                        const uint32_t a = sp[sx * 4 + 3];
                        sumA += a;
                        sumR += (static_cast<uint32_t>(sp[sx * 4 + 0]) * a + 127u) / 255u;
                        sumG += (static_cast<uint32_t>(sp[sx * 4 + 1]) * a + 127u) / 255u;
                        sumB += (static_cast<uint32_t>(sp[sx * 4 + 2]) * a + 127u) / 255u;
                        ++count;
                    }
                }
                const uint32_t a = static_cast<uint32_t>((sumA + count / 2) / count);
                const uint32_t pr = static_cast<uint32_t>((sumR + count / 2) / count);
                const uint32_t pg = static_cast<uint32_t>((sumG + count / 2) / count);
                const uint32_t pb = static_cast<uint32_t>((sumB + count / 2) / count);
                dp[x] = (a << 24) | (pr << 16) | (pg << 8) | pb;
            }
        }
    }
    cairo_surface_mark_dirty(surf);
    return surf;
}

struct CacheEntry {
    ImageInfo info;
    cairo_surface_t* surface = nullptr;
    uint32_t lastUse = 0;

    ~CacheEntry() {
        if (surface) cairo_surface_destroy(surface);
    }
    CacheEntry() = default;
    CacheEntry(const CacheEntry&) = delete;
    CacheEntry& operator=(const CacheEntry&) = delete;
    CacheEntry(CacheEntry&& o) noexcept : info(o.info), surface(o.surface), lastUse(o.lastUse) { o.surface = nullptr; }
    CacheEntry& operator=(CacheEntry&& o) noexcept {
        if (this != &o) {
            if (surface) cairo_surface_destroy(surface);
            info = o.info;
            surface = o.surface;
            lastUse = o.lastUse;
            o.surface = nullptr;
        }
        return *this;
    }
};

struct HandleEntry {
    cairo_surface_t* surface = nullptr;
    float width = 0.f;
    float height = 0.f;
    uint32_t lastUse = 0;

    ~HandleEntry() {
        if (surface) cairo_surface_destroy(surface);
    }
    HandleEntry() = default;
    HandleEntry(const HandleEntry&) = delete;
    HandleEntry& operator=(const HandleEntry&) = delete;
    HandleEntry(HandleEntry&& o) noexcept
        : surface(o.surface), width(o.width), height(o.height), lastUse(o.lastUse) {
        o.surface = nullptr;
    }
    HandleEntry& operator=(HandleEntry&& o) noexcept {
        if (this != &o) {
            if (surface) cairo_surface_destroy(surface);
            surface = o.surface;
            width = o.width;
            height = o.height;
            lastUse = o.lastUse;
            o.surface = nullptr;
        }
        return *this;
    }
};

class ImageStoreCairo final : public ImageStore {
public:
    ImageStoreCairo() = default;
    ~ImageStoreCairo() override {
        entries_.clear();
        handles_.clear();
        bytes_ = 0;
    }

    ImageRef acquire(const std::wstring& path, ImageRequest req) override {
        CacheEntry& entry = entryFor(path);
        if (entry.info.failed) return {};

        float k = 1.f;
        if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / entry.info.width);
        if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / entry.info.height);
        k = std::min(k, std::min(kMaxDecodeSide / entry.info.width, kMaxDecodeSide / entry.info.height));
        const float targetW = std::max(1.f, std::floor(entry.info.width * k));
        const float targetH = std::max(1.f, std::floor(entry.info.height * k));

        const bool enough = entry.surface != nullptr &&
                            std::max(entry.info.decodedWidth, entry.info.decodedHeight) >=
                                std::max(targetW, targetH);
        if (!enough) {
            discardBitmap(entry);
            decodeFile(path, entry, targetW, targetH);
            if (entry.info.failed) return {};
        }
        entry.lastUse = frame_;
        return ImageRef{ static_cast<void*>(entry.surface) };
    }

    ImageInfo info(const std::wstring& path) override { return entryFor(path).info; }

    void beginFrame() override {
        ++frame_;
        evictOverBudget();
    }
    void endFrame() override {}
    std::size_t bytesInUse() const override { return bytes_; }

    ImageHandle create(const void* data, std::size_t size) override {
        return create(data, size, ImageRequest{});
    }

    ImageHandle create(const void* data, std::size_t size, ImageRequest req) override {
        if (!data || size == 0 || size > static_cast<std::size_t>(INT32_MAX)) return {};
        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels =
            stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &comp, 4);
        if (!pixels || w <= 0 || h <= 0) {
            if (pixels) stbi_image_free(pixels);
            logMessage(LogLevel::Warn, "gfx  ", "image memory decode failed | code=6003");
            return {};
        }
        float k = std::min(1.f, std::min(kMaxDecodeSide / static_cast<float>(w),
                                         kMaxDecodeSide / static_cast<float>(h)));
        if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / static_cast<float>(w));
        if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / static_cast<float>(h));
        const int dstW = std::max(1, static_cast<int>(std::floor(static_cast<float>(w) * k)));
        const int dstH = std::max(1, static_cast<int>(std::floor(static_cast<float>(h) * k)));
        cairo_surface_t* surf = createCairoSurfaceFromRgba(pixels, w, h, w * 4, dstW, dstH);
        stbi_image_free(pixels);
        if (!surf) {
            logMessage(LogLevel::Warn, "gfx  ", "image memory surface create failed | code=6003");
            return {};
        }
        return registerHandle(surf, static_cast<float>(dstW), static_cast<float>(dstH));
    }

    ImageHandle createRgba(int width, int height, int stride, const void* pixels) override {
        if (!pixels || width <= 0 || height <= 0) return {};
        cairo_surface_t* surf =
            createCairoSurfaceFromRgba(static_cast<const uint8_t*>(pixels), width, height, stride, width, height);
        if (!surf) {
            logMessage(LogLevel::Warn, "gfx  ", "image rgba surface create failed | code=6003");
            return {};
        }
        return registerHandle(surf, static_cast<float>(width), static_cast<float>(height));
    }

    ImageRef acquireHandle(ImageHandle handle) override {
        if (!handle.valid()) return {};
        const auto it = handles_.find(handle.id);
        if (it == handles_.end() || !it->second.surface) return {};
        it->second.lastUse = frame_;
        return ImageRef{ static_cast<void*>(it->second.surface) };
    }

    void release(ImageHandle handle) override {
        if (!handle.valid()) return;
        const auto it = handles_.find(handle.id);
        if (it == handles_.end()) return;
        const std::size_t b = bitmapBytes(it->second.width, it->second.height);
        bytes_ = bytes_ >= b ? (bytes_ - b) : 0;
        handles_.erase(it);
    }

    void setBudget(std::size_t bytes) override {
        budget_ = bytes;
        evictOverBudget();
    }
    std::size_t budget() const override { return budget_; }
    ImageStoreStats stats() const override {
        std::size_t decoded = 0;
        for (const auto& kv : entries_) {
            if (kv.second.surface) ++decoded;
        }
        return { bytes_, budget_, decoded, handles_.size() };
    }

private:
    ImageHandle registerHandle(cairo_surface_t* surf, float w, float h) {
        const uint64_t id = nextHandleId_++;
        HandleEntry entry;
        entry.surface = surf;
        entry.width = w;
        entry.height = h;
        entry.lastUse = frame_;
        bytes_ += bitmapBytes(w, h);
        handles_.emplace(id, std::move(entry));
        evictOverBudget();
        return ImageHandle{ id, w, h };
    }

    CacheEntry& entryFor(const std::wstring& path) {
        const auto it = entries_.find(path);
        if (it != entries_.end()) return it->second;
        CacheEntry entry;
        const std::string utf8Path = pathFromWide(path).string();
        FILE* fp = std::fopen(utf8Path.c_str(), "rb");
        int w = 0, h = 0, comp = 0;
        if (!fp || !stbi_info_from_file(fp, &w, &h, &comp) || w <= 0 || h <= 0) {
            if (fp) std::fclose(fp);
            entry.info.failed = true;
            logMessage(LogLevel::Warn, "gfx  ", "image info failed | code=6003 path=%s", utf8Path.c_str());
        } else {
            std::fclose(fp);
            entry.info.width = static_cast<float>(w);
            entry.info.height = static_cast<float>(h);
            entry.info.ready = true;
        }
        auto [inserted, _] = entries_.emplace(path, std::move(entry));
        return inserted->second;
    }

    void decodeFile(const std::wstring& path, CacheEntry& entry, float targetW, float targetH) {
        const std::string utf8Path = pathFromWide(path).string();
        FILE* fp = std::fopen(utf8Path.c_str(), "rb");
        if (!fp) {
            entry.info.failed = true;
            return;
        }
        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = stbi_load_from_file(fp, &w, &h, &comp, 4);
        std::fclose(fp);
        if (!pixels || w <= 0 || h <= 0) {
            if (pixels) stbi_image_free(pixels);
            entry.info.failed = true;
            logMessage(LogLevel::Warn, "gfx  ", "image decode failed | code=6003 path=%s", utf8Path.c_str());
            return;
        }
        const bool shouldScale =
            targetW < static_cast<float>(w) * kScaleThreshold || targetH < static_cast<float>(h) * kScaleThreshold ||
            static_cast<float>(w) > kMaxDecodeSide || static_cast<float>(h) > kMaxDecodeSide;
        const int dstW = shouldScale ? std::max(1, static_cast<int>(targetW)) : w;
        const int dstH = shouldScale ? std::max(1, static_cast<int>(targetH)) : h;
        cairo_surface_t* surf = createCairoSurfaceFromRgba(pixels, w, h, w * 4, dstW, dstH);
        stbi_image_free(pixels);
        if (!surf) {
            entry.info.failed = true;
            return;
        }
        entry.surface = surf;
        entry.info.decodedWidth = static_cast<float>(dstW);
        entry.info.decodedHeight = static_cast<float>(dstH);
        bytes_ += bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
        evictOverBudget();
    }

    void discardBitmap(CacheEntry& entry) {
        if (!entry.surface) return;
        const std::size_t b = bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
        bytes_ = bytes_ >= b ? (bytes_ - b) : 0;
        cairo_surface_destroy(entry.surface);
        entry.surface = nullptr;
        entry.info.decodedWidth = 0.f;
        entry.info.decodedHeight = 0.f;
    }

    void evictOverBudget() {
        while (bytes_ > budget_) {
            CacheEntry* oldestPath = nullptr;
            uint64_t oldestHandle = 0;
            uint32_t oldestFrame = frame_;
            for (auto& [_, e] : entries_) {
                if (!e.surface || e.lastUse + 1 >= frame_) continue;
                if (!oldestPath && oldestHandle == 0) {
                    oldestPath = &e;
                    oldestFrame = e.lastUse;
                } else if (e.lastUse < oldestFrame) {
                    oldestPath = &e;
                    oldestHandle = 0;
                    oldestFrame = e.lastUse;
                }
            }
            for (auto& [id, h] : handles_) {
                if (!h.surface || h.lastUse + 1 >= frame_) continue;
                if ((!oldestPath && oldestHandle == 0) || h.lastUse < oldestFrame) {
                    oldestPath = nullptr;
                    oldestHandle = id;
                    oldestFrame = h.lastUse;
                }
            }
            if (oldestPath) {
                discardBitmap(*oldestPath);
            } else if (oldestHandle != 0) {
                const auto it = handles_.find(oldestHandle);
                if (it != handles_.end()) {
                    const std::size_t b = bitmapBytes(it->second.width, it->second.height);
                    bytes_ = bytes_ >= b ? (bytes_ - b) : 0;
                    handles_.erase(it);
                }
            } else {
                break;  // 全部是本帧使用中，不再强驱逐
            }
        }
    }

    std::unordered_map<std::wstring, CacheEntry> entries_;
    std::unordered_map<uint64_t, HandleEntry> handles_;
    uint64_t nextHandleId_ = 1;
    std::size_t bytes_ = 0;
    std::size_t budget_ = kByteBudget;
    uint32_t frame_ = 1;
};

}  // namespace

ImageStore* createImageStoreCairo() { return new ImageStoreCairo(); }

}  // namespace el::detail
