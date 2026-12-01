#include "appsettings.h"

#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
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

    loadJsonList(QStringLiteral("data/history"), m_history);
    loadJsonList(QStringLiteral("data/favorites"), m_favorites);
    m_searchHistory = s.value(QStringLiteral("data/searchHistory")).toStringList();

    m_logToFile = s.value(QStringLiteral("log/toFile"), false).toBool();
    m_apiEnabled = s.value(QStringLiteral("api/enabled"), true).toBool();
    m_apiPort = s.value(QStringLiteral("api/port"), 23330).toInt();
    m_apiLan = s.value(QStringLiteral("api/lan"), false).toBool();
    m_apiToken = s.value(QStringLiteral("api/token")).toString();

    m_autoCheckUpdate = s.value(QStringLiteral("update/autoCheck"), true).toBool();
    m_lastCheckAt = s.value(QStringLiteral("update/lastCheckAt")).toString();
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
    QSettings().setValue(QStringLiteral("api/enabled"), on);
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

void AppSettings::setApiLan(bool on)
{
    if (m_apiLan == on)
        return;
    m_apiLan = on;
    QSettings().setValue(QStringLiteral("api/lan"), on);
    emit apiChanged();
}

void AppSettings::setApiToken(const QString &token)
{
    const QString t = token.trimmed();
    if (m_apiToken == t)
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

void AppSettings::addHistory(const QVariantMap &item){
    const QString bvid = item.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        return;

    QVariantMap entry = item;
    entry.insert(QStringLiteral("viewedAt"), QDateTime::currentSecsSinceEpoch());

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

void AppSettings::removeHistory(const QString &bvid)
{
    for (int i = m_history.size() - 1; i >= 0; --i) {
        if (m_history.at(i).toMap().value(QStringLiteral("bvid")).toString() == bvid)
            m_history.removeAt(i);
    }
    saveJsonList(QStringLiteral("data/history"), m_history);
    emit historyChanged();
}

void AppSettings::clearHistory()
{
    m_history.clear();
    saveJsonList(QStringLiteral("data/history"), m_history);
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
    QSettings().setValue(key, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(list))
                                                    .toJson(QJsonDocument::Compact)));
}
