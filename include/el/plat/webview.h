// 原生 WebView 宿主平台接缝（Windows 接入 Edge WebView2，Linux 保留安全占位）。
#pragma once

#include "el/base.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace el {

class Window;
class Surface;
struct InputEvent;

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

struct WebViewCallbacks {
    std::function<void(const std::wstring& url)> onUrlChanged;
    std::function<void(const std::wstring& title)> onTitleChanged;
    std::function<void(const std::wstring& jsonMessage)> onMessage;
    std::function<void(bool ready, const std::wstring& backendStatus)> onReady;
    std::function<void(bool canGoBack, bool canGoForward, bool loading)> onNavStateChanged;
    std::function<void(const std::wstring& url, int errorCode, const std::wstring& errorMessage)> onNavigationFailed;
    std::function<void(const std::wstring& url, bool success, int errorCode, const std::wstring& errorMessage)>
        onNavigationCompleted;
    std::function<void(const std::wstring& url)> onNewWindowRequested;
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
    virtual void setFocusFromHost(bool focus, bool reverse = false) {
        (void)focus;
        (void)reverse;
    }
};

// 创建平台原生 WebView 宿主（始终返回有效对象；不可用或占位平台上 available()==false）
std::unique_ptr<WebViewHost> createPlatformWebView(Window* parentWindow, const WebViewConfig& cfg,
                                                   WebViewCallbacks callbacks);

}  // namespace el
