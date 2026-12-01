#include "logger.h"

#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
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
constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;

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

QString todayPath()
{
    static const QString dir = [] {
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty())
            base = QDir::homePath() + QStringLiteral("/.furui-bilibili");
        return base + QStringLiteral("/logs");
    }();
    return dir + QStringLiteral("/furui-%1.log")
                     .arg(QDate::currentDate().toString(QStringLiteral("yyyyMMdd")));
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
    m_path = todayPath();
    m_notifyTimer = new QTimer(this);
    m_notifyTimer->setSingleShot(true);
    m_notifyTimer->setInterval(220);
    connect(m_notifyTimer, &QTimer::timeout, this, &Logger::logAppended);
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
        m_path = todayPath();
        if (!on)
            closeFile(); // 关闭开关时立刻释放句柄，之后不再占用文件
    }
    if (changed)
        emit fileEnabledChanged();
    if (!on)
        return;
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    if (changed) {
        append(QStringLiteral("I"),
               QStringLiteral("日志写入已开启：%1").arg(QDir::toNativeSeparators(m_path)));
        emit filePathChanged();
    }
}

bool Logger::fileEnabled() const
{
    QMutexLocker lock(&m_mutex);
    return m_fileEnabled;
}

QString Logger::filePath() const
{
    QMutexLocker lock(&m_mutex);
    return m_path.isEmpty() ? todayPath() : m_path;
}

QString Logger::directory() const
{
    return QFileInfo(filePath()).absolutePath();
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
    // append() 可能来自任意线程：定时器只能在所属线程启动
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this] { scheduleNotify(); }, Qt::QueuedConnection);
        return;
    }
    if (m_notifyTimer && !m_notifyTimer->isActive())
        m_notifyTimer->start();
}

void Logger::append(const QString &level, const QString &message)
{
    QString body = message;
    if (body.size() > 6000)
        body = body.left(6000) + QStringLiteral("…");
    const QString stamp = QDateTime::currentDateTime()
                              .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    const QString line = QStringLiteral("%1 [%2] %3").arg(stamp, level, body);

    {
        QMutexLocker lock(&m_mutex);
        m_ring.append(line);
        while (m_ring.size() > kMaxRingLines)
            m_ring.removeFirst();
        if (!m_fileEnabled) {
            // 只进内存：仍然通知界面刷新
        } else {
            // 跨天时文件名要跟着换：长时间运行的桌面端可能连着挂好几天
            const QString want = todayPath();
            if (want != m_path) {
                closeFile();
                m_path = want;
            }
            // mkpath 是系统调用，只在该目录第一次使用时做一次（跨天路径会变化）
            const QString dir = QFileInfo(m_path).absolutePath();
            if (m_dir != dir) {
                m_dir = dir;
                QDir().mkpath(dir);
            }
            // 句柄常驻：只有首次写入、跨天、轮转后才重新打开
            if (!m_file || !m_file->isOpen()) {
                closeFile();
                m_file = new QFile(m_path);
                if (!m_file->open(QIODevice::WriteOnly | QIODevice::Append)) {
                    delete m_file;
                    m_file = nullptr;
                }
            }
            // 超过 8 MB 就留一份上一代，避免长期开启把手机存储写满
            if (m_file && m_file->size() > kMaxFileBytes) {
                closeFile();
                const QString old = m_path + QStringLiteral(".1");
                QFile::remove(old);
                QFile::rename(m_path, old);
                m_file = new QFile(m_path);
                if (!m_file->open(QIODevice::WriteOnly | QIODevice::Append)) {
                    delete m_file;
                    m_file = nullptr;
                }
            }
            if (m_file) {
                m_file->write(line.toUtf8());
                m_file->write("\n");
                // 每条立即 flush：崩溃时最后几行不能丢
                m_file->flush();
            }
        }
    }
    scheduleNotify();
}
