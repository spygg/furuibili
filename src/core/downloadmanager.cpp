#include "downloadmanager.h"

#include "biliclient.h"
#include "ffmpegmuxer.h"
#include "logger.h"

#include <algorithm>

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkCookieJar>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QDateTime>
#include <QRegularExpression>
#include <QRunnable>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#endif

namespace {

constexpr const char *kApiHome = "https://api.bilibili.com";
constexpr const char *kPlayUrlPath = "/x/player/playurl";
constexpr const char *kViewPath = "/x/web-interface/view";
constexpr int kTickMs = 700;

// 不仅检查目录能否创建，还实际写入小探针文件确认写权限（目录已存在时 mkpath 也可能对只读目录返回 true）
bool probeWritableDir(const QString &dir)
{
    if (dir.trimmed().isEmpty() || !QDir().mkpath(dir))
        return false;
    QFile probe(dir + QStringLiteral("/.bili_write_probe"));
    if (!probe.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    probe.write("ok", 2);
    probe.close();
    probe.remove();
    return true;
}

// DASH 合并是整段的 demux/remux + 磁盘 I/O，大视频可能耗时数秒到数分钟。
// 放在线程池里跑，避免卡住 GUI 线程（Android 上就是 ANR）。
class MergeRunnable : public QRunnable
{
public:
    MergeRunnable(QObject *context, QString id, quint64 token, QString video, QString audio,
                  QString tempOutput, QString finalOutput,
                  std::shared_ptr<std::atomic_bool> cancelFlag)
        : m_context(context) // 在 GUI 线程创建时立刻构造 QPointer，不在后台延迟构造
        , m_id(std::move(id))
        , m_token(token)
        , m_video(std::move(video))
        , m_audio(std::move(audio))
        , m_tempOutput(std::move(tempOutput))
        , m_output(std::move(finalOutput))
        , m_cancel(std::move(cancelFlag))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        const FfmpegMuxer::Result result =
            FfmpegMuxer::merge(m_video, m_audio, m_tempOutput, m_cancel);
        // 回投到创建者的事件循环，任务状态只在 GUI 线程改。
        // 注意：QRunnable 是 autoDelete，run() 返回后即销毁，lambda 只能按值捕获。
        // context 用 QPointer 兜住「合并还没结束用户就退出程序」的情况：
        // 管理器销毁后指针自动置空，迟到的回调变成空操作，而不是往野指针上投事件。
        const QPointer<QObject> context = m_context;
        if (!context)
            return;
        const QString id = m_id;
        const quint64 token = m_token;
        const QString output = m_output;
        QMetaObject::invokeMethod(context.data(),
                                  [context, id, token, output, ok = result.ok, error = result.error] {
                                      if (!context)
                                          return;
                                      if (auto *self = qobject_cast<DownloadManager *>(context.data()))
                                          self->onMergeFinished(id, token, output, ok, error);
                                  },
                                  Qt::QueuedConnection);
    }

private:
    QPointer<QObject> m_context;
    QString m_id;
    quint64 m_token = 0;
    QString m_video;
    QString m_audio;
    QString m_tempOutput;
    QString m_output;
    std::shared_ptr<std::atomic_bool> m_cancel;
};

} // namespace

DownloadManager::DownloadManager(BiliClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
{
    m_nam = new QNetworkAccessManager(this);
    m_mergePool.setMaxThreadCount(2);
    m_mergePool.setExpiryTimeout(30000);

    m_saveDir = QSettings()
                    .value(QStringLiteral("download/dir"), defaultSaveDir())
                    .toString();
    if (!probeWritableDir(m_saveDir)) {
        // 历史配置指向公共目录（如 Android 上的 /sdcard/Movies）不可写时自动回退
        const QString fallback = defaultSaveDir();
        if (probeWritableDir(fallback)) {
            m_saveDir = fallback;
            QSettings().setValue(QStringLiteral("download/dir"), m_saveDir);
        }
    }
    m_maxConcurrent = qBound(1, QSettings().value(QStringLiteral("download/concurrent"), 3).toInt(), 6);

    m_tick = new QTimer(this);
    m_tick->setInterval(kTickMs);
    connect(m_tick, &QTimer::timeout, this, &DownloadManager::tick);

    load();
    // 启动时未完成任务已被 load() 全部置为暂停（设计上不自动偷跑流量），
    // 不在此处自动 startNext()，避免与实际状态机矛盾。
}

DownloadManager::~DownloadManager()
{
    for (auto &flag : m_mergeCancels) {
        if (flag)
            flag->store(true);
    }
    m_mergePool.clear();
    m_mergePool.waitForDone(5000);
    m_mergeCancels.clear();
    for (auto it = m_replies.begin(); it != m_replies.end(); ++it) {
        if (it.value()) {
            it.value()->disconnect(this);
            it.value()->abort();
            it.value()->deleteLater();
        }
    }
    qDeleteAll(m_files);
    m_files.clear();
}

// ---------------------------------------------------------------- 基本信息 ----

QString DownloadManager::defaultSaveDir() const
{
#ifdef Q_OS_ANDROID
    // Android 11+ 分区存储后公共 Movies/Download 禁止裸文件路径写入；Android 10 及以下
    // 未授予 WRITE_EXTERNAL_STORAGE 时公共 Movies 同样不可写（QStandardPaths::MoviesLocation
    // 在 SDK<30 返回公共目录 /storage/emulated/0/Movies，实测 mkdir 失败）。
    // 统一使用应用专属外部目录 Android/data/<包名>/files/Movies：全版本免权限、不受分区存储限制。
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (context.isValid()) {
        const QJniObject dir = context.callMethod<QJniObject>(
            "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;",
            QJniObject::fromString(QStringLiteral("Movies")).object<jstring>());
        if (dir.isValid()) {
            const QString base = dir.callMethod<QString>("getAbsolutePath");
            if (!base.isEmpty())
                return base + QStringLiteral("/福瑞哔哩哔哩");
        }
    }
    // 外置存储不可用（如 SD 卡拔出）时退回内部私有 files 目录
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/downloads/福瑞哔哩哔哩");
#else
    QString base = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return base + QStringLiteral("/福瑞哔哩哔哩");
#endif
}

void DownloadManager::setSaveDir(const QString &dir)
{
    const QString clean = dir.trimmed();
    if (clean.isEmpty() || clean == m_saveDir)
        return;
    if (!probeWritableDir(clean)) {
        emit notify(QStringLiteral("保存目录不可写，仍使用：%1").arg(m_saveDir));
        return;
    }
    m_saveDir = clean;
    QSettings().setValue(QStringLiteral("download/dir"), m_saveDir);
    emit saveDirChanged();
}

void DownloadManager::setMaxConcurrent(int value)
{
    const int clamped = qBound(1, value, 6);
    if (clamped == m_maxConcurrent)
        return;
    m_maxConcurrent = clamped;
    QSettings().setValue(QStringLiteral("download/concurrent"), m_maxConcurrent);
    emit maxConcurrentChanged();
    startNext();
}

int DownloadManager::activeCount() const
{
    int n = 0;
    for (const Task &t : m_items)
        if (t.state == QLatin1String("downloading"))
            ++n;
    return n;
}

int DownloadManager::waitingCount() const
{
    int n = 0;
    for (const Task &t : m_items)
        if (t.state == QLatin1String("queued"))
            ++n;
    return n;
}

int DownloadManager::doneCount() const
{
    return m_cachedItems.size();
}

QString DownloadManager::cachedTotalText() const
{
    // 只读已缓存的体积字段：这里会被 QML 绑定反复求值，不能每次 stat 文件
    qint64 total = 0;
    for (const Task &t : m_cachedItems)
        total += qMax<qint64>(0, t.total);
    return total > 0 ? sizeText(total) : QStringLiteral("0 B");
}

// UA / Referer 是 CDN 防盗链的硬要求；登录 Cookie 手动拼，避免与主客户端
// 抢同一个 cookieJar 的所有权（QNetworkAccessManager::setCookieJar 会改 parent）
void DownloadManager::applyHeaders(QNetworkRequest &request) const
{
    if (!m_client)
        return;
    m_client->prepareRequest(request);

    QStringList cookies;
    for (const char *name : {"SESSDATA", "bili_jct", "DedeUserID"}) {
        const QString value = m_client->cookieValue(QString::fromLatin1(name));
        if (!value.isEmpty())
            cookies.append(QString::fromLatin1(name) + QLatin1Char('=') + value);
    }
    if (!cookies.isEmpty())
        request.setRawHeader("Cookie", cookies.join(QStringLiteral("; ")).toUtf8());
}

// ---------------------------------------------------------------- 模型映射 ----

QVariantMap DownloadManager::toMap(const Task &task) const
{
    QVariantMap map;
    map.insert(QStringLiteral("id"), task.id);
    map.insert(QStringLiteral("bvid"), task.bvid);
    map.insert(QStringLiteral("cid"), task.cid);
    map.insert(QStringLiteral("title"), task.title);
    map.insert(QStringLiteral("cover"), task.cover);
    map.insert(QStringLiteral("up"), task.up);
    map.insert(QStringLiteral("qn"), task.qn);
    map.insert(QStringLiteral("quality"), task.quality);
    map.insert(QStringLiteral("state"), task.state);
    map.insert(QStringLiteral("merging"), task.merging);
    map.insert(QStringLiteral("received"), task.received);
    map.insert(QStringLiteral("total"), task.total);
    map.insert(QStringLiteral("speed"), task.speed);
    map.insert(QStringLiteral("sizeText"), sizeText(task.received));
    map.insert(QStringLiteral("totalText"), task.total > 0 ? sizeText(task.total) : QStringLiteral("--"));
    map.insert(QStringLiteral("speedText"), task.state == QLatin1String("downloading")
                                                ? speedText(task.speed)
                                                : QString());
    map.insert(QStringLiteral("etaText"), etaText(task.speed > 0 && task.total > task.received
                                                      ? (task.total - task.received) / task.speed
                                                      : -1));
    map.insert(QStringLiteral("progress"),
               task.total > 0 ? qBound(0.0, double(task.received) / double(task.total), 1.0) : 0.0);
    map.insert(QStringLiteral("file"), task.file);
    map.insert(QStringLiteral("fileName"), QFileInfo(task.file).fileName());
    map.insert(QStringLiteral("error"), task.error);
    return map;
}

int DownloadManager::rowOf(const QString &id) const
{
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).id == id)
            return i;
    return -1;
}

void DownloadManager::refresh(const QString &id)
{
    const int row = rowOf(id);
    if (row < 0)
        return;
    m_tasks.updateItem(row, toMap(m_items.at(row)));
}

void DownloadManager::refreshAll()
{
    QVariantList list;
    list.reserve(m_items.size());
    for (const Task &t : m_items)
        list.append(toMap(t));
    m_tasks.setItems(list);

    QVariantList cached;
    cached.reserve(m_cachedItems.size());
    for (const Task &t : m_cachedItems)
        cached.append(toMap(t));
    m_cached.setItems(cached);
}

void DownloadManager::rebuildModel()
{
    refreshAll();
    emit statsChanged();
}

// ---------------------------------------------------------------- 任务操作 ----

QString DownloadManager::sanitize(const QString &name)
{
    QString s = name;
    s.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\r\\n\\t]")), QStringLiteral(" "));
    s = s.simplified();
    if (s.size() > 78)
        s = s.left(78);
    if (s.isEmpty())
        s = QStringLiteral("video");
    return s;
}

QString DownloadManager::baseFileName(const QString &title, const QString &bvid) const
{
    const QString suffix = QStringLiteral(" [%1]").arg(bvid);
    QString name = sanitize(title);
    // 保留尾部 BV 号完整，超长标题截标题而不是截掉 BV（scanSaved 依赖该格式）。
    const int maxTitle = qMax(1, 78 - suffix.size());
    if (name.size() > maxTitle)
        name = name.left(maxTitle);
    return name + suffix;
}

QString DownloadManager::uniqueFilePath(const QString &dir, const QString &base,
                                        const QString &excludeId) const
{
    auto inUse = [&](const QString &path) {
        for (const Task &t : m_items)
            if (t.id != excludeId && t.file == path)
                return true;
        for (const Task &t : m_cachedItems)
            if (t.file == path)
                return true;
        return false;
    };
    const QString root = dir + QLatin1Char('/');
    QString path = root + base + QStringLiteral(".mp4");
    int n = 2;
    while (inUse(path) || QFile::exists(path) || QFile::exists(path + QStringLiteral(".part"))
           || QFile::exists(path + QStringLiteral(".audio.part"))) {
        path = root + base + QStringLiteral(" (%1).mp4").arg(n++);
    }
    return path;
}

bool DownloadManager::hasTask(const QString &bvid, const QString &cid) const
{
    auto hit = [&](const Task &t) {
        if (t.bvid != bvid)
            return false;
        if (!cid.isEmpty() && t.cid != cid)
            return false;
        return t.state != QLatin1String("error");
    };
    return std::any_of(m_items.cbegin(), m_items.cend(), hit)
           || std::any_of(m_cachedItems.cbegin(), m_cachedItems.cend(), hit);
}

void DownloadManager::enqueue(const QVariantMap &video, int qn)
{
    const QString bvid = video.value(QStringLiteral("bvid")).toString();
    if (bvid.isEmpty())
        return;

    QString cid = video.value(QStringLiteral("cid")).toString();
    const QString title = video.value(QStringLiteral("title")).toString();
    const QString pageTitle = video.value(QStringLiteral("pageTitle")).toString();

    if (hasTask(bvid, cid)) {
        // 区分提示：已缓存的（下载完成）与还在队列里的
        const bool cachedOnly = std::none_of(m_items.cbegin(), m_items.cend(), [&](const Task &t) {
            return t.bvid == bvid && (cid.isEmpty() || t.cid == cid)
                   && t.state != QLatin1String("error");
        });
        emit notify(cachedOnly ? QStringLiteral("该视频已缓存，可在「已缓存」列表查看")
                               : QStringLiteral("该视频已在下载列表中"));
        return;
    }

    Task task;
    task.bvid = bvid;
    task.cid = cid;
    task.title = title.isEmpty() ? bvid : title;
    if (!pageTitle.isEmpty() && pageTitle != task.title)
        task.title = task.title + QStringLiteral(" · ") + pageTitle;
    task.cover = video.value(QStringLiteral("cover")).toString();
    task.up = video.value(QStringLiteral("up")).toString();
    task.qn = qn > 0 ? qn : 64;
    task.quality = video.value(QStringLiteral("quality")).toString();
    task.id = cid.isEmpty() ? QStringLiteral("%1_%2").arg(bvid).arg(++m_seq)
                            : QStringLiteral("%1_%2").arg(bvid, cid);
    // error 态旧任务允许重下，其 id 与新任务相同：加序号后缀确保行 id 唯一
    while (rowOf(task.id) >= 0)
        task.id = QStringLiteral("%1_%2_%3").arg(bvid).arg(cid).arg(++m_seq);
    task.state = QStringLiteral("queued");

    if (!probeWritableDir(m_saveDir)) {
        const QString fallback = defaultSaveDir();
        if (probeWritableDir(fallback)) {
            m_saveDir = fallback;
            QSettings().setValue(QStringLiteral("download/dir"), m_saveDir);
            emit saveDirChanged();
        }
    }
    task.file = uniqueFilePath(m_saveDir, baseFileName(task.title, bvid));

    m_items.append(task);
    rebuildModel();
    save();
    emit notify(QStringLiteral("已加入下载：%1").arg(task.title));
    startNext();
}

void DownloadManager::enqueueBvid(const QString &bvid, int qn)
{
    if (bvid.trimmed().isEmpty())
        return;
    QVariantMap video;
    video.insert(QStringLiteral("bvid"), bvid.trimmed());
    enqueue(video, qn);
}

void DownloadManager::pause(int row)
{
    if (row < 0 || row >= m_items.size())
        return;
    const QString id = m_items.at(row).id;
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task &t = m_items[at];
    if (t.state != QLatin1String("downloading") && t.state != QLatin1String("queued"))
        return;

    t.state = QLatin1String("paused");
    t.speed = 0;
    // 合并中的任务：通知合并线程尽快中断（输出在 .merge.tmp，不影响 .part 续传分片），
    // 等 onMergeFinished 真正退出后再允许恢复下载。
    if (t.merging) {
        auto it = m_mergeCancels.constFind(id);
        if (it != m_mergeCancels.constEnd() && it.value())
            it.value()->store(true);
    }
    stopTask(id);
    refresh(id);
    emit statsChanged();
    save();
    startNext();
}

void DownloadManager::resume(int row)
{
    if (row < 0 || row >= m_items.size())
        return;
    const QString id = m_items.at(row).id;
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task &t = m_items[at];
    if (t.state != QLatin1String("paused") && t.state != QLatin1String("error"))
        return;

    // 合并线程尚未退出时只排队，onMergeFinished 收尾后会 startNext 拉起，
    // 避免新旧下载同时写同一个 .part。
    t.state = QLatin1String("queued");
    t.error.clear();
    refresh(id);
    emit statsChanged();
    save();
    startNext();
}

void DownloadManager::retry(int row)
{
    resume(row);
}

void DownloadManager::cancel(int row)
{
    if (row < 0 || row >= m_items.size())
        return;
    const QString id = m_items.at(row).id;
    const int at = rowOf(id);
    if (at < 0)
        return;

    auto it = m_mergeCancels.constFind(id);
    if (it != m_mergeCancels.constEnd() && it.value())
        it.value()->store(true);
    const QString part = m_items.at(at).partPath();
    const QString audioPart = m_items.at(at).audioPartPath();
    QString tmpOut = m_items.at(at).mergeTmp;
    if (tmpOut.isEmpty()) {
        const quint64 token = m_mergeTokens.value(id);
        if (token > 0)
            tmpOut = m_items.at(at).file + QStringLiteral(".merge-%1.tmp").arg(token);
    }
    stopTask(id);
    m_mergeCancels.remove(id);
    m_mergeTokens.remove(id);
    m_items.removeAt(at);
    QFile::remove(part);
    QFile::remove(audioPart);
    if (!tmpOut.isEmpty())
        QFile::remove(tmpOut);
    rebuildModel();
    save();
    startNext();
}

void DownloadManager::pauseAll()
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].state == QLatin1String("downloading")
            || m_items[i].state == QLatin1String("queued")) {
            m_items[i].state = QLatin1String("paused");
            m_items[i].speed = 0;
            if (m_items[i].merging) {
                auto it = m_mergeCancels.constFind(m_items[i].id);
                if (it != m_mergeCancels.constEnd() && it.value())
                    it.value()->store(true);
            }
            stopTask(m_items.at(i).id);
        }
    }
    rebuildModel();
    save();
}

void DownloadManager::resumeAll()
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].state == QLatin1String("paused"))
            m_items[i].state = QLatin1String("queued");
    }
    rebuildModel();
    save();
    startNext();
}

void DownloadManager::removeCached(int row, bool deleteFile)
{
    if (row < 0 || row >= m_cachedItems.size())
        return;
    const Task task = m_cachedItems.at(row);
    m_cachedItems.removeAt(row);
    if (deleteFile)
        QFile::remove(task.file);
    rebuildModel();
    save();
    emit notify(deleteFile ? QStringLiteral("已删除缓存：%1").arg(task.title)
                           : QStringLiteral("已从列表移除：%1").arg(task.title));
}

void DownloadManager::clearCached(bool deleteFiles)
{
    if (m_cachedItems.isEmpty())
        return;
    if (deleteFiles) {
        for (const Task &t : m_cachedItems)
            QFile::remove(t.file);
    }
    m_cachedItems.clear();
    rebuildModel();
    save();
    emit notify(deleteFiles ? QStringLiteral("已清空全部缓存") : QStringLiteral("已清空缓存列表"));
}

QString DownloadManager::cachedFile(int row) const
{
    if (row < 0 || row >= m_cachedItems.size())
        return QString();
    return m_cachedItems.at(row).file;
}

QString DownloadManager::cachedBvid(int row) const
{
    if (row < 0 || row >= m_cachedItems.size())
        return QString();
    return m_cachedItems.at(row).bvid;
}

void DownloadManager::openFile(int row) const
{
    if (row < 0 || row >= m_cachedItems.size())
        return;
    const Task &t = m_cachedItems.at(row);
    if (!QFile::exists(t.file))
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(t.file));
}

void DownloadManager::openFolder() const
{
    QDir().mkpath(m_saveDir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_saveDir));
}

// ---------------------------------------------------------------- 下载调度 ----

void DownloadManager::startNext()
{
    int active = activeCount();
    for (int i = 0; i < m_items.size() && active < m_maxConcurrent; ++i) {
        if (m_items.at(i).state != QLatin1String("queued") || m_items.at(i).merging)
            continue;
        const QString id = m_items.at(i).id;
        startTask(id);
        ++active;
    }
    if (active > 0 && !m_tick->isActive())
        m_tick->start();
}

void DownloadManager::startTask(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;

    Task &t = m_items[at];
    if (t.merging)
        return;
    t.state = QLatin1String("downloading");
    t.error.clear();
    t.speed = 0;
    t.lastReceived = t.received;
    refresh(id);
    emit statsChanged();

    if (t.cid.isEmpty()) {
        resolveMeta(id);
        return;
    }
    resolveSegments(id);
}

// 只有 bvid（首页 / 搜索卡片）时先补 cid 与元信息
void DownloadManager::resolveMeta(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    if (!m_client) {
        failTask(id, QStringLiteral("客户端未就绪，无法解析视频信息"));
        return;
    }

    QUrlQuery query;
    query.addQueryItem(QStringLiteral("bvid"), m_items.at(at).bvid);
    QNetworkRequest request(QUrl(QString::fromLatin1(kApiHome) + QString::fromLatin1(kViewPath)
                                 + QLatin1Char('?') + query.toString(QUrl::FullyEncoded)));
    applyHeaders(request);

    QNetworkReply *reply = m_nam->get(request);
    m_replies.insert(id, reply); // 注册以便暂停/取消时能 abort
    connect(reply, &QNetworkReply::finished, this, [this, reply, id] {
        if (m_replies.value(id) == reply)
            m_replies.remove(id);
        reply->deleteLater();
        const int at = rowOf(id);
        if (at < 0 || m_items.at(at).state != QLatin1String("downloading"))
            return; // 期间被暂停/取消，迟到的响应不再改动任务

        const QByteArray body = reply->readAll();
        const QJsonObject doc = QJsonDocument::fromJson(body).object();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonArray pages = data.value(QStringLiteral("pages")).toArray();
        const int apiCode = doc.value(QStringLiteral("code")).toInt();

        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }
        if (apiCode != 0 || pages.isEmpty()) {
            failTask(id, apiCode != 0 ? QStringLiteral("接口返回异常（code=%1）").arg(apiCode)
                                      : QStringLiteral("拿不到视频分P信息"));
            return;
        }

        Task &task = m_items[at];
        task.cid = QString::number(pages.first().toObject().value(QStringLiteral("cid")).toVariant().toLongLong());
        if (task.title.isEmpty() || task.title == task.bvid)
            task.title = data.value(QStringLiteral("title")).toString(task.bvid);
        if (task.cover.isEmpty())
            task.cover = data.value(QStringLiteral("pic")).toString();
        if (task.up.isEmpty())
            task.up = data.value(QStringLiteral("owner")).toObject()
                          .value(QStringLiteral("name")).toString();
        // cid 拿到后补一个稳定的 id，避免同一视频重复入队
        const QString stableId = QStringLiteral("%1_%2").arg(task.bvid, task.cid);
        if (rowOf(stableId) < 0)
            task.id = stableId;

        QDir().mkpath(m_saveDir);
        // 标题到位后重算文件名（此时还没开始写 .part，改名是安全的）
        if (task.file.isEmpty() || !QFile::exists(task.partPath()))
            task.file = uniqueFilePath(m_saveDir, baseFileName(task.title, task.bvid), task.id);
        refresh(task.id);
        resolveSegments(task.id);
    });
}

void DownloadManager::resolveSegments(const QString &id, int fnval)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    if (!m_client) {
        failTask(id, QStringLiteral("客户端未就绪，无法解析播放地址"));
        return;
    }
    // 有 FFmpeg 就先要 DASH 双轨（高码率档只有 DASH），否则直接走单文件。
    if (fnval == 0)
        fnval = FfmpegMuxer::available() ? 16 : 1;

    const Task snapshot = m_items.at(at);
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("bvid"), snapshot.bvid);
    query.addQueryItem(QStringLiteral("cid"), snapshot.cid);
    query.addQueryItem(QStringLiteral("qn"), QString::number(snapshot.qn));
    query.addQueryItem(QStringLiteral("fnval"), QString::number(fnval));
    query.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
    query.addQueryItem(QStringLiteral("fourk"), QStringLiteral("1"));
    query.addQueryItem(QStringLiteral("high_quality"), QStringLiteral("1"));

    QNetworkRequest request(QUrl(QString::fromLatin1(kApiHome) + QString::fromLatin1(kPlayUrlPath)
                                 + QLatin1Char('?') + query.toString(QUrl::FullyEncoded)));
    applyHeaders(request);

    QNetworkReply *reply = m_nam->get(request);
    m_replies.insert(id, reply); // 注册以便暂停/取消时能 abort
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, id, qn = snapshot.qn, fnval] {
        if (m_replies.value(id) == reply)
            m_replies.remove(id);
        reply->deleteLater();
        const int at = rowOf(id);
        if (at < 0 || m_items.at(at).state != QLatin1String("downloading"))
            return; // 期间被暂停/取消，迟到的响应不再启动下载

        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const int code = doc.value(QStringLiteral("code")).toInt();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();

        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }
        if (code != 0) {
            failTask(id, code == -404 ? QStringLiteral("视频不存在或已下架")
                                      : QStringLiteral("接口返回异常（code=%1）").arg(code));
            return;
        }

        if (fnval == 16) {
            if (resolveDash(id, data, qn))
                return; // 已设置双轨并开始下载
            // 会员/老视频没有 dash 数据：回退单文件 MP4
            Logger::write(QStringLiteral("D"),
                          QStringLiteral("[download] %1 无 DASH 数据，回退 durl").arg(id));
            resolveSegments(id, 1);
            return;
        }

        const QJsonArray durl = data.value(QStringLiteral("durl")).toArray();
        if (durl.isEmpty()) {
            failTask(id, QStringLiteral("接口既没有 DASH 也没有 MP4 直链"));
            return;
        }

        Task &task = m_items[at];
        const bool wasDash = task.dash;
        task.dash = false;
        task.videoDone = false;
        task.audioUrl.clear();
        task.audioSize = 0;
        task.audioReceived = 0;
        task.audioDone = false;
        task.merging = false;
        task.mergeTmp.clear();
        m_mergeTokens.remove(id);
        if (wasDash) {
            // 之前是 DASH 轨，.part 是纯视频流而不是单文件 MP4，不能接着当 durl 续传
            QFile::remove(task.partPath());
            QFile::remove(task.audioPartPath());
        }
        task.segments.clear();
        task.segSizes.clear();
        task.segIndex = 0;
        task.segReceived = 0;
        task.doneBefore = 0;
        task.codeChecked = false;

        const int quality = data.value(QStringLiteral("quality")).toInt(qn);
        const QJsonArray acceptQuality = data.value(QStringLiteral("accept_quality")).toArray();
        const QJsonArray descriptions = data.value(QStringLiteral("accept_description")).toArray();
        for (int i = 0; i < acceptQuality.size(); ++i) {
            if (acceptQuality.at(i).toInt() == quality) {
                task.quality = descriptions.at(i).toString();
                break;
            }
        }
        if (task.quality.isEmpty())
            task.quality = QStringLiteral("QN %1").arg(quality);
        task.qn = quality;

        qint64 total = 0;
        for (int i = 0; i < durl.size(); ++i) {
            const QJsonObject seg = durl.at(i).toObject();
            task.segments.append(seg.value(QStringLiteral("url")).toString());
            const qint64 size = seg.value(QStringLiteral("size")).toVariant().toLongLong();
            task.segSizes.append(size);
            total += size;
        }
        task.total = total;

        // 断点续传：按已有 .part 体积定位到具体分段与偏移
        const qint64 partSize = QFileInfo(task.partPath()).size();
        if (partSize > 0 && total > 0) {
            qint64 base = 0;
            int index = 0;
            for (int i = 0; i < task.segSizes.size(); ++i) {
                const qint64 size = task.segSizes.at(i);
                if (size > 0 && partSize >= base + size) {
                    base += size;
                    index = i + 1;
                } else {
                    break;
                }
            }
            if (partSize > total || base < 0 || base > partSize) {
                // .part 异常大于服务端分段总长：丢弃重下，避免越界 Range(416)
                QFile::remove(task.partPath());
                task.segIndex = 0;
                task.doneBefore = 0;
                task.segReceived = 0;
                task.received = 0;
            } else {
                task.segIndex = index;
                task.doneBefore = base;
                if (index >= task.segments.size()) {
                    // .part 已完整覆盖所有分段：直接走落盘完成流程，不再发越界 Range
                    task.segReceived = 0;
                    task.received = partSize;
                    refresh(id);
                    onSegmentFinished(id);
                    return;
                }
                task.segReceived = qMax<qint64>(0, partSize - base);
                task.received = partSize;
            }
        } else {
            task.received = 0;
        }

        refresh(id);
        fetchSegment(id);
    });
}

bool DownloadManager::resolveDash(const QString &id, const QJsonObject &data, int qn)
{
    const QJsonObject dash = data.value(QStringLiteral("dash")).toObject();
    const QJsonArray videos = dash.value(QStringLiteral("video")).toArray();
    const QJsonArray audios = dash.value(QStringLiteral("audio")).toArray();
    if (videos.isEmpty() || audios.isEmpty())
        return false;

    auto pickUrl = [](const QJsonObject &o) {
        QString u = o.value(QStringLiteral("baseUrl")).toString();
        if (u.isEmpty())
            u = o.value(QStringLiteral("base_url")).toString();
        if (u.isEmpty()) {
            QJsonArray backup = o.value(QStringLiteral("backupUrl")).toArray();
            if (backup.isEmpty())
                backup = o.value(QStringLiteral("backup_url")).toArray();
            if (!backup.isEmpty())
                u = backup.first().toString();
        }
        return u;
    };

    // 视频轨：优先与请求画质一致的档位，其次带宽最大的；音频轨取带宽最大。
    QJsonObject bestVideo;
    int bestScore = -1;
    for (const QJsonValue &v : videos) {
        const QJsonObject o = v.toObject();
        if (pickUrl(o).isEmpty())
            continue;
        const int score = (o.value(QStringLiteral("id")).toInt() == qn ? 1 << 24 : 0)
                          + o.value(QStringLiteral("bandwidth")).toInt();
        if (score > bestScore) {
            bestScore = score;
            bestVideo = o;
        }
    }
    QJsonObject bestAudio;
    int bestAudioBw = -1;
    for (const QJsonValue &v : audios) {
        const QJsonObject o = v.toObject();
        const int bw = o.value(QStringLiteral("bandwidth")).toInt();
        if (!pickUrl(o).isEmpty() && bw > bestAudioBw) {
            bestAudioBw = bw;
            bestAudio = o;
        }
    }
    if (bestVideo.isEmpty() || bestAudio.isEmpty())
        return false;

    // DASH 响应只有 bandwidth 没有 size，进度条用「带宽 × 时长」估算；
    // 实际完成判断以本地字节为准，不拿估算值做严格校验。
    const double seconds = data.value(QStringLiteral("timelength")).toDouble() / 1000.0;
    auto estimate = [seconds](const QJsonObject &o) -> qint64 {
        return qint64(o.value(QStringLiteral("bandwidth")).toDouble() * seconds / 8.0);
    };

    const int at = rowOf(id);
    if (at < 0)
        return false;
    Task &task = m_items[at];
    const bool wasDash = task.dash;
    const qint64 audioPartSize = QFileInfo(task.audioPartPath()).size();
    const bool prevVideoDone = task.videoDone;
    const bool prevAudioDone = task.audioDone;

    if (!wasDash) {
        task.videoDone = false;
        task.audioDone = false;
        task.merging = false;
        task.mergeTmp.clear();
        m_mergeTokens.remove(id);
    }
    task.dash = true;
    task.segments = QStringList{pickUrl(bestVideo)};
    task.segSizes = QVector<qint64>{estimate(bestVideo)};
    task.audioUrl = pickUrl(bestAudio);
    task.audioSize = estimate(bestAudio);
    task.audioReceived = 0;
    task.audioDone = wasDash && prevAudioDone;
    task.videoDone = wasDash && prevVideoDone;
    task.segIndex = 0;
    task.segReceived = 0;
    task.doneBefore = 0;
    task.codeChecked = false;

    const int chosenQn = bestVideo.value(QStringLiteral("id")).toInt(qn);
    const QJsonArray acceptQuality = data.value(QStringLiteral("accept_quality")).toArray();
    const QJsonArray descriptions = data.value(QStringLiteral("accept_description")).toArray();
    for (int i = 0; i < acceptQuality.size(); ++i) {
        if (acceptQuality.at(i).toInt() == chosenQn) {
            task.quality = descriptions.at(i).toString();
            break;
        }
    }
    if (task.quality.isEmpty())
        task.quality = QStringLiteral("QN %1").arg(chosenQn);
    task.qn = chosenQn;
    task.total = task.segSizes.first() + task.audioSize;

    // 断点续传：按已有 .part 体积定位视频/音频轨偏移与阶段
    const qint64 partSize = QFileInfo(task.partPath()).size();
    if (wasDash) {
        if (task.videoDone && partSize <= 0)
            task.videoDone = false;
        if (task.audioDone && audioPartSize <= 0)
            task.audioDone = false;
        task.segReceived = partSize;
        task.audioReceived = audioPartSize;
        task.received = partSize + audioPartSize;
    } else {
        // 单文件链路留下的 .part 是完整 MP4，不能当视频轨续传
        if (partSize > 0)
            QFile::remove(task.partPath());
        if (audioPartSize > 0)
            QFile::remove(task.audioPartPath());
        task.audioReceived = 0;
        task.videoDone = false;
        task.audioDone = false;
        task.received = 0;
    }

    Logger::write(QStringLiteral("D"),
                  QStringLiteral("[download] DASH 就绪：%1 视频 qn=%2 音频 %3 bps")
                      .arg(id).arg(chosenQn).arg(bestAudioBw));
    refresh(id);
    if (task.videoDone && task.audioDone) {
        // 上次两轨都下完但合并未完成（或中断）：直接重新合并
        mergeDash(id);
        return true;
    }
    if (task.videoDone) {
        fetchAudio(id);
        return true;
    }
    fetchSegment(id);
    return true;
}

void DownloadManager::fetchSegment(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task &task = m_items[at];
    if (task.segIndex >= task.segments.size()) {
        onSegmentFinished(id);
        return;
    }

    const QString url = task.segments.at(task.segIndex);
    if (url.isEmpty()) {
        failTask(id, QStringLiteral("直链为空，可能是会员/付费视频"));
        return;
    }

    QNetworkRequest request{QUrl(url)};
    applyHeaders(request);
    if (task.segReceived > 0) {
        request.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(task.segReceived)
                                         + QByteArray("-"));
    }

    if (QFile *old = m_files.take(id)) {
        old->close();
        delete old;
    }

    auto *file = new QFile(task.partPath());
    if (!file->open(QIODevice::ReadWrite)) {
        const QString reason = file->errorString();
        delete file;
        failTask(id, QStringLiteral("无法写入文件：%1").arg(reason));
        return;
    }
    m_files.insert(id, file);

    task.codeChecked = false;

    QNetworkReply *reply = m_nam->get(request);
    reply->setReadBufferSize(64 * 1024);
    m_replies.insert(id, reply);
    auto consume = [this, reply, id] {
        const int row = rowOf(id);
        QFile *f = m_files.value(id);
        if (row < 0 || !f || m_items.at(row).state != QLatin1String("downloading"))
            return;
        Task &t = m_items[row];

        if (!t.codeChecked) {
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code == 416)
                return; // 交给 finished 的 416 分支处理
            if (code != 200 && code != 206) {
                reply->setProperty("furui_http_error",
                                   QStringLiteral("HTTP %1").arg(code > 0 ? code : 0));
                reply->abort();
                return;
            }
            t.codeChecked = true;
            // 服务器忽略 Range 返回 200：当前分段从头写，之前的段保持不动
            if (code == 200 && t.segReceived > 0)
                t.segReceived = 0;
            const qint64 offset = t.doneBefore + t.segReceived;
            if (offset == 0 || code == 200) {
                if (!f->resize(offset)) {
                    reply->setProperty("furui_io_error",
                                       QStringLiteral("准备写入文件失败：%1").arg(f->errorString()));
                    reply->abort();
                    return;
                }
            }
            if (!f->seek(offset)) {
                reply->setProperty("furui_io_error",
                                   QStringLiteral("定位写入位置失败：%1").arg(f->errorString()));
                reply->abort();
                return;
            }
        }

        while (reply->bytesAvailable() > 0) {
            const QByteArray chunk = reply->read(64 * 1024);
            if (chunk.isEmpty())
                break;
            if (f->write(chunk) != chunk.size()) {
                reply->setProperty("furui_io_error",
                                   QStringLiteral("写入文件失败：%1").arg(f->errorString()));
                reply->abort();
                return;
            }
            t.segReceived += chunk.size();
            t.received = t.doneBefore + t.segReceived;
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, consume);

    connect(reply, &QNetworkReply::finished, this, [this, reply, id, consume] {
        if (m_replies.value(id) == reply)
            m_replies.remove(id);
        reply->deleteLater();

        const int row = rowOf(id);
        if (row < 0)
            return;
        // 暂停 / 取消会先改状态并 abort，这里的取消错误忽略即可
        if (m_items.at(row).state != QLatin1String("downloading"))
            return;

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (httpCode == 416 && m_items.at(row).segReceived > 0) {
            // 服务端判定 Range 起点超出末尾：说明本地已有字节已覆盖该分段末尾，
            // 关闭文件推进到下一段（最后一段则直接进入 onSegmentFinished 落盘）。
            if (QFile *file = m_files.take(id)) {
                file->close();
                delete file;
            }
            Task &task = m_items[row];
            task.doneBefore += task.segReceived;
            task.segReceived = 0;
            task.segIndex += 1;
            task.codeChecked = false;
            task.received = task.doneBefore;
            refresh(id);
            if (task.segIndex < task.segments.size())
                fetchSegment(id);
            else
                onSegmentFinished(id);
            return;
        }

        const QString httpErr = reply->property("furui_http_error").toString();
        const QString ioErr = reply->property("furui_io_error").toString();
        if (!httpErr.isEmpty() || !ioErr.isEmpty()) {
            failTask(id, !httpErr.isEmpty() ? httpErr : ioErr);
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }
        if (reply->bytesAvailable() > 0)
            consume();
        if (!reply->property("furui_io_error").toString().isEmpty()) {
            failTask(id, reply->property("furui_io_error").toString());
            return;
        }
        if (httpCode != 200 && httpCode != 206) {
            failTask(id, QStringLiteral("HTTP %1").arg(httpCode > 0 ? httpCode : 0));
            return;
        }

        if (QFile *f = m_files.value(id)) {
            if (!f->flush()) {
                const QString reason = f->errorString();
                f->close();
                delete f;
                m_files.remove(id);
                failTask(id, QStringLiteral("写入文件失败：%1").arg(reason));
                return;
            }
            f->close();
            delete f;
            m_files.remove(id);
        }

        Task &task = m_items[row];
        task.doneBefore += task.segReceived;
        task.segReceived = 0;
        task.segIndex += 1;
        task.codeChecked = false;
        refresh(id);

        if (task.segIndex < task.segments.size()) {
            fetchSegment(id);
        } else {
            onSegmentFinished(id);
        }
    });
}

void DownloadManager::onSegmentFinished(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;

    Task &task = m_items[at];
    if (QFile *file = m_files.take(id)) {
        file->close();
        delete file;
    }

    const QString part = task.partPath();
    const qint64 partSize = QFileInfo(part).size();
    if (task.dash) {
        // 视频轨已写完，接着下载音频轨；DASH 的 total 含两路，不能在这里校验。
        if (partSize <= 0) {
            failTask(id, QStringLiteral("视频轨为空"));
            return;
        }
        task.videoDone = true;
        task.received = partSize + task.audioReceived;
        refresh(id);
        save(); // 立即持久化阶段标记，避免重启后把已完成的视频轨当成半截重下
        if (!task.audioDone) {
            fetchAudio(id);
            return;
        }
        // 两轨都已完成：进入后台合并
        mergeDash(id);
        return;
    }
    if (task.total > 0 && partSize < task.total) {
        task.received = partSize;
        failTask(id, QStringLiteral("文件不完整（%1 / %2），可点重试续传")
                         .arg(sizeText(partSize), sizeText(task.total)));
        return;
    }
    if (task.total > 0 && partSize > task.total) {
        // 去掉历史重复追加的尾巴，保留期望长度
        QFile trim(part);
        if (trim.open(QIODevice::ReadWrite) && trim.size() > task.total)
            trim.resize(task.total);
        trim.close();
    }

    QFile::remove(task.file);
    if (!QFile::rename(part, task.file)) {
        failTask(id, QStringLiteral("重命名失败，请检查目录权限"));
        return;
    }

    task.state = QLatin1String("done");
    task.speed = 0;
    task.received = task.total > 0 ? task.total : partSize;
    task.total = task.received;
    finishTask(id);
}

void DownloadManager::finishTask(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task task = m_items.at(at);
    m_items.removeAt(at);
    m_cachedItems.append(task);
    rebuildModel();
    emit notify(QStringLiteral("下载完成：%1").arg(QFileInfo(task.file).fileName()));
    save();
    startNext();
}

void DownloadManager::fetchAudio(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task &task = m_items[at];
    if (task.audioUrl.isEmpty()) {
        failTask(id, QStringLiteral("音频直链为空"));
        return;
    }

    QNetworkRequest request{QUrl(task.audioUrl)};
    applyHeaders(request);
    if (task.audioReceived > 0) {
        request.setRawHeader("Range", QByteArray("bytes=")
                                          + QByteArray::number(task.audioReceived)
                                          + QByteArray("-"));
    }

    auto *file = new QFile(task.audioPartPath());
    if (!file->open(QIODevice::ReadWrite)) {
        const QString reason = file->errorString();
        delete file;
        failTask(id, QStringLiteral("无法写入音频文件：%1").arg(reason));
        return;
    }
    m_files.insert(id, file); // 视频文件已关闭，沿用同一个键
    task.codeChecked = false; // 复用它记录音频请求的 HTTP 状态是否已检查

    QNetworkReply *reply = m_nam->get(request);
    reply->setReadBufferSize(64 * 1024);
    m_replies.insert(id, reply);
    auto consume = [this, reply, id] {
        const int row = rowOf(id);
        QFile *f = m_files.value(id);
        if (row < 0 || !f || m_items.at(row).state != QLatin1String("downloading"))
            return;
        Task &t = m_items[row];

        if (!t.codeChecked) {
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code == 416)
                return; // 交给 finished 的 416 分支处理
            if (code != 200 && code != 206) {
                reply->setProperty("furui_http_error",
                                   QStringLiteral("HTTP %1").arg(code > 0 ? code : 0));
                reply->abort();
                return;
            }
            t.codeChecked = true;
            if (code == 200 && t.audioReceived > 0)
                t.audioReceived = 0; // 服务器忽略 Range
            if (t.audioReceived == 0 || code == 200) {
                if (!f->resize(t.audioReceived)) {
                    reply->setProperty("furui_io_error",
                                       QStringLiteral("准备写入音频文件失败：%1").arg(f->errorString()));
                    reply->abort();
                    return;
                }
            }
            if (!f->seek(t.audioReceived)) {
                reply->setProperty("furui_io_error",
                                   QStringLiteral("定位音频写入位置失败：%1").arg(f->errorString()));
                reply->abort();
                return;
            }
        }

        while (reply->bytesAvailable() > 0) {
            const QByteArray chunk = reply->read(64 * 1024);
            if (chunk.isEmpty())
                break;
            if (f->write(chunk) != chunk.size()) {
                reply->setProperty("furui_io_error",
                                   QStringLiteral("写入音频文件失败：%1").arg(f->errorString()));
                reply->abort();
                return;
            }
            t.audioReceived += chunk.size();
            t.received = t.doneBefore + t.segReceived + t.audioReceived;
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, consume);

    connect(reply, &QNetworkReply::finished, this, [this, reply, id, consume] {
        if (m_replies.value(id) == reply)
            m_replies.remove(id);
        reply->deleteLater();
        const int row = rowOf(id);
        if (row < 0)
            return;
        if (m_items.at(row).state != QLatin1String("downloading"))
            return;
        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (httpCode == 416 && m_items.at(row).audioReceived > 0) {
            if (QFile *f = m_files.take(id)) {
                f->flush();
                f->close();
                delete f;
            }
            Task &t = m_items[row];
            t.audioDone = true;
            t.received = t.doneBefore + t.segReceived + t.audioReceived;
            refresh(id);
            save();
            if (!t.videoDone) {
                fetchSegment(id);
                return;
            }
            mergeDash(id);
            return;
        }
        const QString httpErr = reply->property("furui_http_error").toString();
        const QString ioErr = reply->property("furui_io_error").toString();
        if (!httpErr.isEmpty() || !ioErr.isEmpty()) {
            failTask(id, !httpErr.isEmpty() ? httpErr : ioErr);
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }
        if (reply->bytesAvailable() > 0)
            consume();
        if (!reply->property("furui_io_error").toString().isEmpty()) {
            failTask(id, reply->property("furui_io_error").toString());
            return;
        }
        if (httpCode != 200 && httpCode != 206) {
            failTask(id, QStringLiteral("HTTP %1").arg(httpCode > 0 ? httpCode : 0));
            return;
        }
        if (QFile *f = m_files.take(id)) {
            if (!f->flush()) {
                const QString reason = f->errorString();
                f->close();
                delete f;
                failTask(id, QStringLiteral("写入音频文件失败：%1").arg(reason));
                return;
            }
            f->close();
            delete f;
        }
        Task &t = m_items[row];
        t.audioDone = true;
        t.received = t.doneBefore + t.segReceived + t.audioReceived;
        refresh(id);
        save(); // 立即持久化阶段标记，避免重启后重复下载音频轨
        if (!t.videoDone) {
            fetchSegment(id);
            return;
        }
        mergeDash(id);
    });
}

void DownloadManager::mergeDash(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0)
        return;
    Task &task = m_items[at];
    if (task.state != QLatin1String("downloading") || task.merging)
        return;
    task.merging = true;
    task.speed = 0;
    const quint64 token = ++m_mergeSeq;
    m_mergeTokens.insert(id, token);
    // 合并先写到同目录的临时文件，成功后由 GUI 线程原子改名成最终文件；
    // 每个 token 独立临时名，暂停后再继续不会与仍在退出的旧合并线程抢写同一路径。
    const QString tempOut = task.file + QStringLiteral(".merge-%1.tmp").arg(token);
    task.mergeTmp = tempOut;
    emit notify(QStringLiteral("正在合并音视频：%1").arg(QFileInfo(task.file).fileName()));
    Logger::write(QStringLiteral("D"),
                  QStringLiteral("[download] 开始合并 %1（token=%2）").arg(task.file).arg(token));

    auto cancelFlag = std::make_shared<std::atomic_bool>(false);
    m_mergeCancels.insert(id, cancelFlag);
    QFile::remove(tempOut);
    refresh(id);
    // 专用受限线程池（最多 2 线程）避免挤占 QThreadPool::globalInstance()
    m_mergePool.start(new MergeRunnable(
        this, id, token, task.partPath(), task.audioPartPath(), tempOut, task.file, cancelFlag));
}

void DownloadManager::onMergeFinished(const QString &id, quint64 token, const QString &output,
                                      bool ok, const QString &error)
{
    const QString tmpOut = output + QStringLiteral(".merge-%1.tmp").arg(token);
    const int at = rowOf(id);
    const bool sameMerge = at >= 0 && m_mergeTokens.value(id) == token
                           && m_items.at(at).merging && m_items.at(at).mergeTmp == tmpOut;
    if (!sameMerge) {
        // 合并途中任务被取消/替换，或已有新一轮合并：只清理属于本次 token 的临时文件
        if (m_mergeTokens.value(id) == token)
            m_mergeTokens.remove(id);
        QFile::remove(tmpOut);
        return;
    }
    m_mergeTokens.remove(id);
    bool cancelRequested = false;
    auto it = m_mergeCancels.constFind(id);
    if (it != m_mergeCancels.constEnd()) {
        if (it.value())
            cancelRequested = it.value()->load();
        m_mergeCancels.erase(it);
    }
    Task &task = m_items[at];
    task.merging = false;
    task.mergeTmp.clear();
    if (task.state != QLatin1String("downloading") || cancelRequested) {
        // 期间被暂停：只丢弃本次合并临时产物，保留 .part 供用户点继续重跑合并
        QFile::remove(tmpOut);
        refresh(id);
        emit statsChanged();
        save();
        startNext();
        return;
    }
    if (!ok) {
        QFile::remove(tmpOut);
        failTask(id, error.isEmpty() ? QStringLiteral("音视频合并失败") : error);
        return;
    }

    if (QFileInfo::exists(output) && !QFile::remove(output)) {
        QFile::remove(tmpOut);
        failTask(id, QStringLiteral("无法覆盖旧文件，请检查目录权限"));
        return;
    }
    if (!QFile::rename(tmpOut, output)) {
        QFile::remove(tmpOut);
        failTask(id, QStringLiteral("合并结果落盘失败，请检查目录权限或剩余空间"));
        return;
    }
    QFile::remove(task.partPath());
    QFile::remove(task.audioPartPath());
    task.state = QLatin1String("done");
    task.speed = 0;
    task.received = QFileInfo(output).size();
    task.total = task.received;
    finishTask(id);
}

void DownloadManager::failTask(const QString &id, const QString &message)
{
    const int at = rowOf(id);
    if (at < 0)
        return;

    stopTask(id);
    Task &task = m_items[at];
    task.state = QLatin1String("error");
    task.speed = 0;
    task.error = message;
    refresh(id);
    emit statsChanged();
    emit notify(QStringLiteral("下载失败：%1").arg(message));
    save();
    startNext();
}

// 中断当前连接并释放文件句柄，不改任务状态（调用方负责状态）
void DownloadManager::stopTask(const QString &id)
{
    if (QNetworkReply *reply = m_replies.take(id)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (QFile *file = m_files.take(id)) {
        file->flush();
        file->close();
        delete file;
    }
}

void DownloadManager::tick()
{
    bool anyActive = false;
    for (int i = 0; i < m_items.size(); ++i) {
        Task &t = m_items[i];
        if (t.state != QLatin1String("downloading"))
            continue;
        anyActive = true;
        const qint64 delta = t.received - t.lastReceived;
        t.lastReceived = t.received;
        t.speed = delta > 0 ? qint64(double(delta) * 1000.0 / kTickMs) : 0;
    }

    if (!anyActive) {
        m_tick->stop();
        return;
    }

    // 进度刷新降到约 1.4s 一次，避免列表频繁重绘
    if (++m_refreshCounter % 2 == 0) {
        for (int i = 0; i < m_items.size(); ++i) {
            if (m_items.at(i).state == QLatin1String("downloading"))
                refresh(m_items.at(i).id);
        }
    }

    // 每 5 秒落盘一次进度，进程被杀也能按 .part 体积恢复
    if (++m_saveCounter >= 7) {
        m_saveCounter = 0;
        save();
    }
}

// ---------------------------------------------------------------- 持久化 ----

void DownloadManager::save() const
{
    QJsonArray array;
    auto dump = [&array](const Task &t) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), t.id);
        obj.insert(QStringLiteral("bvid"), t.bvid);
        obj.insert(QStringLiteral("cid"), t.cid);
        obj.insert(QStringLiteral("title"), t.title);
        obj.insert(QStringLiteral("cover"), t.cover);
        obj.insert(QStringLiteral("up"), t.up);
        obj.insert(QStringLiteral("qn"), t.qn);
        obj.insert(QStringLiteral("quality"), t.quality);
        obj.insert(QStringLiteral("state"), t.state == QLatin1String("downloading")
                                                ? QStringLiteral("paused")
                                                : t.state);
        obj.insert(QStringLiteral("received"), QString::number(t.received));
        obj.insert(QStringLiteral("total"), QString::number(t.total));
        obj.insert(QStringLiteral("file"), t.file);
        obj.insert(QStringLiteral("error"), t.error);
        obj.insert(QStringLiteral("dash"), t.dash);
        array.append(obj);
    };
    for (const Task &t : m_items)
        dump(t);
    for (const Task &t : m_cachedItems)
        dump(t);
    QSettings settings;
    settings.setValue(QStringLiteral("download/tasks"),
                      QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
    // 立即落盘：Android 上覆盖安装（adb install -r / 应用商店更新）会直接杀掉
    // 进程，QSettings 靠缓冲异步写的话最后几条任务就丢了
    settings.sync();
}

void DownloadManager::load()
{
    const QString raw = QSettings().value(QStringLiteral("download/tasks")).toString();
    if (raw.isEmpty())
        return;

    const QJsonArray array = QJsonDocument::fromJson(raw.toUtf8()).array();
    for (const QJsonValue &value : array) {
        const QJsonObject obj = value.toObject();
        Task t;
        t.id = obj.value(QStringLiteral("id")).toString();
        t.bvid = obj.value(QStringLiteral("bvid")).toString();
        t.cid = obj.value(QStringLiteral("cid")).toString();
        t.title = obj.value(QStringLiteral("title")).toString();
        t.cover = obj.value(QStringLiteral("cover")).toString();
        t.up = obj.value(QStringLiteral("up")).toString();
        t.qn = obj.value(QStringLiteral("qn")).toInt(64);
        t.quality = obj.value(QStringLiteral("quality")).toString();
        t.state = obj.value(QStringLiteral("state")).toString(QStringLiteral("paused"));
        t.received = obj.value(QStringLiteral("received")).toString().toLongLong();
        t.total = obj.value(QStringLiteral("total")).toString().toLongLong();
        t.file = obj.value(QStringLiteral("file")).toString();
        t.error = obj.value(QStringLiteral("error")).toString();
        t.dash = obj.value(QStringLiteral("dash")).toBool();
        if (t.id.isEmpty() || t.file.isEmpty())
            continue;

        // 重启后一律不自动续传，交给用户点"继续"，避免流量偷跑
        if (t.state == QLatin1String("downloading") || t.state == QLatin1String("queued"))
            t.state = QLatin1String("paused");
        // 已缓存条目对应文件已被外部删除/被清理工具清掉：直接不显示，
        // 不留「文件已被移动或删除」的死条目（想找回可用扫描恢复）
        if (t.state == QLatin1String("done") && !QFile::exists(t.file))
            continue;

        if (t.state != QLatin1String("done")) {
            t.merging = false;
            // 上次异常退出留下的合并半成品一律清掉，避免被当成品播放
            QFile::remove(t.file + QStringLiteral(".merge.tmp"));
            while (rowOf(t.id) >= 0)
                t.id = QStringLiteral("%1_%2").arg(t.id).arg(++m_seq);
            t.received = QFileInfo(t.partPath()).size();
            if (t.dash) {
                t.audioReceived = QFileInfo(t.audioPartPath()).size();
                t.received += t.audioReceived;
            }
            m_items.append(t);
        } else {
            if (t.total <= 0)
                t.total = QFileInfo(t.file).size(); // 旧索引可能没存体积，只在加载时 stat 一次
            m_cachedItems.append(t);
        }
    }
    refreshAll();
}

// 索引（QSettings）可能因覆盖安装/进程被杀而丢失，但文件在公共目录还在。
// 扫描保存目录，把索引里没有的 mp4 恢复成「已缓存」条目。
// 文件名格式：{标题} [{BV号}].mp4（uniqueFilePath 生成的防重名后缀 (2) 也能兼容）。
int DownloadManager::scanSaved()
{
    const QDir dir(m_saveDir);
    if (!dir.exists()) {
        emit notify(QStringLiteral("保存目录不存在：%1").arg(m_saveDir));
        return 0;
    }

    static const QRegularExpression bvPattern(
        QStringLiteral("^(.*) \\[(BV[0-9A-Za-z]+)\\]"));

    auto known = [this](const QString &file) {
        for (const Task &t : m_items)
            if (t.file == file)
                return true;
        for (const Task &t : m_cachedItems)
            if (t.file == file)
                return true;
        return false;
    };

    int restored = 0;
    const QFileInfoList entries =
        dir.entryInfoList(QStringList{QStringLiteral("*.mp4")}, QDir::Files, QDir::Name);
    for (const QFileInfo &fi : entries) {
        const QString file = fi.absoluteFilePath();
        if (known(file))
            continue;

        Task t;
        t.file = file;
        t.state = QLatin1String("done");
        t.quality = QStringLiteral("本地");
        t.received = t.total = fi.size();
        const QString base = fi.completeBaseName();
        const QRegularExpressionMatch m = bvPattern.match(base);
        if (m.hasMatch()) {
            t.title = m.captured(1);
            t.bvid = m.captured(2);
        } else {
            t.title = base;
        }
        t.id = QStringLiteral("scan_%1_%2")
                   .arg(QDateTime::currentMSecsSinceEpoch())
                   .arg(++m_seq);
        m_cachedItems.append(t);
        ++restored;
    }

    if (restored > 0) {
        rebuildModel();
        save();
        emit statsChanged();
    }
    emit notify(restored > 0
                    ? QStringLiteral("已恢复 %1 个缓存视频").arg(restored)
                    : QStringLiteral("保存目录里没有需要恢复的视频"));
    return restored;
}

// ---------------------------------------------------------------- 文本格式 ----

QString DownloadManager::sizeText(qint64 bytes) const
{
    if (bytes <= 0)
        return QStringLiteral("0 B");
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = double(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    const int precision = value >= 100.0 ? 0 : (value >= 10.0 ? 1 : 2);
    return QString::number(value, 'f', precision) + QLatin1Char(' ')
           + QString::fromLatin1(units[unit]);
}

QString DownloadManager::speedText(qint64 bytesPerSec) const
{
    if (bytesPerSec <= 0)
        return QStringLiteral("0 B/s");
    return sizeText(bytesPerSec) + QStringLiteral("/s");
}

QString DownloadManager::etaText(qint64 seconds) const
{
    if (seconds <= 0)
        return QString();
    if (seconds < 60)
        return QStringLiteral("%1 秒").arg(seconds);
    if (seconds < 3600)
        return QStringLiteral("%1 分 %2 秒").arg(seconds / 60).arg(seconds % 60);
    return QStringLiteral("%1 时 %2 分").arg(seconds / 3600).arg((seconds % 3600) / 60);
}
