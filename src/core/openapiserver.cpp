#include "openapiserver.h"

#include "accountmanager.h"
#include "appsettings.h"
#include "biliclient.h"
#include "downloadmanager.h"
#include "logger.h"
#include "updatechecker.h"
#include "version.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QRandomGenerator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVariant>
#include <QVector>
#include <QMetaObject>
#include <algorithm>
#include <QDebug>

namespace {

QByteArray headerValue(const QByteArray &request, const QByteArray &name)
{
    const QList<QByteArray> lines = request.split('\n');
    for (const QByteArray &raw : lines) {
        const QByteArray line = raw.trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        if (line.left(colon).trimmed().toLower() == name.toLower())
            return line.mid(colon + 1).trimmed();
    }
    return QByteArray();
}

bool isLoopbackOrigin(const QByteArray &value)
{
    // "null" 来自沙箱 iframe / data: 文档，不能当成安全来源
    if (value.isEmpty() || value == "null")
        return false;
    const QString host = QUrl(QString::fromUtf8(value)).host();
    if (host.isEmpty())
        return false;
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress addr(host);
    return !addr.isNull() && (addr == QHostAddress(QHostAddress::LocalHost)
                              || addr == QHostAddress(QHostAddress::LocalHostIPv6));
}

QString hostHeaderOf(const QByteArray &request)
{
    return QString::fromUtf8(headerValue(request, "Host")).trimmed();
}

bool sameHostAsRequest(const QByteArray &urlLike, const QByteArray &request)
{
    if (urlLike.isEmpty())
        return false;
    const QUrl u(QString::fromUtf8(urlLike));
    if (!u.isValid() || u.host().isEmpty())
        return false;
    QString want = u.host();
    const int port = u.port(-1);
    if (port > 0)
        want += QLatin1Char(':') + QString::number(port);
    const QString host = hostHeaderOf(request);
    return !host.isEmpty() && want.compare(host, Qt::CaseInsensitive) == 0;
}

bool trustedOrigin(const QByteArray &value, const QByteArray &request)
{
    if (value.isEmpty())
        return true;
    // 沙箱 iframe 的 Origin: null 不可信，否则它能调用本机控制接口
    if (value == "null")
        return false;
    // 必须与请求 Host 的 host+port 精确一致；只判断 loopback 会放行任意本机端口的网页
    return sameHostAsRequest(value, request);
}

bool untrustedBrowserRequest(const QByteArray &request, bool readOnlyGet)
{
    // 现代浏览器跨站 <img> / fetch 会带 Sec-Fetch-Site: cross-site，即使网页设了
    // referrerpolicy="no-referrer" 让 Referer/Origin 都为空也拦得住。
    const QByteArray fetchSite = headerValue(request, "Sec-Fetch-Site").trimmed().toLower();
    if (fetchSite == "cross-site")
        return true;
    // 写操作/控制端点只接受同源或非浏览器请求（same-site 也可能是别的端口来源）
    if (!readOnlyGet && !fetchSite.isEmpty() && fetchSite != "same-origin"
        && fetchSite != "none")
        return true;
    const QByteArray origin = headerValue(request, "Origin");
    const QByteArray referer = headerValue(request, "Referer");
    if (!origin.isEmpty() && !trustedOrigin(origin, request))
        return true;
    if (!referer.isEmpty() && !trustedOrigin(referer, request))
        return true;
    // 兼容不发 Sec-Fetch-Site 的旧浏览器：浏览器 UA 在状态变更请求上既无 Origin
    // 也无 Referer 时视为不可信。只读 GET 响应受浏览器同源策略保护、<img> 跨站也读不到内容，
    // 因此只读接口放行（避免误伤 Safari 地址栏直达控制台或 PowerShell 默认 Mozilla/ 前缀 UA）。
    if (!readOnlyGet && origin.isEmpty() && referer.isEmpty() && fetchSite.isEmpty()
        && headerValue(request, "User-Agent").toLower().contains("mozilla/"))
        return true;
    return false;
}

bool validHostHeader(const QByteArray &request, bool allowLan)
{
    const QByteArray raw = headerValue(request, "Host").trimmed();
    if (raw.isEmpty())
        return false;
    QString host;
    if (raw.startsWith('[')) {
        const int close = raw.indexOf(']');
        if (close < 0)
            return false;
        host = QString::fromLatin1(raw.mid(1, close - 1));
    } else {
        const int c = raw.indexOf(':');
        host = QString::fromLatin1(c < 0 ? raw : raw.left(c));
    }
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress addr(host);
    if (addr.isNull())
        return false;   // 拒绝攻击者域名（DNS rebinding 的 Host 就是 evil.example）
    if (addr.isLoopback())
        return true;
    if (allowLan && QNetworkInterface::allAddresses().contains(addr))
        return true;
    return false;
}

QString generateApiToken()
{
    QByteArray hex;
    for (int i = 0; i < 3; ++i)
        hex += QByteArray::number(QRandomGenerator::global()->generate64(), 16).leftJustified(16, '0');
    return QString::fromLatin1(hex.left(32));
}

bool isControlPath(const QString &path)
{
    static const QSet<QString> controls {
        QStringLiteral("/refresh"),   QStringLiteral("/open-video"),
        QStringLiteral("/open-settings"), QStringLiteral("/open-login"),
        QStringLiteral("/select-tab"), QStringLiteral("/download"),
        QStringLiteral("/search"),    QStringLiteral("/load-more"),
        QStringLiteral("/sync-favorites"), QStringLiteral("/load-following"),
        QStringLiteral("/load-more-following"), QStringLiteral("/load-more-user-videos"),
        QStringLiteral("/load-messages"), QStringLiteral("/theme"),
        QStringLiteral("/check-update"), QStringLiteral("/download-update")
    };
    return controls.contains(path);
}

bool isLoopbackPeer(QTcpSocket *socket)
{
    return socket && socket->peerAddress().isLoopback();
}

} // namespace

OpenApiServer *OpenApiServer::instance()
{
    static OpenApiServer *s = new OpenApiServer();
    return s;
}

OpenApiServer::OpenApiServer(QObject *parent)
    : QObject(parent)
{
}

void OpenApiServer::init(BiliClient *client, AccountManager *account, AppSettings *settings,
                         DownloadManager *download)
{
    m_client = client;
    m_account = account;
    m_settings = settings;
    m_download = download;
}

bool OpenApiServer::running() const
{
    return m_server && m_server->isListening();
}

QString OpenApiServer::localAddress() const
{
    if (!running())
        return QString();
    return QStringLiteral("http://127.0.0.1:%1").arg(m_port);
}

QString OpenApiServer::address() const
{
    if (!running())
        return QString();
    // 展示局域网地址（http://192.168.1.x:23330），找不到再退回本机回环。
    // 与福瑞音乐一致：枚举网卡时按「像不像真实局域网」打分，避开 VMware / WSL /
    // Docker 之类的虚拟网卡（它们的 192.168.x.1 在局域网里根本连不上）。
    struct Candidate {
        QString ip;
        int score;
    };
    QVector<Candidate> candidates;
    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &ni : ifaces) {
        const auto flags = ni.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning))
            continue;
        if (flags & QNetworkInterface::IsLoopBack)
            continue;
        const QString name = ni.name().toLower();
        const QString human = ni.humanReadableName().toLower();
        static const char *kVirtualHints[] = {
            "vethernet", "vmware", "virtualbox", "hyper-v", "docker", "wsl",
            "br-",       "veth",   "virbr",      "tap",      "tun",    "tailscale",
            "zerotier",  "npcap"
        };
        bool virtualIf = false;
        for (const char *hint : kVirtualHints) {
            const QString h = QLatin1String(hint);
            if (name.contains(h) || human.contains(h)) {
                virtualIf = true;
                break;
            }
        }
        for (const QNetworkAddressEntry &entry : ni.addressEntries()) {
            const QHostAddress addr = entry.ip();
            if (addr.protocol() != QAbstractSocket::IPv4Protocol || addr.isLoopback())
                continue;
            const QString ip = addr.toString();
            if (ip.startsWith(QLatin1String("169.254.")))
                continue;
            int score = 10;
            if (ip.startsWith(QLatin1String("192.168.")))
                score = 40;
            else if (ip.startsWith(QLatin1String("10.")))
                score = 30;
            else if (ip.startsWith(QLatin1String("172.")))
                score = 20;
            if (virtualIf)
                score -= 25;
            if (name.startsWith(QLatin1String("wlan")) || name.startsWith(QLatin1String("wlp"))
                || name.startsWith(QLatin1String("wl")) || name.startsWith(QLatin1String("eth"))
                || name.startsWith(QLatin1String("en")))
                score += 15;
            candidates.append({ip, score});
        }
    }
    if (candidates.isEmpty())
        return localAddress();
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate &a, const Candidate &b) { return a.score > b.score; });
    return QStringLiteral("http://%1:%2").arg(candidates.first().ip).arg(m_port);
}

void OpenApiServer::start(int port)
{
    if (m_starting)
        return;
    if (port <= 0)
        port = 23330;
    const bool wantLan = m_settings && m_settings->apiLanAccess();
    if (running() && m_port == port && m_lanBound == wantLan)
        return;
    m_starting = true;
    stop();

    if (wantLan && m_settings && m_settings->apiToken().trimmed().isEmpty())
        m_settings->setApiToken(generateApiToken());

    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, &OpenApiServer::onNewConnection);
    }
    m_port = port;
    m_lanBound = wantLan;
    const QHostAddress bindAddr = wantLan ? QHostAddress(QHostAddress::Any)
                                         : QHostAddress(QHostAddress::LocalHost);
    const bool ok = m_server->listen(bindAddr, quint16(port));
    m_starting = false;
    if (!ok) {
        const QString message = QStringLiteral("开放 API 启动失败：%1").arg(m_server->errorString());
        qWarning("[api] %s", qUtf8Printable(message));
        emit logMessage(message);
        return;
    }
    qInfo("[api] 已启动：%s（%s）", qUtf8Printable(address()),
          wantLan ? "局域网可访问，非回环来源强制令牌" : "仅本机回环");
    emit stateChanged();
}

void OpenApiServer::stop()
{
    if (m_server && m_server->isListening())
        m_server->close();
    const auto sockets = m_buffers.keys();
    for (QTcpSocket *socket : sockets) {
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    for (QFile *file : m_streams) {
        if (file) {
            file->close();
            file->deleteLater();
        }
    }
    m_streams.clear();
    m_streamRemaining.clear();
    m_buffers.clear();
    m_origins.clear();
    emit stateChanged();
}

void OpenApiServer::applyConfig()
{
    if (!m_settings || m_starting)
        return;
    const bool enabled = m_settings->apiEnabled();
    const int port = m_settings->apiPort();
    if (!enabled) {
        if (running())
            qInfo("[api] 已按设置关闭");
        stop();
        return;
    }
    if (running() && m_port == port && m_lanBound == m_settings->apiLanAccess())
        return;
    start(port);
}

void OpenApiServer::onNewConnection()
{
    if (!m_server)
        return;
    while (m_server->hasPendingConnections()) {
        QTcpSocket *socket = m_server->nextPendingConnection();
        if (m_buffers.size() >= 64) {
            socket->disconnectFromHost();
            socket->deleteLater();
            continue;
        }
        m_buffers.insert(socket, QByteArray());
        connect(socket, &QTcpSocket::readyRead, this, &OpenApiServer::onReadyRead);
        connect(socket, &QTcpSocket::bytesWritten, this, [this, socket] {
            if (m_streams.contains(socket))
                pumpStream(socket);
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            m_buffers.remove(socket);
            m_origins.remove(socket);
            m_streamRemaining.remove(socket);
            if (QFile *file = m_streams.take(socket)) {
                file->close();
                file->deleteLater();
            }
            socket->deleteLater();
        });
        // 15 秒内没发完请求头的空闲连接直接断开，防 Slowloris 占满句柄
        QTimer::singleShot(15000, socket, [socket] {
            if (socket->state() == QAbstractSocket::ConnectedState
                && !socket->property("apiHeadDone").toBool()) {
                socket->abort();
            }
        });
    }
}

void OpenApiServer::onReadyRead()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket)
        return;
    // 流式文件响应开始后忽略该连接上的后续数据，避免覆盖 m_streams 里的 QFile 指针
    if (socket->property("apiHeadDone").toBool()) {
        socket->readAll();
        return;
    }
    const QByteArray incoming = socket->readAll();
    // 先按总缓冲大小硬限制，分隔符出现与否都不能绕过。
    if (m_buffers[socket].size() + incoming.size() > 65536) {
        socket->disconnectFromHost();
        return;
    }
    m_buffers[socket].append(incoming);
    const QByteArray &buf = m_buffers[socket];
    const int end = buf.indexOf("\r\n\r\n");
    if (end < 0)
        return;
    if (end + 4 > 65536) {
        socket->disconnectFromHost();
        return;
    }
    const QByteArray request = buf.left(end + 4);
    socket->setProperty("apiHeadDone", true);
    m_buffers[socket].clear();
    m_origins.insert(socket, headerValue(request, "Origin"));
    handleRequest(socket, request);
}

void OpenApiServer::respond(QTcpSocket *socket, int code, const QString &contentType,
                            const QByteArray &body, const QByteArray &extraHeaders)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState)
        return;
    QByteArray reason = "OK";
    switch (code) {
    case 200: reason = "OK"; break;
    case 204: reason = "No Content"; break;
    case 400: reason = "Bad Request"; break;
    case 401: reason = "Unauthorized"; break;
    case 403: reason = "Forbidden"; break;
    case 404: reason = "Not Found"; break;
    case 405: reason = "Method Not Allowed"; break;
    case 409: reason = "Conflict"; break;
    case 503: reason = "Service Unavailable"; break;
    default:  reason = "Error"; break;
    }
    QByteArray header;
    header += "HTTP/1.1 " + QByteArray::number(code) + " " + reason + "\r\n";
    header += "Content-Type: " + contentType.toUtf8() + "\r\n";
    header += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    if (!extraHeaders.isEmpty()) {
        header += extraHeaders;
        if (!extraHeaders.endsWith("\r\n"))
            header += "\r\n";
    }
    const QByteArray origin = m_origins.value(socket);
    if (!origin.isEmpty() && isLoopbackOrigin(origin))
        header += "Access-Control-Allow-Origin: " + origin + "\r\n";
    header += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    header += "Access-Control-Allow-Headers: X-Furui-Token, Content-Type\r\n";
    header += "Cache-Control: no-cache\r\n";
    header += "Connection: close\r\n\r\n";
    socket->write(header);
    socket->write(body);
    socket->flush();
    socket->disconnectFromHost();
}

void OpenApiServer::streamFileTail(QTcpSocket *socket, const QString &path, qint64 tailBytes,
                                   const QByteArray &extraHeaders)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState)
        return;
    auto *file = new QFile(path, this);
    if (!file->open(QIODevice::ReadOnly)) {
        file->deleteLater();
        respond(socket, 404, QStringLiteral("text/plain"), "log file not found");
        return;
    }
    const qint64 size = file->size();
    qint64 start = tailBytes > 0 ? qMax<qint64>(0, size - tailBytes) : 0;
    if (start > 0) {
        // 仅当 start 落在行中间时才丢弃到下一个换行；恰好在行首不能多丢一整行
        bool midLine = true;
        if (file->seek(start - 1) && file->read(1) == "\n") {
            midLine = false;
            file->seek(start);
        } else {
            file->seek(start);
            file->readLine();
        }
        if (midLine)
            start = file->pos();
    }
    const qint64 length = qMax<qint64>(0, size - start);
    QByteArray header;
    header += "HTTP/1.1 200 OK\r\n";
    header += "Content-Type: text/plain; charset=utf-8\r\n";
    header += "Content-Length: " + QByteArray::number(length) + "\r\n";
    if (!extraHeaders.isEmpty()) {
        header += extraHeaders;
        if (!extraHeaders.endsWith("\r\n"))
            header += "\r\n";
    }
    const QByteArray origin = m_origins.value(socket);
    if (!origin.isEmpty() && isLoopbackOrigin(origin))
        header += "Access-Control-Allow-Origin: " + origin + "\r\n";
    header += "Access-Control-Expose-Headers: Content-Disposition\r\n";
    header += "Cache-Control: no-cache\r\n";
    header += "Connection: close\r\n\r\n";
    socket->write(header);
    m_streams.insert(socket, file);
    m_streamRemaining.insert(socket, length);
    pumpStream(socket);
}

void OpenApiServer::pumpStream(QTcpSocket *socket)
{
    QFile *file = m_streams.value(socket);
    if (!socket || !file)
        return;
    qint64 &remaining = m_streamRemaining[socket];
    // 严格按响应头里的 Content-Length 发送，日志在下载期间继续增长也不会超发
    while (socket->bytesToWrite() < 256 * 1024 && remaining > 0) {
        const QByteArray chunk = file->read(qMin<qint64>(64 * 1024, remaining));
        if (chunk.isEmpty())
            break;
        socket->write(chunk);
        remaining -= chunk.size();
    }
    if (remaining <= 0 && socket->bytesToWrite() == 0) {
        m_streams.remove(socket);
        m_streamRemaining.remove(socket);
        file->close();
        file->deleteLater();
        socket->disconnectFromHost();
    }
}

QByteArray OpenApiServer::statusJson() const
{
    QJsonObject o;
    o.insert(QStringLiteral("app"), QString::fromUtf8(FURUI_APP_NAME));
    o.insert(QStringLiteral("version"), QString::fromUtf8(FURUI_APP_VERSION));
    o.insert(QStringLiteral("time"), QDateTime::currentDateTime().toString(Qt::ISODate));
    o.insert(QStringLiteral("openApi"), running());
    o.insert(QStringLiteral("address"), address());
    o.insert(QStringLiteral("port"), m_port);
    o.insert(QStringLiteral("lan"), m_lanBound);

    if (m_account) {
        o.insert(QStringLiteral("loggedIn"), m_account->loggedIn());
        o.insert(QStringLiteral("userName"), m_account->userName());
        o.insert(QStringLiteral("mid"), m_account->userMid());
        o.insert(QStringLiteral("level"), m_account->level());
        o.insert(QStringLiteral("vip"), m_account->vip());
    }
    if (m_client) {
        o.insert(QStringLiteral("recommendCount"), m_client->recommend()->count());
        o.insert(QStringLiteral("rankingCount"), m_client->ranking()->count());
        o.insert(QStringLiteral("searchCount"), m_client->searchResults()->count());
        o.insert(QStringLiteral("homeLoading"), m_client->homeLoading());
    }
    if (m_download) {
        o.insert(QStringLiteral("downloadActive"), m_download->activeCount());
        o.insert(QStringLiteral("downloadWaiting"), m_download->waitingCount());
        o.insert(QStringLiteral("downloadDone"), m_download->doneCount());
        o.insert(QStringLiteral("saveDir"), m_download->saveDir());
    }
    if (m_settings) {
        o.insert(QStringLiteral("carMode"), m_settings->carMode());
        o.insert(QStringLiteral("quality"), m_settings->qualityName());
        o.insert(QStringLiteral("historyCount"), m_settings->history().size());
        o.insert(QStringLiteral("favoriteCount"), m_settings->favorites().size());
        o.insert(QStringLiteral("logToFile"), m_settings->logToFile());
    }
    o.insert(QStringLiteral("logFilePath"), Logger::instance()->filePath());
    o.insert(QStringLiteral("logFileSize"), Logger::instance()->fileSize());
    o.insert(QStringLiteral("logDownload"), QStringLiteral("/logs?download=1"));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray OpenApiServer::helpJson() const
{
    QJsonObject h;
    h.insert(QStringLiteral("app"), QString::fromUtf8(FURUI_APP_NAME));
    h.insert(QStringLiteral("version"), QString::fromUtf8(FURUI_APP_VERSION));
    h.insert(QStringLiteral("auth"),
             QStringLiteral("设置访问令牌后，非本机访问需带 X-Furui-Token 头或 ?token=；未设令牌则无需鉴权"));
    h.insert(QStringLiteral("endpoints"), QJsonArray::fromStringList({
        QStringLiteral("/status"),
        QStringLiteral("/help"),
        QStringLiteral("/logs?lines=<n>"),
        QStringLiteral("/logs?download=1[&bytes=<n>|&full=1]"),
        QStringLiteral("/history"), QStringLiteral("/favorites"),
        QStringLiteral("/downloads"),
        QStringLiteral("/recommend?limit=<n>"), QStringLiteral("/ranking?limit=<n>"),
        QStringLiteral("/search-results?limit=<n>"), QStringLiteral("/related?limit=<n>"),
        QStringLiteral("/comments?limit=<n>"),
        QStringLiteral("/following?limit=<n>"), QStringLiteral("/favorite-folders?limit=<n>"),
        QStringLiteral("/favorite-videos?limit=<n>"),
        QStringLiteral("/messages?limit=<n>"),
        QStringLiteral("/refresh"),
        QStringLiteral("/search?keyword=<text>"),
        QStringLiteral("/load-messages?kind=reply|at|like"),
        QStringLiteral("/open-video?bvid=<BV>"),
        QStringLiteral("/open-settings"), QStringLiteral("/open-login"),
        QStringLiteral("/select-tab?index=<0-3>"),
        QStringLiteral("/theme?mode=light|dark|system|toggle"),
        QStringLiteral("/download?bvid=<BV>&qn=<qn>"),
        QStringLiteral("/update"),
        QStringLiteral("/check-update"), QStringLiteral("/download-update"),
        QStringLiteral("/")
    }));
    return QJsonDocument(h).toJson(QJsonDocument::Compact);
}

QByteArray OpenApiServer::listJson(const QString &path, int limit) const
{
    QJsonArray arr;
    const int cap = qBound(1, limit, 100);
    if (path == QLatin1String("/history") && m_settings) {
        const QVariantList list = m_settings->history();
        for (int i = 0; i < list.size() && i < cap; ++i)
            arr.append(QJsonObject::fromVariantMap(list.at(i).toMap()));
    } else if (path == QLatin1String("/favorites") && m_settings) {
        const QVariantList list = m_settings->favorites();
        for (int i = 0; i < list.size() && i < cap; ++i)
            arr.append(QJsonObject::fromVariantMap(list.at(i).toMap()));
    } else if (m_client) {
        const QString name = path.mid(1);
        const QVariantList items = m_client->snapshot(name, cap);
        for (const QVariant &v : items)
            arr.append(QJsonObject::fromVariantMap(v.toMap()));
    }
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

QByteArray OpenApiServer::downloadsJson() const
{
    QJsonArray arr;
    if (m_download) {
        VariantListModel *model = m_download->tasks();
        for (int i = 0; i < model->count(); ++i)
            arr.append(QJsonObject::fromVariantMap(model->get(i)));
    }
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

QByteArray OpenApiServer::updateJson() const
{
    UpdateChecker *u = UpdateChecker::instance();
    QJsonObject o;
    o.insert(QStringLiteral("localVersion"), u->localVersion());
    o.insert(QStringLiteral("remoteVersion"), u->remoteVersion());
    o.insert(QStringLiteral("platform"), u->platformName());
    o.insert(QStringLiteral("hasUpdate"), u->hasUpdate());
    o.insert(QStringLiteral("checking"), u->checking());
    o.insert(QStringLiteral("downloading"), u->downloading());
    o.insert(QStringLiteral("progress"), u->progress());
    o.insert(QStringLiteral("downloadedPath"), u->downloadedPath());
    o.insert(QStringLiteral("lastResult"), u->lastResult());
    o.insert(QStringLiteral("changelog"), u->changelog());
    o.insert(QStringLiteral("lastCheckAt"), m_settings ? m_settings->lastCheckAt() : QString());
    o.insert(QStringLiteral("autoCheck"),
             m_settings ? m_settings->autoCheckUpdate() : true);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

void OpenApiServer::invokeUi(const char *method, const QVariant &arg)
{
    if (!m_uiRoot) {
        qWarning("[api] 界面尚未就绪，忽略 %s", method);
        return;
    }
    if (arg.isValid())
        QMetaObject::invokeMethod(m_uiRoot, method, Q_ARG(QVariant, arg));
    else
        QMetaObject::invokeMethod(m_uiRoot, method);
}

QByteArray OpenApiServer::consoleHtml(const QString &token) const
{
    const QByteArray logs = Logger::instance()->recentText(60).toHtmlEscaped().toUtf8();
    const QJsonObject status = QJsonDocument::fromJson(statusJson()).object();
    QString rows;
    for (auto it = status.constBegin(); it != status.constEnd(); ++it)
        rows += QStringLiteral("<tr><th>%1</th><td>%2</td></tr>")
                    .arg(it.key().toHtmlEscaped(),
                         it.value().toVariant().toString().toHtmlEscaped());

    QString html = QStringLiteral(R"HTML(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>福瑞哔哩 · 开放 API</title>
<style>
:root{color-scheme:light dark}
body{margin:0;padding:24px;font:14px/1.6 -apple-system,"Segoe UI","Microsoft YaHei",sans-serif;
background:#f7f8fa;color:#18191c}
h1{font-size:20px;margin:0 0 4px}
h2{font-size:15px;margin:26px 0 8px;color:#00aeec}
.card{background:#fff;border:1px solid #e5e7eb;border-radius:12px;padding:14px 16px}
table{border-collapse:collapse;width:100%}
th,td{text-align:left;padding:4px 8px;font-size:13px;border-bottom:1px solid #f1f2f4}
th{color:#61666d;font-weight:500;width:40%}
pre{background:#0f1115;color:#e6e7ea;border-radius:12px;padding:14px;overflow:auto;
font:12px/1.5 ui-monospace,Consolas,monospace;max-height:340px}
code{background:#eef1f5;border-radius:4px;padding:1px 5px}
ul{padding-left:20px;margin:6px 0}
a{color:#00aeec}
.btn{display:inline-block;padding:8px 16px;border-radius:999px;background:#00aeec;color:#fff;
font-size:13px;font-weight:500;text-decoration:none;border:0}
.btn.ghost{background:transparent;color:#00aeec;border:1px solid #00aeec}
.btnrow{display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin:0 0 10px}
.hint{color:#9499a0;font-size:12px}
</style></head><body>
<h1>福瑞哔哩 · 开放 API</h1>
<div style="color:#61666d">本机 HTTP/JSON 服务。脚本用 <code>curl %ADDR%/status</code> 即可接入。</div>
<h2>状态</h2><div class="card"><table>%ROWS%</table></div>
<h2>接口</h2><div class="card"><ul>
<li><code>/status</code> 运行状态、账号、下载统计</li>
<li><code>/logs?lines=200</code> 最近日志（内存环）；<code>/logs?download=1</code> 下载 furui.log（<code>&amp;full=1</code> 整份、<code>&amp;bytes=</code> 指定字节数）</li>
<li><code>/history</code> / <code>/favorites</code> 本地历史与收藏</li>
<li><code>/recommend</code> / <code>/ranking</code> / <code>/search-results</code> / <code>/related</code> / <code>/comments</code> 当前列表（?limit=）</li>
<li><code>/downloads</code> 下载任务</li>
<li><code>/refresh</code> 刷新首页推荐；<code>/load-more</code> 加载下一页推荐</li>
<li><code>/following</code> / <code>/favorite-folders</code> / <code>/favorite-videos</code> 已关注 UP 主列表与云端收藏夹</li>
<li><code>/load-following</code> / <code>/load-more-following</code> 加载关注列表 / 下一页；<code>/load-more-user-videos</code> 加载当前 UP 主投稿的下一页</li>
<li><code>/sync-favorites</code> 触发同步云端收藏夹</li>
<li><code>/messages?limit=</code> 当前消息列表；<code>/load-messages?kind=reply|at|like</code> 切换分类</li>
<li><code>/search?keyword=</code> 触发搜索</li>
<li><code>/open-video?bvid=BV...</code> 打开视频页</li>
<li><code>/open-settings</code> / <code>/open-login</code> / <code>/select-tab?index=0-3</code></li>
<li><code>/theme?mode=light|dark|system|toggle</code> 切换浅色/深色外观</li>
<li><code>/download?bvid=BV...</code> 加入下载</li>
<li><code>/update</code> 在线升级状态（本地/远端版本、进度、更新说明）</li>
<li><code>/check-update</code> 触发检查更新；<code>/download-update</code> 开始下载</li>
</ul></div>
<h2>最近日志</h2>
<div class="btnrow">
<a class="btn" href="/logs?download=1">下载 furui.log</a>
<a class="btn ghost" href="/logs?download=1&amp;full=1">下载整份</a>
<span class="hint">%LOGHINT%</span>
</div>
<pre>%LOGS%</pre>
<div style="color:#9499a0;margin-top:18px;font-size:12px">页面每 15 秒自动刷新</div>
</body></html>)HTML");
    const QString tokenQuery = token.isEmpty()
        ? QString()
        : QStringLiteral("&token=") + token.toHtmlEscaped();
    html.replace(QStringLiteral("href=\"/logs?download=1\""),
                 QStringLiteral("href=\"/logs?download=1%1\"").arg(tokenQuery));
    html.replace(QStringLiteral("href=\"/logs?download=1&amp;full=1\""),
                 QStringLiteral("href=\"/logs?download=1&amp;full=1%1\"").arg(tokenQuery));
    html.replace(QStringLiteral("%ADDR%"),
                 token.isEmpty() ? address()
                                 : address() + QStringLiteral("/?token=") + token.toHtmlEscaped());
    html.replace(QStringLiteral("%ROWS%"), rows);
    html.replace(QStringLiteral("%LOGS%"), QString::fromUtf8(logs));
    // 下载按钮旁的一行说明：有没有文件、多大。没有文件时点下载会退回内存日志，
    // 这里直接说出来，免得用户以为「点了没反应」。
    const qint64 logBytes = Logger::instance()->fileSize();
    QString hint;
    if (logBytes > 0) {
        const double kb = double(logBytes) / 1024.0;
        const QString sizeText = kb >= 1024.0 ? QStringLiteral("%1 MB").arg(kb / 1024.0, 0, 'f', 1)
                                              : QStringLiteral("%1 KB").arg(kb, 0, 'f', 0);
        hint = QStringLiteral("furui.log · %1（默认下载最近 8 MB，整份用右侧按钮）").arg(sizeText);
    } else {
        hint = Logger::instance()->fileEnabled()
                   ? QStringLiteral("日志文件还没写入，下载会退回内存日志")
                   : QStringLiteral("未开启「写入日志文件」，下载会退回内存日志");
    }
    html.replace(QStringLiteral("%LOGHINT%"), hint.toHtmlEscaped());
    return html.toUtf8();
}

void OpenApiServer::handleRequest(QTcpSocket *socket, const QByteArray &request)
{
    const QString firstLine = QString::fromUtf8(request.left(request.indexOf('\r')));
    const QStringList parts = firstLine.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        respond(socket, 400, QStringLiteral("text/plain"), "Bad Request");
        return;
    }
    const QString method = parts.at(0);
    const QUrl url(parts.at(1));
    QString path = url.path();
    if (path.isEmpty())
        path = QStringLiteral("/");
    if (path.size() > 1 && path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (path != QLatin1String("/")) {
        // 兼容旧的路由形式：/xxx 与 /api/xxx 都按最后一段匹配。
        path = QStringLiteral("/") + path.section(QLatin1Char('/'), -1);
    }
    const QUrlQuery query(url);

    // 校验 Host：DNS rebinding 后浏览器仍以攻击者域名为 Host，回环免令牌不能放行它
    if (!validHostHeader(request, m_lanBound)) {
        respond(socket, 403, QStringLiteral("application/json; charset=utf-8"),
                "{\"error\":\"forbidden host\"}");
        return;
    }
    if (method == QLatin1String("OPTIONS")) {
        respond(socket, 200, QStringLiteral("text/plain"), "OK");
        return;
    }
    static const QSet<QString> readOnlyPaths = {
        QStringLiteral("/"), QStringLiteral("/index.html"), QStringLiteral("/favicon.ico"),
        QStringLiteral("/status"), QStringLiteral("/help"), QStringLiteral("/logs"),
        QStringLiteral("/history"), QStringLiteral("/favorites"), QStringLiteral("/recommend"),
        QStringLiteral("/ranking"), QStringLiteral("/search-results"), QStringLiteral("/related"),
        QStringLiteral("/comments"), QStringLiteral("/popular"), QStringLiteral("/following"),
        QStringLiteral("/favorite-folders"), QStringLiteral("/favorite-videos"),
        QStringLiteral("/messages"), QStringLiteral("/downloads"), QStringLiteral("/update")
    };
    const bool readOnlyGet = (method == QLatin1String("GET") || method == QLatin1String("HEAD"))
                             && readOnlyPaths.contains(path);
    if (untrustedBrowserRequest(request, readOnlyGet)) {
        respond(socket, 403, QStringLiteral("application/json; charset=utf-8"),
                "{\"error\":\"cross-origin request rejected\"}");
        return;
    }

    // 非回环来源强制校验令牌（局域网模式启动时已保证 token 非空）
    const QString token = m_settings ? m_settings->apiToken().trimmed() : QString();
    if (!isLoopbackPeer(socket)) {
        const QByteArray supplied = headerValue(request, "X-Furui-Token");
        const QString suppliedStr = supplied.isEmpty()
                                        ? query.queryItemValue(QStringLiteral("token"))
                                        : QString::fromUtf8(supplied);
        if (token.isEmpty() || suppliedStr != token) {
            respond(socket, 401, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"unauthorized\"}");
            return;
        }
    }

    // 所有会改变状态/触发动作的控制端点只接受 POST，避免被普通 GET 链接触发
    if (isControlPath(path) && method != QLatin1String("POST")) {
        respond(socket, 405, QStringLiteral("application/json; charset=utf-8"),
                "{\"error\":\"method not allowed, use POST\"}", "Allow: POST\r\n");
        return;
    }

    if (path == QLatin1String("/") || path == QLatin1String("/index.html")) {
        respond(socket, 200, QStringLiteral("text/html; charset=utf-8"), consoleHtml(token));
        return;
    }
    if (path == QLatin1String("/favicon.ico")) {
        respond(socket, 204, QStringLiteral("text/plain"), QByteArray());
        return;
    }
    if (path == QLatin1String("/status")) {
        respond(socket, 200, QStringLiteral("application/json; charset=utf-8"), statusJson());
        return;
    }
    if (path == QLatin1String("/help")) {
        respond(socket, 200, QStringLiteral("application/json; charset=utf-8"), helpJson());
        return;
    }
    if (path == QLatin1String("/logs")) {
        // 两种来源：
        //  - 默认：内存环形缓冲的最近 N 行（不受「写入日志文件」开关影响，随取随看）
        //  - download=1 / file=1：直接下发 furui.log 文件内容，浏览器/curl -O 存成
        //    furui.log 导出（车机、手机现场没有 adb，这是最省事的一条路）
        // 文件默认只读最近 8 MB（够覆盖一次复现），?bytes= 可调到最大 100 MB，
        // 整份要 ?full=1。整份一次性读进内存再写 socket，100 MB 在车机上太冒险。
        const bool download = query.queryItemValue(QStringLiteral("download")) == QLatin1String("1")
                              || query.queryItemValue(QStringLiteral("file")) == QLatin1String("1");
        if (download) {
            const bool full = query.queryItemValue(QStringLiteral("full")) == QLatin1String("1");
            qint64 bytes = query.queryItemValue(QStringLiteral("bytes")).toLongLong();
            if (bytes <= 0)
                bytes = full ? 0 : 8LL * 1024 * 1024;
            bytes = qBound(qint64(0), bytes, 100LL * 1024 * 1024);
            Logger::instance()->flushNow();
            const QString logFile = Logger::instance()->filePath();
            if (QFileInfo::exists(logFile) && QFileInfo(logFile).size() > 0) {
                streamFileTail(socket, logFile, bytes,
                               QByteArray("Content-Disposition: attachment; filename=\"furui.log\"\r\n"));
                return;
            }
            // 没开「写入日志文件」或文件还没建立：退回环形缓冲，至少能拿到本次会话
        }
        int lines = query.queryItemValue(QStringLiteral("lines")).toInt();
        if (lines <= 0)
            lines = 300;
        // 以前下限卡在 20，传 ?lines=5 会悄悄变成 20 行，调用方以为参数没生效
        lines = qBound(1, lines, 2000);
        QByteArray body = Logger::instance()->recentText(lines).toUtf8();
        if (body.isEmpty())
            body = QStringLiteral("（暂无日志）").toUtf8();
        respond(socket, 200, QStringLiteral("text/plain; charset=utf-8"), body,
                download ? QByteArray("Content-Disposition: attachment; filename=\"furui-logs.txt\"\r\n")
                         : QByteArray());
        return;
    }
    if (path == QLatin1String("/history") || path == QLatin1String("/favorites")
        || path == QLatin1String("/recommend") || path == QLatin1String("/ranking")
        || path == QLatin1String("/search-results") || path == QLatin1String("/related")
        || path == QLatin1String("/comments") || path == QLatin1String("/popular")
        || path == QLatin1String("/following") || path == QLatin1String("/favorite-folders")
        || path == QLatin1String("/favorite-videos") || path == QLatin1String("/messages")) {
        // snapshot 的名字与路径不同名（search-results → search）
        if (path == QLatin1String("/search-results")) {
            QJsonArray arr;
            int limit = query.queryItemValue(QStringLiteral("limit")).toInt();
            if (limit <= 0)
                limit = 60;
            limit = qBound(1, limit, 100);
            if (m_client) {
                for (const QVariant &v : m_client->snapshot(QStringLiteral("search"), limit))
                    arr.append(QJsonObject::fromVariantMap(v.toMap()));
            }
            respond(socket, 200, QStringLiteral("application/json; charset=utf-8"),
                    QJsonDocument(arr).toJson(QJsonDocument::Compact));
            return;
        }
        int limit = query.queryItemValue(QStringLiteral("limit")).toInt();
        if (limit <= 0)
            limit = 60;
        respond(socket, 200, QStringLiteral("application/json; charset=utf-8"),
                listJson(path, limit));
        return;
    }
    if (path == QLatin1String("/downloads")) {
        respond(socket, 200, QStringLiteral("application/json; charset=utf-8"), downloadsJson());
        return;
    }
    if (path == QLatin1String("/update")) {
        respond(socket, 200, QStringLiteral("application/json; charset=utf-8"), updateJson());
        return;
    }

    QString result;
    if (path == QLatin1String("/refresh")) {
        if (m_client)
            m_client->refreshHome();
        result = QStringLiteral("refreshing");
    } else if (path == QLatin1String("/load-more")) {
        if (m_client)
            m_client->loadMoreHome();
        result = QStringLiteral("loading more home");
    } else if (path == QLatin1String("/sync-favorites")) {
        if (m_client)
            m_client->refreshFavorites();
        result = QStringLiteral("syncing favorites");
    } else if (path == QLatin1String("/load-following")) {
        if (m_client)
            m_client->loadFollowing();
        result = QStringLiteral("loading following");
    } else if (path == QLatin1String("/load-more-following")) {
        if (m_client)
            m_client->loadMoreFollowing();
        result = QStringLiteral("loading more following");
    } else if (path == QLatin1String("/load-more-user-videos")) {
        if (m_client)
            m_client->loadMoreUserVideos();
        result = QStringLiteral("loading more user videos");
    } else if (path == QLatin1String("/load-messages")) {
        QString kind = query.queryItemValue(QStringLiteral("kind")).trimmed();
        if (kind != QLatin1String("at") && kind != QLatin1String("like"))
            kind = QStringLiteral("reply");
        if (m_client)
            m_client->loadMessages(kind);
        result = QStringLiteral("loading messages ") + kind;
    } else if (path == QLatin1String("/search")) {
        const QString keyword =
            query.queryItemValue(QStringLiteral("keyword"), QUrl::FullyDecoded).trimmed();
        if (keyword.isEmpty()) {
            respond(socket, 400, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"missing keyword\"}");
            return;
        }
        if (m_client)
            m_client->search(keyword, 1);
        invokeUi("openSearch", QVariant::fromValue(keyword));
        result = QStringLiteral("search started");
    } else if (path == QLatin1String("/open-video")) {
        const QString bvid = query.queryItemValue(QStringLiteral("bvid")).trimmed();
        if (bvid.isEmpty()) {
            respond(socket, 400, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"missing bvid\"}");
            return;
        }
        invokeUi("openVideo", bvid);
        result = QStringLiteral("opening ") + bvid;
    } else if (path == QLatin1String("/open-settings")) {
        invokeUi("openSettings");
        result = QStringLiteral("opening settings");
    } else if (path == QLatin1String("/open-login")) {
        invokeUi("openLogin");
        result = QStringLiteral("opening login");
    } else if (path == QLatin1String("/theme")) {
        // 外观切换：mode=light|dark|system|toggle
        const QString mode =
            query.queryItemValue(QStringLiteral("mode")).trimmed().toLower();
        if (mode == QLatin1String("toggle")) {
            invokeUi("toggleTheme");
            result = QStringLiteral("theme toggled");
        } else if (mode == QLatin1String("light") || mode == QLatin1String("dark")
                   || mode == QLatin1String("system")) {
            invokeUi("setThemeMode", mode);
            result = QStringLiteral("theme ") + mode;
        } else {
            respond(socket, 400, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"mode must be light|dark|system|toggle\"}");
            return;
        }
    } else if (path == QLatin1String("/select-tab")) {
        // 一级 tab 已从 5 个减为 4 个（下载入口并入「我的」页），
        // 旧的 index=4（我的）兼容映射到 3。
        int index = query.queryItemValue(QStringLiteral("index")).toInt();
        if (index == 4)
            index = 3;
        if (index < 0 || index > 3) {
            respond(socket, 400, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"index out of range\"}");
            return;
        }
        invokeUi("selectTab", index);
        result = QStringLiteral("tab ") + QString::number(index);
    } else if (path == QLatin1String("/download")) {
        const QString bvid = query.queryItemValue(QStringLiteral("bvid")).trimmed();
        if (bvid.isEmpty() || !m_download) {
            respond(socket, 400, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"missing bvid\"}");
            return;
        }
        const int qn = query.queryItemValue(QStringLiteral("qn")).toInt();
        m_download->enqueueBvid(bvid, qn);
        result = QStringLiteral("queued ") + bvid;
    } else if (path == QLatin1String("/check-update")) {
        if (UpdateChecker::instance()->checking()) {
            respond(socket, 409, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"already checking\"}");
            return;
        }
        UpdateChecker::instance()->checkForUpdates();
        result = QStringLiteral("checking");
    } else if (path == QLatin1String("/download-update")) {
        UpdateChecker *u = UpdateChecker::instance();
        if (u->remoteVersion().isEmpty()) {
            respond(socket, 409, QStringLiteral("application/json; charset=utf-8"),
                    "{\"error\":\"no update info yet, call /check-update first\"}");
            return;
        }
        u->downloadUpdate();
        result = QStringLiteral("downloading ") + u->remoteVersion();
    } else {
        respond(socket, 404, QStringLiteral("application/json; charset=utf-8"),
                "{\"error\":\"unknown endpoint, see /help\"}");
        return;
    }

    qInfo("[api] %s → %s", qUtf8Printable(path), qUtf8Printable(result));
    QJsonObject o;
    o.insert(QStringLiteral("result"), result);
    respond(socket, 200, QStringLiteral("application/json; charset=utf-8"),
            QJsonDocument(o).toJson(QJsonDocument::Compact));
}
