// CommandPalette 全局命令面板（Search Everywhere / Go to File / Go to Action）。
// 支持分段 Scope 过滤、驼峰/子序列模糊匹配加权、键盘上下选择/Tab 切分页与右侧可选预览插槽。
#pragma once

#include "el/core/composer.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

struct CommandScope {
    std::string id;
    std::wstring label;
    std::wstring shortcutHint{};
};

struct CommandCandidate {
    std::wstring id;
    std::wstring title;
    std::wstring subtitle{};
    std::wstring iconName{};
    std::wstring shortcutHint{};
    std::string scopeId{};
    int boost = 0;
};

struct CommandPaletteProps {
    bool open = false;
    std::wstring_view placeholder = L"搜索类、文件、符号、操作或设置…";
    const std::vector<CommandScope>* scopes = nullptr;
    std::string activeScopeId{};
    std::function<void(const std::string& scopeId)> onScopeChange;
    const std::vector<CommandCandidate>* items = nullptr;
    // 动态查询回调（为空时直接从 items 按模糊打分过滤）
    std::function<void(std::wstring_view query, std::string_view scopeId, std::vector<CommandCandidate>& out)>
        queryProvider;
    std::function<void(const CommandCandidate& item)> onSelect;
    std::function<void()> onDismiss;
    // 可选右侧预览插槽（接收当前高亮候选条目）
    std::function<void(const CommandCandidate& activeItem)> previewSlot;
    // 可选 Scope 栏右侧扩展插槽（如预览开关、过滤开关等）
    std::function<void()> headerRightSlot;
    // 无匹配结果时的本地化文案（留空则走内置 Locale）
    std::wstring_view emptyText{};
    // 外部数据源版本号（递增时失效 queryProvider 缓存）
    uint64_t queryVersion = 0;
    float width = 660.f;
    float maxListHeight = 360.f;
};

void CommandPalette(const CommandPaletteProps& props);

}  // namespace el::ui
