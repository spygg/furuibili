#include "castmanager.h"

#include "logger.h"

#include <QDebug>
#include <QHostAddress>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#endif

namespace {
constexpr const char *kSsdpAddr = "239.255.255.250";
constexpr quint16 kSsdpPort = 1900;
constexpr const char *kTarget = "urn:schemas-upnp-org:device:MediaRenderer:1";
constexpr const char *kAvService = "urn:schemas-upnp-org:service:AVTransport:1";
constexpr const char *kRcService = "urn:schemas-upnp-org:service:RenderingControl:1";

bool isLanLocation(const QString &location)
{
    const QUrl url(location);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        return false;
    const QString host = url.host().toLower();
    if (host == QLatin1String("localhost") || host.endsWith(QLatin1String(".localhost")))
        return false;
    QHostAddress addr;
    if (addr.setAddress(host)) {
        if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
            const quint32 ip = addr.toIPv4Address();
            return (ip >> 24) == 10
                || ((ip >> 20) == 0xAC1) // 172.16.0.0/12
                || ((ip >> 16) == 0xC0A8) // 192.168.0.0/16
                || ((ip >> 16) == 0xA9FE) // 169.254.0.0/16
                || (ip >> 24) == 127;
        }
        return addr.isLoopback() || addr.isLinkLocal() || addr.isSiteLocal();
    }
    return true; // 局域网主机名（如 TV.lan）允许
}

QString escapeXml(const QString &s)
{
    QString out = s;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    out.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
    return out;
}

// DIDL-Lite 元数据：多数电视不传标题也能播，但有些（小米/索尼）必须拿到
// object.item.videoItem 才肯进播放队列，所以带上最小可用描述。
QString didlMeta(const QString &title, const QString &url)
{
    return QStringLiteral(
               "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
               "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\" "
               "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
               "<item id=\"0\" parentID=\"-1\" restricted=\"1\">"
               "<dc:title>%1</dc:title>"
               "<upnp:class>object.item.videoItem</upnp:class>"
               "<res protocolInfo=\"http-get:*:video/mp4:*\">%2</res>"
               "</item></DIDL-Lite>")
        .arg(escapeXml(title), escapeXml(url));
}
} // namespace

CastManager *CastManager::instance()
{
    static CastManager self;
    return &self;
}

CastManager::CastManager(QObject *parent)
    : QObject(parent)
{
    m_scanTimer = new QTimer(this);
    m_scanTimer->setSingleShot(true);
    connect(m_scanTimer, &QTimer::timeout, this, &CastManager::onScanTimeout);

    m_stateTimer = new QTimer(this);
    m_stateTimer->setInterval(8000);
    connect(m_stateTimer, &QTimer::timeout, this, &CastManager::onStateTimer);

    connect(&m_socket, &QUdpSocket::readyRead, this, &CastManager::onReadyRead);
    connect(&m_nam, &QNetworkAccessManager::finished, this,
            [this](QNetworkReply *reply) {
                // 描述和 SOAP 两条异步链共用一个 NAM，按 castKind 分流
                if (reply->property("castKind").toString() == QStringLiteral("soap"))
                    onSoapFinished(reply);
                else
                    onDescriptionFinished(reply);
            });
}

QUrl CastManager::resolveUrl(const QString &base, const QString &ref) const
{
    const QUrl b(base);
    const QUrl r(ref);
    return r.isRelative() ? b.resolved(r) : r;
}

void CastManager::emitStatus(const QString &text)
{
    m_status = text;
    emit statusChanged();
    qInfo("[cast] %s", qUtf8Printable(text));
}

void CastManager::setConnected(bool on, const QString &name)
{
    if (m_connected == on && m_deviceName == name)
        return;
    m_connected = on;
    m_deviceName = name;
    emit connectedChanged();
    if (on) {
        m_stateTimer->start();
    } else {
        m_stateTimer->stop();
        m_playbackState.clear();
        m_volume = -1;
        emit playbackStateChanged();
        emit volumeChanged();
    }
}

#ifdef Q_OS_ANDROID
void CastManager::acquireAndroidMulticastLock()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (ctx.isValid())
        QJniObject::callStaticMethod<void>("cn/furui/bilibili/CastHelper", "acquire",
                                           "(Landroid/content/Context;)V", ctx.object());
#endif
}

void CastManager::releaseAndroidMulticastLock()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject::callStaticMethod<void>("cn/furui/bilibili/CastHelper", "release", "()V");
#endif
}
#endif

void CastManager::startScan()
{
    if (m_scanning)
        return;
#ifdef Q_OS_ANDROID
    acquireAndroidMulticastLock();
#endif
    ++m_scanGen;
    m_devices.clear();
    m_rawDevices.clear();
    m_seenLocations.clear();
    emit devicesChanged();
    m_scanning = true;
    emit scanningChanged();
    emitStatus(QStringLiteral("正在搜索电视 / 盒子…"));

    // 绑到随机端口即可：SSDP 的响应是单播回这个源的，不需要占 1900。
    // ShareAddress 让同一网络上别的 SSDP 监听者也能共存。
    if (m_socket.state() != QUdpSocket::BoundState) {
        if (!m_socket.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress)) {
            emitStatus(QStringLiteral("无法绑定网络端口，投屏不可用"));
#ifdef Q_OS_ANDROID
            releaseAndroidMulticastLock();
#endif
            m_scanning = false;
            emit scanningChanged();
            return;
        }
    }
    m_socket.joinMulticastGroup(QHostAddress(QString::fromLatin1(kSsdpAddr)));
    sendM_search();
    m_scanTimer->start(6000);
}

void CastManager::stopScan()
{
    // 先释放组播锁（Java 侧未持有时为空操作），即使扫描因 bind 失败提前退出也不漏锁
#ifdef Q_OS_ANDROID
    releaseAndroidMulticastLock();
#endif
    if (!m_scanning)
        return;
    ++m_scanGen;
    m_scanning = false;
    m_scanTimer->stop();
    m_socket.leaveMulticastGroup(QHostAddress(QString::fromLatin1(kSsdpAddr)));
    emit scanningChanged();
    if (m_rawDevices.isEmpty())
        emitStatus(QStringLiteral("没找到可投屏设备，请确认电视与本机在同一 Wi-Fi"));
}

void CastManager::sendM_search()
{
    const QByteArray packet =
        "M-SEARCH * HTTP/1.1\r\n"
        "HOST: 239.255.255.250:1900\r\n"
        "MAN: \"ssdp:discover\"\r\n"
        "MX: 3\r\n"
        "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
        "\r\n";
    const qint64 sent = m_socket.writeDatagram(
        packet, QHostAddress(QString::fromLatin1(kSsdpAddr)), kSsdpPort);
    qInfo("[cast] SSDP M-SEARCH 已发出 bytes=%lld", static_cast<long long>(sent));
}

void CastManager::onReadyRead()
{
    while (m_socket.hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(qMax<qint64>(0, m_socket.pendingDatagramSize()));
        QHostAddress sender;
        quint16 port = 0;
        m_socket.readDatagram(datagram.data(), datagram.size(), &sender, &port);
        const QString text = QString::fromLatin1(datagram);

        // 只要 LOCATION：设备类型交给描述 XML 判定（很多电视 root 设备也会回 SSDP）
        QString location;
        const auto lines = text.split(QLatin1Char('\n'));
        for (const QString &raw : lines) {
            const QString line = raw.trimmed();
            if (line.startsWith(QStringLiteral("LOCATION:"), Qt::CaseInsensitive)) {
                location = line.mid(9).trimmed();
                break;
            }
        }
        if (location.isEmpty() || !isLanLocation(location)
            || m_seenLocations.contains(location))
            continue;
        m_seenLocations.insert(location);
        fetchDescription(location);
    }
}

void CastManager::onScanTimeout()
{
    stopScan();
    emitStatus(QStringLiteral("找到 %1 台可投屏设备").arg(m_rawDevices.size()));
}

void CastManager::fetchDescription(const QString &location)
{
    QNetworkRequest req;
    req.setUrl(QUrl(location));
    req.setAttribute(QNetworkRequest::User, location);
    req.setTransferTimeout(5000);
    QNetworkReply *reply = m_nam.get(req);
    reply->setProperty("castKind", QStringLiteral("description"));
    reply->setProperty("castGen", QVariant::fromValue<qulonglong>(m_scanGen));
    constexpr qint64 kMaxDescriptionBytes = 512 * 1024;
    reply->setReadBufferSize(kMaxDescriptionBytes);
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > kMaxDescriptionBytes) {
            reply->setProperty("castOversize", true);
            reply->abort();
        }
    });
}

void CastManager::onDescriptionFinished(QNetworkReply *reply)
{
    if (reply->property("castKind").toString() != QStringLiteral("description")) {
        reply->deleteLater();
        return;
    }
    const QString location = reply->request()
                                 .attribute(QNetworkRequest::User)
                                 .toString();
    const qulonglong gen = reply->property("castGen").toULongLong();
    const bool stale = gen != m_scanGen || !m_scanning;
    const bool failed = reply->error() != QNetworkReply::NoError
                        || reply->property("castOversize").toBool()
                        || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200;
    const QByteArray bytes = failed ? QByteArray() : reply->readAll();
    reply->deleteLater();
    if (stale || bytes.isEmpty() || bytes.size() > 512 * 1024)
        return;

    QXmlStreamReader xml(bytes);
    Device dev;
    dev.location = location;
    dev.host = QUrl(location).host();
    bool isRenderer = false;
    QString serviceType, controlUrl;
    QStringList avServices, rcServices;

    auto parseService = [&](const QUrl &base) {
        if (serviceType == QString::fromLatin1(kAvService))
            avServices.append(resolveUrl(base.toString(), controlUrl).toString());
        else if (serviceType == QString::fromLatin1(kRcService))
            rcServices.append(resolveUrl(base.toString(), controlUrl).toString());
    };

    while (!xml.atEnd() && !xml.hasError()) {
        xml.readNext();
        if (!xml.isStartElement())
            continue;
        const QStringView name = xml.name();
        if (name == QStringLiteral("deviceType")) {
            if (xml.readElementText().trimmed() == QString::fromLatin1(kTarget))
                isRenderer = true;
        } else if (name == QStringLiteral("friendlyName")) {
            dev.name = xml.readElementText().trimmed();
        } else if (name == QStringLiteral("modelName")) {
            dev.model = xml.readElementText().trimmed();
        } else if (name == QStringLiteral("UDN")) {
            dev.uuid = xml.readElementText().trimmed();
        } else if (name == QStringLiteral("service")) {
            serviceType.clear();
            controlUrl.clear();
            while (!xml.atEnd()) {
                xml.readNext();
                if (xml.isEndElement() && xml.name() == QStringLiteral("service"))
                    break;
                if (!xml.isStartElement())
                    continue;
                if (xml.name() == QStringLiteral("serviceType"))
                    serviceType = xml.readElementText().trimmed();
                else if (xml.name() == QStringLiteral("controlURL"))
                    controlUrl = xml.readElementText().trimmed();
            }
            parseService(QUrl(location));
        }
    }

    // 有些设备 deviceType 写在嵌套的 embedded device 里，宽松一点：
    // 只要有 AVTransport 服务就认为是可投屏的。
    if (!isRenderer && avServices.isEmpty())
        return;
    if (dev.name.isEmpty())
        dev.name = dev.host;
    if (avServices.isEmpty())
        return;
    dev.avControlUrl = avServices.first();
    if (!rcServices.isEmpty())
        dev.rcControlUrl = rcServices.first();

    m_rawDevices.append(dev);
    QVariantMap item;
    item.insert(QStringLiteral("name"), dev.name);
    item.insert(QStringLiteral("model"), dev.model);
    item.insert(QStringLiteral("host"), dev.host);
    item.insert(QStringLiteral("uuid"), dev.uuid);
    m_devices.append(item);
    emit devicesChanged();
    emitStatus(QStringLiteral("发现设备：%1").arg(dev.name));
}

QNetworkReply *CastManager::soap(const QString &serviceType, const QString &action,
                                 const QString &inner, const QString &instanceId)
{
    if (m_current.avControlUrl.isEmpty())
        return nullptr;
    const QString controlUrl = serviceType == QString::fromLatin1(kAvService)
                                   ? m_current.avControlUrl
                                   : m_current.rcControlUrl;
    if (controlUrl.isEmpty())
        return nullptr;

    const QString envelope =
        QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                       "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                       "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
                       "<s:Body><u:%1 xmlns:u=\"%2\">%3</u:%1></s:Body></s:Envelope>")
            .arg(action, serviceType, inner.arg(instanceId));

    QNetworkRequest req;
    req.setUrl(QUrl(controlUrl));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("text/xml; charset=\"utf-8\""));
    req.setRawHeader("SOAPACTION",
                     QStringLiteral("\"%1#%2\"").arg(serviceType, action).toUtf8());
    req.setTransferTimeout(5000);
    QNetworkReply *reply = m_nam.post(req, envelope.toUtf8());
    reply->setProperty("castKind", QStringLiteral("soap"));
    reply->setProperty("castAction", action);
    return reply;
}

void CastManager::connectToDevice(int index)
{
    if (index < 0 || index >= m_rawDevices.size())
        return;
    m_current = m_rawDevices.at(index);
    setConnected(true, m_current.name);
    emitStatus(QStringLiteral("已选择 %1").arg(m_current.name));
    refreshState();
}

void CastManager::disconnectDevice()
{
    if (!m_connected)
        return;
    stop();
    m_current = Device();
    setConnected(false);
    emitStatus(QStringLiteral("已断开投屏"));
}

bool CastManager::cast(const QString &url, const QString &title)
{
    if (!m_connected) {
        emit errorOccurred(QStringLiteral("请先选择投屏设备"));
        emitStatus(QStringLiteral("请先选择投屏设备"));
        return false;
    }
    if (url.isEmpty()) {
        emit errorOccurred(QStringLiteral("没有可投屏的视频地址"));
        return false;
    }

    const QString inner =
        QStringLiteral("<InstanceID>%1</InstanceID>")
            .arg(QStringLiteral("0"))
        + QStringLiteral("<CurrentURI>%1</CurrentURI>").arg(escapeXml(url))
        + QStringLiteral("<CurrentURIMetaData>%1</CurrentURIMetaData>")
              .arg(escapeXml(didlMeta(title, url)));
    QNetworkReply *reply = soap(QString::fromLatin1(kAvService),
                                QStringLiteral("SetAVTransportURI"), inner);
    if (!reply) {
        emit errorOccurred(QStringLiteral("设备不支持播放控制"));
        return false;
    }
    // SetAVTransportURI 成功后才能 Play，串在回调里发，别并发
    reply->setProperty("castNext", QStringLiteral("Play"));
    emitStatus(QStringLiteral("正在推送到 %1…").arg(m_deviceName));
    return true;
}

void CastManager::play()
{
    soap(QString::fromLatin1(kAvService), QStringLiteral("Play"),
         QStringLiteral("<InstanceID>%1</InstanceID><Speed>1</Speed>"));
}

void CastManager::pause()
{
    soap(QString::fromLatin1(kAvService), QStringLiteral("Pause"),
         QStringLiteral("<InstanceID>%1</InstanceID>"));
}

void CastManager::stop()
{
    soap(QString::fromLatin1(kAvService), QStringLiteral("Stop"),
         QStringLiteral("<InstanceID>%1</InstanceID>"));
}

void CastManager::seek(int seconds)
{
    if (seconds < 0)
        return;
    const int h = seconds / 3600;
    const int m = (seconds % 3600) / 60;
    const int s = seconds % 60;
    const QString clock = QStringLiteral("%1:%2:%3")
                              .arg(h).arg(m, 2, 10, QLatin1Char('0'))
                              .arg(s, 2, 10, QLatin1Char('0'));
    soap(QString::fromLatin1(kAvService), QStringLiteral("Seek"),
         QStringLiteral("<InstanceID>%1</InstanceID><Unit>REL_TIME</Unit>"
                        "<Target>%2</Target>")
             .arg(QStringLiteral("0"), clock));
}

void CastManager::setVolume(int value)
{
    if (!m_connected)
        return;
    m_volume = qBound(0, value, 100);
    emit volumeChanged();
    soap(QString::fromLatin1(kRcService), QStringLiteral("SetVolume"),
         QStringLiteral("<InstanceID>0</InstanceID><Channel>Master</Channel>"
                        "<DesiredVolume>%1</DesiredVolume>")
             .arg(m_volume));
}

void CastManager::refreshState()
{
    if (!m_connected)
        return;
    soap(QString::fromLatin1(kAvService), QStringLiteral("GetTransportInfo"),
         QStringLiteral("<InstanceID>%1</InstanceID>"));
    if (!m_current.rcControlUrl.isEmpty())
        soap(QString::fromLatin1(kRcService), QStringLiteral("GetVolume"),
             QStringLiteral("<InstanceID>%1</InstanceID><Channel>Master</Channel>"));
}

void CastManager::onStateTimer()
{
    refreshState();
}

void CastManager::onSoapFinished(QNetworkReply *reply)
{
    if (reply->property("castKind").toString() != QStringLiteral("soap")) {
        reply->deleteLater();
        return;
    }
    const QString action = reply->property("castAction").toString();
    const QString next = reply->property("castNext").toString();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto netError = reply->error();
    const QString errText = reply->errorString();
    const QByteArray bytes = reply->readAll();
    const QString body = QString::fromUtf8(bytes);
    reply->deleteLater();

    // 超时/断网时 status==0 且 HTTP 码为 0，原代码只查 status>=400 会把超时当成
    // 推送成功并触发 next -> play()，弹出“正在播放”。
    if (netError != QNetworkReply::NoError || status < 200 || status >= 300) {
        qWarning("[cast] SOAP %s 失败 status=%d netErr=%d msg=%s",
                 qUtf8Printable(action), status, int(netError), qUtf8Printable(errText));
        if (action != QStringLiteral("GetTransportInfo")
                && action != QStringLiteral("GetVolume")) {
            if (status >= 400)
                emit errorOccurred(QStringLiteral("投屏指令被设备拒绝（HTTP %1）").arg(status));
            else
                emit errorOccurred(QStringLiteral("投屏指令未完成：%1").arg(
                    errText.isEmpty() ? QStringLiteral("设备无响应") : errText));
        }
        return; // 失败时不执行 next（不能把推送失败继续 play）
    }
    if (body.contains(QStringLiteral("<s:Fault"), Qt::CaseInsensitive)) {
        emit errorOccurred(QStringLiteral("设备拒绝了投屏指令（%1）").arg(action));
        return;
    }

    if (action == QStringLiteral("GetTransportInfo")) {
        QString state;
        if (body.contains(QStringLiteral("PLAYING"), Qt::CaseInsensitive))
            state = QStringLiteral("播放中");
        else if (body.contains(QStringLiteral("PAUSED"), Qt::CaseInsensitive))
            state = QStringLiteral("已暂停");
        else if (body.contains(QStringLiteral("STOPPED"), Qt::CaseInsensitive))
            state = QStringLiteral("已停止");
        else if (body.contains(QStringLiteral("TRANSITIONING"), Qt::CaseInsensitive))
            state = QStringLiteral("缓冲中");
        if (!state.isEmpty() && state != m_playbackState) {
            m_playbackState = state;
            emit playbackStateChanged();
        }
    } else if (action == QStringLiteral("GetVolume")) {
        QXmlStreamReader xml(body);
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement() && xml.name() == QStringLiteral("CurrentVolume")) {
                const int v = xml.readElementText().toInt();
                if (v != m_volume) {
                    m_volume = v;
                    emit volumeChanged();
                }
                break;
            }
        }
    } else if (action == QStringLiteral("SetAVTransportURI")) {
        emitStatus(QStringLiteral("已推送到 %1，正在播放").arg(m_deviceName));
    }

    // 用 next 驱动串行播放（并且只做一次，清掉属性防重复）
    if (!next.isEmpty()) {
        play();
    }
}
