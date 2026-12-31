#pragma once

// 在线升级（参照福瑞音乐的 version.json 机制）
//
// 流程：
//   1) 先问 GitHub API 的 /releases/latest 拿最新 tag（不走 CDN，不会读到旧缓存）；
//      API 不可达（限流/被墙）时才退回 main 分支；
//   2) 按该 ref 并行拉多镜像的 version.json，取其中最大的版本号——
//      jsDelivr 各节点对 main 的缓存进度不一致，只认「第一个返回的」会被旧缓存带偏；
//   3) 与本地版本做点分比较（不能做字符串不等判断：镜像里清单比本机旧时会误报新版本）；
//   4) 有更新时先 Range 并行探测 GitHub 原链 + 各家加速镜像，只认返回真安装包的线路，
//      按耗时排序后从最快的一条开始下载，中途失败顺着队列回退（与福瑞音乐一致）；
//   5) 下载完成进校验：算 SHA-256 与 GitHub 官方 release 资产的 digest 比对，
//      通过才置下载完成并通知 QML 自动拉起安装（桌面打开所在目录）；校验失败删包，
//      绝不把一个可能被中间人替换的包交给系统安装器；
//   6) 车机常禁应用内安装：copyToDownloads() 把包复制到公共「下载」目录（Android
//      MediaStore，Android 10+ 无需存储权限），供系统文件管理器手动安装。
//
// 进度只有一条（progress）：探测阶段 -1（不确定进度），下载阶段 0..100，
// 校验阶段沿用下载完成值，校验通过后置 100。校验不再单列一段进度条。
//
// 清单的唯一定义在仓库 src/version.json，下载地址支持 {version} 占位符。
#include <QJsonObject>
#include <QList>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <memory>

class QNetworkAccessManager;

class UpdateChecker : public QObject
{
    Q_OBJECT
    // 本地版本（唯一来源是 core/version.h 的 FURUI_APP_VERSION）
    Q_PROPERTY(QString localVersion READ localVersion CONSTANT)
    // 当前平台的展示名，用于状态文案与文件名
    Q_PROPERTY(QString platformName READ platformName CONSTANT)
    // 远端最新版本（检查成功后有效）
    Q_PROPERTY(QString remoteVersion READ remoteVersion NOTIFY stateChanged)
    // 最新版本的更新说明
    Q_PROPERTY(QString changelog READ changelog NOTIFY stateChanged)
    // 历史版本 [{version, desc}, ...]
    Q_PROPERTY(QVariantList history READ history NOTIFY stateChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY stateChanged)
    // 校验进行中：下载已落盘、正在算 SHA-256（与福瑞音乐一致，不单列进度条）
    Q_PROPERTY(bool verifying READ verifying NOTIFY stateChanged)
    // 远端版本是否真的比本地新（界面据此决定「下载更新」是否可用）
    Q_PROPERTY(bool hasUpdate READ hasUpdate NOTIFY stateChanged)
    // 唯一的下载进度 0..100；探测中或总大小未知时为 -1（界面显示不确定进度）
    Q_PROPERTY(int progress READ progress NOTIFY stateChanged)
    // 更新包的展示文件名（复制到下载目录时用它命名）
    Q_PROPERTY(QString packageName READ packageName CONSTANT)
    // 下载完成后安装包落盘路径
    Q_PROPERTY(QString downloadedPath READ downloadedPath NOTIFY stateChanged)
    // 复制到公共下载目录后的实际文件名（空＝没复制过/失败）
    Q_PROPERTY(QString copiedName READ copiedName NOTIFY stateChanged)
    // 检查结论的补充说明：无更新是「已是最新版本」，失败是失败原因，检查中为空。
    // 「一条清单都没拉到」和「确实是最新」必须能区分，否则断网也写「已是最新版本」
    Q_PROPERTY(QString lastResult READ lastResult NOTIFY stateChanged)

public:
    static UpdateChecker *instance();
    explicit UpdateChecker(QObject *parent = nullptr);

    QString localVersion() const;
    QString platformName() const;
    QString remoteVersion() const { return m_remoteVersion; }
    QString changelog() const { return m_changelog; }
    QVariantList history() const { return m_history; }
    bool checking() const { return m_checking; }
    bool downloading() const { return m_downloading; }
    bool verifying() const { return m_verifying; }
    bool hasUpdate() const;
    int progress() const { return m_progress; }
    QString packageName() const;
    QString downloadedPath() const { return m_downloadedPath; }
    QString copiedName() const { return m_copiedName; }
    QString lastResult() const { return m_lastResult; }

    // 排障用：把清单地址指到别处（本地假清单、自建镜像），空串表示恢复默认。
    // 只能改「从哪儿读清单」，下载地址仍由清单里的 downloads 决定，便于端到端演练。
    void setManifestOverride(const QString &url);

    // 拉清单并与本地版本比较，结果经 checkFinished 通知
    Q_INVOKABLE void checkForUpdates();
    // 下载当前平台更新包；下载中再调用＝重新下载（作废旧请求从头再来）
    Q_INVOKABLE void downloadUpdate();
    // 取消下载并复位状态
    Q_INVOKABLE void cancelDownload();
    // 下载完成后触发：Android 拉起安装器；桌面打开所在目录
    Q_INVOKABLE void installUpdate();
    // 打开更新包所在目录（桌面文件管理器 / Android 文件管理器）
    Q_INVOKABLE void openDownloadFolder();
    // 把已下载的包复制到公共「下载」目录：Android 走 MediaStore（车机禁应用内安装时
    // 供系统文件管理器手动装），桌面复制到系统下载目录。返回展示名，空串表示失败。
    Q_INVOKABLE QString copyToDownloads();

signals:
    void stateChanged();
    // message 为空表示成功；无更新时是「已是最新版本」，失败时是错误描述
    void checkFinished(bool hasUpdate, const QString &message);
    void downloadFinished(const QString &path);
    void downloadFailed(const QString &error);
    // 给界面做轻提示（安装结果、复制路径等），不打断操作
    void notice(const QString &text);

private:
    // 一轮检查里并行拉清单的共享状态
    struct FetchState;
    // 下载前并行探测各线路的共享状态
    struct ProbeState;

    void probeLatestRelease();
    void fetchManifests(const QUrl &url);
    void fetchFrom(const QList<QUrl> &urls, const QString &apiVersion);
    void finishCheck(const std::shared_ptr<FetchState> &state);
    bool applyManifest(const QJsonObject &obj);

    QString downloadUrlFor(const QString &version) const;
    QStringList downloadCandidates(const QString &version) const;
    void probeAndDownload(const QStringList &candidates, quint64 gen);
    void startDownload(const QString &url, quint64 gen);
    void downloadNextCandidate();
    QString targetPath() const;

    // —— 后台保活 / 后台停滞不误判 ——
    // 切后台不取消下载；被系统冻结导致空闲超时时按「暂停」处理，回前台再续，
    // 而不是把这一条线路判死、白丢已下载字节。
    void onApplicationStateChanged(Qt::ApplicationState state);
    void pauseForBackground(const QString &why);
    // 前台服务（dataSync）+ WakeLock，仅 Android；桌面空实现
    void startKeepAlive();
    void updateKeepAliveProgress();
    void stopKeepAlive();

#ifdef Q_OS_ANDROID
    // 车机兜底：安装前异步把更新包复制到公共「下载」目录（installUpdate 内调用）
    void scheduleCopyToDownloads();
#endif

    // 校验落盘文件（SHA-256 对照官方 digest，或退化为结构与大小校验）。
    // 与福瑞音乐一致：校验阶段只翻 verifying 标志，不再单列一段进度条。
    void beginVerify(const QString &path, quint64 gen);
    // 注意按值收 path：调用方可能直接传 m_pendingPath，而函数体第一件事就是清它
    void finishVerify(QString path, bool ok, const QString &why);

    // 记录官方 release 资产元信息（大小 + digest），供校验比对
    void rememberAssetMeta(const QJsonObject &release);

    // 发一个 GET，body 有上限（清单很小，避免被异常响应撑爆内存）
    QNetworkReply *get(const QUrl &url, int timeoutMs);

    QNetworkAccessManager *m_net = nullptr;
    QString m_manifestOverride;

    QString m_remoteVersion;
    QString m_changelog;
    QVariantList m_history;
    QString m_downloadUrlFromManifest;   // 清单给的本平台直链（优先级高于按产物名拼）
    QStringList m_queue;                 // 探测后按耗时排序的线路，失败时依次回退
    int m_queueIndex = 0;
    // 「重新下载」时递增：让旧探测/旧下载的迟到回调全部作废，避免抢答或写同一个文件
    quint64 m_gen = 0;
    QPointer<QNetworkReply> m_downloadReply;
    QList<QPointer<QNetworkReply>> m_probeReplies; // 在途线路探测，取消时一并 abort
    bool m_checking = false;
    bool m_downloading = false;
    bool m_verifying = false;
    // 后台停滞：已暂停等回前台（已下载字节保留在 QSaveFile 里的话沿用，
    // 单流下载无法续传时从本条线路重来，但绝不消耗其它镜像）
    bool m_paused = false;
    bool m_appActive = true;
    // 前台服务/WakeLock 是否已持有，避免重复 start/stop
    bool m_keepAlive = false;
    int m_progress = 0;
    // 官方 release 资产元信息：digest 形如 "sha256:..."，缺失时退化为大小+魔数校验
    QString m_expectedSha256;
    qint64 m_expectedSize = 0;
    QString m_assetName;          // 官方资产名（就是更新包的展示名）
    QString m_copiedName;         // 复制到公共下载目录后的实际名
    // 校验途中的落盘路径：HashRunnable 只回传哈希值，回投时靠它定位文件
    QString m_pendingPath;
    std::shared_ptr<std::atomic_bool> m_verifyCancel;
    bool m_hashInFlight = false;
    QString m_downloadedPath;
    QString m_lastResult;
};
