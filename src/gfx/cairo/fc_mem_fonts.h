// Linux Fontconfig + Pango 进程私有内存字体注册助手。
// 仅限 Linux 图形后端（el_gfx_cairo / el_gfx_vulkan）内部包含。
#pragma once

#include <cstdint>

namespace el::detail {

// 同步进程内新登记的内存字体到 Fontconfig 与默认 PangoFontMap；若有更新返回 true
bool syncFcMemoryFonts(uint32_t& syncedGen);

}  // namespace el::detail
