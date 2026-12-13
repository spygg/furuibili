# 福瑞哔哩 —— 主构建
#
# 目标：
#   FuruiBilibili  桌面可执行文件 / Android 共享库（qt_add_executable 按平台切换）
#   BiliQml        QML 模块 URI，C++ 单例（Theme / Platform / Account）由 QML_ELEMENT 注册
#
# 目录约定（与 free_music_hunyuan 一致）：
#   core/     纯 C++ 后端（网络、签名、播放中转、本地库）
#   ui/       QML 前端 + main.cpp + 平台适配层
#   platform/ 各平台打包资源（Android manifest / res / gradle）
#   scripts/  构建脚本
#   tools/    辅助工具

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Network Multimedia Svg)

# 系统托盘（后台播放的落点）：QSystemTrayIcon 属于 QtWidgets 模块，桌面端才有托盘区。
# 移动端不链接 Widgets，traycontroller.cpp 里对应实现整段编译期剔除。
if(NOT ANDROID AND NOT IOS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
    set(BILI_WIDGETS Qt6::Widgets)
    set(BILI_HAVE_TRAY 1)
else()
    set(BILI_WIDGETS "")
    set(BILI_HAVE_TRAY 0)
endif()

# zlib：Android 直接命中 NDK sysroot；Windows/MinGW 下 Qt 自带工具链的 zlib
# 不在 CMake 默认搜索路径里，这里补一次定位（弹幕 deflate 解压要用）。
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    set(BILI_ZLIB ZLIB::ZLIB)
else()
    # CI 的 Ubuntu runner 没装 zlib1g-dev、Windows/MinGW 的 sysroot 也不在 CMake
    # 默认搜索路径里，原来只找 Qt/Tools 下那一条 MinGW 路径，两平台都会直接
    # FATAL_ERROR。这里补上从 CMAKE_CXX_COMPILER 反推工具链 sysroot 的候选，
    # 并在失败时把搜过哪些路径打出来，方便从 CI 日志一眼定位。
    get_filename_component(_qt_prefix "${Qt6_DIR}/../../../.." ABSOLUTE)
    get_filename_component(_qt_root "${_qt_prefix}/.." ABSOLUTE)
    get_filename_component(_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_toolchain_root "${_cxx_dir}/.." ABSOLUTE)
    file(GLOB _zlib_libs
        "${_qt_root}/Tools/*/x86_64-w64-mingw32/lib/libz.a"
        "${_toolchain_root}/x86_64-w64-mingw32/lib/libz.a"
        "${_toolchain_root}/lib/libz.a"
        "$ENV{MINGW_PREFIX}/lib/libz.a")
    message(STATUS "zlib fallback: qt_root=${_qt_root} toolchain=${_toolchain_root}"
                   " MINGW_PREFIX=$ENV{MINGW_PREFIX} hits=${_zlib_libs}")
    if(NOT _zlib_libs)
        message(FATAL_ERROR "zlib not found (needed for danmaku inflate); searched under "
                            "${_qt_root}/Tools/*, ${_toolchain_root} and MINGW_PREFIX")
    endif()
    list(GET _zlib_libs 0 _zlib_lib)
    get_filename_component(_zlib_libdir "${_zlib_lib}" DIRECTORY)
    get_filename_component(_zlib_root "${_zlib_libdir}" DIRECTORY)
    add_library(bili_zlib STATIC IMPORTED)
    set_target_properties(bili_zlib PROPERTIES
        IMPORTED_LOCATION "${_zlib_lib}"
        INTERFACE_INCLUDE_DIRECTORIES "${_zlib_root}/include")
    set(BILI_ZLIB bili_zlib)
    message(STATUS "Using zlib: ${_zlib_lib}")
endif()

qt_standard_project_setup(REQUIRES 6.5)

# 内置 FFmpeg（DASH 合并后端）：configure 阶段自编译最小静态库，
# 失败只告警不阻断主构建，运行时自动回退单文件 MP4 下载。
include(cmake/FuruiFfmpeg.cmake)

# QtWebView（内置网页登录）：Android 上这是密码登录验证码的唯一出口，缺了就只剩
# 扫码登录（车机没摄像头等于登录不了）。
#
# 这里仍按「可选」处理，但**只为本机构建兜底**：CI 侧已经把它改成硬性要求
#（.github/workflows/release.yml 的 Verify QtWebView module 步骤，缺了直接 fail），
# 所以正式发布的 APK 一定带它。本地少装模块时降级成 BILI_HAVE_WEBVIEW=0，
# QML 侧按 Platform.webViewAvailable 把网页登录入口藏掉，不至于编不出来。
#
# 历史教训：v1.3.0 第一次发版就是因为「装一个可选模块失败」把整个 Android job
# 拖挂，tag 有了、Release 没有。现在的做法是——模块缺了要拦，但拦在专门的 gate
# 步骤上，日志能一眼看出是哪一环。
find_package(Qt6 QUIET COMPONENTS WebView)
if(Qt6WebView_FOUND)
    set(BILI_WEBVIEW Qt6::WebView)
    set(BILI_HAVE_WEBVIEW 1)
elseif(ANDROID)
    set(BILI_WEBVIEW "")
    set(BILI_HAVE_WEBVIEW 0)
    message(WARNING "[webview] 缺少 Qt6 WebView 模块：本包不支持内置网页登录（验证码场景需扫码登录）。"
                    "本机构建请在 Qt Maintenance Tool 里给 Android 套件勾上 qtwebview；"
                    "CI 会因缺少该模块直接失败，这是刻意的。")
else()
    set(BILI_WEBVIEW "")
    set(BILI_HAVE_WEBVIEW 0)
    message(STATUS "[webview] 未找到 Qt6 WebView 模块，内置网页登录不可用（保留扫码登录）")
endif()

# Windows / MinGW：Qt 官方二进制没编 WebView2 后端插件，这里自编译并随 exe 部署
include(cmake/FuruiWebView2.cmake)
furui_configure_webview2()

qt_add_executable(FuruiBilibili
    ui/main.cpp
    ui/traycontroller.h
    ui/traycontroller.cpp

    core/version.h
    core/theme.h
    core/theme.cpp
    core/logger.h
    core/logger.cpp
    core/rsa.h
    core/updatechecker.h
    core/updatechecker.cpp
    core/openapiserver.h
    core/openapiserver.cpp
    core/platformadapter.h
    core/platformadapter.cpp
    core/audiogate.h
    core/audiogate.cpp
    core/mediasession.h
    core/mediasession.cpp
    core/wbisigner.h
    core/wbisigner.cpp
    core/biliclient.h
    core/biliclient.cpp
    core/accountmanager.h
    core/accountmanager.cpp
    core/weblogin.h
    core/weblogin.cpp
    core/mediaproxy.h
    core/mediaproxy.cpp
    core/imageprovider.h
    core/imageprovider.cpp
    core/appsettings.h
    core/appsettings.cpp
    core/danmaku.h
    core/danmaku.cpp
    core/downloadmanager.h
    core/downloadmanager.cpp
    core/feedbackmanager.h
    core/feedbackmanager.cpp
    core/castmanager.h
    core/castmanager.cpp
    core/ffmpegmuxer.h
    core/ffmpegmuxer.cpp
    core/variantlistmodel.h
    core/variantlistmodel.cpp

    core/3rd/qrcodegen.hpp
    core/3rd/qrcodegen.cpp
)

# 支持我页的收款码：qrc 资源单独注册（qt_add_qml_module 的 RESOURCES 不会展开
# .qrc 的内容，必须显式 qt_add_resources，前缀与 supportme/supportme.qrc 一致）
qt_add_resources(FuruiBilibili "supportme"
    PREFIX "/support"
    FILES
        supportme/wechatpay.jpg
        supportme/aipay.jpg
)

target_include_directories(FuruiBilibili PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/core")

target_link_libraries(FuruiBilibili PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::QuickControls2
    Qt6::Network Qt6::Multimedia Qt6::Svg
    ${BILI_WIDGETS}
    ${BILI_WEBVIEW}
    ${BILI_ZLIB}
    ${BILI_FFMPEG_TARGETS}
)
if(BILI_HAVE_TRAY)
    target_compile_definitions(FuruiBilibili PRIVATE BILI_HAVE_TRAY=1)
endif()
if(BILI_HAVE_WEBVIEW)
    target_compile_definitions(FuruiBilibili PRIVATE BILI_HAVE_WEBVIEW=1)
endif()
if(BILI_HAVE_FFMPEG)
    target_compile_definitions(FuruiBilibili PRIVATE BILI_HAVE_FFMPEG=1)
    target_include_directories(FuruiBilibili PRIVATE "${BILI_FFMPEG_INCLUDE}")
endif()

qt_add_qml_module(FuruiBilibili
    URI BiliQml
    VERSION 1.0
    QML_FILES
        ui/qml/Main.qml
        ui/qml/Glyph.qml
        ui/qml/RoundedImage.qml
        ui/qml/TitleBar.qml
        ui/qml/ResizeHandle.qml
        ui/qml/CompTopBar.qml
        ui/qml/CompNavBar.qml
        ui/qml/CompVideoCard.qml
        ui/qml/CompVideoGrid.qml
        ui/qml/CompLoading.qml
        ui/qml/CompBanner.qml
        ui/qml/CompDanmaku.qml
        ui/qml/CompPlayerBar.qml
        ui/qml/CompWebLogin.qml
        ui/qml/CompCommentList.qml
        ui/qml/CompSwitch.qml
        ui/qml/CompSlider.qml
        ui/qml/CompConfirmDialog.qml
        ui/qml/PageHome.qml
        ui/qml/PageRank.qml
        ui/qml/PageSearch.qml
        ui/qml/PageFollowing.qml
        ui/qml/PageMessage.qml
        ui/qml/PageMine.qml
        ui/qml/PageVideo.qml
        ui/qml/PageLogin.qml
        ui/qml/PageSettings.qml
        ui/qml/PageSupportMe.qml
        ui/qml/PageFeedback.qml
        ui/qml/PageDownload.qml
        ui/qml/PageFavorites.qml
    RESOURCES
        ui/qml/assets/logo.svg
        ui/qml/assets/ic_home.svg
        ui/qml/assets/ic_search.svg
        ui/qml/assets/ic_rank.svg
        ui/qml/assets/ic_mine.svg
        ui/qml/assets/ic_back.svg
        ui/qml/assets/ic_play.svg
        ui/qml/assets/ic_pause.svg
        ui/qml/assets/ic_fullscreen.svg
        ui/qml/assets/ic_cast.svg
        ui/qml/assets/ic_danmaku.svg
        ui/qml/assets/ic_setting.svg
        ui/qml/assets/ic_history.svg
        ui/qml/assets/ic_star.svg
        ui/qml/assets/ic_like.svg
        ui/qml/assets/ic_speed.svg
        ui/qml/assets/ic_loop.svg
        ui/qml/assets/ic_message.svg
        ui/qml/assets/ic_comment.svg
        ui/qml/assets/ic_arrow.svg
        ui/qml/assets/ic_login.svg
        ui/qml/assets/ic_close.svg
        ui/qml/assets/ic_min.svg
        ui/qml/assets/ic_max.svg
        ui/qml/assets/ic_download.svg
        ui/qml/assets/ic_folder.svg
        ui/qml/assets/ic_trash.svg
)

set_target_properties(FuruiBilibili PROPERTIES
    WIN32_EXECUTABLE FALSE
    OUTPUT_NAME "FuruiBilibili"
)

# macOS 必须打成 .app，macdeployqt 只认 bundle（裸可执行文件部署不了 Framework）
if(APPLE)
    set_target_properties(FuruiBilibili PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "FuruiBilibili"
        MACOSX_BUNDLE_GUI_IDENTIFIER "cn.furui.bilibili"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "FuruiBilibili"
    )
endif()

# 桌面产物落在 build/ 根目录，方便脚本与 CI 直接拷；Android 的 .so 位置
# 由 androiddeployqt 决定，不要改。
if(NOT ANDROID)
    set_target_properties(FuruiBilibili PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
endif()

# Windows / MinGW 下把自编译的 WebView2 后端插件与 WebView2Loader.dll
# 部署到 exe 旁边（函数内部自判平台与可用性，Android/缺失时是空操作）
furui_deploy_webview2(FuruiBilibili)

# ---------------------------------------------------------------- Android ----
if(ANDROID)
    set_target_properties(FuruiBilibili PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/platform/android-qt6"
        QT_ANDROID_PACKAGE_NAME "cn.furui.bilibili"
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
        QT_ANDROID_VERSION_CODE ${FURUI_VERSION_CODE}
        QT_ANDROID_MIN_SDK_VERSION 24
        QT_ANDROID_TARGET_SDK_VERSION 34
        QT_ANDROID_APP_NAME "福瑞哔哩"
    )

    # ------------------------------------------------ Android OpenSSL ----
    # Qt for Android 自带的 libplugins_tls_qopensslbackend 只是「壳」，真正的
    # libssl / libcrypto 必须由应用自己装进 APK（官方 Qt 安装包出于许可证考虑不带）。
    # 缺了它们的表现极具误导性：所有 https 请求直接失败，QSslSocket 只报
    #   Failed to load libssl/libcrypto.
    #   No functional TLS backend was found
    # 于是首页空着、二维码出不来、更新检查说「网络不可达」——看起来像业务 bug。
    #
    # 注意文件名必须是 libssl_3.so / libcrypto_3.so：Qt 用 ANDROID_OPENSSL_SUFFIX
    # （OpenSSL 3 时为 "_3"）拼出库名，改成 libssl.so 反而加载不到。
    set(_openssl_dir "")
    if(DEFINED ENV{ANDROID_OPENSSL_DIR})
        set(_openssl_dir "$ENV{ANDROID_OPENSSL_DIR}")
    elseif(ANDROID_SDK_ROOT)
        set(_openssl_dir "${ANDROID_SDK_ROOT}/android_openssl")
    elseif(DEFINED ENV{ANDROID_SDK_ROOT})
        set(_openssl_dir "$ENV{ANDROID_SDK_ROOT}/android_openssl")
    elseif(DEFINED ENV{ANDROID_HOME})
        set(_openssl_dir "$ENV{ANDROID_HOME}/android_openssl")
    endif()

    if(_openssl_dir)
        set(_openssl_abi "${ANDROID_ABI}")
        if(NOT _openssl_abi)
            set(_openssl_abi "arm64-v8a")
        endif()
        set(_openssl_abi_dir "${_openssl_dir}/ssl_3/${_openssl_abi}")
        if(EXISTS "${_openssl_abi_dir}/libssl_3.so" AND EXISTS "${_openssl_abi_dir}/libcrypto_3.so")
            set_target_properties(FuruiBilibili PROPERTIES
                QT_ANDROID_EXTRA_LIBS
                "${_openssl_abi_dir}/libssl_3.so;${_openssl_abi_dir}/libcrypto_3.so")
            message(STATUS "Android OpenSSL: ${_openssl_abi_dir}")
        else()
            message(WARNING "未找到 ${_openssl_abi_dir}/libssl_3.so，APK 将没有 TLS 后端"
                            "（所有 https 请求都会失败）。可用 -DANDROID_OPENSSL_DIR=... 指定。")
        endif()
    else()
        message(WARNING "未定位到 android_openssl 目录，APK 将没有 TLS 后端。"
                        "请设置环境变量 ANDROID_OPENSSL_DIR。")
    endif()
endif()
