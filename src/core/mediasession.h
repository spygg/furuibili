#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

// 系统 MediaSession 桥（Android）：把播放状态推给 Java 前台服务，系统据此在
// 顶部挖孔区渲染「灵动岛」媒体胶囊。桌面/iOS 上是空壳。
//
// 用法：QML 每帧/状态变化时调 update()；停止播放时调 hide()。
// Java 侧（通知按钮/耳机/车机）发来的命令经 command() 信号转给 QML 执行。
class MediaSession : public QObject
{
    Q_OBJECT
    // 桌面/iOS 上只是空壳：QML 据此跳过每秒一次的进度推送定时器
    Q_PROPERTY(bool supported READ supported CONSTANT)

public:
    enum Command {
        CmdPlay = 1, CmdPause = 2, CmdNext = 3, CmdPrev = 4,
        CmdSeek = 5, CmdStop = 6, CmdDuck = 7, CmdUnduck = 8
    };
    Q_ENUM(Command)

    static MediaSession *instance();
    explicit MediaSession(QObject *parent = nullptr);
    ~MediaSession() override;

    bool supported() const { return m_supported; }

    // 推状态给系统：标题/副标题/封面 URL/总时长/进度/是否在播/bvid。
    // 封面是网络 URL 时会异步下载到本地缓存，下载完再补推一次元数据。
    Q_INVOKABLE void update(const QString &title, const QString &subtitle,
                            const QString &coverUrl, double durationMs,
                            double positionMs, bool playing, const QString &bvid,
                            double playbackRate = 1.0);

    // 停止播放：收起通知、退出前台服务
    Q_INVOKABLE void hide();

    // Java 回调落点（内部用，QML 不需要调用）
    void handleCommand(int action, qint64 position);

signals:
    // 系统/通知/耳机发来的命令，QML 侧据此控制播放器
    void command(int action, qint64 position);

private:
    void pushMetadata();
    void pushPlayback();
    void ensureService();
    void syncCover(const QString &url);
    void onCoverFinished(QNetworkReply *reply);

    QString m_title;
    QString m_subtitle;
    QString m_coverRemote;
    QString m_coverLocal;
    qint64 m_coverRetryAfter = 0;
    QString m_bvid;
    qint64 m_duration = 0;
    qint64 m_position = 0;
    double m_playbackRate = 1.0;
    bool m_playing = false;
    bool m_serviceStarted = false;
    bool m_permissionRequested = false;
    bool m_supported = false;
    bool m_metadataPushed = false;
    bool m_playbackPushed = false;
    QNetworkAccessManager *m_net = nullptr;
    QPointer<QNetworkReply> m_coverReply;
};
