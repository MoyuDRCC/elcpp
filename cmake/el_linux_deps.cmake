# Linux 依赖定位（构建树与已安装 SDK 共用）：生成两个可直接 link 的 INTERFACE 目标
#   el_deps_cairo —— cairo / pangocairo / pango / fontconfig / harfbuzz（含 glib、gobject、freetype、pixman 传递依赖）
#   el_deps_plat  —— X11 / Xext / Xrandr / Xcursor / xkbcommon / dbus-1
# 有 pkg-config 时直接沿用它的 cflags/libs；交叉编译环境里没有 pkg-config（工具链把
# PKG_CONFIG_EXECUTABLE 置空），改为按 pkg-config 的头文件名与库名在 sysroot 里 find_path/find_library。

# 头文件定位：参数原样透传给 find_path（NAMES / PATH_SUFFIXES / HINTS）
function(_el_inc OUT)
  find_path(${OUT} ${ARGN})
  if (NOT ${OUT})
    message(FATAL_ERROR "elcpp 依赖缺失，找不到头文件：${ARGN}")
  endif()
endfunction()

# 库定位：名称原样透传给 find_library
function(_el_lib OUT)
  find_library(${OUT} NAMES ${ARGN})
  if (NOT ${OUT})
    message(FATAL_ERROR "elcpp 依赖缺失，找不到库：${ARGN}")
  endif()
endfunction()

function(el_find_linux_deps)
  if (TARGET el_deps_cairo AND TARGET el_deps_plat)
    return()
  endif()

  find_package(PkgConfig QUIET)
  if (PKG_CONFIG_FOUND)
    pkg_check_modules(EL_CAIRO_DEPS REQUIRED IMPORTED_TARGET cairo pangocairo pango fontconfig harfbuzz)
    pkg_check_modules(EL_PLAT_DEPS REQUIRED IMPORTED_TARGET x11 xext xrandr xcursor xkbcommon dbus-1)
    add_library(el_deps_cairo INTERFACE IMPORTED GLOBAL)
    target_link_libraries(el_deps_cairo INTERFACE PkgConfig::EL_CAIRO_DEPS)
    add_library(el_deps_plat INTERFACE IMPORTED GLOBAL)
    target_link_libraries(el_deps_plat INTERFACE PkgConfig::EL_PLAT_DEPS)
    return()
  endif()

  # glib / dbus 的架构相关头文件落在 multiarch 库目录下，对应 pkg-config 的 ${libdir}/<pkg>/include
  set(_el_lib_dir "${CMAKE_FIND_ROOT_PATH}/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}")

  # usr/include 本身要进 include 路径：工程里用的是 <cairo/cairo.h>、<X11/Xlib.h> 这类带前缀的写法
  _el_inc(EL_SYS_INCLUDE_DIR NAMES X11/Xlib.h)
  _el_inc(EL_CAIRO_INCLUDE_DIR NAMES cairo.h PATH_SUFFIXES cairo)
  _el_inc(EL_PANGO_INCLUDE_DIR NAMES pango/pangocairo.h PATH_SUFFIXES pango-1.0)
  _el_inc(EL_GLIB_INCLUDE_DIR NAMES glib.h PATH_SUFFIXES glib-2.0)
  _el_inc(EL_GLIB_CONFIG_INCLUDE_DIR NAMES glibconfig.h
    HINTS "${_el_lib_dir}" PATH_SUFFIXES glib-2.0/include)
  _el_inc(EL_FONTCONFIG_INCLUDE_DIR NAMES fontconfig.h PATH_SUFFIXES fontconfig)
  _el_inc(EL_FREETYPE_INCLUDE_DIR NAMES ft2build.h PATH_SUFFIXES freetype2)
  _el_inc(EL_HARFBUZZ_INCLUDE_DIR NAMES hb.h PATH_SUFFIXES harfbuzz)
  _el_inc(EL_PIXMAN_INCLUDE_DIR NAMES pixman.h PATH_SUFFIXES pixman-1)
  _el_inc(EL_XKBCOMMON_INCLUDE_DIR NAMES xkbcommon.h PATH_SUFFIXES xkbcommon)
  _el_inc(EL_DBUS_INCLUDE_DIR NAMES dbus/dbus.h PATH_SUFFIXES dbus-1.0)
  _el_inc(EL_DBUS_CONFIG_INCLUDE_DIR NAMES dbus/dbus-arch-deps.h
    HINTS "${_el_lib_dir}" PATH_SUFFIXES dbus-1.0/include)

  # sysroot 里可能只有运行库 libfoo.so.N（缺 dev 用的 libfoo.so 符号链接），SONAME 作为次选名
  _el_lib(EL_CAIRO_LIB cairo)
  _el_lib(EL_PANGOCAIRO_LIB libpangocairo-1.0.so.0 pangocairo-1.0)
  _el_lib(EL_PANGO_LIB pango-1.0)
  _el_lib(EL_GOBJECT_LIB gobject-2.0)
  _el_lib(EL_GLIB_LIB glib-2.0)
  _el_lib(EL_FONTCONFIG_LIB fontconfig)
  _el_lib(EL_FREETYPE_LIB freetype)
  _el_lib(EL_HARFBUZZ_LIB harfbuzz)
  _el_lib(EL_PIXMAN_LIB pixman-1)
  _el_lib(EL_X11_LIB X11)
  _el_lib(EL_XEXT_LIB Xext)
  _el_lib(EL_XRANDR_LIB Xrandr)
  _el_lib(EL_XCURSOR_LIB Xcursor)
  _el_lib(EL_XKBCOMMON_LIB xkbcommon)
  # dbus 的静态归档优先度低于运行库：先找 .so.3 再退回 dbus-1
  _el_lib(EL_DBUS_LIB libdbus-1.so.3 dbus-1)

  add_library(el_deps_cairo INTERFACE IMPORTED GLOBAL)
  target_include_directories(el_deps_cairo INTERFACE
    ${EL_SYS_INCLUDE_DIR} ${EL_CAIRO_INCLUDE_DIR} ${EL_PANGO_INCLUDE_DIR}
    ${EL_GLIB_INCLUDE_DIR} ${EL_GLIB_CONFIG_INCLUDE_DIR} ${EL_FONTCONFIG_INCLUDE_DIR}
    ${EL_FREETYPE_INCLUDE_DIR} ${EL_HARFBUZZ_INCLUDE_DIR} ${EL_PIXMAN_INCLUDE_DIR})
  target_link_libraries(el_deps_cairo INTERFACE
    ${EL_CAIRO_LIB} ${EL_PANGOCAIRO_LIB} ${EL_PANGO_LIB} ${EL_GOBJECT_LIB} ${EL_GLIB_LIB}
    ${EL_FONTCONFIG_LIB} ${EL_FREETYPE_LIB} ${EL_HARFBUZZ_LIB} ${EL_PIXMAN_LIB})

  add_library(el_deps_plat INTERFACE IMPORTED GLOBAL)
  target_include_directories(el_deps_plat INTERFACE
    ${EL_SYS_INCLUDE_DIR} ${EL_XKBCOMMON_INCLUDE_DIR}
    ${EL_DBUS_INCLUDE_DIR} ${EL_DBUS_CONFIG_INCLUDE_DIR})
  target_link_libraries(el_deps_plat INTERFACE
    ${EL_X11_LIB} ${EL_XEXT_LIB} ${EL_XRANDR_LIB} ${EL_XCURSOR_LIB}
    ${EL_XKBCOMMON_LIB} ${EL_DBUS_LIB})
endfunction()
