// 穿梭框（element-plus Transfer 对照）：左右两栏 + 各自筛选 / 全选 + 中间移动按钮。
// 列表用 VirtualList 虚拟化（O(N+M) 索引查询）；支持默认勾选、自定义渲染、底栏、自定义空态与详情回调。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct TransferItem {
    std::wstring key;
    std::wstring label;
    bool disabled = false;
};

// 右侧集合的排列方式：跟随原始数据顺序 / 新移入追加到末尾 / 新移入插到最前
enum class TransferTargetOrder : uint8_t { Original, Push, Unshift };

struct TransferProps {
    const std::vector<TransferItem>* data = nullptr;
    std::vector<std::wstring> value;              // 右侧 key 集合（受控）
    std::wstring_view leftTitle{};                // 空则按 locale().transferSourceTitle
    std::wstring_view rightTitle{};               // 空则按 locale().transferTargetTitle
    bool filterable = false;                      // 两栏各带一个筛选框
    std::wstring_view filterPlaceholder{};        // 空则按 locale().search
    std::wstring_view toRightText{};              // 按钮文案；空时显示紧凑图标按钮
    std::wstring_view toLeftText{};
    TransferTargetOrder targetOrder = TransferTargetOrder::Original;
    float height = 320.f;                         // 单栏高度
    bool disabled = false;
    std::function<void(std::vector<std::wstring>)> onChange;             // 右侧集合变更
    std::function<void(std::vector<std::wstring>)> onLeftCheckChange;    // 左栏勾选变更
    std::function<void(std::vector<std::wstring>)> onRightCheckChange;   // 右栏勾选变更
    // ---- 扩展 ----
    std::function<bool(std::wstring_view query, const TransferItem& item)> filterMethod;
    std::vector<std::wstring> leftDefaultChecked;
    std::vector<std::wstring> rightDefaultChecked;
    std::wstring_view emptyText{};
    Slot leftFooter;
    Slot rightFooter;
    Slot leftEmpty;
    Slot rightEmpty;
    std::function<void(const TransferItem& item)> itemSlot;
    // direction: 0 = 移到左侧, 1 = 移到右侧
    std::function<void(std::vector<std::wstring> next, int direction, std::vector<std::wstring> movedKeys)> onChangeDetail;
    float itemSize = 0.f;                         // >0 自定义列表行高
};

void Transfer(const TransferProps& props, Modifier m = {});

}  // namespace el::ui
