#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QString>

class QAction;
class QMenu;
class QSystemTrayIcon;

// 桌面端系统托盘 —— 「后台播放」的落点。
//
// 为什么需要它：哔哩哔哩的音频是视频播放器出的，窗口一关进程就退，声音自然没了。
// 有了托盘，关闭窗口只是把窗口藏起来，进程与播放器继续跑，声音不断；
// 托盘菜单再把「显示主界面 / 播放暂停 / 退出」三个动作给回去。
//
// 只在桌面编译出真实现（Qt Widgets 的 QSystemTrayIcon）。Android / iOS 没有系统
// 托盘，全部退化成 available()=false 的空实现，QML 据此不拦关闭事件。
class TrayController : public QObject
{
    Q_OBJECT
    // 托盘是否真的建起来了（系统没有托盘区时为 false）
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    // 当前播放标题 / 播放状态，QML 推过来，托盘悬浮提示与菜单文案跟着变
    Q_PROPERTY(QString nowPlaying READ nowPlaying NOTIFY nowPlayingChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY nowPlayingChanged)

public:
    static TrayController *instance();

    bool available() const;
    QString nowPlaying() const { return m_title; }
    bool playing() const { return m_playing; }

    // QML 启动时把窗口交进来，托盘在此刻创建
    Q_INVOKABLE void attach(QObject *window);
    Q_INVOKABLE void hideWindow();
    Q_INVOKABLE void showWindow();
    Q_INVOKABLE void quitApp();
    Q_INVOKABLE void setNowPlaying(const QString &title, bool playing);
    // 托盘气泡提示（首次退到托盘时告知怎么退出）；系统不支持气泡时静默忽略
    Q_INVOKABLE void notify(const QString &text);

signals:
    void availableChanged();
    void nowPlayingChanged();
    // 托盘菜单点了「播放 / 暂停」：QML 收到后转给当前视频页执行
    void playPauseRequested();

private:
    explicit TrayController(QObject *parent = nullptr);
    void ensureTray();
    void updateTooltip();

    QPointer<QQuickWindow> m_window;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_showAction = nullptr;
    QAction *m_toggleAction = nullptr;
    QString m_title;
    bool m_playing = false;
};
