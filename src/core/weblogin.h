#pragma once

#include <QObject>
#include <QString>

// 内置网页登录的平台侧支撑（密码登录遇到验证码 / 风控时的唯一出路）。
//
// 为什么密码登录需要它：账号密码在本地表单里提交，服务端看到的是一台陌生设备，
// 哔哩哔哩会直接回 -105 要求人机校验 —— 而 B 站的校验是 gaia / geetest 行为式
// 挑战（滑动拼图），没有公开的本地实现，只有官网页面本身过得去。所以登录页把
// passport.bilibili.com 的真实登录页嵌进来，用户在页面里完成登录（含验证码），
// 登录态从平台原生 CookieManager 读回。
//
// 关键在 HttpOnly：SESSDATA / bili_jct / DedeUserID 全是 HttpOnly，
// document.cookie 和 QtWebView 公开 API 都读不到值。两条路：
//   Android  系统 WebView 的 Cookie 存在全局 android.webkit.CookieManager，
//            JNI 直接 getCookie 即可拿到完整串；
//   Windows  Qt 官方 MinGW 二进制没编 WebView2 后端，工程自带自编译插件
//            （src/platform/windows/webview2-plugin/），它通过导出的
//            furui_webview2_cookies 暴露 ICoreWebView2CookieManager。
class WebLoginBridge : public QObject
{
    Q_OBJECT

    // 桌面在插件缺失 / CI 环境下自动降级，QML 据此隐藏「网页登录」入口
    Q_PROPERTY(bool available READ available CONSTANT)

public:
    static WebLoginBridge *instance();

    bool available() const;

    // 同步返回该 URL 可用的完整 Cookie 串（"name=value; name2=value2"）。
    // 平台不支持或后端未就绪时返回空串；调用频率由 QML 定时器控制。
    Q_INVOKABLE QString cookiesForUrl(const QString &url);
    // 退出登录时清理平台原生 WebView CookieManager 里的 Cookie（含持久化磁盘 Cookie）
    Q_INVOKABLE void clearWebCookies();

private:
    explicit WebLoginBridge(QObject *parent = nullptr);

#if defined(Q_OS_WIN)
    mutable bool m_winProbed = false;
    mutable bool m_winAvailable = false;
#endif
};
