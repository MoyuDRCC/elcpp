// 发射契约：组件函数返回 void，通过线程局部 Composer 发射（D14 / 01 §3）。
// 组件作者只接触本文件的 Emit / 钩子 / 修饰符，不接触节点树。
#pragma once

#include "el/base.h"
#include "el/core/animation.h"
#include "el/core/input.h"
#include "el/core/log.h"
#include "el/core/modifier.h"
#include "el/core/semantics.h"
#include "el/core/state.h"
#include "el/gfx/canvas.h"
#include "el/gfx/text_shaper.h"
#include "el/plat/platform.h"

#include <concepts>
#include <functional>
#include <memory>
#include <string>

namespace el {

// 组件类型：模板注册与槽位类型判定共用（14 §2）
enum class ComponentKind : uint16_t {
    None = 0,
    // 原语
    Box, PaintBox, Text, Icon, Code,
    // 基础
    Button, Input, Checkbox, Radio, Switch, Slider, Link, Tag, Badge, Divider, Space,
    // 复合与新增
    Card, RowCol, Select, Table, Form, Tooltip, Popover, Dialog, Message,
    Tabs, Breadcrumb, Segmented, Dropdown, Alert, Progress, Drawer, Empty, Tree, Image,
    Loading, MessageBox, ContextMenu, Result,
    // 第二轮组件（element-plus 对照清单）
    Menu, Splitter, Steps, Collapse, Descriptions, Statistic, Countdown, Timeline, Skeleton,
    Avatar, Notification, Popconfirm, InputNumber, VirtualList, Rate, Transfer, Upload, Carousel,
    Cascader, TreeSelect, DatePicker, TimePicker, ColorPicker, Autocomplete, InputTag, Tour,
    Watermark, Calendar, InputOtp, Mention,
    // 图表、数学公式、Markdown、终端与代码编辑器组件
    Chart, Formula, Mermaid, Markdown, Terminal, CodeEditor, CodeDiff,
    // AI Agent 工作台与专业预览器扩展组件
    DockSpace, RichComposer, ShortcutRecorder, TextShimmer, RichText, PdfViewer, Spreadsheet, DocxViewer, PptxViewer,
    WebView,
    Count_
};

// 交互状态位（08 §3）：引擎在绘制前写入 VisualBase::state
enum StateBit : uint32_t {
    kHover = 1u << 0,
    kActive = 1u << 1,
    kFocus = 1u << 2,
    kDisabled = 1u << 3,
    kSelected = 1u << 4,
    kChecked = 1u << 5,
    kLoading = 1u << 6,
};

// 所有组件 Visual 的基类：state 与几何由引擎写，组件与模板只读（14 §3）
struct VisualBase {
    mutable uint32_t state = 0;
    mutable float hoverT = 0.f;   // 零重组交互过渡进度（0..1，引擎每帧平滑推进）
    mutable float activeT = 0.f;
    mutable float focusT = 0.f;
    mutable Rect bounds;          // 节点绝对矩形（窗口坐标）
    mutable Rect content;         // 去掉内边距后的内容矩形
    mutable Rect anchor;          // 覆盖层锚点矩形（弹层用）
};
using VisualPtr = std::shared_ptr<VisualBase>;

using DrawFn = void (*)(const void* visual, Canvas& canvas);
// 首选尺寸：只读 visual，按父容器给的内容区约束报尺寸（02 §2）
using MeasureFn = Size (*)(const void* visual, const Constraints& constraints);
using Slot = std::function<void()>;
using EventFn = std::function<bool(Event&)>;

enum class LayoutKind : uint8_t { Leaf, Row, Column, Stack, Grid, Scroll, World };

struct GridTrack {
    float value = 0.f;
    bool star = false;  // true: 权重；false: 固定 DIP
};
struct GridSpec {
    const GridTrack* tracks = nullptr;
    uint16_t count = 0;
    float gap = 0.f;
};
// 滚动条留槽策略：控制滚动条占宽排布或悬浮覆盖
enum class ScrollbarGutter : uint8_t {
    Auto,     // 默认：溢出且 showBar=true 时为滚动条预留独立槽位，避免遮挡内容与抢占右侧点击
    Stable,   // showBar=true 时始终预留槽位（对齐 CSS scrollbar-gutter: stable），显隐不引起内容回流
    Overlay,  // 纯悬浮覆盖（不占布局空间）
};

// 滚动：offset >= 0 表示受控（虚拟列表用它），< 0 表示节点内部维护。
// bothAxes=true 开启横纵双轴滚动：纵向走 offset/contentExtent/onScroll，横向走 offsetX/contentExtentX/onScrollX。
struct ScrollSpec {
    Orientation axis = Orientation::Vertical;
    float offset = -1.f;         // >=0 表示受控（虚拟列表），由组件自己保存偏移
    float contentExtent = 0.f;   // 受控时内容总长，用于滚动条与钳制
    bool showBar = true;
    float barOpacity = 1.f;      // 滚动条附加不透明度系数 [0, 1]（支持外部静音淡出）
    ScrollbarGutter gutter = ScrollbarGutter::Auto;  // 滚动条布局留槽策略
    std::function<void(float)> onScroll;  // 受控模式下的偏移变更回调
    // 受控模式下的滚轮增量回调（deltaDip 像素增量 + 是否离散整格滚轮）：返回 true 表示已消费，false 继续冒泡给外层滚动容器
    std::function<bool(float deltaDip, bool discrete)> onWheel;
    // ---- 双轴扩展（默认关闭，完全兼容既有单轴用法） ----
    bool bothAxes = false;
    float offsetX = -1.f;
    float contentExtentX = 0.f;
    std::function<void(float)> onScrollX;
    // 非受控模式下的轻量滚动观察回调：偏移真实变化时触发，不自动强制重组
    std::function<void(float)> onOffsetObserved;
};

enum class Placement : uint8_t {
    BelowStart, BelowCenter, BelowEnd,
    AboveStart, AboveCenter, AboveEnd,
    LeftStart, LeftCenter, LeftEnd,
    RightStart, RightCenter, RightEnd,
    Center, TopCenter,
    AtPoint   // 左上角落在 OverlaySpec::at（上下文菜单等指针定位浮层）
};

struct OverlaySpec {
    int32_t z = 1000;                    // z.dropdown / z.dialog / z.message 等
    Placement placement = Placement::BelowStart;
    Point at;                            // placement == AtPoint 时的窗口坐标左上角
    void* anchor = nullptr;              // NodeRef 的裸指针；空表示相对窗口
    bool hasAnchorRect = false;          // 为 true 时以 anchorRect 作为虚拟锚点矩形（忽略 anchor）
    Rect anchorRect{};                   // 窗口客户区逻辑坐标下的虚拟锚点矩形（供 Popover 锚定光标/单词）
    bool modal = false;
    bool dismissOnOutsideClick = true;   // 点击浮层外部时是否触发 onDismiss（autoClose=false / 悬停弹层可关闭）
    float margin = 8.f;
    Point offset;                        // 放置后的微调偏移（箭头让位、贴边修正）
    std::function<void()> onDismiss;     // Esc / 点击外部
    bool dismissIgnoreAnchor = false;    // 为 true 时点击锚点节点不触发外部关闭（Autocomplete 移动光标等）
    bool hideWhenAnchorOffscreen = false; // 为 true 且锚点已完全滚出窗口/滚动裁剪视口时自动隐藏浮层
};

struct NodeRef {
    void* p = nullptr;
    bool valid() const { return p != nullptr; }
};

// 节点交互重绘策略：默认 None（显式声明），核心不按 ComponentKind 硬编码猜测
enum class InteractionPaintPolicy : uint8_t {
    None,        // 不触发核心悬停标脏与过渡补帧（默认）
    InstantOnly, // 仅依赖 kHover/kActive/kFocus 离散开关绘制（悬停切换局部重绘 1 帧，不跑过渡补帧）
    Animated,    // 消费 hoverT/activeT/focusT 连续插值（状态切换时运行平滑过渡补帧）
};

struct EmitSpec {
    ComponentKind kind = ComponentKind::None;
    VisualPtr visual;
    DrawFn draw = nullptr;       // 默认绘制（模板可覆盖）
    DrawFn drawOver = nullptr;   // 子节点之后绘制（滚动条等）
    MeasureFn measure = nullptr; // 首选尺寸
    LayoutKind layout = LayoutKind::Leaf;
    GridSpec grid{};
    ScrollSpec scroll{};
    InteractionPaintPolicy interactionPaint = InteractionPaintPolicy::None;
    TransitionSpec transition{}; // 节点级零重组位姿/透明度/FLIP 过渡（默认关闭，按需启用）
    bool focusable = false;
    bool hitTestable = true;
    float hitSlop = 0.f;
    EventFn onEvent;             // 指针/键盘/IME 事件
    const Semantics* semantics = nullptr;  // 语义描述（19 的无障碍来源）
    bool modal = false;          // 焦点陷阱
    bool textInput = false;      // 获得焦点时需要打开 IME（13 §4.1）
    bool autoCaretBlink = true;  // 随 textInput 启用核心呼吸光标；自绘光标组件可设为 false 避免静止唤醒
    bool customFocusRing = false; // 组件已自绘聚焦光晕（如 Input / Select），根层不再重复叠加
    // 捕获阶段：指针事件先沿祖先链自上而下交给带该标记的节点，再走正常冒泡。
    // 用于"包裹层要接管子节点会 e.stop() 的点击"（Dropdown / Popover 的触发器）
    bool capture = false;
    // 惰性子树（等价 HTML inert）：子节点照常排版与绘制（保留内部状态），但不参与命中、滚动条与键盘焦点收集
    bool inert = false;
    // 键位独占：聚焦时让渡 CaptureNonText 级别快捷键给本节点（终端、代码编辑器、快捷键录制器）
    bool captureKeys = false;
    // 子节点完成最终放置后通知，只读几何并更新下一轮布局所需的内部状态。
    void (*onLayout)(const VisualBase& visual, Size size) = nullptr;
};

// ---- 节点几何（NodeRef 存的是元素 id，可跨帧安全查询） ----
bool nodeRect(NodeRef ref, struct Rect* out);  // 布局后的绝对矩形；节点不存在返回 false
bool nodeWindowRect(NodeRef ref, struct Rect* out);  // 叠加所有祖先仿射变换后的真实窗口客户区包围盒
// 原地更新节点绘制期仿射变换，仅标脏并重绘（compose = 0）
bool setNodeTransform(NodeRef ref, Point translate, float scaleX, float scaleY,
                      float originX = 0.f, float originY = 0.f, float rotationDeg = 0.f);
// 将当前焦点节点 abs 空间内的光标矩形经全链路仿射变换换算至窗口 DIP 并上报平台 IME，返回窗口矩形
Rect setFocusedImeRect(const Rect& rectInNodeAbs);
// 请求把焦点移到指定节点；默认按非键盘落焦处理（不强亮键盘焦环），键盘导航路径显式传 keyboard = true
void requestFocus(NodeRef ref, bool keyboard = false);
// 将焦点移至指定容器内的首个可聚焦后代（表单校验失败自动定位到对应控件）
bool focusFirstIn(NodeRef container, bool keyboard = false);
// 向上查找最近滚动祖先并将目标节点滚入视口（表单校验/锚点定位用）
bool scrollNodeIntoView(NodeRef ref, float margin = 12.f);
// 当前焦点节点；没有焦点或不在当前窗口时返回空
NodeRef focusedNode();
// 当前焦点是否处于键盘导航可见态（用于容器向子项转发焦点时保留来源，避免鼠标点击误升焦）
bool isFocusVisible();
// 当前焦点节点的跨帧稳定 id（不随树前部增删与 elementId 重排而漂移；0 = 无焦点）
uint32_t focusedNodeId();
void requestFocusById(uint32_t id, bool keyboard = false);
float nodeScrollOffset(NodeRef ref);          // 滚动容器当前偏移（双轴时为纵向偏移）；非滚动节点返回 0
float nodeScrollMaxOffset(NodeRef ref);       // 滚动容器当前最大可滚偏移；非滚动节点返回 0
void setScrollOffset(NodeRef ref, float offset, bool smooth = false);  // 设置滚动偏移（smooth=true 时非受控容器平滑过渡）
float nodeScrollOffsetX(NodeRef ref);         // 双轴或横向滚动容器当前横向偏移
void setScrollOffsetX(NodeRef ref, float offset, bool smooth = false); // 设置横向滚动偏移（内部按内容范围钳制）

// ---- 发射 ----
NodeRef Emit(const EmitSpec& spec, Modifier m = {}, Slot content = {});
void EmitOverlay(const OverlaySpec& spec, const EmitSpec& node, Modifier m, Slot content);

// ---- 服务（平台与文本整形）：由应用装配层注入 ----
TextShaper& shaper();
Platform& platform();
// 空安全访问：日志等在平台尚未注入时也要能工作
TextShaper* shaperOrNull();
Platform* platformOrNull();
class Surface;
// 当前窗口：组件与窗口操作都作用在"正在出帧/派发事件的那个窗口"上（06 §3）
Window& window();
Window* currentWindow();
Surface* currentSurfaceOrNull();
// 推动焦点前进/后退（供 WebView2 等原生宿主 Tab 移出焦点时回到主框架焦点链）
void moveFocusInCurrentView(int direction);
// 将原生宿主未消费的宿主级快捷键回传当前视图输入管线
void dispatchKeyInCurrentView(int vk, bool ctrl, bool shift, bool alt);
// 只重绘 / 重排请求（组件内部状态变化、光标闪烁）
void requestRedraw();
// 绘制期续帧（原生 VSync，仅重绘不触发 compose / layoutAll）：
// 在节点绘制回调内调用时自动记录当前节点局部脏区，仅重绘该区域；节点被视口裁剪跳过时自动停止续帧。
void requestPaintFrame();
// 请求仅重绘指定窗口逻辑矩形（供自定义局部动画按需标脏，避免整窗重绘）
void requestPaintRect(const Rect& windowDipRect);
void requestLayout();
// 强制下一帧重组（组件内部需要重算结构时使用）
void requestCompose();
// 跨线程窗口投递范围：
//   Recompose    — 执行后触发重组（兼容既有 App::post）
//   RedrawOnly   — 执行后仅标脏重绘（高频数据流零重组）
//   CallbackOnly — 仅在窗口视图作用域内执行回调，是否标脏由回调内部自行决定（如 ?2026h 同步输出暂缓重绘）
enum class PostScope : uint8_t { Recompose, RedrawOnly, CallbackOnly };
namespace detail {
class PostChannel {
public:
    virtual ~PostChannel() = default;
    virtual bool enqueue(Slot fn, PostScope scope) = 0;
};
}  // namespace detail
struct WindowPostToken {
    std::weak_ptr<detail::PostChannel> channel;
    bool valid() const { return !channel.expired(); }
};
WindowPostToken currentWindowPostToken();
bool postToWindow(const WindowPostToken& token, Slot fn, PostScope scope = PostScope::RedrawOnly);
// 续帧节流：同一窗口内 minIntervalMs 最多安排一次 requestRedraw（转圈类动画用）
void scheduleRedrawTick(double minIntervalMs = 16.0);
// UI 线程延时任务：帧首统一执行，用于 Tooltip 延迟、Message 自动关闭等
// （06 §4 只允许"消息 / 动画到期 / 光标闪烁"三个唤醒源，定时器统一挂帧时钟）
void postDelayed(double seconds, std::function<void()> fn);
// 标准化帧工作量统计（只读快照：供性能观测卡、--budget 预算采样、Inspector 与回归测试共用）
struct FrameWorkStats {
    uint64_t framesRendered = 0;
    uint64_t composeRuns = 0;
    uint64_t memoSkips = 0;
    uint64_t memoRuns = 0;
    uint64_t nodesCreated = 0;
    uint64_t nodesDestroyed = 0;
    uint64_t layoutRuns = 0;
    uint64_t nodesMeasured = 0;
    uint64_t measureCacheHits = 0;
    uint64_t fullPaintFrames = 0;
    uint64_t partialPaintFrames = 0;
    uint64_t partialPassCount = 0;
    uint64_t frameRequests = 0;
};
FrameWorkStats currentFrameWorkStats();

// 注册进程级可回收内存缓存钩子（由窗口空闲/切会话/最小化裁剪统一回调）
namespace detail {
void postAfterLayout(std::function<void()> fn);
// 布局回调请求在当前帧绘制前追加一次同步收敛（如 VirtualList 尺寸变化贴底重测）
void requestSameFrameSettle();
void registerMemoryTrimHook(void (*fn)(bool aggressive));
// 诊断用：返回跨帧保留节点 Node 的静态字节占用
size_t nodeByteSize();
// 滚动条留槽尺寸（供布局与虚拟列表粘性头对齐滚动条独立槽宽）
float scrollBarGutterSize();
}
// 主动触发当前窗口图形、文本与组件缓存裁剪（aggressive=false 保留当前热缓存）
void trimWindowCaches(bool aggressive = false);
// 光标闪烁相位：有文本控件聚焦时平滑呼吸（04 §5）
bool caretVisibleNow();
float caretAlphaNow();
void resetCaretBlink();
// 当前窗口是否处于激活态（失焦时标题栏与强调控件柔和降权）
bool windowIsActive();
// 运行期切换亮/暗主题（只重绘不重建树，07 §9）
void applyThemeMode(bool dark);
// 全局快捷键表：焦点链未消费的按键最后到这里（05 §6）
void setGlobalKeyHandler(std::function<bool(Event&)> handler);
// 检测当前窗口是否有可见覆盖层（右键菜单 / Dropdown / Modal Dialog / 浮窗）与 dipRect 相交（供 NativeWebView Airspace 避让）
bool hasActiveOverlayIntersecting(const Rect& dipRect);
// 绘制期查询：将当前节点的局部矩形映射到窗口 DIP 坐标，并获取祖先 Scroll/Clip 叠加后的可视裁剪区
Rect mapPaintRectToWindow(const Rect& localDipRect);
Rect currentPaintClipRect();
int currentPaintOverlayIndex();
// 登记当前绘制次序下的同层遮挡矩形（如 DockSpace 浮窗），并支持检测某序号之后是否出现遮挡
size_t currentPaintOccluderCount();
void registerPaintOccluder(const Rect& windowDipRect);
bool hasPaintOccluderIntersecting(const Rect& windowDipRect, size_t sinceIndex, int afterOverlayIndex = -1);
// 注册帧末原生表面同步回调（在 paintAll 完成后触发，用于自动隐藏未参与本帧绘制的原生子窗口）
uint64_t registerNativeSurfaceSync(std::function<void(uint64_t paintEpoch)> fn);
void unregisterNativeSurfaceSync(uint64_t id);
uint64_t currentPaintEpoch();

// 当前窗口的窗口操作（无边框自绘标题栏用）：拖拽移动、最小化、最大化/还原、关闭
void windowBeginDrag();
void windowMinimize();
void windowToggleMaximize();
void windowClose();
bool windowIsMaximized();

// ---- 文本跨度服务（05 §6）：全局文本选择层靠它认识"什么算一段文本" ----
// 核心持有节点树与几何，但不认识排版：命中索引、显示串、高亮矩形由组件层注册进来。
// 只有真正按 Text 渲染的视觉对象才参与选择（自绘文本的控件不在其中）。
struct TextSpanHost {
    void* user = nullptr;
    // visual 是节点当前的视觉对象；不是文本或点不在这段文本上时返回 false
    bool (*hitIndex)(void* user, const void* visual, Point windowPos, int* index) = nullptr;
    // 显示串（省略号收尾后的实际可见文本），用于拼出复制内容
    bool (*textOf)(void* user, const void* visual, std::wstring* out) = nullptr;
    // 把 [from, to) 画成选区：矩形由排版给出，颜色走主题选区色
    void (*highlight)(void* user, const void* visual, int from, int to, Canvas& canvas) = nullptr;
    // 这段文本是否"免修饰键可选"（Text.selectable）：是则不用按 Alt 也能拖选
    bool (*selectable)(void* user, const void* visual) = nullptr;
};
void setTextSpanHost(const TextSpanHost& host);

// ---- 组件侧工具 ----
inline Modifier Mod() { return Modifier{}; }
Size measureText(const std::wstring& text, const FontSpec& font, float maxWidth, bool wrap);
// 把文本画进 rect：处理单行垂直居中与省略（组件高频使用）
void paintText(Canvas& c, const std::wstring& text, const FontSpec& font, const Rect& rect, Color color,
               Align align, bool wrap, bool ellipsis);

namespace ui {

// ---- 钩子（01 §6）----
template <typename T>
State<T> UseState(T init) {
    auto lease = detail::useSlotConstruct<T>([&](void* ptr) { new (ptr) T(std::move(init)); });
    return State<T>(lease.index, lease.generation, lease.viewId);
}

// 惰性初始化状态：仅在槽位首次创建时调用 factory()，后续重组零开销
template <typename T, typename Factory>
State<T> UseStateInit(Factory&& factory) {
    auto lease = detail::useSlotConstruct<T>([&](void* ptr) { new (ptr) T(factory()); });
    return State<T>(lease.index, lease.generation, lease.viewId);
}

// 记忆化：key 不变则复用结果（01 §6）；先求值后提交，factory 抛异常不污染缓存
template <typename T>
T& UseMemo(uint64_t key, std::function<T()> factory) {
    struct MemoSlot {
        uint64_t key = ~0ull;
        bool has = false;
        T value{};
    };
    auto lease = detail::useSlotConstruct<MemoSlot>([](void* ptr) { new (ptr) MemoSlot{}; });
    auto* slot = static_cast<MemoSlot*>(lease.ptr);
    if (!slot->has || slot->key != key) {
        T next = factory();
        slot->value = std::move(next);
        slot->key = key;
        slot->has = true;
    }
    return slot->value;
}

// 首次/键变化执行，离组时清理（支持可选返回清理闭包）
void UseEffect(uint64_t key, std::function<void()> effect);
void UseEffectCleanup(uint64_t key, std::function<std::function<void()>()> effect);

// 帧驱动的动画值：目标变化时从当前值补间到目标（默认 EaseOut，支持指定曲线）
float UseAnimatedFloat(float target, int durationMs);
float UseAnimatedFloat(float target, int durationMs, Easing easing);

// ---- 进阶动画库钩子（物理弹簧 / 自定义曲线与延迟 / 颜色与几何插值 / 进出场 Presence / 循环驱动） ----
float UseTweenFloat(float target, const TweenOptions& opt = {});
float UseSpringFloat(float target, const SpringSpec& spec = SpringSpec::snappy(),
                     const SpringOptions& opt = {});
Point UseSpringPoint(Point target, const SpringSpec& spec = SpringSpec::snappy(),
                     const SpringOptions& opt = {});
Rect UseSpringRect(const Rect& target, const SpringSpec& spec = SpringSpec::gentle(),
                   const SpringOptions& opt = {});
Color UseAnimatedColor(Color target, int durationMs = 160, Curve curve = Easing::EaseOut);
float UseLoopFloat(int periodMs, RepeatMode mode = RepeatMode::Loop, Curve curve = Easing::Linear,
                   bool active = true);
// 统一进出场存在态：支持非对称入场/退场时长与曲线、弹簧入场、延时开合与挂载即入场
PresenceState UsePresence(bool open, const PresenceSpec& spec = {});
// 方向感知浮层微动效：按 Placement 自动匹配滑入轴向与锚点缩放原点（transformOrigin）
void applyPresenceMotion(Modifier& m, const PresenceState& p, Placement placement = Placement::BelowStart,
                         float slideDist = 6.f, float minScale = 0.965f);

// MemoScope / Scope 调用点身份：Release 仅保留 64 位哈希（零字符串段占用）；
// 开启 EL_ENABLE_INSPECTOR 时附带 file/line 供内嵌检查器零侵入跳转源码定位
struct MemoCallSite {
    uint64_t id = 0;
#ifdef EL_ENABLE_INSPECTOR
    const char* file = nullptr;
    uint32_t line = 0;
#endif
#if defined(_MSC_VER) || defined(__GNUC__) || defined(__clang__)
    static consteval uint64_t hashSite(const char* f, uint32_t l) noexcept {
        uint64_t h = 14695981039346656037ull;
        if (f) {
            for (const char* p = f; *p != '\0'; ++p) {
                h ^= static_cast<uint64_t>(static_cast<unsigned char>(*p));
                h *= 1099511628211ull;
            }
        }
        h ^= static_cast<uint64_t>(l) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return h;
    }
    static consteval MemoCallSite current(uint32_t l = __builtin_LINE(),
                                          const char* f = __builtin_FILE()) noexcept {
#ifdef EL_ENABLE_INSPECTOR
        return MemoCallSite{ hashSite(f, l), f, l };
#else
        return MemoCallSite{ hashSite(f, l) };
#endif
    }
#else
    static constexpr MemoCallSite current() noexcept { return {}; }
#endif
};
// 显式重组边界：仅由 State 变脏驱动且外层与自身读依赖均未变时跳过闭包并复用保留子树（01 §3.1）
void Scope(Slot content, MemoCallSite site = MemoCallSite::current());
// 带外部依赖哈希的局部记忆化重组边界：当 depsHash 与上一帧一致且作用域内无脏 State/Context 变化时，
// 跳过闭包执行与子树协调（保持子槽位与 NodeRef 稳定），适合长列表行、流式会话块与复杂侧栏。
void MemoScope(uint64_t depsHash, Slot content, MemoCallSite site = MemoCallSite::current());
// 覆盖位置身份（12）
void Key(uint64_t key, Slot content);
// 业务侧无障碍语义覆写：合入 content 发射的首个节点，保留组件未覆写的默认语义（19 §2）
void WithSemantics(const SemanticsOverride& patch, Slot content);
// 可选调试标签包装器：仅在 EL_ENABLE_INSPECTOR 构建下向检查器标注逻辑区域，Release 零开销透传
#ifdef EL_ENABLE_INSPECTOR
void DebugTag(const char* name, Slot content, MemoCallSite site = MemoCallSite::current());
#else
inline void DebugTag(const char* name, Slot content) {
    (void)name;
    if (content) content();
}
#endif
// 作用域上下文：作用域栈 + 向上查找（01 §6，RAII 配对避免异常悬垂；可判等值类型自动按快照版本驱动 MemoScope）
template <typename T>
void Provide(const T& value, Slot content) {
    uint32_t providerSlot = kInvalidSlot;
    if constexpr (std::copy_constructible<T> && std::equality_comparable<T>) {
        if (detail::isComposing()) {
            struct ProviderSnapshot {
                bool inited = false;
                T value{};
            };
            auto lease = detail::useSlotConstruct<ProviderSnapshot>([](void* ptr) { new (ptr) ProviderSnapshot{}; });
            auto* snap = static_cast<ProviderSnapshot*>(lease.ptr);
            if (!snap->inited) {
                snap->value = value;
                snap->inited = true;
            } else if (!(snap->value == value)) {
                snap->value = value;
                detail::bumpProviderSlotVersion(lease.index);
            }
            providerSlot = lease.index;
        }
    }
    struct ContextGuard {
        ContextGuard(const void* type, const void* val, uint32_t slot) { detail::pushContext(type, val, slot); }
        ~ContextGuard() { detail::popContext(); }
    };
    ContextGuard guard(detail::typeToken<T>(), &value, providerSlot);
    if (content) content();
}
template <typename T>
const T& UseContext() {
    static const T kDefault{};
    const void* raw = detail::findContext(detail::typeToken<T>());
    return raw ? *static_cast<const T*>(raw) : kDefault;
}

}  // namespace ui

// 全局文本选区查询（供业务层定位划词浮动工具栏，如引用/复制）
struct TextSelectionInfo {
    bool active = false;        // 存在有效非空选区
    bool selecting = false;     // 指针正按住拖选中（松手后为 false）
    std::wstring text;          // 选中纯文本（跨节点按换行拼接）
    Rect bounds;                // 选区覆盖节点在窗口坐标系下的包围盒（DIP）
};
TextSelectionInfo textSelectionInfo();
void clearTextSelection();

// 窗口外文件拖入悬停状态查询（配合 OLE IDropTarget 驱动全视口 DropOverlay 蒙层）
bool isFileDraggingOver();
int fileDragCount();
// 当前窗口是否存在打开中的覆盖层（Dialog / Popover / Dropdown / CommandPalette）
bool hasOpenOverlay();
// 当前聚焦节点是否为文本输入控件（用于画布 Space 快捷键避让输入框等）
bool isTextInputFocused();

}  // namespace el
