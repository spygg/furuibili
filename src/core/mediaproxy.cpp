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

// 与取流接口使用同一个 UA，否则 CDN 会返回 403
static const char *kUA =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/122.0.0.0 Safari/537.36";

QByteArray MediaProxy::userAgent()
{
    return QByteArray(kUA);
}

// 单个播放器 HTTP 连接对应的代理会话状态：
// 跨多次上游重试累计 totalSent，从而在上游断流时按字节位置无缝续传。
struct MediaProxySession {
    QPointer<QTcpSocket> sock;
    QPointer<MediaProxy> proxy;
    QString token;
    QStringList candidates;      // [主地址, 备用地址1, ...]，非空
    int urlCursor = 0;
    QByteArray method = "GET";
    QByteArray origRange;
    bool isHead = false;
    bool suffixRange = false;    // bytes=-N 后缀范围不做中途偏移续传
    qint64 startOffset = 0;      // 响应体第 0 字节对应的远端文件偏移
    qint64 endOffset = -1;       // 客户端 Range 的闭区间终点（-1 表示开放）
    qint64 totalSent = 0;        // 已写给客户端的响应体字节数（跨所有尝试累计）
    qint64 lastRetrySent = -1;   // 上一次触发重试时的 totalSent，用于统计「零推进连续失败」
    qint64 expectedBody = -1;    // 整个响应体预期字节数（首个 2xx 响应的 Content-Length）
    bool headSent = false;
    bool done = false;
    bool paused = false;         // 下游背压暂停读取上游中
    int attemptNo = 1;           // 代次：作废旧上游 reply 的迟到信号
    int retryCount = 0;
    QPointer<QNetworkReply> reply;
    QTimer *stallTimer = nullptr;
    QTimer *retryTimer = nullptr;
    QMetaObject::Connection readyConn;
    QMetaObject::Connection bytesConn;
    QByteArray buf = QByteArray(65536, Qt::Uninitialized);
};

namespace {

struct ParsedRange {
    qint64 start = 0;
    qint64 end = -1;
    bool startValid = false;
    bool suffix = false;
};

ParsedRange parseRangeHeader(const QByteArray &range)
{
    ParsedRange r;
    QByteArray v = range.trimmed();
    if (!v.toLower().startsWith("bytes="))
        return r;
    v = v.mid(6).trimmed();
    if (v.contains(','))
        return r; // 多段范围不做断点续传对齐
    const int dash = v.indexOf('-');
    if (dash < 0)
        return r;
    const QByteArray a = v.left(dash).trimmed();
    const QByteArray b = v.mid(dash + 1).trimmed();
    if (a.isEmpty()) {
        r.suffix = !b.isEmpty();
        return r;
    }
    bool ok = false;
    const qint64 s = a.toLongLong(&ok);
    if (!ok || s < 0)
        return r;
    r.start = s;
    r.startValid = true;
    if (!b.isEmpty()) {
        bool okEnd = false;
        const qint64 e = b.toLongLong(&okEnd);
        if (okEnd && e >= s)
            r.end = e;
    }
    return r;
}

qint64 contentRangeStart(const QByteArray &cr)
{
    QByteArray v = cr.trimmed();
    const int sp = v.indexOf(' ');
    if (sp >= 0)
        v = v.mid(sp + 1);
    const int dash = v.indexOf('-');
    if (dash <= 0)
        return -1;
    bool ok = false;
    const qint64 s = v.left(dash).toLongLong(&ok);
    return ok ? s : -1;
}

// 作废并释放当前 attempt 的上游 reply，同时递增代次使旧信号 handler 立即失效。
// 注意先断开信号再 abort：abort 可能同步发出 finished，绝不能再触发一次重试。
void detachAttemptReply(MediaProxy *self, const std::shared_ptr<MediaProxySession> &s)
{
    QObject::disconnect(s->readyConn);
    if (s->stallTimer)
        s->stallTimer->stop();
    ++s->attemptNo;
    s->paused = false;
    QNetworkReply *old = s->reply;
    s->reply = nullptr;
    if (old) {
        old->disconnect(self);
        if (old->isRunning())
            old->abort();
        old->deleteLater();
    }
}

QStringList cleanBackups(const QString &primary, const QStringList &backups)
{
    QStringList out;
    for (const QString &b : backups) {
        const QString t = b.trimmed();
        if (!t.isEmpty() && t != primary && !out.contains(t))
            out.append(t);
    }
    return out;
}

} // namespace

MediaProxy::MediaProxy(QObject *parent)
    : QObject(parent)
{
    m_server.setMaxPendingConnections(64);
    if (m_server.listen(QHostAddress::LocalHost, 0))
        m_port = m_server.serverPort();

    connect(&m_server, &QTcpServer::newConnection, this, &MediaProxy::onNewConnection);
    m_lanIdleTimer.setSingleShot(true);
    m_lanIdleTimer.setInterval(30000);
    connect(&m_lanIdleTimer, &QTimer::timeout, this, [this] {
        if (m_lanMode && m_lanClients <= 0)
            disableLanMode();
    });
}

MediaProxy::~MediaProxy()
{
    m_server.close();
}

void MediaProxy::setTimeoutsForTest(int headerMs, int stallMs)
{
    m_headerTimeoutMs = headerMs;
    m_stallTimeoutMs = stallMs;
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
        if (m_server.listen(QHostAddress::LocalHost, port)) {
            m_port = m_server.serverPort();
        } else if (m_server.listen(QHostAddress::LocalHost, 0)) {
            m_port = m_server.serverPort(); // 原端口被占，换临时端口保住本地播放
        } else {
            m_port = 0;
        }
        m_lanMode = false;
        qWarning("[cast] 代理未能监听局域网，投屏地址不可用");
        return false;
    }
    m_port = m_server.serverPort();
    m_lanMode = true;
    m_lanIdleTimer.stop();
    // 没有客户端连接时也要在 30s 后自动收回 0.0.0.0 监听
    if (m_lanClients <= 0)
        m_lanIdleTimer.start();
    qInfo("[cast] 媒体代理已开放局域网 %s:%d", qUtf8Printable(localIpAddress()), m_port);
    return true;
}

void MediaProxy::disableLanMode()
{
    m_lanIdleTimer.stop();
    if (!m_lanMode)
        return;
    const int port = m_port;
    m_server.close();
    if (!m_server.listen(QHostAddress::LocalHost, port)) {
        // 退回失败也不能把已有本地播放能力弄丢，恢复 Any 并保留当前状态
        if (m_server.listen(QHostAddress::AnyIPv4, port)) {
            m_port = m_server.serverPort();
            m_lanIdleTimer.start();
        }
        return;
    }
    m_port = m_server.serverPort();
    m_lanMode = false;
    qInfo("[proxy] 局域网投屏空闲，媒体代理已收回仅监听本机");
}

QString MediaProxy::lanAddress() const
{
    return localIpAddress();
}

QString MediaProxy::tokenForUrl(const QString &remoteUrl, const QStringList &backups)
{
    auto it = m_reverse.constFind(remoteUrl);
    if (it != m_reverse.constEnd()) {
        const QString token = it.value();
        if (!backups.isEmpty())
            m_backups.insert(token, cleanBackups(remoteUrl, backups));
        // 命中即刷新 LRU，正在重播的旧视频不会被新 token 挤掉
        m_tokenOrder.removeAll(token);
        m_tokenOrder.append(token);
        return token;
    }

    // 投屏与本地共用同一 token 池：用 UUID 防止局域网随便扫到递增 id。
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_urls.insert(token, remoteUrl);
    m_backups.insert(token, cleanBackups(remoteUrl, backups));
    m_reverse.insert(remoteUrl, token);
    m_tokenOrder.append(token);
    pruneTokens();
    return token;
}

QString MediaProxy::lanUrl(const QString &remoteUrl, const QStringList &backups)
{
    if (remoteUrl.isEmpty() || m_port == 0)
        return remoteUrl;
    const QString ip = localIpAddress();
    if (ip.isEmpty())
        return QString();
    if (!enableLanMode())
        return QString();

    const QString token = tokenForUrl(remoteUrl, backups);
    return QStringLiteral("http://%1:%2/m/%3").arg(ip).arg(m_port).arg(token);
}

QString MediaProxy::localUrl(const QString &remoteUrl, const QStringList &backups)
{
    if (remoteUrl.isEmpty() || m_port == 0)
        return remoteUrl;
    const QString token = tokenForUrl(remoteUrl, backups);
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

    int drop = m_tokenOrder.size() - kKeepTokens;
    for (int i = 0; i < m_tokenOrder.size() && drop > 0; ) {
        const QString key = m_tokenOrder.at(i);
        if (m_activeTokens.value(key, 0) > 0) {
            ++i; // 仍有活跃会话的 token 跳过，继续淘汰其它旧 token
            continue;
        }
        m_tokenOrder.removeAt(i);
        const QString url = m_urls.take(key);
        m_backups.remove(key);
        if (!url.isEmpty())
            m_reverse.remove(url);
        --drop;
    }
}

void MediaProxy::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        // 播放流是连续大块数据，给足发送缓冲，减少小块 write 带来的系统调用次数
        socket->setSocketOption(QAbstractSocket::SendBufferSizeSocketOption, 256 * 1024);
        connect(socket, &QTcpSocket::readyRead, this, &MediaProxy::onReadyRead);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        // 未完成 HTTP 请求头的连接 15s 后回收，防慢连接耗尽 fd
        QTimer::singleShot(15000, socket, [socket] {
            if (socket->state() == QAbstractSocket::ConnectedState
                && !socket->property("headDone").toBool()) {
                socket->abort();
            }
        });
    }
}

void MediaProxy::onReadyRead()
{
    auto *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket)
        return;

    if (socket->property("headDone").toBool())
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

    socket->setProperty("headDone", true);
    socket->setProperty("buffer", QByteArray());
    disconnect(socket, &QTcpSocket::readyRead, this, &MediaProxy::onReadyRead);
    handleRequest(socket, buffer.left(end));
}

void MediaProxy::handleRequest(QTcpSocket *socket, const QByteArray &head)
{
    // 统计正在服务的局域网流：最后一路投屏断开 30s 后收回 0.0.0.0 监听
    if (!socket->peerAddress().isLoopback() && !socket->property("lanCounted").toBool()) {
        socket->setProperty("lanCounted", true);
        ++m_lanClients;
        m_lanIdleTimer.stop();
        connect(socket, &QTcpSocket::disconnected, this, [this] {
            --m_lanClients;
            if (m_lanClients <= 0) {
                m_lanClients = 0;
                if (m_lanMode)
                    m_lanIdleTimer.start();
            }
        });
    }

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

    const QString tokenKey = QString::fromLatin1(token);
    const QString remote = m_urls.value(tokenKey);
    if (remote.isEmpty()) {
        socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        return;
    }

    constexpr int kMaxActiveSessions = 64;
    if (m_activeSessions >= kMaxActiveSessions) {
        socket->write("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        return;
    }
    auto s = std::make_shared<MediaProxySession>();
    s->sock = socket;
    s->proxy = this;
    s->token = tokenKey;
    ++m_activeSessions;
    ++m_activeTokens[tokenKey];
    s->method = method;
    s->isHead = (method == "HEAD");
    s->origRange = range;
    const ParsedRange pr = parseRangeHeader(range);
    s->startOffset = pr.startValid ? pr.start : 0;
    s->endOffset = pr.end;
    s->suffixRange = pr.suffix || (!pr.startValid && !range.isEmpty());
    s->candidates.append(remote);
    const QStringList extras = m_backups.value(tokenKey);
    for (const QString &b : extras) {
        if (b != remote && !s->candidates.contains(b))
            s->candidates.append(b);
    }

    s->stallTimer = new QTimer(this);
    s->stallTimer->setSingleShot(true);
    connect(s->stallTimer, &QTimer::timeout, this, [this, s] {
        if (s->done || s->paused)
            return;
        onProxyAttemptFailed(s, s->attemptNo,
                             QStringLiteral("上游静默超时（%1ms 无数据）").arg(m_stallTimeoutMs));
    });

    s->retryTimer = new QTimer(this);
    s->retryTimer->setSingleShot(true);
    connect(s->retryTimer, &QTimer::timeout, this, [this, s] {
        if (!s->done && s->proxy)
            s->proxy->startProxyAttempt(s);
    });

    // 下游主动断开：立即终止会话并释放上游连接与定时器
    connect(socket, &QTcpSocket::disconnected, this, [this, s] {
        cleanupProxySession(s, false);
    });

    s->bytesConn = connect(socket, &QTcpSocket::bytesWritten, this,
                           [this, s](qint64) {
        if (s->done || !s->paused || !s->sock || !s->reply)
            return;
        if (s->sock->bytesToWrite() < 512 * 1024) {
            s->paused = false;
            if (s->stallTimer)
                s->stallTimer->start(m_stallTimeoutMs);
            if (s->reply) {
                s->readyConn = connect(s->reply, &QNetworkReply::readyRead, this,
                                       [this, s] { pumpProxySession(s, true); });
            }
            pumpProxySession(s, true);
        }
    });

    startProxyAttempt(s);
}

void MediaProxy::pumpProxySession(const std::shared_ptr<MediaProxySession> &s,
                                  bool respectBackpressure)
{
    if (s->done || !s->sock || !s->reply)
        return;
    while (s->reply && s->reply->bytesAvailable() > 0) {
        const qint64 n = s->reply->read(s->buf.data(), s->buf.size());
        if (n <= 0)
            break;

        // 确保本批读出的 n 个字节全部进入 QTcpSocket 写队列（不能因短写丢字节导致续传错位）
        qint64 offset = 0;
        while (offset < n) {
            const qint64 w = s->sock->write(s->buf.constData() + offset, n - offset);
            if (w <= 0) {
                // QTcpSocket::write 失败代表下游连接已坏；直接关闭会话，绝不跳过未写字节继续读
                if (s->proxy)
                    s->proxy->cleanupProxySession(s, false);
                return;
            }
            offset += w;
            s->totalSent += w;
        }
        if (s->stallTimer && !s->paused)
            s->stallTimer->start(m_stallTimeoutMs);
        if (s->sock->bytesToWrite() > 256 * 1024)
            s->sock->flush();

        if (respectBackpressure && s->sock->bytesToWrite() > 2 * 1024 * 1024) {
            s->paused = true;
            QObject::disconnect(s->readyConn);
            // 是我们主动限流停读上游，不是 CDN 卡死；暂停期间不计静默超时。
            if (s->stallTimer)
                s->stallTimer->stop();
            break;
        }
    }
}

void MediaProxy::startProxyAttempt(const std::shared_ptr<MediaProxySession> &s)
{
    if (s->done || !s->proxy || !s->sock
            || s->sock->state() != QAbstractSocket::ConnectedState) {
        cleanupProxySession(s, false);
        return;
    }

    if (s->reply)
        detachAttemptReply(this, s);

    const QString urlStr = s->candidates.at(s->urlCursor % s->candidates.size());
    QNetworkRequest request{QUrl(urlStr)};
    request.setRawHeader("User-Agent", kUA);
    request.setRawHeader("Referer", "https://www.bilibili.com/");
    request.setRawHeader("Origin", "https://www.bilibili.com");
    request.setRawHeader("Accept", "*/*");
    request.setRawHeader("Accept-Encoding", "identity");
    // 禁止 QNAM 复用 Keep-Alive 连接：CDN 静默掐断后旧连接可能仍在 QNAM 连接池里，
    // 重试时复用它会反复拿到坏 socket，表现为「重连了还是卡住」。
    request.setRawHeader("Connection", "close");

    if (!s->isHead) {
        if (s->totalSent == 0) {
            if (!s->origRange.isEmpty())
                request.setRawHeader("Range", s->origRange);
        } else if (s->startOffset >= 0 && !s->suffixRange) {
            const qint64 nextByte = s->startOffset + s->totalSent;
            QByteArray r = "bytes=" + QByteArray::number(nextByte) + "-";
            if (s->endOffset >= nextByte)
                r += QByteArray::number(s->endOffset);
            request.setRawHeader("Range", r);
        }
    }

    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);

    QNetworkReply *reply = s->isHead ? m_nam.head(request) : m_nam.get(request);
    // 限制 QNAM 内部用户态读缓冲，配合背压防止上游把数据无限堆进内存。
    reply->setReadBufferSize(2 * 1024 * 1024);
    s->reply = reply;

    const int myAttempt = s->attemptNo;
    if (s->stallTimer)
        s->stallTimer->start(m_headerTimeoutMs);

    s->readyConn = connect(reply, &QNetworkReply::readyRead, this,
                           [this, s] { pumpProxySession(s, true); });
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, s, myAttempt] {
        if (s->done || myAttempt != s->attemptNo || !s->reply || !s->sock)
            return;
        QNetworkReply *rep = s->reply;
        const int status = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 300 && status < 400)
            return; // QNAM 跟随重定向的中间响应

        if (status < 200 || status >= 300) {
            // 403（签名过期/节点风控）、416、5xx 等：在尚未发头时直接换线路透明重试，
            // 客户端播放器完全看不到这次失败。
            onProxyAttemptFailed(s, myAttempt,
                                 QStringLiteral("HTTP %1").arg(status));
            return;
        }

        const QByteArray clRaw = rep->rawHeader("Content-Length");
        bool clOk = false;
        const qint64 cl = clRaw.isEmpty() ? -1 : clRaw.toLongLong(&clOk);
        const qint64 contentLen = (clOk && cl >= 0) ? cl : -1;
        const qint64 crStart = contentRangeStart(rep->rawHeader("Content-Range"));

        if (s->headSent) {
            // 续传请求必须返回 206，且从当前字节位置精确衔接，剩余字节数一致。
            // 否则若直接写入客户端会造成重复字节或跳字节、编码流损坏。
            const qint64 nextExpectedByte = s->startOffset + s->totalSent;
            if (status != 206 || crStart != nextExpectedByte) {
                onProxyAttemptFailed(s, myAttempt,
                                     QStringLiteral("续传起点不一致(status=%1, crStart=%2, expect=%3)")
                                         .arg(status).arg(crStart).arg(nextExpectedByte));
                return;
            }
            const qint64 expectedRemaining = s->endOffset >= 0
                ? (s->endOffset + 1 - nextExpectedByte)
                : (s->expectedBody - s->totalSent);
            if (contentLen >= 0 && expectedRemaining >= 0 && contentLen != expectedRemaining) {
                onProxyAttemptFailed(s, myAttempt,
                                     QStringLiteral("续传剩余长度不一致(%1 != %2)")
                                         .arg(contentLen).arg(expectedRemaining));
                return;
            }
        } else {
            // 首次响应：记录真实字节起点与响应体总长度，并一次性下发响应头。
            s->startOffset = (status == 206 && crStart >= 0) ? crStart : 0;
            s->expectedBody = s->isHead ? 0 : contentLen;
            QByteArray out;
            if (status == 0)
                out = "HTTP/1.1 200 OK\r\n";
            else
                out = "HTTP/1.1 " + QByteArray::number(status) + ' '
                      + rep->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toByteArray()
                      + "\r\n";

            const auto copy = [&out, rep](const char *name) {
                const QByteArray value = rep->rawHeader(name);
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
            s->sock->write(out);
            s->sock->flush();
            s->headSent = true;
        }

        if (s->stallTimer && !s->paused)
            s->stallTimer->start(m_stallTimeoutMs);
    });

    connect(reply, &QNetworkReply::finished, this, [this, s, myAttempt] {
        if (s->done || myAttempt != s->attemptNo)
            return;
        QObject::disconnect(s->readyConn);
        if (s->stallTimer)
            s->stallTimer->stop();

        const QNetworkReply::NetworkError err = s->reply ? s->reply->error()
                                                        : QNetworkReply::UnknownNetworkError;
        // 把本次上游剩余缓冲全部排给下游（这里不再因背压中断收尾读取）
        pumpProxySession(s, false);

        if (s->done)
            return;

        // 成功完结判定：无网络错误，且已写出的响应体字节数与 Content-Length 完全一致
        // （Content-Length 未知/chunked 时以 NoError 为准；HEAD 无响应体）。
        const bool bodyComplete = s->isHead || s->expectedBody < 0
                                  || s->totalSent == s->expectedBody;
        const int status = s->reply
            ? s->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
        const bool statusOk = (status >= 200 && status < 300) || status == 0;

        if (err == QNetworkReply::NoError && bodyComplete && statusOk) {
            if (!s->headSent && s->sock) {
                // 理论少见：metaDataChanged 未触发但正常结束（如极短缓存响应）
                QByteArray out = "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: "
                                 + QByteArray::number(s->totalSent)
                                 + "\r\nConnection: close\r\n\r\n";
                s->sock->write(out);
                s->headSent = true;
            }
            cleanupProxySession(s, true);
            return;
        }

        onProxyAttemptFailed(s, myAttempt,
                             err != QNetworkReply::NoError
                                 ? QStringLiteral("上游网络错误 %1：%2").arg(int(err)).arg(s->reply->errorString())
                                 : QStringLiteral("上游提前 EOF（已收 %1 / 预期 %2）")
                                       .arg(s->totalSent).arg(s->expectedBody));
    });
}

void MediaProxy::onProxyAttemptFailed(const std::shared_ptr<MediaProxySession> &s,
                                      int myAttempt, const QString &reason)
{
    if (s->done || myAttempt != s->attemptNo)
        return;

    int lastHttpStatus = 0;
    QString lastHttpReason;
    if (s->reply) {
        lastHttpStatus = s->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        lastHttpReason = s->reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    }

    // 检查客户端是否还连着
    if (!s->sock || s->sock->state() != QAbstractSocket::ConnectedState) {
        cleanupProxySession(s, false);
        return;
    }

    // 只有上次失败后实际推进了有意义的字节数，才说明链路在恢复，重置重试预算。
    // 每轮只推进 1 字节就断开的异常上游不能让 retryCount 归零、退避为 0 并无限高频重试。
    if (s->totalSent - s->lastRetrySent >= 64 * 1024) {
        s->retryCount = 0;
        s->lastRetrySent = s->totalSent;
    } else if (s->totalSent > s->lastRetrySent) {
        s->lastRetrySent = s->totalSent;
    }

    const bool canResume = !s->headSent
        || (!s->suffixRange && s->startOffset >= 0 && s->expectedBody >= 0);
    constexpr int kMaxConsecutiveZeroProgressFails = 8;

    if (!canResume || s->retryCount >= kMaxConsecutiveZeroProgressFails) {
        qWarning("[proxy] 放弃恢复（%s，已发 %lld 字节，连续重试 %d 次）",
                 qUtf8Printable(reason), static_cast<long long>(s->totalSent), s->retryCount);
        if (!s->headSent && s->sock) {
            const int code = lastHttpStatus > 0 ? lastHttpStatus : 502;
            QByteArray reasonBytes = lastHttpReason.isEmpty() ? QByteArray("Bad Gateway")
                                                             : lastHttpReason.toUtf8();
            const QByteArray body = "proxy upstream failed";
            QByteArray out = "HTTP/1.1 " + QByteArray::number(code) + ' ' + reasonBytes
                             + "\r\nContent-Type: text/plain\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            s->sock->write(out);
        }
        cleanupProxySession(s, true);
        return;
    }

    const int thisRetryNo = ++s->retryCount;
    const int backoffMs = qMin(2000, 250 * thisRetryNo);
    s->urlCursor = (s->urlCursor + 1) % s->candidates.size();
    qInfo("[proxy] 上游中断（%s），第 %d 次无缝恢复，已发 %lld 字节，切换候选 #%d",
          qUtf8Printable(reason), thisRetryNo, static_cast<long long>(s->totalSent),
          s->urlCursor);

    detachAttemptReply(this, s); // 递增 attemptNo、停 stall 定时器、释放旧 reply
    if (s->retryTimer)
        s->retryTimer->start(backoffMs);
}

void MediaProxy::cleanupProxySession(const std::shared_ptr<MediaProxySession> &s, bool gracefulClose)
{
    if (s->done)
        return;
    s->done = true;
    if (m_activeSessions > 0)
        --m_activeSessions;
    if (!s->token.isEmpty()) {
        const int left = m_activeTokens.value(s->token, 0) - 1;
        if (left > 0)
            m_activeTokens.insert(s->token, left);
        else
            m_activeTokens.remove(s->token);
    }
    if (s->stallTimer)
        s->stallTimer->stop();
    if (s->retryTimer)
        s->retryTimer->stop();
    QObject::disconnect(s->bytesConn);

    detachAttemptReply(this, s);

    if (s->stallTimer) {
        s->stallTimer->deleteLater();
        s->stallTimer = nullptr;
    }
    if (s->retryTimer) {
        s->retryTimer->deleteLater();
        s->retryTimer = nullptr;
    }

    if (s->sock && gracefulClose) {
        s->sock->flush();
        // disconnectFromHost 会等 QTcpSocket 写队列排空后再优雅 FIN，
        // 不会发 RST，客户端收到的字节流是完整连续的。
        s->sock->disconnectFromHost();
    }
}
