// Select：单选/多选下拉（08 §5.3），内置虚拟滚动支持万级选项（覆盖 Select V2）。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct SelectOption {
    std::wstring label;
    std::wstring value;
    bool disabled = false;
};

// 选项分组：分组标题不可选、不参与键盘高亮；disabled 为真时整组禁用
struct SelectOptionGroup {
    std::wstring label;
    std::vector<SelectOption> options;
    bool disabled = false;
};

struct SelectProps {
    std::wstring value;                          // 单选受控选中值
    const std::vector<SelectOption>* options = nullptr;
    bool filterable = false;                     // 打开后可在触发器内输入做本地过滤
    bool disabled = false;
    std::wstring_view placeholder{};             // 空则取 locale().selectPlaceholder
    std::function<void(std::wstring)> onChange;  // 单选选定回调
    // ---- 扩展增强 ----
    bool clearable = false;                                 // 悬停且有选中项时可点击清空
    bool multiple = false;                                  // 多选模式（标签展示，点选不收起浮层）
    bool collapseTags = false;                              // 多选时折叠多余标签为 "+N" 徽标
    std::vector<std::wstring> values{};                     // 多选受控选中值集合
    std::function<void(std::vector<std::wstring>)> onChangeMultiple;
    std::wstring_view emptyText{};                          // 空则取 locale().noMatch
    // ---- 远程搜索 / 多选上限 / 分组 / 过滤 / 事件 ----
    bool remote = false;                                    // 过滤串变化后按防抖调 remoteMethod 取数
    std::function<void(std::wstring)> remoteMethod;
    int debounceMs = 300;                                   // 远程搜索防抖窗口
    bool loading = false;                                   // 真时下拉面板首行显示 loadingText
    std::wstring_view loadingText{};                        // 空则取 locale().loading
    int multipleLimit = 0;                                  // 多选上限，0 不限；达上限后未选项禁用
    int maxCollapseTags = 2;                                // 折叠时最多保留几个标签
    const std::vector<SelectOptionGroup>* groups = nullptr;  // 与 options 互斥，非空时优先
    std::function<bool(const SelectOption&, std::wstring_view)> filterMethod;  // 为空时按 label 包含
    std::function<void(bool)> onVisibleChange;              // 浮层开合回调
    // ---- 创建选项 / 默认高亮 / 文案 ----
    bool allowCreate = false;                // filterable 且输入无完全匹配时首行出现"创建 xxx"，Enter 回传新值
    std::wstring_view createText = L"创建";  // 创建行文案前缀，实际显示为「创建 xxx」
    bool defaultFirstOption = false;         // 打开 / 过滤后默认高亮首个可选项，Enter 直接选中
    bool reserveKeyword = true;              // 多选选中后保留过滤词；false 时选中即清空
    std::wstring_view noMatchText{};         // 有过滤词但无匹配的文案（空则退回 emptyText）
    // ---- 自定义选项 / 面板插槽 / 形态 ----
    std::function<bool(size_t index, const SelectOption&)> itemSlot;
    std::function<void(const SelectOption&)> optionSlot;  // 等价的 void 形式（等价 itemSlot 返回 true）
    Slot header;                                       // 面板头部：固定在列表上方，不滚动
    Slot footer;                                       // 面板底部：固定在列表下方
    bool fitInputWidth = false;                        // 面板宽度对齐触发器宽度
    Placement placement = Placement::BelowStart;       // 面板弹出方向
    std::wstring_view clearIcon = L"x-circle";         // 清空按钮图标名
    bool remoteShowSuffix = true;                      // 远程搜索加载中时触发器右侧显示加载图标
    bool automaticDropdown = false;                    // 聚焦即展开（不可过滤的快速选择场景）
    // ---- 键盘与虚拟化 ----
    bool firstLetterJump = false;   // 不可过滤时字母键把高亮跳到以该字母开头的首项并展开面板
    int virtualThreshold = 100;     // 可见行超过该值时只发射可视行（0 = 不虚拟化；虚拟化模式下分组也支持）
    uint64_t dataVersion = 0;       // 非 0 时按显式版本号 O(1) 判定选项/分组缓存失效；为 0 时对外部重组执行完整校验
    // ---- 扩展（Size / Select V2 能力 / 事件 / 插槽） ----
    ControlSize size = ControlSize::Md;
    bool invalid = false;
    bool collapseTagsTooltip = false;                 // 悬停折叠 +N 徽标时展示全部已选项提示
    float dropdownWidth = 0.f;                        // >0 固定面板宽（Select V2 custom-width）
    float dropdownHeight = 0.f;                       // >0 覆盖最大下拉高度
    float itemHeight = 0.f;                           // >0 自定义选项行高
    std::wstring_view suffixIcon{};                   // 自定义触发器右侧图标名
    std::function<void()> onClear;
    std::function<void(std::wstring_view value)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void(float scrollOffset)> onPopupScroll;
    Slot prefix;
    Slot emptySlot;
    Slot loadingSlot;
    std::function<void(std::wstring_view label, std::wstring_view value, std::function<void()> close)> tagSlot;
    std::function<void(const SelectOption&)> labelSlot;
};

void Select(const SelectProps& props, Modifier m = {});

}  // namespace el::ui
