#include "mediaproxy.h"

#include <QDebug>
#include <QHostAddress>
#include <QList>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUuid>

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

QString MediaProxy::localIpAddress()
{
    const auto ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : ifaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp)
            || !(iface.flags() & QNetworkInterface::IsRunning)
            || (iface.flags() & QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            // 169.254 是没拿到 DHCP 时的链路本地地址，电视够不到
            if (addr.isLoopback() || addr.toString().startsWith(QStringLiteral("169.254.")))
                continue;
            return addr.toString();
        }
    }
    return QString();
}

bool MediaProxy::enableLanMode()
{
    if (m_lanMode && m_server.serverAddress() == QHostAddress::AnyIPv4)
        return true;
    const int port = m_port;
    m_server.close();
    if (!m_server.listen(QHostAddress::AnyIPv4, port)) {
        // 扩失败就退回本地，别把已有播放能力一起弄丢
        m_server.listen(QHostAddress::LocalHost, port);
        qWarning("[cast] 代理未能监听局域网，投屏地址不可用");
        return false;
    }
    m_port = m_server.serverPort();
    m_lanMode = true;
    qInfo("[cast] 媒体代理已开放局域网 %s:%d", qUtf8Printable(localIpAddress()), m_port);
    return true;
}

QString MediaProxy::lanAddress() const
{
    return localIpAddress();
}

QString MediaProxy::lanUrl(const QString &remoteUrl)
{
    if (remoteUrl.isEmpty() || m_port == 0)
        return remoteUrl;
    const QString ip = localIpAddress();
    if (ip.isEmpty())
        return QString();
    if (!enableLanMode())
        return QString();

    auto it = m_reverse.constFind(remoteUrl);
    if (it != m_reverse.constEnd())
        return QStringLiteral("http://%1:%2/m/%3").arg(ip).arg(m_port).arg(it.value());

    // 投屏专用 token 用 UUID：局域网里随便扫端口就能拿到递增数字，
    // 那样等于把本机的代理开放给了整段 Wi-Fi。
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_urls.insert(token, remoteUrl);
    m_reverse.insert(remoteUrl, token);
    m_tokenOrder.append(token);
    pruneTokens();
    return QStringLiteral("http://%1:%2/m/%3").arg(ip).arg(m_port).arg(token);
}

QString MediaProxy::localUrl(const QString &remoteUrl)
{
    if (remoteUrl.isEmpty() || m_port == 0)
        return remoteUrl;

    auto it = m_reverse.constFind(remoteUrl);
    if (it != m_reverse.constEnd())
        return QStringLiteral("http://127.0.0.1:%1/m/%2").arg(m_port).arg(it.value());

    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_urls.insert(token, remoteUrl);
    m_reverse.insert(remoteUrl, token);
    m_tokenOrder.append(token);
    pruneTokens();
    return QStringLiteral("http://127.0.0.1:%1/m/%2").arg(m_port).arg(token);
}

// 代理表只增不减：一集视频两次解析就是两条，追一下午剧这张表会一直涨。
// 按插入顺序丢最老的一批；正在播放的视频刚解析过，一定落在最新的一批里。
void MediaProxy::pruneTokens()
{
    constexpr int kMaxTokens = 512;
    constexpr int kKeepTokens = 256;
    if (m_urls.size() <= kMaxTokens)
        return;

    const int drop = m_tokenOrder.size() - kKeepTokens;
    for (int i = 0; i < drop; ++i) {
        const QString key = m_tokenOrder.takeFirst();
        const QString url = m_urls.take(key);
        if (!url.isEmpty())
            m_reverse.remove(url);
    }
}

void MediaProxy::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        // 播放流是连续大块数据，给足发送缓冲，减少小块 write 带来的系统调用次数
        socket->setSocketOption(QAbstractSocket::SendBufferSizeSocketOption, 256 * 1024);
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
    // 禁止 QNAM 复用 Keep-Alive 连接：CDN 静默掐断后旧连接可能仍在 QNAM 连接池里，
    // 重载时复用它会反复拿到坏 socket，表现为「重连了还是卡住」。
    request.setRawHeader("Connection", "close");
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

    // 上游 inactivity 超时：CDN 半死连接（既不返回数据也不报错）会让 reply
    // 永远挂着，下游 socket 跟着一直开着，FFmpeg 阻塞读、画面冻结且不会自愈。
    // 15 秒没有任何数据就主动 abort，让播放器尽快走连接重建。
    QPointer<QNetworkReply> qreply = reply;
    QPointer<QTimer> qstallTimer = new QTimer(this);
    qstallTimer->setSingleShot(true);
    qstallTimer->setInterval(15000);
    connect(qstallTimer, &QTimer::timeout, this, [qreply, sock] {
        qWarning("[proxy] 上游 15s 无数据，中断连接以便重建 %s",
                 qreply ? qUtf8Printable(qreply->url().host()) : "");
        if (qreply && qreply->isRunning())
            qreply->abort();
    });
    auto kickStallTimer = [qstallTimer] {
        if (qstallTimer)
            qstallTimer->start();
    };
    kickStallTimer();

    // 固定 64KB 缓冲转发：readAll() 每个 readyRead 都会分配一个堆 QByteArray，
    // 高码率流整场播放会产生数千次小分配；同时及时 flush，避免数据全堆在
    // QTcpSocket 写缓冲里让内存随播放时长持续上涨。
    // 背压：下游写缓冲超过 2MB 时暂停读取上游（内核接收窗口反向压住 CDN），
    // 等 bytesWritten 排空后恢复。绝不 abort() 或关闭下游——RST 会让 FFmpeg
    // 陷入 -5 I/O error 循环，关下游再重连则形成「刷屏断流 + 卡死」死循环。
    auto buffer = std::make_shared<QByteArray>(65536, Qt::Uninitialized);
    auto readyConn = std::make_shared<QMetaObject::Connection>();
    auto paused = std::make_shared<bool>(false);
    auto pump = [qreply, sock, buffer, kickStallTimer, readyConn, paused]
                (bool respectBackpressure = true) {
        if (!sock || !qreply)
            return;
        while (qreply->bytesAvailable() > 0) {
            const qint64 n = qreply->read(buffer->data(), buffer->size());
            if (n <= 0)
                break;
            kickStallTimer();
            if (sock->write(buffer->constData(), n) < n
                || sock->bytesToWrite() > 256 * 1024)
                sock->flush();
            if (respectBackpressure && sock->bytesToWrite() > 2 * 1024 * 1024) {
                *paused = true;
                QObject::disconnect(*readyConn);
                break;
            }
        }
    };

    *readyConn = connect(reply, &QNetworkReply::readyRead, this, [pump] { pump(); });
    connect(reply, &QNetworkReply::metaDataChanged, this, kickStallTimer);
    connect(socket, &QTcpSocket::bytesWritten, this,
            [this, pump, sock, readyConn, paused, qstallTimer, qreply] {
        if (!*paused || !sock || !qreply)
            return;
        if (sock->bytesToWrite() < 512 * 1024) {
            *paused = false;
            *readyConn = connect(qreply, &QNetworkReply::readyRead, this, [pump] { pump(); });
            if (qstallTimer)
                qstallTimer->start();
            pump();
        }
    });

    connect(reply, &QNetworkReply::finished, this,
            [reply, sock, headSent, pump, readyConn, paused, qstallTimer] {
        if (!sock)
            return;
        *paused = false;
        QObject::disconnect(*readyConn);
        if (qstallTimer)
            qstallTimer->stop();
        if (reply->error() != QNetworkReply::NoError)
            qWarning("[proxy] 上游中断 error=%d %s", int(reply->error()),
                     qUtf8Printable(reply->errorString()));
        // 上游已结束：把剩余缓冲全部排给下游，不再受背压阈值限制
        pump(false);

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
        if (qstallTimer)
            qstallTimer->deleteLater();
        reply->deleteLater();
    });

    connect(socket, &QTcpSocket::disconnected, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
}
