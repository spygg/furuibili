#include "audiogate.h"

#include "logger.h"

namespace {
// Android AudioManager 的焦点变化常量（避免在 C++ 里引 android 头）。
// 放在平台 #if 之外：handleFocusLoss() 在所有平台上都要能编译。
constexpr int kFocusLoss = -1;
constexpr int kFocusLossTransient = -2;
} // namespace

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>

namespace {

// Java 静态 native 方法回调：必须落回 Qt 主线程再动播放器。
// 注意 AudioGate 是进程内单例，生命周期与 app 一致，这里直接取实例是安全的。
void JNICALL onFocusChange(JNIEnv *, jclass, jint change)
{
    QMetaObject::invokeMethod(
        AudioGate::instance(), [change] { AudioGate::instance()->handleFocusLoss(int(change)); },
        Qt::QueuedConnection);
}

void JNICALL onBecomingNoisy(JNIEnv *, jclass)
{
    QMetaObject::invokeMethod(
        AudioGate::instance(), [] { AudioGate::instance()->handleBecomingNoisy(); },
        Qt::QueuedConnection);
}

void JNICALL onBtAudioChanged(JNIEnv *, jclass, jboolean on)
{
    QMetaObject::invokeMethod(
        AudioGate::instance(), [on] { AudioGate::instance()->handleBtAudioChanged(on); },
        Qt::QueuedConnection);
}

} // namespace
#endif

AudioGate *AudioGate::instance()
{
    static AudioGate gate;
    return &gate;
}

AudioGate::AudioGate(QObject *parent)
    : QObject(parent)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // 注册 JNI 原生方法。必须在 Java 侧第一次调用 native 方法之前完成 —— 本对象在
    // main.cpp 启动时就构造（注册成 QML 上下文属性），早于任何播放，满足条件。
    QJniEnvironment env;
    jclass clazz = env.findClass("cn/furui/bilibili/AudioFocusHelper");
    if (!clazz) {
        env.checkAndClearExceptions();
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[audio] 找不到 AudioFocusHelper，音频焦点不可用"));
        return;
    }
    JNINativeMethod methods[] = {
        {const_cast<char *>("nativeOnFocusChange"), const_cast<char *>("(I)V"),
         reinterpret_cast<void *>(&onFocusChange)},
        {const_cast<char *>("nativeOnBecomingNoisy"), const_cast<char *>("()V"),
         reinterpret_cast<void *>(&onBecomingNoisy)},
        {const_cast<char *>("nativeOnBtAudioChanged"), const_cast<char *>("(Z)V"),
         reinterpret_cast<void *>(&onBtAudioChanged)},
    };
    if (env->RegisterNatives(clazz, methods, 3) != JNI_OK) {
        env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose);
        Logger::write(QStringLiteral("W"), QStringLiteral("[audio] RegisterNatives 失败"));
    }
#endif
}

void AudioGate::setPlaying(bool playing)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (m_playing == playing)
        return;
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;

    if (playing) {
        QJniEnvironment env;
        const jboolean ok = QJniObject::callStaticMethod<jboolean>(
            "cn/furui/bilibili/AudioFocusHelper", "request",
            "(Landroid/content/Context;)Z", context.object());
        if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose)) {
            // JNI 异常时保持未占用，下次播放/恢复会重新申请
            m_playing = false;
            Logger::write(QStringLiteral("W"), QStringLiteral("[audio] 申请音频焦点异常"));
            emit interrupted(tr("无法获得音频焦点，已暂停播放"));
            return;
        }
        if (!ok) {
            // 被系统拒绝时不能把状态记成「已占用」，否则之后永远不再申请焦点；
            // 同时必须通知界面暂停，否则没有焦点也会继续出声，与其他应用叠加。
            m_playing = false;
            Logger::write(QStringLiteral("W"), QStringLiteral("[audio] 申请音频焦点被拒绝"));
            emit interrupted(tr("音频焦点被占用，已暂停播放"));
            return;
        }
        m_playing = true;
        Logger::write(QStringLiteral("I"), QStringLiteral("[audio] 申请音频焦点成功"));
    } else {
        QJniEnvironment env;
        QJniObject::callStaticMethod<void>("cn/furui/bilibili/AudioFocusHelper", "abandon",
                                           "(Landroid/content/Context;)V", context.object());
        env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose);
        m_playing = false;
    }
#else
    m_playing = playing;
    Q_UNUSED(playing);
#endif
}

void AudioGate::handleFocusLoss(int kind)
{
    // -3（CAN_DUCK）不处理：那是「你可以继续放，但建议压低音量」，
    // 我们不做 ducking，直接暂停反而比系统期望的更激进（导航播报一来就停视频）。
    if (kind != kFocusLoss && kind != kFocusLossTransient)
        return;
    m_playing = false;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[audio] 音频焦点丢失（%1），通知界面暂停").arg(kind));
    emit interrupted(kind == kFocusLoss
                         ? tr("其他应用开始播放，已暂停")
                         : tr("音频被其他应用暂时占用，已暂停"));
}

void AudioGate::handleBecomingNoisy()
{
    m_playing = false;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[audio] 耳机断开（ACTION_AUDIO_BECOMING_NOISY），通知界面暂停"));
    emit interrupted(tr("耳机已断开，已暂停播放"));
}

void AudioGate::init()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;
    QJniObject::callStaticMethod<void>("cn/furui/bilibili/AudioFocusHelper", "init",
                                       "(Landroid/content/Context;)V", context.object());
    QJniEnvironment env;
    env.checkAndClearExceptions();
    jboolean on = false;
    if (!env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose)) {
        on = QJniObject::callStaticMethod<jboolean>(
            "cn/furui/bilibili/AudioFocusHelper", "isBluetoothAudioOn", "()Z");
        if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose))
            on = false;
    }
    if (m_btAudioOn != on) {
        m_btAudioOn = on;
        emit btAudioChanged();
    }
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[audio] 启动时蓝牙音频输出 = %1").arg(on ? "是" : "否"));
#endif
}

void AudioGate::handleBtAudioChanged(bool on)
{
    if (m_btAudioOn == on)
        return;
    m_btAudioOn = on;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[audio] 蓝牙音频设备%1").arg(on ? "接入" : "断开"));
    emit btAudioChanged();
}
