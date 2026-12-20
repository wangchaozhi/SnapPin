#include "record/gifencoder.h"
#include "record/mp4encoder.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QTemporaryDir>
#include <cstdio>

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++failures;
}

QImage makeTestFrame(int w, int h, int idx)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(245, 247, 250));
    QPainter p(&img);
    p.fillRect(0, 0, w, 32, QColor(36, 41, 47));
    p.fillRect(20 + idx * 14, 52, 80, 60, QColor::fromHsv((idx * 40) % 360, 180, 220));
    p.fillRect(20, 130, w - 40, 24, QColor(51, 112, 255));
    return img;
}

void testGifEncoder(const QString& dir)
{
    std::printf("-- GIF89a encoder\n");
    const QString path = QDir(dir).filePath(QStringLiteral("test.gif"));
    GifEncoder enc;
    check(enc.open(path, 320, 200), "gif open");

    // 写入 6 帧，其中第 2、3 帧相同（验证静止帧自动合并延时）
    const QImage f0 = makeTestFrame(320, 200, 0);
    const QImage f1 = makeTestFrame(320, 200, 1);
    const QImage f2 = makeTestFrame(320, 200, 2);
    const QImage f3 = makeTestFrame(320, 200, 3);
    const QImage f4 = makeTestFrame(320, 200, 4);

    check(enc.addFrame(f0, 66), "gif frame 0");
    check(enc.addFrame(f1, 66), "gif frame 1");
    check(enc.addFrame(f1, 66), "gif frame 1 duplicate (merged)");
    check(enc.addFrame(f2, 66), "gif frame 2");
    check(enc.addFrame(f3, 66), "gif frame 3");
    check(enc.addFrame(f4, 66), "gif frame 4");
    check(enc.close(), "gif close");
    check(enc.frameCount() == 5, "gif duplicate frame merged (5 frames written)");

    QFileInfo fi(path);
    check(fi.exists() && fi.size() > 200, "gif file non-empty");

    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "gif readable");
    const QByteArray head = f.read(6);
    check(head == "GIF89a", "gif header is GIF89a");

    QImageReader reader(path);
    check(reader.canRead(), "QImageReader can read generated gif");
    check(reader.size() == QSize(320, 200), "gif decoded dimensions match");
    check(reader.imageCount() == 5, "gif decoded frame count matches");
    const QImage decoded0 = reader.read();
    check(!decoded0.isNull() && decoded0.size() == QSize(320, 200), "gif first frame decodes cleanly");
    // 验证深色顶栏与背景颜色准确还原（无泛白/偏色）
    const QColor topPx = decoded0.pixelColor(10, 10);
    const QColor bgPx = decoded0.pixelColor(300, 180);
    check(std::abs(topPx.red() - 36) <= 4 && std::abs(topPx.green() - 41) <= 4 && std::abs(topPx.blue() - 47) <= 4,
          "gif dark header color accurate");
    check(std::abs(bgPx.red() - 245) <= 4 && std::abs(bgPx.green() - 247) <= 4 && std::abs(bgPx.blue() - 250) <= 4,
          "gif light background color accurate");

    // 验证三档压缩体积严格递减：小体积(63色 6-bit LZW + 抽帧) < 标准(127色 7-bit LZW) < 高清(255色 8-bit LZW)
    const QString stdPath = QDir(dir).filePath(QStringLiteral("test_std.gif"));
    GifEncoder stdEnc;
    check(stdEnc.open(stdPath, 320, 200, 127, 4, 75), "gif standard open (7-bit LZW)");
    for (int i = 0; i < 6; ++i)
        check(stdEnc.addFrame(makeTestFrame(320, 200, i), 66), "gif standard frame");
    check(stdEnc.close(), "gif standard close");

    const QString compactPath = QDir(dir).filePath(QStringLiteral("test_compact.gif"));
    GifEncoder compactEnc;
    check(compactEnc.open(compactPath, 320, 200, 63, 7, 125), "gif compact open (6-bit LZW)");
    for (int i = 0; i < 6; ++i)
        check(compactEnc.addFrame(makeTestFrame(320, 200, i), 66), "gif compact frame");
    check(compactEnc.close(), "gif compact close");

    const qint64 highSz = fi.size();
    const qint64 stdSz = QFileInfo(stdPath).size();
    const qint64 compactSz = QFileInfo(compactPath).size();
    std::printf("   GIF sizes -> high: %lld B, standard: %lld B, compact: %lld B\n", highSz, stdSz, compactSz);
    check(stdSz < highSz, "gif standard smaller than high");
    check(compactSz < stdSz, "gif compact smaller than standard");
    check(QImageReader(compactPath).canRead(), "gif compact readable");

    // 回归测试：大面积纯白背景(>80%) + 彩色控件 + 多级灰阶文字/边框，验证中/浅灰不会被纯白吞并导致画面过曝发白
    QImage lightUi(480, 320, QImage::Format_RGB32);
    lightUi.fill(Qt::white);
    {
        QPainter p(&lightUi);
        p.fillRect(0, 0, 480, 24, QColor(15, 28, 46));
        for (int i = 0; i < 60; ++i) {
            p.fillRect(i * 6, 30, 5, 10, QColor::fromHsv((i * 6) % 360, 200, 210));
        }
        // 在纯白底上绘制从深灰到浅灰的 16 级灰阶色块（模拟网页灰字、副标题、边框与分割线）
        for (int i = 0; i < 16; ++i) {
            const int g = 40 + i * 12; // 40, 52, ..., 220
            p.fillRect(20 + i * 26, 80, 20, 20, QColor(g, g, g));
        }
    }
    const QString lightPath = QDir(dir).filePath(QStringLiteral("test_light_ui.gif"));
    GifEncoder lightEnc;
    check(lightEnc.open(lightPath, 480, 320, 63, 4, 20), "gif light-ui open (63 colors)");
    check(lightEnc.addFrame(lightUi, 66), "gif light-ui frame");
    check(lightEnc.close(), "gif light-ui close");

    const QImage decodedLight = QImageReader(lightPath).read();
    check(!decodedLight.isNull(), "gif light-ui readable");
    int maxGrayErr = 0;
    for (int i = 0; i < 16; ++i) {
        const int expected = 40 + i * 12;
        const QColor actual = decodedLight.pixelColor(20 + i * 26 + 10, 90);
        const int err = std::max({std::abs(actual.red() - expected), std::abs(actual.green() - expected),
                                  std::abs(actual.blue() - expected)});
        maxGrayErr = std::max(maxGrayErr, err);
    }
    const QColor whiteBg = decodedLight.pixelColor(460, 300);
    std::printf("   light-ui 63-color max grayscale error: %d, white bg=(%d,%d,%d)\n", maxGrayErr, whiteBg.red(),
                whiteBg.green(), whiteBg.blue());
    check(maxGrayErr <= 20, "gif light-ui grayscales preserved without overexposure");
    check(whiteBg.red() >= 252 && whiteBg.green() >= 252 && whiteBg.blue() >= 252,
          "gif light-ui white background stays pure white");
}

void testMp4Encoder(const QString& dir)
{
    std::printf("-- MP4 H.264 encoder\n");
    if (!mp4RecordingSupported()) {
        std::printf("SKIP mp4 encoder not supported on this platform\n");
        return;
    }

    const QString path = QDir(dir).filePath(QStringLiteral("test.mp4"));
    auto enc = createMp4Encoder();
    // 故意传入奇数尺寸（321x201），验证自动对齐到偶数（320x200）
    check(enc && enc->open(path, 321, 201, 30), "mp4 open (odd dimensions auto-aligned)");
    for (int i = 0; i < 15; ++i)
        check(enc->addFrame(makeTestFrame(321, 201, i), qint64(i) * 33), "mp4 add frame");
    check(enc->close(), "mp4 close");

    QFileInfo fi(path);
    check(fi.exists() && fi.size() > 1000, "mp4 file non-empty");

    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "mp4 readable");
    const QByteArray bytes = f.read(32);
    check(bytes.contains("ftyp"), "mp4 container contains ftyp box");
}

} // namespace

int main()
{
    QTemporaryDir tmp;
    check(tmp.isValid(), "temp dir valid");
    testGifEncoder(tmp.path());
    testMp4Encoder(tmp.path());
    return failures == 0 ? 0 : 1;
}
