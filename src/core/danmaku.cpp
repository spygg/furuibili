#include "danmaku.h"

#include <QColor>
#include <QStringList>
#include <QXmlStreamReader>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>
#include <zlib.h>

QByteArray Danmaku::inflateAuto(const QByteArray &raw, const std::atomic_bool *cancel)
{
    if (raw.isEmpty())
        return raw;
    if (raw.size() > 32 * 1024 * 1024)
        return QByteArray();
    // 少数情况下接口直接返回明文 XML
    if (raw.startsWith("<?xml") || raw.startsWith("<i>"))
        return raw;

    const int windowBits[] = {15 + 32, -15, 15};
    for (int wbits : windowBits) {
        z_stream stream{};
        if (inflateInit2(&stream, wbits) != Z_OK)
            continue;

        QByteArray out;
        // 预分配封顶到解压上限附近，避免压缩输入很大时在解压前就预留巨量内存
        const qint64 hint = qMin<qint64>(16LL * 1024 * 1024,
                                         qint64(raw.size()) * 3);
        out.reserve(int(hint));

        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(raw.constData()));
        stream.avail_in = static_cast<uInt>(raw.size());

        char buffer[32768];
        int ret = Z_OK;
        // 解压上限 16MB：异常/构造的压缩包（zip bomb）不能把内存打爆
        constexpr qint64 kMaxXmlBytes = 16LL * 1024 * 1024;
        bool overLimit = false;
        while (ret == Z_OK) {
            if (cancel && cancel->load()) {
                inflateEnd(&stream);
                return QByteArray();
            }
            stream.next_out = reinterpret_cast<Bytef *>(buffer);
            stream.avail_out = sizeof(buffer);
            ret = inflate(&stream, Z_NO_FLUSH);
            if (ret != Z_OK && ret != Z_STREAM_END)
                break;
            out.append(buffer, static_cast<int>(sizeof(buffer) - stream.avail_out));
            if (out.size() > kMaxXmlBytes) {
                overLimit = true;
                break;
            }
            if (ret == Z_STREAM_END)
                break;
        }
        inflateEnd(&stream);
        if (overLimit)
            return QByteArray();

        if (ret == Z_STREAM_END && out.contains("<d p="))
            return out;
    }
    return raw;
}

QVariantList Danmaku::parseXml(const QByteArray &xml, const std::atomic_bool *cancel)
{
    if (xml.isEmpty())
        return QVariantList();

    // 先存轻量结构而不是每条都构造 QVariantMap（一段弹幕可能有几十万条，最终只取 4000 条，
    // 全量转 QVariantMap 再排序会浪费大量堆分配与 CPU；且本函数已放到后台线程执行）。
    struct Entry {
        double time;
        int mode;
        int size;
        int color;
        QString text;
    };
    std::vector<Entry> entries;
    entries.reserve(std::min<size_t>(50000, std::max<size_t>(64, size_t(xml.size()) / 64)));

    QXmlStreamReader reader(xml);
    int spin = 0;
    while (!reader.atEnd()) {
        if (cancel && ((++spin & 255) == 0) && cancel->load())
            return QVariantList();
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
        if (!QColor(colorValue).isValid())
            continue;

        entries.push_back({time, mode, fields.at(2).toInt(), colorValue, text});
    }

    const size_t limit = std::min<size_t>(4000, entries.size());
    // partial_sort 只把前 limit 名排好序，O(N log K)，不再全量排序
    std::partial_sort(entries.begin(), entries.begin() + limit, entries.end(),
                      [](const Entry &a, const Entry &b) { return a.time < b.time; });

    QVariantList result;
    result.reserve(int(limit));
    for (size_t i = 0; i < limit; ++i) {
        const Entry &e = entries[i];
        QVariantMap item;
        item.insert(QStringLiteral("t"), e.time);
        item.insert(QStringLiteral("mode"), e.mode);
        item.insert(QStringLiteral("size"), e.size);
        item.insert(QStringLiteral("color"), QColor(e.color).name());
        item.insert(QStringLiteral("text"), e.text);
        result.append(item);
    }
    return result;
}
