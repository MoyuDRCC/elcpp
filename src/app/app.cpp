// 应用装配：把平台、设备、内核接起来；负责窗口 ↔ 视图绑定、托盘、模态子窗口、主题热重载与退出（06 §8）。
#include "el/backends.h"
#include "el/core/modal_window.h"
#include "el/ui.h"
#ifdef EL_ENABLE_AUTOMATION
#include "el/devtools/automation.h"
#endif

#include "../core/runtime.h"
#include "utf.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// 主题文件的最后写入时间（无效时返回 min()）
std::filesystem::file_time_type themeStampOf(const std::filesystem::path& path) {
    std::error_code ec;
    const auto ts = std::filesystem::last_write_time(path, ec);
    return ec ? std::filesystem::file_time_type::min() : ts;
}

std::string toLowerAscii(const char* raw) {
    std::string out;
    if (!raw) return out;
    for (; *raw; ++raw) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*raw))));
    return out;
}

el::GraphicsBackend resolveBackend(el::GraphicsBackend requested) {
    if (requested != el::GraphicsBackend::Default) return requested;
    const std::string env = toLowerAscii(std::getenv("EL_BACKEND"));
    if (env == "vulkan") return el::GraphicsBackend::Vulkan;
    if (env == "d2d-soft" || env == "d2d_soft" || env == "d2dsoftware") return el::GraphicsBackend::D2DSoftware;
    if (env == "auto") return el::GraphicsBackend::Auto;
    if (env == "d2d") return el::GraphicsBackend::D2D;
    if (env == "cairo") return el::GraphicsBackend::Cairo;
    return el::GraphicsBackend::Default;
}

el::Renderer* createConfiguredRenderer(el::GraphicsBackend requested) {
    const el::GraphicsBackend mode = resolveBackend(requested);
    if (mode == el::GraphicsBackend::Vulkan) {
#ifdef EL_HAS_VULKAN
        if (el::Renderer* vk = el::createVulkanRenderer(true)) return vk;
        el::logMessage(el::LogLevel::Warn, "gfx  ", "vulkan unavailable, falling back to platform default renderer");
#else
        el::logMessage(el::LogLevel::Warn, "gfx  ", "vulkan backend not built (EL_ENABLE_VULKAN=OFF), falling back");
#endif
    }
    if (mode == el::GraphicsBackend::D2DSoftware) {
#ifdef _WIN32
        if (el::Renderer* sw = el::createD2DSoftwareRenderer()) return sw;
        el::logMessage(el::LogLevel::Warn, "gfx  ", "d2d-soft unavailable, falling back to platform default renderer");
#else
        el::logMessage(el::LogLevel::Warn, "gfx  ", "d2d-soft requested on Linux, using Cairo default");
#endif
    }
#ifdef _WIN32
    if (mode == el::GraphicsBackend::Cairo) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "cairo requested on Windows, using D2D default");
    }
#else
    if (mode == el::GraphicsBackend::D2D) {
        el::logMessage(el::LogLevel::Warn, "gfx  ", "d2d requested on Linux, using Cairo default");
    }
#endif
    return el::createDefaultRenderer();
}

}  // namespace

namespace el {

// 一个窗口的三件套：窗口、它的绘制目标、它的视图
struct App::Impl {
    struct Entry {
        Impl* owner = nullptr;
        Window* window = nullptr;
        std::unique_ptr<Surface> surface;
        std::unique_ptr<detail::View> view;
        // 窗口存活令牌：投递到该窗口的消息持有一份，关窗时翻转为 false（EX-4）
        std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
        std::shared_ptr<detail::PostChannel> postChannel;
        Window* modalOwner = nullptr;
        bool closed = false;

        static void inputThunk(void* user, const InputEvent& ev);
        static void frameThunk(void* user);
    };

    // 跨线程投递的一条消息：窗口级消息带存活令牌，进程级消息只有回调（EX-4）
    struct Posted {
        Slot fn;
        Window* window = nullptr;
        std::shared_ptr<std::atomic<bool>> alive;
        PostScope scope = PostScope::Recompose;
    };

    std::unique_ptr<Platform> platform;
    std::unique_ptr<Renderer> renderer;
    std::vector<std::unique_ptr<Entry>> windows;
    std::vector<std::unique_ptr<Tray>> trays;
    std::mutex postMutex;                       // 同时保护投递队列与窗口存活表
    std::vector<Posted> posted;
    std::unordered_map<Window*, std::shared_ptr<std::atomic<bool>>> alive;
    // 延迟关窗队列：销毁回调里再关窗会重入销毁链，统一推到下一帧帧首执行
    std::vector<Window*> pendingClose;
    std::unordered_map<Window*, int> ownerBlockCount_;
    std::function<void()> idleUserTick;
    bool modalRunning = false;   // 已经有一层模态子窗口在跑（不支持套娃）
    int dispatchDepth = 0;       // 事件/帧/无障碍/投递调用栈深度：>0 时禁止提前回收 View

    struct DispatchGuard {
        int& depth;
        explicit DispatchGuard(int& d) : depth(d) { ++depth; }
        ~DispatchGuard() { --depth; }
        DispatchGuard(const DispatchGuard&) = delete;
        DispatchGuard& operator=(const DispatchGuard&) = delete;
    };

    std::string themePath;
    std::filesystem::path themeFsPath;
    std::filesystem::file_time_type themeStamp = std::filesystem::file_time_type::min();
    std::thread watcher;
    std::mutex watchMutex;
    std::condition_variable watchCv;
    bool stopWatch = false;
    std::atomic<bool> pendingTheme{ false };
#ifdef EL_ENABLE_AUTOMATION
    devtools::AutomationServer automationServer;
#endif

    struct WindowPostChannel final : detail::PostChannel {
        std::mutex mu;
        Impl* owner = nullptr;
        Window* window = nullptr;
        bool open = true;

        WindowPostChannel(Impl* o, Window* w) : owner(o), window(w) {}

        bool enqueue(Slot fn, PostScope scope) override {
            Impl* targetOwner = nullptr;
            Window* targetWindow = nullptr;
            {
                std::lock_guard<std::mutex> lock(mu);
                if (!open || !owner || !window) return false;
                targetOwner = owner;
                targetWindow = window;
            }
            targetOwner->enqueue(targetWindow, std::move(fn), scope);
            return true;
        }

        void invalidate() {
            std::lock_guard<std::mutex> lock(mu);
            open = false;
            owner = nullptr;
            window = nullptr;
        }
    };

    ~Impl() {
#ifdef EL_ENABLE_AUTOMATION
        // 优先关停自动化管道与取消令牌，避免后台 IO 线程等待已停止的 UI 事件循环造成死锁
        automationServer.stop();
#endif
        setModalWindowHost(ModalWindowHost{});   // 组件层的入口先撤，退出阶段不再开窗
        {
            std::lock_guard<std::mutex> lock(watchMutex);
            stopWatch = true;
        }
        watchCv.notify_one();
        if (watcher.joinable()) watcher.join();
        trays.clear();   // 托盘先走：它们不引用窗口
        // 先让所有窗口跨线程投递通道失效，避免退出过程中仍有外部线程写入队列
        for (auto& entry : windows) {
            if (entry->postChannel) {
                static_cast<WindowPostChannel*>(entry->postChannel.get())->invalidate();
            }
        }
        // 退出阶段不再等平台回调：先统一标记为已关闭，再交给平台销毁。
        // 指针先拷出来：销毁过程中可能触发别的窗口出帧，进而 reaping 掉 Entry
        std::vector<Window*> closing;
        closing.reserve(windows.size());
        for (auto& entry : windows) {
            closing.push_back(entry->window);
            entry->modalOwner = nullptr;
            entry->closed = true;
        }
        ownerBlockCount_.clear();
        if (platform) {
            for (Window* window : closing) platform->destroyWindow(window);
            platform->setWindowDestroyedHook(nullptr, nullptr);
            platform->setA11yHost(A11yHost{});
            platform->setKeepAlive(false);
            platform->setIdleTick({});
        }
        reapClosed();       // 视图与 Surface 必须先于设备析构（Surface 析构会回调 Renderer）
        renderer.reset();
        platform.reset();
        // 退出：未执行的消息与存活令牌一起作废，之后到达的投递在 enqueue 里直接丢弃。
        // 前提是投递线程先于 App 停止（由应用保证退出顺序）
        std::lock_guard<std::mutex> lock(postMutex);
        posted.clear();
        alive.clear();
    }

    Window* openWindow(const WindowConfig& config, Slot root);
    // 无障碍：把语义树快照与动作接到平台上（19 §5，UI 线程）
    void setupA11y();
    // 同步模态子窗口（06 §10）：注册给组件层，ui::showFileDialog 靠它开独立窗口
    void setupModalHost();
    bool runModalWindow(ModalWindowRequest request);
    void blockOwner(Window* owner);
    void unblockOwner(Window* owner);
    static bool modalWindowThunk(void* user, ModalWindowRequest request);
    bool windowAlive(Window* window);
    detail::View* findView(Window* window);
    static void a11yCollectThunk(void* user, Window* window, std::vector<A11yNode>& out);
    static void a11yInvokeThunk(void* user, Window* window, uint32_t nodeId);
    static void a11ySetValueThunk(void* user, Window* window, uint32_t nodeId, const wchar_t* text);
    static void a11ySetFocusThunk(void* user, Window* window, uint32_t nodeId);
    static void a11ySetRangeValueThunk(void* user, Window* window, uint32_t nodeId, double value);
    static void a11ySelectThunk(void* user, Window* window, uint32_t nodeId);
    static void a11yToggleExpandThunk(void* user, Window* window, uint32_t nodeId);
    // 平台记账：窗口对象释放前调用，按指针找回 Entry 并回收视图、Surface 与令牌
    static void destroyedThunk(void* user, Window* window);
    void onWindowDestroyed(Window* window);
    Entry* findEntry(Window* window);
    void enqueue(Window* window, Slot fn, PostScope scope = PostScope::Recompose);
    // 冲洗投递队列：按每条消息自己的 window 定位作用域；返回本次执行条数
    int flushPosted();
    void markAllWindowsDirty();
    void drainPendingClose();
    void onIdleTick();
    void reapClosed();
    void reapIfSafe() {
        // 视图内关窗或嵌套模态期间的进程级投递：等最外层调用栈退出再释放，避免析构正在执行的视图
        if (dispatchDepth == 0 && !detail::currentViewOrNull()) reapClosed();
    }
    void applyPendingTheme();
    void startWatch();
};

detail::View* App::Impl::findView(Window* window) {
    Entry* entry = findEntry(window);
    return (entry != nullptr && !entry->closed) ? entry->view.get() : nullptr;
}

void App::Impl::setupA11y() {
    A11yHost host;
    host.user = this;
    host.collect = &Impl::a11yCollectThunk;
    host.invoke = &Impl::a11yInvokeThunk;
    host.setValue = &Impl::a11ySetValueThunk;
    host.setFocus = &Impl::a11ySetFocusThunk;
    host.setRangeValue = &Impl::a11ySetRangeValueThunk;
    host.select = &Impl::a11ySelectThunk;
    host.toggleExpand = &Impl::a11yToggleExpandThunk;
    platform->setA11yHost(host);
}

void App::Impl::a11yCollectThunk(void* user, Window* window, std::vector<A11yNode>& out) {
    auto* self = static_cast<Impl*>(user);
    out.clear();
    if (detail::View* view = self->findView(window)) view->collectA11y(out);
}

void App::Impl::a11yInvokeThunk(void* user, Window* window, uint32_t nodeId) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->invokeA11y(nodeId);
    }
    self->reapIfSafe();
}

void App::Impl::a11ySetValueThunk(void* user, Window* window, uint32_t nodeId, const wchar_t* text) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->setA11yValue(nodeId, text);
    }
    self->reapIfSafe();
}

void App::Impl::a11ySetFocusThunk(void* user, Window* window, uint32_t nodeId) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->setA11yFocus(nodeId);
    }
    self->reapIfSafe();
}

void App::Impl::a11ySetRangeValueThunk(void* user, Window* window, uint32_t nodeId, double value) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->setA11yRangeValue(nodeId, value);
    }
    self->reapIfSafe();
}

void App::Impl::a11ySelectThunk(void* user, Window* window, uint32_t nodeId) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->selectA11y(nodeId);
    }
    self->reapIfSafe();
}

void App::Impl::a11yToggleExpandThunk(void* user, Window* window, uint32_t nodeId) {
    auto* self = static_cast<Impl*>(user);
    {
        DispatchGuard guard(self->dispatchDepth);
        if (detail::View* view = self->findView(window)) view->toggleExpandA11y(nodeId);
    }
    self->reapIfSafe();
}

Window* App::Impl::openWindow(const WindowConfig& config, Slot root) {
    // 建窗前按有效暗色态初始化窗口背景刷与 DWM 外观，建窗后还原调用方期望的 ChromeThemeMode（保持 FollowTheme 动态跟随）
    const ChromeThemeMode requestedChromeMode = config.chromeThemeMode;
    const bool effectiveDark = resolveChromeDark(requestedChromeMode, Theme::current().dark());
    WindowConfig windowConfig = config;
    windowConfig.chromeThemeMode = effectiveDark ? ChromeThemeMode::ForceDark : ChromeThemeMode::ForceLight;
    if (renderer && renderer->usesCompositionSurface()) {
        windowConfig.noRedirectionBitmap = true;
    }
    Window* window = platform->createWindow(windowConfig);
    if (!window) return nullptr;
    window->setChromeThemeMode(requestedChromeMode);

    PresentDesc desc;
    desc.nativeWindow = window->nativeHandle();
    desc.widthPx = std::max(1, static_cast<int>(std::lround(window->size().w * window->dpi() / 96.f)));
    desc.heightPx = std::max(1, static_cast<int>(std::lround(window->size().h * window->dpi() / 96.f)));
    desc.dpi = window->dpi();

    std::unique_ptr<Surface> surface(renderer->createSurface(desc));
    if (!surface) {
        platform->destroyWindow(window);
        return nullptr;
    }
    surface->setGrayscaleText(Theme::current().grayscaleText());
    const Color chromeBorder = Tok::color(Tk::kColorBorderBase).compositeOver(Tok::color(Tk::kColorBgPage));
    window->setChromeAppearance(resolveChromeDark(window->chromeThemeMode(), Theme::current().dark()), chromeBorder);

    auto entry = std::make_unique<Entry>();
    entry->owner = this;
    entry->window = window;
    entry->surface = std::move(surface);
    entry->view =
        std::make_unique<detail::View>(*platform, *window, *entry->surface, std::move(root), config.statsOverlay);
    auto postCh = std::make_shared<WindowPostChannel>(this, window);
    entry->postChannel = postCh;
    entry->view->setPostChannel(std::move(postCh));
    // 输入与帧由框架接线；窗口销毁走平台记账钩子，应用侧的 setClosedHandler 留给应用
    window->setInputSink(entry.get(), &Entry::inputThunk);
    window->setFrameHandler(entry.get(), &Entry::frameThunk);
    {
        // 存活表在投递锁内登记：后台线程只读它，不碰 windows（EX-4）
        std::lock_guard<std::mutex> lock(postMutex);
        alive[window] = entry->alive;
    }
    Window* modalOwner = (config.modalToOwner && config.owner && windowAlive(config.owner)) ? config.owner : nullptr;
    entry->modalOwner = modalOwner;
    windows.push_back(std::move(entry));
    if (modalOwner) blockOwner(modalOwner);

    if (!config.initiallyHidden) {
        window->requestFrame();   // 首个可见窗口在这一帧完成首绘（06 §2）
    }
    return window;
}

void App::Impl::destroyedThunk(void* user, Window* window) {
    static_cast<Impl*>(user)->onWindowDestroyed(window);
}

void App::Impl::onWindowDestroyed(Window* window) {
    Entry* entry = findEntry(window);
    if (entry == nullptr) return;   // 建窗失败等路径：Entry 还没建出来
    Window* modalOwner = entry->modalOwner;
    entry->modalOwner = nullptr;
    entry->closed = true;
    if (entry->postChannel) {
        static_cast<WindowPostChannel*>(entry->postChannel.get())->invalidate();
    }
    // 平台紧接着会 delete window：先摘掉 View 里的裸 Window*，防延迟回收期间（如模态返回后）解引用野指针
    if (entry->view) entry->view->detachWindow();
    {
        // 令牌翻转：已入队但还没执行的该窗口消息在帧首被丢弃（EX-4）
        std::lock_guard<std::mutex> lock(postMutex);
        entry->alive->store(false);
        alive.erase(entry->window);
    }
    ownerBlockCount_.erase(window);
    if (modalOwner) unblockOwner(modalOwner);
    // 视图内关窗（按钮里 closeWindow）：等这一轮事件/帧结束再释放，避免析构正在执行的视图
    reapIfSafe();
}

void App::Impl::blockOwner(Window* owner) {
    if (!owner || !platform) return;
    if (++ownerBlockCount_[owner] == 1) {
        platform->setWindowInputBlocked(owner, true);
    }
}

void App::Impl::unblockOwner(Window* owner) {
    if (!owner || !platform) return;
    auto it = ownerBlockCount_.find(owner);
    if (it == ownerBlockCount_.end()) return;
    if (--(it->second) > 0) return;
    ownerBlockCount_.erase(it);
    if (windowAlive(owner)) {
        platform->setWindowInputBlocked(owner, false);
        if (owner->isVisible()) owner->activate();
    }
}


bool App::Impl::windowAlive(Window* window) {
    Entry* entry = findEntry(window);
    return entry != nullptr && !entry->closed;   // closed 表示已进入销毁流程，只等 reapClosed 回收
}

void App::Impl::setupModalHost() {
    ModalWindowHost host;
    host.user = this;
    host.run = &Impl::modalWindowThunk;
    setModalWindowHost(host);
}

bool App::Impl::modalWindowThunk(void* user, ModalWindowRequest request) {
    return static_cast<Impl*>(user)->runModalWindow(std::move(request));
}

// 模态子窗口：属主是当前窗口、无边框（标题栏由对话框自己画），
// 期间屏蔽属主输入，直到 done() 为真、或对话框窗口被销毁（Alt+F4 / 属主一起关）
bool App::Impl::runModalWindow(ModalWindowRequest request) {
    if (!platform || modalRunning) return false;
    detail::View* ownerView = detail::currentViewOrNull();
    if (ownerView == nullptr || ownerView->inFrame()) return false;   // 帧回调里不能开模态
    Window* owner = ownerView->windowOrNull();
    if (owner == nullptr) return false;

    request.config.owner = owner;
    Window* dialog = openWindow(request.config, std::move(request.root));
    if (dialog == nullptr) return false;

    modalRunning = true;
    blockOwner(owner);
    platform->runModalLoop([this, dialog, &request] {
        return request.done() || !windowAlive(dialog);
    });
    // 属主可能已经跟着对话框一起被关掉：动它之前先确认还在并归还激活焦点
    unblockOwner(owner);
    if (windowAlive(dialog)) {
        platform->destroyWindow(dialog);   // 跳过 CloseHandler：这是我们主动收尾
        reapIfSafe();
    }
    modalRunning = false;
    return true;
}

App::Impl::Entry* App::Impl::findEntry(Window* window) {
    for (auto& entry : windows) {
        if (entry->window == window) return entry.get();
    }
    return nullptr;
}

void App::Impl::enqueue(Window* window, Slot fn, PostScope scope) {
    if (!fn) return;
    Posted item;
    item.fn = std::move(fn);
    item.scope = scope;
    {
        std::lock_guard<std::mutex> lock(postMutex);
        if (window != nullptr) {
            // 窗口已经销毁：这条消息永远不会被执行，直接丢弃，不占队列
            const auto it = alive.find(window);
            if (it == alive.end()) return;
            item.window = window;
            item.alive = it->second;
        }
        posted.push_back(std::move(item));
    }
    // 唤醒 UI 线程：跨线程只走平台广播，不碰窗口对象（06 §4）
    if (platform) platform->requestFrame();
}

// 投递执行：窗口级消息在该窗口自己的视图作用域里跑；进程级消息在空作用域里跑——
// 它没有所属窗口，借用"当前出帧窗口"的视图会把别的窗口的槽位当成自己的（EX-4）
int App::Impl::flushPosted() {
    std::vector<Posted> batch;
    {
        std::lock_guard<std::mutex> lock(postMutex);
        batch.swap(posted);
    }
    if (batch.empty()) return 0;

    int ran = 0;
    bool touchedUnknownWindow = false;   // 进程级消息：不知道影响哪个窗口，整批执行完统一标脏
    for (auto& item : batch) {
        Window* targetWindow = item.window;
        // 窗口级消息：窗口已销毁则整条丢弃（令牌在关窗时翻转）
        if (targetWindow != nullptr && item.alive && !item.alive->load()) continue;
        Entry* target = targetWindow != nullptr ? findEntry(targetWindow) : nullptr;
        if (targetWindow != nullptr && (target == nullptr || target->closed)) continue;

        DispatchGuard guard(dispatchDepth);
        detail::ViewScope scope(target != nullptr ? target->view.get() : nullptr);
        try {
            item.fn();
        } catch (const std::exception& e) {
            logMessage(LogLevel::Error, "core ", "posted message threw: %s", e.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "posted message threw unknown exception");
        }
        ++ran;
        if (target == nullptr) {
            if (item.scope != PostScope::CallbackOnly) touchedUnknownWindow = true;
            continue;
        }
        // 一帧内多次投递合并为一次重组或仅重绘：动作可能已经关掉了这个窗口，重新找回再标脏
        target = findEntry(targetWindow);
        if (target != nullptr && !target->closed) {
            if (item.scope == PostScope::Recompose) {
                requestCompose();
                target->window->requestFrame();
            } else if (item.scope == PostScope::RedrawOnly) {
                requestRedraw();
                target->window->requestFrame();
            } else if (detail::takeFrameRequest()) {
                // CallbackOnly：仅当回调内部显式标脏/请求续帧时才向窗口要帧（支持 ?2026h 同步输出暂缓重绘）
                target->window->requestFrame();
            }
        }
    }
    if (touchedUnknownWindow) markAllWindowsDirty();
    return ran;
}

// 没有当前视图可用的标脏路径：进程级消息只知道自己改了模型，让每个窗口各自重组一次
void App::Impl::markAllWindowsDirty() {
    for (auto& entry : windows) {
        if (entry->closed) continue;
        entry->view->markAllDirty();
    }
}

// 延迟关窗：真正的销毁放在这里，避开"销毁回调里再进销毁链"
void App::Impl::drainPendingClose() {
    if (pendingClose.empty()) return;
    std::vector<Window*> closing;
    closing.swap(pendingClose);
    for (Window* window : closing) {
        if (findEntry(window) == nullptr) continue;   // 期间已经关掉了
        platform->destroyWindow(window);
    }
}

// 零可见窗口时的唯一驱动：主题热重载、延迟关窗、投递队列与用户常驻回调都靠这一拍推进
void App::Impl::onIdleTick() {
    applyPendingTheme();
    drainPendingClose();
    flushPosted();
    if (idleUserTick) {
        const auto fn = idleUserTick;
        try {
            fn();
        } catch (const std::exception& e) {
            logMessage(LogLevel::Error, "core ", "idle tick threw: %s", e.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "idle tick threw unknown exception");
        }
    }
    reapIfSafe();
}

void App::Impl::reapClosed() {
    for (auto it = windows.begin(); it != windows.end();) {
        if (!(*it)->closed) {
            ++it;
            continue;
        }
        it = windows.erase(it);   // 先析构视图（交换链/画布/整形/图片），再析构 Surface
    }
}

void App::Impl::applyPendingTheme() {
    if (!pendingTheme.exchange(false)) return;
    Theme::Change change{};
    std::string error;
    if (!Theme::current().loadFile(themePath, &change, &error)) {
        logMessage(LogLevel::Error, "theme", "reload failed: %s", error.c_str());
        return;
    }
    // 主题是进程级一份：抬代际号，各窗口在自己的帧首按分级变化失效缓存并同步窗口外观
    detail::bumpThemeEpoch(change);
    platform->requestFrame();
    logMessage(LogLevel::Info, "theme", "applied %s", themePath.c_str());
}

void App::Impl::startWatch() {
    if (themePath.empty()) return;
    themeFsPath = detail::pathFromUtf8(themePath);
    themeStamp = themeStampOf(themeFsPath);
    // 监听线程：每 300ms 比较一次文件时间戳，变化后唤醒 UI 线程（07 §8 的去抖动 300ms）
    watcher = std::thread([this] {
        std::unique_lock<std::mutex> lock(watchMutex);
        while (!stopWatch) {
            watchCv.wait_for(lock, std::chrono::milliseconds(300), [this] { return stopWatch; });
            if (stopWatch) break;
            const auto now = themeStampOf(themeFsPath);
            if (now != std::filesystem::file_time_type::min() && now != themeStamp) {
                themeStamp = now;
                pendingTheme.store(true);
                if (platform) platform->requestFrame();
            }
        }
    });
}

void App::Impl::Entry::inputThunk(void* user, const InputEvent& ev) {
    auto* entry = static_cast<Entry*>(user);
    Impl* owner = entry->owner;
    {
        DispatchGuard guard(owner->dispatchDepth);
        if (!entry->closed) {
            detail::ViewScope scope(*entry->view);
            entry->view->onInput(ev);
        }
    }
    owner->reapIfSafe();
}

void App::Impl::Entry::frameThunk(void* user) {
    auto* entry = static_cast<Entry*>(user);
    Impl* owner = entry->owner;
    {
        DispatchGuard guard(owner->dispatchDepth);
        if (!entry->closed) {
            // 帧首这两步都可能销毁窗口与 Entry：之后一律按窗口指针重新找回，不再用 entry
            Window* window = entry->window;
            const int windowId = window->id();   // 之后的任何一步都可能销毁这个窗口，先取出来
            const auto t0 = std::chrono::steady_clock::now();
            owner->applyPendingTheme();
            owner->drainPendingClose();
            const int posts = owner->flushPosted();   // 帧首冲洗跨线程消息（01 §11）
            Entry* live = owner->findEntry(window);
            if (live != nullptr && !live->closed) {
                detail::ViewScope scope(*live->view);
                live->view->tick();
            }
            // 帧诊断（EL_TRACE_FRAMES=1）：窗口、投递条数、本帧总耗时。相位明细在 View::tick 里打
            static const bool kTraceFrame = std::getenv("EL_TRACE_FRAMES") != nullptr;
            if (kTraceFrame) {
                const double ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - t0).count();
                std::fprintf(stderr, "[f] win=%d posts=%d ms=%.2f\n", windowId, posts, ms);
                std::fflush(stderr);
            }
        }
    }
    owner->reapIfSafe();
}

App::App(const AppConfig& config) : impl_(std::make_unique<Impl>()) {
    impl_->platform.reset(createDefaultPlatform());
    if (!impl_->platform) {
        logMessage(LogLevel::Error, "core ", "platform create failed");
        return;
    }
    impl_->platform->setWindowDestroyedHook(impl_.get(), &Impl::destroyedThunk);
    // 零可见窗口的内部冲洗通道始终注册：确保托盘常驻/窗口隐藏期间 post、延迟关窗与主题热重载照常推进
    impl_->platform->setIdleTick([impl = impl_.get()] { impl->onIdleTick(); });
    impl_->setupA11y();
    impl_->setupModalHost();
    impl_->platform->setTargetFps(config.targetFps);
    impl_->renderer.reset(createConfiguredRenderer(config.backend));
    if (!impl_->renderer) {
        logMessage(LogLevel::Error, "core ", "renderer create failed");
        return;
    }
    Theme& theme = Theme::current();
    theme.loadDefaults(config.dark);
    impl_->themePath = config.themePath;
    if (!config.themePath.empty()) {
        Theme::Change change{};
        std::string error;
        if (!theme.loadFile(config.themePath, &change, &error)) {
            logMessage(LogLevel::Error, "theme", "load failed: %s", error.c_str());
        }
        if (config.hotReloadTheme) impl_->startWatch();
    }
#ifdef EL_ENABLE_AUTOMATION
    // 双重门控：仅在 EL_ENABLE_AUTOMATION 编译且环境变量 EL_AUTOMATION_PIPE 设置时开启本机 LocalPipe
    impl_->automationServer.startFromEnv([impl = impl_.get()](std::function<void()> task) {
        impl->enqueue(nullptr, std::move(task), PostScope::CallbackOnly);
    });
#endif
}

App::~App() = default;

Window* App::openWindow(const WindowConfig& config, Slot root) {
    if (!impl_->platform || !impl_->renderer) return nullptr;
    return impl_->openWindow(config, std::move(root));
}

Window* App::openFlyout(Window* owner, Rect anchorScreenDip, Placement placement, Size sizeDip, Slot root,
                        bool activateOnShow) {
    if (!impl_->platform || !impl_->renderer) return nullptr;
    const float w = std::max(1.f, sizeDip.w);
    const float h = std::max(1.f, sizeDip.h);
    constexpr float kGap = 6.f;

    // 根据锚点所在显示器工作区自动防越界翻转与钳制
    Rect work{ 0.f, 0.f, 1920.f, 1080.f };
    const auto displays = impl_->platform->displays();
    const Point anchorCenter = anchorScreenDip.center();
    bool matchedDisplay = false;
    for (const auto& d : displays) {
        if (d.boundsDip.contains(anchorCenter)) {
            work = d.workAreaDip.empty() ? d.boundsDip : d.workAreaDip;
            matchedDisplay = true;
            break;
        }
    }
    if (!matchedDisplay && !displays.empty()) {
        for (const auto& d : displays) {
            if (d.primary) {
                work = d.workAreaDip.empty() ? d.boundsDip : d.workAreaDip;
                matchedDisplay = true;
                break;
            }
        }
        if (!matchedDisplay) work = displays.front().workAreaDip.empty() ? displays.front().boundsDip
                                                                         : displays.front().workAreaDip;
    }

    float x = anchorScreenDip.x;
    float y = anchorScreenDip.bottom() + kGap;
    switch (placement) {
        case Placement::BelowStart:
            x = anchorScreenDip.x;
            y = anchorScreenDip.bottom() + kGap;
            if (y + h > work.bottom() && anchorScreenDip.y - kGap - h >= work.y) y = anchorScreenDip.y - kGap - h;
            break;
        case Placement::BelowCenter:
            x = anchorScreenDip.x + (anchorScreenDip.w - w) * 0.5f;
            y = anchorScreenDip.bottom() + kGap;
            if (y + h > work.bottom() && anchorScreenDip.y - kGap - h >= work.y) y = anchorScreenDip.y - kGap - h;
            break;
        case Placement::BelowEnd:
            x = anchorScreenDip.right() - w;
            y = anchorScreenDip.bottom() + kGap;
            if (y + h > work.bottom() && anchorScreenDip.y - kGap - h >= work.y) y = anchorScreenDip.y - kGap - h;
            break;
        case Placement::AboveStart:
            x = anchorScreenDip.x;
            y = anchorScreenDip.y - kGap - h;
            if (y < work.y && anchorScreenDip.bottom() + kGap + h <= work.bottom()) y = anchorScreenDip.bottom() + kGap;
            break;
        case Placement::AboveCenter:
            x = anchorScreenDip.x + (anchorScreenDip.w - w) * 0.5f;
            y = anchorScreenDip.y - kGap - h;
            if (y < work.y && anchorScreenDip.bottom() + kGap + h <= work.bottom()) y = anchorScreenDip.bottom() + kGap;
            break;
        case Placement::AboveEnd:
            x = anchorScreenDip.right() - w;
            y = anchorScreenDip.y - kGap - h;
            if (y < work.y && anchorScreenDip.bottom() + kGap + h <= work.bottom()) y = anchorScreenDip.bottom() + kGap;
            break;
        case Placement::LeftStart:
        case Placement::LeftCenter:
        case Placement::LeftEnd:
            x = anchorScreenDip.x - kGap - w;
            y = (placement == Placement::LeftStart)
                    ? anchorScreenDip.y
                    : (placement == Placement::LeftCenter ? anchorScreenDip.y + (anchorScreenDip.h - h) * 0.5f
                                                          : anchorScreenDip.bottom() - h);
            if (x < work.x && anchorScreenDip.right() + kGap + w <= work.right()) x = anchorScreenDip.right() + kGap;
            break;
        case Placement::RightStart:
        case Placement::RightCenter:
        case Placement::RightEnd:
            x = anchorScreenDip.right() + kGap;
            y = (placement == Placement::RightStart)
                    ? anchorScreenDip.y
                    : (placement == Placement::RightCenter ? anchorScreenDip.y + (anchorScreenDip.h - h) * 0.5f
                                                           : anchorScreenDip.bottom() - h);
            if (x + w > work.right() && anchorScreenDip.x - kGap - w >= work.x) x = anchorScreenDip.x - kGap - w;
            break;
        case Placement::AtPoint:
            x = anchorScreenDip.x;
            y = anchorScreenDip.y;
            if (x + w > work.right()) x = anchorScreenDip.x - w;
            if (y + h > work.bottom()) y = anchorScreenDip.y - h;
            break;
        case Placement::Center:
            x = work.x + (work.w - w) * 0.5f;
            y = work.y + (work.h - h) * 0.5f;
            break;
        case Placement::TopCenter:
            x = work.x + (work.w - w) * 0.5f;
            y = work.y + kGap;
            break;
    }
    x = std::clamp(x, work.x, std::max(work.x, work.right() - w));
    y = std::clamp(y, work.y, std::max(work.y, work.bottom() - h));

    WindowConfig cfg;
    cfg.owner = owner;
    cfg.flyout = true;
    cfg.customChrome = true;
    cfg.resizable = false;
    cfg.skipTaskbar = true;
    cfg.activateOnShow = activateOnShow;
    cfg.hasPosition = true;
    cfg.position = Point{ x, y };
    cfg.size = Size{ w, h };
    return impl_->openWindow(cfg, std::move(root));
}

void App::post(Slot fn) { impl_->enqueue(nullptr, std::move(fn)); }

void App::post(Window* window, Slot fn) { impl_->enqueue(window, std::move(fn)); }

const char* App::backendName() const {
    return (impl_ && impl_->renderer) ? impl_->renderer->backendName() : "none";
}

bool App::captureWindowPng(Window* window, std::string_view utf8Path) {
    if (!impl_ || !window || utf8Path.empty()) return false;
    for (auto& entry : impl_->windows) {
        if (entry->window != window || entry->closed || !entry->surface) continue;
        return entry->surface->saveSnapshotPng(utf8Path);
    }
    return false;
}

void App::setIdleTick(std::function<void()> fn) {
    if (!impl_->platform) return;
    impl_->idleUserTick = std::move(fn);
    // 零可见窗口的队列冲洗通道在构造期始终开启，此处仅同步“无窗口无托盘时是否保活不退出”
    impl_->platform->setKeepAlive(static_cast<bool>(impl_->idleUserTick));
}

void App::closeWindowDeferred(Window* window) {
    if (window == nullptr) return;
    impl_->pendingClose.push_back(window);
    // 立要求一帧：没有可见窗口时这会走空闲通道，延迟关窗不会因为"没帧"而搁浅
    if (impl_->platform) impl_->platform->requestFrame();
}

bool App::closeWindow(Window* window) {
    for (auto& entry : impl_->windows) {
        if (entry->window != window) continue;
        impl_->platform->destroyWindow(window);   // 跳过 CloseHandler：应用主动关窗
        impl_->reapIfSafe();
        return true;
    }
    return false;
}

Tray* App::createTray(const TrayConfig& config) {
    if (!impl_->platform) return nullptr;
    Tray* tray = impl_->platform->createTray(config);
    if (tray) impl_->trays.emplace_back(tray);
    return tray;
}

bool App::destroyTray(Tray* tray) {
    if (!tray) return false;
    for (auto it = impl_->trays.begin(); it != impl_->trays.end(); ++it) {
        if (it->get() != tray) continue;
        impl_->trays.erase(it);
        return true;
    }
    return false;
}

int App::run() {
    if (!impl_->platform) return 1;
    impl_->platform->runEventLoop();
    impl_->reapClosed();   // 退出前平台已销毁全部窗口
    return 0;
}

void App::quit() {
    if (impl_->platform) impl_->platform->quit();
}

int RunApp(const WindowConfig& window, Slot root, const AppConfig& config) {
    App app(config);
    if (!app.openWindow(window, std::move(root))) return 1;
    return app.run();
}

}  // namespace el
