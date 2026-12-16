// NativeWebView 声明式组件实现：原生 WebView2 宿主绑定、控制器联动、可编辑工具栏、滚动裁剪与帧末 Airspace 避让。
#include "el/widgets/webview.h"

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
    merged.onNewWindowRequested = [weak](const std::wstring& u) {
        if (auto self = weak.lock()) {
            // 新窗口事件仅单次投递：当前视口挂载时优先由视口处理，卸载/后台时回退持久化回调，防止重复开页签
            auto v = self->viewCallbacks_.onNewWindowRequested;
            auto p = self->persistentCallbacks_.onNewWindowRequested;
            if (v) v(u);
            else if (p) p(u);
        }
    };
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

WebViewHost* WebViewController::ensureHost(Window* parentWindow, const WebViewConfig& cfg, WindowPostToken postToken) {
    if (postToken.valid()) postToken_ = std::move(postToken);
    if (ownedHost_) return ownedHost_.get();
    if (!parentWindow) return nullptr;
    ownedHost_ = createPlatformWebView(parentWindow, cfg, buildMergedCallbacks());
    flushPendingToHost(ownedHost_.get());
    return ownedHost_.get();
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
                                 std::function<void()> onImperativeContent) {
    activeViewOwner_ = viewOwner;
    viewCallbacks_ = std::move(viewCallbacks);
    if (postToken.valid()) postToken_ = std::move(postToken);
    onImperativeContent_ = std::move(onImperativeContent);
}

void WebViewController::unbindView(const void* viewOwner) {
    if (activeViewOwner_ != viewOwner) return;
    activeViewOwner_ = nullptr;
    viewCallbacks_ = {};
    onImperativeContent_ = nullptr;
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

    std::function<void(const std::wstring&)> onUrlChanged;
    std::function<void(const std::wstring&)> onTitleChanged;
    std::function<void(bool, bool, bool)> onNavStateChanged;
    std::function<void(const std::wstring&, int, const std::wstring&)> onNavigationFailed;
    std::function<void(const std::wstring&)> onNewWindowRequested;
    std::function<void(const std::wstring&)> onMessage;
    std::function<void(bool, const std::wstring&)> onReady;
    std::function<void(bool)> onAirspaceChange;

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
            h->setBounds(lastWindowBounds, lastWindowClip, lastDpiScale);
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
};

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
        const WebViewStageLayout st = computeWebViewStageLayout(r, host->virtualViewport());
        if (st.emulated) {
            // 虚拟视口居中舞台：绘制柔和阴影与 1px 边框，仅在居中舞台矩形内挖洞透出 GPU 缩放后的活网页
            const float rad = std::max(0.f, v.cornerRadius);
            const Color shadowCol = Theme::current().dark() ? Color(0x52000000u) : Color(0x1E0F172Au);
            c.drawShadow(st.stageDip, rad, 14.f, 0.f, 4.f, shadowCol, true);
            c.punchHole(st.stageDip, Corners(rad), 1.f);
            c.strokeRoundRect(st.stageDip, rad, Tok::color(Tk::kColorBorderBase), 1.f);
            return;
        }
        c.punchHole(r, Corners(v.cornerRadius), 1.f);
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
                                         const WindowPostToken& winTok) {
    WebViewCallbacks cbs;
    cbs.onUrlChanged = [weak = std::weak_ptr<WebViewHolder>(h), uiRev, addressDraft, addressFocused, winTok](
                           const std::wstring& u) {
        postToWindow(
            winTok,
            [weak, uiRev, addressDraft, addressFocused, u] {
                if (auto hp = weak.lock()) {
                    hp->displayUrl = u;
                    hp->lastError.clear();
                    if (hp->boundController) hp->boundController->updateMetadata(&u, nullptr);
                    if (addressDraft.valid() && (!addressFocused.valid() || !addressFocused.peek())) {
                        addressDraft.set(u);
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
    cbs.onNewWindowRequested = [weak = std::weak_ptr<WebViewHolder>(h), winTok](const std::wstring& url) {
        postToWindow(
            winTok,
            [weak, url] {
                if (auto hp = weak.lock(); hp && hp->onNewWindowRequested) hp->onNewWindowRequested(url);
            },
            PostScope::Recompose);
    };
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

    auto holder = UseMemo<std::shared_ptr<WebViewHolder>>(1, [&] {
        auto h = std::make_shared<WebViewHolder>();
        h->lastPropZoom = props.zoomFactor;
        if (!props.controller) {
            h->localHost = createPlatformWebView(
                currentWindow(), cfg, makeHolderViewCallbacks(h, uiRev, addressDraft, addressFocused, winTok));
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
    holder->onNewWindowRequested = props.onNewWindowRequested;
    holder->onMessage = props.onMessage;
    holder->onReady = props.onReady;
    holder->onAirspaceChange = props.onAirspaceChange;
    holder->visibleProp = props.visible;
    holder->airspaceAutoHide = props.airspaceAutoHide;
    holder->scrollToContainer = props.scrollToContainer;
    holder->cornerRadius = std::max(0.f, props.cornerRadius);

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
                makeHolderViewCallbacks(holder, uiRev, addressDraft, addressFocused, winTok), winTok,
                [weak = std::weak_ptr<WebViewHolder>(holder)] {
                    if (auto hp = weak.lock()) {
                        hp->contentSource = ContentSource::Imperative;
                        hp->lastError.clear();
                    }
                });
            // 复挂持久化 Controller 时以当前 props.url 作为基线，防止规范化差异导致冗余重载
            if (!holder->boundController->currentUrl().empty()) {
                holder->displayUrl = holder->boundController->currentUrl();
                holder->lastPropUrl.assign(props.url);
                holder->contentSource = ContentSource::Imperative;
            }
        } else if (!holder->localHost) {
            holder->localHost = createPlatformWebView(
                currentWindow(), cfg, makeHolderViewCallbacks(holder, uiRev, addressDraft, addressFocused, winTok));
        }
    }

    WebViewHost* host = holder->activeHost();
    if (host) {
        if (!props.visible) host->setVisible(false);
        host->setDevToolsEnabled(props.devTools);
        host->setCornerRadius(holder->cornerRadius);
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
                if (!props.url.empty() && holder->displayUrl.empty()) {
                    holder->displayUrl.assign(props.url);
                    if (!addressFocused.peek()) addressDraft.set(holder->displayUrl);
                }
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
    rootMod.clipContent();

    Column(std::move(rootMod), [&] {
        if (props.showToolbar) {
            const bool canBack = host && host->canGoBack();
            const bool canFwd = host && host->canGoForward();
            const bool loading = host && host->isLoading();

            Row(Mod().fixedHeight(38.f).padding(Edges{ 8.f, 0.f, 8.f, 0.f })
                     .background(Theme::current().dark() ? Color(0xFF151822u) : Color(0xFFF6F8FCu))
                     .border(Tok::color(Tk::kColorBorderLight), 1.f)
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
                InputEvent ie{};
                ie.type = InputType::PointerDown;
                ie.pos = e.windowPos;
                ie.button = e.button;
                ie.ctrl = e.ctrl;
                ie.shift = e.shift;
                ie.alt = e.alt;
                if (!h->forwardPointerEvent(ie, bounds, scale)) {
                    ++holder->paddingClickToken;
                    return false;
                }
                h->setFocusFromHost(true, false);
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
                    h->setFocusFromHost(true, false);
                } else {
                    const uint32_t tok = holder->paddingClickToken;
                    postDelayed(0.0, [weak = holder->weak_from_this(), tok] {
                        auto p = weak.lock();
                        if (!p || p->paddingClickToken != tok) return;
                        if (WebViewHost* live = p->activeHost(); live && live->available() && live->isCompositionMode()) {
                            live->setFocusFromHost(true, false);
                        }
                    });
                }
                return false;
            }
            return false;
        };
        Emit(spec, Mod().growWeight(1.f).fillMaxWidth().clipContent().radius(holder->cornerRadius));
    });
}

}  // namespace el::ui
