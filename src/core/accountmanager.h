#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>

class BiliClient;

// 哔哩哔哩账号：扫码登录 + 登录态查询 + 登出。
//
// 用的是官网 Web 端同一套 passport 接口（不需要任何 App Secret，也不抓网页）：
//   GET  passport.bilibili.com/x/passport-login/web/qrcode/generate   出码
//   GET  passport.bilibili.com/x/passport-login/web/qrcode/poll       轮询
//   GET  api.bilibili.com/x/web-interface/nav                         登录态 / 昵称 / 头像
//   POST passport.bilibili.com/login/exit/v2                          登出
//
// 登录成功的 SESSDATA / bili_jct / DedeUserID 由 QNetworkAccessManager 的 Cookie 罐
// 自动收下并落盘（见 BiliClient 里的 PersistentCookieJar），所以这里不解析 Set-Cookie。
class AccountManager : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY profileChanged)
    Q_PROPERTY(QString userName READ userName NOTIFY profileChanged)
    Q_PROPERTY(QString userFace READ userFace NOTIFY profileChanged)
    Q_PROPERTY(QString userMid READ userMid NOTIFY profileChanged)
    Q_PROPERTY(int level READ level NOTIFY profileChanged)
    Q_PROPERTY(bool vip READ vip NOTIFY profileChanged)
    Q_PROPERTY(int coins READ coins NOTIFY profileChanged)
    Q_PROPERTY(double bCoins READ bCoins NOTIFY profileChanged)
    Q_PROPERTY(int followingCount READ followingCount NOTIFY profileChanged)
    Q_PROPERTY(int followerCount READ followerCount NOTIFY profileChanged)

    // idle / loading / waiting(未扫码) / scanned(已扫码待确认) / success / expired / error
    Q_PROPERTY(QString qrState READ qrState NOTIFY qrChanged)
    Q_PROPERTY(QString qrImage READ qrImage NOTIFY qrChanged)
    Q_PROPERTY(QString qrMessage READ qrMessage NOTIFY qrChanged)
    Q_PROPERTY(int qrSecondsLeft READ qrSecondsLeft NOTIFY qrChanged)

    // 账号密码登录（与官网网页登录同一套流程：key 接口取 RSA 公钥 → 加密密码 → POST）
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString loginError READ loginError NOTIFY loginErrorChanged)

public:
    explicit AccountManager(BiliClient *client, QObject *parent = nullptr);

    bool loggedIn() const { return m_loggedIn; }
    QString userName() const { return m_userName; }
    QString userFace() const { return m_userFace; }
    QString userMid() const { return m_userMid; }
    int level() const { return m_level; }
    bool vip() const { return m_vip; }
    int coins() const { return m_coins; }
    double bCoins() const { return m_bCoins; }
    int followingCount() const { return m_followingCount; }
    int followerCount() const { return m_followerCount; }

    QString qrState() const { return m_qrState; }
    QString qrImage() const { return m_qrImage; }
    QString qrMessage() const { return m_qrMessage; }
    int qrSecondsLeft() const { return m_qrSecondsLeft; }

    bool busy() const { return m_busy; }
    QString loginError() const { return m_loginError; }

    Q_INVOKABLE void refresh();          // 查 nav，恢复/刷新登录态
    Q_INVOKABLE void startQrLogin();     // 出码并开始轮询
    Q_INVOKABLE void cancelQrLogin();    // 停止轮询（离开登录页时调）
    Q_INVOKABLE void loginWithPassword(const QString &account, const QString &password);
    // 内置网页登录的回程：QML 从平台原生 CookieManager 读到整串 Cookie 后交进来，
    // 写罐后发 nav 校验，确认 isLogin=true 才发 loginSucceeded。
    Q_INVOKABLE void importWebCookies(const QString &cookieString);
    Q_INVOKABLE void logout();

signals:
    void profileChanged();
    void qrChanged();
    void busyChanged();
    void loginErrorChanged();
    void loginSucceeded();
    void webLoginImportFailed(const QString &message);
    void errorOccurred(const QString &message);
    // 密码登录被风控拦下（-105 要人机校验）：QML 收到后自动打开内置网页登录页。
    // B 站的校验是 gaia/geetest 行为式挑战，本地表单过不去，只有官网页面过得去。
    void verificationRequired();

private:
    void requestQrCode(int generation);
    void pollOnce();
    void setQr(const QString &state, const QString &message, const QString &image);
    void applyProfile(const QJsonObject &data, bool loggedIn);
    void refreshRelation();
    void stopTimer();
    void setBusy(bool on);
    void setLoginError(const QString &message);
    void afterLoginSuccess(const QString &source);

    BiliClient *m_client = nullptr;
    QTimer m_timer;
    QString m_qrKey;
    int m_qrGeneration = 0; // 取消/重新出码时作废在途回调
    int m_authGeneration = 0; // 退出登录/切换登录方式时作废密码与网页导入在途链
    int m_webImportSeq = 0;
    bool m_webImportInFlight = false;
    int m_ticks = 0;
    bool m_polling = false;
    int m_profileGeneration = 0; // refresh/nav 代次：登出后旧 nav 不得回写
    int m_relationGeneration = 0;
    int m_loginGeneration = 0; // 密码登录代次
    QString m_pendingLoginSource; // 等 nav 校验通过后才发 loginSucceeded

    bool m_busy = false;
    QString m_loginError;

    bool m_loggedIn = false;
    QString m_userName;
    QString m_userFace;
    QString m_userMid;
    int m_level = 0;
    bool m_vip = false;
    int m_coins = 0;
    double m_bCoins = 0;
    int m_followingCount = 0;
    int m_followerCount = 0;

    QString m_qrState = QStringLiteral("idle");
    QString m_qrImage;
    QString m_qrMessage;
    int m_qrSecondsLeft = 0;
};
