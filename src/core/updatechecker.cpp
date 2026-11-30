// 在线升级（参照福瑞音乐的 version.json 机制）
//
// 为什么不能只拉一个地址：
//   · raw.githubusercontent.com 国内经常直连失败；
//   · jsDelivr 对 @main 这类可变 ref 的缓存各节点进度不一致（实测同一时刻能返回
//     相差好几个小版本的清单），所以拿到不可变的 tag 就按 tag 取，取不到才退回 main；
//   · 只认「第一个返回合法 JSON 的结果」会被旧缓存带偏，因此并行拉全部镜像后取最大值。
#include "updatechecker.h"

#include "logger.h"
#include "version.h"

#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <climits>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#endif

namespace {

constexpr const char *kRepo = "spygg/furuibili";
// 清单在仓库里的路径（发版脚本与 CI 都读这一份）
constexpr const char *kManifestPath = "src/version.json";
// 单条清单最多等 8s：几个地址是并行发的，整体上限也就是这一个超时
constexpr int kManifestTimeoutMs = 8000;
// 下载线路探测只取 2KB，6s 回不来的线路对整包下载也没意义
constexpr int kProbeTimeoutMs = 6000;
// 下载期间「多久没有新数据」算失败，而不是整包硬超时（大包在慢网下能下很久）
constexpr int kDownloadIdleTimeoutMs = 60000;
// 第一个合法清单到手后再等多久收其它节点：几个地址并行发，回包时间差通常不到 1s，
// 不等的话只能干等最慢的一条超时（8s），全等齐又没必要
constexpr int kGraceMs = 1500;

QString platformKey()
{
#ifdef Q_OS_ANDROID
    return QStringLiteral("android");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

// Android ABI 必须读运行时架构，不能写死 arm64-v8a：用 x86_64 系统镜像跑
// 模拟器验证时，写死会让设置页和 API 把设备谎报成 arm64（下载到装不上的包）。
QString androidAbi()
{
#if defined(Q_OS_ANDROID)
    const QString arch = QSysInfo::currentCpuArchitecture();
    if (arch == QLatin1String("arm64") || arch == QLatin1String("aarch64"))
        return QStringLiteral("arm64-v8a");
    if (arch.startsWith(QLatin1String("arm")))
        return QStringLiteral("armeabi-v7a");
    if (arch == QLatin1String("x86_64"))
        return QStringLiteral("x86_64");
    if (arch == QLatin1String("x86") || arch.startsWith(QLatin1String("i386")))
        return QStringLiteral("x86");
    return arch;
#else
    return QString();
#endif
}

// CI（.github/workflows/release.yml）上传到 Release 的产物名，下载直链按它拼
QString releaseAsset()
{
    if (platformKey() == QLatin1String("windows"))
        return QStringLiteral("FuruiBilibili-windows-x64.zip");
    if (platformKey() == QLatin1String("android"))
        return QStringLiteral("FuruiBilibili-android-%1.apk").arg(androidAbi());
    if (platformKey() == QLatin1String("macos"))
        return QStringLiteral("FuruiBilibili-macos-x86_64.zip");
    return QStringLiteral("FuruiBilibili-linux-x86_64.AppImage");
}

// GitHub Releases 国内直连经常超时，这些是「前缀 + 完整原始 URL」式的公开反向代理。
// 下载前会 Range 探测挑最快且真返回压缩包的一条，所以某条失效不影响其它条。
QStringList githubProxyPrefixes()
{
    return {
        QStringLiteral("https://gh-proxy.com/"),
        QStringLiteral("https://ghproxy.net/"),
        QStringLiteral("https://gh-proxy.org/"),
    };
}

// 清单地址：raw 直连 + 反代 + jsDelivr 各节点。ref 传不可变 tag 时不会被旧缓存坑。
QList<QUrl> manifestUrls(const QString &ref)
{
    const QString path = QString::fromLatin1(kManifestPath);
    const QString raw =
        QStringLiteral("https://raw.githubusercontent.com/%1/%2/").arg(QString::fromLatin1(kRepo), ref)
        + path;
    QList<QUrl> urls{QUrl(raw)};
    for (const QString &prefix : githubProxyPrefixes())
        urls << QUrl(prefix + raw);
    urls << QUrl(QStringLiteral("https://cdn.jsdelivr.net/gh/%1@%2/")
                     .arg(QString::fromLatin1(kRepo), ref)
                 + path);
    urls << QUrl(QStringLiteral("https://fastly.jsdelivr.net/gh/%1@%2/")
                     .arg(QString::fromLatin1(kRepo), ref)
                 + path);
    return urls;
}

// 点分版本号比较：<0 表示 a 更旧，0 相同，>0 表示 a 更新
int compareVersion(const QString &a, const QString &b)
{
    const QStringList pa = a.split(QLatin1Char('.'));
    const QStringList pb = b.split(QLatin1Char('.'));
    const int n = qMax(pa.size(), pb.size());
    for (int i = 0; i < n; ++i) {
        const int va = i < pa.size() ? pa.at(i).toInt() : 0;
        const int vb = i < pb.size() ? pb.at(i).toInt() : 0;
        if (va != vb)
            return va < vb ? -1 : 1;
    }
    return 0;
}

// 版本号会拼进下载地址和本地文件名，必须是纯数字点分格式：
// 清单被篡改时用 "../" 就能写到下载目录之外。
bool isValidVersion(const QString &v)
{
    static const QRegularExpression re(QStringLiteral("^[0-9]+(\\.[0-9]+)*$"));
    return !v.isEmpty() && re.match(v).hasMatch();
}

// 探测时校验响应体是不是真的发布包：zip（Windows/macOS）与 APK 都是 "PK" 开头，
// Linux 的 AppImage 是 ELF 头。只认 zip 会把 Linux 的每条候选都判成无效。
bool looksLikeAsset(const QByteArray &head)
{
    if (head.size() >= 2 && head.at(0) == 'P' && head.at(1) == 'K')
        return true;
    if (head.size() >= 4 && static_cast<unsigned char>(head.at(0)) == 0x7f && head.at(1) == 'E'
        && head.at(2) == 'L' && head.at(3) == 'F')
        return true;
    return false;
}

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
// Android 7+ 不允许 file:// 跨应用共享，必须经 FileProvider 转 content://。
// authority 用运行时包名拼（manifest 里声明的是 ${applicationId}.qtprovider），
// 写死包名会在改 applicationId 后找不到 provider。
bool installApk(const QString &path)
{
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return false;
    const QString pkg =
        context.callObjectMethod("getPackageName", "()Ljava/lang/String;").toString();
    const QString authority =
        (pkg.isEmpty() ? QStringLiteral("cn.furui.bilibili") : pkg) + QStringLiteral(".qtprovider");

    QJniObject file("java/io/File", "(Ljava/lang/String;)V",
                    QJniObject::fromString(path).object<jstring>());
    if (!file.isValid())
        return false;
    QJniObject uri = QJniObject::callStaticObjectMethod(
        "androidx/core/content/FileProvider", "getUriForFile",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/io/File;)Landroid/net/Uri;",
        context.object(), QJniObject::fromString(authority).object<jstring>(), file.object());
    if (!uri.isValid())
        return false;

    QJniObject intent("android/content/Intent", "()V");
    if (!intent.isValid())
        return false;
    intent.callObjectMethod(
        "setAction", "(Ljava/lang/String;)Landroid/content/Intent;",
        QJniObject::fromString(QStringLiteral("android.intent.action.VIEW")).object<jstring>());
    intent.callObjectMethod(
        "setDataAndType", "(Landroid/net/Uri;Ljava/lang/String;)Landroid/content/Intent;",
        uri.object(),
        QJniObject::fromString(QStringLiteral("application/vnd.android.package-archive"))
            .object<jstring>());
    // FLAG_GRANT_READ_URI_PERMISSION：允许安装器临时读这个 URI
    intent.callObjectMethod("addFlags", "(I)Landroid/content/Intent;", jint(0x00000001));
    // FLAG_ACTIVITY_NEW_TASK：从非 Activity 上下文启动必须加
    intent.callObjectMethod("addFlags", "(I)Landroid/content/Intent;", jint(0x10000000));
    context.callMethod<void>("startActivity", "(Landroid/content/Intent;)V", intent.object());

    // 部分 ROM 没有安装器 Activity 会抛 ActivityNotFoundException；
    // JNI 侧的异常必须在这里清掉，否则下一次 JNI 调用会直接崩。
    QJniEnvironment env;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return true;
}
#endif

} // namespace

// 一轮检查的并行拉取状态：pending 归零时用 best 出结论
struct UpdateChecker::FetchState {
    int pending = 0;
    QString apiVersion;   // API 给出的 tag（只有走 API 的路径才有值）
    QString bestVersion;  // 已拿到的最高版本
    QString bestUrl;      // 最高版本来自哪条线路（排障用：能看出是不是走了慢镜像）
    QJsonObject best;     // 与 bestVersion 对应的清单
    // 已经出过结论就不再改：宽限计时器和「全部回包」两条路径都会走到 finishCheck
    bool finished = false;
    bool graceStarted = false;
};

// 下载前并行探测线路的共享状态
struct UpdateChecker::ProbeState {
    int pending = 0;
    struct Item {
        QString url;
        bool valid = false;
        qint64 elapsedMs = 0;
    };
    QList<Item> items;
};

UpdateChecker *UpdateChecker::instance()
{
    static UpdateChecker inst;
    return &inst;
}

UpdateChecker::UpdateChecker(QObject *parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
}

QString UpdateChecker::localVersion() const
{
    return QString::fromUtf8(FURUI_APP_VERSION);
}

QString UpdateChecker::platformName() const
{
    const QString key = platformKey();
    if (key == QLatin1String("windows"))
        return QStringLiteral("Windows x64");
    if (key == QLatin1String("android"))
        return QStringLiteral("Android %1").arg(androidAbi());
    if (key == QLatin1String("macos"))
        return QStringLiteral("macOS x86_64");
    return QStringLiteral("Linux x86_64");
}

bool UpdateChecker::hasUpdate() const
{
    return !m_remoteVersion.isEmpty() && compareVersion(localVersion(), m_remoteVersion) < 0;
}

void UpdateChecker::setManifestOverride(const QString &url)
{
    m_manifestOverride = url.trimmed();
}

QNetworkReply *UpdateChecker::get(const QUrl &url, int timeoutMs)
{
    QNetworkRequest req(url);
    // GitHub API 要求带 UA，否则直接 403
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("FuruiBilibili/%1").arg(localVersion()));
    req.setRawHeader("Accept", "application/json");
    req.setTransferTimeout(timeoutMs);
    return m_net->get(req);
}

void UpdateChecker::checkForUpdates()
{
    if (m_checking || m_downloading)
        return;
    m_checking = true;
    m_progress = 0;
    m_lastResult.clear();
    // 新一轮检测必须先把上一轮结论清掉：否则这次网络失败后 hasUpdate() 仍然是 true
    m_remoteVersion.clear();
    m_changelog.clear();
    m_history.clear();
    m_downloadUrlFromManifest.clear();
    emit stateChanged();

    if (!m_manifestOverride.isEmpty()) {
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 使用指定清单：%1").arg(m_manifestOverride));
        fetchFrom({QUrl(m_manifestOverride)}, QString());
        return;
    }
    probeLatestRelease();
}

void UpdateChecker::probeLatestRelease()
{
    // 第一级：GitHub API 的 /releases/latest 不走 CDN，tag 就是当前最新发布版本
    const QUrl api(QStringLiteral("https://api.github.com/repos/%1/releases/latest")
                       .arg(QString::fromLatin1(kRepo)));
    QNetworkReply *reply = get(api, kManifestTimeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        QString tag;
        const QByteArray body = reply->readAll();
        if (reply->error() == QNetworkReply::NoError) {
            const QJsonObject obj = QJsonDocument::fromJson(body).object();
            tag = obj.value(QLatin1String("tag_name")).toString().trimmed();
        }
        if (tag.startsWith(QLatin1Char('v')))
            tag.remove(0, 1);
        if (isValidVersion(tag)) {
            Logger::write(QStringLiteral("I"),
                          QStringLiteral("[update] 最新 tag = %1，按 tag 拉清单").arg(tag));
            fetchFrom(manifestUrls(tag), tag);
            return;
        }
        // API 限流 / 被墙：退回 main 分支的多镜像，由 finishCheck 取其中最大版本
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[update] GitHub API 不可用（%1），退回 main 分支多镜像")
                          .arg(reply->errorString()));
        fetchFrom(manifestUrls(QStringLiteral("main")), QString());
    });
}

void UpdateChecker::fetchFrom(const QList<QUrl> &urls, const QString &apiVersion)
{
    auto state = std::make_shared<FetchState>();
    state->pending = urls.size();
    state->apiVersion = apiVersion;

    // 第一个合法结果到手后再等一小会儿收其它节点
    for (const QUrl &url : urls) {
        QNetworkReply *reply = get(url, kManifestTimeoutMs);
        connect(reply, &QNetworkReply::finished, this, [this, reply, state, url] {
            reply->deleteLater();
            QString version;
            QJsonObject obj;
            if (reply->error() == QNetworkReply::NoError) {
                obj = QJsonDocument::fromJson(reply->readAll()).object();
                version = obj.value(QLatin1String("version")).toString().trimmed();
            }
            // 只采纳合法版本号；镜像返回 HTML 错误页时 obj 为空，自然被跳过
            if (isValidVersion(version)
                && (state->bestVersion.isEmpty()
                    || compareVersion(state->bestVersion, version) < 0)) {
                state->bestVersion = version;
                state->bestUrl = url.toString();
                state->best = obj;
                if (!state->graceStarted && !state->finished) {
                    state->graceStarted = true;
                    QTimer::singleShot(kGraceMs, this, [this, state] { finishCheck(state); });
                }
            }
            if (--state->pending > 0)
                return;
            finishCheck(state);
        });
    }
}

void UpdateChecker::finishCheck(const std::shared_ptr<FetchState> &state)
{
    if (state->finished)
        return;
    state->finished = true;

    if (!state->bestVersion.isEmpty()) {
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 清单来自 %1（v%2）")
                          .arg(state->bestUrl, state->bestVersion));
        if (applyManifest(state->best))
            return;
    }
    if (!state->apiVersion.isEmpty()) {
        // 清单一条都没拉到，但 API 已明确最新 tag：至少要让用户知道有更新
        QJsonObject fallback;
        fallback.insert(QStringLiteral("version"), state->apiVersion);
        if (applyManifest(fallback))
            return;
    }
    // 网络失败必须如实说拿不到：不能回退到打包进程序的清单，
    // 那份与本地版本同源，必然谎报「已是最新」
    m_checking = false;
    m_remoteVersion.clear();
    m_lastResult = QStringLiteral("无法获取更新信息（网络不可达或全部镜像失败）");
    Logger::write(QStringLiteral("W"), QStringLiteral("[update] %1").arg(m_lastResult));
    emit stateChanged();
    emit checkFinished(false, m_lastResult);
}

bool UpdateChecker::applyManifest(const QJsonObject &obj)
{
    const QString remote = obj.value(QLatin1String("version")).toString().trimmed();
    if (!isValidVersion(remote))
        return false;

    m_checking = false;
    m_remoteVersion = remote;
    m_changelog = obj.value(QLatin1String("desc")).toString();

    m_history.clear();
    const QJsonArray hist = obj.value(QLatin1String("history")).toArray();
    for (const QJsonValue &v : hist) {
        const QJsonObject e = v.toObject();
        QVariantMap entry;
        entry.insert(QStringLiteral("version"), e.value(QLatin1String("version")).toString());
        entry.insert(QStringLiteral("desc"), e.value(QLatin1String("desc")).toString());
        m_history.append(entry);
    }

    m_downloadUrlFromManifest.clear();
    const QJsonObject dl = obj.value(QLatin1String("downloads")).toObject();
    m_downloadUrlFromManifest = dl.value(platformKey()).toString().trimmed();

    const bool has = hasUpdate();
    m_lastResult = has ? QString() : QStringLiteral("已是最新版本");
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 本地 %1，远端 %2，%3")
                      .arg(localVersion(), remote,
                           has ? QStringLiteral("有更新") : QStringLiteral("已是最新")));
    emit stateChanged();
    emit checkFinished(has, has ? QString() : m_lastResult);
    return true;
}

QString UpdateChecker::downloadUrlFor(const QString &version) const
{
    if (!m_downloadUrlFromManifest.isEmpty()) {
        QString url = m_downloadUrlFromManifest;
        if (url.contains(QLatin1Char('{'))) {
            url.replace(QLatin1String("{version}"), version);
            url.replace(QLatin1String("{v}"), version);
        }
        // 兜底：清单里写死的版本目录和本次检测到的最新版本不一致时按最新版重写。
        // 发版脚本漏同步 downloads 时（version=x 但地址还指上一版）会「查到新版本却下到旧包」。
        static const QRegularExpression re(
            QStringLiteral("(/releases/download/v)(\\d+(?:\\.\\d+)+)(/)"));
        const QRegularExpressionMatch m = re.match(url);
        if (m.hasMatch() && m.captured(2) != version)
            url.replace(m.capturedStart(0), m.capturedLength(0),
                        m.captured(1) + version + m.captured(3));
        return url;
    }
    return QStringLiteral("https://github.com/%1/releases/download/v%2/%3")
        .arg(QString::fromLatin1(kRepo), version, releaseAsset());
}

QStringList UpdateChecker::downloadCandidates(const QString &version) const
{
    const QString original = downloadUrlFor(version);
    QStringList urls{original};
    // 只给 github.com 直链加反代前缀；清单里若已是第三方直链就原样用
    if (original.startsWith(QLatin1String("https://github.com/"))) {
        for (const QString &prefix : githubProxyPrefixes()) {
            const QString mirrored = prefix + original;
            if (!urls.contains(mirrored))
                urls << mirrored;
        }
    }
    return urls;
}

void UpdateChecker::probeAndDownload(const QStringList &candidates, quint64 gen)
{
    auto state = std::make_shared<ProbeState>();
    state->pending = candidates.size();
    m_progress = -1;
    emit stateChanged();

    for (const QString &urlString : candidates) {
        QNetworkRequest req{QUrl(urlString)};
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
        req.setRawHeader("Range", "bytes=0-2047");
        req.setTransferTimeout(kProbeTimeoutMs);

        auto clock = std::make_shared<QElapsedTimer>();
        clock->start();
        QNetworkReply *reply = m_net->get(req);
        m_probeReplies.append(reply);
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, state, urlString, clock, candidates, gen] {
                    m_probeReplies.removeAll(reply);
                    reply->deleteLater();
                    if (gen != m_gen)
                        return; // 已被「重新下载」作废
                    ProbeState::Item item;
                    item.url = urlString;
                    // 只读 2KB 判断文件头：服务器忽略 Range 返回整包时也不会读进内存
                    item.valid = reply->error() == QNetworkReply::NoError
                                 && looksLikeAsset(reply->read(2048));
                    item.elapsedMs = clock->elapsed();
                    state->items.append(item);
                    Logger::write(QStringLiteral("I"),
                                  QStringLiteral("[update] 线路 %1 → %2（%3ms）")
                                      .arg(urlString, item.valid ? QStringLiteral("OK")
                                                                 : QStringLiteral("不可用"))
                                      .arg(item.elapsedMs));
                    if (--state->pending > 0)
                        return;

                    // 全部探测完：按耗时排序可用线路，失败时顺着队列回退。
                    // 一条可用的都没有时退回原链硬试一次（探测失败不代表整包一定失败）
                    QList<QPair<qint64, QString>> ranked;
                    for (const ProbeState::Item &x : state->items) {
                        if (x.valid)
                            ranked.append(qMakePair(x.elapsedMs, x.url));
                    }
                    std::sort(ranked.begin(), ranked.end(),
                              [](const QPair<qint64, QString> &a, const QPair<qint64, QString> &b) {
                                  return a.first < b.first;
                              });
                    m_queue.clear();
                    for (const QPair<qint64, QString> &x : ranked) {
                        if (!m_queue.contains(x.second))
                            m_queue << x.second;
                    }
                    if (m_queue.isEmpty())
                        m_queue << (candidates.isEmpty() ? QString() : candidates.first());

                    Logger::write(QStringLiteral("I"),
                                  QStringLiteral("[update] 线路优先级：%1")
                                      .arg(m_queue.join(QStringLiteral(" | "))));
                    m_queueIndex = 0;
                    startDownload(m_queue.first(), gen);
                });
    }
}

void UpdateChecker::startDownload(const QString &urlString, quint64 gen)
{
    if (gen != m_gen)
        return;
    const QUrl url(urlString);
    // 正常只认 https（避免被降级到明文下载可执行包）；用 --update-manifest 指向
    // 本地假清单做端到端演练时，放开 http，否则本地起不了 https 就演练不了
    const bool allowPlain = !m_manifestOverride.isEmpty();
    const bool schemeOk = url.scheme() == QLatin1String("https")
                          || (allowPlain && url.scheme() == QLatin1String("http"));
    if (!url.isValid() || !schemeOk) {
        m_downloading = false;
        m_progress = 0;
        emit stateChanged();
        emit downloadFailed(QStringLiteral("未找到当前平台的更新包下载地址"));
        return;
    }

    const QString path = targetPath();
    auto out = std::make_shared<QSaveFile>(path);
    if (!out->open(QIODevice::WriteOnly)) {
        m_downloading = false;
        m_progress = 0;
        emit stateChanged();
        emit downloadFailed(QStringLiteral("无法写入更新包：%1").arg(out->errorString()));
        return;
    }

    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 开始下载 %1 → %2").arg(urlString, path));

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
    req.setTransferTimeout(kDownloadIdleTimeoutMs);
    QNetworkReply *reply = m_net->get(req);
    m_downloadReply = reply;

    connect(reply, &QNetworkReply::readyRead, this, [this, reply, out, gen] {
        if (gen != m_gen)
            return;
        out->write(reply->readAll());
    });
    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, gen](qint64 received, qint64 total) {
                if (gen != m_gen)
                    return;
                const int p = total > 0 ? int(received * 100 / total) : -1;
                if (p != m_progress) {
                    m_progress = p;
                    emit stateChanged();
                }
            });
    connect(reply, &QNetworkReply::finished, this, [this, reply, out, gen, path] {
        reply->deleteLater();
        if (gen != m_gen) {
            out->cancelWriting();
            return;
        }
        const bool ok = reply->error() == QNetworkReply::NoError;
        if (!ok) {
            out->cancelWriting();
            Logger::write(QStringLiteral("W"),
                          QStringLiteral("[update] 下载失败：%1，尝试下一条线路")
                              .arg(reply->errorString()));
            m_downloadReply.clear();
            downloadNextCandidate();
            return;
        }
        if (!out->commit()) {
            Logger::write(QStringLiteral("W"),
                          QStringLiteral("[update] 写入失败：%1").arg(out->errorString()));
            m_downloadReply.clear();
            downloadNextCandidate();
            return;
        }
        m_downloadReply.clear();
        m_downloading = false;
        m_progress = 100;
        m_downloadedPath = path;
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 下载完成：%1").arg(path));
        emit stateChanged();
        emit downloadFinished(path);
    });
}

void UpdateChecker::downloadNextCandidate()
{
    if (m_queueIndex + 1 < m_queue.size()) {
        ++m_queueIndex;
        m_progress = -1;
        emit stateChanged();
        startDownload(m_queue.at(m_queueIndex), m_gen);
        return;
    }
    m_downloading = false;
    m_progress = 0;
    m_downloadedPath.clear();
    emit stateChanged();
    emit downloadFailed(QStringLiteral("所有下载线路均失败，请检查网络后重试"));
}

QString UpdateChecker::targetPath() const
{
    const QString suffix = QFileInfo(releaseAsset()).suffix();
#ifdef Q_OS_ANDROID
    // AppDataLocation 在 Android 上就是 getFilesDir()，FileProvider 的 files-path
    // 覆盖它，才能把 APK 转成 content:// 交给系统安装器
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
             + QStringLiteral("/update"));
#else
    QString base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    QDir dir(base + QStringLiteral("/FuruiBilibiliUpdate"));
#endif
    if (!dir.exists())
        dir.mkpath(QStringLiteral("."));

    // 双保险：即使版本号被别的路径写成异常值，也不允许带路径分隔符
    QString version = m_remoteVersion;
    if (!isValidVersion(version))
        version = QStringLiteral("unknown");
    return dir.filePath(
        QStringLiteral("FuruiBilibili-v%1-%2.%3").arg(version, platformKey(), suffix));
}

void UpdateChecker::downloadUpdate()
{
    if (m_checking || m_remoteVersion.isEmpty())
        return;
    // 下载中再点＝重新下载：递增 gen 让旧探测/旧下载的迟到回调全部作废，
    // 并 abort 在途连接。没有这条路径时，断网或线路卡死会把按钮锁死在「下载中」。
    if (m_downloading) {
        ++m_gen;
        if (m_downloadReply)
            m_downloadReply->abort();
        for (QPointer<QNetworkReply> &probe : m_probeReplies) {
            if (probe)
                probe->abort();
        }
        m_probeReplies.clear();
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 用户触发重新下载，作废在途请求"));
    }
    m_downloading = true;
    m_progress = -1;
    m_downloadedPath.clear();
    m_queue.clear();
    m_queueIndex = 0;
    emit stateChanged();

    const QStringList candidates = downloadCandidates(m_remoteVersion);
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 探测 %1 条下载线路").arg(candidates.size()));
    probeAndDownload(candidates, m_gen);
}

void UpdateChecker::cancelDownload()
{
    ++m_gen;
    if (m_downloadReply) {
        m_downloadReply->abort();
        m_downloadReply.clear();
    }
    for (QPointer<QNetworkReply> &probe : m_probeReplies) {
        if (probe)
            probe->abort();
    }
    m_probeReplies.clear();
    if (!m_downloading)
        return;
    m_downloading = false;
    m_progress = 0;
    m_downloadedPath.clear();
    emit stateChanged();
    Logger::write(QStringLiteral("I"), QStringLiteral("[update] 已取消下载"));
}

void UpdateChecker::installUpdate()
{
    if (m_downloadedPath.isEmpty() || !QFileInfo::exists(m_downloadedPath)) {
        emit downloadFailed(QStringLiteral("更新包不存在，请重新下载"));
        return;
    }
#ifdef Q_OS_ANDROID
    if (installApk(m_downloadedPath)) {
        Logger::write(QStringLiteral("I"), QStringLiteral("[update] 已拉起系统安装器"));
        return;
    }
    // 部分 ROM 禁止应用内安装：如实给出路径，让用户去文件管理器手动装
    const QString msg =
        QStringLiteral("无法自动拉起安装器，请手动安装：%1").arg(m_downloadedPath);
    Logger::write(QStringLiteral("W"), QStringLiteral("[update] %1").arg(msg));
    emit notice(msg);
#else
    // 桌面发布物是压缩包：解压覆盖由用户自己做，这里只把所在目录打开
    const QFileInfo fi(m_downloadedPath);
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
    emit notice(QStringLiteral("更新包已下载到：%1").arg(fi.absolutePath()));
#endif
}

void UpdateChecker::openDownloadFolder()
{
    if (m_downloadedPath.isEmpty() || !QFileInfo::exists(m_downloadedPath)) {
        emit downloadFailed(QStringLiteral("更新包不存在，请重新下载"));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_downloadedPath).absolutePath()));
}
