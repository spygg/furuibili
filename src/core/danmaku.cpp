#include "danmaku.h"

#include <QColor>
#include <QStringList>
#include <QXmlStreamReader>

#include <algorithm>
#include <zlib.h>

QByteArray Danmaku::inflateAuto(const QByteArray &raw)
{
    if (raw.isEmpty())
        return raw;
    // 少数情况下接口直接返回明文 XML
    if (raw.startsWith("<?xml") || raw.startsWith("<i>"))
        return raw;

    const int windowBits[] = {15 + 32, -15, 15};
    for (int wbits : windowBits) {
        z_stream stream{};
        if (inflateInit2(&stream, wbits) != Z_OK)
            continue;

        QByteArray out;
        out.reserve(raw.size() * 12);

        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(raw.constData()));
        stream.avail_in = static_cast<uInt>(raw.size());

        char buffer[32768];
        int ret = Z_OK;
        while (ret == Z_OK) {
            stream.next_out = reinterpret_cast<Bytef *>(buffer);
            stream.avail_out = sizeof(buffer);
            ret = inflate(&stream, Z_NO_FLUSH);
            if (ret != Z_OK && ret != Z_STREAM_END)
                break;
            out.append(buffer, static_cast<int>(sizeof(buffer) - stream.avail_out));
            if (ret == Z_STREAM_END)
                break;
        }
        inflateEnd(&stream);

        if (ret == Z_STREAM_END && out.contains("<d p="))
            return out;
    }
    return raw;
}

QVariantList Danmaku::parseXml(const QByteArray &xml)
{
    QVariantList items;
    QXmlStreamReader reader(xml);

    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || reader.name() != QLatin1String("d"))
            continue;

        const QString p = reader.attributes().value(QLatin1String("p")).toString();
        const QString text = reader.readElementText().trimmed();
        if (text.isEmpty())
            continue;

        const QStringList fields = p.split(QLatin1Char(','));
        if (fields.size() < 4)
            continue;

        const int mode = fields.at(1).toInt();
        if (mode != 1 && mode != 4 && mode != 5)
            continue; // 只保留滚动/顶部/底部弹幕

        bool ok = false;
        const double time = fields.at(0).toDouble(&ok);
        if (!ok)
            continue;

        const int colorValue = fields.at(3).toInt();
        const QColor color(colorValue);
        if (!color.isValid())
            continue;

        QVariantMap item;
        item.insert(QStringLiteral("t"), time);
        item.insert(QStringLiteral("mode"), mode);
        item.insert(QStringLiteral("size"), fields.at(2).toInt());
        item.insert(QStringLiteral("color"), color.name());
        item.insert(QStringLiteral("text"), text);
        items.append(item);
    }

    std::sort(items.begin(), items.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("t")).toDouble()
             < b.toMap().value(QStringLiteral("t")).toDouble();
    });

    if (items.size() > 4000)
        items = items.mid(0, 4000);
    return items;
}
