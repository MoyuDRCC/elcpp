// 状态句柄：8 字节（槽位下标 + 代际号），复制安全，槽表扩容不悬垂（D 与 01 §5）。
#pragma once

#include <cstdint>
#include <utility>

namespace el {

inline constexpr uint32_t kInvalidSlot = 0xFFFFFFFFu;

namespace detail {

// 槽位类型标识：取模板静态变量地址，不依赖 RTTI（/GR- / -fno-rtti）
// GCC/Clang 下显式导出可见性，避免未来跨 .so 边界产生多份令牌地址
#if defined(__GNUC__) || defined(__clang__)
#define EL_TYPE_TOKEN_EXPORT __attribute__((visibility("default")))
#else
#define EL_TYPE_TOKEN_EXPORT
#endif

template <typename T>
EL_TYPE_TOKEN_EXPORT inline const void* typeToken() {
    static const char kTag = 0;
    return &kTag;
}

struct SlotLease {
    void* ptr = nullptr;
    bool created = false;
    bool appended = false;
    uint32_t index = kInvalidSlot;
    uint32_t generation = 0;
    uint32_t viewId = 0;
};

// 申请当前 group 的槽位（两阶段提交：新槽仅分配裸内存，由 commitSlot / abortSlot 收尾）
SlotLease useSlot(const void* typeId, uint32_t size, uint32_t align);
void commitSlot(const SlotLease& lease, const void* typeId, void (*destroy)(void*));
void abortSlot(const SlotLease& lease) noexcept;

// 强异常安全槽位构造辅助：placement-new 成功才提交析构器与槽位游标，抛异常自动释放裸内存
template <typename T, typename Factory>
SlotLease useSlotConstruct(Factory&& ctor) {
    SlotLease lease = useSlot(typeToken<T>(), sizeof(T), alignof(T));
    if (!lease.created) return lease;
    struct Guard {
        SlotLease& lease;
        bool committed = false;
        ~Guard() {
            if (!committed) abortSlot(lease);
        }
    } guard{ lease, false };
    ctor(lease.ptr);
    commitSlot(lease, typeToken<T>(), [](void* p) { static_cast<T*>(p)->~T(); });
    guard.committed = true;
    return lease;
}

// 判断本帧重组是否仅由指定的一组内部状态槽位触发（供大数据组件区分纯内部滚动与外部数据变更）
bool isRecomposeOnlyFromSlots(const uint32_t* slots, size_t count);
// 当前槽位的下标与代际号
uint32_t currentSlotIndex();
uint32_t currentSlotGeneration();
// 按句柄取槽位数据（不登记依赖）；allowCrossView 允许在多窗口共享模型回调中跨视图读写所属窗口槽位
void* slotData(uint32_t slot, uint32_t gen, const void* typeId, uint32_t viewId = 0, bool allowCrossView = true);
// 登记依赖（get 时调用）
void registerDependency(uint32_t slot);
// 仅递增槽位版本号（mutate 原地修改时调用，同步更新当前重组栈上的读依赖）
void bumpSlotVersion(uint32_t slot, uint32_t viewId = 0);
// 递增 Provider 快照槽位版本号（供 Provide<T> 值变更驱动下游 MemoScope 失效）
void bumpProviderSlotVersion(uint32_t slot);
// 当前是否处于视图 compose 阶段
bool isComposing();
// 标脏：递增版本号并请求所属窗口下一帧重组
void markSlotDirty(uint32_t slot, uint32_t viewId = 0);
// 失效句柄保护：调试断言、发布告警并忽略（01 §5）
void reportStaleState(const char* op);

// 作用域上下文栈（Provide/UseContext）
void pushContext(const void* type, const void* value, uint32_t providerSlot = kInvalidSlot);
void popContext();
const void* findContext(const void* type);

}  // namespace detail

template <typename T>
class State {
public:
    State() = default;
    State(uint32_t slot, uint32_t gen, uint32_t viewId = 0) : slot_(slot), gen_(gen), viewId_(viewId) {}

    bool valid() const {
        return slot_ != kInvalidSlot &&
               detail::slotData(slot_, gen_, detail::typeToken<T>(), viewId_) != nullptr;
    }
    uint32_t slotIndex() const { return slot_; }

    // 读取并登记当前作用域为依赖（01 §5）；仅允许在所属视图内登记依赖，避免跨窗污染 MemoScope
    const T& get() const {
        const T* p = static_cast<const T*>(detail::slotData(slot_, gen_, detail::typeToken<T>(), viewId_, false));
        if (!p) {
            detail::reportStaleState("get");
            static const T kFallback{};
            return kFallback;
        }
        detail::registerDependency(slot_);
        return *p;
    }
    // 读取不登记依赖：事件回调、绘制期取值用
    const T& peek() const { return deref(); }

    // 写入：版本 +1，标脏所属视图依赖作用域并唤醒对应窗口出帧（01 §5）
    void set(T v) const {
        T* p = mutablePtr();
        if (!p) {
            detail::reportStaleState("set");
            return;
        }
        *p = std::move(v);
        detail::markSlotDirty(slot_, viewId_);
    }
    // 原地修改（编辑器/滚动偏移），调用方负责标脏；自动推进槽位版本防止 MemoScope 漏检
    T& mutate() const {
        T* p = mutablePtr();
        if (!p) {
            detail::reportStaleState("mutate");
            thread_local T kFallback{};
            kFallback = T{};
            return kFallback;
        }
        detail::bumpSlotVersion(slot_, viewId_);
        return *p;
    }
    void touch() const {
        if (!mutablePtr()) {
            detail::reportStaleState("touch");
            return;
        }
        detail::markSlotDirty(slot_, viewId_);
    }

private:
    const T& deref() const {
        const T* p = static_cast<const T*>(detail::slotData(slot_, gen_, detail::typeToken<T>(), viewId_));
        if (!p) {
            static const T kFallback{};
            return kFallback;
        }
        return *p;
    }
    T* mutablePtr() const {
        return static_cast<T*>(detail::slotData(slot_, gen_, detail::typeToken<T>(), viewId_));
    }

    uint32_t slot_ = kInvalidSlot;
    uint32_t gen_ = 0;
    uint32_t viewId_ = 0;
};

}  // namespace el