#pragma once

#include <QHash>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class QTimer;

// 本地偏好 + 历史 / 收藏（均为本地数据，不依赖登录）
class AppSettings : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY qualityChanged)
    Q_PROPERTY(QString qualityName READ qualityName NOTIFY qualityChanged)
    Q_PROPERTY(bool danmakuEnabled READ danmakuEnabled WRITE setDanmakuEnabled NOTIFY danmakuEnabledChanged)
    Q_PROPERTY(qreal danmakuOpacity READ danmakuOpacity WRITE setDanmakuOpacity NOTIFY danmakuOpacityChanged)
    Q_PROPERTY(int danmakuFontSize READ danmakuFontSize WRITE setDanmakuFontSize NOTIFY danmakuFontSizeChanged)
    Q_PROPERTY(bool carMode READ carMode WRITE setCarMode NOTIFY carModeChanged)
    // 播放模式：0=顺序播完停 / 1=单集循环 / 2=列表循环（多P播完回到P1），
    // 作用在分P（pages）上；单P视频时单集循环与列表循环等价于重播本集
    Q_PROPERTY(int playMode READ playMode WRITE setPlayMode NOTIFY playModeChanged)
    Q_PROPERTY(bool autoPlay READ autoPlay WRITE setAutoPlay NOTIFY autoPlayChanged)
    // 后台播放：开启后窗口关闭退到托盘、最小化都继续出声；关闭时最小化即暂停、关闭即退出
    Q_PROPERTY(bool backgroundPlay READ backgroundPlay WRITE setBackgroundPlay
                   NOTIFY backgroundPlayChanged)
    // 默认播放速度：新打开视频的初始倍速；单个视频内调整倍速会单独记住，不影响其它视频
    Q_PROPERTY(qreal playbackRate READ playbackRate WRITE setPlaybackRate
                   NOTIFY playbackRateChanged)
    // 启动时自动续播上次未看完的视频 / 合集剧集
    Q_PROPERTY(bool autoResume READ autoResume WRITE setAutoResume NOTIFY autoResumeChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantList favorites READ favorites NOTIFY favoritesChanged)
    Q_PROPERTY(QStringList searchHistory READ searchHistory NOTIFY searchHistoryChanged)

    // 日志落盘（默认关闭：手机/车机写存储代价高，内存里留 500 行足够排障）
    Q_PROPERTY(bool logToFile READ logToFile WRITE setLogToFile NOTIFY logToFileChanged)
    // 开放 API（本机 HTTP/JSON 服务）
    Q_PROPERTY(bool apiEnabled READ apiEnabled WRITE setApiEnabled NOTIFY apiChanged)
    Q_PROPERTY(bool apiLanAccess READ apiLanAccess WRITE setApiLanAccess NOTIFY apiChanged)
    Q_PROPERTY(int apiPort READ apiPort WRITE setApiPort NOTIFY apiChanged)
    Q_PROPERTY(QString apiToken READ apiToken WRITE setApiToken NOTIFY apiChanged)

    // 在线升级：启动时检查一次（只读 GitHub 上的版本清单，不上报任何信息）
    Q_PROPERTY(bool autoCheckUpdate READ autoCheckUpdate WRITE setAutoCheckUpdate
                   NOTIFY updateSettingsChanged)
    // 上次检查完成的时间，界面用来显示「上次检查：…」（失败也记，便于判断能否连上）
    Q_PROPERTY(QString lastCheckAt READ lastCheckAt WRITE setLastCheckAt
                   NOTIFY updateSettingsChanged)

public:
    explicit AppSettings(QObject *parent = nullptr);
    ~AppSettings() override;

    int quality() const { return m_quality; }
    void setQuality(int qn);
    QString qualityName() const;

    bool danmakuEnabled() const { return m_danmakuEnabled; }
    void setDanmakuEnabled(bool on);
    qreal danmakuOpacity() const { return m_danmakuOpacity; }
    void setDanmakuOpacity(qreal value);
    int danmakuFontSize() const { return m_danmakuFontSize; }
    void setDanmakuFontSize(int value);

    bool carMode() const { return m_carMode; }
    void setCarMode(bool on);
    int playMode() const { return m_playMode; }
    void setPlayMode(int mode);
    bool autoPlay() const { return m_autoPlay; }
    void setAutoPlay(bool on);
    bool backgroundPlay() const { return m_backgroundPlay; }
    void setBackgroundPlay(bool on);
    // 默认播放速度：新打开视频的初始倍速，记在本地，重启后继续生效
    qreal playbackRate() const { return m_playbackRate; }
    void setPlaybackRate(qreal rate);
    // 单个视频（bvid + cid）的倍速：与进度分开存，续播时恢复本片倍速，
    // 不会像全局倍速那样把别的视频也一起改掉。
    Q_INVOKABLE void setVideoPlaybackRate(const QString &bvid, qint64 cid, qreal rate);
    Q_INVOKABLE qreal videoPlaybackRate(const QString &bvid, qint64 cid,
                                        qreal fallback = 1.0) const;
    // 启动时续播上次未看完的视频
    bool autoResume() const { return m_autoResume; }
    void setAutoResume(bool on);

    QVariantList history() const { return m_history; }
    QVariantList favorites() const { return m_favorites; }
    QStringList searchHistory() const { return m_searchHistory; }

    Q_INVOKABLE void pushSearchHistory(const QString &keyword);
    Q_INVOKABLE void clearSearchHistory();

    Q_INVOKABLE void addHistory(const QVariantMap &item);
    Q_INVOKABLE void removeHistory(const QString &bvid);
    Q_INVOKABLE void clearHistory();

    // 播放进度（按 bvid + cid 记，多P/合集每集各记各的；列表按最近更新排序）
    Q_INVOKABLE void savePlaybackProgress(const QVariantMap &item);
    Q_INVOKABLE QVariantMap playbackProgress(const QString &bvid, qint64 cid = 0) const;
    Q_INVOKABLE QVariantMap seasonProgress(qint64 seasonId) const;
    Q_INVOKABLE QVariantMap lastPlayback() const;
    Q_INVOKABLE void clearPlaybackProgress(const QString &bvid, qint64 cid = 0);

    Q_INVOKABLE bool isFavorite(const QString &bvid) const;
    Q_INVOKABLE void toggleFavorite(const QVariantMap &item);
    Q_INVOKABLE void copyText(const QString &text) const;

    bool logToFile() const { return m_logToFile; }
    void setLogToFile(bool on);
    bool apiEnabled() const { return m_apiEnabled; }
    void setApiEnabled(bool on);
    bool apiLanAccess() const { return m_apiLanAccess; }
    void setApiLanAccess(bool on);
    int apiPort() const { return m_apiPort; }
    void setApiPort(int port);
    QString apiToken() const { return m_apiToken; }
    void setApiToken(const QString &token);

    bool autoCheckUpdate() const { return m_autoCheckUpdate; }
    void setAutoCheckUpdate(bool on);
    QString lastCheckAt() const { return m_lastCheckAt; }
    void setLastCheckAt(const QString &iso);

signals:
    void qualityChanged();
    void danmakuEnabledChanged();
    void danmakuOpacityChanged();
    void danmakuFontSizeChanged();
    void carModeChanged();
    void playModeChanged();
    void autoPlayChanged();
    void backgroundPlayChanged();
    void playbackRateChanged();
    void autoResumeChanged();
    void playbackProgressChanged();
    void historyChanged();
    void favoritesChanged();
    void searchHistoryChanged();
    void logToFileChanged();
    void apiChanged();
    void updateSettingsChanged();

private:
    void loadJsonList(const QString &key, QVariantList &target);
    void saveJsonList(const QString &key, const QVariantList &list);
    void flushPendingJson();
    void saveVideoRates();
    void syncHistoryProgress(const QString &bvid);

    int m_quality = 64;
    bool m_danmakuEnabled = true;
    qreal m_danmakuOpacity = 0.9;
    int m_danmakuFontSize = 18;
    bool m_carMode = false;
    int m_playMode = 0;
    bool m_autoPlay = true;
    bool m_backgroundPlay = true;
    qreal m_playbackRate = 1.0;
    bool m_autoResume = true;
    QVariantList m_history;
    QVariantList m_playbackProgress;
    QVariantList m_favorites;
    QStringList m_searchHistory;
    bool m_logToFile = false;
    bool m_apiEnabled = false;
    bool m_apiLanAccess = false;
    int m_apiPort = 23330;
    QString m_apiToken;
    bool m_autoCheckUpdate = true;
    QString m_lastCheckAt;
    QHash<QString, qreal> m_videoRates; // "bvid:cid" -> playbackRate
    QHash<QString, QString> m_pendingJson;
    QHash<QString, QVariantList> m_pendingLists; // 防抖窗口内只保存列表副本，落盘前才序列化
    QTimer *m_flushTimer = nullptr;
};
