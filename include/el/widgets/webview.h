// NativeWebView 声明式组件：原生 WebView2 承载、命令控制器、可编辑工具栏、滚动裁剪与 Airspace 避让。
#pragma once

#include "el/core/composer.h"
#include "el/plat/webview.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace el::ui {

// 外部命令控制器：持久化持有底层 WebViewHost（脱离视图挂载生命周期），支持离线创建、CDP 协议、JS 互操作与多监听者
class WebViewController : public std::enable_shared_from_this<WebViewController> {
    struct CreateKey {};

public:
    explicit WebViewController(CreateKey) {}
    static std::shared_ptr<WebViewController> create() { return std::make_shared<WebViewController>(CreateKey{}); }
    ~WebViewController();

    // 确保底层 WebViewHost 已创建（即使尚未挂载 NativeWebView 也可离屏初始化并运行）
    WebViewHost* ensureHost(Window* parentWindow, const WebViewConfig& cfg = {}, WindowPostToken postToken = {});
    // 使用当前控制器接管网页发起的新窗口请求（自动确保宿主创建并等待原生 WebView 就绪后完成绑定）
    bool acceptNewWindow(const WebViewNewWindowRequest& request,
                         Window* parentWindow,
                         const WebViewConfig& cfg = {},
                         WindowPostToken postToken = {});
    WebViewHost* host() const noexcept { return ownedHost_.get(); }
    void destroyHost();

    // 设置持久化回调（在视图收起或切换会话卸载后依然持续接收 URL/标题/导航状态更新）
    void setPersistentCallbacks(WebViewCallbacks callbacks);
    uint64_t addNavigationListener(
        std::function<void(const std::wstring& url, bool success, int errCode, const std::wstring& errText)> cb);
    void removeNavigationListener(uint64_t listenerId);

    void navigate(const std::wstring& url);
    void setHtml(const std::wstring& html);
    void goBack();
    void goForward();
    void reload();
    void stop();
    void evalJs(const std::wstring& script, std::function<void(const std::wstring& jsonResult)> onResult = {});
    void callDevToolsProtocol(
        const std::wstring& method,
        const std::wstring& paramsJson,
        std::function<void(bool ok, const std::wstring& resultOrError)> onResult);
    void postMessage(const std::wstring& jsonMessage);
    void setZoomFactor(double zoom);
    double zoomFactor() const;
    void setVirtualViewport(const WebViewVirtualViewport& vp);
    WebViewVirtualViewport virtualViewport() const;
    void openDevTools();
    void setVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath);

    bool canGoBack() const;
    bool canGoForward() const;
    bool isLoading() const;
    bool isAvailable() const;
    bool isCompositionMode() const;
    std::wstring backendName() const;
    std::wstring statusMessage() const;
    const std::wstring& currentUrl() const { return currentUrl_; }
    const std::wstring& currentTitle() const { return currentTitle_; }

    // 仅供 NativeWebView 内部按持有者令牌绑定/解绑视口回调，避免旧视图析构误清新视图
    void bindView(const void* viewOwner, WebViewCallbacks viewCallbacks, WindowPostToken postToken = {},
                  std::function<void()> onImperativeContent = {},
                  bool hasNewWindowRequest = false, bool hasNewWindowUrl = false, bool hasWindowClose = false);
    void syncViewCallbacks(const void* viewOwner, bool hasNewWindowRequest, bool hasNewWindowUrl, bool hasWindowClose);
    void unbindView(const void* viewOwner);
    void updateMetadata(const std::wstring* url, const std::wstring* title);

private:
    struct PendingCdpCall {
        std::wstring method;
        std::wstring paramsJson;
        std::function<void(bool, const std::wstring&)> onResult;
    };

    void flushPendingToHost(WebViewHost* target);
    WebViewCallbacks buildMergedCallbacks();
    void refreshHostCallbacks();

    std::unique_ptr<WebViewHost> ownedHost_;
    const void* activeViewOwner_ = nullptr;
    WindowPostToken postToken_{};
    std::function<void()> onImperativeContent_;
    WebViewCallbacks persistentCallbacks_{};
    WebViewCallbacks viewCallbacks_{};
    bool hasViewNewWindowRequest_ = false;
    bool hasViewNewWindowUrl_ = false;
    bool hasViewWindowClose_ = false;
    uint64_t nextNavListenerId_ = 1;
    std::vector<std::pair<
        uint64_t,
        std::function<void(const std::wstring&, bool, int, const std::wstring&)>>>
        navListeners_;
    std::wstring currentUrl_;
    std::wstring currentTitle_;
    double zoomFactor_ = 1.0;
    WebViewVirtualViewport virtualViewport_{};

    // 宿主尚未创建时缓存的待执行指令，创建后自动按序回放
    bool hasPendingUrl_ = false;
    std::wstring pendingUrl_;
    bool hasPendingHtml_ = false;
    std::wstring pendingHtml_;
    bool hasPendingZoom_ = false;
    bool hasPendingVirtualViewport_ = false;
    std::vector<std::pair<std::wstring, std::wstring>> pendingVirtualHosts_;
    std::vector<std::pair<std::wstring, std::function<void(const std::wstring&)>>> pendingScripts_;
    std::vector<PendingCdpCall> pendingCdpCalls_;
    std::vector<std::wstring> pendingMessages_;
};

struct NativeWebViewProps {
    std::wstring_view url{};             // 目标 URL（html 为空且 url 变化时自动 navigate）
    std::wstring_view html{};            // 内联 HTML（非空时优先于 url 渲染，避免两者互相覆盖）
    std::wstring_view userDataDir{};     // 可选 WebView2 用户数据目录
    std::shared_ptr<WebViewController> controller;
    bool visible = true;                 // 控制原生子窗口显隐（非激活保活标签应置 false）
    bool showToolbar = true;             // 显示内建前进/后退/刷新停止/地址栏
    bool editableAddressBar = true;      // 内建地址栏是否允许输入 URL 并回车导航
    bool devTools = false;               // 是否允许开发者工具（可动态切换）
    bool transparentBg = false;          // 是否透明背景（创建时生效）
    double zoomFactor = 1.0;             // 页面缩放系数（0.25 ~ 5.0）
    WebViewVirtualViewport virtualViewport{};  // 虚拟视口仿真尺寸（宽/高 <= 0 表示跟随宿主容器自适应）
    bool airspaceAutoHide = true;        // HWND 兼容模式下浮层相交时自动避让；DComp 合成模式默认无需隐藏
    bool composition = true;             // 硬件 D2D 下优先启用 DirectComposition 无 Airspace 合成宿主
    float cornerRadius = 0.f;            // 活网页圆角裁剪半径（DIP，配合 IDCompositionRectangleClip + punchHole）
    bool scrollToContainer = false;      // true 时滚轮穿透给外层 Scroll 容器而不被网页吞掉
    std::function<void(const std::wstring& url)> onUrlChanged;
    std::function<void(const std::wstring& title)> onTitleChanged;
    std::function<void(bool canGoBack, bool canGoForward, bool loading)> onNavStateChanged;
    std::function<void(const std::wstring& url, int errorCode, const std::wstring& errorMessage)> onNavigationFailed;
    std::function<void(WebViewNewWindowRequest request)> onNewWindowRequest;
    std::function<void(const std::wstring& url)> onNewWindowRequested;
    std::function<void()> onWindowCloseRequested;
    std::function<void(const std::wstring& json)> onMessage;
    std::function<void(bool ready, const std::wstring& status)> onReady;
    std::function<void(bool occluded)> onAirspaceChange;
};

void NativeWebView(const NativeWebViewProps& props, Modifier m = {});

}  // namespace el::ui
