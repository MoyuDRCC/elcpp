// 图像后端：WIC 解码（按显示尺寸降采样）+ D2D 位图缓存（设备重建后整体失效）。
// 路径图像与内存位图（EX-2）共用一份字节预算，超预算按 LRU 回收，帧内用到的位图不动。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d2d1_1.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "el/core/log.h"
#include "el/gfx/image.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace el::detail {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kByteBudget = 32u * 1024u * 1024u;  // 位图常驻内存默认预算
constexpr float kMaxDecodeSide = 4096.f;                  // 单边解码上限，再大只是浪费显存与内存
constexpr float kScaleThreshold = 0.9f;                   // 目标不到原图 90% 时才走缩放解码

// 位图字节数：宽 × 高 × 4，忽略行对齐（预算按近似值算即可）
std::size_t bitmapBytes(float w, float h) {
    return static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
}

// 一条缓存记录：读到尺寸也算命中；失败同样留记录，同一张坏图不会被反复解码
struct CacheEntry {
    ImageInfo info;                // 原始尺寸 / 当前位图尺寸 / 状态
    ComPtr<ID2D1Bitmap> bitmap;    // 解码后的目标位图：像素与 DIP 1:1
    uint32_t lastUse = 0;          // 最后使用的帧号，回收按它从旧到新
};

// 内存位图记录：像素由调用方交出，store 只留目标位图与尺寸
struct HandleEntry {
    ComPtr<ID2D1Bitmap> bitmap;
    float width = 0.f;
    float height = 0.f;
    uint32_t lastUse = 0;
};

// 全部在 UI 线程调用：工厂懒创建，位图随设备重建整体丢弃
class ImageStoreD2D final : public ImageStore {
public:
    ImageStoreD2D() = default;

    ~ImageStoreD2D() override {
        entries_.clear();
        handles_.clear();
        factory_.Reset();
        // 只回收自己那次初始化，别人初始化过的 COM 状态保持不动
        if (ownsCom_) CoUninitialize();
    }

    ImageRef acquire(const std::wstring& path, ImageRequest req) override {
        CacheEntry& entry = entryFor(path);
        if (entry.info.failed || device_ == nullptr) return {};

        // 解码目标：不超过原图、不超过请求上限，单边再封顶 4096
        float k = 1.f;
        if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / entry.info.width);
        if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / entry.info.height);
        k = std::min(k, std::min(kMaxDecodeSide / entry.info.width, kMaxDecodeSide / entry.info.height));
        const float targetW = std::max(1.f, std::floor(entry.info.width * k));
        const float targetH = std::max(1.f, std::floor(entry.info.height * k));

        // 已缓存的位图够大就复用：缩小绘制同样清晰，不必为了小容器反复解码
        const bool enough = entry.bitmap != nullptr &&
                            std::max(entry.info.decodedWidth, entry.info.decodedHeight) >=
                                std::max(targetW, targetH);
        if (!enough) {
            discardBitmap(entry);
            decode(path, entry, targetW, targetH);
            if (entry.info.failed) return {};
        }
        entry.lastUse = frame_;
        return ImageRef{ static_cast<void*>(entry.bitmap.Get()) };
    }

    ImageInfo info(const std::wstring& path) override { return entryFor(path).info; }

    void invalidate(const std::wstring& path) override {
        auto it = entries_.find(path);
        if (it == entries_.end()) return;
        discardBitmap(it->second);
        entries_.erase(it);
    }

    void beginFrame() override {
        ++frame_;
        // 本帧还没开始画：先把"上一帧（含）之前就没再出现"的位图按预算回收
        evictOverBudget();
    }
    void endFrame() override {}  // 使用帧号在 acquire 时已记为本帧，无需结算
    std::size_t bytesInUse() const override { return bytes_; }

    // ---- 内存位图（EX-2） ----

    ImageHandle create(const void* data, std::size_t size) override {
        return create(data, size, ImageRequest{});
    }

    ImageHandle create(const void* data, std::size_t size, ImageRequest req) override {
        if (data == nullptr || size == 0 || device_ == nullptr) return {};
        if (!ensureFactory()) return {};
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        HRESULT hr = factory_->CreateStream(&stream);
        // WIC 借用这块内存直到解码结束，调用方在 create 返回后才可回收 data
        if (SUCCEEDED(hr)) {
            hr = stream->InitializeFromMemory(const_cast<BYTE*>(static_cast<const BYTE*>(data)),
                                              static_cast<DWORD>(size));
        }
        if (SUCCEEDED(hr)) hr = factory_->CreateDecoderFromStream(stream.Get(), nullptr,
                                                                 WICDecodeMetadataCacheOnLoad, &decoder);
        // 多帧格式（GIF）取首帧：内存位图只表达一帧像素
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr)) hr = factory_->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr)) {
            hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                       0.f, WICBitmapPaletteTypeCustom);
        }
        UINT origW = 0;
        UINT origH = 0;
        if (SUCCEEDED(hr)) hr = converter->GetSize(&origW, &origH);
        if (SUCCEEDED(hr) && origW > 0 && origH > 0) {
            // 统一施加最大边长封顶与请求降采样上限，避免超大内嵌图击穿预算或纹理上限
            float k = std::min(1.f, std::min(kMaxDecodeSide / static_cast<float>(origW),
                                             kMaxDecodeSide / static_cast<float>(origH)));
            if (req.maxWidth > 0.f) k = std::min(k, req.maxWidth / static_cast<float>(origW));
            if (req.maxHeight > 0.f) k = std::min(k, req.maxHeight / static_cast<float>(origH));
            const UINT dstW = std::max<UINT>(1u, static_cast<UINT>(std::floor(static_cast<float>(origW) * k)));
            const UINT dstH = std::max<UINT>(1u, static_cast<UINT>(std::floor(static_cast<float>(origH) * k)));

            ComPtr<IWICBitmapScaler> scaler;
            IWICBitmapSource* source = converter.Get();
            if (dstW < origW || dstH < origH) {
                hr = factory_->CreateBitmapScaler(&scaler);
                if (SUCCEEDED(hr)) {
                    hr = scaler->Initialize(converter.Get(), dstW, dstH, WICBitmapInterpolationModeFant);
                }
                if (SUCCEEDED(hr)) source = scaler.Get();
            }
            if (SUCCEEDED(hr) && source != nullptr) {
                // DPI 固定 96：位图像素与 DIP 1:1（11 §7）
                const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
                ComPtr<ID2D1Bitmap> bitmap;
                if (SUCCEEDED(device_->CreateBitmapFromWicBitmap(source, &props, &bitmap))) {
                    return addHandle(bitmap, static_cast<float>(dstW), static_cast<float>(dstH));
                }
            }
        }
        el::logMessage(el::LogLevel::Warn, "gfx  ", "memory image decode failed | code=6003 bytes=%zu",
                       size);
        return {};
    }

    ImageHandle createRgba(int width, int height, int stride, const void* pixels) override {
        if (width <= 0 || height <= 0 || pixels == nullptr || device_ == nullptr) return {};
        const int rowBytes = stride > 0 ? stride : width * 4;
        if (rowBytes < width * 4) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "invalid rgba stride | code=6001 w=%d stride=%d", width,
                           rowBytes);
            return {};
        }
        // D2D 位图要求预乘 BGRA：逐行把 RGBA 源换成预乘字节，源内存只在调用期间借用
        const std::size_t rowOut = static_cast<std::size_t>(width) * 4u;
        scratch_.resize(rowOut * static_cast<std::size_t>(height));
        const auto* src = static_cast<const uint8_t*>(pixels);
        uint8_t* dst = scratch_.data();
        for (int y = 0; y < height; ++y) {
            const uint8_t* s = src + static_cast<std::size_t>(y) * static_cast<std::size_t>(rowBytes);
            uint8_t* d = dst + static_cast<std::size_t>(y) * rowOut;
            for (int x = 0; x < width; ++x) {
                const uint32_t a = s[3];
                d[0] = static_cast<uint8_t>((static_cast<uint32_t>(s[2]) * a + 127u) / 255u);  // B
                d[1] = static_cast<uint8_t>((static_cast<uint32_t>(s[1]) * a + 127u) / 255u);  // G
                d[2] = static_cast<uint8_t>((static_cast<uint32_t>(s[0]) * a + 127u) / 255u);  // R
                d[3] = static_cast<uint8_t>(a);
                s += 4;
                d += 4;
            }
        }
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        ComPtr<ID2D1Bitmap> bitmap;
        const HRESULT hr = device_->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height)),
                                                 scratch_.data(), static_cast<UINT32>(rowOut), &props, &bitmap);
        if (FAILED(hr)) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "rgba bitmap create failed | code=6003 hr=0x%08lX",
                           static_cast<unsigned long>(hr));
            return {};
        }
        return addHandle(bitmap, static_cast<float>(width), static_cast<float>(height));
    }

    ImageRef acquireHandle(ImageHandle handle) override {
        auto it = handles_.find(handle.id);
        if (it == handles_.end() || !it->second.bitmap) return {};
        it->second.lastUse = frame_;
        return ImageRef{ static_cast<void*>(it->second.bitmap.Get()) };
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
            if (kv.second.bitmap) ++decoded;
        }
        return { bytes_, budget_, decoded, handles_.size() };
    }

    // 设备重建：位图按设备创建，旧设备失效后整体丢弃；原始尺寸记录不依赖设备，保留。
    // 内存位图没有可重建的源数据，句柄随设备一起失效，调用方需要重新 create（03 §2）
    void setDevice(ID2D1RenderTarget* device) {
        for (auto& kv : entries_) discardBitmap(kv.second);
        handles_.clear();
        bytes_ = 0;
        device_ = device;
    }

private:
    bool ensureFactory();
    // 取条目：首次访问只读帧头拿原始尺寸，不建位图
    CacheEntry& entryFor(const std::wstring& path);
    bool readSize(const std::wstring& path, ImageInfo& out);
    void decode(const std::wstring& path, CacheEntry& entry, float targetW, float targetH);
    void discardBitmap(CacheEntry& entry);
    ImageHandle addHandle(const ComPtr<ID2D1Bitmap>& bitmap, float w, float h);
    void releaseHandle(std::unordered_map<uint64_t, HandleEntry>::iterator it);
    void evictOverBudget();

    ComPtr<IWICImagingFactory> factory_;
    ID2D1RenderTarget* device_ = nullptr;  // 不拥有：生命周期由渲染器掌管（03 §7）
    std::unordered_map<std::wstring, CacheEntry> entries_;
    std::unordered_map<uint64_t, HandleEntry> handles_;
    std::vector<uint8_t> scratch_;   // RGBA → 预乘 BGRA 的转换缓冲，复用避免逐帧分配
    std::size_t bytes_ = 0;          // 已解码位图的字节数（Σ 宽 × 高 × 4）
    std::size_t budget_ = kByteBudget;
    uint64_t nextHandleId_ = 1;
    uint32_t frame_ = 0;             // 帧号，beginFrame 递增
    bool ownsCom_ = false;
};

bool ImageStoreD2D::ensureFactory() {
    if (factory_) return true;
    // 进程没有启动 COM：按 STA 初始化，别人已用 MTA（RPC_E_CHANGED_MODE）就直接复用
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ownsCom_ = SUCCEEDED(init);
    if (!ownsCom_ && init != RPC_E_CHANGED_MODE) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "image store COM init failed | code=6003 hr=0x%08lX",
                       static_cast<unsigned long>(init));
        return false;
    }
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory_)))) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "WIC factory unavailable | code=6003");
        return false;
    }
    return true;
}

CacheEntry& ImageStoreD2D::entryFor(const std::wstring& path) {
    auto it = entries_.find(path);
    if (it != entries_.end()) return it->second;
    CacheEntry& entry = entries_.emplace(path, CacheEntry{}).first->second;
    readSize(path, entry.info);
    return entry;
}

bool ImageStoreD2D::readSize(const std::wstring& path, ImageInfo& out) {
    HRESULT hr = E_FAIL;
    if (ensureFactory()) {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        // 元数据按需缓存：只读尺寸时连元数据都不必解
        hr = factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                 &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        UINT w = 0;
        UINT h = 0;
        if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
        if (SUCCEEDED(hr) && w > 0 && h > 0) {
            // 尺寸按 96 DPI 折算 DIP：位图像素与 DIP 1:1（11 §7）
            out.width = static_cast<float>(w);
            out.height = static_cast<float>(h);
            out.ready = true;
            return true;
        }
    }
    out = ImageInfo{};
    out.failed = true;
    el::logMessage(el::LogLevel::Warn, "gfx  ", "image info failed | code=6003 path=%ls", path.c_str());
    return false;
}

void ImageStoreD2D::decode(const std::wstring& path, CacheEntry& entry, float targetW, float targetH) {
    // 明显小于原图才缩放：缩放本身也有代价，小比例差异直接整图解码
    const bool shrink = targetW < entry.info.width * kScaleThreshold || targetH < entry.info.height * kScaleThreshold;
    HRESULT hr = E_FAIL;
    if (ensureFactory()) {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        ComPtr<IWICBitmapScaler> scaler;
        // GIF 等多帧格式只取首帧：组件展示静态图
        hr = factory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                                 &decoder);
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
        // 统一转成预乘 BGRA：D2D 位图的直接来源，半透明像素能正确参与合成
        if (SUCCEEDED(hr)) hr = factory_->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr)) {
            hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                       0.f, WICBitmapPaletteTypeCustom);
        }
        if (SUCCEEDED(hr) && shrink) {
            // 缩放放在建位图之前：位图从出生起就只有显示尺寸那么大
            hr = factory_->CreateBitmapScaler(&scaler);
            if (SUCCEEDED(hr)) {
                hr = scaler->Initialize(converter.Get(), static_cast<UINT>(targetW), static_cast<UINT>(targetH),
                                        WICBitmapInterpolationModeFant);
            }
        }
        if (SUCCEEDED(hr)) {
            IWICBitmapSource* source = shrink ? static_cast<IWICBitmapSource*>(scaler.Get()) : converter.Get();
            // DPI 固定 96：位图像素与 DIP 1:1，组件按像素算裁剪源矩形（11 §7）
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            hr = device_->CreateBitmapFromWicBitmap(source, &props, &entry.bitmap);
        }
        if (SUCCEEDED(hr)) {
            const D2D1_SIZE_U pixels = entry.bitmap->GetPixelSize();
            entry.info.decodedWidth = static_cast<float>(pixels.width);
            entry.info.decodedHeight = static_cast<float>(pixels.height);
            bytes_ += bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
            return;
        }
    }
    entry.bitmap.Reset();
    entry.info.failed = true;
    entry.info.decodedWidth = 0.f;
    entry.info.decodedHeight = 0.f;
    el::logMessage(el::LogLevel::Warn, "gfx  ", "image load failed | code=6003 path=%ls", path.c_str());
}

void ImageStoreD2D::discardBitmap(CacheEntry& entry) {
    if (!entry.bitmap) return;
    bytes_ -= bitmapBytes(entry.info.decodedWidth, entry.info.decodedHeight);
    entry.bitmap.Reset();
    entry.info.decodedWidth = 0.f;
    entry.info.decodedHeight = 0.f;
}

ImageHandle ImageStoreD2D::addHandle(const ComPtr<ID2D1Bitmap>& bitmap, float w, float h) {
    HandleEntry entry;
    entry.bitmap = bitmap;
    entry.width = w;
    entry.height = h;
    entry.lastUse = frame_;   // 创建即算本帧使用：同一帧内不会被预算回收
    const uint64_t id = nextHandleId_++;
    handles_.emplace(id, std::move(entry));
    bytes_ += bitmapBytes(w, h);
    evictOverBudget();
    return ImageHandle{ id, w, h };
}

void ImageStoreD2D::releaseHandle(std::unordered_map<uint64_t, HandleEntry>::iterator it) {
    bytes_ -= bitmapBytes(it->second.width, it->second.height);
    handles_.erase(it);
}

void ImageStoreD2D::evictOverBudget() {
    while (bytes_ > budget_) {
        // 本帧或上一帧用过的条目一律不动：帧内的句柄绝不会悬垂
        CacheEntry* pathVictim = nullptr;
        for (auto& kv : entries_) {
            CacheEntry& e = kv.second;
            if (!e.bitmap || e.lastUse + 1 >= frame_) continue;
            if (pathVictim == nullptr || e.lastUse < pathVictim->lastUse) pathVictim = &e;
        }
        uint64_t handleVictim = 0;
        uint32_t handleUse = 0;
        for (const auto& kv : handles_) {
            const HandleEntry& e = kv.second;
            if (!e.bitmap || e.lastUse + 1 >= frame_) continue;
            if (handleVictim == 0 || e.lastUse < handleUse) {
                handleVictim = kv.first;
                handleUse = e.lastUse;
            }
        }
        // 两类候选里挑更久没用过的一个回收
        if (pathVictim == nullptr && handleVictim == 0) return;  // 全都在用：本帧先超一点，下一帧再收
        const bool takeHandle =
            pathVictim == nullptr || (handleVictim != 0 && handleUse < pathVictim->lastUse);
        if (takeHandle) {
            releaseHandle(handles_.find(handleVictim));
        } else {
            discardBitmap(*pathVictim);
        }
    }
}

}  // namespace

ImageStore* createImageStoreD2D() { return new ImageStoreD2D(); }

void setImageStoreDeviceD2D(ImageStore* store, ID2D1RenderTarget* device) {
    static_cast<ImageStoreD2D*>(store)->setDevice(device);
}

}  // namespace el::detail
