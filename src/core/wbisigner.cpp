#include "wbisigner.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>

namespace {
// B 站前端 64 位重排表
constexpr int kMixinKeyEncTab[64] = {
    46, 47, 18, 2,  53, 8,  23, 32, 15, 50, 10, 31, 58, 3,  45, 35,
    27, 43, 5,  49, 33, 9,  42, 19, 29, 28, 14, 39, 12, 38, 41, 13,
    37, 48, 7,  16, 24, 55, 40, 61, 26, 17, 0,  1,  60, 51, 30, 4,
    22, 25, 54, 21, 56, 59, 6,  63, 57, 62, 11, 36, 20, 34, 44, 52
};
}

QString WbiSigner::md5Hex(const QString &text)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Md5).toHex());
}

QString WbiSigner::keyFromUrl(const QString &url)
{
    if (url.isEmpty())
        return QString();

    const int slash = url.lastIndexOf(QLatin1Char('/'));
    QString name = slash >= 0 ? url.mid(slash + 1) : url;
    const int dot = name.indexOf(QLatin1Char('.'));
    if (dot > 0)
        name = name.left(dot);
    return name;
}

QString WbiSigner::mixinKeyFrom(const QString &imgKey, const QString &subKey)
{
    const QString raw = imgKey + subKey;
    if (raw.size() < 64)
        return QString();

    QString out;
    out.reserve(32);
    for (int i = 0; i < 32; ++i)
        out.append(raw.at(kMixinKeyEncTab[i]));
    return out;
}

QString WbiSigner::sign(const QUrlQuery &params, const QString &mixinKey)
{
    QList<QPair<QString, QString>> items;
    const auto raw = params.queryItems(QUrl::FullyDecoded);
    items.reserve(raw.size() + 1);
    for (const auto &kv : raw)
        items.append({kv.first, kv.second});
    items.append({QStringLiteral("wts"),
                  QString::number(QDateTime::currentSecsSinceEpoch())});

    std::sort(items.begin(), items.end(),
              [](const QPair<QString, QString> &a, const QPair<QString, QString> &b) {
                  return a.first < b.first;
              });

    QStringList parts;
    parts.reserve(items.size());
    for (const auto &kv : items) {
        // 先剔除 !'()* 再做百分号编码，与官方 JS 示例一致
        QString value = kv.second;
        // 静态正则避免每次签名都重新编译（几乎每个 API 请求都会走到这里）
        static const QRegularExpression kFilter(QStringLiteral("[!'()*]"));
        value.remove(kFilter);
        parts.append(kv.first + QLatin1Char('=')
                     + QString::fromLatin1(QUrl::toPercentEncoding(value)));
    }

    const QString query = parts.join(QLatin1Char('&'));
    const QString wRid = md5Hex(query + mixinKey);
    return query + QStringLiteral("&w_rid=") + wRid;
}
