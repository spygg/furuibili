#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>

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
    Q_PROPERTY(VariantListModel *searchSuggestions READ searchSuggestions CONSTANT)
    Q_PROPERTY(VariantListModel *related READ related CONSTANT)
    Q_PROPERTY(VariantListModel *comments READ comments CONSTANT)
    Q_PROPERTY(VariantListModel *popular READ popular CONSTANT)
    Q_PROPERTY(VariantListModel *favoriteFolders READ favoriteFolders CONSTANT)
    Q_PROPERTY(VariantListModel *favoriteVideos READ favoriteVideos CONSTANT)
    // 「全部收藏夹」时间线（fav/resource/list 的 type=1）：收藏页的「视频」视图用
    Q_PROPERTY(VariantListModel *allFavorites READ allFavorites CONSTANT)
    // 关注页两层：following 是已关注 UP 主列表，userVideos 是点进去后 TA 的最新投稿
    Q_PROPERTY(VariantListModel *following READ following CONSTANT)
    Q_PROPERTY(VariantListModel *userVideos READ userVideos CONSTANT)
    Q_PROPERTY(VariantListModel *messages READ messages CONSTANT)
    Q_PROPERTY(QString messageKind READ messageKind NOTIFY messageKindChanged)
    Q_PROPERTY(bool messageLoading READ messageLoading NOTIFY messageLoadingChanged)
    Q_PROPERTY(bool messageHasMore READ messageHasMore NOTIFY messageHasMoreChanged)
    Q_PROPERTY(QString messageError READ messageError NOTIFY messageErrorChanged)
    Q_PROPERTY(int unreadReply READ unreadReply NOTIFY unreadChanged)
    Q_PROPERTY(int unreadAt READ unreadAt NOTIFY unreadChanged)
    Q_PROPERTY(int unreadLike READ unreadLike NOTIFY unreadChanged)
    Q_PROPERTY(int unreadTotal READ unreadTotal NOTIFY unreadChanged)

    Q_PROPERTY(QVariantList banners READ banners NOTIFY bannersChanged)
    Q_PROPERTY(QVariantList qualityOptions READ qualityOptions NOTIFY qualityOptionsChanged)

    Q_PROPERTY(bool homeLoading READ homeLoading NOTIFY homeLoadingChanged)
    Q_PROPERTY(bool rankingLoading READ rankingLoading NOTIFY rankingLoadingChanged)
    Q_PROPERTY(bool videoLoading READ videoLoading NOTIFY videoLoadingChanged)
    Q_PROPERTY(bool searchLoading READ searchLoading NOTIFY searchLoadingChanged)
    Q_PROPERTY(bool playLoading READ playLoading NOTIFY playLoadingChanged)
    Q_PROPERTY(bool favoriteLoading READ favoriteLoading NOTIFY favoriteLoadingChanged)
    Q_PROPERTY(QString favoriteError READ favoriteError NOTIFY favoriteErrorChanged)
    Q_PROPERTY(qint64 currentFavoriteId READ currentFavoriteId NOTIFY currentFavoriteIdChanged)
    Q_PROPERTY(bool favoriteHasMore READ favoriteHasMore NOTIFY favoriteHasMoreChanged)
    Q_PROPERTY(bool allFavoritesLoading READ allFavoritesLoading NOTIFY allFavoritesLoadingChanged)
    Q_PROPERTY(QString allFavoritesError READ allFavoritesError NOTIFY allFavoritesErrorChanged)
    Q_PROPERTY(bool allFavoritesHasMore READ allFavoritesHasMore NOTIFY allFavoritesHasMoreChanged)
    Q_PROPERTY(bool followingLoading READ followingLoading NOTIFY followingLoadingChanged)
    Q_PROPERTY(QString followingError READ followingError NOTIFY followingErrorChanged)
    Q_PROPERTY(bool followingHasMore READ followingHasMore NOTIFY followingHasMoreChanged)
    // 关注列表排序：0=推荐排序(最近更新) 1=最常访问(本地统计) 2=最近关注
    Q_PROPERTY(int followingSortMode READ followingSortMode WRITE setFollowingSortMode
                   NOTIFY followingSortModeChanged)
    Q_PROPERTY(int followingTotal READ followingTotal NOTIFY followingTotalChanged)
    Q_PROPERTY(bool userVideosLoading READ userVideosLoading NOTIFY userVideosLoadingChanged)
    Q_PROPERTY(QString userVideosError READ userVideosError NOTIFY userVideosErrorChanged)
    Q_PROPERTY(bool userVideosHasMore READ userVideosHasMore NOTIFY userVideosHasMoreChanged)
    Q_PROPERTY(bool homeHasMore READ homeHasMore NOTIFY homeHasMoreChanged)

    // 视频互动态：点赞 / 投币 / 已关注 UP 主（当前打开的那个视频）
    Q_PROPERTY(bool videoLiked READ videoLiked NOTIFY interactionChanged)
    Q_PROPERTY(bool upFollowed READ upFollowed NOTIFY interactionChanged)
    Q_PROPERTY(bool interactionBusy READ interactionBusy NOTIFY interactionChanged)
    // 收藏夹勾选弹窗：当前视频在哪些云端收藏夹里，以及写操作状态
    Q_PROPERTY(QVariantList videoFavoriteFids READ videoFavoriteFids
                   NOTIFY videoFavoriteStateChanged)
    Q_PROPERTY(QString favoriteStatusBvid READ favoriteStatusBvid
                   NOTIFY videoFavoriteStateChanged)
    Q_PROPERTY(bool favoriteActionBusy READ favoriteActionBusy
                   NOTIFY favoriteActionChanged)
    Q_PROPERTY(QString favoriteActionError READ favoriteActionError
                   NOTIFY favoriteActionChanged)
    // 播放页 UP 主资料卡：概览 + 动态 + 投稿（视频 / 图文）
    Q_PROPERTY(QVariantMap upCardInfo READ upCardInfo NOTIFY upCardChanged)
    Q_PROPERTY(QVariantList upCardVideos READ upCardVideos NOTIFY upCardChanged)
    Q_PROPERTY(QVariantList upCardDynamics READ upCardDynamics NOTIFY upCardChanged)
    Q_PROPERTY(QVariantList upCardArticles READ upCardArticles NOTIFY upCardChanged)
    Q_PROPERTY(bool upCardLoading READ upCardLoading NOTIFY upCardChanged)
    Q_PROPERTY(QString upCardError READ upCardError NOTIFY upCardChanged)

    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int searchPage READ searchPage NOTIFY searchPageChanged)
    Q_PROPERTY(bool searchHasMore READ searchHasMore NOTIFY searchHasMoreChanged)

public:
    explicit BiliClient(MediaProxy *proxy, QObject *parent = nullptr);

    VariantListModel *recommend() { return &m_recommend; }
    VariantListModel *ranking() { return &m_ranking; }
    VariantListModel *searchResults() { return &m_searchResults; }
    VariantListModel *searchSuggestions() { return &m_searchSuggestions; }
    VariantListModel *related() { return &m_related; }
    VariantListModel *comments() { return &m_comments; }
    VariantListModel *popular() { return &m_popular; }
    VariantListModel *favoriteFolders() { return &m_favoriteFolders; }
    VariantListModel *favoriteVideos() { return &m_favoriteVideos; }
    VariantListModel *allFavorites() { return &m_allFavorites; }
    VariantListModel *following() { return &m_following; }
    VariantListModel *userVideos() { return &m_userVideos; }
    VariantListModel *messages() { return &m_messages; }

    QString messageKind() const { return m_messageKind; }
    bool messageLoading() const { return m_messageLoading; }
    bool messageHasMore() const { return m_messageHasMore; }
    QString messageError() const { return m_messageError; }
    int unreadReply() const { return m_unreadReply; }
    int unreadAt() const { return m_unreadAt; }
    int unreadLike() const { return m_unreadLike; }
    int unreadTotal() const { return m_unreadReply + m_unreadAt + m_unreadLike; }

    QVariantList banners() const { return m_banners; }
    QVariantList qualityOptions() const { return m_qualityOptions; }

    bool homeLoading() const { return m_homeLoading; }
    bool rankingLoading() const { return m_rankingLoading; }
    bool videoLoading() const { return m_videoLoading; }
    bool searchLoading() const { return m_searchLoading; }
    bool playLoading() const { return m_playLoading; }
    bool favoriteLoading() const { return m_favoriteLoading; }
    QString favoriteError() const { return m_favoriteError; }
    qint64 currentFavoriteId() const { return m_currentFavoriteId; }
    bool favoriteHasMore() const { return m_favoriteHasMore; }
    bool allFavoritesLoading() const { return m_allFavoritesLoading; }
    QString allFavoritesError() const { return m_allFavoritesError; }
    bool allFavoritesHasMore() const { return m_allFavoritesHasMore; }
    bool followingLoading() const { return m_followingLoading; }
    QString followingError() const { return m_followingError; }
    bool followingHasMore() const { return m_followingHasMore; }
    int followingSortMode() const { return m_followingSortMode; }
    int followingTotal() const { return m_followingTotal; }
    bool userVideosLoading() const { return m_userVideosLoading; }
    QString userVideosError() const { return m_userVideosError; }
    bool userVideosHasMore() const { return m_userVideosHasMore; }
    bool homeHasMore() const { return m_homeHasMore; }

    bool videoLiked() const { return m_videoLiked; }
    bool upFollowed() const { return m_upFollowed; }
    bool interactionBusy() const { return m_interactionBusy; }
    QVariantList videoFavoriteFids() const { return m_videoFavoriteFids; }
    QString favoriteStatusBvid() const { return m_favoriteStatusBvid; }
    bool favoriteActionBusy() const { return m_favoriteActionBusy; }
    QString favoriteActionError() const { return m_favoriteActionError; }
    QVariantMap upCardInfo() const { return m_upCardInfo; }
    QVariantList upCardVideos() const { return m_upCardVideos; }
    QVariantList upCardDynamics() const { return m_upCardDynamics; }
    QVariantList upCardArticles() const { return m_upCardArticles; }
    bool upCardLoading() const { return m_upCardLoading; }
    QString upCardError() const { return m_upCardError; }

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
    // 内置网页登录的回程：把平台原生 CookieManager 读到的整串 Cookie
    // （"name=value; name2=value2"，含 HttpOnly 的 SESSDATA）解析后写进罐子。
    // Cookie 一律落到 .bilibili.com 域，同名旧值由 addCookies() 去重覆盖。
    void importWebCookies(const QString &cookieString);

    Q_INVOKABLE void refreshHome();
    Q_INVOKABLE void loadMoreHome();
    // 关注页：loadFollowing() 拉关注列表；loadUserVideos() 拉某位 UP 主的最新投稿。
    Q_INVOKABLE void loadFollowing();
    Q_INVOKABLE void loadMoreFollowing();
    Q_INVOKABLE void loadUserVideos(qint64 mid, const QString &name = QString());
    // 关注列表：记录一次 UP 主访问（「最常访问」排序的统计源）
    Q_INVOKABLE void recordUserVisit(qint64 mid);
    // QML 切换关注排序（0 推荐/最近更新、1 最常访问、2 最近关注）。
    // 注意必须放 public：QML 引擎不调用 private 区的 Q_INVOKABLE（实测 6.11 报 not a function）。
    Q_INVOKABLE void setFollowingSortMode(int mode);
    // 退出登录时彻底清空关注列表（含排序基础数据）
    Q_INVOKABLE void resetFollowing();
    Q_INVOKABLE void loadMoreUserVideos();

    // 消息中心：reply（回复我的）/ at（@我的）/ like（收到的赞）
    Q_INVOKABLE void loadMessages(const QString &kind = QStringLiteral("reply"));
    Q_INVOKABLE void loadMoreMessages();
    Q_INVOKABLE void refreshUnread();
    // 动态 / 消息里的 uri（bilibili://video/123、/video/av123）转成 BV 号
    Q_INVOKABLE QString bvidFromUri(const QString &uri) const;
    Q_INVOKABLE void loadRanking(const QString &rid = QStringLiteral("0"));
    Q_INVOKABLE void search(const QString &keyword, int page = 1);
    // 搜索联想（s.search.bilibili.com/main/suggest）：结果进 searchSuggestions。
    // 尽力而为：失败静默清空，不触发全局 errorOccurred；输入为空时清空列表。
    Q_INVOKABLE void suggest(const QString &keyword);
    Q_INVOKABLE void clearSuggestions();
    Q_INVOKABLE void loadPopular(int page = 1);
    Q_INVOKABLE void loadVideo(const QString &bvid);
    Q_INVOKABLE void resolveCastUrl(const QString &bvid, qint64 cid);
    Q_INVOKABLE void resolvePlay(const QString &bvid, qint64 cid, int qn = 0);
    Q_INVOKABLE void loadComments(qint64 aid, int page = 1, int sort = 2);
    Q_INVOKABLE void loadDanmaku(qint64 cid);

    // 视频互动：点赞 / 投币 / 关注 UP 主。
    // 写接口要带 csrf（Cookie 里的 bili_jct），未登录会被服务端拒掉。
    Q_INVOKABLE void loadInteraction(const QString &bvid, qint64 upMid);
    Q_INVOKABLE void toggleVideoLike(const QString &bvid);
    Q_INVOKABLE void toggleUpFollow(qint64 upMid);
    // 官方播放历史 / 跨端续播进度上报（x/v2/history/report）：
    // 登录后调用生效，未登录静默跳过；失败只记日志不打扰播放。
    // durationSec 用于官方同款的「接近片尾判定」，playType 4 = 播放结束（上报 progress=-1）。
    Q_INVOKABLE void reportProgress(qint64 aid, qint64 cid, int progressSec,
                                    int durationSec, qint64 startTs, int playType);

    // 云端收藏夹：所有请求走共享 Cookie 罐，登录后自动带 SESSDATA。
    Q_INVOKABLE void refreshFavorites();     // 拉收藏夹列表并加载第一个
    Q_INVOKABLE void loadFavoriteFolder(qint64 fid, int page = 1, bool force = false);
    Q_INVOKABLE void loadMoreFavoriteVideos();
    // 「视频」视图：一次拉全部收藏夹（type=1），按收藏时间倒序，支持翻页
    Q_INVOKABLE void refreshAllFavorites();
    Q_INVOKABLE void loadMoreAllFavorites();
    Q_INVOKABLE void clearFavorites();
    // 云端收藏夹里是否已有该视频（详情页按它显示「已收藏」，不再只看本地星标）
    Q_INVOKABLE bool isFavoriteVideo(const QString &bvid) const;
    // 收藏夹勾选弹窗：查询当前视频已收藏在哪些收藏夹，并按勾选结果增删收藏
    Q_INVOKABLE void loadVideoFavoriteState(const QString &bvid, qint64 aid = 0);
    Q_INVOKABLE void updateVideoFavorite(qint64 aid, const QVariantList &addFids,
                                         const QVariantList &removeFids);

    // UP 主资料卡（播放页点击头像）：先用视频详情里的头像/昵称秒开，再补云端资料、
    // 粉丝数、动态与投稿（视频 / 图文）。
    Q_INVOKABLE void loadUpCard(qint64 mid, const QString &fallbackName = QString(),
                                const QString &fallbackFace = QString());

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
    void rankingLoadingChanged();
    void videoLoadingChanged();
    void searchLoadingChanged();
    void playLoadingChanged();
    void favoriteLoadingChanged();
    void favoriteErrorChanged();
    void currentFavoriteIdChanged();
    void favoriteHasMoreChanged();
    void allFavoritesLoadingChanged();
    void allFavoritesErrorChanged();
    void allFavoritesHasMoreChanged();
    void followingLoadingChanged();
    void followingErrorChanged();
    void followingHasMoreChanged();
    void followingSortModeChanged();
    void followingTotalChanged();
    void userVideosLoadingChanged();
    void userVideosErrorChanged();
    void userVideosHasMoreChanged();
    void messageKindChanged();
    void messageLoadingChanged();
    void messageHasMoreChanged();
    void messageErrorChanged();
    void unreadChanged();
    void interactionChanged();
    void videoFavoriteStateChanged();
    void favoriteActionChanged();
    void favoriteActionFinished(bool ok, const QString &message);
    void upCardChanged();
    void homeHasMoreChanged();
    void lastErrorChanged();
    void searchPageChanged();
    void searchHasMoreChanged();

    void videoReady(const QVariantMap &info);
    void playResolved(const QVariantMap &result);
    void playFailed(const QString &message);
    // 投屏专用：单文件（MP4）地址，已经过 MediaProxy 转成局域网可访问地址。
    // DLNA 的 AVTransport 只接受一个 URI，DASH 的音画双轨没法同步推给电视。
    void castUrlResolved(const QString &url);
    void danmakuReady(qint64 cid, const QVariantList &items);
    void searchFinished(int page);
    void errorOccurred(const QString &message);

private:
    void prepare(QNetworkRequest &request) const;
    void getJson(const QString &url, std::function<void(const QJsonObject &)> onOk,
                 std::function<void(const QString &)> onFail = nullptr);
    void getBinary(const QString &url,
                   std::function<void(const QByteArray &)> onOk,
                   std::function<void(const QString &)> onFail = nullptr);
    // 表单 POST：自动补 csrf=bili_jct，写操作（赞/币/关注）统一走这里。
    // 写接口对来源页比只读接口敏感，referer 非空时覆盖默认的首页 Referer。
    void postForm(const QString &url, const QUrlQuery &body,
                  std::function<void(const QJsonObject &)> onOk,
                  std::function<void(const QString &)> onFail = nullptr,
                  const QString &referer = QString());
    void setInteractionBusy(bool on);
    void ensureWbi(std::function<void()> then);
    void refreshBuvid(std::function<void(bool)> done);
    void requestRecommend(int attempt, bool append = false);
    void loadFallbackHome(const QString &reason);
    void finishHome();
    void setError(const QString &message);

    QVariantMap videoCardFromRcmd(const QJsonObject &obj) const;
    QVariantMap videoCardFromRank(const QJsonObject &obj) const;
    QVariantMap videoCardFromSearch(const QJsonObject &obj) const;
    QVariantMap videoCardFromArchive(const QJsonObject &obj) const;
    QVariantMap videoCardFromFavorite(const QJsonObject &obj) const;

    void requestFavoriteFolders();
    bool applyFavoriteFolders(const QJsonArray &list, const QString &bvid = QString());
    void requestFavoriteVideos(qint64 fid, int page);
    void requestAllFavoriteVideos(int page);
    void setFavoriteLoading(bool on);
    void setFavoriteActionBusy(bool on);
    void setFavoriteActionError(const QString &message);
    void setRankingLoading(bool on);
    void setFavoriteError(const QString &message);
    void setAllFavoritesLoading(bool on);
    void setAllFavoritesError(const QString &message);
    void setFollowingLoading(bool on);
    void setFollowingError(const QString &message);
    void setFollowingHasMore(bool on);
    void setFollowingTotal(int total);
    void requestFollowingPage(int page, bool append);
    // 关注页「最近更新」排序：从动态 feed 提取最近更新的 UP（按序去重），完成后继续原流程。
    // feed/all 一页只有约 20 条动态，需要用 offset 翻页多收集几批，否则会漏掉
    // 最近只发过图文/转发的 UP（如码农高天）。
    void fetchRecentFollowUps(int seq, const std::function<void()> &next);
    void fetchRecentFeedPage(int seq, const QString &offset, int page,
                             const std::function<void()> &next);
    // requestFollowingPage 的后半段：拉 followings 一页并与最近更新 UP 合并。
    void continueFollowingPage(const QString &selfMid, int page, bool append, int seq);
    // 按当前排序模式重排关注列表（0 推荐/最近更新、1 最常访问、2 最近关注）
    void applyFollowingSort();
    void requestUserVideos(int page, bool append);
    // 动态卡片解析：正文 / 图片 / 跳转链接（含转发与图文）
    static QString dynamicDescText(const QJsonObject &modules);
    static QVariantList dynamicImages(const QJsonObject &major);
    static QString dynamicJumpUrl(const QJsonObject &item);
    void setUpCardLoading(bool on);
    void setUpCardError(const QString &message);
    void setUserVideosLoading(bool on);
    void setUserVideosError(const QString &message);
    void setUserVideosHasMore(bool on);

    void requestMessages(const QString &kind, qint64 cursorId, qint64 cursorTime);
    void setMessageLoading(bool on);
    void setMessageError(const QString &message);
    void setMessageKind(const QString &kind);
    QVariantMap messageCard(const QJsonObject &item, const QString &kind) const;
    static QString aidToBvid(qint64 aid);

    MediaProxy *m_proxy = nullptr;
    QNetworkAccessManager m_nam;
    BiliCookieJar *m_cookies = nullptr;

    VariantListModel m_recommend;
    VariantListModel m_ranking;
    VariantListModel m_searchResults;
    VariantListModel m_searchSuggestions;
    VariantListModel m_related;
    VariantListModel m_comments;
    VariantListModel m_popular;
    VariantListModel m_favoriteFolders;
    VariantListModel m_favoriteVideos;
    VariantListModel m_allFavorites;
    VariantListModel m_following;
    VariantListModel m_userVideos;
    VariantListModel m_messages;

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
    bool m_rankingLoading = false;
    int m_rankSeq = 0;
    int m_danmakuSeq = 0;
    std::shared_ptr<std::atomic_bool> m_danmakuCancel;
    qint64 m_commentsAid = 0;
    int m_commentsSort = 0;
    int m_commentsGen = 0;
    int m_favSeq = 0;
    int m_allFavSeq = 0;
    qint64 m_allFavMediaId = 0;
    bool m_videoLoading = false;
    bool m_searchLoading = false;
    bool m_playLoading = false;
    qint64 m_playSeq = 0;

    bool m_favoriteLoading = false;
    QString m_favoriteError;
    qint64 m_currentFavoriteId = 0;
    int m_favoritePage = 0;
    bool m_favoriteHasMore = false;
    bool m_allFavoritesLoading = false;
    QString m_allFavoritesError;
    int m_allFavPage = 0;
    bool m_allFavoritesHasMore = false;

    bool m_followingLoading = false;
    QString m_followingError;
    int m_followingPage = 0;
    bool m_followingHasMore = false;
    int m_followingTotal = 0;
    int m_followingSeq = 0;
    // 「最近更新」排序：feed 提取的 UP 列表（在前）与已展示 mid 集合（append 分页去重用）
    QVariantList m_recentUps;
    QSet<qint64> m_recentUpMids;
    QSet<qint64> m_followingSeen;
    // followings 已加载的全部数据（原关注序），三种排序共用这份基础数据
    QVariantList m_followingRest;
    int m_followingSortMode = 0;

    bool m_userVideosLoading = false;
    QString m_userVideosError;
    bool m_userVideosHasMore = false;
    int m_userVideosPage = 0;
    int m_userVideosSeq = 0;
    qint64 m_userVideosMid = 0;
    QString m_userVideosName;

    QString m_messageKind = QStringLiteral("reply");
    bool m_messageLoading = false;
    bool m_messageHasMore = true;
    QString m_messageError;
    qint64 m_messageCursorId = 0;
    qint64 m_messageCursorTime = 0;
    int m_messageSeq = 0;
    int m_searchSeq = 0; // 防止旧搜索响应覆盖新结果
    int m_suggestSeq = 0; // 防止旧联想响应覆盖新输入
    int m_videoSeq = 0;  // 防止旧视频详情覆盖新页面
    int m_unreadReply = 0;
    int m_unreadAt = 0;
    int m_unreadLike = 0;
    int m_unreadSeq = 0;
    int m_popularSeq = 0;
    int m_favFolderSeq = 0;
    int m_interactionSeq = 0;

    int m_homeFreshIdx = 1;
    bool m_homeHasMore = true;

    bool m_videoLiked = false;
    bool m_upFollowed = false;
    bool m_interactionBusy = false;
    QString m_interactionBvid;
    qint64 m_interactionUpMid = 0;

    // 收藏夹勾选态：favoriteStatusBvid 对应的视频已收藏在 videoFavoriteFids 中
    QVariantList m_videoFavoriteFids;
    QString m_favoriteStatusBvid;
    bool m_favoriteActionBusy = false;
    QString m_favoriteActionError;

    // UP 主资料卡
    QVariantMap m_upCardInfo;
    QVariantList m_upCardVideos;
    QVariantList m_upCardDynamics;
    QVariantList m_upCardArticles;
    bool m_upCardLoading = false;
    QString m_upCardError;
    int m_upCardSeq = 0;

    // 播放历史上报去重：官方同一 cid 的同一进度状态 1 秒内不重复发请求。
    qint64 m_lastReportCid = 0;
    int m_lastReportProgress = -1;
    qint64 m_lastReportAtMs = 0;
};
