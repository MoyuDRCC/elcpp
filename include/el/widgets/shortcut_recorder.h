// 快捷键录制组件：支持单键与双键和弦（Two-Key Chord）录制、冲突提示、一键清除与恢复默认。
#pragma once

#include "el/core/composer.h"
#include "el/core/shortcut.h"

#include <functional>
#include <string>
#include <string_view>

namespace el::ui {

struct KeybindingRecorderProps {
    KeyChord value{};                                    // 当前已接受键位
    std::wstring_view placeholder = L"点击录制快捷键";
    std::wstring_view recordingText = L"请按下快捷键（Esc 取消）…";
    bool allowChord = true;                              // 允许双键和弦（如 Ctrl+K Ctrl+S）
    bool allowDoubleTap = false;                         // 允许双击单个修饰键（如 Double Shift / Double Ctrl）
    bool clearable = true;                               // 非空时显示清除按钮
    bool disabled = false;
    std::wstring_view conflictText{};                    // 非空时显示警示描边与冲突提示
    std::function<void(KeyChord)> onChange;              // 录制落定或清除时回调
    std::function<void(bool recording)> onRecordingChange;
};

void KeybindingRecorder(const KeybindingRecorderProps& props, Modifier m = {});

}  // namespace el::ui
