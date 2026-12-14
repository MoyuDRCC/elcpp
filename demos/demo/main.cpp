// 统一演示程序（elcpp Studio）：组件规范文档 + 生产力工作台 + 布局基准 L01–L17。
// 分层：app（外壳/状态/选项）· ui（原语与窗口件）· views（三个一级视图）· data（示例数据）· content（文档内容）。
#include "app/options.h"
#include "app/shell.h"
#include "app/state.h"
#include "content/bench_pages.h"
#include "content/catalog.h"
#include "content/demo_support.h"
#include "data/services.h"
#include "ui/primitives.h"
#include "views/bench.h"
#include "views/showcase.h"
#include "views/workspace.h"

#if !defined(EL_NO_FORMAT) && !defined(EL_NO_EDITOR)
#include "el/format/editor_bridge.h"
#endif
#ifdef EL_ENABLE_INSPECTOR
#include "el/devtools/inspector.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <string>

using namespace el;
using namespace el::ui;

namespace {

constexpr int kKeyF9 = Key::kF9;   // 快捷键 F9：多窗口演示

// 独立窗口演示：设置窗口有自己的根闭包，与主窗口共享同一个进程与设备；
// 挂成主窗口的属主窗口，由系统负责 z 序、最小化联动与随之销毁（06 §8、20 §3）
void OpenSettingsWindow(App& app, Window* owner) {
    WindowConfig config;
    config.title = L"设置（独立窗口）";
    config.size = { 520.f, 360.f };
    config.minSize = { 380.f, 240.f };
    config.maxSize = { 840.f, 640.f };
    config.resizable = true;
#if !defined(_WIN32)
    config.iconFile = "images/elcpp-studio-64.png";
#endif
    config.owner = owner;

    app.openWindow(config, [&app] {
        Column(Mod().padding(24.f).gapSize(14.f), [&] {
            Text(L"这是一个独立窗口（带最小/最大尺寸约束 380×240 ~ 840×640）。");
            Text(L"它有自己的节点树、焦点链、输入法上下文与交换链，");
            Text(L"和主窗口共享同一应用实例、主题与剪贴板。");
            Row(Mod().gapSize(8.f), [&] {
                Button({ .label = L"依附式模态子窗", .type = ButtonType::Primary, .onClick = [&app] {
                    WindowConfig modalCfg;
                    modalCfg.title = L"依附式模态确认（modalToOwner）";
                    modalCfg.size = { 380.f, 210.f };
                    modalCfg.minSize = { 320.f, 180.f };
                    modalCfg.owner = currentWindow();
                    modalCfg.modalToOwner = true;
                    app.openWindow(modalCfg, [] {
                        Column(Mod().padding(20.f).gapSize(12.f), [] {
                            Text(L"模态期间属主窗口阻塞输入；关闭本窗立即同步归还焦点给设置窗。");
                            Button({ .label = L"关闭并返回", .type = ButtonType::Primary,
                                     .onClick = [] { windowClose(); } });
                        });
                    });
                } });
                Button({ .label = L"关闭本窗口", .onClick = [] { windowClose(); } });
            });
        });
    });
}

struct RelaunchSpec {
    bool requested = false;
    demo::Options nextOpt;
};

// 托盘命令的宿主：命令回调是普通函数指针，靠它带回 App 与主窗口
struct DemoHost {
    App* app = nullptr;
    Window* main = nullptr;
    RelaunchSpec* relaunch = nullptr;
    Tray* tray = nullptr;
#if defined(_WIN32)
    int iconVariant = 1;   // Windows 初始用内嵌应用图标（""），首次点击立即切到 png 验证 WIC 解码
#else
    int iconVariant = 0;   // Linux 初始用应用 png，首次点击立即切到内置默认图标
#endif
    int tooltipRevision = 0;  // 提示文案版本，用于验证 setTooltip
    int menuRevision = 0;     // 菜单文案版本，用于验证 setMenu
    bool badgeVisible = false;
};

// 覆盖层：确认对话框与顶部提示。两者无条件发射，开关由状态决定，保证槽位顺序稳定
void Overlays(const demo::AppState& st) {
    Dialog({ .title = L"确认执行操作",
             .width = 420.f,
             .modal = true,
             .closeOnEsc = true,
             .onClose = [o = st.dialogOpen] { o.set(false); } },
           [&] {
               Column(Mod().gapSize(16.f), [&] {
                   demo::StyledText(L"即将执行：" + st.dialogAction.get() + L"。该操作会立即生效，是否确认继续？",
                                    demo::makeFont(Tk::kFontSizeBase), Tk::kColorTextRegular, Mod(),
                                    Align::Start, 0);
                   Row(Mod().gapSize(8.f).justifyContent(Justify::End), [&] {
                       Button({ .label = L"取消", .onClick = [o = st.dialogOpen] { o.set(false); } });
                       Button({ .label = L"确认执行",
                                .type = ButtonType::Danger,
                                .onClick = [st] {
                                    st.dialogOpen.set(false);
                                    demo::ShowToast(st, 1, L"已完成：" + st.dialogAction.peek());
                                } });
                   });
               });
           },
           st.dialogOpen.get());

    Message({ .type = st.messageType.get(),
              .content = st.messageText.get(),
              .duration = 2600,
              .closable = true,
              .onClose = [o = st.messageOpen] { o.set(false); } },
            st.messageOpen.get());

    // 命令式反馈宿主（showMessage / showNotification / showConfirm 等）
    FeedbackHost();
}

}  // namespace

int main(int argc, char** argv) {
    demo::AnchorWorkingDirectory();
    const demo::Options opt = demo::ParseOptions(argc, argv);

    std::size_t docCount = 0;
    const showcase::DocSection* docs = showcase::sections(&docCount);
    int startSection = 0;
    if (!opt.startSection.empty()) {
        for (std::size_t i = 0; i < docCount; ++i) {
            if (opt.startSection == docs[i].id) {
                startSection = static_cast<int>(i);
                break;
            }
        }
    }
    std::size_t benchCount = 0;
    const bench::PageInfo* pages = bench::pages(&benchCount);

    AppConfig app;
    app.themePath = opt.themePath;
    app.dark = !opt.light;
    app.targetFps = opt.targetFps;
    app.backend = (!opt.screenshotPath.empty() && opt.backend == GraphicsBackend::Default)
                      ? GraphicsBackend::D2DSoftware
                      : opt.backend;

    WindowConfig mainWindow;
    mainWindow.title = L"elcpp Studio";
    mainWindow.size = { 1360.f, 920.f };
    mainWindow.customChrome = true;
    mainWindow.chromeThemeMode = ChromeThemeMode::FollowTheme;
    mainWindow.statsOverlay = opt.stats;
#if !defined(_WIN32)
    mainWindow.iconFile = "images/elcpp-studio-64.png";
#endif

    RelaunchSpec relaunch;
    int code = 0;
    {
        App application(app);
        demo::SetRuntimeBackendName(application.backendName());
#if !defined(EL_NO_FORMAT) && !defined(EL_NO_EDITOR)
        el::format::registerAllWithEditor();
#endif
        // 内容页拿不到根闭包里的 App：登记一次，跨线程投递演示用它 post 回 UI 线程（EX-4）
        showcase::setHostApp(&application);
        DemoHost host;
        host.app = &application;
        host.relaunch = &relaunch;

        Window* main = application.openWindow(mainWindow, [opt, docs, docCount, startSection, pages, benchCount,
                                                          app = &application, &relaunch] {
            demo::AppState st = demo::CreateAppState(opt, startSection);
            st.onSwitchBackend = [opt, st, docs, docCount, benchCount, app, &relaunch](el::GraphicsBackend target) {
                if (target == demo::RuntimeBackend()) return;
                demo::Options next = opt;
                next.startMode = st.mode.peek();
                const int docIdx = std::clamp(st.showcaseIdx.peek(), 0, static_cast<int>(docCount) - 1);
                if (docIdx >= 0 && docs) next.startSection = docs[docIdx].id;
                next.startBench = std::clamp(st.benchIdx.peek(), 0, std::max(0, static_cast<int>(benchCount) - 1));
                next.light = !st.dark.peek();
                next.backend = target;
                relaunch.nextOpt = std::move(next);
                relaunch.requested = true;
                app->quit();
            };

        // 预算采样：稳定后打印内存并退出（tools/budget/run.ps1 用）
        if (opt.budget) {
            UseEffect(0, [] {
                postDelayed(3.0, [] {
                    demo::PrintBudget();
                    platform().quit();
                });
            });
        }
        // 自动化截图导出：等待首帧与可选滚动稳定后，直接导出像素级 PNG 并退出
        if (!opt.screenshotPath.empty()) {
            UseEffect(0x5CA9u, [app, shotPath = opt.screenshotPath] {
                postDelayed(0.55, [app, shotPath] {
                    app->captureWindowPng(currentWindow(), shotPath);
                    platform().quit();
                });
            });
        }

        // 全局快捷键：布局基准模式下 ← / → 与 1–9 / 0 翻页
        UseEffect(1, [st, benchCount, app] {
            setGlobalKeyHandler([st, benchCount, app](Event& e) -> bool {
#ifdef EL_ENABLE_INSPECTOR
                if (el::devtools::handleInspectorShortcut(e)) return true;
#endif
                // F9：开一个独立窗口（多窗口演示，06 §8）
                if (e.type == EventType::KeyDown && e.vk == kKeyF9) {
                    OpenSettingsWindow(*app, currentWindow());
                    return true;
                }
                if (e.type != EventType::KeyDown || st.mode.peek() != 2) return false;
                const int total = static_cast<int>(benchCount);
                const int current = st.benchIdx.peek();
                int next = -1;
                if (e.vk >= '1' && e.vk <= '9') next = e.vk - '1';
                else if (e.vk == '0') next = 9;
                else if (e.vk == Key::kRight) next = (current + 1) % total;
                else if (e.vk == Key::kLeft) next = (current + total - 1) % total;
                if (next < 0 || next >= total) return false;
                st.benchIdx.set(next);
                return true;
            });
        });

        // 服务过滤结果：与模式无关，放根上，切视图不重算
        const uint64_t filterKey =
            std::hash<std::wstring>{}(st.searchQuery.get() + L"|" + st.statusFilter.get());
        const auto& services = UseMemo<demo::ServiceFilter>(filterKey, [&] {
            return demo::FilterServices(st.searchQuery.get(), st.statusFilter.get());
        });

        const int curMode = st.mode.get();
        const int docIndex = std::clamp(st.showcaseIdx.get(), 0, static_cast<int>(docCount) - 1);
        const int benchIndex = std::clamp(st.benchIdx.get(), 0, static_cast<int>(benchCount) - 1);

        // 按模式装配外壳插槽与主画布
        demo::ShellContent chrome;
        if (curMode == 0) {
            chrome = demo::WorkspaceChrome(st, services);
            chrome.main = [&] { demo::WorkspaceCanvas(st, services); };
        } else if (curMode == 1) {
            chrome = demo::ShowcaseChrome(st, docs, docCount, docIndex);
            chrome.main = [&] { demo::ShowcaseCanvas(st, docs, docCount, docIndex); };
        } else {
            chrome = demo::BenchChrome(st, pages, benchCount, benchIndex);
            chrome.main = [&] { demo::BenchCanvas(st, pages, benchCount, benchIndex); };
        }
        demo::Shell(st, chrome);
        // 浮层与 FeedbackHost 放根末尾：不偏移前方主内容区节点序，同层序下命令式确认框稳定压在页内弹窗之上
        Overlays(st);
#ifdef EL_ENABLE_INSPECTOR
        el::devtools::InspectorOverlay();
#endif
        });
        if (!main) return 1;
        host.main = main;

        // 托盘：窗口全关也常驻；左键单击显示主窗口（06 §9）
        // --tray-backend 透传给平台层，Linux 上可强制走框架自绘的 XEmbed 托盘（开发该后端时用）
#if defined(_WIN32)
        if (!opt.trayBackend.empty()) _putenv_s("EL_TRAY_BACKEND", opt.trayBackend.c_str());
#else
        if (!opt.trayBackend.empty()) setenv("EL_TRAY_BACKEND", opt.trayBackend.c_str(), 1);
#endif
        TrayConfig trayConfig;
        trayConfig.id = "elcpp-studio";
        trayConfig.tooltip = L"elcpp Studio";
        trayConfig.darkMenu = !opt.light;
#if !defined(_WIN32)
        // Linux 无 .rc 内嵌资源：与窗口共用打包好的应用图标 PNG；Windows 留空自动读取 exe 内嵌图标资源
        trayConfig.iconFile = L"images/elcpp-studio-64.png";
#endif
        trayConfig.menu = {
            { .label = L"显示主窗口", .command = 1, .bold = true },
            { .label = L"新建设置窗口", .command = 2 },
            { .label = L"", .separator = true },
            { .label = L"切换托盘图标", .command = 4 },
            { .label = L"切换托盘角标红点", .command = 7 },
            { .label = L"刷新托盘提示", .command = 5 },
            { .label = L"重建托盘菜单", .command = 6 },
            { .label = L"", .separator = true },
            { .label = L"退出", .command = 3 },
        };
        trayConfig.user = &host;
        trayConfig.onActivate = [](void* user) {
            auto* h = static_cast<DemoHost*>(user);
            h->main->show();
        };
        trayConfig.onCommand = [](void* user, int command) {
            auto* h = static_cast<DemoHost*>(user);
            switch (command) {
                case 1:
                    h->main->show();
                    break;
                case 2:
                    OpenSettingsWindow(*h->app, h->main);
                    break;
                case 3:
                    h->app->quit();
                    break;
                case 4:  // setIcon：应用 png ↔ 内置默认图标（Windows 走 WIC 解 png，两平台同一份资源）
                    if (h->tray) {
                        h->iconVariant = (h->iconVariant + 1) % 2;
                        h->tray->setIcon(h->iconVariant == 0 ? L"images/elcpp-studio-64.png" : L"");
                    }
                    break;
                case 5:  // setTooltip：带上版本号，肉眼可见已生效
                    if (h->tray) {
                        ++h->tooltipRevision;
                        h->tray->setTooltip(L"elcpp Studio · 提示刷新 " + std::to_wstring(h->tooltipRevision));
                    }
                    break;
                case 6: {  // setMenu：重建菜单，标题带版本号
                    if (!h->tray) break;
                    ++h->menuRevision;
                    const std::wstring tag = L"（v" + std::to_wstring(h->menuRevision) + L"）";
                    h->tray->setMenu({
                        { .label = L"显示主窗口", .command = 1, .bold = true },
                        { .label = L"新建设置窗口" + tag, .command = 2 },
                        { .label = L"", .separator = true },
                        { .label = L"切换托盘图标", .command = 4 },
                        { .label = L"切换托盘角标红点", .command = 7 },
                        { .label = L"刷新托盘提示", .command = 5 },
                        { .label = L"重建托盘菜单", .command = 6 },
                        { .label = L"", .separator = true },
                        { .label = L"退出", .command = 3 },
                    });
                    break;
                }
                case 7:
                    if (h->tray) {
                        h->badgeVisible = !h->badgeVisible;
                        if (h->badgeVisible) h->tray->setBadgeDot(Color(0xFFE5484Du));
                        else h->tray->clearBadgeDot();
                    }
                    break;
                default:
                    break;
            }
        };
        Tray* tray = application.createTray(trayConfig);
        host.tray = tray;

        // 关闭到托盘：只有托盘真的建起来了才拦截，否则关窗就是退出
        if (tray) {
            main->setCloseHandler(&host, [](void* user) -> bool {
                static_cast<DemoHost*>(user)->main->hide();
                return false;
            });
        }

        code = application.run();
        // 后台线程先停再析构 App：App::post 的前提是投递线程不再存活（EX-4）
        showcase::joinWorkers();
    }

    if (relaunch.requested) {
        demo::RelaunchWithOptions(relaunch.nextOpt);
    }
    return code;
}
