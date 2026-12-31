#include "appsettings.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSettings>
#include <QTimer>
#include <QtMath>

AppSettings::AppSettings(QObject *parent)
    : QObject(parent)
{
    QSettings s;
    m_quality = s.value(QStringLiteral("player/quality"), 64).toInt();
    m_danmakuEnabled = s.value(QStringLiteral("danmaku/enabled"), true).toBool();
    m_danmakuOpacity = s.value(QStringLiteral("danmaku/opacity"), 0.9).toDouble();
    m_danmakuFontSize = s.value(QStringLiteral("danmaku/fontSize"), 18).toInt();
    m_carMode = s.value(QStringLiteral("ui/carMode"), false).toBool();
    m_playMode = s.value(QStringLiteral("player/playMode"), 0).toInt();
    m_autoPlay = s.value(QStringLiteral("player/autoPlay"), true).toBool();
    m_backgroundPlay = s.value(QStringLiteral("player/backgroundPlay"), true).toBool();
    m_playbackRate = s.value(QStringLiteral("player/playbackRate"), 1.0).toDouble();
    if (m_playbackRate < 0.25 || m_playbackRate > 3.0)
        m_playbackRate = 1.0;
    m_autoResume = s.value(QStringLiteral("player/autoResume"), true).toBool();

    loadJsonList(QStringLiteral("data/history"), m_history);
    loadJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
    loadJsonList(QStringLiteral("data/favorites"), m_favorites);
    m_searchHistory = s.value(QStringLiteral("data/searchHistory")).toStringList();
    const QByteArray rateJson = s.value(QStringLiteral("data/videoPlaybackRates")).toString().toUtf8();
    if (!rateJson.isEmpty()) {
        const QJsonObject obj = QJsonDocument::fromJson(rateJson).object();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            const double v = it.value().toDouble(0.0);
            if (v >= 0.25 && v <= 3.0)
                m_videoRates.insert(it.key(), v);
        }
    }

    m_logToFile = s.value(QStringLiteral("log/toFile"), false).toBool();
    // 安全默认：OpenAPI 默认关闭、只绑回环，局域网访问需显式开启并强制非空令牌
    m_apiEnabled = s.value(QStringLiteral("api/enabled"), false).toBool();
    m_apiLanAccess = s.value(QStringLiteral("api/lanAccess"), false).toBool();
    m_apiPort = s.value(QStringLiteral("api/port"), 23330).toInt();
    m_apiToken = s.value(QStringLiteral("api/token")).toString().trimmed();
    if (m_apiEnabled && m_apiToken.isEmpty()) {
        m_apiToken = QStringLiteral("%1%2")
                         .arg(QRandomGenerator::global()->generate64(), 16, 16, QLatin1Char('0'))
                         .arg(QRandomGenerator::global()->generate64(), 16, 16, QLatin1Char('0'));
        s.setValue(QStringLiteral("api/token"), m_apiToken);
    }

    m_autoCheckUpdate = s.value(QStringLiteral("update/autoCheck"), true).toBool();
    m_lastCheckAt = s.value(QStringLiteral("update/lastCheckAt")).toString();

    // 播放进度 / 历史同步等写盘合并到一次：15 秒定时落盘时两份 JSON
    // 只触发一次 QSettings 同步，避免频繁刷写注册表/INI。
    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    m_flushTimer->setInterval(800);
    connect(m_flushTimer, &QTimer::timeout, this, &AppSettings::flushPendingJson);
    // 退出/关窗前把尚未落盘的 JSON 数据刷进磁盘，避免最后 800ms 内的进度丢失
    if (QCoreApplication::instance())
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                this, &AppSettings::flushPendingJson, Qt::DirectConnection);
}

AppSettings::~AppSettings()
{
    flushPendingJson();
}

void AppSettings::flushPendingJson()
{
    if (m_pendingJson.isEmpty() && m_pendingLists.isEmpty())
        return;
    if (m_flushTimer)
        m_flushTimer->stop();
    const QHash<QString, QString> pending = m_pendingJson;
    m_pendingJson.clear();
    const QHash<QString, QVariantList> pendingLists = m_pendingLists;
    m_pendingLists.clear();
    QSettings s;
    for (auto it = pending.constBegin(); it != pending.constEnd(); ++it)
        s.setValue(it.key(), it.value());
    for (auto it = pendingLists.constBegin(); it != pendingLists.constEnd(); ++it) {
        s.setValue(it.key(), QString::fromUtf8(
            QJsonDocument(QJsonArray::fromVariantList(it.value())).toJson(QJsonDocument::Compact)));
    }
    s.sync();
}

void AppSettings::setAutoCheckUpdate(bool on)
{
    if (m_autoCheckUpdate == on)
        return;
    m_autoCheckUpdate = on;
    QSettings().setValue(QStringLiteral("update/autoCheck"), on);
    emit updateSettingsChanged();
}

void AppSettings::setLastCheckAt(const QString &iso)
{
    if (m_lastCheckAt == iso)
        return;
    m_lastCheckAt = iso;
    QSettings().setValue(QStringLiteral("update/lastCheckAt"), iso);
    emit updateSettingsChanged();
}

void AppSettings::setLogToFile(bool on)
{
    if (m_logToFile == on)
        return;
    m_logToFile = on;
    QSettings().setValue(QStringLiteral("log/toFile"), on);
    emit logToFileChanged();
}

void AppSettings::setApiEnabled(bool on)
{
    if (m_apiEnabled == on)
        return;
    m_apiEnabled = on;
    if (on && m_apiToken.trimmed().isEmpty()) {
        m_apiToken = QStringLiteral("%1%2")
                         .arg(QRandomGenerator::global()->generate64(), 16, 16, QLatin1Char('0'))
                         .arg(QRandomGenerator::global()->generate64(), 16, 16, QLatin1Char('0'));
        QSettings().setValue(QStringLiteral("api/token"), m_apiToken);
    }
    QSettings().setValue(QStringLiteral("api/enabled"), on);
    emit apiChanged();
}

void AppSettings::setApiLanAccess(bool on)
{
    if (m_apiLanAccess == on)
        return;
    m_apiLanAccess = on;
    QSettings().setValue(QStringLiteral("api/lanAccess"), on);
    emit apiChanged();
}

void AppSettings::setApiPort(int port)
{
    if (port <= 0 || port > 65535)
        return;
    if (m_apiPort == port)
        return;
    m_apiPort = port;
    QSettings().setValue(QStringLiteral("api/port"), port);
    emit apiChanged();
}

void AppSettings::setApiToken(const QString &token)
{
    const QString t = token.trimmed();
    if (t.isEmpty() || m_apiToken == t)
        return;
    m_apiToken = t;
    QSettings().setValue(QStringLiteral("api/token"), t);
    emit apiChanged();
}

void AppSettings::pushSearchHistory(const QString &keyword)
{
    const QString kw = keyword.trimmed();
    if (kw.isEmpty())
        return;
    m_searchHistory.removeAll(kw);
    m_searchHistory.prepend(kw);
    while (m_searchHistory.size() > 12)
        m_searchHistory.removeLast();
    QSettings().setValue(QStringLiteral("data/searchHistory"), m_searchHistory);
    emit searchHistoryChanged();
}

void AppSettings::clearSearchHistory()
{
    if (m_searchHistory.isEmpty())
        return;
    m_searchHistory.clear();
    QSettings().setValue(QStringLiteral("data/searchHistory"), m_searchHistory);
    emit searchHistoryChanged();
}

void AppSettings::setQuality(int qn)
{
    if (m_quality == qn)
        return;
    m_quality = qn;
    QSettings().setValue(QStringLiteral("player/quality"), qn);
    emit qualityChanged();
}

QString AppSettings::qualityName() const
{
    switch (m_quality) {
    case 112: return QStringLiteral("1080P+");
    case 80:  return QStringLiteral("1080P");
    case 74:  return QStringLiteral("720P60");
    case 64:  return QStringLiteral("720P");
    case 32:  return QStringLiteral("480P");
    case 16:  return QStringLiteral("360P");
    default:  return QStringLiteral("自动");
    }
}

void AppSettings::setDanmakuEnabled(bool on)
{
    if (m_danmakuEnabled == on)
        return;
    m_danmakuEnabled = on;
    QSettings().setValue(QStringLiteral("danmaku/enabled"), on);
    emit danmakuEnabledChanged();
}

void AppSettings::setDanmakuOpacity(qreal value)
{
    // qFuzzyCompare 在接近 0 时不可靠，用绝对误差判断
    if (qAbs(m_danmakuOpacity - value) < 1e-6)
        return;
    m_danmakuOpacity = value;
    QSettings().setValue(QStringLiteral("danmaku/opacity"), value);
    emit danmakuOpacityChanged();
}

void AppSettings::setDanmakuFontSize(int value)
{
    if (m_danmakuFontSize == value)
        return;
    m_danmakuFontSize = value;
    QSettings().setValue(QStringLiteral("danmaku/fontSize"), value);
    emit danmakuFontSizeChanged();
}

void AppSettings::setCarMode(bool on)
{
    if (m_carMode == on)
        return;
    m_carMode = on;
    QSettings().setValue(QStringLiteral("ui/carMode"), on);
    emit carModeChanged();
}

void AppSettings::setPlayMode(int mode)
{
    if (mode < 0 || mode > 2)
        mode = 0;
    if (m_playMode == mode)
        return;
    m_playMode = mode;
    QSettings().setValue(QStringLiteral("player/playMode"), mode);
    emit playModeChanged();
}

void AppSettings::setAutoPlay(bool on)
{
    if (m_autoPlay == on)
        return;
    m_autoPlay = on;
    QSettings().setValue(QStringLiteral("player/autoPlay"), on);
    emit autoPlayChanged();
}

void AppSettings::setBackgroundPlay(bool on)
{
    if (m_backgroundPlay == on)
        return;
    m_backgroundPlay = on;
    QSettings().setValue(QStringLiteral("player/backgroundPlay"), on);
    emit backgroundPlayChanged();
}

void AppSettings::setPlaybackRate(qreal rate)
{
    if (rate < 0.25 || rate > 3.0)
        return;
    if (qAbs(m_playbackRate - rate) < 1e-6)
        return;
    m_playbackRate = rate;
    QSettings().setValue(QStringLiteral("player/playbackRate"), rate);
    emit playbackRateChanged();
}

static QString videoRateKey(const QString &bvid, qint64 cid)
{
    return bvid + QLatin1Char(':') + QString::number(cid);
}

void AppSettings::setVideoPlaybackRate(const QString &bvid, qint64 cid, qreal rate)
{
    if (bvid.isEmpty() || rate < 0.25 || rate > 3.0)
        return;
    const QString key = videoRateKey(bvid, cid);
    if (m_videoRates.contains(key) && qAbs(m_videoRates.value(key) - rate) < 1e-6)
        return;
    m_videoRates.insert(key, rate);
    saveVideoRates();
}

qreal AppSettings::videoPlaybackRate(const QString &bvid, qint64 cid, qreal fallback) const
{
    if (bvid.isEmpty())
        return fallback;
    auto it = m_videoRates.constFind(videoRateKey(bvid, cid));
    return it != m_videoRates.constEnd() ? it.value() : fallback;
}

void AppSettings::saveVideoRates()
{
    QJsonObject obj;
    for (auto it = m_videoRates.constBegin(); it != m_videoRates.constEnd(); ++it)
        obj.insert(it.key(), it.value());
    m_pendingJson.insert(QStringLiteral("data/videoPlaybackRates"),
                         QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    if (m_flushTimer && !m_flushTimer->isActive())
        m_flushTimer->start();
}

void AppSettings::setAutoResume(bool on)
{
    if (m_autoResume == on)
        return;
    m_autoResume = on;
    QSettings().setValue(QStringLiteral("player/autoResume"), on);
    emit autoResumeChanged();
}

void AppSettings::addHistory(const QVariantMap &item){
    const QString bvid = item.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        return;

    QVariantMap entry = item;
    entry.insert(QStringLiteral("viewedAt"), QDateTime::currentSecsSinceEpoch());

    // 再次打开同一视频时保留已有播放进度，历史卡片与续播状态不断档
    const QVariantMap prog = playbackProgress(bvid);
    if (!prog.isEmpty()) {
        for (const QString &key : {QStringLiteral("posMs"), QStringLiteral("durMs"),
                                   QStringLiteral("pageIndex"), QStringLiteral("cid")}) {
            if (!entry.contains(key) && prog.contains(key))
                entry.insert(key, prog.value(key));
        }
    }

    for (int i = m_history.size() - 1; i >= 0; --i) {
        if (m_history.at(i).toMap().value(QStringLiteral("bvid")).toString() == bvid)
            m_history.removeAt(i);
    }
    m_history.prepend(entry);
    while (m_history.size() > 120)
        m_history.removeLast();

    saveJsonList(QStringLiteral("data/history"), m_history);
    emit historyChanged();
}

void AppSettings::savePlaybackProgress(const QVariantMap &item)
{
    const QString bvid = item.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        return;

    const qint64 cid = item.value(QStringLiteral("cid")).toLongLong();
    QVariantMap entry = item;
    entry.insert(QStringLiteral("bvid"), bvid);
    entry.insert(QStringLiteral("cid"), cid);
    entry.insert(QStringLiteral("updatedAt"), QDateTime::currentSecsSinceEpoch());

    // 同一集只留最新一条；多P / 合集里不同 cid 各自独立
    for (int i = m_playbackProgress.size() - 1; i >= 0; --i) {
        const QVariantMap old = m_playbackProgress.at(i).toMap();
        if (old.value(QStringLiteral("bvid")).toString() != bvid)
            continue;
        const qint64 oldCid = old.value(QStringLiteral("cid")).toLongLong();
        if (cid > 0 && oldCid > 0) {
            if (oldCid == cid)
                m_playbackProgress.removeAt(i);
        } else if (cid == oldCid) {
            m_playbackProgress.removeAt(i);
        }
    }
    m_playbackProgress.prepend(entry);
    while (m_playbackProgress.size() > 200)
        m_playbackProgress.removeLast();

    saveJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
    emit playbackProgressChanged();
    syncHistoryProgress(bvid);
}

QVariantMap AppSettings::playbackProgress(const QString &bvid, qint64 cid) const
{
    if (bvid.isEmpty())
        return {};
    for (const QVariant &value : m_playbackProgress) {
        const QVariantMap entry = value.toMap();
        if (entry.value(QStringLiteral("bvid")).toString() != bvid)
            continue;
        if (cid > 0 && entry.value(QStringLiteral("cid")).toLongLong() != cid)
            continue;
        return entry;
    }
    return {};
}

QVariantMap AppSettings::seasonProgress(qint64 seasonId) const
{
    if (seasonId <= 0)
        return {};
    for (const QVariant &value : m_playbackProgress) {
        const QVariantMap entry = value.toMap();
        if (entry.value(QStringLiteral("seasonId")).toLongLong() == seasonId)
            return entry;
    }
    return {};
}

QVariantMap AppSettings::lastPlayback() const
{
    for (const QVariant &value : m_playbackProgress) {
        const QVariantMap entry = value.toMap();
        if (!entry.value(QStringLiteral("bvid")).toString().isEmpty()
                && entry.value(QStringLiteral("posMs")).toDouble() > 0)
            return entry;
    }
    return {};
}

void AppSettings::clearPlaybackProgress(const QString &bvid, qint64 cid)
{
    if (bvid.isEmpty()) {
        if (m_playbackProgress.isEmpty())
            return;
        m_playbackProgress.clear();
        saveJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
        emit playbackProgressChanged();
        return;
    }

    bool removed = false;
    for (int i = m_playbackProgress.size() - 1; i >= 0; --i) {
        const QVariantMap old = m_playbackProgress.at(i).toMap();
        if (old.value(QStringLiteral("bvid")).toString() != bvid)
            continue;
        if (cid > 0 && old.value(QStringLiteral("cid")).toLongLong() != cid)
            continue;
        m_playbackProgress.removeAt(i);
        removed = true;
    }
    if (!removed)
        return;
    saveJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
    emit playbackProgressChanged();
    syncHistoryProgress(bvid);
}

void AppSettings::syncHistoryProgress(const QString &bvid)
{
    if (bvid.isEmpty())
        return;
    const QVariantMap latest = playbackProgress(bvid);
    bool changed = false;
    for (int i = 0; i < m_history.size(); ++i) {
        QVariantMap item = m_history.at(i).toMap();
        if (item.value(QStringLiteral("bvid")).toString() != bvid)
            continue;
        if (latest.isEmpty()) {
            if (item.contains(QStringLiteral("posMs"))
                    || item.contains(QStringLiteral("durMs"))
                    || item.contains(QStringLiteral("pageIndex"))) {
                item.remove(QStringLiteral("posMs"));
                item.remove(QStringLiteral("durMs"));
                item.remove(QStringLiteral("pageIndex"));
                m_history[i] = item;
                changed = true;
            }
            continue;
        }
        const double pos = latest.value(QStringLiteral("posMs")).toDouble();
        const double dur = latest.value(QStringLiteral("durMs")).toDouble();
        const int pageIndex = latest.value(QStringLiteral("pageIndex")).toInt();
        if (qAbs(item.value(QStringLiteral("posMs")).toDouble() - pos) > 0.5
                || qAbs(item.value(QStringLiteral("durMs")).toDouble() - dur) > 0.5
                || (item.contains(QStringLiteral("pageIndex"))
                        ? item.value(QStringLiteral("pageIndex")).toInt() : -1) != pageIndex
                || item.value(QStringLiteral("cid")).toLongLong()
                       != latest.value(QStringLiteral("cid")).toLongLong()) {
            item.insert(QStringLiteral("posMs"), pos);
            item.insert(QStringLiteral("durMs"), dur);
            item.insert(QStringLiteral("pageIndex"), pageIndex);
            item.insert(QStringLiteral("cid"), latest.value(QStringLiteral("cid")));
            m_history[i] = item;
            changed = true;
        }
    }
    if (changed) {
        saveJsonList(QStringLiteral("data/history"), m_history);
        emit historyChanged();
    }
}

void AppSettings::removeHistory(const QString &bvid)
{
    for (int i = m_history.size() - 1; i >= 0; --i) {
        if (m_history.at(i).toMap().value(QStringLiteral("bvid")).toString() == bvid)
            m_history.removeAt(i);
    }
    bool progressRemoved = false;
    for (int i = m_playbackProgress.size() - 1; i >= 0; --i) {
        if (m_playbackProgress.at(i).toMap().value(QStringLiteral("bvid")).toString() == bvid) {
            m_playbackProgress.removeAt(i);
            progressRemoved = true;
        }
    }
    if (progressRemoved) {
        saveJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
        emit playbackProgressChanged();
    }
    // 删除历史时一并忘掉该视频单独记下的倍速
    bool ratesRemoved = false;
    for (auto it = m_videoRates.begin(); it != m_videoRates.end();) {
        if (it.key().startsWith(bvid + QLatin1Char(':'))) {
            it = m_videoRates.erase(it);
            ratesRemoved = true;
        } else {
            ++it;
        }
    }
    if (ratesRemoved)
        saveVideoRates();
    saveJsonList(QStringLiteral("data/history"), m_history);
    emit historyChanged();
}

void AppSettings::clearHistory()
{
    m_history.clear();
    saveJsonList(QStringLiteral("data/history"), m_history);
    if (!m_playbackProgress.isEmpty()) {
        m_playbackProgress.clear();
        saveJsonList(QStringLiteral("data/playbackProgress"), m_playbackProgress);
        emit playbackProgressChanged();
    }
    if (!m_videoRates.isEmpty()) {
        m_videoRates.clear();
        saveVideoRates();
    }
    emit historyChanged();
}

bool AppSettings::isFavorite(const QString &bvid) const
{
    for (const QVariant &v : m_favorites) {
        if (v.toMap().value(QStringLiteral("bvid")).toString() == bvid)
            return true;
    }
    return false;
}

void AppSettings::toggleFavorite(const QVariantMap &item)
{
    const QString bvid = item.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        return;

    for (int i = m_favorites.size() - 1; i >= 0; --i) {
        if (m_favorites.at(i).toMap().value(QStringLiteral("bvid")).toString() == bvid) {
            m_favorites.removeAt(i);
            saveJsonList(QStringLiteral("data/favorites"), m_favorites);
            emit favoritesChanged();
            return;
        }
    }

    m_favorites.prepend(item);
    saveJsonList(QStringLiteral("data/favorites"), m_favorites);
    emit favoritesChanged();
}

void AppSettings::copyText(const QString &text) const
{
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void AppSettings::loadJsonList(const QString &key, QVariantList &target)
{
    const QString json = QSettings().value(key).toString();
    if (json.isEmpty())
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isArray())
        target = doc.array().toVariantList();
}

void AppSettings::saveJsonList(const QString &key, const QVariantList &list)
{
    // QVariantList 是隐式共享容器，拷贝进哈希是 O(1) 引用计数操作；真正的 JSON
    // 序列化挪到 800ms 防抖定时器触发时做，避免每 15s 进度保存都在 GUI 线程全量序列化。
    m_pendingLists.insert(key, list);
    if (m_flushTimer && !m_flushTimer->isActive())
        m_flushTimer->start();
}
