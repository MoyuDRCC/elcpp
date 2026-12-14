// 命令式反馈服务门面（等价 ElMessage / ElNotification / ElMessageBox 命令式调用）。
// 用法：在窗口根组合闭包末尾挂载一次 ui::FeedbackHost()，随后可在任意事件回调里一行呼出提示、通知或确认框。
#pragma once

#include "el/widgets/notification.h"
#include "el/widgets/overlay.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

// ---- 命令式 Message 选项（按值持有文案，离开作用域依然有效） ----
struct ToastOptions {
    std::wstring content;
    MessageType type = MessageType::Info;
    int duration = -1;                               // <0 取 message.duration；0 不自动关闭
    bool closable = false;
    MessagePosition position = MessagePosition::Top;
    bool plain = false;
    std::wstring iconName;
    std::wstring closeIconName;
    float offset = 0.f;
    bool grouping = false;                           // 为真时相同 groupKey（或同 type+content）合并计数并续期
    std::wstring groupKey;                           // grouping=true 且留空时自动按 type+content 生成
    bool pauseOnHover = true;
    std::function<void()> onClose;
};

// ---- 命令式 Notification 选项 ----
struct NotifyOptions {
    std::wstring title;
    std::wstring content;
    NotificationType type = NotificationType::Info;
    int duration = 4500;                             // 0 不自动关闭
    NotificationPosition position = NotificationPosition::TopRight;
    bool closable = true;
    bool showProgress = false;
    bool pauseOnHover = true;
    std::wstring iconName;
    std::wstring closeIconName;
    float offset = 0.f;
    std::function<void()> onClick;
    std::function<void()> onClose;
};

// ---- 命令式 MessageBox 选项 ----
struct MessageBoxOptions {
    std::wstring title;
    std::wstring message;
    MessageBoxKind kind = MessageBoxKind::Confirm;
    MessageBoxType type = MessageBoxType::Warning;
    std::wstring confirmText;
    std::wstring cancelText;
    bool danger = false;
    bool showClose = true;
    bool closeOnClickModal = false;
    bool closeOnPressEscape = true;
    bool distinguishCancelAndClose = false;
    bool draggable = false;
    bool overflow = false;
    bool center = false;
    bool hideIcon = false;
    std::wstring iconName;
    std::wstring closeIconName;
    ButtonType confirmButtonType = ButtonType::Primary;
    ButtonType cancelButtonType = ButtonType::Default;
    ControlSize buttonSize = ControlSize::Md;
    // Prompt 输入配置
    bool showInput = false;
    MessageBoxInputType inputType = MessageBoxInputType::Text;
    std::wstring inputValue;
    std::wstring inputPlaceholder;
    std::wstring inputPattern;
    std::wstring inputErrorMessage;
    std::function<bool(std::wstring_view)> inputValidator;
    std::function<std::wstring(std::wstring_view)> inputValidatorMessage;
    std::function<bool(std::wstring_view)> beforeClose;
    std::function<void(std::wstring_view)> onConfirm;
    std::function<void()> onCancel;
    std::function<void()> onClose;
};

// 反馈宿主：在应用根视图中调用一次，自动承接当前窗口的命令式 Message / Notification / MessageBox 队列
void FeedbackHost();

// ---- Message 命令式入口（返回消息 id，可用于 closeMessage 精准关闭） ----
uint64_t showMessage(const ToastOptions& options);
uint64_t toastInfo(std::wstring_view content, int duration = -1);
uint64_t toastSuccess(std::wstring_view content, int duration = -1);
uint64_t toastWarning(std::wstring_view content, int duration = -1);
uint64_t toastError(std::wstring_view content, int duration = -1);
void closeMessage(uint64_t id);
void closeAllMessages();

// ---- Notification 命令式入口 ----
uint64_t showNotification(const NotifyOptions& options);
uint64_t notifyInfo(std::wstring_view title, std::wstring_view content, int duration = 4500);
uint64_t notifySuccess(std::wstring_view title, std::wstring_view content, int duration = 4500);
uint64_t notifyWarning(std::wstring_view title, std::wstring_view content, int duration = 4500);
uint64_t notifyError(std::wstring_view title, std::wstring_view content, int duration = 4500);
void closeNotification(uint64_t id);
void closeAllNotifications();

// ---- MessageBox 命令式入口 ----
void showMessageBox(const MessageBoxOptions& options);
void showAlert(std::wstring_view title, std::wstring_view message,
               MessageBoxType type = MessageBoxType::Info,
               std::function<void()> onConfirm = {});
void showConfirm(std::wstring_view title, std::wstring_view message,
                 std::function<void()> onConfirm, std::function<void()> onCancel = {},
                 bool danger = false);
void showPrompt(std::wstring_view title, std::wstring_view message,
                std::wstring_view placeholder,
                std::function<void(std::wstring_view)> onConfirm,
                std::function<void()> onCancel = {},
                std::function<std::wstring(std::wstring_view)> validatorMessage = {});
void closeMessageBox();

}  // namespace el::ui
