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
#include <QGuiApplication>   // applicationStateChanged：前后台切换只用于「别把停滞当线路坏」
#ifdef Q_OS_ANDROID
#include <QClipboard>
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
// 清单/Release API 响应体上限（正常只有几 KB），防止异常镜像撑爆内存
constexpr qint64 kMetaBodyLimit = 512 * 1024;
// 更新包绝对大小上限（防御无元数据时恶意响应无限写盘）
constexpr qint64 kUpdatePackageLimit = 1024LL * 1024 * 1024;

#ifdef Q_OS_ANDROID
constexpr const char *kUpdateServiceClass = "cn/furui/bilibili/UpdateService";

// 升级下载的前台服务（dataSync）+ WakeLock：点完下载就切后台/锁屏时，
// 没有前台服务的后台进程会被 ColorOS 之类冻结，下载停在原地直到空闲超时。
void keepAliveBegin(const QString &text, int percent)
{
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;
    const QJniObject jText = QJniObject::fromString(text);
    QJniEnvironment env;
    QJniObject::callStaticMethod<void>(kUpdateServiceClass, "start",
                                       "(Landroid/content/Context;Ljava/lang/String;I)V",
                                       context.object(), jText.object(), jint(percent));
    if (env.checkAndClearExceptions())
        qWarning() << "[update] 启动下载前台服务失败";
}

void keepAliveStatus(const QString &text, int percent)
{
    const QJniObject jText = QJniObject::fromString(text);
    QJniEnvironment env;
    QJniObject::callStaticMethod<void>(kUpdateServiceClass, "setStatus",
                                       "(Ljava/lang/String;I)V", jText.object(), jint(percent));
    if (env.checkAndClearExceptions())
        qWarning() << "[update] 更新下载通知失败";
}

void keepAliveEnd()
{
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return;
    QJniEnvironment env;
    QJniObject::callStaticMethod<void>(kUpdateServiceClass, "stop",
                                       "(Landroid/content/Context;)V", context.object());
    if (env.checkAndClearExceptions())
        qWarning() << "[update] 停止下载前台服务失败";
}
#endif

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

// GitHub Releases 在国内直连经常慢/超时/打不开。这里维护一组公开可用的反向代理前缀，
// 下载前用 Range 探测挑选当前网络下最快且返回真安装包的一条（与福瑞音乐一致）。
// 约定用法是「前缀 + 完整原始 github.com URL」。探测是运行时做的，某条失效不影响其它条，
// 也不写死顺序。
QStringList githubProxyPrefixes()
{
    return {
        QStringLiteral("https://gh-proxy.com/"),
        QStringLiteral("https://gh-proxy.org/"),
        QStringLiteral("https://ghproxy.net/"),
        QStringLiteral("https://ghfast.top/"),
        QStringLiteral("https://githubproxy.cc/"),
        QStringLiteral("https://gh.llkk.cc/"),
        QStringLiteral("https://mirror.ghproxy.com/"),
        QStringLiteral("https://github.moeyy.xyz/"),
        QStringLiteral("https://ghp.ci/"),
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
    urls << QUrl(QStringLiteral("https://gcore.jsdelivr.net/gh/%1@%2/")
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

bool isSha256Hex(const QString &v)
{
    if (v.size() != 64)
        return false;
    for (const QChar ch : v) {
        if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
              || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f')
                  || (ch >= QLatin1Char('A') && ch <= QLatin1Char('F')))))
            return false;
    }
    return true;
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

// 拉起安装器之前先判断这个 APK 到底装不装得上（照福瑞音乐）。国产 ROM 对
// INSTALL_FAILED_ALREADY_EXISTS / UPDATE_INCOMPATIBLE 的提示都是一句含糊的
// 「应用已安装」，用户看不出真正原因；这里把两种根因提前拦下并给出可操作提示。
// 签名取 PackageInfo.signatures[0]（V1/V2/V3 都体现在这里）。
//   返回 0 可安装；1 与已装应用签名不同；2 versionCode 不高于已装版本；
//   -1 判断不了（放行，交给系统安装器）。
int androidApkInstallability(const QString &path)
{
    QJniEnvironment env;
    QJniObject context = QNativeInterface::QAndroidApplication::context();
    if (!context.isValid())
        return -1;
    QJniObject pm = context.callObjectMethod("getPackageManager",
                                             "()Landroid/content/pm/PackageManager;");
    if (!pm.isValid())
        return -1;
    const QJniObject jPath = QJniObject::fromString(path);
    // 包名必须运行时取，写死会在改 applicationId 后查不到当前包
    const QJniObject jPkg = context.callObjectMethod("getPackageName",
                                                     "()Ljava/lang/String;");
    const jint flags = 64; // PackageManager.GET_SIGNATURES
    QJniObject archive = pm.callObjectMethod(
        "getPackageArchiveInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;",
        jPath.object<jstring>(), flags);
    QJniObject current = pm.callObjectMethod(
        "getPackageInfo", "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;",
        jPkg.object<jstring>(), flags);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return -1;
    }
    if (!archive.isValid() || !current.isValid())
        return -1;

    const jint apkCode = archive.getField<jint>("versionCode");
    const jint curCode = current.getField<jint>("versionCode");
    // 相同 versionCode 装上去只会得到「应用已安装」；旧版本会被系统直接拒绝
    if (apkCode > 0 && apkCode <= curCode)
        return 2;

    const QJniObject apkSigs =
        archive.getObjectField("signatures", "[Landroid/content/pm/Signature;");
    const QJniObject curSigs =
        current.getObjectField("signatures", "[Landroid/content/pm/Signature;");
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return -1;
    }
    if (!apkSigs.isValid() || !curSigs.isValid())
        return -1;
    jobjectArray a = static_cast<jobjectArray>(apkSigs.object<jobject>());
    jobjectArray c = static_cast<jobjectArray>(curSigs.object<jobject>());
    if (!a || !c || env->GetArrayLength(a) == 0 || env->GetArrayLength(c) == 0)
        return -1;
    jobject sa = env->GetObjectArrayElement(a, 0);
    jobject sc = env->GetObjectArrayElement(c, 0);
    QJniObject sigA(sa), sigC(sc);
    const QString hexA =
        sigA.callObjectMethod("toCharsString", "()Ljava/lang/String;").toString();
    const QString hexC =
        sigC.callObjectMethod("toCharsString", "()Ljava/lang/String;").toString();
    env->DeleteLocalRef(sa);
    env->DeleteLocalRef(sc);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return -1;
    }
    if (hexA.isEmpty() || hexC.isEmpty())
        return -1;
    return hexA.compare(hexC, Qt::CaseInsensitive) == 0 ? 0 : 1;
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

// ---------------------------------------------------------------- 校验

// 整包 SHA-256 放全局线程池：几十 MB 在手机上算一次要几百毫秒，放 GUI 线程会卡住界面。
// 与福瑞音乐的 PackageVerifier 一致：校验阶段不回投分段进度，只回传最终哈希，
// 界面上始终只有一条进度（下载那条），校验期间沿用下载完成值。
class HashRunnable : public QRunnable
{
public:
    HashRunnable(const QString &path, quint64 gen, std::shared_ptr<std::atomic_bool> cancel,
                 std::function<void(quint64, const QString &, const QString &)> done)
        : m_path(path), m_gen(gen), m_cancel(std::move(cancel)), m_done(std::move(done))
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
        while (!f.atEnd()) {
            if (m_cancel && m_cancel->load()) {
                m_done(m_gen, QString(), QStringLiteral("校验已取消"));
                return;
            }
            const QByteArray chunk = f.read(1 << 20);
            if (chunk.isEmpty() && f.error() != QFileDevice::NoError) {
                m_done(m_gen, QString(),
                       QStringLiteral("读取更新包失败：%1").arg(f.errorString()));
                return;
            }
            hash.addData(chunk);
        }
        m_done(m_gen, QString::fromLatin1(hash.result().toHex()), QString());
    }

private:
    QString m_path;
    quint64 m_gen;
    std::shared_ptr<std::atomic_bool> m_cancel;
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
    QList<QPointer<QNetworkReply>> replies;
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
    // 前后台切换只在这里被「看见」：切后台不取消下载（前台服务保活），
    // 真被冻结导致空闲超时时按暂停处理，回前台接着下当前这条线路。
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        m_appActive = app->applicationState() == Qt::ApplicationActive;
        connect(app, &QGuiApplication::applicationStateChanged, this,
                &UpdateChecker::onApplicationStateChanged);
    }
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
    QNetworkReply *reply = m_net->get(req);
    // 边收边限制响应体：超过上限立刻中止，绝不在内存里囤整包。
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > kMetaBodyLimit) {
            reply->setProperty("furui_meta_oversize", true);
            reply->abort();
        }
    });
    return reply;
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
    m_expectedSha256.clear();
    m_expectedSize = 0;
    m_assetName.clear();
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
        if (reply->error() == QNetworkReply::NoError
            && !reply->property("furui_meta_oversize").toBool()) {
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
        state->replies.append(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, state, url] {
            reply->deleteLater();
            QString version;
            QJsonObject obj;
            if (reply->error() == QNetworkReply::NoError
                && !reply->property("furui_meta_oversize").toBool()) {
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
    // 已经有结论后中止仍在途的其它镜像请求，避免继续占用连接/CPU
    for (const QPointer<QNetworkReply> &probe : state->replies) {
        if (probe && probe->isRunning())
            probe->abort();
    }

    // API 给出的最新 tag 是可信根：镜像缓存比它旧时不能覆盖，回退到 API 版本
    const bool mirrorUsable = !state->bestVersion.isEmpty()
        && (state->apiVersion.isEmpty()
            || compareVersion(state->bestVersion, state->apiVersion) >= 0);
    if (mirrorUsable) {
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

// 官方 release 里当前平台资产的 size / digest 就是第二段校验的信任根。
// digest 形如 "sha256:<hex>"（GitHub 对新上传资产提供），老资产可能为空 ——
// 为空时没有可信摘要，校验阶段会拒绝安装并删除更新包。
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
        if (digest.startsWith(QLatin1String("sha256:"), Qt::CaseInsensitive)) {
            const QString hex = digest.mid(7).trimmed().toLower();
            if (isSha256Hex(hex))
                m_expectedSha256 = hex;
        }
        break;
    }
    if (!m_assetName.isEmpty()) {
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 官方资产 %1 size=%2 digest=%3")
                          .arg(m_assetName)
                          .arg(m_expectedSize)
                          .arg(m_expectedSha256.isEmpty()
                                   ? QStringLiteral("(缺失，将拒绝安装)")
                                   : m_expectedSha256.left(16) + QStringLiteral("…")));
    }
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

    // 只有显式本地/自建清单（--update-manifest 演练）才信任清单自带的摘要与大小；
    // 普通镜像清单不可覆盖官方 GitHub API 给出的信任根，否则中间人可同时改写清单和摘要。
    if (!m_manifestOverride.isEmpty()) {
        const QString pkey = platformKey();
        if (obj.contains(QLatin1String("sha256"))) {
            const QJsonValue sv = obj.value(QLatin1String("sha256"));
            const QString hex = sv.isObject() ? sv.toObject().value(pkey).toString()
                                              : sv.toString();
            const QString trimmed = hex.trimmed().toLower();
            if (isSha256Hex(trimmed))
                m_expectedSha256 = trimmed;
        }
        if (obj.contains(QLatin1String("size"))) {
            const QJsonValue sv = obj.value(QLatin1String("size"));
            const double bytes = sv.isObject() ? sv.toObject().value(pkey).toDouble()
                                               : sv.toDouble();
            if (bytes > 0 && bytes <= double(kUpdatePackageLimit))
                m_expectedSize = qint64(bytes);
        }
    }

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
        // 关键背压：很多反代忽略 Range 直接回 200 整包。限制 QNAM 读缓冲为 16KB，
        // 并在收够 1KB（已足够判 zip/ELF 魔数与状态码）后立即中止，既不把 30MB
        // 整包吸进内存，也不白白把整包流量下完再丢弃。
        reply->setReadBufferSize(16 * 1024);
        m_probeReplies.append(reply);

        auto finished = std::make_shared<bool>(false);
        auto conclude = std::make_shared<std::function<void()>>([this, reply, state, urlString, clock,
                                                               candidates, gen, finished] {
            if (*finished)
                return;
            *finished = true;
            m_probeReplies.removeAll(reply);

            if (gen != m_gen) {
                reply->disconnect(this);
                reply->abort();
                reply->deleteLater();
                return;
            }

            ProbeState::Item item;
            item.url = urlString;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray head = reply->read(2048);
            const bool netOk = (reply->error() == QNetworkReply::NoError);
            item.valid = netOk && (status == 200 || status == 206) && looksLikeAsset(head);
            item.elapsedMs = clock->elapsed();

            // 先断信号再 abort，防止 abort 同步发出 finished 二次进入
            reply->disconnect(this);
            reply->abort();
            reply->deleteLater();

            state->items.append(item);
            Logger::write(QStringLiteral("I"),
                          QStringLiteral("[update] 线路 %1 → %2（status=%3, %4ms）")
                              .arg(urlString, item.valid ? QStringLiteral("OK")
                                                         : QStringLiteral("不可用"))
                              .arg(status)
                              .arg(item.elapsedMs));
            if (--state->pending > 0)
                return;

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

        connect(reply, &QNetworkReply::readyRead, this, [conclude, reply] {
            if (reply->bytesAvailable() >= 1024)
                (*conclude)();
        });
        connect(reply, &QNetworkReply::finished, this, [conclude] {
            (*conclude)();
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
        stopKeepAlive();
        emit stateChanged();
        emit downloadFailed(QStringLiteral("未找到当前平台的更新包下载地址"));
        return;
    }

    const QString path = targetPath();
    auto out = std::make_shared<QSaveFile>(path);
    if (!out->open(QIODevice::WriteOnly)) {
        m_downloading = false;
        m_progress = 0;
        stopKeepAlive();
        emit stateChanged();
        emit downloadFailed(QStringLiteral("无法写入更新包：%1").arg(out->errorString()));
        return;
    }

    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 开始下载 %1 → %2").arg(urlString, path));

    // 从这里起挂前台服务 + WakeLock：用户点完下载常常立刻切后台/锁屏，
    // 没有前台服务会被系统冻结（空闲超时→误判线路失败→丢进度）
    m_paused = false;
    startKeepAlive();

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
    req.setTransferTimeout(kDownloadIdleTimeoutMs);
    QNetworkReply *reply = m_net->get(req);
    m_downloadReply = reply;
    reply->setReadBufferSize(1 << 20);

    // 传输超时会被任何一点新数据刷新：异常线路每秒挤 1 字节即可无限续命。
    // 独立看门狗按固定窗口检查实际落盘推进量，低于阈值即中断并回退下一条线路。
    auto *trickleTimer = new QTimer(reply);
    trickleTimer->setInterval(kDownloadIdleTimeoutMs);
    auto lastBytes = std::make_shared<qint64>(0);
    connect(trickleTimer, &QTimer::timeout, this, [this, reply, out, gen, lastBytes] {
        if (gen != m_gen)
            return;
        const qint64 written = out->size();
        if (written - *lastBytes < 16 * 1024) {
            reply->setProperty("furui_fail",
                               QStringLiteral("下载速度过慢或连接停滞，已切换线路"));
            reply->abort();
            return;
        }
        *lastBytes = written;
    });
    trickleTimer->start();

    connect(reply, &QNetworkReply::readyRead, this, [this, reply, out, gen] {
        if (gen != m_gen)
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        const qint64 nextSize = out->size() + chunk.size();
        const qint64 limit = m_expectedSize > 0 ? m_expectedSize : kUpdatePackageLimit;
        if (nextSize > limit) {
            reply->setProperty("furui_fail",
                               m_expectedSize > 0
                                   ? QStringLiteral("更新包大小超出预期（应为 %1 字节）")
                                         .arg(m_expectedSize)
                                   : QStringLiteral("更新包大小超过上限"));
            reply->abort();
            return;
        }
        if (out->write(chunk) != chunk.size()) {
            reply->setProperty("furui_fail",
                               QStringLiteral("写入更新包失败：%1").arg(out->errorString()));
            reply->abort();
        }
    });
    // 与福瑞音乐一致：只有一条进度（0..100，总量未知为 -1），校验不再单列一段
    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, gen](qint64 received, qint64 total) {
                if (gen != m_gen)
                    return;
                const int p = total > 0 ? int(received * 100 / total) : -1;
                if (p != m_progress) {
                    m_progress = p;
                    emit stateChanged();
                    updateKeepAliveProgress();
                }
            });
    connect(reply, &QNetworkReply::finished, this, [this, reply, out, gen, path] {
        reply->deleteLater();
        if (gen != m_gen) {
            out->cancelWriting();
            return;
        }
        const QString pendingFail = reply->property("furui_fail").toString();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool httpOk = status == 200 || status == 206;
        const bool ok = pendingFail.isEmpty()
                        && reply->error() == QNetworkReply::NoError && httpOk;
        if (!ok) {
            out->cancelWriting();
            m_downloadReply.clear();
            const QString why = !pendingFail.isEmpty()
                                    ? pendingFail
                                    : (!httpOk && status > 0
                                           ? QStringLiteral("HTTP %1").arg(status)
                                           : reply->errorString());
#ifdef Q_OS_ANDROID
            // 后台被系统冻结/限速导致的空闲超时说明不了线路好坏：先停下来等回前台，
            // 别把镜像一条条烧完（那样最终就是「所有下载线路均失败」）
            if (!m_appActive) {
                pauseForBackground(why);
                return;
            }
#endif
            Logger::write(QStringLiteral("W"),
                          QStringLiteral("[update] 下载失败：%1，尝试下一条线路").arg(why));
            downloadNextCandidate();
            return;
        }
        // finished 前可能还有尾部数据没被 readyRead 取走
        const QByteArray tail = reply->readAll();
        if (!tail.isEmpty()) {
            const qint64 nextSize = out->size() + tail.size();
            const qint64 limit = m_expectedSize > 0 ? m_expectedSize : kUpdatePackageLimit;
            if (nextSize > limit || out->write(tail) != tail.size()) {
                out->cancelWriting();
                Logger::write(QStringLiteral("W"),
                              QStringLiteral("[update] 写入失败：%1，尝试下一条线路")
                                  .arg(nextSize > limit ? QStringLiteral("大小超出限制")
                                                       : out->errorString()));
                m_downloadReply.clear();
                downloadNextCandidate();
                return;
            }
        }
        if (!out->commit()) {
            Logger::write(QStringLiteral("W"),
                          QStringLiteral("[update] 写入失败：%1").arg(out->errorString()));
            m_downloadReply.clear();
            downloadNextCandidate();
            return;
        }
        m_downloadReply.clear();
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 下载完成：%1（%2 字节）")
                          .arg(path)
                          .arg(QFileInfo(path).size()));
        // 落盘后先校验（下载线路含第三方代理，不能信任返回内容）。校验通过才置
        // 下载完成并通知 QML 自动拉起安装；进度只有上面那一条，不单列校验段。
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
    stopKeepAlive();
    emit stateChanged();
    emit downloadFailed(QStringLiteral("所有下载线路均失败，请检查网络后重试"));
}

// —— 后台保活 / 后台停滞不误判 ——

void UpdateChecker::onApplicationStateChanged(Qt::ApplicationState state)
{
    const bool active = state == Qt::ApplicationActive;
    if (active == m_appActive)
        return;
    m_appActive = active;
    if (!active) {
        // 切后台不取消：前台服务 + WakeLock 继续下，只是别把追认的超时当线路坏
        Logger::write(QStringLiteral("I"),
                      QStringLiteral("[update] 应用进入后台，下载继续"));
        return;
    }
    if (!m_paused || !m_downloading)
        return;
    m_paused = false;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 回到前台，继续下载当前线路"));
    startKeepAlive();
    if (m_queueIndex < m_queue.size())
        startDownload(m_queue.at(m_queueIndex), m_gen);
}

void UpdateChecker::pauseForBackground(const QString &why)
{
    if (m_paused)
        return;
    m_paused = true;
    // 停下来等前台就别再占着 WakeLock/前台服务，否则搁一整晚会白耗电
    stopKeepAlive();
    Logger::write(QStringLiteral("W"),
                  QStringLiteral("[update] 后台停滞（%1），等回到前台继续").arg(why));
}

void UpdateChecker::startKeepAlive()
{
    if (m_keepAlive)
        return;
    m_keepAlive = true;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 开启下载保活（前台服务 + WakeLock）"));
#ifdef Q_OS_ANDROID
    keepAliveBegin(m_progress >= 0 ? QStringLiteral("已下载 %1%").arg(m_progress)
                                   : QStringLiteral("正在下载…"),
                   m_progress);
#endif
}

void UpdateChecker::updateKeepAliveProgress()
{
    if (!m_keepAlive)
        return;
#ifdef Q_OS_ANDROID
    keepAliveStatus(m_progress >= 0 ? QStringLiteral("已下载 %1%").arg(m_progress)
                                    : QStringLiteral("正在下载…"),
                    m_progress);
#endif
}

void UpdateChecker::stopKeepAlive()
{
    if (!m_keepAlive)
        return;
    m_keepAlive = false;
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 关闭下载保活（前台服务 + WakeLock）"));
#ifdef Q_OS_ANDROID
    keepAliveEnd();
#endif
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
        const bool temp = fn.contains(QLatin1String(".apk."))
                || fn.contains(QLatin1String(".zip."))
                || fn.contains(QLatin1String(".AppImage."))
                || (fi.size() == 0 && fn.startsWith(QLatin1String("FuruiBilibili-v")));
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

// ---------------------------------------------------------------- 校验
//
// 下载线路里包含第三方代理，它有能力返回任意内容。只有和 GitHub 官方 release 的
// digest 对上，才说明落盘的包就是发布出来的那个。校验不通过一律删包，绝不把坏包
// 交给系统安装器。与福瑞音乐的 PackageVerifier 一致：校验阶段只翻 verifying 标志，
// 不回投分段进度——界面上始终只有下载那一条进度条。
void UpdateChecker::beginVerify(const QString &path, quint64 gen)
{
    if (gen != m_gen)
        return;
    m_verifying = true;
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

    // 没有可信 SHA-256 摘要时不能靠文件头兜底放行：代理可以伪造 ZIP 外壳。
    // 拒绝自动安装并删除更新包，提示用户稍后重试或手动下载。
    if (m_expectedSha256.isEmpty()) {
        finishVerify(path, false,
                     QStringLiteral("缺少官方 SHA-256 摘要，无法验证更新包，已拒绝安装"));
        return;
    }

    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_verifyCancel = cancel;
    const QString verifyPath = path;
    const auto done = [this, verifyPath](quint64 g, const QString &sha, const QString &err) {
        QMetaObject::invokeMethod(
            this,
            [this, g, sha, err, verifyPath] {
                if (g == m_gen || m_pendingPath == verifyPath)
                    m_hashInFlight = false;
                if (g != m_gen) {
                    // 已取消/重新下载：等 worker 释放文件后再删，避免 Windows 删除失败残留。
                    // 若新一轮已进入校验，文件归新流程管理，不能误删。
                    if (!m_verifying) {
                        if (m_pendingPath == verifyPath)
                            m_pendingPath.clear();
                        QFile::remove(verifyPath);
                    }
                    return;
                }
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
    m_hashInFlight = true;
    QThreadPool::globalInstance()->start(new HashRunnable(path, gen, cancel, done));
}

void UpdateChecker::finishVerify(QString path, bool ok, const QString &why)
{
    m_verifying = false;
    m_pendingPath.clear();
    m_downloading = false;
    // 下载 + 校验整段结束（成功或失败）都要收掉前台服务与 WakeLock
    m_paused = false;
    stopKeepAlive();

    if (!ok) {
        // 坏包必须删掉：留着的话下次点「安装更新」会把旧包交给安装器
        QFile::remove(path);
        Logger::write(QStringLiteral("W"), QStringLiteral("[update] 校验失败：%1").arg(why));
        // 队列里还有候选线路时继续回退，避免一个坏镜像白白浪费整次更新
        if (m_queueIndex + 1 < m_queue.size()) {
            ++m_queueIndex;
            m_downloading = true;
            m_verifying = false;
            m_progress = -1;
            m_lastResult.clear();
            emit stateChanged();
            startDownload(m_queue.at(m_queueIndex), m_gen);
            return;
        }
        m_progress = 0;
        m_downloadedPath.clear();
        m_copiedName.clear();
        m_lastResult = why;
        emit stateChanged();
        emit downloadFailed(why);
        return;
    }

    m_progress = 100;
    m_downloadedPath = path;
    m_copiedName.clear();
    m_lastResult = QStringLiteral("更新包已通过 SHA-256 校验");
    Logger::write(QStringLiteral("I"), QStringLiteral("[update] 校验通过：%1").arg(path));
    emit stateChanged();
    // 自动拉起安装（照福瑞音乐）：以前交给 QML 的 onDownloadFinished 触发，但
    // 用户下载中退出设置页后 Connections 随页面销毁，完成信号无人接收——看起来
    // 就是「下载完了却不安装」。挪到 C++ 统一触发，设置页在不在都会装。
    emit downloadFinished(path);
    installUpdate();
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
    // 没有可信摘要时不要先下完整包再拒绝（最多 1GB 流量/时间全白费）
    if (m_expectedSha256.isEmpty()) {
        const QString why = QStringLiteral("缺少官方 SHA-256 摘要，无法验证更新包，已取消下载");
        Logger::write(QStringLiteral("W"), QStringLiteral("[update] %1").arg(why));
        m_lastResult = why;
        emit stateChanged();
        emit downloadFailed(why);
        return;
    }
    // 与福瑞音乐一致：每次下载都开启新代次，旧探测/下载/校验的迟到回调全部作废，
    // 并 abort 在途连接。下载中再点就是「重新下载」，断网或线路卡死时不会锁死按钮。
    ++m_gen;
    if (m_verifyCancel)
        m_verifyCancel->store(true);
    if (m_downloadReply) {
        m_downloadReply->disconnect(this);
        m_downloadReply->abort();
        m_downloadReply.clear();
    }
    // 先复制并清空，再 abort：abort 可能同步触发 finished 修改 m_probeReplies
    const auto probes = m_probeReplies;
    m_probeReplies.clear();
    for (const QPointer<QNetworkReply> &probe : probes) {
        if (probe) {
            probe->disconnect(this);
            probe->abort();
            probe->deleteLater();
        }
    }
    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[update] 用户触发下载，作废旧请求"));
    stopKeepAlive(); // 上一轮若停在保活状态，先收掉再按新进度开启
    const bool wasVerifying = m_hashInFlight;
    m_downloading = true;
    m_verifying = false;
    m_paused = false;   // 新一轮下载：清掉上一轮的后台暂停状态
    m_progress = -1;   // 探测阶段不确定进度，与福瑞音乐一致
    m_copiedName.clear();
    m_downloadedPath.clear();
    // 校验中被新一轮下载打断时，等 HashRunnable 释放文件后由回调删除；
    // 未在校验则立即删除旧的未确认安装包。
    if (!m_pendingPath.isEmpty()) {
        if (!wasVerifying)
            QFile::remove(m_pendingPath);
        if (!wasVerifying)
            m_pendingPath.clear();
    }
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
    if (m_verifyCancel)
        m_verifyCancel->store(true);
    if (m_downloadReply) {
        m_downloadReply->disconnect(this);
        m_downloadReply->abort();
        m_downloadReply.clear();
    }
    const auto probes = m_probeReplies;
    m_probeReplies.clear();
    for (const QPointer<QNetworkReply> &probe : probes) {
        if (probe) {
            probe->disconnect(this);
            probe->abort();
            probe->deleteLater();
        }
    }
    // 取消是唯一真正「丢弃半成品」的入口：前台服务/暂停状态一并收掉
    m_paused = false;
    stopKeepAlive();
    if (!m_downloading && !m_verifying)
        return;
    const bool wasVerifying = m_hashInFlight;
    // 校验中的包尚未确认安全：等 HashRunnable 释放文件后由回调删除
    if (!m_pendingPath.isEmpty() && !wasVerifying) {
        QFile::remove(m_pendingPath);
        m_pendingPath.clear();
    }
    m_downloading = false;
    m_verifying = false;
    m_progress = 0;
    m_copiedName.clear();
    m_downloadedPath.clear();
    if (!wasVerifying)
        m_pendingPath.clear();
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
    // 先自己把 versionCode 与签名核对清楚（照福瑞音乐）：系统安装器对「同签名
    // 已安装 / 应用已安装」只给一句含糊提示，能装的才拉起安装器。
    const int verdict = androidApkInstallability(m_downloadedPath);
    if (verdict == 2) {
        emit notice(QStringLiteral("更新包与当前版本相同（v%1），无需重复安装")
                        .arg(QString::fromUtf8(FURUI_APP_VERSION)));
        return;
    }
    if (verdict == 1) {
        emit notice(QStringLiteral(
            "更新包与当前应用签名不一致，已阻止安装；请重新检查更新后重试"));
        return;
    }

    // 车机兜底（照福瑞音乐车机版）：比亚迪 DiLink 等 ROM 禁止应用内拉起安装器，
    // startActivity 常「假成功」——不弹安装界面却返回 true，我们无从识别。所以
    // 在拉起之前就异步复制一份到公共「下载」目录（同版本覆盖，幂等），保证系统
    // 文件管理器一定能找到 APK；随后仍尝试拉起安装器（手机等大多数 ROM 允许）。
    scheduleCopyToDownloads();

    QString reason;
    const InstallResult r = installApk(m_downloadedPath, &reason);
    if (r == InstallResult::Started)
        return;
    if (r == InstallResult::NeedPermission) {
        // 授权页已经打开了：给一句明确的下一步，比让用户对着系统提示猜要好
        emit notice(QStringLiteral("请允许「福瑞哔哩」安装应用，然后再次点「安装更新」"));
        return;
    }
    // 其它情况（ROM 没有安装器 / provider 异常等）：原因已经写清楚了；
    // 后台复制通常已完成，把兜底路径一起告诉用户
    emit notice(QStringLiteral("无法拉起安装器：%1。已同步到系统「下载」目录，"
                               "可用文件管理器手动安装")
                    .arg(reason));
#else
    // 桌面发布物是压缩包：解压覆盖由用户自己做，这里只把所在目录打开
    const QFileInfo fi(m_downloadedPath);
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
    emit notice(QStringLiteral("更新包已下载到：%1").arg(fi.absolutePath()));
#endif
}

#ifdef Q_OS_ANDROID
// 后台复制更新包到公共「下载」目录（车机兜底，见 installUpdate 注释）。
// 整包 Binder 写入耗时，放线程池做，不卡 GUI；完成后回投本对象发提示。
void UpdateChecker::scheduleCopyToDownloads()
{
    const QString path = m_downloadedPath;
    const QString name = packageName();
    QPointer<UpdateChecker> guard(this);
    QThreadPool::globalInstance()->start([guard, path, name] {
        const QString copied = androidCopyToDownloads(path, name);
        if (!guard || copied.isEmpty())
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, copied] {
                if (!guard)
                    return;
                guard->m_copiedName = copied;
                emit guard->stateChanged();
                emit guard->notice(QStringLiteral(
                    "已同步到系统「下载」目录：%1（车机上拉不起安装器时，"
                    "可用文件管理器点此文件安装）")
                                       .arg(copied));
            },
            Qt::QueuedConnection);
    });
}
#endif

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
