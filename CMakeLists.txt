cmake_minimum_required(VERSION 3.25)
if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
endif()
project(elcpp CXX)

include(CheckIncludeFileCXX)

# 演示程序与 token 生成工具的构建开关（EX-0）：上层应用只用框架时关掉它，不生成 el_demo / gen_tokens
option(EL_BUILD_DEMOS "构建演示程序 el_demo 与 token 生成工具 gen_tokens" ON)
# Release 全程序优化：源码嵌入可开启以压体积；导出可分发静态 SDK 时请关闭以保证跨编译器小版本兼容
option(EL_ENABLE_LTCG "Release 启用 LTCG / LTO" ON)
# 独立二进制静态 SDK（合并单库 + cmake --install 导出）：顶层构建默认开启，嵌入子目录默认关闭
option(EL_BUILD_SDK "构建并导出二进制静态 SDK（el_sdk 与 install 规则）" ${PROJECT_IS_TOP_LEVEL})
# 轻量自研 Vulkan 图形后端（默认启用零外部 SDK 依赖，运行期按 --backend vulkan / EL_BACKEND=vulkan 动态加载）
option(EL_ENABLE_VULKAN "构建轻量自研 Vulkan 图形后端 (el_gfx_vulkan)" ON)
# 内置 KaTeX 原生数学公式引擎（零外部依赖，关闭时不编译 el_math 且不内嵌 20 套 TTF 字体）
option(EL_ENABLE_MATH "构建内置 KaTeX 数学公式引擎 (el_math)" ON)
# 内置原生 Mermaid 图表引擎（纯 C++20，零外部依赖，支持与 el_math 联动渲染 $$...$$ 公式）
option(EL_ENABLE_MERMAID "构建内置原生 Mermaid 图表引擎 (el_mermaid)" ON)
# 内置原生复合有向节点图引擎（纯 C++20，零 UI / 零平台头，驱动 NodeGraph / MiniMap）
option(EL_ENABLE_GRAPH "构建内置原生节点图引擎 (el_graph)" ON)
# 内置原生 Markdown 渲染引擎（纯 C++20，零外部依赖，支持 GFM / LaTeX / Mermaid / 流式增量渲染）
option(EL_ENABLE_MARKDOWN "构建内置原生 Markdown 渲染引擎 (el_markdown)" ON)
# 内置原生 Terminal 终端引擎（纯 C++20，零外部依赖，VT500 / SGR / 双缓冲 / Reflow）
option(EL_ENABLE_TERMINAL "构建内置原生 Terminal 终端引擎 (el_terminal)" ON)
# 内置原生 CodeEditor 代码编辑器引擎（纯 C++20，零外部依赖，对标 CodeMirror 6 核心架构）
option(EL_ENABLE_EDITOR "构建内置原生 CodeEditor 代码编辑器引擎 (el_editor)" ON)
# 内置纯 C++20 多语言代码格式化引擎（零 UI / 零 editor 依赖）
option(EL_ENABLE_FORMAT "构建内置原生代码格式化引擎 (el_format)" ON)
# 内置原生 DockSpace 递归分栏与浮窗布局引擎（纯 C++20，零外部依赖）
option(EL_ENABLE_DOCK "构建内置原生 DockSpace 分栏停靠引擎 (el_dock)" ON)
# 内置原生 Spreadsheet 虚拟二维电子表格与 CSV/TSV 引擎（纯 C++20，零外部依赖）
option(EL_ENABLE_SPREADSHEET "构建内置原生 Spreadsheet 虚拟电子表格引擎 (el_spreadsheet)" ON)
# 内置原生 Word (.docx) 文档引擎（纯 C++20，零外部依赖，共享 el_ooxml 底座）
option(EL_ENABLE_DOCX "构建内置原生 Word (.docx) 文档解析与预览引擎 (el_docx)" ON)
# 内置原生 PowerPoint (.pptx) 演示文稿引擎（纯 C++20，零外部依赖，共享 el_ooxml 底座）
option(EL_ENABLE_PPTX "构建内置原生 PowerPoint (.pptx) 解析与预览引擎 (el_pptx)" ON)
# 内置原生 PDF 阅读引擎（动态加载 pdfium.dll/libpdfium.so + 内置矢量回退后端，零编译期外部依赖）
option(EL_ENABLE_PDF "构建内置原生 PDF 阅读引擎 (el_pdf)" ON)
# 内置原生 WebView 宿主接缝（动态加载 WebView2/WebKitGTK + Airspace 自动避让，零编译期外部依赖）
option(EL_ENABLE_WEBVIEW "构建内置原生 WebView 宿主模块 (el_webview)" ON)
# 内置系统服务扩展模块（异步目录监控 / 无 TTY 子进程管道 / 本地 IPC / 线程池）
option(EL_ENABLE_SYS "构建系统服务扩展模块 (el_sys)" ON)
# 内嵌 DevTools Inspector（Release 默认关闭，零字节剔除）
option(EL_ENABLE_INSPECTOR "构建内嵌 DevTools Inspector (el_devtools)" OFF)
# 跨进程 / AI Agent 本机 LocalPipe 自动化协议与 el_auto CLI（Release 默认关闭，零字节剔除）
option(EL_ENABLE_AUTOMATION "构建本机命名管道自动化协议 (el_automation + el_auto)" OFF)
# 可选：手动覆盖版本号（格式 yy.mmdd.hhmm），留空则每次构建自动按本地时间生成
set(EL_VERSION_OVERRIDE "" CACHE STRING "可选版本号覆盖（格式 yy.mmdd.hhmm，留空则每次构建自动生成）")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---- 按编译器分流编译与链接选项 ----
# 内部禁用 RTTI 标志仅通过 PRIVATE el_internal_flags 施加于框架自身目标，不向外部消费者泄漏 /GR- / -fno-rtti
add_library(el_internal_flags INTERFACE)
if (MSVC)
  # /utf-8 保证中文字面量与注释不乱码；/GR- 关 RTTI（D8）隔离在 el_internal_flags 内
  add_compile_options(/utf-8 /W4 /permissive- /EHsc /MP)
  target_compile_options(el_internal_flags INTERFACE /GR-)
  add_compile_options($<$<CONFIG:Release>:/Os>)
  if (EL_ENABLE_LTCG)
    add_compile_options($<$<CONFIG:Release>:/GL>)
    add_link_options($<$<CONFIG:Release>:/LTCG>)
  endif()
  add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
  # 32 位进程默认只有 2GB 地址空间：开 LARGEADDRESSAWARE 让 WOW64 下能用满 4GB。
  if (CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_link_options(/LARGEADDRESSAWARE)
  endif()
  add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  # 开发期崩溃定位需要 MAP 文件（配合 EL_CRASH_TRACE）；发布产物不带
  set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} /MAP")
elseif (UNIX AND NOT APPLE)
  add_compile_options(
    -Wall -Wextra -Wno-missing-field-initializers
    -fPIC
    -Wtype-limits
  )
  target_compile_options(el_internal_flags INTERFACE -fno-rtti)
  if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
  endif()
  add_compile_options($<$<CONFIG:Release>:-Os> $<$<CONFIG:Release>:-ffunction-sections> $<$<CONFIG:Release>:-fdata-sections>)
  if (EL_ENABLE_LTCG)
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      add_compile_options($<$<CONFIG:Release>:-flto=auto>)
      add_link_options($<$<CONFIG:Release>:-flto=auto>)
    else()
      add_compile_options($<$<CONFIG:Release>:-flto>)
      add_link_options($<$<CONFIG:Release>:-flto>)
    endif()
  endif()
  add_link_options($<$<CONFIG:Release>:-Wl,--gc-sections> -Wl,--as-needed)
else()
  message(FATAL_ERROR "elcpp 当前仅支持 Windows (MSVC) 与 Linux (GCC/Clang)")
endif()

set(EL_WARNING_FLAGS "")
set(EL_EXPORTS "")

# ---- 构建期自动版本号（yy.mmdd.hhmm） ----
set(EL_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(EL_VERSION_CPP "${EL_GENERATED_DIR}/el_version_stamp.cpp")
set(EL_VERSION_HEADER "${EL_GENERATED_DIR}/include/el/build_version.h")
set(EL_VERSION_CMAKE "${EL_GENERATED_DIR}/el_version.cmake")
set(EL_VERSION_SENTINEL "${EL_GENERATED_DIR}/el_version.always")
set(EL_CONFIG_HEADER "${EL_GENERATED_DIR}/include/el/config.h")

set(_el_cfg_lines "// 构建期生成的模块裁剪配置头。\n#pragma once\n")
foreach(_el_mod IN ITEMS MATH MERMAID GRAPH MARKDOWN TERMINAL EDITOR FORMAT DOCK SPREADSHEET DOCX PPTX PDF WEBVIEW SYS)
  if (NOT EL_ENABLE_${_el_mod})
    string(APPEND _el_cfg_lines "#ifndef EL_NO_${_el_mod}\n#define EL_NO_${_el_mod} 1\n#endif\n")
  endif()
endforeach()
if (EL_ENABLE_INSPECTOR)
  string(APPEND _el_cfg_lines "#ifndef EL_ENABLE_INSPECTOR\n#define EL_ENABLE_INSPECTOR 1\n#endif\n")
endif()
if (EL_ENABLE_AUTOMATION)
  string(APPEND _el_cfg_lines "#ifndef EL_ENABLE_AUTOMATION\n#define EL_ENABLE_AUTOMATION 1\n#endif\n")
endif()
file(CONFIGURE OUTPUT "${EL_CONFIG_HEADER}" CONTENT "${_el_cfg_lines}" NEWLINE_STYLE LF)
unset(_el_cfg_lines)

execute_process(
  COMMAND "${CMAKE_COMMAND}"
    "-DOUT_DIR=${EL_GENERATED_DIR}"
    "-DEL_VERSION_OVERRIDE=${EL_VERSION_OVERRIDE}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/generate_version.cmake"
  RESULT_VARIABLE _el_ver_rc
)
if (NOT _el_ver_rc EQUAL 0)
  message(FATAL_ERROR "生成 elcpp 版本文件失败")
endif()

if (CMAKE_GENERATOR MATCHES "Visual Studio")
  add_custom_target(el_version_stamp
    COMMAND "${CMAKE_COMMAND}"
      "-DOUT_DIR=${EL_GENERATED_DIR}"
      "-DEL_VERSION_OVERRIDE=${EL_VERSION_OVERRIDE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/generate_version.cmake"
    COMMENT "刷新 elcpp 构建版本号 (yy.mmdd.hhmm)"
    VERBATIM
  )
else()
  add_custom_command(
    OUTPUT "${EL_VERSION_SENTINEL}" "${EL_VERSION_CPP}" "${EL_VERSION_HEADER}" "${EL_VERSION_CMAKE}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/generate_version.cmake"
    COMMAND "${CMAKE_COMMAND}"
      "-DOUT_DIR=${EL_GENERATED_DIR}"
      "-DEL_VERSION_OVERRIDE=${EL_VERSION_OVERRIDE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/generate_version.cmake"
    COMMENT "刷新 elcpp 构建版本号 (yy.mmdd.hhmm)"
    VERBATIM
  )
endif()

# ---- 接口层（header-only，含四个接缝） ----
add_library(el_iface INTERFACE)
target_include_directories(el_iface INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${EL_GENERATED_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
if (EL_ENABLE_INSPECTOR)
  target_compile_definitions(el_iface INTERFACE EL_ENABLE_INSPECTOR=1)
endif()
if (EL_ENABLE_AUTOMATION)
  target_compile_definitions(el_iface INTERFACE EL_ENABLE_AUTOMATION=1)
endif()

# ---- 支撑库（JSON 解析 + UTF 编解码 + 轻量系统原语）：内核与 token 生成工具共用，不含任何 UI 依赖 ----
if (WIN32)
  set(EL_OS_COMPAT_SRC src/support/os_compat_win.cpp)
else()
  set(EL_OS_COMPAT_SRC src/support/os_compat_posix.cpp)
endif()
if (WIN32)
  set(EL_FS_SRC src/support/fs_win.cpp)
else()
  set(EL_FS_SRC src/support/fs_posix.cpp)
endif()
add_library(el_support STATIC
  src/support/json.cpp
  src/support/utf.cpp
  src/support/undo_stack.cpp
  ${EL_FS_SRC}          # 文件系统抽象（06 §10）：两平台各一份实现
  ${EL_OS_COMPAT_SRC}
)
# fs_win 用 SHGetKnownFolderPath 取"桌面/文档/图片/下载"（中文系统上这些目录是本地化名字）
target_link_libraries(el_support PUBLIC el_iface
  $<$<PLATFORM_ID:Windows>:shell32>
  $<$<PLATFORM_ID:Windows>:ole32>
  $<$<PLATFORM_ID:Windows>:uuid>)
target_link_libraries(el_support PRIVATE el_internal_flags)
target_include_directories(el_support PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/support>)

# ---- 运行时内核 ----
add_library(el_core STATIC
  ${EL_VERSION_CPP}
  src/core/modifier.cpp
  src/core/path.cpp
  src/core/composer.cpp
  src/core/drag.cpp
  src/core/tree.cpp
  src/core/layout.cpp
  src/core/input.cpp
  src/core/shortcut.cpp
  src/core/text_select.cpp
  src/core/runtime.cpp
  src/core/a11y.cpp
  src/core/theme.cpp
  src/core/templates.cpp
  src/core/animation.cpp
  src/core/log.cpp
)
if (EL_ENABLE_INSPECTOR OR EL_ENABLE_AUTOMATION)
  target_sources(el_core PRIVATE src/core/debug_bridge.cpp)
endif()
target_link_libraries(el_core PUBLIC el_iface el_support)
target_link_libraries(el_core PRIVATE el_internal_flags)
if (TARGET el_version_stamp)
  add_dependencies(el_core el_version_stamp)
endif()

# ---- 内置矢量图标集（只构造 Path，后端无关；每个分类一个 TU + 一张名字表） ----
add_library(el_gfx_icons STATIC
  src/gfx/icons/icon_shape.cpp
  src/gfx/icons/icon_registry.cpp
  src/gfx/icons/duotone_icons.cpp
  src/gfx/icons/duotone_icons_data.cpp
  src/gfx/icons/icons_basic.cpp
  src/gfx/icons/icons_nav.cpp
  src/gfx/icons/icons_status.cpp
  src/gfx/icons/icons_layout.cpp
  src/gfx/icons/icons_files.cpp
  src/gfx/icons/icons_actions.cpp
  src/gfx/icons/icons_dev.cpp
  src/gfx/icons/icons_media.cpp
  src/gfx/icons/icons_account.cpp
)
target_link_libraries(el_gfx_icons PUBLIC el_iface)
target_link_libraries(el_gfx_icons PRIVATE el_internal_flags)
target_include_directories(el_gfx_icons PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/icons>)

# ---- 图形后端共享算法（9-slice 柔化阴影、内存字体登记表、静态 SVG 矢量解析与多帧 GIF 解码，三后端共用） ----
add_library(el_gfx_common STATIC
  src/gfx/common/shadow_blur.cpp
  src/gfx/common/font_registry.cpp
  src/gfx/common/svg_doc.cpp
  src/gfx/common/gif_decoder.cpp
)
target_link_libraries(el_gfx_common PUBLIC el_iface)
target_link_libraries(el_gfx_common PRIVATE el_internal_flags)
target_include_directories(el_gfx_common PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/common>)
target_include_directories(el_gfx_common PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/stb)

# ---- 平台与图形后端 ----
if (WIN32)
  add_library(el_gfx_memfonts STATIC src/gfx/d2d/dwrite_mem_fonts.cpp)
  target_link_libraries(el_gfx_memfonts PUBLIC el_iface el_gfx_common dwrite)
  target_link_libraries(el_gfx_memfonts PRIVATE el_internal_flags)
  target_include_directories(el_gfx_memfonts PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/d2d>)

  add_library(el_gfx_d2d STATIC
    src/gfx/d2d/canvas_d2d.cpp
    src/gfx/d2d/image_store_d2d.cpp
    src/gfx/d2d/text_shaper_d2d.cpp
    src/gfx/d2d/renderer_d2d.cpp
  )
  target_link_libraries(el_gfx_d2d PUBLIC el_iface el_gfx_icons el_gfx_common el_gfx_memfonts d2d1 dxguid dwrite d3d11 dxgi dcomp windowscodecs ole32 gdi32)
  target_link_libraries(el_gfx_d2d PRIVATE el_core el_internal_flags)

  add_library(el_plat_win STATIC
    src/plat/win/a11y_win.cpp
    src/plat/win/desktop_win.cpp
    src/plat/win/dynlib_win.cpp
    $<$<BOOL:${EL_ENABLE_WEBVIEW}>:src/plat/win/webview_win.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/win/watcher_win.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/win/process_win.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/win/ipc_win.cpp>
    src/plat/win/platform_win.cpp
    src/plat/win/session_win.cpp
    src/plat/win/window_win.cpp
    src/plat/win/tray_win.cpp
    src/plat/win/pty_win.cpp
  )
  target_link_libraries(el_plat_win PUBLIC el_iface el_support user32 advapi32 dwmapi imm32 gdi32 ole32 shell32 uiautomationcore windowscodecs $<$<BOOL:${EL_ENABLE_SYS}>:ws2_32> $<$<CONFIG:Debug>:dbghelp>)
  target_link_libraries(el_plat_win PRIVATE el_internal_flags)

  set(EL_WEBVIEW2_STATIC_LIB "")
  if (EL_ENABLE_WEBVIEW)
    set(EL_WEBVIEW2_SDK_DIR "" CACHE PATH "Edge WebView2 native SDK 目录（含 include/WebView2.h 与 <arch>/WebView2LoaderStatic.lib）")
    if (NOT EL_WEBVIEW2_SDK_DIR)
      file(GLOB _el_wv2_candidates LIST_DIRECTORIES true
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2"
        "$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/*/build/native"
      )
      if (_el_wv2_candidates)
        list(SORT _el_wv2_candidates ORDER DESCENDING)
        list(GET _el_wv2_candidates 0 EL_WEBVIEW2_SDK_DIR)
      endif()
    endif()
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _el_wv2_proc)
    if (_el_wv2_proc MATCHES "^(aarch64|arm64)$")
      set(_el_wv2_arch "arm64")
    elseif (CMAKE_SIZEOF_VOID_P EQUAL 4)
      set(_el_wv2_arch "x86")
    else()
      set(_el_wv2_arch "x64")
    endif()
    set(_el_wv2_inc "${EL_WEBVIEW2_SDK_DIR}/include")
    set(_el_wv2_lib "${EL_WEBVIEW2_SDK_DIR}/${_el_wv2_arch}/WebView2LoaderStatic.lib")
    if (EXISTS "${_el_wv2_inc}/WebView2.h" AND EXISTS "${_el_wv2_lib}")
      message(STATUS "elcpp: 启用原生 Edge WebView2 SDK (${EL_WEBVIEW2_SDK_DIR}, ${_el_wv2_arch})")
      set(EL_WEBVIEW2_STATIC_LIB "${_el_wv2_lib}")
      target_include_directories(el_plat_win PRIVATE "${_el_wv2_inc}")
      target_compile_definitions(el_plat_win PRIVATE EL_HAVE_WEBVIEW2_SDK=1)
      target_link_libraries(el_plat_win PUBLIC "${_el_wv2_lib}" shlwapi version)
    else()
      message(STATUS "elcpp: 未检测到 WebView2 SDK，WebView 将使用安全降级模式")
    endif()
  endif()

  set(EL_GFX_BACKEND el_gfx_d2d)
  set(EL_PLAT_BACKEND el_plat_win)
else()
  find_package(Threads REQUIRED)
  # 本机 Linux 走 pkg-config；交叉编译没有 pkg-config 时在 sysroot 里 find_path/find_library
  include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/el_linux_deps.cmake)
  el_find_linux_deps()
  check_include_file_cxx("execinfo.h" EL_HAVE_EXECINFO)

  add_library(el_gfx_memfonts STATIC src/gfx/cairo/fc_mem_fonts.cpp)
  target_link_libraries(el_gfx_memfonts PUBLIC el_iface el_gfx_common el_deps_cairo)
  target_link_libraries(el_gfx_memfonts PRIVATE el_internal_flags)
  target_include_directories(el_gfx_memfonts PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/cairo>)

  add_library(el_gfx_cairo STATIC
    src/gfx/cairo/canvas_cairo.cpp
    src/gfx/cairo/image_store_cairo.cpp
    src/gfx/cairo/text_shaper_pango.cpp
    src/gfx/cairo/renderer_cairo.cpp
  )
  target_include_directories(el_gfx_cairo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/stb
  )
  # el_gfx_cairo 调用 el::logMessage / EL_ASSERT，显式链 PRIVATE el_core 保证 GNU ld 单遍链接顺序正确
  target_link_libraries(el_gfx_cairo PUBLIC el_iface el_gfx_icons el_gfx_common el_gfx_memfonts el_support el_deps_cairo)
  target_link_libraries(el_gfx_cairo PRIVATE el_core el_internal_flags)

  add_library(el_plat_linux STATIC
    src/plat/linux/a11y_linux.cpp
    src/plat/linux/desktop_linux.cpp
    src/plat/linux/dynlib_linux.cpp
    $<$<BOOL:${EL_ENABLE_WEBVIEW}>:src/plat/linux/webview_linux.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/linux/watcher_linux.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/linux/process_linux.cpp>
    $<$<BOOL:${EL_ENABLE_SYS}>:src/plat/linux/ipc_linux.cpp>
    src/plat/linux/platform_linux.cpp
    src/plat/linux/session_linux.cpp
    src/plat/linux/single_instance_linux.cpp
    src/plat/linux/window_linux.cpp
    src/plat/linux/icon_linux.cpp
    src/plat/linux/ime_linux.cpp
    src/plat/linux/tray_linux.cpp
    src/plat/linux/tray_xembed_linux.cpp
    src/plat/linux/pty_linux.cpp
  )
  target_include_directories(el_plat_linux PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/stb
  )
  if (EL_HAVE_EXECINFO)
    target_compile_definitions(el_plat_linux PRIVATE EL_HAVE_EXECINFO=1)
  endif()
  # XEmbed 托盘菜单自绘内部依赖 cairo/pango（PRIVATE，不向平台层消费者泄露图形依赖）
  target_link_libraries(el_plat_linux PUBLIC el_iface el_support el_deps_plat Threads::Threads ${CMAKE_DL_LIBS})
  target_link_libraries(el_plat_linux PRIVATE el_deps_cairo el_internal_flags)

  set(EL_GFX_BACKEND el_gfx_cairo)
  set(EL_PLAT_BACKEND el_plat_linux)
endif()

if (EL_ENABLE_VULKAN)
  add_library(el_gfx_vulkan STATIC
    src/gfx/vulkan/vk_loader.cpp
    src/gfx/vulkan/vk_memory.cpp
    src/gfx/vulkan/renderer_vk.cpp
    src/gfx/vulkan/surface_vk.cpp
    src/gfx/vulkan/canvas_vk.cpp
    src/gfx/vulkan/path_tess_vk.cpp
    src/gfx/vulkan/icons_vk.cpp
    src/gfx/vulkan/glyph_atlas_vk.cpp
    src/gfx/vulkan/image_store_vk.cpp
    $<$<PLATFORM_ID:Windows>:src/gfx/vulkan/text_shaper_vk_win.cpp>
    $<$<NOT:$<PLATFORM_ID:Windows>>:src/gfx/vulkan/text_shaper_vk_linux.cpp>
  )
  target_include_directories(el_gfx_vulkan PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vulkan
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/common
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/icons
    ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/stb
  )
  if (WIN32)
    target_link_libraries(el_gfx_vulkan PUBLIC el_iface el_gfx_icons el_gfx_common el_gfx_memfonts dwrite windowscodecs ole32)
  else()
    target_link_libraries(el_gfx_vulkan PUBLIC el_iface el_gfx_icons el_gfx_common el_gfx_memfonts el_support el_deps_cairo ${CMAKE_DL_LIBS})
  endif()
  target_link_libraries(el_gfx_vulkan PRIVATE el_core el_internal_flags)
endif()

# ---- KaTeX 原生数学公式引擎（纯 C++20，零平台头） ----
if (EL_ENABLE_MATH)
  add_library(el_math STATIC
    src/math/lexer.cpp
    src/math/macro_expander.cpp
    src/math/parser.cpp
    src/math/parser_env.cpp
    src/math/svg_path.cpp
    src/math/builder.cpp
    src/math/builder_constructs.cpp
    src/math/layout_paint.cpp
    src/math/generated/gen_font_metrics.cpp
    src/math/generated/gen_symbols.cpp
    src/math/generated/gen_macros.cpp
    src/math/generated/gen_svg_paths.cpp
    src/math/generated/gen_katex_fonts.cpp
  )
  target_link_libraries(el_math PUBLIC el_iface el_support el_gfx_common)
  target_link_libraries(el_math PRIVATE el_internal_flags)
  target_include_directories(el_math PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/math)
  set(EL_OPT_MATH_LIB el_math)
else()
  set(EL_OPT_MATH_LIB "")
endif()

# ---- Mermaid 原生图表引擎（纯 C++20，零平台头，条件联动 el_math） ----
if (EL_ENABLE_MERMAID)
  add_library(el_mermaid STATIC
    src/mermaid/preprocess.cpp
    src/mermaid/rich_label.cpp
    src/mermaid/parser_flow.cpp
    src/mermaid/parser_uml.cpp
    src/mermaid/parser_seq.cpp
    src/mermaid/parser_gantt.cpp
    src/mermaid/parser_charts.cpp
    src/mermaid/layout_layered.cpp
    src/mermaid/layout_seq_gantt.cpp
    src/mermaid/shapes_route.cpp
    src/mermaid/compiler_paint.cpp
    src/mermaid/svg_export.cpp
  )
  target_link_libraries(el_mermaid PUBLIC el_iface el_support ${EL_OPT_MATH_LIB})
  target_link_libraries(el_mermaid PRIVATE el_internal_flags)
  target_include_directories(el_mermaid PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/mermaid)
  if (EL_ENABLE_MATH)
    target_compile_definitions(el_mermaid PRIVATE EL_HAS_MATH=1)
  endif()
  set(EL_OPT_MERMAID_LIB el_mermaid)
else()
  set(EL_OPT_MERMAID_LIB "")
endif()

# ---- Markdown 原生渲染引擎（纯 C++20，零平台头，条件联动 el_math） ----
if (EL_ENABLE_MARKDOWN)
  add_library(el_markdown STATIC
    src/markdown/parser_block.cpp
    src/markdown/parser_inline.cpp
    src/markdown/inline_layout.cpp
    src/markdown/document.cpp
  )
  target_link_libraries(el_markdown PUBLIC el_iface el_support ${EL_OPT_MATH_LIB})
  target_link_libraries(el_markdown PRIVATE el_internal_flags)
  target_include_directories(el_markdown PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/markdown)
  if (EL_ENABLE_MATH)
    target_compile_definitions(el_markdown PRIVATE EL_HAS_MATH=1)
  endif()
  set(EL_OPT_MARKDOWN_LIB el_markdown)
else()
  set(EL_OPT_MARKDOWN_LIB "")
endif()

# ---- Terminal 原生终端引擎（纯 C++20，零平台头） ----
if (EL_ENABLE_TERMINAL)
  add_library(el_terminal STATIC
    src/terminal/unicode_width.cpp
    src/terminal/vt_parser.cpp
    src/terminal/vt_executor.cpp
    src/terminal/buffer.cpp
    src/terminal/buffer_reflow.cpp
    src/terminal/key_encoder.cpp
    src/terminal/model.cpp
  )
  target_link_libraries(el_terminal PUBLIC el_iface el_support)
  target_link_libraries(el_terminal PRIVATE el_internal_flags)
  target_include_directories(el_terminal PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/terminal)
  set(EL_OPT_TERMINAL_LIB el_terminal)
else()
  set(EL_OPT_TERMINAL_LIB "")
endif()

# ---- CodeEditor 原生代码编辑器引擎（纯 C++20，零平台头，对标 CodeMirror 6 核心架构） ----
if (EL_ENABLE_EDITOR)
  add_library(el_editor STATIC
    src/editor/text.cpp
    src/editor/change.cpp
    src/editor/selection.cpp
    src/editor/decoration.cpp
    src/editor/history.cpp
    src/editor/language_builtin.cpp
    src/editor/language.cpp
    src/editor/language_embedded.cpp
    src/editor/formatter.cpp
    src/editor/syntax_features.cpp
    src/editor/search.cpp
    src/editor/autocomplete.cpp
    src/editor/height_map.cpp
    src/editor/commands.cpp
    src/editor/diff.cpp
    src/editor/document.cpp
  )
  target_link_libraries(el_editor PUBLIC el_iface el_support)
  target_link_libraries(el_editor PRIVATE el_internal_flags)
  target_include_directories(el_editor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/editor)
  set(EL_OPT_EDITOR_LIB el_editor)
else()
  set(EL_OPT_EDITOR_LIB "")
endif()

# ---- 纯 C++ 多语言代码格式化引擎（纯 C++20，零 UI / 零平台头 / 零 el_editor 依赖） ----
if (EL_ENABLE_FORMAT)
  add_library(el_format STATIC
    src/format/doc_printer.cpp
    src/format/fmt_json.cpp
    src/format/fmt_xml.cpp
    src/format/fmt_sql_lex.cpp
    src/format/fmt_sql_format.cpp
    src/format/fmt_css.cpp
    src/format/fmt_html_parse.cpp
    src/format/fmt_html_print.cpp
    src/format/fmt_js_lex.cpp
    src/format/fmt_js_format.cpp
    src/format/fmt_java_lex.cpp
    src/format/fmt_java_format.cpp
  )
  target_link_libraries(el_format PUBLIC el_iface el_support)
  target_link_libraries(el_format PRIVATE el_internal_flags)
  target_include_directories(el_format PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/format)
  set(EL_OPT_FORMAT_LIB el_format)
else()
  set(EL_OPT_FORMAT_LIB "")
endif()

# ---- DockSpace 原生分栏停靠引擎（纯 C++20，零 UI / 零平台头） ----
if (EL_ENABLE_DOCK)
  add_library(el_dock STATIC
    src/dock/model.cpp
    src/dock/serialize.cpp
    src/dock/workspace.cpp
  )
  target_link_libraries(el_dock PUBLIC el_iface el_support)
  target_link_libraries(el_dock PRIVATE el_internal_flags)
  set(EL_OPT_DOCK_LIB el_dock)
else()
  set(EL_OPT_DOCK_LIB "")
endif()

# ---- OOXML 共享底座（纯 C++20，零 UI / 零平台头，供 el_spreadsheet / el_docx / el_pptx 共用） ----
if (EL_ENABLE_SPREADSHEET OR EL_ENABLE_DOCX OR EL_ENABLE_PPTX)
  add_library(el_ooxml STATIC
    src/ooxml/zip_archive.cpp
    src/ooxml/xml_cursor.cpp
    src/ooxml/relationships.cpp
    src/ooxml/drawing_theme.cpp
    src/ooxml/media_store.cpp
  )
  target_include_directories(el_ooxml PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/third_party/stb
  )
  target_link_libraries(el_ooxml PUBLIC el_iface el_support)
  target_link_libraries(el_ooxml PRIVATE el_internal_flags)
  set(EL_OPT_OOXML_LIB el_ooxml)
else()
  set(EL_OPT_OOXML_LIB "")
endif()

# ---- Spreadsheet 原生虚拟电子表格引擎（纯 C++20，零 UI / 零平台头） ----
if (EL_ENABLE_SPREADSHEET)
  add_library(el_spreadsheet STATIC
    src/spreadsheet/workbook.cpp
    src/spreadsheet/xlsx_styles.cpp
    src/spreadsheet/number_format.cpp
    src/spreadsheet/xlsx_loader.cpp
  )
  target_include_directories(el_spreadsheet PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spreadsheet
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml
  )
  target_link_libraries(el_spreadsheet PUBLIC el_iface el_support el_ooxml)
  target_link_libraries(el_spreadsheet PRIVATE el_internal_flags)
  set(EL_OPT_SPREADSHEET_LIB el_spreadsheet)
else()
  set(EL_OPT_SPREADSHEET_LIB "")
endif()

# ---- Word (.docx) 原生文档解析引擎（纯 C++20，零 UI / 零平台头） ----
if (EL_ENABLE_DOCX)
  add_library(el_docx STATIC
    src/docx/docx_styles.cpp
    src/docx/docx_numbering.cpp
    src/docx/docx_omml.cpp
    src/docx/docx_table.cpp
    src/docx/docx_loader.cpp
  )
  target_include_directories(el_docx PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/docx
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml
  )
  target_link_libraries(el_docx PUBLIC el_iface el_support el_ooxml)
  target_link_libraries(el_docx PRIVATE el_internal_flags)
  set(EL_OPT_DOCX_LIB el_docx)
else()
  set(EL_OPT_DOCX_LIB "")
endif()

# ---- PowerPoint (.pptx) 原生演示文稿解析引擎（纯 C++20，零 UI / 零平台头） ----
if (EL_ENABLE_PPTX)
  add_library(el_pptx STATIC
    src/pptx/pptx_master.cpp
    src/pptx/pptx_geometry.cpp
    src/pptx/pptx_table.cpp
    src/pptx/pptx_loader.cpp
  )
  target_include_directories(el_pptx PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/pptx
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml
  )
  target_link_libraries(el_pptx PUBLIC el_iface el_support el_ooxml)
  target_link_libraries(el_pptx PRIVATE el_internal_flags)
  set(EL_OPT_PPTX_LIB el_pptx)
else()
  set(EL_OPT_PPTX_LIB "")
endif()

# ---- PDF 原生阅读引擎（运行时动态加载 pdfium + Windows 原生 Windows.Data.Pdf + 内置矢量回退光栅，零编译期外部依赖） ----
if (EL_ENABLE_PDF)
  add_library(el_pdf STATIC
    src/pdf/document.cpp
    $<$<PLATFORM_ID:Windows>:src/pdf/winrt_pdf.cpp>
  )
  target_link_libraries(el_pdf PUBLIC el_iface
    $<$<PLATFORM_ID:Windows>:ole32>
    $<$<PLATFORM_ID:Windows>:windowscodecs>
  )
  target_link_libraries(el_pdf PRIVATE el_internal_flags)
  set(EL_OPT_PDF_LIB el_pdf)
else()
  set(EL_OPT_PDF_LIB "")
endif()

# ---- 系统服务扩展模块（线程池与取消原语，纯 C++20 零平台头） ----
if (EL_ENABLE_SYS)
  add_library(el_sys STATIC src/sys/task.cpp)
  target_link_libraries(el_sys PUBLIC el_iface el_support)
  if (NOT WIN32)
    target_link_libraries(el_sys PUBLIC Threads::Threads)
  endif()
  target_link_libraries(el_sys PRIVATE el_internal_flags)
  set(EL_OPT_SYS_LIB el_sys)
else()
  target_compile_definitions(el_iface INTERFACE EL_NO_SYS=1)
  set(EL_OPT_SYS_LIB "")
endif()

# ---- 节点图核心引擎（纯 C++20，零 UI / 零平台头 / 零 RTTI） ----
if (EL_ENABLE_GRAPH)
  add_library(el_graph STATIC
    src/graph/model.cpp
    src/graph/commands.cpp
    src/graph/layout_layered.cpp
    src/graph/layout_tree.cpp
    src/graph/routing.cpp
    src/graph/align_guides.cpp
  )
  target_link_libraries(el_graph PUBLIC el_iface el_support)
  target_link_libraries(el_graph PRIVATE el_internal_flags)
  set(EL_OPT_GRAPH_LIB el_graph)
else()
  set(EL_OPT_GRAPH_LIB "")
endif()

# ---- 组件 ----
file(GLOB EL_WIDGET_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/*.cpp)
if (NOT EL_ENABLE_MERMAID)
  list(REMOVE_ITEM EL_WIDGET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/mermaid.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_MERMAID=1)
endif()
if (NOT EL_ENABLE_GRAPH)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/node_graph.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/node_graph_paint.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/node_graph_interact.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/node_graph_minimap.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_GRAPH=1)
endif()
if (NOT EL_ENABLE_FORMAT)
  target_compile_definitions(el_iface INTERFACE EL_NO_FORMAT=1)
endif()
if (NOT EL_ENABLE_MARKDOWN)
  list(REMOVE_ITEM EL_WIDGET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/markdown.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_MARKDOWN=1)
endif()
if (NOT EL_ENABLE_TERMINAL)
  list(REMOVE_ITEM EL_WIDGET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/terminal.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_TERMINAL=1)
endif()
if (NOT EL_ENABLE_EDITOR)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor_keys.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor_layout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor_paint.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor_overlays.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editor_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_diff.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_editable_diff.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/code_merge.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_EDITOR=1)
endif()
if (NOT EL_ENABLE_DOCK)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/dock_space.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/dock_space_float.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/dock_space_paint.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/workspace_dock.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_DOCK=1)
endif()
if (NOT EL_ENABLE_SPREADSHEET)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/spreadsheet.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/spreadsheet_paint.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/spreadsheet_text.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/spreadsheet_interact.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_SPREADSHEET=1)
endif()
if (NOT EL_ENABLE_DOCX)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/docx_viewer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/docx_viewer_paint.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_DOCX=1)
endif()
if (NOT EL_ENABLE_PPTX)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/pptx_viewer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/pptx_viewer_paint.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_PPTX=1)
endif()
if (NOT (EL_ENABLE_DOCX OR EL_ENABLE_PPTX))
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/doc_media_cache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/doc_paint_primitives.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/doc_inline_layout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/doc_table_paint.cpp)
endif()
if (NOT EL_ENABLE_PDF)
  list(REMOVE_ITEM EL_WIDGET_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/pdf_viewer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/pdf_zoom_controls.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_PDF=1)
endif()
if (NOT EL_ENABLE_WEBVIEW)
  list(REMOVE_ITEM EL_WIDGET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/webview.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_WEBVIEW=1)
endif()
if (NOT EL_ENABLE_MATH)
  list(REMOVE_ITEM EL_WIDGET_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/widgets/formula.cpp)
  target_compile_definitions(el_iface INTERFACE EL_NO_MATH=1)
endif()
add_library(el_widgets STATIC ${EL_WIDGET_SOURCES})
target_link_libraries(el_widgets PUBLIC el_core el_gfx_common ${EL_OPT_MATH_LIB} ${EL_OPT_MERMAID_LIB} ${EL_OPT_GRAPH_LIB} ${EL_OPT_MARKDOWN_LIB} ${EL_OPT_TERMINAL_LIB} ${EL_OPT_EDITOR_LIB} ${EL_OPT_DOCK_LIB} ${EL_OPT_OOXML_LIB} ${EL_OPT_SPREADSHEET_LIB} ${EL_OPT_DOCX_LIB} ${EL_OPT_PPTX_LIB} ${EL_OPT_PDF_LIB})
target_link_libraries(el_widgets PRIVATE el_internal_flags)
if (EL_ENABLE_MATH)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_MATH=1)
endif()
if (EL_ENABLE_MERMAID)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_MERMAID=1)
endif()
if (EL_ENABLE_GRAPH)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_GRAPH=1)
endif()
if (EL_ENABLE_MARKDOWN)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_MARKDOWN=1)
endif()
if (EL_ENABLE_TERMINAL)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_TERMINAL=1)
endif()
if (EL_ENABLE_EDITOR)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_EDITOR=1)
endif()
if (EL_ENABLE_DOCK)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_DOCK=1)
endif()
if (EL_ENABLE_SPREADSHEET)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_SPREADSHEET=1)
endif()
if (EL_ENABLE_DOCX)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_DOCX=1)
endif()
if (EL_ENABLE_PPTX)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_PPTX=1)
endif()
if (EL_ENABLE_PDF)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_PDF=1)
endif()
if (EL_ENABLE_WEBVIEW)
  target_compile_definitions(el_widgets PRIVATE EL_HAS_WEBVIEW=1)
endif()

# ---- 内嵌 DevTools Inspector 与本机自动化协议（仅在显式开启时编译，Release 零字节剔除） ----
set(EL_OPT_DEVTOOLS_LIB "")
if (EL_ENABLE_INSPECTOR)
  add_library(el_devtools STATIC src/devtools/inspector_panel.cpp)
  target_link_libraries(el_devtools PUBLIC el_widgets el_core)
  target_link_libraries(el_devtools PRIVATE el_internal_flags)
  set(EL_OPT_DEVTOOLS_LIB el_devtools)
endif()

set(EL_OPT_AUTOMATION_LIB "")
if (EL_ENABLE_AUTOMATION)
  if (NOT EL_ENABLE_SYS)
    message(FATAL_ERROR "EL_ENABLE_AUTOMATION 需要开启 EL_ENABLE_SYS")
  endif()
  add_library(el_automation STATIC src/devtools/automation_server.cpp)
  target_link_libraries(el_automation PUBLIC el_core el_sys el_support)
  target_link_libraries(el_automation PRIVATE el_internal_flags)
  set(EL_OPT_AUTOMATION_LIB el_automation)
endif()

# ---- 应用装配（把接口与两个实现接起来，core 不依赖实现目标） ----
add_library(el_app STATIC src/app/app.cpp)
target_link_libraries(el_app PRIVATE el_internal_flags)
if (EL_ENABLE_VULKAN)
  target_compile_definitions(el_app PRIVATE EL_HAS_VULKAN=1)
  set(EL_OPT_VULKAN_BACKEND el_gfx_vulkan)
else()
  set(EL_OPT_VULKAN_BACKEND "")
endif()
# 将 el_core 放在后端之后，满足 Linux GNU ld 从左到右单遍静态库解析
target_link_libraries(el_app PUBLIC el_widgets ${EL_OPT_FORMAT_LIB} ${EL_OPT_AUTOMATION_LIB} ${EL_OPT_SYS_LIB} ${EL_GFX_BACKEND} ${EL_OPT_VULKAN_BACKEND} ${EL_PLAT_BACKEND} el_core)

if (WIN32)
  set(EL_MANIFEST ${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest)
  target_sources(el_app PRIVATE ${EL_MANIFEST})
endif()

# 中文版 MSVC 的 /showIncludes 依赖前缀为本地化文本，需显式声明 OBJECT_DEPENDS；
# Linux GCC/Clang 的 -MD 依赖精准，无需全量 OBJECT_DEPENDS 拖慢增量编译。
if (MSVC)
  file(GLOB_RECURSE EL_ALL_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
  file(GLOB_RECURSE EL_ALL_HEADERS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/el/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
  if (EL_BUILD_DEMOS)
    file(GLOB_RECURSE EL_DEMO_SOURCES CONFIGURE_DEPENDS
      ${CMAKE_CURRENT_SOURCE_DIR}/demos/*.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/*.cpp)
    file(GLOB_RECURSE EL_DEMO_HEADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/demos/*.h)
    list(APPEND EL_ALL_SOURCES ${EL_DEMO_SOURCES})
    list(APPEND EL_ALL_HEADERS ${EL_DEMO_HEADERS})
  endif()
  set_source_files_properties(${EL_ALL_SOURCES} PROPERTIES OBJECT_DEPENDS "${EL_ALL_HEADERS}")
endif()

if (EL_BUILD_DEMOS)
  if (WIN32)
    set(EL_DEMO_OPTIONS_OS_SRC demos/demo/app/options_win.cpp ${EL_MANIFEST} res/el_demo.rc)
  else()
    set(EL_DEMO_OPTIONS_OS_SRC demos/demo/app/options_linux.cpp)
  endif()

  add_executable(el_demo
    demos/demo/main.cpp
    demos/demo/app/options.cpp
    ${EL_DEMO_OPTIONS_OS_SRC}
    demos/demo/app/shell.cpp
    demos/demo/ui/primitives.cpp
    demos/demo/ui/chrome.cpp
    demos/demo/ui/nav.cpp
    demos/demo/views/workspace.cpp
    demos/demo/views/showcase.cpp
    demos/demo/views/bench.cpp
    demos/demo/data/services.cpp
    demos/demo/content/catalog.cpp
    demos/demo/content/sections_overview.cpp
    demos/demo/content/sections_basic.cpp
    $<$<BOOL:${EL_ENABLE_MATH}>:demos/demo/content/sections_math.cpp>
    demos/demo/content/sections_animation.cpp
    demos/demo/content/sections_form.cpp
    demos/demo/content/sections_data.cpp
    demos/demo/content/sections_charts.cpp
    demos/demo/content/sections_mermaid.cpp
    demos/demo/content/sections_canvas.cpp
    demos/demo/content/sections_markdown.cpp
    demos/demo/content/sections_navigation.cpp
    demos/demo/content/sections_feedback.cpp
    demos/demo/content/sections_others.cpp
    demos/demo/content/sections_terminal.cpp
    demos/demo/content/sections_code_editor.cpp
    demos/demo/content/sections_extensions.cpp
    demos/demo/content/sections_agent_kit.cpp
    demos/demo/content/sections_ai_agent.cpp
    $<$<BOOL:${EL_ENABLE_SPREADSHEET}>:demos/demo/content/sections_spreadsheet.cpp>
    $<$<BOOL:${EL_ENABLE_DOCX}>:demos/demo/content/sections_docx.cpp>
    $<$<BOOL:${EL_ENABLE_PPTX}>:demos/demo/content/sections_pptx.cpp>
    demos/demo/content/sections_ide.cpp
    demos/demo/content/sections_ide_ext.cpp
    demos/demo/content/sections_additions_display.cpp
    demos/demo/content/sections_additions_interaction.cpp
    demos/demo/content/sections_additions_pickers.cpp
    demos/demo/content/sections_additions_datetime.cpp
    demos/demo/content/sections_additions_longtail.cpp
    demos/demo/content/sections_enhancements.cpp
    demos/demo/content/bench_pages.cpp
  )
  target_include_directories(el_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/demos/demo)
  target_link_libraries(el_demo PRIVATE el_app ${EL_OPT_FORMAT_LIB} ${EL_OPT_DEVTOOLS_LIB})
  if (WIN32)
    # 入口仍是 main()，但按 GUI 子系统链接：双击启动不附带控制台窗口；
    # 从命令行启动时 stdout/stderr 仍继承父控制台，诊断打印照常可见
    target_link_options(el_demo PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  endif()

  # 交叉编译时跳过宿主工具 gen_tokens（tokens.h 已入库）
  if (NOT CMAKE_CROSSCOMPILING)
    add_executable(gen_tokens tools/gen_tokens/gen_tokens.cpp)
    target_link_libraries(gen_tokens PRIVATE el_support)
    if (EL_ENABLE_TERMINAL)
      add_executable(terminal_test tools/terminal_bench/terminal_test.cpp)
      target_link_libraries(terminal_test PRIVATE el_terminal ${EL_PLAT_BACKEND} el_core)
    endif()
    if (EL_ENABLE_EDITOR)
      add_executable(editor_test tools/editor_bench/editor_test.cpp)
      target_link_libraries(editor_test PRIVATE el_editor ${EL_OPT_FORMAT_LIB})
    endif()
    if (EL_ENABLE_FORMAT)
      add_executable(format_test tools/format_bench/format_test.cpp)
      target_link_libraries(format_test PRIVATE el_format)
    endif()
    if (EL_ENABLE_SPREADSHEET)
      add_executable(spreadsheet_test tools/spreadsheet_bench/spreadsheet_test.cpp)
      target_include_directories(spreadsheet_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/spreadsheet
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml)
      target_link_libraries(spreadsheet_test PRIVATE el_spreadsheet el_ooxml)
    endif()
    if (EL_ENABLE_DOCX OR EL_ENABLE_PPTX)
      add_executable(office_test tools/office_bench/office_test.cpp)
      target_include_directories(office_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ooxml
        ${CMAKE_CURRENT_SOURCE_DIR}/src/docx
        ${CMAKE_CURRENT_SOURCE_DIR}/src/pptx)
      target_link_libraries(office_test PRIVATE el_ooxml ${EL_OPT_DOCX_LIB} ${EL_OPT_PPTX_LIB})
    endif()
    if (EL_ENABLE_AUTOMATION AND EL_ENABLE_SYS)
      add_executable(el_auto tools/el_auto/main.cpp)
      target_link_libraries(el_auto PRIVATE el_sys ${EL_PLAT_BACKEND} el_support)
      target_link_libraries(el_auto PRIVATE el_internal_flags)
    endif()
    if (EL_ENABLE_GRAPH)
      add_executable(graph_test tools/graph_bench/graph_test.cpp)
      target_include_directories(graph_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/core)
      target_link_libraries(graph_test PRIVATE el_graph el_core el_widgets ${EL_PLAT_BACKEND})
    endif()
    if (EL_ENABLE_SYS)
      add_executable(sys_test tools/sys_bench/sys_test.cpp)
      target_link_libraries(sys_test PRIVATE ${EL_OPT_SYS_LIB} ${EL_PLAT_BACKEND} el_core)
    endif()
    add_executable(framework_bench
      tools/framework_bench/framework_bench.cpp
      tools/framework_bench/regression_tests.cpp
      tools/framework_bench/upgrade_tests.cpp
    )
    target_include_directories(framework_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/core)
    if (EL_ENABLE_VULKAN)
      target_include_directories(framework_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/gfx/vulkan)
      target_compile_definitions(framework_bench PRIVATE EL_HAS_VULKAN=1)
    endif()
    target_link_libraries(framework_bench PRIVATE el_widgets ${EL_OPT_PDF_LIB} ${EL_OPT_AUTOMATION_LIB} ${EL_OPT_SYS_LIB} ${EL_OPT_VULKAN_BACKEND} ${EL_GFX_BACKEND} ${EL_PLAT_BACKEND} el_core)
    if (EL_ENABLE_DOCK AND EL_ENABLE_SPREADSHEET AND EL_ENABLE_PDF AND EL_ENABLE_MARKDOWN)
      add_executable(agent_kit_test tools/agent_kit_bench/agent_kit_test.cpp)
      target_link_libraries(agent_kit_test PRIVATE el_core el_gfx_common ${EL_OPT_DOCK_LIB} ${EL_OPT_SPREADSHEET_LIB} ${EL_OPT_PDF_LIB} ${EL_OPT_MARKDOWN_LIB} ${EL_PLAT_BACKEND})
    endif()
  endif()

  add_custom_command(TARGET el_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/themes ${CMAKE_CURRENT_BINARY_DIR}/themes
    COMMENT "copy themes")
  add_custom_command(TARGET el_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_CURRENT_SOURCE_DIR}/docs/images ${CMAKE_CURRENT_BINARY_DIR}/images
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_CURRENT_SOURCE_DIR}/res/icons/elcpp-studio-64.png
      ${CMAKE_CURRENT_BINARY_DIR}/images/elcpp-studio-64.png
    COMMENT "copy demo images and app icon")
endif()  # EL_BUILD_DEMOS

if (EL_BUILD_SDK)
  # ---- 规范化操作系统与目标架构（区分 x64 / x86 / arm64 / armv7） ----
  if (WIN32)
    set(EL_SDK_OS "Windows")
  else()
    set(EL_SDK_OS "Linux")
  endif()
  string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _el_proc)
  if (_el_proc MATCHES "^(aarch64|arm64)$")
    set(EL_SDK_ARCH "arm64")
  elseif (_el_proc MATCHES "^arm")
    set(EL_SDK_ARCH "armv7")
  elseif (CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(EL_SDK_ARCH "x86")
  else()
    set(EL_SDK_ARCH "x64")
  endif()
  set(EL_SDK_PTR_SIZE "${CMAKE_SIZEOF_VOID_P}")

  if (CMAKE_CONFIGURATION_TYPES)
    set(EL_SDK_BUILD_TYPE "MultiConfig")
  else()
    set(EL_SDK_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
  endif()

  if (WIN32)
    if (CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "MultiThreadedDebug$")
      set(EL_SDK_CRT "MTd")
    elseif (CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "MultiThreaded$")
      set(EL_SDK_CRT "MT")
    elseif (CMAKE_BUILD_TYPE STREQUAL "Debug")
      set(EL_SDK_CRT "MDd")
    else()
      set(EL_SDK_CRT "MD")
    endif()
  else()
    set(EL_SDK_CRT "glibc")
  endif()

  if (EL_ENABLE_LTCG)
    set(EL_SDK_LTCG "ON")
  else()
    set(EL_SDK_LTCG "OFF")
  endif()

  set(EL_SDK_LIB_DIR "${CMAKE_CURRENT_BINARY_DIR}/sdk_lib")
  set(EL_SDK_COMPONENT_LIBS
    el_app
    el_widgets
    ${EL_OPT_MATH_LIB}
    ${EL_OPT_MERMAID_LIB}
    ${EL_OPT_GRAPH_LIB}
    ${EL_OPT_MARKDOWN_LIB}
    ${EL_OPT_TERMINAL_LIB}
    ${EL_OPT_EDITOR_LIB}
    ${EL_OPT_FORMAT_LIB}
    ${EL_OPT_DOCK_LIB}
    ${EL_OPT_OOXML_LIB}
    ${EL_OPT_SPREADSHEET_LIB}
    ${EL_OPT_DOCX_LIB}
    ${EL_OPT_PPTX_LIB}
    ${EL_OPT_PDF_LIB}
    ${EL_OPT_SYS_LIB}
    ${EL_OPT_DEVTOOLS_LIB}
    ${EL_OPT_AUTOMATION_LIB}
    el_core
    ${EL_GFX_BACKEND}
    ${EL_OPT_VULKAN_BACKEND}
    el_gfx_memfonts
    el_gfx_common
    el_gfx_icons
    ${EL_PLAT_BACKEND}
    el_support
  )

  if (WIN32)
    if (EL_SDK_CRT STREQUAL "MT")
      set(EL_SDK_LIB_PATH "${EL_SDK_LIB_DIR}/elcpp_mt.lib")
    elseif (EL_SDK_CRT STREQUAL "MTd")
      set(EL_SDK_LIB_PATH "${EL_SDK_LIB_DIR}/elcpp_mtd.lib")
    else()
      set(EL_SDK_LIB_PATH "${EL_SDK_LIB_DIR}/$<IF:$<CONFIG:Debug>,elcppd.lib,elcpp.lib>")
    endif()
    set(_el_win_merge_libs "")
    foreach(_el_lib_target IN LISTS EL_SDK_COMPONENT_LIBS)
      list(APPEND _el_win_merge_libs "$<TARGET_FILE:${_el_lib_target}>")
    endforeach()
    if (EL_WEBVIEW2_STATIC_LIB)
      list(APPEND _el_win_merge_libs "${EL_WEBVIEW2_STATIC_LIB}")
    endif()
    add_custom_command(
      OUTPUT "${EL_SDK_LIB_PATH}"
      DEPENDS ${EL_SDK_COMPONENT_LIBS} ${EL_WEBVIEW2_STATIC_LIB}
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${EL_SDK_LIB_DIR}"
      COMMAND "${CMAKE_AR}" /NOLOGO
        /OUT:${EL_SDK_LIB_PATH}
        ${_el_win_merge_libs}
      COMMENT "合并二进制静态 SDK 库"
      VERBATIM
    )
  else()
    set(EL_SDK_LIB_PATH "${EL_SDK_LIB_DIR}/$<IF:$<CONFIG:Debug>,libelcppd.a,libelcpp.a>")
    set(_el_merge_list "")
    foreach(_el_lib_target IN LISTS EL_SDK_COMPONENT_LIBS)
      list(APPEND _el_merge_list "$<TARGET_FILE:${_el_lib_target}>")
    endforeach()
    add_custom_command(
      OUTPUT "${EL_SDK_LIB_PATH}"
      DEPENDS ${EL_SDK_COMPONENT_LIBS} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/merge_static_libs.cmake"
      COMMAND "${CMAKE_COMMAND}"
        "-DAR=${CMAKE_AR}"
        "-DAR_SUBCOMMAND=${EL_AR_SUBCOMMAND}"
        "-DOUT=${EL_SDK_LIB_PATH}"
        "-DLIBS=${_el_merge_list}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/merge_static_libs.cmake"
      COMMENT "合并二进制静态 SDK 库 (ar -M)"
      VERBATIM
    )
  endif()

  if (NOT EL_BUILD_DEMOS)
    add_custom_target(el_sdk ALL DEPENDS "${EL_SDK_LIB_PATH}")
  else()
    add_custom_target(el_sdk DEPENDS "${EL_SDK_LIB_PATH}")
  endif()

  set(EL_INSTALL_META_SCRIPT "${EL_GENERATED_DIR}/install_sdk_metadata.cmake")
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/install_sdk_metadata.cmake.in"
    "${EL_INSTALL_META_SCRIPT}"
    @ONLY
  )

  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/el"
    DESTINATION include
    FILES_MATCHING PATTERN "*.h"
  )
  install(FILES "${EL_VERSION_HEADER}" "${EL_CONFIG_HEADER}"
    DESTINATION include/el
  )
  install(FILES "${EL_SDK_LIB_PATH}"
    DESTINATION lib
  )
  if (NOT WIN32)
    # SDK 的包配置文件复用同一份依赖定位模块，交叉消费者也无需 pkg-config
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/el_linux_deps.cmake"
      DESTINATION lib/cmake/elcpp
    )
  endif()
  if (WIN32)
    install(FILES "${EL_MANIFEST}"
      DESTINATION share/elcpp
    )
  endif()
  if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/themes")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/themes"
      DESTINATION .
      FILES_MATCHING PATTERN "*.json"
    )
  endif()
  install(SCRIPT "${EL_INSTALL_META_SCRIPT}")
endif()  # EL_BUILD_SDK
