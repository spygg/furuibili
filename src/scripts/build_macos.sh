#!/usr/bin/env bash
# 福瑞哔哩哔哩 —— macOS 构建（.app bundle + macdeployqt）
#
#   用法：QT_DIR=~/Qt/6.11.3/macos bash src/scripts/build_macos.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD="$ROOT/build/macos"
DIST="$ROOT/bin_qt6"
QT_DIR="${QT_DIR:-${QT_ROOT_DIR:-}}"

if [ -z "$QT_DIR" ]; then
    for cand in "$HOME/Qt/6.11.3/macos" /opt/Qt/6.11.3/macos "$HOME/Qt/6.8.3/macos"; do
        [ -x "$cand/bin/qmake" ] && QT_DIR="$cand" && break
    done
fi
[ -n "$QT_DIR" ] || { echo "[error] 找不到 Qt，请设置 QT_DIR"; exit 1; }
echo "[qt]  $QT_DIR"

cmake -S "$ROOT" -B "$BUILD" -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="$QT_DIR"
cmake --build "$BUILD" --parallel

APP="$BUILD/FuruiBilibili.app"
[ -d "$APP" ] || { echo "[error] 没有产出 .app bundle"; exit 1; }

# QML 打包在 qrc 里，macdeployqt 需要 -qmldir 才知道要复制哪些 QtQuick 模块
macdeployqt "$APP" -qmldir="$ROOT/src/ui/qml" -verbose=1

mkdir -p "$DIST"
rm -rf "$DIST/FuruiBilibili.app"
cp -R "$APP" "$DIST/"
echo "构建完成：$DIST/FuruiBilibili.app"
