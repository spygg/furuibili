#pragma once

#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QTcpServer>
#include <QTimer>
#include <QStringList>

#include <memory>

class QTcpSocket;
class QNetworkReply;
struct MediaProxySession;

// 本地媒体代理：B 站 CDN 要求 Referer / UA，而 QMediaPlayer 无法自定义请求头，
// 因此在 127.0.0.1 起一个 HTTP 代理，把 Range 请求转发并补上请求头。
// 上游连接被 CDN 掐断 / 超时 / 返回 403、5xx 时，代理在不重发响应头、不断开客户端
// 连接的前提下自动切换 backupUrl 或按已发送字节位置发起 Range 续传。
class MediaProxy : public QObject
{
    Q_OBJECT

public:
    explicit MediaProxy(QObject *parent = nullptr);
    ~MediaProxy() override;

    // 返回可交给播放器的本地地址；backups 为 CDN 备用直链（自动剔除与主链重复项）
    Q_INVOKABLE QString localUrl(const QString &remoteUrl,
                                 const QStringList &backups = QStringList());
    Q_INVOKABLE int port() const { return m_port; }

    // 投屏用：把监听地址扩到 0.0.0.0，并给出电视能访问的局域网地址。
    // token 是随机 UUID（不是递增数字），避免局域网里被人顺手猜到。
    Q_INVOKABLE bool enableLanMode();
    Q_INVOKABLE void disableLanMode();
    Q_INVOKABLE QString lanUrl(const QString &remoteUrl,
                               const QStringList &backups = QStringList());
    Q_INVOKABLE QString lanAddress() const;
    static QString localIpAddress();

    static QByteArray userAgent();

    // 测试用：缩短上游响应头超时与数据静默超时
    void setTimeoutsForTest(int headerMs, int stallMs);

private:
    void onNewConnection();
    void onReadyRead();
    void handleRequest(QTcpSocket *socket, const QByteArray &head);
    void pruneTokens();

    QString tokenForUrl(const QString &remoteUrl, const QStringList &backups);
    void startProxyAttempt(const std::shared_ptr<MediaProxySession> &s);
    void pumpProxySession(const std::shared_ptr<MediaProxySession> &s, bool respectBackpressure);
    void onProxyAttemptFailed(const std::shared_ptr<MediaProxySession> &s, int myAttempt,
                              const QString &reason);
    void cleanupProxySession(const std::shared_ptr<MediaProxySession> &s, bool gracefulClose);

    QTcpServer m_server;
    QNetworkAccessManager m_nam;
    QHash<QString, QString> m_urls;    // token -> 主远端地址
    QHash<QString, QStringList> m_backups; // token -> 备用 CDN 地址列表
    QHash<QString, QString> m_reverse; // 远端地址 -> token
    QHash<QString, int> m_activeTokens; // token -> 活跃会话数（prune 时保护）
    QStringList m_tokenOrder;          // LRU 顺序，prune 用（token 已不是数字）
    quint64 m_counter = 0;
    int m_port = 0;
    int m_activeSessions = 0;
    bool m_lanMode = false;
    int m_lanClients = 0;
    QTimer m_lanIdleTimer;
    int m_headerTimeoutMs = 15000;     // 等待上游响应头 / 首字节超时
    int m_stallTimeoutMs = 12000;      // 响应体传输中静默超时（背压暂停期间不计）
};
