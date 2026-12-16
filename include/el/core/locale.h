// 本地化文案与全局配置（对应 element-plus 的 config-provider）：组件不再硬编码中文。
// 用法：ui::Provide(Locale{ .noData = L"No data" }, [&]{ ... })；组件内读 ui::locale() / ui::config()。
#pragma once

#include "el/base.h"
#include "el/core/composer.h"

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

namespace el::ui {

// 组件内置文案：默认中文，字段即覆盖点；跨帧使用，全部按值持有
struct Locale {
    // Select / Cascader 等选择类
    std::wstring selectPlaceholder = L"请选择";
    std::wstring noMatch = L"无匹配项";
    std::wstring selected = L"已选 {0} 项";
    // 空态与加载
    std::wstring noData = L"暂无数据";
    std::wstring loading = L"加载中…";
    std::wstring retry = L"重试";
    // 通用按钮
    std::wstring confirm = L"确定";
    std::wstring cancel = L"取消";
    std::wstring close = L"关闭";
    std::wstring clear = L"清空";
    std::wstring search = L"搜索";
    std::wstring copy = L"复制";
    std::wstring copied = L"已复制";
    // Pagination
    std::wstring total = L"共 {0} 条";
    std::wstring pageInfo = L"第 {0} / {1} 页";
    std::wstring prevPage = L"上一页";
    std::wstring nextPage = L"下一页";
    std::wstring jumpTo = L"前往";
    std::wstring pageUnit = L"页";
    std::wstring pageSizeUnit = L"条/页";
    // 反馈弹层默认文案
    std::wstring promptTitle = L"提示";
    std::wstring invalidInput = L"输入不合法";
    // 表单校验默认文案
    std::wstring formRequired = L"该项为必填项";
    std::wstring formMinLength = L"不能少于 {0} 个字符";
    std::wstring formMaxLength = L"不能超过 {0} 个字符";
    std::wstring formEmail = L"邮箱格式不正确";
    std::wstring formInvalid = L"格式不正确";
    // 穿梭框 / 选择器 / 上传扩展默认文案
    std::wstring transferSourceTitle = L"待选项";
    std::wstring transferTargetTitle = L"已选项";
    std::wstring transferToRight = L"右移";
    std::wstring transferToLeft = L"左移";
    std::wstring colorPickerLabel = L"颜色选择";
    std::wstring datePickerLabel = L"日期选择";
    std::wstring datePlaceholder = L"选择日期";
    std::wstring startDatePlaceholder = L"开始日期";
    std::wstring endDatePlaceholder = L"结束日期";
    std::wstring timePickerLabel = L"时间选择";
    std::wstring timePlaceholder = L"选择时间";
    std::wstring startTimePlaceholder = L"开始时间";
    std::wstring endTimePlaceholder = L"结束时间";
    std::wstring uploadReady = L"待上传";
    std::wstring uploadDone = L"已完成";
    std::wstring uploadError = L"失败";
    std::wstring uploadTypeError = L"不支持该文件格式";
    std::wstring uploadSizeError = L"文件大小超出限制";
    std::wstring uploadRejected = L"前置校验未通过，已跳过";
    std::wstring uploadLimitHint = L"已达到上传数量上限";
    std::wstring uploadSelectFolder = L"选择要上传的文件夹";
    std::wstring uploadFilterLabel = L"可选文件";
    std::wstring uploadDropHint = L"点击选择或拖拽文件到此区域";
    std::wstring uploadDropDirHint = L"支持拖入或选择整个文件夹";
    // WorkspaceDock 与 KeybindingRecorder
    std::wstring toolModeDockPinned = L"固定停靠";
    std::wstring toolModeDockUnpinned = L"自动隐藏抽屉";
    std::wstring toolModeFloat = L"浮动窗口";
    std::wstring toolModeWindow = L"独立窗口";
    std::wstring toolDockBack = L"停靠回主窗口";
    std::wstring toolMoveToLeft = L"移至左侧栏";
    std::wstring toolMoveToRight = L"移至右侧栏";
    std::wstring toolMoveToBottom = L"移至底部栏";
    std::wstring toolHide = L"隐藏";
    std::wstring shortcutWaitingSecond = L" + 请按第二键…";
    std::wstring shortcutClear = L"清除";
    // CodeMergeView / CodeEditableDiffView
    std::wstring mergeNoConflicts = L"无冲突（可自动合并）";
    std::wstring mergeAllResolved = L"冲突已全部解决";
    std::wstring mergeUnresolved = L"待解决冲突: {0} / {1}";
    std::wstring mergePrevConflict = L"上一冲突";
    std::wstring mergeNextConflict = L"下一冲突";
    std::wstring mergeAcceptLeft = L"采用左侧";
    std::wstring mergeAcceptRight = L"采用右侧";
    std::wstring mergeAcceptBoth = L"保留双方";
    std::wstring mergeAllLeft = L"全部用左";
    std::wstring mergeAllRight = L"全部用右";
    std::wstring diffPrevChange = L"上一变更";
    std::wstring diffNextChange = L"下一变更";
    std::wstring diffRevertHunk = L"还原此块到右侧";
    // SpreadsheetView
    std::wstring sheetDimStats = L"{0} 行 × {1} 列";
    // DocumentView (Word) & SlideDeckView (PowerPoint)
    std::wstring docOutline = L"目录";
    std::wstring docOutlineTitle = L"大纲目录";
    std::wstring docDefaultTitle = L"Word 文档";
    std::wstring docStats = L"{0} 段 · {1} 页";
    std::wstring slideEmpty = L"暂无可展示的幻灯片";
    std::wstring slideThumbnails = L"缩略图";
    std::wstring slideNotes = L"备注";
    std::wstring slideHideNotes = L"隐藏备注";
    std::wstring slideNotesTitle = L"演讲者备注";
    std::wstring slideFitZoom = L"适应 {0}%";
    std::wstring slideImagePlaceholder = L"图片占位";
    std::wstring slideObjectPlaceholder = L"占位对象";

    bool operator==(const Locale&) const = default;
};

// 文案占位替换：按顺序替换 {0}…{9}；下标越界的占位原样保留，便于发现漏传参数
inline std::wstring localeFormat(std::wstring_view pattern, std::initializer_list<std::wstring_view> args) {
    std::wstring out;
    out.reserve(pattern.size() + 16);
    for (size_t i = 0; i < pattern.size(); ++i) {
        const wchar_t ch = pattern[i];
        const bool slot = ch == L'{' && i + 2 < pattern.size() && pattern[i + 1] >= L'0' &&
                          pattern[i + 1] <= L'9' && pattern[i + 2] == L'}';
        const size_t index = slot ? static_cast<size_t>(pattern[i + 1] - L'0') : 0;
        if (slot && index < args.size()) {
            out.append(*(args.begin() + static_cast<std::ptrdiff_t>(index)));
            i += 2;
            continue;
        }
        out.push_back(ch);
    }
    return out;
}

// 全局配置：默认控件尺寸档，以及同时存在的通知条数上限（Notification / Message 队列共用）
struct UiConfig {
    ControlSize size = ControlSize::Md;
    int maxNotification = 5;

    bool operator==(const UiConfig&) const = default;
};

// 未 Provide 时返回结构体成员初始化里的默认值（UseContext 自带静态默认实例）
inline const Locale& locale() { return UseContext<Locale>(); }
inline const UiConfig& config() { return UseContext<UiConfig>(); }

// 控件尺寸解析：控件显式声明非默认尺寸优先，其次表单上下文尺寸，最后回落 UiConfig::size
inline ControlSize resolveControlSize(ControlSize propSize, bool hasParentSize = false,
                                        ControlSize parentSize = ControlSize::Md) {
    if (propSize != ControlSize::Md) return propSize;
    if (hasParentSize) return parentSize;
    return config().size;
}

}  // namespace el::ui
