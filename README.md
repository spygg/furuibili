# 福瑞哔哩（FuruiBilibili）

一套用 **Qt 6 + QML** 写的跨端哔哩哔哩客户端：桌面（Windows / Linux / macOS）与 Android **共用同一套 QML 界面与 C++ 后端**，界面按窗口宽高比自动在「手机窄屏 / 分屏 / 车机横屏」三套外壳之间切换。


## 项目定位

- **界面全是 QML**，不用 WebView 做 UI；桌面窗口无边框、标题栏与八向缩放热区自绘。
- **不做假装支持**：接口失败就把服务端返回的原因显示出来，不静默吞掉；登录支持官方 Web 端同款扫码，另外提供账号密码登录（RSA 加密后提交，密码不落盘）。
- **一份代码三种形态**：`ApplicationWindow` 按 `width/height` 与比例判定布局，车机横屏、车机竖屏、分屏（横屏一半）都是同一套 QML 的自然结果，不是三份界面。
- **能排障**：运行日志（内存环形缓冲 + 可选落盘）与开放 API（本机 HTTP/JSON）都是内建能力，不是事后补的调试开关。

## 界面结构

底部（窄屏）/ 侧边（宽屏）导航四项：**首页 · 关注 · 消息 · 我的**。首页内部再用「推荐 / 排行」切换——排行和推荐同属「刷视频」，占一个 tab 不划算，合并后正好把位置让给消息；离线缓存（下载 / 已缓存）并入「我的」页的入口，不再单独占一个 tab。

## 已实现能力

| 能力 | 说明 |
|---|---|
| 首页推荐流 | `wbi/index/top/feed/rcmd`，带 WBI 签名（`mixinKey` 重排 + `w_rid`）；首屏轮播复用推荐前 6 条；`fresh_idx` 翻页 + bvid 去重，下滑无限加载 |
| 排行榜 | 与推荐流合并在首页，用顶部「推荐 / 排行」切换；全站走 `web-interface/popular`，分区走 `ranking/region?rid=X&day=3`（`ranking/v2` 对游客返回 `-352`，已避开） |
| 我的关注 | 两层结构：`relation/followings` 取已关注 UP 主列表（头像 / 昵称 / 签名，支持分页）；点进某位 UP 主后用 `series/recArchivesByKeywords`（`orderby=pubdate`）取 TA 的最新投稿。`space/wbi/arc/search` 对游客常回 `-352`，故避开 |
| 消息中心 | `msgfeed/reply` `msgfeed/at` `msgfeed/like` + `msgfeed/unread`：回复我的 / @我的 / 收到的赞三分类，卡片点开按 `uri` 里的 BV 进视频页；未读在底部导航点红点。国际版 APK 走 IM 长连接（`bplus/im`），与网页接口不通用，这里用 web 接口 |
| 云端收藏夹 | `fav/folder/created/list`（`list-all` 无签名时返回 `data:null`，故回退分页接口）+ `fav/resource/list`：登录后自动同步，`id`（qint64）才是 `media_id`，卡片字段是 `cover` / `cnt_info.play`。「我的」页只放一个入口，点进去是独立收藏页：**收藏夹**（竖列表，点一行进该夹的视频）/ **视频**（`type=1` 跨全部收藏夹，按收藏时间倒序）两个视图 |
| 搜索 | `search/type`（视频），支持翻页与「加载更多」，搜索历史本地持久化 |
| 视频播放 | `view` 取 cid → `player/playurl?fnval=1` 拿 MP4 直链；**本地 HTTP 中转**补 `Referer`/`UA` 绕过 CDN 防盗链，透传 `Range` 让 `QMediaPlayer` 能拖动进度 |
| 播放互动 | 点赞 `web-interface/archive/like`、关注 UP 主 `relation/modify`（均 POST + `csrf=bili_jct`，且必须先把 `buvid3` 写进 Cookie 罐，否则强风控接口回 `-401 非法访问`）。**取消点赞 / 投币在 web 端已不可用**：`like=0` 固定 `-400`，`coin/add` 固定 `-401`（Gaia 风控要设备 token），所以 UI 只放点赞与倍速，投币等操作请到官方客户端 |
| 倍速播放 | 操作栏胶囊循环 1 → 1.25 → 1.5 → 2 → 0.75 倍，纯本地 `MediaPlayer.playbackRate` |
| 弹幕 | `v1/dm/list.so`（deflate 压缩的 XML），三档 lane 滚动渲染，可调不透明度与字号 |
| 评论 / 相关推荐 | `v2/reply`（含楼中楼结构）、`archive/related` |
| 扫码登录 | `passport-login/web/qrcode/generate` + `poll` 三态轮询（未扫 / 已扫待确认 / 过期），二维码由本机 `qrcodegen` 渲染成本地图片；登录态 `SESSDATA`/`bili_jct` 由 Cookie 罐落盘，重启自动恢复；`nav` 取昵称头像等级 |
| 账号密码登录 | 与官网同一套流程：`passport-login/web/key` 取 RSA 公钥 → 本机 `PKCS#1 v1.5` 加密「密码 + hash」→ `passport-login/web/login`。RSA 是自带的 base-2^16 大整数实现（`core/rsa.h`），不依赖 OpenSSL；密码不落盘。服务端返回 `-105`（要求人机校验）时自动切到内置网页登录 |
| 内置网页登录 | 密码登录遇 `-105`（gaia/geetest 行为式验证，无公开本地实现）时的出路：内嵌 QtWebView 加载 `passport.bilibili.com/login` 官网页，用户在真实页面里完成登录（含验证码）；登录态 SESSDATA 是 HttpOnly，从平台原生 CookieManager 读回（Android 走 JNI，Windows 走自编译 WebView2 后端的 Cookie 桥），写入应用 Cookie 罐后自动刷新。Cookie 读取是「异步取数 + 缓存」，轮询路径零阻塞（同步等待会在页面加载繁忙时与 WebView2 线程竞争，UCRT abort → 进程无提示终止，实测踩过） |
| 运行日志 | `qInstallMessageHandler` 统一接管 `qDebug/qInfo/qWarning`：内存环形缓冲 500 行，设置页可复制/清空；打开「写入日志文件」后落盘 `logs/furui.log`（单文件循环写，上限 100 MB）；开放 API 可一键下载该文件；Android 同步输出到 logcat |
| 开放 API | 本机 HTTP/JSON 服务（默认 `127.0.0.1:23330`）：`/status` `/logs` `/history` `/favorites` `/downloads` `/recommend` 等读接口，`/refresh` `/search` `/open-video` `/download` 等控制接口，自带网页控制台；局域网模式强制令牌鉴权 |
| 风控兜底 | 请求前先播撒 `buvid3/buvid4`（`finger/spi`），推荐流失败先重取 buvid 重试一次，仍失败自动退到「热门」——新装设备不会再出现「首页空着一直转圈」 |
| 在线升级 | 设置页检查更新：先问 GitHub API 拿最新 tag，再按 tag 并行拉多镜像的 `version.json` 取最大版本；点分版本比较，不会把旧缓存误报成新版本。下载前 Range 探测各线路选最快的，失败顺着队列回退；Android 经 `FileProvider` 拉起系统安装器，桌面打开下载目录 |
| 本地库 | 观看历史、收藏、搜索历史，全部存 `QSettings`，不需要账号 |
| 视频下载 | `playurl?fnval=1` 单文件 MP4 直链下载：任务队列 + 并发上限、`.part` + `Range` 断点续传、暂停/继续/重试/移除、`durl` 多段顺次追加、任务列表持久化；视频页可下当前分P，首页/搜索的卡片只给 BV 号时先拉 `view` 补 cid 与标题 |
| 车机适配 | 横屏（1920×720）/ 分屏（960×720）/ 竖屏（720×1920）三形态断点；侧栏导航 ↔ 底部标签栏自动切换，分屏侧栏收窄、字号回落；屏幕对角线 ≥7 英寸自动按大屏放大字号（横竖屏与分屏都成立），无需手动开关 |
| 桌面无边框 | `Qt.FramelessWindowHint` + 自绘标题栏（拖动 / 双击最大化 / 最小化-最大化-关闭）+ 八向缩放热区；`startSystemMove/Resize` 不可用时退化为手工移动 |
| 播放器 UI | 沉浸式播放区、进度条、倍速挡位、弹幕开关、全屏、相关推荐侧栏 |
| 屏幕常亮 | 视频播放中且应用在前台时保持屏幕常亮（Android `FLAG_KEEP_SCREEN_ON` / Windows `SetThreadExecutionState`）；暂停、退出视频页或切到后台立即恢复系统休眠，后台听歌不会白亮屏 |
| 外观 | 浅色 / 深色 / 跟随系统三档，全部颜色走 `Theme` 设计令牌（C++ 单例），切换时所有绑定即时重算，不重启；跟随系统用 Qt 6.5+ 的 `QStyleHints::colorScheme`，拿不到时回退注册表（Windows）/ `defaults`（macOS）/ `gsettings`（Linux），并同步 `QPalette` 让选区、右键菜单等原生绘制也跟着变 |
| 全屏播放 | 双击画面 / 工具条按钮 / `F` 键切换；进全屏前记住窗口是否最大化，退出时原样还原；全屏且控制层淡出时隐藏鼠标指针；页面销毁时自动把窗口从全屏拉回，不会出现「回到首页还卡在全屏、标题栏却没有了」 |
| 后台播放 | 桌面端系统托盘（`QSystemTrayIcon`，故桌面用 `QApplication`）：关闭窗口只隐藏窗口，进程与播放器继续出声，托盘菜单可「显示主界面 / 播放暂停 / 退出」，首次退到托盘给一次气泡提示；关掉「后台播放」则关窗即退出、最小化即暂停。移动端没有系统托盘，`Tray.available` 恒为 false，行为退化为普通的关窗退出 |

## 车机端的三种形态

截图目录 `src/docs/screenshots/`（本地生成，未入库），实测形态如下：

| 形态 | 分辨率 | 布局结果 |
|---|---|---|
| 车机横屏 | 1920×720 | 左侧 92px 导航栏 + 顶栏 + 6 列卡片网格，字号 ×1.15，banner 同时受宽度 27% / 高度 40% 双重封顶 |
| 分屏（横屏一半） | 960×720 | 左侧导航栏收窄到 72px（去掉 bilibili 字样）+ 4 列网格，字号回落到 ×1.0 |
| 车机竖屏 | 720×1920 | 底部标签栏 + 3 列网格，字号 ×1.06，banner 高度不超过窗口 33% |
| 手机 | 430×920 | 底部标签栏 + 2 列网格 |

三档断点都由「当前窗口尺寸」推出来，所以旋转、被系统分屏、拖动窗口都会立刻重排：

- `wide`（侧栏 ↔ 底部导航）用 900 / 860 双阈值加迟滞，拖动窗口经过阈值时不会来回跳；
- `split` = `wide && width < 1180`，即「横屏但只有半个窗口」；
- 字号 `uiScale` 跟着形态实时重算（横屏 1.15 / 分屏 1.0 / 竖屏 1.06），不是启动时算一次 ——
  否则进分屏或旋转后字号会卡在旧值上；
- 卡片列数按页面**实际宽度**分档（1000 / 640），不看 `wide`：同一个进程里页面宽度会从 1828
  变到 888，用「有没有侧栏」来判断会把分屏当成全屏，在半个窗口里塞大屏尺寸的卡片。

`Platform.carMode` 只判「屏幕物理对角线 ≥ 7 英寸」，不再要求横屏：车机也会用竖屏中控、也会被
系统分屏切成竖的一半，那时若 carMode 变 false，用户看到的就是「一进分屏字全变小了」。
截图回归可用 `BILI_FORCE_CARMODE=1` 在桌面上强制走车机分支。

车机（比亚迪等）常把状态栏画在自己那层并盖在应用窗口上，`WindowInsets` 的 statusBars、挖孔与
Qt safeArea 全报 0，应用无从得知顶栏被盖住多少。`Platform.statusBarTop` 保留 JNI 读到的原始
状态栏高度：Android 上成功读到一次 WindowInsets（`Platform.insetsReady`）后，四类顶部值仍全为 0
时 QML 才补 48dp（`Main.qml` 的 `carNoTopInset`），首页搜索框与「推荐 / 排行」不会再被车机状态栏
压掉一半；启动瞬间还没读到 inset 的阶段不补，手机/平板读到值后也不会误命中。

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
- **只有这一个 APK，同时适配手机 / 平板 / 车机**：界面形态按当前窗口尺寸实时判定，车机顶部兜底按 WindowInsets 判定，没有 build flavor、渠道包或「车机专用版」。同一个包可以直接覆盖安装到三类设备。
- 包名 `cn.furui.bilibili`，`minSdk 24` / `targetSdk 34`，只打 arm64-v8a。
- **需要自备 Android 版 OpenSSL**：Qt 安装包出于许可证考虑不带 `libssl` / `libcrypto`，只有 `libplugins_tls_qopensslbackend` 这个壳。缺了它的 APK 能装能开，但**所有 https 请求都会失败**，日志里是 `Failed to load libssl/libcrypto` + `No functional TLS backend was found`，表现成「首页空着、二维码不出、更新检查说网络不可达」。把 [KDAB/android_openssl](https://github.com/KDAB/android_openssl) 放到 `$ANDROID_SDK_ROOT/android_openssl`，或用 `-DANDROID_OPENSSL_DIR=<目录>` / 同名环境变量指定；CMake 会把 `ssl_3/<abi>/libssl_3.so`、`libcrypto_3.so` 打进 APK（体积 +5 MB）。文件名必须带 `_3` —— Qt 用 `ANDROID_OPENSSL_SUFFIX` 拼库名。
- **给 `qt-cmake` 传 `-DCMAKE_TOOLCHAIN_FILE=<ndk>` 会让 configure 挂掉**：`qt-cmake.bat` 自己导出了 `CMAKE_TOOLCHAIN_FILE=qt.toolchain.cmake`，覆盖它之后报的是 `The detected version of Ninja () is less than 1.3` 这种完全不相干的错。默认参数即可。
- Gradle 的 `-Xmx` 在 `src/platform/android-qt6/gradle.properties` 里压到 1536m，避免小页面文件的 Windows 机器上守护进程启动即 `commit_memory failed`。
- **用模拟器回归请用宿主 GPU**：`-gpu host`（有独显的 Windows 机器）下封面、圆角、时长角标与弹幕渲染都正常；默认的 `-gpu swiftshader_indirect` 会让 `MultiEffect` 的圆角遮罩只画出半张图（对角线灰白），还会让 System UI 频繁 ANR。这是软件渲染器的缺陷，不是 APK 的问题——真机硬件 GPU 不受影响。现有 AVD 是 API 36 / x86_64，需要单独配一份 `android_x86_64` toolchain 的构建目录（正式产物仍是 arm64-v8a）。

## 目录结构

```
.
├── CMakeLists.txt                     # 根入口：解析版本号 + add_subdirectory(src)
├── README.md  LICENSE  .gitignore
├── .github/workflows/release.yml      # 多平台产物 + Android APK，汇总到同一个 Release
├── .github/workflows/tag.yml          # 手动填版本号 → 校验 → 打 tag → 触发 release.yml
├── bin_qt6/  bin_android/             # 可分发产物（本地生成，不入库）
├── build*/                            # 增量构建目录（不入库）
└── src/
    ├── CMakeLists.txt                 # 主构建：FuruiBilibili 目标 + QML 模块 BiliQml
    ├── version.json                   # 在线升级清单（version/desc/history/downloads）
    ├── core/                          # C++ 后端
    │   ├── version.h                  # 版本号唯一事实来源
    │   ├── theme.{h,cpp}              # 设计令牌（颜色/圆角/间距/px 缩放）
    │   ├── logger.{h,cpp}             # 运行日志：环形缓冲 + 可选落盘 + logcat
    │   ├── updatechecker.{h,cpp}      # 在线升级：多镜像清单 / 线路探测 / 下载安装
    │   ├── openapiserver.{h,cpp}      # 开放 API：本机 HTTP/JSON + 网页控制台
    │   ├── rsa.h                      # 自带 RSA(PKCS#1 v1.5)，密码登录用
    │   ├── platformadapter.{h,cpp}    # 平台适配：无边框/标题栏风格/拖动缩放
    │   ├── biliclient.{h,cpp}         # Web 接口客户端 + 持久化 Cookie 罐
    │   ├── accountmanager.{h,cpp}     # 扫码 / 密码登录 / 内置网页登录 / 登录态 / 登出
    │   ├── weblogin.{h,cpp}           # 内置网页登录桥：Android JNI / Windows WebView2 Cookie 桥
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
| `--favorites` | 启动即打开收藏页（收藏夹 / 视频 双视图，截图回归用） |
| `--download BV1xx` | 直接下载指定视频（可重复多次，用于验证并发与续传） |
| `--shot <png> --delay <ms>` | 等待若干毫秒后截图并退出 |
| `--theme system\|light\|dark` | 强制本次运行的外观模式（不写回设置），配合 `--shot` 做浅色/深色视觉回归 |
| `--fullscreen` | 视频页直接进入全屏（配合 `--video` + `--shot` 做全屏回归） |
| `--max` | 最大化启动 |
| `--log` | 本次运行强制写日志文件（覆盖设置里的开关） |
| `--api-port 23330` / `--api-port 0` | 指定开放 API 端口；`0` 表示本次不启动 |
| `--api-lan` / `--api-token <token>` | 开放 API 监听局域网 / 设置访问令牌 |
| `--password user:pass` | 命令行发起一次密码登录（只用于验证加密与错误映射） |
| `--reset-cookies` | 清空站点 Cookie，等价于一次全新安装（排障用） |
| `--update-check` | 启动后立即检查更新（不等自动检查的延迟） |
| `--update-manifest <url>` | 把更新清单地址指到别处（本地假清单 / 自建镜像），端到端演练用 |

## 运行日志与开放 API

### 日志

- 默认只在内存里留最近 500 行，设置页「日志」卡片可以**复制最近日志 / 清空**。
- 打开「写入日志文件」后落到 `QStandardPaths::AppDataLocation/logs/furui.log`（桌面：`%APPDATA%\Furui\FuruiBilibili\logs`；Android：应用私有目录）。**只有一个文件**，不按天分、不生成 `.1` 副本：单文件上限 100 MB，超限时只保留最近 20 MB 再续写，长期开启也只占 100 MB。升级后首次开启会把最近的一份旧 `furui-YYYYMMDD.log` 改名接续过来。
- **局域网导出**（车机 / 手机现场没有 adb 时最省事）：浏览器打开 `http://<设备IP>:23330/logs?download=1` 直接下载 `furui.log`；`?full=1` 取整份，`?bytes=<n>` 指定字节数（默认最近 8 MB）。
- 记录的内容刻意偏诊断：启动版本/平台、UA、Cookie 数量与 `buvid3` 是否就绪、每个接口的 path + HTTP 状态 + `code`、取流 qn/体积、登录每一步、下载任务成败。**不带**完整 query（`w_rid` 之类没有诊断价值还很长）。

### 开放 API

设置页「开放 API」卡片可开关、改端口、打开局域网访问（局域网必须设令牌）。启动后浏览器打开 `http://127.0.0.1:23330` 就是控制台，脚本直接用：

```bash
curl http://127.0.0.1:23330/status
curl -o furui.log "http://127.0.0.1:23330/logs?download=1"
curl -o furui-full.log "http://127.0.0.1:23330/logs?download=1&full=1"
curl "http://127.0.0.1:23330/open-video?bvid=BV1GJ411x7h7"
curl "http://127.0.0.1:23330/download?bvid=BV1GJ411x7h7&qn=64"
# 局域网模式（需令牌）
curl -H "X-Furui-Token: <token>" http://192.168.1.10:23330/status
```

| 端点 | 说明 |
|---|---|
| `/status` | 版本、登录态、列表条数、下载统计、日志路径 |
| `/help` | 端点清单 |
| `/logs?lines=` | 最近日志（内存环形缓冲，纯文本） |
| `/logs?download=1` | 下载 `furui.log`（文件日志；`&full=1` 整份，`&bytes=<n>` 指定字节数） |
| `/history` `/favorites` `/downloads` | 本地历史、收藏、下载任务 |
| `/recommend` `/ranking` `/search-results` `/related` `/comments` | 当前列表快照（`?limit=`） |
| `/following` `/favorite-folders` `/favorite-videos` `/messages` | 已关注 UP 主列表、云端收藏夹、消息列表快照 |
| `/load-following` `/load-more-following` | 加载关注列表 / 下一页 |
| `/load-more-user-videos` | 加载当前 UP 主投稿的下一页（配合 `/following` 两级页面） |
| `/load-messages?kind=reply\|at\|like` | 切换并拉取消息分类 |
| `/refresh` | 刷新首页推荐 |
| `/search?keyword=` | 触发搜索（结果用 `/search-results` 读） |
| `/open-video?bvid=` `/open-settings` `/open-login` `/select-tab?index=N` | 界面导航 |
| `/theme?mode=light\|dark\|system\|toggle` | 切换外观（与设置页的「外观」三档等价） |
| `/download?bvid=&qn=` | 加入下载队列 |
| `/update` | 在线升级状态（本地/远端版本、进度、更新说明、上次检查时间） |
| `/check-update` `/download-update` | 触发检查更新 / 开始下载更新包 |

安全边界与福瑞音乐一致：默认只听 `127.0.0.1`；控制类端点拒绝跨站 `Origin/Referer`；CORS 只回显本机来源；局域网模式没有令牌直接拒绝启动。

## 在线升级

清单的唯一事实来源是仓库里的 `src/version.json`，`version` 写最新发布版本，`downloads` 给各平台直链（支持 `{version}` 占位符）：

```json
{
  "version": "1.3.0",
  "desc": "本次更新说明",
  "history": [{ "version": "1.2.0", "desc": "上一版说明" }],
  "downloads": {
    "windows": "https://github.com/spygg/furuibili/releases/download/v{version}/FuruiBilibili-windows-x64.zip"
  }
}
```

检查流程（`core/updatechecker.cpp`）：

1. `GET /repos/spygg/furuibili/releases/latest` 拿最新 tag —— 走 API 不走 CDN，不会读到旧缓存；
2. 按这个**不可变 tag** 并行拉 raw / 反代 / jsDelivr 各节点的 `src/version.json`，取其中**最大**版本号。只认「第一个返回的」会被某个节点的旧缓存带偏（实测同一时刻各节点能差好几个小版本），所以必须并行取最大值；
3. 与本地版本做**点分比较**，而不是字符串不等 —— 镜像里的清单比本机旧时不会误报「发现新版本」；
4. API 被限流或不可达时退回 `main` 分支多镜像；一条都没拉到就如实说「无法获取更新信息」，绝不回退到打包进程序的清单（那份与本地同源，必然谎报「已是最新」）。

下载与安装：

- 下载前对 `github.com` 直链与各反代前缀做 **Range 探测**（只取 2 KB，6 s 超时），按耗时排序成队列，挑最快的开始下载；中途失败自动换下一条，全失败才报错。
- Android：APK 落在 `AppDataLocation/update/`，经 `FileProvider`（authority 为 `${applicationId}.qtprovider`，见 `AndroidManifest.xml` + `res/xml/file_paths.xml`）转 `content://` 拉起系统安装器；部分 ROM 禁止应用内安装时会提示真实路径，让用户去文件管理器手动装。
- 桌面：发布物是压缩包，下载到「下载/FuruiBilibiliUpdate/」，随后打开所在目录由用户解压覆盖。
- `versionCode` 由根 CMakeLists 按 `major*10000+minor*100+patch` 从版本号推导，发版只要改 `core/version.h`，安装器不会因为版本码没变而拒绝覆盖安装。

发版清单（顺序不能反）：

1. 改 `src/core/version.h` 的 `FURUI_APP_VERSION`；
2. 同步 `src/version.json` 的 `version` / `desc`（把上一版的 `desc` 挪进 `history`）；
3. 把改动合并/推送到默认分支 `main`；
4. 打 tag，两种方式二选一：
   - **推荐：GitHub Actions 手动跑 `Create Release Tag`**（`.github/workflows/tag.yml`），
     填版本号（不带 `v`）。它会校验三处版本一致、tag 未被占用，创建并推送 `v*` tag，
     再显式触发 `release.yml`。可以勾 `dry_run` 只校验。
   - 本地 `git tag -a v1.2.0 -m "Release v1.2.0" && git push origin v1.2.0`，
     由 `release.yml` 的 `push: tags: ['v*']` 直接触发。
   - 注意：用 `GITHUB_TOKEN` 推的 tag **不会**再触发 push 事件，所以自动打 tag 的
     workflow 必须显式 dispatch `release.yml`；这也是 `release.yml` 支持 `tag` 输入的原因。
     手动运行 `Build & Release` 且不填 tag 时只产出 workflow artifacts，不发 Release。
5. CI 产出 Windows / Linux / macOS / Android 四个产物并汇总到同一个 Release 后，
   用户端下次检查即可看到新版本。

## 下载与 DASH 合并

桌面构建默认启用内置 FFmpeg（`BILI_AUTO_BUILD_FFMPEG=ON`）：

- 源码在 `src/thirdparty/ffmpeg/FFmpeg-n6.1.2`，来自福瑞音乐同版本工程；
- configure 阶段由 `src/cmake/FuruiFfmpeg.cmake` 调 `src/scripts/build_ffmpeg.sh` 自编译静态库，按编译器指纹放 `build_output/ffmpeg-mux-<tag>/`，已存在就复用；
- Windows 需要 Git Bash 和与 Qt 配套的 MinGW `gcc.exe`。脚本用 `MSYS=winsymlinks:lnk` + in-tree 构建绕开符号链接/out-of-tree 限制，不需要 nasm/yasm；
- 只启用 `mov` demuxer、`mp4` muxer、`aac_adtstoasc` BSF 与 `file,pipe,fd` protocol，全程 stream copy，不重新编码。

内置网页登录的桌面 WebView2 后端（Windows / MinGW）：

- Qt 官方 MinGW 二进制没有编 WebView2 后端插件（`webview_webview2_plugin = -1`），工程随仓库分发插件源码（`src/platform/windows/webview2-plugin/`，复制自 Qt 6.11.x 并加了 Cookie 桥与健壮性修复）与 WebView2 SDK（`src/thirdparty/webview2/`）；
- `src/cmake/FuruiWebView2.cmake` 在 Windows / MinGW / Qt 6.11.x 下自编译插件并随 exe 部署到 `plugins/webview/`，其余环境跳过；MSVC 套件自带该后端，Android 走系统 WebView 后端，都不需要；
- Cookie 桥导出 `furui_webview2_cookies` C 接口（`QLibrary::resolve` 调用，避免跨 DLL 依赖 Qt 私有 C++ ABI），主程序用它读 HttpOnly 登录态。

下载策略：

1. 有 FFmpeg：请求 `fnval=16`，依次下载 fMP4 视频轨与音频轨，再 remux 成普通 MP4；
2. 无 FFmpeg：回退 `fnval=1` 的 `durl` 单文件 MP4。

FFmpeg 的文件 IO 走 `QFile` + 自定义 `AVIOContext`，不使用 `fopen`，因此中文目录/文件名不会因 ANSI 代码页而失败。可用 `--merge-test="video|audio|out"` 单独验证合并。

Android 也用同一份源码做 NDK 交叉编译：`src/scripts/build_ffmpeg_android.sh` 按 `ANDROID_ABI` 生成 `build_output/ffmpeg-android/<abi>/`，CMake configure 阶段自动调用；产物是静态 `.a`，直接链进 `libFuruiBilibili_<abi>.so`，不在 APK 里额外增加 `.so`。目前 arm64-v8a（正式包）与 x86_64（模拟器）均已构建通过，脚本也支持 armeabi-v7a / x86，但当前 Release 只打 arm64-v8a。

> **CI 发布包不带 FFmpeg**：GitHub Actions 的 runner 上，configure 阶段执行
> `FuruiFfmpeg.cmake` 的 `execute_process`（自编译 FFmpeg）会报 CMake Error，
> 所以发布 workflow 传了 `-DBILI_AUTO_BUILD_FFMPEG=OFF`（Android 同理走
> `BILI_ANDROID_FFMPEG=OFF`）。Release 里四个产物因此都走上面第 2 条「单文件 MP4」
> 回退路径；本地构建默认仍开启自编译。要让线上包恢复 DASH 合并，需先修 runner 上的
> FFmpeg 自编译。

## 已知限制

- **清晰度按链路自动切换**：720P 及以下走单文件 MP4（音视频一体）；1080P 及以上服务端只提供 DASH 分离流（实测单文件 `accept_quality` 恒为 [64,16]，与登录无关），客户端走「视频轨静音渲染 + 音频轨独立播放」的双播放器方案，位置漂移 >300ms 自动对齐。未登录时 DASH 实际只给到 480P，界面按服务端实返回的档位如实显示。
- **Android 上 Qt FFmpeg 后端禁用了硬解**：MediaCodec 打开 AAC 解码器会失败（`Failed to open FFmpeg codec context`），音频轨直接无声（两台真机复现，桌面同一份流软解正常）。启动时设置 `QT_FFMPEG_DECODING_HW_DEVICE_TYPES=,` 强制软解，H.264/AAC 软解在手机上开销可接受；代价是 1080P60 等高帧率档软解可能吃力。
- **Android 正式包只含 arm64-v8a**：x86_64 仅供模拟器回归；armeabi-v7a / x86 的 FFmpeg 脚本已支持，但当前 Release 流程没有为这两个 ABI 出包。
- **下载目录是应用可写目录**：桌面为「视频/福瑞哔哩哔哩」，Android 为 `/storage/emulated/0/Android/data/cn.furui.bilibili/files/Movies/福瑞哔哩哔哩`（免存储权限）。Android 10+ 的分区存储下，写公共 `Movies` 目录必须走 MediaStore，Qt 没有对应封装，暂未实现。
- **`ranking/v2` 与 `popular/series/one` 对游客返回 `-352`**（风控），所以首页轮播复用推荐流、全站榜单走 `popular`，不是数据缺失。推荐流本身也可能被风控：代码会先补 `buvid3`、失败重取 buvid 重试一次，最后退到热门兜底。
- **密码登录的验证码走内置网页**：哔哩哔哩对陌生设备的密码登录常返回 `-105`，其人机校验是 gaia/geetest 行为式挑战（滑动拼图），客户端本地做不了；此时（或用户主动选择时）会打开内嵌的官网登录页完成登录，登录态自动回传。`data.status == 2`（需要手机验证）仍提示改用扫码。桌面端依赖自编译的 WebView2 后端插件（`platform/windows/webview2-plugin/`，仅 Qt 6.11.x 可编），缺插件的环境自动隐藏网页登录入口、保留扫码链路。
- **移动端验证进度**：v1.2.0 装机后曾因 APK 缺 OpenSSL 导致所有 https 失败（已修，见上方「需要自备 Android 版 OpenSSL」）。修复后在 API 36 / x86_64 模拟器上跑过完整走查：推荐流与封面、榜单、搜索、登录二维码与密码表单、播放/弹幕/返回、后台播放、开放的 22 个 HTTP 端点、在线升级检查全部通过。v1.2.0 已于 CI 正式发版（Windows / Linux / macOS / Android 四个资产齐全），**系统安装器仍未端到端验证**：需在真机上从 Release 下载并确认 `FileProvider` 拉起安装器这一环。
- **在线升级的桌面端不自动替换程序**：发布物是压缩包，程序只负责下载并打开所在目录，覆盖正在运行的 exe 由用户自己完成（Windows 也锁不住已运行的 exe，自动替换风险更大）。
- **Android 覆盖安装要求签名一致**：CI 与本地打包都用仓库里的固定 debug keystore，换成别的签名会装不上，安装器只会给一句含糊的「应用未安装」。
- **后台播放只在桌面端有完整能力**：桌面走系统托盘（关闭窗口 = 隐藏到托盘），Android 没有系统托盘，`Tray.available` 恒为 false，关窗即退出、切后台继续出声但**没有前台服务**——长时间在后台播放，系统仍可能按内存压力回收进程。要在手机上做「锁屏控制 + 常驻通知」，需要接 Android `MediaSession` + 前台服务（福瑞音乐里有现成实现，这里尚未移植）。
- **深色模式是「应用内主题」，不是系统级深色窗口**：窗口本身（含标题栏、任务栏缩略图）由窗口系统绘制，Windows 上无边框窗口的边框阴影仍是系统默认值；Android 状态栏图标颜色也还没跟着主题切（需要 JNI 调 `setSystemBarsAppearance`）。
- **只适配竖屏/横屏两种系统朝向**：不监听 `orientation` 做旋转动画，靠窗口尺寸变化自然重排。
- 依赖哔哩哔哩公开 Web 接口，接口策略变化会导致对应能力失效；失败原因会在界面上如实展示。

## 第三方

- [qrcodegen](https://www.nayuki.io/page/qr-code-generator-library)（MIT），源码内嵌于 `src/core/3rd/`，用于本地渲染登录二维码。

## 许可证

MIT，见 [LICENSE](LICENSE)。

Copyright (c) 2026 spygg
