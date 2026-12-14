// 通知条：贴角摆放、自动堆叠队列、悬停可暂停倒计时与底部进度条（element-plus Notification）。
#include "el/widgets/notification.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "overlay_common.h"

namespace el::ui {
namespace {

constexpr float kProgressHeight = 3.f;

struct NotificationVisual : detail::SurfaceVisual {
    bool showProgress = false;
    bool paused = false;
    int durationMs = 0;
    double elapsedMs = 0.0;
    double resumedAtMs = 0.0;
    bool running = false;
    Color progressColor;
    Color progressTrack;
};

// 进度条：在卡片底边按剩余时间收缩；悬停暂停时冻结在当前位置，不再空转排帧
void drawNotificationProgress(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const NotificationVisual*>(raw);
    if (!v.showProgress || v.durationMs <= 0) return;
    const float inset = v.radius;
    const float width = std::max(0.f, v.bounds.w - inset * 2.f);
    if (width <= 0.f) return;

    const Rect track{ v.bounds.x + inset, v.bounds.bottom() - kProgressHeight, width, kProgressHeight };
    const double spent = v.elapsedMs + (v.running ? std::max(0.0, animationNowMs() - v.resumedAtMs) : 0.0);
    const float remain = std::clamp(1.f - static_cast<float>(spent / static_cast<double>(v.durationMs)), 0.f, 1.f);
    c.fillRoundRect(track, kProgressHeight * 0.5f, v.progressTrack);
    if (remain > 0.001f) {
        c.fillRoundRect(Rect{ track.x, track.y, track.w * remain, track.h }, kProgressHeight * 0.5f, v.progressColor);
        if (!v.paused && v.running) requestPaintFrame();
    }
}

struct NotificationTone {
    TokenId icon = Tk::kIconInfo;
    TokenId color = Tk::kColorPrimary;
    bool hasIcon = true;
};

NotificationTone notificationTone(NotificationType type) {
    switch (type) {
        case NotificationType::Success: return { Tk::kIconSuccess, Tk::kColorSuccess, true };
        case NotificationType::Warning: return { Tk::kIconWarning, Tk::kColorWarning, true };
        case NotificationType::Error:   return { Tk::kIconError, Tk::kColorDanger, true };
        case NotificationType::Primary: return { Tk::kIconInfo, Tk::kColorPrimary, true };
        case NotificationType::None:    return { kInvalidToken, Tk::kColorBorderBase, false };
        default:                        return { Tk::kIconInfo, Tk::kColorPrimary, true };
    }
}

// 卡片宽度：与气泡同一档，窄窗口里收进可视区
float notificationWidth(const Size& win) {
    const float m = Tok::number(Tk::kSpaceXl);
    return std::min(Tok::number(Tk::kPopoverMaxWidth), std::max(200.f, win.w - m * 2.f));
}

void emitNotificationCard(const NotificationProps& props, float width, bool right, const PresenceState& ps,
                          const detail::AutoCloseState* timerSnap, int duration, EventFn cardEvent) {
    const NotificationTone tone = notificationTone(props.type);
    const bool showIcon = tone.hasIcon || !props.iconName.empty();

    auto visual = std::make_shared<NotificationVisual>();
    visual->radius = Tok::number(Tk::kRadiusLg);
    visual->bg = detail::elevatedSurfaceColor();
    visual->border = props.type == NotificationType::None ? Tok::color(Tk::kColorBorderBase)
                                                          : Tok::color(tone.color).withAlpha(0.32f);
    visual->showProgress = props.showProgress && duration > 0 && timerSnap != nullptr;
    if (timerSnap != nullptr) {
        visual->paused = timerSnap->hovered;
        visual->durationMs = timerSnap->durationMs;
        visual->elapsedMs = timerSnap->elapsedMs;
        visual->resumedAtMs = timerSnap->resumedAtMs;
        visual->running = timerSnap->running;
    }
    visual->progressColor = Tok::color(tone.color).withAlpha(0.75f);
    visual->progressTrack = Tok::color(Tk::kColorBorderLight);

    Semantics cardSem;
    cardSem.role = Role::Alert;
    cardSem.label = props.title.empty() ? std::wstring(props.content) : std::wstring(props.title);
    cardSem.value = std::wstring(props.content);
    cardSem.live = true;

    EmitSpec card;
    card.kind = ComponentKind::Notification;
    card.layout = LayoutKind::Row;
    card.visual = visual;
    card.draw = detail::drawSurface;
    card.drawOver = drawNotificationProgress;
    card.semantics = &cardSem;
    card.onEvent = std::move(cardEvent);

    FontSpec titleFont = Tok::font(Tk::kFontBase);
    titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    titleFont.lineHeight = 0.f;

    Modifier cardMod = Modifier{}
                           .fixedWidth(width)
                           .padding(Tok::number(Tk::kMessagePadding) + 2.f, Tok::number(Tk::kSpaceSm) + 1.f)
                           .gapSize(Tok::number(Tk::kMessageGap))
                           .alignItems(Align::Start);
    if (props.onClick) cardMod.cursorShape(CursorShape::Hand);
    if (ps.opacity < 0.999f || std::fabs(ps.progress - 1.f) > 0.001f) {
        const float slideX = (right ? 26.f : -26.f) * (1.f - ps.progress);
        cardMod.opacity(ps.opacity).translate(slideX, 0.f);
    }

    const std::function<void()> onClose = props.onClose;
    Emit(card, std::move(cardMod), [&] {
        if (showIcon) {
            Icon(IconProps{ .icon = tone.icon != kInvalidToken ? tone.icon : Tk::kIconInfo,
                            .size = Tok::number(Tk::kIconMd),
                            .color = tone.color,
                            .name = props.iconName });
        }
        Column(Modifier{}.growWeight(1.f).gapSize(Tok::number(Tk::kSpaceXs)), [&] {
            if (!props.title.empty()) {
                Text(TextProps{ props.title, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, true, Align::Start,
                                &titleFont });
            }
            if (!props.content.empty()) {
                Text(TextProps{ props.content, Tk::kFontBase, Tk::kColorTextRegular, 0, false, true, Align::Start });
            }
            if (!props.actionLabel.empty() && props.onAction && !ps.exiting) {
                Row(Modifier{}.padding(Edges{ 0.f, 2.f, 0.f, 0.f }), [&] {
                    Button(ButtonProps{ .label = props.actionLabel,
                                        .type = ButtonType::Primary,
                                        .size = ControlSize::Sm,
                                        .onClick = props.onAction,
                                        .link = true });
                });
            }
        });
        if (props.closable && onClose && !ps.exiting) {
            detail::closeIcon(onClose, Tk::kIconClose, props.closeIconName);
        }
    });
}

EventFn makeNotificationEventHandler(State<detail::AutoCloseState> timerState, bool pauseOnHover,
                                     std::function<void()> onClose, std::function<void()> onClick) {
    if (!pauseOnHover && !onClick) return {};
    return [timerState, pauseOnHover, onClose = std::move(onClose), onClick = std::move(onClick)](Event& e) -> bool {
        if (pauseOnHover) {
            if (e.type == EventType::PointerEnter) {
                detail::pauseAutoClose(timerState);
            } else if (e.type == EventType::PointerLeave) {
                detail::resumeAutoClose(timerState, onClose);
            }
        }
        if (onClick) {
            if (e.type == EventType::PointerDown && e.button == 0) {
                e.stop();
                return true;
            }
            if (e.type == EventType::PointerUp && e.button == 0) {
                if (e.insideBounds()) onClick();
                e.stop();
                return true;
            }
        }
        return false;
    };
}

}  // namespace

void Notification(const NotificationProps& props, bool open) {
    // 倒计时状态与存在态各占一个固定槽位：open 开关不改变后续组件的槽位顺序（12 §1）
    auto timerState = UseState<detail::AutoCloseState>(detail::AutoCloseState{});
    const int duration = props.duration >= 0 ? props.duration : static_cast<int>(Tok::number(Tk::kMessageDuration));
    const uint64_t identity = detail::hashAutoCloseIdentity(static_cast<int>(props.type), duration, props.title,
                                                            props.content);
    const std::function<void()> onClose = props.onClose;
    detail::syncAutoClose(timerState, open, duration, identity, onClose);

    PresenceSpec pspec;
    pspec.enterMs = 230;
    pspec.exitMs = 150;
    pspec.useSpringEnter = true;
    pspec.enterSpring = SpringSpec::gentle();
    const PresenceState ps = UsePresence(open, pspec);
    if (!ps.mounted) return;

    const Size win = currentWindow()->size();
    const float m = Tok::number(Tk::kSpaceXl);   // 角落留白
    const float width = notificationWidth(win);

    // 壳层整窗、不参与命中：卡片贴角靠 Stack 的对齐 + 内边距，纵向偏移由调用方的 offset 叠加
    const bool right = props.position == NotificationPosition::TopRight ||
                       props.position == NotificationPosition::BottomRight;
    const bool bottom = props.position == NotificationPosition::BottomRight ||
                        props.position == NotificationPosition::BottomLeft;

    EmitSpec root;
    root.kind = ComponentKind::Notification;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZMessage));
    os.placement = Placement::Center;
    os.modal = false;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    if (!ps.exiting) os.onDismiss = onClose;   // Esc 关闭（与 Message 一致）

    const detail::AutoCloseState snap = timerState.peek();
    EventFn cardEvent = ps.exiting ? EventFn{}
                                   : makeNotificationEventHandler(timerState, props.pauseOnHover, onClose,
                                                                  props.onClick);

    EmitOverlay(os, root,
                Modifier{}
                    .fixedWidth(win.w)
                    .fixedHeight(win.h)
                    .alignItems(right ? Align::End : Align::Start)
                    .justifyContent(bottom ? Justify::End : Justify::Start)
                    .padding(Edges{ right ? 0.f : m, bottom ? 0.f : m + props.offset,
                                    right ? m : 0.f, bottom ? m + props.offset : 0.f }),
                [&] { emitNotificationCard(props, width, right, ps, &snap, duration, std::move(cardEvent)); });
}

void NotificationStack(const NotificationStackProps& props) {
    // 缓存已挂载条目快照：外部队列移除通知时保留退场动效，待 !ps.mounted 再回收
    struct StackEntry {
        uint64_t key = 0;
        std::wstring title;
        std::wstring content;
        std::wstring iconName;
        std::wstring closeIconName;
        std::wstring actionLabel;
        NotificationType type = NotificationType::Info;
        int duration = -1;
        bool closable = true;
        bool showProgress = false;
        bool pauseOnHover = true;
        std::function<void()> onClose;
        std::function<void()> onClick;
        std::function<void()> onAction;
        bool active = true;
    };
    auto cachedState = UseState<std::vector<StackEntry>>({});
    auto& cached = cachedState.mutate();

    const std::vector<NotificationProps>* items = props.items;
    const int limit = props.maxCount >= 0 ? props.maxCount : config().maxNotification;
    std::vector<uint64_t> activeKeys;
    if (items != nullptr && !items->empty()) {
        const size_t total = items->size();
        const size_t start = (limit > 0 && total > static_cast<size_t>(limit)) ? (total - static_cast<size_t>(limit)) : 0;
        std::unordered_map<uint64_t, int> fallbackSeq;
        for (size_t i = start; i < total; ++i) {
            const NotificationProps& item = (*items)[i];
            uint64_t key = item.id;
            if (key == 0) {
                const uint64_t base = detail::hashAutoCloseIdentity(
                    static_cast<int>(item.type), 0, item.title, item.content);
                const int dup = fallbackSeq[base]++;
                key = dup == 0 ? base
                               : detail::hashAutoCloseIdentity(static_cast<int>(item.type), dup,
                                                               item.title, item.content);
            }
            activeKeys.push_back(key);
            auto it = std::find_if(cached.begin(), cached.end(), [key](const StackEntry& e) { return e.key == key; });
            if (it == cached.end()) {
                cached.push_back(StackEntry{ .key = key });
                it = cached.end() - 1;
            }
            it->title = std::wstring(item.title);
            it->content = std::wstring(item.content);
            it->iconName = std::wstring(item.iconName);
            it->closeIconName = std::wstring(item.closeIconName);
            it->actionLabel = std::wstring(item.actionLabel);
            it->type = item.type;
            it->duration = item.duration;
            it->closable = item.closable;
            it->showProgress = item.showProgress;
            it->pauseOnHover = item.pauseOnHover;
            it->onClose = item.onClose;
            it->onClick = item.onClick;
            it->onAction = item.onAction;
            it->active = true;
        }
    }
    for (auto& entry : cached) {
        if (std::find(activeKeys.begin(), activeKeys.end(), entry.key) == activeKeys.end()) {
            entry.active = false;
        }
    }
    if (cached.empty()) return;

    const Size win = currentWindow()->size();
    const float m = Tok::number(Tk::kSpaceXl);
    const float width = notificationWidth(win);
    const bool right = props.position == NotificationPosition::TopRight ||
                       props.position == NotificationPosition::BottomRight;
    const bool bottom = props.position == NotificationPosition::BottomRight ||
                        props.position == NotificationPosition::BottomLeft;

    EmitSpec root;
    root.kind = ComponentKind::Notification;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZMessage));
    os.placement = Placement::Center;
    os.modal = false;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    for (auto rit = cached.rbegin(); rit != cached.rend(); ++rit) {
        if (rit->active && rit->onClose) {
            os.onDismiss = rit->onClose;
            break;
        }
    }

    std::vector<uint64_t> finishedKeys;
    EmitOverlay(os, root,
                Modifier{}
                    .fixedWidth(win.w)
                    .fixedHeight(win.h)
                    .alignItems(right ? Align::End : Align::Start)
                    .justifyContent(bottom ? Justify::End : Justify::Start)
                    .padding(Edges{ right ? 0.f : m, bottom ? 0.f : m + props.offset,
                                    right ? m : 0.f, bottom ? m + props.offset : 0.f }),
                [&] {
                    Column(Modifier{}
                               .gapSize(Tok::number(Tk::kSpaceSm) + 2.f)
                               .alignItems(right ? Align::End : Align::Start),
                           [&] {
                               for (const StackEntry& entry : cached) {
                                   Key(entry.key, [&] {
                                       auto timerState = UseState<detail::AutoCloseState>(detail::AutoCloseState{});
                                       const int dur = entry.duration >= 0
                                                           ? entry.duration
                                                           : static_cast<int>(Tok::number(Tk::kMessageDuration));
                                       const uint64_t idHash = detail::hashAutoCloseIdentity(
                                           static_cast<int>(entry.type), dur, entry.title, entry.content);
                                       detail::syncAutoClose(timerState, entry.active, dur, idHash, entry.onClose);

                                       PresenceSpec pspec;
                                       pspec.enterMs = 220;
                                       pspec.exitMs = 150;
                                       pspec.useSpringEnter = true;
                                       pspec.enterSpring = SpringSpec::gentle();
                                       const PresenceState ps = UsePresence(entry.active, pspec);
                                       if (!ps.mounted) {
                                           finishedKeys.push_back(entry.key);
                                           return;
                                       }
                                       NotificationProps viewProps;
                                       viewProps.title = entry.title;
                                       viewProps.content = entry.content;
                                       viewProps.type = entry.type;
                                       viewProps.duration = entry.duration;
                                       viewProps.position = props.position;
                                       viewProps.closable = entry.closable;
                                       viewProps.showProgress = entry.showProgress;
                                       viewProps.iconName = entry.iconName;
                                       viewProps.closeIconName = entry.closeIconName;
                                       viewProps.actionLabel = entry.actionLabel;
                                       viewProps.onClose = entry.onClose;
                                       viewProps.onClick = entry.onClick;
                                       viewProps.onAction = entry.onAction;
                                       viewProps.pauseOnHover = entry.pauseOnHover;
                                       viewProps.id = entry.key;

                                       const detail::AutoCloseState snap = timerState.peek();
                                       EventFn ev = ps.exiting ? EventFn{}
                                                               : makeNotificationEventHandler(timerState, entry.pauseOnHover,
                                                                                              entry.onClose, entry.onClick);
                                       emitNotificationCard(viewProps, width, right, ps, &snap, dur, std::move(ev));
                                   });
                               }
                           });
                });
    for (uint64_t k : finishedKeys) {
        std::erase_if(cached, [k](const StackEntry& e) { return e.key == k && !e.active; });
    }
}

}  // namespace el::ui
