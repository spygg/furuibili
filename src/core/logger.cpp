#include "logger.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QtGlobal>
#include <cstdio>

#ifdef Q_OS_ANDROID
#include <android/log.h>
#endif

namespace {
constexpr int kMaxRingLines = 500;
// 只有一个日志文件 furui.log，上限 100 MB：超过就只保留最近的一段，
// 不做 .1 / .2 多代滚存（要的是「最多占 100M」，不是「每代 100M」），
// 也不按天分文件（长跑的车机会攒出一堆文件，导出时还得逐个挑）。
constexpr qint64 kMaxFileBytes = 100LL * 1024 * 1024;
// 超限后保留的尾部长度：够覆盖一次复现即可，重写代价也小
constexpr qint64 kKeepFileBytes = 20LL * 1024 * 1024;

const char *levelOf(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:    return "D";
    case QtInfoMsg:     return "I";
    case QtWarningMsg:  return "W";
    case QtCriticalMsg: return "E";
    case QtFatalMsg:    return "F";
    }
    return "I";
}

QString logDir()
{
    static const QString dir = [] {
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty())
            base = QDir::homePath() + QStringLiteral("/.furui-bilibili");
        return base + QStringLiteral("/logs");
    }();
    return dir;
}

QString logPath()
{
    return logDir() + QStringLiteral("/furui.log");
}
} // namespace

Logger *Logger::instance()
{
    static Logger *s = new Logger();
    return s;
}

Logger::Logger(QObject *parent)
    : QObject(parent)
{
    m_path = logPath();
    m_notifyTimer = new QTimer(this);
    m_notifyTimer->setSingleShot(true);
    m_notifyTimer->setInterval(220);
    connect(m_notifyTimer, &QTimer::timeout, this, &Logger::logAppended);
    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(true);
    m_flushTimer->setInterval(1000);
    connect(m_flushTimer, &QTimer::timeout, this, &Logger::flushFile);
}

Logger::~Logger()
{
    QMutexLocker lock(&m_mutex);
    closeFile();
}

void Logger::closeFile()
{
    if (!m_file)
        return;
    m_file->flush();
    m_fileDirty = false;
    m_file->close();
    delete m_file;
    m_file = nullptr;
}

void Logger::install()
{
    // 无捕获 lambda 可以隐式转成函数指针，避免为处理器再单独定义一个静态函数
    //
    // 注意：日志宏里的 %s 由 Qt 按 UTF-8 解码（QString::vasprintf 的约定），
    // 所以往 qInfo/qWarning 里塞动态 QString 一律用 qUtf8Printable()。
    // 用 qPrintable() 会先转成本地编码（中文 Windows 是 GBK），再被当成 UTF-8 解，
    // 落盘就是一堆「����」——静态中文字面量是 UTF-8 字节，反而看不出问题，很容易漏。
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &, const QString &msg) {
        Logger::instance()->append(QString::fromLatin1(levelOf(type)), msg);
        // 装了自己的处理器就顶掉了 Qt 默认的：Windows 的 GUI 子系统没有控制台，
        // 写 stderr 只是给开发者留个口子；Android 上默认处理器是转 logcat 的，
        // 这里必须显式补一条，否则 adb logcat 里再也看不到应用日志。
#ifdef Q_OS_ANDROID
        int prio = ANDROID_LOG_INFO;
        if (type == QtDebugMsg) prio = ANDROID_LOG_DEBUG;
        else if (type == QtWarningMsg) prio = ANDROID_LOG_WARN;
        else if (type == QtCriticalMsg) prio = ANDROID_LOG_ERROR;
        else if (type == QtFatalMsg) prio = ANDROID_LOG_FATAL;
        __android_log_write(prio, "FuruiBilibili", msg.toUtf8().constData());
#else
        fprintf(stderr, "%s\n", msg.toUtf8().constData());
#endif
    });
}

void Logger::write(const QString &level, const QString &message)
{
    instance()->append(level, message);
#ifdef Q_OS_ANDROID
    // 显式写日志（Logger::write）不经过 qInstallMessageHandler，默认只会进内存环形缓冲。
    // 排障时 adb logcat 里看不到「[update] 无法拉起安装器」这类关键结论，
    // 只能靠猜。这里补一条，让显式日志也进 logcat（qInfo 那条由处理器负责，不会重复）。
    int prio = ANDROID_LOG_INFO;
    if (level == QLatin1String("W"))
        prio = ANDROID_LOG_WARN;
    else if (level == QLatin1String("E"))
        prio = ANDROID_LOG_ERROR;
    __android_log_write(prio, "FuruiBilibili", message.toUtf8().constData());
#endif
}

void Logger::setFileEnabled(bool on)
{
    bool changed = false;
    {
        QMutexLocker lock(&m_mutex);
        changed = (on != m_fileEnabled);
        m_fileEnabled = on;
        m_path = logPath();
        if (!on)
            closeFile(); // 关闭开关时立刻释放句柄，之后不再占用文件
    }
    if (changed)
        emit fileEnabledChanged();
    if (!on)
        return;
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    migrateLegacyLogs();
    if (changed) {
        append(QStringLiteral("I"),
               QStringLiteral("日志写入已开启：%1").arg(QDir::toNativeSeparators(m_path)));
        emit filePathChanged();
    }
}

void Logger::migrateLegacyLogs()
{
    // v1.3.18 之前按天写 furui-YYYYMMDD.log（超 8MB 还有 .1）。改成固定 furui.log 后
    // 老文件会孤零零留在目录里，用户打开日志却发现「上次的记录没了」。
    // 首次启用时把最近的一份改名继承过来；其余更早的旧文件不动（里面可能是别的现场）。
    if (QFile::exists(m_path))
        return;
    const QDir dir(logDir());
    const QStringList old = dir.entryList({QStringLiteral("furui-*.log*")}, QDir::Files, QDir::Time);
    if (old.isEmpty())
        return;
    QFile::rename(dir.filePath(old.first()), m_path);
}

bool Logger::fileEnabled() const
{
    QMutexLocker lock(&m_mutex);
    return m_fileEnabled;
}

QString Logger::filePath() const
{
    QMutexLocker lock(&m_mutex);
    return m_path.isEmpty() ? logPath() : m_path;
}

QString Logger::directory() const
{
    return QFileInfo(filePath()).absolutePath();
}

qint64 Logger::fileSize() const
{
    QString path;
    {
        QMutexLocker lock(&m_mutex);
        if (m_file)
            m_file->flush();
        path = m_path.isEmpty() ? logPath() : m_path;
    }
    const QFileInfo info(path);
    return info.exists() ? info.size() : 0;
}

void Logger::flushNow()
{
    QMutexLocker lock(&m_mutex);
    if (m_file)
        m_file->flush();
    m_fileDirty = false;
}

QByteArray Logger::fileTail(qint64 maxBytes) const
{
    QString path;
    {
        QMutexLocker lock(&m_mutex);
        // 句柄是 Append 打开的，先 flush 才能读到刚写的行
        if (m_file)
            m_file->flush();
        path = m_path.isEmpty() ? logPath() : m_path;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    const qint64 total = f.size();
    if (maxBytes > 0 && total > maxBytes) {
        f.seek(total - maxBytes);
        QByteArray tail = f.readAll();
        // 从下一行的换行符开始，避免把半条记录当开头
        const int nl = tail.indexOf('\n');
        if (nl >= 0 && nl + 1 < tail.size())
            tail = tail.mid(nl + 1);
        return tail;
    }
    return f.readAll();
}

QString Logger::recentText(int maxLines)
{
    QMutexLocker lock(&m_mutex);
    if (m_ring.isEmpty())
        return QString();
    const int n = qBound(1, maxLines, int(m_ring.size()));
    return m_ring.mid(m_ring.size() - n).join(QLatin1Char('\n'));
}

void Logger::clearRing()
{
    {
        QMutexLocker lock(&m_mutex);
        m_ring.clear();
    }
    emit logAppended();
}

void Logger::scheduleNotify()
{
    // append() 可能来自任意线程：定时器只能在所属线程启动。
    // 同一时刻只投递一个排队回调，避免日志密集时事件队列被塞满。
    if (QThread::currentThread() != thread()) {
        if (!m_notifyQueued.exchange(true)) {
            QMetaObject::invokeMethod(
                this,
                [this] {
                    m_notifyQueued = false;
                    scheduleNotify();
                },
                Qt::QueuedConnection);
        }
        return;
    }
    if (m_notifyTimer && !m_notifyTimer->isActive())
        m_notifyTimer->start();
}

void Logger::scheduleFlush()
{
    if (QThread::currentThread() != thread()) {
        if (!m_flushQueued.exchange(true)) {
            QMetaObject::invokeMethod(
                this,
                [this] {
                    m_flushQueued = false;
                    scheduleFlush();
                },
                Qt::QueuedConnection);
        }
        return;
    }
    if (m_flushTimer && !m_flushTimer->isActive())
        m_flushTimer->start();
}

void Logger::flushFile()
{
    QMutexLocker lock(&m_mutex);
    if (m_file && m_fileDirty) {
        m_file->flush();
        m_fileDirty = false;
    }
}

void Logger::rollOver()
{
    // 调用者已持有 m_mutex
    closeFile();
    QFile in(m_path);
    if (!in.open(QIODevice::ReadOnly)) {
        m_rolloverSkipUntilSize = kMaxFileBytes + 8LL * 1024 * 1024;
        return;
    }
    bool rewritten = true;
    if (in.size() > kKeepFileBytes) {
        if (!in.seek(in.size() - kKeepFileBytes)) {
            rewritten = false;
        } else {
            QByteArray tail = in.readAll();
            const int nl = tail.indexOf('\n');
            if (nl >= 0 && nl + 1 < tail.size())
                tail = tail.mid(nl + 1);
            in.close();
            if (tail.isEmpty()) {
                rewritten = false;
            } else {
                // QSaveFile 写临时文件成功后再原子替换；失败时原日志完整保留。
                QSaveFile out(m_path);
                rewritten = out.open(QIODevice::WriteOnly)
                            && out.write(tail) == tail.size()
                            && out.commit();
                if (!rewritten)
                    out.cancelWriting();
            }
        }
    }
    if (in.isOpen())
        in.close();
    if (rewritten)
        m_rolloverSkipUntilSize = 0;
    else
        m_rolloverSkipUntilSize = kMaxFileBytes + 8LL * 1024 * 1024;
    m_file = new QFile(m_path);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Append)) {
        delete m_file;
        m_file = nullptr;
    }
}

void Logger::append(const QString &level, const QString &message)
{
    QString body = message;
    if (body.size() > 6000)
        body = body.left(6000) + QStringLiteral("…");
    const QString stamp = QDateTime::currentDateTime()
                              .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const QString line = QStringLiteral("%1 [%2] %3").arg(stamp, level, body);
    bool needFlush = false;

    {
        QMutexLocker lock(&m_mutex);
        m_ring.append(line);
        while (m_ring.size() > kMaxRingLines)
            m_ring.removeFirst();
        if (!m_fileEnabled) {
            // 只进内存：仍然通知界面刷新
        } else {
            // 只有一个 furui.log：跨天无需换名，长跑也不会攒出一堆日志
            if (m_path != logPath())
                m_path = logPath();
            // mkpath 是系统调用，只在第一次使用时做一次
            const QString dir = QFileInfo(m_path).absolutePath();
            if (m_dir != dir) {
                m_dir = dir;
                QDir().mkpath(dir);
            }
            // 句柄常驻：只有首次写入、超限重写后才重新打开
            if (!m_file || !m_file->isOpen()) {
                closeFile();
                m_file = new QFile(m_path);
                if (!m_file->open(QIODevice::WriteOnly | QIODevice::Append)) {
                    delete m_file;
                    m_file = nullptr;
                }
            }
            // 超过 100 MB 就只保留尾部一段，先保住上限再写新行。
            // 轮转失败后进入退避，避免每条日志都重读重写 20MB。
            if (m_file && m_file->size() > kMaxFileBytes
                && m_file->size() >= m_rolloverSkipUntilSize) {
                rollOver();
            }
            if (m_file) {
                const QByteArray bytes = line.toUtf8();
                const bool wrote = m_file->write(bytes) == bytes.size()
                                   && m_file->write("\n") == 1;
                if (wrote) {
                    m_fileDirty = true;
                    needFlush = true;
                    // W/E/F 立即落盘保住关键现场；普通行交给 1 秒批量 flush，减少写盘次数
                    if (level == QLatin1String("W") || level == QLatin1String("E")
                        || level == QLatin1String("F")) {
                        m_file->flush();
                        m_fileDirty = false;
                    }
                }
            }
        }
    }
    scheduleNotify();
    if (needFlush)
        scheduleFlush();
}
