#pragma once

#include <QQuickAsyncImageProvider>
#include <QQuickImageProvider>
#include <QQuickImageResponse>

// QML 侧通过 Bili.img(url) / Bili.cover(url,w) 得到 image://bili/<base64url>，
// 这里统一补 Referer、做内存 + 磁盘缓存，避免每次滚动都重新下载封面。
// 注意：requestImageResponse 在 QQuickPixmapReader 线程被调用，
// 每个响应对象自带 QNetworkAccessManager，不能共用主线程的实例。
class ThumbProvider : public QQuickAsyncImageProvider
{
public:
    ThumbProvider();

    QQuickImageResponse *requestImageResponse(const QString &id,
                                              const QSize &requestedSize) override;
};

// 同步二维码渲染：image://qr/<percent-encoded text>[?ec=M]
// 登录二维码内容是一条 https 链接，直接塞进 URL 路径即可；本地生成，
// 不需要联网也不需要任何 SDK。纠错等级默认中（M），车机远距离扫码也够用。
class QrProvider : public QQuickImageProvider
{
public:
    QrProvider();

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
