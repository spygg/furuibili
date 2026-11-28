#include "accountmanager.h"

#include "biliclient.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

namespace {

constexpr const char *kPassport = "https://passport.bilibili.com";
constexpr const char *kGeneratePath = "/x/passport-login/web/qrcode/generate";
constexpr const char *kPollPath = "/x/passport-login/web/qrcode/poll";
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
    m_timer.setInterval(kPollIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &AccountManager::pollOnce);

    // 启动就查一次登录态：Cookie 罐里有 SESSDATA 时直接恢复成已登录
    refresh();
}

void AccountManager::refresh()
{
    if (!m_client)
        return;

    QNetworkRequest request{QUrl(QString::fromLatin1(kNavPath))};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        // 未登录时 nav 返回 code=-101，data.isLogin=false
        const bool loggedIn = data.value(QStringLiteral("isLogin")).toBool(false);
        applyProfile(data, loggedIn);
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
    } else {
        m_userName.clear();
        m_userFace.clear();
        m_userMid.clear();
        m_level = 0;
        m_vip = false;
    }
    emit profileChanged();
}

void AccountManager::startQrLogin()
{
    if (!m_client)
        return;

    stopTimer();
    m_qrKey.clear();
    setQr(QStringLiteral("loading"), tr("正在获取登录二维码…"), QString());

    QUrl url(QString::fromLatin1(kPassport) + QString::fromLatin1(kGeneratePath));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("source"), QStringLiteral("main-fe-header"));
    url.setQuery(query);

    QNetworkRequest request{url};
    m_client->prepareRequest(request);
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QJsonObject doc = QJsonDocument::fromJson(reply->readAll()).object();
        const int code = doc.value(QStringLiteral("code")).toInt(-1);
        const QJsonObject data = doc.value(QStringLiteral("data")).toObject();
        const QString content = data.value(QStringLiteral("url")).toString();
        const QString key = data.value(QStringLiteral("qrcode_key")).toString();

        if (code != 0 || content.isEmpty() || key.isEmpty()) {
            setQr(QStringLiteral("error"),
                  tr("获取二维码失败（接口返回 code=%1）").arg(code), QString());
            emit errorOccurred(m_qrMessage);
            return;
        }

        m_qrKey = key;
        m_ticks = 0;
        setQr(QStringLiteral("waiting"), tr("请用哔哩哔哩手机客户端扫码"), qrImageFrom(content));
        m_timer.start();
    });
}

void AccountManager::cancelQrLogin()
{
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
    QNetworkReply *reply = m_client->network()->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_polling = false;

        if (reply->error() != QNetworkReply::NoError) {
            // 单次网络抖动不算失败，下一轮继续；连续失败由 kMaxPolls 兜底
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
            refresh();
            emit loginSucceeded();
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
    });
}

void AccountManager::logout()
{
    stopTimer();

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
