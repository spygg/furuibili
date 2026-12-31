#pragma once
// DLNA 投屏：SSDP 发现 MediaRenderer + SOAP 控制（AVTransport / RenderingControl）。
//
// 为什么自己做而不引第三方库：
//   · 只需要 M-SEARCH + 两个 SOAP 服务，几百行 Qt 原生网络就够，引 QUPnP/QtAV
//     这类库反而会把跨平台构建（尤其 Android NDK）搞复杂；
//   · 投屏的是「视频地址」不是屏幕镜像（后者要 Miracast/AirPlay，属平台能力）；
//   · B 站 CDN 有 Referer 防盗链，电视直连会被拒，所以推给电视的地址必须是
//     MediaProxy 的局域网地址（见 MediaProxy::lanUrl），不是 B 站原始 URL。
#include <QObject>
#include <QString>
#include <QVariantList>

#include <QNetworkAccessManager>
#include <QSet>
#include <QUdpSocket>
#include <QUrl>

class QNetworkReply;
class QTimer;

class CastManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY connectedChanged)
    Q_PROPERTY(QString playbackState READ playbackState NOTIFY playbackStateChanged)
    Q_PROPERTY(int volume READ volume NOTIFY volumeChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)

public:
    static CastManager *instance();

    bool scanning() const { return m_scanning; }
    QVariantList devices() const { return m_devices; }
    bool connected() const { return m_connected; }
    QString deviceName() const { return m_deviceName; }
    QString playbackState() const { return m_playbackState; }
    int volume() const { return m_volume; }
    QString statusText() const { return m_status; }

#ifdef Q_OS_ANDROID
    // 由 Java 侧在 Activity 生命周期里调用（或者 C++ 扫描时主动调）
    static void acquireAndroidMulticastLock();
    static void releaseAndroidMulticastLock();
#endif

    Q_INVOKABLE void startScan();
    Q_INVOKABLE void stopScan();
    Q_INVOKABLE void connectToDevice(int index);
    Q_INVOKABLE void disconnectDevice();
    // url 必须是局域网可访问的（由 BiliClient 投屏专用接口给出）
    Q_INVOKABLE bool cast(const QString &url, const QString &title);
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void seek(int seconds);
    Q_INVOKABLE void setVolume(int value);
    Q_INVOKABLE void refreshState();

signals:
    void scanningChanged();
    void devicesChanged();
    void connectedChanged();
    void playbackStateChanged();
    void volumeChanged();
    void statusChanged();
    void errorOccurred(const QString &message);

private slots:
    void onScanTimeout();
    void onReadyRead();
    void onDescriptionFinished(QNetworkReply *reply);
    void onSoapFinished(QNetworkReply *reply);
    void onStateTimer();

private:
    explicit CastManager(QObject *parent = nullptr);
    struct Device {
        QString uuid;
        QString name;
        QString model;
        QString location;
        QString avControlUrl;   // AVTransport controlURL（可能已拼成绝对地址）
        QString rcControlUrl;   // RenderingControl controlURL
        QString host;
    };

    void sendM_search();
    void fetchDescription(const QString &location);
    QNetworkReply *soap(const QString &serviceType, const QString &action,
                        const QString &body,
                        const QString &instanceId = QStringLiteral("0"));
    void emitStatus(const QString &text);
    void setConnected(bool on, const QString &name = QString());
    QUrl resolveUrl(const QString &base, const QString &ref) const;

    QUdpSocket m_socket;
    QNetworkAccessManager m_nam;
    QTimer *m_scanTimer = nullptr;
    QTimer *m_stateTimer = nullptr;
    QVariantList m_devices;
    QList<Device> m_rawDevices;
    QSet<QString> m_seenLocations;
    QStringList m_pending;      // 还没拿到描述的 LOCATION，用于收齐后统一发信号
    Device m_current;
    bool m_scanning = false;
    quint64 m_scanGen = 0;
    bool m_connected = false;
    QString m_deviceName;
    QString m_playbackState;
    QString m_status;
    int m_volume = -1;
};
