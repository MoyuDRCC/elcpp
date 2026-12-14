// 根状态：所有 UseState 的唯一创建点（顺序固定、无条件），视图只读句柄。
#pragma once

#include "app/options.h"
#include "el/ui.h"

#include <functional>
#include <string>

namespace demo {

using namespace el;
using namespace el::ui;

// 句柄只有 8 字节（槽位下标 + 代际号），可按值传参、可按值捕获。
// 放在根闭包里一次性申请，切换一级模式时视图重排也不会丢值。
struct AppState {
    // 外壳
    State<bool> dark;            // 当前是否暗色
    State<int> mode;             // 0 工作台 / 1 组件规范 / 2 布局基准
    State<bool> drawerOpen;      // 二级侧栏展开
    State<double> lastTitleClick;  // 拖拽区的双击判定时间戳

    // 工作台 · 服务总览
    State<int> wsTab;            // 0 服务总览 / 1 配置中心
    State<int> wsPage;           // 表格当前页（1 起）
    State<float> wsPageScroll;   // 页内行体滚动偏移（换页复位）
    State<std::wstring> searchQuery;
    State<std::wstring> statusFilter;
    State<bool> striped;
    State<size_t> selectedServiceId;

    // 工作台 · 配置中心
    State<std::wstring> workspaceName;
    State<std::wstring> apiSecret;
    State<std::wstring> role;
    State<std::wstring> notes;
    State<bool> autoScale;
    State<bool> tracing;
    State<int> alertChannel;
    State<float> loadTarget;

    // 组件规范
    State<int> showcaseIdx;
    State<std::wstring> showcaseQuery;
    State<int> showcaseLayout;   // 0 上下 / 1 对照 / 2 仅示例
    State<int> copiedIdx;
    float initialScroll = 0.f;

    // 布局基准
    State<int> benchIdx;

    // 覆盖层与后端切换
    State<bool> dialogOpen;
    State<std::wstring> dialogAction;
    State<bool> messageOpen;
    State<int> messageType;
    State<std::wstring> messageText;
    std::function<void(el::GraphicsBackend)> onSwitchBackend;
};

inline AppState CreateAppState(const Options& opt, int startSection = 0) {
    AppState st;
    st.dark = UseState(!opt.light);
    st.mode = UseState(opt.startMode);
    st.drawerOpen = UseState(true);
    st.lastTitleClick = UseState<double>(0.0);

    st.wsTab = UseState(0);
    st.wsPage = UseState(1);
    st.wsPageScroll = UseState(0.f);
    st.searchQuery = UseState<std::wstring>(L"");
    st.statusFilter = UseState<std::wstring>(L"all");
    st.striped = UseState(false);
    st.selectedServiceId = UseState<size_t>(0);

    st.workspaceName = UseState<std::wstring>(L"elcpp-prod");
    st.apiSecret = UseState<std::wstring>(L"sk-live-94a8f12c");
    st.role = UseState<std::wstring>(L"architect");
    st.notes = UseState<std::wstring>(RuntimeBackendLabel() + L" 声明式 UI，支持中文输入法与主题热切换。");
    st.autoScale = UseState(true);
    st.tracing = UseState(true);
    st.alertChannel = UseState(0);
    st.loadTarget = UseState(64.f);

    st.showcaseIdx = UseState(startSection);
    st.showcaseQuery = UseState<std::wstring>(L"");
    st.showcaseLayout = UseState(0);
    st.copiedIdx = UseState(-1);
    st.initialScroll = opt.initialScroll;

    st.benchIdx = UseState(opt.startBench);

    st.dialogOpen = UseState(false);
    st.dialogAction = UseState<std::wstring>(L"部署新版本至生产集群");
    st.messageOpen = UseState(false);
    st.messageType = UseState(1);
    st.messageText = UseState<std::wstring>(L"配置已同步到全部边缘节点");
    return st;
}

// 顶部 Toast：类型 0 信息 / 1 成功 / 2 警告 / 3 危险
inline void ShowToast(const AppState& st, int type, std::wstring text) {
    st.messageType.set(type);
    st.messageText.set(std::move(text));
    st.messageOpen.set(true);
}

// 打开确认对话框，文案由业务给
inline void OpenDialog(const AppState& st, std::wstring action) {
    st.dialogAction.set(std::move(action));
    st.dialogOpen.set(true);
}

}  // namespace demo
