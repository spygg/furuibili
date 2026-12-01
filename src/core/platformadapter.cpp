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
    // 车机 / 平板大屏：只看物理对角线 >= 7 英寸。
    // 早期版本还要求「当前是横屏」才认，但车机同样会用竖屏中控、也会被系统分屏
    // 切成半个窗口（分屏那一半是竖的），那时 carMode 突然变 false、字号整体缩小，
    // 用户看到的就是「一进分屏字全变小了」。屏幕多大是设备属性，跟当前朝向无关，
    // 所以这里只判尺寸；横屏/竖屏/分屏的差别交给 QML 按窗口宽高决定。
    qreal diagonalInches = 0;
    if (const QScreen *screen = QGuiApplication::primaryScreen()) {
        const QSizeF mm = screen->physicalSize();
        diagonalInches = std::hypot(mm.width(), mm.height()) / 25.4;
    }
    // 截图回归用：BILI_FORCE_CARMODE=1/0 强制开关，不然桌面上永远走不到车机分支
    const QString forced = qEnvironmentVariable("BILI_FORCE_CARMODE");
    if (!forced.isEmpty()) {
        const bool on = forced != QLatin1String("0");
        qInfo("[platform] 强制车机模式=%s（屏幕 %.1f 英寸）", on ? "开" : "关", diagonalInches);
        return on;
    }
    const bool car = diagonalInches >= 7.0;
    qInfo("[platform] 屏幕 %.1f 英寸 → 车机模式 %s", diagonalInches, car ? "开" : "关");
    return car;
#else
    // 桌面交给窗口宽度判断（Main.qml 里的形态判定），不强制放大字号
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
