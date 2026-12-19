#include "recordcapture.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <ApplicationServices/ApplicationServices.h>
#endif

#include "app/imageutil.h"
#include "capture/toolicons.h"
#include "gifencoder.h"
#include "mp4encoder.h"
#include "platform/platform.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>

namespace {

constexpr int kFrameMargin = 6;
constexpr int kBarShadow = 10;
constexpr int kBarRadius = 12;
constexpr size_t kMaxQueueFrames = 14;
constexpr int kMinRegionSide = 64;
constexpr qint64 kRippleDurationMs = 320;

void queryMouseButtons(bool& leftDown, bool& rightDown)
{
#ifdef Q_OS_MACOS
    leftDown = CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, kCGMouseButtonLeft);
    rightDown = CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, kCGMouseButtonRight);
#elif defined(Q_OS_WIN)
    leftDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    rightDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
#elif defined(Q_OS_LINUX)
    if (!linuxQueryGlobalMouseButtons(leftDown, rightDown)) {
        const Qt::MouseButtons btns = QGuiApplication::mouseButtons();
        leftDown = btns.testFlag(Qt::LeftButton);
        rightDown = btns.testFlag(Qt::RightButton);
    }
#else
    const Qt::MouseButtons btns = QGuiApplication::mouseButtons();
    leftDown = btns.testFlag(Qt::LeftButton);
    rightDown = btns.testFlag(Qt::RightButton);
#endif
}

const Qt::WindowFlags kOverlayFlags =
    Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus;

QString formatDuration(qint64 ms)
{
    const qint64 secs = qMax<qint64>(0, ms / 1000);
    const qint64 m = secs / 60;
    const qint64 s = secs % 60;
    return QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
}

QString formatFileSize(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

QString expandFileNamePattern(const QString& pattern)
{
    QString out;
    const QDateTime now = QDateTime::currentDateTime();
    int i = 0;
    while (i < pattern.size()) {
        const int open = pattern.indexOf(QLatin1Char('$'), i);
        if (open < 0) {
            out += pattern.mid(i);
            break;
        }
        out += pattern.mid(i, open - i);
        const int close = pattern.indexOf(QLatin1Char('$'), open + 1);
        if (close < 0) {
            out += pattern.mid(open);
            break;
        }
        out += now.toString(pattern.mid(open + 1, close - open - 1));
        i = close + 1;
    }
    return out.isEmpty() ? QStringLiteral("SnipMacaron_") + now.toString(QStringLiteral("yyyyMMdd_HHmmss")) : out;
}

// 录制选区外框：准备态支持拖拽边框/四角微调选区（内部区域始终透传），录制中完全鼠标穿透
class RecordRegionFrame : public QWidget {
public:
    enum class VisualState { Ready, Recording, Paused };

    RecordRegionFrame(const QRect& screenBounds, std::function<void(const QRect&)> onRectChanged)
        : QWidget(nullptr, kOverlayFlags)
        , m_screenBounds(screenBounds)
        , m_onRectChanged(std::move(onRectChanged))
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setMouseTracking(true);
        setupFloatingWindow(this, FloatingLayer::Overlay);
        setWindowExcludedFromCapture(this, true);
    }

    void setVisualState(VisualState s)
    {
        if (m_visual == s)
            return;
        m_visual = s;
        const bool resizable = (s == VisualState::Ready);
        setAttribute(Qt::WA_TransparentForMouseEvents, !resizable);
        updateMask();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor color(0, 122, 255);
        Qt::PenStyle style = Qt::DashLine;
        if (m_visual == VisualState::Recording) {
            color = QColor(245, 63, 63); // 飞书录屏红
            style = Qt::SolidLine;
        } else if (m_visual == VisualState::Paused) {
            color = QColor(255, 159, 10);
            style = Qt::DashLine;
        }
        const QRectF r = QRectF(rect()).adjusted(kFrameMargin - 1.5, kFrameMargin - 1.5, -(kFrameMargin - 1.5),
                                                 -(kFrameMargin - 1.5));
        p.setPen(QPen(color, 2, style));
        p.drawRoundedRect(r, 4, 4);

        // 准备态在四角绘制可拖拽手柄，提示用户可微调选区
        if (m_visual == VisualState::Ready) {
            p.setPen(QPen(Qt::white, 1.2));
            p.setBrush(color);
            const QPointF corners[] = {r.topLeft(), r.topRight(), r.bottomLeft(), r.bottomRight()};
            for (const QPointF& pt : corners)
                p.drawEllipse(pt, 4.0, 4.0);
        }
    }

    void resizeEvent(QResizeEvent*) override { updateMask(); }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (m_visual != VisualState::Ready || e->button() != Qt::LeftButton)
            return;
        m_dragEdges = hitEdges(e->position().toPoint());
        if (m_dragEdges != 0) {
            m_dragStartGlobal = e->globalPosition().toPoint();
            m_dragStartRect = geometry().adjusted(kFrameMargin, kFrameMargin, -kFrameMargin, -kFrameMargin);
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_visual != VisualState::Ready)
            return;
        if (m_dragEdges == 0) {
            updateCursorForEdges(hitEdges(e->position().toPoint()));
            return;
        }
        const QPoint d = e->globalPosition().toPoint() - m_dragStartGlobal;
        QRect r = m_dragStartRect;
        if (m_dragEdges & 1)
            r.setLeft(qBound(m_screenBounds.left(), r.left() + d.x(), r.right() - kMinRegionSide + 1));
        if (m_dragEdges & 2)
            r.setRight(qBound(r.left() + kMinRegionSide - 1, r.right() + d.x(), m_screenBounds.right()));
        if (m_dragEdges & 4)
            r.setTop(qBound(m_screenBounds.top(), r.top() + d.y(), r.bottom() - kMinRegionSide + 1));
        if (m_dragEdges & 8)
            r.setBottom(qBound(r.top() + kMinRegionSide - 1, r.bottom() + d.y(), m_screenBounds.bottom()));
        if (m_onRectChanged)
            m_onRectChanged(r);
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_dragEdges = 0;
    }

private:
    void updateMask()
    {
        const QRegion outer(rect());
        const int inner = (m_visual == VisualState::Ready) ? kFrameMargin + 3 : kFrameMargin;
        setMask(outer.subtracted(QRegion(rect().adjusted(inner, inner, -inner, -inner))));
    }

    int hitEdges(const QPoint& pt) const
    {
        constexpr int kCorner = 16;
        int edges = 0;
        if (pt.x() <= kCorner)
            edges |= 1;
        else if (pt.x() >= width() - kCorner)
            edges |= 2;
        if (pt.y() <= kCorner)
            edges |= 4;
        else if (pt.y() >= height() - kCorner)
            edges |= 8;
        return edges;
    }

    void updateCursorForEdges(int edges)
    {
        if (edges == (1 | 4) || edges == (2 | 8))
            setCursor(Qt::SizeFDiagCursor);
        else if (edges == (2 | 4) || edges == (1 | 8))
            setCursor(Qt::SizeBDiagCursor);
        else if (edges == 1 || edges == 2)
            setCursor(Qt::SizeHorCursor);
        else if (edges == 4 || edges == 8)
            setCursor(Qt::SizeVerCursor);
        else
            unsetCursor();
    }

    VisualState m_visual = VisualState::Ready;
    QRect m_screenBounds;
    std::function<void(const QRect&)> m_onRectChanged;
    int m_dragEdges = 0;
    QPoint m_dragStartGlobal;
    QRect m_dragStartRect;
};

// 3-2-1 录制倒计时浮窗（选区中央半透明圆形数字，鼠标穿透、排除出截屏）
class CountdownBadge : public QWidget {
public:
    CountdownBadge()
        : QWidget(nullptr, kOverlayFlags | Qt::WindowTransparentForInput)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedSize(96, 96);
        setupFloatingWindow(this, FloatingLayer::Overlay);
        setWindowExcludedFromCapture(this, true);
    }

    void setNumber(int n)
    {
        m_num = n;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(20, 22, 26, 200));
        p.drawEllipse(rect().adjusted(4, 4, -4, -4));
        p.setPen(Qt::white);
        QFont f = font();
        f.setPixelSize(46);
        f.setBold(true);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, QString::number(m_num));
    }

private:
    int m_num = 3;
};

// 飞书风格悬浮录制控制条：圆角胶囊卡片 + 阴影 + 跟随系统深浅色 + 支持拖动
class RecordControlBar : public QWidget {
public:
    explicit RecordControlBar(std::function<void()> onEsc)
        : QWidget(nullptr, kOverlayFlags)
        , m_onEsc(std::move(onEsc))
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setupFloatingWindow(this, FloatingLayer::Overlay);
        setWindowExcludedFromCapture(this, true);

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(kBarShadow, kBarShadow, kBarShadow, kBarShadow);

        m_card = new QFrame(this);
        m_card->setObjectName(QStringLiteral("RecCard"));
        outer->addWidget(m_card);

        applyTheme();
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &RecordControlBar::applyTheme);
    }

    QFrame* card() const { return m_card; }

    void setHoverCallbacks(std::function<void()> onEnter, std::function<void()> onLeave)
    {
        m_onEnter = std::move(onEnter);
        m_onLeave = std::move(onLeave);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF cardRect = m_card->geometry();
        const bool dark = toolbarDarkMode();
        p.setBrush(Qt::NoBrush);
        for (int i = kBarShadow; i > 0; --i) {
            const qreal t = 1.0 - qreal(i) / kBarShadow;
            QColor c(0, 0, 0);
            c.setAlphaF((dark ? 0.34 : 0.16) * t * t);
            p.setPen(QPen(c, 1.0));
            p.drawRoundedRect(cardRect.adjusted(-i + 0.5, -i + 0.5, i - 0.5, i - 0.5),
                              kBarRadius + i * 0.5, kBarRadius + i * 0.5);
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
        if (m_dragging) {
            if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
                m_dragging = false;
                if (QWindow* wh = windowHandle())
                    wh->startSystemMove();
                return;
            }
            move(e->globalPosition().toPoint() - m_dragOffset);
        }
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            m_dragging = false;
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape && m_onEsc) {
            m_onEsc();
            return;
        }
        QWidget::keyPressEvent(e);
    }

    void enterEvent(QEnterEvent* e) override
    {
        if (m_onEnter)
            m_onEnter();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override
    {
        if (m_onLeave)
            m_onLeave();
        QWidget::leaveEvent(e);
    }

private:
    void applyTheme()
    {
        if (toolbarDarkMode()) {
            setStyleSheet(QStringLiteral(
                "#RecCard{background:#23252a;border:1px solid #3c3f46;border-radius:12px;}"
                "#RecSegBox{background:#191b1f;border:1px solid #33363e;border-radius:8px;padding:2px;}"
                "#RecSegBtn{color:#a8adb8;background:transparent;border:none;border-radius:6px;"
                "  padding:4px 10px;font-size:12px;font-weight:600;}"
                "#RecSegBtn:checked{color:#ffffff;background:#3370ff;}"
                "#RecSegBtn:hover:!checked{color:#e6e8ec;background:rgba(255,255,255,0.06);}"
                "#RecSegBtn:disabled{color:#5e626c;}"
                "#RecPillBtn{color:#d8dce4;background:#2f3239;border:1px solid #41454f;border-radius:7px;"
                "  padding:4px 10px;font-size:12px;font-weight:500;}"
                "#RecPillBtn:hover{background:#3a3e47;}"
                "#RecPillBtn:checked{color:#ffffff;background:rgba(51,112,255,0.28);border-color:#3370ff;}"
                "#RecDimText{color:#9aa0ab;font-size:11px;font-family:Menlo,Consolas,monospace;}"
                "#RecStartBtn{color:#ffffff;background:#f53f3f;border:none;border-radius:8px;"
                "  padding:5px 14px;font-size:12px;font-weight:600;}"
                "#RecStartBtn:hover{background:#ff5757;}"
                "#RecStartBtn:pressed{background:#d92d2d;}"
                "#RecStopBtn{color:#ffffff;background:#f53f3f;border:none;border-radius:8px;"
                "  padding:5px 12px;font-size:12px;font-weight:600;}"
                "#RecStopBtn:hover{background:#ff5757;}"
                "#RecCloseBtn{color:#9aa0ab;background:transparent;border:none;border-radius:10px;"
                "  font-size:15px;font-weight:600;}"
                "#RecCloseBtn:hover{color:#ffffff;background:rgba(255,255,255,0.12);}"
                "#RecTimer{color:#f5f6f8;font-size:14px;font-weight:700;font-family:Menlo,Consolas,monospace;}"
                "#RecBadge{color:#9ecbff;background:rgba(51,112,255,0.22);border-radius:6px;"
                "  padding:2px 7px;font-size:11px;font-weight:600;}"
                "#RecDot{background:#f53f3f;border-radius:5px;}"
                "#RecDot[paused=\"true\"]{background:#ff9f0a;}"
                "#RecDot[dim=\"true\"]{background:rgba(245,63,63,0.25);}"
                "#RecStatusText{color:#e6e8ec;font-size:12px;font-weight:500;}"
                "#RecDoneText{color:#7ee787;font-size:12px;font-weight:600;}"
                "#RecSep{background:#3b3e46;}"));
        } else {
            setStyleSheet(QStringLiteral(
                "#RecCard{background:#ffffff;border:1px solid #d5d8e0;border-radius:12px;}"
                "#RecSegBox{background:#f0f2f6;border:1px solid #e1e4ec;border-radius:8px;padding:2px;}"
                "#RecSegBtn{color:#5c6270;background:transparent;border:none;border-radius:6px;"
                "  padding:4px 10px;font-size:12px;font-weight:600;}"
                "#RecSegBtn:checked{color:#ffffff;background:#3370ff;}"
                "#RecSegBtn:hover:!checked{color:#1f2329;background:rgba(0,0,0,0.05);}"
                "#RecSegBtn:disabled{color:#b4b9c4;}"
                "#RecPillBtn{color:#1f2329;background:#f4f5f8;border:1px solid #dcdfe8;border-radius:7px;"
                "  padding:4px 10px;font-size:12px;font-weight:500;}"
                "#RecPillBtn:hover{background:#e9ecf2;}"
                "#RecPillBtn:checked{color:#3370ff;background:rgba(51,112,255,0.12);border-color:#3370ff;}"
                "#RecDimText{color:#646a73;font-size:11px;font-family:Menlo,Consolas,monospace;}"
                "#RecStartBtn{color:#ffffff;background:#f54a45;border:none;border-radius:8px;"
                "  padding:5px 14px;font-size:12px;font-weight:600;}"
                "#RecStartBtn:hover{background:#ff615c;}"
                "#RecStartBtn:pressed{background:#d83931;}"
                "#RecStopBtn{color:#ffffff;background:#f54a45;border:none;border-radius:8px;"
                "  padding:5px 12px;font-size:12px;font-weight:600;}"
                "#RecStopBtn:hover{background:#ff615c;}"
                "#RecCloseBtn{color:#7b818f;background:transparent;border:none;border-radius:10px;"
                "  font-size:15px;font-weight:600;}"
                "#RecCloseBtn:hover{color:#1f2329;background:rgba(0,0,0,0.08);}"
                "#RecTimer{color:#1f2329;font-size:14px;font-weight:700;font-family:Menlo,Consolas,monospace;}"
                "#RecBadge{color:#3370ff;background:rgba(51,112,255,0.12);border-radius:6px;"
                "  padding:2px 7px;font-size:11px;font-weight:600;}"
                "#RecDot{background:#f54a45;border-radius:5px;}"
                "#RecDot[paused=\"true\"]{background:#ff9f0a;}"
                "#RecDot[dim=\"true\"]{background:rgba(245,74,69,0.22);}"
                "#RecStatusText{color:#1f2329;font-size:12px;font-weight:500;}"
                "#RecDoneText{color:#188038;font-size:12px;font-weight:600;}"
                "#RecSep{background:#e2e5ec;}"));
        }
        update();
    }

    QFrame* m_card = nullptr;
    bool m_dragging = false;
    QPoint m_dragOffset;
    std::function<void()> m_onEsc;
    std::function<void()> m_onEnter;
    std::function<void()> m_onLeave;
};

QFrame* makeVLine(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setObjectName(QStringLiteral("RecSep"));
    f->setFixedSize(1, 16);
    return f;
}

} // namespace

RecordCaptureSession::RecordCaptureSession(IScreenCapturer* capturer, const AppSettings& settings, QScreen* screen,
                                           const QRect& globalRect, QObject* parent)
    : QObject(parent)
    , m_capturer(capturer)
    , m_settings(settings)
    , m_screen(screen)
    , m_globalRect(globalRect & screen->geometry())
    , m_dpr(screen->devicePixelRatio())
{
    const QRect local = m_globalRect.translated(-screen->geometry().topLeft());
    m_physRect = QRectF(local.x() * m_dpr, local.y() * m_dpr, local.width() * m_dpr, local.height() * m_dpr).toRect();

    // 记住用户上次录屏偏好（格式、压缩档位、帧率、鼠标开关）
    QSettings cfg;
    const QString savedFmt = cfg.value(QStringLiteral("record/format"), QStringLiteral("mp4")).toString();
    m_format = (savedFmt == QLatin1String("gif") || !mp4RecordingSupported()) ? Format::Gif : Format::Mp4;
    const int savedQ = qBound(0, cfg.value(QStringLiteral("record/quality"), int(Quality::Standard)).toInt(), 2);
    m_quality = Quality(savedQ);
    m_mp4Fps = cfg.value(QStringLiteral("record/mp4Fps"), 30).toInt() == 60 ? 60 : 30;
    const int savedGifFps = cfg.value(QStringLiteral("record/gifFps"), 15).toInt();
    m_gifFps = (savedGifFps == 10 || savedGifFps == 20) ? savedGifFps : 15;
    m_recordCursor = cfg.value(QStringLiteral("record/cursor"), true).toBool();
    m_countdownEnabled = cfg.value(QStringLiteral("record/countdown"), false).toBool();

    m_captureTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_captureTimer, &QTimer::timeout, this, &RecordCaptureSession::captureTick);

    m_uiTimer.setInterval(500);
    connect(&m_uiTimer, &QTimer::timeout, this, &RecordCaptureSession::updateTimerUi);

    m_countdownTimer.setInterval(1000);
    connect(&m_countdownTimer, &QTimer::timeout, this, [this] {
        if (m_state != State::Countdown)
            return;
        --m_countdownLeft;
        if (m_countdownLeft <= 0) {
            m_countdownTimer.stop();
            if (m_countdownOverlay)
                m_countdownOverlay->hide();
            beginRecording();
        } else if (m_countdownOverlay) {
            static_cast<CountdownBadge*>(m_countdownOverlay)->setNumber(m_countdownLeft);
        }
    });

    m_autoCloseTimer.setSingleShot(true);
    m_autoCloseTimer.setInterval(10000);
    connect(&m_autoCloseTimer, &QTimer::timeout, this, &RecordCaptureSession::closeSession);

    connect(screen, &QObject::destroyed, this, &RecordCaptureSession::discardAndClose);
}

RecordCaptureSession::~RecordCaptureSession()
{
    stopStream();
    {
        std::lock_guard lock(m_queueMutex);
        m_stopWorker = true;
        m_abortWorker = true;
    }
    m_queueCv.notify_all();
    if (m_worker.joinable())
        m_worker.join();
    delete m_countdownOverlay;
    delete m_frame;
    delete m_bar;
}

void RecordCaptureSession::start()
{
    createUi();
    m_frame->setGeometry(m_globalRect.adjusted(-kFrameMargin, -kFrameMargin, kFrameMargin, kFrameMargin));
    m_frame->show();
    positionBar();
    m_bar->show();
}

void RecordCaptureSession::createUi()
{
    m_frame = new RecordRegionFrame(m_screen->geometry(), [this](const QRect& r) { applyRegionRect(r); });
    m_countdownOverlay = new CountdownBadge;

    auto* bar = new RecordControlBar([this] {
        if (m_state == State::Ready || m_state == State::Done || m_state == State::Countdown)
            closeSession();
        else if (m_state == State::Recording || m_state == State::Paused)
            discardAndClose();
    });
    bar->setHoverCallbacks(
        [this] {
            if (m_state == State::Done)
                m_autoCloseTimer.stop();
        },
        [this] {
            if (m_state == State::Done)
                m_autoCloseTimer.start();
        });
    m_bar = bar;

    QFrame* card = bar->card();
    auto* rootLayout = new QHBoxLayout(card);
    rootLayout->setContentsMargins(10, 6, 10, 6);
    rootLayout->setSpacing(0);

    m_stack = new QStackedWidget(card);
    rootLayout->addWidget(m_stack);

    // ---- Page 0: Ready（飞书风格录制前准备条）----
    auto* readyPage = new QWidget(m_stack);
    auto* readyLay = new QHBoxLayout(readyPage);
    readyLay->setContentsMargins(0, 0, 0, 0);
    readyLay->setSpacing(8);

    auto* segBox = new QFrame(readyPage);
    segBox->setObjectName(QStringLiteral("RecSegBox"));
    auto* segLay = new QHBoxLayout(segBox);
    segLay->setContentsMargins(2, 2, 2, 2);
    segLay->setSpacing(2);

    m_mp4Btn = new QPushButton(QStringLiteral("MP4"), segBox);
    m_mp4Btn->setObjectName(QStringLiteral("RecSegBtn"));
    m_mp4Btn->setCheckable(true);
    m_mp4Btn->setCursor(Qt::PointingHandCursor);
    m_mp4Btn->setFocusPolicy(Qt::NoFocus);
    m_mp4Btn->setEnabled(mp4RecordingSupported());
    if (!mp4RecordingSupported())
        m_mp4Btn->setToolTip(tr("当前系统未检测到 ffmpeg，暂仅支持 GIF"));

    m_gifBtn = new QPushButton(QStringLiteral("GIF"), segBox);
    m_gifBtn->setObjectName(QStringLiteral("RecSegBtn"));
    m_gifBtn->setCheckable(true);
    m_gifBtn->setCursor(Qt::PointingHandCursor);
    m_gifBtn->setFocusPolicy(Qt::NoFocus);

    connect(m_mp4Btn, &QPushButton::clicked, this, [this] {
        m_format = Format::Mp4;
        QSettings().setValue(QStringLiteral("record/format"), QStringLiteral("mp4"));
        updateFormatUi();
    });
    connect(m_gifBtn, &QPushButton::clicked, this, [this] {
        m_format = Format::Gif;
        QSettings().setValue(QStringLiteral("record/format"), QStringLiteral("gif"));
        updateFormatUi();
    });
    segLay->addWidget(m_mp4Btn);
    segLay->addWidget(m_gifBtn);

    m_fpsBtn = new QPushButton(readyPage);
    m_fpsBtn->setObjectName(QStringLiteral("RecPillBtn"));
    m_fpsBtn->setCursor(Qt::PointingHandCursor);
    m_fpsBtn->setFocusPolicy(Qt::NoFocus);
    m_fpsBtn->setToolTip(tr("点击切换帧率"));
    connect(m_fpsBtn, &QPushButton::clicked, this, [this] {
        if (m_format == Format::Mp4) {
            m_mp4Fps = (m_mp4Fps == 30) ? 60 : 30;
            QSettings().setValue(QStringLiteral("record/mp4Fps"), m_mp4Fps);
        } else {
            if (m_gifFps == 10)
                m_gifFps = 15;
            else if (m_gifFps == 15)
                m_gifFps = 20;
            else
                m_gifFps = 10;
            QSettings().setValue(QStringLiteral("record/gifFps"), m_gifFps);
        }
        updateFpsUi();
    });

    m_qualityBtn = new QPushButton(readyPage);
    m_qualityBtn->setObjectName(QStringLiteral("RecPillBtn"));
    m_qualityBtn->setCursor(Qt::PointingHandCursor);
    m_qualityBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_qualityBtn, &QPushButton::clicked, this, [this] {
        if (m_quality == Quality::High)
            m_quality = Quality::Standard;
        else if (m_quality == Quality::Standard)
            m_quality = Quality::Compact;
        else
            m_quality = Quality::High;
        QSettings().setValue(QStringLiteral("record/quality"), int(m_quality));
        updateQualityUi();
    });

    m_cursorBtn = new QPushButton(readyPage);
    m_cursorBtn->setObjectName(QStringLiteral("RecPillBtn"));
    m_cursorBtn->setCheckable(true);
    m_cursorBtn->setChecked(m_recordCursor);
    m_cursorBtn->setCursor(Qt::PointingHandCursor);
    m_cursorBtn->setFocusPolicy(Qt::NoFocus);
    m_cursorBtn->setToolTip(tr("开启或关闭录制鼠标指针"));
    connect(m_cursorBtn, &QPushButton::toggled, this, [this](bool on) {
        m_recordCursor = on;
        QSettings().setValue(QStringLiteral("record/cursor"), m_recordCursor);
        updateCursorUi();
    });

    m_countdownBtn = new QPushButton(readyPage);
    m_countdownBtn->setObjectName(QStringLiteral("RecPillBtn"));
    m_countdownBtn->setCheckable(true);
    m_countdownBtn->setChecked(m_countdownEnabled);
    m_countdownBtn->setCursor(Qt::PointingHandCursor);
    m_countdownBtn->setFocusPolicy(Qt::NoFocus);
    m_countdownBtn->setToolTip(tr("开启或关闭 3 秒录制倒计时"));
    connect(m_countdownBtn, &QPushButton::toggled, this, [this](bool on) {
        m_countdownEnabled = on;
        QSettings().setValue(QStringLiteral("record/countdown"), m_countdownEnabled);
        updateCountdownUi();
    });

    m_sizeLabel = new QLabel(QStringLiteral("%1×%2").arg(m_globalRect.width()).arg(m_globalRect.height()), readyPage);
    m_sizeLabel->setObjectName(QStringLiteral("RecDimText"));

    auto* startBtn = new QPushButton(tr("● 开始录制"), readyPage);
    startBtn->setObjectName(QStringLiteral("RecStartBtn"));
    startBtn->setCursor(Qt::PointingHandCursor);
    startBtn->setFocusPolicy(Qt::NoFocus);
    connect(startBtn, &QPushButton::clicked, this, &RecordCaptureSession::onStartClicked);

    auto* readyClose = new QPushButton(QStringLiteral("×"), readyPage);
    readyClose->setObjectName(QStringLiteral("RecCloseBtn"));
    readyClose->setFixedSize(24, 24);
    readyClose->setCursor(Qt::PointingHandCursor);
    readyClose->setFocusPolicy(Qt::NoFocus);
    readyClose->setToolTip(tr("取消 (Esc)"));
    connect(readyClose, &QPushButton::clicked, this, &RecordCaptureSession::closeSession);

    readyLay->addWidget(segBox);
    readyLay->addWidget(m_fpsBtn);
    readyLay->addWidget(m_qualityBtn);
    readyLay->addWidget(m_cursorBtn);
    readyLay->addWidget(m_countdownBtn);
    readyLay->addWidget(m_sizeLabel);
    readyLay->addWidget(makeVLine(readyPage));
    readyLay->addWidget(startBtn);
    readyLay->addWidget(readyClose);
    m_stack->addWidget(readyPage);

    // ---- Page 1: Recording（飞书风格录制中控制条）----
    auto* recPage = new QWidget(m_stack);
    auto* recLay = new QHBoxLayout(recPage);
    recLay->setContentsMargins(0, 0, 0, 0);
    recLay->setSpacing(8);

    m_recDot = new QLabel(recPage);
    m_recDot->setObjectName(QStringLiteral("RecDot"));
    m_recDot->setFixedSize(10, 10);

    m_timeLabel = new QLabel(QStringLiteral("00:00"), recPage);
    m_timeLabel->setObjectName(QStringLiteral("RecTimer"));

    m_formatBadge = new QLabel(QStringLiteral("MP4"), recPage);
    m_formatBadge->setObjectName(QStringLiteral("RecBadge"));

    m_pauseBtn = new QPushButton(tr("暂停"), recPage);
    m_pauseBtn->setObjectName(QStringLiteral("RecPillBtn"));
    m_pauseBtn->setCursor(Qt::PointingHandCursor);
    m_pauseBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_pauseBtn, &QPushButton::clicked, this, &RecordCaptureSession::togglePause);

    auto* stopBtn = new QPushButton(tr("■ 完成"), recPage);
    stopBtn->setObjectName(QStringLiteral("RecStopBtn"));
    stopBtn->setCursor(Qt::PointingHandCursor);
    stopBtn->setFocusPolicy(Qt::NoFocus);
    connect(stopBtn, &QPushButton::clicked, this, &RecordCaptureSession::stopAndExport);

    auto* abortBtn = new QPushButton(QStringLiteral("×"), recPage);
    abortBtn->setObjectName(QStringLiteral("RecCloseBtn"));
    abortBtn->setFixedSize(24, 24);
    abortBtn->setCursor(Qt::PointingHandCursor);
    abortBtn->setFocusPolicy(Qt::NoFocus);
    abortBtn->setToolTip(tr("放弃录制 (Esc)"));
    connect(abortBtn, &QPushButton::clicked, this, &RecordCaptureSession::discardAndClose);

    recLay->addWidget(m_recDot);
    recLay->addWidget(m_timeLabel);
    recLay->addWidget(m_formatBadge);
    recLay->addWidget(makeVLine(recPage));
    recLay->addWidget(m_pauseBtn);
    recLay->addWidget(stopBtn);
    recLay->addWidget(abortBtn);
    m_stack->addWidget(recPage);

    // ---- Page 2: Exporting（导出中）----
    auto* expPage = new QWidget(m_stack);
    auto* expLay = new QHBoxLayout(expPage);
    expLay->setContentsMargins(6, 2, 6, 2);
    expLay->setSpacing(8);
    m_exportLabel = new QLabel(tr("正在生成文件…"), expPage);
    m_exportLabel->setObjectName(QStringLiteral("RecStatusText"));
    expLay->addWidget(m_exportLabel);
    m_stack->addWidget(expPage);

    // ---- Page 3: Done（完成快捷操作条）----
    auto* donePage = new QWidget(m_stack);
    auto* doneLay = new QHBoxLayout(donePage);
    doneLay->setContentsMargins(0, 0, 0, 0);
    doneLay->setSpacing(6);

    m_doneLabel = new QLabel(tr("已保存并复制"), donePage);
    m_doneLabel->setObjectName(QStringLiteral("RecDoneText"));

    auto* openBtn = new QPushButton(tr("打开"), donePage);
    openBtn->setObjectName(QStringLiteral("RecPillBtn"));
    openBtn->setCursor(Qt::PointingHandCursor);
    openBtn->setFocusPolicy(Qt::NoFocus);
    connect(openBtn, &QPushButton::clicked, this, &RecordCaptureSession::openSavedFile);

    auto* revealBtn = new QPushButton(tr("显示文件"), donePage);
    revealBtn->setObjectName(QStringLiteral("RecPillBtn"));
    revealBtn->setCursor(Qt::PointingHandCursor);
    revealBtn->setFocusPolicy(Qt::NoFocus);
    connect(revealBtn, &QPushButton::clicked, this, &RecordCaptureSession::revealSavedFile);

    auto* saveAsBtn = new QPushButton(tr("另存为"), donePage);
    saveAsBtn->setObjectName(QStringLiteral("RecPillBtn"));
    saveAsBtn->setCursor(Qt::PointingHandCursor);
    saveAsBtn->setFocusPolicy(Qt::NoFocus);
    connect(saveAsBtn, &QPushButton::clicked, this, &RecordCaptureSession::saveAsCopy);

    auto* doneClose = new QPushButton(QStringLiteral("×"), donePage);
    doneClose->setObjectName(QStringLiteral("RecCloseBtn"));
    doneClose->setFixedSize(24, 24);
    doneClose->setCursor(Qt::PointingHandCursor);
    doneClose->setFocusPolicy(Qt::NoFocus);
    connect(doneClose, &QPushButton::clicked, this, &RecordCaptureSession::closeSession);

    doneLay->addWidget(m_doneLabel);
    doneLay->addWidget(makeVLine(donePage));
    doneLay->addWidget(openBtn);
    doneLay->addWidget(revealBtn);
    doneLay->addWidget(saveAsBtn);
    doneLay->addWidget(doneClose);
    m_stack->addWidget(donePage);

    updateFormatUi();
    updateQualityUi();
    updateCursorUi();
    updateCountdownUi();
    m_stack->setCurrentIndex(0);
}

void RecordCaptureSession::positionBar()
{
    if (!m_bar || !m_screen)
        return;
    m_bar->adjustSize();
    const QSize bs = m_bar->size();
    const QRect screenRect = m_screen->geometry();
    int x = m_globalRect.center().x() - bs.width() / 2;
    x = qBound(screenRect.left(), x, qMax(screenRect.left(), screenRect.right() - bs.width() + 1));

    // 优先放在选区正下方，空间不足则放上方，仍不足则贴屏幕底边
    int y = m_globalRect.bottom() + kFrameMargin + 6;
    if (y + bs.height() > screenRect.bottom())
        y = m_globalRect.top() - kFrameMargin - 6 - bs.height();
    if (y < screenRect.top())
        y = qMax(screenRect.top(), screenRect.bottom() - bs.height() - 8);
    m_bar->move(x, y);
}

void RecordCaptureSession::updateFormatUi()
{
    m_mp4Btn->setChecked(m_format == Format::Mp4);
    m_gifBtn->setChecked(m_format == Format::Gif);
    updateFpsUi();
}

void RecordCaptureSession::updateFpsUi()
{
    const int fps = (m_format == Format::Mp4) ? m_mp4Fps : m_gifFps;
    m_fpsBtn->setText(QStringLiteral("%1 FPS").arg(fps));
    if (m_bar && m_bar->isVisible())
        m_bar->adjustSize();
}

void RecordCaptureSession::updateQualityUi()
{
    switch (m_quality) {
    case Quality::High:
        m_qualityBtn->setText(tr("高清"));
        m_qualityBtn->setToolTip(tr("压缩档位：高清（原分辨率 / 高码率，体积较大；点击切换）"));
        break;
    case Quality::Standard:
        m_qualityBtn->setText(tr("标准"));
        m_qualityBtn->setToolTip(tr("压缩档位：标准（画质与体积均衡；点击切换）"));
        break;
    case Quality::Compact:
        m_qualityBtn->setText(tr("小体积"));
        m_qualityBtn->setToolTip(tr("压缩档位：小体积（最小文件体积，适合飞书/微信直接发送；点击切换）"));
        break;
    }
    if (m_bar && m_bar->isVisible())
        m_bar->adjustSize();
}

void RecordCaptureSession::updateCursorUi()
{
    m_cursorBtn->setText(m_recordCursor ? tr("鼠标 开") : tr("鼠标 关"));
    if (m_bar && m_bar->isVisible())
        m_bar->adjustSize();
}

void RecordCaptureSession::updateCountdownUi()
{
    m_countdownBtn->setText(m_countdownEnabled ? tr("3s 倒计时") : tr("无倒计时"));
    if (m_bar && m_bar->isVisible())
        m_bar->adjustSize();
}

void RecordCaptureSession::applyRegionRect(const QRect& newGlobalRect)
{
    if (!m_screen || m_state != State::Ready)
        return;
    m_globalRect = newGlobalRect & m_screen->geometry();
    const QRect local = m_globalRect.translated(-m_screen->geometry().topLeft());
    m_physRect = QRectF(local.x() * m_dpr, local.y() * m_dpr, local.width() * m_dpr, local.height() * m_dpr).toRect();
    if (m_frame)
        m_frame->setGeometry(m_globalRect.adjusted(-kFrameMargin, -kFrameMargin, kFrameMargin, kFrameMargin));
    if (m_sizeLabel)
        m_sizeLabel->setText(QStringLiteral("%1×%2").arg(m_globalRect.width()).arg(m_globalRect.height()));
    positionBar();
}

void RecordCaptureSession::onStartClicked()
{
    if (m_state != State::Ready || !m_screen)
        return;
    if (!m_countdownEnabled) {
        beginRecording();
        return;
    }
    m_state = State::Countdown;
    m_countdownLeft = 3;
    if (m_bar)
        m_bar->hide();
    auto* badge = static_cast<CountdownBadge*>(m_countdownOverlay);
    badge->setNumber(m_countdownLeft);
    badge->move(m_globalRect.center() - QPoint(badge->width() / 2, badge->height() / 2));
    badge->show();
    m_countdownTimer.start();
}

QString RecordCaptureSession::makeOutputPath() const
{
    QString dir = m_settings.quickSaveDir;
    if (dir.isEmpty()) {
        const QString base = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        dir = QDir(base.isEmpty() ? QDir::homePath() : base).filePath(QStringLiteral("SnipMacaron"));
    }
    QDir().mkpath(dir);

    const QString ext = (m_format == Format::Mp4) ? QStringLiteral("mp4") : QStringLiteral("gif");
    const QString stem = expandFileNamePattern(m_settings.fileNamePattern);
    QString candidate = QDir(dir).filePath(stem + QLatin1Char('.') + ext);
    for (int n = 1; QFile::exists(candidate); ++n)
        candidate = QDir(dir).filePath(QStringLiteral("%1_%2.%3").arg(stem).arg(n).arg(ext));
    return candidate;
}

void RecordCaptureSession::beginRecording()
{
    if ((m_state != State::Ready && m_state != State::Countdown) || !m_screen)
        return;
    if (m_bar && !m_bar->isVisible())
        m_bar->show();

    m_activeFps = (m_format == Format::Mp4) ? m_mp4Fps : m_gifFps;
    auto fitMaxSide = [](int w, int h, int maxSide, bool even) {
        const int longest = std::max(w, h);
        if (maxSide > 0 && longest > maxSide) {
            const double s = double(maxSide) / double(longest);
            w = std::max(2, int(std::round(w * s)));
            h = std::max(2, int(std::round(h * s)));
        }
        if (even) {
            w = std::max(2, w & ~1);
            h = std::max(2, h & ~1);
        }
        return QSize(w, h);
    };

    if (m_format == Format::Mp4) {
        // 高清：物理分辨率（上限 2560）；标准：逻辑分辨率（上限 1600）；小体积：逻辑分辨率（上限 1280，保证文字清晰）
        const QSize sz = (m_quality == Quality::High)
                             ? fitMaxSide(m_physRect.width(), m_physRect.height(), 2560, true)
                             : fitMaxSide(m_globalRect.width(), m_globalRect.height(),
                                          m_quality == Quality::Standard ? 1600 : 1280, true);
        m_outWidth = sz.width();
        m_outHeight = sz.height();
    } else {
        // GIF 保持原逻辑尺寸清晰度，仅按档位限制最大边长（高清 1200 / 标准 900 / 小体积 720）
        const int maxSide = (m_quality == Quality::High) ? 1200 : (m_quality == Quality::Standard ? 900 : 720);
        const QSize sz = fitMaxSide(m_globalRect.width(), m_globalRect.height(), maxSide, false);
        m_outWidth = sz.width();
        m_outHeight = sz.height();
    }

    m_outputPath = makeOutputPath();
    m_accumulatedMs = 0;
    m_lastFrameMs = -1;
    m_lastEnqueuedFrame = QImage();
    m_ripples.clear();
    queryMouseButtons(m_prevLeftDown, m_prevRightDown);
    m_blinkOn = true;
    m_stopWorker = false;
    m_abortWorker = false;
    {
        std::lock_guard lock(m_queueMutex);
        m_queue.clear();
    }

    m_state = State::Recording;
    static_cast<RecordRegionFrame*>(m_frame)->setVisualState(RecordRegionFrame::VisualState::Recording);
    m_formatBadge->setText(m_format == Format::Mp4 ? QStringLiteral("MP4") : QStringLiteral("GIF"));
    m_pauseBtn->setText(tr("暂停"));
    m_timeLabel->setText(QStringLiteral("00:00"));
    m_recDot->setProperty("paused", false);
    m_recDot->setProperty("dim", false);
    m_recDot->style()->unpolish(m_recDot);
    m_recDot->style()->polish(m_recDot);
    m_stack->setCurrentIndex(1);
    positionBar();

    m_worker = std::thread(&RecordCaptureSession::workerLoop, this);
    m_clock.start();

    // 优先使用平台原生区域帧流（macOS SCStream 区域直采，4K/5K 下可稳跑 60 FPS 且自带硬件光标）
    {
        std::lock_guard lock(m_streamMutex);
        m_streamFrame = QImage();
    }
    const QRect localRect = m_globalRect.translated(-m_screen->geometry().topLeft());
    m_regionStream = m_capturer->createRegionStream(m_screen, localRect, m_activeFps, m_recordCursor);
    if (m_regionStream
        && !m_regionStream->start([this](QImage f) {
               std::lock_guard lock(m_streamMutex);
               m_streamFrame = std::move(f);
           })) {
        m_regionStream.reset();
    }

    m_captureTimer.setInterval(std::max(16, 1000 / m_activeFps));
    captureTick(); // 立即抓第一帧
    m_captureTimer.start();
    m_uiTimer.start();
}

void RecordCaptureSession::togglePause()
{
    if (m_state == State::Recording) {
        m_accumulatedMs += m_clock.elapsed();
        m_captureTimer.stop();
        m_state = State::Paused;
        static_cast<RecordRegionFrame*>(m_frame)->setVisualState(RecordRegionFrame::VisualState::Paused);
        m_pauseBtn->setText(tr("继续"));
        m_recDot->setProperty("paused", true);
        m_recDot->setProperty("dim", false);
        m_recDot->style()->unpolish(m_recDot);
        m_recDot->style()->polish(m_recDot);
        updateTimerUi();
    } else if (m_state == State::Paused) {
        m_clock.restart();
        m_state = State::Recording;
        static_cast<RecordRegionFrame*>(m_frame)->setVisualState(RecordRegionFrame::VisualState::Recording);
        m_pauseBtn->setText(tr("暂停"));
        m_recDot->setProperty("paused", false);
        m_recDot->setProperty("dim", false);
        m_recDot->style()->unpolish(m_recDot);
        m_recDot->style()->polish(m_recDot);
        captureTick();
        m_captureTimer.start();
    }
}

void RecordCaptureSession::updateTimerUi()
{
    if (m_state == State::Recording) {
        m_timeLabel->setText(formatDuration(m_accumulatedMs + m_clock.elapsed()));
        m_blinkOn = !m_blinkOn;
        m_recDot->setProperty("dim", !m_blinkOn);
        m_recDot->style()->unpolish(m_recDot);
        m_recDot->style()->polish(m_recDot);
    } else if (m_state == State::Paused) {
        m_timeLabel->setText(formatDuration(m_accumulatedMs));
    }
}

void RecordCaptureSession::stopStream()
{
    if (m_regionStream) {
        m_regionStream->stop();
        m_regionStream.reset();
    }
    std::lock_guard lock(m_streamMutex);
    m_streamFrame = QImage();
}

void RecordCaptureSession::captureTick()
{
    if (m_state != State::Recording || !m_screen)
        return;

    const qint64 nowMs = m_accumulatedMs + m_clock.elapsed();
    QImage img;
    if (m_regionStream) {
        std::lock_guard lock(m_streamMutex);
        img = m_streamFrame;
    }

    if (!img.isNull()) {
        img.setDevicePixelRatio(1.0);
        if (m_recordCursor)
            paintClickRipplesOnImage(img);
    } else {
        QPixmap shot = m_capturer->grab(m_screen);
        const QRect r = m_physRect & QRect(QPoint(0, 0), shot.size());
        if (r.isEmpty())
            return;
        if (m_recordCursor) {
            paintClickRipples(shot);
            m_capturer->paintCursor(shot, m_screen);
        }
        img = shot.copy(r).toImage().convertToFormat(QImage::Format_RGB32);
        img.setDevicePixelRatio(1.0);
    }

    // MP4 启用 VFR 静止帧跳过：连续静止画面不重复喂入编码器（每 1 秒最多保底 1 帧），大幅减小体积
    if (m_format == Format::Mp4 && !m_lastEnqueuedFrame.isNull() && m_lastEnqueuedFrame.size() == img.size()
        && m_lastFrameMs >= 0 && (nowMs - m_lastFrameMs) < 1000) {
        bool same = true;
        const int yStep = std::max(1, img.height() / 96);
        const int xStep = std::max(1, img.width() / 96);
        for (int y = 0; y < img.height() && same; y += yStep) {
            const auto* a = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            const auto* b = reinterpret_cast<const QRgb*>(m_lastEnqueuedFrame.constScanLine(y));
            for (int x = 0; x < img.width(); x += xStep) {
                const int dr = std::abs(int((a[x] >> 16) & 0xff) - int((b[x] >> 16) & 0xff));
                const int dg = std::abs(int((a[x] >> 8) & 0xff) - int((b[x] >> 8) & 0xff));
                const int db = std::abs(int(a[x] & 0xff) - int(b[x] & 0xff));
                if (dr > 3 || dg > 3 || db > 3) {
                    same = false;
                    break;
                }
            }
        }
        if (same)
            return;
    }

    const int defaultDelay = std::max(16, 1000 / m_activeFps);
    const int delayMs = (m_lastFrameMs < 0) ? defaultDelay : int(qBound(qint64(16), nowMs - m_lastFrameMs, qint64(1000)));
    m_lastFrameMs = nowMs;
    if (m_format == Format::Mp4)
        m_lastEnqueuedFrame = img;

    {
        std::lock_guard lock(m_queueMutex);
        if (m_queue.size() >= kMaxQueueFrames) {
            // 编码线程偶尔来不及消化时，合并延时并丢弃中间帧，防止内存膨胀
            m_queue.back().delayMs += delayMs;
            return;
        }
        m_queue.push_back(QueuedFrame{std::move(img), nowMs, delayMs});
    }
    m_queueCv.notify_one();
}

void RecordCaptureSession::paintClickRipples(QPixmap& shot)
{
    if (!m_screen)
        return;
    const qint64 nowMs = m_accumulatedMs + m_clock.elapsed();
    bool leftDown = false, rightDown = false;
    queryMouseButtons(leftDown, rightDown);

    const QPoint cursorGlobal = QCursor::pos();
    const QPoint localPos = cursorGlobal - m_screen->geometry().topLeft();
    if (m_globalRect.contains(cursorGlobal)) {
        if (leftDown && !m_prevLeftDown)
            m_ripples.push_back({localPos, nowMs, false});
        if (rightDown && !m_prevRightDown)
            m_ripples.push_back({localPos, nowMs, true});
    }
    m_prevLeftDown = leftDown;
    m_prevRightDown = rightDown;

    m_ripples.erase(std::remove_if(m_ripples.begin(), m_ripples.end(),
                                   [nowMs](const ClickRipple& rp) { return nowMs - rp.startMs > kRippleDurationMs; }),
                    m_ripples.end());
    if (m_ripples.empty())
        return;

    QPainter p(&shot);
    p.setRenderHint(QPainter::Antialiasing);
    for (const ClickRipple& rp : m_ripples) {
        const qreal t = qBound(0.0, qreal(nowMs - rp.startMs) / qreal(kRippleDurationMs), 1.0);
        const qreal radius = 6.0 + 20.0 * t;
        QColor c = rp.rightButton ? QColor(245, 63, 63) : QColor(0, 122, 255);
        c.setAlphaF((1.0 - t) * 0.75);
        p.setPen(QPen(c, 2.2));
        QColor fill = c;
        fill.setAlphaF((1.0 - t) * 0.22);
        p.setBrush(fill);
        p.drawEllipse(QPointF(rp.localPos), radius, radius);
    }
}

void RecordCaptureSession::paintClickRipplesOnImage(QImage& regionImg)
{
    if (!m_screen)
        return;
    const qint64 nowMs = m_accumulatedMs + m_clock.elapsed();
    bool leftDown = false, rightDown = false;
    queryMouseButtons(leftDown, rightDown);

    const QPoint cursorGlobal = QCursor::pos();
    const QPoint localPos = cursorGlobal - m_screen->geometry().topLeft();
    if (m_globalRect.contains(cursorGlobal)) {
        if (leftDown && !m_prevLeftDown)
            m_ripples.push_back({localPos, nowMs, false});
        if (rightDown && !m_prevRightDown)
            m_ripples.push_back({localPos, nowMs, true});
    }
    m_prevLeftDown = leftDown;
    m_prevRightDown = rightDown;

    m_ripples.erase(std::remove_if(m_ripples.begin(), m_ripples.end(),
                                   [nowMs](const ClickRipple& rp) { return nowMs - rp.startMs > kRippleDurationMs; }),
                    m_ripples.end());
    if (m_ripples.empty())
        return;

    // 仅在有点击波纹需要绘制时 detach，避免无点击时触发深拷贝
    const QPoint regionLocalTopLeft = m_globalRect.topLeft() - m_screen->geometry().topLeft();
    const qreal sx = double(regionImg.width()) / std::max(1, m_globalRect.width());
    const qreal sy = double(regionImg.height()) / std::max(1, m_globalRect.height());
    QPainter p(&regionImg);
    p.setRenderHint(QPainter::Antialiasing);
    for (const ClickRipple& rp : m_ripples) {
        const qreal t = qBound(0.0, qreal(nowMs - rp.startMs) / qreal(kRippleDurationMs), 1.0);
        const qreal radius = (6.0 + 20.0 * t) * sx;
        QColor c = rp.rightButton ? QColor(245, 63, 63) : QColor(0, 122, 255);
        c.setAlphaF((1.0 - t) * 0.75);
        p.setPen(QPen(c, 2.2 * sx));
        QColor fill = c;
        fill.setAlphaF((1.0 - t) * 0.22);
        p.setBrush(fill);
        const QPointF pt((rp.localPos.x() - regionLocalTopLeft.x()) * sx,
                         (rp.localPos.y() - regionLocalTopLeft.y()) * sy);
        p.drawEllipse(pt, radius, radius);
    }
}

void RecordCaptureSession::stopAndExport()
{
    if (m_state != State::Recording && m_state != State::Paused)
        return;
    if (m_state == State::Recording)
        m_accumulatedMs += m_clock.elapsed();
    m_captureTimer.stop();
    m_uiTimer.stop();
    stopStream();
    // MP4 结束时若最后一段时间静止跳过了帧，补入尾帧以保证总时长准确
    if (m_format == Format::Mp4 && !m_lastEnqueuedFrame.isNull() && m_accumulatedMs > m_lastFrameMs + 20) {
        std::lock_guard lock(m_queueMutex);
        m_queue.push_back(QueuedFrame{m_lastEnqueuedFrame, m_accumulatedMs, 33});
    }
    m_state = State::Exporting;

    if (m_frame)
        m_frame->hide();
    m_exportLabel->setText(m_format == Format::Mp4 ? tr("正在保存 MP4 视频…") : tr("正在生成 GIF 动图…"));
    m_stack->setCurrentIndex(2);
    positionBar();

    {
        std::lock_guard lock(m_queueMutex);
        m_stopWorker = true;
    }
    m_queueCv.notify_all();
}

void RecordCaptureSession::discardAndClose()
{
    m_captureTimer.stop();
    m_uiTimer.stop();
    m_autoCloseTimer.stop();
    stopStream();
    {
        std::lock_guard lock(m_queueMutex);
        m_stopWorker = true;
        m_abortWorker = true;
        m_queue.clear();
    }
    m_queueCv.notify_all();
    if (m_worker.joinable())
        m_worker.join();
    if (!m_outputPath.isEmpty() && QFile::exists(m_outputPath))
        QFile::remove(m_outputPath);
    closeSession();
}

void RecordCaptureSession::workerLoop()
{
    bool ok = false;
    QString err;

    if (m_format == Format::Mp4) {
        auto enc = createMp4Encoder();
        ok = enc && enc->open(m_outputPath, m_outWidth, m_outHeight, m_activeFps, int(m_quality));
        if (!ok)
            err = enc ? enc->lastError() : QStringLiteral("无法初始化 MP4 编码器");

        while (true) {
            QueuedFrame item;
            {
                std::unique_lock lock(m_queueMutex);
                m_queueCv.wait(lock, [this] { return !m_queue.empty() || m_stopWorker; });
                if (m_abortWorker) {
                    ok = false;
                    break;
                }
                if (m_queue.empty() && m_stopWorker)
                    break;
                item = std::move(m_queue.front());
                m_queue.pop_front();
            }
            if (ok && !enc->addFrame(item.image, item.timestampMs)) {
                ok = false;
                err = enc->lastError();
            }
        }
        if (enc) {
            if (!enc->close() && ok) {
                ok = false;
                err = enc->lastError();
            }
        }
    } else {
        GifEncoder enc;
        // 小体积：63 色(6-bit LZW) + 容差 7 + 最短帧间隔 125ms(~8fps)，靠抽帧与调色板压缩而非糊掉文字
        // 标准：127 色(7-bit LZW) + 容差 4 + 最短帧间隔 75ms(~13fps)
        // 高清：255 色(8-bit LZW) + 容差 2 + 不抽帧
        const int maxColors = (m_quality == Quality::High) ? 255 : (m_quality == Quality::Standard ? 127 : 63);
        const int deltaTol = (m_quality == Quality::High) ? 2 : (m_quality == Quality::Standard ? 4 : 7);
        const int minDelayMs = (m_quality == Quality::High) ? 20 : (m_quality == Quality::Standard ? 75 : 125);
        ok = enc.open(m_outputPath, m_outWidth, m_outHeight, maxColors, deltaTol, minDelayMs);
        if (!ok)
            err = enc.lastError();

        while (true) {
            QueuedFrame item;
            {
                std::unique_lock lock(m_queueMutex);
                m_queueCv.wait(lock, [this] { return !m_queue.empty() || m_stopWorker; });
                if (m_abortWorker) {
                    ok = false;
                    break;
                }
                if (m_queue.empty() && m_stopWorker)
                    break;
                item = std::move(m_queue.front());
                m_queue.pop_front();
            }
            if (ok && !enc.addFrame(item.image, item.delayMs)) {
                ok = false;
                err = enc.lastError();
            }
        }
        if (!enc.close() && ok) {
            ok = false;
            err = enc.lastError();
        }
    }

    if (m_abortWorker)
        return;

    QMetaObject::invokeMethod(
        this, [this, ok, err] { onExportFinished(ok, err); }, Qt::QueuedConnection);
}

void RecordCaptureSession::onExportFinished(bool ok, const QString& error)
{
    if (m_worker.joinable())
        m_worker.join();
    if (m_closed)
        return;

    if (!ok || !QFileInfo::exists(m_outputPath)) {
        if (QFile::exists(m_outputPath))
            QFile::remove(m_outputPath);
        m_state = State::Done;
        m_doneLabel->setText(error.isEmpty() ? tr("导出失败") : tr("导出失败：%1").arg(error));
        m_stack->setCurrentIndex(3);
        positionBar();
        m_autoCloseTimer.start();
        return;
    }

    // 复制文件 URL 到剪贴板，支持在飞书 / 微信 / 访达 / 资源管理器中直接粘贴发送
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(m_outputPath)});
    QApplication::clipboard()->setMimeData(mime);

    const QFileInfo fi(m_outputPath);
    m_state = State::Done;
    m_doneLabel->setText(tr("✓ 已保存并复制 (%1)").arg(formatFileSize(fi.size())));
    m_stack->setCurrentIndex(3);
    positionBar();
    m_autoCloseTimer.start();

    emit finished(m_outputPath, m_format);
}

void RecordCaptureSession::openSavedFile()
{
    if (m_outputPath.isEmpty())
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_outputPath));
    closeSession();
}

void RecordCaptureSession::revealSavedFile()
{
    if (m_outputPath.isEmpty())
        return;
#ifdef Q_OS_MACOS
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), m_outputPath});
#elif defined(Q_OS_WIN)
    QProcess::startDetached(QStringLiteral("explorer"), {QStringLiteral("/select,") + QDir::toNativeSeparators(m_outputPath)});
#elif defined(Q_OS_LINUX)
    if (!linuxRevealFile(m_outputPath))
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_outputPath).absolutePath()));
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_outputPath).absolutePath()));
#endif
    closeSession();
}

void RecordCaptureSession::saveAsCopy()
{
    if (m_outputPath.isEmpty())
        return;
    m_autoCloseTimer.stop();
    const QString filter = (m_format == Format::Mp4) ? tr("MP4 视频 (*.mp4)") : tr("GIF 动图 (*.gif)");
    const QString target = QFileDialog::getSaveFileName(m_bar, tr("另存为"), m_outputPath, filter);
    if (!target.isEmpty() && target != m_outputPath) {
        if (QFile::exists(target))
            QFile::remove(target);
        QFile::copy(m_outputPath, target);
    }
    closeSession();
}

void RecordCaptureSession::closeSession()
{
    if (m_closed)
        return;
    m_closed = true;
    m_captureTimer.stop();
    m_uiTimer.stop();
    m_countdownTimer.stop();
    m_autoCloseTimer.stop();
    stopStream();
    if (m_countdownOverlay)
        m_countdownOverlay->hide();
    if (m_frame)
        m_frame->hide();
    if (m_bar)
        m_bar->hide();
    emit closed();
}
