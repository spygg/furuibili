#!/usr/bin/env bash
# 福瑞哔哩哔哩 —— Linux 桌面构建 + AppImage 打包
#
#   用法：QT_DIR=~/Qt/6.11.3/gcc_64 bash src/scripts/build_linux.sh [--appimage]
#
# 不传 --appimage 时只编译到 build/linux/FuruiBilibili，方便本机调试。
# AppImage 需要 linuxdeploy + linuxdeploy-plugin-qt + appimagetool（脚本会下载）。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD="$ROOT/build/linux"
DIST="$ROOT/bin_qt6"
QT_DIR="${QT_DIR:-${QT_ROOT_DIR:-}}"

if [ -z "$QT_DIR" ]; then
    for cand in "$HOME/Qt/6.11.3/gcc_64" /opt/Qt/6.11.3/gcc_64 "$HOME/Qt/6.8.3/gcc_64"; do
        [ -x "$cand/bin/qmake" ] && QT_DIR="$cand" && break
    done
fi
[ -n "$QT_DIR" ] || { echo "[error] 找不到 Qt，请设置 QT_DIR"; exit 1; }
echo "[qt]  $QT_DIR"

cmake -S "$ROOT" -B "$BUILD" -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="$QT_DIR"
cmake --build "$BUILD" --parallel

mkdir -p "$DIST"
cp "$BUILD/FuruiBilibili" "$DIST/"

if [ "${1:-}" != "--appimage" ]; then
    echo "构建完成：$DIST/FuruiBilibili"
    exit 0
fi

# ---------------------------------------------------------------- AppImage ---
WORK="$ROOT/build/appimage"
mkdir -p "$WORK"
cd "$WORK"

fetch() { [ -f "$2" ] || curl -fsSL --retry 5 --max-time 120 -o "$2" "$1"; }
fetch https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage linuxdeploy.AppImage
fetch https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20240109-1/linuxdeploy-plugin-qt-x86_64.AppImage plugin-qt.AppImage
fetch https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage appimagetool.AppImage

chmod +x ./*.AppImage
# runner 上没有 FUSE，全部解包后用 AppRun
for f in ./*.AppImage; do
    ./"$f" --appimage-extract >/dev/null 2>&1 || true
    [ -d squashfs-root ] && mv squashfs-root "${f%.AppImage}.dir"
done
mkdir -p tools && mv ./*.AppImage tools/ 2>/dev/null || true
cp plugin-qt.dir/AppRun plugin-qt.dir/linuxdeploy-plugin-qt
cp appimagetool.dir/AppRun appimagetool.dir/appimagetool
chmod +x linuxdeploy.dir/AppRun plugin-qt.dir/linuxdeploy-plugin-qt appimagetool.dir/appimagetool
export PATH="$PWD/plugin-qt.dir:$PWD/appimagetool.dir:$PATH"

APPDIR="$WORK/AppDir"
mkdir -p "$APPDIR/usr/share/applications" "$APPDIR/usr/share/icons/hicolor/256x256/apps"
cat > "$APPDIR/usr/share/applications/FuruiBilibili.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=FuruiBilibili
Comment=Qt/QML cross-platform bilibili client
Exec=FuruiBilibili
Icon=FuruiBilibili
Categories=AudioVideo;Video;
EOF
cp "$ROOT/src/platform/icons/app-256.png" \
   "$APPDIR/usr/share/icons/hicolor/256x256/apps/FuruiBilibili.png"

export QMAKE="$QT_DIR/bin/qmake"
export QML_SOURCES_PATHS="$ROOT/src/ui/qml"
./linuxdeploy.dir/AppRun --appdir "$APPDIR" --executable "$DIST/FuruiBilibili" \
    --desktop-file "$APPDIR/usr/share/applications/FuruiBilibili.desktop" \
    --icon-file "$ROOT/src/platform/icons/app-256.png" \
    --plugin qt --output appimage

mv "$WORK"/FuruiBilibili*.AppImage "$DIST/FuruiBilibili-linux-x86_64.AppImage"
echo "AppImage 就绪：$DIST/FuruiBilibili-linux-x86_64.AppImage"
