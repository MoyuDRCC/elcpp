// 命令式反馈服务实现：按窗口隔离队列，配合 FeedbackHost 渲染并支持自动堆叠、分组计数与批量清理。
#include "el/widgets/feedback_service.h"

#include "el/core/locale.h"

#include <algorithm>
#include <array>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace el::ui {
namespace {

struct ToastEntry {
    uint64_t id = 0;
    ToastOptions opt;
    std::wstring effectiveGroupKey;
};

struct NotifyEntry {
    uint64_t id = 0;
    NotifyOptions opt;
};

struct FeedbackStore {
    uint64_t nextId = 1;
    uint64_t revision = 0;
    std::vector<ToastEntry> toasts;
    std::vector<NotifyEntry> notifications;
    bool boxOpen = false;
    uint64_t boxSeq = 0;
    MessageBoxOptions boxOpt;
    std::wstring boxInput;
    State<uint64_t> hostRev{};   // 指向当前窗口 FeedbackHost 的版本号槽，用于精准触发重组

    void notifyChanged() {
        ++revision;
        if (hostRev.valid()) {
            hostRev.set(revision);
        } else {
            requestCompose();
        }
    }
};

std::unordered_map<int, std::shared_ptr<FeedbackStore>>& storeRegistry() {
    static std::unordered_map<int, std::shared_ptr<FeedbackStore>> reg;
    return reg;
}

int currentWindowKey() {
    Window* w = currentWindow();
    return w ? w->id() : 0;
}

std::shared_ptr<FeedbackStore> currentStore() {
    auto& reg = storeRegistry();
    const int key = currentWindowKey();
    auto it = reg.find(key);
    if (it != reg.end()) return it->second;
    auto st = std::make_shared<FeedbackStore>();
    reg.emplace(key, st);
    return st;
}

void removeToastById(const std::shared_ptr<FeedbackStore>& store, uint64_t id, bool invokeOnClose) {
    if (!store) return;
    auto it = std::find_if(store->toasts.begin(), store->toasts.end(),
                           [id](const ToastEntry& e) { return e.id == id; });
    if (it == store->toasts.end()) return;

    std::vector<std::function<void()>> callbacks;
    if (!it->effectiveGroupKey.empty()) {
        // 分组合并项关闭时，整组同键条目一并清理并依次通知 onClose
        const std::wstring gk = it->effectiveGroupKey;
        for (auto cur = store->toasts.begin(); cur != store->toasts.end();) {
            if (cur->effectiveGroupKey == gk) {
                if (invokeOnClose && cur->opt.onClose) callbacks.push_back(cur->opt.onClose);
                cur = store->toasts.erase(cur);
            } else {
                ++cur;
            }
        }
    } else {
        if (invokeOnClose && it->opt.onClose) callbacks.push_back(it->opt.onClose);
        store->toasts.erase(it);
    }
    store->notifyChanged();
    for (auto& cb : callbacks) cb();
}

void removeNotifyById(const std::shared_ptr<FeedbackStore>& store, uint64_t id, bool invokeOnClose) {
    if (!store) return;
    auto it = std::find_if(store->notifications.begin(), store->notifications.end(),
                           [id](const NotifyEntry& e) { return e.id == id; });
    if (it == store->notifications.end()) return;
    std::function<void()> cb = invokeOnClose ? it->opt.onClose : std::function<void()>{};
    store->notifications.erase(it);
    store->notifyChanged();
    if (cb) cb();
}

}  // namespace

void FeedbackHost() {
    auto store = currentStore();
    auto revState = UseState<uint64_t>(0);
    store->hostRev = revState;
    (void)revState.get();

    const int wid = currentWindowKey();
    if (wid != 0) {
        auto& reg = storeRegistry();
        auto zeroIt = reg.find(0);
        if (zeroIt != reg.end() && zeroIt->second && zeroIt->second != store) {
            auto& z = *zeroIt->second;
            if (!z.toasts.empty()) {
                store->toasts.insert(store->toasts.end(), std::make_move_iterator(z.toasts.begin()),
                                     std::make_move_iterator(z.toasts.end()));
                z.toasts.clear();
            }
            if (!z.notifications.empty()) {
                store->notifications.insert(store->notifications.end(),
                                            std::make_move_iterator(z.notifications.begin()),
                                            std::make_move_iterator(z.notifications.end()));
                z.notifications.clear();
            }
            if (z.boxOpen && !store->boxOpen) {
                ++store->boxSeq;
                store->boxOpt = std::move(z.boxOpt);
                store->boxInput = std::move(z.boxInput);
                store->boxOpen = true;
                z.boxOpen = false;
            }
        }
        UseEffectCleanup(0, [wid] {
            return [wid] { storeRegistry().erase(wid); };
        });
    }

    // 1. 按 6 个方位分别发射 MessageStack（每方位独立 Key，避免某方位清空引起邻位状态槽串号）
    static constexpr std::array<MessagePosition, 6> kMsgPositions = {
        MessagePosition::Top,    MessagePosition::TopRight,    MessagePosition::TopLeft,
        MessagePosition::Bottom, MessagePosition::BottomRight, MessagePosition::BottomLeft,
    };
    for (MessagePosition pos : kMsgPositions) {
        std::vector<MessageProps> batch;
        float baseOffset = 0.f;
        for (const ToastEntry& entry : store->toasts) {
            if (entry.opt.position != pos) continue;
            if (batch.empty()) baseOffset = entry.opt.offset;
            const uint64_t id = entry.id;
            MessageProps mp;
            mp.type = static_cast<int>(entry.opt.type);
            mp.messageType = entry.opt.type;
            mp.content = entry.opt.content;
            mp.duration = entry.opt.duration;
            mp.closable = entry.opt.closable;
            mp.position = pos;
            mp.plain = entry.opt.plain;
            mp.iconName = entry.opt.iconName;
            mp.closeIconName = entry.opt.closeIconName;
            mp.offset = entry.opt.offset;
            mp.groupKey = entry.effectiveGroupKey;
            mp.pauseOnHover = entry.opt.pauseOnHover;
            mp.id = id;
            mp.onClose = [store, id] { removeToastById(store, id, true); };
            batch.push_back(std::move(mp));
        }
        if (!batch.empty()) {
            Key(1000ull + static_cast<uint64_t>(pos), [&] {
                MessageStack(MessageStackProps{
                    .items = &batch,
                    .position = pos,
                    .offset = baseOffset,
                    .maxCount = -1,
                    .autoClose = true,
                });
            });
        }
    }

    // 2. 按 4 个角落分别发射 NotificationStack（每角落独立 Key，隔离槽组与倒计时）
    static constexpr std::array<NotificationPosition, 4> kNotifyPositions = {
        NotificationPosition::TopRight,
        NotificationPosition::TopLeft,
        NotificationPosition::BottomRight,
        NotificationPosition::BottomLeft,
    };
    for (NotificationPosition pos : kNotifyPositions) {
        std::vector<NotificationProps> batch;
        float baseOffset = 0.f;
        for (const NotifyEntry& entry : store->notifications) {
            if (entry.opt.position != pos) continue;
            if (batch.empty()) baseOffset = entry.opt.offset;
            const uint64_t id = entry.id;
            NotificationProps np;
            np.title = entry.opt.title;
            np.content = entry.opt.content;
            np.type = entry.opt.type;
            np.duration = entry.opt.duration;
            np.position = pos;
            np.closable = entry.opt.closable;
            np.showProgress = entry.opt.showProgress;
            np.pauseOnHover = entry.opt.pauseOnHover;
            np.iconName = entry.opt.iconName;
            np.closeIconName = entry.opt.closeIconName;
            np.offset = entry.opt.offset;
            np.id = id;
            np.onClick = entry.opt.onClick;
            np.onClose = [store, id] { removeNotifyById(store, id, true); };
            batch.push_back(std::move(np));
        }
        if (!batch.empty()) {
            Key(2000ull + static_cast<uint64_t>(pos), [&] {
                NotificationStack(NotificationStackProps{
                    .items = &batch,
                    .position = pos,
                    .offset = baseOffset,
                    .maxCount = -1,
                });
            });
        }
    }

    // 3. 命令式 MessageBox（按 boxSeq 隔离各轮弹框状态；关闭同轮次 boxOpen=false 保留平滑退场）
    const MessageBoxOptions& bo = store->boxOpt;
    MessageBoxProps mbp;
    mbp.title = bo.title;
    mbp.message = bo.message;
    mbp.kind = bo.kind;
    mbp.type = bo.type;
    mbp.confirmText = bo.confirmText;
    mbp.cancelText = bo.cancelText;
    mbp.danger = bo.danger;
    mbp.showClose = bo.showClose;
    mbp.closeOnClickModal = bo.closeOnClickModal;
    mbp.closeOnPressEscape = bo.closeOnPressEscape;
    mbp.inputValue = store->boxInput;
    mbp.inputPlaceholder = bo.inputPlaceholder;
    mbp.onInputChange = [store](std::wstring next) {
        store->boxInput = std::move(next);
        store->notifyChanged();
    };
    const uint64_t seq = store->boxSeq;
    const auto userConfirm = bo.onConfirm;
    mbp.onConfirm = [store, seq, userConfirm](std::wstring_view val) {
        if (store->boxSeq != seq || !store->boxOpen) return;
        const std::wstring copy(val);
        store->boxOpen = false;
        store->notifyChanged();
        if (userConfirm) userConfirm(copy);
    };
    if (bo.onCancel || bo.kind != MessageBoxKind::Alert) {
        const auto userCancel = bo.onCancel;
        mbp.onCancel = [store, seq, userCancel] {
            if (store->boxSeq != seq || !store->boxOpen) return;
            store->boxOpen = false;
            store->notifyChanged();
            if (userCancel) userCancel();
        };
    }
    if (bo.onClose) {
        const auto userClose = bo.onClose;
        mbp.onClose = [store, seq, userClose] {
            if (store->boxSeq != seq || !store->boxOpen) return;
            store->boxOpen = false;
            store->notifyChanged();
            userClose();
        };
    }
    mbp.inputValidator = bo.inputValidator;
    mbp.inputValidatorMessage = bo.inputValidatorMessage;
    mbp.inputErrorMessage = bo.inputErrorMessage;
    mbp.distinguishCancelAndClose = bo.distinguishCancelAndClose;
    mbp.inputType = bo.inputType;
    mbp.inputPattern = bo.inputPattern;
    mbp.showInput = bo.showInput;
    mbp.draggable = bo.draggable;
    mbp.overflow = bo.overflow;
    mbp.center = bo.center;
    mbp.confirmButtonType = bo.confirmButtonType;
    mbp.cancelButtonType = bo.cancelButtonType;
    mbp.buttonSize = bo.buttonSize;
    mbp.beforeClose = bo.beforeClose;
    mbp.closeIconName = bo.closeIconName;
    mbp.iconName = bo.iconName;
    mbp.hideIcon = bo.hideIcon;

    Key(3000ull + (seq > 0 ? seq : 1ull), [&] { MessageBox(mbp, store->boxOpen); });
}

uint64_t showMessage(const ToastOptions& options) {
    auto store = currentStore();
    ToastEntry entry;
    entry.id = store->nextId++;
    entry.opt = options;
    if (options.grouping) {
        if (!options.groupKey.empty()) {
            entry.effectiveGroupKey = options.groupKey;
        } else {
            entry.effectiveGroupKey = std::to_wstring(static_cast<int>(options.type)) + L":" + options.content;
        }
    } else if (!options.groupKey.empty()) {
        entry.effectiveGroupKey = options.groupKey;
    }
    store->toasts.push_back(std::move(entry));
    const uint64_t id = store->toasts.back().id;
    store->notifyChanged();
    return id;
}

uint64_t toastInfo(std::wstring_view content, int duration) {
    return showMessage(ToastOptions{ .content = std::wstring(content), .type = MessageType::Info,
                                     .duration = duration });
}

uint64_t toastSuccess(std::wstring_view content, int duration) {
    return showMessage(ToastOptions{ .content = std::wstring(content), .type = MessageType::Success,
                                     .duration = duration });
}

uint64_t toastWarning(std::wstring_view content, int duration) {
    return showMessage(ToastOptions{ .content = std::wstring(content), .type = MessageType::Warning,
                                     .duration = duration });
}

uint64_t toastError(std::wstring_view content, int duration) {
    return showMessage(ToastOptions{ .content = std::wstring(content), .type = MessageType::Error,
                                     .duration = duration });
}

void closeMessage(uint64_t id) {
    removeToastById(currentStore(), id, false);
}

void closeAllMessages() {
    auto store = currentStore();
    if (store->toasts.empty()) return;
    store->toasts.clear();
    store->notifyChanged();
}

uint64_t showNotification(const NotifyOptions& options) {
    auto store = currentStore();
    NotifyEntry entry;
    entry.id = store->nextId++;
    entry.opt = options;
    store->notifications.push_back(std::move(entry));
    const uint64_t id = store->notifications.back().id;
    store->notifyChanged();
    return id;
}

uint64_t notifyInfo(std::wstring_view title, std::wstring_view content, int duration) {
    return showNotification(NotifyOptions{ .title = std::wstring(title), .content = std::wstring(content),
                                           .type = NotificationType::Info, .duration = duration });
}

uint64_t notifySuccess(std::wstring_view title, std::wstring_view content, int duration) {
    return showNotification(NotifyOptions{ .title = std::wstring(title), .content = std::wstring(content),
                                           .type = NotificationType::Success, .duration = duration });
}

uint64_t notifyWarning(std::wstring_view title, std::wstring_view content, int duration) {
    return showNotification(NotifyOptions{ .title = std::wstring(title), .content = std::wstring(content),
                                           .type = NotificationType::Warning, .duration = duration });
}

uint64_t notifyError(std::wstring_view title, std::wstring_view content, int duration) {
    return showNotification(NotifyOptions{ .title = std::wstring(title), .content = std::wstring(content),
                                           .type = NotificationType::Error, .duration = duration });
}

void closeNotification(uint64_t id) {
    removeNotifyById(currentStore(), id, false);
}

void closeAllNotifications() {
    auto store = currentStore();
    if (store->notifications.empty()) return;
    store->notifications.clear();
    store->notifyChanged();
}

void showMessageBox(const MessageBoxOptions& options) {
    auto store = currentStore();
    ++store->boxSeq;
    store->boxOpt = options;
    store->boxInput = options.inputValue;
    store->boxOpen = true;
    store->notifyChanged();
}

void showAlert(std::wstring_view title, std::wstring_view message, MessageBoxType type,
               std::function<void()> onConfirm) {
    MessageBoxOptions opt;
    opt.title = std::wstring(title);
    opt.message = std::wstring(message);
    opt.kind = MessageBoxKind::Alert;
    opt.type = type;
    if (onConfirm) {
        opt.onConfirm = [cb = std::move(onConfirm)](std::wstring_view) { cb(); };
    }
    showMessageBox(opt);
}

void showConfirm(std::wstring_view title, std::wstring_view message,
                 std::function<void()> onConfirm, std::function<void()> onCancel, bool danger) {
    MessageBoxOptions opt;
    opt.title = std::wstring(title);
    opt.message = std::wstring(message);
    opt.kind = MessageBoxKind::Confirm;
    opt.type = danger ? MessageBoxType::Error : MessageBoxType::Warning;
    opt.danger = danger;
    if (onConfirm) {
        opt.onConfirm = [cb = std::move(onConfirm)](std::wstring_view) { cb(); };
    }
    opt.onCancel = std::move(onCancel);
    showMessageBox(opt);
}

void showPrompt(std::wstring_view title, std::wstring_view message, std::wstring_view placeholder,
                std::function<void(std::wstring_view)> onConfirm, std::function<void()> onCancel,
                std::function<std::wstring(std::wstring_view)> validatorMessage) {
    MessageBoxOptions opt;
    opt.title = std::wstring(title);
    opt.message = std::wstring(message);
    opt.kind = MessageBoxKind::Prompt;
    opt.type = MessageBoxType::Info;
    opt.inputPlaceholder = std::wstring(placeholder);
    opt.onConfirm = std::move(onConfirm);
    opt.onCancel = std::move(onCancel);
    opt.inputValidatorMessage = std::move(validatorMessage);
    showMessageBox(opt);
}

void closeMessageBox() {
    auto store = currentStore();
    if (!store->boxOpen) return;
    store->boxOpen = false;
    store->notifyChanged();
}

}  // namespace el::ui
