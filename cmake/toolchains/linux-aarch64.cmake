# Linux ARM64 (aarch64) 交叉编译工具链文件 —— 给 Linux 宿主用（发行版 aarch64-linux-gnu-*），
# 或在必须与系统 libstdc++ 同 ABI（要链第三方 C++ 库）时用；Windows 宿主的交叉请走 zig-aarch64.cmake。
#
# Windows 宿主：通过环境变量或 CMake 变量 EL_CROSS_ROOT 指定交叉根目录（也可将工具链加入 PATH 并单独设 EL_ARM64_SYSROOT）
#   <EL_CROSS_ROOT>/arm-gcc/<版本>/bin/aarch64-none-linux-gnu-gcc.exe   Arm GNU Toolchain（mingw 宿主版）
#   <EL_CROSS_ROOT>/sysroot/<名字>/                                     目标设备导出的 sysroot（默认 ubuntu2404-arm64）
#   <EL_CROSS_ROOT>/pkgconf/<版本>/pkgconf.exe
#   cmake --preset cross-linux-arm64-release
#
# Linux 宿主：EL_ARM64_SYSROOT=<sysroot> cmake --preset linux-arm64-release
#   或宿主机直接装好 :arm64 多架构开发包，此时无需任何变量

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(_el_windows FALSE)
if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
  set(_el_windows TRUE)
endif()
set(_el_exe "")
if (_el_windows)
  set(_el_exe ".exe")
endif()

# 编译器三元前缀：发行版工具链是 aarch64-linux-gnu，Arm 官方 Windows 版是 aarch64-none-linux-gnu
if ("$ENV{EL_CROSS_PREFIX}" STREQUAL "")
  if (_el_windows)
    set(_el_prefix "aarch64-none-linux-gnu")
  else()
    set(_el_prefix "aarch64-linux-gnu")
  endif()
else()
  set(_el_prefix "$ENV{EL_CROSS_PREFIX}")
endif()

set(_el_root "${EL_CROSS_ROOT}")
if ("${_el_root}" STREQUAL "" AND NOT "$ENV{EL_CROSS_ROOT}" STREQUAL "")
  set(_el_root "$ENV{EL_CROSS_ROOT}")
endif()
if (NOT "${_el_root}" STREQUAL "")
  file(TO_CMAKE_PATH "${_el_root}" _el_root)
endif()

set(_el_bindir "")
if (_el_windows)
  set(_el_toolchains "")
  if (NOT "${_el_root}" STREQUAL "")
    file(GLOB _el_toolchains "${_el_root}/arm-gcc/*")
  endif()
  if (_el_toolchains)
    list(SORT _el_toolchains)
    list(GET _el_toolchains -1 _el_toolchain)
    set(CMAKE_C_COMPILER "${_el_toolchain}/bin/${_el_prefix}-gcc${_el_exe}")
    set(CMAKE_CXX_COMPILER "${_el_toolchain}/bin/${_el_prefix}-g++${_el_exe}")
    set(_el_bindir "${_el_toolchain}/bin")
  else()
    find_program(_el_gcc_path "${_el_prefix}-gcc${_el_exe}")
    if (_el_gcc_path)
      get_filename_component(_el_bindir "${_el_gcc_path}" DIRECTORY)
      set(CMAKE_C_COMPILER "${_el_bindir}/${_el_prefix}-gcc${_el_exe}")
      set(CMAKE_CXX_COMPILER "${_el_bindir}/${_el_prefix}-g++${_el_exe}")
    else()
      message(FATAL_ERROR "找不到 ARM64 交叉工具链：请设置 EL_CROSS_ROOT（包含 arm-gcc/<版本>/bin），或将 ${_el_prefix}-gcc 加入 PATH")
    endif()
  endif()
endif()

if ("${CMAKE_C_COMPILER}" STREQUAL "")
  set(CMAKE_C_COMPILER ${_el_prefix}-gcc${_el_exe})
  set(CMAKE_CXX_COMPILER ${_el_prefix}-g++${_el_exe})
endif()

set(CMAKE_AR ${_el_prefix}-ar${_el_exe} CACHE FILEPATH "ARM64 archiver")

# -flto 的对象需要 gcc-ar / gcc-ranlib 建符号索引，普通 ar 生成的归档在链接期会缺符号
find_program(_el_gcc_ar ${_el_prefix}-gcc-ar${_el_exe} HINTS "${_el_bindir}")
find_program(_el_gcc_ranlib ${_el_prefix}-gcc-ranlib${_el_exe} HINTS "${_el_bindir}")
if (_el_gcc_ar)
  set(CMAKE_AR "${_el_gcc_ar}" CACHE FILEPATH "ARM64 LTO archiver" FORCE)
endif()
if (_el_gcc_ranlib)
  set(CMAKE_RANLIB "${_el_gcc_ranlib}" CACHE FILEPATH "ARM64 LTO ranlib" FORCE)
endif()

# Ninja：优先取 EL_NINJA，其次 PATH，Windows 下按系统环境变量探测 VS 内置 Ninja
if ("${CMAKE_MAKE_PROGRAM}" STREQUAL "")
  if (NOT "$ENV{EL_NINJA}" STREQUAL "")
    set(CMAKE_MAKE_PROGRAM "$ENV{EL_NINJA}" CACHE FILEPATH "Ninja")
  else()
    find_program(_el_ninja_path NAMES ninja ninja.exe)
    if (_el_ninja_path)
      set(CMAKE_MAKE_PROGRAM "${_el_ninja_path}" CACHE FILEPATH "Ninja")
    elseif (_el_windows)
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

# sysroot：优先 EL_ARM64_SYSROOT，Windows 下再从 EL_CROSS_ROOT 推导
set(_el_sysroot "${EL_ARM64_SYSROOT}")
if ("${_el_sysroot}" STREQUAL "" AND NOT "$ENV{EL_ARM64_SYSROOT}" STREQUAL "")
  set(_el_sysroot "$ENV{EL_ARM64_SYSROOT}")
endif()
if ("${_el_sysroot}" STREQUAL "" AND _el_windows AND NOT "${_el_root}" STREQUAL "")
  set(_el_sysroot "${_el_root}/sysroot/ubuntu2404-arm64")
endif()
if (NOT "${_el_sysroot}" STREQUAL "")
  file(TO_CMAKE_PATH "${_el_sysroot}" _el_sysroot)
endif()

if (NOT "${_el_sysroot}" STREQUAL "" AND EXISTS "${_el_sysroot}")
  set(CMAKE_SYSROOT "${_el_sysroot}")
  # pkg-config 的搜索路径分隔符随宿主变化：Windows 用分号
  set(_el_pathsep ":")
  if (_el_windows)
    set(_el_pathsep ";")
  endif()
  set(ENV{PKG_CONFIG_DIR} "")
  set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CMAKE_SYSROOT}")
  set(ENV{PKG_CONFIG_LIBDIR}
    "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig${_el_pathsep}${CMAKE_SYSROOT}/usr/lib/pkgconfig${_el_pathsep}${CMAKE_SYSROOT}/usr/share/pkgconfig")
endif()

# Windows 宿主的 pkgconf：共享环境里自带，需要关掉它按 .pc 位置猜 prefix 的行为
if (_el_windows AND "${PKG_CONFIG_EXECUTABLE}" STREQUAL "")
  if (NOT "$ENV{EL_PKG_CONFIG}" STREQUAL "")
    set(PKG_CONFIG_EXECUTABLE "$ENV{EL_PKG_CONFIG}" CACHE FILEPATH "pkg-config 可执行文件")
  elseif (NOT "${_el_root}" STREQUAL "")
    file(GLOB _el_pkgconfs "${_el_root}/pkgconf/*/pkgconf.exe")
    if (_el_pkgconfs)
      list(SORT _el_pkgconfs)
      list(GET _el_pkgconfs -1 _el_pkgconf)
      set(PKG_CONFIG_EXECUTABLE "${_el_pkgconf}" CACHE FILEPATH "pkg-config 可执行文件")
    endif()
  endif()
  set(ENV{PKG_CONFIG_DONT_DEFINE_PREFIX} "1")
endif()

# Debian multiarch 布局的 sysroot 喂给通用交叉工具链时，startfile 与多架构头文件都不在默认搜索路径里
if (_el_windows AND NOT "${CMAKE_SYSROOT}" STREQUAL "")
  set(_el_multiarch "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu")
  set(_el_multiarch_flags
    "-B${_el_multiarch}/ -I${CMAKE_SYSROOT}/usr/include/aarch64-linux-gnu -Wl,-rpath-link,${_el_multiarch}")
  set(CMAKE_C_FLAGS_INIT "${CMAKE_C_FLAGS_INIT} ${_el_multiarch_flags}")
  set(CMAKE_CXX_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT} ${_el_multiarch_flags}")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
