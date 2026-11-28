#pragma once

#include <QColor>
#include <QObject>
#include <QtQmlIntegration/qqmlintegration.h>

// 设计令牌：颜色 / 圆角 / 间距，QML 侧统一 Theme.xxx（C++ 单例，避免 QML 单例作用域问题）
class Theme : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)

    Q_PROPERTY(QColor pink READ pink CONSTANT)
    Q_PROPERTY(QColor pinkDark READ pinkDark CONSTANT)
    Q_PROPERTY(QColor pinkSoft READ pinkSoft CONSTANT)
    Q_PROPERTY(QColor blue READ blue CONSTANT)
    Q_PROPERTY(QColor bg READ bg CONSTANT)
    Q_PROPERTY(QColor card READ card CONSTANT)
    Q_PROPERTY(QColor text READ text CONSTANT)
    Q_PROPERTY(QColor sub READ sub CONSTANT)
    Q_PROPERTY(QColor faint READ faint CONSTANT)
    Q_PROPERTY(QColor line READ line CONSTANT)
    Q_PROPERTY(QColor hover READ hover CONSTANT)
    Q_PROPERTY(QColor dark READ dark CONSTANT)

    Q_PROPERTY(int radius READ radius CONSTANT)
    Q_PROPERTY(int radiusSmall READ radiusSmall CONSTANT)
    Q_PROPERTY(int gap READ gap CONSTANT)
    Q_PROPERTY(int margin READ margin CONSTANT)
    Q_PROPERTY(int titleBarHeight READ titleBarHeight CONSTANT)

public:
    explicit Theme(QObject *parent = nullptr);

    // 引擎加载 QML 之前设置初始缩放（车机模式）
    static void setInitialScale(qreal scale);

    qreal uiScale() const { return m_scale; }
    void setUiScale(qreal scale);

    QColor pink() const { return QColor(QStringLiteral("#FB7299")); }
    QColor pinkDark() const { return QColor(QStringLiteral("#E45C82")); }
    QColor pinkSoft() const { return QColor(QStringLiteral("#FFF1F5")); }
    QColor blue() const { return QColor(QStringLiteral("#00AEEC")); }
    QColor bg() const { return QColor(QStringLiteral("#F4F5F7")); }
    QColor card() const { return QColor(QStringLiteral("#FFFFFF")); }
    QColor text() const { return QColor(QStringLiteral("#18191C")); }
    QColor sub() const { return QColor(QStringLiteral("#9499A0")); }
    QColor faint() const { return QColor(QStringLiteral("#C9CCD0")); }
    QColor line() const { return QColor(QStringLiteral("#EDEFF2")); }
    QColor hover() const { return QColor(QStringLiteral("#F1F2F5")); }
    QColor dark() const { return QColor(QStringLiteral("#0E0E12")); }

    int radius() const { return 12; }
    int radiusSmall() const { return 8; }
    int gap() const { return 12; }
    int margin() const { return 16; }
    int titleBarHeight() const { return 40; }

    Q_INVOKABLE int px(int value) const;

signals:
    void uiScaleChanged();

private:
    qreal m_scale = 1.0;
};
