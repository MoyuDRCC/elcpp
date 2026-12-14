// Mention：单行 / 多行输入 + '@' / 自定义多前缀提及建议浮层（等价 el-mention）。
// 借助 InputBridge 获取精准光标与屏幕坐标，选中后将光标移至已插入提及文本之后，并支持整块删除与异步加载态。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/input.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct MentionItem {
    std::wstring key;          // 唯一标识：列表项身份用（为空时自动按索引/标签兜底）
    std::wstring label;        // 列表主标题；value 为空时同时作为插入文本
    std::wstring alias;        // 可选命令别名（主标题右侧弱色小字，如 "compact"）
    std::wstring description;  // 右侧说明（可空）
    std::wstring section;      // 可选分组标题（相邻项分组变化时自动渲染分组头）
    std::wstring icon;         // 可选图标键（供自定义 labelSlot 使用）
    bool disabled = false;     // 禁用该候选项（不可鼠标点击，方向键自动跳过）
    std::wstring value{};      // 可选实际插入值，非空时优先于 label
};

struct MentionProps {
    std::wstring value;                                                      // 受控输入值
    std::function<std::vector<MentionItem>(std::wstring_view)> suggestions;  // 按查询串取建议
    // 扩展建议查询：携带触发前缀与行首标记（设置时优先于 suggestions）
    std::function<std::vector<MentionItem>(std::wstring_view query, wchar_t prefix, bool leading)> querySuggestions;
    std::function<void(const MentionItem&)> onSelect;
    std::function<void(std::wstring)> onChange;
    int maxLength = 0;                  // 0 = 不限
    std::wstring_view placeholder;
    bool disabled = false;
    bool multiline = true;              // 评论 / 备注场景默认多行
    int minLines = 3;
    int maxLines = 0;                   // 0 = 不限
    std::wstring_view noMatchText{};    // 无候选占位文本；未赋值按 locale().noMatch，传空串 L"" 且 hideWhenEmpty 时不弹浮层
    wchar_t trigger = L'@';             // 默认单触发字符
    int maxSuggestions = 0;             // >0 只保留前 N 条建议
    float dropdownWidth = 0.f;          // >0 固定浮层宽；<=0 随面板或输入框宽度
    float dropdownMaxHeight = 0.f;      // >0 浮层最高；0 取 select.dropdown.maxHeight
    float dropdownRadius = 0.f;         // >0 自定义浮层圆角；<=0 取 kRadiusMd
    float dropdownMargin = -1.f;        // >=0 自定义浮层与锚点间距；<0 取 kSpaceXs
    float dropdownTopMargin = 0.f;      // 向上弹出时距窗口顶部安全留白（防止顶进页头）
    float rowHeight = 0.f;              // >0 自定义候选行高；<=0 取 kSelectOptionHeight
    NodeRef anchorRef{};                // 可选外部锚点（anchorAtCaret=false 时对齐该卡片而非内部输入行）
    bool matchAnchorWidth = false;      // true 且 dropdownWidth<=0 时浮层与锚点等宽
    bool keepPrimaryOnActive = false;   // true 时高亮行文字保持主色，不变主题蓝
    Placement placement = Placement::BelowStart;
    // ---- 扩展 ----
    std::wstring_view prefixes{};       // 多触发字符集（如 L"@#"），非空时优先于 trigger
    wchar_t split = L' ';               // 插入提及后追加的分隔字符（L'\0' 表示不追加）
    bool whole = false;                 // 退格时整体删除触发符到标签末尾的完整提及
    bool loading = false;               // 异步检索中（展示加载指示行）
    bool readonly = false;
    bool clearable = false;
    ControlSize size = ControlSize::Md;
    bool showWordLimit = false;
    bool anchorAtCaret = true;          // true 时建议浮层跟随光标位置弹出
    std::function<void(std::wstring_view query, wchar_t prefix)> onSearch;
    std::function<void(const MentionItem&, wchar_t prefix)> onSelectWithPrefix;
    // 选中前拦截回调：返回 true 表示调用方已自行消费/处理该触发区间，跳过默认插入文本
    std::function<bool(const MentionItem&, wchar_t prefix, size_t triggerPos, size_t queryEnd)> onPickOverride;
    std::function<void(std::wstring_view removedPattern)> onWholeRemove;
    std::function<void(const MentionItem& item, bool active)> labelSlot;  // 自定义候选行渲染
    Slot header;
    // 带当前触发上下文的顶栏插槽：提供活跃前缀、当前查询串以及“替换触发查询并即时刷新候选”回调（如目录面包屑）
    std::function<void(wchar_t prefix, std::wstring_view query,
                       const std::function<void(std::wstring_view)>& replaceQuery)> headerSlot;
    Slot footer;
    // ---- 富输入能力透传（Composer 场景零缝隙衔接 Input 全部特性） ----
    bool borderless = false;
    bool transparent = false;
    bool focusRing = true;
    bool autoFocus = false;
    bool autosize = true;
    Color placeholderColor{ 0u };
    float padX = -1.f;
    float minHeight = -1.f;
    float fontSize = 0.f;
    float lineHeight = 0.f;
    int undoLimit = 100;
    // 按 Tab 键时目录钻取拦截：返回替换查询串（不含前缀）表示原地钻取并即时刷新候选，std::nullopt 回退默认确认
    std::function<std::optional<std::wstring>(const MentionItem&, wchar_t prefix, size_t triggerPos, size_t queryEnd)>
        onTabDrillDown;
    uint64_t moveCaretToEndSeq = 0;  // 外部递增该序号时将光标定位到当前文本末尾（如历史提示词回溯）
    uint64_t setCaretSeq = 0;        // 外部递增该序号时将光标定位到 setCaretPos（<0 等价末尾）
    int setCaretPos = -1;
    uint64_t focusRequestSeq = 0;    // 外部递增该序号时将键盘焦点归还给输入框（如二级浮层关闭后）
    std::function<void(int caret, int textLen)> onCaretChange;  // 光标或文本长度变化回调
    std::function<void(const InputEditState&)> onEditStateChange;  // 选区与撤销/重做可用态变化回调
    std::wstring_view chipPrefixes{};
    const std::vector<InputChipSpan>* chips = nullptr;
    std::function<void(std::wstring_view removedChip)> onChipRemove;
    std::function<void(int chipIndex, std::wstring_view chipText)> onChipClick;
    std::function<bool(const ClipboardImage&)> onPasteImage;
    std::function<bool(const std::vector<std::wstring>& files)> onPasteFiles;
    InputCommandRequest commandRequest{};
    std::function<void(const std::vector<std::wstring>& files)> onDropFiles;
    std::function<bool(Event&)> onKeyDown;  // 候选面板未消费时的自定义按键钩子
    std::function<void()> onSubmit;
};

void Mention(const MentionProps& props, Modifier m = {});

}  // namespace el::ui
