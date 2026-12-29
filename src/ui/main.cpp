#include <QGuiApplication>
#ifdef BILI_HAVE_TRAY
#include <QApplication>
#endif
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QCommandLineParser>
#include <QDateTime>
#include <QImage>
#include <QSettings>
#include <QTimer>
#include <QSysInfo>
#include <QDebug>

#include "core/accountmanager.h"
#include "core/appsettings.h"
#include "core/audiogate.h"
#include "core/biliclient.h"
#include "core/castmanager.h"
#include "core/downloadmanager.h"
#include "core/feedbackmanager.h"
#include "core/ffmpegmuxer.h"
#include "core/imageprovider.h"
#include "core/logger.h"
#include "core/mediasession.h"
#include "core/mediaproxy.h"
#include "core/openapiserver.h"
#include "core/platformadapter.h"
#include "core/rsa.h"
#include "core/theme.h"
#include "core/updatechecker.h"
#include "core/version.h"
#include "core/weblogin.h"
#include "ui/traycontroller.h"
#if defined(BILI_HAVE_WEBVIEW)
#include <QtWebView/qtwebviewfunctions.h>
#endif
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#endif

int main(int argc, char *argv[])
{
    // 组织/应用名先就位：QSettings 依赖它们，硬解禁用标记要在任何窗口创建前读。
    QCoreApplication::setOrganizationName(QStringLiteral("Furui"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("furui.local"));
    QCoreApplication::setApplicationName(QStringLiteral("FuruiBilibili"));
#if defined(Q_OS_ANDROID)
    // 硬解看门狗（PageVideo.qml）曾在该设备判定 MediaCodec 长时间无视频帧
    // （如逍遥模拟器的假 OMX.qcom 对高度非 16 倍数的流解不出帧）。Qt 的
    // QT_FFMPEG_DECODING_HW_DEVICE_TYPES 进程内只读一次，重启后按标记
    // 进程级禁用硬解，全部走 FFmpeg 软解；真机帧率正常永远不会触发。
    if (QSettings().value(QStringLiteral("playback/hwDecodeDisabled"), false).toBool())
        qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", "none");
#endif

    // 桌面端用 QApplication：系统托盘（后台播放）走的 QSystemTrayIcon 属于 QtWidgets，
    // 它要求 QApplication 实例。QApplication 是 QGuiApplication 的子类，
    // QML / Quick 部分行为完全一致；移动端没有托盘，仍然只用 QGuiApplication。
#ifdef BILI_HAVE_TRAY
    QApplication app(argc, argv);
#else
    QGuiApplication app(argc, argv);
#endif
    QCoreApplication::setOrganizationDomain(QStringLiteral("furui.local"));
    QGuiApplication::setApplicationDisplayName(QString::fromUtf8(FURUI_APP_NAME));

    // 日志处理器最先装上：之后所有对象的构造日志才留得住
    Logger::install();
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("==== %1 %2 启动（%3 / Qt %4）====")
                      .arg(QString::fromUtf8(FURUI_APP_NAME),
                           QString::fromUtf8(FURUI_APP_VERSION),
                           QSysInfo::prettyProductName(), QString::fromLatin1(qVersion())));
    if (!rsa::selfTest())
        Logger::write(QStringLiteral("W"), QStringLiteral("RSA 自检未通过，密码登录可能不可用"));

    // 开发调试：定尺寸 / 指定页面截图（也是自动化视觉回归的入口）
    QCommandLineParser parser;
    parser.addHelpOption();
    QCommandLineOption shotOption(QStringLiteral("shot"), QStringLiteral("截图保存路径"),
                                  QStringLiteral("path"));
    QCommandLineOption sizeOption(QStringLiteral("size"), QStringLiteral("窗口尺寸，如 430x920"),
                                  QStringLiteral("WxH"));
    QCommandLineOption tabOption(QStringLiteral("tab"), QStringLiteral("初始 tab 索引"),
                                 QStringLiteral("index"));
    QCommandLineOption videoOption(QStringLiteral("video"), QStringLiteral("打开指定视频"),
                                   QStringLiteral("bvid"));
    QCommandLineOption settingsOption(QStringLiteral("settings"), QStringLiteral("打开设置页"));
    QCommandLineOption loginOption(QStringLiteral("login"), QStringLiteral("打开登录页"));
    QCommandLineOption webLoginOption(QStringLiteral("weblogin"),
                                      QStringLiteral("打开登录页并直接进入内置网页登录（排障用）"));
    QCommandLineOption feedbackOption(QStringLiteral("feedback"),
                                       QStringLiteral("打开意见反馈页"));
    QCommandLineOption fsOption(QStringLiteral("fullscreen"),
                                QStringLiteral("视频页直接进入全屏（配合 --shot 做全屏回归）"));
    QCommandLineOption popupOption(QStringLiteral("popup"),
                                   QStringLiteral("打开播放页弹窗：speed / quality（配合 --shot 截图）"),
                                   QStringLiteral("name"));
    QCommandLineOption maxOption(QStringLiteral("max"), QStringLiteral("窗口最大化启动"));
    // 外观：截图 / 自动化用；不写回设置
    QCommandLineOption themeOption(QStringLiteral("theme"),
                                   QStringLiteral("强制外观模式：system / light / dark"),
                                   QStringLiteral("mode"));
    QCommandLineOption favoritesOption(QStringLiteral("favorites"),
                                       QStringLiteral("直接打开收藏页（排障 / 截图）"));
    QCommandLineOption downloadOption(QStringLiteral("download"),
                                      QStringLiteral("直接下载指定视频（BV 号）"),
                                      QStringLiteral("bvid"));
    QCommandLineOption delayOption(QStringLiteral("delay"), QStringLiteral("截图前等待毫秒"),
                                   QStringLiteral("ms"), QStringLiteral("4000"));
    // 排障 / 自动化：日志落盘、开放 API 端口、把返回按钮点一遍
    QCommandLineOption logOption(QStringLiteral("log"), QStringLiteral("开启日志文件"));
    QCommandLineOption apiPortOption(QStringLiteral("api-port"),
                                     QStringLiteral("开放 API 端口（0 = 不启动）"),
                                     QStringLiteral("port"), QStringLiteral("23330"));
    QCommandLineOption apiTokenOption(QStringLiteral("api-token"),
                                      QStringLiteral("开放 API 访问令牌"), QStringLiteral("token"));
    QCommandLineOption pwdOption(QStringLiteral("password"),
                                 QStringLiteral("命令行密码登录（user:pass，仅排障用）"),
                                 QStringLiteral("user:pass"));
    QCommandLineOption resetOption(QStringLiteral("reset-cookies"),
                                   QStringLiteral("清空站点 Cookie（模拟全新安装，排障用）"));
    // 在线升级：启动即检查，或把清单地址指到本地做端到端演练
    QCommandLineOption updateCheckOption(QStringLiteral("update-check"),
                                         QStringLiteral("启动后立即检查更新"));
    QCommandLineOption updateManifestOption(QStringLiteral("update-manifest"),
                                            QStringLiteral("覆盖更新清单地址（排障用）"),
                                            QStringLiteral("url"));
    QCommandLineOption mergeTestOption(QStringLiteral("merge-test"),
                                       QStringLiteral("合并两段本地 DASH 分片后退出（video|audio|out）"),
                                       QStringLiteral("paths"));
    parser.addOptions({shotOption, sizeOption, tabOption, videoOption, settingsOption,
                       loginOption, webLoginOption, feedbackOption, fsOption, maxOption, themeOption,
                       favoritesOption, downloadOption, delayOption, logOption, apiPortOption,
                       apiTokenOption, pwdOption, resetOption, updateCheckOption,
                       updateManifestOption, mergeTestOption, popupOption});
    parser.process(app);

    if (parser.isSet(mergeTestOption)) {
        const QStringList parts = parser.value(mergeTestOption).split(QLatin1Char('|'));
        if (parts.size() >= 2) {
            const QString out = parts.size() >= 3 ? parts.at(2) : parts.at(0) + QStringLiteral(".merged.mp4");
            const FfmpegMuxer::Result r = FfmpegMuxer::merge(parts.at(0), parts.at(1), out);
            fprintf(stderr, "merge ok=%d error=%s out=%s\n", int(r.ok),
                    qUtf8Printable(r.error), qUtf8Printable(out));
            return r.ok ? 0 : 1;
        }
        fprintf(stderr, "merge-test 需要 video|audio|out 三个路径\n");
        return 2;
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // 内置网页登录（密码登录遇到验证码 / 风控时的出路）用的 WebView。
    // 自编译 / 随包部署的 QtWebView 后端放在 <exe>/plugins/webview/，开发期
    // Qt 默认插件路径指向安装目录（扫描的是 <路径>/<类型>，不带 plugins 中缀），
    // 必须显式补一条；initialize() 必须在 QML 引擎创建之前调用。
#if defined(BILI_HAVE_WEBVIEW)
    QCoreApplication::addLibraryPath(QCoreApplication::applicationDirPath()
                                     + QStringLiteral("/plugins"));
    QtWebView::initialize();
#endif

    MediaProxy proxy;
    AppSettings settings;
    BiliClient client(&proxy);
    AccountManager account(&client);
    DownloadManager download(&client);

    Logger::instance()->setFileEnabled(settings.logToFile() || parser.isSet(logOption));
    QObject::connect(&settings, &AppSettings::logToFileChanged, Logger::instance(),
                     [&settings] { Logger::instance()->setFileEnabled(settings.logToFile()); });

    if (parser.isSet(resetOption)) {
        // 清掉场地 Cookie 后 BiliClient 会重新播撒 buvid，等价于一次全新安装
        Logger::write(QStringLiteral("I"), QStringLiteral("--reset-cookies：清空站点 Cookie"));
        QTimer::singleShot(0, &client, [&client] { client.clearSiteCookies(); });
    }

    // 车机模式按屏幕物理尺寸自动判定，设置页不再有手动开关
    const PlatformAdapter platform;
    const bool autoCarMode = platform.carMode();
    Theme::setInitialScale(autoCarMode ? 1.15 : 1.0);
    if (parser.isSet(themeOption))
        Theme::setInitialMode(parser.value(themeOption));
    // 设备指纹放在日志最前面：车机现场没有 adb，拿到日志的第一件事是确认
    // 「这是什么机器、多大屏、什么系统」，否则安全区/布局问题只能靠猜。
    Logger::write(QStringLiteral("I"), platform.deviceSummary());
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[ui] 车机模式自动判定：%1").arg(autoCarMode ? QStringLiteral("开") : QStringLiteral("关")));

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("bili"), new ThumbProvider());
    engine.addImageProvider(QStringLiteral("qr"), new QrProvider());

    // 开放 API：默认关闭且只绑回环；--api-port 显式指定非零端口时启用
    OpenApiServer *api = OpenApiServer::instance();
    api->init(&client, &account, &settings, &download);
    if (parser.isSet(apiTokenOption))
        settings.setApiToken(parser.value(apiTokenOption));
    const int cliPort = parser.value(apiPortOption).toInt();
    if (parser.isSet(apiPortOption)) {
        settings.setApiPort(cliPort);
        if (cliPort > 0)
            settings.setApiEnabled(true);
    }
    if (parser.isSet(apiPortOption) && cliPort == 0)
        settings.setApiEnabled(false);
    QObject::connect(&settings, &AppSettings::apiChanged, api, &OpenApiServer::applyConfig);

    // 在线升级：只在后台读 GitHub 上的版本清单，不上报任何信息。
    // 延迟几秒再查，别跟首页推荐抢同一波网络；查不到也不弹窗，结论留在设置页。
    UpdateChecker *updater = UpdateChecker::instance();
    if (parser.isSet(updateManifestOption))
        updater->setManifestOverride(parser.value(updateManifestOption));
    QObject::connect(updater, &UpdateChecker::checkFinished, &settings,
                     [&settings](bool, const QString &) {
                         settings.setLastCheckAt(
                             QDateTime::currentDateTime().toString(Qt::ISODate));
                     });
    if (parser.isSet(updateCheckOption) || settings.autoCheckUpdate())
        QTimer::singleShot(3500, updater, &UpdateChecker::checkForUpdates);
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 本地 %1，自动检查=%2，上次检查=%3")
                      .arg(updater->localVersion(),
                           settings.autoCheckUpdate() ? QStringLiteral("开") : QStringLiteral("关"),
                           settings.lastCheckAt().isEmpty() ? QStringLiteral("无")
                                                            : settings.lastCheckAt()));

    QQmlContext *context = engine.rootContext();
    context->setContextProperty(QStringLiteral("Bili"), &client);
    context->setContextProperty(QStringLiteral("Settings"), &settings);
    context->setContextProperty(QStringLiteral("Account"), &account);
    context->setContextProperty(QStringLiteral("WebLogin"), WebLoginBridge::instance());
    context->setContextProperty(QStringLiteral("Download"), &download);
    context->setContextProperty(QStringLiteral("Api"), api);
    context->setContextProperty(QStringLiteral("Updater"), updater);
    // 音频焦点 / 耳机断开：PageVideo 播放时申请焦点，系统收回时发 interrupted 信号
    context->setContextProperty(QStringLiteral("Audio"), AudioGate::instance());
    // 蓝牙音频设备监听：启动即注册，覆盖「先连蓝牙再点播放」与「播放中途连上蓝牙」。
    AudioGate::instance()->init();
    context->setContextProperty(QStringLiteral("MediaSession"), MediaSession::instance());
    context->setContextProperty(QStringLiteral("Log"), Logger::instance());
    // 意见反馈：正文 + 照片 + 可选最近日志，走系统邮件应用
    context->setContextProperty(QStringLiteral("Feedback"), FeedbackManager::instance());
    context->setContextProperty(QStringLiteral("Cast"), CastManager::instance());
    context->setContextProperty(QStringLiteral("Tray"), TrayController::instance());
    context->setContextProperty(QStringLiteral("AppVersion"),
                                QString::fromUtf8(FURUI_APP_VERSION));

    // 登录态恢复（profileChanged）和扫码/密码登录（loginSucceeded）都要同步云端收藏夹。
    // 用 mid 去重，避免同一次登录重复请求；登出时把云端数据清掉，别残留上一个账号的收藏。
    QString lastSyncedMid;
    auto syncFavoritesOnLogin = [&] {
        if (!account.loggedIn()) {
            lastSyncedMid.clear();
            client.clearFavorites();
            client.refreshUnread(); // 退出登录时把未读角标清掉
            return;
        }
        const QString mid = account.userMid();
        if (mid.isEmpty() || mid == lastSyncedMid)
            return;
        lastSyncedMid = mid;
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[fav] 登录态就绪（UID %1），同步云端收藏夹").arg(mid));
        client.refreshFavorites();
        // 未读数不依赖消息页是否打开：启动时就拉一次，底部导航才能显示红点
        client.refreshUnread();
    };
    QObject::connect(&account, &AccountManager::profileChanged, &app, syncFavoritesOnLogin);
    QObject::connect(&account, &AccountManager::loginSucceeded, &app, syncFavoritesOnLogin);
    syncFavoritesOnLogin();

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    engine.loadFromModule("BiliQml", "Main");

    auto *root = engine.rootObjects().value(0);
    if (!root)
        return -1;

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 挖孔区域/状态栏底色跟随应用主题：把页面底色 Theme.bg 显式下发给 Java 侧
    // （SystemUi.setLightSystemBars），同时按明暗切状态栏图标。Java 侧另有守卫
    // 线程对抗 Qt attach 后的窗口属性重置；这里只负责主题变化时补推。
    if (Theme *theme = Theme::instance()) {
        auto pushSystemBars = [theme] {
            QJniObject context = QNativeInterface::QAndroidApplication::context();
            if (!context.isValid())
                return;
            QJniObject::callStaticMethod<void>(
                "cn/furui/bilibili/SystemUi", "setLightSystemBars",
                "(Landroid/content/Context;ZI)V",
                context.object<jobject>(),
                !theme->isDark(), theme->bg().rgba());
        };
        QObject::connect(theme, &Theme::paletteChanged, &app, pushSystemBars);
        pushSystemBars();
    }
#endif

    api->setUiRoot(root);
    api->applyConfig();

    // 托盘要拿到窗口之后才能建：QML 的 onClosing 需要先读到 Tray.available
    TrayController::instance()->attach(root);
    // 托盘菜单「播放 / 暂停」 → 当前视频页（窗口藏在托盘里时这是唯一的操作入口）
    QObject::connect(TrayController::instance(), &TrayController::playPauseRequested,
                     root, [root] { QMetaObject::invokeMethod(root, "toggleCurrentPlayback"); });

    if (parser.isSet(pwdOption)) {
        const QString rawCred = parser.value(pwdOption);
        const int colon = rawCred.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            QObject::connect(&account, &AccountManager::loginSucceeded, &app, [] {
                Logger::write(QStringLiteral("I"), QStringLiteral("命令行密码登录成功"));
            });
            QObject::connect(&account, &AccountManager::loginErrorChanged, &account, [&account] {
                if (!account.loginError().isEmpty())
                    Logger::write(QStringLiteral("W"),
                                  QStringLiteral("命令行密码登录失败：") + account.loginError());
            });
            QTimer::singleShot(1500, &account, [&account, rawCred, colon] {
                account.loginWithPassword(rawCred.left(colon), rawCred.mid(colon + 1));
            });
        }
    }

    if (parser.isSet(maxOption))
        root->setProperty("visibility", QWindow::Maximized);

    if (parser.isSet(sizeOption)) {
        const QStringList parts = parser.value(sizeOption).split(QLatin1Char('x'));
        if (parts.size() == 2) {
            // 截图用：先退出最大化再定尺寸，否则窗口系统会盖掉设置
            root->setProperty("visibility", QWindow::Windowed);
            root->setProperty("width", parts.at(0).toInt());
            root->setProperty("height", parts.at(1).toInt());
        }
    }

    if (parser.isSet(tabOption))
        root->setProperty("currentTab", parser.value(tabOption).toInt());

    if (parser.isSet(videoOption)) {
        QMetaObject::invokeMethod(root, "openVideo",
                                  Q_ARG(QVariant, parser.value(videoOption)));
    }

    if (parser.isSet(settingsOption))
        QMetaObject::invokeMethod(root, "openSettings");

    if (parser.isSet(loginOption))
        QMetaObject::invokeMethod(root, "openLogin");

    if (parser.isSet(webLoginOption))
        QMetaObject::invokeMethod(root, "openWebLogin");

    if (parser.isSet(feedbackOption))
        QMetaObject::invokeMethod(root, "openFeedback");

    if (parser.isSet(favoritesOption))
        QMetaObject::invokeMethod(root, "openFavorites");

    if (parser.isSet(fsOption))
        QTimer::singleShot(2500, root, [root] {
            QMetaObject::invokeMethod(root, "debugFullscreen");
        });

    // 视觉回归：--popup speed|quality 在视频解析完成后打开对应弹窗，配合 --shot 截图
    if (parser.isSet(popupOption)) {
        const QString popupName = parser.value(popupOption);
        QTimer::singleShot(4000, root, [root, popupName] {
            QMetaObject::invokeMethod(root, "debugOpenPopup",
                                      Q_ARG(QVariant, popupName));
        });
    }

    if (parser.isSet(downloadOption)) {
        root->setProperty("currentTab", 3);
        const QStringList list = parser.values(downloadOption);
        for (const QString &bvid : list)
            download.enqueueBvid(bvid, 64);
        // 二次运行同一 BV 时任务已存在，这里顺带续传，方便命令行验证断点
        QTimer::singleShot(600, &download, &DownloadManager::resumeAll);
    }

    // 启动续播：正常启动且没有通过命令行指定页面/截图时，自动回到上次未看完的视频。
    const bool explicitStartupPage = parser.isSet(shotOption) || parser.isSet(videoOption)
            || parser.isSet(settingsOption) || parser.isSet(loginOption)
            || parser.isSet(webLoginOption) || parser.isSet(feedbackOption)
            || parser.isSet(favoritesOption) || parser.isSet(downloadOption)
            || parser.isSet(tabOption);
    if (!explicitStartupPage && settings.autoResume()) {
        QTimer::singleShot(900, root, [root] {
            QMetaObject::invokeMethod(root, "resumeLastPlayback");
        });
    }

    if (parser.isSet(shotOption)) {
        const QString path = parser.value(shotOption);
        const int delay = parser.value(delayOption).toInt();
        QTimer::singleShot(delay, &app, [&app, root, path] {
            if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                const QImage image = window->grabWindow();
                if (!image.isNull())
                    image.save(path);
            }
            app.quit();
        });
    }

    return app.exec();
}
