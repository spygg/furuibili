#!/usr/bin/env sh
# 福瑞哔哩哔哩 - Android NDK「FFmpeg DASH 合并后端」构建脚本
#
# 与桌面版使用同一份 FFmpeg 6.1.2 源码，只编 remux 必需的最小组件：
#   mov demuxer + mp4 muxer + aac_adtstoasc BSF + file/pipe/fd protocol
# 不编 decoder/encoder/network/TLS，产物是静态 .a，直接链进 app 的 .so。
#
# 必需环境变量（CMake 会自动传）：
#   FURUI_FFMPEG_NDK   Android NDK 根目录
#   FURUI_FFMPEG_ABI   arm64-v8a / armeabi-v7a / x86_64 / x86
#   FURUI_FFMPEG_API   Android API 级别，默认 24
#   FURUI_FFMPEG_ROOT  产物目录（含 include/lib）
#   FURUI_FFMPEG_BUILD 中间构建目录
#
# 可选：
#   FURUI_FFMPEG_JOBS          并行度，默认 8
#   FURUI_FFMPEG_MAKE          指定 GNU make（Windows 默认 mingw32-make）
#   FURUI_FFMPEG_RECONFIGURE=1 强制重跑 configure（先 distclean，不删源码）
#   FURUI_FFMPEG_STAMP_FILE    工具链指纹文件，编译时写入 <root>/.toolchain

set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
SRC_DIR=$(cd "$SCRIPT_DIR/.." && pwd)
ROOT_DIR=$(cd "$SRC_DIR/.." && pwd)

# 若 cygpath 可用就把 Windows 盘符路径转成 Git Bash 的 /d/... 路径。
to_unix_path() {
    _p=$1
    case "$_p" in
        [A-Za-z]:[/\\]*)
            if command -v cygpath >/dev/null 2>&1; then cygpath -u "$_p"
            else printf '%s' "$_p" | sed -e 's#\\#/#g' -e 's#^\([A-Za-z]\):#/\L\1#' ; fi ;;
        *) printf '%s' "$_p" ;;
    esac
}

FFMPEG_VERSION=${FURUI_FFMPEG_VERSION:-6.1.2}
FFMPEG_SRC=$(to_unix_path "${FURUI_FFMPEG_SRC:-"$SRC_DIR/thirdparty/ffmpeg/FFmpeg-n$FFMPEG_VERSION"}")
FFMPEG_OUT=$(to_unix_path "${FURUI_FFMPEG_ROOT:-"$ROOT_DIR/build_output/ffmpeg-android"}")
FFMPEG_BUILD=$(to_unix_path "${FURUI_FFMPEG_BUILD:-"$ROOT_DIR/build/ffmpeg-android"}")
NDK=$(to_unix_path "${FURUI_FFMPEG_NDK:-}")
FFMPEG_ABI=${FURUI_FFMPEG_ABI:-arm64-v8a}
ANDROID_API=${FURUI_FFMPEG_API:-24}
JOBS=${FURUI_FFMPEG_JOBS:-8}

UNAME_S=$(uname -s)
case "$UNAME_S" in
    MINGW*|MSYS*|CYGWIN*) PLATFORM=windows; HOST_TAG=windows-x86_64; EXE=.exe ;;
    Darwin*)              PLATFORM=macos;   HOST_TAG=darwin-x86_64;  EXE= ;;
    *)                    PLATFORM=linux;   HOST_TAG=linux-x86_64;   EXE= ;;
esac

echo "=============================================================="
echo " FuruiBilibili Android FFmpeg DASH mux backend"
echo "  abi      : $FFMPEG_ABI (api $ANDROID_API)"
echo "  source   : $FFMPEG_SRC"
echo "  ndk      : $NDK"
echo "  build    : $FFMPEG_BUILD"
echo "  install  : $FFMPEG_OUT"
echo "=============================================================="

if [ -z "$NDK" ] || [ ! -d "$NDK" ]; then
    echo "错误: 请设置 FURUI_FFMPEG_NDK=<Android NDK 根目录>" >&2
    exit 1
fi
if [ ! -f "$FFMPEG_SRC/configure" ]; then
    echo "错误: 找不到 FFmpeg 源码 $FFMPEG_SRC/configure" >&2
    exit 1
fi

case "$FFMPEG_ABI" in
    arm64-v8a)
        TARGET=aarch64-linux-android; ARCH=aarch64; CPU=armv8-a ;;
    armeabi-v7a)
        TARGET=armv7a-linux-android; ARCH=arm; CPU=armv7-a ;;
    x86_64)
        # FFmpeg 会把 --cpu 原样传给 clang -march；clang 认 x86-64（连字符），不认 x86_64。
        TARGET=x86_64-linux-android; ARCH=x86_64; CPU=x86-64 ;;
    x86)
        TARGET=i686-linux-android; ARCH=x86; CPU=i686 ;;
    *)
        echo "错误: 不支持的 ABI: $FFMPEG_ABI" >&2
        exit 1 ;;
esac

# 增量复用：三个静态库 + 公共头齐全就跳过
LIBS_OK=1
for _lib in libavformat libavcodec libavutil; do
    [ -f "$FFMPEG_OUT/lib/$_lib.a" ] || LIBS_OK=0
done
[ -f "$FFMPEG_OUT/include/libavutil/avutil.h" ] || LIBS_OK=0
if [ "$LIBS_OK" -eq 1 ] && [ "${FURUI_FFMPEG_RECONFIGURE:-0}" != "1" ]; then
    echo ">>> FFmpeg 产物已存在，跳过编译（增量构建）: $FFMPEG_OUT/lib"
    exit 0
fi

mkdir -p "$FFMPEG_BUILD" "$FFMPEG_OUT/lib" "$FFMPEG_OUT/include" "$FFMPEG_BUILD/tmp"

TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/$HOST_TAG"
SYSROOT="$TOOLCHAIN/sysroot"
if [ ! -d "$TOOLCHAIN" ]; then
    echo "错误: 找不到 NDK 工具链目录 $TOOLCHAIN" >&2
    exit 1
fi

# NDK 27 Windows: per-API clang wrapper is a bash script; inside FFmpeg configure's
# compiler test it can fail with "No such file or directory". Use clang.exe + --target.
if [ "$PLATFORM" = "windows" ]; then
    CC_BIN="$TOOLCHAIN/bin/clang$EXE --target=$TARGET$ANDROID_API"
    CXX_BIN="$TOOLCHAIN/bin/clang++$EXE --target=$TARGET$ANDROID_API"
    if [ ! -x "$TOOLCHAIN/bin/clang$EXE" ]; then
        echo "error: NDK clang not found: $TOOLCHAIN/bin/clang$EXE" >&2
        exit 1
    fi
else
    CC_BIN="$TOOLCHAIN/bin/$TARGET$ANDROID_API-clang"
    CXX_BIN="$TOOLCHAIN/bin/$TARGET$ANDROID_API-clang++"
    if [ ! -x "$CC_BIN" ]; then
        echo "error: NDK clang not found: $CC_BIN" >&2
        exit 1
    fi
fi
AR_BIN="$TOOLCHAIN/bin/llvm-ar$EXE"
RANLIB_BIN="$TOOLCHAIN/bin/llvm-ranlib$EXE"
NM_BIN="$TOOLCHAIN/bin/llvm-nm$EXE"
STRIP_BIN="$TOOLCHAIN/bin/llvm-strip$EXE"

# FFmpeg 的 Makefile 里有直接调用 make 的子规则。Windows 下 Git Bash 自带
# 的 make 不一定存在，统一用 shim 指向 mingw32-make（Qt MinGW 自带）。
MAKE_BIN=${FURUI_FFMPEG_MAKE:-}
if [ -z "$MAKE_BIN" ]; then
    if [ "$PLATFORM" = "windows" ]; then
        MAKE_BIN=$(command -v mingw32-make || true)
        [ -n "$MAKE_BIN" ] || MAKE_BIN=$(command -v make || true)
    else
        MAKE_BIN=$(command -v make || true)
    fi
fi
if [ -z "$MAKE_BIN" ]; then
    echo "错误: 找不到 GNU make，请设置 FURUI_FFMPEG_MAKE" >&2
    exit 1
fi

if [ "$PLATFORM" = "windows" ]; then
    MSYS=${MSYS:-winsymlinks:lnk}
    export MSYS
    TMPDIR="$FFMPEG_BUILD/tmp"
    TMP="$TMPDIR"
    TEMP="$TMPDIR"
    export TMPDIR TMP TEMP
fi

SHIM_DIR="$FFMPEG_BUILD/.tools"
mkdir -p "$SHIM_DIR"
printf '#!/bin/sh\nexec "%s" "$@"\n' "$MAKE_BIN" > "$SHIM_DIR/make"
chmod +x "$SHIM_DIR/make"
PATH="$SHIM_DIR:$PATH"
export PATH

# Windows 原生 make 不认 /d/... 挂载路径，prefix 用 D:/... 形式
CFG_PREFIX="$FFMPEG_OUT"
if [ "$PLATFORM" = "windows" ] && command -v cygpath >/dev/null 2>&1; then
    CFG_PREFIX=$(cygpath -m "$FFMPEG_OUT")
fi

# 与桌面脚本一致：Windows 上做 in-tree 构建，绕开 src 符号链接问题。
CFG_BUILD="$FFMPEG_BUILD/in-tree"
if [ ! -f "$CFG_BUILD/configure" ]; then
    cp -R "$FFMPEG_SRC" "$CFG_BUILD"
fi
if [ "${FURUI_FFMPEG_RECONFIGURE:-0}" = "1" ] && [ -f "$CFG_BUILD/ffbuild/config.mak" ]; then
    echo ">>> 工具链变化，先 distclean（不删除源码）"
    "$MAKE_BIN" -C "$CFG_BUILD" distclean >/dev/null 2>&1 || true
fi

echo ">>> configure: target=$TARGET arch=$ARCH api=$ANDROID_API"
set -- \
    --prefix="$CFG_PREFIX" \
    --target-os=android \
    --arch="$ARCH" --cpu="$CPU" \
    --cc="$CC_BIN" --cxx="$CXX_BIN" --ld="$CC_BIN" \
    --ar="$AR_BIN" --ranlib="$RANLIB_BIN" --nm="$NM_BIN" --strip="$STRIP_BIN" \
    --sysroot="$SYSROOT" \
    --enable-cross-compile \
    --cross-prefix="$TARGET-" \
    --disable-debug --disable-doc --disable-programs \
    --disable-avdevice --disable-avfilter --disable-postproc \
    --disable-encoders --disable-decoders --disable-devices --disable-filters \
    --disable-hwaccels --disable-autodetect \
    --disable-asm --disable-x86asm \
    --disable-everything \
    --enable-avformat --enable-avcodec --enable-avutil \
    --enable-static --disable-shared --enable-pic \
    --enable-protocol=file,pipe,fd \
    --enable-demuxer=mov \
    --enable-muxer=mp4 \
    --enable-parser=h264,hevc,aac \
    --enable-bsf=aac_adtstoasc \
    --extra-cflags="-fPIC -DANDROID -Os" \
    --extra-ldflags="-fPIC" \
    --disable-network --disable-openssl --disable-gnutls --disable-mbedtls \
    --disable-schannel --disable-securetransport

( cd "$CFG_BUILD" && "$CFG_BUILD/configure" "$@" ) > "$CFG_BUILD/configure.log" 2>&1 || {
    echo "错误: FFmpeg configure 失败，日志尾部：" >&2
    tail -60 "$CFG_BUILD/configure.log" >&2
    exit 1
}
echo ">>> configure 通过（日志: $CFG_BUILD/configure.log）"

echo ">>> make -j$JOBS ..."
"$MAKE_BIN" -C "$CFG_BUILD" -j"$JOBS" > "$CFG_BUILD/build.log" 2>&1 || {
    echo "错误: FFmpeg 编译失败，日志尾部：" >&2
    tail -60 "$CFG_BUILD/build.log" >&2
    exit 1
}

echo ">>> 安装静态库与公共头 ..."
mkdir -p "$FFMPEG_OUT/lib/pkgconfig"
for _lib in libavformat libavcodec libavutil; do
    mkdir -p "$FFMPEG_OUT/include/$_lib"
    cp "$CFG_BUILD/$_lib"/*.h "$FFMPEG_OUT/include/$_lib/" 2>/dev/null || true
    cp "$CFG_BUILD/$_lib/$_lib.a" "$FFMPEG_OUT/lib/"
    [ -f "$CFG_BUILD/$_lib/$_lib.pc" ] && \
        cp "$CFG_BUILD/$_lib/$_lib.pc" "$FFMPEG_OUT/lib/pkgconfig/"
done
for _hdr in avconfig.h ffversion.h; do
    [ -f "$CFG_BUILD/libavutil/$_hdr" ] && \
        cp "$CFG_BUILD/libavutil/$_hdr" "$FFMPEG_OUT/include/libavutil/"
done

for _lib in libavformat libavcodec libavutil; do
    [ -f "$FFMPEG_OUT/lib/$_lib.a" ] || {
        echo "错误: 缺少产物 $FFMPEG_OUT/lib/$_lib.a" >&2
        exit 1
    }
done

if [ -n "${FURUI_FFMPEG_STAMP_FILE:-}" ]; then
    STAMP_SRC=$(to_unix_path "$FURUI_FFMPEG_STAMP_FILE")
    [ -f "$STAMP_SRC" ] && cp "$STAMP_SRC" "$FFMPEG_OUT/.toolchain"
fi

echo ">>> 完成: $FFMPEG_OUT"
ls -1 "$FFMPEG_OUT/lib"
