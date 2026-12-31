#pragma once

#include <QHash>
#include <QObject>
#include <QThreadPool>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <memory>

#include "variantlistmodel.h"

class BiliClient;
class QFile;
class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;

// 视频下载
//
// 优先走 playurl 的 fnval=16 DASH：视频轨 + 音频轨分别下载，再由内置 FFmpeg
// stream copy 合并成 MP4（没有重新编码，速度接近拷贝）。没有 DASH 数据、
// 或当前构建没带 FFmpeg 时回退 fnval=1 的单文件 MP4 直链（durl）。
//
// 能力：多任务队列 + 并发上限、断点续传（.part + Range）、暂停/继续/重试、
// 分段（durl 多段）顺次追加、任务列表持久化（重启后变暂停态，可继续）。
//
// 官方同款的双列表：下载中的任务完成后自动移出队列，进入「已缓存」列表
// （m_cachedItems，可本地播放/删除），下载列表只保留排队/进行中/暂停/失败。
class DownloadManager : public QObject
{
    Q_OBJECT

    Q_PROPERTY(VariantListModel *tasks READ tasks CONSTANT)
    Q_PROPERTY(VariantListModel *cached READ cached CONSTANT)
    Q_PROPERTY(QString saveDir READ saveDir WRITE setSaveDir NOTIFY saveDirChanged)
    Q_PROPERTY(int maxConcurrent READ maxConcurrent WRITE setMaxConcurrent NOTIFY maxConcurrentChanged)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY statsChanged)
    Q_PROPERTY(int waitingCount READ waitingCount NOTIFY statsChanged)
    Q_PROPERTY(int doneCount READ doneCount NOTIFY statsChanged)
    Q_PROPERTY(QString cachedTotalText READ cachedTotalText NOTIFY statsChanged)
    Q_PROPERTY(QString defaultSaveDir READ defaultSaveDir CONSTANT)

public:
    explicit DownloadManager(BiliClient *client, QObject *parent = nullptr);
    ~DownloadManager() override;

    VariantListModel *tasks() { return &m_tasks; }
    VariantListModel *cached() { return &m_cached; }

    QString saveDir() const { return m_saveDir; }
    void setSaveDir(const QString &dir);

    int maxConcurrent() const { return m_maxConcurrent; }
    void setMaxConcurrent(int value);

    int activeCount() const;
    int waitingCount() const;
    int doneCount() const;

    // 「已缓存」列表（done 任务）聚合信息
    int cachedCount() const { return m_cachedItems.size(); }
    QString cachedTotalText() const;

    QString defaultSaveDir() const;

    // video 支持 { bvid, cid, title, cover, up, pageTitle }；
    // 缺 cid 时会先拉一次 view 补齐（首页/搜索卡片直接下载就靠这个）。
    Q_INVOKABLE void enqueue(const QVariantMap &video, int qn = 0);
    Q_INVOKABLE void enqueueBvid(const QString &bvid, int qn = 0);

    Q_INVOKABLE void pause(int row);
    Q_INVOKABLE void resume(int row);
    Q_INVOKABLE void cancel(int row);
    Q_INVOKABLE void retry(int row);
    Q_INVOKABLE void openFile(int row) const;
    Q_INVOKABLE void openFolder() const;
    Q_INVOKABLE void pauseAll();
    Q_INVOKABLE void resumeAll();
    Q_INVOKABLE bool hasTask(const QString &bvid, const QString &cid) const;

    // DASH 合并完成回调：由 MergeRunnable（匿名命名空间里的 QRunnable）在合并线程
    // 结束后投递回 GUI 线程调用。lambda 里访问不到 private 成员，所以这条必须公开；
    // 除下载管理器自己之外不要调用它。
    void onMergeFinished(const QString &id, quint64 token, const QString &output,
                         bool ok, const QString &error);

    // 「已缓存」列表操作：删除（可选连文件一起删）、清空、本地播放取路径
    Q_INVOKABLE void removeCached(int row, bool deleteFile = true);
    Q_INVOKABLE void clearCached(bool deleteFiles = true);
    Q_INVOKABLE QString cachedFile(int row) const;
    Q_INVOKABLE QString cachedBvid(int row) const;
    // 扫描保存目录，把索引里没有的 mp4 恢复成「已缓存」条目（防索引丢失），返回恢复数
    Q_INVOKABLE int scanSaved();

    Q_INVOKABLE QString sizeText(qint64 bytes) const;
    Q_INVOKABLE QString speedText(qint64 bytesPerSec) const;
    Q_INVOKABLE QString etaText(qint64 seconds) const;

signals:
    void saveDirChanged();
    void maxConcurrentChanged();
    void statsChanged();
    void notify(const QString &message);

private:
    struct Task {
        QString id;
        QString bvid;
        QString cid;
        QString title;
        QString cover;
        QString up;
        int qn = 64;
        QString quality;
        // queued / downloading / paused / done / error
        QString state = QStringLiteral("queued");
        qint64 received = 0;
        qint64 total = 0;
        qint64 speed = 0;
        qint64 doneBefore = 0;   // 已完成分段累计字节
        qint64 segReceived = 0;  // 当前分段已收字节
        qint64 lastReceived = 0; // 速度采样
        QString file;
        QString error;
        QStringList segments;    // durl 列表；DASH 时只有视频轨一条
        QVector<qint64> segSizes;
        int segIndex = 0;
        bool codeChecked = false;
        bool merging = false;           // 合并线程正在跑：此时禁止并发续传
        QString mergeTmp;               // 合并临时输出路径（每个 token 独立命名）

        bool dash = false;          // 是否走 DASH 双轨
        bool videoDone = false;     // DASH 视频轨已完整落盘
        QString audioUrl;           // DASH 音频轨直链
        qint64 audioSize = 0;
        qint64 audioReceived = 0;
        bool audioDone = false;

        QString partPath() const { return file + QStringLiteral(".part"); }
        QString audioPartPath() const { return file + QStringLiteral(".audio.part"); }
    };

    int rowOf(const QString &id) const;
    QVariantMap toMap(const Task &task) const;
    void refresh(const QString &id);
    void refreshAll();
    void rebuildModel();

    void startNext();
    void startTask(const QString &id);
    void resolveMeta(const QString &id);
    void resolveSegments(const QString &id, int fnval = 0);
    bool resolveDash(const QString &id, const QJsonObject &data, int qn = 0);
    void fetchSegment(const QString &id);
    void fetchAudio(const QString &id);
    void mergeDash(const QString &id);
    void finishTask(const QString &id); // 完成：移出队列进入「已缓存」列表
    void onSegmentFinished(const QString &id);
    void failTask(const QString &id, const QString &message);
    void stopTask(const QString &id);

    void tick();
    void save() const;
    void load();
    void applyHeaders(QNetworkRequest &request) const;
    QString uniqueFilePath(const QString &dir, const QString &base,
                           const QString &excludeId = QString()) const;
    QString baseFileName(const QString &title, const QString &bvid) const;
    static QString sanitize(const QString &name);

    BiliClient *m_client = nullptr;
    QNetworkAccessManager *m_nam = nullptr;
    QTimer *m_tick = nullptr;
    VariantListModel m_tasks;
    VariantListModel m_cached;
    QVector<Task> m_items;       // 队列：queued/downloading/paused/error
    QVector<Task> m_cachedItems; // 已缓存：state == done
    QHash<QString, QNetworkReply *> m_replies;
    QHash<QString, QFile *> m_files;
    QHash<QString, std::shared_ptr<std::atomic_bool>> m_mergeCancels;
    QHash<QString, quint64> m_mergeTokens;
    quint64 m_mergeSeq = 0;
    QThreadPool m_mergePool;

    QString m_saveDir;
    int m_maxConcurrent = 3;
    int m_seq = 0;
    int m_refreshCounter = 0;
    int m_saveCounter = 0;
};
