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
#ifdef Q_OS_ANDROID
#include <QClipboard>
#include <QGuiApplication>
#endif
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QRunnable>
#include <QSaveFile>
#include <QSysInfo>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <climits>
#include <functional>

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
// 各家 ROM 的系统包安装器包名不同，先按已知列表探测（原生 / GSI 是
// com.android.packageinstaller，Google 版带 google 前缀，国内 ROM 各有前缀）。
QString findInstallerPackage(const QJniObject &context)
{
    static const QStringList known = {
        QStringLiteral("com.android.packageinstaller"),
        QStringLiteral("com.google.android.packageinstaller"),
        QStringLiteral("com.miui.packageinstaller"),
        QStringLiteral("com.huawei.android.packageinstaller"),
        QStringLiteral("com.oplus.packageinstaller"),
        QStringLiteral("com.coloros.packageinstaller"),
        QStringLiteral("com.samsung.android.packageinstaller"),
        QStringLiteral("com.android.packageinstaller2"),
    };
    QJniObject pm = context.callObjectMethod("getPackageManager",
                                             "()Landroid/content/pm/PackageManager;");
    if (!pm.isValid())
        return QString();
    for (const QString &name : known) {
        QJniObject info = pm.callObjectMethod(
            "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;",
            QJniObject::fromString(name).object<jstring>(), jint(0));
        QJniEnvironment env;
        // 没装会抛 NameNotFoundException，清掉即可（不清下一次 JNI 调用会崩）
        if (env.checkAndClearExceptions())
            continue;
        if (info.isValid())
            return name;
    }
    return QString();
}

// 已知列表没命中时，直接问 PackageManager「谁能处理这个 APK 意图」，
// 取包名里带 packageinstaller 的那个。清单里的 <queries> 保证这里看得见系统安装器，
// 否则 Android 11+ 的包可见性会把结果过滤成空。
QString installerFromQuery(const QJniObject &context, const QJniObject &intent)
{
    QJniObject pm = context.callObjectMethod("getPackageManager",
                                             "()Landroid/content/pm/PackageManager;");
    if (!pm.isValid())
        return QString();
    QJniObject list = pm.callObjectMethod("queryIntentActivities",
                                          "(Landroid/content/Intent;I)Ljava/util/List;",
                                          intent.object(), jint(0));
    QJniEnvironment env;
    if (env.checkAndClearExceptions() || !list.isValid())
        return QString();
    const jint n = list.callMethod<jint>("size", "()I");
    QStringList pkgs;
    for (jint i = 0; i < n; ++i) {
        QJniObject ri = list.callObjectMethod("get", "(I)Ljava/lang/Object;", i);
        if (!ri.isValid())
            continue;
        QJniObject ai = ri.getObjectField("activityInfo", "Landroid/content/pm/ActivityInfo;");
        if (!ai.isValid())
            continue;
        const QString p = ai.getObjectField("packageName", "Ljava/lang/String;").toString();
        if (!p.isEmpty() && !pkgs.contains(p))
            pkgs << p;
    }
    for (const QString &p : pkgs) {
        if (p.contains(QLatin1String("packageinstaller"), Qt::CaseInsensitive))
            return p;
    }
    // 只有一个候选（没有第三方 APK 管理器抢注）时也可以直接指定
    return pkgs.size() == 1 ? pkgs.first() : QString();
}

// Android 7+ 不允许 file:// 跨应用共享，必须经 FileProvider 转 content://。
// authority 用运行时包名拼（manifest 里声明的是 ${applicationId}.qtprovider），
// 写死包名会在改 applicationId 后找不到 provider。
//
// 每一步失败都要写清楚原因：这条链路上任何一环出错（provider 没配上、路径不在
// 白名单、缺 REQUEST_INSTALL_PACKAGES、ROM 没有安装器）在界面上都是同一句
// 安装结果。必须区分「已拉起安装器」和「缺安装未知应用授权」——后者系统只会弹
// 一句「出于安全考虑…」再给个「设置」按钮，用户多半直接按取消，看起来就是安装失败。
enum class InstallResult { Started, NeedPermission, Failed };

// 直接跳到本应用的「安装未知应用」授权页（Android 8+ 才有这个入口）
void openUnknownSourcesSettings(const QJniObject &context, const QString &pkg)
{
    QJniObject uri = QJniObject::callStaticObjectMethod(
        "android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
        QJniObject::fromString(QStringLiteral("package:") + pkg).object<jstring>());
    QJniObject intent(
        "android/content/Intent", "(Ljava/lang/String;)V",
        QJniObject::fromString(QStringLiteral("android.settings.MANAGE_UNKNOWN_APP_SOURCES"))
            .object<jstring>());
    intent.callObjectMethod("setData", "(Landroid/net/Uri;)Landroid/content/Intent;", uri.object());
    intent.callObjectMethod("addFlags", "(I)Landroid/content/Intent;", jint(0x10000000));
    context.callMethod<void>("startActivity", "(Landroid/content/Intent;)V", intent.object());
    QJniEnvironment env;
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose)) {
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[update] 打开「安装未知应用」设置页失败"));
        return;
    }
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 已打开「安装未知应用」设置页（%1）").arg(pkg));
}

// Android 8+ 装 APK 需要「安装未知应用」授权（appop REQUEST_INSTALL_PACKAGES）。
// 没授权时 PackageInstaller 只会给一句拦截提示，什么都不会发生。
bool canInstallPackages(const QJniObject &context)
{
    const jint sdkInt =
        QJniObject::getStaticField<jint>("android/os/Build$VERSION", "SDK_INT");
    if (sdkInt < 26)
        return true; // Android 8 之前走「设置 → 安全 → 未知来源」全局开关，无需判断
    QJniObject pm = context.callObjectMethod("getPackageManager",
                                             "()Landroid/content/pm/PackageManager;");
    if (!pm.isValid())
        return true; // 查不到就别拦，交给系统安装器自己判断
    const jboolean can = pm.callMethod<jboolean>("canRequestPackageInstalls", "()Z");
    QJniEnvironment env;
    if (env.checkAndClearExceptions())
        return true;
    return can;
}

// 「安装失败」，没有日志就只能靠猜。
InstallResult installApk(const QString &path, QString *error)
{
    auto fail = [error](const QString &why) {
        Logger::write(QStringLiteral("W"), QStringLiteral("[update] 拉起安装器失败：%1").arg(why));
        if (error)
            *error = why;
        return InstallResult::Failed;
    };

    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile())
        return fail(QStringLiteral("更新包不存在：%1").arg(path));
    if (fi.size() <= 0)
        return fail(QStringLiteral("更新包是空文件：%1").arg(path));
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 准备安装 %1（%2 字节）").arg(path).arg(fi.size()));

    // 用 Verbose 模式：JNI 异常的类名、消息、调用栈会经 qWarning 进 logcat
    QJniEnvironment env;
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return fail(QStringLiteral("拿不到 Android Context"));

    const QString pkg =
        context.callObjectMethod("getPackageName", "()Ljava/lang/String;").toString();
    const QString authority =
        (pkg.isEmpty() ? QStringLiteral("cn.furui.bilibili") : pkg) + QStringLiteral(".qtprovider");

    // 先确认「安装未知应用」已授权：未授权时拉安装器必然被拦，不如直接把用户
    // 送到授权页，回来再点一次就能装上。
    if (!canInstallPackages(context)) {
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[update] 未授权安装未知应用，跳转授权页"));
        openUnknownSourcesSettings(context, pkg);
        return InstallResult::NeedPermission;
    }

    QJniObject file("java/io/File", "(Ljava/lang/String;)V",
                    QJniObject::fromString(path).object<jstring>());
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose) || !file.isValid())
        return fail(QStringLiteral("构造 File 对象失败（JNI 异常见上）"));

    QJniObject uri = QJniObject::callStaticObjectMethod(
        "androidx/core/content/FileProvider", "getUriForFile",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/io/File;)Landroid/net/Uri;",
        context.object(), QJniObject::fromString(authority).object<jstring>(), file.object());
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose) || !uri.isValid())
        return fail(QStringLiteral("FileProvider 转换 content:// 失败（authority=%1）").arg(authority));

    const QString uriText =
        uri.callObjectMethod("toString", "()Ljava/lang/String;").toString();
    Logger::write(QStringLiteral("I"), QStringLiteral("[update] content uri = %1").arg(uriText));

    QJniObject intent("android/content/Intent", "()V");
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose) || !intent.isValid())
        return fail(QStringLiteral("构造 Intent 失败"));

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
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose))
        return fail(QStringLiteral("配置安装 Intent 失败"));

    // 不指定包名时，系统会把「VIEW + APK」弹成「打开方式」选择器（装了 MT管理器、
    // 某些输入法的设备上尤其明显：APK 助手/隔空传送都会出现在列表里）。用户点错
    // 或把选择器关掉，现象就是「点安装更新没反应/失败」。这里显式指向系统安装器。
    QString installer = findInstallerPackage(context);
    if (installer.isEmpty())
        installer = installerFromQuery(context, intent);
    if (!installer.isEmpty()) {
        intent.callObjectMethod("setPackage", "(Ljava/lang/String;)Landroid/content/Intent;",
                                QJniObject::fromString(installer).object<jstring>());
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 目标安装器 = %1").arg(installer));
    } else {
        Logger::write(QStringLiteral("W"),
                      QStringLiteral("[update] 未识别系统安装器，回退到系统选择器"));
    }
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose))
        return fail(QStringLiteral("指定安装器包名失败"));

    context.callMethod<void>("startActivity", "(Landroid/content/Intent;)V", intent.object());
    // 部分 ROM 没有安装器 Activity 会抛 ActivityNotFoundException；
    // JNI 侧的异常必须在这里清掉，否则下一次 JNI 调用会直接崩。
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose)) {
        // 缺 REQUEST_INSTALL_PACKAGES 时系统多半不抛异常而是「安装器起来又被挡掉」，
        // 所以这句提示要把系统设置的排查方向一起带上。
        return fail(QStringLiteral("系统拒绝启动安装器（检查「安装未知应用」权限）"));
    }

    Logger::write(QStringLiteral("I"), QStringLiteral("[update] 已拉起系统安装器"));
    return InstallResult::Started;
}
#endif

#ifdef Q_OS_ANDROID
// 复制到公共「下载」目录：真正的活在 Java 侧（MediaStore 分区存储），这里只做桥接。
// 返回实际展示名（系统可能加 (1)(2) 后缀），空串表示失败；失败原因 Java 侧写
// logcat（tag=FuruiUpdate），C++ 侧再记一条到应用日志。
QString androidCopyToDownloads(const QString &path, const QString &displayName)
{
    QJniEnvironment env;
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return QString();
    QJniObject r = QJniObject::callStaticObjectMethod(
        "cn/furui/bilibili/UpdateInstaller", "copyToDownloads",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        context.object(),
        QJniObject::fromString(path).object<jstring>(),
        QJniObject::fromString(displayName).object<jstring>());
    if (env.checkAndClearExceptions(QJniEnvironment::OutputMode::Verbose))
        return QString();
    return r.toString();
}
#endif

// ---------------------------------------------------------------- 第二段：校验

// 整包 SHA-256 放全局线程池：几十 MB 在手机上算一次要几百毫秒，放 GUI 线程会把
// 进度条自己的动画卡住，看起来就像「校验到一半死掉了」。每 1 MiB 回投一次进度。
class HashRunnable : public QRunnable
{
public:
    HashRunnable(const QString &path, quint64 gen, std::function<void(quint64, int)> progress,
                 std::function<void(quint64, const QString &, const QString &)> done)
        : m_path(path), m_gen(gen), m_progress(std::move(progress)), m_done(std::move(done))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        QFile f(m_path);
        if (!f.open(QIODevice::ReadOnly)) {
            m_done(m_gen, QString(), QStringLiteral("无法读取更新包：%1").arg(f.errorString()));
            return;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const qint64 total = f.size();
        qint64 read = 0;
        int lastPct = -1;
        while (!f.atEnd()) {
            const QByteArray chunk = f.read(1 << 20);
            if (chunk.isEmpty() && f.error() != QFileDevice::NoError) {
                m_done(m_gen, QString(),
                       QStringLiteral("读取更新包失败：%1").arg(f.errorString()));
                return;
            }
            hash.addData(chunk);
            read += chunk.size();
            const int pct = total > 0 ? int(read * 100 / total) : -1;
            if (pct != lastPct) {
                lastPct = pct;
                m_progress(m_gen, pct);
            }
        }
        m_done(m_gen, QString::fromLatin1(hash.result().toHex()), QString());
    }

private:
    QString m_path;
    quint64 m_gen;
    std::function<void(quint64, int)> m_progress;
    std::function<void(quint64, const QString &, const QString &)> m_done;
};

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
    setStage(QStringLiteral("checking"));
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
            // 顺手记下官方资产的 size / digest：第二段校验要用它当信任根。
            // API 拿不到（限流/被墙）时只是没有 digest，校验退化为大小+结构检查。
            rememberAssetMeta(obj);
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
    setStage(QStringLiteral("idle"));
    emit stateChanged();
    emit checkFinished(false, m_lastResult);
}

// 官方 release 里当前平台资产的 size / digest 就是第二段校验的信任根。
// digest 形如 "sha256:<hex>"（GitHub 对新上传资产提供），老资产可能为空 ——
// 为空时第二段退化为「大小 + 包结构」检查，仍然比不校验强。
void UpdateChecker::rememberAssetMeta(const QJsonObject &release)
{
    m_expectedSha256.clear();
    m_expectedSize = 0;
    m_assetName.clear();

    const QString want = releaseAsset();
    const QJsonArray assets = release.value(QLatin1String("assets")).toArray();
    for (const QJsonValue &v : assets) {
        const QJsonObject a = v.toObject();
        const QString name = a.value(QLatin1String("name")).toString();
        if (name != want)
            continue;
        m_assetName = name;
        m_expectedSize = qint64(a.value(QLatin1String("size")).toDouble());
        const QString digest = a.value(QLatin1String("digest")).toString();
        if (digest.startsWith(QLatin1String("sha256:"), Qt::CaseInsensitive))
            m_expectedSha256 = digest.mid(7).trimmed().toLower();
        break;
    }
    if (!m_assetName.isEmpty()) {
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 官方资产 %1 size=%2 digest=%3")
                          .arg(m_assetName)
                          .arg(m_expectedSize)
                          .arg(m_expectedSha256.isEmpty()
                                   ? QStringLiteral("(无，退化为结构校验)")
                                   : m_expectedSha256.left(16) + QStringLiteral("…")));
    }
}

void UpdateChecker::setStage(const QString &stage)
{
    if (m_stage == stage)
        return;
    m_stage = stage;
    emit stateChanged();
}

QString UpdateChecker::packageName() const
{
    return m_assetName.isEmpty() ? releaseAsset() : m_assetName;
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

    // 清单可以自带校验值（{"sha256": {"android": "…"}} 或直接 "sha256": "…"）。
    // 这是 GitHub API 拿不到 digest 时的补充手段（API 限流/被墙、自建镜像发版），
    // 也是本地用假清单演练「下载→校验」整条链路的入口。
    const QString pkey = platformKey();
    if (obj.contains(QLatin1String("sha256"))) {
        const QJsonValue sv = obj.value(QLatin1String("sha256"));
        const QString hex = sv.isObject() ? sv.toObject().value(pkey).toString()
                                          : sv.toString();
        if (!hex.trimmed().isEmpty())
            m_expectedSha256 = hex.trimmed().toLower();
    }
    if (obj.contains(QLatin1String("size"))) {
        const QJsonValue sv = obj.value(QLatin1String("size"));
        const double bytes = sv.isObject() ? sv.toObject().value(pkey).toDouble() : sv.toDouble();
        if (bytes > 0)
            m_expectedSize = qint64(bytes);
    }

    const bool has = hasUpdate();
    m_lastResult = has ? QString() : QStringLiteral("已是最新版本");
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 本地 %1，远端 %2，%3")
                      .arg(localVersion(), remote,
                           has ? QStringLiteral("有更新") : QStringLiteral("已是最新")));
    setStage(QStringLiteral("idle"));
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
        setStage(QStringLiteral("failed"));
        emit stateChanged();
        emit downloadFailed(QStringLiteral("未找到当前平台的更新包下载地址"));
        return;
    }

    const QString path = targetPath();
    auto out = std::make_shared<QSaveFile>(path);
    if (!out->open(QIODevice::WriteOnly)) {
        m_downloading = false;
        m_progress = 0;
        setStage(QStringLiteral("failed"));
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
    setStage(QStringLiteral("downloading"));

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
                if (p != m_progress || received != m_downloadedBytes || total != m_totalBytes) {
                    m_progress = p;
                    m_downloadedBytes = received;
                    m_totalBytes = total > 0 ? total : m_totalBytes;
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
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 下载完成：%1（%2 字节）")
                          .arg(path)
                          .arg(QFileInfo(path).size()));
        // 第一段结束，直接进第二段（校验）。下载完就 emit downloadFinished 的老做法
        // 等于「没校验就把包当成品」，而下载线路里包含第三方代理，不能这么信任。
        beginVerify(path, gen);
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
    setStage(QStringLiteral("failed"));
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
    const QString name =
        QStringLiteral("FuruiBilibili-v%1-%2.%3").arg(version, platformKey(), suffix);

    // 更新目录里的历史垃圾：真机上实测会留下三类东西 ——
    //   1) 上一版/上上版的整包 APK（每版 30+ MB，几个版本就是上百 MB）
    //   2) QSaveFile 中途被打断留下 0 字节的 `xxx.apk.XXXXXX` 半成品
    //   3) 校验失败删包后残留的空壳
    // 这里在每次开新下载时清一遍：临时半成品一律删，旧包只留最近的一个
    // （留一个是为了「装完发现是坏包，退回上一版还能手动装」）。
    const QFileInfoList olds = dir.entryInfoList(QDir::Files, QDir::Time);
    int keptOld = 0;
    for (const QFileInfo &fi : olds) {
        const QString fn = fi.fileName();
        if (fn == name)
            continue;
        const bool temp = fn.contains(QLatin1String(".apk."));
        if (temp || keptOld >= 1) {
            if (QFile::remove(fi.absoluteFilePath()))
                Logger::write(QStringLiteral("I"),
                              QStringLiteral("[update] 清理更新目录：%1（%2 字节）")
                                  .arg(fn)
                                  .arg(fi.size()));
            continue;
        }
        ++keptOld;
    }
    return dir.filePath(name);
}

// ---------------------------------------------------------------- 第二段：校验
//
// 为什么必须有这一段：下载线路里包含第三方代理（ghproxy 之类），它有能力返回
// 任意内容。只有和 GitHub 官方 release 的 digest 对上，才说明落盘的包就是发布
// 出来的那个。校验不通过一律删包并重新走队列，绝不把坏包交给系统安装器。
void UpdateChecker::beginVerify(const QString &path, quint64 gen)
{
    if (gen != m_gen)
        return;
    m_verifying = true;
    m_verifyProgress = -1;
    m_downloading = false;
    m_progress = 100;
    setStage(QStringLiteral("verifying"));
    emit stateChanged();

    const qint64 actualSize = QFileInfo(path).size();
    m_pendingPath = path;
    if (m_expectedSize > 0 && actualSize != m_expectedSize) {
        finishVerify(path, false,
                     QStringLiteral("更新包大小不符（应为 %1 字节，实际 %2 字节）")
                         .arg(m_expectedSize)
                         .arg(actualSize));
        return;
    }

    // 没有官方 digest 可比时，至少确认它是 ZIP/APK/ELF 而不是代理塞回来的 HTML 错误页
    if (m_expectedSha256.isEmpty()) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            finishVerify(path, false, QStringLiteral("无法读取更新包：%1").arg(f.errorString()));
            return;
        }
        const QByteArray head = f.read(4096);
        f.close();
        if (!looksLikeAsset(head)) {
            finishVerify(path, false, QStringLiteral("更新包不是有效的安装包（文件头不符）"));
            return;
        }
        m_verifyProgress = 100;
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 无官方 digest，仅做结构校验（%1 字节）").arg(actualSize));
        finishVerify(path, true, QString());
        return;
    }

    const auto progress = [this](quint64 g, int pct) {
        QMetaObject::invokeMethod(
            this,
            [this, g, pct] {
                if (g != m_gen || !m_verifying || pct == m_verifyProgress)
                    return;
                m_verifyProgress = pct;
                emit stateChanged();
            },
            Qt::QueuedConnection);
    };
    const auto done = [this](quint64 g, const QString &sha, const QString &err) {
        QMetaObject::invokeMethod(
            this,
            [this, g, sha, err] {
                if (g != m_gen)
                    return;
                // path 由外部闭包带不进来（Runnable 只回传内容），这里从成员取：
                // beginVerify 已把落盘路径记在 m_pendingPath
                if (!err.isEmpty()) {
                    finishVerify(m_pendingPath, false, err);
                    return;
                }
                if (sha.compare(m_expectedSha256, Qt::CaseInsensitive) != 0) {
                    finishVerify(m_pendingPath, false,
                                 QStringLiteral("SHA-256 校验失败（包可能被篡改或下载不完整）"));
                    return;
                }
                finishVerify(m_pendingPath, true, QString());
            },
            Qt::QueuedConnection);
    };
    QThreadPool::globalInstance()->start(new HashRunnable(path, gen, progress, done));
}

void UpdateChecker::finishVerify(QString path, bool ok, const QString &why)
{
    m_verifying = false;
    m_pendingPath.clear();

    if (!ok) {
        m_verifyProgress = -1;
        m_progress = 0;
        m_downloadedPath.clear();
        m_copiedName.clear();
        // 坏包必须删掉：留着的话下次点「安装更新」会把旧包交给安装器
        QFile::remove(path);
        Logger::write(QStringLiteral("W"), QStringLiteral("[update] 校验失败：%1").arg(why));
        setStage(QStringLiteral("failed"));
        m_lastResult = why;
        emit downloadFailed(why);
        return;
    }

    m_verifyProgress = 100;
    m_downloadedPath = path;
    m_copiedName.clear();
    Logger::write(QStringLiteral("I"), QStringLiteral("[update] 校验通过：%1").arg(path));
    afterVerified();
}

void UpdateChecker::afterVerified()
{
    setStage(QStringLiteral("ready"));
    emit stateChanged();
    emit downloadFinished(m_downloadedPath);

    // 下载完就自动装（与福瑞音乐一致）：用户点「下载更新」的意图就是装上，
    // 再让他点一次纯属多余。校验没过时根本走不到这里。
    QTimer::singleShot(600, this, [this] {
        if (m_stage != QLatin1String("ready") || m_downloadedPath.isEmpty())
            return;   // 期间被取消 / 重新下载 / 已安装
        emit notice(QStringLiteral("校验通过，正在调用系统安装…"));
        installUpdate();
    });
}

QString UpdateChecker::copyToDownloads()
{
    if (m_downloadedPath.isEmpty() || !QFileInfo::exists(m_downloadedPath)) {
        emit notice(QStringLiteral("更新包不存在，请先下载"));
        return QString();
    }
    const QString name = packageName();
    QString copied;
#ifdef Q_OS_ANDROID
    copied = androidCopyToDownloads(m_downloadedPath, name);
#else
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    if (!dir.isEmpty() && QDir().mkpath(dir)) {
        const QString dest = QDir(dir).filePath(name);
        // 同名先删：QFile::copy 不会覆盖，留着会让用户以为复制成功了
        QFile::remove(dest);
        if (QFile::copy(m_downloadedPath, dest))
            copied = name;
    }
#endif
    if (copied.isEmpty()) {
        Logger::write(QStringLiteral("W"), QStringLiteral("[update] 复制到下载目录失败"));
        emit notice(QStringLiteral("复制到下载目录失败（可改用「打开所在目录」）"));
        return QString();
    }
    m_copiedName = copied;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 已复制到下载目录：%1").arg(copied));
    emit notice(QStringLiteral("已复制到「下载」目录：%1").arg(copied));
    emit stateChanged();
    return copied;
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
    m_verifying = false;
    m_progress = -1;
    m_verifyProgress = -1;
    m_downloadedBytes = 0;
    m_totalBytes = m_expectedSize > 0 ? m_expectedSize : 0;
    m_copiedName.clear();
    m_downloadedPath.clear();
    m_pendingPath.clear();
    m_queue.clear();
    m_queueIndex = 0;
    setStage(QStringLiteral("probing"));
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
    if (!m_downloading && !m_verifying)
        return;
    m_downloading = false;
    m_verifying = false;
    m_progress = 0;
    m_verifyProgress = -1;
    m_downloadedBytes = 0;
    m_copiedName.clear();
    m_downloadedPath.clear();
    m_pendingPath.clear();
    setStage(QStringLiteral("idle"));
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
    QString reason;
    const InstallResult r = installApk(m_downloadedPath, &reason);
    if (r == InstallResult::Started)
        return;
    if (r == InstallResult::NeedPermission) {
        // 授权页已经打开了：给一句明确的下一步，比让用户对着系统提示猜要好
        emit notice(QStringLiteral("请允许「福瑞哔哩」安装应用，然后再次点「安装更新」"));
        return;
    }
    // 其它情况（ROM 没有安装器 / provider 异常等）：原因本身已经写清楚了
    emit notice(QStringLiteral("无法拉起安装器：%1").arg(reason));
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
    const QString dir = QFileInfo(m_downloadedPath).absolutePath();
#ifdef Q_OS_ANDROID
    // Android 上这个文件在应用私有目录（/data/user/0/<pkg>/files/update），
    // 文件管理器根本进不去；file:// 交给别的应用还会被 FileUriExposedException 拦。
    // 退化为「把路径放进剪贴板」，比打开一个空目录有用。
    QGuiApplication::clipboard()->setText(m_downloadedPath);
    emit notice(QStringLiteral("安装包路径已复制，可在文件管理器中粘贴定位"));
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
#endif
}
