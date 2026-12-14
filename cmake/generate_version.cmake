# 每次构建自动生成 yy.mmdd.hhmm 版本号（仅在内容变化时更新文件，同一分钟内零重编）
# 参数:
#   -DOUT_DIR=<generated dir>
#   [-DEL_VERSION_OVERRIDE=yy.mmdd.hhmm]

if (NOT DEFINED OUT_DIR OR OUT_DIR STREQUAL "")
  message(FATAL_ERROR "generate_version.cmake: OUT_DIR is required")
endif()

if (DEFINED EL_VERSION_OVERRIDE AND NOT EL_VERSION_OVERRIDE STREQUAL "")
  if (NOT EL_VERSION_OVERRIDE MATCHES "^([0-9][0-9])\\.([0-9][0-9][0-9][0-9])\\.([0-9][0-9][0-9][0-9])$")
    message(FATAL_ERROR "EL_VERSION_OVERRIDE must match yy.mmdd.hhmm, got: ${EL_VERSION_OVERRIDE}")
  endif()
  set(EL_VER_YY "${CMAKE_MATCH_1}")
  set(EL_VER_MMDD "${CMAKE_MATCH_2}")
  set(EL_VER_HHMM "${CMAKE_MATCH_3}")
else()
  string(TIMESTAMP EL_VER_YY "%y")
  string(TIMESTAMP EL_VER_MMDD "%m%d")
  string(TIMESTAMP EL_VER_HHMM "%H%M")
endif()

set(EL_VERSION_STRING "${EL_VER_YY}.${EL_VER_MMDD}.${EL_VER_HHMM}")

# 去掉前导零供 C++ 整型字面量使用，防止 08xx / 09xx 被当作非法八进制字面量
string(REGEX REPLACE "^0+([0-9])" "\\1" EL_VERSION_MAJOR "${EL_VER_YY}")
string(REGEX REPLACE "^0+([0-9])" "\\1" EL_VERSION_MINOR "${EL_VER_MMDD}")
string(REGEX REPLACE "^0+([0-9])" "\\1" EL_VERSION_PATCH "${EL_VER_HHMM}")

file(MAKE_DIRECTORY "${OUT_DIR}/include/el")

# 辅助函数：内容未变时不写盘，避免同一分钟内重复触发编译
function(_el_write_if_changed path content)
  if (EXISTS "${path}")
    file(READ "${path}" _old)
    if (_old STREQUAL "${content}")
      return()
    endif()
  endif()
  file(WRITE "${path}" "${content}")
endfunction()

set(_hdr_content
"// 由构建系统自动生成，请勿手动修改。
// 版本格式：yy.mmdd.hhmm（每次构建自动刷新）
#pragma once

#define EL_VERSION_MAJOR ${EL_VERSION_MAJOR}
#define EL_VERSION_MINOR ${EL_VERSION_MINOR}
#define EL_VERSION_PATCH ${EL_VERSION_PATCH}
#define EL_VERSION_STRING \"${EL_VERSION_STRING}\"
#define EL_VERSION_WSTRING L\"${EL_VERSION_STRING}\"
")

set(_cpp_content
"// 由构建系统自动生成，请勿手动修改。
#include \"el/version.h\"

namespace el {

Version version() noexcept {
    return Version{ ${EL_VERSION_MAJOR}, ${EL_VERSION_MINOR}, ${EL_VERSION_PATCH}, \"${EL_VERSION_STRING}\", L\"${EL_VERSION_STRING}\" };
}

const char* versionString() noexcept {
    return \"${EL_VERSION_STRING}\";
}

const wchar_t* versionWString() noexcept {
    return L\"${EL_VERSION_STRING}\";
}

}  // namespace el
")

set(_cmake_content
"# 由构建系统自动生成，供 install/SDK 导出脚本读取当前构建版本号
set(EL_VERSION_STRING \"${EL_VERSION_STRING}\")
set(EL_VERSION_MAJOR \"${EL_VERSION_MAJOR}\")
set(EL_VERSION_MINOR \"${EL_VERSION_MINOR}\")
set(EL_VERSION_PATCH \"${EL_VERSION_PATCH}\")
")

_el_write_if_changed("${OUT_DIR}/include/el/build_version.h" "${_hdr_content}")
_el_write_if_changed("${OUT_DIR}/el_version_stamp.cpp" "${_cpp_content}")
_el_write_if_changed("${OUT_DIR}/el_version.cmake" "${_cmake_content}")
