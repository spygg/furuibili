#pragma once

#include <QObject>
#include <QString>

// 音频焦点门（Android）：播放时向系统申请音频焦点，暂停时释放。
//
// 为什么需要它：Qt Multimedia 不处理 Android 的音频焦点，也不监听耳机拔出。
// 结果是——
//   · 蓝牙/有线耳机一断，声音立刻从外放响起来（公共场合社死）；
//   · 别的应用要出声（来电、导航播报、另一个播放器）时两边一起放，声音打架。
// 这里在 Java 侧申请 AUDIOFOCUS_GAIN 并注册 ACTION_AUDIO_BECOMING_NOISY，
// 系统一有动静就回调到 C++，再由 QML 暂停播放。
//
// 桌面与 iOS 上是空壳：setPlaying() 什么都不做，也不会发信号。
class AudioGate : public QObject
{
    Q_OBJECT
    // 蓝牙音频输出设备是否接入（A2DP / BLE 耳机 / 蓝牙音箱）。QML 监听变化后
    // 重建播放流，让声音跟随新设备（Android 不会自动把已建立的输出重路由过去）。
    Q_PROPERTY(bool btAudioOn READ btAudioOn NOTIFY btAudioChanged)

public:
    static AudioGate *instance();
    explicit AudioGate(QObject *parent = nullptr);

    // 播放状态变化时调用。Android 上会申请/释放音频焦点，并（首次）注册耳机断开监听。
    Q_INVOKABLE void setPlaying(bool playing);

    // 应用启动时调用一次：注册蓝牙音频设备监听并同步初始状态。
    Q_INVOKABLE void init();

    bool btAudioOn() const { return m_btAudioOn; }

    // Java 回调落点（内部用，QML 不需要调用）
    void handleFocusLoss(int kind);
    void handleBecomingNoisy();
    void handleBtAudioChanged(bool on);

signals:
    // 需要立刻暂停，reason 是给用户看的提示文案
    void interrupted(const QString &reason);
    // 蓝牙音频输出接入 / 断开，QML 据此重建播放流
    void btAudioChanged();

private:
    // 系统是否已经给了我们焦点：Java 侧也有一份，这里只用于避免重复请求
    bool m_playing = false;
    bool m_btAudioOn = false;
};
