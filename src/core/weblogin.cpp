#include "weblogin.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>
#include <QUrl>
#include <QVector>
#include <cstdio>

#if defined(Q_OS_ANDROID)
#include <QJniObject>
// QNativeInterface/QAndroidApplication 前向路径 Qt 6.9+ 才有，直接用真实头文件
#include <QtCore/qcoreapplication_platform.h>
#endif

namespace {

// 用户可能直接粘 "passport.bilibili.com"，补上 https。判定用 "://" 而不是 ":"：
// 主机带端口的写法（127.0.0.1:8080）里也有冒号，按 ":" 判会把它当成「已有协议」。
QString normalizeUrl(const QString &raw)
{
    QString url = raw.trimmed();
    if (url.isEmpty())
        return url;
    if (url.indexOf(QStringLiteral("://")) <= 0) {
        const bool schemeless = url.startsWith(QLatin1String("about:"))
                || url.startsWith(QLatin1String("data:"))
                || url.startsWith(QLatin1String("file:"))
                || url.startsWith(QLatin1String("javascript:"));
        if (!schemeless)
            url.prepend(QStringLiteral("https://"));
    }
    return QUrl(url).toString();
}

#if defined(Q_OS_ANDROID)
// QtWebView 的 Android 后端用的是系统 WebView，Cookie 存在全局
// android.webkit.CookieManager 里（含 HttpOnly），JNI 直接读即可。
// getCookie 是同步读本地 cookie 罐，不要求在 UI 线程调用。
QString androidCookies(const QString &url)
{
    const QJniObject manager = QJniObject::callStaticObjectMethod(
            "android/webkit/CookieManager", "getInstance",
            "()Landroid/webkit/CookieManager;");
    if (!manager.isValid())
        return QString();
    const QJniObject jUrl = QJniObject::fromString(normalizeUrl(url));
    const QJniObject cookies = manager.callObjectMethod(
            "getCookie", "(Ljava/lang/String;)Ljava/lang/String;",
            jUrl.object<jstring>());
    return cookies.isValid() ? cookies.toString() : QString();
}
#endif

#if defined(Q_OS_WIN)
QString pluginPath()
{
    return QCoreApplication::applicationDirPath()
            + QStringLiteral("/plugins/webview/qtwebview_webview2.dll");
}

// 自编译后端与 Qt 自带的同名插件二选一；Qt 加载插件时该 DLL 已在进程内，
// QLibrary::resolve 拿到的是同一个 HMODULE，不会重复加载。
QString windowsCookies(const QString &url)
{
    const QString plugin = pluginPath();
    if (!QFileInfo::exists(plugin))
        return QString();

    QLibrary lib(plugin);
    if (!lib.load())
        return QString();

    using CookieFn = int (*)(const wchar_t *, wchar_t *, int);
    auto fn = reinterpret_cast<CookieFn>(lib.resolve("furui_webview2_cookies"));
    if (!fn)
        return QString();

    QVector<wchar_t> buffer(32768);
    const QString target = normalizeUrl(url);
    const int written = fn(reinterpret_cast<const wchar_t *>(target.utf16()),
                           buffer.data(), buffer.size());
    // 插件若返回超出缓冲区的长度，必须拒绝，避免越界读
    if (written <= 0 || written > buffer.size())
        return QString();
    return QString::fromWCharArray(buffer.constData(), written);
}
#endif

} // namespace

WebLoginBridge::WebLoginBridge(QObject *parent)
    : QObject(parent)
{
}

WebLoginBridge *WebLoginBridge::instance()
{
    static WebLoginBridge bridge;
    return &bridge;
}

bool WebLoginBridge::available() const
{
    // 编译期没链上 QtWebView（套件缺这个可选模块）时，QML 里那层 CompWebLogin
    // 连 import 都过不去。这里必须如实报 false，让入口藏起来、-105 也不再自动跳，
    // 否则点下去就是一个白屏 + 一堆 import 报错。
#if !defined(BILI_HAVE_WEBVIEW)
    return false;
#elif defined(Q_OS_ANDROID)
    return true;
#elif defined(Q_OS_WIN)
    // 探测一次就缓存：插件是否随 exe 部署了（FuruiWebView2.cmake 负责部署，
    // CI / 未启用自编译的环境里没有这个文件，入口自动隐藏）
    if (!m_winProbed) {
        m_winProbed = true;
        m_winAvailable = QFileInfo::exists(pluginPath());
    }
    return m_winAvailable;
#else
    return false;
#endif
}

QString WebLoginBridge::cookiesForUrl(const QString &url)
{
#if defined(Q_OS_ANDROID)
    return androidCookies(url);
#elif defined(Q_OS_WIN)
    return windowsCookies(url);
#else
    Q_UNUSED(url)
    return QString();
#endif
}
