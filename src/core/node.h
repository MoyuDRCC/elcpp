// 内部节点模型：Element 是本帧临时描述，Node 是跨帧保留节点（01 §2）。
// 冷热分离设计：Node 仅内联布局/绘制/交互热字段与 1 个稀疏 NodeExt 指针，
// 纯布局/展示节点零额外堆分配，大幅缩减常驻内存与遍历缓存行占用。
#pragma once

#include "el/core/composer.h"
#include "el/core/semantics.h"

#include <memory>
#include <vector>

namespace el::detail {

struct Element;

// 节点布尔状态位掩码：将 20+ 离散 bool 压缩为单字，减小热节点体积
enum NodeFlag : uint32_t {
    kNodeFocusable          = 1u << 0,
    kNodeHitTestable        = 1u << 1,
    kNodeModal              = 1u << 2,
    kNodeCapture            = 1u << 3,
    kNodeInert              = 1u << 4,
    kNodeCaptureKeys        = 1u << 5,
    kNodeTextInput          = 1u << 6,
    kNodeAutoCaretBlink     = 1u << 7,
    kNodeCustomFocusRing    = 1u << 8,
    kNodeHovered            = 1u << 9,
    kNodePressed            = 1u << 10,
    kNodeFocused            = 1u << 11,
    kNodeFocusVisible       = 1u << 12,
    kNodeMeasureMultiPass   = 1u << 13,
    kNodeLayoutCacheValid   = 1u << 14,
    kNodeLayoutDirty        = 1u << 15,
    kNodeSubtreeLayoutDirty = 1u << 16,
    kNodeIsOverlay          = 1u << 17,
    kNodeHasSemantics       = 1u << 18,
    kNodeVisible            = 1u << 19,
    kNodeUncounted          = 1u << 20,
    kNodeUsesBackdrop       = 1u << 21,
    kNodeBackdropProbed     = 1u << 22,
};

inline constexpr uint32_t kDefaultNodeFlags = kNodeHitTestable | kNodeAutoCaretBlink | kNodeFocusVisible |
                                              kNodeLayoutDirty | kNodeSubtreeLayoutDirty | kNodeVisible;

// 滚动容器专用冷数据（仅 LayoutKind::Scroll 节点按需分配）
struct ScrollExt {
    ScrollSpec spec;
    float offset = 0.f;
    float target = 0.f;            // 平滑滚动目标偏移（纵轴/主轴）
    float velocity = 0.f;          // 临界阻尼弹簧速度（DIP/s）
    float offsetX = 0.f;           // 双轴滚动时的横向偏移
    float targetX = 0.f;
    float velocityX = 0.f;         // 横向弹簧速度（DIP/s）
    float prevAbsOffset = 0.f;     // 上一次绝对坐标传播时的滚动偏移（用于屏蔽滚屏触发误 FLIP）
    float prevAbsOffsetX = 0.f;
    bool hasPrevAbsOffset = false;
    uint64_t requestEpoch = 0;     // 受控滚动在本轮输入中复用两个轴的目标偏移
    // 滚动条几何（绝对坐标）：绘制与命中共用同一份
    Rect track;                    // 轨道热区（含两端呼吸距）
    Rect thumb;                    // 拇指矩形（基础宽度，绘制时按悬停平滑加宽）
    float barHoverT = 0.f;         // 滚动条悬停宽度过渡（0..1）
    float barVisibleT = 0.f;       // 滚动条自动淡入淡出透明度（0..1）
    double barLastActiveMs = -1e9;
    // 双轴横向滚动条几何
    Rect trackX;
    Rect thumbX;
    float barHoverTX = 0.f;
    float barVisibleTX = 0.f;
    double barLastActiveMsX = -1e9;
    // 布局阶段实际为滚动条预留的独立槽宽/槽高（右缘纵轴 / 底缘横轴）
    float reservedGutterV = 0.f;
    float reservedGutterH = 0.f;
    bool animating = false;
    bool animatingX = false;
    bool barHovered = false;
    bool barHoveredX = false;
    bool barDragging = false;
    bool barDraggingX = false;
};

// 栅格容器专用冷数据（仅 LayoutKind::Grid 节点按需分配）
struct GridExt {
    GridSpec spec;
    std::vector<GridTrack> tracks;
};

// 覆盖层根节点专用冷数据（仅 EmitOverlay 根节点按需分配）
struct OverlayExt {
    OverlaySpec spec;
    uint32_t parentOverlayId = 0;  // 嵌套发射时指向父覆盖层 elementId
    bool anchorHidden = false;     // hideWhenAnchorOffscreen 且锚点滚出可视区时置 true
};

// 节点级零重组位姿/透明度/FLIP 过渡状态（仅开启 EmitSpec::transition 时按需分配）
struct NodeMotionExt {
    TransitionSpec spec{};
    // 目标态（由 applyElement 写入）
    float targetOpacity = 1.f;
    Point targetTranslate{};
    float targetScaleX = 1.f;
    float targetScaleY = 1.f;
    float targetRotate = 0.f;
    // 呈现态（由 View::advanceTransitions 步进，绘制/命中/脏区统一读取）
    float presentedOpacity = 1.f;
    Point presentedTranslate{};
    float presentedScaleX = 1.f;
    float presentedScaleY = 1.f;
    float presentedRotate = 0.f;
    // 解析弹簧速度（durationMs <= 0）
    float velOpacity = 0.f;
    float velTx = 0.f, velTy = 0.f;
    float velSx = 0.f, velSy = 0.f;
    float velRot = 0.f;
    // 定时缓动起止快照（durationMs > 0）
    float startOpacity = 1.f;
    Point startTranslate{};
    float startScaleX = 1.f;
    float startScaleY = 1.f;
    float startRotate = 0.f;
    double tweenStartMs = 0.0;
    bool tweenRunning = false;
    // FLIP 布局位移偏置（归零至 0,0）
    Point flipOffset{};
    Point flipVel{};
    Point flipStart{};
    double flipStartMs = 0.0;
    bool flipTweenRunning = false;
    Rect prevLayoutAbs{};
    bool hasPrevLayoutAbs = false;
    bool initialized = false;
    bool active = false;
};

#ifdef EL_ENABLE_INSPECTOR
// DevTools 检查器节点元数据（仅在 EL_ENABLE_INSPECTOR 编译，Release 零字节开销）
struct NodeDebugExt {
    const char* file = nullptr;
    uint32_t line = 0;
    const char* tag = nullptr;
    uint8_t forcedPseudoMask = 0;  // 强制叠加的伪状态位（kHover | kActive | kFocus | kDisabled）
    bool hasModOverride = false;
    Modifier modOverride{};
};
#endif

// 稀疏扩展容器：纯布局/展示节点不分配；事件/语义/滚动/栅格/覆盖层/动效各自独立按需挂载
struct NodeExt {
    EventFn onEvent;
    std::unique_ptr<Semantics> semantics;
    std::unique_ptr<ScrollExt> scroll;
    std::unique_ptr<GridExt> grid;
    std::unique_ptr<OverlayExt> overlay;
    std::unique_ptr<NodeMotionExt> motion;
#ifdef EL_ENABLE_INSPECTOR
    std::unique_ptr<NodeDebugExt> debug;
#endif

    bool empty() const {
        return !onEvent && !semantics && !scroll && !grid && !overlay && !motion
#ifdef EL_ENABLE_INSPECTOR
               && !debug
#endif
            ;
    }
};

// 跨帧保留节点：承载测量结果、绘制目标、事件目标（按对齐紧凑排布减少填充）
struct Node {
    ~Node();

    uint64_t key = 0;
    uint64_t memoScopeId = 0;   // 归属的 MemoScope 稳定 id（0 表示非记忆化节点）
    uint64_t claimedEpoch = 0;  // compose 期间已被本帧 Element 认领复用的代际号
    uint64_t measureEpoch = 0;

    Modifier mod;
    VisualPtr visual;
    DrawFn draw = nullptr;
    DrawFn drawOver = nullptr;
    MeasureFn measureFn = nullptr;
    void (*onLayout)(const VisualBase&, Size) = nullptr;

    Node* parent = nullptr;
    std::vector<std::unique_ptr<Node>> children;
    std::unique_ptr<NodeExt> ext;

    // 布局结果与增量布局缓存
    Rect frame;   // 相对父内容区
    Rect abs;     // 绝对矩形（窗口坐标，place 之后统一计算）
    Size size;
    Constraints firstMeasureConstraints{};
    Size firstMeasuredSize{};
    Constraints lastMeasureConstraints{};
    Size lastMeasuredSize{};

    // 交互状态与零重组微过渡进度（0..1，由 View::advanceTransitions 推进）
    uint32_t state = 0;
    uint32_t flags = kDefaultNodeFlags;
    float hitSlop = 0.f;
    float hoverT = 0.f;
    float activeT = 0.f;
    float focusT = 0.f;

    // 标识与全局选区（Alt+拖选，-1 表示不在选区内）
    uint32_t elementId = 0;
    uint32_t minElementId = ~0u; // 子树内最小 elementId（含自身，用于 O(depth) 区间剪枝查询）
    uint32_t maxElementId = 0;   // 子树内最大 elementId（含自身，跨 MemoScope 跳过仍保持准确）
    uint32_t a11yId = 0;         // 语义树稳定 id：创建时分配，回收后不复用
    int32_t textSelFrom = -1;
    int32_t textSelTo = -1;

    ComponentKind kind = ComponentKind::None;
    LayoutKind layout = LayoutKind::Leaf;
    InteractionPaintPolicy interactionPaint = InteractionPaintPolicy::None;

    // ---- 标志位与稀疏扩展内联访问器 ----
    bool hasFlag(uint32_t bit) const { return (flags & bit) != 0; }
    void setFlag(uint32_t bit, bool on) {
        if (on) flags |= bit;
        else flags &= ~bit;
    }

    bool focusable() const { return hasFlag(kNodeFocusable); }
    bool hitTestable() const { return hasFlag(kNodeHitTestable); }
    bool modal() const { return hasFlag(kNodeModal); }
    bool capture() const { return hasFlag(kNodeCapture); }
    bool inert() const { return hasFlag(kNodeInert); }
    bool captureKeys() const { return hasFlag(kNodeCaptureKeys); }
    bool textInput() const { return hasFlag(kNodeTextInput); }
    bool autoCaretBlink() const { return hasFlag(kNodeAutoCaretBlink); }
    bool customFocusRing() const { return hasFlag(kNodeCustomFocusRing); }
    bool hovered() const { return hasFlag(kNodeHovered); }
    bool pressed() const { return hasFlag(kNodePressed); }
    bool focused() const { return hasFlag(kNodeFocused); }
    bool focusVisible() const { return hasFlag(kNodeFocusVisible); }
    bool measureMultiPass() const { return hasFlag(kNodeMeasureMultiPass); }
    bool layoutCacheValid() const { return hasFlag(kNodeLayoutCacheValid); }
    bool layoutDirty() const { return hasFlag(kNodeLayoutDirty); }
    bool subtreeLayoutDirty() const { return hasFlag(kNodeSubtreeLayoutDirty); }
    bool isOverlay() const { return hasFlag(kNodeIsOverlay); }
    bool hasSemantics() const { return hasFlag(kNodeHasSemantics); }
    bool visible() const { return hasFlag(kNodeVisible); }
    bool uncounted() const { return hasFlag(kNodeUncounted); }
    bool usesBackdrop() const { return hasFlag(kNodeUsesBackdrop); }
    bool backdropProbed() const { return hasFlag(kNodeBackdropProbed); }

    bool hasEvent() const { return ext && static_cast<bool>(ext->onEvent); }
    ScrollExt* scrollExt() { return ext ? ext->scroll.get() : nullptr; }
    const ScrollExt* scrollExt() const { return ext ? ext->scroll.get() : nullptr; }
    GridExt* gridExt() { return ext ? ext->grid.get() : nullptr; }
    const GridExt* gridExt() const { return ext ? ext->grid.get() : nullptr; }
    OverlayExt* overlayExt() { return ext ? ext->overlay.get() : nullptr; }
    const OverlayExt* overlayExt() const { return ext ? ext->overlay.get() : nullptr; }
    Semantics* semanticsPtr() { return ext ? ext->semantics.get() : nullptr; }
    const Semantics* semanticsPtr() const { return ext ? ext->semantics.get() : nullptr; }
    NodeMotionExt* motionExt() { return ext ? ext->motion.get() : nullptr; }
    const NodeMotionExt* motionExt() const { return ext ? ext->motion.get() : nullptr; }
#ifdef EL_ENABLE_INSPECTOR
    NodeDebugExt* debugExt() { return ext ? ext->debug.get() : nullptr; }
    const NodeDebugExt* debugExt() const { return ext ? ext->debug.get() : nullptr; }
#endif
    bool overlayAnchorHidden() const { return ext && ext->overlay && ext->overlay->anchorHidden; }

    NodeExt& ensureExt() {
        if (!ext) ext = std::make_unique<NodeExt>();
        return *ext;
    }
    void compactExt() {
        if (ext && ext->empty()) ext.reset();
    }
};

// 一帧内的发射描述：由 ComposerImpl 元素池跨帧复用，endCompose 时清空引用防跨帧滞留
struct Element {
    uint32_t id = 0;
    uint64_t key = 0;
    ComponentKind kind = ComponentKind::None;
    Modifier mod;
    EmitSpec spec;
    bool hasSemantics = false;
    Semantics semantics;
    std::vector<GridTrack> gridTracks;
    bool isOverlay = false;
    OverlaySpec overlay;
    uint32_t parentOverlayId = 0;
    uint64_t memoScopeId = 0;   // 本元素所属的 MemoScope id
    uint64_t reuseScopeId = 0;  // 非 0 表示占位跳过：直接复用旧树中归属该作用域的子树
    Node* previewNode = nullptr; // compose 期匹配到的上一帧保留节点，用于同帧几何查询与单趟跳过判定
    size_t previewCursor = 0;
    uint64_t containerPath = 0;  // 相对当前 SlotGroup 的容器路径指纹（隔离不同容器下的同值 Key）
    uint32_t unkeyedOrdinal = 0; // 当前容器下无 key 子元素的递增序位

    Element* parent = nullptr;
    std::vector<Element*> children;
#ifdef EL_ENABLE_INSPECTOR
    const char* debugFile = nullptr;
    uint32_t debugLine = 0;
    const char* debugTag = nullptr;
    bool uncounted = false;
#endif

    // 帧末释放 VisualPtr / 闭包 / 字符串引用并清空容器（保留 vector 容量供下帧零分配复用）
    void resetForReuse() {
        id = 0;
        key = 0;
        kind = ComponentKind::None;
        mod = Modifier{};
        spec = EmitSpec{};
        if (hasSemantics) {
            semantics = Semantics{};
            hasSemantics = false;
        }
        gridTracks.clear();
        if (isOverlay) {
            overlay = OverlaySpec{};
            isOverlay = false;
        }
        parentOverlayId = 0;
        memoScopeId = 0;
        reuseScopeId = 0;
        previewNode = nullptr;
        previewCursor = 0;
        containerPath = 0;
        unkeyedOrdinal = 0;
        parent = nullptr;
        children.clear();
#ifdef EL_ENABLE_INSPECTOR
        debugFile = nullptr;
        debugLine = 0;
        debugTag = nullptr;
        uncounted = false;
#endif
    }
};

}  // namespace el::detail
