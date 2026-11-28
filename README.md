# 福瑞哔哩哔哩（FuruiBilibili）

一套用 **Qt 6 + QML** 写的跨端哔哩哔哩客户端：桌面（Windows / Linux / macOS）与 Android **共用同一套 QML 界面与 C++ 后端**，界面按窗口宽高比自动在「手机窄屏 / 分屏 / 车机横屏」三套外壳之间切换。

工程骨架、脚本组织与 Android 打包流程参照同作者的 [free_music_hunyuan](https://github.com/spygg/furuimusic)（Qt + QML 跨端音乐播放器）：`core/` 纯 C++ 后端、`ui/` 单一 QML 前端、`platform/` 只放平台打包资源、`scripts/` 放构建脚本，桌面与移动端共享同一个可执行目标。

## 项目定位

- **界面全是 QML**，不用 WebView 做 UI；桌面窗口无边框、标题栏与八向缩放热区自绘。
- **不做假装支持**：接口失败就把服务端返回的原因显示出来，不静默吞掉；登录只做官方 Web 端同款扫码，不碰密码。
- **一份代码三种形态**：`ApplicationWindow` 按 `width/height` 与比例判定布局，车机横屏、车机竖屏、分屏（横屏一半）都是同一套 QML 的自然结果，不是三份界面。

## 已实现能力

| 能力 | 说明 |
|---|---|
| 首页推荐流 | `wbi/index/top/feed/rcmd`，带 WBI 签名（`mixinKey` 重排 + `w_rid`）；首屏轮播复用推荐前 6 条 |
| 排行榜 | 全站走 `web-interface/popular`，分区走 `ranking/region?rid=X&day=3`（`ranking/v2` 对游客返回 `-352`，已避开） |
| 搜索 | `search/type`（视频），支持翻页与「加载更多」，搜索历史本地持久化 |
| 视频播放 | `view` 取 cid → `player/playurl?fnval=1` 拿 MP4 直链；**本地 HTTP 中转**补 `Referer`/`UA` 绕过 CDN 防盗链，透传 `Range` 让 `QMediaPlayer` 能拖动进度 |
| 弹幕 | `v1/dm/list.so`（deflate 压缩的 XML），三档 lane 滚动渲染，可调不透明度与字号 |
| 评论 / 相关推荐 | `v2/reply`（含楼中楼结构）、`archive/related` |
| 扫码登录 | `passport-login/web/qrcode/generate` + `poll` 三态轮询（未扫 / 已扫待确认 / 过期），二维码由本机 `qrcodegen` 渲染成本地图片；登录态 `SESSDATA`/`bili_jct` 由 Cookie 罐落盘，重启自动恢复；`nav` 取昵称头像等级 |
| 本地库 | 观看历史、收藏、搜索历史，全部存 `QSettings`，不需要账号 |
| 视频下载 | `playurl?fnval=1` 单文件 MP4 直链下载：任务队列 + 并发上限、`.part` + `Range` 断点续传、暂停/继续/重试/移除、`durl` 多段顺次追加、任务列表持久化；视频页可下当前分P，首页/搜索的卡片只给 BV 号时先拉 `view` 补 cid 与标题 |
| 车机适配 | 横屏（1920×720）/ 竖屏（720×1920）/ 分屏（960×720）三形态断点；侧栏导航 ↔ 底部标签栏自动切换；字号可「车机模式」整体放大 |
| 桌面无边框 | `Qt.FramelessWindowHint` + 自绘标题栏（拖动 / 双击最大化 / 最小化-最大化-关闭）+ 八向缩放热区；`startSystemMove/Resize` 不可用时退化为手工移动 |
| 播放器 UI | 沉浸式播放区、进度条、倍速挡位、弹幕开关、全屏、相关推荐侧栏 |

## 车机端的三种形态

截图目录 `src/docs/screenshots/`（本地生成，未入库），实测形态如下：

| 形态 | 分辨率 | 布局结果 |
|---|---|---|
| 车机横屏 | 1920×720 | 左侧 92px 导航栏 + 顶栏 + 6 列卡片网格，banner 高度封顶 300px |
| 分屏（横屏一半） | 960×720 | 左侧导航栏 + 3 列网格（`width >= 900 && width >= height * 1.02` 仍判宽屏） |
| 车机竖屏 | 720×1920 | 底部标签栏 + 3 列网格，banner 高度同时受窗口高度约束（不超过 33%） |
| 手机 | 430×920 | 底部标签栏 + 2 列网格 |

断点不是单纯看宽度：`720` 宽的竖屏如果只看宽度会被误判成宽屏，所以同时要求「宽 > 高」。分屏（960×720）落在宽屏侧，是因为侧栏 + 3 列在这个宽度下比底部标签栏更省纵向空间。

## 构建

### 桌面（CMake）

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/path/to/Qt/6.11.3/mingw_64
cmake --build build --parallel
```

- 产物 `build/FuruiBilibili.exe`（Linux/macOS 为 `build/FuruiBilibili`）。
- 根 `CMakeLists.txt` 只做转发（`add_subdirectory(src)`），真实构建在 `src/CMakeLists.txt`，所以 `-S .` 与 `-S src` 都能用；**同一个 build 目录不能混用两种源目录**。
- 版本号唯一事实来源是 `src/core/version.h` 的 `FURUI_APP_VERSION`，根 CMake 在 configure 时读出来注入 `project(VERSION)`。
- Windows 一键脚本：`src\scripts\build_windows.bat`（CMake 增量编译 → 拷到 `bin_qt6/` → `windeployqt` 部署运行库与 QML 模块）。
- 依赖：Qt 6.5+（Core / Gui / Quick / QuickControls2 / Network / Multimedia / Svg），CMake ≥ 3.21，C++20。zlib 在 Windows/MinGW 下自动到 Qt 自带工具链里找。

### Android（arm64-v8a）

```bash
QT_ROOT_DIR=~/Qt bash src/scripts/build_android_linux.sh
src\scripts\build_android.bat        # Windows 主机
```

- 目标 `FuruiBilibili_make_apk`，产物 `bin_android/FuruiBilibili-android-arm64-v8a.apk`（已 `zipalign` + `apksigner` 签名并 `verify` 复检）。
- 包名 `cn.furui.bilibili`，`minSdk 24` / `targetSdk 34`，只打 arm64-v8a。
- **给 `qt-cmake` 传 `-DCMAKE_TOOLCHAIN_FILE=<ndk>` 会让 configure 挂掉**：`qt-cmake.bat` 自己导出了 `CMAKE_TOOLCHAIN_FILE=qt.toolchain.cmake`，覆盖它之后报的是 `The detected version of Ninja () is less than 1.3` 这种完全不相干的错。默认参数即可。
- Gradle 的 `-Xmx` 在 `src/platform/android-qt6/gradle.properties` 里压到 1536m，避免小页面文件的 Windows 机器上守护进程启动即 `commit_memory failed`。

## 目录结构

```
.
├── CMakeLists.txt                     # 根入口：解析版本号 + add_subdirectory(src)
├── README.md  LICENSE  .gitignore
├── .github/workflows/release.yml      # 多平台产物 + Android APK，汇总到同一个 Release
├── bin_qt6/  bin_android/             # 可分发产物（本地生成，不入库）
├── build*/                            # 增量构建目录（不入库）
└── src/
    ├── CMakeLists.txt                 # 主构建：FuruiBilibili 目标 + QML 模块 BiliQml
    ├── core/                          # C++ 后端
    │   ├── version.h                  # 版本号唯一事实来源
    │   ├── theme.{h,cpp}              # 设计令牌（颜色/圆角/间距/px 缩放）
    │   ├── platformadapter.{h,cpp}    # 平台适配：无边框/标题栏风格/拖动缩放
    │   ├── biliclient.{h,cpp}         # Web 接口客户端 + 持久化 Cookie 罐
    │   ├── accountmanager.{h,cpp}     # 扫码登录 / 登录态 / 登出
    │   ├── wbisigner.{h,cpp}          # WBI 签名
    │   ├── mediaproxy.{h,cpp}         # 本地 HTTP 中转（补 Referer、透传 Range）
    │   ├── imageprovider.{h,cpp}      # image://bili 异步封面 + image://qr 二维码
    │   ├── danmaku.{h,cpp}            # 弹幕解压与解析
    │   ├── downloadmanager.{h,cpp}    # 视频下载：队列/续传/暂停/持久化
    │   ├── appsettings.{h,cpp}        # 本地偏好 / 历史 / 收藏 / 搜索历史
    │   ├── variantlistmodel.{h,cpp}   # 通用列表模型
    │   └── 3rd/qrcodegen.{hpp,cpp}    # 二维码生成（MIT，源码内嵌）
    ├── ui/
    │   ├── main.cpp                   # 引擎装配、图片 provider、调试命令行
    │   └── qml/                       # 全部界面
    │       ├── Main.qml               # 窗口外壳 + 形态断点 + 覆盖层
    │       ├── TitleBar.qml           # 无边框桌面自绘标题栏
    │       ├── ResizeHandle.qml       # 八向缩放热区
    │       ├── Page{Home,Rank,Search,Mine,Video,Login,Settings,Download}.qml
    │       ├── Comp*.qml              # 顶栏/导航/卡片/网格/轮播/弹幕/评论/开关/滑块
    │       └── assets/*.svg           # 单色图标（运行时着色）
    ├── platform/android-qt6/           # Manifest / res / gradle.properties / 签名用 debug keystore
    ├── scripts/                        # build_windows.bat / build_android.bat / build_linux.sh / build_macos.sh
    └── tools/make_icons.py             # 生成 Android 各密度启动图标
```

## 调试用命令行

截图与自动化验证入口（也是视觉回归的手段）：

| 参数 | 说明 |
|---|---|
| `--size 960x720` | 指定窗口尺寸，用于验证车机/分屏形态 |
| `--tab N` | 启动即切到第 N 个标签页 |
| `--video BV1xx` | 启动即打开指定视频 |
| `--settings` / `--login` | 启动即打开设置页 / 登录页 |
| `--download BV1xx` | 直接下载指定视频（可重复多次，用于验证并发与续传） |
| `--shot <png> --delay <ms>` | 等待若干毫秒后截图并退出 |
| `--max` | 最大化启动 |

## 已知限制

- **未登录时最高 720P**：`playurl` 对游客只给到 720P，登录后可请求更高清晰度，但 1080P+ 需要大会员账号。
- **下载只做单文件 MP4，不做 DASH 合并**：`fnval=1` 的 `durl` 是音视频合一文件，各端都能直接播放；1080P+ 的高码率档只有 DASH（音视频分离），合并需要 FFmpeg，而 FFmpeg 在 Android 上没有一个可靠的随包分发方式，所以没有引入。需要更高画质时下载会落到服务端给的 MP4 档位。
- **下载目录是应用可写目录**：桌面为「视频/福瑞哔哩哔哩」，Android 为 `/storage/emulated/0/Android/data/cn.furui.bilibili/files/Movies/福瑞哔哩哔哩`（免存储权限）。Android 10+ 的分区存储下，写公共 `Movies` 目录必须走 MediaStore，Qt 没有对应封装，暂未实现。
- **`ranking/v2` 与 `popular/series/one` 对游客返回 `-352`**（风控），所以首页轮播复用推荐流、全站榜单走 `popular`，不是数据缺失。
- **移动端未在真机复测**：Android APK 可编译、可签名、清单校验通过，但本轮改动（无边框仅在桌面生效、扫码登录、断点重构）尚未在真机上跑过。
- **只适配竖屏/横屏两种系统朝向**：不监听 `orientation` 做旋转动画，靠窗口尺寸变化自然重排。
- 依赖哔哩哔哩公开 Web 接口，接口策略变化会导致对应能力失效；失败原因会在界面上如实展示。

## 第三方

- [qrcodegen](https://www.nayuki.io/page/qr-code-generator-library)（MIT），源码内嵌于 `src/core/3rd/`，用于本地渲染登录二维码。

## 许可证

MIT，见 [LICENSE](LICENSE)。

Copyright (c) 2026 spygg
