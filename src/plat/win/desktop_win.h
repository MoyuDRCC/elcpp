// Win32 桌面原生集成内部声明：图片剪贴板、OLE 文件拖出、系统气泡通知。
#pragma once

#include "el/plat/platform.h"
#include "plat_win_internal.h"

#include <string>
#include <string_view>
#include <vector>

namespace elc {

std::wstring winReadClipboardText(HWND owner);
void winWriteClipboardText(HWND owner, std::wstring_view text);
void winWriteClipboardTextConcealed(HWND owner, std::wstring_view text);
bool winHasClipboardText();
bool winHasClipboardImage();
el::ClipboardImage winReadClipboardImage(HWND owner);
bool winWriteClipboardImage(HWND owner, const el::ClipboardImage& image);
bool winHasClipboardFiles();
std::vector<std::wstring> winReadClipboardFiles(HWND owner);
bool winClipboardHasOfficeRichFormat();
bool winShowSystemNotification(HWND owner, const el::SystemNotification& notice);
bool winStartFileDrag(const std::vector<std::wstring>& paths);
void winShutdownDesktop();

}  // namespace elc
