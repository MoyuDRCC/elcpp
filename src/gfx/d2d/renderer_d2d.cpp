// Renderer 的 D2D 实现：进程级设备（RendererD2D）与每窗口目标（SurfaceD2D）。
// 设备、工厂、D2D 设备只有一份；交换链、目标位图、画布、文本整形、图片缓存按窗口各一份（06 §7）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "el/backends.h"
#include "el/core/log.h"
#include "el/gfx/canvas.h"
#include "el/gfx/renderer.h"
#include "el/gfx/text_shaper.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace el::detail {

// canvas_d2d.cpp / text_shaper_d2d.cpp / image_store_d2d.cpp 提供的后端入口
// （本次实现不新增内部头文件，声明必须与其定义一致）
Canvas* createCanvasD2D(ID2D1RenderTarget* target, float dpi, bool grayscaleText);
void resetCanvasD2D(Canvas* canvas);
void setCanvasFrameClipD2D(Canvas* canvas, const Rect& clipDip);
void rebindCanvasD2D(Canvas* canvas, ID2D1RenderTarget* target, float dpi);
void setCanvasCompositionPunchD2D(Canvas* canvas, bool enabled);
void setCanvasGrayscaleTextD2D(Canvas* canvas, bool grayscale);
ImageStore* createImageStoreD2D();
void setImageStoreDeviceD2D(ImageStore* store, ID2D1RenderTarget* device);   // 设备重建时整体失效
TextShaper* createTextShaperD2D(float dpi);
void setShaperD2Dpi(TextShaper* shaper, float dpi);

namespace {

using Microsoft::WRL::ComPtr;

// 交换链配置：FLIP_SEQUENTIAL + 双缓冲 + BGRA（支持 Present1 脏矩形局部提交）
constexpr UINT kBufferCount = 2;
constexpr DXGI_FORMAT kSwapChainFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
// Direct2D 内部临时纹理/层缓存上限（默认常为 128MB+，压到 64MB 防止动画与缩放时堆积）
constexpr UINT64 kMaxD2DTextureMemory = 64ull * 1024ull * 1024ull;
// 空闲裁剪：仅回收超过 2 秒未使用的临时层/图集纹理，热字形与笔刷保持常驻
constexpr UINT32 kIdleClearAgeMs = 2000u;
// 超配交换链跨屏超出单显示器时的按块扩容步长（物理像素），消除大分辨率逐像素重分配
constexpr UINT kOversizeStepPx = 512u;
constexpr UINT kMaxSwapChainDim = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;

// 计算按屏复用的交换链目标尺寸：首次外扩对齐到所在显示器物理分辨率，超出单屏时按固定步长向上取整
UINT grownSwapChainExtent(UINT requested, UINT currentAlloc, UINT monitorExtent) {
    const UINT clampedReq = std::min(requested, kMaxSwapChainDim);
    const UINT base = std::max(currentAlloc, monitorExtent);
    UINT target = std::max(clampedReq, base);
    if (clampedReq > base) {
        const UINT rem = clampedReq % kOversizeStepPx;
        target = rem == 0u ? clampedReq : (clampedReq + kOversizeStepPx - rem);
    }
    return std::min(target, kMaxSwapChainDim);
}

D2D1_COLOR_F toColorF(Color c) {
    return D2D1::ColorF(static_cast<float>(c.r()) / 255.f, static_cast<float>(c.g()) / 255.f,
                        static_cast<float>(c.b()) / 255.f, static_cast<float>(c.a()) / 255.f);
}

class SurfaceD2D;

// ---------------- 设备（进程一份） ----------------

class RendererD2D final : public Renderer {
public:
    explicit RendererD2D(bool forceSoftware = false) : forceSoftware_(forceSoftware), software_(forceSoftware) {
        ensureDevice();
    }
    ~RendererD2D() override {
        releaseDevice();
        if (ownsCom_) {
            CoUninitialize();
            ownsCom_ = false;
        }
    }

    const char* backendName() const override { return software_ ? "d2d-soft" : "d2d"; }
    bool usesCompositionSurface() const override { return !software_ && dcompDevice_ != nullptr; }
    Surface* createSurface(const PresentDesc& desc) override;
    void setGrayscaleText(bool grayscale) override;
    void clearTextCache() override;
    bool deviceLost() const override { return deviceLost_; }
    void trim(bool aggressive = false) override;

    // ---- Surface 用：设备重建后这些指针会变，Surface 每次 resize 重新取 ----
    bool ensureDevice();
    void markDeviceLost() { deviceLost_ = true; }
    bool isSoftware() const { return software_; }
    ID3D11Device* d3d() const { return d3d_.Get(); }
    IDXGIFactory2* dxgiFactory() const { return dxgiFactory_.Get(); }
    ID2D1Device* d2dDevice() const { return d2dDevice_.Get(); }
    ID2D1Factory1* d2dFactory() const { return d2dFactory_.Get(); }
    IDCompositionDevice* dcompDevice() const { return dcompDevice_.Get(); }
    IWICImagingFactory* wicFactory() const { return wicFactory_.Get(); }

    void attach(SurfaceD2D* surface) { surfaces_.push_back(surface); }
    void detach(SurfaceD2D* surface);

private:
    bool createDevice();
    bool createHardwareDevice();
    bool createSoftwareDevice();
    void releaseDevice();

    std::vector<SurfaceD2D*> surfaces_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<IDCompositionDevice> dcompDevice_;
    ComPtr<IWICImagingFactory> wicFactory_;
    bool forceSoftware_ = false;
    bool software_ = false;
    bool ownsCom_ = false;
    bool deviceLost_ = false;
};

// ---------------- 一窗口的绘制目标 ----------------

class SurfaceD2D final : public Surface {
public:
    explicit SurfaceD2D(RendererD2D& renderer)
        : renderer_(renderer), shaper_(createTextShaperD2D(96.f)), images_(createImageStoreD2D()) {
        renderer_.attach(this);
    }
    ~SurfaceD2D() override {
        renderer_.detach(this);
        releaseDeviceResources();
        delete shaper_;
        delete images_;
    }

    bool resize(const PresentDesc& desc) override;
    bool needsRebuild() const override {
        if (renderer_.deviceLost() || boundSoftware_ != renderer_.isSoftware() || !canvas_ || !rt_) return true;
        return !boundSoftware_ && (boundDevice_ != renderer_.d3d() || !target_);
    }
    Canvas& beginFrame(Color clearColor) override;
    bool supportsPartialPresent() const override { return true; }
    Canvas& beginPartialFrame(Color clearColor, const Rect* dirtyDip, size_t dirtyCount,
                              std::vector<Rect>* outPaintDip) override;
    void beginPartialPass(size_t index) override;
    void endPartialPass() override;
    bool endFrame(bool vsync) override;
    PresentResult presentFrame(bool vsync) override;
    PresentResult checkOccluded() override;
    TextShaper& shaper() override { return *shaper_; }
    ImageStore& images() override { return *images_; }
    float dpi() const override { return dpi_; }
    void setGrayscaleText(bool grayscale) override;
    void trim(bool aggressive = false) override;
    bool saveSnapshotPng(std::string_view utf8Path) override;
    bool supportsCompositionUnderlay() const override {
        return !renderer_.isSoftware() && renderer_.dcompDevice() != nullptr;
    }
    void* acquireCompositionUnderlay(void** outDevice) override;
    void releaseCompositionUnderlay(void* slotVisual) override;
    void commitCompositionUnderlay() override;

private:
    bool createDeviceContext();
    bool createSwapChain(HWND hwnd, UINT width, UINT height, IDCompositionTarget* reuseTarget = nullptr);
    bool resizeSwapChainBuffers(UINT allocW, UINT allocH);
    bool createTargetBitmap();
    bool createSoftwareTarget(UINT width, UINT height);
    void invalidateBufferState(bool resetFirstPresent);
    void releaseTarget();
    void releaseComposition();
    void destroyCanvas();
    // 设备重建：DC / 交换链 / 目标 / 位图 / 画布全部作废，按新设备重来
    void releaseDeviceResources();

    RendererD2D& renderer_;
    ComPtr<ID2D1RenderTarget> rt_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
    // 按需底层合成目标（topmost=FALSE），仅在窗口挂载 WebView2 Composition 时启用
    ComPtr<IDCompositionTarget> underlayTarget_;
    ComPtr<IDCompositionVisual> underlayRootVisual_;
    int underlayRefCount_ = 0;
    bool topmostPremultiplied_ = false;
    ComPtr<ID2D1Bitmap1> target_;
    ComPtr<IWICBitmap> wicBitmap_;
    Canvas* canvas_ = nullptr;
    TextShaper* shaper_ = nullptr;
    ImageStore* images_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    UINT allocWidth_ = 0;                   // 交换链实际分配的物理像素宽度（DComp 下按屏复用避免逐帧 ResizeBuffers）
    UINT allocHeight_ = 0;                  // 交换链实际分配的物理像素高度
    float dpi_ = 96.f;
    bool grayscale_ = false;
    bool boundSoftware_ = false;
    bool dcompBound_ = false;
    bool dcompCommitPending_ = false;
    bool inFrame_ = false;                  // 是否正处于 BeginDraw..Present 帧内（用于将 DComp Commit 合批到 Present 后）
    ID3D11Device* boundDevice_ = nullptr;   // 建 DC 时用的设备，用来发现设备重建
    bool firstPresentPending_ = true;          // 交换链创建/Resize 后首帧必须整帧提交（DXGI Present1 规范）
    bool otherBufferStale_ = true;             // 双缓冲另一缓冲尚未与当前内容同步，下帧需整帧补齐
    std::vector<Rect> prevDirtyDip_;           // 上一局部帧脏区集合（双缓冲 age=2 补齐用）
    bool partialFrameActive_ = false;          // 本帧是否启用局部脏区重绘与提交
    bool frameClipPushed_ = false;             // 本帧是否压入了外层 D2D 视口裁剪
    bool partialPassClipPushed_ = false;       // 当前局部子趟是否已压入裁剪
    Color partialClearColor_{};                // 局部子趟清屏色
    std::vector<Rect> partialPassDip_;         // 本帧互不重叠的局部绘制区（DIP）
    std::vector<RECT> partialPresentPx_;       // 本帧局部提交的物理像素矩形数组（DXGI Present1）
};

// ---------------- RendererD2D ----------------

bool RendererD2D::createHardwareDevice() {
    // 硬件设备优先，失败回退 WARP（18 §2 2001）
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;  // D2D 互操作要求 BGRA 支持
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2, D3D11_SDK_VERSION,
                                   &d3d_, nullptr, nullptr);
    if (FAILED(hr)) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "hardware device unavailable | code=2001 hr=0x%08lX",
                       static_cast<unsigned long>(hr));
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 2, D3D11_SDK_VERSION, &d3d_,
                               nullptr, nullptr);
        if (FAILED(hr)) {
            el::logMessage(el::LogLevel::Warn, "gfx  ", "warp device unavailable | code=2001 hr=0x%08lX",
                           static_cast<unsigned long>(hr));
            return false;
        }
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3d_.As(&dxgiDevice))) return false;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory_)))) return false;

    ComPtr<IDXGIDevice1> dxgiDevice1;
    if (SUCCEEDED(dxgiDevice.As(&dxgiDevice1))) {
        // 限制帧队列深度与双缓冲一致，减少高速动画/缩放时的在途 GPU 缓冲堆积
        dxgiDevice1->SetMaximumFrameLatency(kBufferCount);
    }

    // D2D 工厂固定单线程：所有绘制都在 UI 线程（03 §6）
    const D2D1_FACTORY_OPTIONS options{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf())))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_))) return false;
    d2dDevice_->SetMaximumTextureMemory(kMaxD2DTextureMemory);
    // DirectComposition 合成设备：配合 CreateSwapChainForComposition 实现缩放 1:1 无拉伸合成
    DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&dcompDevice_));
    return true;
}

bool RendererD2D::createSoftwareDevice() {
    if (!ownsCom_) {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ownsCom_ = SUCCEEDED(init);
        if (!ownsCom_ && init != RPC_E_CHANGED_MODE) {
            el::logMessage(el::LogLevel::Error, "gfx  ", "software COM init failed | hr=0x%08lX",
                           static_cast<unsigned long>(init));
            return false;
        }
    }
    if (!wicFactory_ &&
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory_)))) {
        el::logMessage(el::LogLevel::Error, "gfx  ", "WIC factory creation failed");
        return false;
    }
    const D2D1_FACTORY_OPTIONS options{};
    if (!d2dFactory_ &&
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf())))) {
        return false;
    }
    return true;
}

bool RendererD2D::createDevice() {
    if (forceSoftware_) {
        software_ = true;
        return createSoftwareDevice();
    }
    if (createHardwareDevice()) {
        software_ = false;
        return true;
    }
    // 硬件与 WARP 均不可用：最终兜底切到 WIC 纯软件渲染，避免无显卡主机打不开窗口
    releaseDevice();
    el::logMessage(el::LogLevel::Warn, "gfx  ", "d3d11 unavailable, falling back to WIC software renderer");
    software_ = true;
    return createSoftwareDevice();
}

void RendererD2D::releaseDevice() {
    dcompDevice_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgiFactory_.Reset();
    d3d_.Reset();
    wicFactory_.Reset();
}

bool RendererD2D::ensureDevice() {
    if (software_) {
        if (wicFactory_ && d2dFactory_ && !deviceLost_) return true;
    } else if (d3d_ && !deviceLost_) {
        return true;
    }
    releaseDevice();
    deviceLost_ = false;
    if (!createDevice()) {
        deviceLost_ = true;
        el::logMessage(el::LogLevel::Error, "gfx  ", "device rebuild failed | code=2001");
        return false;
    }
    return true;
}

Surface* RendererD2D::createSurface(const PresentDesc& desc) {
    if (!ensureDevice()) return nullptr;
    auto* surface = new SurfaceD2D(*this);
    if (!surface->resize(desc)) {
        delete surface;   // 析构里会 detach
        return nullptr;
    }
    return surface;
}

void RendererD2D::detach(SurfaceD2D* surface) {
    for (auto it = surfaces_.begin(); it != surfaces_.end(); ++it) {
        if (*it == surface) {
            surfaces_.erase(it);
            return;
        }
    }
}

void RendererD2D::setGrayscaleText(bool grayscale) {
    // 主题切换：每个窗口的画布都要换成对应抗锯齿模式的实例
    for (SurfaceD2D* surface : surfaces_) surface->setGrayscaleText(grayscale);
}

void RendererD2D::clearTextCache() {
    for (SurfaceD2D* surface : surfaces_) surface->shaper().clearCache();
}

void RendererD2D::trim(bool aggressive) {
    if (d2dDevice_) {
        d2dDevice_->ClearResources(aggressive ? 0u : kIdleClearAgeMs);
    }
    if (d3d_) {
        ComPtr<IDXGIDevice3> dxgi3;
        if (SUCCEEDED(d3d_.As(&dxgi3))) dxgi3->Trim();
    }
}

// ---------------- SurfaceD2D ----------------

bool SurfaceD2D::createDeviceContext() {
    if (FAILED(renderer_.d2dDevice()->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    rt_ = dc_;
    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt_->SetDpi(dpi_, dpi_);
    // 图片缓存按窗口：位图由本窗口的 RT 创建，回收边界也自然落在本窗口的帧上
    setImageStoreDeviceD2D(images_, rt_.Get());
    return true;
}

void SurfaceD2D::destroyCanvas() {
    delete canvas_;
    canvas_ = nullptr;
}

void SurfaceD2D::invalidateBufferState(bool resetFirstPresent) {
    if (resetFirstPresent) firstPresentPending_ = true;
    otherBufferStale_ = true;
    prevDirtyDip_.clear();
    partialFrameActive_ = false;
    frameClipPushed_ = false;
    partialPassClipPushed_ = false;
    partialPassDip_.clear();
    partialPresentPx_.clear();
}

void SurfaceD2D::releaseTarget() {
    if (dc_) dc_->SetTarget(nullptr);
    target_.Reset();
}

void SurfaceD2D::releaseComposition() {
    if (dcompVisual_) dcompVisual_->SetContent(nullptr);
    if (dcompTarget_) dcompTarget_->SetRoot(nullptr);
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    if (dcompBound_ && renderer_.dcompDevice()) renderer_.dcompDevice()->Commit();
    dcompBound_ = false;
    dcompCommitPending_ = false;
}

void SurfaceD2D::releaseDeviceResources() {
    destroyCanvas();
    releaseTarget();
    releaseComposition();
    if (underlayRootVisual_) underlayRootVisual_->RemoveAllVisuals();
    if (underlayTarget_) underlayTarget_->SetRoot(nullptr);
    underlayRootVisual_.Reset();
    underlayTarget_.Reset();
    swapChain_.Reset();
    dc_.Reset();
    rt_.Reset();
    wicBitmap_.Reset();
    if (images_) setImageStoreDeviceD2D(images_, nullptr);
    boundDevice_ = nullptr;
    boundSoftware_ = false;
    hwnd_ = nullptr;
    width_ = 0;
    height_ = 0;
    allocWidth_ = 0;
    allocHeight_ = 0;
    invalidateBufferState(true);
}

bool SurfaceD2D::createSwapChain(HWND hwnd, UINT width, UINT height, IDCompositionTarget* reuseTarget) {
    if (!reuseTarget) {
        releaseComposition();
    } else {
        // 复用既有 DComp Target 时不提前 Commit 空树，保持上一帧画面直到新交换链首帧 Present 原子切换
        if (dcompVisual_) dcompVisual_->SetContent(nullptr);
        dcompVisual_.Reset();
        dcompTarget_.Reset();
        dcompBound_ = false;
        dcompCommitPending_ = false;
    }
    swapChain_.Reset();
    allocWidth_ = 0;
    allocHeight_ = 0;
    invalidateBufferState(true);

    const UINT allocW = std::min(width, kMaxSwapChainDim);
    const UINT allocH = std::min(height, kMaxSwapChainDim);

    DXGI_SWAP_CHAIN_DESC1 baseDesc{};
    baseDesc.Width = allocW;
    baseDesc.Height = allocH;
    baseDesc.Format = kSwapChainFormat;
    baseDesc.SampleDesc.Count = 1;
    baseDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    baseDesc.BufferCount = kBufferCount;
    baseDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    baseDesc.AlphaMode = topmostPremultiplied_ ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;

    if (IDCompositionDevice* dcomp = renderer_.dcompDevice()) {
        // Composition 交换链按协议固定使用 STRETCH，DComp 视觉树按交换链实际像素 1:1 合成，缩放时不拉伸
        DXGI_SWAP_CHAIN_DESC1 desc = baseDesc;
        desc.Scaling = DXGI_SCALING_STRETCH;

        HRESULT hr =
            renderer_.dxgiFactory()->CreateSwapChainForComposition(renderer_.d3d(), &desc, nullptr, &swapChain_);
        if (SUCCEEDED(hr) && swapChain_) {
            // 默认 topmost=FALSE 放于子 HWND 之下；挂载 WebView2 Composition 时按需切为 topmost=TRUE + 预乘 Alpha
            if (reuseTarget) {
                dcompTarget_ = reuseTarget;
            } else {
                hr = dcomp->CreateTargetForHwnd(hwnd, topmostPremultiplied_ ? TRUE : FALSE, &dcompTarget_);
                if (FAILED(hr)) {
                    // 若同帧刚释放同槽位 Target 尚未 Commit，补一次 Commit 后重试创建
                    dcomp->Commit();
                    hr = dcomp->CreateTargetForHwnd(hwnd, topmostPremultiplied_ ? TRUE : FALSE, &dcompTarget_);
                }
            }
            if (SUCCEEDED(hr)) hr = dcomp->CreateVisual(&dcompVisual_);
            if (SUCCEEDED(hr)) {
                hr = dcompVisual_->SetClip(
                    D2D1::RectF(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_)));
            }
            if (SUCCEEDED(hr)) hr = dcompVisual_->SetContent(swapChain_.Get());
            if (SUCCEEDED(hr)) hr = dcompTarget_->SetRoot(dcompVisual_.Get());
            if (SUCCEEDED(hr)) {
                allocWidth_ = allocW;
                allocHeight_ = allocH;
                dcompBound_ = true;
                // 延后至首帧 Present 后同步 Commit，确保无重定向位图窗口首次合成即为完整画面
                dcompCommitPending_ = true;
                return true;
            }
            releaseComposition();
            swapChain_.Reset();
        }
    }

    DXGI_SWAP_CHAIN_DESC1 desc = baseDesc;
    desc.Scaling = DXGI_SCALING_NONE;

    const HRESULT hr =
        renderer_.dxgiFactory()->CreateSwapChainForHwnd(renderer_.d3d(), hwnd, &desc, nullptr, nullptr, &swapChain_);
    if (FAILED(hr)) {
        el::logMessage(el::LogLevel::Error, "gfx  ", "swap chain creation failed | code=2003 hr=0x%08lX",
                       static_cast<unsigned long>(hr));
        return false;
    }
    allocWidth_ = allocW;
    allocHeight_ = allocH;
    // 禁用 DXGI 自动拦截 Alt+Enter 切独占全屏，避免业务快捷键失效或界面闪黑
    renderer_.dxgiFactory()->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return true;
}

bool SurfaceD2D::resizeSwapChainBuffers(UINT allocW, UINT allocH) {
    releaseTarget();   // ResizeBuffers 前必须放掉对后台缓冲的位图引用
    const HRESULT hr = swapChain_->ResizeBuffers(kBufferCount, allocW, allocH, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        el::logMessage(el::LogLevel::Error, "gfx  ", "swap chain resize failed | code=2003 hr=0x%08lX",
                       static_cast<unsigned long>(hr));
        renderer_.markDeviceLost();
        return false;
    }
    allocWidth_ = allocW;
    allocHeight_ = allocH;
    invalidateBufferState(true);
    return true;
}

bool SurfaceD2D::createTargetBitmap() {
    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
    // 位图 DPI 与窗口一致：1 DIP = dpi/96 像素（03 §7）
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(kSwapChainFormat,
                          topmostPremultiplied_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
        dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target_))) return false;
    dc_->SetTarget(target_.Get());
    dc_->SetDpi(dpi_, dpi_);
    return true;
}

bool SurfaceD2D::createSoftwareTarget(UINT width, UINT height) {
    rt_.Reset();
    wicBitmap_.Reset();
    setImageStoreDeviceD2D(images_, nullptr);

    if (FAILED(renderer_.wicFactory()->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA,
                                                    WICBitmapCacheOnLoad, &wicBitmap_))) {
        return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_);
    if (FAILED(renderer_.d2dFactory()->CreateWicBitmapRenderTarget(wicBitmap_.Get(), props, &rt_))) {
        wicBitmap_.Reset();
        return false;
    }
    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt_->SetDpi(dpi_, dpi_);
    setImageStoreDeviceD2D(images_, rt_.Get());
    invalidateBufferState(true);
    return true;
}

bool SurfaceD2D::resize(const PresentDesc& desc) {
    // 最小化时窗口尺寸为 0：保持上一次的目标与尺寸，等恢复到正常尺寸再走重建
    if (desc.widthPx <= 0 || desc.heightPx <= 0) return true;
    if (!renderer_.ensureDevice()) return false;

    const HWND hwnd = static_cast<HWND>(desc.nativeWindow);
    const UINT width = static_cast<UINT>(desc.widthPx);
    const UINT height = static_cast<UINT>(desc.heightPx);

    if (renderer_.isSoftware()) {
        const bool modeChanged = !boundSoftware_;
        const bool dpiChanged = (desc.dpi != dpi_);
        if (modeChanged) releaseDeviceResources();
        if (modeChanged || dpiChanged) {
            dpi_ = desc.dpi;
            setShaperD2Dpi(shaper_, dpi_);
        }
        boundSoftware_ = true;
        bool targetChanged = false;
        if (!rt_ || width != width_ || height != height_ || hwnd != hwnd_) {
            hwnd_ = hwnd;
            width_ = width;
            height_ = height;
            if (!createSoftwareTarget(width, height)) {
                renderer_.markDeviceLost();
                return false;
            }
            targetChanged = true;
        } else if (dpiChanged) {
            rt_->SetDpi(dpi_, dpi_);
            otherBufferStale_ = true;
            prevDirtyDip_.clear();
            targetChanged = true;
        }
        if (!canvas_) canvas_ = createCanvasD2D(rt_.Get(), dpi_, grayscale_);
        else if (targetChanged) rebindCanvasD2D(canvas_, rt_.Get(), dpi_);
        return canvas_ != nullptr;
    }

    // 首次或设备重建：DC、交换链、目标、画布都按新设备重来
    if (boundSoftware_ || boundDevice_ != renderer_.d3d()) {
        releaseDeviceResources();
        boundSoftware_ = false;
        boundDevice_ = renderer_.d3d();
        dpi_ = desc.dpi;
        setShaperD2Dpi(shaper_, dpi_);
        if (!createDeviceContext()) {
            renderer_.markDeviceLost();
            return false;
        }
    }

    if (desc.dpi != dpi_) {
        dpi_ = desc.dpi;
        setShaperD2Dpi(shaper_, dpi_);   // 布局键含 dpiBucket，同时整体失效
        dc_->SetDpi(dpi_, dpi_);
        releaseTarget();                 // 位图 DPI 跟着变
        if (canvas_) rebindCanvasD2D(canvas_, rt_.Get(), dpi_);
        otherBufferStale_ = true;
        prevDirtyDip_.clear();
    }

    if (!swapChain_ || hwnd != hwnd_) {
        releaseTarget();
        hwnd_ = hwnd;
        width_ = width;
        height_ = height;
        if (!createSwapChain(hwnd, width, height)) {
            renderer_.markDeviceLost();
            return false;
        }
    } else if (width != width_ || height != height_) {
        if (dcompBound_) {
            // DirectComposition 视觉树按交换链像素 1:1 采样，通过硬件裁剪矩形适配客户区尺寸：
            // 仅当窗口超出当前已分配缓冲时才按显示器分辨率一次性扩容，避免拖拽时逐帧触发 WDDM 大纹理重分配与跨进程围栏等待
            if (width > allocWidth_ || height > allocHeight_) {
                UINT monW = 0;
                UINT monH = 0;
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    mon && GetMonitorInfoW(mon, &mi)) {
                    monW = static_cast<UINT>(std::max<LONG>(0, mi.rcMonitor.right - mi.rcMonitor.left));
                    monH = static_cast<UINT>(std::max<LONG>(0, mi.rcMonitor.bottom - mi.rcMonitor.top));
                }
                if (!resizeSwapChainBuffers(grownSwapChainExtent(width, allocWidth_, monW),
                                            grownSwapChainExtent(height, allocHeight_, monH))) {
                    return false;
                }
            } else {
                invalidateBufferState(false);
            }
            width_ = width;
            height_ = height;
            if (dcompVisual_) {
                dcompVisual_->SetClip(
                    D2D1::RectF(0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_)));
            }
            dcompCommitPending_ = true;
        } else {
            if (!resizeSwapChainBuffers(std::min(width, kMaxSwapChainDim), std::min(height, kMaxSwapChainDim))) {
                return false;
            }
            width_ = width;
            height_ = height;
        }
    }

    if (!target_ && !createTargetBitmap()) {
        renderer_.markDeviceLost();
        return false;
    }
    if (!canvas_) {
        canvas_ = createCanvasD2D(rt_.Get(), dpi_, grayscale_);
        if (canvas_ && topmostPremultiplied_) setCanvasCompositionPunchD2D(canvas_, true);
    }
    return canvas_ != nullptr;
}

void* SurfaceD2D::acquireCompositionUnderlay(void** outDevice) {
    if (outDevice) *outDevice = nullptr;
    IDCompositionDevice* dcomp = renderer_.dcompDevice();
    if (renderer_.isSoftware() || !dcomp || !hwnd_) return nullptr;

    if (underlayRefCount_ == 0) {
        // 首次挂载无 Airspace 合成宿主：复接既有 topmost=FALSE 目标为 underlayTarget_，
        // 同步暂存新 topmost=TRUE + PREMULTIPLIED 交换链，延后至下一帧 Present 后一次性 Commit，避免整窗闪烁
        const bool wasNormal = !topmostPremultiplied_;
        topmostPremultiplied_ = true;
        if (wasNormal && swapChain_) {
            releaseTarget();
            if (dcompBound_ && dcompTarget_ && !underlayTarget_) {
                underlayTarget_ = std::move(dcompTarget_);
                if (dcompVisual_) dcompVisual_->SetContent(nullptr);
                dcompVisual_.Reset();
                dcompBound_ = false;
                dcompCommitPending_ = false;
            } else {
                releaseComposition();
            }
            swapChain_.Reset();
            if (!createSwapChain(hwnd_, width_ > 0 ? width_ : 1u, height_ > 0 ? height_ : 1u) ||
                !createTargetBitmap()) {
                topmostPremultiplied_ = false;
                renderer_.markDeviceLost();
                return nullptr;
            }
            if (canvas_) setCanvasCompositionPunchD2D(canvas_, true);
        }
    }
    if (!underlayTarget_) {
        if (FAILED(dcomp->CreateTargetForHwnd(hwnd_, FALSE, &underlayTarget_))) {
            return nullptr;
        }
    }
    if (!underlayRootVisual_) {
        if (FAILED(dcomp->CreateVisual(&underlayRootVisual_)) ||
            FAILED(underlayTarget_->SetRoot(underlayRootVisual_.Get()))) {
            underlayRootVisual_.Reset();
            return nullptr;
        }
    }

    IDCompositionVisual* slot = nullptr;
    if (FAILED(dcomp->CreateVisual(&slot)) || !slot) return nullptr;
    if (FAILED(underlayRootVisual_->AddVisual(slot, FALSE, nullptr))) {
        slot->Release();
        return nullptr;
    }
    ++underlayRefCount_;
    // 若新交换链正在等待首帧 Present，则跳过此处 Commit，交由 endFrame 在 Present 后原子提交
    if (!dcompCommitPending_) dcomp->Commit();
    if (outDevice) *outDevice = dcomp;
    return slot;
}

void SurfaceD2D::releaseCompositionUnderlay(void* slotVisual) {
    IDCompositionDevice* dcomp = renderer_.dcompDevice();
    if (slotVisual) {
        auto* slot = static_cast<IDCompositionVisual*>(slotVisual);
        if (underlayRootVisual_) underlayRootVisual_->RemoveVisual(slot);
        slot->Release();
    }
    if (underlayRefCount_ > 0) --underlayRefCount_;
    if (underlayRefCount_ == 0) {
        if (underlayRootVisual_) underlayRootVisual_->RemoveAllVisuals();
        underlayRootVisual_.Reset();
        ComPtr<IDCompositionTarget> reuseNormalTarget = std::move(underlayTarget_);
        if (topmostPremultiplied_) {
            topmostPremultiplied_ = false;
            if (canvas_) setCanvasCompositionPunchD2D(canvas_, false);
            if (swapChain_ && hwnd_) {
                releaseTarget();
                // 拆除 topmost=TRUE 目标并复用底层 topmost=FALSE 目标，延后至下帧 Present 后原子提交以消除关闭闪屏
                if (dcompVisual_) dcompVisual_->SetContent(nullptr);
                if (dcompTarget_) dcompTarget_->SetRoot(nullptr);
                dcompVisual_.Reset();
                dcompTarget_.Reset();
                dcompBound_ = false;
                dcompCommitPending_ = false;
                swapChain_.Reset();
                if (createSwapChain(hwnd_, width_ > 0 ? width_ : 1u, height_ > 0 ? height_ : 1u,
                                    reuseNormalTarget.Get())) {
                    createTargetBitmap();
                }
            } else if (reuseNormalTarget) {
                reuseNormalTarget->SetRoot(nullptr);
            }
        } else if (reuseNormalTarget) {
            reuseNormalTarget->SetRoot(nullptr);
        }
    }
    if (dcomp && !dcompCommitPending_) dcomp->Commit();
}

void SurfaceD2D::commitCompositionUnderlay() {
    // 帧绘制期间或交换链首帧尚未 Present 时，将 DComp Commit 延后到 Present() 后合批提交，
    // 确保 UI punchHole 与底层 DComp Visual 严格同帧锁相，消除快速缩放/滚动时的 1 帧错位
    if (inFrame_ || dcompCommitPending_) {
        dcompCommitPending_ = true;
        return;
    }
    if (IDCompositionDevice* dcomp = renderer_.dcompDevice()) dcomp->Commit();
}

Canvas& SurfaceD2D::beginFrame(Color clearColor) {
    // 整窗重绘：回收未引用的图片位图，同时标记另一后台缓冲待补齐
    invalidateBufferState(false);
    images_->beginFrame();
    rt_->BeginDraw();
    inFrame_ = true;
    const float scale = dpi_ / 96.f;
    const Rect winDip{ 0.f, 0.f, static_cast<float>(width_) / scale, static_cast<float>(height_) / scale };
    // 超配交换链仅清屏与光栅化当前可见客户区，避免在大缓冲无用边缘区域浪费 GPU 带宽
    if (dcompBound_ && (allocWidth_ > width_ || allocHeight_ > height_)) {
        rt_->PushAxisAlignedClip(D2D1::RectF(0.f, 0.f, winDip.w, winDip.h), D2D1_ANTIALIAS_MODE_ALIASED);
        frameClipPushed_ = true;
    }
    if (canvas_) setCanvasFrameClipD2D(canvas_, winDip);
    rt_->Clear(toColorF(clearColor));
    return *canvas_;
}

Canvas& SurfaceD2D::beginPartialFrame(Color clearColor, const Rect* dirtyDip, size_t dirtyCount,
                                      std::vector<Rect>* outPaintDip) {
    const float scale = dpi_ / 96.f;
    const Rect winDip{ 0.f, 0.f, static_cast<float>(width_) / scale, static_cast<float>(height_) / scale };

    std::vector<Rect> curClamped;
    curClamped.reserve(dirtyCount);
    for (size_t i = 0; i < dirtyCount; ++i) {
        const Rect c = dirtyDip[i].intersect(winDip);
        if (!c.empty()) curClamped.push_back(c);
    }

    if (curClamped.empty() || firstPresentPending_ || (!boundSoftware_ && otherBufferStale_)) {
        const bool canSeedPrev = !boundSoftware_ && !firstPresentPending_ && otherBufferStale_ && !curClamped.empty();
        Canvas& c = beginFrame(clearColor);
        // 另一后台缓冲已存有上一帧完整画面，仅与本帧相差 curClamped；本帧整窗补齐后即可进入局部重绘
        if (canSeedPrev) {
            otherBufferStale_ = false;
            prevDirtyDip_ = std::move(curClamped);
        }
        if (outPaintDip) outPaintDip->clear();
        return c;
    }

    // 合并并保持所有物理像素脏矩形严格互不重叠（相交、邻接或浪费极小的矩形直接合并，对角区域彼此独立）
    constexpr size_t kMaxPresentRects = 8;
    constexpr uint64_t kPxMergeWasteMax = 2048ull;
    auto pxArea = [](const RECT& r) -> uint64_t {
        if (r.right <= r.left || r.bottom <= r.top) return 0ull;
        return static_cast<uint64_t>(r.right - r.left) * static_cast<uint64_t>(r.bottom - r.top);
    };
    auto pxUnion = [](const RECT& a, const RECT& b) -> RECT {
        return RECT{ std::min(a.left, b.left), std::min(a.top, b.top),
                     std::max(a.right, b.right), std::max(a.bottom, b.bottom) };
    };
    auto pxTouchOrOverlap = [](const RECT& a, const RECT& b) -> bool {
        return a.left <= b.right + 1 && b.left <= a.right + 1 &&
               a.top <= b.bottom + 1 && b.top <= a.bottom + 1;
    };

    std::vector<RECT> combinedPx;
    auto pushDipAsPx = [&](const Rect& r) {
        // 向外对齐到整数物理像素并扩 1px，消除抗锯齿边缘接缝
        RECT cur{
            std::clamp(static_cast<LONG>(std::floor(r.x * scale)) - 1, 0L, static_cast<LONG>(width_)),
            std::clamp(static_cast<LONG>(std::floor(r.y * scale)) - 1, 0L, static_cast<LONG>(height_)),
            std::clamp(static_cast<LONG>(std::ceil(r.right() * scale)) + 1, 0L, static_cast<LONG>(width_)),
            std::clamp(static_cast<LONG>(std::ceil(r.bottom() * scale)) + 1, 0L, static_cast<LONG>(height_)),
        };
        if (cur.right <= cur.left || cur.bottom <= cur.top) return;
        bool merged = true;
        while (merged) {
            merged = false;
            for (size_t i = 0; i < combinedPx.size(); ++i) {
                const RECT u = pxUnion(combinedPx[i], cur);
                const uint64_t sum = pxArea(combinedPx[i]) + pxArea(cur);
                const uint64_t ua = pxArea(u);
                const uint64_t waste = ua > sum ? (ua - sum) : 0ull;
                if (pxTouchOrOverlap(combinedPx[i], cur) || waste <= kPxMergeWasteMax) {
                    cur = u;
                    combinedPx.erase(combinedPx.begin() + static_cast<std::ptrdiff_t>(i));
                    merged = true;
                    break;
                }
            }
        }
        combinedPx.push_back(cur);
    };

    for (const Rect& r : curClamped) pushDipAsPx(r);
    // 双缓冲 FLIP_SEQUENTIAL 的目标后台缓冲为 N-2 帧，需并入上一局部帧脏区以补齐差异；WIC 单缓冲仅画本帧脏区
    if (!boundSoftware_) {
        for (const Rect& r : prevDirtyDip_) pushDipAsPx(r);
    }

    while (combinedPx.size() > kMaxPresentRects) {
        size_t bestI = 0;
        size_t bestJ = 1;
        uint64_t bestWaste = UINT64_MAX;
        for (size_t i = 0; i < combinedPx.size(); ++i) {
            for (size_t j = i + 1; j < combinedPx.size(); ++j) {
                const RECT u = pxUnion(combinedPx[i], combinedPx[j]);
                const uint64_t sum = pxArea(combinedPx[i]) + pxArea(combinedPx[j]);
                const uint64_t ua = pxArea(u);
                const uint64_t waste = ua > sum ? (ua - sum) : 0ull;
                if (waste < bestWaste) {
                    bestWaste = waste;
                    bestI = i;
                    bestJ = j;
                }
            }
        }
        // 合并后可能与其它矩形相交，重新走固定点消交
        RECT mergedRect = pxUnion(combinedPx[bestI], combinedPx[bestJ]);
        combinedPx.erase(combinedPx.begin() + static_cast<std::ptrdiff_t>(bestJ));
        combinedPx.erase(combinedPx.begin() + static_cast<std::ptrdiff_t>(bestI));
        bool recheck = true;
        while (recheck) {
            recheck = false;
            for (size_t i = 0; i < combinedPx.size(); ++i) {
                if (pxTouchOrOverlap(combinedPx[i], mergedRect)) {
                    mergedRect = pxUnion(combinedPx[i], mergedRect);
                    combinedPx.erase(combinedPx.begin() + static_cast<std::ptrdiff_t>(i));
                    recheck = true;
                    break;
                }
            }
        }
        combinedPx.push_back(mergedRect);
    }

    uint64_t dirtyArea = 0ull;
    for (const RECT& pr : combinedPx) dirtyArea += pxArea(pr);
    const uint64_t fullArea = static_cast<uint64_t>(width_) * static_cast<uint64_t>(height_);

    // 所有脏区总面积占整窗超过 65% 时直接走整窗重绘更简洁高效
    if (dirtyArea == 0ull || fullArea == 0ull || dirtyArea * 100ull >= fullArea * 65ull) {
        Canvas& c = beginFrame(clearColor);
        if (!boundSoftware_ && !firstPresentPending_) {
            otherBufferStale_ = false;
            prevDirtyDip_ = std::move(curClamped);
        }
        if (outPaintDip) outPaintDip->clear();
        return c;
    }

    partialPassDip_.clear();
    partialPassDip_.reserve(combinedPx.size());
    for (const RECT& pr : combinedPx) {
        partialPassDip_.push_back(Rect{
            static_cast<float>(pr.left) / scale,
            static_cast<float>(pr.top) / scale,
            static_cast<float>(pr.right - pr.left) / scale,
            static_cast<float>(pr.bottom - pr.top) / scale,
        });
    }

    // 局部重绘跳过 images_->beginFrame()，避免误回收脏区外仍在屏幕上的图片缓存
    rt_->BeginDraw();
    inFrame_ = true;
    partialFrameActive_ = true;
    frameClipPushed_ = false;
    partialPassClipPushed_ = false;
    partialClearColor_ = clearColor;
    partialPresentPx_ = std::move(combinedPx);
    prevDirtyDip_ = std::move(curClamped);
    if (outPaintDip) *outPaintDip = partialPassDip_;
    return *canvas_;
}

void SurfaceD2D::beginPartialPass(size_t index) {
    if (!partialFrameActive_ || !rt_ || index >= partialPassDip_.size()) return;
    const Rect& dip = partialPassDip_[index];
    rt_->PushAxisAlignedClip(D2D1::RectF(dip.x, dip.y, dip.right(), dip.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
    partialPassClipPushed_ = true;
    if (canvas_) setCanvasFrameClipD2D(canvas_, dip);
    rt_->Clear(toColorF(partialClearColor_));
}

void SurfaceD2D::endPartialPass() {
    if (canvas_) resetCanvasD2D(canvas_);
    if (partialPassClipPushed_ && rt_) {
        rt_->PopAxisAlignedClip();
        partialPassClipPushed_ = false;
    }
}

bool SurfaceD2D::endFrame(bool vsync) {
    return presentFrame(vsync) != PresentResult::DeviceLost;
}

PresentResult SurfaceD2D::presentFrame(bool vsync) {
    inFrame_ = false;
    const bool isPartial = partialFrameActive_;
    const bool popFrameClip = frameClipPushed_;
    const bool popPassClip = partialPassClipPushed_;
    partialFrameActive_ = false;
    frameClipPushed_ = false;
    partialPassClipPushed_ = false;
    if (!isPartial) {
        images_->endFrame();  // 仅整窗绘制结算图片缓存使用情况
    }
    if (canvas_) resetCanvasD2D(canvas_);  // EndDraw 之前配平画布状态栈，避免破坏外层裁剪与下一帧
    if (popPassClip) {
        rt_->PopAxisAlignedClip();
    }
    if (popFrameClip) {
        rt_->PopAxisAlignedClip();
    }
    const HRESULT draw = rt_->EndDraw();
    auto isDeviceLostHr = [](HRESULT hr) {
        return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
               hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
               hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
    };
    if (isDeviceLostHr(draw)) {
        renderer_.markDeviceLost();
        invalidateBufferState(true);
        return PresentResult::DeviceLost;
    }
    if (FAILED(draw)) {
        el::logMessage(el::LogLevel::Error, "gfx  ", "EndDraw failed | code=2004 hr=0x%08lX",
                       static_cast<unsigned long>(draw));
        invalidateBufferState(false);
        return PresentResult::Drawn;
    }

    if (boundSoftware_) {
        if (wicBitmap_ && hwnd_ && width_ > 0 && height_ > 0) {
            const RECT fullRect{ 0L, 0L, static_cast<LONG>(width_), static_cast<LONG>(height_) };
            const RECT* blitRects = (isPartial && !partialPresentPx_.empty()) ? partialPresentPx_.data() : &fullRect;
            const size_t blitCount = (isPartial && !partialPresentPx_.empty()) ? partialPresentPx_.size() : 1u;
            if (HDC hdc = GetDC(hwnd_)) {
                for (size_t i = 0; i < blitCount; ++i) {
                    const LONG dstX = blitRects[i].left;
                    const LONG dstY = blitRects[i].top;
                    const LONG copyW = blitRects[i].right - blitRects[i].left;
                    const LONG copyH = blitRects[i].bottom - blitRects[i].top;
                    if (copyW <= 0 || copyH <= 0) continue;
                    ComPtr<IWICBitmapLock> lock;
                    WICRect rect{ 0, static_cast<INT>(dstY), static_cast<INT>(width_), static_cast<INT>(copyH) };
                    if (SUCCEEDED(wicBitmap_->Lock(&rect, WICBitmapLockRead, &lock))) {
                        UINT bufSize = 0;
                        UINT stride = 0;
                        BYTE* ptr = nullptr;
                        if (SUCCEEDED(lock->GetStride(&stride)) && SUCCEEDED(lock->GetDataPointer(&bufSize, &ptr)) && ptr &&
                            stride >= width_ * 4u && (stride % 4u) == 0u) {
                            BITMAPINFO bmi{};
                            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bmi.bmiHeader.biWidth = static_cast<LONG>(stride / 4u);
                            bmi.bmiHeader.biHeight = -copyH;
                            bmi.bmiHeader.biPlanes = 1;
                            bmi.bmiHeader.biBitCount = 32;
                            bmi.bmiHeader.biCompression = BI_RGB;
                            SetDIBitsToDevice(hdc, dstX, dstY, static_cast<DWORD>(copyW), static_cast<DWORD>(copyH),
                                              dstX, 0, 0, static_cast<UINT>(copyH), ptr, &bmi, DIB_RGB_COLORS);
                        }
                    }
                }
                ReleaseDC(hwnd_, hdc);
            }
        }
        firstPresentPending_ = false;
        return PresentResult::Drawn;
    }

    // 空闲/动画帧同步间隔 1：阻塞到垂直同步，无撕裂也不忙等（03 §7）。
    // 局部重绘帧使用 Present1 提交多个互不重叠脏矩形，大幅降低合成器带宽与 GPU 开销。
    HRESULT present = S_OK;
    if (isPartial && !partialPresentPx_.empty()) {
        DXGI_PRESENT_PARAMETERS params{};
        params.DirtyRectsCount = static_cast<UINT>(partialPresentPx_.size());
        params.pDirtyRects = partialPresentPx_.data();
        present = swapChain_->Present1(vsync ? 1u : 0u, 0, &params);
    } else {
        present = swapChain_->Present(vsync ? 1u : 0u, 0);
    }
    if (dcompBound_ && (dcompCommitPending_ || present == DXGI_STATUS_OCCLUDED)) {
        dcompCommitPending_ = false;
        if (renderer_.dcompDevice()) renderer_.dcompDevice()->Commit();
    }
    if (present == DXGI_STATUS_OCCLUDED) {
        // Composition 交换链未直接绑定 HWND，首次提交或 DWM 合成间隙可能返回 OCCLUDED；
        // 已合并完成 DComp Commit，直接按已绘制返回以避免误入 DXGI_PRESENT_TEST 死锁
        if (dcompBound_) {
            firstPresentPending_ = false;
            return PresentResult::Drawn;
        }
        invalidateBufferState(false);
        return PresentResult::Occluded;
    }
    if (isDeviceLostHr(present)) {
        renderer_.markDeviceLost();
        invalidateBufferState(true);
        return PresentResult::DeviceLost;
    }
    if (FAILED(present)) {
        el::logMessage(el::LogLevel::Error, "gfx  ", "Present failed | code=2003 hr=0x%08lX",
                       static_cast<unsigned long>(present));
        invalidateBufferState(false);
    } else {
        firstPresentPending_ = false;
    }
    return PresentResult::Drawn;
}

PresentResult SurfaceD2D::checkOccluded() {
    if (boundSoftware_ || dcompBound_ || !swapChain_) return PresentResult::Drawn;
    const HRESULT hr = swapChain_->Present(0u, DXGI_PRESENT_TEST);
    if (hr == DXGI_STATUS_OCCLUDED) return PresentResult::Occluded;
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
        hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR) {
        renderer_.markDeviceLost();
        return PresentResult::DeviceLost;
    }
    return PresentResult::Drawn;
}

void SurfaceD2D::setGrayscaleText(bool grayscale) {
    if (grayscale == grayscale_) return;
    grayscale_ = grayscale;
    // 原地切换文本抗锯齿模式：保留画刷/几何/图标缓存及 DComp 挖洞状态，避免切明暗主题丢失 WebView2 合成通道
    if (canvas_) {
        setCanvasGrayscaleTextD2D(canvas_, grayscale_);
    } else if (rt_) {
        canvas_ = createCanvasD2D(rt_.Get(), dpi_, grayscale_);
        if (canvas_ && topmostPremultiplied_) setCanvasCompositionPunchD2D(canvas_, true);
    }
}

void SurfaceD2D::trim(bool aggressive) {
    // 仅在窗口真正处于最小化状态时将超配交换链收缩回客户区像素尺寸，避免可见态下调用 trim 清空前台缓冲
    if (aggressive && dcompBound_ && swapChain_ && hwnd_ && IsIconic(hwnd_) && width_ > 0 && height_ > 0 &&
        (allocWidth_ > width_ || allocHeight_ > height_)) {
        releaseTarget();
        if (SUCCEEDED(swapChain_->ResizeBuffers(kBufferCount, width_, height_, DXGI_FORMAT_UNKNOWN, 0))) {
            allocWidth_ = width_;
            allocHeight_ = height_;
            invalidateBufferState(true);
            dcompCommitPending_ = true;
        }
    }
    if (shaper_) {
        // 温裁剪保留当前屏热布局，最小化激进裁剪清空冷布局，防止跨会话无限堆积 IDWriteTextLayout
        shaper_->trimCache(aggressive ? 0u : 256u, aggressive ? 0u : 256ull * 1024ull);
    }
    renderer_.trim(aggressive);
}

bool SurfaceD2D::saveSnapshotPng(std::string_view utf8Path) {
    if (!wicBitmap_ || utf8Path.empty()) return false;
    IWICImagingFactory* wic = renderer_.wicFactory();
    if (!wic) return false;
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Path.data(), static_cast<int>(utf8Path.size()), nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring wpath(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8Path.data(), static_cast<int>(utf8Path.size()), wpath.data(), wlen);

    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE))) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return false;
    if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(width_, height_))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    if (FAILED(frame->WriteSource(wicBitmap_.Get(), nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    return SUCCEEDED(encoder->Commit());
}

}  // namespace

}  // namespace el::detail

el::Renderer* el::createD2DRenderer() {
    return new el::detail::RendererD2D(false);
}

el::Renderer* el::createD2DSoftwareRenderer() {
    return new el::detail::RendererD2D(true);
}

el::Renderer* el::createDefaultRenderer() {
    return createD2DRenderer();
}
