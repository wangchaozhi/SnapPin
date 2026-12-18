#pragma once

#include <QImage>
#include <QString>
#include <memory>

// 跨平台 MP4 (H.264) 视频编码接口：
// - macOS：AVFoundation (AVAssetWriter 硬件加速 H.264，零外部依赖)
// - Windows：Media Foundation (IMFSinkWriter H.264，零外部依赖)
// - Linux：系统 ffmpeg 管道（未安装时返回错误提示，GIF 仍原生可用）
class IMp4Encoder {
public:
    virtual ~IMp4Encoder() = default;

    // quality: 0=高压缩(小体积), 1=标准(均衡), 2=高清
    virtual bool open(const QString& filePath, int width, int height, int fps, int quality = 1) = 0;
    virtual bool addFrame(const QImage& frame, qint64 timestampMs) = 0;
    virtual bool close() = 0;
    virtual QString lastError() const = 0;
};

std::unique_ptr<IMp4Encoder> createMp4Encoder();
bool mp4RecordingSupported();
