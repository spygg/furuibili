#include "mediasession.h"

#include "logger.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>
#include <QCryptographicHash>

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QtCore/qcoreapplication_platform.h>
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QMetaObject>
#include <QMutex>
#include <jni.h>
#endif

namespace {
constexpr const char *kServiceClass = "cn/furui/bilibili/MediaSessionService";
}

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
namespace {
MediaSession *g_instance = nullptr;
QMutex g_commandMutex;

// Java 静态 native 回调：通知按钮/耳机/车机指令。参考福瑞音乐【同步直接调用】，
// 不走 QueuedConnection：息屏时 Qt 事件循环会被挂起数秒，投递会让媒体键「毫无反应」。
// handleCommand 只发信号（AutoConnection 自动排到接收者线程），本身很快。
void JNICALL onNativeCommand(JNIEnv *, jclass, jint action, jlong position)
{
    if (!g_instance)
        return;
    QMutexLocker lock(&g_commandMutex);
    g_instance->handleCommand(int(action), qlonglong(position));
}

// POST_NOTIFICATIONS（Android 13+）：不申请的话前台服务通知不显示，灵动岛就没有。
// requestPermissions 必须从 Android UI 线程发起（Qt 的 qtMainLoopThread 不是 UI 线程）。
void requestNotificationPermission()
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() {
        QJniEnvironment env;
        JNIEnv *jni = env.jniEnv();
        if (!jni)
            return;
        QJniObject activity = QJniObject::callStaticObjectMethod(
            "org/qtproject/qt/android/QtNative", "activity", "()Landroid/app/Activity;");
        if (!activity.isValid() || !activity.object())
            return;

        jclass buildCls = jni->FindClass("android/os/Build$VERSION");
        if (!buildCls) return;
        jfieldID sdkField = jni->GetStaticFieldID(buildCls, "SDK_INT", "I");
        const int sdk = sdkField ? jni->GetStaticIntField(buildCls, sdkField) : 0;
        jni->DeleteLocalRef(buildCls);
        if (sdk < 33)
            return;

        jclass ctxCls = jni->FindClass("android/content/Context");
        jmethodID check = ctxCls
                ? jni->GetMethodID(ctxCls, "checkSelfPermission", "(Ljava/lang/String;)I")
                : nullptr;
        jstring name = jni->NewStringUTF("android.permission.POST_NOTIFICATIONS");
        const bool granted = check && jni->CallIntMethod(activity.object(), check, name) == 0;
        jni->DeleteLocalRef(name);
        if (ctxCls) jni->DeleteLocalRef(ctxCls);
        if (granted)
            return;

        jclass strCls = jni->FindClass("java/lang/String");
        if (!strCls) return;
        jobjectArray arr = jni->NewObjectArray(1, strCls, nullptr);
        jstring perm = jni->NewStringUTF("android.permission.POST_NOTIFICATIONS");
        jni->SetObjectArrayElement(arr, 0, perm);
        jni->DeleteLocalRef(perm);
        jni->DeleteLocalRef(strCls);

        jclass actCls = jni->FindClass("android/app/Activity");
        if (actCls) {
            jmethodID request = jni->GetMethodID(actCls, "requestPermissions", "([Ljava/lang/String;I)V");
            if (request)
                jni->CallVoidMethod(activity.object(), request, arr, jint(0x4653));
            jni->DeleteLocalRef(actCls);
        }
        jni->DeleteLocalRef(arr);
        if (jni->ExceptionCheck())
            jni->ExceptionClear();
    });
}
} // namespace
#endif

MediaSession *MediaSession::instance()
{
    static MediaSession self;
    return &self;
}

MediaSession::MediaSession(QObject *parent)
    : QObject(parent)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    g_instance = this;
    bool jniOk = false;
    QJniEnvironment env;
    if (env.jniEnv()) {
        jclass clazz = env.jniEnv()->FindClass(kServiceClass);
        if (clazz) {
            JNINativeMethod method[] = {
                { const_cast<char *>("onNativeCommand"), const_cast<char *>("(IJ)V"),
                  reinterpret_cast<void *>(&onNativeCommand) },
            };
            if (env.jniEnv()->RegisterNatives(clazz, method, 1) == 0)
                jniOk = true;
            else
                env.checkAndClearExceptions();
            env.jniEnv()->DeleteLocalRef(clazz);
        } else {
            env.checkAndClearExceptions();
            Logger::write(QStringLiteral("W"),
                          QStringLiteral("[media] 找不到 MediaSessionService"));
        }
    }
    m_supported = jniOk;
    m_net = new QNetworkAccessManager(this);
    m_net->setTransferTimeout(15000);
#endif
}

MediaSession::~MediaSession()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (g_instance == this)
        g_instance = nullptr;
#endif
}

void MediaSession::update(const QString &title, const QString &subtitle,
                          const QString &coverUrl, double durationMs,
                          double positionMs, bool playing, const QString &bvid,
                          double playbackRate)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (!m_supported)
        return;
    const qint64 duration = qint64(durationMs);
    const qint64 position = qint64(positionMs);
    const double rate = playbackRate > 0.0 ? playbackRate : 1.0;
    const bool metaChanged = (m_title != title || m_subtitle != subtitle
                              || m_duration != duration || m_bvid != bvid);
    const bool playChanged = (m_playing != playing || m_position != position
                              || m_playbackRate != rate);
    const QString oldCoverLocal = m_coverLocal;

    m_title = title;
    m_subtitle = subtitle;
    m_bvid = bvid;
    m_duration = duration;
    m_position = position;
    m_playing = playing;
    m_playbackRate = rate;

    syncCover(coverUrl);
    const bool coverChanged = (oldCoverLocal != m_coverLocal);
    if (m_serviceStarted || playing) {
        ensureService();
        // 进度刷新只更新播放位置；标题 / 封面 / 时长没变就不反复跨 JNI 推元数据
        if (metaChanged || coverChanged || !m_metadataPushed)
            pushMetadata();
        if (playChanged || !m_playbackPushed)
            pushPlayback();
    }
#else
    Q_UNUSED(title); Q_UNUSED(subtitle); Q_UNUSED(coverUrl);
    Q_UNUSED(durationMs); Q_UNUSED(positionMs); Q_UNUSED(playing); Q_UNUSED(bvid);
    Q_UNUSED(playbackRate);
#endif
}

void MediaSession::hide()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (!m_supported)
        return;
    m_playing = false;
    if (!m_serviceStarted)
        return;
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid())
        return;
    QJniObject::callStaticMethod<void>(kServiceClass, "stop", "(Landroid/content/Context;)V",
                                       ctx.object());
    QJniEnvironment env;
    env.checkAndClearExceptions();
    m_serviceStarted = false;
    m_metadataPushed = false;
    m_playbackPushed = false;
    Logger::write(QStringLiteral("I"), QStringLiteral("[media] 停止前台服务"));
#endif
}

void MediaSession::ensureService()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (!m_supported || m_serviceStarted)
        return;
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid())
        return;
    QJniObject::callStaticMethod<void>(kServiceClass, "start", "(Landroid/content/Context;)V",
                                       ctx.object());
    QJniEnvironment env;
    if (env.checkAndClearExceptions()) {
        Logger::write(QStringLiteral("W"), QStringLiteral("[media] 启动前台服务失败"));
        return;
    }
    m_serviceStarted = true;
    m_metadataPushed = false;
    m_playbackPushed = false;
    if (!m_permissionRequested) {
        m_permissionRequested = true;
        requestNotificationPermission();
    }
    Logger::write(QStringLiteral("I"), QStringLiteral("[media] 启动前台服务"));
#endif
}

void MediaSession::pushMetadata()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QJniObject title = QJniObject::fromString(m_title);
    const QJniObject artist = QJniObject::fromString(m_subtitle);
    const QJniObject album = QJniObject::fromString(QStringLiteral("福瑞哔哩"));
    const QJniObject cover = QJniObject::fromString(m_coverLocal);
    QJniObject::callStaticMethod<void>(
        kServiceClass, "updateMetadata",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;J)V",
        title.object<jstring>(), artist.object<jstring>(), album.object<jstring>(),
        cover.object<jstring>(), jlong(m_duration));
    QJniEnvironment env;
    m_metadataPushed = !env.checkAndClearExceptions();
#endif
}

void MediaSession::pushPlayback()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QJniObject::callStaticMethod<void>(kServiceClass, "updatePlayback", "(ZJF)V",
                                       jboolean(m_playing), jlong(m_position),
                                       jfloat(m_playbackRate));
    QJniEnvironment env;
    m_playbackPushed = !env.checkAndClearExceptions();
#endif
}

void MediaSession::syncCover(const QString &url)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (url == m_coverRemote) {
        // 已缓存成功，或仍处于失败冷却期内：不要每次进度推送都重试下载
        if (!m_coverLocal.isEmpty() || now < m_coverRetryAfter)
            return;
    }
    // 快速切集时取消上一张未完成的封面下载，别让旧请求继续占网络/内存
    if (m_coverReply) {
        QNetworkReply *old = m_coverReply;
        m_coverReply = nullptr;
        old->disconnect(this);
        old->abort();
        old->deleteLater();
    }
    const bool sameUrl = (url == m_coverRemote);
    m_coverRemote = url;
    if (!sameUrl) {
        m_coverLocal.clear();
        m_coverRetryAfter = 0;
    }
    if (url.isEmpty())
        return;
    if (!url.startsWith(QLatin1String("http"))) {
        m_coverLocal = url.startsWith(QLatin1String("file:")) ? QUrl(url).toLocalFile() : url;
        return;
    }
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                        + QStringLiteral("/mediacover");
    QDir().mkpath(dir);
    const QString digest = QString::fromLatin1(
        QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex());
    const QString local = dir + QStringLiteral("/cover_") + digest + QStringLiteral(".img");
    if (QFileInfo(local).size() > 0) {
        m_coverLocal = local;
        return;
    }
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "Mozilla/5.0");
    req.setRawHeader("Referer", "https://www.bilibili.com/");
    QNetworkReply *reply = m_net->get(req);
    reply->setProperty("furui_cover_url", url);
    m_coverReply = reply;
    // 每个 reply 单独连接，abort 时 disconnect(this) 才能真正断开
    connect(reply, &QNetworkReply::finished, this, [this, reply] { onCoverFinished(reply); });
#else
    Q_UNUSED(url);
#endif
}

void MediaSession::onCoverFinished(QNetworkReply *reply)
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (m_coverReply == reply)
        m_coverReply = nullptr;
    const QByteArray data = reply->readAll();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool netOk = reply->error() == QNetworkReply::NoError;
    const QString url = reply->property("furui_cover_url").toString();
    reply->deleteLater();
    if (!netOk || status != 200 || data.isEmpty() || data.size() > 8 * 1024 * 1024
        || url.isEmpty() || url != m_coverRemote) {
        if (url == m_coverRemote && !url.isEmpty())
            m_coverRetryAfter = QDateTime::currentSecsSinceEpoch() + 300; // 5 分钟冷却后重试
        return;
    }
    QImage img;
    if (!img.loadFromData(data)) {
        m_coverRetryAfter = QDateTime::currentSecsSinceEpoch() + 300;
        return;
    }
    if (img.width() > 512 || img.height() > 512)
        img = img.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                        + QStringLiteral("/mediacover");
    QDir().mkpath(dir);
    const QString digest = QString::fromLatin1(
        QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex());
    const QString local = dir + QStringLiteral("/cover_") + digest + QStringLiteral(".img");
    QSaveFile f(local);
    if (f.open(QIODevice::WriteOnly) && img.save(&f, "JPEG", 85) && f.commit()) {
        m_coverLocal = local;
        m_coverRetryAfter = 0;
        // 封面缓存目录封顶 40 张（按修改时间保留最新），避免长期刷视频无限占盘
        const QFileInfoList covers = QDir(dir).entryInfoList(
            QStringList{QStringLiteral("cover_*.img")}, QDir::Files, QDir::Time);
        for (int i = 40; i < covers.size(); ++i)
            QFile::remove(covers.at(i).absoluteFilePath());
        if (m_serviceStarted)
            pushMetadata();
    } else {
        f.cancelWriting();
        QFile::remove(local);
        m_coverRetryAfter = QDateTime::currentSecsSinceEpoch() + 300;
    }
#else
    Q_UNUSED(reply);
#endif
}

void MediaSession::handleCommand(int action, qint64 position)
{
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[media] 收到命令 %1").arg(action));
    emit command(action, position);
}
