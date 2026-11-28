#include "biliclient.h"

#include "danmaku.h"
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
#include <QSettings>
#include <QUrlQuery>

namespace {

constexpr const char *kApiHome = "https://api.bilibili.com";
constexpr const char *kRcmdPath = "/x/web-interface/wbi/index/top/feed/rcmd";
constexpr const char *kRankPath = "/x/web-interface/ranking/v2";
constexpr const char *kSearchPath = "/x/web-interface/search/type";
constexpr const char *kPopularPath = "/x/web-interface/popular";
constexpr const char *kViewPath = "/x/web-interface/view";
constexpr const char *kPlayUrlPath = "/x/player/playurl";
constexpr const char *kRelatedPath = "/x/web-interface/archive/related";
constexpr const char *kReplyPath = "/x/v2/reply";
constexpr const char *kDanmakuPath = "/x/v1/dm/list.so";

QString formatCount(qint64 value)
{
    if (value >= 100000000)
        return QString::number(value / 100000000.0, 'f', 1) + QStringLiteral("亿");
    if (value >= 10000)
        return QString::number(value / 10000.0, 'f', 1) + QStringLiteral("万");
    return QString::number(value);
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
            save();
        return changed;
    }

    bool insertCookie(const QNetworkCookie &cookie) override
    {
        const bool changed = QNetworkCookieJar::insertCookie(cookie);
        if (changed)
            save();
        return changed;
    }

    void addCookies(const QList<QNetworkCookie> &extra)
    {
        QList<QNetworkCookie> cookies = allCookies();
        cookies.append(extra);
        setAllCookies(cookies);
        save();
    }

    QString value(const QString &name) const
    {
        for (const QNetworkCookie &cookie : allCookies()) {
            if (QString::fromUtf8(cookie.name()) == name)
                return QString::fromUtf8(cookie.value());
        }
        return QString();
    }

    // 只清哔哩哔哩域下的 Cookie，别把无关站点一起删掉
    void clearSiteCookies()
    {
        QList<QNetworkCookie> keep;
        for (const QNetworkCookie &cookie : allCookies()) {
            if (!cookie.domain().endsWith(QLatin1String("bilibili.com"), Qt::CaseInsensitive))
                keep.append(cookie);
        }
        setAllCookies(keep);
        save();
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
    m_nam.setTransferTimeout(15000);

    // 播撒 buvid3 / buvid4，避免部分接口触发风控
    QNetworkRequest request{QUrl(QStringLiteral("%1/x/frontend/finger/spi").arg(kApiHome))};
    prepare(request);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonObject obj = doc.value(QStringLiteral("data")).toObject();
        const QByteArray b3 = obj.value(QStringLiteral("b_3")).toString().toUtf8();
        const QByteArray b4 = obj.value(QStringLiteral("b_4")).toString().toUtf8();
        QList<QNetworkCookie> cookies;
        if (!b3.isEmpty())
            cookies.append(QNetworkCookie("buvid3", b3));
        if (!b4.isEmpty())
            cookies.append(QNetworkCookie("buvid4", b4));
        cookies.append(QNetworkCookie("b_nut",
                                      QByteArray::number(QDateTime::currentSecsSinceEpoch())));
        if (!cookies.isEmpty())
            m_cookies->addCookies(cookies);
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

void BiliClient::getJson(const QString &url, std::function<void(const QJsonObject &)> onOk)
{
    QNetworkRequest request{QUrl(url)};
    prepare(request);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, onOk] {
        const QByteArray data = reply->readAll();
        const auto netError = reply->error();
        const QString netErrorText = reply->errorString();
        reply->deleteLater();

        if (netError != QNetworkReply::NoError) {
            setError(QStringLiteral("网络请求失败：%1").arg(netErrorText));
            return;
        }

        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            setError(QStringLiteral("数据解析失败"));
            return;
        }

        const QJsonObject obj = doc.object();
        const int code = obj.value(QStringLiteral("code")).toInt(-1);
        if (code != 0 && code != -101) {
            setError(QStringLiteral("接口返回 %1：%2")
                         .arg(code)
                         .arg(obj.value(QStringLiteral("message")).toString()));
            return;
        }
        if (onOk)
            onOk(obj);
    });
}

void BiliClient::getBinary(const QString &url, std::function<void(const QByteArray &)> onOk)
{
    QNetworkRequest request{QUrl(url)};
    prepare(request);
    QNetworkReply *reply = m_nam.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, onOk] {
        const QByteArray data = reply->readAll();
        const auto netError = reply->error();
        const QString text = reply->errorString();
        reply->deleteLater();

        if (netError != QNetworkReply::NoError) {
            setError(QStringLiteral("网络请求失败：%1").arg(text));
            return;
        }
        if (onOk)
            onOk(data);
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
    card.insert(QStringLiteral("upMid"), owner.value(QStringLiteral("mid")).toInt());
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
    card.insert(QStringLiteral("upMid"), obj.value(QStringLiteral("mid")).toInt());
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

void BiliClient::refreshHome()
{
    if (m_homeLoading)
        return;
    m_homeLoading = true;
    emit homeLoadingChanged();

    ensureWbi([this] {
        QUrlQuery params;
        params.addQueryItem(QStringLiteral("ps"), QStringLiteral("14"));
        params.addQueryItem(QStringLiteral("fresh_type"), QStringLiteral("4"));
        params.addQueryItem(QStringLiteral("feed_version"), QStringLiteral("V8"));
        params.addQueryItem(QStringLiteral("fresh_idx"), QStringLiteral("1"));
        params.addQueryItem(QStringLiteral("fresh_idx_1h"), QStringLiteral("1"));
        params.addQueryItem(QStringLiteral("homepage_ver"), QStringLiteral("1"));
        params.addQueryItem(QStringLiteral("brush"), QStringLiteral("0"));
        const QString url = QStringLiteral("%1%2?%3")
                                .arg(kApiHome, kRcmdPath, WbiSigner::sign(params, m_mixinKey));

        getJson(url, [this](const QJsonObject &doc) {
            const QJsonArray items = doc.value(QStringLiteral("data"))
                                         .toObject()
                                         .value(QStringLiteral("item"))
                                         .toArray();
            QVariantList videos;
            videos.reserve(items.size());
            for (const QJsonValue &value : items) {
                const QJsonObject obj = value.toObject();
                if (obj.value(QStringLiteral("goto")).toString() != QLatin1String("av"))
                    continue;
                videos.append(videoCardFromRcmd(obj));
            }
            if (!videos.isEmpty())
                m_recommend.setItems(videos);

            // 首页轮播用推荐流的前几条（榜单接口对游客有风控，这里不依赖它）
            QVariantList banners;
            for (int i = 0; i < videos.size() && i < 6; ++i)
                banners.append(videos.at(i));
            if (!banners.isEmpty()) {
                m_banners = banners;
                emit bannersChanged();
            }

            m_homeLoading = false;
            emit homeLoadingChanged();
        });
    });
}

void BiliClient::loadRanking(const QString &rid)
{
    if (rid.isEmpty() || rid == QLatin1String("0")) {
        // 全站：热门列表（游客可用，可分页）
        const QString url = QStringLiteral("%1%2?ps=20&pn=1").arg(kApiHome, kPopularPath);
        getJson(url, [this](const QJsonObject &doc) {
            const QJsonArray list = doc.value(QStringLiteral("data"))
                                        .toObject()
                                        .value(QStringLiteral("list"))
                                        .toArray();
            QVariantList videos;
            videos.reserve(list.size());
            for (const QJsonValue &value : list)
                videos.append(videoCardFromArchive(value.toObject()));
            m_ranking.setItems(videos);
        });
        return;
    }

    // 分区：分区排行榜（TOP10）
    const QString url = QStringLiteral("%1/x/web-interface/ranking/region?rid=%2&day=3")
                            .arg(kApiHome, rid);
    getJson(url, [this](const QJsonObject &doc) {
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
    });
}

void BiliClient::loadPopular(int page)
{
    const QString url = QStringLiteral("%1%2?ps=20&pn=%3").arg(kApiHome, kPopularPath).arg(page);
    getJson(url, [this, page](const QJsonObject &doc) {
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

    getJson(url, [this, page](const QJsonObject &doc) {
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
    });
}

void BiliClient::loadVideo(const QString &bvid)
{
    if (bvid.isEmpty())
        return;

    m_videoLoading = true;
    emit videoLoadingChanged();

    const QString url = QStringLiteral("%1%2?bvid=%3").arg(kApiHome, kViewPath, bvid);
    getJson(url, [this, bvid](const QJsonObject &doc) {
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
        info.insert(QStringLiteral("ownerMid"), owner.value(QStringLiteral("mid")).toInt());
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
        emit videoReady(info);

        const QString relatedUrl = QStringLiteral("%1%2?bvid=%3").arg(kApiHome, kRelatedPath, bvid);
        getJson(relatedUrl, [this](const QJsonObject &doc2) {
            const QJsonArray list = doc2.value(QStringLiteral("data")).toArray();
            QVariantList videos;
            for (const QJsonValue &value : list)
                videos.append(videoCardFromArchive(value.toObject()));
            m_related.setItems(videos);
        });
    });
}

void BiliClient::resolvePlay(const QString &bvid, qint64 cid, int qn)
{
    m_playLoading = true;
    emit playLoadingChanged();

    const int requestQn = qn > 0 ? qn : 64;
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("bvid"), bvid);
    params.addQueryItem(QStringLiteral("cid"), QString::number(cid));
    params.addQueryItem(QStringLiteral("qn"), QString::number(requestQn));
    params.addQueryItem(QStringLiteral("fnval"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
    params.addQueryItem(QStringLiteral("fourk"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("high_quality"), QStringLiteral("1"));

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome)
                            .arg(kPlayUrlPath, params.toString(QUrl::FullyEncoded));

    getJson(url, [this, requestQn, bvid](const QJsonObject &doc) {
        m_playLoading = false;
        emit playLoadingChanged();

        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonArray durl = data.value(QStringLiteral("durl")).toArray();
        if (durl.isEmpty())
            return;

        const QJsonObject first = durl.first().toObject();
        const QString remote = first.value(QStringLiteral("url")).toString();
        if (remote.isEmpty())
            return;

        const QJsonArray qualities = data.value(QStringLiteral("accept_quality")).toArray();
        const QJsonArray descriptions = data.value(QStringLiteral("accept_description")).toArray();

        QVariantList options;
        for (int i = 0; i < qualities.size(); ++i) {
            QVariantMap option;
            option.insert(QStringLiteral("qn"), qualities.at(i).toInt());
            option.insert(QStringLiteral("name"), descriptions.at(i).toString());
            options.append(option);
        }
        if (!options.isEmpty()) {
            m_qualityOptions = options;
            emit qualityOptionsChanged();
        }

        QVariantMap result;
        result.insert(QStringLiteral("bvid"), bvid);
        result.insert(QStringLiteral("url"), m_proxy ? m_proxy->localUrl(remote) : remote);
        result.insert(QStringLiteral("qn"), data.value(QStringLiteral("quality")).toInt(requestQn));
        result.insert(QStringLiteral("length"), data.value(QStringLiteral("timelength")).toVariant().toLongLong());
        result.insert(QStringLiteral("size"), first.value(QStringLiteral("size")).toVariant().toLongLong());
        result.insert(QStringLiteral("qualities"), options);
        emit playResolved(result);
    });
}

void BiliClient::loadComments(qint64 aid, int page, int sort)
{
    if (aid <= 0)
        return;

    QUrlQuery params;
    params.addQueryItem(QStringLiteral("type"), QStringLiteral("1"));
    params.addQueryItem(QStringLiteral("oid"), QString::number(aid));
    params.addQueryItem(QStringLiteral("pn"), QString::number(page));
    params.addQueryItem(QStringLiteral("ps"), QStringLiteral("20"));
    params.addQueryItem(QStringLiteral("sort"), QString::number(sort));
    params.addQueryItem(QStringLiteral("nohot"), QStringLiteral("0"));

    const QString url = QStringLiteral("%1%2?%3")
                            .arg(kApiHome, kReplyPath, params.toString(QUrl::FullyEncoded));

    getJson(url, [this, page](const QJsonObject &doc) {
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
    });
}

void BiliClient::loadDanmaku(qint64 cid)
{
    if (cid <= 0)
        return;

    const QString url = QStringLiteral("%1%2?oid=%3").arg(kApiHome).arg(kDanmakuPath).arg(cid);
    getBinary(url, [this](const QByteArray &data) {
        const QByteArray xml = Danmaku::inflateAuto(data);
        emit danmakuReady(Danmaku::parseXml(xml));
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
