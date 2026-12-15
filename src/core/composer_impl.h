// Composer 内部接口：供 tree/layout/input/app 使用，不对外公开。
#pragma once

#include "el/core/composer.h"
#include "node.h"

#include <cstddef>
#include <memory>
#include <unordered_map>
#include <vector>

namespace el {

class ImageStore;

namespace detail {

class ComposerImpl {
public:
    ComposerImpl();
    ~ComposerImpl();

    // ---- 帧生命周期 ----
    void beginCompose(Node* retainedRoot = nullptr,
                      std::vector<std::unique_ptr<Node>>* retainedOverlays = nullptr);
    void endCompose();
    void abortCompose();   // 回调异常时跳过本帧，保留既有槽位（01 §12）
    void reset();          // 关闭时释放全部槽位与临时元素
    void trimElementPool(bool aggressive); // 空闲/最小化时收缩跨帧复用的临时元素池

    // ---- 发射栈 ----
    Element* allocElement(uint32_t existingId = 0);
    void attach(Element* e);   // 挂到当前父节点

    Element* rootElement = nullptr;           // 虚拟根（承载全部主树元素）
    std::vector<Element*> overlays;           // 覆盖层根列表（按发射顺序）
    Element* current = nullptr;               // 发射栈顶
    std::vector<std::unique_ptr<Node>>* previewOverlays = nullptr;
    size_t previewOverlayCursor = 0;

    // ---- 层次槽表（Key / EmitOverlay / Scope / MemoScope 自动隔离局部槽组） ----
    enum class GroupKind : uint8_t { UserKey = 0, MemoScope = 1, Scope = 2, Overlay = 3 };
    struct GroupKey {
        GroupKind kind = GroupKind::UserKey;
        uint64_t id = 0;            // 完整 64 位键值，不压缩
        uint64_t containerPath = 0; // 当前 Element 相对当前 SlotGroup 的容器路径指纹
        bool operator==(const GroupKey&) const = default;
    };
    struct GroupKeyHash {
        size_t operator()(const GroupKey& k) const noexcept {
            uint64_t h = static_cast<uint64_t>(k.kind) * 0x9E3779B97F4A7C15ull;
            h ^= k.id + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            h ^= k.containerPath + 0x517CC1B727220A95ull + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    struct ChildBucket {
        std::vector<size_t> indices;
        size_t cursor = 0;
        uint64_t epoch = 0;
    };

    struct Slot {
        const void* type = nullptr;
        void* ptr = nullptr;
        uint32_t align = alignof(std::max_align_t);
        void (*destroy)(void*) = nullptr;
        uint32_t generation = 1;
        uint64_t version = 1;        // 每次变更递增，供 Scope / MemoScope O(1) 依赖比对
        uint64_t aliveEpoch = 0;     // 最近一次被访问的 composeEpoch，异常中止时不破坏既有存活态
        std::vector<uint32_t> deps;  // 依赖该槽位的作用域
    };
    struct ReadDep {
        uint32_t slot = 0;
        uint32_t generation = 0;
        uint64_t version = 0;
    };
    struct ContextDep {
        const void* type = nullptr;
        bool hadExternalProvider = false;
        bool untrackedExternal = false;
        uint32_t providerSlot = kInvalidSlot;
    };
    struct SlotGroup {
        GroupKey groupKey{};
        uint64_t aliveEpoch = 0;
        uint32_t cursor = 0;
        uint32_t scopeCursor = 0;
        size_t childCursor = 0;      // 顺序认领 O(1) 快路径游标
        std::vector<uint32_t> slotIds;
        std::vector<std::unique_ptr<SlotGroup>> children;
        std::unordered_map<GroupKey, ChildBucket, GroupKeyHash> childIndex;
        bool childIndexBuilt = false;
        // ---- Scope / MemoScope 记忆化状态 ----
        uint64_t memoScopeId = 0;    // 进程内稳定 id，用于子树零开销复用
        uint64_t memoHash = 0;
        uint64_t memoThemeEpoch = 0;
        uint64_t memoEnvEpoch = 0;
        size_t contextBaseDepth = 0;
        Element* scopeContainer = nullptr;
        bool memoValid = false;
        bool memoPreventSkip = false; // 作用域内含活跃动画或覆盖层发射时本帧之后保持重跑直至静止
        std::vector<ReadDep> readDeps;
        std::vector<ReadDep> directReadDeps; // 仅本作用域直接读取（不含子 Scope 冒泡），判定外层是否变脏
        std::vector<ContextDep> readContexts;
#ifdef EL_ENABLE_INSPECTOR
        const char* siteFile = nullptr;
        uint32_t siteLine = 0;
        uint32_t consecutiveRuns = 0; // 连续未跳过次数，用于 Issues 面板诊断击穿 MemoScope
#endif
    };
    std::vector<Slot> slots;             // 扁平槽位存储池：State<T> 保持 O(1) 下标直达
    std::vector<uint32_t> freeSlots;     // 已回收可复用槽位下标
    SlotGroup rootGroup;
    SlotGroup* currentGroup = nullptr;
    std::vector<SlotGroup*> activeMemoScopes;  // 当前嵌套的 Scope / MemoScope 栈，用于登记 State/Context 读依赖
    std::vector<uint64_t> scopeParent{ 0 };    // memoScopeId -> 父 memoScopeId（支持嵌套匹配）
    uint64_t nextMemoScopeId = 1;
    uint64_t memoEpoch = 1;              // DPI / 字体 / 显式失效代际
    uint64_t memoSkipCount = 0;          // 诊断统计：最近一帧跳过的 Scope / MemoScope 数量
    uint64_t memoRunCount = 0;           // 诊断统计：最近一帧重跑的 Scope / MemoScope 数量
    bool ancestorDirty = false;          // 当前执行路径上的外层作用域是否存在直接脏读（用于 Scope 跳过判定）

    SlotGroup* enterChildGroup(const GroupKey& key);
    void reviveSubtreeSlots(SlotGroup& g);
    uint32_t allocSlotIndex();
    bool isSlotDirtyThisFrame(uint32_t slot) const;

    // ---- 上下文作用域栈 ----
    struct CtxEntry {
        const void* type = nullptr;
        const void* value = nullptr;
        uint32_t providerSlot = kInvalidSlot;
    };
    std::vector<CtxEntry> contexts;

    std::vector<std::unique_ptr<Element>> pool;
    size_t poolCursor = 0;  // 跨帧复用游标：[0, poolCursor) 为本帧已借出元素
    uint32_t viewId = 0;
    uint32_t nextElementId = 1;
    uint64_t composeEpoch = 0;
    uint64_t pendingKey = 0;
    bool hasPendingSemantics = false;
    SemanticsOverride pendingSemantics{};
    bool composing = false;
    int32_t activeOverlayZ = 0;
    uint32_t activeOverlayId = 0;
#ifdef EL_ENABLE_INSPECTOR
    const char* currentDebugFile = nullptr;
    uint32_t currentDebugLine = 0;
    const char* currentDebugTag = nullptr;
    int uncountedDepth = 0; // >0 时所有新发射节点自动标记 kNodeUncounted，避免检查器污染统计与树
#endif

    // ---- 帧脏标记与脏源追踪（每视图一份，01 §10 流水线用）----
    bool dirtyCompose = true;
    bool dirtyLayout = true;
    bool dirtyPaint = true;
    bool paintDirtyFull = true;          // true 表示需全窗重绘；false 时仅重绘 paintDirtyRects
    std::vector<Rect> paintDirtyRects;   // 窗口逻辑坐标下的局部脏区列表（避免对角动画合并膨胀为整窗）
    bool frameRequested = false;
    bool fullComposeDirty = true;        // true 表示非纯 State 驱动（如 requestCompose / 主题切换 / 首帧）
    bool frameFullCompose = true;        // 本帧 beginCompose 快照
    std::vector<uint32_t> pendingDirtySlots; // 帧间累积的脏槽位下标
    std::vector<uint32_t> frameDirtySlots;   // 本帧正在处理的脏槽位快照
};

// ---- 帧脏标记（作用在当前视图上） ----
ComposerImpl* composerOrNull();
void markComposeDirty();
void markComposeDirtyDeferred();          // 仅标脏，由定时唤醒驱动（避免 60fps 动画变忙等）
void markComposePaintOnlyDeferred();      // 仅标脏重组与绘制，未触发结构/布局变化时跳过 layoutAll
void markLayoutDirty();
void markPaintDirty();
void markPaintDirtyRect(const Rect& windowDipRect);
void addDirtyRect(std::vector<Rect>& rects, const Rect& windowDipRect);
bool takeComposeDirty();
bool takeLayoutDirty();
bool takePaintDirty();
bool takePaintDirtyRegion(bool* outFull, std::vector<Rect>* outRects);
void requestNextFrame();
bool takeFrameRequest();


// ---- 协调与树操作（tree.cpp）----
struct ReconcileReport {
    bool structuralChanged = false;    // 存在节点增删、重排或跳过失败时退回全窗重绘
    std::vector<Node*> touchedNodes;   // 本帧未被 Scope/MemoScope 跳过且自身绘制可能发生变更的节点
    std::vector<Node*> scrolledNodes;  // 仅受控滚动偏移变更、结构与内容尺寸未变的滚动容器（免全窗 layoutAll 快路径）
};

bool belongsToScope(uint64_t nodeScopeId, uint64_t targetScopeId, const std::vector<uint64_t>* scopeParents);
bool reconcileTree(Node& root, const std::vector<Element*>& elements,
                   const std::vector<uint64_t>* scopeParents = nullptr,
                   ReconcileReport* report = nullptr,
                   bool suppressTransitions = false);
bool reconcileOverlays(std::vector<std::unique_ptr<Node>>& out, const std::vector<Element*>& elements,
                       const std::vector<uint64_t>* scopeParents = nullptr,
                       ReconcileReport* report = nullptr,
                       bool suppressTransitions = false);
Node* findNodeByElementId(Node& n, uint32_t id);
void paintNode(Node& n, Canvas& c, Point origin, const Rect& cullRect, const Rect& viewport);
Node* hitTest(Node& root, Point pt);
// 从任意已布局子树根开始命中（按 node.abs 还原父内容区原点）
Node* hitTestNode(Node& node, Point pt);
// 滚动条命中：返回鼠标下最上层的滚动条宿主节点（outHorizontal=true 表示命中双轴横向滚动条）
Node* scrollBarHit(Node& root, Point pt, bool* outHorizontal = nullptr);
// 滚动条几何公共度量（layout/runtime/tree/input 共享；scrollBarGutterSize 已在 composer.h 声明）
float scrollBarThumbWidth();
float scrollBarHotSize();
// 全链路统一坐标变换原语（tree.cpp）
bool computeNodeTransform(const Node& n, const Rect& r, Mat3x2* out);
Rect transformRectBounds(const Rect& r, const Mat3x2& m);
Mat3x2 nodeWorldTransform(const Node& n);
Point windowToNodeLocal(const Node& n, Point winPt);
Rect nodeLocalToWindowRect(const Node& n, Rect localRect);
void collectFocusables(Node& n, std::vector<Node*>& out);
void collectAll(Node& n, std::vector<Node*>& out);

}  // namespace detail

}  // namespace el
