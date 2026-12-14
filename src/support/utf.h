// UTF-8 ↔ std::wstring 编解码与 locale 无关文件路径构造（Windows UTF-16 / Linux UTF-32）。
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace el::detail {

std::wstring utf8ToWide(std::string_view utf8);
std::string wideToUtf8(std::wstring_view wide);

// 构造文件系统路径：Linux 下始终经 UTF-8 构造，避免默认 C locale 对中文路径抛 EILSEQ
std::filesystem::path pathFromWide(std::wstring_view wide);
std::filesystem::path pathFromUtf8(std::string_view utf8);

}  // namespace el::detail
