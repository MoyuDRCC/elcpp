// 文件 / 目录选择对话框（06 §10）：Windows 与 Linux 共用同一份自绘实现，
// 不链接系统对话框、不调用 portal / zenity / kdialog —— 两端的外观、快捷键与层级完全一致。
// 对话框是一个独立窗口（属主 = 调用窗口、无边框、标题栏自绘），最大化与缩放交给窗口系统。
#pragma once

#include "el/core/composer.h"
#include "el/plat/platform.h"   // el::FileFilter

#include <string>
#include <vector>

namespace el::ui {

enum class FileDialogMode : uint8_t { OpenFile, OpenDirectory, SaveFile };

struct FileDialogOptions {
    FileDialogMode mode = FileDialogMode::OpenFile;
    bool multiple = true;
    std::vector<FileFilter> filters;   // 仅 OpenFile / SaveFile 生效；空 = 只有「所有文件」
    std::wstring initialDir;           // 空 = 用户主目录
    std::wstring title;                // 空 = 按 mode 取默认标题
    float width = 0.f;                 // 窗口宽度（DIP），0 = 默认 860；小于可用值即可，过大会被系统钳制
    float height = 0.f;                // 窗口高度（DIP），0 = 默认 600
    std::wstring defaultName;          // 仅 SaveFile 生效：默认文件名（如 L"export.png"）
    bool confirmOverwrite = true;      // 仅 SaveFile 生效：目标文件已存在时提示覆盖确认
};

// 同步接口：内部开一个属主窗口的子窗口并跑嵌套帧循环，界面照常出帧、照常响应输入；
// 取消或窗口被关掉都返回空 vector。必须在事件回调里调用（按钮点击、快捷键、菜单命令），
// 在帧回调里调用、或已经有一层对话框在跑时直接返回空并记日志。
std::vector<std::wstring> showFileDialog(const FileDialogOptions& options);

}  // namespace el::ui
