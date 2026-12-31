#include "traycontroller.h"

#include <QCoreApplication>

#if defined(BILI_HAVE_TRAY)

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QQuickWindow>
#include <QSystemTrayIcon>

#include "core/logger.h"

namespace {

// 托盘图标不依赖资源文件：程序化画一个品牌粉圆角方块 + 播放三角。
// 走 QIcon 的位图路径，不需要 svg 图标引擎插件（部署时少一个失败点）。
QIcon makeTrayIcon()
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath box;
    box.addRoundedRect(QRectF(2, 2, 60, 60), 15, 15);
    p.fillPath(box, QColor(0xFB, 0x72, 0x99));

    QPainterPath tri;
    tri.moveTo(25, 19);
    tri.lineTo(47, 32);
    tri.lineTo(25, 45);
    tri.closeSubpath();
    p.fillPath(tri, Qt::white);
    p.end();

    return QIcon(pm);
}

} // namespace

TrayController *TrayController::instance()
{
    static TrayController s;
    return &s;
}

TrayController::TrayController(QObject *parent)
    : QObject(parent)
{
}

bool TrayController::available() const
{
    return m_tray != nullptr && m_tray->isVisible() && QSystemTrayIcon::isSystemTrayAvailable();
}

void TrayController::ensureTray()
{
    if (m_tray)
        return;
    // 没有托盘区（部分精简 Linux 桌面 / offscreen 自动化环境）就别建，
    // 否则 QML 会以为「关闭到托盘」可用，点了关闭窗口直接消失找不回来。
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        Logger::write(QStringLiteral("I"), QStringLiteral("[tray] 当前环境没有系统托盘，后台播放降级为最小化"));
        return;
    }

    m_menu = new QMenu();
    m_showAction = m_menu->addAction(tr("显示主界面"));
    m_toggleAction = m_menu->addAction(tr("播放"));
    m_toggleAction->setEnabled(false);
    m_menu->addSeparator();
    QAction *quit = m_menu->addAction(tr("退出"));

    connect(m_showAction, &QAction::triggered, this, &TrayController::showWindow);
    connect(m_toggleAction, &QAction::triggered, this, &TrayController::playPauseRequested);
    connect(quit, &QAction::triggered, this, &TrayController::quitApp);

    m_tray = new QSystemTrayIcon(makeTrayIcon(), this);
    m_tray->setContextMenu(m_menu);
    // 静态单例不能把托盘菜单/QSystemTrayIcon 留到 QCoreApplication 销毁之后，
    // 退出前主动释放并断开指针，避免托盘 QMenu 泄漏或析构顺序崩溃。
    if (QCoreApplication::instance()) {
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
                [this] {
                    if (m_tray) {
                        m_tray->hide();
                        m_tray->setContextMenu(nullptr);
                        delete m_tray;
                        m_tray = nullptr;
                    }
                    delete m_menu;
                    m_menu = nullptr;
                    m_showAction = nullptr;
                    m_toggleAction = nullptr;
                },
                Qt::DirectConnection);
    }
    // 左键单击 = 显示主界面，与主流播放器一致
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
                    showWindow();
            });
    updateTooltip();
    m_tray->show();

    emit availableChanged();
    Logger::write(QStringLiteral("I"), QStringLiteral("[tray] 系统托盘已就绪"));
}

void TrayController::attach(QObject *window)
{
    m_window = qobject_cast<QQuickWindow *>(window);
    ensureTray();
}

void TrayController::hideWindow()
{
    if (!m_window)
        return;
    m_window->hide();
}

void TrayController::showWindow()
{
    if (!m_window)
        return;
    // 从托盘恢复：最小化要先 showNormal，否则窗口还在任务栏的最小化态
    if (m_window->visibility() == QWindow::Minimized)
        m_window->showNormal();
    else
        m_window->show();
    m_window->raise();
    m_window->requestActivate();
}

void TrayController::quitApp()
{
    // 直接结束事件循环，绕过 QML 的 close 拦截；
    // 收藏 / 历史 / 下载列表都是即写即存，不需要额外的收尾动作。
    QCoreApplication::quit();
}

void TrayController::setNowPlaying(const QString &title, bool playing)
{
    if (m_title == title && m_playing == playing)
        return;
    m_title = title;
    m_playing = playing;
    if (m_toggleAction) {
        m_toggleAction->setText(m_playing ? tr("暂停") : tr("播放"));
        m_toggleAction->setEnabled(!m_title.isEmpty());
    }
    updateTooltip();
    emit nowPlayingChanged();
}

void TrayController::notify(const QString &text)
{
    if (m_tray && QSystemTrayIcon::supportsMessages())
        m_tray->showMessage(tr("福瑞哔哩"), text, QSystemTrayIcon::Information, 2500);
}

void TrayController::updateTooltip()
{
    if (m_tray)
        m_tray->setToolTip(m_title.isEmpty()
                               ? tr("福瑞哔哩")
                               : tr("福瑞哔哩 · %1").arg(m_title));
}

#else // 移动端 / 未启用托盘 -------------------------------------------------

// Android / iOS 没有系统托盘：全部空实现，QML 侧 Tray.available 恒为 false，
// 关闭窗口仍然是退出程序（与返回键行为一致）。
TrayController *TrayController::instance()
{
    static TrayController s;
    return &s;
}

TrayController::TrayController(QObject *parent)
    : QObject(parent)
{
}

bool TrayController::available() const { return false; }
void TrayController::attach(QObject *) {}
void TrayController::hideWindow() {}
void TrayController::showWindow() {}
void TrayController::quitApp() { QCoreApplication::quit(); }

void TrayController::setNowPlaying(const QString &title, bool playing)
{
    if (m_title == title && m_playing == playing)
        return;
    m_title = title;
    m_playing = playing;
    emit nowPlayingChanged();
}

void TrayController::notify(const QString &) {}
void TrayController::ensureTray() {}
void TrayController::updateTooltip() {}

#endif
