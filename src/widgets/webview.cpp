// NativeWebView 声明式组件实现：原生 WebView2 宿主绑定、控制器联动、可编辑工具栏、滚动裁剪与帧末 Airspace 避让。
#include "el/widgets/webview.h"

#include "el/core/animation.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/image.h"
#include "el/widgets/button.h"
#include "el/widgets/input.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace el::ui {

WebViewController::~WebViewController() {
    destroyHost();
}

WebViewCallbacks WebViewController::buildMergedCallbacks() {
    std::weak_ptr<WebViewController> weak = weak_from_this();
    WebViewCallbacks merged;
    merged.onUrlChanged = [weak](const std::wstring& u) {
        if (auto self = weak.lock()) {
            self->currentUrl_ = u;
            auto p = self->persistentCallbacks_.onUrlChanged;
            auto v = self->viewCallbacks_.onUrlChanged;
            if (p) p(u);
            if (v) v(u);
        }
    };
    merged.onTitleChanged = [weak](const std::wstring& t) {
        if (auto self = weak.lock()) {
            self->currentTitle_ = t;
            auto p = self->persistentCallbacks_.onTitleChanged;
            auto v = self->viewCallbacks_.onTitleChanged;
            if (p) p(t);
            if (v) v(t);
        }
    };
    merged.onNavStateChanged = [weak](bool b, bool f, bool l) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onNavStateChanged;
            auto v = self->viewCallbacks_.onNavStateChanged;
            if (p) p(b, f, l);
            if (v) v(b, f, l);
        }
    };
    merged.onNavigationFailed = [weak](const std::wstring& u, int code, const std::wstring& err) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onNavigationFailed;
            auto v = self->viewCallbacks_.onNavigationFailed;
            if (p) p(u, code, err);
            if (v) v(u, code, err);
        }
    };
    merged.onNavigationCompleted = [weak](const std::wstring& u, bool ok, int code, const std::wstring& err) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onNavigationCompleted;
            auto v = self->viewCallbacks_.onNavigationCompleted;
            auto listeners = self->navListeners_;
            if (p) p(u, ok, code, err);
            if (v) v(u, ok, code, err);
            for (const auto& [_, fn] : listeners) {
                if (fn) fn(u, ok, code, err);
            }
        }
    };
    if (hasViewNewWindowRequest_ || persistentCallbacks_.onNewWindowRequest) {
        merged.onNewWindowRequest = [weak](WebViewNewWindowRequest req) {
            if (auto self = weak.lock()) {
                // 新窗口接管事件仅单次投递：视图实际绑定回调时优先由视图处理，否则回退持久化回调
                if (self->hasViewNewWindowRequest_ && self->viewCallbacks_.onNewWindowRequest) {
                    auto v = self->viewCallbacks_.onNewWindowRequest;
                    v(std::move(req));
                } else if (auto p = self->persistentCallbacks_.onNewWindowRequest) {
                    p(std::move(req));
                }
            }
        };
    }
    if (hasViewNewWindowUrl_ || persistentCallbacks_.onNewWindowRequested) {
        merged.onNewWindowRequested = [weak](const std::wstring& u) {
            if (auto self = weak.lock()) {
                // 纯 URL 新窗口事件仅单次投递：视图实际绑定回调时优先由视图处理，否则回退持久化回调
                if (self->hasViewNewWindowUrl_ && self->viewCallbacks_.onNewWindowRequested) {
                    auto v = self->viewCallbacks_.onNewWindowRequested;
                    v(u);
                } else if (auto p = self->persistentCallbacks_.onNewWindowRequested) {
                    p(u);
                }
            }
        };
    }
    if (hasViewWindowClose_ || persistentCallbacks_.onWindowCloseRequested) {
        merged.onWindowCloseRequested = [weak]() {
            if (auto self = weak.lock()) {
                if (self->hasViewWindowClose_ && self->viewCallbacks_.onWindowCloseRequested) {
                    auto v = self->viewCallbacks_.onWindowCloseRequested;
                    v();
                } else if (auto p = self->persistentCallbacks_.onWindowCloseRequested) {
                    p();
                }
            }
        };
    }
    merged.onMessage = [weak](const std::wstring& msg) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onMessage;
            auto v = self->viewCallbacks_.onMessage;
            if (p) p(msg);
            if (v) v(msg);
        }
    };
    merged.onReady = [weak](bool ready, const std::wstring& status) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onReady;
            auto v = self->viewCallbacks_.onReady;
            if (p) p(ready, status);
            if (v) v(ready, status);
        }
    };
    merged.onSnapshotUpdated = [weak](WebViewSnapshot snap) {
        if (auto self = weak.lock()) {
            auto p = self->persistentCallbacks_.onSnapshotUpdated;
            auto v = self->viewCallbacks_.onSnapshotUpdated;
            if (p && v) {
                p(snap);
                v(std::move(snap));
            } else if (p) {
                p(std::move(snap));
            } else if (v) {
                v(std::move(snap));
            }
        }
    };
    merged.onMoveFocusOut = [weak](bool forward) {
        if (auto self = weak.lock()) {
            auto v = self->viewCallbacks_.onMoveFocusOut;
            auto p = self->persistentCallbacks_.onMoveFocusOut;
            if (v) v(forward);
            else if (p) p(forward);
        }
    };
    merged.onAcceleratorKey = [weak](int vk, bool ctrl, bool shift, bool alt) {
        if (auto self = weak.lock()) {
            auto v = self->viewCallbacks_.onAcceleratorKey;
            auto p = self->persistentCallbacks_.onAcceleratorKey;
            if (v) v(vk, ctrl, shift, alt);
            else if (p) p(vk, ctrl, shift, alt);
        }
    };
    return merged;
}

void WebViewController::refreshHostCallbacks() {
    if (ownedHost_) {
        ownedHost_->setCallbacks(buildMergedCallbacks());
    }
}

WebViewHost* WebViewController::ensureHost(Window* parentWindow, const WebViewConfig& cfg, WindowPostToken postToken) {
    if (postToken.valid()) postToken_ = std::move(postToken);
    if (ownedHost_) return ownedHost_.get();
    if (!parentWindow) return nullptr;
    ownedHost_ = createPlatformWebView(parentWindow, cfg, buildMergedCallbacks());
    flushPendingToHost(ownedHost_.get());
    return ownedHost_.get();
}

bool WebViewController::acceptNewWindow(const WebViewNewWindowRequest& request,
                                        Window* parentWindow,
                                        const WebViewConfig& cfg,
                                        WindowPostToken postToken) {
    if (!request.valid()) return false;
    // 弹窗由 WebView2 原生接管导航（保留 opener/POST/空白页脚本上下文），清空待回放地址避免重复导航
    hasPendingUrl_ = false;
    pendingUrl_.clear();
    hasPendingHtml_ = false;
    pendingHtml_.clear();
    currentUrl_ = request.url().empty() ? L"about:blank" : request.url();
    WebViewConfig effectiveCfg = cfg;
    if (effectiveCfg.userDataDir.empty() && !request.userDataDir().empty()) {
        effectiveCfg.userDataDir = request.userDataDir();
    }
    WebViewHost* h = ensureHost(parentWindow, effectiveCfg, std::move(postToken));
    if (!h) return false;
    if (onImperativeContent_) onImperativeContent_();
    return request.accept(h);
}

void WebViewController::destroyHost() {
    auto scripts = std::move(pendingScripts_);
    pendingScripts_.clear();
    for (auto& [_, cb] : scripts) {
        if (cb) cb(L"null");
    }
    auto cdps = std::move(pendingCdpCalls_);
    pendingCdpCalls_.clear();
    for (auto& call : cdps) {
        if (call.onResult) call.onResult(false, L"WebViewController destroyed");
    }
    pendingMessages_.clear();
    auto listeners = std::move(navListeners_);
    navListeners_.clear();
    for (auto& [_, fn] : listeners) {
        if (fn) fn(currentUrl_, false, -1, L"WebViewController destroyed");
    }
    activeViewOwner_ = nullptr;
    if (ownedHost_) {
        ownedHost_->setVisible(false);
        ownedHost_.reset();
    }
}

void WebViewController::setPersistentCallbacks(WebViewCallbacks callbacks) {
    persistentCallbacks_ = std::move(callbacks);
    refreshHostCallbacks();
}

uint64_t WebViewController::addNavigationListener(
    std::function<void(const std::wstring& url, bool success, int errCode, const std::wstring& errText)> cb) {
    const uint64_t id = nextNavListenerId_++;
    navListeners_.emplace_back(id, std::move(cb));
    return id;
}

void WebViewController::removeNavigationListener(uint64_t listenerId) {
    navListeners_.erase(
        std::remove_if(navListeners_.begin(), navListeners_.end(),
                       [listenerId](const auto& item) { return item.first == listenerId; }),
        navListeners_.end());
}

void WebViewController::bindView(const void* viewOwner, WebViewCallbacks viewCallbacks, WindowPostToken postToken,
                                 std::function<void()> onImperativeContent,
                                 bool hasNewWindowRequest, bool hasNewWindowUrl, bool hasWindowClose) {
    activeViewOwner_ = viewOwner;
    viewCallbacks_ = std::move(viewCallbacks);
    if (postToken.valid()) postToken_ = std::move(postToken);
    onImperativeContent_ = std::move(onImperativeContent);
    hasViewNewWindowRequest_ = hasNewWindowRequest;
    hasViewNewWindowUrl_ = hasNewWindowUrl;
    hasViewWindowClose_ = hasWindowClose;
    refreshHostCallbacks();
}

void WebViewController::syncViewCallbacks(const void* viewOwner,
                                          bool hasNewWindowRequest,
                                          bool hasNewWindowUrl,
                                          bool hasWindowClose) {
    if (activeViewOwner_ != viewOwner) return;
    if (hasViewNewWindowRequest_ == hasNewWindowRequest &&
        hasViewNewWindowUrl_ == hasNewWindowUrl &&
        hasViewWindowClose_ == hasWindowClose) {
        return;
    }
    hasViewNewWindowRequest_ = hasNewWindowRequest;
    hasViewNewWindowUrl_ = hasNewWindowUrl;
    hasViewWindowClose_ = hasWindowClose;
    refreshHostCallbacks();
}

void WebViewController::unbindView(const void* viewOwner) {
    if (activeViewOwner_ != viewOwner) return;
    activeViewOwner_ = nullptr;
    viewCallbacks_ = {};
    onImperativeContent_ = nullptr;
    hasViewNewWindowRequest_ = false;
    hasViewNewWindowUrl_ = false;
    hasViewWindowClose_ = false;
    refreshHostCallbacks();
    if (ownedHost_) ownedHost_->setVisible(false);
}

void WebViewController::flushPendingToHost(WebViewHost* target) {
    if (!target) return;
    for (const auto& [hostName, folderPath] : pendingVirtualHosts_) {
        target->setVirtualHostMapping(hostName, folderPath);
    }
    pendingVirtualHosts_.clear();

    if (hasPendingZoom_) {
        hasPendingZoom_ = false;
        target->setZoomFactor(zoomFactor_);
    }
    if (hasPendingVirtualViewport_) {
        hasPendingVirtualViewport_ = false;
        target->setVirtualViewport(virtualViewport_);
    }

    // CDP 覆写先于导航回放，确保冷启动首跳即携带目标设备 UA 与触摸能力
    auto cdps = std::move(pendingCdpCalls_);
    pendingCdpCalls_.clear();
    for (auto& call : cdps) callDevToolsProtocol(call.method, call.paramsJson, std::move(call.onResult));

    if (hasPendingHtml_) {
        hasPendingHtml_ = false;
        if (onImperativeContent_) onImperativeContent_();
        target->setHtml(pendingHtml_);
        pendingHtml_.clear();
    } else if (hasPendingUrl_) {
        hasPendingUrl_ = false;
        if (onImperativeContent_) onImperativeContent_();
        target->navigate(pendingUrl_);
        pendingUrl_.clear();
    }

    auto scripts = std::move(pendingScripts_);
    pendingScripts_.clear();
    for (auto& [script, cb] : scripts) evalJs(script, std::move(cb));

    auto messages = std::move(pendingMessages_);
    pendingMessages_.clear();
    for (const auto& msg : messages) target->postMessage(msg);
}

void WebViewController::updateMetadata(const std::wstring* url, const std::wstring* title) {
    if (url) currentUrl_ = *url;
    if (title) currentTitle_ = *title;
}

void WebViewController::navigate(const std::wstring& url) {
    if (url.empty()) return;
    currentUrl_ = url;
    if (WebViewHost* h = host()) {
        if (onImperativeContent_) onImperativeContent_();
        h->navigate(url);
    } else {
        pendingUrl_ = url;
        hasPendingUrl_ = true;
        hasPendingHtml_ = false;
        pendingHtml_.clear();
    }
}

void WebViewController::setHtml(const std::wstring& html) {
    if (WebViewHost* h = host()) {
        if (onImperativeContent_) onImperativeContent_();
        h->setHtml(html);
    } else {
        pendingHtml_ = html;
        hasPendingHtml_ = true;
        hasPendingUrl_ = false;
        pendingUrl_.clear();
    }
}

void WebViewController::goBack() {
    if (WebViewHost* h = host()) h->goBack();
}

void WebViewController::goForward() {
    if (WebViewHost* h = host()) h->goForward();
}

void WebViewController::reload() {
    if (WebViewHost* h = host()) h->reload();
}

void WebViewController::stop() {
    if (WebViewHost* h = host()) h->stop();
}

void WebViewController::evalJs(const std::wstring& script,
                               std::function<void(const std::wstring& jsonResult)> onResult) {
    if (script.empty()) {
        if (onResult) onResult(L"null");
        return;
    }
    if (WebViewHost* h = host()) {
        if (!onResult) {
            h->evalJs(script, {});
            return;
        }
        // 通过 WindowPostToken 切回窗口帧上下文，投递失败时直接同步回调避免调用方永久挂起
        const WindowPostToken tok = postToken_.valid() ? postToken_ : currentWindowPostToken();
        if (tok.valid()) {
            h->evalJs(script, [tok, cb = std::move(onResult)](const std::wstring& res) {
                if (!postToWindow(tok, [cb, res] { cb(res); }, PostScope::CallbackOnly)) {
                    cb(res);
                }
            });
        } else {
            h->evalJs(script, std::move(onResult));
        }
    } else {
        pendingScripts_.emplace_back(script, std::move(onResult));
    }
}

void WebViewController::callDevToolsProtocol(
    const std::wstring& method,
    const std::wstring& paramsJson,
    std::function<void(bool ok, const std::wstring& resultOrError)> onResult) {
    if (method.empty()) {
        if (onResult) onResult(false, L"CDP method is empty");
        return;
    }
    if (WebViewHost* h = host()) {
        h->callDevToolsProtocol(method, paramsJson, std::move(onResult));
    } else {
        pendingCdpCalls_.push_back(PendingCdpCall{ method, paramsJson, std::move(onResult) });
    }
}

void WebViewController::postMessage(const std::wstring& jsonMessage) {
    if (jsonMessage.empty()) return;
    if (WebViewHost* h = host()) {
        h->postMessage(jsonMessage);
    } else {
        pendingMessages_.push_back(jsonMessage);
    }
}

void WebViewController::setZoomFactor(double zoom) {
    zoomFactor_ = std::clamp(zoom, 0.25, 5.0);
    if (WebViewHost* h = host()) {
        h->setZoomFactor(zoomFactor_);
    } else {
        hasPendingZoom_ = true;
    }
}

double WebViewController::zoomFactor() const {
    return host() ? host()->zoomFactor() : zoomFactor_;
}

void WebViewController::setVirtualViewport(const WebViewVirtualViewport& vp) {
    virtualViewport_ = vp;
    if (WebViewHost* h = host()) {
        h->setVirtualViewport(virtualViewport_);
    } else {
        hasPendingVirtualViewport_ = true;
    }
}

WebViewVirtualViewport WebViewController::virtualViewport() const {
    return host() ? host()->virtualViewport() : virtualViewport_;
}

void WebViewController::openDevTools() {
    if (WebViewHost* h = host()) h->openDevTools();
}

void WebViewController::setVirtualHostMapping(const std::wstring& hostName, const std::wstring& folderPath) {
    if (hostName.empty() || folderPath.empty()) return;
    if (WebViewHost* h = host()) {
        h->setVirtualHostMapping(hostName, folderPath);
    } else {
        pendingVirtualHosts_.emplace_back(hostName, folderPath);
    }
}

bool WebViewController::canGoBack() const { return host() ? host()->canGoBack() : false; }
bool WebViewController::canGoForward() const { return host() ? host()->canGoForward() : false; }
bool WebViewController::isLoading() const { return host() ? host()->isLoading() : false; }
bool WebViewController::isAvailable() const { return host() ? host()->available() : false; }
bool WebViewController::isCompositionMode() const { return host() ? host()->isCompositionMode() : false; }
std::wstring WebViewController::backendName() const { return host() ? host()->backendName() : std::wstring{}; }
std::wstring WebViewController::statusMessage() const { return host() ? host()->statusMessage() : std::wstring{}; }

namespace {

enum class ContentSource : uint8_t { None, Url, Html, Imperative };

struct WebViewHolder : std::enable_shared_from_this<WebViewHolder> {
    std::unique_ptr<WebViewHost> localHost;
    std::shared_ptr<WebViewController> boundController;
    uint64_t nativeSyncId = 0;

    WebViewHost* activeHost() const noexcept {
        return boundController ? boundController->host() : localHost.get();
    }

    // Props 驱动的内容来源追踪（彻底杜绝同时传 url 与 html 时反复互相覆盖）
    ContentSource contentSource = ContentSource::None;
    std::wstring lastPropUrl;
    std::wstring lastPropHtml;
    std::wstring displayUrl;
    std::wstring lastError;
    double lastPropZoom = 1.0;
    WebViewVirtualViewport lastPropVirtualViewport{};

    // 绘制期采集与帧末同步状态
    bool visibleProp = true;
    bool airspaceAutoHide = true;
    bool scrollToContainer = false;
    float cornerRadius = 0.f;
    bool occluded = false;
    uint64_t lastPaintedEpoch = 0;
    size_t lastOccluderMark = 0;
    int lastOverlayIndex = -1;
    Rect lastWindowBounds{};
    Rect lastWindowClip{};
    float lastDpiScale = 1.f;
    uint32_t paddingClickToken = 0;
    ImageHandle snapshotHandle{};
    // 虚拟视口切换平滑缩放过渡态（零 compose，绘制期双轴居中临界阻尼弹簧 + 物理像素对齐 + 帧末 DComp 同帧锁相）
    bool hasStageState = false;
    bool stageAnimating = false;
    WebViewVirtualViewport lastAnimViewport{};
    float animStageW = 0.f;       // 居中舞台当前宽（DIP），左右边距由 (r.w - w) * 0.5 对称推导，消除四轴异时落定抖动
    float animStageH = 0.f;       // 居中舞台当前高（DIP），上下边距由 (r.h - h) * 0.5 对称推导
    float velStageW = 0.f;
    float velStageH = 0.f;
    float animEmulatedT = 0.f;    // 0 = 满铺自适应，1 = 居中虚拟舞台（平滑淡入阴影与圆角）
    float velEmulatedT = 0.f;
    float lastStageRadius = 0.f;  // 记住仿真态圆角半径，退回自适应时同步按 animEmulatedT 平滑收敛至 0
    double lastStageAnimMs = 0.0;
    WebViewStageLayout activeStageWindow{};

    std::function<void(const std::wstring&)> onUrlChanged;
    std::function<void(const std::wstring&)> onTitleChanged;
    std::function<void(bool, bool, bool)> onNavStateChanged;
    std::function<void(const std::wstring&, int, const std::wstring&)> onNavigationFailed;
    std::function<void(WebViewNewWindowRequest)> onNewWindowRequest;
    std::function<void(const std::wstring&)> onNewWindowRequested;
    std::function<void()> onWindowCloseRequested;
    std::function<void(const std::wstring&)> onMessage;
    std::function<void(bool, const std::wstring&)> onReady;
    std::function<void(bool)> onAirspaceChange;
    bool lastLocalHasNewWindowRequest = false;
    bool lastLocalHasNewWindowUrl = false;
    bool lastLocalHasWindowClose = false;

    void clearSnapshot() {
        if (snapshotHandle.valid()) {
            if (ImageStore* s = imagesOrNull()) s->release(snapshotHandle);
            snapshotHandle = {};
        }
    }

    void replaceSnapshot(const WebViewSnapshot& snap) {
        if (!snap.valid()) return;
        clearSnapshot();
        if (ImageStore* store = imagesOrNull()) {
            snapshotHandle = store->createRgba(snap.width, snap.height, snap.width * 4, snap.rgba.data());
        }
    }

    // 在每帧 paintAll 末尾执行：未参与本帧绘制的节点（滚出视口/opacity=0/非激活标签）自动隐藏
    void syncAtFrameEnd(uint64_t paintEpoch) {
        WebViewHost* h = activeHost();
        if (!h) return;
        const bool paintedThisFrame = (lastPaintedEpoch == paintEpoch);
        const Rect vis = lastWindowBounds.intersect(lastWindowClip);
        const bool canShow = paintedThisFrame && visibleProp && vis.w >= 2.f && vis.h >= 2.f &&
                             vis.x > -10000.f && vis.y > -10000.f;
        // DirectComposition 合成模式下浮层直接叠在活网页上方，无需隐藏 WebView 或切回静态快照
        const bool nextOccluded = canShow && airspaceAutoHide && !h->isCompositionMode() &&
                                  hasPaintOccluderIntersecting(vis, lastOccluderMark, lastOverlayIndex);

        if (nextOccluded != occluded) {
            occluded = nextOccluded;
            if (occluded && h->available()) {
                WebViewSnapshot snap;
                if (h->captureSnapshot(&snap) && snap.valid()) {
                    replaceSnapshot(snap);
                } else {
                    // 同步抓图不可用时触发异步 CapturePreview 补刷快照底图
                    h->requestAsyncSnapshot();
                }
            }
            requestRedraw();
            if (onAirspaceChange) {
                postDelayed(0.0, [weak = weak_from_this(), nextOccluded] {
                    if (auto p = weak.lock(); p && p->onAirspaceChange) p->onAirspaceChange(nextOccluded);
                });
            }
        }

        if (canShow) {
            h->setStageOverride(stageAnimating ? &activeStageWindow : nullptr);
            h->setBounds(lastWindowBounds, lastWindowClip, lastDpiScale);
        } else {
            h->setStageOverride(nullptr);
        }
        h->setVisible(canShow && h->available() && !occluded);
    }

    ~WebViewHolder() {
        unregisterNativeSurfaceSync(nativeSyncId);
        clearSnapshot();
        if (boundController) {
            boundController->unbindView(this);
        }
        if (localHost) localHost->setVisible(false);
    }
};

struct WebViewVisual : VisualBase {
    std::shared_ptr<WebViewHolder> holder;
    float cornerRadius = 0.f;
    bool hasToolbar = false;
};

struct WebViewToolbarVisual : VisualBase {
    Color bg;
    Color border;
    float topRadius = 0.f;
};

void drawWebViewToolbarBg(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const WebViewToolbarVisual*>(raw);
    if (v.bounds.empty()) return;
    const Corners radii{ v.topRadius, v.topRadius, 0.f, 0.f };
    c.fillRoundRect(v.bounds, radii, v.bg);
    c.strokeRoundRect(v.bounds, radii, v.border, 1.f);
}

void drawWebViewSurface(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const WebViewVisual*>(raw);
    const Rect r = v.bounds;
    WebViewHost* host = v.holder ? v.holder->activeHost() : nullptr;
    if (!v.holder || !host) return;
    auto& h = *v.holder;

    // 记录窗口坐标系下的真实位置、祖先裁剪区与遮挡基准序号，由帧末 syncAtFrameEnd 统一同步子 HWND / DComp 槽位
    h.lastPaintedEpoch = currentPaintEpoch();
    h.lastOccluderMark = currentPaintOccluderCount();
    h.lastOverlayIndex = currentPaintOverlayIndex();
    h.lastWindowBounds = mapPaintRectToWindow(r);
    h.lastWindowClip = currentPaintClipRect();
    h.lastDpiScale = c.dpiScale();

    if (r.empty()) return;
    // 无 Airspace 合成宿主：仅当 WebView 可见时在预乘 UI 层按圆角精准挖洞透出底层活网页，其余区域保持实底 ClearType
    if (h.visibleProp && host->available() && host->isCompositionMode()) {
        const WebViewVirtualViewport vp = host->virtualViewport();
        const WebViewStageLayout targetSt = computeWebViewStageLayout(r, vp);
        const float targetW = targetSt.stageDip.w;
        const float targetH = targetSt.stageDip.h;
        const float targetEmulatedT = targetSt.emulated ? 1.f : 0.f;

        if (!h.hasStageState) {
            h.hasStageState = true;
            h.lastAnimViewport = vp;
            h.animStageW = targetW;
            h.animStageH = targetH;
            h.animEmulatedT = targetEmulatedT;
            h.stageAnimating = false;
            h.lastStageAnimMs = 0.0;
        } else if (vp != h.lastAnimViewport) {
            h.lastAnimViewport = vp;
            if (isReducedMotion()) {
                h.animStageW = targetW;
                h.animStageH = targetH;
                h.animEmulatedT = targetEmulatedT;
                h.velStageW = h.velStageH = h.velEmulatedT = 0.f;
                h.stageAnimating = false;
                h.lastStageAnimMs = 0.0;
            } else {
                h.stageAnimating = true;
                h.lastStageAnimMs = 0.0;
            }
        }

        if (h.stageAnimating) {
            const double nowMs = animationNowMs();
            // 首帧按 8.3ms 轻起步避免 16ms 跳步，后续帧夹在 [1, 33.3]ms 抵消浏览器异步重排带来的帧间隔抖动
            const float dtSec = (h.lastStageAnimMs > 0.0
                                     ? static_cast<float>(std::clamp(nowMs - h.lastStageAnimMs, 1.0, 33.3))
                                     : 8.33f) / 1000.f;
            h.lastStageAnimMs = nowMs;
            // 仅对宽/高做双轴对称弹簧并收紧止步阈值（0.05 DIP / 1.0 DIP/s），彻底消除左右边先后停步造成的偏斜抖动
            const SpringSpec geomSpec = SpringSpec::fromResponse(0.24f, 1.0f, 0.05f, 1.0f);
            const SpringSpec fadeSpec = SpringSpec::fromResponse(0.24f, 1.0f, 0.004f, 0.04f);
            auto stepF = [&](float& val, float& vel, float target, const SpringSpec& sp) -> bool {
                SpringState st{ val, vel };
                const bool moving = st.step(target, sp, dtSec);
                val = st.value;
                vel = moving ? st.velocity : 0.f;
                return moving;
            };
            bool moving = false;
            moving |= stepF(h.animStageW, h.velStageW, targetW, geomSpec);
            moving |= stepF(h.animStageH, h.velStageH, targetH, geomSpec);
            moving |= stepF(h.animEmulatedT, h.velEmulatedT, targetEmulatedT, fadeSpec);
            h.animStageW = std::clamp(h.animStageW, 2.f, std::max(2.f, r.w));
            h.animStageH = std::clamp(h.animStageH, 2.f, std::max(2.f, r.h));
            h.animEmulatedT = std::clamp(h.animEmulatedT, 0.f, 1.f);
            h.stageAnimating = moving;
            // 过渡期走整窗重绘以确保帧末 nativeSurfaces_（syncAtFrameEnd）每帧锁相提交 DComp 变换
            if (moving) requestRedraw();
            else h.lastStageAnimMs = 0.0;
        } else {
            h.animStageW = targetW;
            h.animStageH = targetH;
            h.animEmulatedT = targetEmulatedT;
        }

        // 将舞台四边统一对齐至物理像素网格，消除 1px 边框亚像素闪烁及 UI 挖洞与底层 DComp Visual 间的 ±0.5px 错缝
        const float dpi = std::max(1.f, c.dpiScale());
        auto snapPx = [dpi](float v) { return std::round(v * dpi) / dpi; };
        const float sx0 = std::clamp(snapPx(r.x + (r.w - h.animStageW) * 0.5f), r.x, r.right() - 2.f);
        const float sy0 = std::clamp(snapPx(r.y + (r.h - h.animStageH) * 0.5f), r.y, r.bottom() - 2.f);
        const float sx1 = std::clamp(snapPx(r.x + (r.w + h.animStageW) * 0.5f), sx0 + 2.f, r.right());
        const float sy1 = std::clamp(snapPx(r.y + (r.h + h.animStageH) * 0.5f), sy0 + 2.f, r.bottom());
        const Rect curStage =
            (h.stageAnimating || targetSt.emulated) ? Rect{ sx0, sy0, sx1 - sx0, sy1 - sy0 } : targetSt.stageDip;

        const float logicalW = vp.active() ? static_cast<float>(vp.width) : std::max(1.f, r.w);
        const float logicalH = vp.active() ? static_cast<float>(vp.height) : std::max(1.f, r.h);
        // 过渡期按当前舞台宽度等比缩放（fit-width），保证网页横向内容完整不裁切、缩放观感自然；
        // 当宽屏展开瞬间高度存在临时富余时，以主题页面底色承托并仅在活网页覆盖区挖洞，杜绝透明露底
        const float curScale = h.stageAnimating
                                   ? std::max(0.05f, curStage.w / logicalW)
                                   : targetSt.displayScale;
        const float coveredH = h.stageAnimating
                                   ? std::clamp(snapPx(logicalH * curScale), 2.f, curStage.h)
                                   : curStage.h;
        const bool hasBottomSlack = (curStage.h - coveredH) > 0.5f;
        const Rect coveredRect{ curStage.x, curStage.y, curStage.w, coveredH };
        h.activeStageWindow = WebViewStageLayout{
            mapPaintRectToWindow(coveredRect),
            curScale,
            targetSt.emulated || h.animEmulatedT > 0.01f,
        };

        const float rad = std::max(0.f, v.cornerRadius);
        if (targetSt.emulated) h.lastStageRadius = rad;
        const Corners outerRadii = v.hasToolbar ? Corners{ 0.f, 0.f, rad, rad } : Corners(0.f);
        // 奇数物理像素线宽（如 100% DPI 下 1px）内缩半物理像素落于像素中心，彻底杜绝移动期描边粗细闪烁
        const bool oddStrokePx = (static_cast<int>(std::lround(dpi)) % 2) != 0;
        const float strokeInset = oddStrokePx ? (0.5f / dpi) : 0.f;
        const Rect strokeRect = (strokeInset > 0.f && curStage.w > 2.f && curStage.h > 2.f)
                                    ? curStage.inset(strokeInset)
                                    : curStage;
        if (h.animEmulatedT > 0.01f || hasBottomSlack) {
            // 虚拟视口居中舞台：绘制柔和底板、过渡阴影与边框，仅在活网页覆盖矩形内挖洞透出 GPU 缩放后的活网页
            if (h.animEmulatedT > 0.01f) {
                const Color stageBg = (Theme::current().dark() ? Color(0xFF0C0F17u) : Color(0xFFEEF2F7u))
                                          .withAlpha(h.animEmulatedT);
                c.fillRoundRect(r, outerRadii, stageBg);
                if (v.hasToolbar) {
                    c.strokeRoundRect(r, outerRadii,
                                      Tok::color(Tk::kColorBorderLight).scaleAlpha(h.animEmulatedT), 1.f);
                }
            }
            const float targetCardRad = targetSt.emulated ? rad : h.lastStageRadius;
            const float effRad = v.hasToolbar ? rad : (targetCardRad * h.animEmulatedT);
            const float topRad = v.hasToolbar ? (rad * h.animEmulatedT) : effRad;
            const Corners stageRadii{ topRad, topRad, effRad, effRad };
            if (h.animEmulatedT > 0.01f) {
                // 阴影 9-slice 瓦片复用稳态圆角并仅做透明度渐变，避免过渡期逐帧重建高斯模糊位图引发掉帧
                const Color shadowCol = (Theme::current().dark() ? Color(0x52000000u) : Color(0x1E0F172Au))
                                            .withAlpha((Theme::current().dark() ? 0.32f : 0.12f) * h.animEmulatedT);
                c.drawShadow(curStage, targetCardRad, 14.f, 0.f, 4.f, shadowCol, true);
            }
            if (hasBottomSlack) {
                c.fillRoundRect(curStage, stageRadii, Tok::color(Tk::kColorBgPage));
                c.punchHole(coveredRect, Corners{ topRad, topRad, 0.f, 0.f }, 1.f);
            } else {
                c.punchHole(curStage, stageRadii, 1.f);
            }
            c.strokeRoundRect(strokeRect, stageRadii,
                              h.animEmulatedT > 0.01f ? Tok::color(Tk::kColorBorderBase)
                                                      : Tok::color(Tk::kColorBorderLight),
                              1.f);
            return;
        }
        c.punchHole(curStage, outerRadii, 1.f);
        if (rad > 0.f) {
            c.strokeRoundRect(strokeRect, outerRadii, Tok::color(Tk::kColorBorderLight), 1.f);
        }
        return;
    }

    const Color bg = Tok::color(Tk::kColorBgCard);
    c.fillRect(r, bg);

    // 真实 WebView2 正常显示时不绘制任何占位卡片，避免加载闪屏
    if (host->available() && !h.occluded) return;

    if (h.occluded && h.snapshotHandle.valid()) {
        if (ImageStore* store = imagesOrNull()) {
            const ImageRef img = store->acquireHandle(h.snapshotHandle);
            if (img.valid()) {
                c.drawImage(img, r, Rect{}, 1.f);
                return;
            }
        }
    }

    // 初始化中、加载失败或占位平台下显示居中状态提示
    FontSpec bodyF = Tok::font(Tk::kFontBase);
    bodyF.size = Tok::number(Tk::kFontSizeSm);
    bodyF.lineHeight = 0.f;
    const std::wstring msg = h.occluded ? L"" : (!h.lastError.empty() ? h.lastError : host->statusMessage());
    if (!msg.empty()) {
        paintText(c, msg, bodyF, r, Tok::color(Tk::kColorTextPlaceholder), Align::Center, true, true);
    }
}

WebViewCallbacks makeHolderViewCallbacks(const std::shared_ptr<WebViewHolder>& h,
                                         State<uint64_t> uiRev,
                                         State<std::wstring> addressDraft,
                                         State<bool> addressFocused,
                                         const WindowPostToken& winTok,
                                         bool includeNewWindowRequest,
                                         bool includeNewWindowUrl,
                                         bool includeWindowClose) {
    WebViewCallbacks cbs;
    cbs.onUrlChanged = [weak = std::weak_ptr<WebViewHolder>(h), uiRev, addressDraft, addressFocused, winTok](
                           const std::wstring& u) {
        postToWindow(
            winTok,
            [weak, uiRev, addressDraft, addressFocused, u] {
                if (auto hp = weak.lock()) {
                    // 内联 HTML 导航会触发 WebView2 内部 data:text/html;base64 URL，地址栏统一收敛为可读标识
                    const std::wstring shownUrl = (u.rfind(L"data:text/html", 0) == 0) ? L"about:srcdoc" : u;
                    hp->displayUrl = shownUrl;
                    hp->lastError.clear();
                    if (hp->boundController) hp->boundController->updateMetadata(&u, nullptr);
                    if (addressDraft.valid() && (!addressFocused.valid() || !addressFocused.peek())) {
                        addressDraft.set(shownUrl);
                    }
                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                    if (hp->onUrlChanged) hp->onUrlChanged(u);
                }
            },
            PostScope::Recompose);
    };
    cbs.onTitleChanged = [weak = std::weak_ptr<WebViewHolder>(h), winTok](const std::wstring& title) {
        postToWindow(
            winTok,
            [weak, title] {
                if (auto hp = weak.lock()) {
                    if (hp->boundController) hp->boundController->updateMetadata(nullptr, &title);
                    if (hp->onTitleChanged) hp->onTitleChanged(title);
                }
            },
            PostScope::Recompose);
    };
    cbs.onNavStateChanged = [weak = std::weak_ptr<WebViewHolder>(h), uiRev, winTok](bool b, bool f, bool l) {
        postToWindow(
            winTok,
            [weak, uiRev, b, f, l] {
                if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                if (auto hp = weak.lock(); hp && hp->onNavStateChanged) hp->onNavStateChanged(b, f, l);
            },
            PostScope::Recompose);
    };
    cbs.onNavigationFailed = [weak = std::weak_ptr<WebViewHolder>(h), uiRev, winTok](
                                 const std::wstring& url, int code, const std::wstring& err) {
        postToWindow(
            winTok,
            [weak, uiRev, url, code, err] {
                if (auto hp = weak.lock()) {
                    hp->lastError = err;
                    if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                    if (hp->onNavigationFailed) hp->onNavigationFailed(url, code, err);
                }
            },
            PostScope::Recompose);
    };
    if (includeNewWindowRequest) {
        cbs.onNewWindowRequest = [weak = std::weak_ptr<WebViewHolder>(h), winTok](WebViewNewWindowRequest req) {
            postToWindow(
                winTok,
                [weak, req = std::move(req)]() mutable {
                    if (auto hp = weak.lock(); hp && hp->onNewWindowRequest) {
                        hp->onNewWindowRequest(std::move(req));
                    }
                },
                PostScope::Recompose);
        };
    }
    if (includeNewWindowUrl) {
        cbs.onNewWindowRequested = [weak = std::weak_ptr<WebViewHolder>(h), winTok](const std::wstring& url) {
            postToWindow(
                winTok,
                [weak, url] {
                    if (auto hp = weak.lock(); hp && hp->onNewWindowRequested) hp->onNewWindowRequested(url);
                },
                PostScope::Recompose);
        };
    }
    if (includeWindowClose) {
        cbs.onWindowCloseRequested = [weak = std::weak_ptr<WebViewHolder>(h), winTok]() {
            postToWindow(
                winTok,
                [weak] {
                    if (auto hp = weak.lock(); hp && hp->onWindowCloseRequested) hp->onWindowCloseRequested();
                },
                PostScope::Recompose);
        };
    }
    cbs.onMessage = [weak = std::weak_ptr<WebViewHolder>(h), winTok](const std::wstring& msg) {
        postToWindow(
            winTok,
            [weak, msg] {
                if (auto hp = weak.lock(); hp && hp->onMessage) hp->onMessage(msg);
            },
            PostScope::CallbackOnly);
    };
    cbs.onReady = [weak = std::weak_ptr<WebViewHolder>(h), uiRev, winTok](bool ready, const std::wstring& status) {
        postToWindow(
            winTok,
            [weak, uiRev, ready, status] {
                if (uiRev.valid()) uiRev.set(uiRev.peek() + 1);
                if (auto hp = weak.lock(); hp && hp->onReady) hp->onReady(ready, status);
            },
            PostScope::Recompose);
    };
    cbs.onSnapshotUpdated = [weak = std::weak_ptr<WebViewHolder>(h), winTok](WebViewSnapshot snap) {
        auto sharedSnap = std::make_shared<WebViewSnapshot>(std::move(snap));
        postToWindow(
            winTok,
            [weak, sharedSnap] {
                if (auto hp = weak.lock()) {
                    hp->replaceSnapshot(*sharedSnap);
                    requestRedraw();
                }
            },
            PostScope::RedrawOnly);
    };
    cbs.onMoveFocusOut = [winTok](bool forward) {
        postToWindow(
            winTok,
            [forward] { moveFocusInCurrentView(forward ? 1 : -1); },
            PostScope::CallbackOnly);
    };
    cbs.onAcceleratorKey = [winTok](int vk, bool ctrl, bool shift, bool alt) {
        postToWindow(
            winTok,
            [vk, ctrl, shift, alt] { dispatchKeyInCurrentView(vk, ctrl, shift, alt); },
            PostScope::CallbackOnly);
    };
    return cbs;
}

}  // namespace

void NativeWebView(const NativeWebViewProps& props, Modifier m) {
    auto uiRev = UseState<uint64_t>(0);
    (void)uiRev.get();
    auto addressDraft = UseState<std::wstring>(std::wstring(props.url));
    auto addressFocused = UseState<bool>(false);

    const WindowPostToken winTok = currentWindowPostToken();
    WebViewConfig cfg;
    cfg.devTools = props.devTools;
    cfg.transparentBg = props.transparentBg;
    cfg.zoomFactor = props.zoomFactor;
    cfg.userDataDir.assign(props.userDataDir);
    cfg.surface = currentSurfaceOrNull();
    cfg.preferComposition = props.composition;

    const bool hasViewNewWinReq = static_cast<bool>(props.onNewWindowRequest);
    const bool hasViewNewWinUrl = static_cast<bool>(props.onNewWindowRequested);
    const bool hasViewWinClose = static_cast<bool>(props.onWindowCloseRequested);

    auto holder = UseMemo<std::shared_ptr<WebViewHolder>>(1, [&] {
        auto h = std::make_shared<WebViewHolder>();
        h->lastPropZoom = props.zoomFactor;
        if (!props.controller) {
            h->lastLocalHasNewWindowRequest = hasViewNewWinReq;
            h->lastLocalHasNewWindowUrl = hasViewNewWinUrl;
            h->lastLocalHasWindowClose = hasViewWinClose;
            h->localHost = createPlatformWebView(
                currentWindow(), cfg,
                makeHolderViewCallbacks(h, uiRev, addressDraft, addressFocused, winTok,
                                        hasViewNewWinReq, hasViewNewWinUrl, hasViewWinClose));
        }
        h->nativeSyncId = registerNativeSurfaceSync([weak = std::weak_ptr<WebViewHolder>(h)](uint64_t epoch) {
            if (auto hp = weak.lock()) hp->syncAtFrameEnd(epoch);
        });
        return h;
    });

    // 刷新回调、可见性与动态配置
    holder->onUrlChanged = props.onUrlChanged;
    holder->onTitleChanged = props.onTitleChanged;
    holder->onNavStateChanged = props.onNavStateChanged;
    holder->onNavigationFailed = props.onNavigationFailed;
    holder->onNewWindowRequest = props.onNewWindowRequest;
    holder->onNewWindowRequested = props.onNewWindowRequested;
    holder->onWindowCloseRequested = props.onWindowCloseRequested;
    holder->onMessage = props.onMessage;
    holder->onReady = props.onReady;
    holder->onAirspaceChange = props.onAirspaceChange;
    holder->visibleProp = props.visible;
    holder->airspaceAutoHide = props.airspaceAutoHide;
    holder->scrollToContainer = props.scrollToContainer;
    float effectiveRadius = std::max(0.f, props.cornerRadius);
    if (effectiveRadius <= 0.f && (m.set & kModRadius) != 0 && m.corner > 0.f) {
        effectiveRadius = m.corner;
    }
    holder->cornerRadius = effectiveRadius;

    if (holder->boundController != props.controller) {
        if (holder->boundController) {
            holder->boundController->unbindView(holder.get());
        }
        holder->boundController = props.controller;
        holder->lastPropVirtualViewport = {};
        if (holder->boundController) {
            holder->localHost.reset();
            holder->boundController->ensureHost(currentWindow(), cfg, winTok);
            holder->boundController->bindView(
                holder.get(),
                makeHolderViewCallbacks(holder, uiRev, addressDraft, addressFocused, winTok, true, true, true), winTok,
                [weak = std::weak_ptr<WebViewHolder>(holder)] {
                    if (auto hp = weak.lock()) {
                        hp->contentSource = ContentSource::Imperative;
                        hp->lastError.clear();
                    }
                },
                hasViewNewWinReq, hasViewNewWinUrl, hasViewWinClose);
            // 复挂持久化 Controller 时以当前 props.url 作为基线，防止规范化差异导致冗余重载
            if (!holder->boundController->currentUrl().empty()) {
                holder->displayUrl = holder->boundController->currentUrl();
                holder->lastPropUrl.assign(props.url);
                holder->contentSource = ContentSource::Imperative;
            }
        } else if (!holder->localHost) {
            holder->lastLocalHasNewWindowRequest = hasViewNewWinReq;
            holder->lastLocalHasNewWindowUrl = hasViewNewWinUrl;
            holder->lastLocalHasWindowClose = hasViewWinClose;
            holder->localHost = createPlatformWebView(
                currentWindow(), cfg,
                makeHolderViewCallbacks(holder, uiRev, addressDraft, addressFocused, winTok,
                                        hasViewNewWinReq, hasViewNewWinUrl, hasViewWinClose));
        }
    } else if (holder->boundController) {
        holder->boundController->syncViewCallbacks(holder.get(), hasViewNewWinReq, hasViewNewWinUrl, hasViewWinClose);
    } else if (holder->localHost &&
               (holder->lastLocalHasNewWindowRequest != hasViewNewWinReq ||
                holder->lastLocalHasNewWindowUrl != hasViewNewWinUrl ||
                holder->lastLocalHasWindowClose != hasViewWinClose)) {
        holder->lastLocalHasNewWindowRequest = hasViewNewWinReq;
        holder->lastLocalHasNewWindowUrl = hasViewNewWinUrl;
        holder->lastLocalHasWindowClose = hasViewWinClose;
        holder->localHost->setCallbacks(makeHolderViewCallbacks(
            holder, uiRev, addressDraft, addressFocused, winTok,
            hasViewNewWinReq, hasViewNewWinUrl, hasViewWinClose));
    }

    WebViewHost* host = holder->activeHost();
    if (host) {
        if (!props.visible) host->setVisible(false);
        host->setDevToolsEnabled(props.devTools);
        host->setDefaultBackgroundColor(Tok::color(Tk::kColorBgPage));
        // 带顶栏且非虚拟舞台模式时，顶边紧贴工具栏应保持直角，底边圆角由顶层预乘 punchHole 精准抗锯齿裁剪
        const float clipRadius = (props.showToolbar && !props.virtualViewport.active()) ? 0.f : holder->cornerRadius;
        host->setCornerRadius(clipRadius);
        if (std::fabs(props.zoomFactor - holder->lastPropZoom) > 1e-3) {
            holder->lastPropZoom = props.zoomFactor;
            host->setZoomFactor(props.zoomFactor);
        }
        if (props.virtualViewport != holder->lastPropVirtualViewport) {
            holder->lastPropVirtualViewport = props.virtualViewport;
            if (holder->boundController) {
                holder->boundController->setVirtualViewport(props.virtualViewport);
            } else {
                host->setVirtualViewport(props.virtualViewport);
            }
        }

        // 内容来源互斥同步：html 非空时优先渲染内联 HTML；html 为空时渲染 url，避免同时传入两者循环重载
        if (!props.html.empty()) {
            const bool htmlChanged = (holder->lastPropHtml != props.html);
            if (htmlChanged || holder->contentSource == ContentSource::None ||
                holder->contentSource == ContentSource::Url) {
                holder->lastPropHtml.assign(props.html);
                holder->contentSource = ContentSource::Html;
                holder->lastError.clear();
                holder->displayUrl = !props.url.empty() ? std::wstring(props.url) : L"about:srcdoc";
                if (!addressFocused.peek()) addressDraft.set(holder->displayUrl);
                host->setHtml(holder->lastPropHtml);
            }
        } else if (!props.url.empty()) {
            const bool urlChanged = (holder->lastPropUrl != props.url);
            if (urlChanged || holder->contentSource == ContentSource::None ||
                holder->contentSource == ContentSource::Html) {
                holder->lastPropUrl.assign(props.url);
                holder->displayUrl = holder->lastPropUrl;
                holder->contentSource = ContentSource::Url;
                holder->lastError.clear();
                if (!addressFocused.peek()) addressDraft.set(holder->displayUrl);
                host->navigate(holder->lastPropUrl);
            }
        }
    }

    Modifier rootMod = std::move(m);
    // 外层 Column 剥离 radius，避免 clipContent + radius 触发 D2D PushLayer 离屏层吞掉 punchHole 透明挖洞
    rootMod.set &= ~kModRadius;
    rootMod.corner = 0.f;
    rootMod.clipContent();

    Column(std::move(rootMod), [&] {
        if (props.showToolbar) {
            const bool canBack = host && host->canGoBack();
            const bool canFwd = host && host->canGoForward();
            const bool loading = host && host->isLoading();

            auto tbVis = std::make_shared<WebViewToolbarVisual>();
            tbVis->bg = Theme::current().dark() ? Color(0xFF151822u) : Color(0xFFF6F8FCu);
            tbVis->border = Tok::color(Tk::kColorBorderLight);
            tbVis->topRadius = holder->cornerRadius;

            EmitSpec tbSpec;
            tbSpec.kind = ComponentKind::Box;
            tbSpec.layout = LayoutKind::Row;
            tbSpec.visual = tbVis;
            tbSpec.draw = drawWebViewToolbarBg;

            Emit(tbSpec,
                 Mod().fixedHeight(40.f).padding(Edges{ 8.f, 0.f, 8.f, 0.f })
                      .alignItems(Align::Center).gapSize(6.f),
                 [&] {
                    Button(ButtonProps{
                        .label = L"←",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = !canBack,
                        .onClick = [holder] { if (auto* h = holder->activeHost()) h->goBack(); },
                    });
                    Button(ButtonProps{
                        .label = L"→",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .disabled = !canFwd,
                        .onClick = [holder] { if (auto* h = holder->activeHost()) h->goForward(); },
                    });
                    Button(ButtonProps{
                        .label = loading ? L"✕" : L"↻",
                        .type = ButtonType::Text,
                        .size = ControlSize::Sm,
                        .onClick = [holder, loading] {
                            auto* h = holder->activeHost();
                            if (!h) return;
                            if (loading) h->stop();
                            else h->reload();
                        },
                    });

                    if (props.editableAddressBar) {
                        Input(InputProps{
                                  .value = addressDraft.get(),
                                  .placeholder = L"输入网址后按回车访问（如 https://example.com）",
                                  .onChange = [addressDraft](std::wstring v) { addressDraft.set(std::move(v)); },
                                  .onSubmit = [holder, addressDraft] {
                                      const std::wstring target = addressDraft.peek();
                                      if (!target.empty()) {
                                          if (auto* h = holder->activeHost()) {
                                              holder->contentSource = ContentSource::Imperative;
                                              holder->lastError.clear();
                                              holder->displayUrl = target;
                                              h->navigate(target);
                                          }
                                      }
                                  },
                                  .size = ControlSize::Sm,
                                  .onFocus = [addressFocused] { addressFocused.set(true); },
                                  .onBlur = [addressFocused] { addressFocused.set(false); },
                                  .selectAllOnFocus = true,
                              },
                              Mod().growWeight(1.f));
                    } else {
                        Box(Mod().growWeight(1.f).fixedHeight(26.f).padding(Edges{ 8.f, 0.f, 8.f, 0.f })
                                 .background(Tok::color(Tk::kColorBgCard))
                                 .border(Tok::color(Tk::kColorBorderBase), 1.f)
                                 .radius(4.f).alignItems(Align::Center),
                            [&] {
                                FontSpec mono = Tok::font(Tk::kFontMono);
                                mono.size = Tok::number(Tk::kFontSizeXs);
                                mono.lineHeight = 0.f;
                                const std::wstring shown =
                                    !holder->displayUrl.empty() ? holder->displayUrl : L"about:blank";
                                Text(TextProps{ .content = shown,
                                                .color = Tk::kColorTextPrimary,
                                                .ellipsis = true,
                                                .wrap = false,
                                                .fontSpec = &mono });
                            });
                    }

                    if (props.devTools) {
                        Button(ButtonProps{
                            .label = L"DevTools",
                            .type = ButtonType::Text,
                            .size = ControlSize::Sm,
                            .disabled = !(host && host->available()),
                            .onClick = [holder] { if (auto* h = holder->activeHost()) h->openDevTools(); },
                        });
                    }
                });
        }

        auto vis = std::make_shared<WebViewVisual>();
        vis->holder = holder;
        vis->cornerRadius = holder->cornerRadius;
        vis->hasToolbar = props.showToolbar;

        EmitSpec spec;
        spec.kind = ComponentKind::WebView;
        spec.focusable = true;
        spec.customFocusRing = true;  // 网页内部自带 DOM 焦点提示，宿主外沿不再叠加根焦环
        spec.hitTestable = true;
        spec.visual = vis;
        spec.draw = drawWebViewSurface;
        spec.onEvent = [holder](Event& e) -> bool {
            WebViewHost* h = holder->activeHost();
            if (!h || !h->available() || !h->isCompositionMode()) return false;
            const Rect bounds = holder->lastWindowBounds;
            const float scale = holder->lastDpiScale;
            if (e.type == EventType::PointerDown) {
                const WebViewStageLayout st = computeWebViewStageLayout(bounds, h->virtualViewport());
                if (st.emulated && !st.stageDip.contains(e.windowPos)) {
                    ++holder->paddingClickToken;
                    return false;
                }
                // 先以 PROGRAMMATIC 方式移入宿主焦点（避免 REASON_NEXT 模拟 Tab 跳焦），再派发鼠标按下让网页命中实际点击目标
                h->setFocusFromHost(true, false, true);
                InputEvent ie{};
                ie.type = InputType::PointerDown;
                ie.pos = e.windowPos;
                ie.button = e.button;
                ie.ctrl = e.ctrl;
                ie.shift = e.shift;
                ie.alt = e.alt;
                if (!h->forwardPointerEvent(ie, bounds, scale)) return false;
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerMove || e.type == EventType::PointerUp ||
                e.type == EventType::PointerLeave) {
                InputEvent ie{};
                ie.type = (e.type == EventType::PointerMove)
                              ? InputType::PointerMove
                              : (e.type == EventType::PointerUp ? InputType::PointerUp : InputType::PointerLeave);
                ie.pos = e.windowPos;
                ie.button = e.button;
                ie.ctrl = e.ctrl;
                ie.shift = e.shift;
                ie.alt = e.alt;
                const bool forwarded = h->forwardPointerEvent(ie, bounds, scale);
                if (e.type == EventType::PointerUp && forwarded) {
                    e.stop();
                    return true;
                }
                return false;
            }
            if (e.type == EventType::Wheel) {
                // scrollToContainer=true 时不拦截滚轮，交由外层 Scroll 容器平滑滚动
                if (holder->scrollToContainer) return false;
                InputEvent ie{};
                ie.type = InputType::Wheel;
                ie.pos = e.windowPos;
                ie.wheel = e.wheel;
                ie.wheelX = e.wheelX;
                ie.ctrl = e.ctrl;
                ie.shift = e.shift;
                ie.alt = e.alt;
                if (h->forwardWheelEvent(ie, bounds, scale)) {
                    e.stop();
                    return true;
                }
                return false;
            }
            if (e.type == EventType::FocusIn) {
                // 点击舞台外留白区不把焦点移入网页；若鼠标恰好停在留白区时按 Tab 聚焦则延迟一拍确认无紧随留白点击后正常移入
                const WebViewStageLayout st = computeWebViewStageLayout(bounds, h->virtualViewport());
                if (!st.emulated || st.stageDip.contains(e.windowPos) || !bounds.contains(e.windowPos)) {
                    h->setFocusFromHost(true, false, true);
                } else {
                    const uint32_t tok = holder->paddingClickToken;
                    postDelayed(0.0, [weak = holder->weak_from_this(), tok] {
                        auto p = weak.lock();
                        if (!p || p->paddingClickToken != tok) return;
                        if (WebViewHost* live = p->activeHost(); live && live->available() && live->isCompositionMode()) {
                            live->setFocusFromHost(true, false, true);
                        }
                    });
                }
                return false;
            }
            return false;
        };
        Emit(spec, Mod().growWeight(1.f).fillMaxWidth());
    });
}

}  // namespace el::ui
