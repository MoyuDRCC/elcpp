// 通知条：角落堆叠的带标题卡片与自动堆叠容器（element-plus Notification，17 §11 的扩展形态）。
#pragma once

#include "el/core/composer.h"
#include "el/core/tokens.h"

#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace el::ui {

enum class NotificationPosition : uint8_t { TopRight, TopLeft, BottomRight, BottomLeft };
enum class NotificationType : uint8_t { Info, Success, Warning, Error, Primary, None };

struct NotificationProps {
    std::wstring_view title;
    std::wstring_view content;
    NotificationType type = NotificationType::Info;
    int duration = -1;               // <0 取 message.duration；0 不自动关闭
    NotificationPosition position = NotificationPosition::TopRight;
    bool closable = true;
    bool showProgress = false;       // 底部进度条随剩余时间收缩（需 duration > 0）
    std::wstring_view iconName{};    // 非空时替代类型图标
    std::function<void()> onClose;
    float offset = 0.f;              // 单条使用时叠在角落留白上的纵向偏移
    // ---- 完善扩展 ----
    bool pauseOnHover = true;        // 指针悬停时暂停自动关闭计时与进度条，移出后按剩余时间继续
    std::function<void()> onClick;   // 点击通知卡片主体时触发（点关闭按钮不会触发它）
    std::wstring_view closeIconName{};  // 非空时覆盖关闭图标名
    uint64_t id = 0;                 // NotificationStack 内用于进出场过渡的稳定身份键
    std::wstring_view actionLabel{}; // 可选操作链接文案（如 "重载" / "查看"）
    std::function<void()> onAction;  // 点击操作链接回调
};

// 受控：open 落下时挂载；onClose 由调用方把 open 置回 false
void Notification(const NotificationProps& props, bool open);

// 受控通知队列：按角落自动垂直堆叠（无需手写 offset）、支持进场动效与 maxCount 限额（默认读 config().maxNotification）
struct NotificationStackProps {
    const std::vector<NotificationProps>* items = nullptr;
    NotificationPosition position = NotificationPosition::TopRight;
    float offset = 0.f;              // 整体距顶/底的额外偏移
    int maxCount = -1;               // <0 取 config().maxNotification；0 不限
};

void NotificationStack(const NotificationStackProps& props);

}  // namespace el::ui
