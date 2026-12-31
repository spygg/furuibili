#include "imageprovider.h"

#include "mediaproxy.h"
#include "3rd/qrcodegen.hpp"

#include <QCache>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QQuickTextureFactory>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <memory>

namespace {
// QCache 的 totalCost 以 insert() 传入的 cost 为单位；这里按图像字节数计费。
// 缓存只是避免同一张封面在列表滚动时反复解码，32 MiB 足够覆盖几屏卡片，
// 车机 / 平板 / 手机上也比原先的 96 MiB 省下大量常驻内存。
constexpr int kMemoryCacheBytes = 32 * 1024 * 1024;
constexpr int kMaxDiskFiles = 400;
constexpr qint64 kMaxDiskBytes = 64LL * 1024 * 1024;
QCache<QString, QImage> g_memory(kMemoryCacheBytes);
QMutex g_memoryMutex;

QString cacheDir()
{
    static const QString dir = [] {
        QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (base.isEmpty())
            base = QDir::tempPath() + QStringLiteral("/biliqml");
        const QString path = base + QStringLiteral("/images");
        QDir().mkpath(path);
        return path;
    }();
    return dir;
}

// 每 5 分钟清理一次磁盘缓存：按最近使用时间保留最新的文件，
// 同时限制「最多 400 张 / 总大小 64 MiB」，避免车机/手机存储被慢慢写满。
void pruneDiskCache()
{
    static QMutex pruneMutex;
    static qint64 lastPrune = 0;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QMutexLocker locker(&pruneMutex);
    if (now - lastPrune < 300)
        return;
    lastPrune = now;

    QFileInfoList files = QDir(cacheDir()).entryInfoList(
        QStringList{QStringLiteral("*.img")}, QDir::Files, QDir::NoSort);
    if (files.isEmpty())
        return;
    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() > b.lastModified();
    });

    qint64 keptBytes = 0;
    int kept = 0;
    for (const QFileInfo &file : files) {
        const qint64 size = file.size();
        if (kept >= kMaxDiskFiles || keptBytes + size > kMaxDiskBytes) {
            QFile::remove(file.absoluteFilePath());
        } else {
            ++kept;
            keptBytes += size;
        }
    }
}

// QQuickPixmapReader 线程里共用一个 NAM：连接复用，避免每张封面都建一套 DNS/socket 池
QNetworkAccessManager *threadNam()
{
    thread_local std::unique_ptr<QNetworkAccessManager> nam;
    if (!nam)
        nam = std::make_unique<QNetworkAccessManager>();
    return nam.get();
}
}

class ThumbFetch;
class ThumbResponse;

void attachThumbFetch(const QString &url, ThumbResponse *response);
void removeActiveFetch(const QString &url, ThumbFetch *fetch);

// 图片 provider 的 id 来自 QML，虽然入口是拼好的 base64 URL，仍要防止被构造的
// 本地文件 / 内网地址利用：只允许 B 站图床域名上的 http(s) 图片。
bool isAllowedImageUrl(const QString &url)
{
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty() || !u.userInfo().isEmpty())
        return false;
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        return false;
    const QString host = u.host().toLower();
    const QStringList domains{
        QStringLiteral("hdslb.com"),
        QStringLiteral("biliimg.com"),
        QStringLiteral("bilibili.com"),
    };
    for (const QString &d : domains) {
        if (host == d || host.endsWith(QLatin1Char('.') + d))
            return true;
    }
    return false;
}

class ThumbResponse : public QQuickImageResponse
{
    Q_OBJECT

public:
    explicit ThumbResponse(const QString &url, const QSize &requestedSize)
        : QQuickImageResponse()
        , m_url(url)
        , m_requestedSize(requestedSize)
    {
        QImage cachedImage;
        {
            QMutexLocker locker(&g_memoryMutex);
            if (QImage *cached = g_memory.object(memKey()))
                cachedImage = *cached;
        }
        if (!cachedImage.isNull()) {
            m_fromMemoryCache = true;
            QTimer::singleShot(0, this, [this, cachedImage] { finishWith(cachedImage); });
            return;
        }
        if (!isAllowedImageUrl(m_url)) {
            qWarning("[img] 拒绝不允许的图片地址：%s", qUtf8Printable(m_url.left(120)));
            QTimer::singleShot(0, this, [this] { finishWith(QImage()); });
            return;
        }
        attachThumbFetch(m_url, this);
    }

    ~ThumbResponse() override
    {
        detachFetch();
    }

    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override
    {
        if (m_cancelled || m_finished)
            return;
        m_cancelled = true;
        detachFetch();
        m_finished = true;
        emit finished();
    }

private:
    friend class ThumbFetch;

    void detachFetch();

    void finishWith(const QImage &image)
    {
        if (m_cancelled || m_finished)
            return;
        m_finished = true;
        m_fetch = nullptr;
        if (m_fromMemoryCache) {
            // 内存命中拿到的已经是按目标尺寸缩放并拷贝过的图，不必再缩放和回写缓存
            m_image = image;
        } else {
            m_image = scaledForDisplay(image);
            if (!m_image.isNull()) {
                QMutexLocker locker(&g_memoryMutex);
                g_memory.insert(memKey(), new QImage(m_image), int(m_image.sizeInBytes()));
            }
        }
        emit finished();
    }

    // 目标解码尺寸：用请求方尺寸把超大原图缩到纹理所需的量级，缓存 key 带上尺寸，
    // 避免「小尺寸请求污染大尺寸缓存」或「全尺寸纹理每卡占几 MB 显存」。
    QSize targetSize() const
    {
        if (m_requestedSize.width() <= 0 || m_requestedSize.height() <= 0)
            return QSize();
        QSize t = m_requestedSize;
        t.scale(1280, 1280, Qt::KeepAspectRatio);
        return t;
    }

    QString memKey() const
    {
        const QSize t = targetSize();
        if (t.isEmpty())
            return m_url;
        return m_url + QLatin1Char('@') + QString::number(t.width())
                + QLatin1Char('x') + QString::number(t.height());
    }

    QImage scaledForDisplay(const QImage &src) const
    {
        const QSize t = targetSize();
        if (src.isNull() || t.isEmpty()
                || (src.width() <= t.width() && src.height() <= t.height()))
            return src;
        return src.scaled(t, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    QString m_url;
    QSize m_requestedSize;
    ThumbFetch *m_fetch = nullptr;
    QImage m_image;
    bool m_cancelled = false;
    bool m_finished = false;
    bool m_fromMemoryCache = false;
};

// 同一 URL 的并发请求合并成一次网络下载：快速滚动时多张卡片请求同一封面
// 只会发一条请求，结果分发给所有等待的 response。
class ThumbFetch : public QObject
{
public:
    explicit ThumbFetch(const QString &url)
        : QObject()
        , m_url(url)
    {
    }

    ~ThumbFetch() override
    {
        cancelReply();
    }

    void addWaiter(ThumbResponse *response)
    {
        if (!response)
            return;
        response->m_fetch = this;
        m_waiters.append(response);
        if (!m_started)
            start();
    }

    void removeWaiter(ThumbResponse *response)
    {
        for (int i = m_waiters.size() - 1; i >= 0; --i) {
            if (m_waiters.at(i).data() == response || m_waiters.at(i).isNull())
                m_waiters.removeAt(i);
        }
        if (!m_done && m_waiters.isEmpty())
            abandon();
    }

private:
    QString cacheFile() const
    {
        const QString key = QString::fromLatin1(
            QCryptographicHash::hash(m_url.toUtf8(), QCryptographicHash::Md5).toHex());
        return cacheDir() + QLatin1Char('/') + key + QStringLiteral(".img");
    }

    void start()
    {
        if (m_started)
            return;
        m_started = true;

        const QString file = cacheFile();
        if (QFile::exists(file)) {
            QImage image;
            if (image.load(file)) {
                // 磁盘缓存命中也更新最近使用时间（节流 24h 一次，避免每次滚动刷 IO），
                // 否则 pruneDiskCache 按 lastModified 淘汰时会把热门封面当旧文件删掉。
                const QFileInfo fi(file);
                if (fi.lastModified() < QDateTime::currentDateTime().addDays(-1)) {
                    QFile touch(file);
                    if (touch.open(QIODevice::ReadWrite))
                        touch.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
                }
                pruneDiskCache();
                QTimer::singleShot(0, this, [this, image] { finish(image); });
                return;
            }
            QFile::remove(file); // 坏缓存清掉，避免每次都命中解码失败
        }

        // NAM 在请求线程共享，不要在每次请求里新建
        QNetworkRequest request{QUrl(m_url)};
        request.setRawHeader("User-Agent", MediaProxy::userAgent());
        request.setRawHeader("Referer", "https://www.bilibili.com/");
        request.setRawHeader("Accept", "image/avif,image/webp,image/jpeg,image/*");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                             QNetworkRequest::PreferCache);
        request.setTransferTimeout(15000);
        constexpr qint64 kMaxImageBytes = 8 * 1024 * 1024;

        QNetworkReply *reply = threadNam()->get(request);
        reply->setReadBufferSize(kMaxImageBytes);
        m_reply = reply;
        connect(reply, &QNetworkReply::downloadProgress, this, [reply](qint64 received, qint64) {
            if (received > kMaxImageBytes) {
                reply->setProperty("furui_oversize", true);
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, this, [this, file] {
            QNetworkReply *reply = m_reply;
            m_reply = nullptr;
            if (!reply)
                return;
            reply->deleteLater();

            if (m_done)
                return;

            // 失败必须留痕：封面图走的是异步 provider，静默 emit finished() 时
            // 界面上只表现为「灰色占位」，很容易被误判成 QML 遮罩/渲染问题。
            if (reply->error() != QNetworkReply::NoError) {
                qWarning("[img] 加载失败：%s（%s / HTTP %d）",
                         qUtf8Printable(m_url),
                         qUtf8Printable(reply->errorString()),
                         reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
                finish(QImage());
                return;
            }

            if (reply->property("furui_oversize").toBool()) {
                qWarning("[img] 图片过大被拒绝：%s", qUtf8Printable(m_url));
                finish(QImage());
                return;
            }
            const QByteArray data = reply->readAll();
            if (data.size() > kMaxImageBytes) {
                qWarning("[img] 图片过大被拒绝：%s（%d 字节）", qUtf8Printable(m_url),
                         int(data.size()));
                finish(QImage());
                return;
            }
            QImage image;
            if (!image.loadFromData(data) || image.isNull()) {
                qWarning("[img] 解码失败：%s（%d 字节）", qUtf8Printable(m_url), int(data.size()));
                finish(QImage());
                return;
            }

            const bool needScale = image.width() > 1280 || image.height() > 1280;
            if (needScale)
                image = image.scaled(1280, 1280, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            // B 站封面基本都是 JPEG / WebP，未缩放时直接落盘原始字节，省掉一次
            // 解码后的 JPEG 重编码（滚动列表和播放页相关推荐能省下明显 CPU/IO）。
            const bool rawCacheable = !needScale
                && (data.startsWith("\xFF\xD8\xFF")
                    || (data.size() > 12 && data.startsWith("RIFF")
                        && data.mid(8, 4) == QByteArrayLiteral("WEBP")));
            bool cached = false;
            if (rawCacheable) {
                QSaveFile f(file);
                if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit())
                    cached = true;
                else
                    f.cancelWriting();
            } else {
                QSaveFile out(file);
                if (out.open(QIODevice::WriteOnly) && image.save(&out, "JPG", 85) && out.commit())
                    cached = true;
                else
                    out.cancelWriting();
            }
            if (cached)
                pruneDiskCache();
            finish(image);
        });
    }

    void finish(const QImage &image)
    {
        if (m_done)
            return;
        m_done = true;
        // 先摘掉活动表，避免分发过程中同 URL 的新请求挂到已完成的 fetch 上
        removeActiveFetch(m_url, this);
        const QList<QPointer<ThumbResponse>> waiters = m_waiters;
        m_waiters.clear();
        for (const QPointer<ThumbResponse> &waiter : waiters) {
            if (waiter)
                waiter->finishWith(image);
        }
        deleteLater();
    }

    void abandon()
    {
        if (m_done)
            return;
        m_done = true;
        cancelReply();
        removeActiveFetch(m_url, this);
        deleteLater();
    }

    void cancelReply()
    {
        if (QNetworkReply *reply = m_reply) {
            m_reply = nullptr;
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
    }

    QString m_url;
    QNetworkReply *m_reply = nullptr;
    QList<QPointer<ThumbResponse>> m_waiters;
    bool m_started = false;
    bool m_done = false;
};

void ThumbResponse::detachFetch()
{
    if (ThumbFetch *fetch = m_fetch) {
        m_fetch = nullptr;
        fetch->removeWaiter(this);
    }
}

namespace {
QHash<QString, QPointer<ThumbFetch>> &activeFetches()
{
    thread_local QHash<QString, QPointer<ThumbFetch>> fetches;
    return fetches;
}
}

void removeActiveFetch(const QString &url, ThumbFetch *fetch)
{
    auto &fetches = activeFetches();
    if (fetches.value(url).data() == fetch)
        fetches.remove(url);
}

void attachThumbFetch(const QString &url, ThumbResponse *response)
{
    auto &fetches = activeFetches();
    ThumbFetch *fetch = fetches.value(url).data();
    if (!fetch) {
        fetch = new ThumbFetch(url);
        fetches.insert(url, fetch);
    }
    fetch->addWaiter(response);
}

ThumbProvider::ThumbProvider() = default;

QQuickImageResponse *ThumbProvider::requestImageResponse(const QString &id, const QSize &requestedSize)
{
    QByteArray raw = id.toLatin1();
    raw.replace('-', '+').replace('_', '/');
    const QByteArray decoded = QByteArray::fromBase64(raw);
    const QString url = QString::fromUtf8(decoded);
    if (url.isEmpty())
        qWarning("[img] provider 收到无法解码的 id：%s", qUtf8Printable(id.left(80)));
    // 封面请求量很大，成功路径不再逐张打日志，避免滚动列表时刷屏、拖慢主线程
    return new ThumbResponse(url, requestedSize);
}

// ---------------------------------------------------------------- QR code ----

QrProvider::QrProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage QrProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    // id 是 base64url(text)：二维码内容是 https 链接，带 '/'，不能直接放进 URL 路径
    QByteArray raw = id.toLatin1();
    raw.replace('-', '+').replace('_', '/');
    const QString text = QString::fromUtf8(QByteArray::fromBase64(raw));

    if (size)
        *size = QSize(0, 0);
    if (text.isEmpty())
        return QImage();

    std::unique_ptr<qrcodegen::QrCode> qr;
    try {
        qr.reset(new qrcodegen::QrCode(qrcodegen::QrCode::encodeText(
            text.toUtf8().constData(), qrcodegen::QrCode::Ecc::MEDIUM)));
    } catch (...) {
        // 超长内容会抛 DataTooLongException；渲染线程里绝不能让异常逸出
        qWarning("[qr] 编码失败：内容过长");
        return QImage();
    }

    const int modules = qr->getSize();
    const int quiet = 2;                    // 静区：2 个模块，扫码器识别余量足够
    const int total = modules + quiet * 2;
    const int target = requestedSize.isValid() && requestedSize.width() > 0
                           ? qMin(requestedSize.width(), requestedSize.height() > 0
                                                            ? requestedSize.height()
                                                            : requestedSize.width())
                           : 480;
    const int scale = qMax(1, target / total);
    const int side = total * scale;

    // RGB32（非预乘、无 alpha）：Qt 6 Android 的纹理上传对预乘图像 + 描边不稳定，
    // 登录码一旦被画成黑块就没法扫，这里只用纯填充、不描边。
    QImage image(side, side, QImage::Format_RGB32);
    image.fill(Qt::white);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    for (int y = 0; y < modules; ++y) {
        for (int x = 0; x < modules; ++x) {
            if (qr->getModule(x, y)) {
                painter.drawRect((x + quiet) * scale, (y + quiet) * scale, scale, scale);
            }
        }
    }
    painter.end();

    if (size)
        *size = image.size();
    return image;
}

#include "imageprovider.moc"

