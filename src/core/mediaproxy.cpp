#include "mediaproxy.h"

#include <QHostAddress>
#include <QList>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTcpSocket>
#include <QUrl>

#include <algorithm>
#include <memory>

// 与取流接口使用同一个 UA，否则 CDN 会返回 403
static const char *kUA =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/122.0.0.0 Safari/537.36";

QByteArray MediaProxy::userAgent()
{
    return QByteArray(kUA);
}

MediaProxy::MediaProxy(QObject *parent)
    : QObject(parent)
{
    m_server.setMaxPendingConnections(64);
    if (m_server.listen(QHostAddress::LocalHost, 0))
        m_port = m_server.serverPort();

    connect(&m_server, &QTcpServer::newConnection, this, &MediaProxy::onNewConnection);
}

MediaProxy::~MediaProxy()
{
    m_server.close();
}

QString MediaProxy::localUrl(const QString &remoteUrl)
{
    if (remoteUrl.isEmpty() || m_port == 0)
        return remoteUrl;

    auto it = m_reverse.constFind(remoteUrl);
    if (it != m_reverse.constEnd())
        return QStringLiteral("http://127.0.0.1:%1/m/%2").arg(m_port).arg(it.value());

    const QString token = QString::number(++m_counter);
    m_urls.insert(token, remoteUrl);
    m_reverse.insert(remoteUrl, token);
    pruneTokens();
    return QStringLiteral("http://127.0.0.1:%1/m/%2").arg(m_port).arg(token);
}

// 代理表只增不减：一集视频两次解析就是两条，追一下午剧这张表会一直涨。
// token 是递增数字，把最老的一批丢掉即可；正在播放的视频刚解析过，
// 一定落在最新的一批里，不会把还在播的流地址删掉。
void MediaProxy::pruneTokens()
{
    constexpr int kMaxTokens = 512;
    constexpr int kKeepTokens = 256;
    if (m_urls.size() <= kMaxTokens)
        return;

    QList<qulonglong> tokens;
    tokens.reserve(m_urls.size());
    for (auto it = m_urls.constBegin(); it != m_urls.constEnd(); ++it)
        tokens.append(it.key().toULongLong());
    std::sort(tokens.begin(), tokens.end());

    const int drop = tokens.size() - kKeepTokens;
    for (int i = 0; i < drop; ++i) {
        const QString key = QString::number(tokens.at(i));
        const QString url = m_urls.take(key);
        if (!url.isEmpty())
            m_reverse.remove(url);
    }
}

void MediaProxy::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        connect(socket, &QTcpSocket::readyRead, this, &MediaProxy::onReadyRead);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void MediaProxy::onReadyRead()
{
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket)
        return;

    QByteArray buffer = socket->property("buffer").toByteArray();
    buffer += socket->readAll();

    const int end = buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (buffer.size() > 32768)
            socket->abort();
        else
            socket->setProperty("buffer", buffer);
        return;
    }

    socket->setProperty("buffer", QByteArray());
    handleRequest(socket, buffer.left(end));
}

void MediaProxy::handleRequest(QTcpSocket *socket, const QByteArray &head)
{
    const QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty()) {
        socket->abort();
        return;
    }

    const QList<QByteArray> first = lines.first().trimmed().split(' ');
    if (first.size() < 2) {
        socket->abort();
        return;
    }
    const QByteArray method = first.at(0);
    const QByteArray path = first.at(1);

    QByteArray range;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        if (line.toLower().startsWith("range:"))
            range = line.mid(6).trimmed();
    }

    // 仅支持 /m/<token>
    QByteArray token = path;
    const int query = token.indexOf('?');
    if (query >= 0)
        token = token.left(query);
    token = token.mid(token.lastIndexOf('/') + 1);

    const QString remote = m_urls.value(QString::fromLatin1(token));
    if (remote.isEmpty()) {
        socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        return;
    }

    QNetworkRequest request{QUrl(remote)};
    request.setRawHeader("User-Agent", kUA);
    request.setRawHeader("Referer", "https://www.bilibili.com/");
    request.setRawHeader("Origin", "https://www.bilibili.com");
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Accept-Encoding", "identity");
    if (!range.isEmpty())
        request.setRawHeader("Range", range);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);

    QNetworkReply *reply = (method == "HEAD") ? m_nam.head(request) : m_nam.get(request);
    reply->setProperty("socket", QVariant::fromValue<QObject *>(socket));

    // socket 在断开时会被 deleteLater；reply 的信号以 MediaProxy 为接收者，
    // socket 销毁后连接仍存在，必须用 QPointer 防止悬空指针写入。
    QPointer<QTcpSocket> sock = socket;
    auto headSent = std::make_shared<bool>(false);

    connect(reply, &QNetworkReply::metaDataChanged, this, [reply, sock, headSent] {
        if (!sock || *headSent)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 300 && status < 400)
            return; // 重定向中间态

        QByteArray out;
        if (status == 0) {
            out = "HTTP/1.1 200 OK\r\n";
        } else {
            out = "HTTP/1.1 " + QByteArray::number(status) + ' '
                  + reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toByteArray()
                  + "\r\n";
        }

        const auto copy = [&out, reply](const char *name) {
            const QByteArray value = reply->rawHeader(name);
            if (!value.isEmpty())
                out += QByteArray(name) + ": " + value + "\r\n";
        };
        copy("Content-Type");
        copy("Content-Length");
        copy("Content-Range");
        copy("Accept-Ranges");
        copy("Last-Modified");
        copy("ETag");
        out += "Access-Control-Allow-Origin: *\r\n";
        out += "Connection: close\r\n\r\n";
        sock->write(out);
        sock->flush();
        *headSent = true;
    });

    connect(reply, &QNetworkReply::readyRead, this, [reply, sock] {
        if (!sock)
            return;
        const QByteArray data = reply->readAll();
        if (!data.isEmpty())
            sock->write(data);
    });

    connect(reply, &QNetworkReply::finished, this, [reply, sock, headSent] {
        if (!sock)
            return;
        if (reply->bytesAvailable() > 0)
            sock->write(reply->readAll());

        if (!*headSent) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QString reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
            const QByteArray body = "proxy error";
            QByteArray out = "HTTP/1.1 " + QByteArray::number(status > 0 ? status : 502) + ' '
                             + (reason.isEmpty() ? QByteArray("Bad Gateway") : reason.toUtf8())
                             + "\r\nContent-Type: text/plain\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            sock->write(out);
        }
        sock->flush();
        sock->disconnectFromHost();
        reply->deleteLater();
    });

    connect(socket, &QTcpSocket::disconnected, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
}
