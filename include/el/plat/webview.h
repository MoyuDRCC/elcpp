// 原生 WebView 宿主平台接缝（Windows 接入 Edge WebView2，Linux 保留安全占位）。
#pragma once

#include "el/base.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el {

class Window;
class Surface;
struct InputEvent;

// 虚拟视口尺寸仿真参数（单位：CSS 逻辑像素；宽或高 <= 0 表示关闭仿真、自适应宿主容器）
struct WebViewVirtualViewport {
    int width = 0;
    int height = 0;
    float stagePadding = 16.f;  // 居中舞台四边留白（DIP）
    bool active() const noexcept { return width > 0 && height > 0; }
    bool operator==(const WebViewVirtualViewport&) const = default;
};

struct WebViewStageLayout {
    Rect stageDip{};          // 网页在宿主容器内居中展示的 DIP 矩形
    float displayScale = 1.f; // GPU 合成缩放系数（<= 1.0；自适应态恒为 1.0）
    bool emulated = false;
};

// 计算虚拟视口在宿主容器内的居中展示矩形与等比缩放系数（由 WebView 渲染、输入映射与叠层特效共用）
inline WebViewStageLayout computeWebViewStageLayout(const Rect& containerDip,
                                                    const WebViewVirtualViewport& vp) noexcept {
    WebViewStageLayout out;
    if (!vp.active() || containerDip.w <= 1.f || containerDip.h <= 1.f) {
        out.stageDip = containerDip;
        out.displayScale = 1.f;
        out.emulated = false;
        return out;
    }
    const float pad = std::clamp(vp.stagePadding, 0.f, std::min(containerDip.w, containerDip.h) * 0.25f);
    const float availW = std::max(1.f, containerDip.w - pad * 2.f);
    const float availH = std::max(1.f, containerDip.h - pad * 2.f);
    const float vw = static_cast<float>(vp.width);
    const float vh = static_cast<float>(vp.height);
    const float scale = std::clamp(std::min({ availW / vw, availH / vh, 1.f }), 0.08f, 1.f);
    const float dispW = vw * scale;
    const float dispH = vh * scale;
    out.stageDip = Rect{
        containerDip.x + (containerDip.w - dispW) * 0.5f,
        containerDip.y + (containerDip.h - dispH) * 0.5f,
        dispW,
        dispH,
    };
    out.displayScale = scale;
    out.emulated = true;
    return out;
}

struct WebViewConfig {
    std::wstring userDataDir;     // 可选用户数据目录（留空则按当前应用名自动隔离）
    bool devTools = false;
    bool transparentBg = false;
    double zoomFactor = 1.0;
    Surface* surface = nullptr;   // 非空且支持底层合成槽时启用无 Airspace DComp 合成宿主
    bool preferComposition = true;
};

struct WebViewSnapshot {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;  // 未预乘 RGBA8888
    bool valid() const {
        return width > 0 && height > 0 &&
               rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    }
};

class WebViewHost;

// 新窗口/新标签页请求（支持绑定目标 WebViewHost 完整保留 window.opener、表单 POST 与空白页脚本写入）
class WebViewNewWindowRequest {
public:
    struct Impl {
        virtual ~Impl() = default;
        virtual const std::wstring& url() const = 0;
        virtual const std::wstring& userDataDir() const = 0;
        virtual bool isUserInitiated() const = 0;
        virtual bool accept(WebViewHost* targetHost) = 0;
        virtual void reject() = 0;
    };

    WebViewNewWindowRequest() = default;
    explicit WebViewNewWindowRequest(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

    bool valid() const noexcept { return impl_ != nullptr; }
    const std::wstring& url() const {
        static const std::wstring kEmpty;
        return impl_ ? impl_->url() : kEmpty;
    }
    const std::wstring& userDataDir() const {
        static const std::wstring kEmpty;
        return impl_ ? impl_->userDataDir() : kEmpty;
    }
    bool isUserInitiated() const noexcept { return impl_ ? impl_->isUserInitiated() : false; }

    // 将目标 WebViewHost 绑定为本次新窗口的承载实例（就绪后自动完成原生接管）
    bool accept(WebViewHost* targetHost) const { return impl_ ? impl_->accept(targetHost) : false; }
    // 消费本次弹窗事件但不关联新 WebView，阻止底层弹出原生独立窗口
    void reject() const {
        if (impl_) impl_->reject();
    }

private:
    std::shared_ptr<Impl> impl_;
};

struct WebViewCallbacks {
    std::function<void(const std::wstring& url)> onUrlChanged;
    std::function<void(const std::wstring& title)> onTitleChanged;
    std::function<void(const std::wstring& jsonMessage)> onMessage;
    std::function<void(bool ready, const std::wstring& backendStatus)> onReady;
    std::function<void(bool canGoBack, bool canGoForward, bool loading)> onNavStateChanged;
    std::function<void(const std::wstring& url, int errorCode, const std::wstring& errorMessage)> onNavigationFailed;
    std::function<void(const std::wstring& url, bool success, int errorCode, const std::wstring& errorMessage)>
        onNavigationCompleted;
    std::function<void(WebViewNewWindowRequest request)> onNewWindowRequest;
    std::function<void(const std::wstring& url)> onNewWindowRequested;
    std::function<void()> onWindowCloseRequested;
    std::function<void(WebViewSnapshot snapshot)> onSnapshotUpdated;
    // 合成宿主交互协同：焦点 Tab 移出 WebView 与未消费快捷键回传主框架
    std::function<void(bool forward)> onMoveFocusOut;
    std::function<void(int vk, bool ctrl, bool shift, bool alt)> onAcceleratorKey;
};

class WebViewHost {
public:
    virtual ~WebViewHost() = default;

    // 当前系统运行时是否成功启用真实 WebView 后端
    virtual bool available() const = 0;
    virtual std::wstring backendName() const = 0;
    virtual std::wstring statusMessage() const = 0;

    // 同步原生子窗口在父窗口客户区内的完整 DIP 矩形与可视裁剪区（用于滚动/容器裁剪而不压缩网页视口）
    virtual void setBounds(const Rect& dipRect, const Rect& clipDipRect, float dpiScale) = 0;
    virtual void setVisible(bool visible) = 0;

    virtual void navigate(const std::wstring& url) = 0;
    virtual void setHtml(const std::wstring& html) = 0;
    virtual void goBack() = 0;
    virtual void goForward() = 0;
    virtual void reload() = 0;
    virtual void stop() {}
    virtual bool canGoBack() const { return false; }
    virtual bool canGoForward() const { return false; }
    virtual bool isLoading() const { return false; }

    // 替换回调表（支持持久化控制器在视图挂载/卸载期间持续接收导航与状态通知）
    virtual void setCallbacks(WebViewCallbacks callbacks) { (void)callbacks; }

    // 异步获取底层原生 WebView 句柄（Windows 为 ICoreWebView2*，就绪或失败时于 UI 线程回调一次）
    virtual void whenNativeHandleReady(std::function<void(void* nativeHandle)> onReady) {
        if (onReady) onReady(nullptr);
    }

    // JS 执行（可选返回 JSON 结果）、CDP 协议透传与双向消息通信
    virtual void evalJs(const std::wstring& script,
                        std::function<void(const std::wstring& jsonResult)> onResult = {}) = 0;
    virtual void callDevToolsProtocol(
        const std::wstring& method,
        const std::wstring& paramsJson,
        std::function<void(bool ok, const std::wstring& resultOrError)> onResult) {
        (void)method;
        (void)paramsJson;
        if (onResult) onResult(false, L"CDP not supported on this platform");
    }
    virtual void postMessage(const std::wstring& jsonMessage) = 0;

    // 开发者工具、页面缩放与本地目录虚拟域名映射
    virtual void setDevToolsEnabled(bool enabled) { (void)enabled; }
    virtual void openDevTools() {}
    virtual void setZoomFactor(double zoom) { (void)zoom; }
    virtual double zoomFactor() const { return 1.0; }
    virtual void setVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath) {
        (void)hostName;
        (void)folderPath;
    }

    // 快照捕获：同步抓取用于 Airspace 避让瞬间占位，异步抓取用于硬件表面回退补刷
    virtual bool captureSnapshot(WebViewSnapshot* out) = 0;
    virtual void requestAsyncSnapshot() {}

    // ---- 无 Airspace DirectComposition 合成宿主能力（不支持时默认回退 HWND 子窗模式） ----
    virtual bool isCompositionMode() const { return false; }
    virtual void setCornerRadius(float radiusDip) { (void)radiusDip; }
    // 动态同步 WebView 默认底色（暗色模式下防止视口尺寸变更瞬间出现白帧闪烁；transparentBg=true 时忽略）
    virtual void setDefaultBackgroundColor(Color color) { (void)color; }
    // 虚拟视口尺寸仿真（DirectComposition 模式下通过 GPU 矩阵缩放居中呈现，保持页面真实逻辑分辨率与截屏清晰度）
    virtual void setVirtualViewport(const WebViewVirtualViewport& vp) { (void)vp; }
    virtual WebViewVirtualViewport virtualViewport() const { return {}; }
    // 动画过渡帧覆盖当前展示舞台矩形（nullptr 表示恢复 computeWebViewStageLayout 稳态计算）
    virtual void setStageOverride(const WebViewStageLayout* stage) { (void)stage; }
    virtual bool forwardPointerEvent(const InputEvent& ev, const Rect& dipBounds, float dpiScale) {
        (void)ev;
        (void)dipBounds;
        (void)dpiScale;
        return false;
    }
    virtual bool forwardWheelEvent(const InputEvent& ev, const Rect& dipBounds, float dpiScale) {
        (void)ev;
        (void)dipBounds;
        (void)dpiScale;
        return false;
    }
    virtual void setFocusFromHost(bool focus, bool reverse = false, bool programmatic = false) {
        (void)focus;
        (void)reverse;
        (void)programmatic;
    }
};

// 创建平台原生 WebView 宿主（始终返回有效对象；不可用或占位平台上 available()==false）
std::unique_ptr<WebViewHost> createPlatformWebView(Window* parentWindow, const WebViewConfig& cfg,
                                                   WebViewCallbacks callbacks);

}  // namespace el
