#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

#include "variantlistmodel.h"

class MediaProxy;
class BiliCookieJar;
class QNetworkCookieJar;
class QNetworkReply;
class QNetworkRequest;

// 哔哩哔哩 Web 接口客户端（匿名态）
class BiliClient : public QObject
{
    Q_OBJECT

    Q_PROPERTY(VariantListModel *recommend READ recommend CONSTANT)
    Q_PROPERTY(VariantListModel *ranking READ ranking CONSTANT)
    Q_PROPERTY(VariantListModel *searchResults READ searchResults CONSTANT)
    Q_PROPERTY(VariantListModel *related READ related CONSTANT)
    Q_PROPERTY(VariantListModel *comments READ comments CONSTANT)
    Q_PROPERTY(VariantListModel *popular READ popular CONSTANT)

    Q_PROPERTY(QVariantList banners READ banners NOTIFY bannersChanged)
    Q_PROPERTY(QVariantList qualityOptions READ qualityOptions NOTIFY qualityOptionsChanged)

    Q_PROPERTY(bool homeLoading READ homeLoading NOTIFY homeLoadingChanged)
    Q_PROPERTY(bool videoLoading READ videoLoading NOTIFY videoLoadingChanged)
    Q_PROPERTY(bool searchLoading READ searchLoading NOTIFY searchLoadingChanged)
    Q_PROPERTY(bool playLoading READ playLoading NOTIFY playLoadingChanged)

    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int searchPage READ searchPage NOTIFY searchPageChanged)
    Q_PROPERTY(bool searchHasMore READ searchHasMore NOTIFY searchHasMoreChanged)

public:
    explicit BiliClient(MediaProxy *proxy, QObject *parent = nullptr);

    VariantListModel *recommend() { return &m_recommend; }
    VariantListModel *ranking() { return &m_ranking; }
    VariantListModel *searchResults() { return &m_searchResults; }
    VariantListModel *related() { return &m_related; }
    VariantListModel *comments() { return &m_comments; }
    VariantListModel *popular() { return &m_popular; }

    QVariantList banners() const { return m_banners; }
    QVariantList qualityOptions() const { return m_qualityOptions; }

    bool homeLoading() const { return m_homeLoading; }
    bool videoLoading() const { return m_videoLoading; }
    bool searchLoading() const { return m_searchLoading; }
    bool playLoading() const { return m_playLoading; }

    QString lastError() const { return m_lastError; }
    int searchPage() const { return m_searchPage; }
    bool searchHasMore() const { return m_searchHasMore; }

    // 图片：封面 / 头像统一走带 Referer 的本地图片服务
    Q_INVOKABLE QString img(const QString &url) const;
    Q_INVOKABLE QString cover(const QString &url, int width = 480) const;

    // 账号模块复用同一套网络栈与 Cookie 罐：登录态必须与匿名请求共享，
    // 否则登录后拉到的仍是游客数据。
    QNetworkAccessManager *network() { return &m_nam; }
    QNetworkCookieJar *cookieJar() const;
    void prepareRequest(QNetworkRequest &request) const { prepare(request); }
    QString cookieValue(const QString &name) const;
    void clearSiteCookies();

    Q_INVOKABLE void refreshHome();
    Q_INVOKABLE void loadRanking(const QString &rid = QStringLiteral("0"));
    Q_INVOKABLE void search(const QString &keyword, int page = 1);
    Q_INVOKABLE void loadPopular(int page = 1);
    Q_INVOKABLE void loadVideo(const QString &bvid);
    Q_INVOKABLE void resolvePlay(const QString &bvid, qint64 cid, int qn = 0);
    Q_INVOKABLE void loadComments(qint64 aid, int page = 1, int sort = 2);
    Q_INVOKABLE void loadDanmaku(qint64 cid);

    // 开放 API 用：把模型内容导出成 QVariantList
    Q_INVOKABLE QVariantList snapshot(const QString &name, int limit = 50) const;

    // 风控前置：先确认 Cookie 罐里有 buvid3（新装设备第一批请求最容易栽在这里），
    // 拿不到也放行，避免一个统计接口挂掉就把整个首页拖死。
    void ensureBuvid(std::function<void()> then);
    bool hasBuvid() const;

signals:
    void bannersChanged();
    void qualityOptionsChanged();
    void homeLoadingChanged();
    void videoLoadingChanged();
    void searchLoadingChanged();
    void playLoadingChanged();
    void lastErrorChanged();
    void searchPageChanged();
    void searchHasMoreChanged();

    void videoReady(const QVariantMap &info);
    void playResolved(const QVariantMap &result);
    void danmakuReady(const QVariantList &items);
    void searchFinished(int page);
    void errorOccurred(const QString &message);

private:
    void prepare(QNetworkRequest &request) const;
    void getJson(const QString &url, std::function<void(const QJsonObject &)> onOk,
                 std::function<void(const QString &)> onFail = nullptr);
    void getBinary(const QString &url,
                   std::function<void(const QByteArray &)> onOk,
                   std::function<void(const QString &)> onFail = nullptr);
    void ensureWbi(std::function<void()> then);
    void refreshBuvid(std::function<void(bool)> done);
    void requestRecommend(int attempt);
    void loadFallbackHome(const QString &reason);
    void finishHome();
    void setError(const QString &message);

    QVariantMap videoCardFromRcmd(const QJsonObject &obj) const;
    QVariantMap videoCardFromRank(const QJsonObject &obj) const;
    QVariantMap videoCardFromSearch(const QJsonObject &obj) const;
    QVariantMap videoCardFromArchive(const QJsonObject &obj) const;

    MediaProxy *m_proxy = nullptr;
    QNetworkAccessManager m_nam;
    BiliCookieJar *m_cookies = nullptr;

    VariantListModel m_recommend;
    VariantListModel m_ranking;
    VariantListModel m_searchResults;
    VariantListModel m_related;
    VariantListModel m_comments;
    VariantListModel m_popular;

    QVariantList m_banners;
    QVariantList m_qualityOptions;

    QString m_mixinKey;
    qint64 m_wbiExpiry = 0;
    bool m_wbiFetching = false;
    QList<std::function<void()>> m_wbiQueue;

    bool m_buvidFetching = false;
    bool m_retriedRisk = false;
    QList<std::function<void()>> m_buvidQueue;

    QString m_lastError;
    int m_searchPage = 0;
    int m_searchTotal = 0;
    bool m_searchHasMore = false;

    bool m_homeLoading = false;
    bool m_videoLoading = false;
    bool m_searchLoading = false;
    bool m_playLoading = false;
};
