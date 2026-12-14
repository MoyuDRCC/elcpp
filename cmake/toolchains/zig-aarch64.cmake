# Linux aarch64 交叉编译工具链文件（zig cc / zig c++，自带 glibc 与 C++20 标准库）
#
# Windows 宿主：通过环境变量或 CMake 变量 EL_CROSS_ROOT 指定交叉根目录（也可将 zig 加入 PATH 并单独设 EL_ARM64_SYSROOT）
#   <EL_CROSS_ROOT>/zig/<版本>/zig.exe          编译器
#   <EL_CROSS_ROOT>/sysroot/bullseye-arm64/     目标系统库与头（glibc 2.31，UOS / 麒麟 arm64）
#   <EL_CROSS_ROOT>/pkgconf/<版本>/pkgconf.exe  交叉 pkg-config（可选）
#   cmake --preset cross-linux-arm64-release / cross-linux-arm64-sdk
#
# 该文件只用于 Windows 宿主：Linux 宿主用 linux-aarch64.cmake（发行版 aarch64-linux-gnu-*），不走交叉。

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(_el_root "${EL_CROSS_ROOT}")
if ("${_el_root}" STREQUAL "" AND NOT "$ENV{EL_CROSS_ROOT}" STREQUAL "")
  set(_el_root "$ENV{EL_CROSS_ROOT}")
endif()
if (NOT "${_el_root}" STREQUAL "")
  file(TO_CMAKE_PATH "${_el_root}" _el_root)
endif()

set(_el_zig "")
if (NOT "${_el_root}" STREQUAL "")
  file(GLOB _el_zigs "${_el_root}/zig/*")
  if (_el_zigs)
    list(SORT _el_zigs)
    list(GET _el_zigs -1 _el_zig_dir)
    if (EXISTS "${_el_zig_dir}/zig.exe")
      set(_el_zig "${_el_zig_dir}/zig.exe")
    endif()
  endif()
endif()
if ("${_el_zig}" STREQUAL "")
  find_program(_el_zig NAMES zig zig.exe)
endif()
if (NOT _el_zig)
  message(FATAL_ERROR "找不到 zig：请设置环境变量或 CMake 变量 EL_CROSS_ROOT（包含 zig/<版本>/zig.exe），或将 zig 加入 PATH")
endif()

set(_el_sysroot "${EL_ARM64_SYSROOT}")
if ("${_el_sysroot}" STREQUAL "" AND NOT "$ENV{EL_ARM64_SYSROOT}" STREQUAL "")
  set(_el_sysroot "$ENV{EL_ARM64_SYSROOT}")
endif()
if ("${_el_sysroot}" STREQUAL "" AND NOT "${_el_root}" STREQUAL "")
  set(_el_sysroot "${_el_root}/sysroot/bullseye-arm64")
endif()
if (NOT "${_el_sysroot}" STREQUAL "")
  file(TO_CMAKE_PATH "${_el_sysroot}" _el_sysroot)
endif()
if ("${_el_sysroot}" STREQUAL "" OR NOT EXISTS "${_el_sysroot}")
  message(FATAL_ERROR "找不到 Linux ARM64 sysroot：${_el_sysroot}（请设置 EL_ARM64_SYSROOT 或 EL_CROSS_ROOT）")
endif()

# bullseye 的 glibc 是 2.31；三元组带版本号，zig 才会按该版本挑选符号版本
set(_el_target "aarch64-linux-gnu.2.31")
set(_el_target_flags "-target ${_el_target} --sysroot=${_el_sysroot}")

set(CMAKE_C_COMPILER "${_el_zig}" CACHE FILEPATH "zig cc")
set(CMAKE_CXX_COMPILER "${_el_zig}" CACHE FILEPATH "zig c++")
set(CMAKE_C_COMPILER_ARG1 "cc")
set(CMAKE_CXX_COMPILER_ARG1 "c++")
set(CMAKE_C_FLAGS_INIT "${_el_target_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_el_target_flags} -std=c++20")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_el_target_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_el_target_flags}")

# 归档走 zig ar：CMake 默认的 "<ar> qc" 拼不出 "zig ar qc"；EL_AR_SUBCOMMAND 供 ar -M 合并静态库用
set(CMAKE_AR "${_el_zig}" CACHE FILEPATH "zig ar")
set(CMAKE_RANLIB "${_el_zig}" CACHE FILEPATH "zig ranlib")
set(EL_AR_SUBCOMMAND "ar" CACHE STRING "归档器前置子命令")
foreach(_el_lang C CXX)
  set(CMAKE_${_el_lang}_ARCHIVE_CREATE "${_el_zig} ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${_el_lang}_ARCHIVE_APPEND "${_el_zig} ar q <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${_el_lang}_ARCHIVE_FINISH "${_el_zig} ranlib <TARGET>")
endforeach()

# Ninja：优先取 EL_NINJA，其次 PATH，最后按系统环境变量探测 VS 内置 Ninja
if ("${CMAKE_MAKE_PROGRAM}" STREQUAL "")
  if (NOT "$ENV{EL_NINJA}" STREQUAL "")
    set(CMAKE_MAKE_PROGRAM "$ENV{EL_NINJA}" CACHE FILEPATH "Ninja")
  else()
    find_program(_el_ninja_path NAMES ninja ninja.exe)
    if (_el_ninja_path)
      set(CMAKE_MAKE_PROGRAM "${_el_ninja_path}" CACHE FILEPATH "Ninja")
    else()
      set(_el_ninjas "")
      set(_el_pf_x86_var "ProgramFiles(x86)")
      foreach(_el_pf IN ITEMS "$ENV{ProgramW6432}" "$ENV{ProgramFiles}" "$ENV{${_el_pf_x86_var}}")
        if (NOT "${_el_pf}" STREQUAL "")
          file(TO_CMAKE_PATH "${_el_pf}" _el_pf_norm)
          file(GLOB _el_pf_ninjas "${_el_pf_norm}/Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe")
          list(APPEND _el_ninjas ${_el_pf_ninjas})
        endif()
      endforeach()
      if (_el_ninjas)
        list(SORT _el_ninjas)
        list(GET _el_ninjas -1 _el_ninja)
        set(CMAKE_MAKE_PROGRAM "${_el_ninja}" CACHE FILEPATH "Ninja")
      endif()
    endif()
  endif()
endif()

# bullseye 的 .pc 依赖链（xcb-shm / uuid / pthread-stubs 等）没有随 sysroot 进来，
# 因此这条工具链不用 pkg-config，依赖交给 cmake/el_linux_deps.cmake 在 sysroot 里 find_path/find_library
set(PKG_CONFIG_EXECUTABLE "" CACHE FILEPATH "交叉环境不使用 pkg-config")

set(CMAKE_FIND_ROOT_PATH "${_el_sysroot}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# sysroot 的库在 usr/lib/aarch64-linux-gnu（多架构目录），find_library 需要这条提示
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)
set(CMAKE_LIBRARY_PATH "${_el_sysroot}/usr/lib/aarch64-linux-gnu;${_el_sysroot}/lib/aarch64-linux-gnu")
set(CMAKE_INCLUDE_PATH "${_el_sysroot}/usr/include")