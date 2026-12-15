// 平台接口：窗口、消息、DPI、IME、剪贴板、光标。实现见 plat_win。
// 接口层不出现 windows.h，窗口句柄用 void*（09 §4）。
#pragma once

#include "el/base.h"
#include "el/core/semantics.h"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el {

class Window;

// 初显位置（06 §2）：System = 交给系统决定；
// Center = 窗口所在显示器（未显示时为主显示器）的工作区居中，窗口比工作区大时先夹到工作区内
enum class WindowPlacement : uint8_t { System, Center };
enum class WindowState : uint8_t { Normal = 0, Minimized, Maximized };

// 窗口外框/标题栏暗色外观策略：支持浅色内容区配深色顶栏（ForceDark）在失焦与主题同步时保持一致
enum class ChromeThemeMode : uint8_t {
    FollowTheme = 0,  // 跟随当前 Theme::current().dark()（默认）
    ForceDark = 1,    // 强制暗色外框/标题栏（如 Light with Dark Header）
    ForceLight = 2,   // 强制浅色外框/标题栏
};

inline bool resolveChromeDark(ChromeThemeMode mode, bool themeDark) {
    if (mode == ChromeThemeMode::ForceDark) return true;
    if (mode == ChromeThemeMode::ForceLight) return false;
    return themeDark;
}

// 显示器几何描述：采用跨屏统一的全局逻辑坐标（以主显示器缩放比为基准，保证多屏矩形连续不重叠）
struct DisplayInfo {
    Rect boundsDip{};
    Rect workAreaDip{};
    float dpi = 96.f;
    bool primary = false;
    std::wstring name;
};

// 拥有型 RGBA8888 内存图像（非预乘，每行 width * 4 字节），统一服务剪贴板位图、窗口图标与托盘图标
struct RgbaImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
    bool empty() const {
        return width <= 0 || height <= 0 || rgba.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    }
    RgbaImageView view() const {
        return empty() ? RgbaImageView{} : RgbaImageView{ rgba.data(), width, height };
    }
};

using ClipboardImage = RgbaImage;

struct WindowConfig {
    std::wstring title;
    Size size{ 800.f, 600.f };  // DIP
    Size minSize{ 0.f, 0.f };   // DIP 下限（0 表示沿用平台默认/不限）
    Size maxSize{ 0.f, 0.f };   // DIP 上限（0 表示不限）
    bool hasPosition = false;   // true 时使用 position（全局逻辑坐标 DIP）定位初始窗口左上角
    Point position{};
    bool resizable = true;
    bool customChrome = false;  // 无边框：客户区铺满整窗，标题栏由业务自绘（06 §6）
    ChromeThemeMode chromeThemeMode = ChromeThemeMode::FollowTheme;
    float resizeBorder = 6.f;   // 无边框时四周拖拽缩放的命中宽度（DIP）
    bool statsOverlay = false;  // F3 帧统计浮层（每窗口独立）
    bool skipTaskbar = false;   // 工具窗：不占任务栏、不抢焦点（帧泵等辅助窗口）
    bool flyout = false;        // 系统级越界浮层（Windows WS_POPUP|WS_EX_TOOLWINDOW / Linux POPUP_MENU）
    bool activateOnShow = true; // 首次显示时是否激活抢焦点；flyout 浮层默认可设为 false 避免打断属主焦点
    bool initiallyHidden = false;  // 创建后保持隐藏态，不触发首帧呈现
    bool modalToOwner = false;     // 依附式非阻塞模态（不嵌套消息循环）
    bool noRedirectionBitmap = false;  // 合成表面直出：省略系统 GDI 重定向位图，避免大尺寸缩放时内核表面重分配阻塞
    std::string iconFile;       // 窗口图标（PNG/ICO），空表示用系统默认
    RgbaImage iconImage;        // 内存 RGBA8888 窗口图标（优先于 iconFile）
    Window* owner = nullptr;    // 属主窗口：始终浮在它上面、随它最小化、属主销毁时一并销毁
    // 窗口首次显示时的位置：Center 在 ShowWindow 之前算好，不会先出现在系统默认位置再跳过去
    WindowPlacement placement = WindowPlacement::System;
};

// 平台 → 核心的原始输入事件（06 §3）。窗口生命周期不在这条通道上：
// 关闭请求走 Window::setCloseHandler；销毁通知分两条：框架记账走 Platform::setWindowDestroyedHook，
// 应用侧走 Window::setClosedHandler，两者互不覆盖。
enum class InputType : uint8_t {
    PointerDown, PointerUp, PointerMove, PointerLeave, Wheel,
    KeyDown, KeyUp, Char,
    ImeStart, ImeUpdate, ImeCommit, ImeEnd,   // 组合串时序（13 §2）
    FocusLost, FocusGained,
    Resize, DpiChanged, DropFiles, FileDragEnter, FileDragOver, FileDragLeave, EnterSizeMove, ExitSizeMove, Redraw
};

struct InputEvent {
    InputType type = InputType::PointerMove;
    Point pos;                 // DIP 客户区坐标
    int button = 0;
    float wheel = 0.f;
    float wheelX = 0.f;  // 横向滚轮（WM_MOUSEHWHEEL / X11 button 6/7）
    int vk = 0;
    wchar_t ch = 0;
    bool shift = false, ctrl = false, alt = false, repeat = false;
    const wchar_t* text = nullptr;  // IME 组合串 / 结果串
    int textLength = 0;
    Size size{};                    // Resize 事件
    float dpi = 96.f;               // DpiChanged 事件
    const wchar_t* const* files = nullptr;
    int fileCount = 0;
};

using InputSink = void (*)(void* user, const InputEvent& ev);
// 帧回调：由平台在"有帧请求或到达定时唤醒时间"时同步调用（06 §4）
using FrameHandler = void (*)(void* user);
// 关闭请求：返回 false 表示拦截（如收起到托盘）；未设置表示允许关闭
using CloseHandler = bool (*)(void* user);
// 窗口已销毁：应用侧通知（应用在这个槽位回收自己的窗口状态）。
// 回调发生在 CloseHandler 与 DestroyWindow 之后，user 必须活到这一刻；
// 在 CloseHandler 里就释放窗口状态的应用不要用本回调。
using ClosedHandler = void (*)(void* user);
// 框架记账：窗口对象释放前回调一次，App 层据此回收视图、Surface 与投递令牌
using WindowDestroyedHook = void (*)(void* user, Window* window);

enum class A11yEvent : uint8_t {
    Focus,
    ValueChanged,
    NameChanged,
    StructureChanged,
    Toggle,
    Invoke,
    ExpandedChanged,
    SelectionChanged,
    RangeValueChanged
};

// ---- 无障碍：语义快照（19 §3/§4/§5.1）----
// core 按布局树生成，平台层只读导出（Win32 UIA / Linux AT-SPI2）。坐标是窗口客户区 DIP，平台负责换算成屏幕像素。
struct A11yNode {
    uint32_t id = 0;                 // 稳定节点 id：节点回收后不再复用
    int parent = -1;                 // 快照内索引；-1 = 属于根窗口
    Rect bounds{};
    Role role = Role::Presentation;
    std::wstring label;
    std::wstring value;
    std::wstring hint;
    bool disabled = false;
    bool checked = false;
    bool selected = false;
    bool selectable = false;
    bool expanded = false;
    bool expandable = false;
    bool focusable = false;
    bool focused = false;
    bool offscreen = false;
    bool live = false;
    bool invokable = false;          // 有 invoke 动作
    bool togglable = false;          // 有 checked 语义（Switch/Checkbox）
    bool valueSettable = false;      // 可写 Value
    bool hasRange = false;           // 有数值范围语义（Slider/ProgressBar/InputNumber/Rate）
    bool rangeSettable = false;      // 可写 RangeValue
    double valueNow = 0.0;
    double valueMin = 0.0;
    double valueMax = 100.0;
    double valueStep = 1.0;
    int32_t setSize = 0;             // 集合总条数（19 §5.1，0 表示未提供）
    int32_t posInSet = 0;            // 1-based 序号（0 表示未提供）
    int32_t rowCount = 0;            // Table 行数
    int32_t colCount = 0;            // Table 列数
    int32_t rowIndex = -1;           // Cell 0-based 行号
    int32_t colIndex = -1;           // Cell 0-based 列号
};

// core → 平台的接缝：所有回调都只在 UI 线程被调用
struct A11yHost {
    void* user = nullptr;
    void (*collect)(void* user, Window* window, std::vector<A11yNode>& out) = nullptr;
    void (*invoke)(void* user, Window* window, uint32_t nodeId) = nullptr;
    void (*setValue)(void* user, Window* window, uint32_t nodeId, const wchar_t* text) = nullptr;
    void (*setFocus)(void* user, Window* window, uint32_t nodeId) = nullptr;
    void (*setRangeValue)(void* user, Window* window, uint32_t nodeId, double value) = nullptr;
    void (*select)(void* user, Window* window, uint32_t nodeId) = nullptr;
    void (*toggleExpand)(void* user, Window* window, uint32_t nodeId) = nullptr;
};

// 一个窗口：几何、显隐、输入绑定、输入法、光标、模态状态都在这里。
// 所有方法只能在 UI 线程调用（06 §1 不变量 6）。
class Window {
public:
    virtual ~Window() = default;

    // ---- 几何与外观 ----
    virtual int id() const = 0;        // 进程内稳定编号：诊断输出与业务日志用
    virtual Size size() const = 0;     // DIP
    virtual float dpi() const = 0;
    virtual void* nativeHandle() const = 0;
    virtual void setTitle(std::wstring_view title) = 0;
    // 同步系统窗口外观（Win11 DWM 暗色模式与 1px 外框色），切换主题时无缝融合
    virtual void setChromeAppearance(bool dark, Color borderColor) = 0;
    virtual void setChromeThemeMode(ChromeThemeMode mode) { (void)mode; }
    virtual ChromeThemeMode chromeThemeMode() const { return ChromeThemeMode::FollowTheme; }
    virtual void invalidate() = 0;

    // ---- 显隐与窗口操作 ----
    virtual void minimize() = 0;
    virtual void toggleMaximize() = 0;
    virtual void hide() = 0;      // 托盘应用：收起而不销毁
    virtual void show() = 0;
    virtual bool isVisible() const = 0;
    virtual bool isMaximized() const = 0;
    virtual void close() = 0;     // 走 WM_CLOSE，可被 CloseHandler 拦截
    virtual Rect frameBounds() const { return { 0.f, 0.f, size().w, size().h }; }
    virtual void setFrameBounds(const Rect& screenDip) { (void)screenDip; }
    virtual void activate() { show(); }
    virtual WindowState windowState() const { return isMaximized() ? WindowState::Maximized : WindowState::Normal; }
    virtual void setStateChangedHandler(std::function<void(WindowState)> cb) { (void)cb; }
    virtual void setActivationChangedHandler(std::function<void(bool active)> cb) { (void)cb; }
    virtual void requestAttention(bool critical = false) { (void)critical; }

    // ---- 交互绑定 ----
    // setInputSink / setFrameHandler 由框架自己接线（输入与帧），应用不要覆盖；
    // setCloseHandler / setClosedHandler 归应用使用，框架不碰。
    virtual void setInputSink(void* user, InputSink sink) = 0;
    virtual void setFrameHandler(void* user, FrameHandler handler) = 0;
    virtual void setCloseHandler(void* user, CloseHandler handler) = 0;
    virtual void setClosedHandler(void* user, ClosedHandler handler) = 0;
    virtual void requestFrame() = 0;                    // 本窗口标脏，下一个门闸出帧
    virtual void requestFrameAt(double secondsFromNow) = 0;

    // ---- 输入法 / 光标 / 拖拽 / 模态 ----
    virtual void setImeEnabled(bool enabled) = 0;
    virtual void setImeCompositionRect(const Rect& caretDip) = 0;   // 客户区 DIP
    virtual void cancelImeComposition() = 0;                        // 13 §4
    virtual void setCursor(CursorShape shape) = 0;
    // 交由系统进入拖拽移动（等价 HTCAPTION），用于自绘标题栏的空白区域
    virtual void beginWindowDrag() = 0;
    // 本窗口是否处于系统模态循环（拖拽/缩放）
    virtual bool inModalLoop() const = 0;
    // 首帧呈现完成后由核心通知平台（Win32 据此非阻塞解除启动期 DWMWA_CLOAK 防闪遮罩）
    virtual void notifyFirstFramePresented() {}
};

// ---- 托盘（06 §9）----
// 菜单项刻意保持扁平：托盘菜单的绝大多数用法是"显示主窗口 / 设置 / 退出"。
struct TrayMenuItem {
    std::wstring label;
    int command = 0;        // 应用自定义命令号；回调时原样返回
    bool separator = false; // true：分隔线，label/command 忽略
    bool enabled = true;
    bool bold = false;      // 视觉加粗（通常给"显示主窗口"）
};

// 文件类型过滤器（06 §10）：label 显示在类型下拉里，extensions 是扩展名列表（".png,.jpg"）
struct FileFilter {
    std::wstring label;
    std::wstring extensions;
};

struct TrayConfig {
    std::string id;                     // 应用标识（Linux SNI Id）；空则自动取可执行文件名
    std::wstring tooltip;               // 悬停提示
    std::wstring iconFile;              // 图标路径（.ico / .png / .bmp）；空则用应用图标
    std::vector<TrayMenuItem> menu;     // 空：右键不弹菜单
    bool darkMenu = false;              // 自绘托盘菜单（Linux XEmbed）初始暗色外观
    void* user = nullptr;
    void (*onCommand)(void* user, int command) = nullptr;
    void (*onActivate)(void* user) = nullptr;   // 左键单击
};

// 进程级能力：不依赖任何可见窗口，窗口全关也能常驻
class Tray {
public:
    virtual ~Tray() = default;                              // 析构 = NIM_DELETE
    virtual void setTooltip(std::wstring_view tooltip) = 0;
    virtual void setIcon(std::wstring_view iconFile) = 0;
    virtual void setIconRgba(RgbaImageView image) = 0;
    virtual void setBadgeDot(Color color) { (void)color; }
    virtual void clearBadgeDot() {}
    virtual void setMenu(std::vector<TrayMenuItem> menu) = 0;
    // 切换自绘菜单明暗外观（原生菜单平台默认空实现）
    virtual void setDarkMode(bool dark) { (void)dark; }
};

// 系统级原生通知描述：level 0=信息 / 1=警告 / 2=错误
struct SystemNotification {
    std::wstring title;
    std::wstring body;
    int level = 0;
};

// 进程级服务：消息循环、帧门闸、剪贴板、无障碍转发、窗口与托盘的创建。
class Platform {
public:
    virtual ~Platform() = default;

    // 每个窗口一份；可多次调用（06 §2 的创建顺序不变：先可见、后建设备）
    virtual Window* createWindow(const WindowConfig&) = 0;
    // 程序化销毁：跳过 CloseHandler（应用主动关窗，而不是用户点关闭）
    virtual void destroyWindow(Window*) = 0;
    // 模态对话框期间屏蔽属主窗口的输入（06 §10）：Windows 用 EnableWindow 交给系统，
    // X11 没有等价机制，由平台丢弃该窗口的指针与键盘事件
    virtual void setWindowInputBlocked(Window*, bool blocked) = 0;
    // 框架记账：窗口对象释放前回调一次（App 层注册，应用不需要设置）
    virtual void setWindowDestroyedHook(void* user, WindowDestroyedHook hook) = 0;
    virtual Tray* createTray(const TrayConfig&) = 0;
    virtual void runEventLoop() = 0;   // 阻塞到 quit()，或"无窗口且无托盘"
    virtual void quit() = 0;
    // 广播：唯一允许跨线程调用的入口，唤醒全部窗口
    virtual void requestFrame() = 0;
    // 零可见窗口时的帧出口（06 §4）：平台在 requestFrame() 且没有任何可见窗口时回调一次（UI 线程），
    // 用于冲洗投递队列、延迟关窗、主题热重载及用户常驻回调；fn 为空表示撤掉该通道。
    virtual void setIdleTick(std::function<void()> fn) = 0;
    // 常驻保活开关：为 true 时“无窗口且无托盘”也不自动退出事件循环（由 App::setIdleTick 控制）
    virtual void setKeepAlive(bool keepAlive) { (void)keepAlive; }
    // 同步嵌套帧循环（06 §10）：把调用线程借给 UI，界面照常出帧、照常收输入，直到 done() 为真。
    // 框架的模态对话框（ui::showFileDialog）靠它把"同步接口"与"界面继续活着"接在一起。
    // 只能在事件回调里调用；已经在嵌套循环里时立即返回 false（不重入）。
    virtual bool runModalLoop(const std::function<bool()>& done) = 0;
    // 帧率上限：0 = 跟随当前屏幕刷新率；正值最高不超过当前屏幕刷新率，超出上限的帧请求推迟到下一个时间片（06 §4）
    virtual void setTargetFps(int fps) = 0;
    virtual int targetFps() const = 0;
    // 平台若未启用帧门闸且由交换链承担垂直同步阻塞，首个提交窗口返回 true；已由平台门闸控帧时返回 false（06 §4）
    virtual bool claimVsyncBarrier() = 0;

    virtual std::wstring clipboardText() = 0;
    virtual void setClipboardText(std::wstring_view text) = 0;
    // 敏感文本写入剪贴板（口令/密钥）：通知系统剪贴板历史、云同步与监视器忽略该条目
    virtual void setClipboardTextConcealed(std::wstring_view text) { setClipboardText(text); }
    // 无锁探测剪贴板是否存在文本格式（避免在快捷键守卫等高频路径全量拷贝大段剪贴板文本）
    virtual bool hasClipboardText() { return !clipboardText().empty(); }
    // 剪贴板位图：粘贴截图/复制图像用（无图像或平台不支持时返回空 / false）
    virtual bool hasClipboardImage() { return false; }
    virtual ClipboardImage clipboardImage() { return {}; }
    virtual bool setClipboardImage(const ClipboardImage& image) { (void)image; return false; }
    // 剪贴板文件列表（如 Windows 资源管理器/微信复制文件写入的 CF_HDROP）
    virtual bool hasClipboardFiles() { return false; }
    virtual std::vector<std::wstring> clipboardFiles() { return {}; }
    // 是否仅含办公软件富文本/表格快照（用于避免 Excel/Word 复制文字时误把预览位图当附件粘贴）
    virtual bool clipboardHasOfficeRichFormat() { return false; }
    // 系统级桌面通知（Windows 托盘气泡/通知；不支持的平台安全返回 false）
    virtual bool showSystemNotification(const SystemNotification& notice) { (void)notice; return false; }
    // 原生跨窗口文件拖出（Windows OLE DoDragDrop + CF_HDROP；应在左键按下拖动开始后调用）
    virtual bool startFileDrag(const std::vector<std::wstring>& paths) { (void)paths; return false; }
    // 交给系统默认程序打开（http/https/mailto 或本地文件）；失败只记日志
    virtual void openUrl(std::wstring_view url) = 0;
    // 调试输出（core 不含 windows.h，日志经此接缝转发到 OutputDebugString）
    virtual void debugOutput(const char* utf8Line) = 0;
    // 无障碍：注册语义快照来源（App 层注册一次）；状态变化时 core 调 notifyA11y
    virtual void setA11yHost(const A11yHost& host) = 0;
    virtual void notifyA11y(Window* window, A11yEvent ev, uint32_t nodeId) = 0;
    // 无障碍客户端是否已接入：未接入时核心跳过逐帧语义树收集与哈希 diff
    virtual bool a11yActive(Window* window) const { (void)window; return false; }

    // 多显示器几何查询与屏幕坐标命中窗口（用于布局恢复与跨窗拖放）
    virtual std::vector<DisplayInfo> displays() const { return {}; }
    virtual Window* windowFromScreenPoint(Point screenDip) const {
        (void)screenDip;
        return nullptr;
    }

    // 系统外观与无障碍偏好快照（跨平台统一查询与变更通知）
    struct SystemPreferences {
        bool darkTheme = false;
        bool reduceMotion = false;
        bool highContrast = false;
        bool reduceTransparency = false;
        float textScale = 1.f;
        Color accentColor = Color(0u);  // a()==0 表示平台未提供

        bool operator==(const SystemPreferences& o) const {
            return darkTheme == o.darkTheme && reduceMotion == o.reduceMotion &&
                   highContrast == o.highContrast && reduceTransparency == o.reduceTransparency &&
                   std::fabs(textScale - o.textScale) < 1e-3f && accentColor.argb == o.accentColor.argb;
        }
        bool operator!=(const SystemPreferences& o) const { return !(*this == o); }
    };

    // 系统外观与无障碍偏好感知：查询当前系统快照并订阅变更事件（UI 线程回调）
    virtual SystemPreferences systemPreferences() const { return {}; }
    virtual void setSystemPreferencesChangedHandler(std::function<void(const SystemPreferences&)> cb) { (void)cb; }
    // 单格鼠标滚轮对应的 DIP 步长（Windows 遵循 SPI_GETWHEELSCROLLLINES，默认 3 行 × 32 DIP = 96 DIP）
    virtual float wheelStepDip() const { return 96.f; }

    // 系统会话与电源事件（锁屏/解锁/休眠/唤醒）
    enum class SessionEvent : uint8_t { Locked, Unlocked, Suspending, Resumed };
    virtual void setSessionEventHandler(std::function<void(SessionEvent)> cb) { (void)cb; }
    // 系统级用户闲置时长（毫秒）
    virtual uint64_t systemIdleMs() const { return 0; }
    // 自定义 URI Scheme 查询与用户级注册
    struct UriSchemeInfo {
        bool registered = false;
        std::wstring command;
        bool matchesCurrentApp = false;
    };
    virtual UriSchemeInfo queryUriScheme(std::wstring_view scheme) const {
        (void)scheme;
        return {};
    }
    virtual bool registerUriScheme(std::wstring_view scheme, std::wstring_view displayName) {
        (void)scheme;
        (void)displayName;
        return false;
    }
};

}  // namespace el
