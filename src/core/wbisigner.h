#pragma once

#include <QString>
#include <QUrlQuery>

// WBI 签名（B 站 web 接口风控参数 w_rid / wts）
// 参考 https://github.com/SocialSisterYi/bilibili-API-collect
class WbiSigner
{
public:
    // 从 https://i0.hdslb.com/bfs/wbi/<32位>.png 中取出 key
    static QString keyFromUrl(const QString &url);
    // 用重排表把 imgKey + subKey 混合成 32 位 mixinKey
    static QString mixinKeyFrom(const QString &imgKey, const QString &subKey);

    // 返回可直接拼到 "?" 后面的查询串（已含 wts 与 w_rid）
    static QString sign(const QUrlQuery &params, const QString &mixinKey);

    // 供调试使用
    static QString md5Hex(const QString &text);
};
