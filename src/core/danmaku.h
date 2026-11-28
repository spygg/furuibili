#pragma once

#include <QByteArray>
#include <QVariantList>

// 弹幕：拉取 -> 解压(deflate) -> 解析 XML -> 结构化数据
namespace Danmaku {

QByteArray inflateAuto(const QByteArray &raw);
QVariantList parseXml(const QByteArray &xml);

}
