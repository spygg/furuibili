#pragma once

#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QTcpServer>
#include <QTimer>

class QTcpSocket;
class QNetworkReply;

// 本地媒体代理：B 站 CDN 要求 Referer / UA，而 QMediaPlayer 无法自定义请求头，
// 因此在 127.0.0.1 起一个极简 HTTP 代理，把 Range 请求原样转发并补上请求头。
class MediaProxy : public QObject
{
    Q_OBJECT

public:
    explicit MediaProxy(QObject *parent = nullptr);
    ~MediaProxy() override;

    // 返回可交给播放器的本地地址
    Q_INVOKABLE QString localUrl(const QString &remoteUrl);
    Q_INVOKABLE int port() const { return m_port; }

    static QByteArray userAgent();

private:
    void onNewConnection();
    void onReadyRead();
    void handleRequest(QTcpSocket *socket, const QByteArray &head);
    void pruneTokens();

    QTcpServer m_server;
    QNetworkAccessManager m_nam;
    QHash<QString, QString> m_urls;    // token -> 远端地址
    QHash<QString, QString> m_reverse; // 远端地址 -> token
    quint64 m_counter = 0;
    int m_port = 0;
};
