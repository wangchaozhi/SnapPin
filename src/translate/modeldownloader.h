#pragma once

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

struct ModelFileSpec {
    QString localName;   // 保存到模型包目录里的文件名
    QStringList urls;    // 主镜像与备用镜像 URL（按顺序回退）
    qint64 expectedSize = 0;
};

struct ModelPackSpec {
    QString id;          // 如 "en-zh"、"zh-en"
    QString displayName; // 界面显示名
    QList<ModelFileSpec> files;

    qint64 totalSize() const;
};

enum class ModelPackStatus {
    NotInstalled,
    Partial,     // 已有部分 .part 或部分文件，可断点续传
    Downloading, // 正在下载
    Installed,   // 全部文件完整就绪
};

struct ModelPackProgress {
    ModelPackStatus status = ModelPackStatus::NotInstalled;
    qint64 downloadedBytes = 0;
    qint64 totalBytes = 0;
    double bytesPerSec = 0.0;
    QString currentFile;
    QString error;
};

// 支持 HTTP Range 断点续传、暂停/继续、镜像自动回退的模型下载器
class ModelDownloader : public QObject {
    Q_OBJECT
public:
    explicit ModelDownloader(QObject* parent = nullptr);
    ~ModelDownloader() override;

    static QString modelsRootDir();
    static QString packDir(const QString& packId);
    static QList<ModelPackSpec> builtinPacks();
    static ModelPackSpec packSpec(const QString& packId);

    // 静态查询（不依赖实例，供引擎与界面检查就绪状态）
    static bool isPackInstalled(const QString& packId);
    static ModelPackProgress inspectPack(const ModelPackSpec& spec, const QString& targetDir);

    ModelPackProgress packProgress(const QString& packId) const;
    bool isDownloading(const QString& packId) const;

    // 启动或继续下载内置模型包（自动从 .part 断点续传）
    void start(const QString& packId);
    // 通用接口：下载自定义模型包到指定目录（供单元测试使用）
    void startCustom(const ModelPackSpec& spec, const QString& targetDir);
    // 暂停下载（保留 .part 文件，下次 start 直接续传）
    void pause(const QString& packId);
    // 删除已下载或半成品文件
    bool removePack(const QString& packId);

signals:
    void progressChanged(const QString& packId, const ModelPackProgress& progress);
    void finished(const QString& packId, bool ok, const QString& error);

private:
    struct ActiveJob {
        ModelPackSpec spec;
        QString targetDir;
        int fileIndex = 0;
        int urlIndex = 0;
        int retriesOnUrl = 0;
        qint64 completedFilesBytes = 0;
        qint64 currentFileBaseOffset = 0; // 当前文件已写入磁盘的起始偏移
        qint64 currentFileWritten = 0;    // 当前请求已写入字节数
        qint64 currentFileExpected = 0;
        bool headersHandled = false;
        bool paused = false;
        std::unique_ptr<QFile> partFile;
        QPointer<QNetworkReply> reply;
        QElapsedTimer speedTimer;
        qint64 speedBytes = 0;
        double bytesPerSec = 0.0;
        QElapsedTimer emitTimer;
    };

    void downloadNextFile(const QString& packId);
    void startCurrentFileRequest(const QString& packId);
    void handleReadyRead(const QString& packId);
    void handleFileFinished(const QString& packId);
    void emitJobProgress(const QString& packId, bool force);
    void cleanupReply(ActiveJob& job);

    QNetworkAccessManager* m_net;
    QHash<QString, std::shared_ptr<ActiveJob>> m_jobs;
};
