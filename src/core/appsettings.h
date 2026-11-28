#pragma once

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

// 本地偏好 + 历史 / 收藏（均为本地数据，不依赖登录）
class AppSettings : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY qualityChanged)
    Q_PROPERTY(QString qualityName READ qualityName NOTIFY qualityChanged)
    Q_PROPERTY(bool danmakuEnabled READ danmakuEnabled WRITE setDanmakuEnabled NOTIFY danmakuEnabledChanged)
    Q_PROPERTY(qreal danmakuOpacity READ danmakuOpacity WRITE setDanmakuOpacity NOTIFY danmakuOpacityChanged)
    Q_PROPERTY(int danmakuFontSize READ danmakuFontSize WRITE setDanmakuFontSize NOTIFY danmakuFontSizeChanged)
    Q_PROPERTY(bool carMode READ carMode WRITE setCarMode NOTIFY carModeChanged)
    Q_PROPERTY(bool autoPlay READ autoPlay WRITE setAutoPlay NOTIFY autoPlayChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantList favorites READ favorites NOTIFY favoritesChanged)
    Q_PROPERTY(QStringList searchHistory READ searchHistory NOTIFY searchHistoryChanged)

public:
    explicit AppSettings(QObject *parent = nullptr);

    int quality() const { return m_quality; }
    void setQuality(int qn);
    QString qualityName() const;

    bool danmakuEnabled() const { return m_danmakuEnabled; }
    void setDanmakuEnabled(bool on);
    qreal danmakuOpacity() const { return m_danmakuOpacity; }
    void setDanmakuOpacity(qreal value);
    int danmakuFontSize() const { return m_danmakuFontSize; }
    void setDanmakuFontSize(int value);

    bool carMode() const { return m_carMode; }
    void setCarMode(bool on);
    bool autoPlay() const { return m_autoPlay; }
    void setAutoPlay(bool on);

    QVariantList history() const { return m_history; }
    QVariantList favorites() const { return m_favorites; }
    QStringList searchHistory() const { return m_searchHistory; }

    Q_INVOKABLE void pushSearchHistory(const QString &keyword);
    Q_INVOKABLE void clearSearchHistory();

    Q_INVOKABLE void addHistory(const QVariantMap &item);
    Q_INVOKABLE void removeHistory(const QString &bvid);
    Q_INVOKABLE void clearHistory();

    Q_INVOKABLE bool isFavorite(const QString &bvid) const;
    Q_INVOKABLE void toggleFavorite(const QVariantMap &item);
    Q_INVOKABLE void copyText(const QString &text) const;

signals:
    void qualityChanged();
    void danmakuEnabledChanged();
    void danmakuOpacityChanged();
    void danmakuFontSizeChanged();
    void carModeChanged();
    void autoPlayChanged();
    void historyChanged();
    void favoritesChanged();
    void searchHistoryChanged();

private:
    void loadJsonList(const QString &key, QVariantList &target);
    void saveJsonList(const QString &key, const QVariantList &list);

    int m_quality = 64;
    bool m_danmakuEnabled = true;
    qreal m_danmakuOpacity = 0.9;
    int m_danmakuFontSize = 18;
    bool m_carMode = false;
    bool m_autoPlay = true;
    QVariantList m_history;
    QVariantList m_favorites;
    QStringList m_searchHistory;
};
