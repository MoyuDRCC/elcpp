// 顶部/角落轻提示与消息框：单条 Message、受控 MessageStack 与 MessageBox（17 §11、§17）。
#include "el/widgets/overlay.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/input.h"
#include "el/widgets/interaction.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "overlay_common.h"

namespace el::ui {
namespace {

// ---------------- 消息 ----------------
struct MessageTone {
    TokenId icon = Tk::kIconInfo;
    TokenId color = Tk::kColorPrimary;
};

int resolveMessageType(const MessageProps& p) {
    if (p.messageType != MessageType::Auto) return static_cast<int>(p.messageType);
    return p.type;
}

MessageTone messageTone(int type) {
    switch (type) {
        case 1: return { Tk::kIconSuccess, Tk::kColorSuccess };
        case 2: return { Tk::kIconWarning, Tk::kColorWarning };
        case 3: return { Tk::kIconError, Tk::kColorDanger };
        case 4: return { Tk::kIconInfo, Tk::kColorPrimary };
        default: return { Tk::kIconInfo, Tk::kColorPrimary };
    }
}

bool isMessageBottom(MessagePosition pos) {
    return pos == MessagePosition::Bottom || pos == MessagePosition::BottomLeft || pos == MessagePosition::BottomRight;
}

Align messageHorizontalAlign(MessagePosition pos) {
    switch (pos) {
        case MessagePosition::TopLeft:
        case MessagePosition::BottomLeft:  return Align::Start;
        case MessagePosition::TopRight:
        case MessagePosition::BottomRight: return Align::End;
        default:                           return Align::Center;
    }
}

// 消息壳：整窗 Stack 按 6 方位贴边/居中摆放
void emitMessageShell(MessagePosition position, float offset, std::function<void()> onDismiss,
                      const Slot& content) {
    const Size win = currentWindow()->size();
    const float edgeY = Tok::number(Tk::kSpaceXl) + 28.f;
    const float edgeX = Tok::number(Tk::kSpaceXl);
    const bool bottom = isMessageBottom(position);
    const Align align = messageHorizontalAlign(position);

    EmitSpec root;
    root.kind = ComponentKind::Message;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;   // 壳层不吃指针：卡片之间的空隙照常落到下层

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZMessage));
    os.placement = Placement::Center;
    os.modal = false;
    os.margin = 0.f;
    os.onDismiss = std::move(onDismiss);   // Esc 关闭（17 §11）

    const Edges pad{
        align == Align::Start ? edgeX : 0.f,
        bottom ? 0.f : edgeY + offset,
        align == Align::End ? edgeX : 0.f,
        bottom ? edgeY + offset : 0.f,
    };

    EmitOverlay(os, root,
                Modifier{}
                    .fixedWidth(win.w)
                    .fixedHeight(win.h)
                    .justifyContent(bottom ? Justify::End : Justify::Start)
                    .alignItems(align)
                    .padding(pad),
                content);
}

// 合并计数徽章（替代纯文本 "×N"，与 Element Plus ElMessage grouping 徽章对齐）
struct CountBadgeVisual : VisualBase {
    std::wstring label;
    FontSpec font;
    Color bg;
    Color fg;
};

Size measureCountBadge(const void* raw, const Constraints&) {
    const auto& v = *static_cast<const CountBadgeVisual*>(raw);
    const Size s = measureText(v.label, v.font, kInfinity, false);
    return { std::max(18.f, s.w + 10.f), 18.f };
}

void drawCountBadge(const void* raw, Canvas& c) {
    const auto& v = *static_cast<const CountBadgeVisual*>(raw);
    c.fillRoundRect(v.bounds, v.bounds.h * 0.5f, v.bg);
    paintText(c, v.label, v.font, v.bounds, v.fg, Align::Center, false, false);
}

void emitCountBadge(int count, TokenId colorTok) {
    auto bv = std::make_shared<CountBadgeVisual>();
    bv->label = count > 99 ? L"99+" : std::to_wstring(count);
    bv->font = Tok::font(Tk::kFontBase);
    bv->font.size = 11.f;
    bv->font.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
    bv->font.lineHeight = 0.f;
    bv->font.tabularNums = true;
    bv->bg = Tok::color(colorTok);
    bv->fg = Tok::color(Tk::kColorTextOnPrimary);

    EmitSpec bs;
    bs.kind = ComponentKind::Message;
    bs.visual = bv;
    bs.measure = measureCountBadge;
    bs.draw = drawCountBadge;
    bs.hitTestable = false;
    Emit(bs);
}

// 单条消息：类型图标 + 正文 + 合并计数徽章 + 可选关闭；支持悬停暂停与进出场动效
void emitMessageCard(const MessageProps& item, int count, float progress = 1.f, bool fromBottom = false,
                     EventFn onEvent = {}, bool inert = false) {
    const int resolvedType = resolveMessageType(item);
    const MessageTone tone = messageTone(resolvedType);
    auto surf = std::make_shared<detail::SurfaceVisual>();
    surf->radius = Tok::number(Tk::kRadiusLg);
    surf->bg = item.plain ? Tok::color(Tk::kColorBgCard) : detail::elevatedSurfaceColor();
    surf->border = item.plain ? Tok::color(Tk::kColorBorderBase) : Tok::color(tone.color).withAlpha(0.32f);

    EmitSpec spec;
    spec.kind = ComponentKind::Message;
    spec.layout = LayoutKind::Row;
    spec.visual = surf;
    spec.draw = detail::drawSurface;
    spec.inert = inert;
    spec.onEvent = std::move(onEvent);

    std::wstring semText(item.content);
    if (count > 1) {
        semText += L" (";
        semText += std::to_wstring(count);
        semText += L")";
    }

    Semantics msgSem;
    msgSem.role = (resolvedType == 2 || resolvedType == 3) ? Role::Alert : Role::Status;
    msgSem.label = std::move(semText);
    msgSem.live = true;
    spec.semantics = &msgSem;

    FontSpec font = Tok::font(Tk::kFontBase);
    font.weight = static_cast<int>(Tok::number(Tk::kFontWeightMedium));
    font.lineHeight = 0.f;

    Modifier cardMod = Modifier{}
                           .padding(Tok::number(Tk::kMessagePadding) + 2.f, Tok::number(Tk::kSpaceSm) + 1.f)
                           .gapSize(Tok::number(Tk::kMessageGap))
                           .alignItems(Align::Center);
    detail::applyOverlayMotion(cardMod, progress, fromBottom ? 10.f : -10.f, 0.96f);

    Emit(spec, std::move(cardMod), [&] {
        Icon(IconProps{ .icon = tone.icon, .size = 15.f, .color = tone.color, .name = item.iconName });
        Text(TextProps{ item.content, Tk::kFontBase, item.plain ? tone.color : Tk::kColorTextPrimary, 1, true, true,
                        Align::Start, &font });
        if (count > 1) emitCountBadge(count, tone.color);
        if (item.closable && !inert && item.onClose) {
            detail::closeIcon(item.onClose, Tk::kIconClose, item.closeIconName);
        }
    });
}

// ---------------- MessageBox ----------------
struct MessageBoxDrag {
    bool active = false;
    Point start;
    Point origin;
};

constexpr float kMsgBoxOverflowKeep = 48.f;

Point clampMessageBoxOffset(Point offset, const Size& win, const Size& boxSize, bool overflow) {
    if (boxSize.w <= 0.f || boxSize.h <= 0.f) return offset;
    const float x0 = (win.w - boxSize.w) * 0.5f;
    const float y0 = (win.h - boxSize.h) * 0.5f;
    float minX = -std::max(0.f, x0);
    float maxX = std::max(0.f, win.w - boxSize.w - x0);
    float minY = -std::max(0.f, y0);
    float maxY = std::max(0.f, win.h - boxSize.h - y0);
    if (overflow) {
        const float keepX = std::min(kMsgBoxOverflowKeep, boxSize.w * 0.5f);
        const float keepY = std::min(kMsgBoxOverflowKeep, boxSize.h * 0.5f);
        minX = keepX - boxSize.w - x0;
        maxX = win.w - keepX - x0;
        maxY = win.h - keepY - y0;
    }
    if (maxX < minX) maxX = minX;
    if (maxY < minY) maxY = minY;
    return Point{ std::clamp(offset.x, minX, maxX), std::clamp(offset.y, minY, maxY) };
}

}  // namespace

void Message(const MessageProps& props, bool open) {
    // 倒计时与存在态无条件占位，避免 open 开关切换引起后续组件槽位偏移（12 §1）
    auto timerState = UseState<detail::AutoCloseState>(detail::AutoCloseState{});
    const int duration = props.duration >= 0 ? props.duration : static_cast<int>(Tok::number(Tk::kMessageDuration));
    const int resolvedType = resolveMessageType(props);
    const uint64_t identity = detail::hashAutoCloseIdentity(resolvedType, duration, props.content);
    const std::function<void()> onClose = props.onClose;
    detail::syncAutoClose(timerState, open, duration, identity, onClose);

    PresenceSpec pspec;
    pspec.enterMs = static_cast<int>(Tok::number(Tk::kMotionBase));
    pspec.exitMs = static_cast<int>(Tok::number(Tk::kMotionFast));
    pspec.useSpringEnter = true;
    pspec.enterSpring = SpringSpec::stiff();
    const PresenceState ps = UsePresence(open, pspec);
    if (!ps.mounted) return;

    EventFn hoverPause;
    if (props.pauseOnHover && !ps.exiting && duration > 0 && onClose) {
        hoverPause = [timerState, onClose](Event& e) -> bool {
            if (e.type == EventType::PointerEnter) detail::pauseAutoClose(timerState);
            else if (e.type == EventType::PointerLeave) detail::resumeAutoClose(timerState, onClose);
            return false;
        };
    }

    const bool fromBottom = isMessageBottom(props.position);
    emitMessageShell(props.position, props.offset, ps.exiting ? std::function<void()>{} : onClose,
                     [&] { emitMessageCard(props, 1, ps.opacity, fromBottom, std::move(hoverPause), ps.exiting); });
}

void MessageStack(const MessageStackProps& props) {
    const std::vector<MessageProps>* items = props.items;
    if (items == nullptr || items->empty()) return;

    // 读取最大条数限制（默认接 config().maxNotification），保留最新 N 条
    const int limit = props.maxCount >= 0 ? props.maxCount : config().maxNotification;

    // 同 groupKey 合并：首个出现的条目作代表，后续同键累加计数；有限额时推至队尾防止被隐式截断
    std::vector<size_t> reps;
    std::vector<int> counts;
    reps.reserve(items->size());
    counts.reserve(items->size());
    for (size_t i = 0; i < items->size(); ++i) {
        const MessageProps& item = (*items)[i];
        size_t hit = reps.size();
        if (!item.groupKey.empty()) {
            for (size_t j = 0; j < reps.size(); ++j) {
                if ((*items)[reps[j]].groupKey == item.groupKey) {
                    hit = j;
                    break;
                }
            }
        }
        if (hit < reps.size()) {
            const int nextCount = counts[hit] + 1;
            if (limit > 0) {
                const size_t repIdx = reps[hit];
                reps.erase(reps.begin() + static_cast<ptrdiff_t>(hit));
                counts.erase(counts.begin() + static_cast<ptrdiff_t>(hit));
                reps.push_back(repIdx);
                counts.push_back(nextCount);
            } else {
                counts[hit] = nextCount;
            }
            continue;
        }
        reps.push_back(i);
        counts.push_back(1);
    }

    const size_t start = (limit > 0 && reps.size() > static_cast<size_t>(limit))
                             ? (reps.size() - static_cast<size_t>(limit))
                             : 0;

    // Esc 收起最后一条（与单条 Message 的 onDismiss 一致）
    const std::function<void()> dismiss = (*items)[reps.back()].onClose;
    const bool fromBottom = isMessageBottom(props.position);
    const Align align = messageHorizontalAlign(props.position);

    emitMessageShell(props.position, props.offset, dismiss, [&] {
        Column(Modifier{}.gapSize(Tok::number(Tk::kMessageGap)).alignItems(align), [&] {
            std::unordered_map<uint64_t, int> fallbackSeq;
            for (size_t j = start; j < reps.size(); ++j) {
                const MessageProps& item = (*items)[reps[j]];
                uint64_t key = item.id;
                if (key == 0) {
                    const uint64_t base = detail::hashAutoCloseIdentity(resolveMessageType(item), 0, item.groupKey,
                                                                        item.content);
                    const int dup = fallbackSeq[base]++;
                    key = dup == 0 ? base
                                   : detail::hashAutoCloseIdentity(resolveMessageType(item), dup, item.groupKey,
                                                                   item.content);
                }
                Key(key, [&] {
                    auto timerState = UseState<detail::AutoCloseState>(detail::AutoCloseState{});
                    EventFn hoverPause;
                    if (props.autoClose) {
                        const int dur = item.duration >= 0 ? item.duration
                                                           : static_cast<int>(Tok::number(Tk::kMessageDuration));
                        // 合并计数 counts[j] 参与 identity：同组新消息合入时自动刷新该条倒计时
                        const uint64_t idHash =
                            detail::hashAutoCloseIdentity(resolveMessageType(item) * 1024 + counts[j], dur,
                                                          item.groupKey, item.content);
                        detail::syncAutoClose(timerState, true, dur, idHash, item.onClose);
                        if (item.pauseOnHover && dur > 0 && item.onClose) {
                            const auto closeCb = item.onClose;
                            hoverPause = [timerState, closeCb](Event& e) -> bool {
                                if (e.type == EventType::PointerEnter) detail::pauseAutoClose(timerState);
                                else if (e.type == EventType::PointerLeave) detail::resumeAutoClose(timerState, closeCb);
                                return false;
                            };
                        }
                    }

                    PresenceSpec pspec;
                    pspec.enterMs = static_cast<int>(Tok::number(Tk::kMotionBase));
                    pspec.exitMs = static_cast<int>(Tok::number(Tk::kMotionFast));
                    pspec.useSpringEnter = true;
                    pspec.enterSpring = SpringSpec::stiff();
                    const PresenceState ps = UsePresence(true, pspec);
                    emitMessageCard(item, counts[j], ps.opacity, fromBottom, std::move(hoverPause));
                });
            }
        });
    });
}

void MessageBox(const MessageBoxProps& props, bool open) {
    // 校验错误文案、实时输入快照、开合边沿、拖动偏移、手势基线、尺寸缓存、焦点守卫与存在态无条件占位（12 §1）
    auto errorMsgState = UseState<std::wstring>(std::wstring{});
    auto liveInputState = UseState<std::wstring>(std::wstring{});
    auto syncedInputState = UseState<std::wstring>(std::wstring{});
    auto wasOpenState = UseState<bool>(false);
    auto offsetState = UseState<Point>(Point{});
    auto dragState = UseState<MessageBoxDrag>(MessageBoxDrag{});
    auto lastBoxSize = UseState<Size>(Size{});
    auto focusGuard = detail::useOverlayFocusGuardState();

    PresenceSpec pspec;
    pspec.enterMs = static_cast<int>(Tok::number(Tk::kMotionSlow));
    pspec.exitMs = static_cast<int>(Tok::number(Tk::kMotionFast));
    pspec.useSpringEnter = true;
    pspec.enterSpring = SpringSpec::gentle();
    const PresenceState ps = UsePresence(open, pspec);
    detail::useOverlayLifecycle(ps, props.onOpen, props.onOpened, props.onClosed);

    if (open && !wasOpenState.peek()) {
        wasOpenState.mutate() = true;
        errorMsgState.mutate().clear();
        offsetState.mutate() = Point{};
        dragState.mutate() = MessageBoxDrag{};
        syncedInputState.mutate() = std::wstring(props.inputValue);
        liveInputState.mutate() = std::wstring(props.inputValue);
    } else if (!open && wasOpenState.peek()) {
        wasOpenState.mutate() = false;
    }

    if (!ps.mounted) {
        detail::syncOverlayFocusGuard(focusGuard, false, false);
        if (!errorMsgState.peek().empty()) errorMsgState.mutate().clear();
        liveInputState.mutate().clear();
        syncedInputState.mutate().clear();
        offsetState.mutate() = Point{};
        dragState.mutate() = MessageBoxDrag{};
        lastBoxSize.mutate() = Size{};
        return;
    }
    if (props.inputValue != syncedInputState.peek()) {
        syncedInputState.mutate() = std::wstring(props.inputValue);
        liveInputState.mutate() = std::wstring(props.inputValue);
    }
    const float progress = ps.progress;
    const float opacity = ps.opacity;
    const bool interactive = !ps.exiting;

    const Locale& loc = locale();
    const std::wstring_view titleText = props.title.empty() ? std::wstring_view(loc.promptTitle) : props.title;
    const std::wstring_view confirmLabel = props.confirmText.empty() ? std::wstring_view(loc.confirm)
                                                                     : props.confirmText;
    const std::wstring_view cancelLabel = props.cancelText.empty() ? std::wstring_view(loc.cancel) : props.cancelText;
    const std::wstring defaultErrMsg(props.inputErrorMessage.empty() ? std::wstring_view(loc.invalidInput)
                                                                     : props.inputErrorMessage);

    const Size win = currentWindow()->size();
    const float pad = Tok::number(Tk::kDialogPadding);
    const float width = std::min(Tok::number(Tk::kDialogWidth), std::max(240.f, win.w - 80.f));

    // 类型 → 图标与语义色
    TokenId iconTok = Tk::kIconInfo;
    TokenId toneTok = Tk::kColorPrimary;
    switch (props.type) {
        case MessageBoxType::Success: iconTok = Tk::kIconSuccess; toneTok = Tk::kColorSuccess; break;
        case MessageBoxType::Warning: iconTok = Tk::kIconWarning; toneTok = Tk::kColorWarning; break;
        case MessageBoxType::Error:   iconTok = Tk::kIconError; toneTok = Tk::kColorDanger; break;
        case MessageBoxType::Primary: iconTok = Tk::kIconInfo; toneTok = Tk::kColorPrimary; break;
        default: break;
    }

    const bool prompt = props.kind == MessageBoxKind::Prompt || props.showInput;
    const std::wstring value(props.inputValue);
    const std::function<bool(std::wstring_view)> beforeClose = props.beforeClose;
    const std::function<std::wstring(std::wstring_view)> validatorMsg = props.inputValidatorMessage;
    const std::function<bool(std::wstring_view)> validator = props.inputValidator;
    const std::wstring pattern(props.inputPattern);
    const auto onConfirm = props.onConfirm;
    const bool confirmBusy = props.confirmButtonLoading;

    // 确认回传实时输入内容（避免同事件批次快打字 + Enter 读到组合前旧快照）：Prompt 依次校验后再走 beforeClose
    const std::function<void()> confirm = [onConfirm, value, liveInputState, prompt, validatorMsg, validator,
                                           pattern, beforeClose, errorMsgState, defaultErrMsg, confirmBusy,
                                           interactive] {
        if (!interactive || confirmBusy) return;
        const std::wstring curValue = prompt ? liveInputState.peek() : value;
        if (prompt) {
            if (validatorMsg) {
                std::wstring err = validatorMsg(curValue);
                if (!err.empty()) {
                    errorMsgState.set(std::move(err));
                    return;
                }
            }
            bool ok = !validator || validator(curValue);
            if (ok && !pattern.empty()) {
                try {
                    ok = std::regex_search(curValue, std::wregex(pattern));
                } catch (...) {
                    ok = false;   // 正则本身写错按不通过处理，不打断出帧
                }
            }
            if (!ok) {
                errorMsgState.set(defaultErrMsg);
                return;
            }
        }
        if (beforeClose && !beforeClose(L"confirm")) return;
        if (onConfirm) onConfirm(curValue);
    };

    const std::function<void()> onCancel = props.onCancel;
    const bool cancelBusy = props.cancelButtonLoading;
    const std::function<void()> cancel = [onCancel, beforeClose, cancelBusy, interactive] {
        if (!interactive || cancelBusy || !onCancel) return;
        if (beforeClose && !beforeClose(L"cancel")) return;
        onCancel();
    };

    // 关闭类出口（关闭按钮 / Esc / 点遮罩）：
    // distinguishCancelAndClose 为真时改走 onClose；
    // Alert 模式下若未传 onCancel / onClose，自动回退到 onConfirm，避免单向提示关不掉
    const std::function<void()> onClose = props.onClose;
    std::function<void()> closeAction = props.distinguishCancelAndClose && onClose ? onClose : onCancel;
    if (!closeAction && props.kind == MessageBoxKind::Alert && onConfirm) {
        closeAction = [onConfirm, value, liveInputState, prompt] {
            onConfirm(prompt ? liveInputState.peek() : value);
        };
    }
    const std::function<void()> close = [closeAction, beforeClose, interactive] {
        if (!interactive || !closeAction) return;
        if (beforeClose && !beforeClose(L"close")) return;
        closeAction();
    };

    // 输入一变化就同步最新文本并撤掉上一次的校验提示
    const auto onChange = props.onInputChange;
    const std::function<void(std::wstring)> inputChange = [onChange, errorMsgState, liveInputState](std::wstring text) {
        liveInputState.mutate() = text;
        if (!errorMsgState.peek().empty()) errorMsgState.set(std::wstring{});
        if (onChange) onChange(std::move(text));
    };
    const std::wstring errMsg = errorMsgState.get();
    const bool invalid = !errMsg.empty();

    // 标题区拖动：偏移量存 State<Point>，Move 时按窗口边界与 overflow 钳制
    std::shared_ptr<NodeRef> boxRef;
    EventFn dragHandler;
    if (props.draggable) {
        boxRef = std::make_shared<NodeRef>();
        const bool overflow = props.overflow;
        dragHandler = [offsetState, dragState, lastBoxSize, boxRef, overflow](Event& e) -> bool {
            switch (e.type) {
                case EventType::PointerDown:
                    if (e.button != 0) return false;
                    dragState.mutate() = MessageBoxDrag{ true, e.windowPos, offsetState.peek() };
                    e.stop();
                    return true;
                case EventType::PointerMove: {
                    const MessageBoxDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    Rect boxRect;
                    if (!nodeRect(*boxRef, &boxRect)) return false;
                    lastBoxSize.mutate() = Size{ boxRect.w, boxRect.h };
                    const Size window = currentWindow()->size();
                    const Point raw{ drag.origin.x + (e.windowPos.x - drag.start.x),
                                     drag.origin.y + (e.windowPos.y - drag.start.y) };
                    offsetState.set(clampMessageBoxOffset(raw, window, Size{ boxRect.w, boxRect.h }, overflow));
                    e.stop();
                    return true;
                }
                case EventType::PointerUp: {
                    MessageBoxDrag drag = dragState.peek();
                    if (!drag.active) return false;
                    drag.active = false;
                    dragState.mutate() = drag;
                    e.stop();
                    return true;
                }
                default: return false;
            }
        };
    }

    Point drag = offsetState.get();
    if (drag.x != 0.f || drag.y != 0.f) {
        const Size prevBox = lastBoxSize.peek();
        if (prevBox.w > 0.f && prevBox.h > 0.f) {
            const Point clamped = clampMessageBoxOffset(drag, win, prevBox, props.overflow);
            if (clamped.x != drag.x || clamped.y != drag.y) {
                drag = clamped;
                offsetState.mutate() = clamped;
            }
        }
    }

    auto mask = std::make_shared<detail::DialogVisual>();
    mask->modal = true;
    mask->opacity = opacity;

    EmitSpec root;
    root.kind = ComponentKind::MessageBox;
    root.visual = mask;
    root.draw = detail::drawDialogMask;
    root.layout = LayoutKind::Stack;
    root.hitTestable = false;
    // 焦点在弹层内时 Enter 等价确认；多行 Textarea 需 Ctrl+Enter 才提交，普通 Enter 留给换行
    const bool isTextarea = prompt && props.inputType == MessageBoxInputType::Textarea;
    if (interactive && props.showConfirmButton) {
        root.onEvent = [confirm, isTextarea](Event& e) -> bool {
            if (e.type == EventType::KeyDown && e.vk == Key::kEnter) {
                if (isTextarea && !e.ctrl) return false;
                confirm();
                e.stop();
                return true;
            }
            return false;
        };
    }

    OverlaySpec os;
    os.z = static_cast<int32_t>(Tok::number(Tk::kZDialog));
    os.placement = Placement::Center;
    os.modal = interactive;
    os.margin = 0.f;
    os.dismissOnOutsideClick = false;
    if (interactive && props.closeOnPressEscape && closeAction) os.onDismiss = close;

    NodeRef msgBoxContainer{};
    EmitOverlay(os, root,
                Modifier{}.fixedWidth(win.w).fixedHeight(win.h).alignItems(Align::Center).justifyContent(Justify::Center),
                [&] {
                    // 遮罩点击：closeOnClickModal 时等于关闭，退场动画期不再重复响应
                    if (interactive) {
                        EmitSpec scrim;
                        scrim.kind = ComponentKind::MessageBox;
                        scrim.hitTestable = true;
                        if (props.closeOnClickModal && closeAction) {
                            scrim.onEvent = makeClickHandler(close);
                        } else {
                            scrim.onEvent = [](Event& e) {
                                if (e.type == EventType::PointerDown || e.type == EventType::PointerUp) {
                                    e.stop();
                                    return true;
                                }
                                return false;
                            };
                        }
                        Emit(scrim, Modifier{}.fixedWidth(win.w).fixedHeight(win.h));
                    }

                    // 位移承载层：整窗 Stack
                    EmitSpec stage;
                    stage.kind = ComponentKind::MessageBox;
                    stage.layout = LayoutKind::Stack;
                    stage.hitTestable = false;

                    auto surf = std::make_shared<detail::SurfaceVisual>();
                    const TokenId dlgRadTok = Theme::current().find("dialog.radius");
                    const TokenId dlgBdrTok = Theme::current().find("dialog.border");
                    const bool flatBorder = (dlgBdrTok != kInvalidToken && Tok::number(dlgBdrTok) <= 0.f);
                    surf->radius = (dlgRadTok != kInvalidToken) ? Tok::number(dlgRadTok) : Tok::number(Tk::kRadiusLg);
                    surf->bg = detail::elevatedSurfaceColor();
                    surf->border = flatBorder
                                       ? (Theme::current().dark() ? Color(0xFFFFFFFFu).withAlpha(0.06f)
                                                                  : Color(0xFF000000u).withAlpha(0.04f))
                                       : Tok::color(Tk::kColorBorderBase);
                    surf->shadow = &detail::kModalShadow;

                    Semantics boxSem;
                    boxSem.role = Role::Dialog;
                    boxSem.label = std::wstring(titleText);
                    boxSem.focusable = interactive;

                    EmitSpec box;
                    box.kind = ComponentKind::MessageBox;
                    box.layout = LayoutKind::Column;
                    box.visual = surf;
                    box.draw = detail::drawSurface;
                    box.inert = !interactive;
                    box.focusable = interactive;   // 点过正文后 Enter 仍可确认
                    box.customFocusRing = true;    // 对话框卡片本身不绘外焦环，由内部按钮承载键盘焦点提示
                    box.semantics = &boxSem;

                    FontSpec titleFont = Tok::font(Tk::kFontBase);
                    titleFont.size = Tok::number(Tk::kFontSizeLg);
                    titleFont.weight = static_cast<int>(Tok::number(Tk::kFontWeightSemibold));
                    titleFont.lineHeight = 0.f;

                    Modifier boxMod = Modifier{}.fixedWidth(width);
                    if (opacity < 0.999f || std::fabs(progress - 1.f) > 0.001f) {
                        boxMod.opacity(opacity).scale(0.955f + 0.045f * progress);
                    }
                    const float rise = (1.f - progress) * 10.f;
                    if (drag.x != 0.f || drag.y != 0.f || std::fabs(rise) > 0.05f) {
                        boxMod.translate(drag.x, drag.y - rise);
                    }

                    Emit(stage,
                         Modifier{}
                             .fixedWidth(win.w)
                             .fixedHeight(win.h)
                             .alignItems(Align::Center)
                             .justifyContent(Justify::Center),
                         [&] {
                             const NodeRef emitted = Emit(box, std::move(boxMod), [&] {
                                 EmitSpec titleRow;
                                 titleRow.kind = ComponentKind::MessageBox;
                                 titleRow.layout = LayoutKind::Row;
                                 titleRow.hitTestable = dragHandler != nullptr;
                                 titleRow.onEvent = dragHandler;
                                 Modifier titleMod = Modifier{}
                                                         .fixedWidth(width)
                                                         .padding(Edges{ pad, Tok::number(Tk::kSpaceLg), pad,
                                                                         Tok::number(Tk::kSpaceSm) })
                                                         .alignItems(Align::Center)
                                                         .gapSize(Tok::number(Tk::kSpaceSm));
                                 if (dragHandler) titleMod.cursorShape(CursorShape::Move);
                                 Emit(titleRow, std::move(titleMod), [&] {
                                     if (!props.hideIcon) {
                                         Icon(IconProps{ .icon = iconTok,
                                                         .size = 24.f,
                                                         .color = toneTok,
                                                         .name = props.iconName });
                                     }
                                     Text(TextProps{ titleText, Tk::kFontBase, Tk::kColorTextPrimary, 1, true, true,
                                                     props.center ? Align::Center : Align::Start, &titleFont },
                                          Modifier{}.growWeight(1.f));
                                     if (props.showClose && closeAction && interactive) {
                                         detail::closeIcon(close, props.closeIcon, props.closeIconName);
                                     }
                                 });
                                 Column(Modifier{}
                                            .fixedWidth(width)
                                            .padding(Edges{ pad, 0.f, pad, 0.f })
                                            .gapSize(Tok::number(Tk::kSpaceSm)),
                                        [&] {
                                            if (props.messageContent) {
                                                props.messageContent();
                                            } else if (!props.message.empty()) {
                                                Text(TextProps{ props.message, Tk::kFontBase, Tk::kColorTextRegular, 0,
                                                                false, true,
                                                                props.center ? Align::Center : Align::Start });
                                            }
                                            if (prompt) {
                                                Input(InputProps{
                                                    .value = liveInputState.get(),
                                                    .placeholder = props.inputPlaceholder,
                                                    .password = props.inputType == MessageBoxInputType::Password,
                                                    .multiline = props.inputType == MessageBoxInputType::Textarea,
                                                    .onChange = inputChange,
                                                    .onSubmit = isTextarea ? std::function<void()>{} : confirm,
                                                    .invalid = invalid,
                                                    .autoFocus = props.autofocus,
                                                });
                                                if (invalid) {
                                                    FontSpec errFont = Tok::font(Tk::kFontBase);
                                                    errFont.size = Tok::number(Tk::kFontSizeXs);
                                                    errFont.lineHeight = 0.f;
                                                    Text(TextProps{ errMsg, Tk::kFontBase, Tk::kColorDanger, 0, false,
                                                                    true, Align::Start, &errFont });
                                                }
                                            }
                                        });
                                 Row(Modifier{}
                                         .fixedWidth(width)
                                         .padding(Edges{ pad, Tok::number(Tk::kSpaceLg), pad, pad })
                                         .alignItems(Align::Center)
                                         .gapSize(Tok::number(Tk::kSpaceSm))
                                         .justifyContent(props.center ? Justify::Center : Justify::End),
                                     [&] {
                                         if (props.kind != MessageBoxKind::Alert && props.showCancelButton &&
                                             onCancel) {
                                             Button(ButtonProps{ .label = cancelLabel,
                                                                 .type = props.cancelButtonType,
                                                                 .size = props.buttonSize,
                                                                 .loading = props.cancelButtonLoading,
                                                                 .onClick = cancel });
                                         }
                                         if (props.showConfirmButton) {
                                             Button(ButtonProps{ .label = confirmLabel,
                                                                 .type = props.danger ? ButtonType::Danger
                                                                                      : props.confirmButtonType,
                                                                 .size = props.buttonSize,
                                                                 .loading = props.confirmButtonLoading,
                                                                 .onClick = confirm });
                                         }
                                     });
                             });
                             msgBoxContainer = emitted;
                             if (boxRef) *boxRef = emitted;   // 拖动期用它取弹层尺寸做边界钳制
                             Rect curRect;
                             if (nodeRect(emitted, &curRect) && curRect.w > 0.f && curRect.h > 0.f) {
                                 lastBoxSize.mutate() = Size{ curRect.w, curRect.h };
                             }
                         });
                });

    // Prompt 时由 InputProps::autoFocus 接管聚焦；非 Prompt 时由焦点守卫把焦点移入弹层并关闭后归还
    detail::syncOverlayFocusGuard(focusGuard, interactive, props.autofocus && !prompt, msgBoxContainer);
}

void MessageBoxAlert(const MessageBoxProps& props, bool open) {
    MessageBoxProps p = props;
    p.kind = MessageBoxKind::Alert;
    MessageBox(p, open);
}

void MessageBoxConfirm(const MessageBoxProps& props, bool open) {
    MessageBoxProps p = props;
    p.kind = MessageBoxKind::Confirm;
    MessageBox(p, open);
}

void MessageBoxPrompt(const MessageBoxProps& props, bool open) {
    MessageBoxProps p = props;
    p.kind = MessageBoxKind::Prompt;
    MessageBox(p, open);
}

}  // namespace el::ui
