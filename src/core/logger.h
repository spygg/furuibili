#pragma once
// 福瑞哔哩哔哩 - 轻量运行日志
//
// 默认只进内存环形缓冲（设置页 / 开放 API 网页可查看、拷贝）；
// 只有设置里打开「写入日志文件」后才落盘到 <数据目录>/logs/furui-YYYYMMDD.log。
// 之所以默认不写文件：手机 / 车机的存储写入代价高，绝大多数用户不需要。
//
// 与福瑞音乐（free_music_hunyuan）的 Logger 保持一致的行为：
//   - qInstallMessageHandler 统一接管 qDebug/qInfo/qWarning/qCritical
//   - Android 额外补一条 __android_log_write，否则 logcat 里再也看不到应用日志
//   - 常驻文件句柄 + 每条 flush（崩溃时最后几行不丢），超过 8MB 轮转一代
#include <QMutex>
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
    // 当天日志文件的完整路径（未开启文件日志时仅用于展示）
    QString filePath() const;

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
    void closeFile();
    void scheduleNotify();

    mutable QMutex m_mutex;
    QStringList m_ring;
    bool m_fileEnabled = false;
    QString m_path;
    QString m_dir; // 已创建的日志目录，避免每条日志都做一次 mkpath 系统调用
    QFile *m_file = nullptr;
    QTimer *m_notifyTimer = nullptr;
};
