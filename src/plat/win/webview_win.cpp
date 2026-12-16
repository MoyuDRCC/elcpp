// Windows 原生 WebView2 宿主实现：接入 Edge WebView2 COM 视图（静态链接 WebView2LoaderStatic.lib），
// 支持共享环境池、独立子 HWND 滚动裁剪与显隐同步、父窗移动通知、透明背景、JS 双向通信、虚拟域名映射与 Airspace 快照。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dcomp.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uiautomationcore.h>
#include <wincodec.h>

#if defined(EL_HAVE_WEBVIEW2_SDK)
#include <WebView2.h>
#endif

#include "el/core/input.h"
#include "el/gfx/renderer.h"
#include "el/plat/platform.h"
#include "el/plat/webview.h"
#include "a11y_win.h"
#include "plat_win_internal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el {
namespace {

constexpr UINT kPwRenderFullContent = 0x00000002u;

bool probeWebView2Version(std::wstring* outVersion) {
    if (outVersion) outVersion->clear();
#if defined(EL_HAVE_WEBVIEW2_SDK)
    LPWSTR ver = nullptr;
    if (SUCCEEDED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &ver)) && ver) {
        if (outVersion) *outVersion = ver;
        CoTaskMemFree(ver);
        return true;
    }
#endif
    static constexpr const wchar_t* kKeys[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
    };
    for (const wchar_t* sub : kKeys) {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, sub, 0, KEY_READ, &hk) == ERROR_SUCCESS ||
            RegOpenKeyExW(HKEY_CURRENT_USER, sub, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
            wchar_t buf[128]{};
            DWORD cb = sizeof(buf);
            if (RegQueryValueExW(hk, L"pv", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS) {
                if (outVersion) *outVersion = buf;
            }
            RegCloseKey(hk);
            if (outVersion && !outVersion->empty()) return true;
        }
    }
    return false;
}

#if defined(EL_HAVE_WEBVIEW2_SDK)

constexpr wchar_t kWebViewChildClass[] = L"ElcppWebView2Host";

// 规范化用户输入的导航地址：缺省协议自动补全，保留 about:/file:/data:/http(s)://
std::wstring normalizeNavigationUrl(const std::wstring& raw) {
    size_t start = 0;
    while (start < raw.size() && std::iswspace(raw[start])) ++start;
    size_t end = raw.size();
    while (end > start && std::iswspace(raw[end - 1])) --end;
    std::wstring s = raw.substr(start, end - start);
    if (s.empty()) return s;

    std::wstring lower = s;
    for (wchar_t& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));
    if (lower.find(L"://") != std::wstring::npos || lower.rfind(L"about:", 0) == 0 ||
        lower.rfind(L"file:", 0) == 0 || lower.rfind(L"data:", 0) == 0 || lower.rfind(L"javascript:", 0) == 0) {
        return s;
    }
    if (lower.rfind(L"localhost", 0) == 0 || lower.rfind(L"127.0.0.1", 0) == 0 || lower.rfind(L"[::1]", 0) == 0) {
        return L"http://" + s;
    }
    return L"https://" + s;
}

std::wstring webErrorText(COREWEBVIEW2_WEB_ERROR_STATUS status) {
    switch (status) {
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_COMMON_NAME_IS_INCORRECT:
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_EXPIRED:
        case COREWEBVIEW2_WEB_ERROR_STATUS_CLIENT_CERTIFICATE_CONTAINS_ERRORS:
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED:
        case COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_IS_INVALID:
            return L"SSL 证书校验失败";
        case COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE:
            return L"目标服务器不可达";
        case COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT:
            return L"页面加载超时";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED:
        case COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_RESET:
        case COREWEBVIEW2_WEB_ERROR_STATUS_DISCONNECTED:
            return L"网络连接中断";
        case COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT:
            return L"无法连接到服务器";
        case COREWEBVIEW2_WEB_ERROR_STATUS_HOST_NAME_NOT_RESOLVED:
            return L"域名解析失败";
        case COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED:
            return L"导航已取消";
        case COREWEBVIEW2_WEB_ERROR_STATUS_REDIRECT_FAILED:
            return L"重定向失败";
        default:
            return L"页面加载失败 (错误码 " + std::to_wstring(static_cast<int>(status)) + L")";
    }
}

// 按当前可执行文件名隔离默认用户数据目录，避免多个 elcpp 应用共用同一 WebView2 Profile 冲突
std::wstring defaultWebViewUserDataDir() {
    PWSTR appData = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData)) && appData) {
        base = appData;
        CoTaskMemFree(appData);
    } else {
        wchar_t buf[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, buf);
        if (n > 0) base.assign(buf, n);
    }
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base.push_back(L'\\');

    wchar_t exePath[MAX_PATH]{};
    std::wstring appName = L"App";
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::wstring full(exePath, len);
        const size_t slash = full.find_last_of(L"\\/");
        std::wstring file = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
        const size_t dot = file.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) file.resize(dot);
        if (!file.empty()) appName = std::move(file);
    }
    return base + L"elcpp\\WebView2\\" + appName;
}

// 将 CapturePreview 输出的 PNG 内存流经 WIC 解码为未预乘 RGBA8888
bool decodePngStreamToSnapshot(IStream* stream, WebViewSnapshot* out) {
    if (!stream || !out) return false;
    LARGE_INTEGER zero{};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) return false;

    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    bool ok = false;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    if (SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        decoder && SUCCEEDED(decoder->GetFrame(0, &frame)) && frame &&
        SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
        UINT w = 0, h = 0;
        if (SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0 &&
            SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                       nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            out->width = static_cast<int>(w);
            out->height = static_cast<int>(h);
            out->rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
            ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4u, static_cast<UINT>(out->rgba.size()), out->rgba.data()));
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    wic->Release();
    return ok && out->valid();
}

// 轻量零依赖 COM 回调包装（兼容 /GR- 禁 RTTI，自动萃取单/双参 Invoke 签名）
template <typename Sig>
struct ComInvokeTraits;

template <typename C, typename A1>
struct ComInvokeTraits<HRESULT (STDMETHODCALLTYPE C::*)(A1)> {
    using Arg1 = A1;
};

template <typename C, typename A1, typename A2>
struct ComInvokeTraits<HRESULT (STDMETHODCALLTYPE C::*)(A1, A2)> {
    using Arg1 = A1;
    using Arg2 = A2;
};

template <typename Iface, typename Fn>
class SingleArgComHandler final : public Iface {
public:
    using Traits = ComInvokeTraits<decltype(&Iface::Invoke)>;

    explicit SingleArgComHandler(Fn fn) : fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(Iface)) {
            *ppv = static_cast<Iface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(typename Traits::Arg1 a1) override { return fn_(a1); }

private:
    std::atomic<ULONG> ref_{ 1 };
    Fn fn_;
};

template <typename Iface, typename Fn>
Iface* makeSingleArgComHandler(Fn&& fn) {
    return new SingleArgComHandler<Iface, std::decay_t<Fn>>(std::forward<Fn>(fn));
}

template <typename Iface, typename Fn>
class ComHandler final : public Iface {
public:
    using Traits = ComInvokeTraits<decltype(&Iface::Invoke)>;

    explicit ComHandler(Fn fn) : fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ref_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = ref_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(Iface)) {
            *ppv = static_cast<Iface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(typename Traits::Arg1 a1, typename Traits::Arg2 a2) override {
        return fn_(a1, a2);
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    Fn fn_;
};

template <typename Iface, typename Fn>
Iface* makeComHandler(Fn&& fn) {
    return new ComHandler<Iface, std::decay_t<Fn>>(std::forward<Fn>(fn));
}

// 按 userDataDir 进程内复用 ICoreWebView2Environment，失败不永久锁死，支持后续重试
struct SharedEnvEntry {
    ICoreWebView2Environment* env = nullptr;
    bool creating = false;
    std::vector<std::function<void(HRESULT, ICoreWebView2Environment*)>> waiters;
};

std::unordered_map<std::wstring, SharedEnvEntry>& sharedEnvPool() {
    static std::unordered_map<std::wstring, SharedEnvEntry> pool;
    return pool;
}

void acquireSharedEnvironment(const std::wstring& userDataDir,
                              std::function<void(HRESULT, ICoreWebView2Environment*)> onReady) {
    auto& entry = sharedEnvPool()[userDataDir];
    if (entry.env) {
        onReady(S_OK, entry.env);
        return;
    }
    entry.waiters.push_back(std::move(onReady));
    if (entry.creating) return;
    entry.creating = true;

    auto* handler = makeComHandler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [userDataDir](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
            auto& e = sharedEnvPool()[userDataDir];
            e.creating = false;
            if (SUCCEEDED(hr) && env) {
                env->AddRef();
                e.env = env;
            }
            auto waiters = std::move(e.waiters);
            e.waiters.clear();
            for (auto& fn : waiters) {
                if (fn) fn(hr, e.env);
            }
            return S_OK;
        });

    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, userDataDir.c_str(), nullptr, handler);
    handler->Release();
    if (FAILED(hr)) {
        auto& e = sharedEnvPool()[userDataDir];
        e.creating = false;
        auto waiters = std::move(e.waiters);
        e.waiters.clear();
        for (auto& fn : waiters) {
            if (fn) fn(hr, nullptr);
        }
    }
}

struct AliveToken {
    bool alive = true;
};

// 封装 WebView2 NewWindowRequested 事件的延迟完成（Deferral）与目标 ICoreWebView2 绑定
class WinNewWindowRequestImpl final : public WebViewNewWindowRequest::Impl,
                                      public std::enable_shared_from_this<WinNewWindowRequestImpl> {
public:
    WinNewWindowRequestImpl(ICoreWebView2NewWindowRequestedEventArgs* args,
                            ICoreWebView2Deferral* deferral,
                            std::wstring url,
                            std::wstring userDataDir,
                            bool userInitiated)
        : args_(args),
          deferral_(deferral),
          url_(std::move(url)),
          userDataDir_(std::move(userDataDir)),
          userInitiated_(userInitiated) {
        if (args_) args_->AddRef();
        if (deferral_) deferral_->AddRef();
    }

    ~WinNewWindowRequestImpl() override {
        resolved_ = true;
        completeWith(nullptr);
    }

    const std::wstring& url() const override { return url_; }
    const std::wstring& userDataDir() const override { return userDataDir_; }
    bool isUserInitiated() const override { return userInitiated_; }

    bool accept(WebViewHost* targetHost) override {
        if (resolved_ || !targetHost || !args_ || !deferral_) return false;
        resolved_ = true;
        auto self = shared_from_this();
        targetHost->whenNativeHandleReady([self](void* rawWebView) {
            self->completeWith(static_cast<ICoreWebView2*>(rawWebView));
        });
        return true;
    }

    void reject() override {
        if (resolved_) return;
        resolved_ = true;
        completeWith(nullptr);
    }

private:
    void completeWith(ICoreWebView2* targetWebView) {
        if (completed_) return;
        completed_ = true;
        if (args_) {
            if (targetWebView) {
                args_->put_NewWindow(targetWebView);
            }
            args_->put_Handled(TRUE);
            args_->Release();
            args_ = nullptr;
        }
        if (deferral_) {
            deferral_->Complete();
            deferral_->Release();
            deferral_ = nullptr;
        }
    }

    ICoreWebView2NewWindowRequestedEventArgs* args_ = nullptr;
    ICoreWebView2Deferral* deferral_ = nullptr;
    std::wstring url_;
    std::wstring userDataDir_;
    bool userInitiated_ = false;
    bool resolved_ = false;
    bool completed_ = false;
};

class WinWebViewHost;

LRESULT CALLBACK webViewChildWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

void ensureChildWindowClass() {
    static const bool registered = [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &webViewChildWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWebViewChildClass;
        return RegisterClassExW(&wc) != 0;
    }();
    (void)registered;
}

class WinWebViewHost final : public WebViewHost {
public:
    WinWebViewHost(Window* parent, const WebViewConfig& cfg, WebViewCallbacks cb)
        : parent_(parent), cfg_(cfg), cb_(std::move(cb)), alive_(std::make_shared<AliveToken>()),
          devToolsEnabled_(cfg.devTools), zoomFactor_(std::clamp(cfg.zoomFactor, 0.25, 5.0)) {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        comOwned_ = (coHr == S_OK || coHr == S_FALSE);

        const bool hasRuntime = probeWebView2Version(&runtimeVersion_);
        if (!hasRuntime) {
            backendName_ = L"WebView2 (Unavailable)";
            statusMsg_ = L"未检测到 Edge WebView2 Runtime";
            failInit(statusMsg_);
            return;
        }
        backendName_ = L"Edge WebView2 " + runtimeVersion_;
        statusMsg_ = L"正在初始化 Edge WebView2…";

        HWND parentHwnd = parent_ ? static_cast<HWND>(parent_->nativeHandle()) : nullptr;
        if (!parentHwnd || !IsWindow(parentHwnd)) {
            statusMsg_ = L"父窗口句柄无效";
            failInit(statusMsg_);
            return;
        }
        parentHwnd_ = parentHwnd;

        // 硬件 D2D 支持底层 DComp 合成槽时优先走无 Airspace Composition 路径；否则回退子 HWND 路径
        if (cfg_.preferComposition && cfg_.surface && cfg_.surface->supportsCompositionUnderlay()) {
            void* rawDev = nullptr;
            if (void* slot = cfg_.surface->acquireCompositionUnderlay(&rawDev)) {
                slotVisual_ = static_cast<IDCompositionVisual*>(slot);
                dcompDevice_ = static_cast<IDCompositionDevice*>(rawDev);
                compositionMode_ = true;
            }
        }

        if (!compositionMode_) {
            // 确保父窗口开启 WS_CLIPCHILDREN，避免 D2D/SwapChain 重绘覆盖 WebView2 子窗口
            const LONG_PTR style = GetWindowLongPtrW(parentHwnd, GWL_STYLE);
            if ((style & WS_CLIPCHILDREN) == 0) {
                SetWindowLongPtrW(parentHwnd, GWL_STYLE, style | WS_CLIPCHILDREN);
                SetWindowPos(parentHwnd, nullptr, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }

            ensureChildWindowClass();
            childHwnd_ = CreateWindowExW(
                0, kWebViewChildClass, L"",
                WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                0, 0, 1, 1, parentHwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!childHwnd_) {
                statusMsg_ = L"创建 WebView2 宿主子窗口失败";
                failInit(statusMsg_);
                return;
            }
            SetWindowLongPtrW(childHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        }

        const std::wstring ud = cfg_.userDataDir.empty() ? defaultWebViewUserDataDir() : cfg_.userDataDir;
        std::weak_ptr<AliveToken> weakAlive = alive_;
        acquireSharedEnvironment(ud, [this, weakAlive](HRESULT hr, ICoreWebView2Environment* env) {
            auto guard = weakAlive.lock();
            if (!guard || !guard->alive) return;
            if (FAILED(hr) || !env || !parentHwnd_ || !IsWindow(parentHwnd_)) {
                statusMsg_ = L"Edge WebView2 环境初始化失败";
                failInit(statusMsg_);
                requestParentFrame();
                return;
            }
            if (compositionMode_) {
                ICoreWebView2Environment3* env3 = nullptr;
                if (SUCCEEDED(env->QueryInterface(__uuidof(ICoreWebView2Environment3),
                                                  reinterpret_cast<void**>(&env3))) && env3) {
                    auto* compHandler =
                        makeComHandler<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
                            [this, weakAlive](HRESULT chr, ICoreWebView2CompositionController* comp) -> HRESULT {
                                auto g = weakAlive.lock();
                                if (!g || !g->alive) {
                                    if (comp) {
                                        ICoreWebView2Controller* c = nullptr;
                                        if (SUCCEEDED(comp->QueryInterface(__uuidof(ICoreWebView2Controller),
                                                                           reinterpret_cast<void**>(&c))) && c) {
                                            c->Close();
                                            c->Release();
                                        }
                                    }
                                    return S_OK;
                                }
                                onCompositionControllerCreated(chr, comp);
                                return S_OK;
                            });
                    const HRESULT createHr = env3->CreateCoreWebView2CompositionController(parentHwnd_, compHandler);
                    compHandler->Release();
                    env3->Release();
                    if (SUCCEEDED(createHr)) return;
                }
                // 合成控制器创建失败时安全回退至子 HWND 模式
                releaseCompositionResources();
                compositionMode_ = false;
                ensureChildWindowClass();
                childHwnd_ = CreateWindowExW(
                    0, kWebViewChildClass, L"",
                    WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                    0, 0, 1, 1, parentHwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (!childHwnd_) {
                    statusMsg_ = L"创建 WebView2 宿主子窗口失败";
                    failInit(statusMsg_);
                    requestParentFrame();
                    return;
                }
                SetWindowLongPtrW(childHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            }

            auto* ctrlHandler = makeComHandler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [this, weakAlive](HRESULT chr, ICoreWebView2Controller* controller) -> HRESULT {
                    auto g = weakAlive.lock();
                    if (!g || !g->alive) {
                        if (controller) controller->Close();
                        return S_OK;
                    }
                    onControllerCreated(chr, controller);
                    return S_OK;
                });
            const HRESULT createHr = env->CreateCoreWebView2Controller(childHwnd_, ctrlHandler);
            ctrlHandler->Release();
            if (FAILED(createHr)) {
                statusMsg_ = L"创建 WebView2 控制器失败";
                failInit(statusMsg_);
                requestParentFrame();
            }
        });
    }

    ~WinWebViewHost() override {
        teardownHost(true);
        if (comOwned_) {
            CoUninitialize();
            comOwned_ = false;
        }
    }

    // 父窗口提前销毁触发 WM_DESTROY 时立即释放 COM 控制器，避免滞后析构访问已销毁句柄
    void onChildHwndDestroyed() {
        parent_ = nullptr;
        teardownHost(false);
    }

    void notifyParentMoved() {
        if (alive_ && alive_->alive && controller_) {
            controller_->NotifyParentWindowPositionChanged();
        }
    }

    bool available() const override { return available_; }
    bool isCompositionMode() const override { return compositionMode_ && compController_ != nullptr; }
    void setCornerRadius(float radiusDip) override {
        const float r = std::max(0.f, radiusDip);
        if (std::fabs(r - cornerRadiusDip_) > 0.05f) {
            cornerRadiusDip_ = r;
            if (compositionMode_) applyBoundsAndVisibility();
        }
    }

    void setDefaultBackgroundColor(Color color) override {
        if (hasDefaultBgColor_ && defaultBgColor_.argb == color.argb) return;
        hasDefaultBgColor_ = true;
        defaultBgColor_ = color;
        applyDefaultBackgroundColor();
    }

    void setVirtualViewport(const WebViewVirtualViewport& vp) override {
        if (virtualViewport_ == vp) return;
        virtualViewport_ = vp;
        stageLayoutDirty_ = true;
        // 活跃 DComp 模式下延后至帧末 syncAtFrameEnd 与 UI punchHole 同帧提交，消除错位闪屏；
        // 离屏隐藏态立即刷新逻辑尺寸，保证后台抓取与自动化脚本即时拿到目标视口
        if (!compositionMode_ || !visible_ || !hwndShown_) {
            applyBoundsAndVisibility();
        }
        requestParentFrame();
    }

    WebViewVirtualViewport virtualViewport() const override { return virtualViewport_; }

    void setStageOverride(const WebViewStageLayout* stage) override {
        if (!stage) {
            if (!hasStageOverride_) return;
            hasStageOverride_ = false;
            stageOverride_ = {};
            stageLayoutDirty_ = true;
            return;
        }
        if (hasStageOverride_ &&
            std::fabs(stageOverride_.stageDip.x - stage->stageDip.x) < 0.05f &&
            std::fabs(stageOverride_.stageDip.y - stage->stageDip.y) < 0.05f &&
            std::fabs(stageOverride_.stageDip.w - stage->stageDip.w) < 0.05f &&
            std::fabs(stageOverride_.stageDip.h - stage->stageDip.h) < 0.05f &&
            std::fabs(stageOverride_.displayScale - stage->displayScale) < 1e-4f &&
            stageOverride_.emulated == stage->emulated) {
            return;
        }
        hasStageOverride_ = true;
        stageOverride_ = *stage;
        stageLayoutDirty_ = true;
    }

    bool forwardPointerEvent(const InputEvent& ev, const Rect& dipBounds, float dpiScale) override {
        if (!compositionMode_ || !compController_ || !available_) return false;
        const float scale = std::max(1.f, dpiScale);
        const WebViewStageLayout st =
            hasStageOverride_ ? stageOverride_ : computeWebViewStageLayout(dipBounds, virtualViewport_);
        const bool inStage = !st.emulated || st.stageDip.contains(ev.pos);
        COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS keys = COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE;
        if (ev.shift) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_SHIFT);
        if (ev.ctrl) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_CONTROL);
        bool lDown = (GetKeyState(VK_LBUTTON) < 0);
        bool rDown = (GetKeyState(VK_RBUTTON) < 0);
        bool mDown = (GetKeyState(VK_MBUTTON) < 0);
        if (ev.type == InputType::PointerDown) {
            if (ev.button == 0) lDown = true;
            else if (ev.button == 1) rDown = true;
            else if (ev.button == 2) mDown = true;
        } else if (ev.type == InputType::PointerUp) {
            if (ev.button == 0) lDown = false;
            else if (ev.button == 1) rDown = false;
            else if (ev.button == 2) mDown = false;
        }
        const bool anyBtn = lDown || rDown || mDown;
        if (lDown) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_LEFT_BUTTON);
        if (rDown) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_RIGHT_BUTTON);
        if (mDown) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_MIDDLE_BUTTON);

        bool emitLeaveAfterUp = false;
        if (ev.type == InputType::PointerDown) {
            if (!inStage) return false;
            stagePointerCaptured_ = true;
            pointerInStage_ = true;
        } else if (ev.type == InputType::PointerUp) {
            if (!inStage && !stagePointerCaptured_) return false;
            if (!anyBtn) {
                stagePointerCaptured_ = false;
                if (!inStage) {
                    emitLeaveAfterUp = true;
                    if (pointerInStage_) {
                        pointerInStage_ = false;
                        if (parent_) parent_->setCursor(CursorShape::Arrow);
                    }
                }
            }
        } else if (ev.type == InputType::PointerMove) {
            if (!inStage && !stagePointerCaptured_) {
                if (pointerInStage_) {
                    pointerInStage_ = false;
                    if (parent_) parent_->setCursor(CursorShape::Arrow);
                    return SUCCEEDED(compController_->SendMouseInput(
                        COREWEBVIEW2_MOUSE_EVENT_KIND_LEAVE, keys, 0, POINT{ 0, 0 }));
                }
                return false;
            }
            if (inStage) pointerInStage_ = true;
        } else if (ev.type == InputType::PointerLeave) {
            // 舞台内拖拽超出控件边界时保持捕获，确保后续 PointerUp 仍送达 WebView2 而不粘滞按键
            if (stagePointerCaptured_ && anyBtn) return false;
            pointerInStage_ = false;
            stagePointerCaptured_ = false;
        }

        // WebView2 SendMouseInput 接收相对虚拟视口左上角的逻辑物理像素坐标（按 GPU 缩放系数反算）
        const float invDisplay = (st.displayScale > 1e-4f) ? (1.f / st.displayScale) : 1.f;
        POINT pt{
            static_cast<LONG>(std::lround((ev.pos.x - st.stageDip.x) * invDisplay * scale)),
            static_cast<LONG>(std::lround((ev.pos.y - st.stageDip.y) * invDisplay * scale)),
        };

        COREWEBVIEW2_MOUSE_EVENT_KIND kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE;
        switch (ev.type) {
            case InputType::PointerMove:
                kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE;
                break;
            case InputType::PointerLeave:
                kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEAVE;
                pt = POINT{ 0, 0 };
                break;
            case InputType::PointerDown:
                if (ev.button == 1) kind = COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_DOWN;
                else if (ev.button == 2) kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_DOWN;
                else kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_DOWN;
                break;
            case InputType::PointerUp:
                if (ev.button == 1) kind = COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_UP;
                else if (ev.button == 2) kind = COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_UP;
                else kind = COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_UP;
                break;
            default:
                return false;
        }
        const bool ok = SUCCEEDED(compController_->SendMouseInput(kind, keys, 0, pt));
        if (emitLeaveAfterUp) {
            compController_->SendMouseInput(COREWEBVIEW2_MOUSE_EVENT_KIND_LEAVE, keys, 0, POINT{ 0, 0 });
        }
        return ok;
    }

    bool forwardWheelEvent(const InputEvent& ev, const Rect& dipBounds, float dpiScale) override {
        if (!compositionMode_ || !compController_ || !available_) return false;
        const float scale = std::max(1.f, dpiScale);
        const WebViewStageLayout st =
            hasStageOverride_ ? stageOverride_ : computeWebViewStageLayout(dipBounds, virtualViewport_);
        if (st.emulated && !st.stageDip.contains(ev.pos)) return false;
        const float invDisplay = (st.displayScale > 1e-4f) ? (1.f / st.displayScale) : 1.f;
        POINT pt{
            static_cast<LONG>(std::lround((ev.pos.x - st.stageDip.x) * invDisplay * scale)),
            static_cast<LONG>(std::lround((ev.pos.y - st.stageDip.y) * invDisplay * scale)),
        };
        COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS keys = COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE;
        if (ev.shift) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_SHIFT);
        if (ev.ctrl) keys = static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(keys | COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_CONTROL);
        bool sent = false;
        if (std::fabs(ev.wheel) > 1e-4f) {
            // elcpp wheel 与 Win32 WHEEL_DELTA 同号（上正下负），按每行 40 刻度换算为 120 倍数增量
            const int delta = static_cast<int>(std::lround(ev.wheel * 40.f));
            sent = SUCCEEDED(compController_->SendMouseInput(
                       COREWEBVIEW2_MOUSE_EVENT_KIND_WHEEL, keys, static_cast<UINT32>(delta), pt)) || sent;
        }
        if (std::fabs(ev.wheelX) > 1e-4f) {
            const int deltaX = static_cast<int>(std::lround(ev.wheelX * 40.f));
            sent = SUCCEEDED(compController_->SendMouseInput(
                       COREWEBVIEW2_MOUSE_EVENT_KIND_HORIZONTAL_WHEEL, keys, static_cast<UINT32>(deltaX), pt)) || sent;
        }
        return sent;
    }

    void setFocusFromHost(bool focus, bool reverse = false, bool programmatic = false) override {
        if (!controller_ || !available_) return;
        if (focus) {
            const COREWEBVIEW2_MOVE_FOCUS_REASON reason =
                programmatic ? COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC
                             : (reverse ? COREWEBVIEW2_MOVE_FOCUS_REASON_PREVIOUS
                                        : COREWEBVIEW2_MOVE_FOCUS_REASON_NEXT);
            controller_->MoveFocus(reason);
        }
    }
    std::wstring backendName() const override { return backendName_; }
    std::wstring statusMessage() const override { return statusMsg_; }
    bool canGoBack() const override { return canGoBack_; }
    bool canGoForward() const override { return canGoForward_; }
    bool isLoading() const override { return loading_; }
    double zoomFactor() const override { return zoomFactor_; }

    void setBounds(const Rect& dipRect, const Rect& clipDipRect, float dpiScale) override {
        const float nextDpi = std::max(1.f, dpiScale);
        if (!stageLayoutDirty_ &&
            bounds_.x == dipRect.x && bounds_.y == dipRect.y && bounds_.w == dipRect.w && bounds_.h == dipRect.h &&
            clip_.x == clipDipRect.x && clip_.y == clipDipRect.y && clip_.w == clipDipRect.w && clip_.h == clipDipRect.h &&
            std::fabs(dpi_ - nextDpi) < 1e-4f) {
            return;
        }
        stageLayoutDirty_ = false;
        bounds_ = dipRect;
        clip_ = clipDipRect;
        dpi_ = nextDpi;
        applyBoundsAndVisibility();
    }

    void setVisible(bool visible) override {
        if (visible_ == visible) return;
        visible_ = visible;
        if (!visible_) {
            pointerInStage_ = false;
            stagePointerCaptured_ = false;
        }
        applyBoundsAndVisibility();
    }

    void setCallbacks(WebViewCallbacks callbacks) override { cb_ = std::move(callbacks); }

    void whenNativeHandleReady(std::function<void(void* nativeHandle)> onReady) override {
        if (!onReady) return;
        if (webview_) {
            onReady(static_cast<void*>(webview_));
            return;
        }
        if (initFailed_ || !alive_ || !alive_->alive) {
            onReady(nullptr);
            return;
        }
        nativeReadyWaiters_.push_back(std::move(onReady));
    }

    void navigate(const std::wstring& url) override {
        const std::wstring normalized = normalizeNavigationUrl(url);
        if (normalized.empty()) return;
        pendingUrl_ = normalized;
        pendingHtml_.clear();
        if (webview_) {
            if (activeNavigationId_) supersededNavId_ = activeNavigationId_;
            const HRESULT hr = webview_->Navigate(normalized.c_str());
            if (FAILED(hr)) {
                supersededNavId_.reset();
                if (cb_.onNavigationFailed) cb_.onNavigationFailed(normalized, static_cast<int>(hr), L"无效的导航地址");
                if (cb_.onNavigationCompleted) {
                    cb_.onNavigationCompleted(normalized, false, static_cast<int>(hr), L"无效的导航地址");
                }
            }
        } else if (initFailed_) {
            if (cb_.onNavigationFailed) cb_.onNavigationFailed(normalized, -1, statusMsg_);
            if (cb_.onNavigationCompleted) cb_.onNavigationCompleted(normalized, false, -1, statusMsg_);
        }
    }

    void setHtml(const std::wstring& html) override {
        pendingHtml_ = html;
        pendingUrl_.clear();
        if (webview_) {
            if (activeNavigationId_) supersededNavId_ = activeNavigationId_;
            webview_->NavigateToString(html.c_str());
        }
    }

    void goBack() override {
        if (webview_ && canGoBack_) {
            if (activeNavigationId_) supersededNavId_ = activeNavigationId_;
            webview_->GoBack();
        }
    }

    void goForward() override {
        if (webview_ && canGoForward_) {
            if (activeNavigationId_) supersededNavId_ = activeNavigationId_;
            webview_->GoForward();
        }
    }

    void reload() override {
        if (webview_) {
            if (activeNavigationId_) supersededNavId_ = activeNavigationId_;
            const HRESULT hr = webview_->Reload();
            if (FAILED(hr)) {
                supersededNavId_.reset();
                if (cb_.onNavigationCompleted) {
                    cb_.onNavigationCompleted(pendingUrl_, false, static_cast<int>(hr), L"刷新页面失败");
                }
            }
        } else if (!pendingUrl_.empty()) {
            navigate(pendingUrl_);
        }
    }

    void stop() override {
        if (webview_) webview_->Stop();
    }

    void evalJs(const std::wstring& script,
                std::function<void(const std::wstring& jsonResult)> onResult) override {
        if (script.empty()) {
            if (onResult) onResult(L"null");
            return;
        }
        if (initFailed_) {
            if (onResult) onResult(L"null");
            return;
        }
        if (!webview_) {
            pendingScripts_.emplace_back(script, std::move(onResult));
            return;
        }
        if (!onResult) {
            webview_->ExecuteScript(script.c_str(), nullptr);
            return;
        }
        const uint64_t opId = nextOpId_++;
        auto cbBox = std::make_shared<std::function<void(const std::wstring&)>>(std::move(onResult));
        inFlightScripts_[opId] = cbBox;
        std::weak_ptr<AliveToken> weakAlive = alive_;
        auto* handler = makeComHandler<ICoreWebView2ExecuteScriptCompletedHandler>(
            [this, weakAlive, opId, cbBox](HRESULT hr, LPCWSTR resultJson) -> HRESULT {
                auto guard = weakAlive.lock();
                if (!guard || !guard->alive) return S_OK;
                inFlightScripts_.erase(opId);
                if (auto fn = std::exchange(*cbBox, nullptr)) {
                    fn(SUCCEEDED(hr) && resultJson ? std::wstring(resultJson) : L"null");
                }
                return S_OK;
            });
        const HRESULT hr = webview_->ExecuteScript(script.c_str(), handler);
        handler->Release();
        if (FAILED(hr)) {
            inFlightScripts_.erase(opId);
            if (auto fn = std::exchange(*cbBox, nullptr)) fn(L"null");
        }
    }

    void callDevToolsProtocol(
        const std::wstring& method,
        const std::wstring& paramsJson,
        std::function<void(bool ok, const std::wstring& resultOrError)> onResult) override {
        if (method.empty()) {
            if (onResult) onResult(false, L"CDP method is empty");
            return;
        }
        if (initFailed_) {
            if (onResult) onResult(false, statusMsg_.empty() ? L"WebView2 不可用" : statusMsg_);
            return;
        }
        if (!webview_) {
            pendingCdpCalls_.push_back(PendingCdpCall{ method, paramsJson, std::move(onResult) });
            return;
        }
        const std::wstring effectiveParams = paramsJson.empty() ? L"{}" : paramsJson;
        // 截屏与键鼠输入期间保活合成器（childHwnd_ 保持 SW_HIDE 隐身不抢焦点），避免隐藏态下 Input.* 卡 5 秒丢事件
        const bool holdCompositor =
            (controller_ != nullptr) &&
            (method == L"Page.captureScreenshot" || method.starts_with(L"Input."));
        if (holdCompositor) {
            ++offscreenRenderRefs_;
            syncControllerVisibility();
        }
        const uint64_t opId = nextOpId_++;
        auto cbBox = std::make_shared<std::function<void(bool, const std::wstring&)>>(std::move(onResult));
        if (*cbBox) inFlightCdpCalls_[opId] = cbBox;
        std::weak_ptr<AliveToken> weakAlive = alive_;
        auto* handler = makeComHandler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>(
            [this, weakAlive, opId, holdCompositor, cbBox](HRESULT hr, LPCWSTR resultJson) -> HRESULT {
                auto guard = weakAlive.lock();
                if (!guard || !guard->alive) return S_OK;
                inFlightCdpCalls_.erase(opId);
                if (holdCompositor) {
                    if (offscreenRenderRefs_ > 0) --offscreenRenderRefs_;
                    syncControllerVisibility();
                }
                if (auto fn = std::exchange(*cbBox, nullptr)) {
                    if (SUCCEEDED(hr)) {
                        fn(true, resultJson ? std::wstring(resultJson) : L"{}");
                    } else {
                        const std::wstring detail =
                            (resultJson && *resultJson)
                                ? std::wstring(resultJson)
                                : (L"CDP failed (HRESULT=" + std::to_wstring(static_cast<long>(hr)) + L")");
                        fn(false, detail);
                    }
                }
                return S_OK;
            });
        const HRESULT callHr = webview_->CallDevToolsProtocolMethod(method.c_str(), effectiveParams.c_str(), handler);
        handler->Release();
        if (FAILED(callHr)) {
            inFlightCdpCalls_.erase(opId);
            if (holdCompositor) {
                if (offscreenRenderRefs_ > 0) --offscreenRenderRefs_;
                syncControllerVisibility();
            }
            if (auto fn = std::exchange(*cbBox, nullptr)) {
                fn(false, L"CallDevToolsProtocolMethod failed (HRESULT=" +
                              std::to_wstring(static_cast<long>(callHr)) + L")");
            }
        }
    }

    void postMessage(const std::wstring& jsonMessage) override {
        if (jsonMessage.empty()) return;
        if (!webview_) {
            pendingMessages_.push_back(jsonMessage);
            return;
        }
        webview_->PostWebMessageAsJson(jsonMessage.c_str());
    }

    void setDevToolsEnabled(bool enabled) override {
        if (devToolsEnabled_ == enabled) return;
        devToolsEnabled_ = enabled;
        if (!webview_) return;
        ICoreWebView2Settings* settings = nullptr;
        if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
            settings->put_AreDevToolsEnabled(enabled ? TRUE : FALSE);
            settings->Release();
        }
    }

    void openDevTools() override {
        if (webview_) webview_->OpenDevToolsWindow();
    }

    void setZoomFactor(double zoom) override {
        zoomFactor_ = std::clamp(zoom, 0.25, 5.0);
        if (controller_) controller_->put_ZoomFactor(zoomFactor_);
    }

    void setVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath) override {
        if (hostName.empty() || folderPath.empty()) return;
        if (!webview_) {
            pendingVirtualHosts_.emplace_back(hostName, folderPath);
            return;
        }
        applyVirtualHostMapping(hostName, folderPath);
    }

    bool captureSnapshot(WebViewSnapshot* out) override {
        if (!out || !available_ || !childHwnd_ || !IsWindow(childHwnd_) || !hwndShown_) return false;
        RECT rc{};
        if (!GetClientRect(childHwnd_, &rc)) return false;
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (w <= 0 || h <= 0) return false;

        HDC screenDc = GetDC(nullptr);
        if (!screenDc) return false;
        HDC memDc = CreateCompatibleDC(screenDc);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;  // 自顶向下
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            DeleteDC(memDc);
            ReleaseDC(nullptr, screenDc);
            return false;
        }

        HGDIOBJ oldBmp = SelectObject(memDc, dib);
        const BOOL printed = PrintWindow(childHwnd_, memDc, kPwRenderFullContent);
        SelectObject(memDc, oldBmp);

        bool hasNonZeroPixel = false;
        if (printed) {
            const auto* bgra = static_cast<const uint8_t*>(bits);
            const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
            out->width = w;
            out->height = h;
            out->rgba.resize(pixelCount * 4u);
            for (size_t i = 0; i < pixelCount; ++i) {
                const uint8_t b = bgra[i * 4u + 0u];
                const uint8_t g = bgra[i * 4u + 1u];
                const uint8_t r = bgra[i * 4u + 2u];
                if ((r | g | b) != 0) hasNonZeroPixel = true;
                out->rgba[i * 4u + 0u] = r;
                out->rgba[i * 4u + 1u] = g;
                out->rgba[i * 4u + 2u] = b;
                out->rgba[i * 4u + 3u] = 255u;
            }
        }

        DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        if (!printed || !hasNonZeroPixel) {
            out->rgba.clear();
            out->width = 0;
            out->height = 0;
            return false;
        }
        return true;
    }

    void requestAsyncSnapshot() override {
        if (!webview_ || snapshotInFlight_ || !cb_.onSnapshotUpdated) return;
        IStream* stream = SHCreateMemStream(nullptr, 0);
        if (!stream) return;
        snapshotInFlight_ = true;
        std::weak_ptr<AliveToken> weakAlive = alive_;
        auto* handler = makeSingleArgComHandler<ICoreWebView2CapturePreviewCompletedHandler>(
            [this, weakAlive, stream](HRESULT hr) -> HRESULT {
                auto guard = weakAlive.lock();
                if (guard && guard->alive) {
                    snapshotInFlight_ = false;
                    if (SUCCEEDED(hr) && cb_.onSnapshotUpdated) {
                        WebViewSnapshot snap;
                        if (decodePngStreamToSnapshot(stream, &snap)) {
                            cb_.onSnapshotUpdated(std::move(snap));
                        }
                    }
                }
                stream->Release();
                return S_OK;
            });
        const HRESULT hr = webview_->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream, handler);
        handler->Release();
        if (FAILED(hr)) {
            snapshotInFlight_ = false;
            stream->Release();
        }
    }

private:
    void applyVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath) {
        if (!webview_) return;
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(webview_->QueryInterface(__uuidof(ICoreWebView2_3), reinterpret_cast<void**>(&wv3))) && wv3) {
            wv3->SetVirtualHostNameToFolderMapping(hostName.c_str(), folderPath.c_str(),
                                                   COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            wv3->Release();
        }
    }

    void onCompositionControllerCreated(HRESULT hr, ICoreWebView2CompositionController* comp) {
        if (FAILED(hr) || !comp || !parentHwnd_ || !IsWindow(parentHwnd_)) {
            statusMsg_ = L"WebView2 合成控制器启动失败";
            failInit(statusMsg_);
            requestParentFrame();
            return;
        }
        compController_ = comp;
        compController_->AddRef();
        compController_->QueryInterface(__uuidof(ICoreWebView2CompositionController3),
                                        reinterpret_cast<void**>(&compController3_));
        if (slotVisual_) {
            compController_->put_RootVisualTarget(slotVisual_);
            if (dcompDevice_ && SUCCEEDED(dcompDevice_->CreateRectangleClip(&dcompClip_)) && dcompClip_) {
                // 新建 RectangleClip 默认范围为无穷大，先归零并清除脏缓存标志以防后台页签未裁剪串画
                dcompClip_->SetLeft(0.f);
                dcompClip_->SetTop(0.f);
                dcompClip_->SetRight(0.f);
                dcompClip_->SetBottom(0.f);
                slotVisual_->SetClip(dcompClip_);
            }
            dcompStateValid_ = false;
            lastDcompShown_ = false;
            if (cfg_.surface) cfg_.surface->commitCompositionUnderlay();
        }

        // 光标形态联动与 UIA 无障碍子树登记
        std::weak_ptr<AliveToken> weakAlive = alive_;
        auto* cursorHandler = makeComHandler<ICoreWebView2CursorChangedEventHandler>(
            [this, weakAlive](ICoreWebView2CompositionController* sender, IUnknown*) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive || !sender || !parent_) return S_OK;
                if (!hwndShown_ || (!pointerInStage_ && !stagePointerCaptured_)) return S_OK;
                UINT32 cid = 0;
                if (SUCCEEDED(sender->get_SystemCursorId(&cid))) {
                    CursorShape shape = CursorShape::Arrow;
                    if (cid == 32513u) shape = CursorShape::IBeam;
                    else if (cid == 32649u) shape = CursorShape::Hand;
                    else if (cid == 32644u) shape = CursorShape::SizeWE;
                    else if (cid == 32645u) shape = CursorShape::SizeNS;
                    else if (cid == 32648u) shape = CursorShape::NotAllowed;
                    else if (cid == 32646u) shape = CursorShape::Move;
                    parent_->setCursor(shape);
                }
                return S_OK;
            });
        compController_->add_CursorChanged(cursorHandler, &tokCursorChanged_);
        cursorHandler->Release();

        ICoreWebView2CompositionController2* comp2 = nullptr;
        if (SUCCEEDED(compController_->QueryInterface(__uuidof(ICoreWebView2CompositionController2),
                                                      reinterpret_cast<void**>(&comp2))) && comp2) {
            comp2->get_AutomationProvider(&uiaProvider_);
            comp2->Release();
        }

        ICoreWebView2Controller* baseCtrl = nullptr;
        if (FAILED(compController_->QueryInterface(__uuidof(ICoreWebView2Controller),
                                                   reinterpret_cast<void**>(&baseCtrl))) || !baseCtrl) {
            statusMsg_ = L"获取基础控制器接口失败";
            failInit(statusMsg_);
            requestParentFrame();
            return;
        }
        onControllerCreated(S_OK, baseCtrl);
        baseCtrl->Release();
    }

    void onControllerCreated(HRESULT hr, ICoreWebView2Controller* controller) {
        const bool hostAlive = compositionMode_ ? (parentHwnd_ && IsWindow(parentHwnd_))
                                                : (childHwnd_ && IsWindow(childHwnd_));
        if (FAILED(hr) || !controller || !hostAlive) {
            if (controller) controller->Close();
            statusMsg_ = L"WebView2 控制器启动失败";
            failInit(statusMsg_);
            requestParentFrame();
            return;
        }
        controller_ = controller;
        controller_->AddRef();
        if (FAILED(controller_->get_CoreWebView2(&webview_)) || !webview_) {
            statusMsg_ = L"获取 ICoreWebView2 实例失败";
            failInit(statusMsg_);
            requestParentFrame();
            return;
        }

        applyDefaultBackgroundColor();
        if (std::fabs(zoomFactor_ - 1.0) > 1e-3) {
            controller_->put_ZoomFactor(zoomFactor_);
        }

        ICoreWebView2Settings* settings = nullptr;
        if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
            settings->put_IsScriptEnabled(TRUE);
            settings->put_AreDefaultScriptDialogsEnabled(TRUE);
            settings->put_IsWebMessageEnabled(TRUE);
            settings->put_AreDevToolsEnabled(devToolsEnabled_ ? TRUE : FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->Release();
        }

        attachEvents();
        available_ = true;
        statusMsg_ = L"就绪";
        // 默认先置隐藏，避免离屏后台控制器持续合成；由 applyBoundsAndVisibility 统一决策显隐
        controller_->put_IsVisible(FALSE);
        ctrlVisible_ = false;
        // 后台/未挂载视口时预置虚拟视口或标准 1280x800 逻辑视口（按父窗口 DPI/96 换算物理像素），避免 HiDPI 下坍缩或溢出
        if (bounds_.w < 2.f || bounds_.h < 2.f) {
            const float initScale = parentDpiScale();
            const float initW = virtualViewport_.active() ? static_cast<float>(virtualViewport_.width) : 1280.f;
            const float initH = virtualViewport_.active() ? static_cast<float>(virtualViewport_.height) : 800.f;
            const int pw = static_cast<int>(std::lround(initW * initScale));
            const int ph = static_cast<int>(std::lround(initH * initScale));
            RECT defRc{ 0, 0, pw, ph };
            controller_->put_Bounds(defRc);
            lastCtrlX_ = 0;
            lastCtrlY_ = 0;
            lastCtrlW_ = pw;
            lastCtrlH_ = ph;
        }
        applyBoundsAndVisibility();

        // 回放就绪前排队的虚拟域名映射、CDP 覆写、导航内容、脚本与消息（CDP 须早于导航确保首跳携带仿真 UA）
        for (const auto& [hostName, folderPath] : pendingVirtualHosts_) {
            applyVirtualHostMapping(hostName, folderPath);
        }
        pendingVirtualHosts_.clear();

        auto cdpCalls = std::move(pendingCdpCalls_);
        pendingCdpCalls_.clear();
        for (auto& call : cdpCalls) {
            callDevToolsProtocol(call.method, call.params, std::move(call.cb));
        }

        // 先唤醒等待原生 ICoreWebView2 句柄的新窗口接管方，确保在 attachEvents 之后且无冗余 Navigate 干扰
        notifyNativeReadyWaiters(static_cast<void*>(webview_));

        if (!pendingUrl_.empty()) {
            const HRESULT navHr = webview_->Navigate(pendingUrl_.c_str());
            if (FAILED(navHr)) {
                if (cb_.onNavigationFailed) cb_.onNavigationFailed(pendingUrl_, static_cast<int>(navHr), L"无效的导航地址");
                if (cb_.onNavigationCompleted) {
                    cb_.onNavigationCompleted(pendingUrl_, false, static_cast<int>(navHr), L"无效的导航地址");
                }
            }
        } else if (!pendingHtml_.empty()) {
            webview_->NavigateToString(pendingHtml_.c_str());
        }

        auto scripts = std::move(pendingScripts_);
        pendingScripts_.clear();
        for (auto& [script, cb] : scripts) evalJs(script, std::move(cb));

        auto messages = std::move(pendingMessages_);
        pendingMessages_.clear();
        for (const auto& msg : messages) postMessage(msg);

        if (cb_.onReady) cb_.onReady(true, statusMsg_);
        requestParentFrame();
    }

    void attachEvents() {
        if (!webview_) return;
        std::weak_ptr<AliveToken> weakAlive = alive_;

        auto* navStart = makeComHandler<ICoreWebView2NavigationStartingEventHandler>(
            [this, weakAlive](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive) return S_OK;
                UINT64 id = 0;
                if (!args || FAILED(args->get_NavigationId(&id))) return S_OK;
                // 重定向沿用原导航 ID，旧导航的重定向也不能重新接管当前页面。
                BOOL redirect = FALSE;
                args->get_IsRedirected(&redirect);
                if (redirect && activeNavigationId_ != id) return S_OK;
                if (activeNavigationId_ != id) currentNavigatingUrl_.clear();
                activeNavigationId_ = id;
                loading_ = true;
                LPWSTR uri = nullptr;
                if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                    std::wstring url(uri);
                    CoTaskMemFree(uri);
                    currentNavigatingUrl_ = url;
                    if (!url.empty() && url != L"about:blank" && cb_.onUrlChanged) cb_.onUrlChanged(url);
                }
                if (g->alive && activeNavigationId_ == id) emitNavState();
                return S_OK;
            });
        webview_->add_NavigationStarting(navStart, &tokNavStart_);
        navStart->Release();

        auto* navComp = makeComHandler<ICoreWebView2NavigationCompletedEventHandler>(
            [this, weakAlive](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive) return S_OK;
                UINT64 id = 0;
                if (!args || FAILED(args->get_NavigationId(&id)) || activeNavigationId_ != id) return S_OK;
                const bool wasSuperseded = supersededNavId_.has_value() && *supersededNavId_ == id;
                if (wasSuperseded) supersededNavId_.reset();
                activeNavigationId_.reset();
                const std::wstring url = std::move(currentNavigatingUrl_);
                loading_ = false;
                syncHistoryFlags();
                emitNavState();
                BOOL success = TRUE;
                args->get_IsSuccess(&success);
                int errCode = 0;
                std::wstring errText;
                COREWEBVIEW2_WEB_ERROR_STATUS err = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                if (!success) {
                    args->get_WebErrorStatus(&err);
                    errCode = static_cast<int>(err);
                    errText = webErrorText(err);
                    if (err == COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN) {
                        ICoreWebView2NavigationCompletedEventArgs2* args2 = nullptr;
                        if (SUCCEEDED(args->QueryInterface(__uuidof(ICoreWebView2NavigationCompletedEventArgs2),
                                                           reinterpret_cast<void**>(&args2))) && args2) {
                            int httpStatus = 0;
                            if (SUCCEEDED(args2->get_HttpStatusCode(&httpStatus)) && httpStatus >= 400) {
                                errCode = httpStatus;
                                errText = L"HTTP " + std::to_wstring(httpStatus);
                            }
                            args2->Release();
                        }
                    }
                    if (g->alive && !activeNavigationId_ && cb_.onNavigationFailed &&
                        err != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                        cb_.onNavigationFailed(url, errCode, errText);
                    }
                }
                // 被新导航顶替产生的 OPERATION_CANCELED 不作为新导航的完成事件向外广播
                if (wasSuperseded && !success && err == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                    return S_OK;
                }
                if (g->alive && cb_.onNavigationCompleted) {
                    cb_.onNavigationCompleted(url, success != FALSE, errCode, errText);
                }
                return S_OK;
            });
        webview_->add_NavigationCompleted(navComp, &tokNavComp_);
        navComp->Release();

        auto* srcChanged = makeComHandler<ICoreWebView2SourceChangedEventHandler>(
            [this, weakAlive](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs* args) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive || !sender) return S_OK;
                BOOL isNewDoc = TRUE;
                if (args) args->get_IsNewDocument(&isNewDoc);
                std::wstring u;
                LPWSTR uri = nullptr;
                if (SUCCEEDED(sender->get_Source(&uri)) && uri) {
                    u.assign(uri);
                    CoTaskMemFree(uri);
                    if (!u.empty() && (u != L"about:blank" || pendingUrl_ == L"about:blank") && cb_.onUrlChanged) {
                        cb_.onUrlChanged(u);
                    }
                }
                if (!isNewDoc) loading_ = false;
                syncHistoryFlags();
                emitNavState();
                // 同文档 hash / history.pushState 跳转不触发 NavigationCompleted，此处补发完成通知
                if (!isNewDoc && g->alive && cb_.onNavigationCompleted) {
                    cb_.onNavigationCompleted(u, true, 0, L"");
                }
                return S_OK;
            });
        webview_->add_SourceChanged(srcChanged, &tokSource_);
        srcChanged->Release();

        auto* titleChanged = makeComHandler<ICoreWebView2DocumentTitleChangedEventHandler>(
            [this, weakAlive](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive || !sender) return S_OK;
                LPWSTR title = nullptr;
                if (SUCCEEDED(sender->get_DocumentTitle(&title)) && title) {
                    std::wstring t(title);
                    CoTaskMemFree(title);
                    if (cb_.onTitleChanged) cb_.onTitleChanged(t);
                }
                return S_OK;
            });
        webview_->add_DocumentTitleChanged(titleChanged, &tokTitle_);
        titleChanged->Release();

        auto* histChanged = makeComHandler<ICoreWebView2HistoryChangedEventHandler>(
            [this, weakAlive](ICoreWebView2*, IUnknown*) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive) return S_OK;
                syncHistoryFlags();
                emitNavState();
                return S_OK;
            });
        webview_->add_HistoryChanged(histChanged, &tokHistory_);
        histChanged->Release();

        auto* webMsg = makeComHandler<ICoreWebView2WebMessageReceivedEventHandler>(
            [this, weakAlive](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive || !args) return S_OK;
                LPWSTR json = nullptr;
                if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json) {
                    std::wstring msg(json);
                    CoTaskMemFree(json);
                    if (cb_.onMessage) cb_.onMessage(msg);
                }
                return S_OK;
            });
        webview_->add_WebMessageReceived(webMsg, &tokMessage_);
        webMsg->Release();

        auto* newWin = makeComHandler<ICoreWebView2NewWindowRequestedEventHandler>(
            [this, weakAlive](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive || !args) return S_OK;
                LPWSTR uri = nullptr;
                std::wstring target;
                if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                    target = uri;
                    CoTaskMemFree(uri);
                }
                BOOL userInit = FALSE;
                args->get_IsUserInitiated(&userInit);

                if (cb_.onNewWindowRequest) {
                    ICoreWebView2Deferral* deferral = nullptr;
                    if (SUCCEEDED(args->GetDeferral(&deferral)) && deferral) {
                        auto impl = std::make_shared<WinNewWindowRequestImpl>(
                            args, deferral, std::move(target), cfg_.userDataDir, userInit != FALSE);
                        deferral->Release();
                        cb_.onNewWindowRequest(WebViewNewWindowRequest(std::move(impl)));
                        return S_OK;
                    }
                }
                if (!target.empty()) {
                    args->put_Handled(TRUE);
                    if (cb_.onNewWindowRequested) {
                        cb_.onNewWindowRequested(target);
                    } else if (webview_) {
                        webview_->Navigate(target.c_str());
                    }
                }
                return S_OK;
            });
        webview_->add_NewWindowRequested(newWin, &tokNewWin_);
        newWin->Release();

        auto* winClose = makeComHandler<ICoreWebView2WindowCloseRequestedEventHandler>(
            [this, weakAlive](ICoreWebView2*, IUnknown*) -> HRESULT {
                auto g = weakAlive.lock();
                if (!g || !g->alive) return S_OK;
                if (cb_.onWindowCloseRequested) cb_.onWindowCloseRequested();
                return S_OK;
            });
        webview_->add_WindowCloseRequested(winClose, &tokWinClose_);
        winClose->Release();

        if (controller_) {
            auto* moveFocus = makeComHandler<ICoreWebView2MoveFocusRequestedEventHandler>(
                [this, weakAlive](ICoreWebView2Controller*, ICoreWebView2MoveFocusRequestedEventArgs* args) -> HRESULT {
                    auto g = weakAlive.lock();
                    if (!g || !g->alive || !args) return S_OK;
                    COREWEBVIEW2_MOVE_FOCUS_REASON reason = COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC;
                    args->get_Reason(&reason);
                    if (reason == COREWEBVIEW2_MOVE_FOCUS_REASON_NEXT ||
                        reason == COREWEBVIEW2_MOVE_FOCUS_REASON_PREVIOUS) {
                        args->put_Handled(TRUE);
                        if (cb_.onMoveFocusOut) cb_.onMoveFocusOut(reason == COREWEBVIEW2_MOVE_FOCUS_REASON_NEXT);
                    }
                    return S_OK;
                });
            controller_->add_MoveFocusRequested(moveFocus, &tokMoveFocus_);
            moveFocus->Release();

            auto* accel = makeComHandler<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                [this, weakAlive](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                    auto g = weakAlive.lock();
                    if (!g || !g->alive || !args) return S_OK;
                    COREWEBVIEW2_KEY_EVENT_KIND kind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN;
                    UINT vk = 0;
                    args->get_KeyEventKind(&kind);
                    args->get_VirtualKey(&vk);
                    if (kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
                        kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
                        const bool ctrl = (GetKeyState(VK_CONTROL) < 0);
                        const bool shift = (GetKeyState(VK_SHIFT) < 0);
                        const bool alt = (GetKeyState(VK_MENU) < 0);
                        const bool isHostShortcut =
                            (vk == VK_F12 || vk == VK_F9 || vk == VK_ESCAPE ||
                             (ctrl && shift && (vk == 'I' || vk == 'C')));
                        if (isHostShortcut && cb_.onAcceleratorKey) {
                            args->put_Handled(TRUE);
                            cb_.onAcceleratorKey(static_cast<int>(vk), ctrl, shift, alt);
                        }
                    }
                    return S_OK;
                });
            controller_->add_AcceleratorKeyPressed(accel, &tokAccel_);
            accel->Release();
        }
    }

    void detachEvents() {
        if (compController_ && tokCursorChanged_.value) {
            compController_->remove_CursorChanged(tokCursorChanged_);
            tokCursorChanged_ = {};
        }
        if (controller_) {
            if (tokMoveFocus_.value) controller_->remove_MoveFocusRequested(tokMoveFocus_);
            if (tokAccel_.value) controller_->remove_AcceleratorKeyPressed(tokAccel_);
            tokMoveFocus_ = {};
            tokAccel_ = {};
        }
        if (!webview_) return;
        if (tokNavStart_.value) webview_->remove_NavigationStarting(tokNavStart_);
        if (tokNavComp_.value) webview_->remove_NavigationCompleted(tokNavComp_);
        if (tokSource_.value) webview_->remove_SourceChanged(tokSource_);
        if (tokTitle_.value) webview_->remove_DocumentTitleChanged(tokTitle_);
        if (tokHistory_.value) webview_->remove_HistoryChanged(tokHistory_);
        if (tokMessage_.value) webview_->remove_WebMessageReceived(tokMessage_);
        if (tokNewWin_.value) webview_->remove_NewWindowRequested(tokNewWin_);
        if (tokWinClose_.value) webview_->remove_WindowCloseRequested(tokWinClose_);
    }

    void syncHistoryFlags() {
        if (!webview_) return;
        BOOL b = FALSE, f = FALSE;
        webview_->get_CanGoBack(&b);
        webview_->get_CanGoForward(&f);
        canGoBack_ = (b != FALSE);
        canGoForward_ = (f != FALSE);
    }

    void emitNavState() {
        if (cb_.onNavStateChanged) cb_.onNavStateChanged(canGoBack_, canGoForward_, loading_);
    }

    float parentDpiScale() const {
        const float rawDpi = (parent_ && parent_->dpi() > 0.f) ? parent_->dpi() : 96.f;
        return std::clamp(rawDpi / 96.f, 1.f, 4.f);
    }

    void applyDefaultBackgroundColor() {
        if (!controller_) return;
        ICoreWebView2Controller2* ctrl2 = nullptr;
        if (SUCCEEDED(controller_->QueryInterface(__uuidof(ICoreWebView2Controller2),
                                                  reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
            if (cfg_.transparentBg) {
                ctrl2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{ 0, 0, 0, 0 });
            } else if (hasDefaultBgColor_) {
                // WebView2 DefaultBackgroundColor 仅接受 0 或 255 Alpha，使用实底主题背景避免暗色缩放闪白
                ctrl2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{
                    static_cast<BYTE>(255),
                    static_cast<BYTE>(defaultBgColor_.r()),
                    static_cast<BYTE>(defaultBgColor_.g()),
                    static_cast<BYTE>(defaultBgColor_.b())
                });
            }
            ctrl2->Release();
        }
    }

    void applyBoundsAndVisibility() {
        const Rect effectiveClip = clip_.empty() ? bounds_ : clip_;

        if (compositionMode_) {
            if (!parentHwnd_ || !IsWindow(parentHwnd_)) return;
            const WebViewStageLayout settledSt = computeWebViewStageLayout(bounds_, virtualViewport_);
            const WebViewStageLayout st = hasStageOverride_ ? stageOverride_ : settledSt;
            const Rect stageVis = st.stageDip.intersect(effectiveClip);
            const bool stageShow = available_ && visible_ && stageVis.w >= 2.f && stageVis.h >= 2.f &&
                                   stageVis.x > -10000.f && stageVis.y > -10000.f;
            const float effDpi = stageShow ? std::max(1.f, dpi_) : parentDpiScale();
            const float targetDipW = virtualViewport_.active()
                                         ? static_cast<float>(virtualViewport_.width)
                                         : (bounds_.w >= 2.f ? bounds_.w : 1280.f);
            const float targetDipH = virtualViewport_.active()
                                         ? static_cast<float>(virtualViewport_.height)
                                         : (bounds_.h >= 2.f ? bounds_.h : 800.f);
            const int logicalW = std::max(1, static_cast<int>(std::lround(targetDipW * effDpi)));
            const int logicalH = std::max(1, static_cast<int>(std::lround(targetDipH * effDpi)));

            if (stageShow) {
                // 逻辑控制器尺寸始终按稳态目标仅更新一次，避免缩放过渡期逐帧触发 Chromium DOM 重排
                const int settledFx = static_cast<int>(std::lround(settledSt.stageDip.x * effDpi));
                const int settledFy = static_cast<int>(std::lround(settledSt.stageDip.y * effDpi));
                if (controller_ && (settledFx != lastCtrlX_ || settledFy != lastCtrlY_ ||
                                    logicalW != lastCtrlW_ || logicalH != lastCtrlH_)) {
                    lastCtrlX_ = settledFx;
                    lastCtrlY_ = settledFy;
                    lastCtrlW_ = logicalW;
                    lastCtrlH_ = logicalH;
                    RECT cr{ settledFx, settledFy, settledFx + logicalW, settledFy + logicalH };
                    controller_->put_Bounds(cr);
                }
                const float dispScale = st.displayScale;
                // 与上层已像素对齐的 punchHole 保持精确浮点平移坐标，消除整数四舍五入导致的 ±0.5px 边缝抖动
                const float stageFx = st.stageDip.x * effDpi;
                const float stageFy = st.stageDip.y * effDpi;
                const float invScale = (dispScale > 1e-4f) ? (1.f / dispScale) : 1.f;
                const float vl = std::clamp((stageVis.x * effDpi - stageFx) * invScale,
                                            0.f, static_cast<float>(logicalW));
                const float vt = std::clamp((stageVis.y * effDpi - stageFy) * invScale,
                                            0.f, static_cast<float>(logicalH));
                const float vr = std::clamp((stageVis.right() * effDpi - stageFx) * invScale,
                                            vl, static_cast<float>(logicalW));
                const float vb = std::clamp((stageVis.bottom() * effDpi - stageFy) * invScale,
                                            vt, static_cast<float>(logicalH));
                // 过渡期圆角完全由上层 UI punchHole 抗锯齿遮罩承接，避免展开态底边方形拼接处被 DComp 二次裁角
                const float rad = hasStageOverride_
                                      ? 0.f
                                      : std::min((cornerRadiusDip_ * effDpi) * invScale,
                                                 std::min(vr - vl, vb - vt) * 0.5f);

                // 仅当 DComp 几何/变换/可见态实际变化时提交合成树，消除 60fps 动画期每帧冗余 Commit
                const bool dcompDirty =
                    !dcompStateValid_ || !lastDcompShown_ ||
                    std::fabs(stageFx - lastDcompFx_) > 0.05f || std::fabs(stageFy - lastDcompFy_) > 0.05f ||
                    std::fabs(dispScale - lastDcompScale_) > 1e-5f ||
                    std::fabs(vl - lastClipL_) > 0.05f || std::fabs(vt - lastClipT_) > 0.05f ||
                    std::fabs(vr - lastClipR_) > 0.05f || std::fabs(vb - lastClipB_) > 0.05f ||
                    std::fabs(rad - lastClipRad_) > 0.05f;
                if (dcompDirty) {
                    if (slotVisual_) {
                        D2D_MATRIX_3X2_F mat{};
                        mat._11 = dispScale;
                        mat._12 = 0.f;
                        mat._21 = 0.f;
                        mat._22 = dispScale;
                        mat._31 = stageFx;
                        mat._32 = stageFy;
                        slotVisual_->SetOffsetX(0.f);
                        slotVisual_->SetOffsetY(0.f);
                        slotVisual_->SetTransform(mat);
                        slotVisual_->SetBitmapInterpolationMode(
                            std::fabs(dispScale - 1.f) > 1e-3f
                                ? DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR
                                : DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                    }
                    if (dcompClip_) {
                        // DirectComposition 的 Clip 定义在变换前局部坐标系内，随 SetTransform 一同缩放和平移
                        dcompClip_->SetLeft(vl);
                        dcompClip_->SetTop(vt);
                        dcompClip_->SetRight(vr);
                        dcompClip_->SetBottom(vb);
                        dcompClip_->SetTopLeftRadiusX(rad);
                        dcompClip_->SetTopLeftRadiusY(rad);
                        dcompClip_->SetTopRightRadiusX(rad);
                        dcompClip_->SetTopRightRadiusY(rad);
                        dcompClip_->SetBottomLeftRadiusX(rad);
                        dcompClip_->SetBottomLeftRadiusY(rad);
                        dcompClip_->SetBottomRightRadiusX(rad);
                        dcompClip_->SetBottomRightRadiusY(rad);
                    }
                    dcompStateValid_ = true;
                    lastDcompShown_ = true;
                    lastDcompFx_ = stageFx;
                    lastDcompFy_ = stageFy;
                    lastDcompScale_ = st.displayScale;
                    lastClipL_ = vl;
                    lastClipT_ = vt;
                    lastClipR_ = vr;
                    lastClipB_ = vb;
                    lastClipRad_ = rad;
                    if (cfg_.surface) cfg_.surface->commitCompositionUnderlay();
                }
                hwndShown_ = true;
                syncControllerVisibility();

                if (controller_) {
                    POINT curOrigin{ 0, 0 };
                    ClientToScreen(parentHwnd_, &curOrigin);
                    if (!hasParentScreenOrigin_ || curOrigin.x != lastParentScreenX_ || curOrigin.y != lastParentScreenY_) {
                        hasParentScreenOrigin_ = true;
                        lastParentScreenX_ = curOrigin.x;
                        lastParentScreenY_ = curOrigin.y;
                        controller_->NotifyParentWindowPositionChanged();
                    }
                }
                if (uiaProvider_) {
                    POINT org{ 0, 0 };
                    ClientToScreen(parentHwnd_, &org);
                    RECT scr{ org.x + static_cast<LONG>(std::lround(stageVis.x * effDpi)),
                              org.y + static_cast<LONG>(std::lround(stageVis.y * effDpi)),
                              org.x + static_cast<LONG>(std::lround(stageVis.right() * effDpi)),
                              org.y + static_cast<LONG>(std::lround(stageVis.bottom() * effDpi)) };
                    if (!lastUiaVisible_ || scr.left != lastUiaRect_.left || scr.top != lastUiaRect_.top ||
                        scr.right != lastUiaRect_.right || scr.bottom != lastUiaRect_.bottom) {
                        lastUiaVisible_ = true;
                        lastUiaRect_ = scr;
                        elc::a11yRegisterEmbeddedProvider(parentHwnd_, this, uiaProvider_, scr, true);
                    }
                }
            } else {
                hwndShown_ = false;
                pointerInStage_ = false;
                stagePointerCaptured_ = false;
                // 离屏/收起态统一同步目标逻辑尺寸（仿真态为虚拟宽高，自适应态恢复上次宿主尺寸或标准 1280x800）
                if (controller_ && (0 != lastCtrlX_ || 0 != lastCtrlY_ ||
                                    logicalW != lastCtrlW_ || logicalH != lastCtrlH_)) {
                    lastCtrlX_ = 0;
                    lastCtrlY_ = 0;
                    lastCtrlW_ = logicalW;
                    lastCtrlH_ = logicalH;
                    RECT cr{ 0, 0, logicalW, logicalH };
                    controller_->put_Bounds(cr);
                }
                syncControllerVisibility();
                if (!dcompStateValid_ || lastDcompShown_) {
                    if (dcompClip_) {
                        dcompClip_->SetLeft(0.f);
                        dcompClip_->SetTop(0.f);
                        dcompClip_->SetRight(0.f);
                        dcompClip_->SetBottom(0.f);
                        dcompStateValid_ = true;
                        lastDcompShown_ = false;
                        lastClipL_ = lastClipT_ = lastClipR_ = lastClipB_ = lastClipRad_ = 0.f;
                        if (cfg_.surface) cfg_.surface->commitCompositionUnderlay();
                    }
                }
                if (controller_) {
                    POINT curOrigin{ 0, 0 };
                    ClientToScreen(parentHwnd_, &curOrigin);
                    if (!hasParentScreenOrigin_ || curOrigin.x != lastParentScreenX_ || curOrigin.y != lastParentScreenY_) {
                        hasParentScreenOrigin_ = true;
                        lastParentScreenX_ = curOrigin.x;
                        lastParentScreenY_ = curOrigin.y;
                        controller_->NotifyParentWindowPositionChanged();
                    }
                }
                if (uiaProvider_ && lastUiaVisible_) {
                    lastUiaVisible_ = false;
                    lastUiaRect_ = RECT{};
                    elc::a11yRegisterEmbeddedProvider(parentHwnd_, this, uiaProvider_, lastUiaRect_, false);
                }
            }
            return;
        }

        if (!childHwnd_ || !IsWindow(childHwnd_)) return;
        const WebViewStageLayout hwndStage = computeWebViewStageLayout(bounds_, virtualViewport_);
        const bool hwndFitStage = virtualViewport_.active() && hwndStage.displayScale >= 0.999f;
        const Rect hwndLogicRect = hwndFitStage ? hwndStage.stageDip : bounds_;
        const Rect hwndVis = hwndLogicRect.intersect(effectiveClip);
        const bool hwndShowNow = available_ && visible_ && hwndVis.w >= 2.f && hwndVis.h >= 2.f &&
                                 hwndVis.x > -10000.f && hwndVis.y > -10000.f;
        if (hwndShowNow) {
            // 宿主子窗口按可视裁剪区定位，WebView2 控制器按完整逻辑矩形相对偏移：实现平滑滚动裁剪且不重排网页
            const int vx = static_cast<int>(std::lround(hwndVis.x * dpi_));
            const int vy = static_cast<int>(std::lround(hwndVis.y * dpi_));
            const int vw = std::max(1, static_cast<int>(std::lround(hwndVis.w * dpi_)));
            const int vh = std::max(1, static_cast<int>(std::lround(hwndVis.h * dpi_)));
            const int fx = static_cast<int>(std::lround(hwndLogicRect.x * dpi_));
            const int fy = static_cast<int>(std::lround(hwndLogicRect.y * dpi_));
            const int fw = std::max(1, static_cast<int>(std::lround(hwndLogicRect.w * dpi_)));
            const int fh = std::max(1, static_cast<int>(std::lround(hwndLogicRect.h * dpi_)));
            const int cx = fx - vx;
            const int cy = fy - vy;

            if (vx != lastVisX_ || vy != lastVisY_ || vw != lastVisW_ || vh != lastVisH_) {
                lastVisX_ = vx;
                lastVisY_ = vy;
                lastVisW_ = vw;
                lastVisH_ = vh;
                SetWindowPos(childHwnd_, HWND_TOP, vx, vy, vw, vh, SWP_NOACTIVATE);
            }
            if (controller_ && (cx != lastCtrlX_ || cy != lastCtrlY_ || fw != lastCtrlW_ || fh != lastCtrlH_)) {
                lastCtrlX_ = cx;
                lastCtrlY_ = cy;
                lastCtrlW_ = fw;
                lastCtrlH_ = fh;
                RECT cr{ cx, cy, cx + fw, cy + fh };
                controller_->put_Bounds(cr);
            }
            if (!hwndShown_) {
                hwndShown_ = true;
                ShowWindow(childHwnd_, SW_SHOWNA);
                syncControllerVisibility();
            }
        } else {
            if (controller_) {
                const float effDpi = parentDpiScale();
                const float offW = virtualViewport_.active()
                                       ? static_cast<float>(virtualViewport_.width)
                                       : (bounds_.w >= 2.f ? bounds_.w : 1280.f);
                const float offH = virtualViewport_.active()
                                       ? static_cast<float>(virtualViewport_.height)
                                       : (bounds_.h >= 2.f ? bounds_.h : 800.f);
                const int pw = std::max(1, static_cast<int>(std::lround(offW * effDpi)));
                const int ph = std::max(1, static_cast<int>(std::lround(offH * effDpi)));
                if (0 != lastCtrlX_ || 0 != lastCtrlY_ || pw != lastCtrlW_ || ph != lastCtrlH_) {
                    lastCtrlX_ = 0;
                    lastCtrlY_ = 0;
                    lastCtrlW_ = pw;
                    lastCtrlH_ = ph;
                    RECT cr{ 0, 0, pw, ph };
                    controller_->put_Bounds(cr);
                }
            }
            if (hwndShown_) {
                hwndShown_ = false;
                syncControllerVisibility();
                ShowWindow(childHwnd_, SW_HIDE);
            }
        }
    }

    void syncControllerVisibility() {
        if (!controller_) return;
        const bool wantVisible = hwndShown_ || offscreenRenderRefs_ > 0;
        if (ctrlVisible_ != wantVisible) {
            ctrlVisible_ = wantVisible;
            controller_->put_IsVisible(wantVisible ? TRUE : FALSE);
        }
    }

    void requestParentFrame() {
        if (parent_ && ((compositionMode_ && parentHwnd_ && IsWindow(parentHwnd_)) ||
                        (childHwnd_ && IsWindow(childHwnd_)))) {
            parent_->requestFrame();
        }
    }

    void releaseCompositionResources() {
        if (parentHwnd_) {
            elc::a11yUnregisterEmbeddedProvider(parentHwnd_, this);
        }
        if (uiaProvider_) {
            uiaProvider_->Release();
            uiaProvider_ = nullptr;
        }
        if (dcompClip_) {
            if (slotVisual_) slotVisual_->SetClip(nullptr);
            dcompClip_->Release();
            dcompClip_ = nullptr;
        }
        if (compController3_) {
            compController3_->Release();
            compController3_ = nullptr;
        }
        if (compController_) {
            compController_->put_RootVisualTarget(nullptr);
            compController_->Release();
            compController_ = nullptr;
        }
        if (slotVisual_) {
            if (cfg_.surface) cfg_.surface->releaseCompositionUnderlay(slotVisual_);
            else slotVisual_->Release();
            slotVisual_ = nullptr;
            requestParentFrame();
        }
        dcompDevice_ = nullptr;
        dcompStateValid_ = false;
        lastDcompShown_ = false;
        lastUiaVisible_ = false;
        lastUiaRect_ = RECT{};
        pointerInStage_ = false;
        stagePointerCaptured_ = false;
    }

    void teardownHost(bool destroyChildHwnd) {
        // 先置失活标记，阻断 Close/DestroyWindow 期间可能发生的同步回调重入
        if (alive_) alive_->alive = false;
        failPendingOps(L"WebView2 宿主已销毁");
        if (childHwnd_ && IsWindow(childHwnd_)) {
            SetWindowLongPtrW(childHwnd_, GWLP_USERDATA, 0);
        }
        detachEvents();
        if (webview_) {
            webview_->Release();
            webview_ = nullptr;
        }
        if (controller_) {
            controller_->put_IsVisible(FALSE);
            ctrlVisible_ = false;
            controller_->Close();
            controller_->Release();
            controller_ = nullptr;
        }
        releaseCompositionResources();
        if (childHwnd_) {
            HWND h = childHwnd_;
            childHwnd_ = nullptr;
            if (destroyChildHwnd && IsWindow(h)) DestroyWindow(h);
        }
    }

    struct PendingCdpCall {
        std::wstring method;
        std::wstring params;
        std::function<void(bool, const std::wstring&)> cb;
    };

    void notifyNativeReadyWaiters(void* nativeHandle) {
        auto waiters = std::move(nativeReadyWaiters_);
        nativeReadyWaiters_.clear();
        for (auto& fn : waiters) {
            if (fn) fn(nativeHandle);
        }
    }

    void failPendingOps(const std::wstring& reason) {
        notifyNativeReadyWaiters(nullptr);
        auto scripts = std::move(pendingScripts_);
        pendingScripts_.clear();
        for (auto& [_, cb] : scripts) {
            if (cb) cb(L"null");
        }
        auto activeScripts = std::move(inFlightScripts_);
        inFlightScripts_.clear();
        for (auto& [_, cbBox] : activeScripts) {
            if (cbBox) {
                if (auto fn = std::exchange(*cbBox, nullptr)) fn(L"null");
            }
        }
        auto cdps = std::move(pendingCdpCalls_);
        pendingCdpCalls_.clear();
        for (auto& call : cdps) {
            if (call.cb) call.cb(false, reason);
        }
        auto activeCdps = std::move(inFlightCdpCalls_);
        inFlightCdpCalls_.clear();
        for (auto& [_, cbBox] : activeCdps) {
            if (cbBox) {
                if (auto fn = std::exchange(*cbBox, nullptr)) fn(false, reason);
            }
        }
        pendingMessages_.clear();
    }

    void failInit(const std::wstring& reason) {
        initFailed_ = true;
        failPendingOps(reason);
        if (!pendingUrl_.empty() && cb_.onNavigationCompleted) {
            cb_.onNavigationCompleted(pendingUrl_, false, -1, reason);
        }
        if (cb_.onReady) cb_.onReady(false, reason);
    }

    Window* parent_ = nullptr;
    WebViewConfig cfg_{};
    WebViewCallbacks cb_{};
    std::shared_ptr<AliveToken> alive_;
    bool comOwned_ = false;
    HWND parentHwnd_ = nullptr;
    HWND childHwnd_ = nullptr;
    bool compositionMode_ = false;
    float cornerRadiusDip_ = 0.f;
    bool hasDefaultBgColor_ = false;
    Color defaultBgColor_{};
    WebViewVirtualViewport virtualViewport_{};
    bool hasStageOverride_ = false;
    WebViewStageLayout stageOverride_{};
    bool stageLayoutDirty_ = false;
    bool pointerInStage_ = false;
    bool stagePointerCaptured_ = false;
    bool dcompStateValid_ = false;
    bool lastDcompShown_ = false;
    float lastDcompFx_ = 0.f;
    float lastDcompFy_ = 0.f;
    float lastDcompScale_ = 1.f;
    float lastClipL_ = 0.f;
    float lastClipT_ = 0.f;
    float lastClipR_ = 0.f;
    float lastClipB_ = 0.f;
    float lastClipRad_ = 0.f;
    bool lastUiaVisible_ = false;
    RECT lastUiaRect_{};
    IDCompositionDevice* dcompDevice_ = nullptr;
    IDCompositionVisual* slotVisual_ = nullptr;
    IDCompositionRectangleClip* dcompClip_ = nullptr;
    ICoreWebView2CompositionController* compController_ = nullptr;
    ICoreWebView2CompositionController3* compController3_ = nullptr;
    IUnknown* uiaProvider_ = nullptr;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* webview_ = nullptr;
    EventRegistrationToken tokCursorChanged_{};
    EventRegistrationToken tokMoveFocus_{};
    EventRegistrationToken tokAccel_{};
    EventRegistrationToken tokNavStart_{};
    EventRegistrationToken tokNavComp_{};
    EventRegistrationToken tokSource_{};
    EventRegistrationToken tokTitle_{};
    EventRegistrationToken tokHistory_{};
    EventRegistrationToken tokMessage_{};
    EventRegistrationToken tokNewWin_{};
    EventRegistrationToken tokWinClose_{};

    bool available_ = false;
    bool initFailed_ = false;
    bool visible_ = true;
    bool hwndShown_ = false;
    bool ctrlVisible_ = false;
    int offscreenRenderRefs_ = 0;
    uint64_t nextOpId_ = 1;
    bool canGoBack_ = false;
    bool canGoForward_ = false;
    bool loading_ = false;
    bool devToolsEnabled_ = false;
    bool snapshotInFlight_ = false;
    double zoomFactor_ = 1.0;
    Rect bounds_{};
    Rect clip_{};
    float dpi_ = 1.f;
    int lastVisX_ = -1, lastVisY_ = -1, lastVisW_ = -1, lastVisH_ = -1;
    int lastCtrlX_ = -1, lastCtrlY_ = -1, lastCtrlW_ = -1, lastCtrlH_ = -1;
    bool hasParentScreenOrigin_ = false;
    LONG lastParentScreenX_ = 0, lastParentScreenY_ = 0;
    std::wstring runtimeVersion_;
    std::wstring backendName_;
    std::wstring statusMsg_;
    std::wstring pendingUrl_;
    std::wstring pendingHtml_;
    std::optional<UINT64> activeNavigationId_;
    std::optional<UINT64> supersededNavId_;
    std::wstring currentNavigatingUrl_;
    std::vector<std::pair<std::wstring, std::wstring>> pendingVirtualHosts_;
    std::vector<std::pair<std::wstring, std::function<void(const std::wstring&)>>> pendingScripts_;
    std::vector<PendingCdpCall> pendingCdpCalls_;
    std::unordered_map<uint64_t, std::shared_ptr<std::function<void(const std::wstring&)>>> inFlightScripts_;
    std::unordered_map<uint64_t, std::shared_ptr<std::function<void(bool, const std::wstring&)>>> inFlightCdpCalls_;
    std::vector<std::wstring> pendingMessages_;
    std::vector<std::function<void(void*)>> nativeReadyWaiters_;
};

LRESULT CALLBACK webViewChildWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_DESTROY) {
        if (auto* host = reinterpret_cast<WinWebViewHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
            host->onChildHwndDestroyed();
        }
        return 0;
    }
    if (msg == elc::kParentMovedMessage) {
        if (auto* host = reinterpret_cast<WinWebViewHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
            host->notifyParentMoved();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

#else

class WinWebViewHost final : public WebViewHost {
public:
    WinWebViewHost(Window*, const WebViewConfig& cfg, WebViewCallbacks cb)
        : cb_(std::move(cb)), zoom_(std::clamp(cfg.zoomFactor, 0.25, 5.0)) {
        probeWebView2Version(&runtimeVersion_);
        backendName_ = runtimeVersion_.empty() ? L"WebView2 (Unavailable)" : (L"Edge WebView2 " + runtimeVersion_);
        statusMsg_ = L"构建时未启用 WebView2 SDK";
        if (cb_.onReady) cb_.onReady(false, statusMsg_);
    }

    bool available() const override { return false; }
    std::wstring backendName() const override { return backendName_; }
    std::wstring statusMessage() const override { return statusMsg_; }
    void setBounds(const Rect&, const Rect&, float) override {}
    void setVisible(bool) override {}
    void navigate(const std::wstring&) override {}
    void setHtml(const std::wstring&) override {}
    void goBack() override {}
    void goForward() override {}
    void reload() override {}
    void evalJs(const std::wstring&, std::function<void(const std::wstring&)> onResult) override {
        if (onResult) onResult(L"null");
    }
    void postMessage(const std::wstring&) override {}
    void setZoomFactor(double zoom) override { zoom_ = std::clamp(zoom, 0.25, 5.0); }
    double zoomFactor() const override { return zoom_; }
    bool captureSnapshot(WebViewSnapshot*) override { return false; }

private:
    WebViewCallbacks cb_{};
    double zoom_ = 1.0;
    std::wstring runtimeVersion_;
    std::wstring backendName_;
    std::wstring statusMsg_;
};

#endif

}  // namespace

std::unique_ptr<WebViewHost> createPlatformWebView(Window* parentWindow, const WebViewConfig& cfg,
                                                   WebViewCallbacks callbacks) {
    return std::make_unique<WinWebViewHost>(parentWindow, cfg, std::move(callbacks));
}

}  // namespace el
