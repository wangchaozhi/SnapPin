#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "record/mp4encoder.h"

#include <QFile>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

class WinMp4Encoder final : public IMp4Encoder {
public:
    ~WinMp4Encoder() override
    {
        if (m_opened)
            close();
    }

    bool open(const QString& filePath, int width, int height, int fps, int quality) override
    {
        if (m_opened)
            close();

        m_width = std::max(2, width & ~1);
        m_height = std::max(2, height & ~1);
        m_fps = qBound(5, fps, 60);
        m_lastPtsMs = -1;
        m_error.clear();

        if (QFile::exists(filePath))
            QFile::remove(filePath);

        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_comInit = SUCCEEDED(coHr);

        if (FAILED(MFStartup(MF_VERSION))) {
            m_error = QStringLiteral("无法初始化 Windows Media Foundation");
            cleanup();
            return false;
        }
        m_mfStarted = true;

        const std::wstring wpath = filePath.toStdWString();
        // 优先启用硬件编码；部分显卡驱动 / 远程桌面 / 虚拟机下硬件 MFT 不可用时自动退回软件编码
        if (!initWriter(wpath, true, quality)) {
            m_writer.Reset();
            if (QFile::exists(filePath))
                QFile::remove(filePath);
            if (!initWriter(wpath, false, quality)) {
                if (m_error.isEmpty())
                    m_error = QStringLiteral("无法启动 MP4 编码");
                cleanup();
                if (QFile::exists(filePath))
                    QFile::remove(filePath);
                return false;
            }
        }

        m_opened = true;
        return true;
    }

    bool addFrame(const QImage& frameIn, qint64 timestampMs) override
    {
        if (!m_opened || !m_writer || frameIn.isNull())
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
        if (img.isNull() || img.width() != m_width || img.height() != m_height)
            return false;

        const DWORD bufSize = DWORD(m_width) * DWORD(m_height) * 4;
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(MFCreateMemoryBuffer(bufSize, &buffer)))
            return false;

        BYTE* dst = nullptr;
        if (FAILED(buffer->Lock(&dst, nullptr, nullptr)))
            return false;
        const size_t rowBytes = size_t(m_width) * 4;
        for (int y = 0; y < m_height; ++y)
            std::memcpy(dst + size_t(y) * rowBytes, img.constScanLine(y), rowBytes);
        buffer->Unlock();
        if (FAILED(buffer->SetCurrentLength(bufSize)))
            return false;

        ComPtr<IMFSample> sample;
        if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get())))
            return false;
        sample->SetSampleTime(LONGLONG(timestampMs) * 10000LL);
        sample->SetSampleDuration(10000000LL / m_fps);

        if (FAILED(m_writer->WriteSample(m_streamIndex, sample.Get()))) {
            m_error = QStringLiteral("写入视频帧失败");
            return false;
        }
        m_lastPtsMs = timestampMs;
        return true;
    }

    bool close() override
    {
        if (!m_opened)
            return true;
        m_opened = false;
        const bool ok = m_writer && SUCCEEDED(m_writer->Finalize());
        cleanup();
        return ok;
    }

    QString lastError() const override { return m_error; }

private:
    bool initWriter(const std::wstring& wpath, bool enableHardware, int quality)
    {
        m_writer.Reset();
        m_streamIndex = 0;

        ComPtr<IMFAttributes> attrs;
        if (FAILED(MFCreateAttributes(&attrs, 2)))
            return false;
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHardware ? TRUE : FALSE);
        attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

        if (FAILED(MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs.Get(), &m_writer))) {
            m_error = QStringLiteral("无法创建 MP4 输出文件");
            return false;
        }

        // 输出视频轨：H.264
        ComPtr<IMFMediaType> outType;
        if (FAILED(MFCreateMediaType(&outType)))
            return false;
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        const int q = qBound(0, quality, 2);
        const double bpp = (q == 0) ? 0.028 : (q == 1 ? 0.052 : 0.10);
        const double minRate = (q == 0) ? 300000.0 : (q == 1 ? 500000.0 : 1000000.0);
        const double maxRate = (q == 0) ? 1800000.0 : (q == 1 ? 4000000.0 : 10000000.0);
        const UINT32 bitRate = UINT32(qBound(minRate, double(m_width) * m_height * m_fps * bpp, maxRate));
        outType->SetUINT32(MF_MT_AVG_BITRATE, bitRate);
        outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        outType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        outType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        outType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, UINT32(m_width), UINT32(m_height));
        MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, UINT32(m_fps), 1);
        MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        if (FAILED(m_writer->AddStream(outType.Get(), &m_streamIndex))) {
            m_error = QStringLiteral("无法添加 H.264 视频轨");
            return false;
        }

        // 输入格式：RGB32（top-down stride）
        ComPtr<IMFMediaType> inType;
        if (FAILED(MFCreateMediaType(&inType)))
            return false;
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        inType->SetUINT32(MF_MT_DEFAULT_STRIDE, UINT32(m_width * 4));
        inType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        inType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_sRGB);
        inType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
        MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, UINT32(m_width), UINT32(m_height));
        MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, UINT32(m_fps), 1);
        MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        if (FAILED(m_writer->SetInputMediaType(m_streamIndex, inType.Get(), nullptr))
            || FAILED(m_writer->BeginWriting())) {
            m_error = QStringLiteral("无法启动 MP4 编码");
            return false;
        }

        m_error.clear();
        return true;
    }
    void cleanup()
    {
        m_writer.Reset();
        if (m_mfStarted) {
            MFShutdown();
            m_mfStarted = false;
        }
        if (m_comInit) {
            CoUninitialize();
            m_comInit = false;
        }
    }

    ComPtr<IMFSinkWriter> m_writer;
    DWORD m_streamIndex = 0;
    int m_width = 0;
    int m_height = 0;
    int m_fps = 30;
    qint64 m_lastPtsMs = -1;
    bool m_comInit = false;
    bool m_mfStarted = false;
    bool m_opened = false;
    QString m_error;
};

} // namespace

std::unique_ptr<IMp4Encoder> createMp4Encoder()
{
    return std::make_unique<WinMp4Encoder>();
}

bool mp4RecordingSupported()
{
    return true;
}
