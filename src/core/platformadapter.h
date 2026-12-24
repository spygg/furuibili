#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QString>
#include <atomic>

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
    // 硬解看门狗曾判定 MediaCodec 无输出，本进程已禁用 Qt FFmpeg 硬件解码
    Q_PROPERTY(bool hwDecodeDisabled READ hwDecodeDisabled CONSTANT)

    // 系统栏安全区（dp）：状态栏在顶、导航栏在底；横屏侧边导航会给 left/right
    Q_PROPERTY(qreal insetLeft READ insetLeft NOTIFY insetsChanged)
    Q_PROPERTY(qreal insetTop READ insetTop NOTIFY insetsChanged)
    Q_PROPERTY(qreal insetRight READ insetRight NOTIFY insetsChanged)
    Q_PROPERTY(qreal insetBottom READ insetBottom NOTIFY insetsChanged)
    // 挖孔 / 灵动岛安全区（dp）：与系统栏分开报 —— 沉浸式全屏时系统栏变 0，但挖孔还在
    Q_PROPERTY(qreal cutoutLeft READ cutoutLeft NOTIFY insetsChanged)
    Q_PROPERTY(qreal cutoutTop READ cutoutTop NOTIFY insetsChanged)
    Q_PROPERTY(qreal cutoutRight READ cutoutRight NOTIFY insetsChanged)
    Q_PROPERTY(qreal cutoutBottom READ cutoutBottom NOTIFY insetsChanged)
    Q_PROPERTY(bool hasCutout READ hasCutout NOTIFY insetsChanged)
    // 系统状态栏的原始高度（dp），**不参与差额折抵**。用途有二：车机常把状态栏画在
    // 自己那层、WindowInsets 全报 0 时，QML 靠它判断「系统其实有顶部栏但没上报」；
    // 以及系统报了高度却没人让位（差额算法算出 0）时，QML 直接按它补（见 Main.qml
    // 的 carTopFallback）。
    Q_PROPERTY(qreal statusBarTop READ statusBarTop NOTIFY insetsChanged)
    // 是否已经成功读到过一次 WindowInsets。启动瞬间所有值都是 0，不能把「还没读到」
    // 当成「车机没上报」，否则手机/平板启动时会先闪一下 48dp 兜底再回落。
    Q_PROPERTY(bool insetsReady READ insetsReady NOTIFY insetsChanged)
    // 要交给 QML 补的安全区（dp）= 按边取 max(系统栏, 挖孔)，窗口没铺满屏幕时归 0。
    // QML 把 ApplicationWindow 的 topPadding/leftPadding/... **显式赋值**成这里的值：
    // 显式赋值会覆盖 Qt 6.9+ 自己那条 safeAreaMargins 绑定，所以内容只让开一次。
    // 为什么要抢过来：Qt 那条绑定会把软键盘高度也算进 top，导致「一点搜索框整页下移」；
    // 而且它的数值来自 safeAreaMargins，在「状态栏 + 挖孔」机上会把两者相加（实测
    // 141px + 141px）。这里统一用我们自己从 WindowInsets 读到的数，口径唯一。
    Q_PROPERTY(qreal osSafeTop READ osSafeTop NOTIFY insetsChanged)
    Q_PROPERTY(qreal osSafeBottom READ osSafeBottom NOTIFY insetsChanged)
    Q_PROPERTY(qreal osSafeLeft READ osSafeLeft NOTIFY insetsChanged)
    Q_PROPERTY(qreal osSafeRight READ osSafeRight NOTIFY insetsChanged)

public:
    explicit PlatformAdapter(QObject *parent = nullptr);

    bool isMobile() const;
    bool framelessSupported() const;    QString titleBarStyle() const;
    QString osName() const;
    bool isAndroid() const;
    bool carMode() const;
    bool hwDecodeDisabled() const;
    // 设备指纹（型号 / 厂商 / Android 版本 / ABI / 屏幕 dp 尺寸 / 密度 / 物理英寸 / Qt 版本），
    // 一行打进日志。车机现场没有 adb，日志第一行必须能说明「这是什么机器、多大屏」，
    // 否则同一段安全区/布局代码在不同车上表现不同时无从判断。
    QString deviceSummary() const;

    qreal insetLeft() const { return m_insetLeft; }
    qreal insetTop() const { return m_insetTop; }
    qreal insetRight() const { return m_insetRight; }
    qreal insetBottom() const { return m_insetBottom; }
    qreal cutoutLeft() const { return m_cutoutLeft; }
    qreal cutoutTop() const { return m_cutoutTop; }
    qreal cutoutRight() const { return m_cutoutRight; }
    qreal cutoutBottom() const { return m_cutoutBottom; }
    qreal statusBarTop() const { return m_statusBarTop; }
    bool insetsReady() const { return m_insetsReady; }
    qreal osSafeTop() const { return m_osSafeTop; }
    qreal osSafeBottom() const { return m_osSafeBottom; }
    qreal osSafeLeft() const { return m_osSafeLeft; }
    qreal osSafeRight() const { return m_osSafeRight; }
    bool hasCutout() const
    {
        return m_cutoutLeft > 0 || m_cutoutTop > 0 || m_cutoutRight > 0 || m_cutoutBottom > 0;
    }

    // 重新读一次 WindowInsets 并广播。旋转、进出分屏、切全屏（沉浸）、软键盘显隐之后
    // 都要调一次 —— 系统不会主动通知 Qt 这些变化。
    Q_INVOKABLE void refreshInsets(QQuickWindow *window = nullptr);

    // 前台播放时让屏幕保持常亮（Android: FLAG_KEEP_SCREEN_ON；Windows:
    // SetThreadExecutionState）。QML 只表达「播放器在播」，应用切到后台时 C++ 会
    // 自动撤掉常亮，避免后台听歌白耗电。
    Q_INVOKABLE void setKeepScreenOn(bool on);

    // 视频进入全屏时让 Android Activity 真正切横屏，退出全屏按设备形态复位
    // （手机回竖屏、车机/平板恢复跟随系统）。QWindow::contentOrientation 在
    // Android 上只是建议方向，关掉自动旋转的手机上不会生效；桌面端为空实现。
    Q_INVOKABLE void setVideoOrientation(bool landscape);

    // 硬解看门狗：统计 VideoOutput 底层 QVideoSink 收到的视频帧。部分模拟器 /
    // ROM 的 MediaCodec（如逍遥的假 OMX.qcom）对高度非 16 倍数的流解不出帧
    // （不报错、音频正常、画面全黑），QML 轮询 takeVideoFrameCount()，窗口期内
    // 帧数不涨就调 markHwDecodeBroken() 持久化标记并重启应用，下次启动进程级
    // 禁用硬解走软解（QT_FFMPEG_DECODING_HW_DEVICE_TYPES 进程内只读一次）。
    Q_INVOKABLE void startVideoFrameWatch(const QVariant &videoOutput);
    Q_INVOKABLE int takeVideoFrameCount();
    Q_INVOKABLE void markHwDecodeBroken();

    // 返回 false 表示当前窗口系统不支持（Wayland 等），调用方需自行退化处理
    Q_INVOKABLE bool startSystemMove(QQuickWindow *window);
    Q_INVOKABLE bool startSystemResize(QQuickWindow *window, int edges);

    Q_INVOKABLE void minimize(QQuickWindow *window);
    Q_INVOKABLE void toggleMaximize(QQuickWindow *window);
    Q_INVOKABLE void closeWindow(QQuickWindow *window);

signals:
    void insetsChanged();

private:
    // 照 free_music_hunyuan 的差额算法需要的中间量：
    //   surfaceOffset*   android.R.id.content 的实测屏幕原点（dp）—— 部分 ROM 让出
    //                    系统栏的方式是「把内容层整个下移」，却谎报窗口全屏
    //   insetRetries     WindowInsets 尚未就绪时的重试计数（最多 6 次，间隔 220ms）
    //   lastGeom         上一次窗口几何，变化时延迟重查（旋转后 statusBars 有过渡期）
    //   emittedSafe*     上一次广播给 QML 的 osSafe*，用于变化检测
    QString m_osName;
    qreal m_insetLeft = 0;
    qreal m_insetTop = 0;
    qreal m_insetRight = 0;
    qreal m_insetBottom = 0;
    qreal m_cutoutLeft = 0;
    qreal m_cutoutTop = 0;
    qreal m_cutoutRight = 0;
    qreal m_cutoutBottom = 0;
    // JNI 读到的状态栏原始高度（含挖孔并集），差额算法折抵之前的值
    qreal m_statusBarTop = 0;
    // 至少成功读到过一次 WindowInsets（启动瞬间全 0 不算「系统没上报」）
    bool m_insetsReady = false;
    // Qt 已让出的安全区（safeAreaMargins）。IME 可见期间冻结，避免把键盘高度当成
    // 状态栏高度写进 padding（参考 free_music_hunyuan 的 IME 污染结论）。
    qreal m_osSafeTop = 0;
    qreal m_osSafeBottom = 0;
    qreal m_osSafeLeft = 0;
    qreal m_osSafeRight = 0;
    qreal m_surfaceOffsetTop = 0;
    qreal m_surfaceOffsetLeft = 0;
    int m_insetRetries = 0;
    QRect m_lastGeom;
    // QML 请求的常亮状态（视频在播），最终生效值还要与「应用是否在前台」相与
    bool m_keepScreenOn = false;
    int m_appliedKeepScreenOn = -1;
    // 是否曾由视频全屏锁过 Activity 方向（没进过全屏时退出页面不碰方向）
    bool m_videoOrientationLocked = false;
    // 进入全屏那一刻窗口的实际朝向（true=竖向）。退出全屏按它恢复，
    // 而不是按屏幕物理尺寸猜设备类型——车机屏的 EDID 尺寸经常不可信，
    // 原生横屏的车机被误判成手机就会在退出时被强行切竖屏。
    bool m_preFullscreenPortrait = true;
    qreal m_emittedSafeTop = 0;
    qreal m_emittedSafeLeft = 0;
    qreal m_emittedSafeRight = 0;
    qreal m_emittedStatusBarTop = 0;
    bool m_emittedInsetsReady = false;
    QPointer<QQuickWindow> m_safeAreaWindow;
    // 硬解看门狗：VideoOutput 底层 QVideoSink 的帧计数连接
    QMetaObject::Connection m_frameWatchConn;
    std::atomic<int> m_videoFrameCount{0};

    // 照 free_music_hunyuan：量 android.R.id.content 的实测屏幕原点
    void querySurfaceOffset(QQuickWindow *window);

    // 把「播放中 && 前台」落到平台常亮开关上
    void applyKeepScreenOn();
};
