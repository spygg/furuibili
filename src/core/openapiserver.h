#pragma once
// 福瑞哔哩哔哩 - 开放 API（对标福瑞音乐的 OpenApiServer）
//
// 本机 HTTP/JSON 服务，供第三方脚本 / 工具 / 网页读取状态、日志与列表，
// 也能触发导航（打开视频、切标签、加入下载）。
//
// 安全策略：
//   - 默认关闭，开启后默认只监听 127.0.0.1；显式开启 apiLanAccess 才监听所有网卡
//   - 局域网模式下强制非空访问令牌，非回环来源必须携带
//   - 校验 Host 头防 DNS rebinding；拒绝跨站 Sec-Fetch-Site / 不可信 Origin 请求
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariant>

class QFile;
class QTcpServer;
class QTcpSocket;
class BiliClient;
class AccountManager;
class AppSettings;
class DownloadManager;

class OpenApiServer : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY stateChanged)
    Q_PROPERTY(QString localAddress READ localAddress NOTIFY stateChanged)
    Q_PROPERTY(int port READ port NOTIFY stateChanged)

public:
    static OpenApiServer *instance();

    // 由 main() 注入依赖并调用一次
    void init(BiliClient *client, AccountManager *account, AppSettings *settings,
              DownloadManager *download);
    // QML 根对象：/open-video 之类的导航端点要 invoke 它的方法
    void setUiRoot(QObject *root) { m_uiRoot = root; }

    Q_INVOKABLE void start(int port = 23330);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void applyConfig();   // 按 AppSettings 里的开关重启/停止

    bool running() const;
    QString address() const;
    QString localAddress() const;
    int port() const { return m_port; }

signals:
    void stateChanged();
    void logMessage(const QString &message);

private:
    explicit OpenApiServer(QObject *parent = nullptr);
    void onNewConnection();
    void onReadyRead();
    void handleRequest(QTcpSocket *socket, const QByteArray &request);
    void respond(QTcpSocket *socket, int code, const QString &contentType, const QByteArray &body,
                 const QByteArray &extraHeaders = QByteArray());
    void streamFileTail(QTcpSocket *socket, const QString &path, qint64 tailBytes,
                        const QByteArray &extraHeaders);
    void pumpStream(QTcpSocket *socket);
    QByteArray statusJson() const;
    QByteArray helpJson() const;
    QByteArray consoleHtml(const QString &token) const;
    QByteArray listJson(const QString &path, int limit) const;
    QByteArray downloadsJson() const;
    // 在线升级的当前状态（版本、是否检查中、下载进度、更新说明）
    QByteArray updateJson() const;
    void invokeUi(const char *method, const QVariant &arg = QVariant());

    QTcpServer *m_server = nullptr;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<QTcpSocket *, QByteArray> m_origins;
    QHash<QTcpSocket *, QFile *> m_streams;
    QHash<QTcpSocket *, qint64> m_streamRemaining;

    BiliClient *m_client = nullptr;
    AccountManager *m_account = nullptr;
    AppSettings *m_settings = nullptr;
    DownloadManager *m_download = nullptr;
    QObject *m_uiRoot = nullptr;

    int m_port = 23330;
    bool m_lanBound = false;
    bool m_starting = false;
};
