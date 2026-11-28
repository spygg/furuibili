#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QCommandLineParser>
#include <QImage>
#include <QTimer>

#include "core/accountmanager.h"
#include "core/appsettings.h"
#include "core/biliclient.h"
#include "core/downloadmanager.h"
#include "core/imageprovider.h"
#include "core/mediaproxy.h"
#include "core/platformadapter.h"
#include "core/theme.h"
#include "core/version.h"

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Furui"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("furui.local"));
    QCoreApplication::setApplicationName(QStringLiteral("FuruiBilibili"));
    QGuiApplication::setApplicationDisplayName(QString::fromUtf8(FURUI_APP_NAME));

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
    QCommandLineOption maxOption(QStringLiteral("max"), QStringLiteral("窗口最大化启动"));
    QCommandLineOption downloadOption(QStringLiteral("download"),
                                      QStringLiteral("直接下载指定视频（BV 号）"),
                                      QStringLiteral("bvid"));
    QCommandLineOption delayOption(QStringLiteral("delay"), QStringLiteral("截图前等待毫秒"),
                                   QStringLiteral("ms"), QStringLiteral("4000"));
    parser.addOptions({shotOption, sizeOption, tabOption, videoOption, settingsOption,
                       loginOption, maxOption, downloadOption, delayOption});
    parser.process(app);

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    MediaProxy proxy;
    AppSettings settings;
    BiliClient client(&proxy);
    AccountManager account(&client);
    DownloadManager download(&client);

    Theme::setInitialScale(settings.carMode() ? 1.15 : 1.0);

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("bili"), new ThumbProvider());
    engine.addImageProvider(QStringLiteral("qr"), new QrProvider());

    QQmlContext *context = engine.rootContext();
    context->setContextProperty(QStringLiteral("Bili"), &client);
    context->setContextProperty(QStringLiteral("Settings"), &settings);
    context->setContextProperty(QStringLiteral("Account"), &account);
    context->setContextProperty(QStringLiteral("Download"), &download);

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    engine.loadFromModule("BiliQml", "Main");

    // 车机模式切换时缩放基准变化，重建界面（字号绑定才会重新求值）
    QObject::connect(&settings, &AppSettings::carModeChanged, &app, [&engine, &settings, &app] {
        const bool car = settings.carMode();
        QTimer::singleShot(0, &app, [&engine, car] {
            if (auto *theme = engine.singletonInstance<Theme *>("BiliQml", "Theme"))
                theme->setUiScale(car ? 1.15 : 1.0);

            const auto roots = engine.rootObjects();
            for (QObject *r : roots)
                delete r;

            engine.loadFromModule("BiliQml", "Main");
        });
    });

    auto *root = engine.rootObjects().value(0);
    if (!root)
        return -1;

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

    if (parser.isSet(downloadOption)) {
        root->setProperty("currentTab", 3);
        const QStringList list = parser.values(downloadOption);
        for (const QString &bvid : list)
            download.enqueueBvid(bvid, 64);
        // 二次运行同一 BV 时任务已存在，这里顺带续传，方便命令行验证断点
        QTimer::singleShot(600, &download, &DownloadManager::resumeAll);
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
