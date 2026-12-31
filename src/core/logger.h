#pragma once
// 福瑞哔哩哔哩 - 轻量运行日志
//
// 默认只进内存环形缓冲（设置页 / 开放 API 网页可查看、拷贝）；
// 只有设置里打开「写入日志文件」后才落盘到 <数据目录>/logs/furui.log。
// 之所以默认不写文件：手机 / 车机的存储写入代价高，绝大多数用户不需要。
//
// 与福瑞音乐（free_music_hunyuan）的 Logger 保持一致的行为：
//   - qInstallMessageHandler 统一接管 qDebug/qInfo/qWarning/qCritical
//   - Android 额外补一条 __android_log_write，否则 logcat 里再也看不到应用日志
//   - 常驻文件句柄 + 1 秒批量 flush（W/E/F 立即 flush，崩溃时关键几行不丢）
//   - **只有一个 furui.log**：不按天分文件、不生成 .1 副本；
//     单文件上限 100 MB，超限时把文件重写成「最近 20 MB」再续写，
//     因此长期开启也只占 100 MB，导出时永远只有这一个文件。
#include <QByteArray>
#include <QMutex>
#include <atomic>
#include <QObject>
#include <QString>
#include <QStringList>

class QFile;
class QTimer;

class Logger : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool fileEnabled READ fileEnabled WRITE setFileEnabled NOTIFY fileEnabledChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY filePathChanged)

public:
    static Logger *instance();

    // 安装 Qt 消息处理器：启动时调用一次即可，重复调用无害
    static void install();

    // 应用级事件（不是 qDebug 发出的）用这个补记。level: D/I/W/E
    static void write(const QString &level, const QString &message);

    bool fileEnabled() const;
    void setFileEnabled(bool on);
    // 日志文件的完整路径（固定为 <数据目录>/logs/furui.log，未开启时仅用于展示）
    QString filePath() const;
    // 当前日志文件大小（字节，未落盘或文件不存在返回 0）
    qint64 fileSize() const;
    // 把常驻句柄里的缓冲立刻刷到文件（开放 API 流式下载前调用）
    void flushNow();
    // 读出日志文件内容，给开放 API「下载日志」用：
    //   maxBytes <= 0 读整个文件；> 0 只读尾部该字节数（从行边界开始）。
    // 调用前会先 flush 常驻句柄，保证刚写的行能读到。
    QByteArray fileTail(qint64 maxBytes) const;

    // 最近 maxLines 行，给开放 API / 设置页「复制日志」用
    Q_INVOKABLE QString recentText(int maxLines = 400);
    Q_INVOKABLE QString directory() const;
    Q_INVOKABLE void clearRing();

signals:
    void fileEnabledChanged();
    void filePathChanged();
    // 合并到一次事件循环再发：日志密集时（每次请求好几行）不必逐行刷新界面
    void logAppended();

private:
    explicit Logger(QObject *parent = nullptr);
    ~Logger() override;
    void append(const QString &level, const QString &message);
    // 超限（100 MB）时把 furui.log 重写成「最近一段」并重开句柄；
    // 调用者必须已持有 m_mutex
    void rollOver();
    // 关闭并释放写入句柄；调用者必须已持有 m_mutex
    void closeFile();
    // 老版本按天写的 furui-YYYYMMDD.log 首次启用时改名继承为 furui.log
    void migrateLegacyLogs();
    void scheduleNotify();
    void scheduleFlush();
    void flushFile();

    mutable QMutex m_mutex;
    QStringList m_ring;
    bool m_fileEnabled = false;
    QString m_path;
    QString m_dir; // 已创建的日志目录，避免每条日志都做一次 mkpath 系统调用
    QFile *m_file = nullptr;
    bool m_fileDirty = false;
    qint64 m_rolloverSkipUntilSize = 0;
    QTimer *m_notifyTimer = nullptr;
    QTimer *m_flushTimer = nullptr;
    std::atomic_bool m_notifyQueued{false};
    std::atomic_bool m_flushQueued{false};
};
