#include "translate/overlayrender.h"
#include "translate/translatetext.h"

#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <cmath>
#include <cstdio>

static int failures = 0;

static void check(const char* name, bool ok, const QString& detail = QString())
{
    if (ok) {
        std::printf("ok   %s%s%s\n", name, detail.isEmpty() ? "" : ": ", qPrintable(detail));
    } else {
        std::printf("FAIL %s%s%s\n", name, detail.isEmpty() ? "" : ": ", qPrintable(detail));
        ++failures;
    }
}

static QString pickFamily(std::initializer_list<const char*> names)
{
    const QStringList all = QFontDatabase::families();
    for (const char* name : names) {
        const QString s = QString::fromLatin1(name);
        if (all.contains(s, Qt::CaseInsensitive))
            return s;
    }
    return QString();
}

static TextBlock makeSingleBlock(const QRectF& box, const QString& text)
{
    TextBlock b;
    b.box = box;
    b.lines = {box};
    b.lineTexts = {text};
    b.lineHeight = box.height();
    b.text = text;
    return b;
}

static QImage drawSampleLine(const QFont& font, const QString& text, const QColor& bg, const QColor& fg,
                             int padTop, int padBottom, QRectF* outBox, qreal* outBaseline = nullptr)
{
    const QFontMetricsF fm(font);
    const int textW = qMax(20, int(std::ceil(fm.horizontalAdvance(text))));
    const int textH = qMax(12, int(std::ceil(fm.height())));
    const int w = textW + 80;
    const int h = textH + padTop + padBottom + 40;
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(bg);
    const int baseY = 20 + padTop + int(std::ceil(fm.ascent()));
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(font);
        p.setPen(fg);
        p.drawText(40, baseY, text);
    }
    if (outBox)
        *outBox = QRectF(34, 20, textW + 12, textH + padTop + padBottom);
    if (outBaseline)
        *outBaseline = baseY;
    return img;
}

static int measureInkHeight(const QImage& img, const QRect& box, const QColor& bg)
{
    const QRect r = box.intersected(img.rect());
    int top = r.bottom() + 1;
    int bot = r.top() - 1;
    const QRgb bgRgb = bg.rgb();
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        int strong = 0;
        for (int x = r.left(); x <= r.right(); ++x) {
            const int d = qAbs(qRed(row[x]) - qRed(bgRgb)) + qAbs(qGreen(row[x]) - qGreen(bgRgb))
                          + qAbs(qBlue(row[x]) - qBlue(bgRgb));
            if (d > 80)
                ++strong;
        }
        if (strong >= 1) {
            top = qMin(top, y);
            bot = qMax(bot, y);
        }
    }
    return bot >= top ? (bot - top + 1) : 0;
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);

    if (QFontDatabase::families().isEmpty()) {
        std::printf("skip overlayrender checks: no fonts available\n");
        const QImage blank(200, 60, QImage::Format_ARGB32);
        const QImage out = renderTranslatedImage(blank, {}, {});
        check("blank passthrough", out.size() == blank.size());
        return failures ? 1 : 0;
    }

    // 1. 即使 OCR 框高度严重膨胀（如小字被外扩成 1.8x）或紧贴（大标题 1.1x），仍按真实笔画高度还原字号
    {
        QFont bigFont = QGuiApplication::font();
        bigFont.setPixelSize(52);
        bigFont.setWeight(QFont::Bold);
        QRectF bigBox;
        qreal bigBase = 0;
        const QString bigText = QStringLiteral("Release Notes v2.0");
        const QImage bigImg = drawSampleLine(bigFont, bigText, Qt::white, QColor(20, 20, 20), 2, 2, &bigBox, &bigBase);
        const QList<DetectedTextStyle> bigStyles = detectBlockStyles(bigImg, {makeSingleBlock(bigBox, bigText)});
        check("big bold size",
              bigStyles.size() == 1 && bigStyles[0].pixelSize >= 46.0 && bigStyles[0].pixelSize <= 58.0,
              QStringLiteral("got=%1 want~52").arg(bigStyles.value(0).pixelSize));
        check("big bold weight",
              bigStyles.size() == 1 && bigStyles[0].weight >= QFont::DemiBold,
              QStringLiteral("got=%1").arg(int(bigStyles.value(0).weight)));
        check("big bold baseline",
              bigStyles.size() == 1 && bigStyles[0].hasBaseline && qAbs(bigStyles[0].baselineY - bigBase) <= 3.0,
              QStringLiteral("got=%1 want=%2").arg(bigStyles.value(0).baselineY).arg(bigBase));
        check("big bold upright", bigStyles.size() == 1 && !bigStyles[0].italic);
    }

    {
        QFont bodyFont = QGuiApplication::font();
        bodyFont.setPixelSize(26);
        bodyFont.setWeight(QFont::Normal);
        QRectF inflatedBox;
        const QString bodyText = QStringLiteral("This update improves rendering accuracy across screens.");
        // 模拟 PP-OCRv5 unclip：上下各多出 12px 空白
        const QImage bodyImg = drawSampleLine(bodyFont, bodyText, Qt::white, QColor(35, 35, 35), 12, 12, &inflatedBox);
        const QList<DetectedTextStyle> st = detectBlockStyles(bodyImg, {makeSingleBlock(inflatedBox, bodyText)});
        check("inflated box size",
              st.size() == 1 && st[0].pixelSize >= 23.0 && st[0].pixelSize <= 29.0,
              QStringLiteral("got=%1 want~26 boxH=%2").arg(st.value(0).pixelSize).arg(inflatedBox.height()));
        check("body normal weight",
              st.size() == 1 && st[0].weight == QFont::Normal,
              QStringLiteral("got=%1").arg(int(st.value(0).weight)));
        check("body sans category", st.size() == 1 && st[0].category == FontCategory::Sans);
    }

    // 2. 纯小写无升降部文字（如 "save menu more"）也能按 x-height 准确推算字号
    {
        QFont lowerFont = QGuiApplication::font();
        lowerFont.setPixelSize(28);
        QRectF box;
        const QString text = QStringLiteral("save menu more");
        const QImage img = drawSampleLine(lowerFont, text, Qt::white, QColor(30, 30, 30), 8, 8, &box);
        const QList<DetectedTextStyle> st = detectBlockStyles(img, {makeSingleBlock(box, text)});
        check("lowercase x-height size",
              st.size() == 1 && st[0].pixelSize >= 24.0 && st[0].pixelSize <= 32.0,
              QStringLiteral("got=%1 want~28").arg(st.value(0).pixelSize));
    }

    // 3. 斜体识别
    {
        QFont italicFont = QGuiApplication::font();
        italicFont.setPixelSize(32);
        italicFont.setItalic(true);
        QRectF box;
        const QString text = QStringLiteral("Note: changes take effect after restart.");
        const QImage img = drawSampleLine(italicFont, text, Qt::white, QColor(50, 50, 50), 6, 6, &box);
        const QList<DetectedTextStyle> st = detectBlockStyles(img, {makeSingleBlock(box, text)});
        check("italic detection", st.size() == 1 && st[0].italic);
    }

    // 4. 等宽字体识别（暗色背景语法代码；offscreen 平台下 FixedFont 可能不是真实等宽字体，回退到系统等宽族）
    {
        QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (!QFontInfo(monoFont).fixedPitch()) {
            const QString monoFam = pickFamily({"Menlo", "SF Mono", "Consolas", "Cascadia Mono", "DejaVu Sans Mono",
                                                "Liberation Mono", "Courier New", "Monaco"});
            if (!monoFam.isEmpty())
                monoFont = QFont(monoFam);
        }
        if (QFontInfo(monoFont).fixedPitch()) {
            monoFont.setPixelSize(26);
            QRectF box;
            const QString text = QStringLiteral("const result = translate(input);");
            const QImage img = drawSampleLine(monoFont, text, QColor(30, 32, 40), QColor(220, 230, 240), 6, 6, &box);
            const QList<DetectedTextStyle> st = detectBlockStyles(img, {makeSingleBlock(box, text)});
            check("monospace detection",
                  st.size() == 1 && st[0].category == FontCategory::Mono,
                  QStringLiteral("family=%1 cat=%2 px=%3")
                      .arg(QFontInfo(monoFont).family())
                      .arg(int(st.value(0).category))
                      .arg(st.value(0).pixelSize));
        }
    }

    // 5. 衬线字体识别（仅在系统装有常见衬线字体时运行）
    const QString serifFamily = pickFamily({"Georgia", "Times New Roman", "Noto Serif", "Liberation Serif", "DejaVu Serif"});
    if (!serifFamily.isEmpty()) {
        QFont serifFont(serifFamily);
        serifFont.setPixelSize(34);
        QRectF box;
        const QString text = QStringLiteral("The quick brown fox jumps over the lazy dog.");
        const QImage img = drawSampleLine(serifFont, text, Qt::white, QColor(25, 25, 25), 6, 6, &box);
        const QList<DetectedTextStyle> st = detectBlockStyles(img, {makeSingleBlock(box, text)});
        check("latin serif detection",
              st.size() == 1 && st[0].category == FontCategory::Serif,
              QStringLiteral("family=%1 cat=%2").arg(serifFamily).arg(int(st.value(0).category)));
    }

    const QString cjkSerifFamily = pickFamily({"Songti SC", "STSong", "SimSun", "Noto Serif CJK SC", "Source Han Serif SC"});
    if (!cjkSerifFamily.isEmpty()) {
        QFont cjkSerif(cjkSerifFamily);
        cjkSerif.setPixelSize(30);
        QRectF box;
        const QString text = QStringLiteral("截图后能识别选区里的文字");
        if (QFontMetricsF(cjkSerif).inFontUcs4(text.at(0).unicode())) {
            const QImage img = drawSampleLine(cjkSerif, text, Qt::white, QColor(25, 25, 25), 6, 6, &box);
            const QList<DetectedTextStyle> st = detectBlockStyles(img, {makeSingleBlock(box, text)});
            check("cjk serif detection",
                  st.size() == 1 && st[0].category == FontCategory::Serif,
                  QStringLiteral("family=%1 cat=%2").arg(cjkSerifFamily).arg(int(st.value(0).category)));
        }
    }

    // 6. 同一页面里字号相同但 OCR 框高度略有不同的兄弟行，统一样式后字号完全一致
    {
        QImage page(800, 260, QImage::Format_ARGB32);
        page.fill(Qt::white);
        QFont f = QGuiApplication::font();
        f.setPixelSize(26);
        const QString l1 = QStringLiteral("First menu item in settings");
        const QString l2 = QStringLiteral("Second option with preferences");
        const QString l3 = QStringLiteral("Third line keeps same font");
        {
            QPainter p(&page);
            p.setRenderHint(QPainter::Antialiasing);
            p.setRenderHint(QPainter::TextAntialiasing);
            p.setFont(f);
            p.setPen(QColor(30, 30, 30));
            p.drawText(30, 60, l1);
            p.drawText(30, 120, l2);
            p.drawText(30, 180, l3);
        }
        // 故意给三个框不同程度的膨胀高度
        const QList<TextBlock> blocks = {
            makeSingleBlock(QRectF(24, 30, 420, 40), l1),
            makeSingleBlock(QRectF(24, 86, 460, 50), l2),
            makeSingleBlock(QRectF(24, 150, 420, 44), l3),
        };
        const QList<DetectedTextStyle> styles = detectBlockStyles(page, blocks);
        check("sibling size harmony",
              styles.size() == 3 && qFuzzyCompare(styles[0].pixelSize, styles[1].pixelSize)
                  && qFuzzyCompare(styles[1].pixelSize, styles[2].pixelSize),
              QStringLiteral("sizes=%1,%2,%3")
                  .arg(styles.value(0).pixelSize)
                  .arg(styles.value(1).pixelSize)
                  .arg(styles.value(2).pixelSize));
    }

    // 7. renderTranslatedImage：保留 DPR、未翻译段保持原样、译文字迹高度与原图匹配
    {
        QImage shot(800, 240, QImage::Format_ARGB32);
        shot.fill(Qt::white);
        QFont f = QGuiApplication::font();
        f.setPixelSize(30);
        const QString src1 = QStringLiteral("Open Settings Dialog");
        const QString src2 = QStringLiteral("https://example.com");
        {
            QPainter p(&shot);
            p.setRenderHint(QPainter::Antialiasing);
            p.setRenderHint(QPainter::TextAntialiasing);
            p.setFont(f);
            p.setPen(QColor(25, 25, 25));
            p.drawText(40, 80, src1);
            p.drawText(40, 160, src2);
        }
        shot.setDevicePixelRatio(2.0);
        const QRectF b1(32, 42, 340, 54); // 故意高度膨胀
        const QRectF b2(32, 122, 340, 54);
        const QList<TextBlock> blocks = {makeSingleBlock(b1, src1), makeSingleBlock(b2, src2)};
        // 译文与原文字形的升降部相同（同样含大写与 p/g 降部），才能直接比较墨水高度
        const QStringList tr = {QStringLiteral("Dialog Settings Open"), src2};
        const QImage rendered = renderTranslatedImage(shot, blocks, tr);
        check("dpr preserved", qFuzzyCompare(rendered.devicePixelRatio(), 2.0));
        const int origH = measureInkHeight(shot, b1.toAlignedRect(), Qt::white);
        const int outH = measureInkHeight(rendered, b1.toAlignedRect(), Qt::white);
        check("rendered ink height matches original",
              origH > 10 && qAbs(outH - origH) <= 3,
              QStringLiteral("origH=%1 outH=%2").arg(origH).arg(outH));
        // 未翻译的第 2 段像素完全保持不变
        bool unchanged = true;
        const QRect r2 = b2.toAlignedRect();
        for (int y = r2.top(); y <= r2.bottom() && unchanged; ++y)
            for (int x = r2.left(); x <= r2.right(); ++x)
                if (rendered.pixel(x, y) != shot.pixel(x, y))
                    unchanged = false;
        check("untranslated block untouched", unchanged);
    }

    return failures ? 1 : 0;
}
