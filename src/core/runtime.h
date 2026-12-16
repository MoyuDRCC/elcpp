// 运行时内核：一个窗口的帧流水线（compose → layout → paint → present）、输入分发、焦点、覆盖层。
// 一个 View 对应一个窗口；进程级的东西（平台、设备、主题）通过引用注入（06 §2）。
#pragma once

#include "el/core/composer.h"
#include "el/core/input.h"
#include "el/core/shortcut.h"
#include "el/core/state.h"
#include "el/core/theme.h"
#include "composer_impl.h"
#include "el/gfx/renderer.h"
#include "el/plat/platform.h"
#include "node.h"

#include <vector>

namespace el::detail {

class View {
public:
    View(Platform& platform, Window& window, Surface& surface, Slot root, bool stats);
    ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    void tick();                                  // 一帧：重组 → 布局 → 绘制 → 呈现
    void onInput(const InputEvent& ev);           // 平台输入入口
    // 三档脏全部置位并向平台要一帧：给"没有当前视图"的调用方用（进程级投递、后台通知）
    void markAllDirty();
    void markPaintDirtyRect(const Rect& windowDipRect);
    // 按节点局部标脏（走完整仿射变换与祖先裁剪，供 runtime / input 共享）
    void markNodePaintDirty(const Node& n, const Rect& baseRect, float outset = 0.f);
    bool inFrame() const { return inTick_; }      // 当前线程是否正在这一视图的帧里
    bool presentOccluded() const { return presentOccluded_; }
    uint64_t layoutCount() const { return layoutCount_; }
    const FrameWorkStats& workStats() const { return workStats_; }
    void resetWorkStats() { workStats_ = FrameWorkStats{}; }
    void recordNodeCreated(const Node& n) {
        if (!n.uncounted()) ++workStats_.nodesCreated;
    }
    void suppressTransitionsForNextFrame() { suppressTransitionsThisFrame_ = true; }
    // 布局期请求在当前帧绘制前同步追加一次重组与布局收敛，消除尺寸变化后的 1 帧错位
    void requestSameFrameSettle() { sameFrameSettleRequested_ = true; }

    // ---- 本窗口的服务 ----
    ComposerImpl& composer() { return composer_; }
    Platform& platform() { return *platform_; }
    Window& window() { return *window_; }
    Window* windowOrNull() const { return window_; }
    void detachWindow() { window_ = nullptr; }
    Surface& surface() { return *surface_; }

    Node& rootNode() { return root_; }
    std::vector<std::unique_ptr<Node>>& overlays() { return overlays_; }
    Size windowSize() const { return windowSize_; }
    float dpi() const { return dpi_; }
    bool caretVisible() const { return caretVisible_; }
    float caretAlpha() const { return caretAlpha_; }
    bool windowActive() const { return windowActive_; }
    // 主题字体/DPI 变化时清空文本与字体缓存（03 §4）
    void invalidateTextCaches();
    // 裁剪窗口图形/文本及已注册组件缓存（aggressive=false 仅收冷项，不使热缓存失效）
    void trimCaches(bool aggressive = false);

    // 滚动偏移：内部交互与 setScrollOffset 共用同一套钳制与平滑规则
    void applyScrollOffset(Node& n, float value, bool smooth = false);
    void applyScrollOffsetX(Node& n, float value, bool smooth = false);

    // 跨线程投递通道（由 App 装配时注入，关窗与退出自动失效）
    void setPostChannel(std::shared_ptr<detail::PostChannel> ch) { postChannel_ = std::move(ch); }
    const std::shared_ptr<detail::PostChannel>& postChannel() const { return postChannel_; }

    // 无障碍（19 §3/§5）：语义树快照与动作，平台层只在 UI 线程调用
    void collectA11y(std::vector<A11yNode>& out);
    bool invokeA11y(uint32_t nodeId);
    bool setA11yValue(uint32_t nodeId, const wchar_t* text);
    bool setA11yFocus(uint32_t nodeId);
    bool setA11yRangeValue(uint32_t nodeId, double value);
    bool selectA11y(uint32_t nodeId);
    bool toggleExpandA11y(uint32_t nodeId);
    void applyNodeTransform(Node& node, Point translate, float scaleX, float scaleY,
                            float originX, float originY, float rotationDeg);

    // 节点销毁反注册：彻底杜绝 focused_/hovered_/captured_ 悬空指针
    void onNodeDestroyed(Node* node);
    void resetCaretBlink();

    // 焦点（keyboard=true 表示键盘导航触发，用于 :focus-visible 焦点环判定）
    void setFocus(Node* node, bool keyboard = false);
    Node* focused() const { return focused_; }
    Node* findStableNode(uint32_t stableId) { return findA11yNode(stableId); }
    Node* findNodeByElement(uint32_t elementId);
    void focusFirst();
    void moveFocus(int dir);
    // 覆盖层与原生表面绘制期同步
    bool dismissTopOverlay();
    bool hasModalOverlay() const;
    bool hasActiveOverlayIntersecting(const Rect& dipRect, int afterOverlayIndex = -2) const;
    Node* overlayTopAt(Point p);
    void setCurrentPaintState(const Mat3x2& worldTransform, const Rect& worldClip) {
        paintWorldTransform_ = worldTransform;
        paintWorldClip_ = worldClip;
    }
    void setCurrentPaintNodeBounds(const Rect& windowDipRect) {
        paintNodeBounds_ = windowDipRect;
        hasPaintNodeBounds_ = (windowDipRect.w > 0.f && windowDipRect.h > 0.f);
    }
    void clearCurrentPaintNodeBounds() {
        hasPaintNodeBounds_ = false;
        paintNodeBounds_ = Rect{};
    }
    bool hasCurrentPaintNodeBounds() const { return hasPaintNodeBounds_; }
    Rect currentPaintNodeBounds() const { return paintNodeBounds_; }
    void pushEventNode(const Node* node) { eventNodeStack_.push_back(node); }
    void popEventNode() { if (!eventNodeStack_.empty()) eventNodeStack_.pop_back(); }
    const Node* currentEventNode() const { return eventNodeStack_.empty() ? nullptr : eventNodeStack_.back(); }
    Rect mapPaintRectToWindow(const Rect& localDipRect) const;
    Rect currentPaintClipRect() const { return paintWorldClip_; }
    int currentPaintOverlayIndex() const { return paintingOverlayIndex_; }
    size_t currentPaintOccluderCount() const { return paintOccluders_.size(); }
    void registerPaintOccluder(const Rect& windowDipRect);
    bool hasPaintOccluderIntersecting(const Rect& windowDipRect, size_t sinceIndex, int afterOverlayIndex) const;
    uint64_t registerNativeSurfaceSync(std::function<void(uint64_t)> fn);
    void unregisterNativeSurfaceSync(uint64_t id);
    uint64_t currentPaintEpoch() const { return paintEpoch_; }

    // 全局快捷键表：焦点链未消费的按键最后到这里（05 §6）
    void setGlobalKey(std::function<bool(Event&)> handler) { globalKey_ = std::move(handler); }
    std::function<bool(Event&)>& globalKey() { return globalKey_; }
    ShortcutManager& shortcuts() { return shortcuts_; }

    static View* findByWindow(Window* w);
    static View* findByViewId(uint32_t viewId);
    static const std::vector<View*>& allRegisteredViews();
    void invalidateLayoutAll();
    void forceComposeAndLayoutIfHidden();
    bool hasPendingWork() const;
    Node* dragHitAt(Point p) { return hitAt(p); }
    bool dragBubble(Node* target, Event& e) { return bubble(target, e); }
    Node* dragResolveNode(Node* ptr, uint32_t stableId, uint64_t savedEpoch) {
        return resolveNode(ptr, stableId, savedEpoch);
    }
    uint64_t destroyEpoch() const { return nodeDestroyEpoch_; }
    Point lastMouse() const { return mouse_; }
    bool shiftDown() const { return shift_; }
    bool ctrlDown() const { return ctrl_; }
    bool altDown() const { return alt_; }
    void releasePointerCaptureForDrag();
    // 文本选区与外部文件拖入悬停状态查询（供 composer.h 公开 API 转发）
    TextSelectionInfo textSelectionInfo() const;
    void clearTextSelectionPublic() { clearTextSelection(); }
    bool isFileDraggingOver() const { return fileDragActive_; }
    int fileDragCount() const { return fileDragCount_; }

    // 定时任务：帧首统一执行（06 §4 只允许"消息 / 动画到期 / 光标闪烁"三个唤醒源）
    void postTimer(double dueMs, std::function<void()> fn);
    void runDueTimers();
    void postAfterLayout(std::function<void()> fn);
    double nextTimerDueMs() const;   // <0 表示没有待办
    // 续帧节流：转圈类动画在 minIntervalMs 内只安排一次，多窗口各算各的
    bool takeTickSlot(double nowMs, double minIntervalMs);

private:
    struct Timer {
        double dueMs = 0.0;
        std::function<void()> fn;
    };

    // ---- 全局文本选择层（05 §6）：Alt + 拖选可选中任意 Text 文本，Ctrl+C 复制 ----
    // 核心只认节点、坐标与"哪段文本"，字符索引/显示串/高亮矩形由组件层通过 TextSpanHost 提供
    struct TextSel {
        int fromSpan = -1, fromIndex = 0;   // 起点：文本节点序号 + 显示串索引
        int toSpan = -1, toIndex = 0;       // 焦点
        bool active = false;
    };
    struct TextRange {
        const Node* node = nullptr;
        int from = 0, to = 0;
    };
    std::vector<Node*> textNodes();
    bool textSpanAt(Point p, int* span, int* index) const;
    // 选区归一成文档顺序的 [lo, hi] 与两端索引；序号越界（树变了）返回 false
    bool normalizeTextSel(int spanCount, int* lo, int* hi, int* loIndex, int* hiIndex) const;
    // requireSelectable：只有标记为默认可选的文本才起选（按 Alt 时为 false，任意文本都行）
    bool beginTextSelection(Point p, bool requireSelectable = false);
    void extendTextSelection(Point p);
    void clearTextSelection();
    std::wstring textSelectionContent() const;
    // 每帧绘制前把选区落到节点上（textSelFrom/To），绘制期在文字之下铺底色
    void applyTextSelection();

    void compose();
    void layoutAll();
    void layoutOverlays();        // 独立更新覆盖层定位与绝对坐标（滚动/锚点变化时实时跟随）
    void layoutOverlaysInPass();  // 处于 LayoutPassScope 内部的覆盖层定位（由 layoutAll / layoutOverlays 共享）
    bool applySurfaceSize();   // 按当前窗口尺寸/DPI 调整绘制目标
    void syncWindowMetrics(Size sz, bool fromResizeEvent); // 统一同步窗口有效尺寸与最大化态变化
    void paintAll(Canvas& c, const Rect* partialDip = nullptr);
    void paintPartialPasses(Canvas& c, const std::vector<Rect>& passes);
    void computeAbs(Node& n, Point origin);
    Node* findA11yNode(uint32_t nodeId);
    // 跨回调验证裸 Node* 存活：未发生节点销毁时 O(1) 原样返回，否则按不复用稳定 id 重查
    Node* resolveNode(Node* ptr, uint32_t stableId, uint64_t savedEpoch);
    bool bubble(Node* from, Event& e, bool skipCaptureAncestors = false);
    void emitA11yChanges();
    uint64_t a11yShape();
    Node* hitAt(Point p);
    void updateHover(Point p);
    void dispatchPointer(Point p, EventType type, int button, Node* explicitTarget = nullptr);
    void scrollBy(Node* from, float linesY, float linesX = 0.f, bool shift = false);
    // 滚动条：命中、按下（拖动拇指 / 点轨道翻屏）、拖动、松手
    Node* scrollBarAt(Point p, bool* outHorizontal = nullptr);
    void beginScrollBarPress(Node* bar, bool horizontal, Point p);
    void beginControlledScrollRequest(Node& node);
    void dragScrollBar(Point p);
    void endScrollBarPress();
    void updateCaretBlink();
    bool hasVisibleRootFocusRing() const;  // 当前是否需要由根覆盖层绘制键盘焦点环
    void syncImeEnabled(bool enabled);
    void advanceTransitions(double nowMs);
    void applyPendingTheme();   // 主题代际变了：失效本窗口缓存并同步窗口外观
    void scheduleChordExpiry(double nowMs);

private:
    Platform* platform_ = nullptr;
    Window* window_ = nullptr;
    Surface* surface_ = nullptr;   // 本窗口的绘制目标（交换链/画布/整形/图片）
    ComposerImpl composer_;        // 本窗口的槽表与发射状态
    Slot rootFn_;

    Node root_;
    std::vector<std::unique_ptr<Node>> overlays_;
    std::vector<Node*> focusables_;
    Node* focused_ = nullptr;
    Node* hovered_ = nullptr;
    Node* captured_ = nullptr;
    TextSel textSel_;            // 全局文本选区（Alt + 拖选）
    bool selectingText_ = false;  // 正在拖选
    int captureButton_ = -1;
    // 滚动条交互：scrollBar_ 非空表示本次按下落在滚动条上
    Node* scrollBar_ = nullptr;
    bool scrollBarHorizontal_ = false;
    Node* barHovered_ = nullptr;
    bool barHoveredHorizontal_ = false;
    bool scrollBarDragging_ = false;
    uint64_t scrollInputEpoch_ = 1;
    float scrollBarAnchor_ = 0.f;       // 按下点的轴向坐标
    float scrollBarStartOffset_ = 0.f;  // 按下时的滚动偏移
    bool imeComposing_ = false;         // IME 组合态保护：组合中按 Esc 不穿透关闭浮层
    bool imeEnabled_ = false;           // 上一次同步给平台的 IME 启用态，避免每次布局重复调 ImmAssociateContextEx
    bool imeStateSynced_ = false;
    bool suppressChar_ = false;         // KeyDown 被快捷键/全局处理器消费后抑制同键派生的 Char 事件
    Point mouse_{ -1.f, -1.f };
    bool shift_ = false, ctrl_ = false, alt_ = false;
    Size windowSize_{ 800.f, 600.f };
    float dpi_ = 96.f;
    Size surfaceSize_{};    // 交换链当前对应的窗口尺寸（DIP）
    float surfaceDpi_ = 0.f;
    bool stats_ = false;

    std::vector<Timer> timers_;
    std::vector<std::function<void()>> afterLayoutTasks_;
    std::shared_ptr<detail::PostChannel> postChannel_;
    std::function<bool(Event&)> globalKey_;
    ShortcutManager shortcuts_;
    uint64_t themeEpoch_ = 0;   // 已应用的主题代际，见 detail::themeEpoch()

    bool caretVisible_ = true;
    float caretAlpha_ = 1.f;
    double caretResetMs_ = 0.0;
    double caretNextToggle_ = 0.0;
    bool windowActive_ = true;
    float focusRingT_ = 0.f;
    Node* focusRingNode_ = nullptr;
    double lastTransitionMs_ = 0.0;

    // 帧统计
    double composeMs_ = 0.0, layoutMs_ = 0.0, paintMs_ = 0.0;
    double frameStart_ = 0.0;
    int frameCount_ = 0;
    float fps_ = 0.f;
    double fpsWindow_ = 0.0;
    double lastTickSlotMs_ = -1.0;   // 续帧节流时间戳
    bool treeDumped_ = false;   // EL_DUMP_TREE 只 dump 一次
    double traceStartMs_ = -1.0; // EL_TRACE_FRAMES 的时间原点
    bool wasMinimized_ = false;  // 最小化边沿检测：仅在转入最小化时主动释放可回收显存
    bool trimPending_ = false;   // 绘制后标记待空闲裁剪，静止 3.5s 后单次回收临时层与驱动缓存
    double lastPaintMs_ = 0.0;

    bool inTick_ = false;
    bool presentOccluded_ = false;    // 窗口呈递处于 DXGI_STATUS_OCCLUDED 遮挡态，定时探测直至恢复
    uint64_t layoutEpoch_ = 0;        // 每次 layoutAll 递增，用于识别同帧多阶段测量
    uint64_t layoutCount_ = 0;        // 诊断统计：累计执行 layoutAll 次数
    int paintingOverlayIndex_ = -1;   // 绘制期当前覆盖层序号（主树为 -1，用于排除浮层自身遮挡）
    Mat3x2 paintWorldTransform_{};    // 绘制期当前节点的累计窗口变换矩阵
    Rect paintWorldClip_{};           // 绘制期当前节点的窗口空间裁剪矩形
    bool hasPaintNodeBounds_ = false; // 绘制期当前节点是否登记了窗口空间局部脏区
    Rect paintNodeBounds_{};          // 绘制期当前节点的窗口空间局部脏区包围盒
    std::vector<const Node*> eventNodeStack_; // 当前正在执行事件回调的节点栈（支持重入与销毁清零）
    uint64_t paintEpoch_ = 0;         // 每次 paintAll 递增，用于帧末识别本帧未绘制的原生子窗口
    std::vector<Rect> paintOccluders_; // 本帧绘制次序中登记的同层遮挡区（如 DockSpace 浮窗）
    struct NativeSurfaceEntry {
        uint64_t id = 0;
        std::function<void(uint64_t)> sync;
    };
    std::vector<NativeSurfaceEntry> nativeSurfaces_;
    uint64_t nextNativeSurfaceId_ = 1;
    uint64_t nodeDestroyEpoch_ = 0;   // 任意节点析构时递增，用于跨回调快速判断树是否发生过销毁
    struct A11yDigest {
        uint32_t id = 0;
        uint64_t labelHash = 0;
        uint64_t valueHash = 0;
        double valueNow = 0.0;
        uint8_t flags = 0;  // bit0:checked bit1:selected bit2:expanded bit3:hasRange
    };
    uint32_t a11yFocusId_ = 0;        // 已上报的焦点节点 id（0 = 无焦点）
    uint64_t a11yShape_ = 0;          // 已上报的语义树形状（节点数 + id 序列）
    bool a11yInitialized_ = false;
    std::vector<A11yDigest> a11yPrev_; // 上帧语义摘要（按 id 排序，用于精确属性事件 diff）
    bool fileDragActive_ = false;      // 窗口外文件正在悬停拖入
    int fileDragCount_ = 0;
    FrameWorkStats workStats_{};       // 标准化帧工作量统计
    bool firstFrameNotified_ = false;  // 首帧呈现已通知窗口解除防闪遮罩
    bool suppressTransitionsThisFrame_ = false; // 单帧抑制节点隐式过渡
    bool windowResizedThisFrame_ = false;       // 窗口缩放当帧跳过 FLIP 避免整体滞后
    Size lastNonMinWindowSize_{};               // 最近一次非最小化窗口尺寸（区分最小化复原与真实缩放）
    bool lastWindowMaximized_ = false;          // 最近一次已组合的最大化状态（边沿变化触发重组刷新标题栏）
    bool sameFrameSettleRequested_ = false;     // 布局回调请求本帧绘制前追加一次同步收敛
};

// ---- 当前视图：UI 线程唯一真值 ----
// 帧回调、事件派发、定时器派发三个入口用 RAII 设置；嵌套时保存/恢复。
// 传 nullptr 表示"这一段没有视图"（进程级投递的执行作用域）：这一段里禁止访问
// State<> / UiContext / window()，误用会在 Debug 断言、Release 空指针解引用。
class ViewScope {
public:
    explicit ViewScope(View& view);
    explicit ViewScope(View* view);
    ~ViewScope();
    ViewScope(const ViewScope&) = delete;
    ViewScope& operator=(const ViewScope&) = delete;

private:
    View* previous_;
};

// 交互重绘策略解析（单一真源，供 input.cpp 悬停标脏与 runtime.cpp 过渡步进共用）
InteractionPaintPolicy nodeInteractionPaintPolicy(const Node& n);

View* currentViewOrNull();
View& currentView();
Node* firstFocusableDescendant(Node& n);
// 组件的槽表访问：等价 currentView().composer()，一个真值不会各自漂移
ComposerImpl& currentComposer();
// 文本跨度服务：组件层注册一次（composer.cpp 持有），核心的选择层与绘制回调它
const TextSpanHost& textSpanHost();

// 主题代际：Theme 是进程级一份，改了就让每个视图按变化分级失效自己的缓存
uint64_t themeEpoch();
void bumpThemeEpoch(Theme::Change change = Theme::Change{ true, true, true });
Theme::Change themeChangesSince(uint64_t epoch);

void dragOnMove(View& sourceView, Point windowPos, bool shift, bool ctrl, bool alt);
void dragOnDrop(View& sourceView, Point windowPos, bool shift, bool ctrl, bool alt);
void dragOnModifiersChanged(bool shift, bool ctrl, bool alt);
void dragOnViewDestroyed(View& v);
void dragOnNodeDestroyed(Node* n);
void paintDragGhost(View& v, Canvas& c);
bool advanceDragAutoScroll(View& v, double nowMs);

}  // namespace el::detail
