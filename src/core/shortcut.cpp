// 快捷键和弦管理器实现：单键 / 双键和弦状态机、三档优先级仲裁、冲突检测与格式化。
#include "el/core/shortcut.h"

#include "el/core/log.h"
#include "runtime.h"

#include <algorithm>
#include <exception>

namespace el {

void ShortcutManager::setBindings(std::vector<ShortcutBinding> bindings) {
    bindings_ = std::move(bindings);
    cancelPendingChord();
}

void ShortcutManager::upsertBinding(ShortcutBinding binding) {
    for (auto& b : bindings_) {
        if (b.commandId == binding.commandId) {
            b = std::move(binding);
            return;
        }
    }
    bindings_.push_back(std::move(binding));
}

bool ShortcutManager::removeBinding(const std::string& commandId) {
    const auto oldSize = bindings_.size();
    bindings_.erase(std::remove_if(bindings_.begin(), bindings_.end(),
                                   [&](const ShortcutBinding& b) { return b.commandId == commandId; }),
                    bindings_.end());
    return bindings_.size() != oldSize;
}

void ShortcutManager::clear() {
    bindings_.clear();
    cancelPendingChord();
}

void ShortcutManager::setChordTimeoutMs(int ms) {
    chordTimeoutMs_ = std::clamp(ms, 200, 10000);
}

void ShortcutManager::setDoubleTapTimeoutMs(int ms) {
    doubleTapTimeoutMs_ = std::clamp(ms, 150, 1500);
}

void ShortcutManager::resetDoubleTap() {
    activeTapModVk_ = 0;
    tapInterrupted_ = true;
    lastTapModVk_ = 0;
    lastTapUpMs_ = 0.0;
}

void ShortcutManager::setPendingPrefix(KeyStroke prefix, double nowMs) {
    const bool changed = (pendingPrefix_ != prefix);
    pendingPrefix_ = prefix;
    pendingSinceMs_ = prefix.valid() ? nowMs : 0.0;
    if (changed && onPendingChange_) {
        auto cb = onPendingChange_;
        try {
            cb(pendingPrefix_);
        } catch (const std::exception& ex) {
            logMessage(LogLevel::Error, "core ", "shortcut pending change callback threw: %s", ex.what());
        } catch (...) {
            logMessage(LogLevel::Error, "core ", "shortcut pending change callback threw unknown exception");
        }
    }
}

void ShortcutManager::cancelPendingChord() {
    if (pendingPrefix_.valid()) setPendingPrefix(KeyStroke{}, 0.0);
}

void ShortcutManager::setRecording(bool recording) {
    if (recording_ == recording) return;
    recording_ = recording;
    if (recording_) {
        cancelPendingChord();
        resetDoubleTap();
    }
}

void ShortcutManager::expireIfNeeded(double nowMs) {
    if (!pendingPrefix_.valid()) return;
    if (nowMs - pendingSinceMs_ >= static_cast<double>(chordTimeoutMs_)) {
        setPendingPrefix(KeyStroke{}, 0.0);
    }
}

bool ShortcutManager::isModifierKey(int vk) {
    return vk == Key::kShift || vk == Key::kCtrl || vk == Key::kAlt ||
           vk == Key::kLShift || vk == Key::kRShift ||
           vk == Key::kLCtrl || vk == Key::kRCtrl ||
           vk == Key::kLAlt || vk == Key::kRAlt ||
           vk == Key::kLSuper || vk == Key::kRSuper;
}

bool ShortcutManager::matchesPriority(const ShortcutBinding& b, bool isCapture, bool textOrCapturedFocus) const {
    if (isCapture) {
        if (b.priority == ShortcutPriority::CaptureGlobal) return true;
        if (b.priority == ShortcutPriority::CaptureNonText) return !textOrCapturedFocus;
        return false;
    }
    return b.priority == ShortcutPriority::BubbleFallback ||
           (b.priority == ShortcutPriority::CaptureNonText && textOrCapturedFocus);
}

bool ShortcutManager::evalWhen(const ShortcutBinding& b) const {
    if (!b.when) return true;
    auto whenFn = b.when;
    std::string cmdId = b.commandId;
    try {
        return whenFn();
    } catch (const std::exception& ex) {
        logMessage(LogLevel::Error, "core ", "shortcut when() threw for '%s': %s", cmdId.c_str(), ex.what());
        return false;
    } catch (...) {
        logMessage(LogLevel::Error, "core ", "shortcut when() threw unknown exception for '%s'", cmdId.c_str());
        return false;
    }
}

bool ShortcutManager::invokeBinding(const ShortcutBinding& b) {
    if (!b.onTrigger) return false;
    auto trigger = b.onTrigger;
    std::string cmdId = b.commandId;
    try {
        trigger();
        return true;
    } catch (const std::exception& ex) {
        logMessage(LogLevel::Error, "core ", "shortcut '%s' threw: %s", cmdId.c_str(), ex.what());
        return true;
    } catch (...) {
        logMessage(LogLevel::Error, "core ", "shortcut '%s' threw unknown exception", cmdId.c_str());
        return true;
    }
}

bool ShortcutManager::dispatchCapture(const KeyStroke& stroke, bool textOrCapturedFocus, bool repeat, double nowMs,
                                      bool inModal) {
    if (recording_ || !stroke.valid() || isModifierKey(stroke.vk)) return false;
    expireIfNeeded(nowMs);

    // 1. 已有挂起的双键和弦前缀：尝试完成第二键或取消
    if (pendingPrefix_.valid()) {
        if (repeat && stroke == pendingPrefix_) return true;
        if (stroke.vk == Key::kEscape && !stroke.ctrl && !stroke.shift && !stroke.alt) {
            cancelPendingChord();
            return true;
        }
        const KeyStroke prefix = pendingPrefix_;
        setPendingPrefix(KeyStroke{}, 0.0);
        for (size_t i = 0; i < bindings_.size(); ++i) {
            const auto& b = bindings_[i];
            if (!b.chord.isChord()) continue;
            if (inModal && !b.allowInModal) continue;
            if (b.chord.first == prefix && b.chord.second == stroke) {
                ShortcutBinding matched = b;
                if (evalWhen(matched)) return invokeBinding(matched);
            }
        }
        return true;
    }

    // 2. 匹配 Capture 阶段的双键前缀（长按重复不重入前缀）
    if (!repeat) {
        for (size_t i = 0; i < bindings_.size(); ++i) {
            const auto& b = bindings_[i];
            if (!b.chord.isChord()) continue;
            if (inModal && !b.allowInModal) continue;
            if (!matchesPriority(b, true, textOrCapturedFocus)) continue;
            if (b.chord.first == stroke) {
                ShortcutBinding matched = b;
                if (evalWhen(matched)) {
                    setPendingPrefix(stroke, nowMs);
                    return true;
                }
            }
        }
    }

    // 3. 匹配 Capture 阶段的单键绑定
    for (size_t i = 0; i < bindings_.size(); ++i) {
        const auto& b = bindings_[i];
        if (!b.chord.valid() || b.chord.isChord() || b.chord.isDoubleTap()) continue;
        if (inModal && !b.allowInModal) continue;
        if (!matchesPriority(b, true, textOrCapturedFocus)) continue;
        if (b.chord.first == stroke) {
            ShortcutBinding matched = b;
            if (evalWhen(matched)) return invokeBinding(matched);
        }
    }
    return false;
}

bool ShortcutManager::dispatchBubble(const KeyStroke& stroke, bool repeat, double nowMs,
                                     bool textOrCapturedFocus, bool inModal) {
    if (recording_ || !stroke.valid() || isModifierKey(stroke.vk)) return false;
    expireIfNeeded(nowMs);

    if (!repeat) {
        for (size_t i = 0; i < bindings_.size(); ++i) {
            const auto& b = bindings_[i];
            if (!b.chord.isChord()) continue;
            if (inModal && !b.allowInModal) continue;
            if (!matchesPriority(b, false, textOrCapturedFocus)) continue;
            if (b.chord.first == stroke) {
                ShortcutBinding matched = b;
                if (evalWhen(matched)) {
                    setPendingPrefix(stroke, nowMs);
                    return true;
                }
            }
        }
    }

    for (size_t i = 0; i < bindings_.size(); ++i) {
        const auto& b = bindings_[i];
        if (!b.chord.valid() || b.chord.isChord() || b.chord.isDoubleTap()) continue;
        if (inModal && !b.allowInModal) continue;
        if (!matchesPriority(b, false, textOrCapturedFocus)) continue;
        if (b.chord.first == stroke) {
            ShortcutBinding matched = b;
            if (evalWhen(matched)) return invokeBinding(matched);
        }
    }
    return false;
}

namespace {
int normalizeModVk(int vk) {
    if (vk == Key::kLShift || vk == Key::kRShift) return Key::kShift;
    if (vk == Key::kLCtrl || vk == Key::kRCtrl) return Key::kCtrl;
    if (vk == Key::kLAlt || vk == Key::kRAlt) return Key::kAlt;
    return vk;
}
}  // namespace

bool ShortcutManager::dispatchModifierKey(int vk, bool down, bool repeat, bool otherModifiersHeld, double nowMs,
                                          bool textOrCapturedFocus, bool inModal) {
    if (recording_ || !isModifierKey(vk)) return false;
    const int mod = normalizeModVk(vk);
    if (down) {
        if (repeat) return false;
        if (otherModifiersHeld) {
            resetDoubleTap();
            return false;
        }
        if (lastTapModVk_ != mod || (nowMs - lastTapUpMs_) > static_cast<double>(doubleTapTimeoutMs_)) {
            lastTapModVk_ = 0;
        }
        activeTapModVk_ = mod;
        tapInterrupted_ = false;
        return false;
    }

    // 抬起：仅当按下期间未夹杂其他按键或鼠标点击时完成一次 tap 判定
    if (activeTapModVk_ != mod || tapInterrupted_) {
        activeTapModVk_ = 0;
        lastTapModVk_ = 0;
        return false;
    }
    activeTapModVk_ = 0;

    if (lastTapModVk_ == mod && (nowMs - lastTapUpMs_) <= static_cast<double>(doubleTapTimeoutMs_)) {
        lastTapModVk_ = 0;
        lastTapUpMs_ = 0.0;
        for (size_t i = 0; i < bindings_.size(); ++i) {
            const auto& b = bindings_[i];
            if (!b.chord.isDoubleTap()) continue;
            if (inModal && !b.allowInModal) continue;
            if (normalizeModVk(b.chord.first.vk) != mod) continue;
            if (!matchesPriority(b, true, textOrCapturedFocus) &&
                !matchesPriority(b, false, textOrCapturedFocus)) {
                continue;
            }
            ShortcutBinding matched = b;
            if (evalWhen(matched)) return invokeBinding(matched);
        }
        return false;
    }
    lastTapModVk_ = mod;
    lastTapUpMs_ = nowMs;
    return false;
}

std::vector<std::string> ShortcutManager::findConflicts(const KeyChord& candidate,
                                                        const std::string& ignoreCommandId) const {
    std::vector<std::string> conflicts;
    if (!candidate.valid()) return conflicts;
    for (const auto& b : bindings_) {
        if (!ignoreCommandId.empty() && b.commandId == ignoreCommandId) continue;
        if (!b.chord.valid()) continue;
        if (candidate.isDoubleTap() || b.chord.isDoubleTap()) {
            if (candidate.isDoubleTap() && b.chord.isDoubleTap() &&
                normalizeModVk(b.chord.first.vk) == normalizeModVk(candidate.first.vk)) {
                conflicts.push_back(b.commandId);
            }
            continue;
        }
        const bool exact = (b.chord == candidate);
        const bool prefixShadow =
            (b.chord.isChord() != candidate.isChord()) && (b.chord.first == candidate.first);
        if (exact || prefixShadow) conflicts.push_back(b.commandId);
    }
    return conflicts;
}

std::wstring ShortcutManager::formatStroke(const KeyStroke& s) {
    if (!s.valid()) return {};
    std::wstring out;
    if (s.ctrl) out += L"Ctrl+";
    if (s.alt) out += L"Alt+";
    if (s.shift) out += L"Shift+";
    const int vk = s.vk;
    if (vk >= Key::kA && vk <= Key::kZ) {
        out.push_back(static_cast<wchar_t>(vk));
    } else if (vk >= '0' && vk <= '9') {
        out.push_back(static_cast<wchar_t>(vk));
    } else if (vk >= Key::kF1 && vk <= Key::kF12) {
        out += L"F" + std::to_wstring(vk - Key::kF1 + 1);
    } else {
        switch (vk) {
            case Key::kTab: out += L"Tab"; break;
            case Key::kEnter: out += L"Enter"; break;
            case Key::kEscape: out += L"Esc"; break;
            case Key::kSpace: out += L"Space"; break;
            case Key::kBack: out += L"Backspace"; break;
            case Key::kDelete: out += L"Delete"; break;
            case Key::kInsert: out += L"Insert"; break;
            case Key::kHome: out += L"Home"; break;
            case Key::kEnd: out += L"End"; break;
            case Key::kPageUp: out += L"PgUp"; break;
            case Key::kPageDown: out += L"PgDn"; break;
            case Key::kLeft: out += L"←"; break;
            case Key::kRight: out += L"→"; break;
            case Key::kUp: out += L"↑"; break;
            case Key::kDown: out += L"↓"; break;
            case Key::kOemSemicolon: out += L";"; break;
            case Key::kPlus: out += L"="; break;
            case Key::kOemComma: out += L","; break;
            case Key::kMinus: out += L"-"; break;
            case Key::kOemPeriod: out += L"."; break;
            case Key::kOemSlash: out += L"/"; break;
            case Key::kOemBacktick: out += L"`"; break;
            case Key::kOemLBracket: out += L"["; break;
            case Key::kOemBackslash: out += L"\\"; break;
            case Key::kOemRBracket: out += L"]"; break;
            case Key::kOemQuote: out += L"'"; break;
            default: out += L"Key(" + std::to_wstring(vk) + L")"; break;
        }
    }
    return out;
}

std::wstring ShortcutManager::formatChord(const KeyChord& chord) {
    if (!chord.valid()) return {};
    if (chord.isDoubleTap()) {
        const int m = normalizeModVk(chord.first.vk);
        if (m == Key::kShift) return L"Double Shift";
        if (m == Key::kCtrl) return L"Double Ctrl";
        if (m == Key::kAlt) return L"Double Alt";
        return L"Double " + formatStroke(chord.first);
    }
    std::wstring s = formatStroke(chord.first);
    if (chord.isChord()) {
        s += L" ";
        s += formatStroke(chord.second);
    }
    return s;
}

ShortcutManager& shortcuts() {
    detail::View* v = detail::currentViewOrNull();
    EL_ASSERT(v != nullptr);
    return v->shortcuts();
}

ShortcutManager* shortcutsOrNull() {
    detail::View* v = detail::currentViewOrNull();
    return v ? &v->shortcuts() : nullptr;
}

}  // namespace el
