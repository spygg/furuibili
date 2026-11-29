#include "platformadapter.h"

#include <QGuiApplication>
#include <QScreen>
#include <QQuickWindow>
#include <QSysInfo>
#include <QtMath>

PlatformAdapter::PlatformAdapter(QObject *parent)
    : QObject(parent)
{
#if defined(Q_OS_ANDROID)
    m_osName = QStringLiteral("android");
#elif defined(Q_OS_IOS)
    m_osName = QStringLiteral("ios");
#elif defined(Q_OS_MACOS)
    m_osName = QStringLiteral("macos");
#elif defined(Q_OS_WIN)
    m_osName = QStringLiteral("windows");
#elif defined(Q_OS_LINUX)
    m_osName = QStringLiteral("linux");
#else
    m_osName = QStringLiteral("unknown");
#endif
}

QString PlatformAdapter::osName() const
{
    return m_osName;
}

bool PlatformAdapter::isMobile() const
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return true;
#else
    return false;
#endif
}

bool PlatformAdapter::isAndroid() const
{
#if defined(Q_OS_ANDROID)
    return true;
#else
    return false;
#endif
}

bool PlatformAdapter::carMode() const
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // 移动端按「物理屏幕对角线 >= 7 英寸 且 当前横屏」自动判定车机/平板大屏。
    // 手机竖屏不会被误判；车机中控横屏 10 英寸以上必定命中。
    const QScreen *screen = QGuiApplication::primaryScreen();
    if (!screen)
        return false;
    const QSizeF mm = screen->physicalSize();
    const qreal diagonalInches = std::hypot(mm.width(), mm.height()) / 25.4;
    const QRect geo = screen->geometry();
    const bool landscape = geo.width() > geo.height();
    const bool car = landscape && diagonalInches >= 7.0;
    qInfo("[platform] 屏幕 %.1f 英寸 %s → 车机模式 %s", diagonalInches,
          landscape ? "横屏" : "竖屏", car ? "开" : "关");
    return car;
#else
    // 桌面交给窗口宽度判断（Main.qml 的 wide），不强制放大字号
    return false;
#endif
}

bool PlatformAdapter::framelessSupported() const
{
    // 移动端窗口由系统托管（状态栏、导航栏、分屏），自己加 FramelessWindowHint
    // 只会拿到一个铺不满窗口的怪结果，所以只给桌面无边框。
    if (isMobile())
        return false;
    // 截图/自动化场景用的 offscreen 平台没有窗口管理器，无边框没有意义
    const QString qpa = qEnvironmentVariable("QT_QPA_PLATFORM");
    if (qpa.contains(QLatin1String("offscreen"), Qt::CaseInsensitive))
        return false;
    return true;
}

QString PlatformAdapter::titleBarStyle() const
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("mac");
#else
    return QStringLiteral("win");
#endif
}

bool PlatformAdapter::startSystemMove(QQuickWindow *window)
{
    return window && window->startSystemMove();
}

bool PlatformAdapter::startSystemResize(QQuickWindow *window, int edges)
{
    if (!window)
        return false;
    return window->startSystemResize(static_cast<Qt::Edges>(edges));
}

void PlatformAdapter::minimize(QQuickWindow *window)
{
    if (window)
        window->showMinimized();
}

void PlatformAdapter::toggleMaximize(QQuickWindow *window)
{
    if (!window)
        return;
    if (window->visibility() == QWindow::Maximized)
        window->showNormal();
    else
        window->showMaximized();
}

void PlatformAdapter::closeWindow(QQuickWindow *window)
{
    if (window)
        window->close();
}
