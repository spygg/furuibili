#include "platformadapter.h"

#include <QGuiApplication>
#include <QInputMethod>
#include <QPointer>
#include <QQuickItem>
#include <QScreen>
#include <QQuickWindow>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#include <QtMath>
#include <QVideoSink>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#endif

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
// Android 安全区：直接问 DecorView 的 rootWindowInsets，**不用** QWindow::safeAreaMargins()。
//
// 为什么不信 Qt：实测 6.11 在「状态栏 + 挖孔」机型上把两者相加（141px 状态栏 +
// 141px 挖孔 = 282px），竖屏顶部平白多出一个状态栏高度；横屏旋转后又把同一个值
// 同时塞进 left 和 top，左侧内容被推到屏幕中间。WindowInsets 是窗口坐标、随旋转
// 实时更新，也天然处理分屏（窗口不在屏幕顶端时 top=0）。
//
// 系统栏与挖孔**分开返回**：沉浸式全屏时系统栏归零但挖孔还在，QML 要拿这两组值
// 做不同的事（避状态栏 vs 避灵动岛），取 max 用而不是相加。
struct AndroidInsets {
    qreal l = 0, t = 0, r = 0, b = 0;        // 系统栏（状态栏 / 导航栏）
    qreal cl = 0, ct = 0, cr = 0, cb = 0;    // 挖孔 / 灵动岛
    // 诊断用原始分量：日志里按类型分开打，一眼能看出「这条边是谁报的」。
    // 车机排障全靠日志（现场没有 adb），合并后的 t/b 分不清是状态栏还是导航栏就无从下手。
    qreal sbT = 0, sbB = 0, sbL = 0, sbR = 0;    // Type.statusBars()
    qreal navT = 0, navB = 0, navL = 0, navR = 0; // Type.navigationBars()
    bool valid = false;
    // 每边取「系统栏与挖孔的并集（较大值）」：ai.top 已是该边的合理高度，
    // 差额算法直接拿它钳制上限（照 free_music_hunyuan 的口径）
    qreal top() const { return qMax(t, ct); }
    qreal bottom() const { return qMax(b, cb); }
    qreal left() const { return qMax(l, cl); }
    qreal right() const { return qMax(r, cr); }
};

AndroidInsets queryAndroidInsets(qreal dpr)
{
    AndroidInsets out;
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return out;
    QJniObject window = context.callObjectMethod("getWindow", "()Landroid/view/Window;");
    if (!window.isValid())
        return out;
    QJniObject decor = window.callObjectMethod("getDecorView", "()Landroid/view/View;");
    if (!decor.isValid())
        return out;
    // 窗口刚创建、还没 attach 到窗口管理器时返回 null，调用方稍后重试即可
    QJniObject insets = decor.callObjectMethod("getRootWindowInsets",
                                               "()Landroid/view/WindowInsets;");
    if (!insets.isValid())
        return out;

    QJniEnvironment env;
    jint l = 0, t = 0, r = 0, b = 0, cl = 0, ct = 0, cr = 0, cb = 0;
    // 诊断分量：statusBars / navigationBars 各自原样留一份，日志里分类型打印
    jint sbl = 0, sbt = 0, sbr = 0, sbb = 0, navl = 0, navt = 0, navr = 0, navb = 0;
    const jint sdk = QNativeInterface::QAndroidApplication::sdkVersion();

    // 挖孔先取：SDK<30 的旧接口把挖孔算进 top，要用它把那一截剥掉，保持口径一致
    if (sdk >= 28) {
        QJniObject cutout = insets.callObjectMethod("getDisplayCutout",
                                                    "()Landroid/view/DisplayCutout;");
        if (cutout.isValid()) {
            cl = cutout.callMethod<jint>("getSafeInsetLeft");
            ct = cutout.callMethod<jint>("getSafeInsetTop");
            cr = cutout.callMethod<jint>("getSafeInsetRight");
            cb = cutout.callMethod<jint>("getSafeInsetBottom");
        }
    }

    if (sdk >= 30) {
        // Type.statusBars() = 1：只取纯状态栏高度，不含 displayCutout(128)。
        // 把挖孔并进来会让「避状态栏」的补白过高，顶部一大块空白。
        QJniObject sb = insets.callObjectMethod("getInsets", "(I)Landroid/graphics/Insets;",
                                                jint(1));
        if (sb.isValid()) {
            l = sb.getField<jint>("left");
            t = sb.getField<jint>("top");
            r = sb.getField<jint>("right");
            b = sb.getField<jint>("bottom");
            sbl = l; sbt = t; sbr = r; sbb = b;   // 诊断分量（下面统一除 dpr）
        }
        // Type.navigationBars() = 2：edge-to-edge 下 statusBars().bottom 恒为 0，
        // 而 targetSdk 35 起系统强制 edge-to-edge、Qt 不再让出导航栏高度，
        // 底部不补就会被三键导航条/手势条盖住；横屏手势条在侧边，left/right 一起取。
        QJniObject nav = insets.callObjectMethod("getInsets", "(I)Landroid/graphics/Insets;",
                                                 jint(2));
        if (nav.isValid()) {
            navl = nav.getField<jint>("left");
            navt = nav.getField<jint>("top");
            navr = nav.getField<jint>("right");
            navb = nav.getField<jint>("bottom");
            b = qMax(b, navb);
            l = qMax(l, navl);
            r = qMax(r, navr);
        }
    } else {
        // Android 10 及更早只有这组（已废弃但仍在）的逐边接口
        l = insets.callMethod<jint>("getSystemWindowInsetLeft");
        t = insets.callMethod<jint>("getSystemWindowInsetTop");
        r = insets.callMethod<jint>("getSystemWindowInsetRight");
        b = insets.callMethod<jint>("getSystemWindowInsetBottom");
        // 这组接口把挖孔安全区也算进 top，剥掉才是「纯状态栏高度」
        if (ct > 0 && ct < t)
            t -= ct;
        // 旧接口没有单独的导航栏类型，这组四个值就是系统栏（状态栏 + 导航栏）并集
        sbl = l; sbt = t; sbr = r; sbb = b;
    }
    env.checkAndClearExceptions();

    if (l == 0 && t == 0 && r == 0 && b == 0 && cl == 0 && ct == 0 && cr == 0 && cb == 0)
        return out;

    const qreal d = dpr > 0 ? dpr : 1.0;
    out.l = l / d;
    out.t = t / d;
    out.r = r / d;
    out.b = b / d;
    out.cl = cl / d;
    out.ct = ct / d;
    out.cr = cr / d;
    out.cb = cb / d;
    out.sbT = sbt / d;
    out.sbB = sbb / d;
    out.sbL = sbl / d;
    out.sbR = sbr / d;
    out.navT = navt / d;
    out.navB = navb / d;
    out.navL = navl / d;
    out.navR = navr / d;
    out.valid = true;
    return out;
}
#endif   // Q_OS_ANDROID —— namespace 闭合必须在这行之后（无条件编译），
         // 否则桌面构建剔除 Android 块时连 `} // namespace` 一起被剔除，
         // 匿名 namespace 会吞掉后面所有 PlatformAdapter 成员定义

} // namespace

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

    // 视频播放中切到后台（锁屏 / 通知栏 / 车机回到桌面）时自动撤掉常亮，
    // 回到前台且仍在播时再恢复。QML 只负责上报「播放器在播」。
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState) { applyKeepScreenOn(); });
    }
}

void PlatformAdapter::setKeepScreenOn(bool on)
{
    if (m_keepScreenOn == on)
        return;
    m_keepScreenOn = on;
    applyKeepScreenOn();
}

void PlatformAdapter::setVideoOrientation(bool landscape)
{
    // 没进过全屏就别碰 Activity 方向：普通进出播放页不该触发配置变更与安全区抖动
    if (!landscape && !m_videoOrientationLocked)
        return;
    m_videoOrientationLocked = landscape;
    bool portraitOnExit = m_preFullscreenPortrait;
    if (landscape) {
        // 记录进入全屏那一刻的实际朝向，退出时按它恢复：车机/横持进入 → 退出
        // 保持 UNSPECIFIED 不切竖屏；手机竖持进入 → 退出显式回竖屏，避免横持
        // 或自动旋转下首页停在横屏布局。比按屏幕物理对角线猜「车机/手机」可靠。
        if (const QScreen *screen = QGuiApplication::primaryScreen()) {
            const QRect geom = screen->geometry();
            m_preFullscreenPortrait = geom.height() > geom.width();
        }
        portraitOnExit = m_preFullscreenPortrait;
    }
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;
    // 退出时按进全屏前的实际朝向恢复（portraitOnExit 已在上方计算）：
    // 原生横屏的车机/横持手机退出后保持 UNSPECIFIED 不切竖屏，
    // 手机竖持进入则显式回 PORTRAIT，避免首页停在横屏布局。
    QJniObject::callStaticMethod<void>(
            "cn/furui/bilibili/SystemUi", "setOrientation",
            "(Landroid/content/Context;ZZ)V",
            context.object<jobject>(),
            jboolean(landscape), jboolean(portraitOnExit));
    qInfo("[platform] 视频全屏方向 %s（退出回竖屏=%d）",
          landscape ? "横屏" : "复位", int(portraitOnExit));
    // 旋转动画与配置变更期间 WindowInsets 有过渡期（刚转完可能报 0），
    // 主动重刷两次安全区，防止退出播放页后首页顶部/底部留白错位。
    QQuickWindow *win = qobject_cast<QQuickWindow *>(QGuiApplication::focusWindow());
    if (!win) {
        for (QWindow *w : QGuiApplication::topLevelWindows()) {
            win = qobject_cast<QQuickWindow *>(w);
            if (win)
                break;
        }
    }
    if (win) {
        QPointer<QQuickWindow> guard(win);
        QTimer::singleShot(500, this, [this, guard] {
            if (guard)
                refreshInsets(guard);
        });
        QTimer::singleShot(1200, this, [this, guard] {
            if (guard)
                refreshInsets(guard);
        });
    }
#else
    Q_UNUSED(landscape);
    Q_UNUSED(portraitOnExit);
#endif
}

bool PlatformAdapter::hwDecodeDisabled() const
{
    return QSettings().value(QStringLiteral("playback/hwDecodeDisabled"), false).toBool();
}

void PlatformAdapter::startVideoFrameWatch(const QVariant &videoOutput)
{
    disconnect(m_frameWatchConn);
    m_videoFrameCount = 0;
    QObject *output = videoOutput.value<QObject *>();
    if (!output)
        return;
    // QQuickVideoOutput::videoSink() 是 Q_INVOKABLE，返回 QQuickVideoSink*
    // （QVideoSink 子类）。经元对象调用，避免依赖 QtMultimediaQuick 私有头。
    QVideoSink *sink = nullptr;
    if (!QMetaObject::invokeMethod(output, "videoSink",
                                   Qt::DirectConnection,
                                   Q_RETURN_ARG(QVideoSink *, sink)) || !sink)
        return;
    // 直接连接：帧在 sink 侧产生即计数，与渲染是否落地无关——
    // 要区分的是「解码几乎不产帧」（硬解损坏）与「渲染慢」。
    m_frameWatchConn = connect(sink, &QVideoSink::videoFrameChanged, this,
                               [this](const QVideoFrame &) {
                                   m_videoFrameCount.fetch_add(1, std::memory_order_relaxed);
                               }, Qt::DirectConnection);
}

int PlatformAdapter::takeVideoFrameCount()
{
    return m_videoFrameCount.exchange(0, std::memory_order_relaxed);
}

void PlatformAdapter::markHwDecodeBroken()
{
    QSettings().setValue(QStringLiteral("playback/hwDecodeDisabled"), true);
    qInfo("[platform] 硬解看门狗：MediaCodec 长时间无视频帧，标记禁用并重启应用");
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (context.isValid())
        QJniObject::callStaticMethod<void>(
                "cn/furui/bilibili/SystemUi", "restartApp",
                "(Landroid/content/Context;)V", context.object<jobject>());
#endif
}

void PlatformAdapter::applyKeepScreenOn()
{
    const bool active = QGuiApplication::applicationState() == Qt::ApplicationActive;
    const bool on = m_keepScreenOn && active;
    // 应用前后台切换会频繁触发，先前的组合态已经下发过时不再跨 JNI。
    if (m_appliedKeepScreenOn == int(on))
        return;
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;
    QJniObject::callStaticMethod<void>(
            "cn/furui/bilibili/SystemUi", "setKeepScreenOn",
            "(Landroid/content/Context;Z)V",
            context.object<jobject>(), jboolean(on));
#elif defined(Q_OS_WIN)
    // 桌面端同样保持显示器与系统不休眠；全屏看视频时鼠标键盘可能长时间无输入。
    SetThreadExecutionState(ES_CONTINUOUS
                            | (on ? (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : 0));
#else
    Q_UNUSED(on);
#endif
    m_appliedKeepScreenOn = int(on);
    qInfo("[platform] 屏幕常亮 %s（播放中=%d 前台=%d）",
          on ? "开" : "关", int(m_keepScreenOn), int(active));
}

QString PlatformAdapter::osName() const
{
    return m_osName;
}

// Qt 表面在屏幕上的真实原点（dp）：部分 ROM 让出系统栏的方式是「把整个表面
// 下移/右移」，此时 mFrame 仍报全屏、Qt 的 x/y 恒 0,0，差额算法无从得知已让出。
// 用 content view（android.R.id.content）的 getLocationOnScreen 实测原点，供
// refreshInsets 折抵。全程原生 JNI——QJniObject::callMethod 模板对数组参数在
// houdini 转译层（x86_64 模拟器跑 arm64 包）下会 SIGSEGV，参考实现因此改为
// GetMethodID/CallVoidMethod 直调，这里原样保留。
void PlatformAdapter::querySurfaceOffset(QQuickWindow *window)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    m_surfaceOffsetTop = 0;
    m_surfaceOffsetLeft = 0;
    if (!window)
        return;
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid())
        return;
    QJniEnvironment env;
    if (!env.isValid())
        return;
    // 这些类/方法 ID 进程生命周期内不变：只查一次，后续刷新只做对象调用。
    struct SurfaceOffsetJni {
        jmethodID getWindow = nullptr;
        jmethodID getDecor = nullptr;
        jmethodID findById = nullptr;
        jmethodID loc = nullptr;
        bool tried = false;
        bool ok = false;
    };
    static SurfaceOffsetJni jni;
    if (!jni.tried) {
        jni.tried = true;
        JNIEnv *e = env.jniEnv();
        jclass actClass = e ? e->FindClass("android/app/Activity") : nullptr;
        jclass winClass = actClass ? e->FindClass("android/view/Window") : nullptr;
        jclass viewClass = winClass ? e->FindClass("android/view/View") : nullptr;
        if (actClass && winClass && viewClass) {
            jni.getWindow = e->GetMethodID(actClass, "getWindow", "()Landroid/view/Window;");
            jni.getDecor = e->GetMethodID(winClass, "getDecorView", "()Landroid/view/View;");
            jni.findById = e->GetMethodID(viewClass, "findViewById", "(I)Landroid/view/View;");
            jni.loc = e->GetMethodID(viewClass, "getLocationOnScreen", "([I)V");
        }
        if (e && e->ExceptionCheck())
            e->ExceptionClear();
        if (actClass) e->DeleteLocalRef(actClass);
        if (winClass) e->DeleteLocalRef(winClass);
        if (viewClass) e->DeleteLocalRef(viewClass);
        jni.ok = jni.getWindow && jni.getDecor && jni.findById && jni.loc;
    }
    if (!jni.ok)
        return;
    jmethodID getWindowM = jni.getWindow;
    jmethodID getDecorM = jni.getDecor;
    jmethodID findViewByIdM = jni.findById;
    jmethodID locM = jni.loc;
    jobject windowObj = env->CallObjectMethod(activity.object<jobject>(), getWindowM);
    jobject decorObj = windowObj ? env->CallObjectMethod(windowObj, getDecorM) : nullptr;
    // DecorView 本身恒在全屏原点（frame 报全屏），真正被 ROM 下移的是内容层
    // （android.R.id.content，Qt 的表面挂在其里）——必须量它。
    jobject contentObj = decorObj
            ? env->CallObjectMethod(decorObj, findViewByIdM, 0x01020002)
            : nullptr;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        if (windowObj) env->DeleteLocalRef(windowObj);
        if (decorObj) env->DeleteLocalRef(decorObj);
        if (contentObj) env->DeleteLocalRef(contentObj);
        return;
    }
    if (!windowObj || !decorObj || !contentObj) {
        if (windowObj) env->DeleteLocalRef(windowObj);
        if (decorObj) env->DeleteLocalRef(decorObj);
        if (contentObj) env->DeleteLocalRef(contentObj);
        return;
    }
    jintArray loc = env->NewIntArray(2);
    if (loc) {
        const jint init[2] = { 0, 0 };
        env->SetIntArrayRegion(loc, 0, 2, init);
        env->CallVoidMethod(contentObj, locM, loc);
        if (!env->ExceptionCheck()) {
            jint out[2] = { 0, 0 };
            env->GetIntArrayRegion(loc, 0, 2, out);
            const qreal d = window->devicePixelRatio() > 0
                                  ? window->devicePixelRatio() : 1.0;
            m_surfaceOffsetTop = out[1] / d;
            m_surfaceOffsetLeft = out[0] / d;
        } else {
            env->ExceptionClear();
        }
        env->DeleteLocalRef(loc);
    }
    if (windowObj) env->DeleteLocalRef(windowObj);
    if (decorObj) env->DeleteLocalRef(decorObj);
    if (contentObj) env->DeleteLocalRef(contentObj);
#else
    Q_UNUSED(window);
#endif
}

void PlatformAdapter::refreshInsets(QQuickWindow *window)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // IME 可见性提前取：部分 GSI 机型把软键盘高度算进 safeArea.top（实测 40dp 状态栏
    // 被污染到 96dp），Qt 6.9+ 的 ApplicationWindow 会自动把这个值绑到 contentItem 的
    // topPadding，键盘一弹整页就下移。IME 可见期间必须冻结安全区快照，并让 QML 用
    // osSafeTop 显式覆盖自动绑定。
    const QInputMethod *ime = QGuiApplication::inputMethod();
    const bool imeVisible = ime && ime->isVisible();

    // ---- Android：边距用「JNI 系统栏 − 已让出」补差额，绝不恒为 0 ----
    // 算法照 free_music_hunyuan 原样移植：
    //   · Qt 已让出（窗口比屏幕矮）→ 差额≤0 不补（不产生空白）；
    //   · 窗口铺满整屏（edge-to-edge）→ 差额 = 系统栏高度 → 补齐；
    //   · 只让出一部分 → 补足缺口。
    // 不能用 safeAreaMargins().top() 直接当边距：实测机型上它返回 0、但 JNI 能读到
    // 系统状态栏高度，会让 edge-to-edge 机型的内容贴住状态栏。
    qreal l = 0, t = 0, r = 0, b = 0;
    // ---- 诊断量（只进日志，不进 QML）----
    // 车机现场没有 adb，能拿到手的只有这个日志文件。所以每条边的
    // 「系统报了多少 → 已经让出多少 → 缺口多少 → 最终补多少」必须全部落盘，
    // 否则「顶部少补 32dp」这种事只能靠猜（v1.3.16 就是这么猜错两轮的）。
    AndroidInsets dbgAi;                                  // 原始 insets（状态栏/导航栏/挖孔）
    AndroidInsets ai;                                     // 本次查询复用给末尾的挖孔字段，避免二次 JNI
    qreal dbgSafeTop = 0, dbgSafeBottom = 0, dbgSafeLeft = 0, dbgSafeRight = 0;  // Qt safeArea
    qreal dbgQtTop = 0, dbgQtBottom = 0, dbgQtSide = 0;   // 已让出（窗口/safeArea/表面偏移）
    qreal dbgMissingTop = 0, dbgMissingBottom = 0;        // 差额（负数=已让出比系统报的还多）
    if (window) {
        querySurfaceOffset(window);
        // API 35 起系统对 targetSdk 35 强制 edge-to-edge，窗口从 (0,0) 铺满整屏；
        // API < 35 的平台让出系统栏的方式是「把整个 Qt 表面下移到状态栏下沿」：
        // 窗口 frame 仍报全屏、contentView 的 getLocationOnScreen 也可能报 0,0，
        // 但渲染原点实际在 +statusBarTop 处。此时 ai.top 只是系统已让出的量——
        // 再按差额补就是双重让出。按平台能力区分，不是按 Qt 版本号。
        const bool surfacePreOffset =
                QNativeInterface::QAndroidApplication::sdkVersion() < 35;
        ai = queryAndroidInsets(window->devicePixelRatio());
        dbgAi = ai;
        if (ai.valid) {
            // 原始状态栏高度不受下面的差额折抵影响：车机上报 0 时 QML 用它判断
            // 「系统确实没报顶部栏」，再补兜底留白；能正常上报的机型保持真实值。
            m_statusBarTop = ai.top();
            m_insetsReady = true;
            m_insetRetries = 0;
        } else if (m_insetRetries < 6) {
            // 窗口刚创建、insets 还没就绪：稍后重试（照参考实现）
            ++m_insetRetries;
            QPointer<QQuickWindow> guard(window);
            QTimer::singleShot(220, this, [this, guard] {
                if (guard)
                    refreshInsets(guard);
            });
        }

        const int screenH = window->screen() ? window->screen()->geometry().height() : 0;
        const int screenW = window->screen() ? window->screen()->geometry().width() : 0;
        if (screenH > 0) {
            // Qt 已让出的顶部高度取「窗口让出」与「safeArea 内缩」两者较大值：
            //  1) 窗口比屏幕矮：Qt 把窗口摆到状态栏下沿，差额≤0 不补；
            //  2) Qt 6.9+ 的 ApplicationWindow 把 contentItem 按 safeAreaMargins 内缩，
            //     窗口仍铺满整屏，单看高度差算出 0 就补满 ai.top，与 Qt 的内缩叠加
            //     → 状态栏下方多出一条与状态栏等高的空白（挖孔机实测 80dp = 40+40）。
            //
            // 【v1.3.17 修正】「顶部已让出」只能用**窗口上沿离屏幕顶端的距离**衡量，
            // 不能用 screenH − height。后者把「底部让出的导航条」也算成顶部让出：
            // 车机实测 屏幕 1280x720 / 窗口 1280x660@0,0（底部让出 60 导航条，顶部
            // 状态栏却靠 LAYOUT_FULLSCREEN 盖在应用上）→ screenH − height = 60，
            // 比 statusBars 的 32dp 还大，差额 ≤0 于是顶部一个像素都不补，首页的
            // 搜索框与「推荐 / 排行」整条被车机信息栏压住。窗口 y=0 就说明顶部确实
            // 没让位，必须按 statusBars 补满。
            qreal qtInsetTop = qMax(0.0, static_cast<qreal>(window->y()));
            m_osSafeLeft = ai.left();
            m_osSafeRight = ai.right();
            // 横向「已让出」= 窗口没铺满屏宽（系统把窗口摆在挖孔右侧）
            // 或 Qt 的 contentItem 已按 safeArea 内缩。
            qreal qtInsetSide = screenW > 0
                ? qMax(0.0, static_cast<qreal>(screenW - window->x() - window->width()))
                : 0.0;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            const QMargins safeArea = window->safeAreaMargins();
            const qreal safeTop = static_cast<qreal>(safeArea.top());
            // safeAreaMargins.top() 可能被 IME / 横竖屏过渡污染（PLU110 实测：竖屏
            // 40dp，横屏全屏报 88dp，弹出键盘报 96dp）。QML 的 topPadding 直接绑
            // m_osSafeTop，若照单全收，点全屏→退出全屏→退出播放回到首页后顶部会
            // 永久多出一条空白（88dp vs 系统实际 40dp）。
            // 所以这里按系统实际上报的顶部安全区 ai.top() 钳制：
            //   · ai.top() > 0（竖屏正常态）：最多按系统报的来，多报部分一律截掉；
            //   · ai.top() == 0（横屏/全屏过渡，系统栏还没报回来）：归零，不把
            //     过渡期的脏值留下带进下一帧。
            // 比「超系统值就冻结旧值」更可靠：冻结会把横屏时的 88dp 永远锁在
            // m_osSafeTop 里，回到竖屏后因 topPolluted 一直为真而没法恢复。
            if (!imeVisible && ai.valid) {
                m_osSafeTop = ai.top() > 0.5 ? qMin(safeTop, ai.top()) : 0.0;
                m_osSafeBottom = static_cast<qreal>(safeArea.bottom());
            }
            dbgSafeTop = static_cast<qreal>(safeArea.top());
            dbgSafeBottom = static_cast<qreal>(safeArea.bottom());
            dbgSafeLeft = static_cast<qreal>(safeArea.left());
            dbgSafeRight = static_cast<qreal>(safeArea.right());
            // 注：dbgSafe* 是 Qt 的原始上报值（未被 IME 冻结影响），m_osSafeTop 才是生效值。
            // 键盘弹出时两者会不一样，日志里正好能看出冻结有没有生效。
            qtInsetTop = qMax(qtInsetTop, m_osSafeTop);
            m_osSafeLeft = qMax(m_osSafeLeft, static_cast<qreal>(safeArea.left()));
            m_osSafeRight = qMax(m_osSafeRight, static_cast<qreal>(safeArea.right()));
#endif
            // 横向统一「贴边」语义：JNI DisplayCutout 的 safe inset 就是
            // safeAreaMargins.left/right 的等价物，同样算「已让出」折抵掉。
            // 整块外壳一起让会在旁边留一条死白带（PLU110 实测，用户否掉过）。
            qtInsetSide = qMax(qtInsetSide, m_osSafeLeft);
            qtInsetSide = qMax(qtInsetSide, m_osSafeRight);
            // 表面偏移（content view 实测原点）同样算「已让出」：一类 ROM 把整个
            // Qt 表面下移一个状态栏高度，Qt 自己不知道，差额算法若再补满就是双重让出。
            qtInsetTop = qMax(qtInsetTop, m_surfaceOffsetTop);
            qtInsetSide = qMax(qtInsetSide, m_surfaceOffsetLeft);
            // 旧平台（API < 35）：一类 ROM 会替我们把整个 Qt 表面下移到状态栏下沿，
            // 此时表面上已经让出了 ai.top，再补就是双份空白。
            //
            // 【v1.3.20 修正】折抵必须有实测证据：窗口 y / Qt safeArea / content view
            // 实测原点 三者任一非 0。三者全 0 说明窗口确实从屏幕顶端 (0,0) 铺开 ——
            // 我们自己（FuruiActivity）设了 LAYOUT_FULLSCREEN，系统栏是画在应用上面的
            // 一层浮层。比亚迪 DiLink3.0（SDK 29、窗口 1280x660@0,0、状态栏报 32dp、
            // 表面偏移 0）正是这种：之前无条件折抵 ai.top()，缺口算成 0，顶部一个像素
            // 都不补，车机自绘信息栏直接压住首页顶栏与左侧导航第一颗图标。
            if (surfacePreOffset && qtInsetTop > 1.0)
                qtInsetTop = qMax(qtInsetTop, ai.top());

            const qreal missingTop = ai.top() - qtInsetTop;
            if (missingTop > 1.0)
                t = qMin(missingTop, ai.top());   // 钳制，防挖孔并集偏高补过头
            dbgQtTop = qtInsetTop;
            dbgMissingTop = missingTop;

            const qreal missingLeft = m_osSafeLeft - qtInsetSide;
            if (missingLeft > 1.0)
                l = qMin(missingLeft, m_osSafeLeft);
            const qreal missingRight = m_osSafeRight - qtInsetSide;
            if (missingRight > 1.0)
                r = qMin(missingRight, m_osSafeRight);

            // 底部：targetSdk 35 强制 edge-to-edge 时 Qt 不让出导航栏，底部边距恒 0
            // 会被三键导航条/手势条盖住。差额 = 导航栏高度 − 已让出/已内缩。
            qreal qtInsetBottom = qMax(0.0, static_cast<qreal>(screenH - window->y()
                                                                - window->height()));
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            qtInsetBottom = qMax(qtInsetBottom, m_osSafeBottom);
#endif
            const qreal missingBottom = ai.bottom() - qtInsetBottom;
            if (missingBottom > 1.0)
                b = qMin(missingBottom, ai.bottom());
            dbgQtBottom = qtInsetBottom;
            dbgMissingBottom = missingBottom;
            dbgQtSide = qtInsetSide;
            // 表面被 ROM 下移后 Qt 窗口高度不变，内容的底部那一截溢出到屏幕外——
            // 底部控件被裁就是它。补同等 inset，让外壳收回来。
            if (m_surfaceOffsetTop > 1.0)
                b = qMax(b, m_surfaceOffsetTop);
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        // 安全区异步上报（旋转、系统栏显隐），每个窗口只接一次监听触发重算。
        if (window != m_safeAreaWindow) {
            m_safeAreaWindow = window;
            QPointer<QQuickWindow> guard(window);
            QObject::connect(window, &QWindow::safeAreaMarginsChanged, this,
                             [this, guard] {
                                 if (guard)
                                     refreshInsets(guard);
                             });
        }
#endif
    }

    // ---- 软键盘与安全区去重 ----
    // adjustResize 已经把键盘占掉的高度从窗口里扣掉了，但 Qt 6.9+ 的 safeAreaMargins()
    // 在部分机型上还会把 IME 一并算进 bottom，两边叠加等于「扣两次」：窗口再被压掉
    // 一半，页头和底部标签栏被挤成顶部薄薄一条。键盘可见时底部安全区没有意义，清零。
    if (imeVisible)
        b = 0;

    // ---- 兜底：安全区不可能占掉那么多 ----
    // 真实系统栏最厚也就 60dp 上下，上下加起来超过窗口高度 40% 一定有误（adjustResize
    // 与平台 insets 叠加的离谱值），整组丢弃让内容直接铺满窗口。
    if (window && window->height() > 0 && t + b > window->height() * 0.4) {
        qWarning("[安全区] 上下边距异常（%.0f+%.0f / 窗口高 %d dp），丢弃安全区",
                 t, b, window->height());
        l = t = r = b = 0;
    }
    if (window && window->width() > 0 && l + r > window->width() * 0.4) {
        qWarning("[安全区] 左右边距异常（%.0f+%.0f / 窗口宽 %d dp），丢弃安全区",
                 l, r, window->width());
        l = t = r = b = 0;
    }

    // 窗口几何变化（旋转、分屏、键盘）单独留一行；旋转后系统栏状态有过渡期
    // （刚转过去的一瞬间 statusBars 可能报 0），延迟重查三次拿稳定值。
    // 这一行是「系统到底给了多少位置」的起点，带 sdk 与 contentItem 实测几何：
    // 车机上「窗口 660 高、屏幕 720」到底是底部让了 60 还是顶部让了 60，看 y 就知道。
    if (window && window->geometry() != m_lastGeom) {
        m_lastGeom = window->geometry();
        const QRect scr = window->screen() ? window->screen()->geometry() : QRect();
        const QQuickItem *c = window->contentItem();
        qInfo("[安全区] 窗口: %dx%d@%d,%d 屏幕=%dx%d dpr=%.2f "
              "content=%.0fx%.0f@%.0f,%.0f sdk=%d",
              window->width(), window->height(), window->x(), window->y(),
              scr.width(), scr.height(), window->devicePixelRatio(),
              c ? static_cast<double>(c->width()) : -1.0,
              c ? static_cast<double>(c->height()) : -1.0,
              c ? static_cast<double>(c->x()) : -1.0,
              c ? static_cast<double>(c->y()) : -1.0,
              int(QNativeInterface::QAndroidApplication::sdkVersion()));
        QPointer<QQuickWindow> guard(window);
        QTimer::singleShot(350, this, [this, guard] {
            if (guard)
                refreshInsets(guard);
        });
        QTimer::singleShot(1000, this, [this, guard] {
            if (guard)
                refreshInsets(guard);
        });
        QTimer::singleShot(2500, this, [this, guard] {
            if (guard)
                refreshInsets(guard);
        });
    }

    // 首次或值变化都打一行；横竖屏切换时 l/t/r/b 可能全是 0（Qt 自己内缩了内容区），
    // 但 osSafe*（Qt safeArea 原始值）变了也必须 emit —— QML 的 padding 绑定要跟着刷新。
    static bool s_firstInsetsLog = true;
    const qreal newCutoutLeft = (window && ai.valid) ? ai.cl : m_cutoutLeft;
    const qreal newCutoutTop = (window && ai.valid) ? ai.ct : m_cutoutTop;
    const qreal newCutoutRight = (window && ai.valid) ? ai.cr : m_cutoutRight;
    const qreal newCutoutBottom = (window && ai.valid) ? ai.cb : m_cutoutBottom;
    const bool unchanged =
            qFuzzyCompare(l, m_insetLeft) && qFuzzyCompare(t, m_insetTop)
            && qFuzzyCompare(r, m_insetRight) && qFuzzyCompare(b, m_insetBottom)
            && qFuzzyCompare(newCutoutLeft, m_cutoutLeft)
            && qFuzzyCompare(newCutoutTop, m_cutoutTop)
            && qFuzzyCompare(newCutoutRight, m_cutoutRight)
            && qFuzzyCompare(newCutoutBottom, m_cutoutBottom)
            && qFuzzyCompare(m_osSafeTop, m_emittedSafeTop)
            && qFuzzyCompare(m_osSafeLeft, m_emittedSafeLeft)
            && qFuzzyCompare(m_osSafeRight, m_emittedSafeRight)
            && qFuzzyCompare(m_statusBarTop, m_emittedStatusBarTop)
            && m_insetsReady == m_emittedInsetsReady;
    if (!s_firstInsetsLog && unchanged)
        return;
    s_firstInsetsLog = false;

    // 顶部到底为什么补/不补，直接给结论：日志是车机现场唯一能拿到的证据，
    // 让人（和下一次的我们）不用再反推公式。
    QString topVerdict;
    if (!dbgAi.valid) {
        topVerdict = QStringLiteral("读不到 WindowInsets（窗口还没 attach 或被 ROM 拒绝）");
    } else if (dbgAi.top() <= 0.5) {
        topVerdict = QStringLiteral("系统没报顶部栏（车机自绘栏，交给 QML 兜底）");
    } else if (t > 0.5) {
        // QString::arg 不认 printf 的 %.0f，必须用 %1/%2 占位（否则日志里原样打出
        // 「系统报 %.0f」，车机现场等于没有证据）。
        topVerdict = QStringLiteral("补 %1dp（系统报 %2，已让出 %3）")
                             .arg(t, 0, 'f', 0).arg(dbgAi.top(), 0, 'f', 0)
                             .arg(dbgQtTop, 0, 'f', 0);
    } else {
        topVerdict = QStringLiteral("不补（系统报 %1，已让出 %2 已够）")
                             .arg(dbgAi.top(), 0, 'f', 0).arg(dbgQtTop, 0, 'f', 0);
    }

    // ① 系统按类型上报了什么：状态栏 / 导航栏 / 挖孔分开打，
    //    合并后的一个「32」看不出是哪条边，车机上恰好就是靠这个区分导航条与状态栏。
    qInfo("[安全区] 上报: 状态栏(t=%.1f b=%.1f l=%.1f r=%.1f) 导航栏(t=%.1f b=%.1f l=%.1f r=%.1f) "
          "挖孔(t=%.1f b=%.1f l=%.1f r=%.1f) Qt安全区(t=%.1f b=%.1f l=%.1f r=%.1f) "
          "表面偏移(%.1f,%.1f) ime=%d",
          dbgAi.sbT, dbgAi.sbB, dbgAi.sbL, dbgAi.sbR,
          dbgAi.navT, dbgAi.navB, dbgAi.navL, dbgAi.navR,
          dbgAi.ct, dbgAi.cb, dbgAi.cl, dbgAi.cr,
          dbgSafeTop, dbgSafeBottom, dbgSafeLeft, dbgSafeRight,
          m_surfaceOffsetTop, m_surfaceOffsetLeft, int(imeVisible));
    // ② 差额与结论：缺口为负数 = 「已让出」比系统报的还多，这正是顶部一个像素都不补的特征。
    qInfo("[安全区] 判定: 已让出(顶=%.1f 底=%.1f 侧=%.1f) 缺口(顶=%.1f 底=%.1f) "
          "→ inset(l=%.1f t=%.1f r=%.1f b=%.1f) 顶部=%s",
          dbgQtTop, dbgQtBottom, dbgQtSide, dbgMissingTop, dbgMissingBottom,
          l, t, r, b, qUtf8Printable(topVerdict));

    m_insetLeft = l;
    m_insetTop = t;
    m_insetRight = r;
    m_insetBottom = b;
    // 挖孔单独留一份给 QML（全屏播放条按它让开挖孔）；复用上方已查询到的 ai
    m_cutoutLeft = newCutoutLeft;
    m_cutoutTop = newCutoutTop;
    m_cutoutRight = newCutoutRight;
    m_cutoutBottom = newCutoutBottom;
    m_emittedSafeTop = m_osSafeTop;
    m_emittedSafeLeft = m_osSafeLeft;
    m_emittedSafeRight = m_osSafeRight;
    m_emittedStatusBarTop = m_statusBarTop;
    m_emittedInsetsReady = m_insetsReady;
    emit insetsChanged();
#else
    Q_UNUSED(window);
#endif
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

QString PlatformAdapter::deviceSummary() const
{
    // 一行说清「什么机器、多大屏、什么系统、什么 Qt」。
    // 车机现场拿不到 adb，日志是唯一证据；同一份安全区/布局代码在不同车上表现不同时，
    // 第一件事就是确认屏幕 dp 尺寸、密度与物理英寸（后者决定车机模式）。
    QString model = QStringLiteral("-"), brand = QStringLiteral("-");
    QString manuf = QStringLiteral("-"), androidVer = QStringLiteral("-"), hw = QStringLiteral("-");
    int sdk = -1;
#if defined(Q_OS_ANDROID)
    sdk = QNativeInterface::QAndroidApplication::sdkVersion();
    const auto field = [](const char *cls, const char *name) {
        QJniObject v = QJniObject::getStaticObjectField(cls, name, "Ljava/lang/String;");
        return v.isValid() ? v.toString() : QStringLiteral("-");
    };
    model = field("android/os/Build", "MODEL");
    brand = field("android/os/Build", "BRAND");
    manuf = field("android/os/Build", "MANUFACTURER");
    hw = field("android/os/Build", "HARDWARE");
    androidVer = field("android/os/Build$VERSION", "RELEASE");
#endif
    QString screen = QStringLiteral("-");
    qreal inches = 0;
    if (const QScreen *s = QGuiApplication::primaryScreen()) {
        const QRect g = s->geometry();
        const QSizeF mm = s->physicalSize();
        inches = std::hypot(mm.width(), mm.height()) / 25.4;
        screen = QStringLiteral("%1x%2dp dpr=%3")
                         .arg(g.width()).arg(g.height())
                         .arg(s->devicePixelRatio(), 0, 'f', 2);
    }
    return QStringLiteral("[设备] %1 %2(%3) 硬件=%4 Android=%5(API %6) 架构=%7 Qt=%8 "
                          "屏幕=%9 物理=%10in 车机模式=%11")
            .arg(manuf, model, brand, hw, androidVer)
            .arg(sdk)
            .arg(QSysInfo::currentCpuArchitecture(), QString::fromLatin1(qVersion()), screen)
            .arg(inches, 0, 'f', 1)
            .arg(carMode() ? QStringLiteral("开") : QStringLiteral("关"));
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
    // 只打一次：carMode 是 CONSTANT 属性，QML 与启动流程会各读一次，
    // 每次都打会让日志里出现两条一模一样、却看似不同的判定（排查时容易误读）。
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        qInfo("[platform] 屏幕 %.1f 英寸 → 车机模式 %s", diagonalInches, car ? "开" : "关");
    }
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
