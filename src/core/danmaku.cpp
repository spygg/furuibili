#include "danmaku.h"

#include <QColor>
#include <QStringList>
#include <QXmlStreamReader>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>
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
        // 用 64 位计算并封顶，避免超大输入时 int 溢出导致 reserve 断言
        const qint64 hint = qMin<qint64>(std::numeric_limits<int>::max(),
                                         qint64(raw.size()) * 3);
        out.reserve(int(hint));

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

    // 先取出时间再排序：避免比较器里反复 toMap() 复制（最多 4000 条）
    std::vector<std::pair<double, QVariant>> sorted;
    sorted.reserve(items.size());
    for (const QVariant &item : items)
        sorted.emplace_back(item.toMap().value(QStringLiteral("t")).toDouble(), item);
    std::sort(sorted.begin(), sorted.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });

    QVariantList result;
    const int limit = qMin(4000, int(sorted.size()));
    result.reserve(limit);
    for (int i = 0; i < limit; ++i)
        result.append(sorted.at(i).second);
    return result;
}
