#include "imageprovider.h"

#include "mediaproxy.h"
#include "3rd/qrcodegen.hpp"

#include <QCache>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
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

namespace {
QCache<QString, QImage> g_memory(96 * 1024); // 约 96 MB 上限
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
        if (m_nam)
            m_nam->deleteLater();
    }

    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override
    {
        m_cancelled = true;
        if (m_reply) {
            m_reply->abort();
            m_reply = nullptr;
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
            g_memory.insert(m_url, new QImage(m_image));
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

        // 本对象所属线程即请求线程（QQuickPixmapReader），NAM 必须在该线程创建
        m_nam = new QNetworkAccessManager(this);

        QNetworkRequest request{QUrl(m_url)};
        request.setRawHeader("User-Agent", MediaProxy::userAgent());
        request.setRawHeader("Referer", "https://www.bilibili.com/");
        request.setRawHeader("Accept", "image/avif,image/webp,image/jpeg,image/*");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                             QNetworkRequest::PreferCache);

        m_reply = m_nam->get(request);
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
            finishWith(image);
        });
    }

    QString m_url;
    QNetworkAccessManager *m_nam = nullptr;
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

    qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(
        text.toUtf8().constData(), qrcodegen::QrCode::Ecc::MEDIUM);

    const int modules = qr.getSize();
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
            if (qr.getModule(x, y)) {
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

