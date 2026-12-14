// 树：层级数据的展开、勾选、过滤、懒加载、拖拽、节点右键与命令式结构变更（等价 el-tree）。
// 展开 / 勾选默认由组件内部维护（default* 给初值、回调取结果）；
// expandedKeys / checkedKeys 非空时转为受控，改由调用方回写集合，命令经 onReady 交付的 TreeApi。
// data 只是初始模型：TreeApi 的结构变更写在内部副本上，回调仍回传 key 集合，受控约定不变。
#pragma once

#include "el/core/composer.h"
#include "el/core/drag.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

// 节点数据即模型：children 为空且 isLeaf 为 false 时按"可懒加载"处理
struct TreeNode {
    std::wstring key;                 // 唯一键，勾选 / 展开 / 当前节点 / 拖拽 / 结构变更的标识
    std::wstring label;
    std::wstring iconName{};          // 非空时在标签前画内置矢量图标
    std::vector<TreeNode> children;
    bool disabled = false;
    bool isLeaf = false;              // 显式声明叶子（懒加载场景下父节点初始无 children）
    // 懒加载状态由调用方在自己传进来的数据里维护：loading 时行尾显示加载图标且不重复触发，
    // error 时行尾显示可点的重试图标（onRetry）。同步 loadChildren 两者都不用置位。
    bool loading = false;
    bool error = false;
    std::wstring suffixText{};        // 行尾状态标注（如 Git 标记 "M" / "A" / "?"、诊断数）
    Color suffixColor{ 0u };          // alpha > 0 时覆盖行尾文字颜色
    Color labelColor{ 0u };           // alpha > 0 时覆盖默认节点标签前景色（如 Git 状态色）
};

enum class TreeDropType : uint8_t { None, Before, After, Inner };
enum class TreeSelectionMode : uint8_t { Single, Multiple };

// 拖拽事件载荷：dragging 恒有；无落点（拖到空白处或被 allowDrop 拒绝）时 target 为空、dropType 为 None
struct TreeDragEvent {
    const TreeNode* dragging = nullptr;
    const TreeNode* target = nullptr;
    std::wstring draggingKey;
    std::wstring targetKey;
    TreeDropType dropType = TreeDropType::None;
    Point windowPos{};
};

struct TreeProps {
    const std::vector<TreeNode>* data = nullptr;

    // 初始状态：只在首次挂载生效，之后由组件内部维护
    const std::vector<std::wstring>* defaultExpandedKeys = nullptr;
    const std::vector<std::wstring>* defaultCheckedKeys = nullptr;
    bool defaultExpandAll = false;

    // 勾选
    bool showCheckbox = false;
    bool checkStrictly = false;       // 父子不联动
    bool checkOnClickNode = false;    // 点击节点即切换勾选
    bool checkOnClickLeaf = false;    // 配合 checkOnClickNode：只有叶子节点被点击才切换勾选
    bool autoExpandParent = false;    // 勾选节点时展开父链；过滤时把命中路径并入手工展开集合

    // 展开
    bool expandOnClickNode = true;
    bool accordion = false;           // 同级只保留一个展开
    float indent = 18.f;              // 每层缩进

    // 当前节点与多选：Single 高亮 currentKey；Multiple 支持 Ctrl/Shift 复选并高亮 selectedKeys
    bool highlightCurrent = false;
    std::wstring_view currentKey{};
    TreeSelectionMode selectionMode = TreeSelectionMode::Single;
    const std::vector<std::wstring>* selectedKeys = nullptr;
    const std::vector<std::wstring>* defaultSelectedKeys = nullptr;
    std::function<void(const std::vector<std::wstring>&)> onSelectionChange;

    // 过滤：filterText 非空时只保留命中节点与其祖先，并自动展开命中路径
    std::wstring_view filterText{};
    std::function<bool(const TreeNode&, std::wstring_view)> filterMethod;
    bool highlightFilterMatch = true; // 过滤词非空且使用默认标签渲染时，高亮命中的子串
    bool keyboardNavigation = true;   // 启用方向键 / Home / End / Space / Enter 键盘导航
    uint64_t dataVersion = 0;         // >0 时按版本号缓存可见行扁平结果，滚动/仅选区变化时跳过全树扫描

    // 懒加载：展开尚无 children 且未加载过的节点时调用一次
    bool lazy = false;
    std::function<void(const TreeNode&, std::vector<TreeNode>& out)> loadChildren;
    // 点重试图标（节点 error 为真时出现在行尾）；为空时按重新加载处理
    std::function<void(const TreeNode&)> onRetry;

    // 拖拽：dragging 落到 target 的 before / after / inner 三种位置；配置 externalDragMime / onMakeDragPayload 时同时启用跨组件拖放
    bool draggable = false;
    std::function<bool(const TreeNode&)> allowDrag;
    std::function<bool(const TreeNode& dragging, const TreeNode& target, TreeDropType type)> allowDrop;
    std::string externalDragMime{};
    std::function<DragPayload(const TreeNode&)> onMakeDragPayload;

    // 行内重命名：F2 或调用 TreeApi::beginRename 进入行内编辑框，确认后交由调用方更新名称
    std::function<bool(const TreeNode&)> allowRename;
    std::function<void(const std::wstring& key, const std::wstring& newLabel)> onRename;

    std::wstring_view emptyText = L"暂无数据";

    // 自定义节点内容：非空时替代默认的"图标 + 文本"
    std::function<void(const TreeNode&)> nodeSlot;

    // 回调
    std::function<void(const TreeNode&)> onNodeClick;
    std::function<void(const TreeNode&)> onNodeActivate;  // Enter 键或双击节点触发（如打开文件/跳转定义）
    std::function<void(const TreeNode&, bool expanded)> onExpand;
    std::function<void(const std::vector<std::wstring>& checked,
                       const std::vector<std::wstring>& halfChecked)> onCheckChange;
    std::function<void(const std::wstring& key)> onCurrentChange;
    // 节点右键：只回调，不弹内置菜单（业务用 ContextMenu）；不改变当前节点与勾选
    std::function<void(const std::wstring& key, Point windowPos)> onNodeContextMenu;

    // 拖拽过程事件：依次 start → enter / leave / over → end，drop 落点在 onDrop 之前交回
    std::function<void(const TreeDragEvent&)> onDragStart;
    std::function<void(const TreeDragEvent&)> onDragEnter;
    std::function<void(const TreeDragEvent&)> onDragLeave;
    std::function<void(const TreeDragEvent&)> onDragOver;
    std::function<void(const TreeDragEvent&)> onDragEnd;
    std::function<void(const std::wstring& dragKey, const std::wstring& dropKey, TreeDropType type)> onDrop;

    // ---- 受控与命令式 ----
    // 集合非空即以 props 为准：用户操作只触发回调，展开 / 勾选由调用方回写集合
    const std::vector<std::wstring>* expandedKeys = nullptr;
    const std::vector<std::wstring>* checkedKeys = nullptr;
    bool expandAllOnce = false;       // 一次性命令：置 true 的那次组合展开全部节点，之后交回内部状态
    int virtualThreshold = 100;       // 展开行超过阈值且树具备有界高度时自动启用内置虚拟滚动（<=0 关闭）

    // 命令式句柄：onReady 在首次挂载时交付一次，组件卸载后失效（卸载后调用写操作静默忽略，get* 返回空值）；
    // set* 写内部状态（受控时由调用方回写 props），get* 返回当前生效集合
    struct TreeApi {
        std::function<void(const std::vector<std::wstring>&)> setExpandedKeys;
        std::function<void(const std::vector<std::wstring>&)> setCheckedKeys;
        std::function<void(const std::wstring&)> setCurrentKey;
        std::function<std::vector<std::wstring>()> getExpandedKeys;
        std::function<std::vector<std::wstring>()> getCheckedKeys;   // 完全选中，不含半选
        std::function<void()> expandAll;
        std::function<void()> collapseAll;

        // ---- 结构变更：写内部模型，键重复或父节点不存在时忽略 ----
        std::function<void(const std::wstring& parentKey, const TreeNode& node)> append;
        std::function<void(const std::wstring& targetKey, const TreeNode& node)> insertBefore;
        std::function<void(const std::wstring& targetKey, const TreeNode& node)> insertAfter;
        std::function<void(const std::wstring& key)> remove;
        std::function<void(const std::wstring& key, const std::vector<TreeNode>& children)> updateKeyChildren;
        // 内部模型的节点指针：下次结构变更或数据重建前有效，未命中返回空
        std::function<const TreeNode*(const std::wstring& key)> getNode;

        // ---- 勾选 ----
        std::function<void(const std::wstring& key, bool checked, bool deep)> setChecked;
        std::function<std::vector<std::wstring>()> getHalfCheckedKeys;
        std::function<std::vector<TreeNode>()> getHalfCheckedNodes;   // 半选节点副本

        // ---- 过滤：text 为空即清除；method 为空时用 props.filterMethod 或标签子串匹配 ----
        std::function<void(const std::wstring& text,
                           const std::function<bool(const TreeNode&, std::wstring_view)>& method)> filter;

        // ---- 多选与行内重命名 ----
        std::function<void(const std::vector<std::wstring>&)> setSelectedKeys;
        std::function<std::vector<std::wstring>()> getSelectedKeys;
        std::function<void(const std::wstring& key)> beginRename;
        std::function<void()> cancelRename;
    };
    std::function<void(const TreeApi&)> onReady;
};

void Tree(const TreeProps& props, Modifier m = {});

}  // namespace el::ui
