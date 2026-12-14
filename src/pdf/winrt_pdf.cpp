// Windows 10/11 原生 Windows.Data.Pdf 渲染后端实现：
// 动态绑定 combase.dll / shcore.dll，零编译期 C++/WinRT 依赖、兼容 /GR-（无 RTTI），
// 经 BMP 无压缩内存流 + WIC 直接产出 RGBA8888 位图，支持高 DPI 与 CJK 字体。
#ifdef _WIN32

#include "winrt_pdf.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objidl.h>
#include <roapi.h>
#include <shcore.h>
#include <wincodec.h>
#include <windows.data.pdf.h>
#include <winstring.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace el::pdf::detail {
namespace {

using namespace ABI::Windows::Data::Pdf;
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Storage::Streams;

// 轻量 RAII COM 指针，避免引入 ATL/WRL 头依赖
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T* p) : ptr_(p) {}
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) {
            reset();
            ptr_ = o.ptr_;
            o.ptr_ = nullptr;
        }
        return *this;
    }

    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    T** put() noexcept {
        reset();
        return &ptr_;
    }
    void reset(T* p = nullptr) noexcept {
        if (ptr_) ptr_->Release();
        ptr_ = p;
    }

private:
    T* ptr_ = nullptr;
};

// 动态绑定 combase.dll 与 shcore.dll，确保极老系统或精简环境不会触发启动期缺 DLL 报错
struct WinRtApi {
    bool attempted = false;
    bool loaded = false;

    using FnRoInit = HRESULT(WINAPI*)(RO_INIT_TYPE);
    using FnRoUninit = void(WINAPI*)();
    using FnRoGetFactory = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    using FnRoActivate = HRESULT(WINAPI*)(HSTRING, IInspectable**);
    using FnCreateStrRef = HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
    using FnCreateRasOverStream = HRESULT(STDAPICALLTYPE*)(IStream*, BSOS_OPTIONS, REFIID, void**);

    FnRoInit roInit = nullptr;
    FnRoUninit roUninit = nullptr;
    FnRoGetFactory roGetFactory = nullptr;
    FnRoActivate roActivate = nullptr;
    FnCreateStrRef createStrRef = nullptr;
    FnCreateRasOverStream createRasOverStream = nullptr;
};

std::mutex& winRtMutex() {
    static std::mutex m;
    return m;
}

WinRtApi& winRtApi() {
    static WinRtApi api;
    if (!api.attempted) {
        api.attempted = true;
        HMODULE combase = LoadLibraryW(L"combase.dll");
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        if (combase && shcore) {
            api.roInit = reinterpret_cast<WinRtApi::FnRoInit>(GetProcAddress(combase, "RoInitialize"));
            api.roUninit = reinterpret_cast<WinRtApi::FnRoUninit>(GetProcAddress(combase, "RoUninitialize"));
            api.roGetFactory =
                reinterpret_cast<WinRtApi::FnRoGetFactory>(GetProcAddress(combase, "RoGetActivationFactory"));
            api.roActivate = reinterpret_cast<WinRtApi::FnRoActivate>(GetProcAddress(combase, "RoActivateInstance"));
            api.createStrRef = reinterpret_cast<WinRtApi::FnCreateStrRef>(
                GetProcAddress(combase, "WindowsCreateStringReference"));
            api.createRasOverStream = reinterpret_cast<WinRtApi::FnCreateRasOverStream>(
                GetProcAddress(shcore, "CreateRandomAccessStreamOverStream"));
            api.loaded = api.roInit && api.roUninit && api.roGetFactory && api.roActivate && api.createStrRef &&
                         api.createRasOverStream;
        }
    }
    return api;
}

// 线程级 MTA/COM 初始化守卫：直接持有 RoUninitialize 函数指针，析构期无需再次访问全局表
struct ThreadRoGuard {
    WinRtApi::FnRoUninit uninit = nullptr;
    explicit ThreadRoGuard(const WinRtApi& api) {
        const HRESULT hr = api.roInit(RO_INIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) uninit = api.roUninit;
    }
    ~ThreadRoGuard() {
        if (uninit) uninit();
    }
};

// Agile 异步完成回调基类：独占持有事件句柄并在析构时释放，避免超时返回后 WinRT 延迟回调写入已关闭句柄
class PdfDocLoadHandler final
    : public __FIAsyncOperationCompletedHandler_1_Windows__CData__CPdf__CPdfDocument,
      public IAgileObject {
public:
    PdfDocLoadHandler() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~PdfDocLoadHandler() {
        if (event_) CloseHandle(event_);
    }

    HANDLE waitHandle() const noexcept { return event_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) ||
            riid == __uuidof(__FIAsyncOperationCompletedHandler_1_Windows__CData__CPdf__CPdfDocument)) {
            *ppv = static_cast<__FIAsyncOperationCompletedHandler_1_Windows__CData__CPdf__CPdfDocument*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(__FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument*,
                                     AsyncStatus status) override {
        status_.store(status, std::memory_order_release);
        if (event_) SetEvent(event_);
        return S_OK;
    }
    AsyncStatus status() const noexcept { return status_.load(std::memory_order_acquire); }

private:
    std::atomic<ULONG> ref_{ 1 };
    HANDLE event_ = nullptr;
    std::atomic<AsyncStatus> status_{ AsyncStatus::Started };
};

class AsyncActionHandler final : public IAsyncActionCompletedHandler, public IAgileObject {
public:
    AsyncActionHandler() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~AsyncActionHandler() {
        if (event_) CloseHandle(event_);
    }

    HANDLE waitHandle() const noexcept { return event_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAsyncActionCompletedHandler)) {
            *ppv = static_cast<IAsyncActionCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(IAsyncAction*, AsyncStatus status) override {
        status_.store(status, std::memory_order_release);
        if (event_) SetEvent(event_);
        return S_OK;
    }
    AsyncStatus status() const noexcept { return status_.load(std::memory_order_acquire); }

private:
    std::atomic<ULONG> ref_{ 1 };
    HANDLE event_ = nullptr;
    std::atomic<AsyncStatus> status_{ AsyncStatus::Started };
};

// 等待异步句柄：STA 线程上自动泵送 COM 跨套间 RPC（避免 IStream 回调死锁），MTA 线程等价于 WaitForSingleObject
bool waitComHandle(HANDLE evt, DWORD timeoutMs) {
    DWORD idx = 0;
    const HRESULT hr = CoWaitForMultipleHandles(0, timeoutMs, 1, &evt, &idx);
    return hr == S_OK;
}

void cancelAsyncInfo(IUnknown* unk) {
    if (!unk) return;
    ComPtr<IAsyncInfo> info;
    if (SUCCEEDED(unk->QueryInterface(__uuidof(IAsyncInfo), reinterpret_cast<void**>(info.put()))) && info) {
        info->Cancel();
    }
}

bool waitPdfLoad(__FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument* op, ComPtr<IPdfDocument>& outDoc,
                 bool* outTimedOut) {
    if (outTimedOut) *outTimedOut = false;
    auto* handler = new PdfDocLoadHandler();
    if (!handler->waitHandle()) {
        handler->Release();
        return false;
    }
    HRESULT hr = op->put_Completed(handler);
    if (SUCCEEDED(hr)) {
        if (!waitComHandle(handler->waitHandle(), 15000)) {
            cancelAsyncInfo(op);
            if (outTimedOut) *outTimedOut = true;
            hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        } else if (handler->status() == AsyncStatus::Completed) {
            hr = op->GetResults(outDoc.put());
        } else {
            hr = E_FAIL;
        }
    }
    handler->Release();
    return SUCCEEDED(hr) && static_cast<bool>(outDoc);
}

bool waitAction(IAsyncAction* action) {
    auto* handler = new AsyncActionHandler();
    if (!handler->waitHandle()) {
        handler->Release();
        return false;
    }
    HRESULT hr = action->put_Completed(handler);
    if (SUCCEEDED(hr)) {
        if (!waitComHandle(handler->waitHandle(), 15000)) {
            cancelAsyncInfo(action);
            hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        } else if (handler->status() == AsyncStatus::Completed) {
            hr = action->GetResults();
        } else {
            hr = E_FAIL;
        }
    }
    handler->Release();
    return SUCCEEDED(hr);
}

// 用 WIC 从内存图像流直接解码为未预乘 RGBA8888，返回实际解码像素尺寸
bool decodeStreamToRgba(IStream* stream, int* outW, int* outH, std::vector<uint8_t>& outRgba) {
    if (!stream || !outW || !outH) return false;
    LARGE_INTEGER zero{};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) return false;

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(factory.put()));
    if (FAILED(hr) || !factory) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, decoder.put());
    if (FAILED(hr) || !decoder) return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr) || !frame) return false;

    UINT fw = 0, fh = 0;
    if (FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0) return false;
    // 允许编码器 1px 取整余量，避免紧贴 16M 像素上限时被误判
    if (static_cast<uint64_t>(fw) * static_cast<uint64_t>(fh) > PdfDocument::kMaxRasterPixels + 65536ull) return false;

    ComPtr<IWICFormatConverter> conv;
    hr = factory->CreateFormatConverter(conv.put());
    if (FAILED(hr) || !conv) return false;

    hr = conv->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                          WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return false;

    const UINT stride = fw * 4u;
    const size_t totalBytes = static_cast<size_t>(stride) * static_cast<size_t>(fh);
    outRgba.resize(totalBytes);
    hr = conv->CopyPixels(nullptr, stride, static_cast<UINT>(totalBytes), outRgba.data());
    if (FAILED(hr)) {
        outRgba.clear();
        return false;
    }
    // 强制页面背景不透明（与 PDFium 白色底纸一致）
    for (size_t i = 3; i < outRgba.size(); i += 4) outRgba[i] = 255u;
    *outW = static_cast<int>(fw);
    *outH = static_cast<int>(fh);
    return true;
}

}  // namespace

struct WinRtPdfDoc::State {
    mutable std::mutex mu;
    ComPtr<IPdfDocument> doc;
    std::vector<PageInfo> pages;
};

WinRtPdfDoc::WinRtPdfDoc() : state_(std::make_unique<State>()) {}
WinRtPdfDoc::~WinRtPdfDoc() = default;

bool WinRtPdfDoc::isAvailable() {
    std::lock_guard<std::mutex> lk(winRtMutex());
    static int cached = -1;
    if (cached >= 0) return cached != 0;
    const auto& api = winRtApi();
    if (!api.loaded) {
        cached = 0;
        return false;
    }
    ThreadRoGuard ro(api);
    HSTRING_HEADER hdr{};
    HSTRING cls = nullptr;
    const wchar_t* name = RuntimeClass_Windows_Data_Pdf_PdfDocument;
    if (FAILED(api.createStrRef(name, static_cast<UINT32>(std::wcslen(name)), &hdr, &cls))) {
        cached = 0;
        return false;
    }
    ComPtr<IPdfDocumentStatics> statics;
    const bool ok = SUCCEEDED(api.roGetFactory(cls, __uuidof(IPdfDocumentStatics),
                                               reinterpret_cast<void**>(statics.put()))) &&
                    static_cast<bool>(statics);
    cached = ok ? 1 : 0;
    return ok;
}

std::unique_ptr<WinRtPdfDoc> WinRtPdfDoc::open(const uint8_t* data, size_t size, bool* outInvalidDoc) {
    if (outInvalidDoc) *outInvalidDoc = false;
    if (!data || size == 0) return nullptr;

    WinRtApi api;
    {
        std::lock_guard<std::mutex> lk(winRtMutex());
        api = winRtApi();
    }
    if (!api.loaded) return nullptr;

    ThreadRoGuard ro(api);

    HSTRING_HEADER hdr{};
    HSTRING cls = nullptr;
    const wchar_t* name = RuntimeClass_Windows_Data_Pdf_PdfDocument;
    if (FAILED(api.createStrRef(name, static_cast<UINT32>(std::wcslen(name)), &hdr, &cls))) return nullptr;

    ComPtr<IPdfDocumentStatics> statics;
    if (FAILED(api.roGetFactory(cls, __uuidof(IPdfDocumentStatics),
                                reinterpret_cast<void**>(statics.put()))) ||
        !statics) {
        return nullptr;
    }

    // 将内存 PDF 字节装入 HGLOBAL + IStream + IRandomAccessStream（CreateStreamOnHGlobal 负责释放 HGLOBAL）
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem) return nullptr;
    void* locked = GlobalLock(hMem);
    if (!locked) {
        GlobalFree(hMem);
        return nullptr;
    }
    std::memcpy(locked, data, size);
    GlobalUnlock(hMem);

    ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, memStream.put())) || !memStream) {
        GlobalFree(hMem);
        return nullptr;
    }

    ComPtr<IRandomAccessStream> ras;
    if (FAILED(api.createRasOverStream(memStream.get(), BSOS_DEFAULT, __uuidof(IRandomAccessStream),
                                       reinterpret_cast<void**>(ras.put()))) ||
        !ras) {
        return nullptr;
    }

    ComPtr<__FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument> loadOp;
    if (FAILED(statics->LoadFromStreamAsync(ras.get(), loadOp.put())) || !loadOp) {
        if (outInvalidDoc) *outInvalidDoc = true;
        return nullptr;
    }

    ComPtr<IPdfDocument> pdfDoc;
    bool timedOut = false;
    if (!waitPdfLoad(loadOp.get(), pdfDoc, &timedOut)) {
        if (outInvalidDoc && !timedOut) *outInvalidDoc = true;
        return nullptr;
    }

    UINT32 count = 0;
    if (FAILED(pdfDoc->get_PageCount(&count))) {
        if (outInvalidDoc) *outInvalidDoc = true;
        return nullptr;
    }

    auto out = std::unique_ptr<WinRtPdfDoc>(new WinRtPdfDoc());
    out->state_->pages.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
        PageInfo pi;
        ComPtr<IPdfPage> page;
        if (SUCCEEDED(pdfDoc->GetPage(i, page.put())) && page) {
            ABI::Windows::Foundation::Size sz{};
            if (SUCCEEDED(page->get_Size(&sz))) {
                // Windows.Data.Pdf 页尺寸以 96 DPI DIP 表示，换算为标准 72 DPI pt
                pi.widthPt = std::max(72.f, sz.Width * 0.75f);
                pi.heightPt = std::max(72.f, sz.Height * 0.75f);
            }
            ComPtr<IClosable> closable;
            if (SUCCEEDED(page->QueryInterface(__uuidof(IClosable), reinterpret_cast<void**>(closable.put()))) &&
                closable) {
                closable->Close();
            }
        }
        out->state_->pages.push_back(pi);
    }
    out->state_->doc = std::move(pdfDoc);
    return out;
}

int WinRtPdfDoc::pageCount() const {
    return state_ ? static_cast<int>(state_->pages.size()) : 0;
}

PageInfo WinRtPdfDoc::pageInfo(int pageIndex) const {
    if (!state_ || pageIndex < 0 || static_cast<size_t>(pageIndex) >= state_->pages.size()) return {};
    return state_->pages[static_cast<size_t>(pageIndex)];
}

bool WinRtPdfDoc::renderPage(int pageIndex, int pixelWidth, int pixelHeight, int* outWidth, int* outHeight,
                             std::vector<uint8_t>& outRgba) const {
    if (!state_ || !state_->doc || !outWidth || !outHeight || pageIndex < 0 || pageIndex >= pageCount() ||
        pixelWidth <= 0 || pixelHeight <= 0) {
        return false;
    }

    WinRtApi api;
    {
        std::lock_guard<std::mutex> lk(winRtMutex());
        api = winRtApi();
    }
    if (!api.loaded) return false;

    std::lock_guard<std::mutex> docLk(state_->mu);
    ThreadRoGuard ro(api);

    ComPtr<IPdfPage> page;
    if (FAILED(state_->doc->GetPage(static_cast<UINT32>(pageIndex), page.put())) || !page) return false;

    // 构造 PdfPageRenderOptions：白底 + 精确目标像素宽高 + 无压缩 BMP 编码器
    HSTRING_HEADER optHdr{};
    HSTRING optCls = nullptr;
    const wchar_t* optName = RuntimeClass_Windows_Data_Pdf_PdfPageRenderOptions;
    if (FAILED(api.createStrRef(optName, static_cast<UINT32>(std::wcslen(optName)), &optHdr, &optCls))) return false;

    ComPtr<IInspectable> optInsp;
    ComPtr<IPdfPageRenderOptions> opts;
    if (FAILED(api.roActivate(optCls, optInsp.put())) || !optInsp ||
        FAILED(optInsp->QueryInterface(__uuidof(IPdfPageRenderOptions), reinterpret_cast<void**>(opts.put()))) ||
        !opts) {
        return false;
    }

    opts->put_DestinationWidth(static_cast<UINT32>(pixelWidth));
    opts->put_DestinationHeight(static_cast<UINT32>(pixelHeight));
    ABI::Windows::UI::Color white{ 255, 255, 255, 255 };
    opts->put_BackgroundColor(white);
    opts->put_IsIgnoringHighContrast(TRUE);
    opts->put_BitmapEncoderId(CLSID_WICBmpEncoder);

    ComPtr<IStream> outStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, outStream.put())) || !outStream) return false;

    ComPtr<IRandomAccessStream> outRas;
    if (FAILED(api.createRasOverStream(outStream.get(), BSOS_DEFAULT, __uuidof(IRandomAccessStream),
                                       reinterpret_cast<void**>(outRas.put()))) ||
        !outRas) {
        return false;
    }

    ComPtr<IAsyncAction> renderAction;
    bool ok = false;
    if (SUCCEEDED(page->RenderWithOptionsToStreamAsync(outRas.get(), opts.get(), renderAction.put())) &&
        renderAction && waitAction(renderAction.get())) {
        ok = decodeStreamToRgba(outStream.get(), outWidth, outHeight, outRgba);
    }

    ComPtr<IClosable> closable;
    if (SUCCEEDED(page->QueryInterface(__uuidof(IClosable), reinterpret_cast<void**>(closable.put()))) && closable) {
        closable->Close();
    }
    return ok;
}

}  // namespace el::pdf::detail

#endif
