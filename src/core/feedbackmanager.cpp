#include "feedbackmanager.h"

#include "logger.h"
#include "version.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QUrl>
#include <QUrlQuery>

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
#include <QFileDialog>
#endif

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/qcoreapplication_platform.h>
#include <jni.h>
#endif

namespace {
constexpr const char *kHelperClass = "cn/furui/bilibili/FeedbackHelper";
constexpr const char *kFeedbackEmail = "justrock@outlook.com";
// 日志附件上限：512KB 足够还原崩溃前的上下文，又不会把邮件撑爆
constexpr qint64 kLogTailBytes = 512 * 1024;

bool isAppOwnedPhoto(const QString &path, const QString &ownedDir)
{
    // 只有位于本应用 feedback 目录下的文件才是本程序创建的副本；
    // 桌面端原图路径绝不能因为用户点了「移除」就被删掉。
    return QFileInfo(path).absolutePath() == QDir(ownedDir).absolutePath();
}
}

FeedbackManager *FeedbackManager::instance()
{
    static FeedbackManager self;
    return &self;
}

FeedbackManager::FeedbackManager(QObject *parent)
    : QObject(parent)
{
    // 清理上次没发出去的残留照片：照片列表只在内存里，进程重启后就找不到了，
    // 但文件还躺在磁盘上，不清会一直堆积
    const QString dir = ensurePhotoDir();
    QDir d(dir);
    if (d.exists()) {
        const QStringList stale = d.entryList(QDir::Files);
        for (const QString &name : stale)
            d.remove(name);
    }
    // 上次进程留下的日志快照可能含隐私，启动时一并清掉
    QDir temp(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    for (const QString &name : temp.entryList(QStringList{QStringLiteral("furui-feedback-log-*.txt")},
                                              QDir::Files))
        temp.remove(name);
}

FeedbackManager::~FeedbackManager()
{
    if (!m_logFile.isEmpty())
        QFile::remove(m_logFile);
}

QStringList FeedbackManager::photos() const
{
    return m_photos;
}

bool FeedbackManager::hasLog() const
{
    Logger *log = Logger::instance();
    return log->fileSize() > 0 || !log->recentText(1).trimmed().isEmpty();
}

QString FeedbackManager::email() const
{
    return QString::fromLatin1(kFeedbackEmail);
}

QString FeedbackManager::logSizeText() const
{
    if (!hasLog())
        return QStringLiteral("暂无日志");
    const qint64 n = qMin(Logger::instance()->fileSize(), kLogTailBytes);
    if (n <= 0)
        return QStringLiteral("最近日志");
    return QStringLiteral("最近日志 · %1 KB").arg(qMax<qint64>(1, n / 1024));
}

QString FeedbackManager::ensurePhotoDir() const
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/feedback");
    QDir().mkpath(dir);
    return dir;
}

void FeedbackManager::pickPhotos()
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Logger::write(QStringLiteral("I"), QStringLiteral("[feedback] pickPhotos 开始"));
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid()) {
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[feedback] 取不到 Android Context，放弃选图"));
        emit statusMessage(QStringLiteral("无法打开相册：应用上下文不可用"));
        return;
    }
    QJniObject::callStaticMethod<void>(
        kHelperClass, "pickPhotos", "(Landroid/content/Context;Ljava/lang/String;)V",
        context.object(), QJniObject::fromString(ensurePhotoDir()).object<jstring>());
    Logger::write(QStringLiteral("I"), QStringLiteral("[feedback] 已调起选图 Intent"));
#elif !defined(Q_OS_IOS)
    const QStringList files = QFileDialog::getOpenFileNames(
        nullptr, QStringLiteral("选择反馈照片"), QString(), QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp)"));
    if (!files.isEmpty())
        onPhotosReady(files);
#endif
}

void FeedbackManager::removePhoto(int index)
{
    if (index < 0 || index >= m_photos.size())
        return;
    const QString path = m_photos.takeAt(index);
    if (isAppOwnedPhoto(path, ensurePhotoDir()))
        QFile::remove(path);
    emit photosChanged();
    emit statusMessage(QStringLiteral("已删除 1 张照片，还剩 %1 张").arg(m_photos.size()));
}

void FeedbackManager::clearPhotos()
{
    if (m_photos.isEmpty())
        return;
    for (const QString &path : m_photos) {
        if (isAppOwnedPhoto(path, ensurePhotoDir()))
            QFile::remove(path);
    }
    m_photos.clear();
    emit photosChanged();
}

void FeedbackManager::onPhotosReady(const QStringList &paths)
{
    QStringList added;
    for (const QString &path : paths) {
        if (!QFileInfo::exists(path))
            continue;
        m_photos.append(path);
        added.append(QFileInfo(path).fileName());
    }
    if (added.isEmpty())
        return;
    emit photosChanged();
    emit statusMessage(QStringLiteral("已添加 %1 张照片").arg(added.size()));
}

QString FeedbackManager::deviceLabel() const
{
#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QJniObject label = QJniObject::callStaticObjectMethod(
        kHelperClass, "deviceLabel", "()Ljava/lang/String;");
    const QString s = label.toString();
    if (!s.isEmpty())
        return s;
#endif
    return QStringLiteral("%1 / %2").arg(QSysInfo::productType(), QSysInfo::productVersion());
}

QString FeedbackManager::prepareLog()
{
    Logger *log = Logger::instance();
    QByteArray tail = log->fileTail(kLogTailBytes);
    if (tail.isEmpty())
        tail = log->recentText(400).toUtf8();
    if (tail.trimmed().isEmpty())
        return QString();

    QTemporaryFile tmp(QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                       + QStringLiteral("/furui-feedback-log-XXXXXX.txt"));
    tmp.setAutoRemove(false);
    if (!tmp.open() || tmp.write(tail) != tail.size())
        return QString();
    tmp.close();
    const QString path = tmp.fileName();
    if (!m_logFile.isEmpty() && m_logFile != path)
        QFile::remove(m_logFile);
    m_logFile = path;
    return path;
}

QString FeedbackManager::envBlock() const
{
    return QStringLiteral("\n\n——\n版本：%1\n设备：%2\n时间：%3")
        .arg(QStringLiteral(FURUI_APP_VERSION), deviceLabel(),
             QDateTime::currentDateTime().toString(Qt::ISODate));
}

void FeedbackManager::copyToClipboard(const QString &body)
{
    const QString text = body.trimmed();
    if (text.isEmpty()) {
        emit statusMessage(QStringLiteral("先写点什么吧"));
        return;
    }
    QGuiApplication::clipboard()->setText(text + envBlock());
    emit statusMessage(QStringLiteral("反馈内容已复制，请粘贴到邮箱发给 %1")
                           .arg(QString::fromLatin1(kFeedbackEmail)));
}

bool FeedbackManager::send(const QString &body, bool includeLog)
{
    const QString text = body.trimmed();
    if (text.isEmpty()) {
        emit statusMessage(QStringLiteral("先写点什么吧"));
        return false;
    }

    const QString subject = QStringLiteral("福瑞哔哩反馈 · %1").arg(
        text.left(24).split('\n').first());

    QString fullText = text + envBlock();
    QStringList attachments = m_photos;

    if (includeLog) {
        const QString logFile = prepareLog();
        if (!logFile.isEmpty()) {
            attachments.append(logFile);
            fullText += QStringLiteral("\n附件：最近运行日志（%1）").arg(QFileInfo(logFile).fileName());
        } else {
            fullText += QStringLiteral("\n（当前没有可发送的日志）");
        }
    }

#if defined(Q_OS_ANDROID) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid()) {
        emit statusMessage(QStringLiteral("无法发送：应用上下文不可用"));
        return false;
    }

    // 构造 Java String[]，把本地路径交给 Java 侧做 FileProvider 转换
    QJniEnvironment jniEnv;
    JNIEnv *jni = jniEnv.jniEnv();
    jclass stringClass = jni->FindClass("java/lang/String");
    if (!stringClass) {
        jniEnv.checkAndClearExceptions();
        emit statusMessage(QStringLiteral("无法发送：系统 JNI 初始化失败"));
        return false;
    }
    jobjectArray arr = jni->NewObjectArray(jsize(attachments.size()), stringClass, nullptr);
    jni->DeleteLocalRef(stringClass);
    if (!arr) {
        jniEnv.checkAndClearExceptions();
        emit statusMessage(QStringLiteral("无法发送：系统 JNI 初始化失败"));
        return false;
    }
    for (int i = 0; i < attachments.size(); ++i) {
        const QJniObject s = QJniObject::fromString(attachments.at(i));
        jni->SetObjectArrayElement(arr, i, s.object<jstring>());
    }
    const bool ok = QJniObject::callStaticMethod<jboolean>(
        kHelperClass, "sendEmail",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)Z",
        context.object(), QJniObject::fromString(subject).object<jstring>(),
        QJniObject::fromString(fullText).object<jstring>(), arr);
    jni->DeleteLocalRef(arr);
    if (!ok) {
        emit statusMessage(QStringLiteral("没有找到邮件应用，可复制内容后发到 %1")
                               .arg(QString::fromLatin1(kFeedbackEmail)));
        return false;
    }
    emit statusMessage(QStringLiteral("已交给邮件应用，请在邮件里点发送"));
    return true;
#else
    // 桌面端：mailto 没有标准附件字段，把照片路径写进正文让用户手动加
    if (!attachments.isEmpty()) {
        fullText += QStringLiteral("\n\n照片文件（请手动添加为附件）：");
        for (const QString &path : attachments)
            fullText += QStringLiteral("\n- %1").arg(path);
    }
    QUrl url;
    url.setScheme(QStringLiteral("mailto"));
    url.setPath(QString::fromLatin1(kFeedbackEmail));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("subject"), subject);
    query.addQueryItem(QStringLiteral("body"), fullText);
    url.setQuery(query);
    if (!QDesktopServices::openUrl(url)) {
        emit statusMessage(QStringLiteral("无法打开系统邮件应用"));
        return false;
    }
    emit statusMessage(QStringLiteral("已打开邮件应用，请在邮件里点发送"));
    return true;
#endif
}

#ifdef Q_OS_ANDROID
void FeedbackManager::onPhotosPicked(const QStringList &paths)
{
    // 参数是 Java 侧已在后台流式写入 ensurePhotoDir() 的本地副本路径，不再是 content:// URI。
    if (paths.isEmpty()) {
        emit statusMessage(QStringLiteral("照片读取失败或超过 16MB 限制，请换一张试试"));
        return;
    }
    onPhotosReady(paths);
}

extern "C" JNIEXPORT void JNICALL
Java_cn_furui_bilibili_FeedbackHelper_onPhotosPicked(JNIEnv *env, jclass, jobjectArray array)
{
    QStringList paths;
    if (!array)
        return;
    const jsize n = env->GetArrayLength(array);
    for (jsize i = 0; i < n; ++i) {
        jstring item = static_cast<jstring>(env->GetObjectArrayElement(array, i));
        if (!item)
            continue;
        const char *chars = env->GetStringUTFChars(item, nullptr);
        if (chars) {
            paths.append(QString::fromUtf8(chars));
            env->ReleaseStringUTFChars(item, chars);
        }
        env->DeleteLocalRef(item);
    }
    FeedbackManager *manager = FeedbackManager::instance();
    QMetaObject::invokeMethod(manager, [manager, paths] { manager->onPhotosPicked(paths); },
                              Qt::QueuedConnection);
}
#endif
