#include "theme.h"

#include <QGuiApplication>
#include <QPalette>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QtMath>

namespace {
qreal g_initialScale = 1.0;
QString g_initialMode; // 非空时覆盖本次运行的外观模式
constexpr auto kModeKey = "ui/themeMode";
}

Theme *Theme::s_instance = nullptr;

Theme::Theme(QObject *parent)
    : QObject(parent)
    , m_scale(g_initialScale)
{
    s_instance = this;
    // 外观模式存在 QSettings 里：必须在 QCoreApplication 设置了组织/应用名之后构造
    // （main.cpp 里是 QML 引擎首次访问 Theme 时才创建，时机满足）。
    QSettings s;
    const QString saved = s.value(QString::fromLatin1(kModeKey)).toString();
    if (saved == QLatin1String("light") || saved == QLatin1String("dark")
        || saved == QLatin1String("system"))
        m_mode = saved;
    if (!g_initialMode.isEmpty())
        m_mode = g_initialMode;

    m_systemDark = detectSystemDark();

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // Qt 6.5+ 直接给系统配色，Windows / macOS / Linux / Android 都通，
    // 系统切深浅色时能立刻收到通知，不用轮询。
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
            this, &Theme::refreshSystemDark);
#endif
    // 只有在拿不到系统配色（styleHints 返回 Unknown）的平台上才需要轮询，
    // 而轮询要 spawn 一次 gsettings / defaults，所以间隔放宽到 20 秒，
    // 并且应用不在前台时直接跳过 —— 系统切深浅色时人在看别的窗口，
    // 回来重新激活时再对一次就够了。
    m_watch.setInterval(20000);
    connect(&m_watch, &QTimer::timeout, this, [this] {
        if (QGuiApplication::applicationState() != Qt::ApplicationActive)
            return;
        refreshSystemDark();
    });
    updateWatch();

    // 回到前台补一次：轮询在后台是跳过的，切深浅色后回来要能立刻纠正
    connect(qGuiApp, &QGuiApplication::applicationStateChanged,
            this, [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive)
                    refreshSystemDark();
            });

    applyPalette();
}

void Theme::setInitialScale(qreal scale)
{
    g_initialScale = scale;
}

void Theme::setInitialMode(const QString &mode)
{
    const QString m = mode.trimmed().toLower();
    g_initialMode = (m == QLatin1String("light") || m == QLatin1String("dark")
                     || m == QLatin1String("system"))
                        ? m
                        : QString();
}

void Theme::setUiScale(qreal scale)
{
    // qFuzzyCompare 在接近 0 时不可靠，用绝对误差判断
    if (qAbs(m_scale - scale) < 1e-6)
        return;
    m_scale = scale;
    emit uiScaleChanged();
}

int Theme::px(int value) const
{
    return qRound(value * m_scale);
}

bool Theme::isDark() const
{
    if (m_mode == QLatin1String("dark"))
        return true;
    if (m_mode == QLatin1String("light"))
        return false;
    return m_systemDark;
}

void Theme::setMode(const QString &mode)
{
    const QString normalized = (mode == QLatin1String("light") || mode == QLatin1String("dark"))
                                   ? mode
                                   : QStringLiteral("system");
    if (normalized == m_mode) {
        // 重复点同一个模式时也复核一次系统外观，避免「点了没反应」的错觉
        if (normalized == QLatin1String("system"))
            refreshSystemDark();
        return;
    }

    const bool wasDark = isDark();
    m_mode = normalized;
    QSettings().setValue(QString::fromLatin1(kModeKey), m_mode);
    if (m_mode == QLatin1String("system"))
        refreshSystemDark();
    updateWatch();
    emit modeChanged();
    if (wasDark != isDark()) {
        applyPalette();
        emit paletteChanged();
    }
}

void Theme::toggleDark()
{
    setMode(isDark() ? QStringLiteral("light") : QStringLiteral("dark"));
}

void Theme::updateWatch()
{
    bool poll = m_mode == QLatin1String("system");
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // 系统配色已知时由 colorSchemeChanged 驱动，不再每 4 秒做一次系统调用
    poll = poll && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Unknown;
#endif
    if (poll)
        m_watch.start();
    else
        m_watch.stop();
}

void Theme::refreshSystemDark()
{
    const bool dark = detectSystemDark();
    // 赋值必须在 return 之前：先 return 再赋值会让「跟随系统」只在启动时生效
    if (dark == m_systemDark)
        return;
    m_systemDark = dark;
    emit systemDarkChanged();
    if (m_mode == QLatin1String("system")) {
        applyPalette();
        emit paletteChanged();
    }
    updateWatch();
}

bool Theme::systemThemeSupported() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Unknown)
        return true;
#endif
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#elif defined(Q_OS_WIN) || defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    return true;
#else
    // Linux 桌面环境差异大：能找到 gsettings 才认为可以跟随系统
    return !QStandardPaths::findExecutable(QStringLiteral("gsettings")).isEmpty();
#endif
}

bool Theme::detectSystemDark()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark)
        return true;
    if (scheme == Qt::ColorScheme::Light)
        return false;
#endif
#if defined(Q_OS_WIN)
    QSettings personalize(
        QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
        QSettings::NativeFormat);
    // AppsUseLightTheme: 0=深色 1=浅色；读不到按浅色处理
    return personalize.value(QStringLiteral("AppsUseLightTheme"), 1).toInt() == 0;
#elif defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    QProcess p;
    p.start(QStringLiteral("defaults"), {QStringLiteral("read"), QStringLiteral("-g"),
                                        QStringLiteral("AppleInterfaceStyle")});
    if (!p.waitForFinished(400))
        return false;
    return QString::fromUtf8(p.readAllStandardOutput()).contains(QStringLiteral("Dark"));
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    // GNOME 优先读 color-scheme，其它桌面回退到 GTK 主题名 / GTK_THEME
    QProcess gs;
    gs.start(QStringLiteral("gsettings"),
             {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.interface"),
              QStringLiteral("color-scheme")});
    if (gs.waitForFinished(400)) {
        const QString scheme = QString::fromUtf8(gs.readAllStandardOutput()).trimmed();
        if (scheme.contains(QStringLiteral("dark")))
            return true;
        if (scheme.contains(QStringLiteral("light")))
            return false;
    }
    const QString gtkTheme = qEnvironmentVariable("GTK_THEME").toLower();
    if (!gtkTheme.isEmpty())
        return gtkTheme.contains(QStringLiteral("dark"));

    QProcess gt;
    gt.start(QStringLiteral("gsettings"),
             {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.interface"),
              QStringLiteral("gtk-theme")});
    if (gt.waitForFinished(400))
        return QString::fromUtf8(gt.readAllStandardOutput()).toLower().contains(QStringLiteral("dark"));
    return false;
#else
    // Android / iOS 在拿不到 colorScheme 时按浅色处理
    return false;
#endif
}

void Theme::applyPalette() const
{
    // QML 里绝大部分控件我们都自己画，但 Qt Quick Controls 的默认部件
    // （输入框选区、右键菜单、文本光标）仍取应用调色板，深色下不改就是白底黑字。
    QPalette pal = QGuiApplication::palette();
    pal.setColor(QPalette::Window, bg());
    pal.setColor(QPalette::WindowText, text());
    pal.setColor(QPalette::Base, card());
    pal.setColor(QPalette::AlternateBase, hover());
    pal.setColor(QPalette::Text, text());
    pal.setColor(QPalette::Button, card());
    pal.setColor(QPalette::ButtonText, text());
    pal.setColor(QPalette::ToolTipBase, card());
    pal.setColor(QPalette::ToolTipText, text());
    pal.setColor(QPalette::PlaceholderText, sub());
    pal.setColor(QPalette::Highlight, pink());
    pal.setColor(QPalette::HighlightedText, QColor(Qt::white));
    pal.setColor(QPalette::Link, blue());
    QGuiApplication::setPalette(pal);
}
