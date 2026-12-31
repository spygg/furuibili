#include "biliclient.h"
#include <QPointer>
#include <QThreadPool>

#include "danmaku.h"
#include "logger.h"
#include "mediaproxy.h"
#include "wbisigner.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QHash>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QUrlQuery>
#include <QDebug>
#include <algorithm>
#include <functional>
#include <memory>

namespace {

constexpr const char *kApiHome = "https://api.bilibili.com";
constexpr const char *kRcmdPath = "/x/web-interface/wbi/index/top/feed/rcmd";
constexpr const char *kRankPath = "/x/web-interface/ranking/v2";
constexpr const char *kSearchPath = "/x/web-interface/search/type";
// 搜索联想接口在独立域名 s.search.bilibili.com 上，不走 kApiHome
constexpr const char *kSuggestHome = "https://s.search.bilibili.com";
constexpr const char *kSuggestPath = "/main/suggest";
constexpr const char *kPopularPath = "/x/web-interface/popular";
constexpr const char *kViewPath = "/x/web-interface/view";
constexpr const char *kPlayUrlPath = "/x/player/playurl";
constexpr const char *kRelatedPath = "/x/web-interface/archive/related";
constexpr const char *kReplyPath = "/x/v2/reply";
constexpr const char *kDanmakuPath = "/x/v1/dm/list.so";
constexpr const char *kFavFolderListPath = "/x/v3/fav/folder/created/list-all";
constexpr const char *kFavFolderPagedPath = "/x/v3/fav/folder/created/list";
constexpr const char *kFavResourceListPath = "/x/v3/fav/resource/list";
constexpr const char *kFavVideoInfoPath = "/x/v2/fav/video/info";
constexpr const char *kFavVideoAddPath = "/x/v2/fav/video/add";
constexpr const char *kFavVideoDelPath = "/x/v2/fav/video/del";
constexpr const char *kFollowingPath = "/x/relation/followings";
// 关注页「最近更新」排序数据源：动态 feed（按动态时间倒序），需 WBI 签名。
constexpr const char *kDynamicFeedPath = "/x/polymer/web-dynamic/v1/feed/all";
// 关注页第二层：某位 UP 主的最新投稿。该接口不要求 WBI，只要求正常浏览器 UA/Referer。
constexpr const char *kUserVideosPath = "/x/series/recArchivesByKeywords";
constexpr const char *kUpCardInfoPath = "/x/space/acc/info";
constexpr const char *kUpStatPath = "/x/relation/stat";
constexpr const char *kSpaceDynamicPath = "/x/polymer/web-dynamic/v1/feed/space";
// 空间图文投稿（官方「投稿 · 图文」）：只返回图文稿件，不含转发动态
constexpr const char *kSpaceOpusFeedPath = "/x/polymer/web-dynamic/v1/opus/feed/space";
// 空间视频投稿（官方 App 端公开列表，无需 WBI）：含 author/stat/pubdate
constexpr const char *kSpaceArcListPath = "/x/space/arc/list";
// 关注列表每页 50 条（接口上限），投稿每页 30 条（接口常用值）
constexpr int kFollowingPageSize = 50;
constexpr int kUserVideosPageSize = 30;
constexpr const char *kMsgReplyPath = "/x/msgfeed/reply";
constexpr const char *kMsgAtPath = "/x/msgfeed/at";
constexpr const char *kMsgLikePath = "/x/msgfeed/like";
constexpr const char *kMsgUnreadPath = "/x/msgfeed/unread";
// 互动：has/like、coins、like、coin/add 都挂在 web-interface 下，
// 关注关系在 /x/relation，写操作一律 POST + csrf。
constexpr const char *kHasLikePath = "/x/web-interface/archive/has/like";
constexpr const char *kLikeActionPath = "/x/web-interface/archive/like";
constexpr const char *kRelationPath = "/x/relation";
constexpr const char *kRelationModifyPath = "/x/relation/modify";
constexpr const char *kHistoryReportPath = "/x/v2/history/report";

QString formatCount(qint64 value)
{
    if (value >= 100000000)
        return QString::number(value / 100000000.0, 'f', 1) + QStringLiteral("亿");
    if (value >= 10000)
        return QString::number(value / 10000.0, 'f', 1) + QStringLiteral("万");
    return QString::number(value);
}

// DASH 流的地址字段有两种命名（baseUrl/base_url），backupUrl 是 CDN 兜底
QString dashStreamUrl(const QJsonObject &stream)
{
    QString url = stream.value(QStringLiteral("baseUrl")).toString();
    if (url.isEmpty())
        url = stream.value(QStringLiteral("base_url")).toString();
    if (!url.isEmpty())
        return url;
    for (const auto &key : { QStringLiteral("backupUrl"), QStringLiteral("backup_url") }) {
        const QJsonValue v = stream.value(key);
        if (v.isArray()) {
            const QJsonArray arr = v.toArray();
            if (!arr.isEmpty())
                return arr.first().toString();
        } else if (v.isString() && !v.toString().isEmpty()) {
            return v.toString();
        }
    }
    return {};
}

// 备用 CDN 节点列表：baseUrl 节点拥塞/断流/403 时代理自动切换它们无缝续传
QStringList dashBackupUrls(const QJsonObject &stream)
{
    QStringList out;
    for (const auto &key : { QStringLiteral("backupUrl"), QStringLiteral("backup_url") }) {
        const QJsonValue v = stream.value(key);
        if (v.isArray()) {
            const QJsonArray arr = v.toArray();
            for (const QJsonValue &item : arr) {
                const QString u = item.toString();
                if (!u.isEmpty() && !out.contains(u))
                    out.append(u);
            }
        } else if (v.isString() && !v.toString().isEmpty()) {
            const QString u = v.toString();
            if (!out.contains(u))
                out.append(u);
        }
    }
    return out;
}

// qn -> 显示名。纯分辨率标签（不带「高清 / 超清」这类修饰词），API 的
// new_description 会随运营口径变化（720P 高清 / 720P 准高清……），UI 统一
// 用这里的静态表，弹窗里各档位一眼可辨。
QString qualityLabel(int qn)
{
    switch (qn) {
    case 6:   return QStringLiteral("240P");
    case 16:  return QStringLiteral("360P");
    case 32:  return QStringLiteral("480P");
    case 64:  return QStringLiteral("720P");
    case 74:  return QStringLiteral("720P60");
    case 80:  return QStringLiteral("1080P");
    case 112: return QStringLiteral("1080P+");
    case 116: return QStringLiteral("1080P60");
    case 120: return QStringLiteral("4K");
    case 125: return QStringLiteral("HDR");
    case 126: return QStringLiteral("杜比视界");
    case 127: return QStringLiteral("8K");
    default:  return QStringLiteral("%1P").arg(qn);
    }
}

// 同一 qn 可能同时给 H.264 / HEVC / AV1 三条流，优先 H.264：解码兼容性最好
bool isAvcCodec(const QString &codecs)
{
    return codecs.contains(QLatin1String("avc"), Qt::CaseInsensitive);
}

QString formatDuration(qint64 seconds)
{
    if (seconds <= 0)
        return QStringLiteral("00:00");
    const qint64 h = seconds / 3600;
    const qint64 m = (seconds % 3600) / 60;
    const qint64 s = seconds % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

QString stripTags(QString text)
{
    static const QRegularExpression tag(QStringLiteral("<[^>]*>"));
    text.remove(tag);
    text.replace(QLatin1String("&quot;"), QLatin1String("\""));
    text.replace(QLatin1String("&amp;"), QLatin1String("&"));
    text.replace(QLatin1String("&lt;"), QLatin1String("<"));
    text.replace(QLatin1String("&gt;"), QLatin1String(">"));
    text.replace(QLatin1String("&#39;"), QLatin1String("'"));
    return text;
}

QString normalizeUrl(QString url)
{
    if (url.startsWith(QLatin1String("//")))
        url.prepend(QLatin1String("https:"));
    if (url.startsWith(QLatin1String("http://")))
        url.replace(0, 7, QLatin1String("https://"));
    return url;
}

QString formatDate(qint64 timestamp)
{
    if (timestamp <= 0)
        return QString();
    return QDateTime::fromSecsSinceEpoch(timestamp).toString(QStringLiteral("yyyy-MM-dd"));
}

// 消息列表用相对时间：B 站消息流跨度大，直接显示「2023-08-01」会看不出新旧。
QString formatTimeAgo(qint64 timestamp)
{
    if (timestamp <= 0)
        return QString();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 diff = now - timestamp;
    if (diff < 0)
        return QStringLiteral("刚刚");
    if (diff < 60)
        return QStringLiteral("刚刚");
    if (diff < 3600)
        return QStringLiteral("%1 分钟前").arg(diff / 60);
    if (diff < 86400)
        return QStringLiteral("%1 小时前").arg(diff / 3600);
    if (diff < 86400 * 30)
        return QStringLiteral("%1 天前").arg(diff / 86400);
    return formatDate(timestamp);
}

// 日志里只留 path：query 里的 w_rid / wts / 搜索词又长又没诊断价值，
// 但失败时把状态码和 code 记全，用户报上来的日志才用得上。
QString urlForLog(const QString &url)
{
    const QUrl u(url);
    if (!u.isValid())
        return url.left(120);
    QString path = u.path();
    if (path.isEmpty())
        path = QStringLiteral("/");
    return u.host() + path;
}

} // namespace

// Cookie 持久化：登录态（SESSDATA / bili_jct / DedeUserID）就靠这里落盘。
// QNetworkCookieJar 没有「Cookie 变了」的信号，但 setCookiesFromUrl() 是虚函数，
// 服务端每次下发 Set-Cookie 都会走到它，覆写后存盘即可。
class PersistentCookieJar : public QNetworkCookieJar
{
public:
    explicit PersistentCookieJar(QObject *parent = nullptr)
        : QNetworkCookieJar(parent)
    {
    }

    bool setCookiesFromUrl(const QList<QNetworkCookie> &cookieList, const QUrl &url) override
    {
        const bool changed = QNetworkCookieJar::setCookiesFromUrl(cookieList, url);
        if (changed)
            scheduleSave();
        return changed;
    }

    bool insertCookie(const QNetworkCookie &cookie) override
    {
        const bool changed = QNetworkCookieJar::insertCookie(cookie);
        if (changed)
            scheduleSave();
        return changed;
    }

    void addCookies(const QList<QNetworkCookie> &extra)
    {
        // 同名旧值先剔掉：早期版本写进去的 buvid3 没有 domain，
        // 留着会和带 domain 的新值并存，干扰 hasBuvid() 的判断。
        QList<QNetworkCookie> cookies;
        for (const QNetworkCookie &existing : allCookies()) {
            bool replaced = false;
            for (const QNetworkCookie &incoming : extra) {
                if (existing.name() == incoming.name()) {
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                cookies.append(existing);
        }
        cookies.append(extra);
        setAllCookies(cookies);
        scheduleSave();
    }

    QString value(const QString &name) const
    {
        for (const QNetworkCookie &cookie : allCookies()) {
            if (QString::fromUtf8(cookie.name()) == name)
                return QString::fromUtf8(cookie.value());
        }
        return QString();
    }

    int count() const { return allCookies().size(); }

    // 只清哔哩哔哩域下的 Cookie，别把无关站点一起删掉
    void clearSiteCookies()
    {
        QList<QNetworkCookie> keep;
        for (const QNetworkCookie &cookie : allCookies()) {
            if (!cookie.domain().endsWith(QLatin1String("bilibili.com"), Qt::CaseInsensitive))
                keep.append(cookie);
        }
        setAllCookies(keep);
        scheduleSave();
    }

    void load()
    {
        const QByteArray raw = QSettings().value(QStringLiteral("net/cookies")).toByteArray();
        if (!raw.isEmpty())
            setAllCookies(QNetworkCookie::parseCookies(raw));
    }

    void save() const
    {
        QByteArray out;
        for (const QNetworkCookie &cookie : allCookies())
            out += cookie.toRawForm() + '\n';
        QSettings().setValue(QStringLiteral("net/cookies"), out);
    }

    // 一次登录响应可能带多个 Set-Cookie；合并到事件循环末尾只落盘一次。
    void scheduleSave() const
    {
        if (m_saveScheduled)
            return;
        m_saveScheduled = true;
        QTimer::singleShot(0, const_cast<PersistentCookieJar *>(this), [this] {
            m_saveScheduled = false;
            save();
        });
    }

    mutable bool m_saveScheduled = false;
};

class BiliCookieJar : public PersistentCookieJar
{
public:
    using PersistentCookieJar::PersistentCookieJar;
};

BiliClient::BiliClient(MediaProxy *proxy, QObject *parent)
    : QObject(parent)
    , m_proxy(proxy)
{
    auto *jar = new BiliCookieJar(this);
    jar->load();
    m_cookies = jar;
    m_nam.setCookieJar(jar);
    m_nam.setTransferTimeout(20000);

    // 无限滚动列表封顶：长时间刷推荐/搜索不会让内存单调增长
    m_recommend.setMaxItems(300);
    m_searchResults.setMaxItems(300);
    m_popular.setMaxItems(200);
    m_favoriteVideos.setMaxItems(300);
    m_following.setMaxItems(2000);
    m_userVideos.setMaxItems(300);
    m_messages.setMaxItems(300);
    m_comments.setMaxItems(300);
    m_favoriteFolders.setMaxItems(500);
    m_allFavorites.setMaxItems(2000);
    m_related.setMaxItems(100);
    m_ranking.setMaxItems(200);

    qInfo("[net] User-Agent: %s", qUtf8Printable(MediaProxy::userAgent()));
    qInfo("[net] 已加载 %d 条 Cookie，buvid3=%s", jar->count(),
          hasBuvid() ? "有" : "无");

    // 新装设备第一批请求最容易栽在风控上（推荐流对该设备没有任何 buvid 记录时
    // 直接返回 -352 + 空列表）。这里先播撒一次，refreshHome() 会等它完成。
    ensureBuvid(nullptr);
}

bool BiliClient::hasBuvid() const
{
    if (!m_cookies)
        return false;
    // 必须按 api.bilibili.com 真正会带上的 Cookie 判断：
    // 老版本存过没有 domain 的 buvid3，取值非空但请求根本不会带。
    const QList<QNetworkCookie> cookies =
        static_cast<const PersistentCookieJar *>(m_cookies)
            ->cookiesForUrl(QUrl(QStringLiteral("https://api.bilibili.com")));
    for (const QNetworkCookie &cookie : cookies) {
        if (cookie.name() == "buvid3" && !cookie.value().isEmpty())
            return true;
    }
    return false;
}

void BiliClient::refreshBuvid(std::function<void(bool)> done)
{
    QNetworkRequest request{QUrl(QStringLiteral("%1/x/frontend/finger/spi").arg(kApiHome))};
    prepare(request);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        reply->deleteLater();
        const QByteArray raw = reply->readAll();
        const QJsonObject doc = QJsonDocument::fromJson(raw).object();
        const QJsonObject obj = doc.value(QStringLiteral("data")).toObject();
        const QByteArray b3 = obj.value(QStringLiteral("b_3")).toString().toUtf8();
        const QByteArray b4 = obj.value(QStringLiteral("b_4")).toString().toUtf8();

        bool ok = false;
        if (!b3.isEmpty()) {
            // 手工构造的 QNetworkCookie 默认没有 domain，Qt 的 cookiesForUrl()
            // 按 host 匹配时不会把它发给 api.bilibili.com —— 之前 buvid3 一直
            // "存了但没发出去"，coin/add 这类强风控接口就会判定 buvid 为空。
            auto siteCookie = [](const QByteArray &name, const QByteArray &value) {
                QNetworkCookie cookie(name, value);
                cookie.setDomain(QStringLiteral(".bilibili.com"));
                cookie.setPath(QStringLiteral("/"));
                return cookie;
            };
            QList<QNetworkCookie> cookies;
            cookies.append(siteCookie("buvid3", b3));
            if (!b4.isEmpty())
                cookies.append(siteCookie("buvid4", b4));
            cookies.append(siteCookie("b_nut",
                                      QByteArray::number(QDateTime::currentSecsSinceEpoch())));
            m_cookies->addCookies(cookies);
            ok = true;
            qInfo("[net] buvid 已就绪（buvid3 长度 %d）", int(b3.size()));
        } else {
            qWarning("[net] buvid 获取失败：HTTP %d，响应 %s",
                     reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                     raw.left(200).constData());
        }
        if (done)
            done(ok);
    });
}

void BiliClient::ensureBuvid(std::function<void()> then)
{
    if (hasBuvid()) {
        if (then)
            then();
        return;
    }
    if (then)
        m_buvidQueue.append(std::move(then));
    if (m_buvidFetching)
        return;
    m_buvidFetching = true;

    refreshBuvid([this](bool) {
        m_buvidFetching = false;
        // 无论成功与否都放行：没有 buvid 时部分接口仍可匿名访问，
        // 不能因为一个风控统计接口拿不到就把首页永远卡在 loading。
        const auto queue = m_buvidQueue;
        m_buvidQueue.clear();
        for (const auto &fn : queue)
            fn();
    });
}

void BiliClient::prepare(QNetworkRequest &request) const
{    request.setRawHeader("User-Agent", MediaProxy::userAgent());
    request.setRawHeader("Referer", "https://www.bilibili.com/");
    request.setRawHeader("Origin", "https://www.bilibili.com");
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9,en;q=0.8");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
}

void BiliClient::setError(const QString &message)
{
    m_lastError = message;
    emit lastErrorChanged();
    emit errorOccurred(message);
}

void BiliClient::getJson(const QString &url, std::function<void(const QJsonObject &)> onOk,
                         std::function<void(const QString &)> onFail)
{
    QNetworkRequest request{QUrl(url)};
    prepare(request);
    const QString tag = urlForLog(url);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, onOk, onFail, tag] {
        const QByteArray data = reply->readAll();
        const auto netError = reply->error();
        const QString netErrorText = reply->errorString();
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        auto fail = [&](const QString &message) {
            qWarning("[api] %s 失败：%s", qUtf8Printable(tag), qUtf8Printable(message));
            if (onFail)
                onFail(message);
            else
                setError(message);
        };

        if (netError != QNetworkReply::NoError) {
            fail(QStringLiteral("网络请求失败：%1").arg(netErrorText));
            return;
        }

        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            // 风控拦截时返回的是 HTML 而不是 JSON，把开头几十字节记下来最有用
            fail(QStringLiteral("数据解析失败（HTTP %1，响应 %2）")
                     .arg(http)
                     .arg(QString::fromUtf8(data.left(80))));
            return;
        }

        const QJsonObject obj = doc.object();
        const int code = obj.value(QStringLiteral("code")).toInt(-1);
        const QString message = obj.value(QStringLiteral("message")).toString();
        if (code != 0 && code != -101) {
            fail(QStringLiteral("接口返回 %1：%2").arg(code).arg(message));
            return;
        }
        qInfo("[api] %s OK（code=%d）", qUtf8Printable(tag), code);
        if (onOk)
            onOk(obj);
    });
}

void BiliClient::getBinary(const QString &url, std::function<void(const QByteArray &)> onOk,
                           std::function<void(const QString &)> onFail)
{
    QNetworkRequest request{QUrl(url)};
    prepare(request);
    const QString tag = urlForLog(url);
    constexpr qint64 kBinaryLimit = 32LL * 1024 * 1024;
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::readyRead, this, [reply, kBinaryLimit] {
        if (reply->bytesAvailable() > kBinaryLimit) {
            reply->setProperty("furui_oversize", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, onOk, onFail, tag] {
        const bool oversize = reply->property("furui_oversize").toBool();
        const QByteArray data = oversize ? QByteArray() : reply->readAll();
        const auto netError = reply->error();
        const QString text = oversize ? QStringLiteral("响应体超过大小上限")
                                      : reply->errorString();
        reply->deleteLater();

        if (netError != QNetworkReply::NoError || oversize) {
            const QString message = QStringLiteral("网络请求失败：%1").arg(text);
            qWarning("[api] %s 失败：%s", qUtf8Printable(tag), qUtf8Printable(message));
            if (onFail)
                onFail(message);
            else
                setError(message);
            return;
        }
        qInfo("[api] %s OK（%d 字节）", qUtf8Printable(tag), int(data.size()));
        if (onOk)
            onOk(data);
    });
}

void BiliClient::postForm(const QString &url, const QUrlQuery &body,
                          std::function<void(const QJsonObject &)> onOk,
                          std::function<void(const QString &)> onFail,
                          const QString &referer)
{
    const QString tag = urlForLog(url);
    const QString csrf = cookieValue(QStringLiteral("bili_jct"));
    if (csrf.isEmpty()) {
        const QString message = QStringLiteral("请先登录");
        qWarning("[api] %s 被拦下：Cookie 里没有 bili_jct", qUtf8Printable(tag));
        if (onFail)
            onFail(message);
        else
            setError(message);
        return;
    }

    QUrlQuery form = body;
    form.addQueryItem(QStringLiteral("csrf"), csrf);

    QNetworkRequest request{QUrl(url)};
    prepare(request);
    if (!referer.isEmpty())
        request.setRawHeader("Referer", referer.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/x-www-form-urlencoded; charset=UTF-8"));
    QNetworkReply *reply = m_nam.post(request, form.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply, onOk, onFail, tag] {
        const QByteArray data = reply->readAll();
        const auto netError = reply->error();
        const QString netErrorText = reply->errorString();
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        auto fail = [&](const QString &message) {
            qWarning("[api] %s 失败：%s", qUtf8Printable(tag), qUtf8Printable(message));
            if (onFail)
                onFail(message);
            else
                setError(message);
        };

        if (netError != QNetworkReply::NoError) {
            fail(QStringLiteral("网络请求失败：%1").arg(netErrorText));
            return;
        }

        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            fail(QStringLiteral("数据解析失败（HTTP %1，响应 %2）")
                     .arg(http)
                     .arg(QString::fromUtf8(data.left(80))));
            return;
        }

        const QJsonObject obj = doc.object();
        const int code = obj.value(QStringLiteral("code")).toInt(-1);
        const QString message = obj.value(QStringLiteral("message")).toString();
        if (code != 0) {
            // 写接口的失败原因经常只有「非法访问」四个字，把 code 和原始响应一起记下来
            qWarning("[api] %s 返回 code=%d，响应：%s", qUtf8Printable(tag), code,
                     QJsonDocument(obj).toJson(QJsonDocument::Compact).left(240).constData());
            fail(message.isEmpty() ? QStringLiteral("接口返回 %1").arg(code) : message);
            return;
        }
        qInfo("[api] %s OK（code=0）", qUtf8Printable(tag));
        if (onOk)
            onOk(obj);
    });
}

void BiliClient::setInteractionBusy(bool on)
{
    if (m_interactionBusy == on)
        return;
    m_interactionBusy = on;
    emit interactionChanged();
}

void BiliClient::loadInteraction(const QString &bvid, qint64 upMid)
{
    const int seq = ++m_interactionSeq;
    m_interactionBvid = bvid;
    m_interactionUpMid = upMid;
    m_videoLiked = false;
    m_upFollowed = false;
    setInteractionBusy(false);
    emit interactionChanged();

    if (bvid.isEmpty() || cookieValue(QStringLiteral("SESSDATA")).isEmpty())
        return;

    getJson(QStringLiteral("%1%2?bvid=%3").arg(kApiHome, kHasLikePath, bvid),
            [this, bvid, seq](const QJsonObject &doc) {
                if (seq != m_interactionSeq || bvid != m_interactionBvid)
                    return;
                // 两个版本：老接口 data 直接是 0/1，新接口包成 {like: 0/1}
                const QJsonValue value = doc.value(QStringLiteral("data"));
                m_videoLiked = value.isObject()
                                   ? value.toObject().value(QStringLiteral("like")).toInt() == 1
                                   : value.toInt() == 1;
                emit interactionChanged();
            });

    if (upMid > 0) {
        getJson(QStringLiteral("%1%2?fid=%3")
                    .arg(kApiHome, kRelationPath, QString::number(upMid)),
                [this, upMid, seq](const QJsonObject &doc) {
                    if (seq != m_interactionSeq || upMid != m_interactionUpMid)
                        return;
                    // attribute：0 未关注 / 2 已关注 / 6 互关 / 1 悄悄关注
                    const int attribute = doc.value(QStringLiteral("data"))
                                              .toObject()
                                              .value(QStringLiteral("attribute"))
                                              .toInt();
                    m_upFollowed = (attribute == 2 || attribute == 6 || attribute == 1);
                    emit interactionChanged();
                });
    }
}

void BiliClient::toggleVideoLike(const QString &bvid)
{
    if (bvid.isEmpty() || m_interactionBusy)
        return;
    // like=0 在 web 端现在固定返回 -400「请求错误」（已点赞的号实测同样如此），
    // 取消点赞只能走 App 的 appkey 签名接口，这里不装作能取消，直接给提示。
    if (m_videoLiked) {
        setError(QStringLiteral("已点赞。网页接口不支持取消，需要取消请用 B 站客户端"));
        return;
    }

    setInteractionBusy(true);
    const int seq = m_interactionSeq;
    ensureBuvid([this, bvid, seq] {
        if (seq != m_interactionSeq || bvid != m_interactionBvid) {
            return; // 等待 buvid 期间已切换视频：busy 已由 loadInteraction 重置
        }
        QUrlQuery body;
        body.addQueryItem(QStringLiteral("bvid"), bvid);
        body.addQueryItem(QStringLiteral("like"), QStringLiteral("1"));
        const QString referer = QStringLiteral("https://www.bilibili.com/video/%1").arg(bvid);
        postForm(QStringLiteral("%1%2").arg(kApiHome, kLikeActionPath), body,
                 [this, bvid, seq](const QJsonObject &) {
                     if (seq != m_interactionSeq || bvid != m_interactionBvid)
                         return;
                     m_videoLiked = true;
                     setInteractionBusy(false);
                     emit interactionChanged();
                     qInfo("[like] 已点赞");
                 },
                 [this, bvid, seq](const QString &message) {
                     if (seq != m_interactionSeq || bvid != m_interactionBvid)
                         return;
                     setInteractionBusy(false);
                     setError(QStringLiteral("点赞失败：%1").arg(message));
                 },
                 referer);
    });
}

void BiliClient::reportProgress(qint64 aid, qint64 cid, int progressSec,
                                int durationSec, qint64 startTs, int playType)
{
    if (aid <= 0 || cid <= 0)
        return;
    // 未登录：官方历史同步不可用，本地历史照常记，这里静默跳过
    if (cookieValue(QStringLiteral("bili_jct")).isEmpty())
        return;

    // 官方 client 的判定：进度距片尾不足 5 秒（或明确告知播放结束）就上报 -1，
    // B 站据此把条目标成「已看完」。只报正数的话，历史永远停在片尾前几秒。
    const bool finished = playType == 4
            || (durationSec > 0 && progressSec + 5 >= durationSec);
    if (!finished && progressSec < 5)
        return;

    const int reported = finished ? -1 : progressSec;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    // 官方同款去重：同一 cid 的同一进度状态 1 秒内不重复发请求。
    // 播完时 onPlaybackEnded 与随后的换片补报可能撞在一起，靠这里挡住。
    if (m_lastReportCid == cid && m_lastReportProgress == reported
            && nowMs - m_lastReportAtMs < 1000)
        return;
    m_lastReportCid = cid;
    m_lastReportProgress = reported;
    m_lastReportAtMs = nowMs;

    QUrlQuery body;
    body.addQueryItem(QStringLiteral("aid"), QString::number(aid));
    body.addQueryItem(QStringLiteral("cid"), QString::number(cid));
    body.addQueryItem(QStringLiteral("progress"), QString::number(reported));
    body.addQueryItem(QStringLiteral("type"), QStringLiteral("3")); // 3=视频稿件
    // 官方 App 同款公共字段（Cookie 登录也能用，platform 用来让服务端按 App 来源入库）
    body.addQueryItem(QStringLiteral("platform"), QStringLiteral("android"));
    body.addQueryItem(QStringLiteral("source"), QStringLiteral("player-old"));
    body.addQueryItem(QStringLiteral("scene"), QStringLiteral("front"));
    if (durationSec > 0)
        body.addQueryItem(QStringLiteral("duration"), QString::number(durationSec));
    body.addQueryItem(QStringLiteral("device_ts"), QString::number(nowMs));
    body.addQueryItem(QStringLiteral("start_ts"),
                      QString::number(startTs > 0 ? startTs : nowMs / 1000 - progressSec));

    const QString referer = QStringLiteral("https://www.bilibili.com/video/");
    qInfo("[history] 上报 aid=%s cid=%s progress=%d duration=%d start_ts=%s",
          qUtf8Printable(QString::number(aid)), qUtf8Printable(QString::number(cid)),
          reported, durationSec,
          qUtf8Printable(body.queryItemValue(QStringLiteral("start_ts"))));
    postForm(QStringLiteral("%1%2").arg(kApiHome, kHistoryReportPath), body,
             [aid, cid, reported](const QJsonObject &) {
                 qInfo("[history] 播放进度已同步官方历史：aid=%s cid=%s progress=%d",
                       qUtf8Printable(QString::number(aid)),
                       qUtf8Printable(QString::number(cid)), reported);
             },
             [](const QString &message) {
                 // 后台动作失败不打扰播放，只留一行日志
                 qInfo("[history] 进度上报未成功：%s", qUtf8Printable(message));
             },
             referer);
}

void BiliClient::toggleUpFollow(qint64 upMid)
{
    if (upMid <= 0 || m_interactionBusy)
        return;
    const bool target = !m_upFollowed;

    setInteractionBusy(true);
    const int seq = m_interactionSeq;
    ensureBuvid([this, upMid, target, seq] {
        if (seq != m_interactionSeq || upMid != m_interactionUpMid) {
            return;
        }
        QUrlQuery body;
        body.addQueryItem(QStringLiteral("fid"), QString::number(upMid));
        body.addQueryItem(QStringLiteral("act"), target ? QStringLiteral("1")
                                                        : QStringLiteral("2"));
        body.addQueryItem(QStringLiteral("re_src"), QStringLiteral("14"));
        const QString referer =
            QStringLiteral("https://space.bilibili.com/%1").arg(QString::number(upMid));
        postForm(QStringLiteral("%1%2").arg(kApiHome, kRelationModifyPath), body,
                 [this, upMid, target, seq](const QJsonObject &) {
                     if (seq != m_interactionSeq || upMid != m_interactionUpMid)
                         return;
                     m_upFollowed = target;
                     setInteractionBusy(false);
                     emit interactionChanged();
                     qInfo("[follow] %s", target ? "已关注" : "已取消关注");
                 },
                 [this, upMid, seq](const QString &message) {
                     if (seq != m_interactionSeq || upMid != m_interactionUpMid)
                         return;
                     setInteractionBusy(false);
                     setError(QStringLiteral("关注失败：%1").arg(message));
                 },
                 referer);
    });
}

void BiliClient::ensureWbi(std::function<void()> then)
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (!m_mixinKey.isEmpty() && m_wbiExpiry > now) {
        then();
        return;
    }

    m_wbiQueue.append(std::move(then));
    if (m_wbiFetching)
        return;
    m_wbiFetching = true;

    QNetworkRequest request{QUrl(QStringLiteral("%1/x/web-interface/nav").arg(kApiHome))};
    prepare(request);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_wbiFetching = false;
        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();

        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonObject wbi = data.value(QStringLiteral("wbi_img")).toObject();
        const QString imgKey = WbiSigner::keyFromUrl(wbi.value(QStringLiteral("img_url")).toString());
        const QString subKey = WbiSigner::keyFromUrl(wbi.value(QStringLiteral("sub_url")).toString());
        const QString mixin = WbiSigner::mixinKeyFrom(imgKey, subKey);
        if (!mixin.isEmpty()) {
            m_mixinKey = mixin;
            m_wbiExpiry = QDateTime::currentSecsSinceEpoch() + 3600;
        }

        const auto queue = m_wbiQueue;
        m_wbiQueue.clear();
        for (const auto &fn : queue)
            fn();
    });
}

QString BiliClient::img(const QString &url) const
{
    if (url.isEmpty())
        return QString();
    const QString normalized = normalizeUrl(url);
    const QByteArray encoded = normalized.toUtf8().toBase64(QByteArray::Base64UrlEncoding);
    return QStringLiteral("image://bili/") + QString::fromLatin1(encoded);
}

QString BiliClient::cover(const QString &url, int width) const
{
    if (url.isEmpty())
        return QString();
    QString normalized = normalizeUrl(url);
    if (!normalized.contains(QLatin1Char('@')) && width > 0) {
        const int height = qMax(1, width * 9 / 16);
        normalized += QStringLiteral("@%1w_%2h_1c.jpg").arg(width).arg(height);
    }
    return img(normalized);
}

QVariantMap BiliClient::videoCardFromRcmd(const QJsonObject &obj) const
{
    const QJsonObject owner = obj.value(QStringLiteral("owner")).toObject();
    const QJsonObject stat = obj.value(QStringLiteral("stat")).toObject();
    const qint64 duration = obj.value(QStringLiteral("duration")).toInt();

    QVariantMap card;
    card.insert(QStringLiteral("bvid"), obj.value(QStringLiteral("bvid")).toString());
    card.insert(QStringLiteral("cid"), qint64(obj.value(QStringLiteral("cid")).toDouble()));
    card.insert(QStringLiteral("title"), obj.value(QStringLiteral("title")).toString());
    card.insert(QStringLiteral("cover"), normalizeUrl(obj.value(QStringLiteral("pic")).toString()));
    card.insert(QStringLiteral("up"), owner.value(QStringLiteral("name")).toString());
    card.insert(QStringLiteral("upMid"), qint64(owner.value(QStringLiteral("mid")).toDouble()));
    card.insert(QStringLiteral("play"), formatCount(stat.value(QStringLiteral("view")).toVariant().toLongLong()));
    card.insert(QStringLiteral("danmaku"),
                formatCount(stat.value(QStringLiteral("danmaku")).toVariant().toLongLong()));
    card.insert(QStringLiteral("duration"), formatDuration(duration));
    card.insert(QStringLiteral("durationSec"), duration);
    return card;
}

QVariantMap BiliClient::videoCardFromRank(const QJsonObject &obj) const
{
    return videoCardFromRcmd(obj);
}

QVariantMap BiliClient::videoCardFromSearch(const QJsonObject &obj) const
{
    QVariantMap card;
    card.insert(QStringLiteral("bvid"), obj.value(QStringLiteral("bvid")).toString());
    card.insert(QStringLiteral("cid"), qint64(0));
    card.insert(QStringLiteral("title"), stripTags(obj.value(QStringLiteral("title")).toString()));
    card.insert(QStringLiteral("cover"), normalizeUrl(obj.value(QStringLiteral("pic")).toString()));
    card.insert(QStringLiteral("up"), obj.value(QStringLiteral("author")).toString());
    card.insert(QStringLiteral("upMid"), qint64(obj.value(QStringLiteral("mid")).toDouble()));
    card.insert(QStringLiteral("play"),
                formatCount(obj.value(QStringLiteral("play")).toVariant().toLongLong()));
    card.insert(QStringLiteral("danmaku"),
                formatCount(obj.value(QStringLiteral("video_review")).toVariant().toLongLong()));
    const QString dur = obj.value(QStringLiteral("duration")).toString();
    card.insert(QStringLiteral("duration"), dur.isEmpty() ? QStringLiteral("00:00") : dur);
    return card;
}

QVariantMap BiliClient::videoCardFromArchive(const QJsonObject &obj) const
{
    return videoCardFromRcmd(obj);
}

QVariantMap BiliClient::videoCardFromFavorite(const QJsonObject &obj) const
{
    const QJsonObject upper = obj.value(QStringLiteral("upper")).toObject();
    // 收藏夹接口的字段和推荐流不同：封面是 cover，播放/弹幕在 cnt_info 里，
    // 没有 cid（进视频页会再拉一次详情补齐）。
    const QJsonObject cnt = obj.value(QStringLiteral("cnt_info")).toObject();
    const qint64 duration = obj.value(QStringLiteral("duration")).toInt();

    QString bvid = obj.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        bvid = obj.value(QStringLiteral("bv_id")).toString();
    QString cover = obj.value(QStringLiteral("cover")).toString();
    if (cover.isEmpty())
        cover = obj.value(QStringLiteral("pic")).toString();

    QVariantMap card;
    card.insert(QStringLiteral("bvid"), bvid);
    card.insert(QStringLiteral("cid"), qint64(0));
    card.insert(QStringLiteral("title"), obj.value(QStringLiteral("title")).toString());
    card.insert(QStringLiteral("cover"), normalizeUrl(cover));
    card.insert(QStringLiteral("up"), upper.value(QStringLiteral("name")).toString());
    card.insert(QStringLiteral("upMid"), qint64(upper.value(QStringLiteral("mid")).toDouble()));
    card.insert(QStringLiteral("play"),
                formatCount(cnt.value(QStringLiteral("play")).toVariant().toLongLong()));
    card.insert(QStringLiteral("danmaku"),
                formatCount(cnt.value(QStringLiteral("danmaku")).toVariant().toLongLong()));
    card.insert(QStringLiteral("duration"), formatDuration(duration));
    card.insert(QStringLiteral("durationSec"), duration);
    return card;
}

void BiliClient::setRankingLoading(bool on)
{
    if (m_rankingLoading == on)
        return;
    m_rankingLoading = on;
    emit rankingLoadingChanged();
}

void BiliClient::setFavoriteLoading(bool on)
{
    if (m_favoriteLoading == on)
        return;
    m_favoriteLoading = on;
    emit favoriteLoadingChanged();
}

void BiliClient::setFavoriteError(const QString &message)
{
    if (m_favoriteError == message)
        return;
    m_favoriteError = message;
    emit favoriteErrorChanged();
}

void BiliClient::setAllFavoritesLoading(bool on)
{
    if (m_allFavoritesLoading == on)
        return;
    m_allFavoritesLoading = on;
    emit allFavoritesLoadingChanged();
}

void BiliClient::setAllFavoritesError(const QString &message)
{
    if (m_allFavoritesError == message)
        return;
    m_allFavoritesError = message;
    emit allFavoritesErrorChanged();
}

void BiliClient::clearFavorites()
{
    ++m_favFolderSeq;
    ++m_favSeq;
    ++m_allFavSeq;
    m_allFavMediaId = 0;
    setFavoriteLoading(false);
    setAllFavoritesLoading(false);
    m_favoriteFolders.clear();
    m_favoriteVideos.clear();
    m_allFavorites.clear();
    m_videoFavoriteFids.clear();
    m_favoriteStatusBvid.clear();
    emit videoFavoriteStateChanged();
    m_currentFavoriteId = 0;
    m_favoritePage = 0;
    m_allFavPage = 0;
    m_favoriteHasMore = false;
    m_allFavoritesHasMore = false;
    setFavoriteError(QString());
    setAllFavoritesError(QString());
    emit currentFavoriteIdChanged();
    emit favoriteHasMoreChanged();
    emit allFavoritesHasMoreChanged();
}

bool BiliClient::isFavoriteVideo(const QString &bvid) const
{
    if (bvid.isEmpty())
        return false;
    if (m_favoriteStatusBvid == bvid && !m_videoFavoriteFids.isEmpty())
        return true;
    const auto contains = [&bvid](const VariantListModel &model) {
        const int n = model.count();
        for (int i = 0; i < n; ++i) {
            if (model.get(i).value(QStringLiteral("bvid")).toString() == bvid)
                return true;
        }
        return false;
    };
    return contains(m_favoriteVideos) || contains(m_allFavorites);
}

void BiliClient::refreshFavorites()
{
    const QString session = cookieValue(QStringLiteral("SESSDATA"));
    const QString mid = cookieValue(QStringLiteral("DedeUserID"));
    if (session.isEmpty() || mid.isEmpty()) {
        clearFavorites();
        setFavoriteError(QStringLiteral("请先登录，再查看云端收藏夹"));
        return;
    }
    setFavoriteError(QString());
    requestFavoriteFolders();
}

void BiliClient::requestFavoriteFolders()
{
    const QString mid = cookieValue(QStringLiteral("DedeUserID"));
    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty() || mid.isEmpty()) {
        clearFavorites();
        setFavoriteError(QStringLiteral("请先登录，再查看云端收藏夹"));
        return;
    }
    const int seq = ++m_favFolderSeq;
    const int favSeqAtStart = ++m_favSeq;
    setFavoriteLoading(true);

    // list-all / created/list 都会校验 wbi 签名。不签名时服务端不报错，
    // 只返回 data:null，界面上看起来就是「0 个收藏夹」。
    auto apply = [this, seq, favSeqAtStart](const QJsonArray &list) {
        if (seq != m_favFolderSeq)
            return;
        applyFavoriteFolders(list);

        if (m_favoriteFolders.count() == 0) {
            m_favoriteVideos.clear();
            m_currentFavoriteId = 0;
            m_favoritePage = 0;
            m_favoriteHasMore = false;
            emit currentFavoriteIdChanged();
            emit favoriteHasMoreChanged();
            setFavoriteLoading(false);
            setFavoriteError(QStringLiteral("未读取到云端收藏夹，登录状态可能已失效"));
            return;
        }

        setFavoriteError(QString());
        // 列表返回前用户已经点选了其它收藏夹：不要再用旧的 m_currentFavoriteId 覆盖回去
        if (m_favSeq != favSeqAtStart)
            return;
        // 刷新后尽量停留在用户正在看的收藏夹；找不到就回退到第一个
        qint64 target = m_favoriteFolders.get(0).value(QStringLiteral("fid")).toLongLong();
        for (int i = 0; i < m_favoriteFolders.count(); ++i) {
            if (m_favoriteFolders.get(i).value(QStringLiteral("fid")).toLongLong()
                == m_currentFavoriteId) {
                target = m_currentFavoriteId;
                break;
            }
        }
        requestFavoriteVideos(target, 1);
    };

    auto fetchPaged = [this, mid, apply, seq] {
        if (seq != m_favFolderSeq)
            return;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("up_mid"), mid);
        params.addQueryItem(QStringLiteral("pn"), QStringLiteral("1"));
        params.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
        params.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kFavFolderPagedPath,
                                     WbiSigner::sign(params, m_mixinKey));
        getJson(
            url,
            [this, apply, seq](const QJsonObject &doc) {
                if (seq != m_favFolderSeq)
                    return;
                const QJsonArray list = doc.value(QStringLiteral("data"))
                                            .toObject()
                                            .value(QStringLiteral("list"))
                                            .toArray();
                qInfo("[fav] created/list 返回 %d 项", int(list.size()));
                apply(list);
            },
            [this, seq](const QString &message) {
                if (seq != m_favFolderSeq)
                    return;
                setFavoriteLoading(false);
                setFavoriteError(QStringLiteral("收藏夹列表加载失败：%1").arg(message));
            });
    };

    ensureWbi([this, mid, fetchPaged, apply, seq] {
        if (seq != m_favFolderSeq)
            return;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("up_mid"), mid);
        params.addQueryItem(QStringLiteral("web_location"), QStringLiteral("333.1387"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kFavFolderListPath,
                                     WbiSigner::sign(params, m_mixinKey));
        getJson(
            url,
            [this, fetchPaged, apply, seq](const QJsonObject &doc) {
                if (seq != m_favFolderSeq)
                    return;
                // getJson 把 -101 当成功放行，这里要单独挡住登录失效的情况
                if (doc.value(QStringLiteral("code")).toInt() == -101) {
                    clearFavorites();
                    setFavoriteLoading(false);
                    setFavoriteError(QStringLiteral("登录已失效，请重新登录"));
                    return;
                }

                const QJsonArray list = doc.value(QStringLiteral("data")).toArray();
                qInfo("[fav] created/list-all 返回 %d 项", int(list.size()));
                if (list.isEmpty()) {
                    // list-all 对部分账号直接回 null，改走分页接口再试一次
                    fetchPaged();
                    return;
                }
                apply(list);
            },
            [this, seq](const QString &message) {
                if (seq != m_favFolderSeq)
                    return;
                setFavoriteLoading(false);
                setFavoriteError(QStringLiteral("收藏夹列表加载失败：%1").arg(message));
            });
    });
}


bool BiliClient::applyFavoriteFolders(const QJsonArray &list, const QString &bvid)
{
    QVariantList folders;
    folders.reserve(list.size());
    QVariantList fids;
    bool sawFavState = false;
    for (const QJsonValue &value : list) {
        const QJsonObject obj = value.toObject();
        // created/list 的 id 才是 media_id（resource/list 的入参），
        // fid 只是收藏夹序号，优先取 id。
        const qint64 mediaId = obj.value(QStringLiteral("id")).toVariant().toLongLong();
        const qint64 shortId = obj.value(QStringLiteral("fid")).toVariant().toLongLong();
        const qint64 fid = mediaId > 0 ? mediaId : shortId;
        if (fid <= 0)
            continue;
        QVariantMap folder;
        folder.insert(QStringLiteral("fid"), fid);
        folder.insert(QStringLiteral("title"), obj.value(QStringLiteral("title")).toString());
        folder.insert(QStringLiteral("count"),
                      obj.value(QStringLiteral("media_count")).toInt(
                          obj.value(QStringLiteral("count")).toInt()));
        const bool favoured = obj.value(QStringLiteral("fav_state")).toInt() == 1;
        if (obj.contains(QStringLiteral("fav_state"))) {
            sawFavState = true;
            folder.insert(QStringLiteral("fav_state"), favoured);
        }
        folders.append(folder);
        if (favoured && !fids.contains(fid))
            fids.append(fid);
    }
    m_favoriteFolders.setItems(folders);
    qInfo("[fav] 云端收藏夹列表就绪：%d 个", int(folders.size()));

    if (!bvid.isEmpty()) {
        m_favoriteStatusBvid = bvid;
        if (sawFavState) {
            m_videoFavoriteFids = fids;
            emit videoFavoriteStateChanged();
        }
    }
    return sawFavState;
}

void BiliClient::setFavoriteActionBusy(bool on)
{
    if (m_favoriteActionBusy == on)
        return;
    m_favoriteActionBusy = on;
    emit favoriteActionChanged();
}

void BiliClient::setFavoriteActionError(const QString &message)
{
    if (m_favoriteActionError == message)
        return;
    m_favoriteActionError = message;
    emit favoriteActionChanged();
}

void BiliClient::loadVideoFavoriteState(const QString &bvid, qint64 aid)
{
    if (bvid.isEmpty())
        return;

    const QString session = cookieValue(QStringLiteral("SESSDATA"));
    const QString mid = cookieValue(QStringLiteral("DedeUserID"));
    if (session.isEmpty() || mid.isEmpty()) {
        m_favoriteStatusBvid = bvid;
        if (!m_videoFavoriteFids.isEmpty()) {
            m_videoFavoriteFids.clear();
            emit videoFavoriteStateChanged();
        }
        return;
    }
    // 仅在切换视频时清掉旧勾选态；同一视频重复刷新时保留旧值，
    // 避免弹窗打开瞬间勾选先闪没、等接口回来再出现。
    if (m_favoriteStatusBvid != bvid) {
        m_videoFavoriteFids.clear();
        m_favoriteStatusBvid = bvid;
        emit videoFavoriteStateChanged();
    }

    ensureWbi([this, bvid, aid, mid] {
        // 带 bvid 的收藏夹列表会额外返回 fav_state（1=该视频已收藏在此夹）
        auto queryFolders = [this, bvid, mid](const QString &path,
                                              const QUrlQuery &baseParams,
                                              std::function<void(bool)> done) {
            QUrlQuery params = baseParams;
            params.addQueryItem(QStringLiteral("up_mid"), mid);
            params.addQueryItem(QStringLiteral("bvid"), bvid);
            const QString url = QStringLiteral("%1%2?%3")
                                    .arg(kApiHome, path, WbiSigner::sign(params, m_mixinKey));
            getJson(url, [this, bvid, done](const QJsonObject &doc) {
                if (doc.value(QStringLiteral("code")).toInt() == -101)
                    return;
                const QJsonValue data = doc.value(QStringLiteral("data"));
                const QJsonArray list = data.isArray()
                                            ? data.toArray()
                                            : data.toObject().value(QStringLiteral("list")).toArray();
                done(applyFavoriteFolders(list, bvid));
            });
        };

        auto fetchVideoInfo = [this, bvid, aid] {
            if (aid <= 0)
                return;
            const QString url = QStringLiteral("%1%2?aid=%3")
                                    .arg(kApiHome, kFavVideoInfoPath, QString::number(aid));
            getJson(url, [this, bvid](const QJsonObject &doc) {
                QVariantList fids;
                const QJsonArray list = doc.value(QStringLiteral("data"))
                                            .toObject()
                                            .value(QStringLiteral("list"))
                                            .toArray();
                for (const QJsonValue &value : list) {
                    const QJsonObject obj = value.toObject();
                    qint64 fid = obj.value(QStringLiteral("fid")).toVariant().toLongLong();
                    if (fid <= 0)
                        fid = obj.value(QStringLiteral("id")).toVariant().toLongLong();
                    if (fid > 0 && !fids.contains(fid))
                        fids.append(fid);
                }
                if (m_favoriteStatusBvid == bvid) {
                    m_videoFavoriteFids = fids;
                    emit videoFavoriteStateChanged();
                }
            });
        };

        // 部分账号的 list-all 返回 data:null，回退分页接口；两者都不带 fav_state 时
        // 再用 /x/v2/fav/video/info 按 aid 兜底查询。
        QUrlQuery allParams;
        allParams.addQueryItem(QStringLiteral("web_location"), QStringLiteral("333.1387"));
        queryFolders(kFavFolderListPath, allParams, [this, fetchVideoInfo, queryFolders](bool ok) {
            if (ok)
                return;
            if (m_favoriteFolders.count() > 0) {
                fetchVideoInfo();
                return;
            }
            QUrlQuery pagedParams;
            pagedParams.addQueryItem(QStringLiteral("pn"), QStringLiteral("1"));
            pagedParams.addQueryItem(QStringLiteral("ps"), QStringLiteral("60"));
            pagedParams.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
            queryFolders(kFavFolderPagedPath, pagedParams,
                         [this, fetchVideoInfo](bool pagedOk) {
                             if (!pagedOk && m_favoriteFolders.count() > 0)
                                 fetchVideoInfo();
                         });
        });
    });
}

void BiliClient::updateVideoFavorite(qint64 aid, const QVariantList &addFids,
                                     const QVariantList &removeFids)
{
    if (aid <= 0 || (addFids.isEmpty() && removeFids.isEmpty()) || m_favoriteActionBusy)
        return;
    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty()
        || cookieValue(QStringLiteral("bili_jct")).isEmpty()) {
        setFavoriteActionError(QStringLiteral("请先登录"));
        emit favoriteActionFinished(false, QStringLiteral("请先登录"));
        return;
    }

    using FavStep = std::function<void(std::function<void()> done)>;
    QList<FavStep> steps;
    const QString referer = m_favoriteStatusBvid.isEmpty()
                                ? QStringLiteral("https://www.bilibili.com/video/")
                                : QStringLiteral("https://www.bilibili.com/video/%1")
                                      .arg(m_favoriteStatusBvid);
    auto failed = std::make_shared<QStringList>();

    for (const QVariant &v : addFids) {
        const qint64 fid = v.toLongLong();
        if (fid <= 0)
            continue;
        steps.append([this, aid, fid, referer, failed](std::function<void()> done) {
            QUrlQuery body;
            body.addQueryItem(QStringLiteral("aid"), QString::number(aid));
            body.addQueryItem(QStringLiteral("fid"), QString::number(fid));
            postForm(QStringLiteral("%1%2").arg(kApiHome, kFavVideoAddPath), body,
                     [done](const QJsonObject &) { done(); },
                     [done, failed](const QString &message) {
                         failed->append(message);
                         done();
                     }, referer);
        });
    }

    QStringList removeIdList;
    for (const QVariant &v : removeFids) {
        const qint64 fid = v.toLongLong();
        if (fid > 0)
            removeIdList.append(QString::number(fid));
    }
    if (!removeIdList.isEmpty()) {
        steps.append([this, aid, removeIdList, referer, failed](std::function<void()> done) {
            QUrlQuery body;
            body.addQueryItem(QStringLiteral("aid"), QString::number(aid));
            body.addQueryItem(QStringLiteral("fid"), removeIdList.join(','));
            postForm(QStringLiteral("%1%2").arg(kApiHome, kFavVideoDelPath), body,
                     [done](const QJsonObject &) { done(); },
                     [done, failed](const QString &message) {
                         failed->append(message);
                         done();
                     }, referer);
        });
    }

    setFavoriteActionBusy(true);
    setFavoriteActionError(QString());

    auto next = std::make_shared<std::function<void(int)>>();
    *next = [this, aid, addFids, removeFids, steps, failed, next](int index) {
        if (index < steps.size()) {
            steps[index]([next, index] { (*next)(index + 1); });
            return;
        }
        setFavoriteActionBusy(false);
        if (!failed->isEmpty()) {
            const QString message = failed->first();
            setFavoriteActionError(message);
            emit favoriteActionFinished(false, message);
            loadVideoFavoriteState(m_favoriteStatusBvid, aid);
            return;
        }
        QVariantList fids = m_videoFavoriteFids;
        for (const QVariant &v : addFids) {
            if (!fids.contains(v))
                fids.append(v);
        }
        for (const QVariant &v : removeFids)
            fids.removeAll(v);
        m_videoFavoriteFids = fids;
        emit videoFavoriteStateChanged();
        // 云端收藏夹计数与「全部收藏」缓存都要失效，避免收藏页显示旧数据
        m_allFavorites.clear();
        refreshFavorites();
        emit favoriteActionFinished(true, QString());
    };

    ensureBuvid([next] { (*next)(0); });
}

void BiliClient::requestFavoriteVideos(qint64 fid, int page)
{
    if (fid <= 0 || page <= 0)
        return;
    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty()
        || cookieValue(QStringLiteral("DedeUserID")).isEmpty()) {
        clearFavorites();
        setFavoriteError(QStringLiteral("请先登录，再查看云端收藏夹"));
        return;
    }
    setFavoriteError(QString());

    // 第 1 页开启新的浏览代次，使旧收藏夹/旧强刷的在途回调失效；翻页沿用当前代次
    const int seq = page <= 1 ? ++m_favSeq : m_favSeq;
    // 在等待 WBI 密钥前就置 loading，避免快速上拉时同一页被重复请求并追加
    setFavoriteLoading(true);
    ensureWbi([this, fid, page, seq] {
        if (seq != m_favSeq)
            return;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("media_id"), QString::number(fid));
        params.addQueryItem(QStringLiteral("pn"), QString::number(page));
        params.addQueryItem(QStringLiteral("ps"), QStringLiteral("30"));
        params.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("web_location"), QStringLiteral("333.1387"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kFavResourceListPath,
                                     WbiSigner::sign(params, m_mixinKey));

        setFavoriteLoading(true);
        getJson(
            url,
            [this, fid, page, seq](const QJsonObject &doc) {
                if (seq != m_favSeq)
                    return; // 迟到回包不能改写当前打开的收藏夹
                const int code = doc.value(QStringLiteral("code")).toInt(-1);
                if (code == -101) {
                    setFavoriteLoading(false);
                    setFavoriteError(QStringLiteral("登录已失效，请重新登录"));
                    return;
                }
                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                const QJsonArray medias = data.value(QStringLiteral("medias")).toArray();
                QVariantList videos;
                videos.reserve(medias.size());
                for (const QJsonValue &value : medias)
                    videos.append(videoCardFromFavorite(value.toObject()));

                if (page <= 1)
                    m_favoriteVideos.setItems(videos);
                else
                    m_favoriteVideos.appendItems(videos);

                m_currentFavoriteId = fid;
                m_favoritePage = page;
                m_favoriteHasMore = data.value(QStringLiteral("has_more")).toBool() && !videos.isEmpty();
                emit currentFavoriteIdChanged();
                emit favoriteHasMoreChanged();
                setFavoriteLoading(false);
                setFavoriteError(QString());
                qInfo("[fav] 收藏夹 %lld 第 %d 页就绪：%d 条",
                      static_cast<long long>(fid), page, int(videos.size()));
            },
            [this, seq](const QString &message) {
                if (seq != m_favSeq)
                    return;
                setFavoriteLoading(false);
                setFavoriteError(QStringLiteral("收藏夹视频加载失败：%1").arg(message));
            });
    });
}

void BiliClient::loadFavoriteFolder(qint64 fid, int page, bool force)
{
    if (fid <= 0 || (!force && fid == m_currentFavoriteId && page <= 1
                     && m_favoriteVideos.count() > 0))
        return;
    requestFavoriteVideos(fid, page > 0 ? page : 1);
}

void BiliClient::loadMoreFavoriteVideos()
{
    if (m_favoriteLoading || !m_favoriteHasMore || m_currentFavoriteId <= 0)
        return;
    requestFavoriteVideos(m_currentFavoriteId, m_favoritePage + 1);
}

// ---------------- 「视频」视图：全部收藏夹时间线 ----------------
// fav/resource/list 的 type=1 表示「查询范围 = 全部收藏夹」，一次请求拿到跨夹的
// 收藏视频流（官方收藏页的「视频」标签就是这个），不用按收藏夹逐个抓再合并。
void BiliClient::refreshAllFavorites()
{
    const QString session = cookieValue(QStringLiteral("SESSDATA"));
    const QString mid = cookieValue(QStringLiteral("DedeUserID"));
    if (session.isEmpty() || mid.isEmpty()) {
        ++m_allFavSeq;
        m_allFavorites.clear();
        m_allFavoritesHasMore = false;
        setAllFavoritesLoading(false);
        emit allFavoritesHasMoreChanged();
        setAllFavoritesError(QStringLiteral("请先登录，再查看全部收藏"));
        return;
    }
    setAllFavoritesError(QString());
    requestAllFavoriteVideos(1);
}

void BiliClient::loadMoreAllFavorites()
{
    if (m_allFavoritesLoading || !m_allFavoritesHasMore)
        return;
    requestAllFavoriteVideos(m_allFavPage + 1);
}


void BiliClient::requestAllFavoriteVideos(int page)
{
    if (page <= 0)
        return;
    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty()
        || cookieValue(QStringLiteral("DedeUserID")).isEmpty()) {
        ++m_allFavSeq;
        m_allFavorites.clear();
        m_allFavoritesHasMore = false;
        setAllFavoritesLoading(false);
        emit allFavoritesHasMoreChanged();
        setAllFavoritesError(QStringLiteral("请先登录，再查看全部收藏"));
        return;
    }
    // type=1 时 media_id 只用来定位「谁的收藏」，优先用自己收藏夹列表里的第一个夹，
    // 避免 m_currentFavoriteId 恰好是别人主页打开的收藏夹时传错 media_id。
    const bool first = page <= 1;
    qint64 mediaId = m_allFavMediaId;
    if (first || mediaId <= 0) {
        mediaId = 0;
        if (m_favoriteFolders.count() > 0)
            mediaId = m_favoriteFolders.get(0).value(QStringLiteral("fid")).toLongLong();
        if (mediaId <= 0)
            mediaId = m_currentFavoriteId;
    }
    if (mediaId <= 0) {
        setAllFavoritesError(QStringLiteral("还没读到收藏夹列表，请先刷新收藏夹"));
        return;
    }

    const int seq = first ? ++m_allFavSeq : m_allFavSeq;
    if (first)
        m_allFavMediaId = mediaId;

    ensureWbi([this, mediaId, page, first, seq] {
        if (seq != m_allFavSeq)
            return;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("media_id"), QString::number(mediaId));
        params.addQueryItem(QStringLiteral("pn"), QString::number(page));
        // 文档给的上限是 20，超过会被截断
        params.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
        params.addQueryItem(QStringLiteral("type"), QStringLiteral("1"));
        params.addQueryItem(QStringLiteral("order"), QStringLiteral("mtime"));
        params.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("web_location"), QStringLiteral("333.1387"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kFavResourceListPath,
                                     WbiSigner::sign(params, m_mixinKey));

        setAllFavoritesLoading(true);
        getJson(
            url,
            [this, mediaId, page, first, seq](const QJsonObject &doc) {
                if (seq != m_allFavSeq || mediaId != m_allFavMediaId)
                    return;
                if (doc.value(QStringLiteral("code")).toInt(-1) == -101) {
                    setAllFavoritesLoading(false);
                    setAllFavoritesError(QStringLiteral("登录已失效，请重新登录"));
                    return;
                }
                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                const QJsonArray medias = data.value(QStringLiteral("medias")).toArray();
                QVariantList videos;
                videos.reserve(medias.size());
                for (const QJsonValue &value : medias)
                    videos.append(videoCardFromFavorite(value.toObject()));

                if (first)
                    m_allFavorites.setItems(videos);
                else
                    m_allFavorites.appendItems(videos);

                m_allFavPage = page;
                m_allFavoritesHasMore =
                    data.value(QStringLiteral("has_more")).toBool() && !videos.isEmpty();
                emit allFavoritesHasMoreChanged();
                setAllFavoritesLoading(false);
                setAllFavoritesError(QString());
                qInfo("[fav] 全部收藏第 %d 页就绪：%d 条", page, int(videos.size()));
            },
            [this, seq](const QString &message) {
                if (seq != m_allFavSeq)
                    return;
                setAllFavoritesLoading(false);
                setAllFavoritesError(QStringLiteral("全部收藏加载失败：%1").arg(message));
            });
    });
}

void BiliClient::setFollowingLoading(bool on)
{
    if (m_followingLoading == on)
        return;
    m_followingLoading = on;
    emit followingLoadingChanged();
}

void BiliClient::setFollowingError(const QString &message)
{
    if (m_followingError == message)
        return;
    m_followingError = message;
    emit followingErrorChanged();
}

void BiliClient::setFollowingHasMore(bool on)
{
    if (m_followingHasMore == on)
        return;
    m_followingHasMore = on;
    emit followingHasMoreChanged();
}

void BiliClient::setFollowingTotal(int total)
{
    total = qMax(0, total);
    if (m_followingTotal == total)
        return;
    m_followingTotal = total;
    emit followingTotalChanged();
}

void BiliClient::setUserVideosLoading(bool on)
{
    if (m_userVideosLoading == on)
        return;
    m_userVideosLoading = on;
    emit userVideosLoadingChanged();
}

void BiliClient::setUserVideosError(const QString &message)
{
    if (m_userVideosError == message)
        return;
    m_userVideosError = message;
    emit userVideosErrorChanged();
}

void BiliClient::setUserVideosHasMore(bool on)
{
    if (m_userVideosHasMore == on)
        return;
    m_userVideosHasMore = on;
    emit userVideosHasMoreChanged();
}

void BiliClient::loadFollowing()
{
    requestFollowingPage(1, false);
}

void BiliClient::loadMoreFollowing()
{
    if (m_followingLoading || !m_followingHasMore)
        return;
    requestFollowingPage(m_followingPage + 1, true);
}

// 关注列表：x/relation/followings（Cookie + Referer 鉴权，不需要 WBI）。
// 官方「关注」页第一层展示的也是 UP 主列表，点进去才是 TA 的投稿；
// 旧实现直接铺动态 feed 里的视频，和页面标题对不上。
void BiliClient::requestFollowingPage(int page, bool append)
{
    const QString session = cookieValue(QStringLiteral("SESSDATA"));
    const QString selfMid = cookieValue(QStringLiteral("DedeUserID"));
    if (session.isEmpty() || selfMid.isEmpty()) {
        m_following.clear();
        m_followingRest.clear();
        m_recentUps.clear();
        m_recentUpMids.clear();
        m_followingSeen.clear();
        m_followingPage = 0;
        ++m_followingSeq; // 作废旧账号在途关注请求，避免回填
        setFollowingLoading(false);
        setFollowingHasMore(false);
        setFollowingTotal(0);
        setFollowingError(QStringLiteral("请先登录，再查看关注列表"));
        return;
    }

    const int seq = ++m_followingSeq;
    setFollowingError(QString());
    setFollowingLoading(true);

    // 首次加载先从动态 feed 提取最近更新的 UP（feed 按动态时间倒序），失败时降级为原顺序
    if (!append) {
        m_recentUps.clear();
        m_recentUpMids.clear();
        m_followingSeen.clear();
        fetchRecentFollowUps(seq, [this, selfMid, page, append, seq] {
            continueFollowingPage(selfMid, page, append, seq);
        });
    } else {
        continueFollowingPage(selfMid, page, append, seq);
    }
}

void BiliClient::fetchRecentFollowUps(int seq, const std::function<void()> &next)
{
    // feed/all 需要 WBI 签名；无论成败都调 next()，不阻塞关注列表加载。
    ensureWbi([this, seq, next] { fetchRecentFeedPage(seq, QString(), 0, next); });
}

void BiliClient::fetchRecentFeedPage(int seq, const QString &offset, int page,
                                     const std::function<void()> &next)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("timezone_offset"), QStringLiteral("-480"));
    if (!offset.isEmpty())
        params.addQueryItem(QStringLiteral("offset"), offset);
    // 不带 type = 全部动态（视频/图文/转发），与官方关注页「最近更新」口径一致：
    // 只统计视频投稿会漏掉最近只发了图文/转发的 UP（如码农高天）。
    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome, kDynamicFeedPath,
                                 WbiSigner::sign(params, m_mixinKey));

    getJson(
        url,
        [this, seq, page, next](const QJsonObject &doc) {
            if (seq != m_followingSeq)
                return; // 期间用户刷新过页面，本次结果整体作废

            QString nextOffset;
            if (doc.value(QStringLiteral("code")).toInt(-1) == 0) {
                const QJsonObject data =
                    doc.value(QStringLiteral("data")).toObject();
                const QJsonArray items = data.value(QStringLiteral("items")).toArray();
                for (const QJsonValue &value : items) {
                    // 转发动态的「更新者」是外层 author（被关注的 UP 自己）
                    const QJsonObject author = value.toObject()
                                                   .value(QStringLiteral("modules"))
                                                   .toObject()
                                                   .value(QStringLiteral("module_author"))
                                                   .toObject();
                    const qint64 mid = author.value(QStringLiteral("mid"))
                                           .toVariant()
                                           .toLongLong();
                    if (mid <= 0 || m_recentUpMids.contains(mid))
                        continue;
                    QVariantMap user;
                    user.insert(QStringLiteral("mid"), mid);
                    user.insert(QStringLiteral("name"),
                                author.value(QStringLiteral("name")).toString());
                    user.insert(QStringLiteral("face"),
                                normalizeUrl(author.value(QStringLiteral("face")).toString()));
                    user.insert(QStringLiteral("sign"), QString());
                    m_recentUps.append(user);
                    m_recentUpMids.insert(mid);
                }
                nextOffset = data.value(QStringLiteral("offset")).toString();
            }

            // 翻页上限：3 页约 60 条动态 / 30 位 UP，足够覆盖「最近更新」，
            // 又不至于让首屏等待太久；offset 缺失或不再变化时自然停。
            if (nextOffset.isEmpty() || page >= 2 || m_recentUps.size() >= 30) {
                QStringList names;
                for (const QVariant &item : m_recentUps)
                    names << item.toMap().value(QStringLiteral("name")).toString();
                qInfo("[follow] 最近更新 UP 共 %d 位：%s", int(m_recentUps.size()),
                      qPrintable(names.join(QStringLiteral("、"))));
                next();
                return;
            }
            fetchRecentFeedPage(seq, nextOffset, page + 1, next);
        },
        [this, seq, next](const QString &) {
            // feed 拉不动时降级为原顺序，不影响关注列表本身
            if (seq != m_followingSeq)
                return;
            next();
        });
}

void BiliClient::continueFollowingPage(const QString &selfMid, int page, bool append, int seq)
{

    // 关系接口偶发 -352，先把 buvid 补齐再请求，成功率和首页推荐保持一致。
    ensureBuvid([this, selfMid, page, append, seq] {
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("vmid"), selfMid);
        params.addQueryItem(QStringLiteral("pn"), QString::number(page));
        params.addQueryItem(QStringLiteral("ps"), QString::number(kFollowingPageSize));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kFollowingPath,
                                     params.toString(QUrl::FullyEncoded));

        getJson(
            url,
            [this, page, append, seq](const QJsonObject &doc) {
                if (seq != m_followingSeq)
                    return;

                const int code = doc.value(QStringLiteral("code")).toInt(-1);
                if (code == -101) {
                    setFollowingLoading(false);
                    setFollowingError(QStringLiteral("登录已失效，请重新登录"));
                    return;
                }
                if (code != 0) {
                    setFollowingLoading(false);
                    setFollowingError(QStringLiteral("关注列表加载失败：%1")
                                          .arg(doc.value(QStringLiteral("message"))
                                                   .toString(QStringLiteral("接口返回异常"))));
                    return;
                }

                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                const QJsonArray list = data.value(QStringLiteral("list")).toArray();
                QVariantList users;
                users.reserve(list.size());
                for (const QJsonValue &value : list) {
                    const QJsonObject obj = value.toObject();
                    const qint64 mid = obj.value(QStringLiteral("mid")).toVariant().toLongLong();
                    if (mid <= 0)
                        continue;
                    QVariantMap user;
                    user.insert(QStringLiteral("mid"), mid);
                    user.insert(QStringLiteral("name"),
                                obj.value(QStringLiteral("uname")).toString());
                    user.insert(QStringLiteral("face"),
                                normalizeUrl(obj.value(QStringLiteral("face")).toString()));
                    user.insert(QStringLiteral("sign"),
                                obj.value(QStringLiteral("sign")).toString());
                    users.append(user);
                }

                if (append) {
                    // 分页结果可能与 feed 提取的 UP / 之前的页重复，统一按 mid 去重
                    QVariantList fresh;
                    for (const QVariant &item : users) {
                        const QVariantMap user = item.toMap();
                        const qint64 mid = user.value(QStringLiteral("mid")).toLongLong();
                        if (m_followingSeen.contains(mid))
                            continue;
                        fresh.append(user);
                    }
                    m_followingRest.append(fresh);
                } else {
                    m_followingRest = users;
                }
                applyFollowingSort();

                m_followingPage = page;
                const int total = qMax(data.value(QStringLiteral("total")).toInt(m_following.count()),
                                       m_following.count());
                setFollowingTotal(total);
                if (total > 0)
                    setFollowingHasMore(m_following.count() < total);
                else
                    // total 缺失时按「本页是否装满」判断，至少不会把最后一页当成还有下一页
                    setFollowingHasMore(users.size() >= kFollowingPageSize);
                setFollowingLoading(false);
                setFollowingError(QString());
                qInfo("[follow] 关注列表第 %d 页就绪：%d 位（已加载 %d，最近更新置顶 %d）",
                      page, int(users.size()), m_following.count(), int(m_recentUps.size()));
            },
            [this, seq](const QString &message) {
                if (seq != m_followingSeq)
                    return;
                setFollowingLoading(false);
                setFollowingError(QStringLiteral("关注列表加载失败：%1").arg(message));
            });
    });
}

void BiliClient::applyFollowingSort()
{
    // 关注序数据(rest)做字段补齐源;feed 提取的 UP 只有 mid/name/face
    QHash<qint64, QVariantMap> restMap;
    for (const QVariant &item : m_followingRest) {
        const QVariantMap user = item.toMap();
        restMap.insert(user.value(QStringLiteral("mid")).toLongLong(), user);
    }

    // 推荐排序(基准序)：最近更新的 UP 在前，其余按关注序补后
    QVariantList recommend;
    m_followingSeen.clear();
    for (const QVariant &item : m_recentUps) {
        QVariantMap user = item.toMap();
        const qint64 mid = user.value(QStringLiteral("mid")).toLongLong();
        if (m_followingSeen.contains(mid))
            continue;
        m_followingSeen.insert(mid);
        if (restMap.contains(mid))
            user = restMap.value(mid);
        // 标记「最近更新」来源，签名缺失时 QML 显示更新提示而非"暂无签名"
        user.insert(QStringLiteral("recentlyUpdated"), true);
        recommend.append(user);
    }
    for (const QVariant &item : m_followingRest) {
        const QVariantMap user = item.toMap();
        const qint64 mid = user.value(QStringLiteral("mid")).toLongLong();
        if (m_followingSeen.contains(mid))
            continue;
        m_followingSeen.insert(mid);
        recommend.append(user);
    }

    QVariantList sorted;
    if (m_followingSortMode == 2) {
        // 最近关注：纯 followings 原序在前，feed 提取但尚未出现在已加载页的补后
        QSet<qint64> seen;
        for (const QVariant &item : m_followingRest) {
            const QVariantMap user = item.toMap();
            seen.insert(user.value(QStringLiteral("mid")).toLongLong());
            sorted.append(user);
        }
        for (const QVariant &item : m_recentUps) {
            const QVariantMap user = item.toMap();
            const qint64 mid = user.value(QStringLiteral("mid")).toLongLong();
            if (seen.contains(mid))
                continue;
            seen.insert(mid);
            QVariantMap u = user;
            u.insert(QStringLiteral("recentlyUpdated"), true);
            sorted.append(u);
        }
    } else {
        sorted = recommend;
    }

    if (m_followingSortMode == 1) {
        // 最常访问：按本地累计访问次数降序（stable，次数相同的保持基准序）
        const QJsonObject visits =
            QSettings().value(QStringLiteral("following/visits")).toJsonObject();
        std::stable_sort(sorted.begin(), sorted.end(),
                         [&visits](const QVariant &a, const QVariant &b) {
                             const qint64 ma = a.toMap()
                                                   .value(QStringLiteral("mid"))
                                                   .toLongLong();
                             const qint64 mb = b.toMap()
                                                   .value(QStringLiteral("mid"))
                                                   .toLongLong();
                             return visits.value(QString::number(ma)).toInt(0)
                                    > visits.value(QString::number(mb)).toInt(0);
                         });
    }

    m_following.setItems(sorted);
}

void BiliClient::setFollowingSortMode(int mode)
{
    mode = qBound(0, mode, 2);
    if (m_followingSortMode == mode)
        return;
    m_followingSortMode = mode;
    applyFollowingSort();
    emit followingSortModeChanged();
}

void BiliClient::recordUserVisit(qint64 mid)
{
    if (mid <= 0)
        return;
    QSettings s;
    QJsonObject visits = s.value(QStringLiteral("following/visits")).toJsonObject();
    const QString key = QString::number(mid);
    visits.insert(key, visits.value(key).toInt(0) + 1);
    s.setValue(QStringLiteral("following/visits"), visits);
    // 当前正在按「最常访问」排序时立即重排
    if (m_followingSortMode == 1)
        applyFollowingSort();
}

void BiliClient::resetFollowing()
{
    ++m_followingSeq; // 退出登录时作废旧账号在途请求
    m_following.clear();
    m_followingRest.clear();
    m_recentUps.clear();
    m_recentUpMids.clear();
    m_followingSeen.clear();
    m_followingPage = 0;
    setFollowingLoading(false);
    setFollowingHasMore(false);
    setFollowingTotal(0);
    setFollowingError(QString());
}

void BiliClient::loadUserVideos(qint64 mid, const QString &name)
{
    if (mid <= 0)
        return;
    const bool changed = (mid != m_userVideosMid);
    m_userVideosMid = mid;
    m_userVideosName = name;
    if (changed) {
        m_userVideos.clear();
        m_userVideosPage = 0;
        setUserVideosHasMore(false);
        setUserVideosError(QString());
    }
    requestUserVideos(1, false);
}

void BiliClient::loadMoreUserVideos()
{
    if (m_userVideosMid <= 0 || m_userVideosLoading || !m_userVideosHasMore)
        return;
    requestUserVideos(m_userVideosPage + 1, true);
}

// 某位 UP 主的最新投稿：x/series/recArchivesByKeywords 是公开接口，
// 不需要 WBI（x/space/wbi/arc/search 会被 -352 风控），返回结构与合集接口一致。
void BiliClient::requestUserVideos(int page, bool append)
{
    if (m_userVideosMid <= 0)
        return;

    const int seq = ++m_userVideosSeq;
    setUserVideosError(QString());
    setUserVideosLoading(true);

    ensureBuvid([this, page, append, seq] {
        const qint64 mid = m_userVideosMid;
        const QString name = m_userVideosName;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("mid"), QString::number(mid));
        params.addQueryItem(QStringLiteral("keywords"), QString());
        params.addQueryItem(QStringLiteral("ps"), QString::number(kUserVideosPageSize));
        params.addQueryItem(QStringLiteral("pn"), QString::number(page));
        params.addQueryItem(QStringLiteral("orderby"), QStringLiteral("pubdate"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kUserVideosPath,
                                     params.toString(QUrl::FullyEncoded));

        getJson(
            url,
            [this, mid, name, page, append, seq](const QJsonObject &doc) {
                if (seq != m_userVideosSeq || mid != m_userVideosMid)
                    return;

                const int code = doc.value(QStringLiteral("code")).toInt(-1);
                if (code != 0) {
                    setUserVideosLoading(false);
                    setUserVideosError(QStringLiteral("投稿加载失败：%1")
                                           .arg(doc.value(QStringLiteral("message"))
                                                    .toString(QStringLiteral("接口返回异常"))));
                    return;
                }

                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                const QJsonArray archives = data.value(QStringLiteral("archives")).toArray();
                QVariantList videos;
                videos.reserve(archives.size());
                for (const QJsonValue &value : archives) {
                    const QJsonObject obj = value.toObject();
                    const QString bvid = obj.value(QStringLiteral("bvid")).toString();
                    if (bvid.isEmpty())
                        continue;
                    const QJsonObject stat = obj.value(QStringLiteral("stat")).toObject();
                    const qint64 duration = obj.value(QStringLiteral("duration"))
                                                .toVariant().toLongLong();
                    QVariantMap card;
                    card.insert(QStringLiteral("bvid"), bvid);
                    card.insert(QStringLiteral("cid"), qint64(0));
                    card.insert(QStringLiteral("title"),
                                obj.value(QStringLiteral("title")).toString());
                    card.insert(QStringLiteral("cover"),
                                normalizeUrl(obj.value(QStringLiteral("pic")).toString()));
                    card.insert(QStringLiteral("up"), name);
                    card.insert(QStringLiteral("upMid"), mid);
                    card.insert(QStringLiteral("play"),
                                formatCount(stat.value(QStringLiteral("view"))
                                                .toVariant().toLongLong()));
                    card.insert(QStringLiteral("danmaku"), QStringLiteral("0"));
                    card.insert(QStringLiteral("duration"), formatDuration(duration));
                    card.insert(QStringLiteral("durationSec"), duration);
                    videos.append(card);
                }

                if (append)
                    m_userVideos.appendItems(videos);
                else
                    m_userVideos.setItems(videos);

                m_userVideosPage = page;
                const int total = data.value(QStringLiteral("page"))
                                      .toObject()
                                      .value(QStringLiteral("total"))
                                      .toInt(m_userVideos.count());
                if (total > 0)
                    setUserVideosHasMore(m_userVideos.count() < total);
                else
                    setUserVideosHasMore(videos.size() >= kUserVideosPageSize);
                setUserVideosLoading(false);
                setUserVideosError(QString());
                qInfo("[follow] UP %s 的投稿第 %d 页就绪：%d 条（已加载 %d）",
                      qUtf8Printable(QString::number(mid)), page, int(videos.size()),
                      m_userVideos.count());
            },
            [this, seq](const QString &message) {
                if (seq != m_userVideosSeq)
                    return;
                setUserVideosLoading(false);
                setUserVideosError(QStringLiteral("投稿加载失败：%1").arg(message));
            });
    });
}

// ------------------------------------------------------------ UP 主资料卡 ----
// 播放页（非全屏）点击头像/昵称弹出的官方同款资料卡：概览、动态、投稿（视频 / 图文）。
// 先用视频详情已有的头像与昵称秒开，再并发补齐云端资料、粉丝数、视频投稿与动态。

void BiliClient::setUpCardLoading(bool on)
{
    if (m_upCardLoading == on)
        return;
    m_upCardLoading = on;
    emit upCardChanged();
}

void BiliClient::setUpCardError(const QString &message)
{
    if (m_upCardError == message)
        return;
    m_upCardError = message;
    emit upCardChanged();
}

QString BiliClient::dynamicDescText(const QJsonObject &modules)
{
    const QJsonObject dyn = modules.value(QStringLiteral("module_dynamic")).toObject();
    const QJsonObject desc = dyn.value(QStringLiteral("desc")).toObject();
    QString text = desc.value(QStringLiteral("text")).toString();
    if (text.isEmpty()) {
        const QJsonArray nodes = desc.value(QStringLiteral("rich_text_nodes")).toArray();
        for (const QJsonValue &value : nodes)
            text += value.toObject().value(QStringLiteral("text")).toString();
    }
    if (text.isEmpty()) {
        const QJsonObject opus = dyn.value(QStringLiteral("major"))
                                     .toObject()
                                     .value(QStringLiteral("opus"))
                                     .toObject();
        text = opus.value(QStringLiteral("title")).toString();
        const QString summary = opus.value(QStringLiteral("summary"))
                                    .toObject()
                                    .value(QStringLiteral("text"))
                                    .toString();
        if (!summary.isEmpty())
            text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + summary;
    }
    return text.trimmed();
}

QVariantList BiliClient::dynamicImages(const QJsonObject &major)
{
    QVariantList images;
    const auto append = [&images](const QString &raw) {
        const QString url = normalizeUrl(raw);
        if (!url.isEmpty() && !images.contains(url))
            images.append(url);
    };
    const QJsonObject opus = major.value(QStringLiteral("opus")).toObject();
    for (const QJsonValue &value : opus.value(QStringLiteral("pics")).toArray())
        append(value.toObject().value(QStringLiteral("url")).toString());
    const QJsonObject draw = major.value(QStringLiteral("draw")).toObject();
    for (const QJsonValue &value : draw.value(QStringLiteral("items")).toArray())
        append(value.toObject().value(QStringLiteral("src")).toString());
    append(major.value(QStringLiteral("article")).toObject()
               .value(QStringLiteral("cover")).toString());
    return images;
}

QString BiliClient::dynamicJumpUrl(const QJsonObject &item)
{
    const QJsonObject major = item.value(QStringLiteral("modules"))
                                  .toObject()
                                  .value(QStringLiteral("module_dynamic"))
                                  .toObject()
                                  .value(QStringLiteral("major"))
                                  .toObject();
    for (const char *key : { "archive", "article", "opus", "pgc", "live_rcmd" }) {
        const QString url = major.value(QLatin1String(key))
                                .toObject()
                                .value(QStringLiteral("jump_url"))
                                .toString();
        if (!url.isEmpty())
            return url.startsWith(QStringLiteral("//"))
                       ? QStringLiteral("https:") + url : url;
    }
    const QString id = item.value(QStringLiteral("id_str")).toString();
    if (!id.isEmpty()) {
        if (item.value(QStringLiteral("type")).toString()
            == QStringLiteral("DYNAMIC_TYPE_ARTICLE")) {
            const QString rid = item.value(QStringLiteral("basic")).toObject()
                                    .value(QStringLiteral("rid_str")).toString();
            if (!rid.isEmpty())
                return QStringLiteral("https://www.bilibili.com/read/cv%1").arg(rid);
        }
        return QStringLiteral("https://www.bilibili.com/opus/%1").arg(id);
    }
    return QString();
}

void BiliClient::loadUpCard(qint64 mid, const QString &fallbackName,
                            const QString &fallbackFace)
{
    if (mid <= 0)
        return;

    const int seq = ++m_upCardSeq;
    auto pending = std::make_shared<int>(5);
    const auto done = [this, seq, pending] {
        --(*pending);
        if (*pending <= 0 && seq == m_upCardSeq)
            setUpCardLoading(false);
    };

    QVariantMap info;
    info.insert(QStringLiteral("mid"), mid);
    info.insert(QStringLiteral("name"), fallbackName);
    info.insert(QStringLiteral("face"), normalizeUrl(fallbackFace));
    info.insert(QStringLiteral("sign"), QString());
    info.insert(QStringLiteral("level"), 0);
    info.insert(QStringLiteral("official"), QString());
    info.insert(QStringLiteral("vip"), QString());
    info.insert(QStringLiteral("follower"), QStringLiteral("-"));
    info.insert(QStringLiteral("following"), QStringLiteral("-"));
    info.insert(QStringLiteral("followed"), false);
    m_upCardInfo = info;
    m_upCardVideos.clear();
    m_upCardDynamics.clear();
    m_upCardArticles.clear();
    setUpCardError(QString());
    setUpCardLoading(true);
    emit upCardChanged();

    // 1. 昵称 / 头像 / 签名 / 认证 / 等级
    const QString infoUrl = QStringLiteral("%1%2?mid=%3")
                                .arg(kApiHome, kUpCardInfoPath, QString::number(mid));
    getJson(infoUrl, [this, seq, mid, done](const QJsonObject &doc) {
        done();
        if (seq != m_upCardSeq)
            return;
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        if (data.isEmpty())
            return;
        m_upCardInfo.insert(QStringLiteral("name"),
                            data.value(QStringLiteral("name")).toString());
        m_upCardInfo.insert(QStringLiteral("face"),
                            normalizeUrl(data.value(QStringLiteral("face")).toString()));
        m_upCardInfo.insert(QStringLiteral("sign"),
                            data.value(QStringLiteral("sign")).toString());
        m_upCardInfo.insert(QStringLiteral("level"),
                            data.value(QStringLiteral("level")).toInt());
        m_upCardInfo.insert(QStringLiteral("official"),
                            data.value(QStringLiteral("official")).toObject()
                                .value(QStringLiteral("title")).toString());
        m_upCardInfo.insert(QStringLiteral("vip"),
                            data.value(QStringLiteral("vip")).toObject()
                                .value(QStringLiteral("label")).toObject()
                                .value(QStringLiteral("text")).toString());
        m_upCardInfo.insert(QStringLiteral("followed"),
                            data.value(QStringLiteral("is_followed")).toBool());
        emit upCardChanged();
    }, [done](const QString &) { done(); });

    // 2. 关注 / 粉丝数
    const QString statUrl = QStringLiteral("%1%2?vmid=%3")
                                .arg(kApiHome, kUpStatPath, QString::number(mid));
    getJson(statUrl, [this, seq, done](const QJsonObject &doc) {
        done();
        if (seq != m_upCardSeq)
            return;
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        m_upCardInfo.insert(QStringLiteral("follower"),
                            formatCount(data.value(QStringLiteral("follower"))
                                            .toVariant().toLongLong()));
        m_upCardInfo.insert(QStringLiteral("following"),
                            formatCount(data.value(QStringLiteral("following"))
                                            .toVariant().toLongLong()));
        emit upCardChanged();
    }, [done](const QString &) { done(); });

    // 3. 投稿 · 视频：官方 App 空间稿件列表（免 WBI，按发布时间倒序）
    auto applyArchives = [this, seq](const QJsonArray &archives) {
        if (seq != m_upCardSeq)
            return;
        QVariantList videos;
        videos.reserve(archives.size());
        for (const QJsonValue &value : archives) {
            const QJsonObject obj = value.toObject();
            const QString bvid = obj.value(QStringLiteral("bvid")).toString();
            if (bvid.isEmpty())
                continue;
            const QJsonObject stat = obj.value(QStringLiteral("stat")).toObject();
            const qint64 duration = obj.value(QStringLiteral("duration"))
                                        .toVariant().toLongLong();
            QVariantMap card;
            card.insert(QStringLiteral("bvid"), bvid);
            card.insert(QStringLiteral("title"), obj.value(QStringLiteral("title")).toString());
            card.insert(QStringLiteral("cover"),
                        normalizeUrl(obj.value(QStringLiteral("pic")).toString()));
            card.insert(QStringLiteral("play"),
                        formatCount(stat.value(QStringLiteral("view"))
                                        .toVariant().toLongLong()));
            card.insert(QStringLiteral("danmaku"),
                        formatCount(stat.value(QStringLiteral("danmaku"))
                                        .toVariant().toLongLong()));
            card.insert(QStringLiteral("duration"), formatDuration(duration));
            videos.append(card);
        }
        m_upCardVideos = videos;
        emit upCardChanged();
    };
    const QString arcUrl = QStringLiteral("%1%2?mid=%3&pn=1&ps=20")
                               .arg(kApiHome, kSpaceArcListPath, QString::number(mid));
    getJson(arcUrl, [this, seq, mid, done, applyArchives](const QJsonObject &doc) {
        const QJsonArray archives = doc.value(QStringLiteral("data"))
                                        .toObject()
                                        .value(QStringLiteral("archives"))
                                        .toArray();
        if (!archives.isEmpty()) {
            done();
            applyArchives(archives);
            return;
        }
        // 兜底：关注页使用的公开接口（部分账号 arc/list 被风控时）
        QUrlQuery arcParams;
        arcParams.addQueryItem(QStringLiteral("mid"), QString::number(mid));
        arcParams.addQueryItem(QStringLiteral("keywords"), QString());
        arcParams.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
        arcParams.addQueryItem(QStringLiteral("pn"), QStringLiteral("1"));
        arcParams.addQueryItem(QStringLiteral("orderby"), QStringLiteral("pubdate"));
        const QString fallback = QStringLiteral("%1%2?%3")
                                     .arg(kApiHome, kUserVideosPath,
                                          arcParams.toString(QUrl::FullyEncoded));
        getJson(fallback, [done, applyArchives](const QJsonObject &doc2) {
            done();
            applyArchives(doc2.value(QStringLiteral("data"))
                              .toObject()
                              .value(QStringLiteral("archives"))
                              .toArray());
        }, [done](const QString &) { done(); });
    }, [this, seq, mid, done, applyArchives](const QString &) {
        done();
        QUrlQuery arcParams;
        arcParams.addQueryItem(QStringLiteral("mid"), QString::number(mid));
        arcParams.addQueryItem(QStringLiteral("keywords"), QString());
        arcParams.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
        arcParams.addQueryItem(QStringLiteral("pn"), QStringLiteral("1"));
        arcParams.addQueryItem(QStringLiteral("orderby"), QStringLiteral("pubdate"));
        const QString fallback = QStringLiteral("%1%2?%3")
                                     .arg(kApiHome, kUserVideosPath,
                                          arcParams.toString(QUrl::FullyEncoded));
        getJson(fallback, [applyArchives](const QJsonObject &doc2) {
            applyArchives(doc2.value(QStringLiteral("data"))
                              .toObject()
                              .value(QStringLiteral("archives"))
                              .toArray());
        }, [](const QString &) {});
    });

    // 4. 空间动态：个人动态流（features=itemOpusStyle 才能拿到图文正文）
    //    注意：feed/space 没有 type 过滤参数，早期传的 DYNAMIC_TYPE_ALL 无意义。
    ensureWbi([this, seq, mid, done] {
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("host_mid"), QString::number(mid));
        params.addQueryItem(QStringLiteral("timezone_offset"), QStringLiteral("-480"));
        params.addQueryItem(QStringLiteral("features"), QStringLiteral("itemOpusStyle"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kSpaceDynamicPath,
                                     WbiSigner::sign(params, m_mixinKey));
        getJson(url, [this, seq, done](const QJsonObject &doc) {
            done();
            if (seq != m_upCardSeq)
                return;
            const QJsonArray items = doc.value(QStringLiteral("data"))
                                         .toObject()
                                         .value(QStringLiteral("items"))
                                         .toArray();
            QVariantList dynamics;
            QVariantList fallbackArticles;
            for (const QJsonValue &value : items) {
                const QJsonObject item = value.toObject();
                const QString type = item.value(QStringLiteral("type")).toString();
                QJsonObject modules = item.value(QStringLiteral("modules")).toObject();
                const QJsonObject orig = item.value(QStringLiteral("orig")).toObject();
                QString forwardPrefix;
                if (!orig.isEmpty() && type == QStringLiteral("DYNAMIC_TYPE_FORWARD")) {
                    forwardPrefix = QStringLiteral("转发 @%1：")
                                        .arg(orig.value(QStringLiteral("modules"))
                                                 .toObject()
                                                 .value(QStringLiteral("module_author"))
                                                 .toObject()
                                                 .value(QStringLiteral("name"))
                                                 .toString());
                    modules = orig.value(QStringLiteral("modules")).toObject();
                }
                const QJsonObject major = modules.value(QStringLiteral("module_dynamic"))
                                              .toObject()
                                              .value(QStringLiteral("major"))
                                              .toObject();
                // 跳过已删除 / 不可见的动态
                if (!item.value(QStringLiteral("visible")).toBool(true)
                    || (major.value(QStringLiteral("none")).isObject()
                        && !major.value(QStringLiteral("none")).isNull()))
                    continue;
                const QJsonObject author = modules.value(QStringLiteral("module_author"))
                                               .toObject();
                const QJsonObject stat = modules.value(QStringLiteral("module_stat"))
                                             .toObject();
                const QString text = dynamicDescText(modules);
                const QVariantList images = dynamicImages(major);
                const QJsonObject archive = major.value(QStringLiteral("archive")).toObject();
                const QJsonObject articleObj = major.value(QStringLiteral("article")).toObject();
                const QString bvid = archive.value(QStringLiteral("bvid")).toString();
                const QString title = !archive.isEmpty()
                                          ? archive.value(QStringLiteral("title")).toString()
                                          : articleObj.value(QStringLiteral("title")).toString();
                const QString cover = !archive.isEmpty()
                                          ? normalizeUrl(archive.value(QStringLiteral("cover")).toString())
                                          : (images.isEmpty() ? QString()
                                                              : images.first().toString());

                QVariantMap card;
                card.insert(QStringLiteral("type"), type);
                card.insert(QStringLiteral("time"), author.value(QStringLiteral("pub_time")).toString());
                card.insert(QStringLiteral("text"), forwardPrefix + text);
                card.insert(QStringLiteral("title"), title);
                card.insert(QStringLiteral("cover"), cover);
                card.insert(QStringLiteral("images"), images);
                card.insert(QStringLiteral("bvid"), bvid);
                card.insert(QStringLiteral("play"),
                            archive.value(QStringLiteral("stat")).toObject()
                                .value(QStringLiteral("play")).toString());
                card.insert(QStringLiteral("duration"),
                            archive.value(QStringLiteral("duration_text")).toString());
                card.insert(QStringLiteral("likes"), QString::number(
                    stat.value(QStringLiteral("like")).toObject()
                        .value(QStringLiteral("count")).toInt()));
                card.insert(QStringLiteral("comments"), QString::number(
                    stat.value(QStringLiteral("comment")).toObject()
                        .value(QStringLiteral("count")).toInt()));
                card.insert(QStringLiteral("url"), dynamicJumpUrl(item));
                if (dynamics.size() < 20)
                    dynamics.append(card);

                // 仅在官方图文接口失败时作为兜底，避免把普通动态误当成图文投稿
                const bool isArticle = (type == QStringLiteral("DYNAMIC_TYPE_DRAW")
                                        || type == QStringLiteral("DYNAMIC_TYPE_ARTICLE")
                                        || type == QStringLiteral("DYNAMIC_TYPE_OPUS"));
                if (isArticle && fallbackArticles.size() < 20
                    && (!text.isEmpty() || !images.isEmpty() || !title.isEmpty())) {
                    QVariantMap art;
                    art.insert(QStringLiteral("title"),
                               title.isEmpty() ? text.left(40) : title);
                    art.insert(QStringLiteral("text"), text);
                    art.insert(QStringLiteral("cover"), cover);
                    art.insert(QStringLiteral("images"), images);
                    art.insert(QStringLiteral("time"),
                               author.value(QStringLiteral("pub_time")).toString());
                    art.insert(QStringLiteral("likes"), card.value(QStringLiteral("likes")));
                    art.insert(QStringLiteral("url"), card.value(QStringLiteral("url")));
                    fallbackArticles.append(art);
                }
            }
            m_upCardDynamics = dynamics;
            if (m_upCardArticles.isEmpty())
                m_upCardArticles = fallbackArticles;
            emit upCardChanged();
        }, [this, seq, done](const QString &message) {
            done();
            if (seq == m_upCardSeq)
                setUpCardError(QStringLiteral("动态暂不可用：%1").arg(message));
        });
    });

    // 5. 投稿 · 图文：官方空间图文列表（只含图文稿件，不含转发动态）
    const QString opusUrl = QStringLiteral("%1%2?host_mid=%3&page=1")
                                .arg(kApiHome, kSpaceOpusFeedPath, QString::number(mid));
    getJson(opusUrl, [this, seq, done](const QJsonObject &doc) {
        done();
        if (seq != m_upCardSeq)
            return;
        const QJsonArray items = doc.value(QStringLiteral("data"))
                                     .toObject()
                                     .value(QStringLiteral("items"))
                                     .toArray();
        QVariantList articles;
        articles.reserve(items.size());
        for (const QJsonValue &value : items) {
            const QJsonObject obj = value.toObject();
            const QString content = obj.value(QStringLiteral("content")).toString().trimmed();
            const QString url = obj.value(QStringLiteral("jump_url")).toString();
            const QJsonObject cover = obj.value(QStringLiteral("cover")).toObject();
            const QString coverUrl = normalizeUrl(cover.value(QStringLiteral("url")).toString());
            if (content.isEmpty() && coverUrl.isEmpty() && url.isEmpty())
                continue;
            // 取正文首行作为标题，去掉多余空白
            QString title = content.section(QLatin1Char('\n'), 0, 0).trimmed();
            if (title.size() > 60)
                title = title.left(60) + QStringLiteral("…");
            QVariantMap art;
            art.insert(QStringLiteral("title"), title);
            art.insert(QStringLiteral("text"), content);
            art.insert(QStringLiteral("cover"), coverUrl);
            art.insert(QStringLiteral("images"), QVariantList());
            art.insert(QStringLiteral("time"), QString());
            art.insert(QStringLiteral("likes"),
                       obj.value(QStringLiteral("stat")).toObject()
                          .value(QStringLiteral("like")).toString());
            art.insert(QStringLiteral("url"),
                       url.startsWith(QStringLiteral("//"))
                           ? QStringLiteral("https:") + url : url);
            articles.append(art);
        }
        // 官方接口成功时即以真实结果为准（为空就是没有图文投稿，不拿动态兜底）
        m_upCardArticles = articles;
        emit upCardChanged();
    }, [done](const QString &) { done(); });
}

// ---------------------------------------------------------------- 消息中心 ----
// 消息中心没有匿名可用的公开接口（reply / at / like / unread 一律 -101），
// 但都是标准 web 接口：只要带上 SESSDATA 就能用，路径与网页版一致。
// 国际版 APK 的消息页走的是 IM 长连接（bplus/im），与本工程无复用价值。

QString BiliClient::aidToBvid(qint64 aid)
{
    // av → BV 的公开换算：先异或再加偏移，然后按 58 进制填进固定模板的 6 个位置。
    // 消息里的 uri 只有 bilibili://video/<aid>，靠这个才能直接进视频页。
    if (aid <= 0)
        return QString();
    static const char kTable[] = "fZodR9XQDSUm21yCkr6zBqiveYah8bt4xsWpHnJE7jL5VG3guMTKNPAwcF";
    static const int kPos[6] = {11, 10, 3, 8, 4, 6};
    qint64 n = (aid ^ 177451812LL) + 8728348608LL;
    QString out = QStringLiteral("BV1  4 1 7  ");
    for (int i = 0; i < 6; ++i) {
        out[kPos[i]] = QLatin1Char(kTable[n % 58]);
        n /= 58;
    }
    return out;
}

QString BiliClient::bvidFromUri(const QString &uri) const
{
    if (uri.isEmpty())
        return QString();
    static const QRegularExpression bvRe(QStringLiteral("BV[0-9A-Za-z]{10}"));
    const QRegularExpressionMatch bvMatch = bvRe.match(uri);
    if (bvMatch.hasMatch())
        return bvMatch.captured(0);

    static const QRegularExpression avRe(QStringLiteral("(?:/av|video/)(\\d{1,15})"));
    const QRegularExpressionMatch avMatch = avRe.match(uri);
    if (avMatch.hasMatch())
        return aidToBvid(avMatch.captured(1).toLongLong());
    return QString();
}

// 当前版 msgfeed 的一条记录长这样（2026-11 实测）：
//   { id, counts, is_multi, reply_time, user{mid,nickname,avatar}, item{...} }
//   item: title=被评论的视频标题、uri=https://www.bilibili.com/video/BV...、
//         source_content=对方发的这条内容、root_reply_content=我原来的评论、
//         image=封面（评论类业务常常给空串）
// 早几版把回复放在 top-level reply.content.message 里，这里保留该回退路径，
// 免得服务端灰度回退时整页空白。
QVariantMap BiliClient::messageCard(const QJsonObject &item, const QString &kind) const
{
    const QJsonObject subject = item.value(QStringLiteral("item")).toObject();
    // 点赞消息可能是一批人（users 数组），回复 / @ 只有单个 user
    QJsonObject who = item.value(QStringLiteral("user")).toObject();
    const QJsonArray users = item.value(QStringLiteral("users")).toArray();
    if (who.isEmpty() && !users.isEmpty())
        who = users.first().toObject();

    const QJsonObject legacyReply = item.value(QStringLiteral("reply")).toObject();
    const QJsonObject legacyUser = legacyReply.value(QStringLiteral("user")).toObject();
    if (who.isEmpty() && !legacyUser.isEmpty())
        who = legacyUser;
    const QJsonObject legacyContent = legacyReply.value(QStringLiteral("content")).toObject();

    QString text = subject.value(QStringLiteral("source_content")).toString();
    if (text.isEmpty())
        text = subject.value(QStringLiteral("message")).toString();
    if (text.isEmpty())
        text = legacyContent.value(QStringLiteral("message")).toString();
    if (text.isEmpty())
        text = item.value(QStringLiteral("source_content")).toString();

    QString uri = subject.value(QStringLiteral("uri")).toString();
    if (uri.isEmpty())
        uri = subject.value(QStringLiteral("native_uri")).toString();
    if (uri.isEmpty())
        uri = item.value(QStringLiteral("uri")).toString();

    qint64 ctime = qint64(item.value(QStringLiteral("reply_time")).toDouble());
    if (ctime <= 0)
        ctime = qint64(item.value(QStringLiteral("ctime")).toDouble());
    if (ctime <= 0)
        ctime = qint64(legacyReply.value(QStringLiteral("ctime")).toDouble());

    QString cover = subject.value(QStringLiteral("image")).toString();
    if (cover.isEmpty())
        cover = item.value(QStringLiteral("image")).toString();

    // 评论类业务里 item.title 放的是「被回复的那条评论」，和 root_reply_content 基本同文，
    // 当成标题显示会让人误以为是视频标题。两者相同就清掉标题，改由 quote 单独展示。
    QString title = subject.value(QStringLiteral("title")).toString();
    const QString quote = subject.value(QStringLiteral("root_reply_content")).toString();
    if (!title.isEmpty() && !quote.isEmpty()
        && title.left(18) == quote.left(18)) {
        title.clear();
    }

    int count = item.value(QStringLiteral("counts")).toInt();
    if (count <= 0)
        count = int(users.size());

    QVariantMap card;
    card.insert(QStringLiteral("id"), qint64(item.value(QStringLiteral("id")).toDouble()));
    card.insert(QStringLiteral("kind"), kind);
    card.insert(QStringLiteral("user"), who.value(QStringLiteral("nickname")).toString());
    card.insert(QStringLiteral("userMid"), qint64(who.value(QStringLiteral("mid")).toDouble()));
    card.insert(QStringLiteral("avatar"), normalizeUrl(who.value(QStringLiteral("avatar")).toString()));
    card.insert(QStringLiteral("text"), stripTags(text));
    card.insert(QStringLiteral("title"), title);
    card.insert(QStringLiteral("quote"), stripTags(quote));
    card.insert(QStringLiteral("cover"), normalizeUrl(cover));
    card.insert(QStringLiteral("uri"), uri);
    card.insert(QStringLiteral("bvid"), bvidFromUri(uri));
    card.insert(QStringLiteral("time"), formatTimeAgo(ctime));
    card.insert(QStringLiteral("count"), count);
    return card;
}

void BiliClient::setMessageKind(const QString &kind)
{
    if (m_messageKind == kind)
        return;
    m_messageKind = kind;
    emit messageKindChanged();
}

void BiliClient::setMessageLoading(bool on)
{
    if (m_messageLoading == on)
        return;
    m_messageLoading = on;
    emit messageLoadingChanged();
}

void BiliClient::setMessageError(const QString &message)
{
    if (m_messageError == message)
        return;
    m_messageError = message;
    emit messageErrorChanged();
}

void BiliClient::loadMessages(const QString &kind)
{
    const QString k = (kind == QLatin1String("at") || kind == QLatin1String("like"))
                          ? kind
                          : QStringLiteral("reply");
    setMessageKind(k);

    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty()) {
        ++m_messageSeq; // 未登录也要作废在途消息请求，避免旧账号数据回填
        m_messages.clear();
        m_messageHasMore = false;
        emit messageHasMoreChanged();
        setMessageError(QStringLiteral("请先登录，再查看消息"));
        setMessageLoading(false);
        return;
    }

    // 换分类时旧请求可能还在路上：用序号把它废掉，否则会串到新分类的列表里
    ++m_messageSeq;
    m_messages.clear();
    m_messageCursorId = 0;
    m_messageCursorTime = 0;
    m_messageHasMore = true;
    emit messageHasMoreChanged();
    setMessageError(QString());
    requestMessages(k, 0, 0);
}

void BiliClient::loadMoreMessages()
{
    if (m_messageLoading || !m_messageHasMore || m_messageCursorId <= 0)
        return;
    requestMessages(m_messageKind, m_messageCursorId, m_messageCursorTime);
}

void BiliClient::requestMessages(const QString &kind, qint64 cursorId, qint64 cursorTime)
{
    setMessageLoading(true);

    const char *path = kMsgReplyPath;
    if (kind == QLatin1String("at"))
        path = kMsgAtPath;
    else if (kind == QLatin1String("like"))
        path = kMsgLikePath;

    const int seq = m_messageSeq;
    ensureWbi([this, kind, cursorId, cursorTime, path, seq] {
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("mobi_app"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("build"), QStringLiteral("0"));
        params.addQueryItem(QStringLiteral("web_location"), QStringLiteral("333.1365"));
        if (cursorId > 0) {
            params.addQueryItem(QStringLiteral("id"), QString::number(cursorId));
            if (cursorTime > 0)
                params.addQueryItem(QStringLiteral("time"), QString::number(cursorTime));
        }
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, QLatin1String(path),
                                     WbiSigner::sign(params, m_mixinKey));

        getJson(
            url,
            [this, kind, seq, path, cursorId](const QJsonObject &doc) {
                if (seq != m_messageSeq)
                    return; // 已经切到别的分类，丢弃这批结果

                const int code = doc.value(QStringLiteral("code")).toInt(-1);
                if (code == -101) {
                    m_messages.clear();
                    setMessageLoading(false);
                    setMessageError(QStringLiteral("登录已失效，请重新登录"));
                    return;
                }
                if (code != 0) {
                    setMessageLoading(false);
                    setMessageError(QStringLiteral("消息加载失败：%1")
                                        .arg(doc.value(QStringLiteral("message"))
                                                 .toString(QStringLiteral("接口返回异常"))));
                    return;
                }

                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                const QJsonArray items = data.value(QStringLiteral("items")).toArray();
                const QJsonObject cursor = data.value(QStringLiteral("cursor")).toObject();

                QVariantList cards;
                cards.reserve(items.size());
                for (const QJsonValue &value : items)
                    cards.append(messageCard(value.toObject(), kind));

                if (cursorId <= 0)
                    m_messages.setItems(cards);
                else
                    m_messages.appendItems(cards);

                m_messageCursorId = qint64(cursor.value(QStringLiteral("id")).toDouble());
                m_messageCursorTime = qint64(cursor.value(QStringLiteral("time")).toDouble());
                const bool isEnd = cursor.value(QStringLiteral("is_end")).toBool();
                const bool hasMore = !isEnd && !cards.isEmpty() && m_messageCursorId > 0;
                if (m_messageHasMore != hasMore) {
                    m_messageHasMore = hasMore;
                    emit messageHasMoreChanged();
                }
                setMessageLoading(false);
                setMessageError(QString());
                qInfo("[msg] %s 就绪：%d 条，hasMore=%d",
                      path, int(cards.size()), hasMore ? 1 : 0);

                // 结构漂移的兜底提示：卡片全空说明字段名又换了，把首条字段名记下来
                const bool blank = !cards.isEmpty()
                                   && cards.first().toMap().value(QStringLiteral("user")).toString().isEmpty()
                                   && cards.first().toMap().value(QStringLiteral("text")).toString().isEmpty();
                if (blank && !items.isEmpty()) {
                    qWarning("[msg] 首条解析为空，字段：%s",
                             items.first().toObject().keys().join(QLatin1Char(',')).toUtf8().constData());
                }
            },
            [this, seq](const QString &message) {
                if (seq != m_messageSeq)
                    return;
                setMessageLoading(false);
                setMessageError(QStringLiteral("消息加载失败：%1").arg(message));
            });
    });
}

void BiliClient::refreshUnread()
{
    const int seq = ++m_unreadSeq;
    if (cookieValue(QStringLiteral("SESSDATA")).isEmpty()) {
        if (m_unreadReply || m_unreadAt || m_unreadLike) {
            m_unreadReply = m_unreadAt = m_unreadLike = 0;
            emit unreadChanged();
        }
        return;
    }

    ensureWbi([this, seq] {
        if (seq != m_unreadSeq)
            return;
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("mobi_app"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("platform"), QStringLiteral("web"));
        params.addQueryItem(QStringLiteral("build"), QStringLiteral("0"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kMsgUnreadPath,
                                     WbiSigner::sign(params, m_mixinKey));
        getJson(
            url,
            [this, seq](const QJsonObject &doc) {
                if (seq != m_unreadSeq
                    || cookieValue(QStringLiteral("SESSDATA")).isEmpty())
                    return;
                const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
                // 网页版把三个计数放在 data.unread 里，也有版本直接平铺在 data 下
                const QJsonObject unread = data.value(QStringLiteral("unread")).toObject();
                auto pick = [&data, &unread](const char *key) {
                    if (unread.contains(QLatin1String(key)))
                        return unread.value(QLatin1String(key)).toInt();
                    return data.value(QLatin1String(key)).toInt();
                };
                const int reply = pick("reply");
                const int at = pick("at");
                const int like = pick("like");
                // 首次把原始结构记下来（字段名以后再变，能一眼看出来）
                static bool loggedRaw = false;
                if (!loggedRaw) {
                    loggedRaw = true;
                    qInfo("[msg] unread 原始：%s",
                          QJsonDocument(doc).toJson(QJsonDocument::Compact).left(240).constData());
                }
                // 只在上报的计数变化时更新：启动 + 切页都会拉一次，没必要刷屏
                if (reply == m_unreadReply && at == m_unreadAt && like == m_unreadLike)
                    return;
                m_unreadReply = reply;
                m_unreadAt = at;
                m_unreadLike = like;
                emit unreadChanged();
                qInfo("[msg] 未读：回复=%d @=%d 赞=%d（原始 %s）", reply, at, like,
                      QJsonDocument(data).toJson(QJsonDocument::Compact).left(160).constData());
            },
            [](const QString &) {});
    });
}

void BiliClient::refreshHome()
{
    if (m_homeLoading)
        return;
    m_homeLoading = true;
    emit homeLoadingChanged();
    m_retriedRisk = false;
    m_homeFreshIdx = 1;
    m_homeHasMore = true;
    emit homeHasMoreChanged();
    qInfo("[home] 开始拉取推荐流");

    // 必须先有 buvid，再签名请求：新装设备（尤其手机）第一批请求没有 buvid3 时，
    // 推荐流会直接返回 -352 空列表，界面表现为「一直转圈 / 没有内容」。
    ensureBuvid([this] {
        ensureWbi([this] { requestRecommend(0); });
    });
}

void BiliClient::loadMoreHome()
{
    if (m_homeLoading || !m_homeHasMore || m_recommend.count() == 0)
        return;
    m_homeLoading = true;
    emit homeLoadingChanged();
    ++m_homeFreshIdx;
    qInfo("[home] 加载更多推荐 fresh_idx=%d", m_homeFreshIdx);
    ensureWbi([this] { requestRecommend(0, true); });
}

void BiliClient::requestRecommend(int attempt, bool append)
{
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("ps"), QStringLiteral("30"));
    params.addQueryItem(QStringLiteral("fresh_type"), QStringLiteral("4"));
    params.addQueryItem(QStringLiteral("feed_version"), QStringLiteral("V8"));
    // 推荐流靠 fresh_idx 翻页：刷新从 1 开始，每次下拉 +1。
    params.addQueryItem(QStringLiteral("fresh_idx"), QString::number(m_homeFreshIdx));
    params.addQueryItem(QStringLiteral("fresh_idx_1h"), QString::number(m_homeFreshIdx));
    params.addQueryItem(QStringLiteral("homepage_ver"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("brush"), QStringLiteral("0"));
    params.addQueryItem(QStringLiteral("web_location"), QStringLiteral("1430650"));
    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome, kRcmdPath, WbiSigner::sign(params, m_mixinKey));

    getJson(
        url,
        [this, append](const QJsonObject &doc) {
            const QJsonArray items = doc.value(QStringLiteral("data"))
                                         .toObject()
                                         .value(QStringLiteral("item"))
                                         .toArray();
            QVariantList videos;
            videos.reserve(items.size());

            // 翻页时掐掉已经出现过的 bvid，否则推荐流会重复塞同一批视频
            QSet<QString> seen;
            if (append) {
                for (int i = 0; i < m_recommend.count(); ++i)
                    seen.insert(m_recommend.get(i).value(QStringLiteral("bvid")).toString());
            }
            for (const QJsonValue &value : items) {
                const QJsonObject obj = value.toObject();
                if (obj.value(QStringLiteral("goto")).toString() != QLatin1String("av"))
                    continue;
                QVariantMap card = videoCardFromRcmd(obj);
                const QString bvid = card.value(QStringLiteral("bvid")).toString();
                if (bvid.isEmpty() || (append && seen.contains(bvid)))
                    continue;
                seen.insert(bvid);
                videos.append(card);
            }

            if (append) {
                // 一页全是重复 / 空页就当作推荐流到底了，避免无限请求
                m_homeHasMore = !videos.isEmpty();
                emit homeHasMoreChanged();
                if (!videos.isEmpty())
                    m_recommend.appendItems(videos);
                qInfo("[home] 追加推荐 %d 条，累计 %d 条，hasMore=%d",
                      int(videos.size()), m_recommend.count(), int(m_homeHasMore));
                finishHome();
                return;
            }

            if (videos.isEmpty()) {
                loadFallbackHome(QStringLiteral("推荐流返回空列表"));
                return;
            }
            m_recommend.setItems(videos);

            // 首页轮播用推荐流的前几条（榜单接口对游客有风控，这里不依赖它）
            QVariantList banners;
            for (int i = 0; i < videos.size() && i < 6; ++i)
                banners.append(videos.at(i));
            m_banners = banners;
            emit bannersChanged();

            qInfo("[home] 推荐流就绪：%d 条", int(videos.size()));
            finishHome();
        },
        [this, attempt, append](const QString &message) {
            if (attempt == 0 && !m_retriedRisk) {
                // 典型是 buvid 过期 / 新设备风控：重取 buvid + 重新签名再试一次
                m_retriedRisk = true;
                qWarning("[home] 推荐流失败（%s），重新获取 buvid 后重试", qUtf8Printable(message));
                m_mixinKey.clear();
                refreshBuvid([this, append](bool) {
                    ensureWbi([this, append] { requestRecommend(1, append); });
                });
                return;
            }
            if (append) {
                // 加载更多失败不该把已有列表清空，只停掉后续翻页
                m_homeHasMore = false;
                emit homeHasMoreChanged();
                qWarning("[home] 加载更多失败：%s", qUtf8Printable(message));
                finishHome();
                return;
            }
            loadFallbackHome(message);
        });
}

// 推荐流彻底失败时的兜底：用「热门」列表把首页填满。
// 热门接口对游客友好得多，实测新装设备也能拿到内容，总比空首页强。
void BiliClient::loadFallbackHome(const QString &reason)
{
    qWarning("[home] 改用热门兜底：%s", qUtf8Printable(reason));
    const QString url = QStringLiteral("%1%2?ps=20&pn=1").arg(kApiHome, kPopularPath);
    getJson(
        url,
        [this](const QJsonObject &doc) {
            const QJsonArray list = doc.value(QStringLiteral("data"))
                                        .toObject()
                                        .value(QStringLiteral("list"))
                                        .toArray();
            QVariantList videos;
            videos.reserve(list.size());
            for (const QJsonValue &value : list)
                videos.append(videoCardFromArchive(value.toObject()));
            if (!videos.isEmpty()) {
                m_recommend.setItems(videos);
                QVariantList banners;
                for (int i = 0; i < videos.size() && i < 6; ++i)
                    banners.append(videos.at(i));
                m_banners = banners;
                emit bannersChanged();
                qInfo("[home] 热门兜底成功：%d 条", int(videos.size()));
            }
            finishHome();
        },
        [this](const QString &message) {
            setError(QStringLiteral("首页加载失败：%1").arg(message));
            finishHome();
        });
}

void BiliClient::finishHome()
{
    if (!m_homeLoading)
        return;
    m_homeLoading = false;
    emit homeLoadingChanged();
}


void BiliClient::loadRanking(const QString &rid)
{
    const int seq = ++m_rankSeq;
    setRankingLoading(true);

    if (rid.isEmpty() || rid == QLatin1String("0")) {
        // 全站：热门列表（游客可用，可分页）
        const QString url = QStringLiteral("%1%2?ps=20&pn=1").arg(kApiHome, kPopularPath);
        getJson(url, [this, seq](const QJsonObject &doc) {
            if (seq != m_rankSeq)
                return;
            const QJsonArray list = doc.value(QStringLiteral("data"))
                                        .toObject()
                                        .value(QStringLiteral("list"))
                                        .toArray();
            QVariantList videos;
            videos.reserve(list.size());
            for (const QJsonValue &value : list)
                videos.append(videoCardFromArchive(value.toObject()));
            m_ranking.setItems(videos);
            setRankingLoading(false);
        }, [this, seq](const QString &message) {
            if (seq != m_rankSeq)
                return;
            setRankingLoading(false);
            setError(message);
        });
        return;
    }

    // 分区：分区排行榜（TOP10）
    const QString url = QStringLiteral("%1/x/web-interface/ranking/region?rid=%2&day=3")
                            .arg(kApiHome, rid);
    getJson(url, [this, seq](const QJsonObject &doc) {
        if (seq != m_rankSeq)
            return;
        const QJsonArray list = doc.value(QStringLiteral("data")).toArray();
        QVariantList videos;
        videos.reserve(list.size());
        for (const QJsonValue &value : list) {
            const QJsonObject obj = value.toObject();
            QVariantMap card;
            card.insert(QStringLiteral("bvid"), obj.value(QStringLiteral("bvid")).toString());
            card.insert(QStringLiteral("cid"), qint64(0));
            card.insert(QStringLiteral("title"), obj.value(QStringLiteral("title")).toString());
            card.insert(QStringLiteral("cover"),
                        normalizeUrl(obj.value(QStringLiteral("pic")).toString()));
            card.insert(QStringLiteral("up"), obj.value(QStringLiteral("author")).toString());
            card.insert(QStringLiteral("play"),
                        formatCount(obj.value(QStringLiteral("play")).toVariant().toLongLong()));
            card.insert(QStringLiteral("danmaku"),
                        formatCount(obj.value(QStringLiteral("video_review")).toVariant().toLongLong()));
            card.insert(QStringLiteral("duration"),
                        obj.value(QStringLiteral("duration")).toString());
            videos.append(card);
        }
        m_ranking.setItems(videos);
        setRankingLoading(false);
    }, [this, seq](const QString &message) {
        if (seq != m_rankSeq)
            return;
        setRankingLoading(false);
        setError(message);
    });
}

void BiliClient::loadPopular(int page)
{
    if (page <= 0)
        return;
    const int seq = ++m_popularSeq;
    const QString url = QStringLiteral("%1%2?ps=20&pn=%3").arg(kApiHome, kPopularPath).arg(page);
    getJson(url, [this, page, seq](const QJsonObject &doc) {
        if (seq != m_popularSeq)
            return; // 只保留最新一页请求，防止旧响应覆盖/重复追加
        const QJsonArray list = doc.value(QStringLiteral("data"))
                                    .toObject()
                                    .value(QStringLiteral("list"))
                                    .toArray();
        QVariantList videos;
        videos.reserve(list.size());
        for (const QJsonValue &value : list)
            videos.append(videoCardFromArchive(value.toObject()));
        if (page <= 1)
            m_popular.setItems(videos);
        else
            m_popular.appendItems(videos);
    });
}

void BiliClient::search(const QString &keyword, int page)
{
    if (keyword.trimmed().isEmpty())
        return;

    const int seq = ++m_searchSeq;
    m_searchLoading = true;
    emit searchLoadingChanged();
    if (page <= 1) {
        m_searchResults.clear();
        m_searchPage = 0;
        emit searchPageChanged();
    }

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("search_type"), QStringLiteral("video"));
    params.addQueryItem(QStringLiteral("keyword"), keyword);
    params.addQueryItem(QStringLiteral("page"), QString::number(page));
    params.addQueryItem(QStringLiteral("page_size"), QStringLiteral("20"));
    params.addQueryItem(QStringLiteral("order"), QStringLiteral("totalrank"));

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome, kSearchPath, params.toString(QUrl::FullyEncoded));

    getJson(
        url,
        [this, page, seq](const QJsonObject &doc) {
            if (seq != m_searchSeq)
                return; // 已有更新的搜索请求，丢弃旧响应
            m_searchLoading = false;
            emit searchLoadingChanged();

            const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
            const QJsonArray results = data.value(QStringLiteral("result")).toArray();
            QVariantList videos;
            videos.reserve(results.size());
            for (const QJsonValue &value : results) {
                const QJsonObject obj = value.toObject();
                if (obj.value(QStringLiteral("type")).toString() != QLatin1String("video"))
                    continue;
                videos.append(videoCardFromSearch(obj));
            }

            if (page <= 1)
                m_searchResults.setItems(videos);
            else
                m_searchResults.appendItems(videos);

            m_searchPage = page;
            m_searchTotal = data.value(QStringLiteral("numResults")).toInt();
            const int numPages = data.value(QStringLiteral("numPages")).toInt();
            m_searchHasMore = !videos.isEmpty() && numPages > 0 && m_searchPage < numPages;
            emit searchPageChanged();
            emit searchHasMoreChanged();
            emit searchFinished(page);
        },
        [this, page, seq](const QString &message) {
            if (seq != m_searchSeq)
                return;
            m_searchLoading = false;
            emit searchLoadingChanged();
            emit searchFinished(page);
            setError(QStringLiteral("搜索失败：%1").arg(message));
        });
}

void BiliClient::suggest(const QString &keyword)
{
    const QString term = keyword.trimmed();
    const int seq = ++m_suggestSeq;

    if (term.isEmpty()) {
        m_searchSuggestions.clear();
        return;
    }

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("term"), term);
    params.addQueryItem(QStringLiteral("main_ver"), QStringLiteral("v1"));
    params.addQueryItem(QStringLiteral("func"), QStringLiteral("suggest"));
    params.addQueryItem(QStringLiteral("suggest_type"), QStringLiteral("accurate"));
    params.addQueryItem(QStringLiteral("sub_type"), QStringLiteral("tag"));
    params.addQueryItem(QStringLiteral("tag_num"), QStringLiteral("10"));
    // 不要求服务端返回 <em> 高亮；即便返回也在本地 stripTags
    params.addQueryItem(QStringLiteral("highlight"), QString());

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kSuggestHome, kSuggestPath, params.toString(QUrl::FullyEncoded));

    getJson(
        url,
        [this, seq](const QJsonObject &doc) {
            if (seq != m_suggestSeq)
                return; // 输入已变化，丢弃过期联想

            const QJsonArray tags = doc.value(QStringLiteral("result")).toObject()
                                        .value(QStringLiteral("tag")).toArray();
            QVariantList items;
            QSet<QString> seen;
            items.reserve(tags.size());
            for (const QJsonValue &value : tags) {
                const QJsonObject obj = value.toObject();

                QString kw = obj.value(QStringLiteral("value")).toString().trimmed();
                if (kw.isEmpty())
                    kw = obj.value(QStringLiteral("term")).toString().trimmed();

                // name 带 <em class="suggest_high_light"> 高亮标记，展示前去掉
                QString text = stripTags(obj.value(QStringLiteral("name")).toString()).trimmed();
                if (kw.isEmpty())
                    kw = text;
                if (text.isEmpty())
                    text = kw;
                if (kw.isEmpty() || seen.contains(kw))
                    continue;
                seen.insert(kw);

                QVariantMap item;
                item.insert(QStringLiteral("text"), text);       // 展示文案（纯文本）
                item.insert(QStringLiteral("keyword"), kw);      // 点击后用来搜索的词
                item.insert(QStringLiteral("value"), kw);
                item.insert(QStringLiteral("term"), obj.value(QStringLiteral("term")).toString());
                item.insert(QStringLiteral("name"), obj.value(QStringLiteral("name")).toString());
                item.insert(QStringLiteral("type"), obj.value(QStringLiteral("type")).toString());
                item.insert(QStringLiteral("spid"), obj.value(QStringLiteral("spid")).toInt());
                item.insert(QStringLiteral("ref"), obj.value(QStringLiteral("ref")).toInt());
                items.append(item);
                if (items.size() >= 10)
                    break;
            }
            m_searchSuggestions.setItems(items);
        },
        [this, seq](const QString &) {
            if (seq != m_suggestSeq)
                return;
            // 联想失败静默：不打扰输入，也不弹全局错误
            m_searchSuggestions.clear();
        });
}

void BiliClient::clearSuggestions()
{
    ++m_suggestSeq; // 丢弃在途的联想响应
    m_searchSuggestions.clear();
}

void BiliClient::loadVideo(const QString &bvid)
{
    if (bvid.isEmpty())
        return;

    const int seq = ++m_videoSeq;
    m_videoLoading = true;
    emit videoLoadingChanged();

    const QString url = QStringLiteral("%1%2?bvid=%3").arg(kApiHome, kViewPath, bvid);
    getJson(url, [this, bvid, seq](const QJsonObject &doc) {
        if (seq != m_videoSeq)
            return; // 已打开别的视频，丢弃旧响应
        m_videoLoading = false;
        emit videoLoadingChanged();

        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        if (data.isEmpty())
            return;

        const QJsonObject owner = data.value(QStringLiteral("owner")).toObject();
        const QJsonObject stat = data.value(QStringLiteral("stat")).toObject();
        const QJsonArray pagesJson = data.value(QStringLiteral("pages")).toArray();

        QVariantList pages;
        for (const QJsonValue &value : pagesJson) {
            const QJsonObject pageObj = value.toObject();
            QVariantMap page;
            page.insert(QStringLiteral("cid"), qint64(pageObj.value(QStringLiteral("cid")).toDouble()));
            page.insert(QStringLiteral("index"), pageObj.value(QStringLiteral("page")).toInt());
            page.insert(QStringLiteral("part"), pageObj.value(QStringLiteral("part")).toString());
            page.insert(QStringLiteral("duration"),
                        formatDuration(pageObj.value(QStringLiteral("duration")).toInt()));
            pages.append(page);
        }

        // UGC 合集（ugc_season）：view 接口直接随详情返回，无需额外请求。
        // 一个合集里是多个独立 bvid 的剧集，跟「分P」是完全不同的两层；
        // 这里把 sections[].episodes[] 摊平成一份剧集列表交给视频页做「缓存合集」。
        const QJsonObject seasonObj = data.value(QStringLiteral("ugc_season")).toObject();
        QVariantMap season;
        QVariantList seasonEpisodes;
        if (!seasonObj.isEmpty()) {
            const QJsonArray sections = seasonObj.value(QStringLiteral("sections")).toArray();
            for (const QJsonValue &sectionVal : sections) {
                const QJsonArray episodes = sectionVal.toObject()
                                                    .value(QStringLiteral("episodes")).toArray();
                for (const QJsonValue &epVal : episodes) {
                    const QJsonObject ep = epVal.toObject();
                    const QJsonObject arc = ep.value(QStringLiteral("arc")).toObject();
                    const QJsonObject epPage = ep.value(QStringLiteral("page")).toObject();
                    const QString epBvid = ep.value(QStringLiteral("bvid")).toString();
                    if (epBvid.isEmpty())
                        continue;
                    QVariantMap item;
                    item.insert(QStringLiteral("bvid"), epBvid);
                    item.insert(QStringLiteral("aid"),
                                qint64(ep.value(QStringLiteral("aid")).toDouble()));
                    item.insert(QStringLiteral("cid"),
                                qint64(ep.value(QStringLiteral("cid")).toDouble()));
                    // 标题：优先 episode.title，缺则退回 arc.title / page.part
                    QString epTitle = ep.value(QStringLiteral("title")).toString();
                    if (epTitle.isEmpty())
                        epTitle = arc.value(QStringLiteral("title")).toString();
                    if (epTitle.isEmpty())
                        epTitle = epPage.value(QStringLiteral("part")).toString();
                    item.insert(QStringLiteral("title"), epTitle);
                    // 封面：arc.pic（合集剧集的封面在这里），没有则用合集封面兜底
                    QString epCover = arc.value(QStringLiteral("pic")).toString();
                    if (epCover.isEmpty())
                        epCover = seasonObj.value(QStringLiteral("cover")).toString();
                    item.insert(QStringLiteral("cover"), normalizeUrl(epCover));
                    const QJsonObject author = arc.value(QStringLiteral("author")).toObject();
                    item.insert(QStringLiteral("up"), author.value(QStringLiteral("name")).toString());
                    item.insert(QStringLiteral("part"), epPage.value(QStringLiteral("part")).toString());
                    item.insert(QStringLiteral("duration"),
                                formatDuration(epPage.value(QStringLiteral("duration")).toInt()));
                    seasonEpisodes.append(item);
                }
            }
            season.insert(QStringLiteral("id"),
                          qint64(seasonObj.value(QStringLiteral("id")).toDouble()));
            season.insert(QStringLiteral("title"),
                          seasonObj.value(QStringLiteral("title")).toString());
            season.insert(QStringLiteral("cover"),
                          normalizeUrl(seasonObj.value(QStringLiteral("cover")).toString()));
            season.insert(QStringLiteral("epCount"),
                          seasonObj.value(QStringLiteral("ep_count")).toInt());
            season.insert(QStringLiteral("episodes"), seasonEpisodes);
        }

        QVariantMap info;
        info.insert(QStringLiteral("bvid"), data.value(QStringLiteral("bvid")).toString());
        info.insert(QStringLiteral("aid"), qint64(data.value(QStringLiteral("aid")).toDouble()));
        info.insert(QStringLiteral("cid"), qint64(data.value(QStringLiteral("cid")).toDouble()));
        info.insert(QStringLiteral("title"), data.value(QStringLiteral("title")).toString());
        info.insert(QStringLiteral("desc"), data.value(QStringLiteral("desc")).toString());
        info.insert(QStringLiteral("cover"), normalizeUrl(data.value(QStringLiteral("pic")).toString()));
        info.insert(QStringLiteral("pubdate"), formatDate(data.value(QStringLiteral("pubdate")).toInt()));
        info.insert(QStringLiteral("duration"),
                    formatDuration(data.value(QStringLiteral("duration")).toInt()));
        info.insert(QStringLiteral("tname"), data.value(QStringLiteral("tname")).toString());
        info.insert(QStringLiteral("ownerName"), owner.value(QStringLiteral("name")).toString());
        info.insert(QStringLiteral("ownerMid"), qint64(owner.value(QStringLiteral("mid")).toDouble()));
        info.insert(QStringLiteral("ownerFace"), normalizeUrl(owner.value(QStringLiteral("face")).toString()));
        info.insert(QStringLiteral("view"), formatCount(stat.value(QStringLiteral("view")).toVariant().toLongLong()));
        info.insert(QStringLiteral("danmaku"),
                    formatCount(stat.value(QStringLiteral("danmaku")).toVariant().toLongLong()));
        info.insert(QStringLiteral("reply"),
                    formatCount(stat.value(QStringLiteral("reply")).toVariant().toLongLong()));
        info.insert(QStringLiteral("like"),
                    formatCount(stat.value(QStringLiteral("like")).toVariant().toLongLong()));
        info.insert(QStringLiteral("coin"),
                    formatCount(stat.value(QStringLiteral("coin")).toVariant().toLongLong()));
        info.insert(QStringLiteral("favorite"),
                    formatCount(stat.value(QStringLiteral("favorite")).toVariant().toLongLong()));
        info.insert(QStringLiteral("share"),
                    formatCount(stat.value(QStringLiteral("share")).toVariant().toLongLong()));
        info.insert(QStringLiteral("pages"), pages);
        // 没有 ugc_season 的普通视频给空 map，QML 用 Object.keys().length 判定
        info.insert(QStringLiteral("season"), season);
        emit videoReady(info);

        const QString relatedUrl = QStringLiteral("%1%2?bvid=%3").arg(kApiHome, kRelatedPath, bvid);
        getJson(relatedUrl, [this, seq](const QJsonObject &doc2) {
            if (seq != m_videoSeq)
                return;
            const QJsonArray list = doc2.value(QStringLiteral("data")).toArray();
            QVariantList videos;
            for (const QJsonValue &value : list)
                videos.append(videoCardFromArchive(value.toObject()));
            m_related.setItems(videos);
        });
    }, [this, seq](const QString &message) {
        if (seq != m_videoSeq)
            return;
        // 详情拿不到必须把 loading 收掉，否则视频页会永远停在「加载中…」
        m_videoLoading = false;
        emit videoLoadingChanged();
        setError(QStringLiteral("视频信息加载失败：%1").arg(message));
    });
}

void BiliClient::resolveCastUrl(const QString &bvid, qint64 cid)
{
    // DLNA 的 SetAVTransportURI 只收一个 URI：DASH 的音画分离轨没法在电视上同步。
    // 所以这里强制 fnval=1 拿音视频一体的 MP4（单文件最高 720P）。
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("bvid"), bvid);
    params.addQueryItem(QStringLiteral("cid"), QString::number(cid));
    params.addQueryItem(QStringLiteral("qn"), QStringLiteral("64"));
    params.addQueryItem(QStringLiteral("fnval"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
    params.addQueryItem(QStringLiteral("fourk"), QStringLiteral("0"));
    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome)
                            .arg(kPlayUrlPath, params.toString(QUrl::FullyEncoded));

    getJson(url,
            [this](const QJsonObject &doc) {
                const QJsonArray durl = doc.value(QStringLiteral("data"))
                                            .toObject()
                                            .value(QStringLiteral("durl"))
                                            .toArray();
                if (durl.isEmpty()) {
                    emit errorOccurred(QStringLiteral("投屏失败：当前视频没有可投的单文件流"));
                    return;
                }
                const QString raw = durl.first().toObject()
                                        .value(QStringLiteral("url"))
                                        .toString();
                // B 站 CDN 验 Referer，电视直连会被拒；必须走 MediaProxy 的局域网地址
                const QString lan = m_proxy ? m_proxy->lanUrl(raw) : raw;
                if (lan.isEmpty()) {
                    emit errorOccurred(
                        QStringLiteral("投屏失败：拿不到局域网地址，请检查设备是否在同一 Wi-Fi"));
                    return;
                }
                emit castUrlResolved(lan);
            },
            [this](const QString &message) {
                emit errorOccurred(QStringLiteral("投屏取流失败：%1").arg(message));
            });
}

void BiliClient::resolvePlay(const QString &bvid, qint64 cid, int qn)
{
    if (bvid.isEmpty() || cid <= 0) {
        m_playLoading = false;
        emit playLoadingChanged();
        setError(QStringLiteral("取流失败：视频信息不完整"));
        return;
    }
    const qint64 seq = ++m_playSeq;
    m_playLoading = true;
    emit playLoadingChanged();

    const int requestQn = qn > 0 ? qn : 64;
    // 720P 及以下直接要单文件 mp4（音视频一体，链路最简单）；
    // 1080P 及以上必须走 DASH —— 服务端对单文件流硬性只给到 720P，
    // 实测 fnval=1 的 accept_quality 恒为 [64,16]，无论是否登录。
    const bool wantDash = requestQn > 64;

    const auto fail = [this, seq](const QString &message) {
        if (seq != m_playSeq)
            return;
        m_playLoading = false;
        emit playLoadingChanged();
        emit playFailed(message);
        setError(QStringLiteral("取流失败：%1").arg(message));
    };

    // 解析 playurl 的 data 并发出 playResolved。
    // DASH 模式：url = 视频轨（无音轨）、audioUrl = 音频轨，QML 双播放器同步；
    // 单文件模式：audioUrl 为空，音轨在 mp4 容器里。
    const auto parseAndEmit = [this, bvid, cid, requestQn, seq]
            (const QJsonObject &data, bool allowFallback) {
        Q_UNUSED(allowFallback)
        if (seq != m_playSeq)
            return;
        // 画质名：统一走静态纯标签表（qualityLabel），不用 API 的 new_description
        // ——它会随运营口径变化（「720P 高清 / 720P 准高清」），修饰词没有信息量

        QVariantList options;
        QString videoUrl;
        QString audioUrl;
        QStringList videoBackups;
        QStringList audioBackups;
        int actualQn = 0;
        qint64 size = 0;
        const qint64 length = data.value(QStringLiteral("timelength")).toVariant().toLongLong();

        const QJsonObject dash = data.value(QStringLiteral("dash")).toObject();
        const QJsonArray videos = dash.value(QStringLiteral("video")).toArray();
        const QJsonArray audios = dash.value(QStringLiteral("audio")).toArray();

        if (!videos.isEmpty()) {
            // 画质选项按视频里实际存在的流生成，避免弹窗里出现一选就回退的幽灵档
            QList<int> ids;
            for (const QJsonValue &v : videos) {
                const int id = v.toObject().value(QStringLiteral("id")).toInt();
                if (id > 0 && !ids.contains(id))
                    ids.append(id);
            }
            std::sort(ids.begin(), ids.end(), std::greater<int>());
            for (int id : ids) {
                QVariantMap option;
                option.insert(QStringLiteral("qn"), id);
                option.insert(QStringLiteral("name"),
                              qualityLabel(id));
                options.append(option);
            }

            // 挑视频轨：档位最高 > H.264 > 码率最高。请求档不可用（未登录/非会员）
            // 时自然落到最高可用档，actualQn 会如实上报，UI 不会谎报画质。
            QJsonObject bestVideo;
            int bestId = -1;
            qint64 bestBw = -1;
            bool bestAvc = false;
            for (const QJsonValue &v : videos) {
                const QJsonObject o = v.toObject();
                const int id = o.value(QStringLiteral("id")).toInt();
                const qint64 bw = o.value(QStringLiteral("bandwidth"))
                                      .toVariant().toLongLong();
                const bool avc = isAvcCodec(o.value(QStringLiteral("codecs")).toString());
                const bool better = id > bestId
                    || (id == bestId && avc && !bestAvc)
                    || (id == bestId && avc == bestAvc && bw > bestBw);
                if (better) {
                    bestVideo = o;
                    bestId = id;
                    bestBw = bw;
                    bestAvc = avc;
                }
            }

            // 音频轨取码率最高的一条（一般 30280 > 30232 > 30216）
            QJsonObject bestAudio;
            qint64 bestAudioBw = -1;
            for (const QJsonValue &v : audios) {
                const QJsonObject o = v.toObject();
                const qint64 bw = o.value(QStringLiteral("bandwidth"))
                                      .toVariant().toLongLong();
                if (bw > bestAudioBw) {
                    bestAudio = o;
                    bestAudioBw = bw;
                }
            }

            if (!bestVideo.isEmpty()) {
                videoUrl = dashStreamUrl(bestVideo);
                videoBackups = dashBackupUrls(bestVideo);
                actualQn = bestId;
                if (!bestAudio.isEmpty()) {
                    audioUrl = dashStreamUrl(bestAudio);
                    audioBackups = dashBackupUrls(bestAudio);
                }
            }
        }

        // 单文件回退：DASH 拿不到（老视频/风控/接口降级）时 durl 里是音视频一体的 mp4
        if (videoUrl.isEmpty()) {
            const QJsonArray durl = data.value(QStringLiteral("durl")).toArray();
            if (!durl.isEmpty()) {
                const QJsonObject first = durl.first().toObject();
                videoUrl = first.value(QStringLiteral("url")).toString();
                videoBackups = dashBackupUrls(first);
                size = first.value(QStringLiteral("size")).toVariant().toLongLong();
                audioUrl.clear();
                actualQn = data.value(QStringLiteral("quality")).toInt(requestQn);

                const QJsonArray qualities =
                        data.value(QStringLiteral("accept_quality")).toArray();
                for (int i = 0; i < qualities.size(); ++i) {
                    QVariantMap option;
                    option.insert(QStringLiteral("qn"), qualities.at(i).toInt());
                    option.insert(QStringLiteral("name"),
                                  qualityLabel(qualities.at(i).toInt()));
                    options.append(option);
                }
                // 单文件流没有 720P 以上档位，把常见高画质补进弹窗；
                // 用户点了会再走 resolvePlay 自动切 DASH 链路
                const int extra[] = { 80, 116, 120 };
                for (int q : extra) {
                    bool exists = false;
                    for (const QVariant &o : options) {
                        if (o.toMap().value(QStringLiteral("qn")).toInt() == q) {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) {
                        QVariantMap option;
                        option.insert(QStringLiteral("qn"), q);
                        option.insert(QStringLiteral("name"),
                                      qualityLabel(q));
                        options.append(option);
                    }
                }
            }
        }

        if (videoUrl.isEmpty()) {
            m_playLoading = false;
            emit playLoadingChanged();
            emit playFailed(QStringLiteral("接口没有返回可播放的流"));
            setError(QStringLiteral("取流失败：接口没有返回可播放的流"));
            return;
        }

        if (!options.isEmpty()) {
            m_qualityOptions = options;
            emit qualityOptionsChanged();
        }

        QVariantMap result;
        result.insert(QStringLiteral("bvid"), bvid);
        result.insert(QStringLiteral("cid"), cid);
        result.insert(QStringLiteral("seq"), seq);
        result.insert(QStringLiteral("url"),
                      m_proxy ? m_proxy->localUrl(videoUrl, videoBackups) : videoUrl);
        result.insert(QStringLiteral("audioUrl"), audioUrl.isEmpty()
                          ? QString()
                          : (m_proxy ? m_proxy->localUrl(audioUrl, audioBackups) : audioUrl));
        result.insert(QStringLiteral("qn"), actualQn);
        result.insert(QStringLiteral("length"), length);
        result.insert(QStringLiteral("size"), size);
        result.insert(QStringLiteral("qualities"), options);
        qInfo("[play] %s 解析完成 qn=%d dash=%d size=%lld",
              qUtf8Printable(bvid), actualQn, audioUrl.isEmpty() ? 0 : 1,
              static_cast<long long>(size));
        // 成功路径也要清掉 loading，否则 playLoading 永久为 true（QML 一直转圈）
        m_playLoading = false;
        emit playLoadingChanged();
        emit playResolved(result);
    };

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("bvid"), bvid);
    params.addQueryItem(QStringLiteral("cid"), QString::number(cid));
    params.addQueryItem(QStringLiteral("qn"), QString::number(requestQn));
    params.addQueryItem(QStringLiteral("fnval"), wantDash ? QStringLiteral("16")
                                                          : QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
    params.addQueryItem(QStringLiteral("fourk"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("high_quality"), QStringLiteral("1"));

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome)
                            .arg(kPlayUrlPath, params.toString(QUrl::FullyEncoded));

    getJson(url, [this, bvid, cid, requestQn, seq, wantDash, parseAndEmit, fail](
                          const QJsonObject &doc) {
        if (seq != m_playSeq)
            return;
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        // 只有 fnval=16 却没有 dash（部分老视频只有单文件流）才换 fnval=1 再试一次。
        // 720P 及以下本来就用 fnval=1，dash 为空是正常的，不能重复请求。
        const bool dashMissing = data.value(QStringLiteral("dash")).toObject()
                                     .value(QStringLiteral("video")).toArray().isEmpty();
        if (wantDash && dashMissing) {
            QUrlQuery retry;
            retry.addQueryItem(QStringLiteral("bvid"), bvid);
            retry.addQueryItem(QStringLiteral("cid"), QString::number(cid));
            retry.addQueryItem(QStringLiteral("qn"), QString::number(requestQn));
            retry.addQueryItem(QStringLiteral("fnval"), QStringLiteral("1"));
            retry.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
            retry.addQueryItem(QStringLiteral("fourk"), QStringLiteral("1"));
            retry.addQueryItem(QStringLiteral("high_quality"), QStringLiteral("1"));
            const QString retryUrl = QStringLiteral("%1%2?%3")
                                         .arg(kApiHome)
                                         .arg(kPlayUrlPath,
                                              retry.toString(QUrl::FullyEncoded));
            getJson(retryUrl,
                    [this, seq, parseAndEmit](const QJsonObject &doc2) {
                        if (seq != m_playSeq)
                            return;
                        parseAndEmit(doc2.value(QStringLiteral("data")).toObject(),
                                     false);
                    },
                    [this, seq, data, parseAndEmit, fail](const QString &message) {
                        if (seq != m_playSeq)
                            return;
                        // 重试失败时不要丢掉第一次响应里可能已有的单文件流
                        if (!data.value(QStringLiteral("durl")).toArray().isEmpty()) {
                            parseAndEmit(data, false);
                            return;
                        }
                        fail(message);
                    });
            return;
        }
        parseAndEmit(data, true);
    }, fail);
}


void BiliClient::loadComments(qint64 aid, int page, int sort)
{
    if (aid <= 0)
        return;

    if (aid != m_commentsAid || sort != m_commentsSort || page <= 1)
        ++m_commentsGen;
    m_commentsAid = aid;
    m_commentsSort = sort;
    const int gen = m_commentsGen;

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("type"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("oid"), QString::number(aid));
    params.addQueryItem(QStringLiteral("pn"), QString::number(page));
    params.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
    params.addQueryItem(QStringLiteral("sort"), QString::number(sort));
    params.addQueryItem(QStringLiteral("nohot"), QStringLiteral("0"));

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome, kReplyPath, params.toString(QUrl::FullyEncoded));

    getJson(url, [this, aid, sort, page, gen](const QJsonObject &doc) {
        if (gen != m_commentsGen || aid != m_commentsAid || sort != m_commentsSort)
            return; // 已切到别的视频或排序，旧评论丢弃
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonArray replies = data.value(QStringLiteral("replies")).toArray();

        QVariantList items;
        items.reserve(replies.size());
        for (const QJsonValue &value : replies) {
            const QJsonObject obj = value.toObject();
            const QJsonObject member = obj.value(QStringLiteral("member")).toObject();
            const QJsonObject content = obj.value(QStringLiteral("content")).toObject();

            QVariantMap item;
            item.insert(QStringLiteral("uname"), member.value(QStringLiteral("uname")).toString());
            item.insert(QStringLiteral("avatar"), normalizeUrl(member.value(QStringLiteral("avatar")).toString()));
            item.insert(QStringLiteral("content"), content.value(QStringLiteral("message")).toString());
            item.insert(QStringLiteral("like"), formatCount(obj.value(QStringLiteral("like")).toVariant().toLongLong()));
            item.insert(QStringLiteral("rcount"), obj.value(QStringLiteral("rcount")).toInt());
            item.insert(QStringLiteral("ctime"),
                        QDateTime::fromSecsSinceEpoch(obj.value(QStringLiteral("ctime")).toInt())
                            .toString(QStringLiteral("MM-dd HH:mm")));
            items.append(item);
        }

        if (page <= 1)
            m_comments.setItems(items);
        else
            m_comments.appendItems(items);
    }, [this, gen](const QString &message) {
        if (gen == m_commentsGen)
            setError(QStringLiteral("评论加载失败：%1").arg(message));
    });
}

void BiliClient::loadDanmaku(qint64 cid)
{
    const int seq = ++m_danmakuSeq;
    if (m_danmakuCancel)
        m_danmakuCancel->store(true); // 取消上一 P 还在解压/解析的任务
    if (cid <= 0) {
        emit danmakuReady(cid, QVariantList());
        return;
    }

    const QString url = QStringLiteral("%1%2?oid=%3").arg(kApiHome).arg(kDanmakuPath).arg(cid);
    QPointer<BiliClient> guard(this);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    m_danmakuCancel = cancelled;
    getBinary(url,
        [guard, cid, seq, cancelled](const QByteArray &data) {
            // 解压与 XML 解析放到线程池：几十万个弹幕在 GUI 线程解析会卡死滑动与播放进度条
            QRunnable *job = QRunnable::create([guard, cid, seq, data, cancelled]() {
                if (cancelled->load()) {
                    return;
                }
                const QByteArray xml = Danmaku::inflateAuto(data);
                if (cancelled->load())
                    return;
                const QVariantList items = Danmaku::parseXml(xml, cancelled.get());
                if (cancelled->load() || !guard)
                    return;
                QMetaObject::invokeMethod(guard.data(), [guard, cid, seq, items]() {
                    if (guard && seq == guard->m_danmakuSeq)
                        emit guard->danmakuReady(cid, items);
                }, Qt::QueuedConnection);
            });
            job->setAutoDelete(true);
            QThreadPool::globalInstance()->start(job);
        },
        [this, cid, seq](const QString &message) {
            if (seq != m_danmakuSeq)
                return;
            // 失败也通知 QML 清空上一 P 的弹幕，避免「新 P 配旧弹幕」
            qInfo("[danmaku] 加载失败 cid=%lld：%s", static_cast<long long>(cid),
                  qUtf8Printable(message));
            emit danmakuReady(cid, QVariantList());
        });
}

// ---------------------------------------------------------------- 账号共享 ----

QNetworkCookieJar *BiliClient::cookieJar() const
{
    return m_cookies;
}

QString BiliClient::cookieValue(const QString &name) const
{
    // m_cookies 一定是 PersistentCookieJar 的子类（构造函数里 new 出来的），
    // 它是纯 C++ 辅助类、没有 Q_OBJECT，所以用 static_cast 而不是 qobject_cast。
    if (!m_cookies)
        return QString();
    return static_cast<const PersistentCookieJar *>(m_cookies)->value(name);
}

void BiliClient::clearSiteCookies()
{
    if (!m_cookies)
        return;
    static_cast<PersistentCookieJar *>(m_cookies)->clearSiteCookies();
}

void BiliClient::importWebCookies(const QString &cookieString)
{
    if (!m_cookies || cookieString.trimmed().isEmpty())
        return;

    QList<QNetworkCookie> cookies;
    const QStringList parts = cookieString.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        const QString name = part.left(eq).trimmed();
        const QString value = part.mid(eq + 1).trimmed();
        if (name.isEmpty() || value.isEmpty())
            continue;
        QNetworkCookie cookie(name.toUtf8(), value.toUtf8());
        // CookieManager 返回的值是原样字符串（不做百分号解码），bilibili 的
        // SESSDATA 含 %2C 等转义 —— 原样存罐子即可，与浏览器行为一致。
        cookie.setDomain(QStringLiteral(".bilibili.com"));
        cookie.setPath(QStringLiteral("/"));
        cookies.append(cookie);
    }

    if (cookies.isEmpty())
        return;
    static_cast<PersistentCookieJar *>(m_cookies)->addCookies(cookies);
    qInfo("[net] 从网页登录导入 %d 条 Cookie（含 HttpOnly 登录态）", cookies.size());
}

QVariantList BiliClient::snapshot(const QString &name, int limit) const
{
    const VariantListModel *model = nullptr;
    if (name == QLatin1String("recommend"))
        model = &m_recommend;
    else if (name == QLatin1String("ranking"))
        model = &m_ranking;
    else if (name == QLatin1String("search"))
        model = &m_searchResults;
    else if (name == QLatin1String("search-suggestions"))
        model = &m_searchSuggestions;
    else if (name == QLatin1String("related"))
        model = &m_related;
    else if (name == QLatin1String("comments"))
        model = &m_comments;
    else if (name == QLatin1String("popular"))
        model = &m_popular;
    else if (name == QLatin1String("following"))
        model = &m_following;
    else if (name == QLatin1String("messages"))
        model = &m_messages;
    else if (name == QLatin1String("favorite-folders"))
        model = &m_favoriteFolders;
    else if (name == QLatin1String("favorite-videos"))
        model = &m_favoriteVideos;
    if (!model)
        return QVariantList();

    const int n = qMin(limit <= 0 ? 50 : limit, model->count());
    QVariantList out;
    out.reserve(n);
    for (int i = 0; i < n; ++i)
        out.append(model->get(i));
    return out;
}
