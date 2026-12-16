// 图像后端（Vulkan）：Windows 用 WIC 降采样解码，Linux 用 stb_image；与路径/内存位图共用 32MB LRU 预算。
#include "el/core/log.h"
#include "vk_internal.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#else
#include "utf.h"
#define STB_IMAGE_STATIC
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
#include <cstdio>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::vk {
namespace {

constexpr std::size_t kByteBudget = 32u * 1024u * 1024u;
constexpr float kMaxDecodeSide = 4096.f;
constexpr float kScaleThreshold = 0.9f;

std::size_t bitmapBytes(float w, float h) {
    return static_cast<std::size_t>(std::max(0.f, w)) * static_cast<std::size_t>(std::max(0.f, h)) * 4u;
}

void premulRgbaToBgra(const uint8_t* src, int w, int h, int strideIn, std::vector<uint8_t>& out) {
    const std::size_t rowOut = static_cast<std::size_t>(w) * 4u;
    out.resize(rowOut * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = src + static_cast<std::size_t>(y) * static_cast<std::size_t>(strideIn);
        uint8_t* d = out.data() + static_cast<std::size_t>(y) * rowOut;
        for (int x = 0; x < w; ++x) {
            const uint32_t a = s[3];
            d[0] = static_cast<uint8_t>((static_cast<uint32_t>(s[2]) * a + 127u) / 255u);
            d[1] = static_cast<uint8_t>((static_cast<uint32_t>(s[1]) * a + 127u) / 255u);
            d[2] = static_cast<uint8_t>((static_cast<uint32_t>(s[0]) * a + 127u) / 255u);
            d[3] = static_cast<uint8_t>(a);
            s += 4;
            d += 4;
        }
    }
}

#if !defined(_WIN32)
void boxDownsampleRgbaToBgra(const uint8_t* src, int srcW, int srcH, int dstW, int dstH, std::vector<uint8_t>& out) {
    if (dstW == srcW && dstH == srcH) {
        premulRgbaToBgra(src, srcW, srcH, srcW * 4, out);
        return;
    }
    out.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u);
    const float sxScale = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float syScale = static_cast<float>(srcH) / static_cast<float>(dstH);
    for (int y = 0; y < dstH; ++y) {
        const int y0 = std::clamp(static_cast<int>(std::floor(y * syScale)), 0, srcH - 1);
        const int y1 = std::clamp(static_cast<int>(std::ceil((y + 1) * syScale)), y0 + 1, srcH);
        uint8_t* dp = out.data() + static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u;
        for (int x = 0; x < dstW; ++x) {
            const int x0 = std::clamp(static_cast<int>(std::floor(x * sxScale)), 0, srcW - 1);
            const int x1 = std::clamp(static_cast<int>(std::ceil((x + 1) * sxScale)), x0 + 1, srcW);
            uint64_t sumA = 0, sumR = 0, sumG = 0, sumB = 0, count = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* sp = src + static_cast<size_t>(sy) * static_cast<size_t>(srcW) * 4u;
                for (int sx = x0; sx < x1; ++sx) {
                    const uint32_t a = sp[sx * 4 + 3];
                    sumA += a;
                    sumR += (static_cast<uint32_t>(sp[sx * 4 + 0]) * a + 127u) / 255u;
                    sumG += (static_cast<uint32_t>(sp[sx * 4 + 1]) * a + 127u) / 255u;
                    sumB += (static_cast<uint32_t>(sp[sx * 4 + 2]) * a + 127u) / 255u;
                    ++count;
                }
            }
            dp[x * 4 + 0] = static_cast<uint8_t>((sumB + count / 2) / count);
            dp[x * 4 + 1] = static_cast<uint8_t>((sumG + count / 2) / count);
            dp[x * 4 + 2] = static_cast<uint8_t>((sumR + count / 2) / count);
            dp[x * 4 + 3] = static_cast<uint8_t>((sumA + count / 2) / count);
        }
    }
}
#endif

struct CacheEntry {
    ImageInfo info{};
    std::unique_ptr<VkTex2D> tex;
    uint32_t lastUse = 0;
};

struct HandleEntry {
    std::unique_ptr<VkTex2D> tex;
    float width = 0.f;
    float height = 0.f;
    uint32_t lastUse = 0;
};

class ImageStoreVulkan final : public ImageStore {
public:
    explicit ImageStoreVulkan(VkHost* host) : host_(host) {}

    ~ImageStoreVulkan() override {
        for (auto& kv : entries_) {
            if (kv.second.tex && kv.second.tex->valid()) host_->destroyTexture2D(*kv.second.tex);
        }
        for (auto& kv : handles_) {
            if (kv.second.tex && kv.second.tex->valid()) host_->destroyTexture2D(*kv.second.tex);
        }
        entries_.clear();
        handles_.clear();
#if defined(_WIN32)
        factory_.Reset();
        if (ownsCom_) CoUninitialize();
#endif
    }

    ImageRef acquire(const std::wstring& path, ImageRequest req) override {
        CacheEntry& entry = entryFor(path);
        if (entry.info.failed || !host_->device()) return {};

        float k = 1.f;
        if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / entry.info.width);
        if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / entry.info.height);
        k = std::min(k, std::min(kMaxDecodeSide / entry.info.width, kMaxDecodeSide / entry.info.height));
        const float targetW = std::max(1.f, std::floor(entry.info.width * k));
        const float targetH = std::max(1.f, std::floor(entry.info.height * k));

        const bool enough = entry.tex && entry.tex->valid() &&
                            std::max(entry.info.decodedWidth, entry.info.decodedHeight) >=
                                std::max(targetW, targetH);
        if (!enough) {
            discardTex(entry);
            decode(path, entry, targetW, targetH);
            if (entry.info.failed || !entry.tex) return {};
        }
        entry.lastUse = frame_;
        return ImageRef{ static_cast<void*>(entry.tex.get()) };
    }

    ImageInfo info(const std::wstring& path) override { return entryFor(path).info; }

    void invalidate(const std::wstring& path) override {
        auto it = entries_.find(path);
        if (it == entries_.end()) return;
        discardTex(it->second);
        entries_.erase(it);
    }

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
        if (!data || size == 0 || !host_->device()) return {};
        int w = 0, h = 0;
        if (!decodeMemoryToBgra(data, size, req, w, h, scratch_)) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "memory image decode failed | code=6003 bytes=%zu", size);
            return {};
        }
        return uploadBgraHandle(w, h, scratch_.data());
    }

    ImageHandle createRgba(int width, int height, int stride, const void* pixels) override {
        if (width <= 0 || height <= 0 || !pixels || !host_->device()) return {};
        const int rowBytes = stride > 0 ? stride : width * 4;
        if (rowBytes < width * 4) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "invalid rgba stride | code=6001 w=%d stride=%d", width, rowBytes);
            return {};
        }
        premulRgbaToBgra(static_cast<const uint8_t*>(pixels), width, height, rowBytes, scratch_);
        return uploadBgraHandle(width, height, scratch_.data());
    }

    ImageRef acquireHandle(ImageHandle handle) override {
        auto it = handles_.find(handle.id);
        if (it == handles_.end() || !it->second.tex || !it->second.tex->valid()) return {};
        it->second.lastUse = frame_;
        return ImageRef{ static_cast<void*>(it->second.tex.get()) };
    }

    void release(ImageHandle handle) override {
        auto it = handles_.find(handle.id);
        if (it == handles_.end()) return;
        releaseHandle(it);
    }

    void setBudget(std::size_t bytes) override {
        budget_ = bytes;
        evictOverBudget();
    }
    std::size_t budget() const override { return budget_; }
    ImageStoreStats stats() const override {
        std::size_t decoded = 0;
        for (const auto& kv : entries_) {
            if (kv.second.tex && kv.second.tex->valid()) ++decoded;
        }
        return { bytes_, budget_, decoded, handles_.size() };
    }

private:
    CacheEntry& entryFor(const std::wstring& path) {
        auto it = entries_.find(path);
        if (it != entries_.end()) return it->second;
        CacheEntry& e = entries_.emplace(path, CacheEntry{}).first->second;
        readSize(path, e.info);
        return e;
    }

    bool readSize(const std::wstring& path, ImageInfo& out);
    void decode(const std::wstring& path, CacheEntry& entry, float targetW, float targetH);
    bool decodeMemoryToBgra(const void* data, std::size_t size, ImageRequest req, int& outW, int& outH,
                            std::vector<uint8_t>& outBgra);

    std::unique_ptr<VkTex2D> uploadBgraTexture(int w, int h, const uint8_t* bgra) {
        auto tex = std::make_unique<VkTex2D>();
        if (!host_->createTexture2D(*tex, w, h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT, false)) {
            return nullptr;
        }
        const std::size_t bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
        host_->queueTextureUpload(tex.get(), 0, 0, w, h, bgra, bytes, false);
        return tex;
    }

    ImageHandle uploadBgraHandle(int w, int h, const uint8_t* bgra) {
        auto tex = uploadBgraTexture(w, h, bgra);
        if (!tex) return {};
        HandleEntry he;
        he.tex = std::move(tex);
        he.width = static_cast<float>(w);
        he.height = static_cast<float>(h);
        he.lastUse = frame_;
        const uint64_t id = nextHandleId_++;
        handles_.emplace(id, std::move(he));
        bytes_ += bitmapBytes(static_cast<float>(w), static_cast<float>(h));
        evictOverBudget();
        return ImageHandle{ id, static_cast<float>(w), static_cast<float>(h) };
    }

    void discardTex(CacheEntry& e) {
        if (!e.tex) return;
        bytes_ -= bitmapBytes(e.info.decodedWidth, e.info.decodedHeight);
        if (e.tex->valid()) host_->destroyTexture2D(*e.tex);
        e.tex.reset();
        e.info.decodedWidth = 0.f;
        e.info.decodedHeight = 0.f;
    }

    void releaseHandle(std::unordered_map<uint64_t, HandleEntry>::iterator it) {
        bytes_ -= bitmapBytes(it->second.width, it->second.height);
        if (it->second.tex && it->second.tex->valid()) host_->destroyTexture2D(*it->second.tex);
        handles_.erase(it);
    }

    void evictOverBudget() {
        while (bytes_ > budget_) {
            CacheEntry* pathVictim = nullptr;
            for (auto& kv : entries_) {
                CacheEntry& e = kv.second;
                if (!e.tex || e.lastUse + 1 >= frame_) continue;
                if (!pathVictim || e.lastUse < pathVictim->lastUse) pathVictim = &e;
            }
            uint64_t handleVictim = 0;
            uint32_t handleUse = 0;
            for (const auto& kv : handles_) {
                const HandleEntry& e = kv.second;
                if (!e.tex || e.lastUse + 1 >= frame_) continue;
                if (handleVictim == 0 || e.lastUse < handleUse) {
                    handleVictim = kv.first;
                    handleUse = e.lastUse;
                }
            }
            if (!pathVictim && handleVictim == 0) return;
            const bool takeHandle = !pathVictim || (handleVictim != 0 && handleUse < pathVictim->lastUse);
            if (takeHandle) releaseHandle(handles_.find(handleVictim));
            else discardTex(*pathVictim);
        }
    }

    VkHost* host_ = nullptr;
#if defined(_WIN32)
    bool ensureFactory() {
        if (factory_) return true;
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ownsCom_ = SUCCEEDED(init);
        if (!ownsCom_ && init != RPC_E_CHANGED_MODE) return false;
        return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&factory_)));
    }
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory_;
    bool ownsCom_ = false;
#endif
    std::unordered_map<std::wstring, CacheEntry> entries_;
    std::unordered_map<uint64_t, HandleEntry> handles_;
    std::vector<uint8_t> scratch_;
    std::size_t bytes_ = 0;
    std::size_t budget_ = kByteBudget;
    uint64_t nextHandleId_ = 1;
    uint32_t frame_ = 0;
};

#if defined(_WIN32)

bool ImageStoreVulkan::readSize(const std::wstring& path, ImageInfo& out) {
    HRESULT hr = E_FAIL;
    if (ensureFactory()) {
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        hr = factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        UINT w = 0, h = 0;
        if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            out.width = static_cast<float>(w);
            out.height = static_cast<float>(h);
            out.ready = true;
            return true;
        }
    }
    out = ImageInfo{};
    out.failed = true;
    return false;
}

void ImageStoreVulkan::decode(const std::wstring& path, CacheEntry& entry, float targetW, float targetH) {
    const bool shrink = targetW < entry.info.width * kScaleThreshold || targetH < entry.info.height * kScaleThreshold;
    HRESULT hr = E_FAIL;
    if (ensureFactory()) {
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        hr = factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr)) hr = factory_->CreateFormatConverter(&conv);
        if (SUCCEEDED(hr)) {
            hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.f,
                                  WICBitmapPaletteTypeCustom);
        }
        if (SUCCEEDED(hr) && shrink) {
            hr = factory_->CreateBitmapScaler(&scaler);
            if (SUCCEEDED(hr)) {
                hr = scaler->Initialize(conv.Get(), static_cast<UINT>(targetW), static_cast<UINT>(targetH),
                                        WICBitmapInterpolationModeFant);
            }
        }
        IWICBitmapSource* src = shrink ? static_cast<IWICBitmapSource*>(scaler.Get()) : conv.Get();
        UINT w = 0, h = 0;
        if (SUCCEEDED(hr) && src) hr = src->GetSize(&w, &h);
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            scratch_.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            hr = src->CopyPixels(nullptr, w * 4u, static_cast<UINT>(scratch_.size()), scratch_.data());
            if (SUCCEEDED(hr)) {
                entry.tex = uploadBgraTexture(static_cast<int>(w), static_cast<int>(h), scratch_.data());
                if (entry.tex) {
                    entry.info.decodedWidth = static_cast<float>(w);
                    entry.info.decodedHeight = static_cast<float>(h);
                    bytes_ += bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
                    return;
                }
            }
        }
    }
    entry.tex.reset();
    entry.info.failed = true;
}

bool ImageStoreVulkan::decodeMemoryToBgra(const void* data, std::size_t size, ImageRequest req, int& outW, int& outH,
                                          std::vector<uint8_t>& outBgra) {
    if (!ensureFactory()) return false;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    HRESULT hr = factory_->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(const_cast<BYTE*>(static_cast<const BYTE*>(data)), static_cast<DWORD>(size));
    if (SUCCEEDED(hr)) hr = factory_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = factory_->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) {
        hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.f,
                              WICBitmapPaletteTypeCustom);
    }
    UINT origW = 0, origH = 0;
    if (SUCCEEDED(hr)) hr = conv->GetSize(&origW, &origH);
    if (FAILED(hr) || origW == 0 || origH == 0) return false;
    float k = std::min(1.f, std::min(kMaxDecodeSide / static_cast<float>(origW),
                                     kMaxDecodeSide / static_cast<float>(origH)));
    if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / static_cast<float>(origW));
    if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / static_cast<float>(origH));
    const UINT dstW = std::max<UINT>(1u, static_cast<UINT>(std::floor(static_cast<float>(origW) * k)));
    const UINT dstH = std::max<UINT>(1u, static_cast<UINT>(std::floor(static_cast<float>(origH) * k)));
    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
    IWICBitmapSource* src = conv.Get();
    if (dstW < origW || dstH < origH) {
        hr = factory_->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr)) hr = scaler->Initialize(conv.Get(), dstW, dstH, WICBitmapInterpolationModeFant);
        if (FAILED(hr)) return false;
        src = scaler.Get();
    }
    outW = static_cast<int>(dstW);
    outH = static_cast<int>(dstH);
    outBgra.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u);
    return SUCCEEDED(src->CopyPixels(nullptr, dstW * 4u, static_cast<UINT>(outBgra.size()), outBgra.data()));
}

#else

bool ImageStoreVulkan::readSize(const std::wstring& path, ImageInfo& out) {
    const std::string utf8 = el::detail::wideToUtf8(path);
    int w = 0, h = 0, comp = 0;
    if (!utf8.empty() && stbi_info(utf8.c_str(), &w, &h, &comp) && w > 0 && h > 0) {
        out.width = static_cast<float>(w);
        out.height = static_cast<float>(h);
        out.ready = true;
        return true;
    }
    out = ImageInfo{};
    out.failed = true;
    return false;
}

void ImageStoreVulkan::decode(const std::wstring& path, CacheEntry& entry, float targetW, float targetH) {
    const std::string utf8 = el::detail::wideToUtf8(path);
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = utf8.empty() ? nullptr : stbi_load(utf8.c_str(), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        entry.info.failed = true;
        return;
    }
    const bool shrink = targetW < w * kScaleThreshold || targetH < h * kScaleThreshold;
    const int dstW = shrink ? std::max(1, static_cast<int>(targetW)) : w;
    const int dstH = shrink ? std::max(1, static_cast<int>(targetH)) : h;
    boxDownsampleRgbaToBgra(pixels, w, h, dstW, dstH, scratch_);
    stbi_image_free(pixels);
    entry.tex = uploadBgraTexture(dstW, dstH, scratch_.data());
    if (entry.tex) {
        entry.info.decodedWidth = static_cast<float>(dstW);
        entry.info.decodedHeight = static_cast<float>(dstH);
        bytes_ += bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
        return;
    }
    entry.info.failed = true;
}

bool ImageStoreVulkan::decodeMemoryToBgra(const void* data, std::size_t size, ImageRequest req, int& outW, int& outH,
                                          std::vector<uint8_t>& outBgra) {
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }
    float k = std::min(1.f, std::min(kMaxDecodeSide / static_cast<float>(w), kMaxDecodeSide / static_cast<float>(h)));
    if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / static_cast<float>(w));
    if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / static_cast<float>(h));
    outW = std::max(1, static_cast<int>(std::floor(w * k)));
    outH = std::max(1, static_cast<int>(std::floor(h * k)));
    boxDownsampleRgbaToBgra(pixels, w, h, outW, outH, outBgra);
    stbi_image_free(pixels);
    return true;
}

#endif

}  // namespace

ImageStore* createImageStoreVk(VkHost* host) { return new ImageStoreVulkan(host); }
void destroyImageStoreVk(ImageStore* store) { delete store; }
const VkTex2D* resolveImageTexVk(const ImageRef& ref) {
    return ref.valid() ? static_cast<const VkTex2D*>(ref.resource) : nullptr;
}

}  // namespace el::vk
