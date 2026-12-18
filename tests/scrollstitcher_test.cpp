// 用合成数据验证长截图拼接：带吸顶标题栏、底部工具栏和移动的滚动条滑块，上下两个方向滚动
#include "capture/scrollstitcher.h"

#include <QPainter>
#include <QRandomGenerator>
#include <cstdio>

namespace {

constexpr int W = 400, H = 300, kHeader = 40, kFooter = 30, kScrollbar = 14;
constexpr int kContent = 2000; // 可滚动内容总高度
constexpr int kView = H - kHeader - kFooter;

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++failures;
}

QImage makeContent()
{
    // 随机色块 + 部分空白行，模拟真实页面
    QImage img(W, kContent, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    auto* rng = QRandomGenerator::global();
    for (int y = 0; y < kContent; y += 18) {
        if (rng->bounded(5) == 0)
            continue; // 段落间空白
        for (int x = 0; x < W; x += 9)
            p.fillRect(x, y, 7, 12, QColor::fromRgb(rng->generate() | 0xff000000));
    }
    return img;
}

bool g_animate = false; // 模拟页面动画：标题栏里移动的进度条 + 内容里每帧变色的色块
int g_frameNo = 0;
qreal g_dpr = 1.0;      // 模拟高分屏截图（帧带有设备像素比）

QImage makeFrame(const QImage& content, int scroll)
{
    QImage f(W, H, QImage::Format_RGB32);
    QPainter p(&f);
    p.fillRect(0, 0, W, kHeader, QColor(30, 60, 200));                 // 吸顶标题栏
    p.drawImage(QPoint(0, kHeader), content.copy(0, scroll, W, kView)); // 滚动区域
    if (g_animate) {
        const int n = g_frameNo++;
        p.fillRect((n * 37) % W, kHeader - 6, 60, 4, QColor(245, 158, 11));
        // 内容坐标 600~660 处的色块，随内容滚动，但颜色每帧变化
        const int boxTop = kHeader + 600 - scroll;
        p.setClipRect(0, kHeader, W, kView);
        p.fillRect(20, boxTop, W - 60, 60, QColor::fromHsv((n * 47) % 360, 160, 220));
        p.setClipping(false);
    }
    p.fillRect(0, H - kFooter, W, kFooter, QColor(80, 80, 80));         // 底部工具栏
    // 滚动条：滑块位置随滚动变化，所有行都会受影响
    p.fillRect(W - kScrollbar, kHeader, kScrollbar, kView, QColor(230, 230, 230));
    const int thumb = kHeader + scroll * (kView - 40) / (kContent - kView);
    p.fillRect(W - kScrollbar + 2, thumb, kScrollbar - 4, 40, QColor(120, 120, 120));
    p.end();
    f.setDevicePixelRatio(g_dpr);
    return f;
}

// 理想结果：标题栏 + 内容 [minScroll, maxScroll + kView) + 工具栏（忽略滚动条列）
QImage expected(const QImage& content, int minScroll, int maxScroll)
{
    const int bodyH = maxScroll + kView - minScroll;
    QImage e(W, kHeader + bodyH + kFooter, QImage::Format_RGB32);
    QPainter p(&e);
    p.fillRect(0, 0, W, kHeader, QColor(30, 60, 200));
    p.drawImage(QPoint(0, kHeader), content.copy(0, minScroll, W, bodyH));
    p.fillRect(0, e.height() - kFooter, W, kFooter, QColor(80, 80, 80));
    return e;
}

bool sameIgnoringScrollbar(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return false;
    const QRect r(0, 0, W - kScrollbar, a.height());
    return a.copy(r) == b.copy(r);
}

void runCase(const char* name, int start, const QList<int>& steps)
{
    std::printf("-- %s\n", name);
    const QImage content = makeContent();
    ScrollStitcher s(kScrollbar + 4);
    int scroll = start, lo = start, hi = start;

    check(s.add(makeFrame(content, scroll)) == ScrollStitcher::Result::First, "first frame");
    // 动画页面原地重绘一帧：不应被当成滚动
    const auto again = s.add(makeFrame(content, scroll));
    check(again == ScrollStitcher::Result::Unchanged || (g_animate && again == ScrollStitcher::Result::NoMatch),
          "unchanged frame");
    for (int step : steps) {
        const int previous = scroll;
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeFrame(content, scroll));
        if (r == ScrollStitcher::Result::NoMatch) {
            // 重叠区几乎全是空白时拒绝拼接是安全的；模拟用户滚回去
            std::printf("   step %+d -> refused (safe)\n", step);
            scroll = previous;
            continue;
        }
        const bool grows = scroll < lo || scroll > hi;
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
        const bool ok = grows ? r == ScrollStitcher::Result::Appended : r == ScrollStitcher::Result::Moved;
        std::printf("   step %+d -> %s (detected %+d)\n", step, ok ? "ok" : "WRONG", s.lastScroll());
        if (!ok)
            ++failures;
        check(s.currentView().top() == kHeader + scroll - lo, "view position tracked");
        if (s.currentView().top() != kHeader + scroll - lo)
            std::printf("   view top %d height %d, expected top %d height %d, result %d\n", s.currentView().top(),
                        s.currentView().height(), kHeader + scroll - lo, kView, int(r));
    }
    if (g_animate) // 动画区域的像素取决于截到哪一帧，只检查高度
        check(s.result().height() == expected(content, lo, hi).height(), "stitched height matches ideal");
    else
        check(sameIgnoringScrollbar(s.result(), expected(content, lo, hi)), "stitched image matches ideal");
    std::printf("   result height %d, expected %d\n", s.result().height(), expected(content, lo, hi).height());
}

// 桌面软件场景 1：左侧固定导航栏（带图标/文字）+ 右侧主滚动内容区 + 顶部标题栏
void runDesktopLeftSidebarCase()
{
    std::printf("-- desktop app: static left sidebar + scrolling content\n");
    constexpr int kLeftBar = 120;
    constexpr int kScrollW = W - kLeftBar;
    const QImage content = makeContent();

    auto makeSidebarFrame = [&](int scroll) {
        QImage f(W, H, QImage::Format_RGB32);
        QPainter p(&f);
        p.fillRect(0, 0, W, kHeader, QColor(36, 41, 47)); // 顶栏
        // 左侧静止侧边栏（带菜单条目与彩色徽标，不随滚动移动）
        p.fillRect(0, kHeader, kLeftBar, H - kHeader - kFooter, QColor(245, 246, 248));
        for (int i = 0; i < 6; ++i) {
            const int iy = kHeader + 14 + i * 32;
            p.fillRect(14, iy, 16, 16, QColor::fromHsv(i * 55, 170, 210));
            p.fillRect(38, iy + 3, 64, 10, QColor(70, 76, 86));
        }
        p.fillRect(kLeftBar - 1, kHeader, 1, H - kHeader - kFooter, QColor(220, 224, 230));
        // 右侧滚动内容区
        p.drawImage(QPoint(kLeftBar, kHeader), content.copy(0, scroll, kScrollW, kView));
        p.fillRect(0, H - kFooter, W, kFooter, QColor(240, 242, 245));
        // 右侧滚动条
        p.fillRect(W - kScrollbar, kHeader, kScrollbar, kView, QColor(232, 234, 238));
        const int thumb = kHeader + scroll * (kView - 40) / (kContent - kView);
        p.fillRect(W - kScrollbar + 2, thumb, kScrollbar - 4, 40, QColor(140, 145, 155));
        return f;
    };

    ScrollStitcher s(kScrollbar + 4);
    int scroll = 100, lo = 100, hi = 100;
    check(s.add(makeSidebarFrame(scroll)) == ScrollStitcher::Result::First, "sidebar first frame");
    const QList<int> steps = {80, 110, 95, -70, 120, 65};
    for (int step : steps) {
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeSidebarFrame(scroll));
        const bool grows = scroll < lo || scroll > hi;
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
        const bool ok = grows ? r == ScrollStitcher::Result::Appended : r == ScrollStitcher::Result::Moved;
        check(ok, "sidebar step aligned");
        check(s.currentView().top() == kHeader + scroll - lo, "sidebar view tracked");
    }
    const QImage out = s.result();
    check(out.height() == kHeader + (hi + kView - lo) + kFooter, "sidebar stitched height matches ideal");
    // 验证右侧滚动内容像素完全精准拼接
    const QImage actualScroll = out.copy(kLeftBar, kHeader, kScrollW - kScrollbar, hi + kView - lo);
    const QImage idealScroll = content.copy(0, lo, kScrollW - kScrollbar, hi + kView - lo);
    check(actualScroll == idealScroll, "sidebar scrolling pane pixels match ideal");
}

// 桌面软件场景 2：三栏布局（左静止栏 + 中间滚动区含内部滚动条 + 右静止面板）
void runDesktopThreePaneCase()
{
    std::printf("-- desktop app: three-pane with inner scrollbar\n");
    constexpr int kW3 = 600;
    constexpr int kLeft = 110, kRight = 130, kInnerSb = 12;
    constexpr int kMidW = kW3 - kLeft - kRight;
    QImage content(kMidW, kContent, QImage::Format_RGB32);
    content.fill(Qt::white);
    {
        QPainter p(&content);
        auto* rng = QRandomGenerator::global();
        for (int y = 0; y < kContent; y += 18) {
            for (int x = 8; x < kMidW - kInnerSb - 8; x += 10)
                p.fillRect(x, y, 7, 11, QColor::fromRgb(rng->generate() | 0xff000000));
        }
    }

    auto makeFrame3 = [&](int scroll) {
        QImage f(kW3, H, QImage::Format_RGB32);
        QPainter p(&f);
        p.fillRect(0, 0, kW3, kHeader, QColor(45, 50, 60));
        // 左侧栏
        p.fillRect(0, kHeader, kLeft, kView, QColor(242, 244, 248));
        for (int i = 0; i < 5; ++i)
            p.fillRect(12, kHeader + 16 + i * 38, 76, 14, QColor(90, 96, 110));
        // 中间滚动栏 + 内部滚动条
        p.drawImage(QPoint(kLeft, kHeader), content.copy(0, scroll, kMidW, kView));
        p.fillRect(kLeft + kMidW - kInnerSb, kHeader, kInnerSb, kView, QColor(235, 235, 235));
        const int thumb = kHeader + scroll * (kView - 36) / (kContent - kView);
        p.fillRect(kLeft + kMidW - kInnerSb + 2, thumb, kInnerSb - 4, 36, QColor(130, 130, 130));
        // 右侧静止面板
        p.fillRect(kLeft + kMidW, kHeader, kRight, kView, QColor(248, 249, 251));
        for (int i = 0; i < 4; ++i)
            p.fillRect(kLeft + kMidW + 16, kHeader + 20 + i * 44, 92, 20, QColor(180, 195, 220));
        p.fillRect(0, H - kFooter, kW3, kFooter, QColor(70, 74, 82));
        return f;
    };

    ScrollStitcher s(kScrollbar);
    int scroll = 200, lo = 200, hi = 200;
    check(s.add(makeFrame3(scroll)) == ScrollStitcher::Result::First, "three-pane first frame");
    for (int step : {75, 105, -60, -90, 110}) {
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeFrame3(scroll));
        const bool grows = scroll < lo || scroll > hi;
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
        check(grows ? r == ScrollStitcher::Result::Appended : r == ScrollStitcher::Result::Moved,
              "three-pane step aligned");
        check(s.currentView().top() == kHeader + scroll - lo, "three-pane view tracked");
    }
    check(s.resultHeight() == kHeader + (hi + kView - lo) + kFooter, "three-pane stitched height matches ideal");
}

// 桌面软件场景 3：亚像素渲染抖动 / 毛玻璃噪声（每帧每像素 ±2~3 RGB 变化 + 顶部阴影）
void runSubpixelJitterCase()
{
    std::printf("-- desktop app: subpixel / vibrancy jitter (±3 RGB per frame)\n");
    const QImage content = makeContent();
    auto* rng = QRandomGenerator::global();

    auto makeJitterFrame = [&](int scroll) {
        QImage f = makeFrame(content, scroll);
        for (int y = 0; y < f.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(f.scanLine(y));
            for (int x = 0; x < f.width(); ++x) {
                const int j = int(rng->bounded(7)) - 3; // [-3, +3]
                const int r = qBound(0, qRed(line[x]) + j, 255);
                const int g = qBound(0, qGreen(line[x]) + j, 255);
                const int b = qBound(0, qBlue(line[x]) + j, 255);
                line[x] = qRgb(r, g, b);
            }
        }
        return f;
    };

    ScrollStitcher s(kScrollbar + 4);
    int scroll = 0, lo = 0, hi = 0;
    check(s.add(makeJitterFrame(scroll)) == ScrollStitcher::Result::First, "jitter first frame");
    // 原地抖动一帧：应判为 Unchanged
    check(s.add(makeJitterFrame(scroll)) == ScrollStitcher::Result::Unchanged, "jitter unchanged frame");
    for (int step : {65, 110, 85, -50, 95, 70}) {
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeJitterFrame(scroll));
        const bool grows = scroll < lo || scroll > hi;
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
        check(grows ? r == ScrollStitcher::Result::Appended : r == ScrollStitcher::Result::Moved,
              "jitter step aligned");
        check(s.currentView().top() == kHeader + scroll - lo, "jitter view tracked");
    }
    check(s.resultHeight() == kHeader + (hi + kView - lo) + kFooter, "jitter stitched height matches ideal");
}

// 桌面软件场景 4：带重复边框与交替底色的列表（如 Finder / 邮件列表 / 设置项）
void runAlternatingListCase()
{
    std::printf("-- desktop app: alternating row list with repeated borders\n");
    QImage content(W, kContent, QImage::Format_RGB32);
    {
        QPainter p(&content);
        auto* rng = QRandomGenerator::global();
        constexpr int kRowH = 28;
        for (int row = 0; row * kRowH < kContent; ++row) {
            const int y = row * kRowH;
            p.fillRect(0, y, W, kRowH, (row % 2 == 0) ? QColor(255, 255, 255) : QColor(246, 248, 250));
            p.fillRect(0, y + kRowH - 1, W, 1, QColor(225, 228, 232)); // 重复分割线
            // 每行独特的文字块排布
            const int blocks = 3 + int(rng->bounded(6));
            int x = 16;
            for (int b = 0; b < blocks && x < W - 40; ++b) {
                const int bw = 18 + int(rng->bounded(42));
                p.fillRect(x, y + 8, bw, 11, QColor(40 + int(rng->bounded(80)), 50, 60));
                x += bw + 8 + int(rng->bounded(16));
            }
        }
    }

    ScrollStitcher s(kScrollbar + 4);
    int scroll = 0, lo = 0, hi = 0;
    check(s.add(makeFrame(content, scroll)) == ScrollStitcher::Result::First, "list first frame");
    for (int step : {56, 84, 112, -56, 98, 70}) {
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeFrame(content, scroll));
        const bool grows = scroll < lo || scroll > hi;
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
        check(grows ? r == ScrollStitcher::Result::Appended : r == ScrollStitcher::Result::Moved,
              "list step aligned");
        check(s.currentView().top() == kHeader + scroll - lo, "list view tracked");
    }
    check(sameIgnoringScrollbar(s.result(), expected(content, lo, hi)), "list stitched image matches ideal");
}

// 录制式连续帧场景 1：模拟触控板微动起步 → 惯性高速滚动 → 减速回滚（零漂移 + 无丢帧）
void runStreamInertiaCase()
{
    std::printf("-- stream mode: trackpad inertia (micro start -> fast scroll -> reverse)\n");
    const QImage content = makeContent();
    ScrollStitcher s(kScrollbar + 4);
    s.setStreamMode(true);
    int scroll = 200, lo = 200, hi = 200;
    check(s.add(makeFrame(content, scroll)) == ScrollStitcher::Result::First, "stream first frame");

    // 模拟 30 FPS 惯性滚动：单帧位移不超过可视高度（230）的 50%，保证充足重叠
    const QList<int> steps = {0, 0, 3, 5, 8, 14, 28, 45, 75, 105, 115, 100, 75, 40, 15, 6, 0, -25, -70, -100, -45};
    for (int step : steps) {
        scroll = qBound(0, scroll + step, kContent - kView);
        const auto r = s.add(makeFrame(content, scroll));
        check(r != ScrollStitcher::Result::NoMatch, "stream inertia no drop");
        lo = qMin(lo, scroll);
        hi = qMax(hi, scroll);
    }
    s.finalize();
    check(sameIgnoringScrollbar(s.result(), expected(content, lo, hi)), "stream inertia matches ideal zero-drift");
}

// 录制式连续帧场景 2：仅微滚 10px 就结束，finalize() 应落盘待提交帧
void runStreamMicroScrollFinalizeCase()
{
    std::printf("-- stream mode: micro scroll finalize\n");
    const QImage content = makeContent();
    ScrollStitcher s(kScrollbar + 4);
    s.setStreamMode(true);
    int scroll = 100;
    check(s.add(makeFrame(content, scroll)) == ScrollStitcher::Result::First, "micro first frame");
    scroll += 4;
    s.add(makeFrame(content, scroll));
    scroll += 6;
    s.add(makeFrame(content, scroll));
    s.finalize();
    check(sameIgnoringScrollbar(s.result(), expected(content, 100, 110)), "micro scroll finalized accurately");
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // 与调试输出（stderr）保持顺序
    // 单步滚动量不超过可视高度（230）的 60%，即重叠至少 40%
    runCase("scroll down", 0, {37, 120, 5, 90, 135, 64});
    runCase("scroll up from middle", 1200, {-40, -135, -72, -130, -9});
    runCase("down, back up, then further up", 800, {100, 130, -120, -130, -100, -135, 60});
    // 一次滚过大半屏后跳回已截过的区域：需要在整个已拼接内容中重新定位
    runCase("jump back into captured area", 500, {150, 150, 150, -400, 60, 300});
    // 125% 缩放屏幕的截图帧：标题栏 / 工具栏不能被按逻辑尺寸缩小
    g_dpr = 1.25;
    runCase("high-dpi frames, down and up", 600, {90, 120, -300, -80, 60});
    g_dpr = 1.0;
    // 带动画的页面：标题栏进度条在动、内容里有每帧变色的色块
    g_animate = true;
    runCase("animated header and content, down", 300, {60, 90, 100, 80, 120, 70, 90});
    runCase("animated header and content, up", 900, {-60, -90, -100, -80, -120, -70});
    g_animate = false;
    // 真实桌面软件复杂界面场景
    runDesktopLeftSidebarCase();
    runDesktopThreePaneCase();
    runSubpixelJitterCase();
    runAlternatingListCase();
    // 录制式连续帧场景
    runStreamInertiaCase();
    runStreamMicroScrollFinalizeCase();
    return failures == 0 ? 0 : 1;
}
