#pragma once

#include <QColor>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QtQmlIntegration/qqmlintegration.h>

class QProcess;

// 设计令牌：颜色 / 圆角 / 间距，QML 侧统一 Theme.xxx（C++ 单例，避免 QML 单例作用域问题）
//
// 明暗两套配色都在这里定义，页面只引用令牌，不写死色值：
//   - mode = system / light / dark（持久化到 QSettings "ui/themeMode"）
//   - system 模式下跟随系统外观，系统切换深浅色时 paletteChanged 会立刻发出，
//     所有 Theme.xxx 绑定自动重算，不需要重启
//   - 因此颜色属性全部带 NOTIFY，不能是 CONSTANT（否则换主题时界面不刷新）
//
// 视频画面上的半透明黑/白遮罩不属于主题令牌，它们叠加在画面本身之上，
// 深浅色下表现一致，保持在 QML 里写死。
class Theme : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // 外观模式：system（跟随系统）/ light / dark
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY modeChanged)
    // 当前实际生效的是否深色（mode=system 时由系统决定）
    Q_PROPERTY(bool dark READ isDark NOTIFY paletteChanged)
    Q_PROPERTY(bool systemDark READ systemDark NOTIFY systemDarkChanged)
    // 能不能跟随系统：拿不到系统配色时（少数 Linux 桌面 / 旧 Android）为 false，
    // 设置页据此把「跟随系统」标成不可用
    Q_PROPERTY(bool systemThemeSupported READ systemThemeSupported CONSTANT)

    Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)

    Q_PROPERTY(QColor pink READ pink NOTIFY paletteChanged)
    Q_PROPERTY(QColor pinkDark READ pinkDark NOTIFY paletteChanged)
    Q_PROPERTY(QColor pinkSoft READ pinkSoft NOTIFY paletteChanged)
    Q_PROPERTY(QColor blue READ blue NOTIFY paletteChanged)
    Q_PROPERTY(QColor bg READ bg NOTIFY paletteChanged)
    Q_PROPERTY(QColor card READ card NOTIFY paletteChanged)
    Q_PROPERTY(QColor text READ text NOTIFY paletteChanged)
    Q_PROPERTY(QColor sub READ sub NOTIFY paletteChanged)
    Q_PROPERTY(QColor faint READ faint NOTIFY paletteChanged)
    Q_PROPERTY(QColor line READ line NOTIFY paletteChanged)
    Q_PROPERTY(QColor hover READ hover NOTIFY paletteChanged)
    // 图片未加载时的占位底色（比页面底色更深一档，封面放上去才有对比）
    Q_PROPERTY(QColor placeholder READ placeholder NOTIFY paletteChanged)
    // 危险操作（删除 / 下载失败）：深色下必须换成亮一档的红，否则在深底上看不清
    Q_PROPERTY(QColor danger READ danger NOTIFY paletteChanged)
    Q_PROPERTY(QColor dangerSoft READ dangerSoft NOTIFY paletteChanged)
    // 「我的」页用户卡渐变：浅色是粉→浅蓝，深色要压成两档深色，否则整块发白刺眼
    Q_PROPERTY(QColor heroStart READ heroStart NOTIFY paletteChanged)
    Q_PROPERTY(QColor heroEnd READ heroEnd NOTIFY paletteChanged)

    Q_PROPERTY(int radius READ radius CONSTANT)
    Q_PROPERTY(int radiusSmall READ radiusSmall CONSTANT)
    Q_PROPERTY(int gap READ gap CONSTANT)
    Q_PROPERTY(int margin READ margin CONSTANT)
    Q_PROPERTY(int titleBarHeight READ titleBarHeight CONSTANT)

public:
    explicit Theme(QObject *parent = nullptr);

    // QML_SINGLETON 的实例由引擎在加载 QML 时创建；main.cpp 拿它把主题色
    // 下发给 Android 系统栏（挖孔区域底色跟随应用主题）。
    static Theme *instance() { return s_instance; }

    // 引擎加载 QML 之前设置初始缩放（车机模式）
    static void setInitialScale(qreal scale);
    // 引擎加载 QML 之前强制本次运行的外观模式（--theme 截图 / 排障用），
    // 不写回设置，退出后不改变用户选择
    static void setInitialMode(const QString &mode);

    QString mode() const { return m_mode; }
    void setMode(const QString &mode);
    // 在浅色/深色之间直接对调（跟随系统时按当前实际外观取反），给快捷开关用
    Q_INVOKABLE void toggleDark();

    bool isDark() const;
    bool systemDark() const { return m_systemDark; }
    bool systemThemeSupported() const;

    qreal uiScale() const { return m_scale; }
    void setUiScale(qreal scale);

    // QML 绑定会高频读取颜色，静态缓存 QColor，避免每次解析字符串
    QColor pink() const { static const QColor c(QStringLiteral("#FB7299")); return c; }
    QColor pinkDark() const
    {
        static const QColor l(QStringLiteral("#E45C82")), d(QStringLiteral("#FF9CB6"));
        return isDark() ? d : l;
    }
    QColor pinkSoft() const
    {
        static const QColor l(QStringLiteral("#FFF1F5")), d(QStringLiteral("#3A2530"));
        return isDark() ? d : l;
    }
    QColor blue() const
    {
        static const QColor l(QStringLiteral("#00AEEC")), d(QStringLiteral("#3DC8F0"));
        return isDark() ? d : l;
    }
    QColor bg() const
    {
        static const QColor l(QStringLiteral("#F4F5F7")), d(QStringLiteral("#101116"));
        return isDark() ? d : l;
    }
    QColor card() const
    {
        static const QColor l(QStringLiteral("#FFFFFF")), d(QStringLiteral("#191B21"));
        return isDark() ? d : l;
    }
    QColor text() const
    {
        static const QColor l(QStringLiteral("#18191C")), d(QStringLiteral("#E9EBEF"));
        return isDark() ? d : l;
    }
    QColor sub() const
    {
        static const QColor l(QStringLiteral("#9499A0")), d(QStringLiteral("#949AA5"));
        return isDark() ? d : l;
    }
    QColor faint() const
    {
        static const QColor l(QStringLiteral("#C9CCD0")), d(QStringLiteral("#646A75"));
        return isDark() ? d : l;
    }
    QColor line() const
    {
        static const QColor l(QStringLiteral("#EDEFF2")), d(QStringLiteral("#2A2D35"));
        return isDark() ? d : l;
    }
    QColor hover() const
    {
        static const QColor l(QStringLiteral("#F1F2F5")), d(QStringLiteral("#23262E"));
        return isDark() ? d : l;
    }
    QColor placeholder() const
    {
        static const QColor l(QStringLiteral("#0E0E12")), d(QStringLiteral("#0B0B10"));
        return isDark() ? d : l;
    }
    QColor danger() const
    {
        static const QColor l(QStringLiteral("#D9534F")), d(QStringLiteral("#F87171"));
        return isDark() ? d : l;
    }
    QColor dangerSoft() const
    {
        static const QColor l(QStringLiteral("#FDECEC")), d(QStringLiteral("#3B2427"));
        return isDark() ? d : l;
    }
    QColor heroStart() const
    {
        static const QColor l(QStringLiteral("#FFE3EC")), d(QStringLiteral("#2C2029"));
        return isDark() ? d : l;
    }
    QColor heroEnd() const
    {
        static const QColor l(QStringLiteral("#E8F6FF")), d(QStringLiteral("#15222B"));
        return isDark() ? d : l;
    }

    int radius() const { return 12; }
    int radiusSmall() const { return 8; }
    int gap() const { return 12; }
    int margin() const { return 16; }
    int titleBarHeight() const { return 40; }

    Q_INVOKABLE int px(int value) const;

signals:
    void modeChanged();
    void paletteChanged();
    void systemDarkChanged();
    void uiScaleChanged();

private:
    void refreshSystemDark();
    void probeSystemDarkAsync();
    void applySystemDark(bool dark);
    void updateWatch();
    static bool detectSystemDark();
    // 系统原生控件（默认右键菜单、输入框选区）也跟主题走
    void applyPalette() const;

    QString m_mode = QStringLiteral("system");
    bool m_systemDark = false;
    qreal m_scale = 1.0;
    // 拿不到 colorScheme 的平台上（部分 Linux 桌面）定期复核系统外观
    QTimer m_watch;
    QProcess *m_probe = nullptr;

    static Theme *s_instance;
};
