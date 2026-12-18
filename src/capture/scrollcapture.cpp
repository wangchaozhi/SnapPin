#include "scrollcapture.h"

#include "platform/platform.h"
#include "toolicons.h"

#include <QDir>
#include <QFile>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QStyleHints>
#include <QVBoxLayout>
#include <algorithm>

namespace {

constexpr int kCaptureIntervalMs = 33; // 回退定时器模式 ~30 FPS
constexpr int kStreamFps = 30;         // 原生 SCStream 录制帧率
constexpr size_t kMaxQueueFrames = 24; // 有界帧队列，吸收惯性快滑突发帧
constexpr qint64 kPreviewIntervalMs = 60;
constexpr int kNoMatchWarnThreshold = 3; // 连续失配达到此次数才提示“滚动过快”，过滤偶发撕裂帧
constexpr int kFrameMargin = 3;        // 边框画在选区外，不会被截进去
constexpr int kScrollbarIgnore = 24;   // 逻辑像素：右侧滚动条区域不参与匹配
constexpr int kPreviewW = 164;
constexpr int kPreviewH = 300;
constexpr int kPanelShadow = 10;
constexpr int kPanelRadius = 12;

const Qt::WindowFlags kOverlayFlags =
    Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus;

// 选区边框：透明、鼠标穿透，让触控板/滚轮/滚动条拖动直接落到目标程序
class RegionFrame : public QWidget {
public:
    enum class State { Recording, Paused, Warning };

    RegionFrame()
        : QWidget(nullptr, kOverlayFlags | Qt::WindowTransparentForInput)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setupFloatingWindow(this, FloatingLayer::Overlay);
        setWindowExcludedFromCapture(this, true);
    }

    void setState(State s)
    {
        if (m_state == s)
            return;
        m_state = s;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor color(0, 122, 255);
        Qt::PenStyle style = Qt::SolidLine;
        if (m_state == State::Paused) {
            color = QColor(255, 159, 10);
            style = Qt::DashLine;
        } else if (m_state == State::Warning) {
            color = QColor(245, 63, 63);
            style = Qt::DashLine;
        }
        p.setPen(QPen(color, 2, style));
        p.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
    }

    void resizeEvent(QResizeEvent*) override
    {
        // 没有合成器的 X11 桌面上透明背景会画成黑色、盖住选区，用形状遮罩只保留外圈边框
        const QRegion outer(rect());
        setMask(outer.subtracted(QRegion(rect().adjusted(kFrameMargin, kFrameMargin, -kFrameMargin, -kFrameMargin))));
    }

private:
    State m_state = State::Recording;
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
                "#ScrollDot{background:#f53f3f;border-radius:4px;}"
                "#ScrollDot[paused=\"true\"]{background:#ff9f0a;border-radius:4px;}"
                "#ScrollTitle{color:#f2f3f5;font-size:13px;font-weight:600;}"
                "#ScrollBadge{color:#9ecbff;background:rgba(10,132,255,0.18);border-radius:9px;"
                "  padding:2px 8px;font-size:11px;font-weight:600;}"
                "#ScrollHint{color:#9ea2ab;font-size:11px;}"
                "#ScrollPreview{background:#1b1d20;border:1px solid #35383f;border-radius:8px;}"
                "#ScrollStatus{color:#b5bac4;font-size:11px;padding:3px 6px;border-radius:6px;"
                "  background:rgba(255,255,255,0.06);}"
                "#ScrollStatus[warning=\"true\"]{color:#ffb4a2;background:rgba(255,90,54,0.18);}"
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
                "#ScrollSecBtn:pressed{background:#2d3036;}"));
        } else {
            setStyleSheet(QStringLiteral(
                "#ScrollCard{background:#fcfcfd;border:1px solid #d5d8df;border-radius:12px;}"
                "#ScrollDot{background:#f53f3f;border-radius:4px;}"
                "#ScrollDot[paused=\"true\"]{background:#ff9f0a;border-radius:4px;}"
                "#ScrollTitle{color:#1c1e22;font-size:13px;font-weight:600;}"
                "#ScrollBadge{color:#0066d6;background:rgba(0,122,255,0.11);border-radius:9px;"
                "  padding:2px 8px;font-size:11px;font-weight:600;}"
                "#ScrollHint{color:#6b707a;font-size:11px;}"
                "#ScrollPreview{background:#eff1f5;border:1px solid #dfe2e8;border-radius:8px;}"
                "#ScrollStatus{color:#4d525c;font-size:11px;padding:3px 6px;border-radius:6px;"
                "  background:rgba(0,0,0,0.045);}"
                "#ScrollStatus[warning=\"true\"]{color:#c0392b;background:rgba(224,82,60,0.12);}"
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
                "#ScrollSecBtn:pressed{background:#dadde5;}"));
        }
        update();
    }

    QFrame* m_card = nullptr;
    bool m_dragging = false;
    QPoint m_dragOffset;
};

} // namespace

ScrollCaptureSession::ScrollCaptureSession(IScreenCapturer* capturer, QScreen* screen, const QRect& globalRect,
                                           QObject* parent)
    : QObject(parent)
    , m_capturer(capturer)
    , m_screen(screen)
    , m_globalRect(globalRect & screen->geometry())
    , m_dpr(screen->devicePixelRatio())
    , m_ignoreRight(qRound(kScrollbarIgnore * screen->devicePixelRatio()))
    , m_stitcher(m_ignoreRight)
{
    m_stitcher.setStreamMode(true);
    const QRect local = m_globalRect.translated(-screen->geometry().topLeft());
    m_physRect = QRectF(local.x() * m_dpr, local.y() * m_dpr, local.width() * m_dpr, local.height() * m_dpr).toRect();

    m_timer.setInterval(kCaptureIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &ScrollCaptureSession::tick);
    connect(screen, &QObject::destroyed, this, &ScrollCaptureSession::close);
}

ScrollCaptureSession::~ScrollCaptureSession()
{
    stopStream();
    stopWorker(false);
    delete m_frame;
    delete m_panel;
}

void ScrollCaptureSession::start()
{
    m_frame = new RegionFrame;
    m_frame->setGeometry(m_globalRect.adjusted(-kFrameMargin, -kFrameMargin, kFrameMargin, kFrameMargin));
    m_frame->show();

    m_panel = createPanel();
    const QRect screenRect = m_screen->geometry();
    m_panel->adjustSize();
    const QSize ps = m_panel->size();
    QPoint pos(m_globalRect.right() + kFrameMargin + 8, m_globalRect.top());
    if (pos.x() + ps.width() > screenRect.right())
        pos.setX(m_globalRect.left() - kFrameMargin - 8 - ps.width());
    if (pos.x() < screenRect.left())
        pos.setX(m_globalRect.right() - ps.width() - 8);
    pos.setY(qBound(screenRect.top(), pos.y(), qMax(screenRect.top(), screenRect.bottom() - ps.height())));
    m_panel->move(pos);
    m_panel->show();

    m_previewDpr = qMax(1.0, m_preview->devicePixelRatioF());
    m_previewTargetW = qMax(1, qRound(kPreviewW * m_previewDpr));
    m_previewTargetH = qMax(1, qRound(kPreviewH * m_previewDpr));

    // 启动后台拼接线程
    m_stopWorker = false;
    m_drainAndStop = false;
    m_worker = std::thread(&ScrollCaptureSession::workerLoop, this);

    debugLog(QStringLiteral("start recording scroll capture: phys=%1x%2 dpr=%3")
                 .arg(m_physRect.width())
                 .arg(m_physRect.height())
                 .arg(m_dpr));

    // 等遮罩完全消失后再启动原生区域帧流（macOS SCStream 30 FPS 无阻塞），不支持时回退定时器 grab
    QTimer::singleShot(180, this, [this] {
        if (m_closed || !m_screen)
            return;
        const QRect localRect = m_globalRect.translated(-m_screen->geometry().topLeft());
        m_regionStream = m_capturer->createRegionStream(m_screen, localRect, kStreamFps);
        if (m_regionStream && m_regionStream->start([this](QImage frame) { enqueueFrame(std::move(frame)); })) {
            debugLog(QStringLiteral("native region stream started at %1 fps").arg(kStreamFps));
            return;
        }
        m_regionStream.reset();
        debugLog(QStringLiteral("falling back to timer capture at %1 ms").arg(kCaptureIntervalMs));
        tick();
        if (!m_closed)
            m_timer.start();
    });
}

QWidget* ScrollCaptureSession::createPanel()
{
    auto* panel = new ScrollPanelWindow;
    QFrame* card = panel->card();

    // 顶部标题栏：录制红点 + 标题 + 实时高度徽章 + 关闭按钮
    m_dot = new QLabel(card);
    m_dot->setObjectName(QStringLiteral("ScrollDot"));
    m_dot->setFixedSize(8, 8);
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
    header->addWidget(m_dot);
    header->addWidget(title);
    header->addStretch();
    header->addWidget(m_sizeBadge);
    header->addWidget(closeBtn);

    auto* hint = new QLabel(tr("正在录制选区，直接滚动页面即可拼接"), card);
    hint->setObjectName(QStringLiteral("ScrollHint"));
    hint->setWordWrap(true);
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

    m_pauseBtn = new QPushButton(tr("暂停"), card);
    m_pauseBtn->setObjectName(QStringLiteral("ScrollSecBtn"));
    m_pauseBtn->setCursor(Qt::PointingHandCursor);
    m_pauseBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_pauseBtn, &QPushButton::clicked, this, &ScrollCaptureSession::togglePause);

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
    secRow->addWidget(m_pauseBtn);
    secRow->addWidget(pin);
    secRow->addWidget(save);

    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(8);
    layout->addLayout(header);
    layout->addWidget(hint);
    layout->addWidget(m_preview, 0, Qt::AlignHCenter);
    layout->addWidget(m_status);
    layout->addWidget(copy);
    layout->addLayout(secRow);
    return panel;
}

void ScrollCaptureSession::tick()
{
    if (m_closed || m_paused || m_full || !m_screen)
        return;

    const QPixmap shot = m_capturer->grab(m_screen);
    const QRect r = m_physRect & QRect(QPoint(0, 0), shot.size());
    if (r.isEmpty())
        return;

    // 统一转为 32 位 RGB32，避免 HDR / 10-bit 显示器下像素格式异常
    enqueueFrame(shot.copy(r).toImage().convertToFormat(QImage::Format_RGB32));
}

void ScrollCaptureSession::enqueueFrame(QImage&& frame)
{
    if (frame.isNull() || m_pausedAtomic.load(std::memory_order_relaxed)
        || m_fullAtomic.load(std::memory_order_relaxed))
        return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopWorker || m_drainAndStop)
            return;
        while (m_queue.size() >= kMaxQueueFrames)
            m_queue.pop_front();
        m_queue.push_back(std::move(frame));
    }
    m_cv.notify_one();
}

void ScrollCaptureSession::stopStream()
{
    if (m_regionStream) {
        m_regionStream->stop();
        m_regionStream.reset();
    }
}

void ScrollCaptureSession::workerLoop()
{
    QElapsedTimer previewClock;
    previewClock.start();
    bool hadPreview = false;

    while (true) {
        QImage frame;
        bool queueEmptyAfterPop = false;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stopWorker || !m_queue.empty() || m_drainAndStop; });
            if (m_stopWorker)
                break;
            if (m_queue.empty()) {
                if (m_drainAndStop)
                    break;
                continue;
            }
            frame = std::move(m_queue.front());
            m_queue.pop_front();
            queueEmptyAfterPop = m_queue.empty();
        }

        const auto r = m_stitcher.add(frame);
        if (r != ScrollStitcher::Result::Unchanged) {
            debugLog(QStringLiteral("stream frame -> result %1 scroll %2 total %3")
                         .arg(int(r))
                         .arg(m_stitcher.lastScroll())
                         .arg(m_stitcher.resultHeight()),
                     &frame);
        }

        if (r == ScrollStitcher::Result::Unchanged)
            continue;

        const bool mustRender = !hadPreview || r == ScrollStitcher::Result::First || r == ScrollStitcher::Result::NoMatch
            || r == ScrollStitcher::Result::Full || queueEmptyAfterPop
            || previewClock.elapsed() >= kPreviewIntervalMs;

        QImage preview;
        const int totalH = m_stitcher.resultHeight();
        const int stitched = m_stitcher.stitchedFrames();
        if (mustRender && totalH > 0) {
            const int width = qMax(1, frame.width());
            const int visibleH = qMin(totalH, qMax(1, width * kPreviewH / kPreviewW));
            const QRect view = m_stitcher.currentView();
            const int y = qBound(0, view.center().y() - visibleH / 2, qMax(0, totalH - visibleH));
            QImage part = m_stitcher.resultPart(y, visibleH);
            if (!part.isNull()) {
                QPainter p(&part);
                p.setPen(QPen(QColor(0, 122, 255), qMax(2, width / kPreviewW * 2)));
                p.drawRect(view.translated(0, -y).adjusted(1, 1, -2, -2));
                p.end();
                preview = part.scaled(m_previewTargetW, m_previewTargetH, Qt::KeepAspectRatio,
                                      Qt::SmoothTransformation);
                preview.setDevicePixelRatio(m_previewDpr);
                hadPreview = true;
                previewClock.restart();
            }
        }

        QMetaObject::invokeMethod(
            this, [this, r, totalH, stitched, preview] { onWorkerUpdate(r, totalH, stitched, preview); },
            Qt::QueuedConnection);
    }
}

void ScrollCaptureSession::stopWorker(bool drain)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (drain)
            m_drainAndStop = true;
        else
            m_stopWorker = true;
    }
    m_cv.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

void ScrollCaptureSession::onWorkerUpdate(ScrollStitcher::Result r, int totalHeight, int stitchedFrames,
                                          const QImage& preview)
{
    if (m_closed)
        return;

    if (!preview.isNull() && m_preview)
        m_preview->setPixmap(QPixmap::fromImage(preview));

    if (m_sizeBadge)
        m_sizeBadge->setText(QStringLiteral("%1 px").arg(totalHeight));

    auto* frameWidget = static_cast<RegionFrame*>(m_frame);
    if (r == ScrollStitcher::Result::NoMatch) {
        ++m_consecutiveNoMatch;
        if (m_consecutiveNoMatch >= kNoMatchWarnThreshold) {
            if (frameWidget && !m_paused)
                frameWidget->setState(RegionFrame::State::Warning);
            updateStatus(tr("滚动过快，请慢一点或往回滚"), true);
        }
    } else if (r == ScrollStitcher::Result::Full) {
        m_full = true;
        m_fullAtomic.store(true, std::memory_order_relaxed);
        m_timer.stop();
        stopStream();
        if (frameWidget)
            frameWidget->setState(RegionFrame::State::Paused);
        updateStatus(tr("已达到最大高度"), true);
    } else {
        m_consecutiveNoMatch = 0;
        if (frameWidget && !m_paused)
            frameWidget->setState(RegionFrame::State::Recording);
        if (m_paused)
            updateStatus(tr("已暂停录制"), false);
        else if (stitchedFrames > 1)
            updateStatus(tr("正在录制拼接 · 已拼接 %1 帧").arg(stitchedFrames), false);
        else
            updateStatus(QString(), false);
    }
}

void ScrollCaptureSession::togglePause()
{
    if (m_closed || m_full)
        return;
    m_paused = !m_paused;
    m_pausedAtomic.store(m_paused, std::memory_order_relaxed);
    m_consecutiveNoMatch = 0;
    if (m_pauseBtn)
        m_pauseBtn->setText(m_paused ? tr("继续") : tr("暂停"));
    if (m_dot) {
        m_dot->setProperty("paused", m_paused);
        m_dot->style()->unpolish(m_dot);
        m_dot->style()->polish(m_dot);
    }
    if (auto* frameWidget = static_cast<RegionFrame*>(m_frame))
        frameWidget->setState(m_paused ? RegionFrame::State::Paused : RegionFrame::State::Recording);
    updateStatus(m_paused ? tr("已暂停录制") : QString(), false);
}

void ScrollCaptureSession::updateStatus(const QString& text, bool warning)
{
    if (!m_status)
        return;
    const bool show = !text.isEmpty();
    const bool visChanged = m_status->isVisible() != show;
    if (m_status->property("warning").toBool() != warning) {
        m_status->setProperty("warning", warning);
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

void ScrollCaptureSession::debugLog(const QString& line, const QImage* frame)
{
    // 调试：设置环境变量 SNAPPIN_SCROLL_DEBUG=<目录> 后记录录制帧与拼接结果
    static const QString dir = qEnvironmentVariable("SNAPPIN_SCROLL_DEBUG");
    if (dir.isEmpty())
        return;
    static std::mutex logMutex;
    static QElapsedTimer clock;
    static int frameNo = 0;
    std::lock_guard<std::mutex> lock(logMutex);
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

void ScrollCaptureSession::finish(FinishAction action)
{
    m_timer.stop();
    stopStream();
    stopWorker(true);
    m_stitcher.finalize();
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
    stopStream();
    stopWorker(false);
    if (m_frame)
        m_frame->hide();
    if (m_panel)
        m_panel->hide();
    emit closed();
}
