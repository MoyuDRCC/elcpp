// 共享只读与诊断内部接缝 DebugBridge（供 el_devtools Inspector 与 el_automation 共用）。
// 仅在 EL_ENABLE_INSPECTOR 或 EL_ENABLE_AUTOMATION 开启时编译，Release 默认零字节剔除。
#pragma once

#include "el/base.h"
#include "el/core/composer.h"
#include "el/core/modifier.h"

#include <cstdint>
#include <string>
#include <vector>

namespace el {
class Window;
}

namespace el::detail {
class View;
}

namespace el::detail::debug {

struct WindowInfo {
    int windowId = 0;
    Window* window = nullptr;
    View* view = nullptr;
    Size size{};
    float dpi = 96.f;
    bool visible = true;
    bool active = true;
};

struct NodeSnapshot {
    uint32_t elementId = 0;
    uint32_t parentId = 0;
    uint32_t a11yId = 0;
    int depth = 0;
    ComponentKind kind = ComponentKind::None;
    LayoutKind layout = LayoutKind::Leaf;
    uint64_t key = 0;
    Rect abs{};
    Rect frame{};
    Edges pad{};
    float gap = 0.f;
    float radius = 0.f;
    float opacity = 1.f;
    float width = -1.f;
    float height = -1.f;
    Color bg{};
    Color borderColor{};
    float borderWidth = 0.f;
    uint32_t state = 0;
    uint8_t forcedPseudo = 0;
    bool hasModOverride = false;
    bool uncounted = false;
    bool isOverlay = false;
    const char* file = nullptr;
    uint32_t line = 0;
    const char* tag = nullptr;
    std::wstring label;
    uint32_t childCount = 0;
};

struct DebugIssue {
    const char* code = "";
    std::wstring detail;
    uint32_t elementId = 0;
};

// 将 ComponentKind / LayoutKind 映射为可读短名称（供检查器与日志展示）
const char* componentKindName(ComponentKind kind);
const char* layoutKindName(LayoutKind layout);
const char* roleName(Role role);

// 枚举当前存活视图及其窗口几何信息
std::vector<WindowInfo> listWindows();
View* findViewByWindowId(int windowId);

// 采集保留节点树快照（默认跳过标记 kNodeUncounted 的检查器自身覆盖层）
void collectNodeTree(View& view, std::vector<NodeSnapshot>& out, bool includeUncounted = false);
bool findNodeSnapshot(View& view, uint32_t elementId, NodeSnapshot* out);
// 拾取窗口坐标下的最深层业务节点（自动跳过检查器自身 uncounted 覆盖层）
uint32_t hitTestElementId(View& view, Point windowDip);

// 反模式诊断：同父重复 Key、连续击穿 MemoScope、过深子树、静止异常续帧等
void collectIssues(View& view, std::vector<DebugIssue>& out);

// 空闲判定与隐藏窗口结清：最小化/隐藏窗口的 idle 调用会主动驱动 compose+layout 避免阻塞
bool isViewIdle(const View& view);
void settleHiddenView(View& view);

#ifdef EL_ENABLE_INSPECTOR
// 强制伪状态与实时 Modifier 覆写（仅 Inspector 启用时提供）
bool setForcedPseudo(View& view, uint32_t elementId, uint8_t mask);
bool setModifierOverride(View& view, uint32_t elementId, const Modifier& patch);
bool clearModifierOverride(View& view, uint32_t elementId);
bool getModifierOverride(View& view, uint32_t elementId, Modifier* out);

// RAII 守卫：作用域内发射的节点自动标记 kNodeUncounted，不污染 FrameWorkStats 与节点树
class UncountedScopeGuard {
public:
    UncountedScopeGuard();
    ~UncountedScopeGuard();
    UncountedScopeGuard(const UncountedScopeGuard&) = delete;
    UncountedScopeGuard& operator=(const UncountedScopeGuard&) = delete;
};
#endif

}  // namespace el::detail::debug
