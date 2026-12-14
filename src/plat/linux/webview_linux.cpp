// Linux 原生 WebView 宿主占位实现：探测 WebKitGTK 运行时并安全降级展示状态面板。
#include "el/plat/webview.h"

#include <dlfcn.h>

namespace el {
namespace {

class LinuxWebViewHost final : public WebViewHost {
public:
    LinuxWebViewHost(Window* parent, const WebViewConfig& cfg, WebViewCallbacks cb)
        : parent_(parent), cfg_(cfg), cb_(std::move(cb)) {
        (void)parent_;
        zoom_ = cfg_.zoomFactor > 0.0 ? cfg_.zoomFactor : 1.0;
        void* h = dlopen("libwebkit2gtk-4.1.so.0", RTLD_LAZY | RTLD_LOCAL);
        const wchar_t* foundName = L"WebKitGTK 4.1";
        if (!h) {
            h = dlopen("libwebkit2gtk-4.0.so.0", RTLD_LAZY | RTLD_LOCAL);
            foundName = L"WebKitGTK 4.0";
        }
        if (h) {
            dlclose(h);
            backendName_ = foundName;
            statusMsg_ = std::wstring(L"已探测到系统 ") + foundName +
                         L"（Linux 原生嵌入占位模式，暂未启用 WebKitGTK 渲染）";
        } else {
            backendName_ = L"WebKitGTK (Placeholder)";
            statusMsg_ = L"Linux 端当前为 WebView 占位模式（未启用 WebKitGTK 渲染）";
        }
        if (cb_.onReady) cb_.onReady(false, statusMsg_);
    }

    bool available() const override { return false; }
    std::wstring backendName() const override { return backendName_; }
    std::wstring statusMessage() const override { return statusMsg_; }
    void setBounds(const Rect& dipRect, const Rect& clipDipRect, float dpiScale) override {
        bounds_ = dipRect;
        clip_ = clipDipRect;
        dpi_ = dpiScale;
    }
    void setVisible(bool visible) override { visible_ = visible; }
    void navigate(const std::wstring& url) override {
        if (url.empty()) return;
        if (!url_.empty() && url_ != url) {
            backStack_.push_back(url_);
            forwardStack_.clear();
        }
        url_ = url;
        if (cb_.onUrlChanged) cb_.onUrlChanged(url_);
    }
    void setHtml(const std::wstring& html) override { html_ = html; }
    void goBack() override {
        if (backStack_.empty()) return;
        forwardStack_.push_back(url_);
        url_ = backStack_.back();
        backStack_.pop_back();
        if (cb_.onUrlChanged) cb_.onUrlChanged(url_);
    }
    void goForward() override {
        if (forwardStack_.empty()) return;
        backStack_.push_back(url_);
        url_ = forwardStack_.back();
        forwardStack_.pop_back();
        if (cb_.onUrlChanged) cb_.onUrlChanged(url_);
    }
    void reload() override {
        if (cb_.onUrlChanged && !url_.empty()) cb_.onUrlChanged(url_);
    }
    bool canGoBack() const override { return !backStack_.empty(); }
    bool canGoForward() const override { return !forwardStack_.empty(); }
    void evalJs(const std::wstring& script,
                std::function<void(const std::wstring& jsonResult)> onResult) override {
        (void)script;
        if (onResult) onResult(L"null");
    }
    void postMessage(const std::wstring& jsonMessage) override { (void)jsonMessage; }
    void setZoomFactor(double zoom) override { zoom_ = zoom; }
    double zoomFactor() const override { return zoom_; }
    bool captureSnapshot(WebViewSnapshot* out) override {
        (void)out;
        return false;
    }

private:
    Window* parent_ = nullptr;
    WebViewConfig cfg_{};
    WebViewCallbacks cb_{};
    Rect bounds_{};
    Rect clip_{};
    float dpi_ = 1.f;
    double zoom_ = 1.0;
    bool visible_ = true;
    std::wstring backendName_;
    std::wstring statusMsg_;
    std::wstring url_;
    std::wstring html_;
    std::vector<std::wstring> backStack_;
    std::vector<std::wstring> forwardStack_;
};

}  // namespace

std::unique_ptr<WebViewHost> createPlatformWebView(Window* parentWindow, const WebViewConfig& cfg,
                                                   WebViewCallbacks callbacks) {
    return std::make_unique<LinuxWebViewHost>(parentWindow, cfg, std::move(callbacks));
}

}  // namespace el
