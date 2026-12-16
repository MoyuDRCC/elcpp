// 快捷键录制组件实现：录制态通过 ShortcutManager::setRecording(true) 隔离全局热键，支持双键和弦与冲突警示。
#include "el/widgets/shortcut_recorder.h"

#include "el/core/animation.h"
#include "el/core/locale.h"
#include "el/core/theme.h"
#include "el/core/tokens.h"
#include "el/widgets/button.h"
#include "el/widgets/primitives.h"

#include <algorithm>
#include <memory>

namespace el::ui {
namespace {

int normalizeRecorderModVk(int vk) {
    if (vk == Key::kLShift || vk == Key::kRShift) return Key::kShift;
    if (vk == Key::kLCtrl || vk == Key::kRCtrl) return Key::kCtrl;
    if (vk == Key::kLAlt || vk == Key::kRAlt) return Key::kAlt;
    return vk;
}

bool hasOtherModifiersHeld(const Event& e, int normModVk) {
    if (normModVk == Key::kShift) return e.ctrl || e.alt;
    if (normModVk == Key::kCtrl) return e.shift || e.alt;
    if (normModVk == Key::kAlt) return e.ctrl || e.shift;
    return e.ctrl || e.shift || e.alt;
}

struct RecorderState {
    bool recording = false;
    bool awaitingSecond = false;
    KeyStroke first{};
    uint64_t commitTicket = 0;
    int pendingTapVk = 0;
    bool pendingTapDirty = false;
    int lastReleasedModVk = 0;
    double lastReleasedModMs = 0.0;
};

struct RecorderVisual : VisualBase {
    std::wstring label;
    bool placeholder = false;
    bool recording = false;
    bool conflict = false;
    bool disabled = false;
};

void drawRecorder(const void* vp, Canvas& c) {
    const auto& v = *static_cast<const RecorderVisual*>(vp);
    const Rect r = v.bounds;
    const float rad = Tok::number(Tk::kRadiusMd);
    const bool focused = (v.state & kFocus) != 0;
    const bool hovered = (v.state & kHover) != 0;

    Color bg = v.recording ? Tok::color(Tk::kColorPrimary).withAlpha(0.10f)
                           : (v.disabled ? Tok::color(Tk::kColorBgHover) : Tok::color(Tk::kColorBgCard));
    Color border = v.conflict ? Tok::color(Tk::kColorDanger)
                              : (v.recording || focused ? Tok::color(Tk::kColorPrimary)
                                                        : (hovered ? Tok::color(Tk::kColorBorderFocus)
                                                                   : Tok::color(Tk::kColorBorderBase)));
    c.fillRoundRect(r, rad, bg);
    const float bw = (v.recording || focused || v.conflict) ? Tok::number(Tk::kInputBorderWidthFocus)
                                                            : Tok::number(Tk::kInputBorderWidth);
    c.strokeRoundRect(r, rad, border, bw);

    FontSpec font = Tok::font(Tk::kFontMono);
    font.size = Tok::number(Tk::kFontSizeSm);
    font.weight = v.recording ? 600 : 500;
    Color fg = v.disabled ? Tok::color(Tk::kColorTextDisabled)
                          : (v.recording ? Tok::color(Tk::kColorPrimary)
                                         : (v.placeholder ? Tok::color(Tk::kColorTextSecondary)
                                                          : Tok::color(Tk::kColorTextPrimary)));
    Rect inner{ r.x + 10.f, r.y, std::max(0.f, r.w - 20.f), r.h };
    paintText(c, v.label, font, inner, fg, Align::Start, false, true);
}

Size measureRecorder(const void* vp, const Constraints& cs) {
    const auto& v = *static_cast<const RecorderVisual*>(vp);
    FontSpec font = Tok::font(Tk::kFontMono);
    font.size = Tok::number(Tk::kFontSizeSm);
    font.weight = 500;
    const Size ts = measureText(v.label, font, 480.f, false);
    const float w = std::clamp(ts.w + 28.f, 150.f, std::max(150.f, cs.maxW));
    const float h = std::max(30.f, Tok::number(Tk::kControlHeightSm));
    return { w, h };
}

}  // namespace

void KeybindingRecorder(const KeybindingRecorderProps& props, Modifier m) {
    auto st = UseState<RecorderState>({});
    auto recordingLock = UseMemo<std::shared_ptr<bool>>(0, [] { return std::make_shared<bool>(false); });

    // 卸载时独立读取共享录制锁并释放全局热键屏蔽，不依赖已按槽序析构的 State 句柄
    UseEffectCleanup(1, [recordingLock] {
        return [recordingLock] {
            if (*recordingLock) {
                *recordingLock = false;
                if (ShortcutManager* sm = shortcutsOrNull()) sm->setRecording(false);
            }
        };
    });

    auto finishRecording = [st, recordingLock, onRec = props.onRecordingChange](bool active) {
        RecorderState next = st.peek();
        if (next.recording == active && !active && !*recordingLock) return;
        next.recording = active;
        next.awaitingSecond = false;
        next.first = KeyStroke{};
        next.pendingTapVk = 0;
        next.pendingTapDirty = false;
        next.lastReleasedModVk = 0;
        next.lastReleasedModMs = 0.0;
        ++next.commitTicket;
        st.set(next);
        *recordingLock = active;
        if (ShortcutManager* sm = shortcutsOrNull()) sm->setRecording(active);
        if (onRec) onRec(active);
    };

    // 录制途中被外部动态置为 disabled 时解除全局录制锁定，回调推迟至帧外执行
    if (props.disabled && st.peek().recording) {
        RecorderState& mut = st.mutate();
        mut.recording = false;
        mut.awaitingSecond = false;
        mut.first = KeyStroke{};
        mut.pendingTapVk = 0;
        mut.pendingTapDirty = false;
        mut.lastReleasedModVk = 0;
        mut.lastReleasedModMs = 0.0;
        ++mut.commitTicket;
        *recordingLock = false;
        if (ShortcutManager* sm = shortcutsOrNull()) sm->setRecording(false);
        if (auto onRec = props.onRecordingChange) {
            postDelayed(0.0, [onRec] { onRec(false); });
        }
    }
    const RecorderState cur = st.get();
    const auto& loc = locale();

    auto vis = std::make_shared<RecorderVisual>();
    vis->recording = cur.recording && !props.disabled;
    vis->conflict = !props.conflictText.empty();
    vis->disabled = props.disabled;
    if (vis->recording) {
        if (cur.awaitingSecond && cur.first.valid()) {
            vis->label = ShortcutManager::formatStroke(cur.first) + loc.shortcutWaitingSecond;
        } else {
            vis->label = std::wstring(props.recordingText);
        }
    } else if (props.value.valid()) {
        vis->label = ShortcutManager::formatChord(props.value);
    } else {
        vis->label = std::wstring(props.placeholder);
        vis->placeholder = true;
    }

    Column(Mod().gapSize(4.f), [&] {
        Row(Mod().gapSize(6.f).alignItems(Align::Center), [&] {
            EmitSpec spec;
            spec.kind = ComponentKind::ShortcutRecorder;
            spec.visual = vis;
            spec.draw = drawRecorder;
            spec.interactionPaint = props.disabled ? InteractionPaintPolicy::None : InteractionPaintPolicy::InstantOnly;
            spec.measure = measureRecorder;
            spec.focusable = !props.disabled;
            spec.captureKeys = true;
            spec.customFocusRing = true;
            spec.onEvent = [st, disabled = props.disabled, allowChord = props.allowChord,
                            allowDoubleTap = props.allowDoubleTap, onChange = props.onChange,
                            finishRecording](Event& e) -> bool {
                // FocusOut 必须在 disabled 守卫之前处理，防止禁用瞬间失焦遗漏解锁
                if (e.type == EventType::FocusOut) {
                    if (st.peek().recording) finishRecording(false);
                    return false;
                }
                if (disabled) return false;
                if (e.type == EventType::PointerDown && e.button == 0) {
                    finishRecording(true);
                    e.stop();
                    return true;
                }
                if (e.type == EventType::KeyUp && st.peek().recording && allowDoubleTap &&
                    ShortcutManager::isModifierKey(e.vk)) {
                    const int normVk = normalizeRecorderModVk(e.vk);
                    RecorderState s = st.peek();
                    if (s.pendingTapVk == normVk && !s.pendingTapDirty) {
                        s.lastReleasedModVk = normVk;
                        s.lastReleasedModMs = animationNowMs();
                    }
                    s.pendingTapVk = 0;
                    s.pendingTapDirty = false;
                    st.mutate() = s;
                    e.stop();
                    return true;
                }
                if (e.type == EventType::KeyDown && st.peek().recording) {
                    if (ShortcutManager::isModifierKey(e.vk)) {
                        if (allowDoubleTap && !e.repeat) {
                            const int normVk = normalizeRecorderModVk(e.vk);
                            RecorderState s = st.peek();
                            if (hasOtherModifiersHeld(e, normVk)) {
                                // 复合修饰键（如 Ctrl+Shift）打断纯修饰键双击序列
                                s.pendingTapVk = 0;
                                s.pendingTapDirty = true;
                                s.lastReleasedModVk = 0;
                                st.mutate() = s;
                                e.stop();
                                return true;
                            }
                            const double windowMs =
                                shortcutsOrNull() ? static_cast<double>(shortcutsOrNull()->doubleTapTimeoutMs()) : 350.0;
                            const double nowMs = animationNowMs();
                            if (s.lastReleasedModVk == normVk && (nowMs - s.lastReleasedModMs) <= windowMs) {
                                finishRecording(false);
                                if (onChange) onChange(KeyChord{ KeyStroke{ normVk, false, false, false }, KeyStroke{}, true });
                                e.stop();
                                return true;
                            }
                            s.pendingTapVk = normVk;
                            s.pendingTapDirty = false;
                            st.mutate() = s;
                        }
                        e.stop();
                        return true;
                    }
                    if (e.repeat) {
                        e.stop();
                        return true;
                    }
                    if (e.vk == Key::kEscape && !e.ctrl && !e.shift && !e.alt) {
                        finishRecording(false);
                        e.stop();
                        return true;
                    }
                    const KeyStroke stroke{ e.vk, e.ctrl, e.shift, e.alt };
                    RecorderState s = st.peek();
                    s.pendingTapDirty = true;
                    s.lastReleasedModVk = 0;
                    if (allowChord && !s.awaitingSecond && (stroke.ctrl || stroke.alt)) {
                        s.awaitingSecond = true;
                        s.first = stroke;
                        const uint64_t ticket = ++s.commitTicket;
                        st.set(s);
                        // 与 ShortcutManager::chordTimeoutMs 保持同一超时配置，超时未按第二键自动落定为单键绑定
                        const double waitSec = std::clamp(
                            (shortcutsOrNull() ? shortcutsOrNull()->chordTimeoutMs() : 750.0) / 1000.0, 0.25, 3.0);
                        postDelayed(waitSec, [st, ticket, stroke, onChange, finishRecording] {
                            if (!st.valid()) return;
                            const RecorderState now = st.peek();
                            if (!now.recording || !now.awaitingSecond || now.commitTicket != ticket) return;
                            finishRecording(false);
                            if (onChange) onChange(KeyChord{ stroke, KeyStroke{} });
                        });
                        e.stop();
                        return true;
                    }
                    KeyChord finalChord{};
                    if (s.awaitingSecond && s.first.valid()) {
                        finalChord = KeyChord{ s.first, stroke };
                    } else {
                        finalChord = KeyChord{ stroke, KeyStroke{} };
                    }
                    finishRecording(false);
                    if (onChange) onChange(finalChord);
                    e.stop();
                    return true;
                }
                return false;
            };
            Emit(spec, m);

            if (props.clearable && !props.disabled && props.value.valid() && !cur.recording) {
                Button(ButtonProps{
                    .label = loc.shortcutClear,
                    .type = ButtonType::Text,
                    .size = ControlSize::Sm,
                    .onClick = [onChange = props.onChange] {
                        if (onChange) onChange(KeyChord{});
                    },
                });
            }
        });
        if (!props.conflictText.empty()) {
            FontSpec warnFont = Tok::font(Tk::kFontBase);
            warnFont.size = Tok::number(Tk::kFontSizeXs);
            Text(TextProps{ .content = props.conflictText, .color = Tk::kColorDanger, .fontSpec = &warnFont });
        }
    });
}

}  // namespace el::ui
