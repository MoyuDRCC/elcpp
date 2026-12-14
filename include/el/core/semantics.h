// 语义描述：无障碍树模型与业务覆写构建器（19 §2 / §4 / §5.1）。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace el {

enum class Role : uint8_t {
    Presentation, Button, Checkbox, Radio, Switch, TextBox, ComboBox,
    Slider, List, ListItem, Table, Row, Cell, Dialog, Tooltip, Group,
    Text, Link, ProgressBar, ScrollBar,
    Menu, MenuItem, MenuBar, Tab, TabList, Tree, TreeItem, Option, ListBox,
    SpinButton, Alert, Status, Separator
};

struct Semantics {
    Role role = Role::Group;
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
    bool mergeDescendants = false;
    bool live = false;                                // 实时播报区域（Alert / Status / Notification）

    // 数值范围语义（Slider / ProgressBar / InputNumber / Rate）
    bool hasRange = false;
    double valueNow = 0.0;
    double valueMin = 0.0;
    double valueMax = 100.0;
    double valueStep = 1.0;

    // 集合与虚拟化语义（19 §5.1：SizeOfSet / PositionInSet 为 1-based，0 表示未提供）
    int32_t setSize = 0;
    int32_t posInSet = 0;
    // 表格行列语义（Table 报 rowCount/colCount，Cell 报 0-based rowIndex/colIndex）
    int32_t rowCount = 0;
    int32_t colCount = 0;
    int32_t rowIndex = -1;
    int32_t colIndex = -1;

    // 交互动作（平台层投递回 UI 线程执行）
    std::function<void()> invoke;                     // Invoke / Toggle 动作（按钮、开关、勾选等）
    std::function<void(std::wstring)> setValue;       // Value 写入动作（编辑框等）
    std::function<void(double)> setRangeValue;        // RangeValue 写入动作（滑块、数字框等）
    std::function<void()> select;                     // SelectionItem 选中动作（单选、标签、列表项等）
    std::function<void()> toggleExpand;               // ExpandCollapse 展开/折叠动作（下拉、树、折叠面板）
};

// 业务侧语义覆写：只覆盖显式设定的字段，不破坏组件自带的 role/checked/invoke 等语义（19 §2）
enum SemanticsBit : uint32_t {
    kSemRole             = 1u << 0,
    kSemLabel            = 1u << 1,
    kSemValue            = 1u << 2,
    kSemHint             = 1u << 3,
    kSemDisabled         = 1u << 4,
    kSemChecked          = 1u << 5,
    kSemSelected         = 1u << 6,
    kSemSelectable       = 1u << 7,
    kSemExpanded         = 1u << 8,
    kSemExpandable       = 1u << 9,
    kSemFocusable        = 1u << 10,
    kSemMergeDescendants = 1u << 11,
    kSemLive             = 1u << 12,
    kSemRange            = 1u << 13,
    kSemSetPosition      = 1u << 14,
    kSemGrid             = 1u << 15,
    kSemGridCell         = 1u << 16,
    kSemInvoke           = 1u << 17,
    kSemSetValue         = 1u << 18,
    kSemSetRangeValue    = 1u << 19,
    kSemSelect           = 1u << 20,
    kSemToggleExpand     = 1u << 21,
};

struct SemanticsOverride {
    uint32_t mask = 0;
    Semantics sem{};

    SemanticsOverride& role(Role r) { mask |= kSemRole; sem.role = r; return *this; }
    SemanticsOverride& label(std::wstring_view s) { mask |= kSemLabel; sem.label.assign(s); return *this; }
    SemanticsOverride& value(std::wstring_view s) { mask |= kSemValue; sem.value.assign(s); return *this; }
    SemanticsOverride& hint(std::wstring_view s) { mask |= kSemHint; sem.hint.assign(s); return *this; }
    SemanticsOverride& disabled(bool v) { mask |= kSemDisabled; sem.disabled = v; return *this; }
    SemanticsOverride& checked(bool v) { mask |= kSemChecked; sem.checked = v; return *this; }
    SemanticsOverride& selected(bool v) { mask |= kSemSelected | kSemSelectable; sem.selected = v; sem.selectable = true; return *this; }
    SemanticsOverride& selectable(bool v) { mask |= kSemSelectable; sem.selectable = v; return *this; }
    SemanticsOverride& expanded(bool v) { mask |= kSemExpanded | kSemExpandable; sem.expanded = v; sem.expandable = true; return *this; }
    SemanticsOverride& expandable(bool v) { mask |= kSemExpandable; sem.expandable = v; return *this; }
    SemanticsOverride& focusable(bool v) { mask |= kSemFocusable; sem.focusable = v; return *this; }
    SemanticsOverride& mergeDescendants(bool v = true) { mask |= kSemMergeDescendants; sem.mergeDescendants = v; return *this; }
    SemanticsOverride& live(bool v = true) { mask |= kSemLive; sem.live = v; return *this; }
    SemanticsOverride& range(double now, double minVal, double maxVal, double step = 1.0) {
        mask |= kSemRange;
        sem.hasRange = true;
        sem.valueNow = now;
        sem.valueMin = minVal;
        sem.valueMax = maxVal;
        sem.valueStep = step;
        return *this;
    }
    SemanticsOverride& setPosition(int32_t pos1Based, int32_t size) {
        mask |= kSemSetPosition;
        sem.posInSet = pos1Based;
        sem.setSize = size;
        return *this;
    }
    SemanticsOverride& grid(int32_t rows, int32_t cols) {
        mask |= kSemGrid;
        sem.rowCount = rows;
        sem.colCount = cols;
        return *this;
    }
    SemanticsOverride& gridCell(int32_t row0Based, int32_t col0Based) {
        mask |= kSemGridCell;
        sem.rowIndex = row0Based;
        sem.colIndex = col0Based;
        return *this;
    }
    SemanticsOverride& invoke(std::function<void()> fn) { mask |= kSemInvoke; sem.invoke = std::move(fn); return *this; }
    SemanticsOverride& setValue(std::function<void(std::wstring)> fn) { mask |= kSemSetValue; sem.setValue = std::move(fn); return *this; }
    SemanticsOverride& setRangeValue(std::function<void(double)> fn) { mask |= kSemSetRangeValue; sem.setRangeValue = std::move(fn); return *this; }
    SemanticsOverride& select(std::function<void()> fn) { mask |= kSemSelect | kSemSelectable; sem.selectable = true; sem.select = std::move(fn); return *this; }
    SemanticsOverride& toggleExpand(std::function<void()> fn) { mask |= kSemToggleExpand | kSemExpandable; sem.expandable = true; sem.toggleExpand = std::move(fn); return *this; }

    void applyTo(Semantics& dst) const {
        if (mask & kSemRole) dst.role = sem.role;
        if (mask & kSemLabel) dst.label = sem.label;
        if (mask & kSemValue) dst.value = sem.value;
        if (mask & kSemHint) dst.hint = sem.hint;
        if (mask & kSemDisabled) dst.disabled = sem.disabled;
        if (mask & kSemChecked) dst.checked = sem.checked;
        if (mask & kSemSelected) dst.selected = sem.selected;
        if (mask & kSemSelectable) dst.selectable = sem.selectable;
        if (mask & kSemExpanded) dst.expanded = sem.expanded;
        if (mask & kSemExpandable) dst.expandable = sem.expandable;
        if (mask & kSemFocusable) dst.focusable = sem.focusable;
        if (mask & kSemMergeDescendants) dst.mergeDescendants = sem.mergeDescendants;
        if (mask & kSemLive) dst.live = sem.live;
        if (mask & kSemRange) {
            dst.hasRange = sem.hasRange;
            dst.valueNow = sem.valueNow;
            dst.valueMin = sem.valueMin;
            dst.valueMax = sem.valueMax;
            dst.valueStep = sem.valueStep;
        }
        if (mask & kSemSetPosition) {
            dst.posInSet = sem.posInSet;
            dst.setSize = sem.setSize;
        }
        if (mask & kSemGrid) {
            dst.rowCount = sem.rowCount;
            dst.colCount = sem.colCount;
        }
        if (mask & kSemGridCell) {
            dst.rowIndex = sem.rowIndex;
            dst.colIndex = sem.colIndex;
        }
        if (mask & kSemInvoke) dst.invoke = sem.invoke;
        if (mask & kSemSetValue) dst.setValue = sem.setValue;
        if (mask & kSemSetRangeValue) dst.setRangeValue = sem.setRangeValue;
        if (mask & kSemSelect) dst.select = sem.select;
        if (mask & kSemToggleExpand) dst.toggleExpand = sem.toggleExpand;
    }
};

namespace ui {
inline SemanticsOverride SemanticsOf() { return SemanticsOverride{}; }
inline SemanticsOverride SemanticsOf(Role r) { return SemanticsOverride{}.role(r); }
}  // namespace ui

}  // namespace el
