// RichComposer 统一富输入组合框（AI 对话 / 评论 / 命令输入核心组件）：
// 融合多前缀 @ / 异步提及浮层 + 原子内联胶囊（点击跳转 / 整体删除）+ 100 步撤销栈 + 剪贴板贴图 +
// 文件拖入接收 + 顶部上下文/附件插槽 + 底部工具栏插槽 + Enter / Ctrl+Enter 发送模式切换。
#pragma once

#include "el/core/composer.h"
#include "el/widgets/mention.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace el::ui {

enum class ComposerSubmitMode : uint8_t {
    EnterToSend = 0,      // Enter 发送，Shift+Enter 换行
    CtrlEnterToSend = 1,  // Ctrl+Enter 发送，Enter 换行
};

struct RichComposerProps {
    std::wstring value;
    std::wstring_view placeholder = L"输入消息，使用 @ 引用文件或 / 调用命令…";
    bool disabled = false;
    bool readonly = false;
    bool autoFocus = false;
    int minLines = 2;
    int maxLines = 8;
    int maxLength = 0;
    int undoLimit = 100;

    // 触发与原子胶囊配置
    std::wstring_view prefixes = L"@/";       // 多前缀触发浮层
    std::wstring_view chipPrefixes = L"@/";   // 自动呈现圆角内联胶囊的前缀
    const std::vector<InputChipSpan>* chips = nullptr;
    bool wholeChipDelete = true;
    bool loadingSuggestions = false;
    std::function<std::vector<MentionItem>(std::wstring_view query)> suggestions;
    std::function<void(std::wstring_view query, wchar_t prefix)> onSearch;
    std::function<void(const MentionItem& item, wchar_t prefix)> onSelectSuggestion;
    std::function<void(int chipIndex, std::wstring_view chipText)> onChipClick;
    std::function<void(std::wstring_view removedChip)> onChipRemove;

    // 发送与编辑回调
    ComposerSubmitMode submitMode = ComposerSubmitMode::EnterToSend;
    std::function<void(std::wstring)> onChange;
    std::function<void()> onSend;
    std::function<bool(const ClipboardImage&)> onPasteImage;
    std::function<bool(const std::vector<std::wstring>& files)> onPasteFiles;
    std::function<void(const std::vector<std::wstring>& files)> onDropFiles;
    std::function<bool(Event&)> onKeyDown;

    // 布局插槽（全部可选，为空时不占高度）
    Slot header;        // 顶部插槽：引用消息卡片 / Plan 模式条 / Goal 进度条
    Slot attachments;   // 附件区：待发送图片缩略图与文件卡片条
    Slot footerLeft;    // 左下工具条：模型选择 / 推理强度 / 权限 / 附件上传按钮
    Slot footerRight;   // 右下操作区：字符统计 / 停止 / 发送按钮
};

void RichComposer(const RichComposerProps& props, Modifier m = {});

}  // namespace el::ui
