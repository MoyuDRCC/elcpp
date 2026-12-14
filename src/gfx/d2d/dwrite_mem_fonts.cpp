// DirectWrite 1.0 纯内存字体集加载器实现：通过自定义 FontCollectionLoader / FontFileStream
// 直接把静态 TTF 字节暴露给 DirectWrite，避免写盘并兼容所有 Windows 版本。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "dwrite_mem_fonts.h"
#include "el/gfx/font_registry.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <vector>

namespace el::detail {
namespace {

using Microsoft::WRL::ComPtr;

class MemFontStream final : public IDWriteFontFileStream {
public:
    MemFontStream(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontFileStream)) {
            *out = static_cast<IDWriteFontFileStream*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE ReadFileFragment(const void** fragmentStart, UINT64 fileOffset, UINT64 fragmentSize,
                                               void** fragmentContext) override {
        if (!fragmentStart || !fragmentContext) return E_POINTER;
        if (fileOffset > size_ || fragmentSize > size_ - fileOffset) {
            *fragmentStart = nullptr;
            *fragmentContext = nullptr;
            return E_FAIL;
        }
        *fragmentStart = data_ + static_cast<size_t>(fileOffset);
        *fragmentContext = nullptr;
        return S_OK;
    }

    void STDMETHODCALLTYPE ReleaseFileFragment(void*) override {}

    HRESULT STDMETHODCALLTYPE GetFileSize(UINT64* fileSize) override {
        if (!fileSize) return E_POINTER;
        *fileSize = static_cast<UINT64>(size_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetLastWriteTime(UINT64* lastWriteTime) override {
        if (!lastWriteTime) return E_POINTER;
        *lastWriteTime = 0;
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

struct MemFontRefKey {
    const uint8_t* data;
    size_t size;
};

class MemFontFileLoader final : public IDWriteFontFileLoader {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontFileLoader)) {
            *out = static_cast<IDWriteFontFileLoader*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE CreateStreamFromKey(const void* key, UINT32 keySize,
                                                  IDWriteFontFileStream** stream) override {
        if (!key || !stream || keySize != sizeof(MemFontRefKey)) return E_INVALIDARG;
        MemFontRefKey refKey{};
        std::memcpy(&refKey, key, sizeof(refKey));
        if (!refKey.data || refKey.size == 0) return E_INVALIDARG;
        *stream = new MemFontStream(refKey.data, refKey.size);
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
};

class MemFontFileEnumerator final : public IDWriteFontFileEnumerator {
public:
    MemFontFileEnumerator(IDWriteFactory* factory, IDWriteFontFileLoader* fileLoader,
                          std::vector<MemoryFontDesc> fonts)
        : factory_(factory), fileLoader_(fileLoader), fonts_(std::move(fonts)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontFileEnumerator)) {
            *out = static_cast<IDWriteFontFileEnumerator*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE MoveNext(BOOL* hasCurrentFile) override {
        if (!hasCurrentFile) return E_POINTER;
        current_.Reset();
        if (index_ >= fonts_.size()) {
            *hasCurrentFile = FALSE;
            return S_OK;
        }
        const MemoryFontDesc& d = fonts_[index_++];
        const MemFontRefKey refKey{ d.data, d.size };
        const HRESULT hr = factory_->CreateCustomFontFileReference(&refKey, sizeof(refKey), fileLoader_.Get(), &current_);
        if (FAILED(hr) || !current_) {
            *hasCurrentFile = FALSE;
            return hr;
        }
        *hasCurrentFile = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentFontFile(IDWriteFontFile** fontFile) override {
        if (!fontFile) return E_POINTER;
        if (!current_) {
            *fontFile = nullptr;
            return E_FAIL;
        }
        *fontFile = current_.Get();
        (*fontFile)->AddRef();
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    ComPtr<IDWriteFactory> factory_;
    ComPtr<IDWriteFontFileLoader> fileLoader_;
    std::vector<MemoryFontDesc> fonts_;
    size_t index_ = 0;
    ComPtr<IDWriteFontFile> current_;
};

class MemFontCollectionLoader final : public IDWriteFontCollectionLoader {
public:
    explicit MemFontCollectionLoader(IDWriteFontFileLoader* fileLoader) : fileLoader_(fileLoader) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteFontCollectionLoader)) {
            *out = static_cast<IDWriteFontCollectionLoader*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE CreateEnumeratorFromKey(IDWriteFactory* factory, const void*, UINT32,
                                                      IDWriteFontFileEnumerator** enumerator) override {
        if (!factory || !enumerator) return E_INVALIDARG;
        *enumerator = new MemFontFileEnumerator(factory, fileLoader_.Get(), snapshotMemoryFonts());
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    ComPtr<IDWriteFontFileLoader> fileLoader_;
};

}  // namespace

DWriteMemoryFontSet::~DWriteMemoryFontSet() { reset(); }

void DWriteMemoryFontSet::reset() {
    collection_.Reset();
    if (factory_) {
        if (collectionLoader_) factory_->UnregisterFontCollectionLoader(collectionLoader_.Get());
        if (fileLoader_) factory_->UnregisterFontFileLoader(fileLoader_.Get());
        factory_.Reset();
    }
    collectionLoader_.Reset();
    fileLoader_.Reset();
    syncedGen_ = 0u;
}

bool DWriteMemoryFontSet::sync(IDWriteFactory* factory) {
    if (!factory) return false;
    const uint32_t gen = memoryFontGeneration();
    if (gen == 0u || gen == syncedGen_) return false;

    if (factory_.Get() != factory) reset();
    factory_ = factory;

    if (!fileLoader_) {
        fileLoader_.Attach(new MemFontFileLoader());
        if (FAILED(factory_->RegisterFontFileLoader(fileLoader_.Get()))) {
            fileLoader_.Reset();
            return false;
        }
    }
    if (!collectionLoader_) {
        collectionLoader_.Attach(new MemFontCollectionLoader(fileLoader_.Get()));
        if (FAILED(factory_->RegisterFontCollectionLoader(collectionLoader_.Get()))) {
            collectionLoader_.Reset();
            return false;
        }
    }

    // 用版本号作为 collectionKey，避免 DirectWrite 复用旧版本号对应的内部缓存集合
    ComPtr<IDWriteFontCollection> built;
    const HRESULT hr =
        factory_->CreateCustomFontCollection(collectionLoader_.Get(), &gen, sizeof(gen), &built);
    if (FAILED(hr) || !built) return false;

    collection_ = std::move(built);
    syncedGen_ = gen;
    return true;
}

}  // namespace el::detail
