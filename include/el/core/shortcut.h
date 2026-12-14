// 快捷键和弦管理器：支持单键与双键和弦（Two-Key Chord）、Capture/Bubble 三档优先级仲裁、
// IME/录制态自动让渡与冲突检测（遵循 R2 零平台头、D8 零 RTTI）。
#pragma once

#include "el/core/input.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace el {

struct KeyStroke {
    int vk = 0;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    bool valid() const { return vk != 0; }
    bool operator==(const KeyStroke& o) const {
        return vk == o.vk && ctrl == o.ctrl && shift == o.shift && alt == o.alt;
    }
    bool operator!=(const KeyStroke& o) const { return !(*this == o); }
};

struct KeyChord {
    KeyStroke first{};
    KeyStroke second{};      // second.valid() == false 表示单键绑定
    bool doubleTap = false;  // true 时表示连续双击单个修饰键（如 first.vk = Key::kShift）

    bool valid() const { return first.valid(); }
    bool isChord() const { return !doubleTap && first.valid() && second.valid(); }
    bool isDoubleTap() const { return doubleTap && first.valid(); }
    bool operator==(const KeyChord& o) const {
        return first == o.first && second == o.second && doubleTap == o.doubleTap;
    }
    bool operator!=(const KeyChord& o) const { return !(*this == o); }
};

// 仲裁策略：决定快捷键相对于焦点控件（含文本/终端/代码编辑器）的拦截时机
enum class ShortcutPriority : uint8_t {
    CaptureGlobal = 0,   // 最高：除 IME 组合态与录制态外，先于焦点节点拦截（如窗口级切换侧栏/设置）
    CaptureNonText = 1,  // 焦点非文本/终端/captureKeys 控件时先拦截；否则让渡给控件本身
    BubbleFallback = 2,  // 焦点节点及祖先未消费时再触发（等价原有 globalKeyHandler）
};

struct ShortcutBinding {
    std::string commandId;
    KeyChord chord{};
    ShortcutPriority priority = ShortcutPriority::CaptureNonText;
    bool allowInModal = false;       // 默认在模态遮罩打开时不穿透触发背景快捷键
    std::function<bool()> when;      // 可选动态前提（空视为常真）
    std::function<void()> onTrigger;
};

// 窗口级快捷键和弦管理器：由 View 持有，仅在 UI 线程访问
class ShortcutManager {
public:
    void setBindings(std::vector<ShortcutBinding> bindings);
    void upsertBinding(ShortcutBinding binding);
    bool removeBinding(const std::string& commandId);
    void clear();
    const std::vector<ShortcutBinding>& bindings() const { return bindings_; }

    // 和弦第二键等待超时（默认 1500 ms）与双击修饰键窗口（默认 350 ms）
    void setChordTimeoutMs(int ms);
    int chordTimeoutMs() const { return chordTimeoutMs_; }
    void setDoubleTapTimeoutMs(int ms);
    int doubleTapTimeoutMs() const { return doubleTapTimeoutMs_; }

    void cancelPendingChord();
    void resetDoubleTap();
    bool hasPendingChord() const { return pendingPrefix_.valid(); }
    KeyStroke pendingPrefix() const { return pendingPrefix_; }
    void setOnPendingChordChange(std::function<void(KeyStroke)> cb) { onPendingChange_ = std::move(cb); }

    // 录制模式：开启后跳过所有快捷键触发，让原始按键直达录制器控件
    void setRecording(bool recording);
    bool isRecording() const { return recording_; }

    // 冲突检测：返回与 candidate 冲突（完全相同或存在前缀遮蔽）的 commandId 列表（可排除自身）
    std::vector<std::string> findConflicts(const KeyChord& candidate, const std::string& ignoreCommandId = {}) const;

    // 内部事件管线调用（View::onInput）：返回 true 表示已消费本次 KeyDown
    bool dispatchCapture(const KeyStroke& stroke, bool textOrCapturedFocus, bool repeat, double nowMs,
                         bool inModal = false);
    bool dispatchBubble(const KeyStroke& stroke, bool repeat, double nowMs,
                        bool textOrCapturedFocus = true, bool inModal = false);
    // 修饰键双击识别（纯修饰键按下/抬起时调用；任意非修饰键或鼠标按下需调 resetDoubleTap）
    bool dispatchModifierKey(int vk, bool down, bool repeat, bool otherModifiersHeld, double nowMs,
                             bool textOrCapturedFocus, bool inModal = false);
    // 到期自动清理挂起的和弦前缀
    void expireIfNeeded(double nowMs);

    // 辅助判断与格式化
    static bool isModifierKey(int vk);
    static std::wstring formatStroke(const KeyStroke& stroke);
    static std::wstring formatChord(const KeyChord& chord);

private:
    bool matchesPriority(const ShortcutBinding& b, bool isCapture, bool textOrCapturedFocus) const;
    bool evalWhen(const ShortcutBinding& b) const;
    bool invokeBinding(const ShortcutBinding& b);
    void setPendingPrefix(KeyStroke prefix, double nowMs);

    std::vector<ShortcutBinding> bindings_;
    KeyStroke pendingPrefix_{};
    double pendingSinceMs_ = 0.0;
    int chordTimeoutMs_ = 1500;
    int doubleTapTimeoutMs_ = 350;
    int activeTapModVk_ = 0;
    bool tapInterrupted_ = false;
    int lastTapModVk_ = 0;
    double lastTapUpMs_ = 0.0;
    bool recording_ = false;
    std::function<void(KeyStroke)> onPendingChange_;
};

// 当前窗口的快捷键管理器（无当前视图时 shortcutsOrNull 返回 nullptr）
ShortcutManager& shortcuts();
ShortcutManager* shortcutsOrNull();

}  // namespace el
