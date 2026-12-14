// Autocomplete：输入框 + 建议浮层（等价 el-autocomplete）。
// 支持同步 fetchSuggestions 与异步 fetchAsync(query, cb)，防抖令牌自动丢弃过期结果。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct Suggestion {
    std::wstring value;   // 选中后回传的值
    std::wstring label;   // 显示文本；空则显示 value
};

struct AutocompleteProps {
    std::wstring value;                       // 受控输入值，也是取数与片段高亮的查询串
    std::function<std::vector<Suggestion>(std::wstring_view)> fetchSuggestions;
    int debounce = 300;                       // 取数防抖窗口（毫秒）
    bool triggerOnFocus = false;              // 聚焦即按当前值取一次建议
    bool selectWhenUnmatched = false;         // 没有高亮建议时 Enter 把当前输入值当结果回传
    std::function<void(const Suggestion&)> onSelect;
    std::function<void(std::wstring)> onChange;
    bool loading = false;                     // 外部加载态：浮层首行显示 loadingText
    std::wstring_view placeholder;
    bool disabled = false;
    int maxSuggestions = 0;                   // >0 时只保留前 N 条建议
    std::wstring_view noMatchText{};          // 非空时无建议也弹浮层并显示该文案
    std::wstring_view loadingText{};          // 空则按 locale().loading
    float dropdownWidth = 0.f;                // >0 固定浮层宽；<=0 对齐输入框
    float dropdownMaxHeight = 0.f;            // >0 浮层最高；0 取 select.dropdown.maxHeight
    Placement placement = Placement::BelowStart;
    bool highlightMatch = true;               // 建议行里高亮与查询串匹配的片段
    // ---- 扩展 ----
    // 异步建议回调：query, cb(items)；非空时优先于 fetchSuggestions，调用期间自动维护 loading 态
    std::function<void(std::wstring_view query, std::function<void(std::vector<Suggestion>)> cb)> fetchAsync;
    bool highlightFirstItem = false;          // 取数返回后默认高亮第一项（默认 false 避免 Enter 误抢原文本）
    bool loopNavigation = true;               // ↑↓ 键在列表首尾循环
    bool hideLoading = false;                 // 异步请求期间隐藏默认加载行
    bool clearable = false;
    bool readonly = false;
    ControlSize size = ControlSize::Md;
    std::wstring_view prefixIcon{};
    std::wstring_view suffixIcon{};
    Slot prefix;
    Slot suffix;
    Slot prepend;
    Slot append;
    Slot header;
    Slot footer;
    Slot loadingSlot;
    std::function<void(const Suggestion& item, bool active)> itemSlot;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> onClear;
};

void Autocomplete(const AutocompleteProps& props, Modifier m = {});

}  // namespace el::ui
