#include "overlayrender.h"

#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMap>
#include <QPainter>
#include <QTextLayout>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace {

int colorDistance(QRgb a, QRgb b)
{
    return qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b)) + qAbs(qBlue(a) - qBlue(b));
}

QRgb medianColor(QList<QRgb> pixels)
{
    if (pixels.isEmpty())
        return qRgb(255, 255, 255);
    auto channel = [&pixels](int (*get)(QRgb)) {
        QList<int> v;
        v.reserve(pixels.size());
        for (QRgb p : pixels)
            v << get(p);
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    return qRgb(channel(qRed), channel(qGreen), channel(qBlue));
}

inline QRgb pixelAt(const QImage& img, int x, int y)
{
    return reinterpret_cast<const QRgb*>(img.constScanLine(y))[x];
}

// 背景色：优先取文字框内部（上下略微内缩避开紧邻行，文字墨水仅占少数像素）各通道中位数，
// 避免紧贴的红/绿 diff 行或按钮被框外 2px 的相邻区域底色污染
QRgb backgroundColor(const QImage& img, const QRect& box)
{
    QRect inner = box.intersected(img.rect());
    if (inner.isEmpty())
        return qRgb(255, 255, 255);
    if (inner.height() >= 8)
        inner.adjust(0, 2, 0, -2);
    const int stepX = qMax(1, inner.width() / 32);
    const int stepY = qMax(1, inner.height() / 8);
    QList<QRgb> pixels;
    pixels.reserve(32 * 8 + 8);
    for (int y = inner.top(); y <= inner.bottom(); y += stepY) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = inner.left(); x <= inner.right(); x += stepX)
            pixels << row[x];
    }
    // 同步采样中线左右两侧紧邻像素，增强窄单字框的稳健性
    const int midY = inner.center().y();
    const auto* midRow = reinterpret_cast<const QRgb*>(img.constScanLine(midY));
    if (inner.left() > 0)
        pixels << midRow[inner.left() - 1];
    if (inner.right() + 1 < img.width())
        pixels << midRow[inner.right() + 1];
    return medianColor(pixels);
}

// 文字颜色：框内和背景差别明显的像素里，取差别最大的那一批的中位数；对比不够时用黑或白
QRgb textColor(const QImage& img, const QList<QRectF>& lines, QRgb bg)
{
    QList<QPair<int, QRgb>> far;
    for (const QRectF& lf : lines) {
        const QRect r = lf.toAlignedRect().intersected(img.rect());
        const int step = qMax(1, qMin(r.width(), r.height()) / 16);
        for (int y = r.top(); y <= r.bottom(); y += step) {
            const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = r.left(); x <= r.right(); x += step) {
                const QRgb p = row[x];
                const int d = colorDistance(p, bg);
                if (d > 120)
                    far.append({d, p});
            }
        }
    }
    const int bgLuma = qGray(bg);
    const QRgb fallback = bgLuma > 140 ? qRgb(20, 20, 20) : qRgb(245, 245, 245);
    if (far.size() < 4)
        return fallback;
    std::sort(far.begin(), far.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QList<QRgb> top;
    for (qsizetype i = 0; i < qMax<qsizetype>(4, far.size() / 3); ++i)
        top << far[i].second;
    const QRgb c = medianColor(top);
    return qAbs(qGray(c) - bgLuma) < 80 ? fallback : c;
}

// 擦除范围：文字框里去掉“大部分像素都不是背景色”的整行、整列——那是框边上露出来的另一块背景
// （比如 OCR 框比按钮略高，框的上沿已经在按钮外面），不能涂成按钮的颜色
QRect eraseRect(const QImage& img, const QRect& box, QRgb bg)
{
    const QRect r = box.intersected(img.rect());
    if (r.isEmpty())
        return r;
    auto foreignRow = [&](int y) {
        int far = 0;
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = r.left(); x <= r.right(); ++x)
            far += colorDistance(row[x], bg) > 38;
        return far > r.width() * 6 / 10;
    };
    auto foreignCol = [&](int x) {
        int far = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            far += colorDistance(pixelAt(img, x, y), bg) > 38;
        return far > r.height() * 6 / 10;
    };
    int top = r.top(), bottom = r.bottom(), left = r.left(), right = r.right();
    while (top < bottom && foreignRow(top))
        ++top;
    while (bottom > top && foreignRow(bottom))
        --bottom;
    while (left < right && foreignCol(left))
        ++left;
    while (right > left && foreignCol(right))
        --right;
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

struct ContainerSpan {
    bool centered = false;
    int leftEdge = -1;
    int rightEdge = -1;
};

// 文字是不是居中放在按钮、标签这类容器里：从框的中线向左右找背景色的边界，两边都不远且距离相近
ContainerSpan detectContainer(const QImage& img, const QRectF& box, QRgb bg)
{
    ContainerSpan out;
    if (img.isNull())
        return out;
    const int y = qBound(0, qRound(box.center().y()), img.height() - 1);
    const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    const int limit = qRound(box.height() * 4);
    auto distanceToEdge = [&](int from, int step) {
        for (int d = 1; d <= limit; ++d) {
            const int x = from + d * step;
            if (x < 0 || x >= img.width())
                return -1; // 到图片边缘还没碰到容器的边
            if (colorDistance(row[x], bg) > 60)
                return d;
        }
        return -1;
    };
    const int left = distanceToEdge(qFloor(box.left()), -1);
    const int right = distanceToEdge(qCeil(box.right()), 1);
    if (left > 0 && right > 0 && qAbs(left - right) <= box.height()) {
        out.centered = true;
        out.leftEdge = qFloor(box.left()) - left;
        out.rightEdge = qCeil(box.right()) + right;
    }
    return out;
}

bool isMultiLine(const TextBlock& b)
{
    return b.box.height() > b.lineHeight * 1.5;
}

bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x3000 && u <= 0x9FFF) || (u >= 0xF900 && u <= 0xFAFF);
}

bool hasCjkMajority(const QString& s)
{
    int cjk = 0;
    int total = 0;
    for (QChar c : s) {
        if (c.isSpace())
            continue;
        ++total;
        if (isCjkChar(c))
            ++cjk;
    }
    return total > 0 && cjk * 3 >= total;
}

bool canCheckMono(const QString& s)
{
    int ascii = 0;
    int narrow = 0;
    for (QChar c : s) {
        if (c.unicode() >= 0x20 && c.unicode() <= 0x7E) {
            ++ascii;
            if (QStringLiteral("ilI1tfrj.,:;()[]!|'\" ").contains(c))
                ++narrow;
        }
    }
    return ascii >= 8 && narrow >= 2;
}

// 缓存平台字体族查询，避免每个文本块反复扫描系统字体表
struct FontStacks {
    QString appSans;
    QString cjkSans;
    QString latinSerif;
    QString cjkSerif;
    QString fixedMono;
    bool hasAnyFont = false;
};

QString firstAvailableFamily(const QStringList& families, std::initializer_list<const char*> names)
{
    for (const char* name : names) {
        const QString s = QString::fromLatin1(name);
        if (families.contains(s, Qt::CaseInsensitive))
            return s;
    }
    return QString();
}

const FontStacks& fontStacks()
{
    static const FontStacks stacks = [] {
        FontStacks s;
        const QStringList families = QFontDatabase::families();
        s.hasAnyFont = !families.isEmpty();
        s.appSans = QGuiApplication::font().family();
        s.cjkSans = firstAvailableFamily(
            families, {"PingFang SC", "PingFang TC", "Microsoft YaHei UI", "Microsoft YaHei", "Hiragino Sans GB",
                       "Noto Sans CJK SC", "Source Han Sans SC", "WenQuanYi Micro Hei"});
        s.latinSerif = firstAvailableFamily(
            families, {"Georgia", "Times New Roman", "Noto Serif", "Liberation Serif", "DejaVu Serif", "Times"});
        s.cjkSerif = firstAvailableFamily(
            families, {"Songti SC", "STSong", "SimSun", "NSimSun", "Noto Serif CJK SC", "Source Han Serif SC",
                       "Hiragino Mincho ProN", "MS PMincho"});
        const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (!fixed.family().isEmpty() && QFontInfo(fixed).fixedPitch())
            s.fixedMono = fixed.family();
        if (s.fixedMono.isEmpty()) {
            s.fixedMono = firstAvailableFamily(
                families, {"Menlo", "SF Mono", "Consolas", "Cascadia Mono", "DejaVu Sans Mono", "Liberation Mono",
                           "Courier New", "Monaco"});
        }
        return s;
    }();
    return stacks;
}

QFont buildMatchedFont(FontCategory category, int pixelSize, QFont::Weight weight, bool italic, bool cjkText)
{
    const FontStacks& st = fontStacks();
    QFont font = QGuiApplication::font();
    QStringList fams;
    if (category == FontCategory::Mono) {
        if (!st.fixedMono.isEmpty())
            fams << st.fixedMono;
        if (!st.cjkSans.isEmpty() && !fams.contains(st.cjkSans))
            fams << st.cjkSans;
        font.setStyleHint(QFont::Monospace);
    } else if (category == FontCategory::Serif) {
        if (!st.latinSerif.isEmpty())
            fams << st.latinSerif;
        if (!st.cjkSerif.isEmpty() && !fams.contains(st.cjkSerif))
            fams << st.cjkSerif;
        font.setStyleHint(QFont::Serif);
    } else {
        // macOS 系统无衬线字体在 Light 字重下回退到中文仍保持 Regular，中文细体优先用 PingFang SC
        if (cjkText && !st.cjkSans.isEmpty() && weight <= QFont::Light) {
            fams << st.cjkSans;
            if (!st.appSans.isEmpty() && !fams.contains(st.appSans))
                fams << st.appSans;
        } else {
            if (!st.appSans.isEmpty())
                fams << st.appSans;
            if (!st.cjkSans.isEmpty() && !fams.contains(st.cjkSans))
                fams << st.cjkSans;
        }
        font.setStyleHint(QFont::SansSerif);
    }
    if (!fams.isEmpty())
        font.setFamilies(fams);
    font.setPixelSize(qMax(1, pixelSize));
    font.setWeight(weight);
    font.setItalic(italic);
    return font;
}

// 软前景透明图：用像素到背景色的相对色距表示字迹强度（同时兼容抗锯齿和语法高亮多色代码）
struct InkMap {
    int w = 0;
    int h = 0;
    std::vector<float> a;
    float at(int x, int y) const { return (x >= 0 && x < w && y >= 0 && y < h) ? a[size_t(y) * w + x] : 0.f; }
};

InkMap extractInk(const QImage& img, const QRect& rect, QRgb bg, QRgb fg)
{
    const QRect r = rect.intersected(img.rect());
    InkMap m;
    m.w = r.width();
    m.h = r.height();
    if (m.w <= 0 || m.h <= 0)
        return m;
    m.a.assign(size_t(m.w) * m.h, 0.f);
    const double dr = qRed(fg) - qRed(bg);
    const double dg = qGreen(fg) - qGreen(bg);
    const double db = qBlue(fg) - qBlue(bg);
    const double dFg = std::sqrt(dr * dr + dg * dg + db * db);
    if (dFg < 20.0)
        return m;
    const double floorD = std::min(18.0, dFg * 0.12); // 抑制 JPEG 压缩振铃噪点
    const double invSpan = 1.0 / std::max(1.0, dFg - floorD);
    for (int y = 0; y < m.h; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(r.top() + y));
        for (int x = 0; x < m.w; ++x) {
            const QRgb p = row[r.left() + x];
            const double pr = qRed(p) - qRed(bg);
            const double pg = qGreen(p) - qGreen(bg);
            const double pb = qBlue(p) - qBlue(bg);
            const double dBg = std::sqrt(pr * pr + pg * pg + pb * pb);
            m.a[size_t(y) * m.w + x] = float(std::clamp((dBg - floorD) * invSpan, 0.0, 1.0));
        }
    }
    return m;
}

struct InkMetrics {
    bool valid = false;
    int inkTop = 0;
    int inkBottom = -1;
    int inkLeft = 0;
    int inkRight = -1;
    double inkHeight = 0;
    double inkWidth = 0;
    double strokeWidth = 0;     // 2 * 墨水面积 / 总变差（笔画平均宽度）
    double hvStrokeRatio = 1.0; // 竖笔宽 / 横笔高（衬线与宋体横细竖粗，比值显著大于无衬线）
    int hvSampleCount = 0;
    double slantTan = 0.0;      // 剪切投影最清晰时的右倾正切值
    double slantGain = 0.0;     // 相对直立时的清晰度增益
    std::vector<double> colProfile;
};

std::vector<double> buildColProfile(const InkMap& m, int left, int right, int top, int bot, int bins = 64)
{
    std::vector<double> p(bins, 0.0);
    const int rw = right - left + 1;
    if (rw <= 1 || bot < top)
        return p;
    for (int x = 0; x < rw; ++x) {
        double col = 0;
        for (int y = top; y <= bot; ++y)
            col += m.at(left + x, y);
        const int b = std::clamp(int((x + 0.5) * bins / rw), 0, bins - 1);
        p[b] += col;
    }
    double mean = 0;
    for (double v : p)
        mean += v;
    mean /= bins;
    double norm = 0;
    for (double& v : p) {
        v -= mean;
        norm += v * v;
    }
    norm = std::sqrt(norm);
    if (norm > 1e-6) {
        for (double& v : p)
            v /= norm;
    }
    return p;
}

double dotProduct(const std::vector<double>& a, const std::vector<double>& b)
{
    double s = 0;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        s += a[i] * b[i];
    return s;
}

InkMetrics analyzeInk(const InkMap& m, bool fullAnalysis)
{
    InkMetrics out;
    if (m.w <= 1 || m.h <= 1)
        return out;

    std::vector<double> rowSum(m.h, 0.0);
    std::vector<int> rowStrong(m.h, 0);
    double maxRow = 0.0;
    int peakY = 0;
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            const float v = m.a[size_t(y) * m.w + x];
            rowSum[y] += v;
            if (v >= 0.35f)
                ++rowStrong[y];
        }
        if (rowSum[y] > maxRow) {
            maxRow = rowSum[y];
            peakY = y;
        }
    }
    if (maxRow < 0.5)
        return out;

    // 先找到主字身行带，再向上下扩展包含升部、降部及 i/j 顶部圆点
    int coreTop = peakY;
    int coreBot = peakY;
    for (int y = 0; y < m.h; ++y) {
        if (rowSum[y] >= maxRow * 0.15) {
            coreTop = std::min(coreTop, y);
            coreBot = std::max(coreBot, y);
        }
    }
    const int maxDotGap = std::max(2, (coreBot - coreTop + 1) / 3);
    int top = coreTop;
    int gap = 0;
    for (int y = coreTop - 1; y >= 0; --y) {
        if (rowStrong[y] >= 1 && rowSum[y] >= 0.5) {
            top = y;
            gap = 0;
        } else if (++gap > maxDotGap) {
            break;
        }
    }
    int bot = coreBot;
    gap = 0;
    for (int y = coreBot + 1; y < m.h; ++y) {
        if (rowStrong[y] >= 1 && rowSum[y] >= 0.5) {
            bot = y;
            gap = 0;
        } else if (++gap > std::max(2, maxDotGap / 2)) {
            break;
        }
    }
    out.inkTop = top;
    out.inkBottom = bot;
    out.inkHeight = bot - top + 1;

    int left = m.w;
    int right = -1;
    for (int x = 0; x < m.w; ++x) {
        double col = 0;
        for (int y = top; y <= bot; ++y)
            col += m.a[size_t(y) * m.w + x];
        if (col >= 0.5) {
            left = std::min(left, x);
            right = std::max(right, x);
        }
    }
    if (right < left)
        return out;
    out.inkLeft = left;
    out.inkRight = right;
    out.inkWidth = right - left + 1;
    out.valid = true;
    out.colProfile = buildColProfile(m, left, right, top, bot);

    // 平均笔画宽度：面积与梯度总变差之比（Coarea 公式，与字数和字间距无关）
    double area = 0.0;
    double tv = 0.0;
    const int x0 = std::max(0, left - 1);
    const int x1 = std::min(m.w - 1, right + 1);
    const int y0 = std::max(0, top - 1);
    const int y1 = std::min(m.h - 1, bot + 1);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            area += m.at(x, y);
            const double gx = 0.5 * (m.at(x + 1, y) - m.at(x - 1, y));
            const double gy = 0.5 * (m.at(x, y + 1) - m.at(x, y - 1));
            tv += std::sqrt(gx * gx + gy * gy);
        }
    }
    if (tv > 1e-3)
        out.strokeWidth = 2.0 * area / tv;

    if (!fullAnalysis)
        return out;

    const int rw = right - left + 1;
    const int rh = bot - top + 1;

    // 横竖笔画粗细比：分别统计竖直主干的水平厚度与水平横笔的垂直厚度
    if (rh >= 14 && rw >= 16) {
        std::vector<int> hLen(size_t(rw) * rh, 0);
        std::vector<int> vLen(size_t(rw) * rh, 0);
        for (int ry = 0; ry < rh; ++ry) {
            for (int rx = 0; rx < rw;) {
                if (m.at(left + rx, top + ry) < 0.40f) {
                    ++rx;
                    continue;
                }
                const int s = rx;
                while (rx < rw && m.at(left + rx, top + ry) >= 0.40f)
                    ++rx;
                for (int k = s; k < rx; ++k)
                    hLen[size_t(ry) * rw + k] = rx - s;
            }
        }
        for (int rx = 0; rx < rw; ++rx) {
            for (int ry = 0; ry < rh;) {
                if (m.at(left + rx, top + ry) < 0.40f) {
                    ++ry;
                    continue;
                }
                const int s = ry;
                while (ry < rh && m.at(left + rx, top + ry) >= 0.40f)
                    ++ry;
                for (int k = s; k < ry; ++k)
                    vLen[size_t(k) * rw + rx] = ry - s;
            }
        }
        double softVSum = 0;
        double softHSum = 0;
        int softVCnt = 0;
        int softHCnt = 0;
        for (int ry = 0; ry < rh; ++ry) {
            for (int rx = 0; rx < rw;) {
                if (m.at(left + rx, top + ry) < 0.35f) {
                    ++rx;
                    continue;
                }
                const int s = rx;
                double mass = 0;
                int maxV = 0;
                while (rx < rw && m.at(left + rx, top + ry) >= 0.35f) {
                    mass += m.at(left + rx, top + ry);
                    maxV = std::max(maxV, vLen[size_t(ry) * rw + rx]);
                    ++rx;
                }
                if (s > 0)
                    mass += m.at(left + s - 1, top + ry);
                if (rx < rw)
                    mass += m.at(left + rx, top + ry);
                const int span = rx - s;
                if (maxV >= std::max(5, int(span * 2.2)) && span <= rh / 2) {
                    softVSum += mass;
                    ++softVCnt;
                }
            }
        }
        for (int rx = 0; rx < rw; ++rx) {
            for (int ry = 0; ry < rh;) {
                if (m.at(left + rx, top + ry) < 0.35f) {
                    ++ry;
                    continue;
                }
                const int s = ry;
                double mass = 0;
                int maxH = 0;
                while (ry < rh && m.at(left + rx, top + ry) >= 0.35f) {
                    mass += m.at(left + rx, top + ry);
                    maxH = std::max(maxH, hLen[size_t(ry) * rw + rx]);
                    ++ry;
                }
                if (s > 0)
                    mass += m.at(left + rx, top + s - 1);
                if (ry < rh)
                    mass += m.at(left + rx, top + ry);
                const int span = ry - s;
                if (maxH >= std::max(5, int(span * 2.2)) && span <= rh / 2) {
                    softHSum += mass;
                    ++softHCnt;
                }
            }
        }
        out.hvSampleCount = std::min(softVCnt, softHCnt);
        if (out.hvSampleCount >= 6)
            out.hvStrokeRatio = (softVSum / softVCnt) / std::max(0.5, softHSum / softHCnt);
    }

    // 斜体倾角检测：在不同水平错切角下计算列投影的梯度能量，斜体在正向纠偏角处峰值最锐利
    if (rh >= 10 && rw >= 20) {
        auto shearEnergy = [&](double s) {
            const int pad = int(std::ceil(std::abs(s) * rh)) + 2;
            const int bins = rw + 2 * pad;
            std::vector<double> col(bins, 0.0);
            for (int ry = 0; ry < rh; ++ry) {
                const double shift = s * ry + pad;
                const int iShift = int(std::floor(shift));
                const double frac = shift - iShift;
                for (int rx = 0; rx < rw; ++rx) {
                    const float v = m.at(left + rx, top + ry);
                    if (v <= 0.05f)
                        continue;
                    const int b = rx + iShift;
                    if (b >= 0 && b + 1 < bins) {
                        col[b] += v * (1.0 - frac);
                        col[b + 1] += v * frac;
                    }
                }
            }
            double e = 0.0;
            for (int i = 1; i < bins; ++i) {
                const double d = col[i] - col[i - 1];
                e += d * d;
            }
            return e;
        };
        const double e0 = shearEnergy(0.0);
        double bestS = 0.0;
        double bestE = e0;
        for (int k = -4; k <= 16; ++k) {
            const double s = k * 0.025;
            const double e = shearEnergy(s);
            if (e > bestE) {
                bestE = e;
                bestS = s;
            }
        }
        out.slantTan = bestS;
        out.slantGain = e0 > 1e-6 ? (bestE - e0) / e0 : 0.0;
    }

    return out;
}

struct ProbeResult {
    InkMetrics ink;
    double topFromBaseline = 0;    // inkTop - baselineY（负数）
    double bottomFromBaseline = 0; // inkBottom - baselineY
};

// 用当前平台的 Qt 渲染引擎画一小段参考文字，确保字号、笔画宽度和基线与最终绘制同源校准
ProbeResult renderProbe(const QFont& f, const QString& txt, QRgb bg, QRgb fg)
{
    ProbeResult pr;
    if (!fontStacks().hasAnyFont || txt.trimmed().isEmpty())
        return pr;
    const QFontMetricsF fm(f);
    const int w = std::clamp(int(std::ceil(fm.horizontalAdvance(txt))) + 20, 8, 2400);
    const int h = std::clamp(int(std::ceil(fm.height())) + 20, 8, 512);
    const int baseY = 10 + int(std::ceil(fm.ascent()));
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(QColor(bg));
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(f);
        p.setPen(QColor(fg));
        p.drawText(10, baseY, txt);
    }
    pr.ink = analyzeInk(extractInk(img, img.rect(), bg, fg), false);
    if (pr.ink.valid) {
        pr.topFromBaseline = pr.ink.inkTop - baseY;
        pr.bottomFromBaseline = pr.ink.inkBottom - baseY;
    }
    return pr;
}

// 截取较短的代表文本，同时保留整行里最高和最低的字符，避免截断丢掉升部/降部导致字号偏大
QString representativeSample(const QString& txt, const QFont& refFont)
{
    const QString s = txt.trimmed();
    if (s.size() <= 36)
        return s;
    const QFontMetricsF fm(refFont);
    QChar highest;
    QChar lowest;
    double minTop = 1e9;
    double maxBot = -1e9;
    for (QChar c : s) {
        if (c.isSpace())
            continue;
        const QRectF br = fm.tightBoundingRect(QString(c));
        if (br.top() < minTop) {
            minTop = br.top();
            highest = c;
        }
        if (br.bottom() > maxBot) {
            maxBot = br.bottom();
            lowest = c;
        }
    }
    QString out = s.left(32);
    if (!highest.isNull() && !out.contains(highest))
        out += highest;
    if (!lowest.isNull() && !out.contains(lowest))
        out += lowest;
    return out;
}

// 裁剪当前行框，避开上下相邻行重叠的 OCR 外扩区域
QRect clipLineAgainstNeighbors(const QImage& src, const QRectF& lineBox, const QList<QRectF>& allLines, QRgb bg)
{
    QRect r = eraseRect(src, lineBox.toAlignedRect(), bg);
    if (r.isEmpty())
        return r;
    const double cy = lineBox.center().y();
    int topBound = r.top();
    int botBound = r.bottom();
    for (const QRectF& o : allLines) {
        if (o == lineBox)
            continue;
        if (qMin(o.right(), lineBox.right()) <= qMax(o.left(), lineBox.left()))
            continue;
        if (o.center().y() < cy && o.bottom() > topBound)
            topBound = qMax(topBound, qRound((o.center().y() + cy) / 2.0));
        else if (o.center().y() > cy && o.top() < botBound)
            botBound = qMin(botBound, qRound((o.center().y() + cy) / 2.0));
    }
    if (botBound >= topBound) {
        r.setTop(topBound);
        r.setBottom(botBound);
    }
    return r;
}

struct StyleAnalysis {
    DetectedTextStyle style;
    double confidence = 0.0;
    double categoryConfidence = 0.0;
};

struct LineSample {
    QRect rect;
    QString text;
    InkMetrics ink;
    double centerY = 0;
    double estPx = 0;
};

double medianValue(QList<double> v)
{
    if (v.isEmpty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const qsizetype mid = v.size() / 2;
    return (v.size() % 2 == 1) ? v[mid] : 0.5 * (v[mid - 1] + v[mid]);
}

StyleAnalysis analyzeBlockStyle(const QImage& src, const TextBlock& block, const QList<QRectF>& allLines, QRgb bg,
                                QRgb fg)
{
    StyleAnalysis res;
    res.style.pixelSize = qMax<qreal>(6.0, block.lineHeight * 0.68);
    if (src.isNull() || !fontStacks().hasAnyFont)
        return res;

    const bool blockCjk = hasCjkMajority(block.text);
    const bool hasPerLineText = block.lineTexts.size() == block.lines.size();
    QList<LineSample> samples;
    samples.reserve(block.lines.size());
    for (qsizetype k = 0; k < block.lines.size(); ++k) {
        const QRect cr = clipLineAgainstNeighbors(src, block.lines[k], allLines, bg);
        if (cr.width() < 4 || cr.height() < 4)
            continue;
        const InkMetrics im = analyzeInk(extractInk(src, cr, bg, fg), true);
        if (!im.valid || im.inkHeight < 4.0)
            continue;
        const QString lineTxt = hasPerLineText ? block.lineTexts[k].trimmed() : block.text.trimmed();
        if (lineTxt.isEmpty())
            continue;
        samples.append({cr, lineTxt, im, cr.top() + (im.inkTop + im.inkBottom) * 0.5, 0.0});
    }
    if (samples.isEmpty())
        return res;

    // 取最宽的行作为主样式样本，同时统计全块的行距与多行中位字号
    qsizetype widestIdx = 0;
    qsizetype topMostIdx = 0;
    for (qsizetype i = 1; i < samples.size(); ++i) {
        if (samples[i].ink.inkWidth > samples[widestIdx].ink.inkWidth)
            widestIdx = i;
        if (samples[i].centerY < samples[topMostIdx].centerY)
            topMostIdx = i;
    }
    const LineSample& primary = samples[widestIdx];
    const LineSample& topLine = samples[topMostIdx];

    if (samples.size() >= 2) {
        QList<double> ys;
        ys.reserve(samples.size());
        for (const LineSample& s : samples)
            ys.append(s.centerY);
        std::sort(ys.begin(), ys.end());
        QList<double> diffs;
        for (qsizetype i = 1; i < ys.size(); ++i) {
            const double d = ys[i] - ys[i - 1];
            if (d >= primary.ink.inkHeight * 0.7)
                diffs.append(d);
        }
        if (!diffs.isEmpty())
            res.style.linePitch = medianValue(diffs);
    }

    int nonSpace = 0;
    int slashCount = 0;
    for (QChar c : primary.text) {
        if (!c.isSpace())
            ++nonSpace;
        if (c == QLatin1Char('/') || c == QLatin1Char('\\'))
            ++slashCount;
    }
    res.confidence = std::min(1.0, primary.ink.inkWidth / std::max(1.0, primary.ink.inkHeight * 6.0));

    // 1. 斜体判定：至少 4 个非空字符且斜杠占比低，错切增益明显
    if (nonSpace >= 4 && slashCount * 3 < nonSpace && primary.ink.slantTan >= 0.12 && primary.ink.slantTan <= 0.38
        && primary.ink.slantGain >= 0.22) {
        res.style.italic = true;
    }

    // 2. 逐行估算初始字号（取中位数，避免个别行混入光标或标点异常）
    const double minPxBound = qMax<double>(6.0, block.lineHeight * 0.42);
    const double maxPxBound = qMax<double>(minPxBound, block.lineHeight * 1.15);
    const QFont refFont = buildMatchedFont(FontCategory::Sans, 40, QFont::Normal, res.style.italic, blockCjk);
    QList<double> lineEstSizes;
    lineEstSizes.reserve(samples.size());
    for (LineSample& s : samples) {
        const bool lineCjk = hasCjkMajority(s.text);
        const QString probeTxt = representativeSample(s.text, refFont);
        const int initPx = std::max(8, int(std::lround(s.ink.inkHeight * 1.15)));
        const ProbeResult pr = renderProbe(
            buildMatchedFont(FontCategory::Sans, initPx, QFont::Normal, res.style.italic, lineCjk), probeTxt, bg, fg);
        double px = pr.ink.inkHeight > 2.0 ? initPx * (s.ink.inkHeight / pr.ink.inkHeight) : s.ink.inkHeight;
        px = std::clamp(px, minPxBound, maxPxBound);
        s.estPx = px;
        lineEstSizes.append(px);
    }
    double estPx = medianValue(lineEstSizes);

    // 3. 等宽判定：ASCII 字符充足且含窄字符时，对比水平墨水投影与宽度的匹配度
    bool isMono = false;
    const bool primaryCjk = hasCjkMajority(primary.text);
    if (!primaryCjk && canCheckMono(primary.text)) {
        const int px = std::max(8, int(std::lround(estPx)));
        const QString monoTxt = primary.text.left(80);
        const ProbeResult pS = renderProbe(
            buildMatchedFont(FontCategory::Sans, px, QFont::Normal, res.style.italic, false), monoTxt, bg, fg);
        const ProbeResult pM = renderProbe(
            buildMatchedFont(FontCategory::Mono, px, QFont::Normal, res.style.italic, false), monoTxt, bg, fg);
        const double corrS = dotProduct(primary.ink.colProfile, pS.ink.colProfile);
        const double corrM = dotProduct(primary.ink.colProfile, pM.ink.colProfile);
        const double errM = pM.ink.inkWidth > 1.0 ? std::abs(primary.ink.inkWidth / pM.ink.inkWidth - 1.0) : 1.0;
        const double errS = pS.ink.inkWidth > 1.0 ? std::abs(primary.ink.inkWidth / pS.ink.inkWidth - 1.0) : 1.0;
        if (corrM > corrS + 0.10 && corrM > 0.50 && errM < errS + 0.12) {
            isMono = true;
            res.categoryConfidence = std::min(1.0, (corrM - corrS) * 2.0);
        }
    }

    // 4. 衬线 vs 无衬线：聚合各行的高置信横竖笔画粗细比；短词和小字不猜衬线避免误判
    if (isMono) {
        res.style.category = FontCategory::Mono;
    } else {
        double weightedHv = 0.0;
        double totalWeight = 0.0;
        for (const LineSample& s : samples) {
            const bool lineCjk = hasCjkMajority(s.text);
            const double minInkH = lineCjk ? 18.0 : 16.0;
            if (s.ink.inkHeight >= minInkH && s.ink.inkWidth >= s.ink.inkHeight * 3.0 && s.ink.hvSampleCount >= 12) {
                weightedHv += s.ink.hvStrokeRatio * s.ink.hvSampleCount;
                totalWeight += s.ink.hvSampleCount;
            }
        }
        if (totalWeight >= 16.0 && nonSpace >= 4) {
            const double hv = weightedHv / totalWeight;
            const double thresh = primaryCjk ? 1.26 : 1.42;
            if (hv >= thresh)
                res.style.category = FontCategory::Serif;
            res.categoryConfidence = std::min(1.0, std::abs(hv - thresh) / 0.25);
        }
    }

    // 5. 用识别出的字体族复算精确字号和基线位置
    const int refPx = std::max(8, int(std::lround(estPx)));
    const QString primarySample = representativeSample(primary.text, refFont);
    const ProbeResult pFam = renderProbe(
        buildMatchedFont(res.style.category, refPx, QFont::Normal, res.style.italic, primaryCjk), primarySample, bg, fg);
    if (res.style.category != FontCategory::Sans) {
        QList<double> refinedSizes;
        refinedSizes.reserve(samples.size());
        for (const LineSample& s : samples) {
            const bool lineCjk = hasCjkMajority(s.text);
            const QString sTxt = representativeSample(s.text, refFont);
            const ProbeResult pr = (&s == &primary)
                                       ? pFam
                                       : renderProbe(buildMatchedFont(res.style.category, refPx, QFont::Normal,
                                                                      res.style.italic, lineCjk),
                                                     sTxt, bg, fg);
            if (pr.ink.inkHeight > 2.0)
                refinedSizes.append(std::clamp(refPx * (s.ink.inkHeight / pr.ink.inkHeight), minPxBound, maxPxBound));
        }
        if (!refinedSizes.isEmpty())
            estPx = medianValue(refinedSizes);
    } else if (samples.size() == 1 && pFam.ink.inkHeight > 2.0) {
        estPx = std::clamp(refPx * (primary.ink.inkHeight / pFam.ink.inkHeight), minPxBound, maxPxBound);
    }
    res.style.pixelSize = qMax<qreal>(6.0, estPx);

    // 首行基线（单行与多行第一行均可精确贴合原图基线）
    const ProbeResult topProbe = (&topLine == &primary)
                                     ? pFam
                                     : renderProbe(buildMatchedFont(res.style.category, refPx, QFont::Normal,
                                                                    res.style.italic, hasCjkMajority(topLine.text)),
                                                   representativeSample(topLine.text, refFont), bg, fg);
    if (topProbe.ink.valid) {
        const double scale = res.style.pixelSize / double(refPx);
        const double baseFromTop = (topLine.rect.top() + topLine.ink.inkTop) - topProbe.topFromBaseline * scale;
        const double baseFromBot = (topLine.rect.top() + topLine.ink.inkBottom) - topProbe.bottomFromBaseline * scale;
        res.style.baselineY = 0.5 * (baseFromTop + baseFromBot);
        res.style.hasBaseline = true;
    }

    // 6. 字重匹配：按平均笔画宽度自校准（与原图极性一致，且复用 Normal 探针减少渲染次数）
    QList<double> strokeWidths;
    strokeWidths.reserve(samples.size());
    for (const LineSample& s : samples) {
        if (s.ink.strokeWidth > 0.1)
            strokeWidths.append(s.ink.strokeWidth);
    }
    const double measuredSw = medianValue(strokeWidths);
    const int finalPx = std::max(8, int(std::lround(res.style.pixelSize)));
    const ProbeResult normalProbe = (finalPx == refPx)
                                        ? pFam
                                        : renderProbe(buildMatchedFont(res.style.category, finalPx, QFont::Normal,
                                                                       res.style.italic, primaryCjk),
                                                      primarySample, bg, fg);
    const double normalSw = normalProbe.ink.strokeWidth;
    if (measuredSw > 0.1 && normalSw > 0.1) {
        QList<QFont::Weight> candidates;
        if (measuredSw < normalSw * 0.90 && res.style.pixelSize >= 21.0)
            candidates = {QFont::Light};
        else if (measuredSw > normalSw * 1.04)
            candidates = {QFont::Medium, QFont::DemiBold, QFont::Bold, QFont::ExtraBold};

        QFont::Weight bestW = QFont::Normal;
        double bestCost = std::abs(measuredSw - normalSw) / std::max(0.5, normalSw);
        for (QFont::Weight w : candidates) {
            const ProbeResult pw = renderProbe(
                buildMatchedFont(res.style.category, finalPx, w, res.style.italic, primaryCjk), primarySample, bg, fg);
            if (pw.ink.strokeWidth <= 0.1)
                continue;
            // 对非 Regular 加轻微先验，避免临界抗锯齿抖动造成误判
            const double prior = (w == QFont::Medium) ? 0.05 : (w == QFont::Light ? 0.04 : 0.03);
            const double cost = std::abs(measuredSw - pw.ink.strokeWidth) / std::max(0.5, pw.ink.strokeWidth) + prior;
            if (cost < bestCost) {
                bestCost = cost;
                bestW = w;
            }
        }
        res.style.weight = bestW;
    }

    return res;
}

// 跨块统一样式：
// 1. 同风格、字号接近（误差 10% 内）的文本块对齐到加权均值字号，避免同一界面里字号忽大忽小
// 2. 纵向左对齐排列的同字号兄弟行（列表、编辑器逐行）统一字体族，避免行间在无衬线和衬线之间跳变
void harmonizeBlockStyles(const QList<TextBlock>& blocks, QList<StyleAnalysis>& analyses)
{
    const qsizetype n = analyses.size();
    if (n <= 1)
        return;

    // 1. 同一字体族 + 相同斜体下聚类接近字号
    std::vector<qsizetype> order(static_cast<size_t>(n));
    for (qsizetype i = 0; i < n; ++i)
        order[size_t(i)] = i;
    std::sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) {
        const auto& sa = analyses[a].style;
        const auto& sb = analyses[b].style;
        if (sa.category != sb.category)
            return int(sa.category) < int(sb.category);
        if (sa.italic != sb.italic)
            return sa.italic < sb.italic;
        return sa.pixelSize < sb.pixelSize;
    });

    for (size_t i = 0; i < order.size();) {
        const auto& first = analyses[order[i]].style;
        size_t j = i + 1;
        while (j < order.size()) {
            const auto& prev = analyses[order[j - 1]].style;
            const auto& cur = analyses[order[j]].style;
            if (cur.category != first.category || cur.italic != first.italic)
                break;
            if (cur.pixelSize > prev.pixelSize * 1.10 || cur.pixelSize > first.pixelSize * 1.15)
                break;
            ++j;
        }
        if (j - i >= 2) {
            double totalW = 0.0;
            double sum = 0.0;
            for (size_t k = i; k < j; ++k) {
                const double w = 0.25 + analyses[order[k]].confidence;
                sum += analyses[order[k]].style.pixelSize * w;
                totalW += w;
            }
            const qreal uniformPx = std::round(sum / totalW);
            for (size_t k = i; k < j; ++k)
                analyses[order[k]].style.pixelSize = uniformPx;
        }
        i = j;
    }

    // 2. 纵向相邻、左对齐且字号相近的兄弟行统一字体族（与字号）
    if (blocks.size() != n)
        return;
    std::vector<int> parent(static_cast<size_t>(n));
    for (int i = 0; i < int(n); ++i)
        parent[size_t(i)] = i;
    auto findRoot = [&](int x) {
        while (parent[size_t(x)] != x)
            x = parent[size_t(x)] = parent[size_t(parent[size_t(x)])];
        return x;
    };
    for (int i = 0; i < int(n); ++i) {
        if (analyses[i].style.category == FontCategory::Mono)
            continue;
        for (int j = i + 1; j < int(n); ++j) {
            if (analyses[j].style.category == FontCategory::Mono)
                continue;
            if (analyses[i].style.italic != analyses[j].style.italic)
                continue;
            const qreal minPx = qMin(analyses[i].style.pixelSize, analyses[j].style.pixelSize);
            const qreal maxPx = qMax(analyses[i].style.pixelSize, analyses[j].style.pixelSize);
            if (maxPx > minPx * 1.10)
                continue;
            const QRectF& a = blocks[i].box;
            const QRectF& b = blocks[j].box;
            if (qAbs(a.left() - b.left()) > minPx * 1.0)
                continue;
            const qreal vGap = qMax(a.top(), b.top()) - qMin(a.bottom(), b.bottom());
            if (vGap <= minPx * 2.2)
                parent[size_t(findRoot(i))] = findRoot(j);
        }
    }
    QMap<int, QList<int>> columns;
    for (int i = 0; i < int(n); ++i)
        columns[findRoot(i)].append(i);
    for (const QList<int>& col : std::as_const(columns)) {
        if (col.size() < 2)
            continue;
        double catScore[3] = {0.0, 0.0, 0.0};
        double sizeSum = 0.0;
        double sizeW = 0.0;
        for (int idx : col) {
            const double cw = 0.15 + analyses[idx].categoryConfidence * (0.3 + analyses[idx].confidence);
            catScore[int(analyses[idx].style.category)] += cw;
            const double sw = 0.25 + analyses[idx].confidence;
            sizeSum += analyses[idx].style.pixelSize * sw;
            sizeW += sw;
        }
        int bestCat = 0;
        if (catScore[1] > catScore[bestCat])
            bestCat = 1;
        if (catScore[2] > catScore[bestCat])
            bestCat = 2;
        const qreal colPx = std::round(sizeSum / sizeW);
        for (int idx : col) {
            analyses[idx].style.category = static_cast<FontCategory>(bestCat);
            analyses[idx].style.pixelSize = colPx;
        }
    }
}

// 在 rect 里按 font 排版，返回排完的行；放不下时 fits 为 false
struct Layout {
    QList<QTextLine> lines;
    qreal height = 0;
    bool fits = false;
};

void layoutText(QTextLayout& layout, const QRectF& rect, bool multiLine, qreal targetPitch, Layout* out)
{
    out->lines.clear();
    out->height = 0;
    layout.clearLayout();
    layout.beginLayout();
    bool overflowWidth = false;
    while (true) {
        QTextLine line = layout.createLine();
        if (!line.isValid())
            break;
        const qreal lineW = qMax<qreal>(1.0, rect.width());
        line.setLineWidth(lineW);
        line.setPosition(QPointF(0, out->height));
        const qreal step = (multiLine && targetPitch > 0) ? qMax(line.height(), targetPitch) : line.height();
        out->height += step;
        if (line.naturalTextWidth() > lineW + 0.5)
            overflowWidth = true; // 一个长单词就比框宽
        out->lines.append(line);
    }
    layout.endLayout();
    if (!multiLine) {
        // 单行只需宽得下且不折行，避免中文字体自身行距较大时误触发缩小字号
        out->fits = !overflowWidth && out->lines.size() <= 1;
    } else {
        out->fits = !overflowWidth && out->height <= rect.height() + 0.5;
    }
}

// 排译文的范围：译文往往比原文长，单行文字（标题、标签）往右延伸到面板分隔线、右边的下一段或图片边缘，
// 按钮里的居中文字限制在按钮内部，多行段落往下延伸到下面的下一段之前
QRectF layoutRect(const TextBlock& b, const QList<TextBlock>& all, const QImage& src, QRgb bg,
                  const ContainerSpan& cont)
{
    QRectF r = b.box;
    const QSize imageSize = src.size();
    const qreal gap = qMax<qreal>(4, b.lineHeight * 0.3);
    if (!isMultiLine(b)) {
        if (cont.centered) {
            const qreal pad = qMax<qreal>(4, b.lineHeight * 0.2);
            r.setLeft(qMin(r.left(), cont.leftEdge + pad));
            r.setRight(qMax(r.right(), cont.rightEdge - pad));
            return r;
        }
        qreal right = imageSize.width() - gap;
        for (const TextBlock& o : all) {
            if (&o == &b || o.box.left() < b.box.right())
                continue;
            if (qMin(o.box.bottom(), b.box.bottom()) > qMax(o.box.top(), b.box.top())) // 同一行
                right = qMin(right, o.box.left() - gap);
        }
        // 向右扫描面板纵向分隔线或底色边界，防止侧边栏单行译文越过分栏线溢出到右侧面板
        const int scanStart = qBound(0, qCeil(b.box.right()) + 2, imageSize.width() - 1);
        const int scanEnd = qBound(scanStart, qFloor(right), imageSize.width() - 1);
        const int y0 = qBound(0, qRound(b.box.top()) + 2, imageSize.height() - 1);
        const int y1 = qBound(y0, qRound(b.box.bottom()) - 2, imageSize.height() - 1);
        const int spanH = y1 - y0 + 1;
        if (spanH >= 4) {
            for (int x = scanStart; x <= scanEnd; ++x) {
                int diff = 0;
                for (int y = y0; y <= y1; ++y) {
                    if (colorDistance(pixelAt(src, x, y), bg) > 22)
                        ++diff;
                }
                if (diff * 10 >= spanH * 6) {
                    right = qMin(right, qreal(x) - gap);
                    break;
                }
            }
        }
        r.setRight(qMax(r.right(), right));
    } else {
        qreal bottom = imageSize.height() - gap;
        for (const TextBlock& o : all) {
            if (&o == &b || o.box.top() < b.box.bottom())
                continue;
            if (qMin(o.box.right(), b.box.right()) > qMax(o.box.left(), b.box.left())) // 横向有重叠
                bottom = qMin(bottom, o.box.top() - gap);
        }
        r.setBottom(qMax(r.bottom(), bottom));
    }
    return r;
}

void drawBlockText(QPainter& p, const TextBlock& block, const QRectF& rect, const QString& text, const QColor& color,
                   const ContainerSpan& cont, const DetectedTextStyle& st)
{
    const bool multiLine = isMultiLine(block);
    const bool targetCjk = hasCjkMajority(text);
    const qreal start = qMax<qreal>(6.0, st.pixelSize > 0 ? st.pixelSize : block.lineHeight * 0.68);
    // QTextLayout 需要 LineSeparator 才会按显式换行断行
    QString layoutStr = text;
    layoutStr.replace(QLatin1Char('\n'), QChar(QChar::LineSeparator));
    QTextOption option;
    option.setWrapMode(QTextOption::WordWrap);
    Layout layout;
    QTextLayout textLayout(layoutStr);
    textLayout.setTextOption(option);
    qreal size = start;
    for (;; size *= 0.92) {
        const QFont font = buildMatchedFont(st.category, qMax(1, qRound(size)), st.weight, st.italic, targetCjk);
        textLayout.setFont(font);
        const qreal pitch = (multiLine && st.linePitch > 0) ? st.linePitch * (size / start) : 0.0;
        layoutText(textLayout, rect, multiLine, pitch, &layout);
        // 多行原行距略微溢出时，先收紧到自然行距再决定是否缩小字号
        if (!layout.fits && multiLine && pitch > 0)
            layoutText(textLayout, rect, multiLine, 0.0, &layout);
        if (layout.fits || size < start * 0.5)
            break;
    }
    if (!layout.fits) {
        // 还是放不下：允许在任意字符处换行
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        textLayout.setTextOption(option);
        layoutText(textLayout, rect, multiLine, 0.0, &layout);
    }

    qreal top = rect.top();
    if (!layout.lines.isEmpty()) {
        if (!multiLine) {
            if (st.hasBaseline && layout.lines.size() == 1)
                top = st.baselineY - layout.lines.first().ascent();
            else
                top = block.box.top() + (block.box.height() - layout.height) / 2.0;
        } else if (st.hasBaseline) {
            const qreal baseTop = st.baselineY - layout.lines.first().ascent();
            if (baseTop >= rect.top() - start * 0.4 && baseTop <= rect.bottom())
                top = baseTop;
        }
    }

    // 按钮里的文字按容器中心对齐，其他的左对齐（译文更长时往右延伸）
    qreal left = rect.left();
    if (cont.centered && layout.lines.size() == 1) {
        const qreal centerX = (cont.leftEdge + cont.rightEdge) * 0.5;
        left = centerX - layout.lines.first().naturalTextWidth() / 2.0;
    }
    p.setPen(color);
    textLayout.draw(&p, QPointF(left, top));
}

} // namespace

QList<DetectedTextStyle> detectBlockStyles(const QImage& image, const QList<TextBlock>& blocks)
{
    QList<DetectedTextStyle> out;
    out.reserve(blocks.size());
    if (image.isNull() || blocks.isEmpty())
        return out;
    const QImage src = image.format() == QImage::Format_RGB32 || image.format() == QImage::Format_ARGB32
                           ? image
                           : image.convertToFormat(QImage::Format_ARGB32);
    QList<QRectF> allLines;
    for (const TextBlock& b : blocks)
        allLines.append(b.lines);

    QList<StyleAnalysis> analyses;
    analyses.reserve(blocks.size());
    for (const TextBlock& b : blocks) {
        const QRgb bg = backgroundColor(src, b.box.toAlignedRect());
        const QRgb fg = textColor(src, b.lines, bg);
        analyses.append(analyzeBlockStyle(src, b, allLines, bg, fg));
    }
    harmonizeBlockStyles(blocks, analyses);
    for (const StyleAnalysis& a : analyses)
        out.append(a.style);
    return out;
}

QImage renderTranslatedImage(const QImage& image, const QList<TextBlock>& blocks, const QStringList& translations)
{
    if (image.isNull())
        return image;
    const QImage src = image.format() == QImage::Format_RGB32 || image.format() == QImage::Format_ARGB32
                           ? image
                           : image.convertToFormat(QImage::Format_ARGB32);
    QImage out = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const qreal dpr = image.devicePixelRatio();
    out.setDevicePixelRatio(1); // 文字框是像素坐标，直接按像素画

    QList<QRectF> allLines;
    for (const TextBlock& b : blocks)
        allLines.append(b.lines);

    // 对整图所有块（包含保持原文的块）统一做字号与字体族分析，让未翻译的兄弟行也能作为样式锚点
    QList<QRgb> bgs(blocks.size());
    QList<QRgb> fgs(blocks.size());
    QList<StyleAnalysis> analyses;
    analyses.reserve(blocks.size());
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        bgs[i] = backgroundColor(src, blocks[i].box.toAlignedRect());
        fgs[i] = textColor(src, blocks[i].lines, bgs[i]);
        analyses.append(analyzeBlockStyle(src, blocks[i], allLines, bgs[i], fgs[i]));
    }
    harmonizeBlockStyles(blocks, analyses);

    // 先把所有待替换原文擦掉，再统一画译文，相邻段落的擦除不会盖掉已经画好的译文
    struct Item {
        qsizetype index;
        QString text;
        ContainerSpan cont;
    };
    QList<Item> items;
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    for (qsizetype i = 0; i < blocks.size() && i < translations.size(); ++i) {
        const TextBlock& b = blocks[i];
        const QString text = translations[i].trimmed();
        if (text.isEmpty() || text == b.text.trimmed())
            continue;
        p.fillRect(eraseRect(src, b.box.toAlignedRect().adjusted(-1, -1, 1, 1), bgs[i]), QColor(bgs[i]));
        items.append({i, text, !isMultiLine(b) ? detectContainer(src, b.box, bgs[i]) : ContainerSpan{}});
    }
    for (const Item& item : std::as_const(items)) {
        const TextBlock& b = blocks[item.index];
        drawBlockText(p, b, layoutRect(b, blocks, src, bgs[item.index], item.cont), item.text, QColor(fgs[item.index]),
                      item.cont, analyses[item.index].style);
    }
    p.end();
    out.setDevicePixelRatio(dpr);
    return out;
}
