#include "gifencoder.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace {

constexpr int kHistBits = 5;
constexpr int kHistShift = 8 - kHistBits;
constexpr int kHistSize = 1 << (kHistBits * 3); // 32768

inline int histIndex(int r, int g, int b)
{
    return ((r >> kHistShift) << 10) | ((g >> kHistShift) << 5) | (b >> kHistShift);
}

inline int rgbMaxDiff(QRgb a, QRgb b)
{
    const int dr = std::abs(int((a >> 16) & 0xff) - int((b >> 16) & 0xff));
    const int dg = std::abs(int((a >> 8) & 0xff) - int((b >> 8) & 0xff));
    const int db = std::abs(int(a & 0xff) - int(b & 0xff));
    return std::max({dr, dg, db});
}

struct HistBin {
    uint16_t idx;
    uint32_t count;
    uint8_t r, g, b;
};

struct HistAccum {
    uint32_t count = 0;
    uint64_t sumR = 0;
    uint64_t sumG = 0;
    uint64_t sumB = 0;
};

struct ColorBox {
    int begin = 0;
    int end = 0;
    uint64_t totalCount = 0;
    double sumR = 0.0;
    double sumG = 0.0;
    double sumB = 0.0;
    double sseR = 0.0;
    double sseG = 0.0;
    double sseB = 0.0;
    double totalSse = 0.0;

    void fit(const std::vector<HistBin>& bins)
    {
        totalCount = 0;
        sumR = sumG = sumB = 0.0;
        double sumR2 = 0.0, sumG2 = 0.0, sumB2 = 0.0;
        for (int i = begin; i < end; ++i) {
            const auto& c = bins[size_t(i)];
            const double w = double(c.count);
            const double r = double(c.r);
            const double g = double(c.g);
            const double b = double(c.b);
            totalCount += c.count;
            sumR += w * r;
            sumG += w * g;
            sumB += w * b;
            sumR2 += w * r * r;
            sumG2 += w * g * g;
            sumB2 += w * b * b;
        }
        if (totalCount > 0) {
            const double invW = 1.0 / double(totalCount);
            sseR = std::max(0.0, sumR2 - sumR * sumR * invW);
            sseG = std::max(0.0, sumG2 - sumG * sumG * invW);
            sseB = std::max(0.0, sumB2 - sumB * sumB * invW);
            totalSse = sseR + sseG + sseB;
        } else {
            sseR = sseG = sseB = totalSse = 0.0;
        }
    }

    int splitAxis() const
    {
        if (sseG >= sseR && sseG >= sseB)
            return 1;
        if (sseR >= sseB)
            return 0;
        return 2;
    }
};

// 构建自适应调色板（索引 palEntries-1 预留透明）和 15-bit RGB -> 调色板索引 LUT（未出现色标记为 0xFF）
// 使用最小方差切分（Minimum Variance Quantization）：优先拆分加权平方误差最大的色盒，并按最优类间方差点切分，
// 避免白底/黑底等大面积单色背景垄断切分导致灰阶文字与浅色边框被合并泛白（过曝）。
int buildPalette(const std::vector<HistAccum>& hist, int maxColors, std::array<uint8_t, 256 * 3>& palette,
                 std::vector<uint8_t>& lut)
{
    palette.fill(0);
    lut.assign(kHistSize, 0xFF);

    std::vector<HistBin> bins;
    bins.reserve(4096);
    for (int i = 0; i < kHistSize; ++i) {
        const auto& h = hist[size_t(i)];
        if (h.count == 0)
            continue;
        HistBin b;
        b.idx = uint16_t(i);
        b.count = h.count;
        b.r = uint8_t(h.sumR / h.count);
        b.g = uint8_t(h.sumG / h.count);
        b.b = uint8_t(h.sumB / h.count);
        bins.push_back(b);
    }

    if (bins.empty())
        return 0;

    std::vector<ColorBox> boxes;
    boxes.reserve(size_t(maxColors));
    ColorBox root;
    root.begin = 0;
    root.end = int(bins.size());
    root.fit(bins);
    boxes.push_back(root);

    while (int(boxes.size()) < maxColors) {
        int bestIdx = -1;
        double bestSse = 0.0;
        for (int i = 0; i < int(boxes.size()); ++i) {
            const auto& bx = boxes[size_t(i)];
            if (bx.end - bx.begin < 2)
                continue;
            if (bx.totalSse > bestSse) {
                bestSse = bx.totalSse;
                bestIdx = i;
            }
        }
        if (bestIdx < 0)
            break;

        ColorBox bx = boxes[size_t(bestIdx)];
        const int axis = bx.splitAxis();
        auto channelOf = [axis](const HistBin& b) -> uint8_t {
            if (axis == 0)
                return b.r;
            if (axis == 1)
                return b.g;
            return b.b;
        };
        std::sort(bins.begin() + bx.begin, bins.begin() + bx.end, [&](const HistBin& a, const HistBin& b) {
            return channelOf(a) < channelOf(b);
        });

        // 在排序后的 bin 序列中寻找最小化左右子盒总 SSE 的最优切分点（等价于最大化类间方差）
        double lw = 0.0, lsr = 0.0, lsg = 0.0, lsb = 0.0;
        const double totalW = double(bx.totalCount);
        double bestGain = -1.0;
        int mid = -1;
        for (int i = bx.begin; i < bx.end - 1; ++i) {
            const auto& c = bins[size_t(i)];
            const double w = double(c.count);
            lw += w;
            lsr += w * double(c.r);
            lsg += w * double(c.g);
            lsb += w * double(c.b);

            // 仅在通道值变化处切分，避免把相同通道值撕裂到两侧
            if (channelOf(c) == channelOf(bins[size_t(i + 1)]))
                continue;

            const double rw = totalW - lw;
            if (lw <= 0.0 || rw <= 0.0)
                continue;
            const double rsr = bx.sumR - lsr;
            const double rsg = bx.sumG - lsg;
            const double rsb = bx.sumB - lsb;
            const double gain = (lsr * lsr + lsg * lsg + lsb * lsb) / lw + (rsr * rsr + rsg * rsg + rsb * rsb) / rw;
            if (gain > bestGain) {
                bestGain = gain;
                mid = i + 1;
            }
        }
        if (mid < 0)
            mid = bx.begin + (bx.end - bx.begin) / 2;

        ColorBox left;
        left.begin = bx.begin;
        left.end = mid;
        left.fit(bins);

        ColorBox right;
        right.begin = mid;
        right.end = bx.end;
        right.fit(bins);

        boxes[size_t(bestIdx)] = left;
        boxes.push_back(right);
    }

    const int colorCount = int(boxes.size());
    for (int i = 0; i < colorCount; ++i) {
        const auto& bx = boxes[size_t(i)];
        if (bx.totalCount > 0) {
            const double invW = 1.0 / double(bx.totalCount);
            palette[size_t(i) * 3 + 0] = uint8_t(std::clamp(int(std::lround(bx.sumR * invW)), 0, 255));
            palette[size_t(i) * 3 + 1] = uint8_t(std::clamp(int(std::lround(bx.sumG * invW)), 0, 255));
            palette[size_t(i) * 3 + 2] = uint8_t(std::clamp(int(std::lround(bx.sumB * invW)), 0, 255));
        }
    }

    // 为所有出现过的直方图桶分配全局最近调色板色，消除轴对齐切分边界处的偏色/发白
    for (const auto& c : bins) {
        int bestIdx = 0;
        int bestDist = INT_MAX;
        const int r = int(c.r);
        const int g = int(c.g);
        const int b = int(c.b);
        for (int i = 0; i < colorCount; ++i) {
            const int dr = r - int(palette[size_t(i) * 3 + 0]);
            const int dg = g - int(palette[size_t(i) * 3 + 1]);
            const int db = b - int(palette[size_t(i) * 3 + 2]);
            const int d = dr * dr + dg * dg + db * db;
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
                if (d == 0)
                    break;
            }
        }
        lut[c.idx] = uint8_t(bestIdx);
    }
    return colorCount;
}

// O(1) 查表，未命中时在调色板有效色项中找最近色并缓存，避免新颜色误落到索引 0 导致泛白/偏色
uint8_t lookupOrNearest(std::vector<uint8_t>& lut, const std::array<uint8_t, 256 * 3>& pal, int colorCount, int hIdx,
                        QRgb px)
{
    uint8_t cached = lut[size_t(hIdx)];
    if (cached != 0xFF)
        return cached;
    if (colorCount <= 0)
        return 0;
    const int r = (px >> 16) & 0xff;
    const int g = (px >> 8) & 0xff;
    const int b = px & 0xff;
    int bestIdx = 0;
    int bestDist = INT_MAX;
    for (int i = 0; i < colorCount; ++i) {
        const int dr = r - int(pal[size_t(i) * 3 + 0]);
        const int dg = g - int(pal[size_t(i) * 3 + 1]);
        const int db = b - int(pal[size_t(i) * 3 + 2]);
        const int d = dr * dr + dg * dg + db * db;
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
            if (d == 0)
                break;
        }
    }
    lut[size_t(hIdx)] = uint8_t(bestIdx);
    return uint8_t(bestIdx);
}

void writeU16(QFile& f, uint16_t v)
{
    uint8_t buf[2] = {uint8_t(v & 0xff), uint8_t((v >> 8) & 0xff)};
    f.write(reinterpret_cast<const char*>(buf), 2);
}

} // namespace

GifEncoder::~GifEncoder()
{
    if (m_opened)
        close();
}

bool GifEncoder::open(const QString& filePath, int width, int height, int maxColors, int deltaTol, int minDelayMs)
{
    if (m_opened)
        close();
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) {
        m_error = QStringLiteral("无效的 GIF 尺寸");
        return false;
    }

    m_file.setFileName(filePath);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_error = m_file.errorString();
        return false;
    }

    m_width = width;
    m_height = height;
    m_maxColors = qBound(15, maxColors, 255);
    m_deltaTol = qBound(0, deltaTol, 24);
    m_minDelayMs = qBound(20, minDelayMs, 500);
    m_frameCount = 0;
    m_headerWritten = false;
    m_hasPending = false;
    m_hasSharedPalette = false;
    m_sharedColorCount = 0;
    m_lastWritten = QImage();
    m_error.clear();

    m_opened = true;
    return true;
}

void GifEncoder::writeHeader(const std::array<uint8_t, 256 * 3>* globalPalette, int palBits)
{
    if (m_headerWritten)
        return;
    m_headerWritten = true;

    // GIF89a 文件头 + 逻辑屏幕描述符（首帧调色板写入全局调色板，兼顾 Windows 照片/WIC 兼容性并减小体积）
    m_file.write("GIF89a", 6);
    writeU16(m_file, uint16_t(m_width));
    writeU16(m_file, uint16_t(m_height));
    if (globalPalette) {
        const uint8_t packed = uint8_t(0x80 | 0x70 | (palBits - 1)); // GCTF=1, ColorRes=7, Sort=0, Size=palBits-1
        const uint8_t screenTail[3] = {packed, 0, 0};
        m_file.write(reinterpret_cast<const char*>(screenTail), 3);
        const int palEntries = 1 << palBits;
        m_file.write(reinterpret_cast<const char*>(globalPalette->data()), qint64(palEntries * 3));
    } else {
        const uint8_t packed = 0x70;
        const uint8_t screenTail[3] = {packed, 0, 0};
        m_file.write(reinterpret_cast<const char*>(screenTail), 3);
    }

    // NETSCAPE2.0 扩展块：无限循环播放
    const uint8_t loopExt[19] = {
        0x21, 0xFF, 0x0B,
        'N',  'E',  'T',  'S', 'C', 'A', 'P', 'E', '2', '.', '0',
        0x03, 0x01, 0x00, 0x00, // loop count = 0 (infinite)
        0x00
    };
    m_file.write(reinterpret_cast<const char*>(loopExt), sizeof(loopExt));
}

bool GifEncoder::addFrame(const QImage& frameIn, int delayMs)
{
    if (!m_opened)
        return false;
    delayMs = qMax(20, delayMs);

    QImage img = frameIn.format() == QImage::Format_RGB32 ? frameIn : frameIn.convertToFormat(QImage::Format_RGB32);
    if (img.width() != m_width || img.height() != m_height)
        img = img.scaled(m_width, m_height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    img.setDevicePixelRatio(1.0);

    if (m_hasPending) {
        // 压缩档位抽帧：当前待写帧展示时长未达到最小帧间隔时，直接累加延时跳过中间帧
        if (m_pending.delayMs < m_minDelayMs && m_pending.delayMs + delayMs <= 60000) {
            m_pending.delayMs += delayMs;
            return true;
        }
        // 如果与待写帧几乎完全相同，直接累加延时，跳过冗余帧
        bool same = true;
        for (int y = 0; y < m_height && same; ++y) {
            const auto* a = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            const auto* b = reinterpret_cast<const QRgb*>(m_pending.image.constScanLine(y));
            for (int x = 0; x < m_width; ++x) {
                if (rgbMaxDiff(a[x], b[x]) > m_deltaTol) {
                    same = false;
                    break;
                }
            }
        }
        if (same && m_pending.delayMs + delayMs <= 60000) {
            m_pending.delayMs += delayMs;
            return true;
        }
        if (!flushPending())
            return false;
    }

    m_pending.image = std::move(img);
    m_pending.delayMs = delayMs;
    m_hasPending = true;
    return true;
}

bool GifEncoder::flushPending()
{
    if (!m_hasPending)
        return true;
    m_hasPending = false;
    if (!writeImageBlock(m_pending.image, m_lastWritten, m_pending.delayMs))
        return false;
    m_lastWritten = m_pending.image;
    ++m_frameCount;
    return true;
}

bool GifEncoder::writeImageBlock(const QImage& curr, const QImage& prev, int delayMs)
{
    const bool hasPrev = !prev.isNull();
    int x0 = 0, y0 = 0, x1 = m_width - 1, y1 = m_height - 1;

    if (hasPrev) {
        x0 = m_width;
        y0 = m_height;
        x1 = -1;
        y1 = -1;
        for (int y = 0; y < m_height; ++y) {
            const auto* lc = reinterpret_cast<const QRgb*>(curr.constScanLine(y));
            const auto* lp = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
            for (int x = 0; x < m_width; ++x) {
                if (rgbMaxDiff(lc[x], lp[x]) > m_deltaTol) {
                    x0 = std::min(x0, x);
                    y0 = std::min(y0, y);
                    x1 = std::max(x1, x);
                    y1 = std::max(y1, y);
                }
            }
        }
        if (x1 < x0 || y1 < y0) {
            // 极少数情况退化为 1x1 透明像素
            x0 = y0 = x1 = y1 = 0;
        }
    }

    const int rw = x1 - x0 + 1;
    const int rh = y1 - y0 + 1;

    // 按目标色数选择最小 2 的幂调色板（32 / 64 / 128 / 256），同时降低 LZW minCodeSize（5 / 6 / 7 / 8），大幅减小 GIF 体积
    int palBits = 8;
    if (m_maxColors <= 31)
        palBits = 5;
    else if (m_maxColors <= 63)
        palBits = 6;
    else if (m_maxColors <= 127)
        palBits = 7;
    const int palEntries = 1 << palBits;
    const uint8_t transparentIdx = uint8_t(palEntries - 1);
    const int usableColors = std::min(m_maxColors, palEntries - 1);

    // 使用 5-bit RGB 直方图保留文字抗锯齿清晰度
    auto quantHistIdx = [](QRgb px) -> int {
        return histIndex((px >> 16) & 0xff, (px >> 8) & 0xff, px & 0xff);
    };

    // 检查是否可直接复用全局共享调色板（避免颜色闪烁并减小每帧开销）
    bool reuseShared = false;
    if (m_hasSharedPalette && m_sharedPalBits == palBits && m_sharedColorCount > 0) {
        int changed = 0;
        int mismatch = 0;
        for (int y = y0; y <= y1; ++y) {
            const auto* lc = reinterpret_cast<const QRgb*>(curr.constScanLine(y));
            const auto* lp = hasPrev ? reinterpret_cast<const QRgb*>(prev.constScanLine(y)) : nullptr;
            for (int x = x0; x <= x1; ++x) {
                if (lp && rgbMaxDiff(lc[x], lp[x]) <= m_deltaTol)
                    continue;
                ++changed;
                const uint8_t idx =
                    lookupOrNearest(m_sharedLut, m_sharedPalette, m_sharedColorCount, quantHistIdx(lc[x]), lc[x]);
                const QRgb palRgb = qRgb(m_sharedPalette[size_t(idx) * 3],
                                         m_sharedPalette[size_t(idx) * 3 + 1],
                                         m_sharedPalette[size_t(idx) * 3 + 2]);
                if (rgbMaxDiff(lc[x], palRgb) > 24)
                    ++mismatch;
            }
        }
        reuseShared = (changed == 0) || (mismatch * 100 <= changed * 8);
    }

    std::array<uint8_t, 256 * 3> localPalette;
    std::vector<uint8_t> localLut;
    const auto* activePalette = &localPalette;
    auto* activeLut = &localLut;
    int activeColorCount = 0;
    bool useGlobalTable = false;

    if (reuseShared) {
        activePalette = &m_sharedPalette;
        activeLut = &m_sharedLut;
        activeColorCount = m_sharedColorCount;
        useGlobalTable = true;
    } else {
        std::vector<HistAccum> hist(kHistSize);
        for (int y = y0; y <= y1; ++y) {
            const auto* lc = reinterpret_cast<const QRgb*>(curr.constScanLine(y));
            const auto* lp = hasPrev ? reinterpret_cast<const QRgb*>(prev.constScanLine(y)) : nullptr;
            for (int x = x0; x <= x1; ++x) {
                if (lp && rgbMaxDiff(lc[x], lp[x]) <= m_deltaTol)
                    continue;
                auto& acc = hist[size_t(quantHistIdx(lc[x]))];
                ++acc.count;
                acc.sumR += (lc[x] >> 16) & 0xff;
                acc.sumG += (lc[x] >> 8) & 0xff;
                acc.sumB += lc[x] & 0xff;
            }
        }
        activeColorCount = buildPalette(hist, usableColors, localPalette, localLut);
        if (!m_hasSharedPalette) {
            m_sharedPalette = localPalette;
            m_sharedLut = localLut;
            m_sharedPalBits = palBits;
            m_sharedColorCount = activeColorCount;
            m_hasSharedPalette = true;
            writeHeader(&m_sharedPalette, palBits);
            activePalette = &m_sharedPalette;
            activeLut = &m_sharedLut;
            useGlobalTable = true;
        }
    }

    if (!m_headerWritten)
        writeHeader(nullptr, palBits);

    std::vector<uint8_t> indices(size_t(rw) * size_t(rh));
    for (int y = 0; y < rh; ++y) {
        const auto* lc = reinterpret_cast<const QRgb*>(curr.constScanLine(y0 + y));
        const auto* lp = hasPrev ? reinterpret_cast<const QRgb*>(prev.constScanLine(y0 + y)) : nullptr;
        uint8_t* dst = indices.data() + size_t(y) * size_t(rw);
        for (int x = 0; x < rw; ++x) {
            const QRgb px = lc[x0 + x];
            if (lp && rgbMaxDiff(px, lp[x0 + x]) <= m_deltaTol) {
                dst[x] = transparentIdx;
            } else {
                dst[x] = lookupOrNearest(*activeLut, *activePalette, activeColorCount, quantHistIdx(px), px);
            }
        }
    }

    // Graphic Control Extension
    const uint16_t delayCs = uint16_t(qBound(2, (delayMs + 5) / 10, 65535));
    const uint8_t gceFlags = hasPrev ? 0x05 : 0x04; // disposal=1 (do not dispose), transparent flag if hasPrev
    const uint8_t gce[8] = {
        0x21, 0xF9, 0x04,
        gceFlags,
        uint8_t(delayCs & 0xff), uint8_t((delayCs >> 8) & 0xff),
        transparentIdx,
        0x00
    };
    m_file.write(reinterpret_cast<const char*>(gce), sizeof(gce));

    // Image Descriptor：复用全局调色板时 LCTF=0，仅新色较多时写入局部调色板
    const uint8_t imgSep = 0x2C;
    m_file.write(reinterpret_cast<const char*>(&imgSep), 1);
    writeU16(m_file, uint16_t(x0));
    writeU16(m_file, uint16_t(y0));
    writeU16(m_file, uint16_t(rw));
    writeU16(m_file, uint16_t(rh));
    const uint8_t imgPacked = useGlobalTable ? uint8_t(0x00) : uint8_t(0x80 | (palBits - 1));
    m_file.write(reinterpret_cast<const char*>(&imgPacked), 1);
    if (!useGlobalTable)
        m_file.write(reinterpret_cast<const char*>(activePalette->data()), qint64(palEntries * 3));

    writeLzw(indices, palBits);
    return m_file.error() == QFile::NoError;
}

void GifEncoder::writeLzw(const std::vector<uint8_t>& indices, int minCodeSize)
{
    const int clearCode = 1 << minCodeSize;
    const int eoiCode = clearCode + 1;
    constexpr int kMaxCode = 4096;
    constexpr int kHashSize = 8192; // 2 的幂，开放寻址哈希表

    const uint8_t minCodeByte = uint8_t(minCodeSize);
    m_file.write(reinterpret_cast<const char*>(&minCodeByte), 1);

    uint8_t subBlock[256];
    int subLen = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    auto flushSubBlock = [&] {
        if (subLen > 0) {
            const uint8_t lenByte = uint8_t(subLen);
            m_file.write(reinterpret_cast<const char*>(&lenByte), 1);
            m_file.write(reinterpret_cast<const char*>(subBlock), subLen);
            subLen = 0;
        }
    };

    auto emitCode = [&](int code, int codeSize) {
        bitBuf |= uint32_t(code) << bitCount;
        bitCount += codeSize;
        while (bitCount >= 8) {
            subBlock[subLen++] = uint8_t(bitBuf & 0xff);
            bitBuf >>= 8;
            bitCount -= 8;
            if (subLen == 255)
                flushSubBlock();
        }
    };

    std::vector<int32_t> hashKey(kHashSize, -1);
    std::vector<int16_t> hashVal(kHashSize, -1);

    auto resetTable = [&] {
        std::fill(hashKey.begin(), hashKey.end(), -1);
    };

    int codeSize = minCodeSize + 1;
    int nextCode = eoiCode + 1;
    resetTable();
    emitCode(clearCode, codeSize);

    if (!indices.empty()) {
        int prefix = indices[0];
        for (size_t i = 1; i < indices.size(); ++i) {
            const int k = indices[i];
            const int32_t key = (prefix << 8) | k;
            int slot = ((prefix << 5) ^ k) & (kHashSize - 1);
            bool found = false;
            while (hashKey[size_t(slot)] != -1) {
                if (hashKey[size_t(slot)] == key) {
                    prefix = hashVal[size_t(slot)];
                    found = true;
                    break;
                }
                slot = (slot + 1) & (kHashSize - 1);
            }
            if (!found) {
                emitCode(prefix, codeSize);
                if (nextCode < kMaxCode) {
                    hashKey[size_t(slot)] = key;
                    hashVal[size_t(slot)] = int16_t(nextCode++);
                    if (nextCode > (1 << codeSize) && codeSize < 12)
                        ++codeSize;
                } else {
                    emitCode(clearCode, codeSize);
                    resetTable();
                    codeSize = minCodeSize + 1;
                    nextCode = eoiCode + 1;
                }
                prefix = k;
            }
        }
        emitCode(prefix, codeSize);
    }

    emitCode(eoiCode, codeSize);
    if (bitCount > 0) {
        subBlock[subLen++] = uint8_t(bitBuf & 0xff);
        bitBuf = 0;
        bitCount = 0;
    }
    flushSubBlock();

    const uint8_t zero = 0;
    m_file.write(reinterpret_cast<const char*>(&zero), 1);
}

bool GifEncoder::close()
{
    if (!m_opened)
        return true;
    const bool ok = flushPending();
    if (!m_headerWritten)
        writeHeader(nullptr, 8);
    const uint8_t trailer = 0x3B;
    m_file.write(reinterpret_cast<const char*>(&trailer), 1);
    m_file.flush();
    m_file.close();
    m_opened = false;
    return ok && m_file.error() == QFile::NoError;
}
