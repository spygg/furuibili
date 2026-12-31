#pragma once
// 意见反馈：正文 + 可选照片 + 可选最近日志，先走系统邮件应用发送到作者邮箱。
//
// 设计取舍：
//   · Android 上 mailto 带不了附件，所以照片/日志走 ACTION_SEND_MULTIPLE +
//     FileProvider content:// URI，由系统邮件 App 真正发出；
//   · 桌面端没有 FileProvider，降级为 mailto，照片路径写进正文提示手动添加；
//   · 日志不直接读 furui.log 原文件（句柄常开且可能 100MB），而是用 Logger
//     的尾部快照写一份 ≤512KB 的临时文本，随邮件一起发。
#include <QObject>
#include <QStringList>

class FeedbackManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList photos READ photos NOTIFY photosChanged)
    Q_PROPERTY(bool hasLog READ hasLog NOTIFY hasLogChanged)
    Q_PROPERTY(QString logSizeText READ logSizeText NOTIFY hasLogChanged)
    Q_PROPERTY(QString email READ email CONSTANT)

public:
    static FeedbackManager *instance();

    QStringList photos() const;
    bool hasLog() const;
    QString email() const;
    // Q_PROPERTY getter（QML 里 Feedback.logSizeText 直接当字符串用）
    QString logSizeText() const;

    Q_INVOKABLE void pickPhotos();
    Q_INVOKABLE void removePhoto(int index);
    Q_INVOKABLE void clearPhotos();
    // 返回 true 表示「已成功把邮件交给系统」，不代表用户真的发出了（邮件 App 里还能取消）
    Q_INVOKABLE bool send(const QString &body, bool includeLog);
    // 设备上没有邮件应用时的退路：把反馈内容复制到剪贴板，用户自己粘贴到邮箱
    Q_INVOKABLE void copyToClipboard(const QString &body);

#ifdef Q_OS_ANDROID
    // 由 JNI 回调转入，线程安全由 invokeMethod 保证
    void onPhotosPicked(const QStringList &uris);
#endif

signals:
    void photosChanged();
    void hasLogChanged();
    void statusMessage(const QString &text);

private slots:
    void onPhotosReady(const QStringList &paths);

private:
    explicit FeedbackManager(QObject *parent = nullptr);
    ~FeedbackManager() override;
    QString ensurePhotoDir() const;
    QString prepareLog();
    QString deviceLabel() const;
    QString envBlock() const;

    QStringList m_photos;
    mutable QString m_logFile;
};
