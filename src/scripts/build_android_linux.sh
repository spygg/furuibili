#!/usr/bin/env bash
# 福瑞哔哩哔哩 —— Android arm64-v8a 构建（CI 与 Linux/macOS 主机用）
#
#   用法：QT_ANDROID=~/Qt/6.11.3/android_arm64_v8a \
#         QT_HOST=~/Qt/6.11.3/gcc_64 \
#         ANDROID_NDK_ROOT=~/Android/Sdk/ndk/27.2.12479018 \
#         bash src/scripts/build_android_linux.sh
#
# 只跑 CMake → androiddeployqt → gradle，产出未签名 APK；签名由 CI 或手工执行。
# Windows 主机请用同目录的 build_android.bat（它会一并签名）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build/android}"

QT_ANDROID="${QT_ANDROID:-${QT_ROOT_DIR%/}/android_arm64_v8a}"
QT_HOST="${QT_HOST:-${QT_ROOT_DIR%/}/gcc_64}"
ANDROID_ABI="${ANDROID_ABI:-arm64-v8a}"

[ -x "$QT_ANDROID/bin/qt-cmake" ] || { echo "[error] 找不到 Qt for Android：$QT_ANDROID"; exit 1; }
[ -n "${ANDROID_NDK_ROOT:-}" ] || { echo "[error] 需要 ANDROID_NDK_ROOT"; exit 1; }

echo "[qt]   $QT_ANDROID"
echo "[host] $QT_HOST"
echo "[ndk]  $ANDROID_NDK_ROOT"

# 注意：不要传 -DCMAKE_TOOLCHAIN_FILE=<ndk>。qt-cmake 自己导出了
# CMAKE_TOOLCHAIN_FILE=qt.toolchain.cmake，覆盖它会让 configure 报
# "The detected version of Ninja () is less than 1.3" 这种完全不相干的错。
# 内置 FFmpeg 是 DASH 音视频合并后端，本地默认自编译。
# GitHub Actions 的 runner 上 configure 阶段调 build_ffmpeg_android.sh 会失败，
# 所以 CI 可以设 BILI_ANDROID_FFMPEG=OFF 跳过（运行时回退单文件 MP4 下载）。
FFMPEG_FLAG="-DBILI_AUTO_BUILD_FFMPEG=${BILI_ANDROID_FFMPEG:-ON}"

"$QT_ANDROID/bin/qt-cmake" -S "$ROOT" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    "$FFMPEG_FLAG" \
    -DQT_HOST_PATH="$QT_HOST" \
    -DANDROID_ABI="$ANDROID_ABI" \
    -DANDROID_PLATFORM=android-24 \
    -DANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-}" \
    -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT"

cmake --build "$BUILD" --target FuruiBilibili_make_apk

# gradle 守护进程会一直攥着构建管道的 stdout，看起来像卡住；编完就停掉
if [ -x "$BUILD/android-build/gradlew" ]; then
    ( cd "$BUILD/android-build" && ./gradlew --stop >/dev/null 2>&1 || true )
fi

# Qt 6.8 把 android-build 放在 $BUILD/ 下，Qt 6.11 放在 $BUILD/src/ 下，
# 两处都找，避免换 Qt 版本后 CI 静默拿到旧包或 cp 失败。
UNSIGNED=""
for candidate in \
    "$BUILD/android-build/build/outputs/apk/release/android-build-release-unsigned.apk" \
    "$BUILD/src/android-build/build/outputs/apk/release/android-build-release-unsigned.apk"; do
    if [ -f "$candidate" ]; then
        UNSIGNED="$candidate"
        break
    fi
done
[ -n "$UNSIGNED" ] || { echo "[error] 找不到 androiddeployqt 产出的未签名 APK（已试 $BUILD/android-build 与 $BUILD/src/android-build）"; exit 1; }

mkdir -p "$ROOT/bin_android"
cp "$UNSIGNED" "$ROOT/bin_android/FuruiBilibili-android-$ANDROID_ABI-unsigned.apk"
echo "未签名 APK：$ROOT/bin_android/FuruiBilibili-android-$ANDROID_ABI-unsigned.apk"
