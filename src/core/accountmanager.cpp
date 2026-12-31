#include "accountmanager.h"

#include "biliclient.h"
#include "logger.h"
#include "weblogin.h"
#include "rsa.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>
#include <QDebug>

namespace {

constexpr const char *kPassport = "https://passport.bilibili.com";
constexpr const char *kGeneratePath = "/x/passport-login/web/qrcode/generate";
constexpr const char *kPollPath = "/x/passport-login/web/qrcode/poll";
constexpr const char *kKeyPath = "/x/passport-login/web/key";
constexpr const char *kPasswordLoginPath = "/x/passport-login/web/login";
constexpr const char *kExitPath = "/login/exit/v2";
constexpr const char *kNavPath = "https://api.bilibili.com/x/web-interface/nav";

// 二维码有效期约 180 秒，2 秒一轮 → 90 轮够用；过期由服务端 86038 提前告知
constexpr int kPollIntervalMs = 2000;
constexpr int kMaxPolls = 95;

QString qrImageFrom(const QString &content)
{
    if (content.isEmpty())
        return QString();
    const QByteArray encoded =
        content.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QStringLiteral("image://qr/") + QString::fromLatin1(encoded);
}

} // namespace

AccountManager::AccountManager(BiliClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(kPollIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &AccountManager::pollOnce);

    // 启动就查一次登录态：Cookie 罐里有 SESSDATA 时直接恢复成已登录
    refresh();
}

void AccountManager::refresh()
{
    if (!m_client)
        return;
    const int gen = ++m_profileGeneration;

    QNetworkRequest request{QUrl(QString::fromLatin1(kNavPath))};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen] {
        reply->deleteLater();
        if (gen != m_profileGeneration)
            return; // 已登出或已有更新的 refresh
        // 网络失败时响应体为空，若按「未登录」处理会把有效会话误登出。
        if (reply->error() != QNetworkReply::NoError) {
            qWarning("[account] nav 请求失败：%s", qUtf8Printable(reply->errorString()));
            if (!m_pendingLoginSource.isEmpty()) {
                m_pendingLoginSource.clear();
                const QString message = tr("无法确认登录状态（网络异常），请重试");
                setLoginError(message);
                emit errorOccurred(message);
                setBusy(false);
            }
            return;
        }
        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        if (data.isEmpty()) {
            qWarning("[account] nav 响应缺少 data，忽略");
            if (!m_pendingLoginSource.isEmpty()) {
                m_pendingLoginSource.clear();
                const QString message = tr("登录状态校验失败，请重试");
                setLoginError(message);
                emit errorOccurred(message);
                setBusy(false);
            }
            return;
        }
        // 未登录时 nav 返回 code=-101，data.isLogin=false
        const bool loggedIn = data.value(QStringLiteral("isLogin")).toBool(false);
        qInfo("[account] nav: isLogin=%d uname=%s", loggedIn ? 1 : 0,
              qUtf8Printable(data.value(QStringLiteral("uname")).toString()));
        applyProfile(data, loggedIn);
        if (!m_pendingLoginSource.isEmpty()) {
            const QString source = m_pendingLoginSource;
            m_pendingLoginSource.clear();
            if (loggedIn) {
                qInfo("[login] %s登录成功（nav 校验通过）", qUtf8Printable(source));
                setBusy(false);
                emit loginSucceeded();
            } else {
                const QString message = tr("登录凭证无效或已过期，请重新登录");
                setLoginError(message);
                emit errorOccurred(message);
                setBusy(false);
            }
        }
    });
}

void AccountManager::applyProfile(const QJsonObject &data, bool loggedIn)
{
    m_loggedIn = loggedIn;
    if (loggedIn) {
        m_userName = data.value(QStringLiteral("uname")).toString();
        m_userFace = data.value(QStringLiteral("face")).toString();
        m_userMid = QString::number(static_cast<qint64>(data.value(QStringLiteral("mid")).toDouble()));
        m_level = data.value(QStringLiteral("level_info"))
                      .toObject()
                      .value(QStringLiteral("current_level"))
                      .toInt();
        m_vip = data.value(QStringLiteral("vipStatus")).toInt() == 1;
        // nav 里 money 是硬币数，wallet 才是 B 币余额（与国际版「B币 / 硬币」一致）
        m_coins = data.value(QStringLiteral("money")).toInt();
        m_bCoins = data.value(QStringLiteral("wallet")).toDouble();
        refreshRelation();
    } else {
        m_userName.clear();
        m_userFace.clear();
        m_userMid.clear();
        m_level = 0;
        m_vip = false;
        m_coins = 0;
        m_bCoins = 0;
        m_followingCount = 0;
        m_followerCount = 0;
        ++m_relationGeneration; // 清掉旧账号在途的 relation 请求
    }
    emit profileChanged();
}

void AccountManager::refreshRelation()
{
    if (!m_client || m_userMid.isEmpty())
        return;
    const int gen = ++m_relationGeneration;
    const QString mid = m_userMid;

    const QUrl url(QStringLiteral("https://api.bilibili.com/x/relation/stat?vmid=%1")
                       .arg(mid));
    QNetworkRequest request{url};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen, mid] {
        reply->deleteLater();
        if (gen != m_relationGeneration || !m_loggedIn || m_userMid != mid)
            return;
        if (reply->error() != QNetworkReply::NoError)
            return;
        const QJsonObject data = QJsonDocument::fromJson(reply->readAll())
                                     .object()
                                     .value(QStringLiteral("data"))
                                     .toObject();
        if (data.isEmpty())
            return;
        m_followingCount = data.value(QStringLiteral("following")).toInt();
        m_followerCount = data.value(QStringLiteral("follower")).toInt();
        qInfo("[account] relation: following=%d follower=%d", m_followingCount, m_followerCount);
        emit profileChanged();
    });
}

void AccountManager::startQrLogin()
{
    if (!m_client)
        return;

    ++m_authGeneration; // 作废可能还在途的密码登录 / 网页 Cookie 校验回调
    ++m_loginGeneration;
    ++m_webImportSeq;
    m_webImportInFlight = false;
    setBusy(false);
    m_pendingLoginSource.clear();
    stopTimer();
    m_qrKey.clear();
    setLoginError(QString());
    setQr(QStringLiteral("loading"), tr("正在获取登录二维码…"), QString());
    qInfo("[login] 请求登录二维码");

    // 新装设备没有 buvid 时 passport 的出码接口也可能被风控拦掉（返回 HTML 或 -352），
    // 所以出码前先把 buvid 拿到手。代次用来作废「取消后又回来」的异步回调。
    const int gen = ++m_qrGeneration;
    m_client->ensureBuvid([this, gen] {
        if (gen != m_qrGeneration)
            return;
        requestQrCode(gen);
    });
}

void AccountManager::requestQrCode(int generation)
{
    if (!m_client)
        return;

    QUrl url(QString::fromLatin1(kPassport) + QString::fromLatin1(kGeneratePath));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("source"), QStringLiteral("main-fe-header"));
    url.setQuery(query);

    QNetworkRequest request{url};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        reply->deleteLater();
        if (generation != m_qrGeneration)
            return; // 已取消或已重新出码
        const QByteArray raw = reply->readAll();
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QJsonParseError parseError{};
        const QJsonObject doc = QJsonDocument::fromJson(raw, &parseError).object();
        if (parseError.error != QJsonParseError::NoError) {
            const QString message =
                tr("二维码接口返回异常（HTTP %1）：%2").arg(http).arg(QString::fromUtf8(raw.left(120)));
            qWarning("[login] %s", qUtf8Printable(message));
            setQr(QStringLiteral("error"), message, QString());
            setLoginError(message);
            emit errorOccurred(message);
            return;
        }

        const int code = doc.value(QStringLiteral("code")).toInt(-1);
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QString content = data.value(QStringLiteral("url")).toString();
        const QString key = data.value(QStringLiteral("qrcode_key")).toString();

        if (code != 0 || content.isEmpty() || key.isEmpty()) {
            const QString message = tr("获取二维码失败（code=%1 %2）")
                                        .arg(code)
                                        .arg(doc.value(QStringLiteral("message")).toString());
            qWarning("[login] %s", qUtf8Printable(message));
            setQr(QStringLiteral("error"), message, QString());
            setLoginError(message);
            emit errorOccurred(message);
            return;
        }

        m_qrKey = key;
        m_ticks = 0;
        qInfo("[login] 二维码已生成，开始轮询");
        setQr(QStringLiteral("waiting"), tr("请用哔哩哔哩手机客户端扫码"), qrImageFrom(content));
        m_timer.start();
    });
}

void AccountManager::cancelQrLogin()
{
    ++m_qrGeneration; // 作废旧流程里还没回来的 buvid / 出码回调
    stopTimer();
    if (m_qrState == QLatin1String("waiting") || m_qrState == QLatin1String("scanned")
        || m_qrState == QLatin1String("loading")) {
        setQr(QStringLiteral("idle"), QString(), QString());
    }
}

void AccountManager::stopTimer()
{
    m_timer.stop();
    m_polling = false;
}

void AccountManager::pollOnce()
{
    if (!m_client || m_qrKey.isEmpty() || m_polling)
        return;

    if (++m_ticks > kMaxPolls) {
        stopTimer();
        setQr(QStringLiteral("expired"), tr("二维码已过期，请点击刷新"), m_qrImage);
        return;
    }

    QUrl url(QString::fromLatin1(kPassport) + QString::fromLatin1(kPollPath));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("qrcode_key"), m_qrKey);
    query.addQueryItem(QStringLiteral("source"), QStringLiteral("main-fe-header"));
    url.setQuery(query);

    QNetworkRequest request{url};
    m_client->prepareRequest(request);
    m_polling = true;
    const int gen = m_qrGeneration;
    const QString key = m_qrKey;
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen, key] {
        reply->deleteLater();
        // 必须先比对代次与 qrcode_key，再动 m_polling：旧轮询晚到不能清掉新轮询的在途标志
        if (gen != m_qrGeneration || key != m_qrKey)
            return;
        m_polling = false;

        if (reply->error() != QNetworkReply::NoError) {
            // 单次网络抖动不算失败，下一轮继续；连续失败由 kMaxPolls 兜底
            if (m_qrState == QLatin1String("waiting")
                || m_qrState == QLatin1String("scanned"))
                m_timer.start(kPollIntervalMs);
            return;
        }

        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const int code = data.value(QStringLiteral("code")).toInt(-1);

        switch (code) {
        case 0:
            // 登录成功：Cookie 已由 QNAM 收进罐子里，这里只把登录态刷新出来
            stopTimer();
            setQr(QStringLiteral("success"), tr("登录成功"), m_qrImage);
            afterLoginSuccess(QStringLiteral("扫码"));
            break;
        case 86101:
            setQr(QStringLiteral("waiting"), tr("请用哔哩哔哩手机客户端扫码"), m_qrImage);
            break;
        case 86090:
            setQr(QStringLiteral("scanned"), tr("已扫码，请在手机上确认登录"), m_qrImage);
            break;
        case 86038:
            stopTimer();
            setQr(QStringLiteral("expired"), tr("二维码已过期，请点击刷新"), m_qrImage);
            break;
        default:
            setQr(QStringLiteral("error"),
                  data.value(QStringLiteral("message")).toString(
                      tr("登录失败（code=%1）").arg(code)),
                  m_qrImage);
            stopTimer();
            break;
        }
        // 请求完成后再排下一轮，避免请求在途时 2 秒定时器空转
        if ((m_qrState == QLatin1String("waiting")
             || m_qrState == QLatin1String("scanned"))
            && !m_timer.isActive())
            m_timer.start(kPollIntervalMs);
    });
}

void AccountManager::logout()
{
    stopTimer();
    ++m_qrGeneration;
    ++m_profileGeneration;
    ++m_relationGeneration;
    ++m_loginGeneration;
    m_pendingLoginSource.clear();
    ++m_authGeneration;
    ++m_webImportSeq;
    m_webImportInFlight = false;
    // 平台 WebView 的 CookieManager 持久化独立于应用 Cookie 罐，退出登录必须一并清掉
    WebLoginBridge::instance()->clearWebCookies();

    // 服务端登出失败也要清本地：留在罐子里的 SESSDATA 会让下次启动又是登录态
    const QString csrf = m_client ? m_client->cookieValue(QStringLiteral("bili_jct")) : QString();
    if (m_client && !csrf.isEmpty()) {
        QNetworkRequest request{QUrl(QString::fromLatin1(kPassport) + QString::fromLatin1(kExitPath))};
        m_client->prepareRequest(request);
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));
        QUrlQuery body;
        body.addQueryItem(QStringLiteral("biliCSRF"), csrf);
        QNetworkReply *reply =
            m_client->network()->post(request, body.toString(QUrl::FullyEncoded).toUtf8());
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
    }

    if (m_client)
        m_client->clearSiteCookies();

    applyProfile(QJsonObject(), false);
    setQr(QStringLiteral("idle"), QString(), QString());
    setLoginError(QString());
    setBusy(false);
    qInfo("[login] 已退出登录并清理站点 Cookie");
}

void AccountManager::setQr(const QString &state, const QString &message, const QString &image)
{
    m_qrState = state;
    m_qrMessage = message;
    if (!image.isEmpty())
        m_qrImage = image;
    if (state == QLatin1String("idle")) {
        m_qrImage.clear();
        m_qrKey.clear();
    }
    m_qrSecondsLeft = qMax(0, (kMaxPolls - m_ticks) * kPollIntervalMs / 1000);
    emit qrChanged();
}

void AccountManager::setBusy(bool on)
{
    if (m_busy == on)
        return;
    m_busy = on;
    emit busyChanged();
}

void AccountManager::setLoginError(const QString &message)
{
    if (m_loginError == message)
        return;
    m_loginError = message;
    emit loginErrorChanged();
}

// ------------------------------------------------------- 内置网页登录 ----
// 网页登录页（CompWebLogin）在平台原生 CookieManager 里轮询到 SESSDATA 后，
// 把整串 Cookie 交进来：写罐 → 刷新登录态。之后 loginSucceeded 走既有的
// 收藏夹同步 / 界面刷新流程。
void AccountManager::importWebCookies(const QString &cookieString)
{
    if (!m_client || cookieString.trimmed().isEmpty() || m_webImportInFlight)
        return;

    QString sessdata;
    for (const QString &part : cookieString.split(QLatin1Char(';'))) {
        const QString item = part.trimmed();
        if (item.startsWith(QStringLiteral("SESSDATA="))) {
            sessdata = item.mid(9).trimmed();
            break;
        }
    }
    if (sessdata.size() < 8) {
        const QString message = tr("未读取到有效的 SESSDATA 凭证，请确认网页已完成登录");
        setLoginError(message);
        emit webLoginImportFailed(message);
        return;
    }

    qInfo("[login] 收到网页登录 Cookie 串（长度 %d），写罐并请求 nav 校验", cookieString.size());
    const int seq = ++m_webImportSeq;
    // 网页登录启动时作废其它登录方式（密码登录/旧网页导入）的在途回调
    const int authGen = ++m_authGeneration;
    ++m_loginGeneration;
    m_pendingLoginSource.clear();
    stopTimer();
    m_webImportInFlight = true;
    setBusy(true);
    setLoginError(QString());
    m_client->importWebCookies(cookieString);

    // 不凭「读到 SESSDATA」就报登录成功：必须服务端 nav 确认 isLogin=true。
    QNetworkRequest request{QUrl(QString::fromLatin1(kNavPath))};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, authGen] {
        reply->deleteLater();
        if (seq != m_webImportSeq || authGen != m_authGeneration)
            return; // 期间退出登录或开启了新的登录流程
        m_webImportInFlight = false;
        setBusy(false);

        if (reply->error() != QNetworkReply::NoError) {
            const QString message = tr("网络异常，暂时无法确认登录状态：%1").arg(reply->errorString());
            setLoginError(message);
            emit webLoginImportFailed(message);
            return;
        }
        const QJsonObject data = QJsonDocument::fromJson(reply->readAll())
                                     .object().value(QStringLiteral("data")).toObject();
        if (!data.value(QStringLiteral("isLogin")).toBool(false)) {
            applyProfile(data, false);
            const QString message = tr("网页凭证未通过服务端验证（可能已过期），请重新登录");
            setLoginError(message);
            emit webLoginImportFailed(message);
            return;
        }

        applyProfile(data, true);
        setLoginError(QString());
        qInfo("[login] 网页登录 nav 校验通过 uname=%s", qUtf8Printable(m_userName));
        emit loginSucceeded();
    });
}

void AccountManager::afterLoginSuccess(const QString &source)
{
    ++m_authGeneration; // 一个流程登录成功后作废其余并行的登录在途回调
    qInfo("[login] %s登录返回成功，等待 nav 校验后确认", qUtf8Printable(source));
    setLoginError(QString());
    m_pendingLoginSource = source;
    refresh();
}

// ---------------------------------------------------------------- 密码登录 ----
// 与官网网页一致：
//   1. GET  /x/passport-login/web/key      → { hash, key(PEM) }
//   2. RSA(PKCS#1 v1.5) 加密「密码 + hash」→ base64
//   3. POST /x/passport-login/web/login    → 成功后由 Set-Cookie 下发 SESSDATA
void AccountManager::loginWithPassword(const QString &account, const QString &password)
{
    if (!m_client)
        return;

    const QString user = account.trimmed();
    if (user.isEmpty() || password.isEmpty()) {
        setLoginError(tr("请输入账号和密码"));
        return;
    }
    if (m_busy)
        return;

    setLoginError(QString());
    setBusy(true);
    const int authGen = ++m_authGeneration;
    const int loginGen = ++m_loginGeneration;
    ++m_webImportSeq;
    m_webImportInFlight = false; // 作废在途网页导入，防止状态卡死
    qInfo("[login] 密码登录：账号 %s", qUtf8Printable(user.left(3) + QStringLiteral("***")));

    m_client->ensureBuvid([this, user, password, authGen, loginGen] {
        if (authGen != m_authGeneration || loginGen != m_loginGeneration || !m_busy)
            return;
        QNetworkRequest keyReq{QUrl(QString::fromLatin1(kPassport) + QString::fromLatin1(kKeyPath))};
        m_client->prepareRequest(keyReq);
        QNetworkReply *keyReply = m_client->network()->get(keyReq);
        connect(keyReply, &QNetworkReply::finished, this, [this, keyReply, user, password, authGen, loginGen] {
            keyReply->deleteLater();
            if (authGen != m_authGeneration || loginGen != m_loginGeneration || !m_busy)
                return;
            if (keyReply->error() != QNetworkReply::NoError) {
                const QString message = tr("获取登录公钥失败：%1").arg(keyReply->errorString());
                setLoginError(message);
                setBusy(false);
                return;
            }
            const QByteArray raw = keyReply->readAll();
            const QJsonObject doc = QJsonDocument::fromJson(raw).object();
            const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
            const QString hash = data.value(QStringLiteral("hash")).toString();
            const QString pem = data.value(QStringLiteral("key")).toString();
            if (hash.isEmpty() || pem.isEmpty()) {
                const QString message = tr("获取登录公钥失败（code=%1）")
                                            .arg(doc.value(QStringLiteral("code")).toInt(-1));
                qWarning("[login] %s", qUtf8Printable(message));
                setLoginError(message);
                setBusy(false);
                return;
            }

            const QString encrypted = rsa::encryptPassword(pem, (password + hash).toUtf8());
            if (encrypted.isEmpty()) {
                qWarning("[login] 密码加密失败");
                setLoginError(tr("密码加密失败"));
                setBusy(false);
                return;
            }

            QNetworkRequest req{QUrl(QString::fromLatin1(kPassport)
                                     + QString::fromLatin1(kPasswordLoginPath))};
            m_client->prepareRequest(req);
            req.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));

            QUrlQuery body;
            body.addQueryItem(QStringLiteral("username"), user);
            body.addQueryItem(QStringLiteral("password"), encrypted);
            // 官网的字段名就是 keep_alsive（拼写错误是服务端历史包袱，不能改）
            body.addQueryItem(QStringLiteral("keep_alsive"), QStringLiteral("0"));
            body.addQueryItem(QStringLiteral("token"), QString());
            body.addQueryItem(QStringLiteral("source"), QStringLiteral("main-fe-header"));
            body.addQueryItem(QStringLiteral("goUrl"), QStringLiteral("https://www.bilibili.com"));
            body.addQueryItem(QStringLiteral("from_spm_id"), QStringLiteral("333.1387.0.0"));

            QNetworkReply *reply = m_client->network()->post(
                req, body.toString(QUrl::FullyEncoded).toUtf8());
            connect(reply, &QNetworkReply::finished, this, [this, reply, authGen, loginGen] {
                reply->deleteLater();
                if (authGen != m_authGeneration || loginGen != m_loginGeneration || !m_busy)
                    return;
                if (reply->error() != QNetworkReply::NoError) {
                    const QString message = tr("登录请求失败：%1").arg(reply->errorString());
                    setLoginError(message);
                    setBusy(false);
                    return;
                }
                const QByteArray rawReply = reply->readAll();
                const QJsonObject res = QJsonDocument::fromJson(rawReply).object();
                const int code = res.value(QStringLiteral("code")).toInt(-1);
                const QString message = res.value(QStringLiteral("message")).toString();
                const QJsonObject dataObj = res.value(QStringLiteral("data")).toObject();
                const int status = dataObj.value(QStringLiteral("status")).toInt(-1);

                qInfo("[login] 密码登录返回 code=%d status=%d msg=%s", code, status,
                      qUtf8Printable(message));

                if (code == 0 && status == 0) {
                    afterLoginSuccess(QStringLiteral("密码"));
                    return;
                }
                if (code == 0 && status == 2) {
                    const QString url = dataObj.value(QStringLiteral("url")).toString();
                    setLoginError(tr("本次登录需要手机验证，请打开 %1 完成验证，或改用扫码登录")
                                      .arg(url.isEmpty() ? QStringLiteral("bilibili.com")
                                                         : url));
                    setBusy(false);
                    return;
                }
                if (code == 0 && status == 1) {
                    setLoginError(tr("账号或密码错误"));
                    setBusy(false);
                    return;
                }

                QString text = message;
                if (text.isEmpty())
                    text = tr("登录失败（code=%1）").arg(code);
                // 常见错误给出可操作的提示，别只丢一个数字给用户
                if (code == -105) {
                    // 人机校验（gaia/geetest）没有公开的本地实现，让 QML 打开
                    // 内置网页登录页，用户在官网页面里完成登录后 Cookie 自动回传。
                    emit verificationRequired();
                    text = tr("本次登录需要人机校验，已为你打开官网登录页 —— "
                              "在网页里完成登录（含验证码）后会自动返回，也可改用扫码登录");
                } else if (code == -629)
                    text = tr("账号状态异常（-629），请到官网处理后再登录");
                else if (code == -400)
                    text = tr("请求被拒绝（-400），可能是密码加密或风控校验未通过");
                qWarning("[login] %s（原始响应 %s）", qUtf8Printable(text), rawReply.left(160).constData());
                setLoginError(text);
                setBusy(false);
            });
        });
    });
}
