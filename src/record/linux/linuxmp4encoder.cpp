#include "record/mp4encoder.h"

#include <QProcess>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

namespace {

class LinuxMp4Encoder final : public IMp4Encoder {
public:
    ~LinuxMp4Encoder() override
    {
        if (m_opened)
            close();
    }

    bool open(const QString& filePath, int width, int height, int fps, int quality) override
    {
        if (m_opened)
            close();

        const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (ffmpeg.isEmpty()) {
            m_error = QStringLiteral("未找到 ffmpeg，请安装 ffmpeg 后再录制 MP4（GIF 可直接使用）");
            return false;
        }

        m_width = std::max(2, width & ~1);
        m_height = std::max(2, height & ~1);
        m_fps = qBound(5, fps, 60);
        m_writtenFrames = 0;
        m_lastFrame = QImage();
        m_error.clear();

        const int q = qBound(0, quality, 2);
        const QString crf = (q == 0) ? QStringLiteral("27") : (q == 1 ? QStringLiteral("23") : QStringLiteral("19"));
        m_proc = std::make_unique<QProcess>();
        // 丢弃 stdout/stderr，避免长时间录屏时 ffmpeg 日志写满 64KB 管道缓冲区导致死锁
        m_proc->setStandardOutputFile(QProcess::nullDevice());
        m_proc->setStandardErrorFile(QProcess::nullDevice());
        const QStringList args = {
            QStringLiteral("-y"),
            QStringLiteral("-f"), QStringLiteral("rawvideo"),
            QStringLiteral("-pix_fmt"), QStringLiteral("bgra"),
            QStringLiteral("-s"), QStringLiteral("%1x%2").arg(m_width).arg(m_height),
            QStringLiteral("-r"), QString::number(m_fps),
            QStringLiteral("-i"), QStringLiteral("pipe:0"),
            QStringLiteral("-c:v"), QStringLiteral("libx264"),
            QStringLiteral("-vf"), QStringLiteral("scale=out_color_matrix=bt709:out_range=tv"),
            QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
            QStringLiteral("-color_range"), QStringLiteral("tv"),
            QStringLiteral("-colorspace"), QStringLiteral("bt709"),
            QStringLiteral("-color_primaries"), QStringLiteral("bt709"),
            QStringLiteral("-color_trc"), QStringLiteral("bt709"),
            QStringLiteral("-preset"), QStringLiteral("veryfast"),
            QStringLiteral("-crf"), crf,
            QStringLiteral("-movflags"), QStringLiteral("+faststart"),
            filePath,
        };
        m_proc->start(ffmpeg, args, QIODevice::WriteOnly);
        if (!m_proc->waitForStarted(3000)) {
            m_error = QStringLiteral("无法启动 ffmpeg");
            m_proc.reset();
            return false;
        }
        m_opened = true;
        return true;
    }

    bool addFrame(const QImage& frameIn, qint64 timestampMs) override
    {
        if (!m_opened || !m_proc || frameIn.isNull())
            return false;
        QImage img = frameIn.format() == QImage::Format_RGB32 ? frameIn : frameIn.convertToFormat(QImage::Format_RGB32);
        if (std::abs(img.width() - m_width) <= 1 && std::abs(img.height() - m_height) <= 1) {
            if (img.width() > m_width || img.height() > m_height)
                img = img.copy(0, 0, std::min(img.width(), m_width), std::min(img.height(), m_height));
        }
        if (img.width() != m_width || img.height() != m_height)
            img = img.scaled(m_width, m_height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        // 上层 VFR 会跳过连续静止帧，rawvideo 管道是恒定帧率，需按真实时间戳补齐静止帧以保证播放时长准确
        if (!m_lastFrame.isNull() && timestampMs > 0) {
            const qint64 targetIdx = std::llround(double(timestampMs) * double(m_fps) / 1000.0);
            const qint64 gap = qBound<qint64>(0, targetIdx - m_writtenFrames, qint64(m_fps) * 5);
            for (qint64 i = 0; i < gap; ++i) {
                if (!writeRawFrame(m_lastFrame))
                    return false;
                ++m_writtenFrames;
            }
        }

        if (!writeRawFrame(img))
            return false;
        m_lastFrame = std::move(img);
        ++m_writtenFrames;
        return true;
    }

    bool close() override
    {
        if (!m_opened)
            return true;
        m_opened = false;
        m_lastFrame = QImage();
        bool ok = false;
        if (m_proc) {
            if (m_proc->state() == QProcess::Running)
                m_proc->closeWriteChannel();
            const bool finished = m_proc->state() == QProcess::NotRunning || m_proc->waitForFinished(15000);
            if (!finished) {
                m_proc->terminate();
                if (!m_proc->waitForFinished(2000)) {
                    m_proc->kill();
                    m_proc->waitForFinished(2000);
                }
            }
            ok = finished && m_proc->exitStatus() == QProcess::NormalExit && m_proc->exitCode() == 0;
            if (!ok && m_error.isEmpty())
                m_error = QStringLiteral("ffmpeg 编码未正常结束");
            m_proc.reset();
        }
        return ok;
    }

    QString lastError() const override { return m_error; }

private:
    bool writeRawFrame(const QImage& img)
    {
        if (m_proc->state() != QProcess::Running) {
            m_error = QStringLiteral("写入 ffmpeg 管道失败");
            return false;
        }
        const qint64 rowBytes = qint64(m_width) * 4;
        if (img.bytesPerLine() == rowBytes) {
            const qint64 totalBytes = rowBytes * m_height;
            if (m_proc->write(reinterpret_cast<const char*>(img.constBits()), totalBytes) != totalBytes) {
                m_error = QStringLiteral("写入 ffmpeg 管道失败");
                return false;
            }
        } else {
            for (int y = 0; y < m_height; ++y) {
                if (m_proc->write(reinterpret_cast<const char*>(img.constScanLine(y)), rowBytes) != rowBytes) {
                    m_error = QStringLiteral("写入 ffmpeg 管道失败");
                    return false;
                }
            }
        }
        if (m_proc->bytesToWrite() > 8 * 1024 * 1024) {
            if (!m_proc->waitForBytesWritten(3000) && m_proc->state() != QProcess::Running) {
                m_error = QStringLiteral("写入 ffmpeg 管道失败");
                return false;
            }
        }
        return true;
    }

    std::unique_ptr<QProcess> m_proc;
    int m_width = 0;
    int m_height = 0;
    int m_fps = 30;
    qint64 m_writtenFrames = 0;
    QImage m_lastFrame;
    bool m_opened = false;
    QString m_error;
};

} // namespace

std::unique_ptr<IMp4Encoder> createMp4Encoder()
{
    return std::make_unique<LinuxMp4Encoder>();
}

bool mp4RecordingSupported()
{
    return !QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty();
}
