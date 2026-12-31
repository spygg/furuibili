#pragma once

#include <QByteArray>
#include <QVariantList>

#include <atomic>

// 弹幕：拉取 -> 解压(deflate) -> 解析 XML -> 结构化数据
namespace Danmaku {

QByteArray inflateAuto(const QByteArray &raw, const std::atomic_bool *cancel = nullptr);
QVariantList parseXml(const QByteArray &xml, const std::atomic_bool *cancel = nullptr);

}
