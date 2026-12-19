#include "record/mp4encoder.h"

#include <QFile>
#include <algorithm>
#include <cstring>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

namespace {

class MacMp4Encoder final : public IMp4Encoder {
public:
    ~MacMp4Encoder() override
    {
        if (m_opened)
            close();
    }

    bool open(const QString& filePath, int width, int height, int fps, int quality) override
    {
        if (m_opened)
            close();

        // H.264 要求宽高为偶数
        m_width = std::max(2, width & ~1);
        m_height = std::max(2, height & ~1);
        m_fps = qBound(5, fps, 60);
        m_lastPtsMs = -1;
        m_error.clear();

        if (QFile::exists(filePath))
            QFile::remove(filePath);

        @autoreleasepool {
            NSURL* url = [NSURL fileURLWithPath:filePath.toNSString()];
            NSError* err = nil;
            m_writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&err];
            if (!m_writer || err) {
                m_error = err ? QString::fromNSString(err.localizedDescription) : QStringLiteral("无法创建 MP4 写入器");
                cleanup();
                return false;
            }

            // 针对桌面录屏标定的 H.264 压缩码率（0=小体积清晰, 1=标准, 2=高清）
            const int q = qBound(0, quality, 2);
            const double bpp = (q == 0) ? 0.028 : (q == 1 ? 0.052 : 0.10);
            const double minRate = (q == 0) ? 300000.0 : (q == 1 ? 500000.0 : 1000000.0);
            const double maxRate = (q == 0) ? 1800000.0 : (q == 1 ? 4000000.0 : 10000000.0);
            const double rawRate = double(m_width) * double(m_height) * double(m_fps) * bpp;
            const int bitRate = int(qBound(minRate, rawRate, maxRate));
            NSDictionary* compression = @{
                AVVideoAverageBitRateKey : @(bitRate),
                AVVideoMaxKeyFrameIntervalKey : @(m_fps * 5),
                AVVideoAllowFrameReorderingKey : @YES,
                AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
            };
            NSDictionary* colorProps = @{
                AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
                AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
                AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
            };
            NSDictionary* videoSettings = @{
                AVVideoCodecKey : AVVideoCodecTypeH264,
                AVVideoWidthKey : @(m_width),
                AVVideoHeightKey : @(m_height),
                AVVideoColorPropertiesKey : colorProps,
                AVVideoCompressionPropertiesKey : compression,
            };

            m_input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:videoSettings];
            m_input.expectsMediaDataInRealTime = YES;

            NSDictionary* pixelAttrs = @{
                (NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                (NSString*)kCVPixelBufferWidthKey : @(m_width),
                (NSString*)kCVPixelBufferHeightKey : @(m_height),
                (NSString*)kCVPixelBufferCGImageCompatibilityKey : @YES,
                (NSString*)kCVPixelBufferCGBitmapContextCompatibilityKey : @YES,
            };
            m_adaptor = [AVAssetWriterInputPixelBufferAdaptor
                assetWriterInputPixelBufferAdaptorWithAssetWriterInput:m_input
                                           sourcePixelBufferAttributes:pixelAttrs];

            if (![m_writer canAddInput:m_input]) {
                m_error = QStringLiteral("无法配置 H.264 视频轨");
                cleanup();
                return false;
            }
            [m_writer addInput:m_input];

            if (![m_writer startWriting]) {
                m_error = m_writer.error ? QString::fromNSString(m_writer.error.localizedDescription)
                                         : QStringLiteral("无法启动 MP4 写入");
                cleanup();
                return false;
            }
            [m_writer startSessionAtSourceTime:CMTimeMake(0, 1000)];
            m_opened = true;
            return true;
        }
    }

    bool addFrame(const QImage& frameIn, qint64 timestampMs) override
    {
        if (!m_opened || !m_writer || !m_input || !m_adaptor)
            return false;

        if (timestampMs <= m_lastPtsMs)
            timestampMs = m_lastPtsMs + 1;

        QImage img = frameIn.format() == QImage::Format_RGB32 ? frameIn : frameIn.convertToFormat(QImage::Format_RGB32);
        if (std::abs(img.width() - m_width) <= 1 && std::abs(img.height() - m_height) <= 1) {
            if (img.width() > m_width || img.height() > m_height)
                img = img.copy(0, 0, std::min(img.width(), m_width), std::min(img.height(), m_height));
        }
        if (img.width() != m_width || img.height() != m_height)
            img = img.scaled(m_width, m_height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        @autoreleasepool {
            if (m_writer.status != AVAssetWriterStatusWriting) {
                m_error = m_writer.error ? QString::fromNSString(m_writer.error.localizedDescription)
                                         : QStringLiteral("写入视频帧失败");
                return false;
            }
            // 等待编码器就绪（短暂自旋，防止丢帧）
            for (int i = 0; i < 40 && !m_input.readyForMoreMediaData; ++i) {
                if (m_writer.status != AVAssetWriterStatusWriting) {
                    m_error = m_writer.error ? QString::fromNSString(m_writer.error.localizedDescription)
                                             : QStringLiteral("写入视频帧失败");
                    return false;
                }
                [NSThread sleepForTimeInterval:0.005];
            }
            if (!m_input.readyForMoreMediaData)
                return true; // 编码器偶发繁忙时跳过这一帧，不中断录制

            CVPixelBufferRef pixelBuffer = nullptr;
            CVPixelBufferPoolRef pool = m_adaptor.pixelBufferPool;
            CVReturn status = pool ? CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pixelBuffer)
                                   : CVPixelBufferCreate(kCFAllocatorDefault, size_t(m_width), size_t(m_height),
                                                         kCVPixelFormatType_32BGRA, nullptr, &pixelBuffer);
            if (status != kCVReturnSuccess || !pixelBuffer) {
                m_error = QStringLiteral("无法分配视频帧缓冲区");
                return false;
            }

            if (CVPixelBufferLockBaseAddress(pixelBuffer, 0) != kCVReturnSuccess) {
                CVPixelBufferRelease(pixelBuffer);
                m_error = QStringLiteral("无法分配视频帧缓冲区");
                return false;
            }
            uint8_t* dstBase = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));
            const size_t dstBpl = CVPixelBufferGetBytesPerRow(pixelBuffer);
            const size_t srcBpl = size_t(img.bytesPerLine());
            const size_t copyBytes = std::min(size_t(m_width) * 4, std::min(dstBpl, srcBpl));
            if (!dstBase) {
                CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);
                CVPixelBufferRelease(pixelBuffer);
                m_error = QStringLiteral("无法分配视频帧缓冲区");
                return false;
            }
            if (dstBpl == srcBpl && dstBpl == copyBytes) {
                std::memcpy(dstBase, img.constBits(), copyBytes * size_t(m_height));
            } else {
                for (int y = 0; y < m_height; ++y)
                    std::memcpy(dstBase + size_t(y) * dstBpl, img.constScanLine(y), copyBytes);
            }
            CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

            const CMTime pts = CMTimeMake(timestampMs, 1000);
            const BOOL ok = [m_adaptor appendPixelBuffer:pixelBuffer withPresentationTime:pts];
            CVPixelBufferRelease(pixelBuffer);
            if (!ok) {
                m_error = m_writer.error ? QString::fromNSString(m_writer.error.localizedDescription)
                                         : QStringLiteral("写入视频帧失败");
                return false;
            }
            m_lastPtsMs = timestampMs;
            return true;
        }
    }

    bool close() override
    {
        if (!m_opened)
            return true;
        m_opened = false;
        bool ok = true;
        @autoreleasepool {
            if (m_writer && m_writer.status == AVAssetWriterStatusWriting) {
                [m_input markAsFinished];
                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                [m_writer finishWritingWithCompletionHandler:^{
                    dispatch_semaphore_signal(sem);
                }];
                if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0) {
                    [m_writer cancelWriting];
                    ok = false;
                }
            }
            if (!m_writer || m_writer.status != AVAssetWriterStatusCompleted) {
                ok = false;
                if (m_writer && m_writer.error)
                    m_error = QString::fromNSString(m_writer.error.localizedDescription);
            }
            cleanup();
        }
        return ok;
    }

    QString lastError() const override { return m_error; }

private:
    void cleanup()
    {
        m_adaptor = nil;
        m_input = nil;
        m_writer = nil;
    }

    AVAssetWriter* m_writer = nil;
    AVAssetWriterInput* m_input = nil;
    AVAssetWriterInputPixelBufferAdaptor* m_adaptor = nil;
    int m_width = 0;
    int m_height = 0;
    int m_fps = 30;
    qint64 m_lastPtsMs = -1;
    bool m_opened = false;
    QString m_error;
};

} // namespace

std::unique_ptr<IMp4Encoder> createMp4Encoder()
{
    return std::make_unique<MacMp4Encoder>();
}

bool mp4RecordingSupported()
{
    return true;
}
