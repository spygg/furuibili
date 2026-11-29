#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QString>

// 平台适配层：把「窗口是不是无边框」「标题栏该画成哪一家的样子」「拖动/缩放/最小化
// 走哪个系统 API」这些平台差异收在一处，QML 只调这里的方法，不出现 #ifdef。
//
// 桌面（Windows / Linux / macOS）：去系统边框，标题栏与八向缩放热区由 QML 自绘，
//   拖动优先交给窗口系统（startSystemMove），Wayland 等不支持时由 QML 退化成手算坐标。
// 移动端（Android / iOS）：保留系统窗口，状态栏与安全区由 Qt 的 SafeArea 处理。
class PlatformAdapter : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_NAMED_ELEMENT(Platform)
    QML_SINGLETON

    Q_PROPERTY(bool isMobile READ isMobile CONSTANT)
    Q_PROPERTY(bool framelessSupported READ framelessSupported CONSTANT)
    Q_PROPERTY(QString titleBarStyle READ titleBarStyle CONSTANT)
    Q_PROPERTY(QString osName READ osName CONSTANT)
    Q_PROPERTY(bool isAndroid READ isAndroid CONSTANT)
    // 车机/中控大屏自动判定：物理屏 >= 7 英寸且横屏，设置页不再提供手动开关
    Q_PROPERTY(bool carMode READ carMode CONSTANT)

public:
    explicit PlatformAdapter(QObject *parent = nullptr);

    bool isMobile() const;
    bool framelessSupported() const;
    QString titleBarStyle() const;
    QString osName() const;
    bool isAndroid() const;
    bool carMode() const;

    // 返回 false 表示当前窗口系统不支持（Wayland 等），调用方需自行退化处理
    Q_INVOKABLE bool startSystemMove(QQuickWindow *window);
    Q_INVOKABLE bool startSystemResize(QQuickWindow *window, int edges);

    Q_INVOKABLE void minimize(QQuickWindow *window);
    Q_INVOKABLE void toggleMaximize(QQuickWindow *window);
    Q_INVOKABLE void closeWindow(QQuickWindow *window);

private:
    QString m_osName;
};
