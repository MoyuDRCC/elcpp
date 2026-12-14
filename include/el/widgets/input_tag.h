// InputTag：输入框外观内的多标签输入（等价 el-input-tag）。
// 文本编辑复用 input_editor 的编辑模型与 IME 时序；标签来自受控 values，增删都经 onChange 回写。
// 支持 Enter/Space/delimiter 创建标签、空输入 Backspace 删末项、粘贴智能拆分、多行/折叠、清空与失焦自动保存。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct InputTagProps {
    std::vector<std::wstring> values;            // 受控标签集合
    int maxTags = 0;                             // >0 时限制标签数量
    bool allowDuplicate = false;                 // 允许重复标签
    std::wstring_view delimiter = L",";          // 输入 / 粘贴 / 提交时的分隔符；空串表示不拆分
    std::wstring_view placeholder = L"";
    bool disabled = false;
    std::function<void(std::vector<std::wstring>)> onChange;
    // ---- 扩展 ----
    bool readonly = false;
    bool clearable = false;
    std::wstring_view clearIcon = L"x-circle";
    ControlSize size = ControlSize::Md;
    bool invalid = false;
    bool saveOnBlur = true;                      // 失焦时自动把草稿提交为标签
    bool collapseTags = true;                    // true 时单行截断并展示 +N；false 时自动换行展开
    int maxCollapseTags = 0;                     // >0 时最多保留展示 N 个标签，其余折叠为 +N
    bool triggerSpace = false;                   // true 时按空格键也立即生成标签
    std::function<void(std::wstring_view tag)> onAddTag;
    std::function<void(std::wstring_view tag, size_t index)> onRemoveTag;
    std::function<void()> onFocus;
    std::function<void()> onBlur;
    std::function<void()> onClear;
    Slot prefix;
    Slot suffix;
};

void InputTag(const InputTagProps& props, Modifier m = {});

}  // namespace el::ui
