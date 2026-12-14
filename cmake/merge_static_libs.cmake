# 使用 ar MRI 脚本合并多个静态库为单一 .a 归档（兼容 GNU ar / llvm-ar / ARM 交叉 ar）
# 参数:
#   -DAR=<ar executable>
#   -DAR_SUBCOMMAND=<ar 前置子命令，缺省为空；zig 需要 "ar">
#   -DOUT=<output .a path>
#   -DLIBS=<semicolon-separated list of .a paths>

if (NOT DEFINED AR OR AR STREQUAL "")
  message(FATAL_ERROR "merge_static_libs.cmake: AR is required")
endif()
if (NOT DEFINED OUT OR OUT STREQUAL "")
  message(FATAL_ERROR "merge_static_libs.cmake: OUT is required")
endif()
if (NOT DEFINED LIBS OR LIBS STREQUAL "")
  message(FATAL_ERROR "merge_static_libs.cmake: LIBS is required")
endif()

get_filename_component(_out_dir "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")
file(REMOVE "${OUT}")

set(_mri_path "${OUT}.mri")
set(_mri_content "CREATE ${OUT}\n")
foreach(_lib IN LISTS LIBS)
  string(APPEND _mri_content "ADDLIB ${_lib}\n")
endforeach()
string(APPEND _mri_content "SAVE\nEND\n")
file(WRITE "${_mri_path}" "${_mri_content}")

execute_process(
  COMMAND "${AR}" ${AR_SUBCOMMAND} -M
  INPUT_FILE "${_mri_path}"
  RESULT_VARIABLE _rc
  ERROR_VARIABLE _err
)
file(REMOVE "${_mri_path}")

if (NOT _rc EQUAL 0)
  message(FATAL_ERROR "ar -M 合并静态库失败 (rc=${_rc}): ${_err}")
endif()
