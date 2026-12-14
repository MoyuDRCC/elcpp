// 框架统一入口：应用只包含这一个头。
#pragma once

#include "el/base.h"
#include "el/version.h"
#include "el/core/animation.h"
#include "el/core/composer.h"
#include "el/core/drag.h"
#include "el/core/focus_group.h"
#include "el/core/input.h"
#include "el/core/shortcut.h"
#include "el/core/locale.h"
#include "el/core/log.h"
#include "el/core/modifier.h"
#include "el/core/semantics.h"
#include "el/core/state.h"
#include "el/core/templates.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"
#include "el/plat/platform.h"
#include "el/plat/single_instance.h"
#include "el/support/undo_stack.h"
#include "el/widgets/widgets.h"
#include "el/ui/file_dialog.h"

#include <memory>

namespace el {

// 图形渲染后端（Default / Auto 均默认走平台原生硬件渲染：Windows 走 Direct2D，Linux 走 Cairo；
// Vulkan 与 D2DSoftware 均需显式开启，无显卡硬件时 D2D 自动兜底至 WIC 软件渲染）
enum class GraphicsBackend : uint8_t { Default = 0, Auto = 1, D2D = 2, Cairo = 3, Vulkan = 4, D2DSoftware = 5 };

// 进程级配置：主题、帧率、热重载。窗口自己的样子（标题、尺寸、边框）在 WindowConfig 里。
struct AppConfig {
    bool dark = false;
    std::string themePath;        // 空：用内置默认表
    bool hotReloadTheme = true;
    int targetFps = 60;           // 帧率上限：默认 60；0 = 跟随当前屏幕刷新率，正值最高也不超过当前屏幕刷新率（06 §4）
    GraphicsBackend backend = GraphicsBackend::Default;
};

// 一个进程可开 N 个窗口：每个窗口一个根闭包、一套视图（06 §2、§8）。
class App {
public:
    explicit App(const AppConfig& config);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // 建窗口 + 建视图。root 是该窗口的根重组闭包（必须按值捕获，01 §3.1）。
    // 窗口关闭后 root 与视图一起释放；关闭时不去拦截 CloseHandler。
    Window* openWindow(const WindowConfig& config, Slot root);
    // 系统级越界浮层：基于 anchorScreenDip 与目标显示器工作区自动防越界翻转，可突破主窗边界
    Window* openFlyout(Window* owner, Rect anchorScreenDip, Placement placement, Size sizeDip, Slot root,
                       bool activateOnShow = false);
    bool closeWindow(Window* window);
    // 进程级托盘：不依赖任何窗口，窗口全关也能常驻
    Tray* createTray(const TrayConfig& config);
    bool destroyTray(Tray* tray);

    // ---- 跨线程投递（EX-4）----
    // 任意线程可调用：消息在 UI 线程按提交顺序执行，一帧内多次投递只触发一次重组。
    // 带 Window* 的版本绑定该窗口（在它自己的视图作用域里执行），窗口销毁后未执行的消息被丢弃。
    // 单参版本是进程级消息：执行时没有窗口视图，禁止访问 State<> / UiContext / window()；
    // 执行完会给所有窗口标脏要一帧，所以"改模型 → 界面自动刷新"不需要额外操作。
    // 前提：投递线程必须在 App 析构前停止（退出顺序由应用保证，02 §4）。
    void post(Slot fn);
    void post(Window* window, Slot fn);
    // 实际生效的渲染后端标识（"d2d" / "cairo" / "vulkan"）
    const char* backendName() const;
    // 导出窗口当前帧缓冲为 PNG（需配合离屏可读后端如 D2DSoftware）
    bool captureWindowPng(Window* window, std::string_view utf8Path);

    // 零可见窗口时的常驻出口（06 §4）：注册后进程不再因"没有窗口"退出，平台在没有可见窗口时
    // 回调一次（冲投递队列、推进后台状态）；fn 为空恢复"无窗口且无托盘即退出"的默认行为。
    void setIdleTick(std::function<void()> fn);

    // 延迟关窗：销毁回调、事件处理、绘制里都可安全调用，真正的销毁在下一帧帧首统一执行。
    // 窗口创建不受此限——销毁回调里建窗是允许的，回收在回调返回后统一做。
    void closeWindowDeferred(Window* window);

    int run();    // 阻塞到 quit()，或"无窗口且无托盘"（注册了 setIdleTick 时只有 quit() 能结束）
    void quit();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 单窗口便捷入口：App + openWindow + run 三行；不是兼容层
int RunApp(const WindowConfig& window, Slot root, const AppConfig& app = {});

}  // namespace el