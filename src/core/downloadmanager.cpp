#include "downloadmanager.h"

#include "biliclient.h"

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
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace {

constexpr const char *kApiHome = "https://api.bilibili.com";
constexpr const char *kPlayUrlPath = "/x/player/playurl";
constexpr const char *kViewPath = "/x/web-interface/view";
constexpr int kTickMs = 700;

} // namespace

DownloadManager::DownloadManager(BiliClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
{
    m_nam = new QNetworkAccessManager(this);

    m_saveDir = QSettings()
                    .value(QStringLiteral("download/dir"), defaultSaveDir())
                    .toString();
    m_maxConcurrent = qBound(1, QSettings().value(QStringLiteral("download/concurrent"), 3).toInt(), 6);

    m_tick = new QTimer(this);
    m_tick->setInterval(kTickMs);
    connect(m_tick, &QTimer::timeout, this, &DownloadManager::tick);

    load();
    // 启动时若有未完成任务，直接接着跑（队列里是暂停态，用户点继续也可）
    QTimer::singleShot(1200, this, [this] {
        if (waitingCount() > 0)
            startNext();
    });
}

DownloadManager::~DownloadManager()
{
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
    QString base = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return base + QStringLiteral("/福瑞哔哩哔哩");
}

void DownloadManager::setSaveDir(const QString &dir)
{
    const QString clean = dir.trimmed();
    if (clean.isEmpty() || clean == m_saveDir)
        return;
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
    int n = 0;
    for (const Task &t : m_items)
        if (t.state == QLatin1String("done"))
            ++n;
    return n;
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

QString DownloadManager::uniqueFilePath(const QString &dir, const QString &base) const
{
    const QString root = dir + QLatin1Char('/');
    QString path = root + base + QStringLiteral(".mp4");
    int n = 2;
    while (QFile::exists(path) || QFile::exists(path + QStringLiteral(".part")))
        path = root + base + QStringLiteral(" (%1).mp4").arg(n++);
    return path;
}

bool DownloadManager::hasTask(const QString &bvid, const QString &cid) const
{
    for (const Task &t : m_items) {
        if (t.bvid != bvid)
            continue;
        if (!cid.isEmpty() && t.cid != cid)
            continue;
        if (t.state != QLatin1String("error"))
            return true;
    }
    return false;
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
        emit notify(QStringLiteral("该视频已在下载列表中"));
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
    task.state = QStringLiteral("queued");

    QDir().mkpath(m_saveDir);
    task.file = uniqueFilePath(m_saveDir, sanitize(QStringLiteral("%1 [%2]").arg(task.title, bvid)));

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
    // 队列中的任务没有活动连接，stopTask 内部对空 reply 是安全的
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

    const QString part = m_items.at(at).partPath();
    stopTask(id);
    m_items.removeAt(at);
    QFile::remove(part);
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

void DownloadManager::clearFinished(bool deleteFiles)
{
    for (int i = m_items.size() - 1; i >= 0; --i) {
        const Task &t = m_items.at(i);
        if (t.state != QLatin1String("done") && t.state != QLatin1String("error"))
            continue;
        if (t.state == QLatin1String("error"))
            QFile::remove(t.partPath());
        if (deleteFiles && t.state == QLatin1String("done"))
            QFile::remove(t.file);
        m_items.removeAt(i);
    }
    rebuildModel();
    save();
}

void DownloadManager::openFile(int row) const
{
    if (row < 0 || row >= m_items.size())
        return;
    const Task &t = m_items.at(row);
    if (t.state != QLatin1String("done"))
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
        if (m_items.at(i).state != QLatin1String("queued"))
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
    if (at < 0 || !m_client)
        return;

    QUrlQuery query;
    query.addQueryItem(QStringLiteral("bvid"), m_items.at(at).bvid);
    QNetworkRequest request(QUrl(QString::fromLatin1(kApiHome) + QString::fromLatin1(kViewPath)
                                 + QLatin1Char('?') + query.toString(QUrl::FullyEncoded)));
    applyHeaders(request);

    QNetworkReply *reply = m_nam->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, id] {
        reply->deleteLater();
        const int at = rowOf(id);
        if (at < 0)
            return;

        const QByteArray body = reply->readAll();
        const QJsonObject doc = QJsonDocument::fromJson(body).object();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonArray pages = data.value(QStringLiteral("pages")).toArray();

        if (reply->error() != QNetworkReply::NoError || pages.isEmpty()) {
            failTask(id, reply->error() == QNetworkReply::NoError
                            ? QStringLiteral("拿不到视频分P信息")
                            : reply->errorString());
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
            task.file = uniqueFilePath(m_saveDir, sanitize(QStringLiteral("%1 [%2]")
                                                               .arg(task.title, task.bvid)));
        refresh(task.id);
        resolveSegments(task.id);
    });
}

void DownloadManager::resolveSegments(const QString &id)
{
    const int at = rowOf(id);
    if (at < 0 || !m_client)
        return;

    const Task snapshot = m_items.at(at);
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("bvid"), snapshot.bvid);
    query.addQueryItem(QStringLiteral("cid"), snapshot.cid);
    query.addQueryItem(QStringLiteral("qn"), QString::number(snapshot.qn));
    query.addQueryItem(QStringLiteral("fnval"), QStringLiteral("1"));
    query.addQueryItem(QStringLiteral("fnver"), QStringLiteral("0"));
    query.addQueryItem(QStringLiteral("fourk"), QStringLiteral("1"));
    query.addQueryItem(QStringLiteral("high_quality"), QStringLiteral("1"));

    QNetworkRequest request(QUrl(QString::fromLatin1(kApiHome) + QString::fromLatin1(kPlayUrlPath)
                                 + QLatin1Char('?') + query.toString(QUrl::FullyEncoded)));
    applyHeaders(request);

    QNetworkReply *reply = m_nam->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, id, qn = snapshot.qn] {
        reply->deleteLater();
        const int at = rowOf(id);
        if (at < 0)
            return;

        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const int code = doc.value(QStringLiteral("code")).toInt();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QJsonArray durl = data.value(QStringLiteral("durl")).toArray();

        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }
        if (code != 0 || durl.isEmpty()) {
            failTask(id, code == -404 ? QStringLiteral("视频不存在或已下架")
                                      : QStringLiteral("接口返回异常（code=%1）").arg(code));
            return;
        }

        Task &task = m_items[at];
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
            if (index >= task.segments.size())
                index = task.segments.size() - 1;
            task.segIndex = index;
            task.doneBefore = base;
            task.segReceived = qMax<qint64>(0, partSize - base);
            task.received = partSize;
        } else {
            task.received = 0;
        }

        refresh(id);
        fetchSegment(id);
    });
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
    m_replies.insert(id, reply);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, id] {
        const int row = rowOf(id);
        QFile *file = m_files.value(id);
        if (row < 0 || !file)
            return;
        Task &t = m_items[row];

        if (!t.codeChecked) {
            t.codeChecked = true;
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            // 服务器忽略 Range 返回 200：当前分段从头写，之前的段保持不动
            if (code == 200 && t.segReceived > 0)
                t.segReceived = 0;
            const qint64 offset = t.doneBefore + t.segReceived;
            if (offset == 0)
                file->resize(0);
            if (!file->seek(offset)) {
                failTask(id, QStringLiteral("定位写入位置失败"));
                return;
            }
        }

        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        file->write(chunk);
        t.segReceived += chunk.size();
        t.received = t.doneBefore + t.segReceived;
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, id] {
        m_replies.remove(id);
        reply->deleteLater();

        const int row = rowOf(id);
        if (row < 0)
            return;
        // 暂停 / 取消会先改状态并 abort，这里的取消错误忽略即可
        if (m_items.at(row).state != QLatin1String("downloading"))
            return;

        if (reply->error() != QNetworkReply::NoError) {
            failTask(id, reply->errorString());
            return;
        }

        if (QFile *file = m_files.value(id)) {
            file->flush();
            file->close();
            delete file;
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
    if (task.total > 0 && partSize < task.total) {
        task.received = partSize;
        failTask(id, QStringLiteral("文件不完整（%1 / %2），可点重试续传")
                         .arg(sizeText(partSize), sizeText(task.total)));
        return;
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
    refresh(id);
    emit statsChanged();
    emit notify(QStringLiteral("下载完成：%1").arg(QFileInfo(task.file).fileName()));
    save();
    startNext();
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
    for (const Task &t : m_items) {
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
        array.append(obj);
    }
    QSettings().setValue(QStringLiteral("download/tasks"),
                         QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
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
        if (t.id.isEmpty() || t.file.isEmpty())
            continue;

        // 重启后一律不自动续传，交给用户点"继续"，避免流量偷跑
        if (t.state == QLatin1String("downloading") || t.state == QLatin1String("queued"))
            t.state = QLatin1String("paused");
        if (t.state == QLatin1String("done") && !QFile::exists(t.file)) {
            t.state = QStringLiteral("error");
            t.error = QStringLiteral("文件已被移动或删除");
        }

        if (t.state != QLatin1String("done"))
            t.received = QFileInfo(t.partPath()).size();

        m_items.append(t);
    }
    refreshAll();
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
