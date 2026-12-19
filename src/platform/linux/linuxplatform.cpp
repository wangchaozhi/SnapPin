#include "linuxplatform.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QScreen>
#include <QStandardPaths>
#include <QWidget>

#include <cstdlib>
#include <cstring>

namespace {

// X11 下 Qt 自己的实现就是读根窗口（xcb_get_image），已经够用
class X11ScreenCapturer : public IScreenCapturer {
public:
    QPixmap grab(QScreen* screen) override { return screen->grabWindow(0); }
    void paintCursor(QPixmap& shot, QScreen* screen) override { paintLinuxCursor(shot, screen); }
};

class NullWindowFinder : public IWindowFinder {
public:
    QList<DetectedWindow> windowsOnScreen(QScreen*) override { return {}; }
};

bool isWayland()
{
    return QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

xcb_connection_t* x11Connection()
{
    auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    return x11 ? x11->connection() : nullptr;
}

xcb_atom_t internAtom(xcb_connection_t* conn, const char* name)
{
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(conn, xcb_intern_atom(conn, 0, uint16_t(strlen(name)), name), nullptr);
    const xcb_atom_t atom = reply ? reply->atom : XCB_ATOM_NONE;
    free(reply);
    return atom;
}

// X11 下有合成器时透明窗口才真的透明，否则会露出黑底
bool compositorRunning(xcb_connection_t* conn)
{
    if (!conn)
        return false;
    const xcb_atom_t cm = internAtom(conn, "_NET_WM_CM_S0");
    xcb_get_selection_owner_reply_t* owner = xcb_get_selection_owner_reply(conn, xcb_get_selection_owner(conn, cm), nullptr);
    const bool composited = owner && owner->owner != XCB_NONE;
    free(owner);
    return composited;
}

bool kdeBlurAvailable(xcb_connection_t* conn)
{
    return qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains(QLatin1String("KDE"), Qt::CaseInsensitive)
           && compositorRunning(conn);
}

// KWin 在 X11 下支持窗口背景模糊：给窗口设 _KDE_NET_WM_BLUR_BEHIND_REGION（空区域 = 整个窗口）
class KdeBlurFilter : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() == QEvent::Show) { // 窗口每次映射前都设一次，重建原生窗口后也有效
            if (xcb_connection_t* conn = x11Connection()) {
                const auto wid = xcb_window_t(static_cast<QWidget*>(obj)->winId());
                xcb_change_property(conn, XCB_PROP_MODE_REPLACE, wid, internAtom(conn, "_KDE_NET_WM_BLUR_BEHIND_REGION"),
                                    XCB_ATOM_CARDINAL, 32, 0, nullptr);
                xcb_flush(conn);
            }
        }
        return false;
    }
};

QString autostartPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/autostart/SnapPin.desktop");
}

QString autostartEntry()
{
    // AppImage 运行时可执行文件在临时挂载点里，要记录 AppImage 本身的路径
    QString exe = qEnvironmentVariable("APPIMAGE");
    if (exe.isEmpty())
        exe = QCoreApplication::applicationFilePath();
    exe.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\""));
    return QStringLiteral(
               "[Desktop Entry]\n"
               "Type=Application\n"
               "Name=SnapPin\n"
               "Exec=\"%1\"\n"
               "Terminal=false\n"
               "X-GNOME-Autostart-enabled=true\n")
        .arg(exe);
}

} // namespace

QRect nativeScreenRect(QScreen* screen)
{
    const QRect g = screen->geometry();
    const qreal dpr = screen->devicePixelRatio();
    return QRectF(g.x() * dpr, g.y() * dpr, g.width() * dpr, g.height() * dpr).toRect();
}

void paintLinuxCursor(QPixmap& shot, QScreen* screen)
{
    if (shot.isNull() || !screen)
        return;
    const QRect geom = screen->geometry();
    const QPoint globalPos = QCursor::pos();
    if (!geom.adjusted(-32, -32, 32, 32).contains(globalPos))
        return;

    const QPointF pos(globalPos - geom.topLeft());
    const QPolygonF arrow = {
        QPointF(0.0, 0.0),   QPointF(0.0, 17.0), QPointF(4.2, 13.2), QPointF(7.2, 19.2),
        QPointF(9.6, 18.0),  QPointF(6.6, 12.2), QPointF(12.2, 12.2),
    };

    QPainter p(&shot);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(pos);
    // 轻微阴影 + 白描边黑箭，深浅背景下都清晰
    p.save();
    p.translate(1.0, 1.5);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 70));
    p.drawPolygon(arrow);
    p.restore();
    p.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor(22, 24, 28));
    p.drawPolygon(arrow);
}

QString WaylandHotkeyManager::unavailableReason() const
{
    const QString exe = qEnvironmentVariable("APPIMAGE", QCoreApplication::applicationFilePath());
    return tr("Wayland 桌面不允许程序注册全局快捷键。\n"
              "请在系统设置的键盘快捷键里添加自定义快捷键，命令填写：\n%1 capture（录屏：%1 record）")
        .arg(exe);
}

Platform createPlatform()
{
    Platform p;
    if (xcb_connection_t* conn = isWayland() ? nullptr : x11Connection()) {
        p.capturer = std::make_unique<X11ScreenCapturer>();
        p.windowFinder = std::make_unique<X11WindowFinder>(conn);
        p.hotkeys = std::make_unique<X11HotkeyManager>(conn);
    } else {
        p.capturer = std::make_unique<PortalScreenCapturer>();
        p.windowFinder = std::make_unique<NullWindowFinder>(); // Wayland 不允许读取其他窗口的位置
        p.hotkeys = std::make_unique<WaylandHotkeyManager>();
    }
    // 滚动接管需要全局吞掉滚轮事件，X11 只能抢占整个指针，副作用太大，暂不接管
    p.wheelThrottle = std::make_unique<IWheelThrottle>();
    return p;
}

void setupFloatingWindow(QWidget* window, FloatingLayer layer)
{
    if (layer != FloatingLayer::Overlay)
        return; // 贴图：WindowStaysOnTopHint 足够
    const bool takesFocus = !window->testAttribute(Qt::WA_ShowWithoutActivating)
                            && !(window->windowFlags() & Qt::WindowDoesNotAcceptFocus);
    if (takesFocus) {
        // 截图遮罩：全屏状态的窗口在 EWMH 窗口管理器和 Wayland 合成器里都会盖住面板
        window->setWindowState(window->windowState() | Qt::WindowFullScreen);
    } else if (!isWayland()) {
        // 长截图边框和面板不需要焦点，绕过窗口管理器，可以精确定位并盖住面板
        window->setWindowFlag(Qt::X11BypassWindowManagerHint);
    }
}

void setWindowExcludedFromCapture(QWidget*, bool)
{
}

bool setupGlassBackground(QWidget* window)
{
    // GNOME 和 Wayland 合成器没有通用的背景模糊接口，保持原样
    xcb_connection_t* conn = isWayland() ? nullptr : x11Connection();
    if (!conn || !kdeBlurAvailable(conn))
        return false;
    window->setAttribute(Qt::WA_TranslucentBackground);
    window->installEventFilter(new KdeBlurFilter(window));
    return true;
}

TitleBarMode setupMergedTitleBar(QWidget* window)
{
    // 没有系统级的“标题栏并进内容”，改成无边框窗口。有合成器（Wayland 总有）时背景透明，窗口自己画圆角
    window->setWindowFlag(Qt::FramelessWindowHint);
    if (isWayland() || compositorRunning(x11Connection()))
        window->setAttribute(Qt::WA_TranslucentBackground);
    return TitleBarMode::OwnFrame;
}

QMargins titleBarInsets(QWidget* window)
{
    return QMargins(0, window->fontMetrics().height() + 18, 0, 0);
}

bool scrollCaptureSupported()
{
    return !isWayland(); // portal 截一次屏要几十毫秒（GNOME 还会存文件、闪屏），窗口也无法自己定位
}

// 开机自启：XDG autostart 规范，GNOME、KDE、Xfce 等都支持
bool autostartSupported()
{
    return true;
}

bool autostartEnabled()
{
    QFile f(autostartPath());
    return f.open(QIODevice::ReadOnly) && QString::fromUtf8(f.readAll()) == autostartEntry();
}

bool setAutostartEnabled(bool enabled)
{
    const QString path = autostartPath();
    if (!enabled)
        return !QFile::exists(path) || QFile::remove(path);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(autostartEntry().toUtf8()) > 0;
}
