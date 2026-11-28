#!/usr/bin/env sh
# 福瑞哔哩哔哩 - 桌面「自编译 FFmpeg 合并后端」构建脚本
#
# 用途：把 B 站 DASH 下载下来的 fMP4 视频轨与音频轨 remux 成一个 MP4。
# 与福瑞音乐的播放器版 FFmpeg 相比：
#   · 不需要解码器（stream copy 即可），也不需要 swscale / swresample；
#   · 必须打开 mov demuxer + mp4 muxer + aac_adtstoasc BSF；
#   · 全程只读本地文件，不需要网络与 TLS 后端。
# 构建机制沿用福瑞音乐：Git Bash + MinGW、configure 阶段自编译、ABI 指纹分目录、
# 产物已存在就跳过、默认绝不删除任何已有构建产物。
#
# 产物：<repo>/build_output/ffmpeg-mux/{include,lib}
#   libavformat.a libavcodec.a libavutil.a
#
# 用法（任意平台，POSIX sh）：
#   sh src/scripts/build_ffmpeg.sh                      # 增量，已有产物则跳过
#   sh src/scripts/build_ffmpeg.sh -j 16                # 指定并行度
#   FURUI_FFMPEG_ROOT=/opt/ffmpeg sh ...                # 自定义产物目录
#   FURUI_FFMPEG_SRC=/path/FFmpeg  sh ...                # 自定义源码目录
#   FURUI_FFMPEG_RECONFIGURE=1 sh ...                   # 强制重跑 configure（不删产物）
#   FURUI_FFMPEG_CC=E:/Qt/Tools/mingw1310_64/bin/gcc.exe # 指定与 Qt 相同的 gcc
#   FURUI_FFMPEG_STAMP_FILE=/path/toolchain.txt sh ...  # CMake 传来的工具链指纹
#
# Windows 需要 Git Bash（提供 sh/perl）；MinGW 工具链可用
#   FURUI_MINGW_BIN=<Qt>/Tools/mingw1310_64/bin 指定。
# CMake 的桌面构建会在 configure 阶段调用本脚本（见 src/cmake/FuruiFfmpeg.cmake）。

set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
SRC_DIR=$(cd "$SCRIPT_DIR/.." && pwd)
ROOT_DIR=$(cd "$SRC_DIR/.." && pwd)

FFMPEG_VERSION=${FURUI_FFMPEG_VERSION:-6.1.2}
FFMPEG_SRC=${FURUI_FFMPEG_SRC:-"$SRC_DIR/thirdparty/ffmpeg/FFmpeg-n$FFMPEG_VERSION"}
FFMPEG_OUT=${FURUI_FFMPEG_ROOT:-"$ROOT_DIR/build_output/ffmpeg-mux"}
FFMPEG_BUILD=${FURUI_FFMPEG_BUILD:-"$ROOT_DIR/build/ffmpeg-mux"}
JOBS=${FURUI_FFMPEG_JOBS:-8}
case "${1:-}" in -j) JOBS=${2:-8}; shift 2 ;; esac

UNAME_S=$(uname -s)
case "$UNAME_S" in
    MINGW*|MSYS*|CYGWIN*) PLATFORM=windows ;;
    Darwin*)              PLATFORM=macos ;;
    *)                    PLATFORM=linux ;;
esac

# POSIX 路径：Git Bash 下 pwd 已是 /g/... 形式；用户传 Windows 路径时用 cygpath 转
to_unix_path() {
    _p=$1
    case "$_p" in
        [A-Za-z]:[/\\]*)
            if command -v cygpath >/dev/null 2>&1; then cygpath -u "$_p"
            else printf '%s' "$_p" | sed -e 's#\\#/#g' -e 's#^\([A-Za-z]\):#/\L\1#' ; fi ;;
        *) printf '%s' "$_p" ;;
    esac
}
FFMPEG_SRC=$(to_unix_path "$FFMPEG_SRC")
FFMPEG_OUT=$(to_unix_path "$FFMPEG_OUT")
FFMPEG_BUILD=$(to_unix_path "$FFMPEG_BUILD")

echo "=============================================================="
echo " FuruiBilibili FFmpeg DASH mux backend"
echo "  platform : $PLATFORM ($UNAME_S / $(uname -m))"
echo "  source   : $FFMPEG_SRC"
echo "  build    : $FFMPEG_BUILD"
echo "  install  : $FFMPEG_OUT"
echo "=============================================================="

if [ ! -f "$FFMPEG_SRC/configure" ]; then
    echo "错误: 找不到 FFmpeg 源码 $FFMPEG_SRC/configure" >&2
    echo "请确认 src/thirdparty/ffmpeg/FFmpeg-n$FFMPEG_VERSION 已就位" >&2
    exit 1
fi

# 增量约定：三个库齐全且公共头已装就复用，绝不删除已有产物
LIBS_OK=1
for _lib in libavformat libavcodec libavutil; do
    [ -f "$FFMPEG_OUT/lib/$_lib.a" ] || LIBS_OK=0
done
[ -f "$FFMPEG_OUT/include/libavutil/avutil.h" ] || LIBS_OK=0
if [ "$LIBS_OK" -eq 1 ] && [ "${FURUI_FFMPEG_RECONFIGURE:-0}" != "1" ]; then
    echo ">>> FFmpeg 产物已存在，跳过编译（增量构建）: $FFMPEG_OUT/lib"
    if [ ! -f "$FFMPEG_OUT/.toolchain" ]; then
        echo "    [note] 该目录没有 .toolchain 指纹（旧脚本产物）；CMake 无法核验 ABI，"
        echo "           会自动改用带工具链 tag 的目录重编，旧产物保持不动。"
    fi
    echo "    需要重配请用 FURUI_FFMPEG_RECONFIGURE=1（不会删除已有产物）"
    exit 0
fi

mkdir -p "$FFMPEG_BUILD" "$FFMPEG_OUT/lib" "$FFMPEG_OUT/include" "$FFMPEG_BUILD/tmp"

# Windows 上 FFmpeg 的 out-of-tree 构建依赖一个名为 src 的符号链接指向源码，
# 原生 mingw32-make / gcc 不认 MSYS 的符号链接，编译会报
# "src/libavformat/aviobuf.c: No such file or directory"。
# 因此 Windows 改为把源码复制到构建目录，做 in-tree 构建（只需一次）。
CFG_SRC="$FFMPEG_SRC"
CFG_BUILD="$FFMPEG_BUILD"
if [ "$PLATFORM" = "windows" ]; then
    CFG_BUILD="$FFMPEG_BUILD/in-tree"
    if [ ! -f "$CFG_BUILD/configure" ]; then
        cp -R "$FFMPEG_SRC" "$CFG_BUILD"
    fi
    CFG_SRC="$CFG_BUILD"
fi

# Git Bash 下 Windows 的 TMPDIR 是 "C:\Users\...\Temp"（反斜杠），FFmpeg
# configure 的 sanity test 会拼出 "C:Users.../test.exe" 这种坏路径并报
# "Unable to create and execute files"。临时目录换到工程内的 POSIX 路径。
if [ "$PLATFORM" = "windows" ]; then
    # 非管理员/未开开发者模式时 Git Bash 不能创建真符号链接，
    # FFmpeg configure 的探测会失败；退化成 .lnk 即可。
    MSYS=${MSYS:-winsymlinks:lnk}
    export MSYS
    TMPDIR="$FFMPEG_BUILD/tmp"
    TMP="$TMPDIR"
    TEMP="$TMPDIR"
    export TMPDIR TMP TEMP
fi

# ---- 工具链 ----------------------------------------------------------
# CMake 自动编译时会同时传入 FURUI_FFMPEG_CC（CMAKE_C_COMPILER 的原生路径）
# 与 FURUI_MINGW_BIN（编译器所在 bin）。这样 Qt 5.7 mingw53_32 这类 32 位
# 老工具链也能编出 ABI 一致的 .a，不会误用默认的 64 位 MinGW 8.1。
CC_BIN=cc
MAKE_BIN=make
case "$PLATFORM" in
    windows)
        # 与 Qt5 MinGW 用同一套 gcc，保证静态库 ABI 一致
        MINGW_BIN=${FURUI_MINGW_BIN:-}
        if [ -z "$MINGW_BIN" ] && [ -n "${FURUI_FFMPEG_CC:-}" ]; then
            MINGW_BIN=$(dirname "$FURUI_FFMPEG_CC")
        fi
        if [ -z "$MINGW_BIN" ]; then
            echo "错误: 请设置 FURUI_MINGW_BIN=<Qt>/Tools/mingw1310_64/bin" >&2
            exit 1
        fi
        MINGW_BIN=$(to_unix_path "$MINGW_BIN")
        if [ -x "$MINGW_BIN/gcc.exe" ]; then
            PATH="$MINGW_BIN:$PATH"
            export PATH
        fi
        # --cc 必须保留 Windows 原生路径（E:/...）：configure 生成的
        # config.mak 由原生 mingw32-make.exe 执行，它不认 /e/... 这类 MSYS 路径。
        CC_BIN=${FURUI_FFMPEG_CC:-gcc}
        if command -v mingw32-make >/dev/null 2>&1; then
            MAKE_BIN=$(command -v mingw32-make)
        elif [ -x "$MINGW_BIN/mingw32-make.exe" ]; then
            MAKE_BIN="$MINGW_BIN/mingw32-make.exe"
        else
            echo "错误: 找不到 mingw32-make，请设置 FURUI_MINGW_BIN" >&2
            exit 1
        fi
        # FFmpeg 的 Makefile 里有直接写 make 的子规则，放一个 shim 到 PATH 最前
        SHIM_DIR="$FFMPEG_BUILD/.tools"
        mkdir -p "$SHIM_DIR"
        printf '#!/bin/sh\nexec "%s" "$@"\n' "$MAKE_BIN" > "$SHIM_DIR/make"
        chmod +x "$SHIM_DIR/make"
        PATH="$SHIM_DIR:$PATH"
        export PATH
        ;;
    macos)  CC_BIN=${FURUI_FFMPEG_CC:-clang} ;;
    linux)  CC_BIN=${FURUI_FFMPEG_CC:-gcc} ;;
esac
echo ">>> cc=$CC_BIN  make=$MAKE_BIN"

# DASH 两段都是事先下载到本地的文件，remux 只需要 file 协议，不碰网络/TLS。
TLS_FLAGS="--disable-network --disable-openssl --disable-gnutls --disable-mbedtls --disable-schannel --disable-securetransport"

# 原生 mingw32-make.exe 不认 MSYS 的 /g/... 挂载路径，prefix 要给 G:/... 形式
CFG_PREFIX="$FFMPEG_OUT"
if [ "$PLATFORM" = "windows" ] && command -v cygpath >/dev/null 2>&1; then
    CFG_PREFIX=$(cygpath -m "$FFMPEG_OUT")
fi

# ---- remux 所需的最小组件集 -------------------------------------------
# --disable-everything 之后逐个点名：fMP4 分段由 mov demuxer 读，mp4 muxer
# 写回；视频/音频都是 stream copy，不需要任何 encoder/decoder。
# aac_adtstoasc 必须开：fMP4 里的 AAC 是裸 ADTS 配置，直接写进普通 MP4
# 会生成播放器识别不了的音轨。
set -- \
    --prefix="$CFG_PREFIX" \
    --cc="$CC_BIN" --ld="$CC_BIN" \
    --disable-debug --disable-doc --disable-programs \
    --disable-avdevice --disable-avfilter --disable-postproc \
    --disable-encoders --disable-decoders --disable-devices --disable-filters \
    --disable-hwaccels --disable-autodetect \
    --disable-x86asm \
    --disable-everything \
    --enable-avformat --enable-avcodec --enable-avutil \
    --enable-static --disable-shared --enable-pic \
    --enable-protocol=file,pipe,fd \
    --enable-demuxer=mov \
    --enable-muxer=mp4 \
    --enable-parser=h264,hevc,aac \
    --enable-bsf=aac_adtstoasc \
    $TLS_FLAGS

echo ">>> configure（in-tree: $CFG_BUILD）..."
( cd "$CFG_BUILD" && "$CFG_SRC/configure" "$@" ) > "$CFG_BUILD/configure.log" 2>&1 || {
    echo "错误: FFmpeg configure 失败，日志尾部：" >&2
    tail -40 "$CFG_BUILD/configure.log" >&2
    exit 1
}
echo ">>> configure 通过（日志: $CFG_BUILD/configure.log）"

echo ">>> make -j$JOBS ..."
"$MAKE_BIN" -C "$CFG_BUILD" -j"$JOBS" > "$CFG_BUILD/build.log" 2>&1 || {
    echo "错误: FFmpeg 编译失败，日志尾部：" >&2
    tail -40 "$CFG_BUILD/build.log" >&2
    exit 1
}

# 不用 make install：Windows 上 MSYS 的 install 会把 G:/... 形式的路径拆坏
# （"target 'G:/.../src/thirdp' is not a directory"）。reference 的 mac
# 脚本也是手工拷头，这里统一成跨平台一致的做法。
echo ">>> 安装静态库与公共头 ..."
mkdir -p "$FFMPEG_OUT/lib/pkgconfig"
for _lib in libavformat libavcodec libavutil; do
    mkdir -p "$FFMPEG_OUT/include/$_lib"
    cp "$CFG_SRC/$_lib"/*.h "$FFMPEG_OUT/include/$_lib/" 2>/dev/null || true
    cp "$CFG_BUILD/$_lib/$_lib.a" "$FFMPEG_OUT/lib/"
    [ -f "$CFG_BUILD/$_lib/$_lib.pc" ] && \
        cp "$CFG_BUILD/$_lib/$_lib.pc" "$FFMPEG_OUT/lib/pkgconfig/"
done
# configure 生成的公共头不在源码树里
for _hdr in avconfig.h ffversion.h; do
    [ -f "$CFG_BUILD/libavutil/$_hdr" ] && \
        cp "$CFG_BUILD/libavutil/$_hdr" "$FFMPEG_OUT/include/libavutil/"
done

for _lib in libavformat libavcodec libavutil; do
    if [ ! -f "$FFMPEG_OUT/lib/$_lib.a" ]; then
        echo "错误: 缺少产物 $FFMPEG_OUT/lib/$_lib.a" >&2
        exit 1
    fi
done

# CMake 传入的工具链指纹：只有本次真的编译安装过才落盘，用于下次
# configure 判断能否复用（32/64 位、不同 gcc 的静态库绝不能混链）。
# 手工跑脚本时没有这个变量，产物目录保持无标记，CMake 会保守重编一份。
if [ -n "${FURUI_FFMPEG_STAMP_FILE:-}" ]; then
    STAMP_SRC=$(to_unix_path "$FURUI_FFMPEG_STAMP_FILE")
    if [ -f "$STAMP_SRC" ]; then
        cp "$STAMP_SRC" "$FFMPEG_OUT/.toolchain"
        echo ">>> 工具链指纹: $FFMPEG_OUT/.toolchain"
    fi
fi

echo ">>> 完成: $FFMPEG_OUT"
ls -1 "$FFMPEG_OUT/lib"
