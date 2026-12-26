#include "modeldownloader.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

namespace {

constexpr int kTransferTimeoutMs = 30 * 1000;
constexpr int kMaxRetriesPerMirror = 2;
constexpr int kRetryDelayMs = 800;

QStringList opusUrls(const QString& repo, const QString& remotePath)
{
    return {
        QStringLiteral("https://www.modelscope.cn/models/%1/resolve/master/%2").arg(repo, remotePath),
        QStringLiteral("https://huggingface.co/%1/resolve/main/%2").arg(repo, remotePath),
    };
}

ModelPackSpec makeOpusPack(const QString& id, const QString& displayName, const QString& repo, qint64 configSize,
                           qint64 spmSize, qint64 vocabSize, qint64 encSize, qint64 decSize)
{
    ModelPackSpec spec;
    spec.id = id;
    spec.displayName = displayName;
    spec.files = {
        {QStringLiteral("config.json"), opusUrls(repo, QStringLiteral("config.json")), configSize},
        {QStringLiteral("source.spm"), opusUrls(repo, QStringLiteral("source.spm")), spmSize},
        {QStringLiteral("vocab.json"), opusUrls(repo, QStringLiteral("vocab.json")), vocabSize},
        {QStringLiteral("encoder_model_quantized.onnx"),
         opusUrls(repo, QStringLiteral("onnx/encoder_model_quantized.onnx")), encSize},
        {QStringLiteral("decoder_model_merged_quantized.onnx"),
         opusUrls(repo, QStringLiteral("onnx/decoder_model_merged_quantized.onnx")), decSize},
    };
    return spec;
}

bool isFileComplete(const QString& path, qint64 expectedSize)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile() || fi.size() <= 0)
        return false;
    return expectedSize <= 0 || fi.size() == expectedSize;
}

qint64 parseContentRangeStart(const QByteArray& header, qint64* outTotal)
{
    // 形如 "bytes 1024-4095/8192"
    static const QRegularExpression kRe(QStringLiteral("^bytes\\s+(\\d+)-(\\d+)/(\\d+|\\*)$"),
                                        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = kRe.match(QString::fromLatin1(header).trimmed());
    if (!m.hasMatch())
        return -1;
    if (outTotal && m.captured(3) != QLatin1String("*"))
        *outTotal = m.captured(3).toLongLong();
    return m.captured(1).toLongLong();
}

} // namespace

qint64 ModelPackSpec::totalSize() const
{
    qint64 sum = 0;
    for (const ModelFileSpec& f : files)
        sum += qMax<qint64>(0, f.expectedSize);
    return sum;
}

ModelDownloader::ModelDownloader(QObject* parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
}

ModelDownloader::~ModelDownloader()
{
    const QStringList ids = m_jobs.keys();
    for (const QString& id : ids)
        pause(id);
}

QString ModelDownloader::modelsRootDir()
{
    const QString env = qEnvironmentVariable("SNAPPIN_TRANSLATE_MODEL_DIR").trimmed();
    if (!env.isEmpty())
        return QDir::cleanPath(env);
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("models/translate"));
}

QString ModelDownloader::packDir(const QString& packId)
{
    return QDir(modelsRootDir()).filePath(packId);
}

QList<ModelPackSpec> ModelDownloader::builtinPacks()
{
    return {
        makeOpusPack(QStringLiteral("en-zh"), tr("英 → 中（OPUS-MT 离线神经翻译）"),
                     QStringLiteral("Xenova/opus-mt-en-zh"), 1503, 806435, 1747795, 52899742, 60212804),
        makeOpusPack(QStringLiteral("zh-en"), tr("中 → 英（OPUS-MT 离线神经翻译）"),
                     QStringLiteral("Xenova/opus-mt-zh-en"), 1389, 804677, 1747906, 52899742, 60212804),
    };
}

ModelPackSpec ModelDownloader::packSpec(const QString& packId)
{
    for (const ModelPackSpec& p : builtinPacks()) {
        if (p.id == packId)
            return p;
    }
    return {};
}

bool ModelDownloader::isPackInstalled(const QString& packId)
{
    const ModelPackSpec spec = packSpec(packId);
    if (spec.id.isEmpty())
        return false;
    return inspectPack(spec, packDir(packId)).status == ModelPackStatus::Installed;
}

ModelPackProgress ModelDownloader::inspectPack(const ModelPackSpec& spec, const QString& targetDir)
{
    ModelPackProgress p;
    p.totalBytes = spec.totalSize();
    const QDir dir(targetDir);
    int completeCount = 0;
    for (const ModelFileSpec& f : spec.files) {
        const QString finalPath = dir.filePath(f.localName);
        if (isFileComplete(finalPath, f.expectedSize)) {
            ++completeCount;
            p.downloadedBytes += QFileInfo(finalPath).size();
            continue;
        }
        const QFileInfo partInfo(finalPath + QStringLiteral(".part"));
        if (partInfo.exists() && partInfo.isFile() && partInfo.size() > 0) {
            const qint64 sz = f.expectedSize > 0 ? qMin(partInfo.size(), f.expectedSize) : partInfo.size();
            p.downloadedBytes += sz;
        }
    }
    if (completeCount == spec.files.size() && !spec.files.isEmpty())
        p.status = ModelPackStatus::Installed;
    else if (p.downloadedBytes > 0)
        p.status = ModelPackStatus::Partial;
    else
        p.status = ModelPackStatus::NotInstalled;
    return p;
}

ModelPackProgress ModelDownloader::packProgress(const QString& packId) const
{
    if (auto it = m_jobs.constFind(packId); it != m_jobs.constEnd()) {
        const auto& job = it.value();
        ModelPackProgress p;
        p.status = ModelPackStatus::Downloading;
        p.totalBytes = job->spec.totalSize();
        p.downloadedBytes = job->completedFilesBytes + job->currentFileBaseOffset + job->currentFileWritten;
        if (p.totalBytes > 0)
            p.downloadedBytes = qMin(p.downloadedBytes, p.totalBytes);
        p.bytesPerSec = job->bytesPerSec;
        if (job->fileIndex >= 0 && job->fileIndex < job->spec.files.size())
            p.currentFile = job->spec.files[job->fileIndex].localName;
        return p;
    }
    return inspectPack(packSpec(packId), packDir(packId));
}

bool ModelDownloader::isDownloading(const QString& packId) const
{
    return m_jobs.contains(packId);
}

void ModelDownloader::start(const QString& packId)
{
    const ModelPackSpec spec = packSpec(packId);
    if (spec.id.isEmpty())
        return;
    startCustom(spec, packDir(packId));
}

void ModelDownloader::startCustom(const ModelPackSpec& spec, const QString& targetDir)
{
    if (spec.id.isEmpty() || spec.files.isEmpty() || m_jobs.contains(spec.id))
        return;

    QDir().mkpath(targetDir);
    auto job = std::make_shared<ActiveJob>();
    job->spec = spec;
    job->targetDir = targetDir;
    job->speedTimer.start();
    job->emitTimer.start();
    m_jobs.insert(spec.id, job);
    downloadNextFile(spec.id);
}

void ModelDownloader::pause(const QString& packId)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto job = it.value();
    job->paused = true;
    cleanupReply(*job);
    m_jobs.erase(it);
    emit progressChanged(packId, inspectPack(job->spec, job->targetDir));
}

bool ModelDownloader::removePack(const QString& packId)
{
    pause(packId);
    const QString dirPath = packDir(packId);
    bool ok = true;
    if (QDir(dirPath).exists())
        ok = QDir(dirPath).removeRecursively();
    emit progressChanged(packId, inspectPack(packSpec(packId), dirPath));
    return ok;
}

void ModelDownloader::cleanupReply(ActiveJob& job)
{
    if (job.reply) {
        QNetworkReply* r = job.reply;
        job.reply = nullptr;
        r->disconnect(this);
        r->abort();
        r->deleteLater();
    }
    if (job.partFile) {
        if (job.partFile->isOpen()) {
            job.partFile->flush();
            job.partFile->close();
        }
        job.partFile.reset();
    }
}

void ModelDownloader::downloadNextFile(const QString& packId)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto job = it.value();
    const QDir dir(job->targetDir);

    // 跳过已完整存在的文件（或者 .part 已满直接原子改名）
    while (job->fileIndex < job->spec.files.size()) {
        const ModelFileSpec& f = job->spec.files[job->fileIndex];
        const QString finalPath = dir.filePath(f.localName);
        const QString partPath = finalPath + QStringLiteral(".part");
        if (isFileComplete(finalPath, f.expectedSize)) {
            job->completedFilesBytes += QFileInfo(finalPath).size();
            ++job->fileIndex;
            continue;
        }
        const QFileInfo partInfo(partPath);
        if (f.expectedSize > 0 && partInfo.exists() && partInfo.size() == f.expectedSize) {
            QFile::remove(finalPath);
            if (QFile::rename(partPath, finalPath)) {
                job->completedFilesBytes += f.expectedSize;
                ++job->fileIndex;
                continue;
            }
        }
        break;
    }

    if (job->fileIndex >= job->spec.files.size()) {
        const ModelPackSpec spec = job->spec;
        const QString targetDir = job->targetDir;
        cleanupReply(*job);
        m_jobs.erase(it);
        emit progressChanged(packId, inspectPack(spec, targetDir));
        emit finished(packId, true, QString());
        return;
    }

    job->urlIndex = 0;
    job->retriesOnUrl = 0;
    startCurrentFileRequest(packId);
}

void ModelDownloader::startCurrentFileRequest(const QString& packId)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto job = it.value();
    if (job->paused)
        return;

    const ModelFileSpec& f = job->spec.files[job->fileIndex];
    if (job->urlIndex >= f.urls.size()) {
        const ModelPackSpec spec = job->spec;
        const QString targetDir = job->targetDir;
        cleanupReply(*job);
        m_jobs.erase(it);
        ModelPackProgress p = inspectPack(spec, targetDir);
        p.error = tr("所有镜像源均下载失败，请检查网络或代理设置后点击继续（已保留断点）");
        emit progressChanged(packId, p);
        emit finished(packId, false, p.error);
        return;
    }

    const QDir dir(job->targetDir);
    const QString partPath = dir.filePath(f.localName + QStringLiteral(".part"));
    qint64 offset = 0;
    const QFileInfo partInfo(partPath);
    if (partInfo.exists() && partInfo.isFile()) {
        offset = partInfo.size();
        if (f.expectedSize > 0 && offset > f.expectedSize) {
            QFile::remove(partPath);
            offset = 0;
        }
    }

    job->currentFileBaseOffset = offset;
    job->currentFileWritten = 0;
    job->currentFileExpected = f.expectedSize;
    job->headersHandled = false;
    job->partFile = std::make_unique<QFile>(partPath);

    QNetworkRequest req{QUrl(f.urls[job->urlIndex])};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false); // 兼容本地代理（Clash / v2rayN）
    req.setTransferTimeout(kTransferTimeoutMs);
#ifdef APP_VERSION
    req.setRawHeader("User-Agent", "SnapPin/" APP_VERSION);
#else
    req.setRawHeader("User-Agent", "SnapPin");
#endif
    if (offset > 0)
        req.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(offset) + "-");

    QNetworkReply* reply = m_net->get(req);
    job->reply = reply;
    emitJobProgress(packId, true);

    connect(reply, &QNetworkReply::readyRead, this, [this, packId] { handleReadyRead(packId); });
    connect(reply, &QNetworkReply::finished, this, [this, packId] { handleFileFinished(packId); });
}

void ModelDownloader::handleReadyRead(const QString& packId)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto job = it.value();
    if (job->paused || !job->reply || !job->partFile)
        return;

    QNetworkReply* reply = job->reply;
    if (!job->headersHandled) {
        job->headersHandled = true;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400)
            return; // 留给 finished 处理错误与重试

        QIODevice::OpenMode mode = QIODevice::WriteOnly | QIODevice::Truncate;
        if (job->currentFileBaseOffset > 0 && status == 206) {
            qint64 totalFromRange = 0;
            const qint64 rangeStart = parseContentRangeStart(reply->rawHeader("Content-Range"), &totalFromRange);
            if (rangeStart < 0 || rangeStart == job->currentFileBaseOffset) {
                mode = QIODevice::WriteOnly | QIODevice::Append;
                if (job->currentFileExpected <= 0 && totalFromRange > 0)
                    job->currentFileExpected = totalFromRange;
            } else {
                // 服务器返回的偏移与本地断点不一致，从头写入以保数据完整
                job->currentFileBaseOffset = 0;
            }
        } else {
            // 服务器返回 200（不支持 Range），从头覆盖写入
            job->currentFileBaseOffset = 0;
            const qint64 contentLen = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
            if (job->currentFileExpected <= 0 && contentLen > 0)
                job->currentFileExpected = contentLen;
        }
        if (!job->partFile->open(mode)) {
            cleanupReply(*job);
            const ModelPackSpec spec = job->spec;
            const QString targetDir = job->targetDir;
            m_jobs.erase(it);
            ModelPackProgress p = inspectPack(spec, targetDir);
            p.error = tr("无法写入模型文件：%1").arg(targetDir);
            emit progressChanged(packId, p);
            emit finished(packId, false, p.error);
            return;
        }
    }

    const QByteArray chunk = reply->readAll();
    if (chunk.isEmpty())
        return;
    if (job->partFile->isOpen()) {
        const qint64 written = job->partFile->write(chunk);
        if (written > 0) {
            job->currentFileWritten += written;
            job->speedBytes += written;
        }
    }

    const qint64 elapsed = job->speedTimer.elapsed();
    if (elapsed >= 500) {
        const double instant = double(job->speedBytes) * 1000.0 / double(elapsed);
        job->bytesPerSec = job->bytesPerSec > 0 ? (job->bytesPerSec * 0.6 + instant * 0.4) : instant;
        job->speedBytes = 0;
        job->speedTimer.restart();
    }
    emitJobProgress(packId, false);
}

void ModelDownloader::handleFileFinished(const QString& packId)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto job = it.value();
    if (job->paused || !job->reply)
        return;

    // 把缓冲区里最后一段数据写盘
    handleReadyRead(packId);
    if (!m_jobs.contains(packId))
        return;

    QNetworkReply* reply = job->reply;
    const QNetworkReply::NetworkError netErr = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString errStr = reply->errorString();
    cleanupReply(*job);

    const ModelFileSpec& f = job->spec.files[job->fileIndex];
    const QDir dir(job->targetDir);
    const QString finalPath = dir.filePath(f.localName);
    const QString partPath = finalPath + QStringLiteral(".part");

    if (status == 416) {
        // Range 越界：清掉损坏的 .part 从头重新下载当前文件
        QFile::remove(partPath);
        QTimer::singleShot(100, this, [this, packId] { startCurrentFileRequest(packId); });
        return;
    }

    const qint64 partSize = QFileInfo(partPath).size();
    const bool sizeOk = (netErr == QNetworkReply::NoError) && partSize > 0
                        && (job->currentFileExpected <= 0 || partSize == job->currentFileExpected);

    if (sizeOk) {
        QFile::remove(finalPath);
        if (!QFile::rename(partPath, finalPath)) {
            const ModelPackSpec spec = job->spec;
            const QString targetDir = job->targetDir;
            m_jobs.erase(it);
            ModelPackProgress p = inspectPack(spec, targetDir);
            p.error = tr("保存模型文件失败：%1").arg(f.localName);
            emit progressChanged(packId, p);
            emit finished(packId, false, p.error);
            return;
        }
        job->completedFilesBytes += partSize;
        job->currentFileBaseOffset = 0;
        job->currentFileWritten = 0;
        ++job->fileIndex;
        emitJobProgress(packId, true);
        downloadNextFile(packId);
        return;
    }

    // 失败时保留已落盘的 .part 字节，自动从断点重试；若有实际字节推进则重置重试计数，耗尽后切换备用镜像
    if (job->currentFileWritten > 0) {
        job->retriesOnUrl = 0;
    } else if (++job->retriesOnUrl > kMaxRetriesPerMirror) {
        job->retriesOnUrl = 0;
        ++job->urlIndex;
    }
    if (job->urlIndex < f.urls.size()) {
        m_net->clearConnectionCache();
        QTimer::singleShot(kRetryDelayMs, this, [this, packId] { startCurrentFileRequest(packId); });
        return;
    }

    const ModelPackSpec spec = job->spec;
    const QString targetDir = job->targetDir;
    m_jobs.erase(it);
    ModelPackProgress p = inspectPack(spec, targetDir);
    p.error = status ? tr("下载失败（HTTP %1，已保留断点可续传）").arg(status)
                     : tr("下载失败：%1（已保留断点可续传）").arg(errStr);
    emit progressChanged(packId, p);
    emit finished(packId, false, p.error);
}

void ModelDownloader::emitJobProgress(const QString& packId, bool force)
{
    auto it = m_jobs.find(packId);
    if (it == m_jobs.end())
        return;
    auto& job = it.value();
    if (!force && job->emitTimer.elapsed() < 100)
        return;
    job->emitTimer.restart();
    emit progressChanged(packId, packProgress(packId));
}
