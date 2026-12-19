#pragma once

#include <QFile>
#include <QImage>
#include <QString>
#include <array>
#include <cstdint>
#include <vector>

// 零依赖 GIF89a 编码器：
// - 15-bit RGB 直方图 + 中位切分（Median Cut）自适应 255 色局部调色板 + O(1) LUT 映射
// - 帧间脏矩形裁剪 + 透明色差量编码 + 静止帧自动合并延时，大幅减小录屏 GIF 体积
// - 标准可变位宽 LZW 压缩 + NETSCAPE2.0 无限循环扩展
class GifEncoder {
public:
    GifEncoder() = default;
    ~GifEncoder();

    // maxColors: 调色板颜色数 (15..255，越小体积越小); deltaTol: 帧间像素差容忍阈值; minDelayMs: 最小帧间隔(抽帧降体积)
    bool open(const QString& filePath, int width, int height, int maxColors = 255, int deltaTol = 3,
              int minDelayMs = 20);
    // 追加一帧（会自动转换/对齐尺寸）；delayMs 为该帧显示时长（毫秒，至少 20ms）
    bool addFrame(const QImage& frame, int delayMs);
    bool close();

    QString lastError() const { return m_error; }
    int frameCount() const { return m_frameCount; }

private:
    struct PendingFrame {
        QImage image; // RGB32, m_width x m_height
        int delayMs = 66;
    };

    bool flushPending();
    void writeHeader(const std::array<uint8_t, 256 * 3>* globalPalette, int palBits);
    bool writeImageBlock(const QImage& curr, const QImage& prev, int delayMs);
    void writeLzw(const std::vector<uint8_t>& indices, int minCodeSize);

    QFile m_file;
    int m_width = 0;
    int m_height = 0;
    int m_maxColors = 255;
    int m_deltaTol = 3;
    int m_minDelayMs = 20;
    bool m_opened = false;
    bool m_headerWritten = false;
    int m_frameCount = 0;
    QString m_error;

    // 延迟一帧写出，便于把连续静止帧合并到上一帧的 delayMs 里
    bool m_hasPending = false;
    PendingFrame m_pending;
    QImage m_lastWritten; // 上一次实际写入 GIF 的画面，用于计算脏矩形与透明差量

    // 复用首帧调色板（避免每帧重复写调色板头并稳定颜色索引）；仅当新帧出现大量新色时才写局部调色板
    bool m_hasSharedPalette = false;
    int m_sharedPalBits = 8;
    int m_sharedColorCount = 0;
    std::array<uint8_t, 256 * 3> m_sharedPalette{};
    std::vector<uint8_t> m_sharedLut;
};
