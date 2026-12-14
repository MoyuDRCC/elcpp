// el_dock 纯 C++20 停靠与浮窗布局引擎（零平台头、零 UI 依赖、-fno-rtti，可无头单元测试）：
// 归一化递归分裂树（Split / Pane / Tab / FloatPane）+ 拖拽落区计算 + 线性 Undo/Redo 历史。
#pragma once

#include "el/base.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace el::dock {

struct PaneId {
    uint64_t v = 0;
    bool valid() const { return v != 0; }
    bool operator==(const PaneId& o) const { return v == o.v; }
    bool operator!=(const PaneId& o) const { return v != o.v; }
};

struct SplitId {
    uint64_t v = 0;
    bool valid() const { return v != 0; }
    bool operator==(const SplitId& o) const { return v == o.v; }
    bool operator!=(const SplitId& o) const { return v != o.v; }
};

struct TabId {
    uint64_t v = 0;
    bool valid() const { return v != 0; }
    bool operator==(const TabId& o) const { return v == o.v; }
    bool operator!=(const TabId& o) const { return v != o.v; }
};

enum class DropZone : uint8_t {
    None = 0,
    Center,   // 并入目标窗格标签条
    Left,     // 在目标窗格左侧分裂
    Right,    // 在目标窗格右侧分裂
    Top,      // 在目标窗格上方分裂
    Bottom,   // 在目标窗格下方分裂
    Float,    // 浮出为独立面板
};

struct DockTab {
    TabId id{};
    std::wstring kind;        // 业务类型（如 L"file" / L"terminal" / L"pdf" / L"browser"）
    std::wstring contentId;   // 去重身份键（同 kind + contentId 复用已有标签）
    std::wstring title;
    std::wstring iconName;
    Color iconColor{ 0u };    // 可选语义图标色（alpha==0 表示跟随默认文字色）
    Color titleColor{ 0u };   // 可选标题文字语义色（如 Git 修改蓝/新增绿/冲突红，alpha==0 跟随默认）
    Color bgTint{ 0u };       // 可选标签背景淡色（如测试文件/外部文件作用域着色，alpha==0 无底色）
    std::wstring tooltip;     // 可选悬停完整提示（如完整文件路径）
    bool dirty = false;       // 未保存脏状态：在关闭槽位显示圆点并在悬停时平滑切换为关闭按钮
    bool closable = true;
    bool pinned = false;      // 固定标签：聚拢于窗格左侧，批量关闭时默认跳过
    bool keepMounted = true;        // 切标签 / 移动窗格 / 浮出时保持组件槽位与内部状态存活
    bool allowDetachWindow = true;  // 允许拖出为主窗口外的独立 OS 窗口
};

struct DockPane {
    PaneId id{};
    std::vector<TabId> tabs;
    TabId activeTab{};
    bool isFloat = false;
    Rect floatRect{ 60.f, 60.f, 380.f, 300.f };
};

struct DockNodeRef {
    bool isSplit = false;
    uint64_t id = 0;
};

struct DockSplit {
    SplitId id{};
    Orientation orientation = Orientation::Horizontal;
    std::vector<DockNodeRef> children;
    std::vector<float> weights;  // 归一化比例之和 = 1.0
};

struct PaneLayout {
    PaneId paneId{};
    Rect bounds{};
    bool isFloat = false;
};

struct SplitHandleLayout {
    SplitId splitId{};
    size_t childIndex = 0;  // 位于 children[childIndex] 与 children[childIndex + 1] 之间
    Orientation orientation = Orientation::Horizontal;
    Rect bounds{};
    float containerSpan = 0.f;  // 对应轴总可用长度，用于换算权重增量
};

struct LayoutGeometry {
    std::vector<PaneLayout> dockedPanes;
    std::vector<SplitHandleLayout> handles;
};

struct DockState {
    DockNodeRef root{};
    PaneId focusedPane{};
    std::vector<PaneId> floats;  // 按 Z 序自底向上排列
    std::unordered_map<uint64_t, DockTab> tabs;
    std::unordered_map<uint64_t, DockPane> panes;
    std::unordered_map<uint64_t, DockSplit> splits;
};

class DockModel {
public:
    DockModel();

    uint64_t version() const { return version_; }
    const DockState& state() const { return state_; }
    void setMaxHistory(size_t n) { maxHistory_ = std::max<size_t>(1, n); }
    void setMinPaneFraction(float f);
    float minPaneFraction() const { return minPaneFraction_; }
    void setMaxDockedPanes(size_t n) { maxDockedPanes_ = n; }
    size_t maxDockedPanes() const { return maxDockedPanes_; }

    // 查询
    const DockTab* findTab(TabId id) const;
    const DockPane* findPane(PaneId id) const;
    const DockSplit* findSplit(SplitId id) const;
    PaneId ownerPaneOf(TabId id) const;
    TabId findContentTab(std::wstring_view kind, std::wstring_view contentId) const;
    size_t dockedPaneCount() const;
    std::vector<PaneId> dockedPanesOrdered() const;
    bool canSplitMore() const { return maxDockedPanes_ == 0 || dockedPaneCount() < maxDockedPanes_; }
    bool canSplitWithTab(PaneId targetPane, TabId tabId) const;
    std::vector<TabId> allTabsOrdered() const;

    // 意图操作（每次变更自动记录一步可撤销历史并递增 version）
    TabId openContent(std::wstring_view kind, std::wstring_view contentId, std::wstring_view title,
                      std::wstring_view iconName = {}, bool closable = true, bool keepMounted = true,
                      PaneId preferredPane = {}, bool revealIfOpened = true, Color iconColor = Color(0u),
                      Color bgTint = Color(0u));
    // 原地替换指定标签（用于“开始”引导页点击卡片原地进入目标页）
    TabId replaceTab(TabId oldTabId, std::wstring_view kind, std::wstring_view contentId, std::wstring_view title,
                     std::wstring_view iconName = {}, Color iconColor = Color(0u), bool closable = true,
                     bool keepMounted = true);
    // 水平/垂直分出新窗格并在新窗格中创建指定标签（用于点击分栏图标打开新开始页）
    TabId splitPaneWithNewTab(PaneId targetPane, Orientation orientation, std::wstring_view kind,
                              std::wstring_view contentId, std::wstring_view title,
                              std::wstring_view iconName = {}, Color iconColor = Color(0u),
                              bool closable = true, bool keepMounted = true, bool placeSecond = true);
    bool updateTabMeta(TabId tabId, std::wstring_view title, std::wstring_view iconName = {},
                       Color iconColor = Color(0u), bool updateIcon = false);
    bool setTabTitleColor(TabId tabId, Color titleColor);
    bool setTabDirty(TabId tabId, bool dirty);
    bool setTabBgTint(TabId tabId, Color bgTint);
    bool setTabTooltip(TabId tabId, std::wstring_view tooltip);
    bool setTabClosable(TabId tabId, bool closable);
    bool setTabPinned(TabId tabId, bool pinned);
    bool activateTab(TabId tabId);
    bool focusPane(PaneId paneId);
    bool closeTab(TabId tabId);
    // 同一窗格中的关闭操作只记录一次撤销，返回实际关闭的标签快照；默认跳过 pinned 标签。
    std::vector<DockTab> closeTabs(PaneId paneId, std::span<const TabId> tabs, TabId activateAfter = {},
                                   bool includePinned = false);
    bool closeOtherTabs(TabId keepTabId);
    bool closeTabsToRight(TabId pivotTabId);
    bool moveTab(TabId tabId, PaneId targetPane, int insertIndex = -1);
    bool splitPaneWithTab(PaneId targetPane, Orientation orientation, TabId tabId, bool placeSecond = true);
    bool dropTabOnZone(TabId tabId, PaneId targetPane, DropZone zone, const Rect& floatRect = {});
    bool floatTab(TabId tabId, const Rect& floatRect);
    bool dockFloatPane(PaneId floatPaneId, PaneId targetPane, DropZone zone);
    bool moveFloatPane(PaneId floatPaneId, const Rect& rect, bool recordHistory = true);
    bool bringFloatToFront(PaneId floatPaneId);
    bool resizeSplit(SplitId splitId, size_t childIndex, float deltaWeight, bool recordHistory = false);
    bool setSplitChildWeight(SplitId splitId, size_t childIndex, float targetWeight, bool recordHistory = false);
    void commitResizeSnapshot();  // 拖拽分隔条结束后落入单条撤销记录

    // 线性 Undo / Redo 历史
    bool canUndo() const { return historyCursor_ > 0; }
    bool canRedo() const { return historyCursor_ + 1 < history_.size(); }
    bool undo();
    bool redo();

    // JSON 持久化序列化与恢复（保留分裂拓扑、权重、标签元信息与浮窗位置）
    std::string saveToJson() const;
    bool loadFromJson(std::string_view json);

    // 几何求解与落区命中
    LayoutGeometry computeLayout(const Rect& viewport, float handleThickness = 5.f) const;
    static DropZone hitDropZone(const Rect& paneRect, Point pos, bool allowSplit, bool horizontalOnly = false);
    static Rect previewRectForZone(const Rect& paneRect, DropZone zone);
    static Rect clampFloatRect(const Rect& rect, const Rect& viewport, float minW = 220.f, float minH = 140.f);

    void setOnChange(std::function<void()> cb) { onChange_ = std::move(cb); }
    uint64_t addChangeListener(std::function<void()> cb);
    void removeChangeListener(uint64_t token);

private:
    struct ChangeListener {
        uint64_t token = 0;
        std::function<void()> cb;
    };

    friend struct DockSerializer;

    PaneId allocPaneId() { return PaneId{ nextId_++ }; }
    SplitId allocSplitId() { return SplitId{ nextId_++ }; }
    TabId allocTabId() { return TabId{ nextId_++ }; }

    void pushHistory();
    void notifyChanged();
    PaneId ensureFirstDockedPane();
    PaneId createSplitPane(PaneId targetPane, Orientation orientation, TabId firstTab, bool placeSecond);
    void removeTabFromOwner(TabId tabId, bool collapseEmptyPane);
    void removePaneFromTree(PaneId paneId);
    void normalizeTree();
    void replaceNodeRef(DockNodeRef oldRef, DockNodeRef newRef);
    void collectDockedPanes(DockNodeRef ref, std::vector<PaneId>& out) const;
    void layoutRecursive(DockNodeRef ref, const Rect& box, float handleThickness, LayoutGeometry& out) const;

    DockState state_;
    std::deque<DockState> history_;
    size_t historyCursor_ = 0;
    size_t maxHistory_ = 64;
    uint64_t nextId_ = 1;
    uint64_t version_ = 1;
    float minPaneFraction_ = 0.20f;
    size_t maxDockedPanes_ = 6;
    std::function<void()> onChange_;
    std::vector<ChangeListener> listeners_;
    uint64_t nextListenerToken_ = 1;
};

}  // namespace el::dock
