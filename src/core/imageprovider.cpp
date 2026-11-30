#include "imageprovider.h"

#include "mediaproxy.h"
#include "3rd/qrcodegen.hpp"

#include <QCache>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QQuickTextureFactory>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace {
// QCache 的 totalCost 以 insert() 传入的 cost 为单位；这里按图像字节数计费，
// 上限 96 MiB。原来写成 96*1024 且 insert 用默认 cost=1，等价于最多缓存
// 98304 张图（单张最大 1280x1280x4≈6MB 时理论占用可达数百 GB）。
QCache<QString, QImage> g_memory(96 * 1024 * 1024);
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

// 每 5 分钟清理一次磁盘缓存，最多保留 512 张，避免车机/手机存储被慢慢写满
void pruneDiskCache()
{
    static qint64 lastPrune = 0;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (now - lastPrune < 300)
        return;
    lastPrune = now;
    const QFileInfoList files = QDir(cacheDir()).entryInfoList(
        QStringList{QStringLiteral("*.img")}, QDir::Files, QDir::Time | QDir::Reversed);
    constexpr int kMaxFiles = 512;
    for (int i = kMaxFiles; i < files.size(); ++i)
        QFile::remove(files.at(i).absoluteFilePath());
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

class ThumbResponse : public QQuickImageResponse
{
    Q_OBJECT

public:
    explicit ThumbResponse(const QString &url)
        : QQuickImageResponse()
        , m_url(url)
    {
        QMutexLocker locker(&g_memoryMutex);
        if (QImage *cached = g_memory.object(m_url)) {
            m_image = *cached;
            if (!m_image.isNull()) {
                QTimer::singleShot(0, this, [this] { emit finished(); });
                return;
            }
        }
        load();
    }

    ~ThumbResponse() override
    {
        // NAM 是线程级共享的，只中断自己这条请求
        if (QNetworkReply *reply = m_reply) {
            m_reply = nullptr;
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
    }

    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override
    {
        m_cancelled = true;
        // 必须先把指针摘到局部变量：QNetworkReply::abort() 在同一个线程里会
        // 同步发出 finished，我们自己的回调会把 m_reply 置空，
        // 之后再写 m_reply->deleteLater() 就是空指针解引用 —— 表现为 QML 快速
        // 滚动列表时的随机 SIGSEGV（崩溃点还在 Qt6Core 的 deleteLater 里，
        // 从调用栈看完全不像业务代码的问题）。
        if (QNetworkReply *reply = m_reply) {
            m_reply = nullptr;
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();
        }
        emit finished();
    }

private:
    QString cacheFile() const
    {
        const QString key = QString::fromLatin1(
            QCryptographicHash::hash(m_url.toUtf8(), QCryptographicHash::Md5).toHex());
        return cacheDir() + QLatin1Char('/') + key + QStringLiteral(".img");
    }

    void finishWith(const QImage &image)
    {
        m_image = image;
        if (!m_image.isNull()) {
            QMutexLocker locker(&g_memoryMutex);
            g_memory.insert(m_url, new QImage(m_image), int(m_image.sizeInBytes()));
        }
        emit finished();
    }

    void load()
    {
        const QString file = cacheFile();
        if (QFile::exists(file)) {
            QImage image;
            if (image.load(file)) {
                QTimer::singleShot(0, this, [this, image] { finishWith(image); });
                return;
            }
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

        m_reply = threadNam()->get(request);
        connect(m_reply, &QNetworkReply::finished, this, [this, file] {
            QNetworkReply *reply = m_reply;
            m_reply = nullptr;
            if (!reply)
                return;
            reply->deleteLater();

            if (m_cancelled)
                return;

            // 失败必须留痕：封面图走的是异步 provider，静默 emit finished() 时
            // 界面上只表现为「灰色占位」，很容易被误判成 QML 遮罩/渲染问题。
            if (reply->error() != QNetworkReply::NoError) {
                qWarning("[img] 加载失败：%s（%s / HTTP %d）",
                         qUtf8Printable(m_url),
                         qUtf8Printable(reply->errorString()),
                         reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
                emit finished();
                return;
            }

            const QByteArray data = reply->readAll();
            QImage image;
            if (!image.loadFromData(data) || image.isNull()) {
                qWarning("[img] 解码失败：%s（%d 字节）", qUtf8Printable(m_url), int(data.size()));
                emit finished();
                return;
            }

            if (image.width() > 1280 || image.height() > 1280)
                image = image.scaled(1280, 1280, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            qDebug("[img] 成功 %dx%d（%d 字节） %s", image.width(), image.height(),
                   int(data.size()), qUtf8Printable(m_url));
            image.save(file, "JPG", 88);
            pruneDiskCache();
            finishWith(image);
        });
    }

    QString m_url;
    QNetworkReply *m_reply = nullptr;
    QImage m_image;
    bool m_cancelled = false;
};

ThumbProvider::ThumbProvider() = default;

QQuickImageResponse *ThumbProvider::requestImageResponse(const QString &id, const QSize &)
{
    QByteArray raw = id.toLatin1();
    raw.replace('-', '+').replace('_', '/');
    const QByteArray decoded = QByteArray::fromBase64(raw);
    const QString url = QString::fromUtf8(decoded);
    if (url.isEmpty())
        qWarning("[img] provider 收到无法解码的 id：%s", qUtf8Printable(id.left(80)));
    else
        qDebug("[img] 请求 %s", qUtf8Printable(url));
    return new ThumbResponse(url);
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

