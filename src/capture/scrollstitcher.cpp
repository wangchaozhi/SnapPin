#include "scrollstitcher.h"

#include <QHash>
#include <QHashFunctions>
#include <QPainter>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

constexpr double kSureScore = 0.90;    // 精细匹配得分达到此值直接接受
constexpr double kMinScore = 0.35;     // 低于此值一律拒绝（避免大块变化时误拼）
constexpr double kMinMargin = 0.16;    // 中等置信度时，最佳峰需明显高于次优峰
constexpr int kMinMatchedRows = 10;    // 至少要有这么多行较好吻合
constexpr int kNeighborRows = 4;       // 寻找次优峰时排除最佳位置附近的行
constexpr int kMinInformativeRows = 8; // 重叠区至少要有这么多非空白行
constexpr int kMinChangedRows = 4;     // 滚动区域最小高度
constexpr int kStrictBelowRows = 18;   // 有效行少于此数时要求近乎完全吻合

constexpr int kUniformTol = 4;         // 行内通道极差 <= 此值视为单色/空白行
constexpr double kProfileZeroMad = 2.5; // 行轮廓 MAD <= 此值视为完全一致（容忍抗锯齿/轻度抖动）
constexpr double kProfileMaxMad = 16.0; // 行轮廓 MAD >= 此值视为不匹配（截断，抗局部动画）
constexpr double kRowMatchSim = 0.72;   // 计入 matched 行的相似度阈值

constexpr int kFinePixelZeroDiff = 6;   // 精验时像素最大通道差 <= 此值视为完全一致
constexpr int kFinePixelMaxDiff = 28;   // 精验时像素最大通道差 >= 此值视为不匹配
constexpr int kMaxFineCandidates = 10;  // 精验的局部峰值个数

inline int rgbMaxDiff(QRgb a, QRgb b)
{
    const int dr = std::abs(int((a >> 16) & 0xff) - int((b >> 16) & 0xff));
    const int dg = std::abs(int((a >> 8) & 0xff) - int((b >> 8) & 0xff));
    const int db = std::abs(int(a & 0xff) - int(b & 0xff));
    return std::max({dr, dg, db});
}

// 采样某侧边栏区域在指定行范围内的背景主色（用于纵向延展时避免切片重影）
QRgb sampleEdgeColor(const QImage& img, int x0, int x1, int y)
{
    if (x1 <= x0 || y < 0 || y >= img.height())
        return 0xffffffff;
    const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    const int step = std::max(1, (x1 - x0) / 32);
    // 取首尾与中间点中出现最频繁的颜色（近似众数，避免取到边框线）
    QHash<QRgb, int> counts;
    QRgb best = line[x0];
    int bestCount = 0;
    for (int x = x0; x < x1; x += step) {
        const QRgb c = line[x] | 0xff000000;
        const int n = ++counts[c];
        if (n > bestCount) {
            bestCount = n;
            best = c;
        }
    }
    return best;
}

// 判断 [x0, x1) 在 img 中是否包含显著的非纯色内容（用于区分真正的侧边栏和仅有背景色/水平分割线的留白）
bool regionHasContent(const QImage& img, int x0, int x1)
{
    const int w = x1 - x0;
    if (w < 32 || img.height() < 16)
        return false;
    const int xStep = std::max(1, w / 24);
    const int yStep = std::max(1, img.height() / 48);
    int totalRows = 0;
    int texturedRows = 0;
    for (int y = 0; y < img.height(); y += yStep) {
        const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        ++totalRows;
        const QRgb first = line[x0];
        for (int x = x0 + xStep; x < x1; x += xStep) {
            if (rgbMaxDiff(line[x], first) > 12) {
                ++texturedRows;
                break;
            }
        }
    }
    return totalRows > 0 && texturedRows * 100 >= totalRows * 15;
}

} // namespace

ScrollStitcher::ScrollStitcher(int ignoreRight, int maxHeight)
    : m_ignoreRight(qMax(0, ignoreRight))
    , m_maxHeight(maxHeight)
{
}

double ScrollStitcher::rowProfileMad(const std::array<uint8_t, kProfileDim>& a,
                                     const std::array<uint8_t, kProfileDim>& b)
{
    int sum = 0;
    for (int i = 0; i < kProfileDim; ++i)
        sum += std::abs(int(a[size_t(i)]) - int(b[size_t(i)]));
    return double(sum) / kProfileDim;
}

double ScrollStitcher::rowProfileSim(const std::array<uint8_t, kProfileDim>& a,
                                     const std::array<uint8_t, kProfileDim>& b)
{
    const double mad = rowProfileMad(a, b);
    if (mad <= kProfileZeroMad)
        return 1.0;
    if (mad >= kProfileMaxMad)
        return 0.0;
    return (kProfileMaxMad - mad) / (kProfileMaxMad - kProfileZeroMad);
}

double ScrollStitcher::fineRowSim(const QImage& a, int ya, const QImage& b, int yb, int x0, int x1)
{
    const int w = x1 - x0;
    if (w <= 0)
        return 0.0;
    const auto* la = reinterpret_cast<const QRgb*>(a.constScanLine(ya));
    const auto* lb = reinterpret_cast<const QRgb*>(b.constScanLine(yb));
    const int step = std::max(1, w / 128);
    double sum = 0.0;
    int count = 0;
    for (int x = x0; x < x1; x += step) {
        const int d = rgbMaxDiff(la[x], lb[x]);
        if (d <= kFinePixelZeroDiff)
            sum += 1.0;
        else if (d < kFinePixelMaxDiff)
            sum += double(kFinePixelMaxDiff - d) / (kFinePixelMaxDiff - kFinePixelZeroDiff);
        ++count;
    }
    return count > 0 ? sum / count : 0.0;
}

ScrollStitcher::Rows ScrollStitcher::analyze(const QImage& img, int x0, int x1) const
{
    const int h = img.height();
    x0 = qBound(0, x0, qMax(0, img.width() - 1));
    x1 = qBound(x0 + 1, x1, img.width());
    const int w = x1 - x0;

    Rows rows;
    rows.profile.resize(size_t(h));
    rows.quantHash.resize(size_t(h));
    rows.uniform.resize(size_t(h));

    // 预计算每个桶对应的像素区间，避免内层循环重复除法
    int binStart[kProfileBins];
    int binEnd[kProfileBins];
    for (int b = 0; b < kProfileBins; ++b) {
        binStart[b] = x0 + (b * w) / kProfileBins;
        binEnd[b] = x0 + ((b + 1) * w) / kProfileBins;
        if (binEnd[b] <= binStart[b])
            binEnd[b] = std::min(x1, binStart[b] + 1);
    }

    uint8_t quantBuf[kProfileDim];
    for (int y = 0; y < h; ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        auto& prof = rows.profile[size_t(y)];

        const QRgb firstPx = line[x0];
        bool uniform = true;
        const int uStep = std::max(1, w / 256);
        for (int x = x0 + uStep; x < x1; x += uStep) {
            if (rgbMaxDiff(line[x], firstPx) > kUniformTol) {
                uniform = false;
                break;
            }
        }
        rows.uniform[size_t(y)] = uniform;

        for (int b = 0; b < kProfileBins; ++b) {
            const int s = binStart[b];
            const int e = binEnd[b];
            const int cnt = e - s;
            int sr = 0, sg = 0, sb = 0;
            for (int x = s; x < e; ++x) {
                const QRgb px = line[x];
                sr += (px >> 16) & 0xff;
                sg += (px >> 8) & 0xff;
                sb += px & 0xff;
            }
            const uint8_t mr = uint8_t(sr / cnt);
            const uint8_t mg = uint8_t(sg / cnt);
            const uint8_t mb = uint8_t(sb / cnt);
            const size_t base = size_t(b) * 3;
            prof[base] = mr;
            prof[base + 1] = mg;
            prof[base + 2] = mb;
            quantBuf[base] = mr >> 4;
            quantBuf[base + 1] = mg >> 4;
            quantBuf[base + 2] = mb >> 4;
        }
        rows.quantHash[size_t(y)] = qHashBits(quantBuf, sizeof(quantBuf));
    }
    return rows;
}

void ScrollStitcher::detectActiveColumns(const QImage& a, const QImage& b, int& x0, int& x1, bool& leftSidebar,
                                         bool& rightSidebar) const
{
    const int w = a.width();
    const int h = a.height();
    const int usableW = qMax(1, w - qMin(m_ignoreRight, w / 4));
    x0 = 0;
    x1 = usableW;
    leftSidebar = false;
    rightSidebar = false;
    if (usableW < 64 || h < 24)
        return;

    // 逐列统计两帧之间像素明显变化的行数（跳过最密采样以提高速度）
    const int yStep = std::max(1, h / 160);
    const int sampledRows = (h + yStep - 1) / yStep;
    std::vector<int> colChanged(size_t(usableW), 0);
    for (int y = 0; y < h; y += yStep) {
        const auto* la = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto* lb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < usableW; ++x) {
            if (rgbMaxDiff(la[x], lb[x]) > 8)
                ++colChanged[size_t(x)];
        }
    }

    const int minChanged = std::max(3, sampledRows / 20);
    std::vector<uint8_t> active(size_t(usableW), 0);
    for (int x = 0; x < usableW; ++x)
        active[size_t(x)] = colChanged[size_t(x)] >= minChanged ? 1 : 0;

    // 形态学闭运算：合并被空白列隔开的同一滚动内容区（如段落间/列间空白）
    const int maxGap = std::max(28, usableW / 10);
    int lastActive = -1;
    for (int x = 0; x < usableW; ++x) {
        if (active[size_t(x)]) {
            if (lastActive >= 0 && x - lastActive - 1 <= maxGap) {
                for (int k = lastActive + 1; k < x; ++k)
                    active[size_t(k)] = 1;
            }
            lastActive = x;
        }
    }

    // 找出总变化能量最大的连续活跃区间（主滚动栏）
    int bestL = 0, bestR = usableW;
    long long bestEnergy = 0;
    int cur = 0;
    while (cur < usableW) {
        if (!active[size_t(cur)]) {
            ++cur;
            continue;
        }
        int end = cur;
        long long energy = 0;
        while (end < usableW && active[size_t(end)]) {
            energy += colChanged[size_t(end)];
            ++end;
        }
        const int span = end - cur;
        if (span >= std::max(32, usableW / 8) && energy > bestEnergy) {
            bestEnergy = energy;
            bestL = cur;
            bestR = end;
        }
        cur = end;
    }

    if (bestEnergy == 0)
        return;

    // 如果活跃列明显小于整个可用宽度，锁定活跃滚动列区间
    const int span = bestR - bestL;
    if (span < usableW * 92 / 100 && span >= std::max(48, usableW / 6)) {
        // 如果活跃区右边缘在画面内部（非窗口最右侧），可能紧贴一根内部滚动条，略微内缩以防滚动条滑块干扰匹配
        int matchR = bestR;
        if (bestR < usableW - 8 && span >= 140)
            matchR = bestR - std::min(14, span / 12);
        x0 = bestL;
        x1 = matchR;
        leftSidebar = (bestL >= 32) && regionHasContent(a, 0, bestL);
        rightSidebar = (usableW - bestR >= 32) && regionHasContent(a, bestR, usableW);
    }
}

ScrollStitcher::Rows ScrollStitcher::regionRows(const Rows& all) const
{
    const size_t n = all.profile.size() - size_t(m_top) - size_t(m_bottom);
    Rows r;
    r.profile.assign(all.profile.begin() + m_top, all.profile.begin() + m_top + qsizetype(n));
    r.quantHash.assign(all.quantHash.begin() + m_top, all.quantHash.begin() + m_top + qsizetype(n));
    r.uniform.assign(all.uniform.begin() + m_top, all.uniform.begin() + m_top + qsizetype(n));
    return r;
}

void ScrollStitcher::bandsFromShift(const QImage& a, const Rows& ra, const QImage& b, const Rows& rb, int x0, int x1,
                                    int dy, int& top, int& bottom)
{
    // b 第 y 行 ≈ a 第 y+dy 行。向上滚动时交换两帧即可套用同样的判断
    if (dy < 0) {
        bandsFromShift(b, rb, a, ra, x0, x1, -dy, top, bottom);
        return;
    }
    const int h = int(ra.profile.size());
    auto scrolledTop = [&](int y) {
        if (rowProfileSim(rb.profile[size_t(y)], ra.profile[size_t(y + dy)]) < 0.72)
            return false;
        return fineRowSim(b, y, a, y + dy, x0, x1) >= 0.80;
    };
    auto scrolledBottom = [&](int z) {
        if (rowProfileSim(ra.profile[size_t(z)], rb.profile[size_t(z - dy)]) < 0.72)
            return false;
        return fineRowSim(a, z, b, z - dy, x0, x1) >= 0.80;
    };
    auto isStaticRow = [&](int y) {
        return rowProfileSim(ra.profile[size_t(y)], rb.profile[size_t(y)]) >= 0.92
            && fineRowSim(a, y, b, y, x0, x1) >= 0.95;
    };

    // 顶部：跳过静止/吸顶行、动画标题栏和纯空白行，直到第一行“有内容且确实跟着滚动”的行
    int y = 0;
    while (y < h - dy && (rb.uniform[size_t(y)] || !scrolledTop(y) || isStaticRow(y)))
        ++y;
    // 把紧贴内容、确实跟着滚动的空白行还给滚动区域（纯色吸顶栏在 y-1+dy 处与滚动内容不同色，scrolledTop 为 false）
    while (y > 0 && rb.uniform[size_t(y - 1)] && scrolledTop(y - 1))
        --y;
    top = y;

    // 底部：同理，从下往上
    int z = h - 1;
    while (z >= dy && (ra.uniform[size_t(z)] || !scrolledBottom(z) || isStaticRow(z)))
        --z;
    while (z + 1 < h && z + 1 >= dy && ra.uniform[size_t(z + 1)] && scrolledBottom(z + 1))
        ++z;
    bottom = h - 1 - z;
}

bool ScrollStitcher::locate(const QImage& frame, int frameTop, const Rows& region, const QImage& bodyImg, int bodyTop,
                            const Rows& bodyRows, int x0, int x1, int from, int to, int& pos, double* outScore,
                            bool relaxed) const
{
    const int m = int(region.profile.size());
    const int bodyH = int(bodyRows.profile.size());
    if (m < kMinInformativeRows || bodyH < kMinInformativeRows)
        return false;

    const int minOverlap = qMax(kMinInformativeRows, qMin(m / 8, 40));
    from = qMax(from, minOverlap - m);
    to = qMin(to, bodyH - minOverlap);
    if (from > to)
        return false;

    // 行的唯一性权重 = 1 / 量化哈希出现次数：压制重复边框/空行/列表模板
    QHash<size_t, int> occurrences;
    const int bodyStart = qMax(0, from);
    const int bodyEnd = qMin(bodyH, to + m);
    occurrences.reserve(m + qMax(0, bodyEnd - bodyStart));
    for (const size_t h : region.quantHash)
        ++occurrences[h];
    for (int y = bodyStart; y < bodyEnd; ++y)
        ++occurrences[bodyRows.quantHash[size_t(y)]];

    std::vector<double> regionW(static_cast<size_t>(m));
    for (int y = 0; y < m; ++y)
        regionW[size_t(y)] = 1.0 / occurrences.value(region.quantHash[size_t(y)], 1);
    std::vector<double> bodyW(static_cast<size_t>(qMax(0, bodyEnd - bodyStart)));
    for (int y = bodyStart; y < bodyEnd; ++y)
        bodyW[size_t(y - bodyStart)] = 1.0 / occurrences.value(bodyRows.quantHash[size_t(y)], 1);

    struct Eval {
        int p = 0;
        double score = 0.0;
        int matched = 0;
        int informative = 0;
        bool valid = false;
    };

    auto evalCoarse = [&](int p) -> Eval {
        Eval e;
        e.p = p;
        const int y0 = qMax(0, -p);
        const int y1 = qMin(m, bodyH - p);
        int informative = 0;
        int matched = 0;
        double total = 0.0;
        double hit = 0.0;
        for (int y = y0; y < y1; ++y) {
            if ((!region.ignore.empty() && region.ignore[size_t(y)])
                || (!bodyRows.ignore.empty() && bodyRows.ignore[size_t(p + y)]))
                continue;
            const bool bothUniform = region.uniform[size_t(y)] && bodyRows.uniform[size_t(p + y)];
            if (bothUniform && rowProfileMad(region.profile[size_t(y)], bodyRows.profile[size_t(p + y)]) <= 4.0)
                continue;
            const double w = (regionW[size_t(y)] + bodyW[size_t(p + y - bodyStart)]) * 0.5;
            const double sim = rowProfileSim(region.profile[size_t(y)], bodyRows.profile[size_t(p + y)]);
            ++informative;
            total += w;
            hit += w * sim;
            if (sim >= kRowMatchSim)
                ++matched;
        }
        if (informative < kMinInformativeRows)
            return e;
        const double score = total > 0.0 ? hit / total : 0.0;
        if (informative < kStrictBelowRows && (score < 0.88 || matched < informative - 1))
            return e;
        if (matched < kMinMatchedRows && matched < informative)
            return e;
        e.score = score;
        e.matched = matched;
        e.informative = informative;
        e.valid = true;
        return e;
    };

    // 阶段一：Coarse 扫描（大范围先 stride=2，小范围直接逐行）
    const int span = to - from + 1;
    const int coarseStride = span > 900 ? 2 : 1;
    std::vector<Eval> coarseAll;
    coarseAll.reserve(size_t(span / coarseStride + 4));
    for (int p = from; p <= to; p += coarseStride) {
        Eval e = evalCoarse(p);
        if (e.valid)
            coarseAll.push_back(e);
    }
    if (coarseAll.empty())
        return false;

    // 挑出前 kMaxFineCandidates 个间隔 >= kNeighborRows 的局部峰值用于全分辨率精验
    std::vector<Eval> ranked = coarseAll;
    std::sort(ranked.begin(), ranked.end(), [](const Eval& a, const Eval& b) {
        if (std::abs(a.score - b.score) > 1e-6)
            return a.score > b.score;
        return a.matched > b.matched;
    });

    std::vector<int> peakCenters;
    peakCenters.reserve(kMaxFineCandidates);
    for (const Eval& e : ranked) {
        bool nearExisting = false;
        for (int c : peakCenters) {
            if (std::abs(e.p - c) <= kNeighborRows) {
                nearExisting = true;
                break;
            }
        }
        if (!nearExisting) {
            peakCenters.push_back(e.p);
            if (int(peakCenters.size()) >= kMaxFineCandidates)
                break;
        }
    }

    // 阶段二：在局部峰邻域 [c - 2, c + 2] 上进行全分辨率像素精验
    auto evalFine = [&](int p) -> Eval {
        Eval e;
        e.p = p;
        if (p < from || p > to)
            return e;
        const int y0 = qMax(0, -p);
        const int y1 = qMin(m, bodyH - p);
        int informative = 0;
        int matched = 0;
        double total = 0.0;
        double hit = 0.0;
        // 大重叠区时最多均匀抽样 ~240 行，既保精度又保速度
        const int overlap = y1 - y0;
        const int rowStep = overlap > 280 ? (overlap / 200) : 1;
        for (int y = y0; y < y1; y += rowStep) {
            if ((!region.ignore.empty() && region.ignore[size_t(y)])
                || (!bodyRows.ignore.empty() && bodyRows.ignore[size_t(p + y)]))
                continue;
            const bool bothUniform = region.uniform[size_t(y)] && bodyRows.uniform[size_t(p + y)];
            if (bothUniform && rowProfileMad(region.profile[size_t(y)], bodyRows.profile[size_t(p + y)]) <= 4.0)
                continue;
            const double w = (regionW[size_t(y)] + bodyW[size_t(p + y - bodyStart)]) * 0.5;
            const double sim = fineRowSim(frame, frameTop + y, bodyImg, bodyTop + p + y, x0, x1);
            ++informative;
            total += w;
            hit += w * sim;
            if (sim >= kRowMatchSim)
                ++matched;
        }
        const int minInfo = std::max(4, kMinInformativeRows / rowStep);
        if (informative < minInfo)
            return e;
        const double score = total > 0.0 ? hit / total : 0.0;
        if (overlap < kStrictBelowRows && (score < 0.90 || matched < informative - 1))
            return e;
        e.score = score;
        e.matched = matched * rowStep;
        e.informative = informative * rowStep;
        e.valid = true;
        return e;
    };

    QHash<int, Eval> fineMap;
    Eval best;
    int bestDist = INT_MAX;
    for (int c : peakCenters) {
        const int rad = coarseStride == 1 ? 2 : 3;
        for (int p = c - rad; p <= c + rad; ++p) {
            if (p < from || p > to || fineMap.contains(p))
                continue;
            Eval e = evalFine(p);
            fineMap.insert(p, e);
            if (!e.valid)
                continue;
            const int dist = qAbs(p - m_viewTop);
            const bool tie = std::abs(e.score - best.score) <= 1e-6;
            if (!best.valid || e.score > best.score + 1e-6
                || (tie && (e.matched > best.matched || (e.matched == best.matched && dist < bestDist)))) {
                best = e;
                bestDist = dist;
            }
        }
    }

    const double sureScore = relaxed ? 0.84 : kSureScore;
    const double minMargin = relaxed ? 0.10 : kMinMargin;

    if (!best.valid || best.score < kMinScore)
        return false;
    pos = best.p;
    if (outScore)
        *outScore = best.score;
    if (best.score >= sureScore)
        return true;

    // 排除最佳位置所在的“山丘”后，计算全范围内的次优峰得分
    // 1. 先在 coarseAll 中定位最佳峰的山丘范围 [hillLo, hillHi]
    size_t peakIdx = 0;
    int minDiff = INT_MAX;
    for (size_t i = 0; i < coarseAll.size(); ++i) {
        const int d = std::abs(coarseAll[i].p - pos);
        if (d < minDiff) {
            minDiff = d;
            peakIdx = i;
        }
    }
    size_t lo = peakIdx, hi = peakIdx;
    while (lo > 0 && coarseAll[lo - 1].p >= coarseAll[lo].p - coarseStride
           && coarseAll[lo - 1].score <= coarseAll[lo].score + 1e-6)
        --lo;
    while (hi + 1 < coarseAll.size() && coarseAll[hi + 1].p <= coarseAll[hi].p + coarseStride
           && coarseAll[hi + 1].score <= coarseAll[hi].score + 1e-6)
        ++hi;
    const int hillLo = std::min(pos - kNeighborRows, coarseAll[lo].p);
    const int hillHi = std::max(pos + kNeighborRows, coarseAll[hi].p);

    double second = 0.0;
    int secondPos = 0;
    for (auto it = fineMap.cbegin(); it != fineMap.cend(); ++it) {
        const Eval& e = it.value();
        if (e.valid && (e.p < hillLo || e.p > hillHi) && e.score > second) {
            second = e.score;
            secondPos = e.p;
        }
    }
    // 对没有进入精验的远端位置，也用 coarseAll 保底检查
    for (const Eval& e : coarseAll) {
        if ((e.p < hillLo || e.p > hillHi) && !fineMap.contains(e.p) && e.score > second) {
            second = e.score;
            secondPos = e.p;
        }
    }

    if (qEnvironmentVariableIsSet("SNAPPIN_STITCH_DEBUG"))
        std::fprintf(stderr, "    locate best %d (%.3f) second %d (%.3f) range [%d,%d] cols [%d,%d)\n", pos,
                     best.score, secondPos, second, from, to, x0, x1);
    return best.score - second >= minMargin;
}

bool ScrollStitcher::framesNearlySame(const Rows& a, const Rows& b, int bodyOffset) const
{
    const int m = int(a.profile.size());
    if (bodyOffset < 0 || bodyOffset + m > int(b.profile.size()))
        return false;
    int informative = 0;
    int diffRows = 0;
    for (int y = 0; y < m; ++y) {
        const double mad = rowProfileMad(a.profile[size_t(y)], b.profile[size_t(bodyOffset + y)]);
        if (a.uniform[size_t(y)] && b.uniform[size_t(bodyOffset + y)] && mad <= 2.0)
            continue;
        ++informative;
        if (mad > 1.8)
            ++diffRows;
    }
    if (informative == 0)
        return true;
    // 允许极少量行有光标闪烁/小图标动画，但如果绝大多数行未动，还需确认不是微小滚动
    return diffRows == 0;
}

void ScrollStitcher::place(const QImage& frame, const Rows& region, int pos)
{
    const int m = int(region.profile.size());
    const int bodyH = m_body.height();
    const int above = qMax(0, -pos);            // 需要接到上面的行数
    const int below = qMax(0, pos + m - bodyH); // 需要接到下面的行数
    if (above == 0 && below == 0) {
        m_viewTop = pos;
        return;
    }

    const int newH = bodyH + above + below;
    const int w = m_body.width();
    QImage out(w, newH, QImage::Format_RGB32);
    const auto bpl = size_t(out.bytesPerLine());

    // 拷贝新行；如果存在已识别的静止侧边栏，则只在活跃滚动列拷贝新内容，侧边栏延展纯色背景以避免重复切片
    auto copyBand = [&](int dstY, int srcY, int rows) {
        if (rows <= 0)
            return;
        if (!m_hasLeftSidebar && !m_hasRightSidebar) {
            std::memcpy(out.scanLine(dstY), frame.constScanLine(srcY), bpl * size_t(rows));
            return;
        }
        const int leftEnd = m_hasLeftSidebar ? m_activeLeft : 0;
        const int rightStart = m_hasRightSidebar ? m_activeRight : w;
        for (int i = 0; i < rows; ++i) {
            auto* dst = reinterpret_cast<QRgb*>(out.scanLine(dstY + i));
            const auto* src = reinterpret_cast<const QRgb*>(frame.constScanLine(srcY + i));
            if (leftEnd > 0)
                std::fill(dst, dst + leftEnd, m_leftSidebarFill);
            if (rightStart > leftEnd)
                std::memcpy(dst + leftEnd, src + leftEnd, size_t(rightStart - leftEnd) * sizeof(QRgb));
            if (rightStart < w)
                std::fill(dst + rightStart, dst + w, m_rightSidebarFill);
        }
    };

    if (above)
        copyBand(0, m_top, above);
    std::memcpy(out.scanLine(above), m_body.constBits(), bpl * size_t(bodyH));
    if (below)
        copyBand(above + bodyH, m_top + m - below, below);
    m_body = std::move(out);

    auto spliceVec = [&](auto& dstVec, const auto& srcVec) {
        using Vec = std::decay_t<decltype(dstVec)>;
        Vec merged;
        merged.reserve(size_t(above) + dstVec.size() + size_t(below));
        merged.insert(merged.end(), srcVec.begin(), srcVec.begin() + above);
        merged.insert(merged.end(), dstVec.begin(), dstVec.end());
        merged.insert(merged.end(), srcVec.end() - below, srcVec.end());
        dstVec = std::move(merged);
    };
    spliceVec(m_bodyRows.profile, region.profile);
    spliceVec(m_bodyRows.quantHash, region.quantHash);
    spliceVec(m_bodyRows.uniform, region.uniform);

    m_viewTop = pos + above;
}

bool ScrollStitcher::snapToBody(const QImage& frame, const Rows& region, int predPos, int& snappedPos) const
{
    const int m = int(region.profile.size());
    const int bodyH = m_body.height();
    const int minOverlap = qMax(kMinInformativeRows, qMin(m / 8, 40));
    const int lo = qMax(minOverlap - m, predPos - 6);
    const int hi = qMin(bodyH - minOverlap, predPos + 6);
    if (lo > hi)
        return false;

    double bestScore = 0.0;
    int bestP = predPos;
    int bestDist = INT_MAX;
    bool found = false;

    for (int p = lo; p <= hi; ++p) {
        const int y0 = qMax(0, -p);
        const int y1 = qMin(m, bodyH - p);
        const int overlap = y1 - y0;
        if (overlap < minOverlap)
            continue;
        const int rowStep = overlap > 240 ? (overlap / 160) : 1;
        int informative = 0;
        int matched = 0;
        double sumSim = 0.0;
        for (int y = y0; y < y1; y += rowStep) {
            const bool bothUniform = region.uniform[size_t(y)] && m_bodyRows.uniform[size_t(p + y)];
            if (bothUniform && rowProfileMad(region.profile[size_t(y)], m_bodyRows.profile[size_t(p + y)]) <= 4.0)
                continue;
            const double sim = fineRowSim(frame, m_top + y, m_body, p + y, m_activeLeft, m_activeRight);
            ++informative;
            sumSim += sim;
            if (sim >= kRowMatchSim)
                ++matched;
        }
        const int minInfo = std::max(4, kMinInformativeRows / rowStep);
        if (informative < minInfo)
            continue;
        const double score = sumSim / informative;
        if (score < 0.72 || matched * 2 < informative)
            continue;
        const int dist = std::abs(p - predPos);
        if (!found || score > bestScore + 1e-6 || (std::abs(score - bestScore) <= 1e-6 && dist < bestDist)) {
            found = true;
            bestScore = score;
            bestP = p;
            bestDist = dist;
        }
    }
    if (!found)
        return false;
    snappedPos = bestP;
    return true;
}

ScrollStitcher::Result ScrollStitcher::commitInitial(const QImage& frame)
{
    const int h = frame.height();
    int x0 = 0, x1 = qMax(1, frame.width() - qMin(m_ignoreRight, frame.width() / 4));
    bool leftBar = false, rightBar = false;
    detectActiveColumns(m_first, frame, x0, x1, leftBar, rightBar);

    const Rows firstRows = analyze(m_first, x0, x1);
    const Rows rows = analyze(frame, x0, x1);
    if (framesNearlySame(rows, firstRows, 0))
        return Result::Unchanged;

    m_top = m_bottom = 0;
    m_viewTop = 0;

    // 两帧同位置几乎完全相同的行（静止的标题栏等）只在位移 0 处吻合，不参与初始位移搜索
    Rows moving = rows;
    Rows firstMoving = firstRows;
    moving.ignore.resize(size_t(h));
    for (int y = 0; y < h; ++y)
        moving.ignore[size_t(y)] = rowProfileMad(rows.profile[size_t(y)], firstRows.profile[size_t(y)]) <= 2.0
            && fineRowSim(frame, y, m_first, y, x0, x1) >= 0.96;
    firstMoving.ignore = moving.ignore;

    int shift = 0;
    const bool located = locate(frame, 0, moving, m_first, 0, firstMoving, x0, x1, -h + 1, h - 1, shift);
    if (!located)
        return Result::NoMatch;
    if (shift == 0)
        return Result::Unchanged; // 只有原地变化（动画、悬停高亮），还没滚动

    // 划出首尾固定区域后在滚动区域内重新验证位移，最多迭代 3 轮直至收敛
    int top = 0, bottom = 0, pos = 0;
    Rows region;
    Rows bodyInitRows;
    QImage bodyInit;
    for (int round = 0;; ++round) {
        bandsFromShift(m_first, firstRows, frame, rows, x0, x1, shift, top, bottom);
        if (h - top - bottom < kMinChangedRows || round == 3) {
            m_top = m_bottom = 0;
            return Result::NoMatch;
        }
        m_top = top;
        m_bottom = bottom;
        bodyInit = m_first.copy(0, top, m_first.width(), h - top - bottom);
        bodyInitRows = regionRows(firstRows);
        region = regionRows(rows);
        const int m = int(region.profile.size());
        if (!locate(frame, top, region, bodyInit, 0, bodyInitRows, x0, x1, -m, m, pos) || pos == 0) {
            m_top = m_bottom = 0;
            return Result::NoMatch;
        }
        if (std::abs(pos - shift) <= 2 || round == 2)
            break;
        shift = pos;
    }

    m_activeLeft = x0;
    m_activeRight = x1;
    m_hasLeftSidebar = leftBar;
    m_hasRightSidebar = rightBar;
    if (m_hasLeftSidebar)
        m_leftSidebarFill = sampleEdgeColor(m_first, 0, m_activeLeft, h - bottom - 1);
    if (m_hasRightSidebar)
        m_rightSidebarFill = sampleEdgeColor(m_first, m_activeRight, m_first.width(), h - bottom - 1);

    m_body = std::move(bodyInit);
    m_bodyRows = std::move(bodyInitRows);
    m_header = m_first.copy(0, 0, m_first.width(), top);
    m_footer = m_first.copy(0, m_first.height() - bottom, m_first.width(), bottom);
    m_started = true;
    m_pendingFrame = QImage();
    m_initNoMatchCount = 0;
    m_lastScroll = pos;
    place(frame, region, pos);
    m_prevFrame = frame;
    m_prevRegionRows = std::move(region);
    m_prevPos = m_viewTop;
    ++m_stitchedFrames;
    return pos == 0 ? Result::Moved : Result::Appended;
}

void ScrollStitcher::finalize()
{
    if (!m_started && !m_pendingFrame.isNull()) {
        const QImage pending = m_pendingFrame;
        m_pendingFrame = QImage();
        commitInitial(pending);
    }
}

ScrollStitcher::Result ScrollStitcher::add(const QImage& frameIn)
{
    // 全部按物理像素处理：带缩放比的图（如 125% 屏幕截图）在合成时会被 QPainter 按逻辑尺寸缩小
    QImage frame = frameIn.convertToFormat(QImage::Format_RGB32);
    frame.setDevicePixelRatio(1.0);

    if (m_first.isNull()) {
        m_first = frame;
        m_activeLeft = 0;
        m_activeRight = qMax(1, frame.width() - qMin(m_ignoreRight, frame.width() / 4));
        m_stitchedFrames = 1;
        return Result::First;
    }
    if (frame.size() != m_first.size())
        return Result::NoMatch;

    if (!m_started) {
        if (!m_streamMode)
            return commitInitial(frame);

        // 连续录帧模式：先粗测与首帧位移；若位移太小则暂存为待提交帧，待滚出足够距离再锁定吸顶/侧边栏
        const int h = frame.height();
        const int warmupPx = qBound(24, h / 10, 48);
        int x0 = 0, x1 = qMax(1, frame.width() - qMin(m_ignoreRight, frame.width() / 4));
        bool leftBar = false, rightBar = false;
        detectActiveColumns(m_first, frame, x0, x1, leftBar, rightBar);
        const Rows firstRows = analyze(m_first, x0, x1);
        const Rows rows = analyze(frame, x0, x1);
        if (framesNearlySame(rows, firstRows, 0))
            return Result::Unchanged;

        Rows moving = rows;
        Rows firstMoving = firstRows;
        moving.ignore.resize(size_t(h));
        for (int y = 0; y < h; ++y)
            moving.ignore[size_t(y)] = rowProfileMad(rows.profile[size_t(y)], firstRows.profile[size_t(y)]) <= 2.0
                && fineRowSim(frame, y, m_first, y, x0, x1) >= 0.96;
        firstMoving.ignore = moving.ignore;

        int shift = 0;
        const bool located = locate(frame, 0, moving, m_first, 0, firstMoving, x0, x1, -h + 1, h - 1, shift);
        if (!located) {
            // 突然加速滚离了首帧：先提交已缓存的过渡帧，再走常规桥接路径
            if (!m_pendingFrame.isNull()) {
                const QImage pending = m_pendingFrame;
                m_pendingFrame = QImage();
                if (commitInitial(pending) == Result::Appended)
                    return add(frame);
            }
            // 尚未开始拼接时出现失配（通常是遮罩淡出/窗口重新获焦导致首帧脏了）：自动重锚首帧，不误报“滚动过快”
            if (++m_initNoMatchCount >= 2) {
                m_first = frame;
                m_initNoMatchCount = 0;
                return Result::First;
            }
            return Result::Unchanged;
        }
        m_initNoMatchCount = 0;
        if (shift == 0)
            return Result::Unchanged;
        if (std::abs(shift) < warmupPx) {
            m_pendingFrame = frame;
            return Result::Unchanged;
        }
        const Result initRes = commitInitial(frame);
        return initRes == Result::NoMatch ? Result::Unchanged : initRes;
    }

    const Rows rows = analyze(frame, m_activeLeft, m_activeRight);
    const Rows region = regionRows(rows);
    const int m = int(region.profile.size());

    // 与上一帧或当前位置几乎相同：没有滚动
    if ((!m_prevRegionRows.profile.empty() && framesNearlySame(region, m_prevRegionRows, 0))
        || framesNearlySame(region, m_bodyRows, m_viewTop))
        return Result::Unchanged;

    int pos = 0;
    bool found = false;

    // 优先使用连续帧桥接跟踪：相邻帧重叠率极高（70%~95%），快滑时也稳，再向 m_body 精验对齐以消除累积漂移
    if (!m_prevFrame.isNull() && !m_prevRegionRows.profile.empty()) {
        const int maxBridge = qMax(kMinInformativeRows, m * 85 / 100);
        int dy = 0;
        double bridgeScore = 0.0;
        if (locate(frame, m_top, region, m_prevFrame, m_top, m_prevRegionRows, m_activeLeft, m_activeRight,
                   -maxBridge, maxBridge, dy, &bridgeScore, true)) {
            if (dy == 0)
                return Result::Unchanged;
            const int predPos = m_prevPos + dy;
            int snapped = predPos;
            if (snapToBody(frame, region, predPos, snapped)) {
                pos = snapped;
                found = true;
            } else if (bridgeScore >= 0.85) {
                pos = predPos;
                found = true;
            }
        }
    }

    // 桥接未命中时，回退到 m_body 局部 + 全局搜索（例如滚得太快后往回滚重新接上）
    if (!found) {
        if (locate(frame, m_top, region, m_body, 0, m_bodyRows, m_activeLeft, m_activeRight, m_viewTop - m,
                   m_viewTop + m, pos)
            || locate(frame, m_top, region, m_body, 0, m_bodyRows, m_activeLeft, m_activeRight, -m,
                      int(m_bodyRows.profile.size()), pos)) {
            found = true;
        }
    }

    if (!found)
        return Result::NoMatch;

    if (pos == m_viewTop) {
        m_prevFrame = frame;
        m_prevRegionRows = region;
        m_prevPos = pos;
        return Result::Unchanged;
    }

    const int bodyH = m_body.height();
    const int grow = qMax(0, -pos) + qMax(0, pos + m - bodyH);
    if (m_top + bodyH + grow + m_bottom > m_maxHeight)
        return Result::Full;

    m_lastScroll = pos - m_viewTop;
    place(frame, region, pos);
    m_prevFrame = frame;
    m_prevRegionRows = region;
    m_prevPos = m_viewTop;
    ++m_stitchedFrames;
    return grow > 0 ? Result::Appended : Result::Moved;
}

int ScrollStitcher::resultHeight() const
{
    return m_started ? m_header.height() + m_body.height() + m_footer.height() : m_first.height();
}

QImage ScrollStitcher::result() const
{
    return resultPart(0, resultHeight());
}

QImage ScrollStitcher::resultPart(int y, int height) const
{
    if (!m_started)
        return m_first.copy(0, y, m_first.width(), height);
    y = qBound(0, y, resultHeight());
    height = qBound(0, height, resultHeight() - y);
    QImage out(m_body.width(), height, QImage::Format_RGB32);
    QPainter p(&out);
    p.translate(0, -y);
    p.drawImage(0, 0, m_header);
    p.drawImage(0, m_header.height(), m_body);
    p.drawImage(0, m_header.height() + m_body.height(), m_footer);
    return out;
}

QRect ScrollStitcher::currentView() const
{
    if (!m_started)
        return m_first.rect();
    return QRect(0, m_header.height() + m_viewTop, m_body.width(), m_first.height() - m_top - m_bottom);
}

QRect ScrollStitcher::activeRegion() const
{
    if (m_first.isNull())
        return {};
    if (!m_started)
        return QRect(m_activeLeft, 0, qMax(1, m_activeRight - m_activeLeft), m_first.height());
    return QRect(m_activeLeft, m_top, qMax(1, m_activeRight - m_activeLeft), m_first.height() - m_top - m_bottom);
}
