# 内置 FFmpeg —— B 站 DASH 下载的音视频合并后端
#
# 只做一件事：把已下载到本地的 fMP4 视频轨 + 音频轨 stream copy 成 MP4。
# 因此需要 mov demuxer / mp4 muxer / aac_adtstoasc BSF，不需要任何编解码器。
#
# 构建方式沿用福瑞音乐的 FFmpeg 工程：configure 阶段调用 shell 脚本自编译
# 静态库，按工具链指纹分目录，产物已存在就复用（永不删除旧产物）。
# 与它不同的是这里对 Qt 6 也生效（原工程对 Qt6/Android 直接 return），
# 并且对外暴露 imported target 而不是裸变量。
#
# 对外变量：
#   BILI_HAVE_FFMPEG    是否可用
#   BILI_FFMPEG_TARGETS 需要链接的 target 列表
#   BILI_FFMPEG_INCLUDE 头文件根目录

set(BILI_HAVE_FFMPEG OFF)
set(BILI_FFMPEG_TARGETS "")
set(BILI_FFMPEG_INCLUDE "")

option(BILI_AUTO_BUILD_FFMPEG "桌面构建时自动编译内置 FFmpeg 合并后端" ON)
set(BILI_FFMPEG_VERSION "6.1.2" CACHE STRING "内置 FFmpeg 版本")
set(BILI_FFMPEG_ROOT "" CACHE PATH "FFmpeg 产物根目录（留空则自动按工具链分目录）")
set(BILI_FFMPEG_JOBS "8" CACHE STRING "FFmpeg 编译并行度")

set(_bili_ff_src "${CMAKE_CURRENT_LIST_DIR}/../thirdparty/ffmpeg/FFmpeg-n${BILI_FFMPEG_VERSION}")
set(_bili_ff_script "${CMAKE_CURRENT_LIST_DIR}/../scripts/build_ffmpeg.sh")
get_filename_component(_bili_ff_src "${_bili_ff_src}" ABSOLUTE)
get_filename_component(_bili_ff_script "${_bili_ff_script}" ABSOLUTE)

# ------------------------------------------------------------------ Android
# Android 链接 NDK 交叉编译出来的 .so（见 README「下载与 DASH 合并」）。
# 产物按 ABI 分目录：<root>/android/<abi>/{include,lib}
if(ANDROID)
    set(_bili_ff_android_root "${BILI_FFMPEG_ROOT}")
    if(NOT _bili_ff_android_root)
        set(_bili_ff_android_root "${CMAKE_SOURCE_DIR}/build_output/ffmpeg-android")
    endif()
    set(_bili_ff_abi_dir "${_bili_ff_android_root}/${ANDROID_ABI}")
    set(_bili_ff_inc "${_bili_ff_abi_dir}/include")
    set(_bili_ff_lib "${_bili_ff_abi_dir}/lib")

    # 产物齐全就复用；BILI_AUTO_BUILD_FFMPEG=ON 时 configure 阶段自动交叉编译。
    set(_bili_ff_ready TRUE)
    if(NOT EXISTS "${_bili_ff_inc}/libavformat/avformat.h")
        set(_bili_ff_ready FALSE)
    endif()
    foreach(_lib avformat avcodec avutil)
        if(NOT EXISTS "${_bili_ff_lib}/lib${_lib}.a")
            set(_bili_ff_ready FALSE)
        endif()
    endforeach()

    set(_bili_ff_api "24")
    if(ANDROID_PLATFORM MATCHES "android-([0-9]+)")
        set(_bili_ff_api "${CMAKE_MATCH_1}")
    endif()

    if(BILI_AUTO_BUILD_FFMPEG AND NOT _bili_ff_ready)
        set(_bili_ff_ndk "${CMAKE_ANDROID_NDK}")
        if(NOT _bili_ff_ndk AND DEFINED ANDROID_NDK_ROOT)
            set(_bili_ff_ndk "${ANDROID_NDK_ROOT}")
        endif()
        if(NOT _bili_ff_ndk AND DEFINED ENV{ANDROID_NDK_ROOT})
            set(_bili_ff_ndk "$ENV{ANDROID_NDK_ROOT}")
        endif()
        if(NOT _bili_ff_ndk AND DEFINED ENV{ANDROID_SDK_ROOT})
            file(GLOB _bili_ff_ndks "$ENV{ANDROID_SDK_ROOT}/ndk/*")
            if(_bili_ff_ndks)
                list(GET _bili_ff_ndks -1 _bili_ff_ndk)
            endif()
        endif()

        # POSIX shell：Windows 用 Git Bash（与桌面脚本同一套探测逻辑）。
        set(_bili_ff_sh "")
        if(WIN32)
            if(DEFINED ENV{GIT_BASH} AND EXISTS "$ENV{GIT_BASH}")
                set(_bili_ff_bash "$ENV{GIT_BASH}")
            endif()
            find_program(_bili_ff_bash NAMES bash.exe
                         HINTS "$ENV{ProgramFiles}/Git/bin" "$ENV{LOCALAPPDATA}/Programs/Git/bin")
            if(NOT _bili_ff_bash)
                find_program(_bili_ff_git NAMES git.exe)
                if(_bili_ff_git)
                    get_filename_component(_bili_ff_git_cmd "${_bili_ff_git}" DIRECTORY)
                    find_program(_bili_ff_bash NAMES bash.exe
                                 HINTS "${_bili_ff_git_cmd}/../bin" "${_bili_ff_git_cmd}/../usr/bin")
                endif()
            endif()
            if(_bili_ff_bash)
                set(_bili_ff_sh "${_bili_ff_bash}")
            endif()
        else()
            set(_bili_ff_sh "/bin/sh")
        endif()

        # FFmpeg 只产 Makefile，需要 GNU make；优先 Qt 自带的 mingw32-make。
        set(_bili_ff_make "${FURUI_FFMPEG_MAKE}")
        if(NOT _bili_ff_make)
            set(_bili_ff_make_hints "")
            if(CMAKE_PREFIX_PATH)
                list(GET CMAKE_PREFIX_PATH 0 _bili_ff_qt_prefix)
                get_filename_component(_bili_ff_qt_ver "${_bili_ff_qt_prefix}" DIRECTORY)
                get_filename_component(_bili_ff_qt_root "${_bili_ff_qt_ver}" DIRECTORY)
                file(GLOB _bili_ff_make_hints "${_bili_ff_qt_root}/Tools/mingw*/bin")
            endif()
            find_program(_bili_ff_make NAMES mingw32-make.exe make.exe make
                         HINTS ${_bili_ff_make_hints})
        endif()

        if(NOT _bili_ff_ndk OR NOT _bili_ff_sh)
            message(WARNING "Android FFmpeg 无法自编译：找不到 NDK（${_bili_ff_ndk}）或 POSIX shell（${_bili_ff_sh}）；将回退单文件 MP4 下载")
        else()
            set(_bili_ff_script "${CMAKE_CURRENT_LIST_DIR}/../scripts/build_ffmpeg_android.sh")
            set(_bili_ff_build "${CMAKE_BINARY_DIR}/ffmpeg-android-${ANDROID_ABI}")
            set(_bili_ff_stamp "${CMAKE_BINARY_DIR}/ffmpeg-android-${ANDROID_ABI}.toolchain")
            file(WRITE "${_bili_ff_stamp}"
                 "ndk=${_bili_ff_ndk}\nabi=${ANDROID_ABI}\napi=${_bili_ff_api}\nffmpeg=${BILI_FFMPEG_VERSION}\n")
            set(_bili_ff_reconfigure "0")
            if(EXISTS "${_bili_ff_abi_dir}/.toolchain")
                file(READ "${_bili_ff_abi_dir}/.toolchain" _bili_ff_old_stamp)
                file(READ "${_bili_ff_stamp}" _bili_ff_new_stamp)
                if(NOT _bili_ff_old_stamp STREQUAL _bili_ff_new_stamp)
                    set(_bili_ff_reconfigure "1")
                endif()
            endif()

            file(TO_CMAKE_PATH "${_bili_ff_script}" _bili_ff_script_cmake)
            message(STATUS "Android FFmpeg：NDK 交叉编译 ${ANDROID_ABI} (api ${_bili_ff_api}) → ${_bili_ff_abi_dir}")
            # execute_process 没有 ENVIRONMENT 选项（只有 add_test 才有），
            # 环境变量用「cmake -E env」前缀传给子进程。
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -E env
                    "MSYS=winsymlinks:lnk"
                    "FURUI_FFMPEG_NDK=${_bili_ff_ndk}"
                    "FURUI_FFMPEG_ABI=${ANDROID_ABI}"
                    "FURUI_FFMPEG_API=${_bili_ff_api}"
                    "FURUI_FFMPEG_ROOT=${_bili_ff_abi_dir}"
                    "FURUI_FFMPEG_BUILD=${_bili_ff_build}"
                    "FURUI_FFMPEG_SRC=${_bili_ff_src}"
                    "FURUI_FFMPEG_VERSION=${BILI_FFMPEG_VERSION}"
                    "FURUI_FFMPEG_JOBS=${BILI_FFMPEG_JOBS}"
                    "FURUI_FFMPEG_STAMP_FILE=${_bili_ff_stamp}"
                    "FURUI_FFMPEG_RECONFIGURE=${_bili_ff_reconfigure}"
                    "FURUI_FFMPEG_MAKE=${_bili_ff_make}"
                "${_bili_ff_sh}" "${_bili_ff_script_cmake}"
                RESULT_VARIABLE _bili_ff_result
                OUTPUT_VARIABLE _bili_ff_out
                ERROR_VARIABLE _bili_ff_err
            )
            if(NOT _bili_ff_result EQUAL 0)
                message(WARNING "Android FFmpeg 交叉编译失败（DASH 合并将不可用）：\n${_bili_ff_out}\n${_bili_ff_err}")
            endif()
        endif()
    endif()

    set(_bili_ff_ready TRUE)
    if(NOT EXISTS "${_bili_ff_inc}/libavformat/avformat.h")
        set(_bili_ff_ready FALSE)
    endif()
    foreach(_lib avformat avcodec avutil)
        if(NOT EXISTS "${_bili_ff_lib}/lib${_lib}.a")
            set(_bili_ff_ready FALSE)
        endif()
    endforeach()

    if(_bili_ff_ready)
        foreach(_lib avformat avcodec avutil)
            add_library(bili_${_lib} STATIC IMPORTED)
            set_target_properties(bili_${_lib} PROPERTIES
                IMPORTED_LOCATION "${_bili_ff_lib}/lib${_lib}.a"
                INTERFACE_INCLUDE_DIRECTORIES "${_bili_ff_inc}")
            list(APPEND BILI_FFMPEG_TARGETS bili_${_lib})
        endforeach()
        # avformat/avcodec/avutil 之间有循环依赖，末尾再补一次 avutil。
        list(APPEND BILI_FFMPEG_TARGETS bili_avutil)
        add_library(bili_ffmpeg_sys INTERFACE IMPORTED)
        set_target_properties(bili_ffmpeg_sys PROPERTIES
            INTERFACE_LINK_LIBRARIES "m;z;${CMAKE_DL_LIBS}"
            # Qt 播放器自带 FFmpeg 7.x 的 libavformat/libavcodec/libavutil 共享库；
            # 静态链入 6.1.2 的 .a 时必须把符号封为本 so 内部私有，避免导出后
            # 参与全局符号抢占导致两套 FFmpeg ABI 混用。
            INTERFACE_LINK_OPTIONS "LINKER:--exclude-libs,libavformat.a:libavcodec.a:libavutil.a")
        list(APPEND BILI_FFMPEG_TARGETS bili_ffmpeg_sys)
        set(BILI_HAVE_FFMPEG ON)
        set(BILI_FFMPEG_INCLUDE "${_bili_ff_inc}")
        message(STATUS "Android FFmpeg: ${_bili_ff_lib}")
    else()
        message(STATUS "Android FFmpeg 未就绪（${_bili_ff_abi_dir}）：DASH 合并不可用，将回退单文件 MP4 下载")
    endif()
    return()
endif()

# ------------------------------------------------------------------ 桌面
if(NOT BILI_AUTO_BUILD_FFMPEG)
    message(STATUS "BILI_AUTO_BUILD_FFMPEG=OFF：跳过内置 FFmpeg 编译")
    return()
endif()

if(NOT EXISTS "${_bili_ff_src}/configure")
    message(WARNING "找不到内置 FFmpeg 源码：${_bili_ff_src}/configure")
    return()
endif()

# 静态库必须与主程序同一套 ABI：编译器 ID/版本 + 目标机器 + 位数进 tag，
# 切换 Qt 工具链后自动使用另一个目录，绝不复用不兼容的旧 .a。
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
                OUTPUT_VARIABLE _bili_ff_machine
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
string(MAKE_C_IDENTIFIER
       "${CMAKE_CXX_COMPILER_ID}_${CMAKE_CXX_COMPILER_VERSION}_${_bili_ff_machine}"
       _bili_ff_tag)
set(_bili_ff_prefix "${CMAKE_SOURCE_DIR}/build_output/ffmpeg-mux-${_bili_ff_tag}")
if(BILI_FFMPEG_ROOT)
    set(_bili_ff_prefix "${BILI_FFMPEG_ROOT}")
endif()
set(_bili_ff_build "${CMAKE_BINARY_DIR}/ffmpeg-mux-${_bili_ff_tag}")
set(_bili_ff_stamp "${CMAKE_BINARY_DIR}/ffmpeg-mux-${_bili_ff_tag}.toolchain")
file(WRITE "${_bili_ff_stamp}"
     "cxx=${CMAKE_CXX_COMPILER}\nversion=${CMAKE_CXX_COMPILER_VERSION}\nid=${CMAKE_CXX_COMPILER_ID}\nmachine=${_bili_ff_machine}\nffmpeg=${BILI_FFMPEG_VERSION}\n")

# 指纹不一致时强制脚本重跑 configure（脚本本身不会删除旧产物）
if(EXISTS "${_bili_ff_prefix}/.toolchain")
    file(READ "${_bili_ff_prefix}/.toolchain" _bili_ff_old_stamp)
    file(READ "${_bili_ff_stamp}" _bili_ff_new_stamp)
    if(NOT _bili_ff_old_stamp STREQUAL _bili_ff_new_stamp)
        set(_bili_ff_reconfigure TRUE)
    endif()
else()
    set(_bili_ff_reconfigure TRUE)
endif()
if(_bili_ff_reconfigure)
    set(_bili_ff_reconfigure_env "FURUI_FFMPEG_RECONFIGURE=1")
else()
    set(_bili_ff_reconfigure_env "FURUI_FFMPEG_RECONFIGURE=0")
endif()

# 找 POSIX shell：Windows 用 Git Bash，其它平台用 /bin/sh
set(_bili_ff_sh "")
if(WIN32)
    # 允许 GIT_BASH 环境变量直接指定（福瑞音乐的 .bat 也用这个变量）
    if(DEFINED ENV{GIT_BASH} AND EXISTS "$ENV{GIT_BASH}")
        set(_bili_ff_bash "$ENV{GIT_BASH}")
    endif()
    find_program(_bili_ff_bash NAMES bash.exe
                 HINTS "$ENV{ProgramFiles}/Git/bin" "$ENV{LOCALAPPDATA}/Programs/Git/bin")
    if(NOT _bili_ff_bash)
        # git.exe 通常在 <Git>/cmd/ 下，bash.exe 在 <Git>/bin/ 下
        find_program(_bili_ff_git NAMES git.exe)
        if(_bili_ff_git)
            get_filename_component(_bili_ff_git_cmd "${_bili_ff_git}" DIRECTORY)
            find_program(_bili_ff_bash NAMES bash.exe
                         HINTS "${_bili_ff_git_cmd}/../bin" "${_bili_ff_git_cmd}/../usr/bin")
        endif()
    endif()
    if(_bili_ff_bash)
        set(_bili_ff_sh "${_bili_ff_bash}")
    else()
        message(WARNING "找不到 Git Bash，无法自编译内置 FFmpeg；DASH 合并不可用")
        return()
    endif()
else()
    set(_bili_ff_sh "/bin/sh")
endif()

file(TO_CMAKE_PATH "${_bili_ff_script}" _bili_ff_script_cmake)
file(TO_CMAKE_PATH "${_bili_ff_src}" _bili_ff_src_cmake)
file(TO_CMAKE_PATH "${_bili_ff_prefix}" _bili_ff_prefix_cmake)
file(TO_CMAKE_PATH "${_bili_ff_stamp}" _bili_ff_stamp_cmake)

# FFmpeg 源码是 C，必须给它 C 编译器；主工程只启用 CXX，所以从 g++ 同目录推 gcc。
get_filename_component(_bili_ff_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
if(WIN32)
    find_program(_bili_ff_cc NAMES gcc.exe HINTS "${_bili_ff_cxx_dir}")
else()
    find_program(_bili_ff_cc NAMES gcc clang HINTS "${_bili_ff_cxx_dir}")
endif()
if(NOT _bili_ff_cc)
    set(_bili_ff_cc "${CMAKE_CXX_COMPILER}")
endif()

message(STATUS "内置 FFmpeg：configure 阶段自编译（${_bili_ff_tag}）→ ${_bili_ff_prefix_cmake}")
# execute_process 没有 ENVIRONMENT 选项（只有 add_test 才有），
# 环境变量用「cmake -E env」前缀传给子进程（与上面的 Android 分支一致）。
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
        # Windows 上 Git Bash 默认创建真符号链接，普通用户没有 SeCreateSymbolicLink
        # 权限时 FFmpeg configure 的探测会报 "Operation not permitted"。
        # winsymlinks:lnk 让它退化成 .lnk，configure 与 make 都能继续。
        "MSYS=winsymlinks:lnk"
        "FURUI_FFMPEG_ROOT=${_bili_ff_prefix_cmake}"
        "FURUI_FFMPEG_BUILD=${_bili_ff_build}"
        "FURUI_FFMPEG_SRC=${_bili_ff_src_cmake}"
        "FURUI_FFMPEG_VERSION=${BILI_FFMPEG_VERSION}"
        "FURUI_FFMPEG_JOBS=${BILI_FFMPEG_JOBS}"
        "FURUI_FFMPEG_CC=${_bili_ff_cc}"
        "FURUI_FFMPEG_STAMP_FILE=${_bili_ff_stamp_cmake}"
        "${_bili_ff_reconfigure_env}"
        "${_bili_ff_sh}" "${_bili_ff_script_cmake}"
    RESULT_VARIABLE _bili_ff_result
    OUTPUT_VARIABLE _bili_ff_out
    ERROR_VARIABLE _bili_ff_err
)
if(NOT _bili_ff_result EQUAL 0)
    message(WARNING "内置 FFmpeg 编译失败（DASH 合并将不可用）：\n${_bili_ff_out}\n${_bili_ff_err}")
    return()
endif()

set(_bili_ff_inc "${_bili_ff_prefix}/include")
foreach(_lib avformat avcodec avutil)
    if(NOT EXISTS "${_bili_ff_prefix}/lib/lib${_lib}.a")
        message(WARNING "缺少内置 FFmpeg 产物 lib${_lib}.a")
        return()
    endif()
    add_library(bili_${_lib} STATIC IMPORTED)
    set_target_properties(bili_${_lib} PROPERTIES
        IMPORTED_LOCATION "${_bili_ff_prefix}/lib/lib${_lib}.a"
        INTERFACE_INCLUDE_DIRECTORIES "${_bili_ff_inc}")
    list(APPEND BILI_FFMPEG_TARGETS bili_${_lib})
endforeach()

# avformat/avcodec/avutil 之间有循环依赖，末尾再重复一次 avutil 兜底
if(WIN32)
    set(_bili_ff_sys ws2_32 secur32 crypt32 bcrypt m z psapi advapi32 shell32 ole32 user32 gdi32)
elseif(APPLE)
    set(_bili_ff_sys m z "-framework CoreFoundation" "-framework Security")
else()
    set(_bili_ff_sys m z pthread dl)
endif()
add_library(bili_ffmpeg_sys INTERFACE IMPORTED)
set_target_properties(bili_ffmpeg_sys PROPERTIES
    INTERFACE_LINK_LIBRARIES "${_bili_ff_sys}")
list(APPEND BILI_FFMPEG_TARGETS bili_ffmpeg_sys)

set(BILI_HAVE_FFMPEG ON)
set(BILI_FFMPEG_INCLUDE "${_bili_ff_inc}")
message(STATUS "内置 FFmpeg 就绪：${_bili_ff_prefix}/lib")
