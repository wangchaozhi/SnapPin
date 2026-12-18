#include "scrollcapture.h"

#include "platform/platform.h"
#include "toolicons.h"

#include <QDir>
#include <QFile>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHashFunctions>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QStyleHints>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr int kIntervalMs = 50;
constexpr int kStillMs = 250;     // 只有局部变化（动画、光标闪烁）时，静止这么久才算停稳
constexpr int kNoMotionMs = 400;  // 重放后这么久都没有滚动：已到顶/到底，或程序不响应
constexpr int kStuckMs = 3000;    // 滚动开始后迟迟停不下来时的兜底
constexpr int kWheelNotch = 120;  // 一格滚轮
constexpr int kMinReplayStep = 30;
constexpr int kFrameMargin = 3;     // 边框画在选区外，不会被截进去
constexpr int kScrollbarIgnore = 24; // 逻辑像素：右侧滚动条区域不参与匹配
constexpr int kPreviewW = 164;
constexpr int kPreviewH = 300;
constexpr int kPanelShadow = 10;
constexpr int kPanelRadius = 12;

const Qt::WindowFlags kOverlayFlags =
    Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus;

} // namespace

namespace {

inline int pixelMaxDiff(QRgb a, QRgb b)
{
    const int dr = std::abs(int((a >> 16) & 0xff) - int((b >> 16) & 0xff));
    const int dg = std::abs(int((a >> 8) & 0xff) - int((b >> 8) & 0xff));
    const int db = std::abs(int(a & 0xff) - int(b & 0xff));
    return std::max({dr, dg, db});
}

template <size_t N>
double sigRowMad(const std::array<uint8_t, N>& a, const std::array<uint8_t, N>& b)
{
    int sum = 0;
    for (size_t i = 0; i < N; ++i)
        sum += std::abs(int(a[i]) - int(b[i]));
    return double(sum) / double(N);
}

} // namespace

// 逐行容差轮廓签名：优先在已识别的滚动活跃列采样，忽略滚动条与侧边栏干扰
ScrollCaptureSession::FrameSig ScrollCaptureSession::signature(const QImage& img) const
{
    FrameSig sig;
    if (img.depth() != 32 || img.width() <= 0 || img.height() <= 0)
        return sig;
    int x0 = 0;
    int x1 = qMax(1, img.width() - qMin(m_ignoreRight, img.width() / 4));
    const QRect active = m_stitcher.activeRegion();
    if (!active.isEmpty() && active.width() >= 32 && active.right() < img.width()) {
        x0 = qBound(0, active.left(), img.width() - 1);
        x1 = qBound(x0 + 1, active.left() + active.width(), img.width());
    }
    const int w = x1 - x0;
    sig.x0 = x0;
    sig.x1 = x1;
    sig.profile.resize(size_t(img.height()));
    sig.uniform.resize(size_t(img.height()));

    int binStart[FrameSig::kBins];
    int binEnd[FrameSig::kBins];
    for (int b = 0; b < FrameSig::kBins; ++b) {
        binStart[b] = x0 + (b * w) / FrameSig::kBins;
        binEnd[b] = x0 + ((b + 1) * w) / FrameSig::kBins;
        if (binEnd[b] <= binStart[b])
            binEnd[b] = std::min(x1, binStart[b] + 1);
    }

    for (int y = 0; y < img.height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        auto& prof = sig.profile[size_t(y)];
        bool uniform = true;
        const int uStep = std::max(1, w / 128);
        for (int x = x0 + uStep; x < x1; x += uStep) {
            if (pixelMaxDiff(line[x], line[x0]) > 4) {
                uniform = false;
                break;
            }
        }
        sig.uniform[size_t(y)] = uniform;

        for (int b = 0; b < FrameSig::kBins; ++b) {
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
            const size_t base = size_t(b) * 3;
            prof[base] = uint8_t(sr / cnt);
            prof[base + 1] = uint8_t(sg / cnt);
            prof[base + 2] = uint8_t(sb / cnt);
        }
    }
    return sig;
}

// 两帧几乎完全一致（容忍亚像素抗锯齿、毛玻璃微抖、滚动条淡入淡出）
bool ScrollCaptureSession::nearlyIdentical(const FrameSig& a, const FrameSig& b)
{
    if (a.profile.size() != b.profile.size() || a.profile.empty() || a.x0 != b.x0 || a.x1 != b.x1)
        return false;
    for (size_t y = 0; y < a.profile.size(); ++y) {
        if (sigRowMad(a.profile[y], b.profile[y]) > 1.5)
            return false;
    }
    return true;
}

// 两帧之间没有上下移动：有内容的行大多停在原位，只有局部区域变化
bool ScrollCaptureSession::noMotion(const FrameSig& a, const FrameSig& b)
{
    if (a.profile.size() != b.profile.size() || a.profile.empty() || a.x0 != b.x0 || a.x1 != b.x1)
        return false;
    int informative = 0, same = 0;
    for (size_t y = 0; y < a.profile.size(); ++y) {
        const double mad = sigRowMad(a.profile[y], b.profile[y]);
        if (a.uniform[y] && b.uniform[y] && mad <= 2.5)
            continue;
        ++informative;
        if (mad <= 2.5)
            ++same;
    }
    return informative < 8 ? nearlyIdentical(a, b) : same >= informative * 65 / 100;
}

namespace {

// 选区边框：透明、鼠标穿透，让滚轮事件落到下面的程序
class RegionFrame : public QWidget {
public:
    RegionFrame()
        : QWidget(nullptr, kOverlayFlags | Qt::WindowTransparentForInput)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setupFloatingWindow(this, FloatingLayer::Overlay);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0, 122, 255), 2, Qt::DashLine));
        p.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
    }

    void resizeEvent(QResizeEvent*) override
    {
        // 没有合成器的 X11 桌面上透明背景会画成黑色、盖住选区，用形状遮罩只保留外圈边框
        const QRegion outer(rect());
        setMask(outer.subtracted(QRegion(rect().adjusted(kFrameMargin, kFrameMargin, -kFrameMargin, -kFrameMargin))));
    }
};

// 悬浮控制面板外框：透明阴影 + 圆角卡片 + 跟随系统深浅色 + 支持拖动
class ScrollPanelWindow : public QWidget {
public:
    ScrollPanelWindow()
        : QWidget(nullptr, kOverlayFlags)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating); // 不抢走目标程序的焦点
        setupFloatingWindow(this, FloatingLayer::Overlay);
        setWindowExcludedFromCapture(this, true);

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(kPanelShadow, kPanelShadow, kPanelShadow, kPanelShadow);

        m_card = new QFrame(this);
        m_card->setObjectName(QStringLiteral("ScrollCard"));
        outer->addWidget(m_card);

        applyTheme();
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &ScrollPanelWindow::applyTheme);
    }

    QFrame* card() const { return m_card; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF cardRect = m_card->geometry();
        const bool dark = toolbarDarkMode();
        p.setBrush(Qt::NoBrush);
        for (int i = kPanelShadow; i > 0; --i) {
            const qreal t = 1.0 - qreal(i) / kPanelShadow;
            QColor c(0, 0, 0);
            c.setAlphaF((dark ? 0.32 : 0.16) * t * t);
            p.setPen(QPen(c, 1.0));
            p.drawRoundedRect(cardRect.adjusted(-i + 0.5, -i + 0.5, i - 0.5, i - 0.5),
                              kPanelRadius + i * 0.6, kPanelRadius + i * 0.6);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) {
            m_dragging = true;
            m_dragOffset = e->globalPosition().toPoint() - pos();
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_dragging)
            move(e->globalPosition().toPoint() - m_dragOffset);
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_dragging = false;
    }

private:
    void applyTheme()
    {
        if (toolbarDarkMode()) {
            setStyleSheet(QStringLiteral(
                "#ScrollCard{background:#25272b;border:1px solid #3c3f46;border-radius:12px;}"
                "#ScrollDot{background:#0a84ff;border-radius:4px;}"
                "#ScrollTitle{color:#f2f3f5;font-size:13px;font-weight:600;}"
                "#ScrollBadge{color:#9ecbff;background:rgba(10,132,255,0.18);border-radius:9px;"
                "  padding:2px 8px;font-size:11px;font-weight:600;}"
                "#ScrollHint{color:#9ea2ab;font-size:11px;}"
                "#ScrollPreview{background:#1b1d20;border:1px solid #35383f;border-radius:8px;}"
                "#ScrollStatus{color:#b5bac4;font-size:11px;padding:3px 6px;border-radius:6px;"
                "  background:rgba(255,255,255,0.06);}"
                "#ScrollStatus[warning=\"true\"]{color:#ffb4a2;background:rgba(255,90,54,0.18);}"
                "#ScrollPermBox{background:rgba(255,90,54,0.14);border:1px solid rgba(255,90,54,0.35);border-radius:8px;}"
                "#ScrollPermText{color:#ffb4a2;font-size:11px;}"
                "#ScrollCloseBtn{color:#9ea2ab;background:transparent;border:none;border-radius:10px;"
                "  font-size:15px;font-weight:600;}"
                "#ScrollCloseBtn:hover{color:#ffffff;background:rgba(255,255,255,0.12);}"
                "#ScrollPrimaryBtn{color:#ffffff;background:#0a84ff;border:none;border-radius:7px;"
                "  padding:6px 10px;font-size:12px;font-weight:600;}"
                "#ScrollPrimaryBtn:hover{background:#2493ff;}"
                "#ScrollPrimaryBtn:pressed{background:#006ee6;}"
                "#ScrollSecBtn{color:#e6e8ec;background:#34373e;border:1px solid #444852;border-radius:7px;"
                "  padding:5px 8px;font-size:12px;}"
                "#ScrollSecBtn:hover{background:#40444d;}"
                "#ScrollSecBtn:pressed{background:#2d3036;}"
                "#ScrollPermBtn{color:#ffffff;background:#e0523c;border:none;border-radius:6px;"
                "  padding:4px 10px;font-size:11px;font-weight:600;}"
                "#ScrollPermBtn:hover{background:#f0604a;}"));
        } else {
            setStyleSheet(QStringLiteral(
                "#ScrollCard{background:#fcfcfd;border:1px solid #d5d8df;border-radius:12px;}"
                "#ScrollDot{background:#007aff;border-radius:4px;}"
                "#ScrollTitle{color:#1c1e22;font-size:13px;font-weight:600;}"
                "#ScrollBadge{color:#0066d6;background:rgba(0,122,255,0.11);border-radius:9px;"
                "  padding:2px 8px;font-size:11px;font-weight:600;}"
                "#ScrollHint{color:#6b707a;font-size:11px;}"
                "#ScrollPreview{background:#eff1f5;border:1px solid #dfe2e8;border-radius:8px;}"
                "#ScrollStatus{color:#4d525c;font-size:11px;padding:3px 6px;border-radius:6px;"
                "  background:rgba(0,0,0,0.045);}"
                "#ScrollStatus[warning=\"true\"]{color:#c0392b;background:rgba(224,82,60,0.12);}"
                "#ScrollPermBox{background:rgba(224,82,60,0.08);border:1px solid rgba(224,82,60,0.28);border-radius:8px;}"
                "#ScrollPermText{color:#b83324;font-size:11px;}"
                "#ScrollCloseBtn{color:#7a7f8a;background:transparent;border:none;border-radius:10px;"
                "  font-size:15px;font-weight:600;}"
                "#ScrollCloseBtn:hover{color:#1c1e22;background:rgba(0,0,0,0.08);}"
                "#ScrollPrimaryBtn{color:#ffffff;background:#007aff;border:none;border-radius:7px;"
                "  padding:6px 10px;font-size:12px;font-weight:600;}"
                "#ScrollPrimaryBtn:hover{background:#1888ff;}"
                "#ScrollPrimaryBtn:pressed{background:#0066d6;}"
                "#ScrollSecBtn{color:#25282e;background:#f0f2f5;border:1px solid #dcdfe6;border-radius:7px;"
                "  padding:5px 8px;font-size:12px;}"
                "#ScrollSecBtn:hover{background:#e5e8ee;}"
                "#ScrollSecBtn:pressed{background:#dadde5;}"
                "#ScrollPermBtn{color:#ffffff;background:#d94834;border:none;border-radius:6px;"
                "  padding:4px 10px;font-size:11px;font-weight:600;}"
                "#ScrollPermBtn:hover{background:#e85642;}"));
        }
        update();
    }

    QFrame* m_card = nullptr;
    bool m_dragging = false;
    QPoint m_dragOffset;
};

} // namespace

ScrollCaptureSession::ScrollCaptureSession(IScreenCapturer* capturer, IWheelThrottle* throttle, QScreen* screen,
                                           const QRect& globalRect, QObject* parent)
    : QObject(parent)
    , m_capturer(capturer)
    , m_throttle(throttle)
    , m_screen(screen)
    , m_globalRect(globalRect & screen->geometry())
    , m_dpr(screen->devicePixelRatio())
    , m_ignoreRight(qRound(kScrollbarIgnore * screen->devicePixelRatio()))
    , m_stitcher(m_ignoreRight)
{
    const QRect local = m_globalRect.translated(-screen->geometry().topLeft());
    m_physRect = QRectF(local.x() * m_dpr, local.y() * m_dpr, local.width() * m_dpr, local.height() * m_dpr).toRect();

    m_timer.setInterval(kIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &ScrollCaptureSession::tick);
    connect(screen, &QObject::destroyed, this, &ScrollCaptureSession::close);
}

ScrollCaptureSession::~ScrollCaptureSession()
{
    delete m_frame;
    delete m_panel;
}

void ScrollCaptureSession::start()
{
    m_frame = new RegionFrame;
    setWindowExcludedFromCapture(m_frame, true);
    m_frame->setGeometry(m_globalRect.adjusted(-kFrameMargin, -kFrameMargin, kFrameMargin, kFrameMargin));
    m_frame->show();

    m_panel = createPanel();
    // 先按权限状态确定面板尺寸并显示，再启动滚轮接管（start() 需要收集已显示的自有窗口以排除面板区域）
    const QRect screenRect = m_screen->geometry();
    auto placePanel = [&] {
        m_panel->adjustSize();
        const QSize ps = m_panel->size();
        QPoint pos(m_globalRect.right() + kFrameMargin + 8, m_globalRect.top());
        if (pos.x() + ps.width() > screenRect.right())
            pos.setX(m_globalRect.left() - kFrameMargin - 8 - ps.width());
        if (pos.x() < screenRect.left())
            pos.setX(m_globalRect.right() - ps.width() - 8);
        pos.setY(qBound(screenRect.top(), pos.y(), qMax(screenRect.top(), screenRect.bottom() - ps.height())));
        m_panel->move(pos);
    };
    m_permissionRow->setVisible(m_throttle->needsPermission());
    placePanel();
    m_panel->show();

    // 接管选区内的滚轮：滚得再快也按“滚一步 → 停稳 → 拼接”的节奏回放
    m_throttleActive = m_throttle->start(m_screen, m_physRect);
    debugLog(QStringLiteral("start: wheel throttle %1").arg(m_throttleActive ? QStringLiteral("active") : QStringLiteral("unavailable")));
    // 没有接管时快速滚动会接不上；原因是缺权限的话提示用户授权，授权后 tick() 里自动接管
    const bool showPerm = !m_throttleActive && m_throttle->needsPermission();
    if (m_permissionRow->isVisible() != showPerm) {
        m_permissionRow->setVisible(showPerm);
        placePanel();
    }

    // 等遮罩从屏幕上消失后再开始截取
    QTimer::singleShot(200, this, [this] {
        if (m_closed)
            return;
        tick();
        if (!m_closed)
            m_timer.start();
    });
}

QWidget* ScrollCaptureSession::createPanel()
{
    auto* panel = new ScrollPanelWindow;
    QFrame* card = panel->card();

    // 顶部标题栏：状态点 + 标题 + 实时高度徽章 + 关闭按钮
    auto* dot = new QLabel(card);
    dot->setObjectName(QStringLiteral("ScrollDot"));
    dot->setFixedSize(8, 8);
    auto* title = new QLabel(tr("长截图"), card);
    title->setObjectName(QStringLiteral("ScrollTitle"));
    m_sizeBadge = new QLabel(QStringLiteral("%1 px").arg(m_physRect.height()), card);
    m_sizeBadge->setObjectName(QStringLiteral("ScrollBadge"));
    auto* closeBtn = new QPushButton(QStringLiteral("×"), card);
    closeBtn->setObjectName(QStringLiteral("ScrollCloseBtn"));
    closeBtn->setToolTip(tr("取消"));
    closeBtn->setFixedSize(22, 22);
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    connect(closeBtn, &QPushButton::clicked, this, &ScrollCaptureSession::close);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(6);
    header->addWidget(dot);
    header->addWidget(title);
    header->addStretch();
    header->addWidget(m_sizeBadge);
    header->addWidget(closeBtn);

    auto* hint = new QLabel(tr("在选区内上下滚动，自动拼接"), card);
    hint->setObjectName(QStringLiteral("ScrollHint"));
    hint->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_preview = new QLabel(card);
    m_preview->setObjectName(QStringLiteral("ScrollPreview"));
    m_preview->setFixedSize(kPreviewW, kPreviewH);
    m_preview->setAlignment(Qt::AlignHCenter | Qt::AlignBottom);

    m_status = new QLabel(card);
    m_status->setObjectName(QStringLiteral("ScrollStatus"));
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->hide();

    m_permissionRow = new QFrame(card);
    m_permissionRow->setObjectName(QStringLiteral("ScrollPermBox"));
    auto* permissionText = new QLabel(tr("未开启“辅助功能”权限\n快速滚动可能接不上"), m_permissionRow);
    permissionText->setObjectName(QStringLiteral("ScrollPermText"));
    permissionText->setAlignment(Qt::AlignCenter);
    auto* grant = new QPushButton(tr("去授权"), m_permissionRow);
    grant->setObjectName(QStringLiteral("ScrollPermBtn"));
    grant->setCursor(Qt::PointingHandCursor);
    grant->setFocusPolicy(Qt::NoFocus);
    connect(grant, &QPushButton::clicked, this, [this] { m_throttle->openPermissionSettings(); });
    auto* permissionLayout = new QVBoxLayout(m_permissionRow);
    permissionLayout->setContentsMargins(8, 6, 8, 6);
    permissionLayout->setSpacing(5);
    permissionLayout->addWidget(permissionText);
    permissionLayout->addWidget(grant);
    m_permissionRow->hide();

    auto* copy = new QPushButton(tr("复制完成"), card);
    copy->setObjectName(QStringLiteral("ScrollPrimaryBtn"));
    copy->setToolTip(tr("完成并复制到剪贴板"));
    auto* pin = new QPushButton(toolIcon(ToolIcon::Pin), tr("贴图"), card);
    pin->setObjectName(QStringLiteral("ScrollSecBtn"));
    auto* save = new QPushButton(toolIcon(ToolIcon::Save), tr("保存"), card);
    save->setObjectName(QStringLiteral("ScrollSecBtn"));
    for (QPushButton* b : {copy, pin, save}) {
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setIconSize(QSize(15, 15));
    }
    connect(copy, &QPushButton::clicked, this, [this] { finish(FinishAction::Copy); });
    connect(pin, &QPushButton::clicked, this, [this] { finish(FinishAction::Pin); });
    connect(save, &QPushButton::clicked, this, [this] { finish(FinishAction::Save); });

    auto* secRow = new QHBoxLayout;
    secRow->setSpacing(6);
    secRow->addWidget(pin);
    secRow->addWidget(save);

    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);
    layout->addLayout(header);
    layout->addWidget(hint);
    layout->addWidget(m_preview, 0, Qt::AlignHCenter);
    layout->addWidget(m_status);
    layout->addWidget(m_permissionRow);
    layout->addWidget(copy);
    layout->addLayout(secRow);
    return panel;
}

void ScrollCaptureSession::tick()
{
    if (m_closed || !m_screen)
        return;
    if (m_permissionRow->isVisible() && !m_throttle->needsPermission()) {
        // 用户在长截图进行中授予了权限：现在接管滚动
        m_throttleActive = m_throttle->start(m_screen, m_physRect);
        debugLog(QStringLiteral("permission granted: wheel throttle %1").arg(m_throttleActive ? QStringLiteral("active") : QStringLiteral("unavailable")));
        m_permissionRow->hide();
        m_panel->adjustSize();
    }
    const QPixmap shot = m_capturer->grab(m_screen);
    const QRect r = m_physRect & QRect(QPoint(0, 0), shot.size());
    if (r.isEmpty())
        return;
    // 统一转为 32 位 RGB32，避免 HDR / 10-bit 显示器下 depth() != 32 导致签名恒空、长截图卡死
    const QImage frame = shot.copy(r).toImage().convertToFormat(QImage::Format_RGB32);
    const FrameSig sig = signature(frame);
    const bool identical = nearlyIdentical(sig, m_lastSig);
    // 刚重放完滚动后若画面有变化，即使局部滚动区域占选区高度不到 35%（noMotion 为 true），也视为已发生滚动
    const bool still = identical || (!m_awaitingResponse && noMotion(sig, m_lastSig));
    m_lastSig = sig;

    if (!still) { // 内容在上下移动
        m_settled = false;
        m_stillClock.invalidate();
        m_motionSinceReplay = true;
        return;
    }
    if (!m_stillClock.isValid())
        m_stillClock.start();

    // 平滑滚动时程序先平移旧内容、稍后才重绘新露出的部分，这期间的帧是脏的。
    // 连续两帧完全相同立即算停稳；只有局部变化（动画、光标闪烁）时静止一会儿再算
    if (!m_settled && (identical || m_stillClock.elapsed() >= kStillMs)) {
        m_settled = true;
        const auto result = m_stitcher.add(frame);
        debugLog(QStringLiteral("settled (%1) -> result %2 scroll %3 total %4")
                     .arg(identical ? QStringLiteral("identical") : QStringLiteral("still"))
                     .arg(int(result)).arg(m_stitcher.lastScroll()).arg(m_stitcher.resultHeight()), &frame);
        if (m_awaitingResponse && m_motionSinceReplay) { // 上一步滚动已完成
            m_awaitingResponse = false;
            const bool ok = result == ScrollStitcher::Result::Appended || result == ScrollStitcher::Result::Moved;
            if (ok && !m_recovering)
                adaptReplayStep();
            if (ok || result == ScrollStitcher::Result::Unchanged)
                m_recovering = false;
            else if (result == ScrollStitcher::Result::NoMatch)
                recoverFromNoMatch();
        }
        if (result == ScrollStitcher::Result::Full)
            m_timer.stop();
        if (result != ScrollStitcher::Result::Unchanged)
            updatePanel(result);
    }
    replayNextStep();
}

void ScrollCaptureSession::replayNextStep()
{
    if (!m_throttleActive)
        return;
    if (m_awaitingResponse) {
        const qint64 ms = m_sinceReplay.elapsed();
        if (!m_motionSinceReplay && ms >= kNoMotionMs) {
            // 完全没滚动：已到顶 / 到底，同方向剩下的滚动没有意义；若用户已反方向回滚则保留新方向的队列
            const int pending = m_throttle->pendingDelta();
            if (pending != 0 && ((pending > 0) == (m_lastReplaySigned > 0))) {
                debugLog(QStringLiteral("no motion after replay, dropping %1").arg(pending));
                m_throttle->clear();
            }
            m_awaitingResponse = false;
        } else if (ms >= kStuckMs) {
            debugLog(QStringLiteral("replay stuck"));
            m_awaitingResponse = false;
        } else {
            updateStatus();
            return; // 上一步还在滚动或尚未停稳
        }
    }
    if (!m_settled) // 画面停稳并拼接后才放出下一步
        return;
    const int pending = m_throttle->pendingDelta();
    if (pending != 0) {
        m_lastReplayDelta = qMin(qAbs(pending), m_replayStep);
        m_lastReplaySigned = pending > 0 ? m_lastReplayDelta : -m_lastReplayDelta;
        if (m_throttle->replay(m_replayStep))
            beginAwaiting();
        debugLog(QStringLiteral("replay %1 of %2 (step %3)").arg(m_lastReplaySigned).arg(pending).arg(m_replayStep));
    }
    updateStatus();
}

void ScrollCaptureSession::beginAwaiting()
{
    m_awaitingResponse = true;
    m_motionSinceReplay = false;
    m_sinceReplay.restart();
}

void ScrollCaptureSession::recoverFromNoMatch()
{
    // 这一步滚得太远、和已拼接内容对不上：退回这一步，步长减半后重新分步滚过去
    if (m_recovering || m_lastReplaySigned == 0 || m_replayStep <= kMinReplayStep) {
        // 退回去也对不上，或步长已是最小：停止自动回放，提示用户往回滚
        debugLog(QStringLiteral("give up, dropping %1").arg(m_throttle->pendingDelta()));
        m_throttle->clear();
        m_recovering = false;
        return;
    }
    m_throttle->requeue(m_lastReplaySigned);
    m_replayStep = qMax(kMinReplayStep, qAbs(m_lastReplaySigned) / 2);
    m_stepCeiling = m_replayStep; // 之后不再放大，避免反复失败
    if (m_throttle->inject(-m_lastReplaySigned)) {
        m_recovering = true;
        beginAwaiting();
        debugLog(QStringLiteral("no match: scroll back %1, step now %2").arg(-m_lastReplaySigned).arg(m_replayStep));
    }
    m_lastReplaySigned = 0;
}

void ScrollCaptureSession::debugLog(const QString& line, const QImage* frame)
{
    // 调试：设置环境变量 SNAPPIN_SCROLL_DEBUG=<目录> 后记录每一步并保存停稳的帧
    static const QString dir = qEnvironmentVariable("SNAPPIN_SCROLL_DEBUG");
    if (dir.isEmpty())
        return;
    static QElapsedTimer clock;
    static int frameNo = 0;
    if (!clock.isValid())
        clock.start();
    QString text = QStringLiteral("%1 ms  %2").arg(clock.elapsed(), 6).arg(line);
    if (frame) {
        const QString name = QStringLiteral("f%1.png").arg(frameNo++, 3, 10, QLatin1Char('0'));
        frame->save(QDir(dir).filePath(name));
        text += QStringLiteral("  [%1]").arg(name);
    }
    QFile f(QDir(dir).filePath(QStringLiteral("scroll.log")));
    if (f.open(QIODevice::Append | QIODevice::Text))
        f.write(text.toUtf8() + '\n');
}

void ScrollCaptureSession::adaptReplayStep()
{
    // 让每一步的滚动量不超过可视高度的 35%，保证前后两帧有充足重叠
    const int px = qAbs(m_stitcher.lastScroll());
    const int viewH = m_stitcher.currentView().height();
    if (px <= 0 || m_lastReplayDelta <= 0 || viewH <= 0)
        return;
    const double pxPerUnit = double(px) / m_lastReplayDelta;
    m_replayStep = qBound(kMinReplayStep, int(viewH * 0.35 / pxPerUnit), m_stepCeiling);
}

void ScrollCaptureSession::updateStatus()
{
    QString text = m_statusBase;
    const int pending = m_throttleActive ? qAbs(m_throttle->pendingDelta()) : 0;
    if (pending > 0) {
        const QString tail = tr("正在跟上滚动 · 剩余 %1 格").arg((pending + kWheelNotch - 1) / kWheelNotch);
        text = text.isEmpty() ? tail : text + QLatin1Char('\n') + tail;
    } else if (m_awaitingResponse) {
        const QString tail = tr("正在跟上滚动…");
        text = text.isEmpty() ? tail : text + QLatin1Char('\n') + tail;
    }
    const bool show = !text.isEmpty();
    const bool visChanged = m_status->isVisible() != show;
    if (m_status->property("warning").toBool() != m_statusWarning) {
        m_status->setProperty("warning", m_statusWarning);
        m_status->style()->unpolish(m_status);
        m_status->style()->polish(m_status);
    }
    if (text != m_status->text())
        m_status->setText(text);
    if (visChanged) {
        m_status->setVisible(show);
        if (m_panel)
            m_panel->adjustSize();
    }
}

void ScrollCaptureSession::updatePanel(ScrollStitcher::Result r)
{
    // 预览以当前画面为中心，向上滚时看到顶部新接的内容，向下滚时看到底部
    const int totalH = m_stitcher.resultHeight();
    const int width = m_physRect.width();
    const int visibleH = qMin(totalH, width * kPreviewH / kPreviewW);
    const QRect view = m_stitcher.currentView();
    const int y = qBound(0, view.center().y() - visibleH / 2, totalH - visibleH);
    QImage part = m_stitcher.resultPart(y, visibleH);
    {
        // 标出当前画面所在位置
        QPainter p(&part);
        p.setPen(QPen(QColor(0, 122, 255), qMax(2, width / kPreviewW * 2)));
        p.drawRect(view.translated(0, -y).adjusted(1, 1, -2, -2));
    }
    const qreal dpr = qMax(1.0, m_preview->devicePixelRatioF());
    QImage scaled = part.scaled((QSizeF(m_preview->size()) * dpr).toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(dpr);
    m_preview->setPixmap(QPixmap::fromImage(scaled));

    if (m_sizeBadge)
        m_sizeBadge->setText(QStringLiteral("%1 px").arg(totalH));
    m_statusBase.clear();
    m_statusWarning = false;
    if (r == ScrollStitcher::Result::NoMatch) {
        m_statusBase = tr("未能接上，请往回滚一点");
        m_statusWarning = true;
    } else if (r == ScrollStitcher::Result::Full) {
        m_statusBase = tr("已达到最大高度");
        m_statusWarning = true;
    }
    updateStatus();
}

void ScrollCaptureSession::finish(FinishAction action)
{
    m_timer.stop();
    QImage img = m_stitcher.result();
    if (img.isNull()) {
        close();
        return;
    }
    img.setDevicePixelRatio(m_dpr);
    const QRect rect(m_globalRect.topLeft(), (QSizeF(img.size()) / m_dpr).toSize());
    close();
    emit finished(img, rect, action);
}

void ScrollCaptureSession::close()
{
    if (m_closed)
        return;
    m_closed = true;
    m_timer.stop();
    m_throttle->stop();
    m_throttleActive = false;
    if (m_frame)
        m_frame->hide();
    if (m_panel)
        m_panel->hide();
    emit closed();
}
