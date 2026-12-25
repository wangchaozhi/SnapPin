#include "macplatform.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <mutex>

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ServiceManagement/ServiceManagement.h>

namespace {

const QString kLegacyAgentLabel = QStringLiteral("com.github.wangchaozhi.SnapPin");

QString legacyAgentPath()
{
    return QDir::homePath() + QStringLiteral("/Library/LaunchAgents/") + kLegacyAgentLabel + QStringLiteral(".plist");
}

NSWindow* nativeWindow(QWidget* w)
{
    auto* view = (__bridge NSView*)reinterpret_cast<void*>(w->winId());
    return view.window;
}

void applyLayer(QWidget* w, FloatingLayer layer, bool allowActivate)
{
    NSWindow* win = nativeWindow(w);
    if (!win)
        return;
    win.hidesOnDeactivate = NO;
    if ([win isKindOfClass:[NSPanel class]]) {
        auto* panel = static_cast<NSPanel*>(win);
        panel.floatingPanel = YES;
        panel.hidesOnDeactivate = NO;
    }
    // 跟随所有桌面空间，也能出现在其他程序的全屏空间和台前调度（Stage Manager）之上
    // （Qt 给 Tool 窗口设的 MoveToActiveSpace 与 CanJoinAllSpaces 互斥，同时设置会抛异常）
    win.collectionBehavior = (win.collectionBehavior & ~NSWindowCollectionBehaviorMoveToActiveSpace)
                             | NSWindowCollectionBehaviorCanJoinAllSpaces
                             | NSWindowCollectionBehaviorFullScreenAuxiliary
                             | NSWindowCollectionBehaviorIgnoresCycle;
    if (layer == FloatingLayer::Pin) {
        // 使用 NSFloatingWindowLevel（3）：高于所有普通应用窗口（0）和全屏空间，
        // 同时不会压住本程序弹出的模态提示框 / 确认框（同样在浮动层或模态面板层）
        win.level = NSFloatingWindowLevel;
        if (w->isVisible() && !QApplication::activeModalWidget())
            [win orderFrontRegardless];
        return;
    }
    // 截图遮罩 / 长截图面板与边框：高于菜单栏、贴图和绝大多数悬浮窗，略低于弹出菜单（下拉/右键菜单仍在之上）
    win.level = NSPopUpMenuWindowLevel - 1;
    // 多屏截图时，即使当前焦点在另一块屏幕的遮罩上，本屏遮罩仍需持续接收 mouseMoved 事件以识别窗口
    win.acceptsMouseMovedEvents = YES;
    const bool takesFocus = !w->testAttribute(Qt::WA_ShowWithoutActivating)
                            && !(w->windowFlags() & Qt::WindowDoesNotAcceptFocus);
    if (takesFocus && [win isKindOfClass:[NSPanel class]]) {
        // Qt::Tool 在 macOS 上可能带 NonactivatingPanel 标志，导致副屏遮罩无法成为 key window 而收不到 Esc
        win.styleMask &= ~NSWindowStyleMaskNonactivatingPanel;
    }
    if (allowActivate && takesFocus) {
        // 快捷键触发时前台是别的程序，不切过来遮罩收不到键盘输入
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
        [win makeKeyAndOrderFront:nil];
    } else if (w->isVisible()) {
        [win orderFrontRegardless];
    }
}

class FloatingFilter : public QObject {
public:
    FloatingFilter(QWidget* w, FloatingLayer layer)
        : QObject(w)
        , m_widget(w)
        , m_layer(layer)
    {
        // 切到其他应用时（如点击别的窗口、切换桌面空间），重新确认顶层级别，避免 Qt / 系统把置顶窗压下去；
        // 有模态弹窗（翻译确认、颜色选择、更新弹窗等）打开时不压到弹窗上面
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState) {
            if (m_widget && m_widget->isVisible() && !QApplication::activeModalWidget())
                applyLayer(m_widget, m_layer, false);
        });
    }

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        const auto type = e->type();
        if (type == QEvent::Show || type == QEvent::WinIdChange
            || (type == QEvent::WindowDeactivate && m_layer == FloatingLayer::Pin)) {
            if (type != QEvent::Show && QApplication::activeModalWidget())
                return false;
            auto* w = static_cast<QWidget*>(obj);
            const bool cursorInside = w->frameGeometry().contains(QCursor::pos());
            const bool allowActivate = (type == QEvent::Show) && (m_layer != FloatingLayer::Overlay || cursorInside);
            applyLayer(w, m_layer, allowActivate);
            if (type == QEvent::Show) {
                // Qt 在原生窗口真正显示时可能重设层级，事件循环回来后再设一次（若期间已隐藏或弹了模态窗则不再拉起）。
                // 多屏下只让当前活跃窗口（或光标所在窗口）抢占 key window，避免副屏遮罩互相抢焦点
                QTimer::singleShot(0, this, [this] {
                    if (m_widget && m_widget->isVisible() && !QApplication::activeModalWidget()) {
                        const bool inside = m_widget->frameGeometry().contains(QCursor::pos());
                        applyLayer(m_widget, m_layer, m_widget->isActiveWindow() || inside);
                    }
                });
            }
        }
        return false;
    }

private:
    QPointer<QWidget> m_widget;
    FloatingLayer m_layer;
};

// 系统毛玻璃（behind-window 混合，透出模糊后的桌面）插到 Qt 内容视图下面，铺满整个窗口（含标题栏）。
// 不用 NSGlassEffectView：它只折射同一窗口里在它下面的内容，当窗口背景时是不透明的白色；
// 也不能把它设成 contentView 再把 Qt 的视图放进去，Qt 显示窗口时会重设内容视图
class GlassFilter : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() == QEvent::Show && !m_installed) {
            auto* w = static_cast<QWidget*>(obj);
            QTimer::singleShot(0, w, [this, w] {
                if (!m_installed && install(w))
                    m_installed = true;
            }); // 等原生窗口建好
        }
        return false;
    }

private:
    static bool install(QWidget* w)
    {
        auto* content = (__bridge NSView*)reinterpret_cast<void*>(w->winId());
        NSView* frame = content.superview;
        if (!frame)
            return false;
        auto* effect = [[NSVisualEffectView alloc] initWithFrame:frame.bounds];
        effect.material = NSVisualEffectMaterialPopover;
        effect.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        effect.state = NSVisualEffectStateActive; // 窗口失去焦点时也保持模糊
        effect.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [frame addSubview:effect positioned:NSWindowBelow relativeTo:content];
        return true;
    }

    bool m_installed = false;
};

// 原生窗口建好后隐藏标题文字（标题栏本身已由 ExpandedClientAreaHint 变透明）
class MergedTitleFilter : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() == QEvent::Show) {
            NSWindow* w = nativeWindow(static_cast<QWidget*>(obj));
            w.titleVisibility = NSWindowTitleHidden;
            w.titlebarAppearsTransparent = YES; // 否则标题栏会把下面的标题行盖成模糊
        }
        return false;
    }
};

std::mutex g_excludedMutex;
QSet<quint32> g_excludedWindowIds;
std::atomic<quint64> g_excludedRevision{0};

const QString kCaptureExcludeFilterName = QStringLiteral("__snappin_capture_exclude_filter");

void registerExcludedWindow(QWidget* w, bool excluded)
{
    NSWindow* win = nativeWindow(w);
    if (!win)
        return;
    win.sharingType = excluded ? NSWindowSharingNone : NSWindowSharingReadOnly;
    const quint32 wid = quint32(win.windowNumber);
    if (wid == 0)
        return;
    std::lock_guard<std::mutex> lock(g_excludedMutex);
    const bool changed = excluded ? !g_excludedWindowIds.contains(wid) : g_excludedWindowIds.contains(wid);
    if (excluded)
        g_excludedWindowIds.insert(wid);
    else
        g_excludedWindowIds.remove(wid);
    if (changed)
        g_excludedRevision.fetch_add(1, std::memory_order_relaxed);
}

class CaptureExcludeFilter : public QObject {
public:
    explicit CaptureExcludeFilter(QWidget* w)
        : QObject(w)
        , m_widget(w)
    {
        setObjectName(kCaptureExcludeFilterName);
    }

    ~CaptureExcludeFilter() override
    {
        removeTrackedId();
    }

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() == QEvent::Show) {
            auto* w = static_cast<QWidget*>(obj);
            apply(w);
            QTimer::singleShot(0, this, [this] {
                if (m_widget && m_widget->isVisible())
                    apply(m_widget);
            });
        } else if (e->type() == QEvent::Hide) {
            removeTrackedId();
        }
        return false;
    }

private:
    void removeTrackedId()
    {
        if (m_windowId == 0)
            return;
        std::lock_guard<std::mutex> lock(g_excludedMutex);
        if (g_excludedWindowIds.remove(m_windowId))
            g_excludedRevision.fetch_add(1, std::memory_order_relaxed);
        m_windowId = 0;
    }

    void apply(QWidget* w)
    {
        NSWindow* win = nativeWindow(w);
        if (!win)
            return;
        win.sharingType = NSWindowSharingNone;
        const quint32 wid = quint32(win.windowNumber);
        if (wid != 0) {
            std::lock_guard<std::mutex> lock(g_excludedMutex);
            bool changed = false;
            if (m_windowId != 0 && m_windowId != wid && g_excludedWindowIds.remove(m_windowId))
                changed = true;
            m_windowId = wid;
            if (!g_excludedWindowIds.contains(wid)) {
                g_excludedWindowIds.insert(wid);
                changed = true;
            }
            if (changed)
                g_excludedRevision.fetch_add(1, std::memory_order_relaxed);
        }
    }

    QPointer<QWidget> m_widget;
    quint32 m_windowId = 0;
};

} // namespace

TitleBarMode setupMergedTitleBar(QWidget* window)
{
    window->setWindowFlag(Qt::ExpandedClientAreaHint);
    window->installEventFilter(new MergedTitleFilter(window));
    return TitleBarMode::OwnTitle;
}

QMargins titleBarInsets(QWidget* window)
{
    NSWindow* w = nativeWindow(window);
    NSButton* zoom = [w standardWindowButton:NSWindowZoomButton];
    if (!w || !zoom)
        return QMargins(72, 32, 0, 0);
    const int height = int(w.frame.size.height - w.contentLayoutRect.size.height);
    return QMargins(int(NSMaxX(zoom.frame)), height, 0, 0);
}

bool setupGlassBackground(QWidget* window)
{
    window->setAttribute(Qt::WA_TranslucentBackground);
    // 内容延伸到透明标题栏下面，整扇窗是一块玻璃；控件仍按安全区域避开标题栏
    window->setWindowFlag(Qt::ExpandedClientAreaHint);
    window->installEventFilter(new GlassFilter(window));
    return true;
}

Platform createPlatform()
{
    Platform p;
    p.capturer = std::make_unique<MacScreenCapturer>();
    p.windowFinder = std::make_unique<MacWindowFinder>();
    p.hotkeys = std::make_unique<MacHotkeyManager>();
    p.wheelThrottle = std::make_unique<MacWheelThrottle>();
    return p;
}

void setupFloatingWindow(QWidget* window, FloatingLayer layer)
{
    window->setAttribute(Qt::WA_MacAlwaysShowToolWindow); // Qt::Tool 窗口默认在程序失去焦点时隐藏
    window->installEventFilter(new FloatingFilter(window, layer));
}

void setWindowExcludedFromCapture(QWidget* window, bool excluded)
{
    if (!window)
        return;
    QObject* existing = window->findChild<QObject*>(kCaptureExcludeFilterName, Qt::FindDirectChildrenOnly);
    if (excluded) {
        if (!existing)
            window->installEventFilter(new CaptureExcludeFilter(window));
    } else if (existing) {
        window->removeEventFilter(existing);
        delete existing;
    }
    if (window->testAttribute(Qt::WA_WState_Created))
        registerExcludedWindow(window, excluded);
}

QSet<quint32> macExcludedCaptureWindowIds()
{
    std::lock_guard<std::mutex> lock(g_excludedMutex);
    return g_excludedWindowIds;
}

quint64 macExcludedCaptureRevision()
{
    return g_excludedRevision.load(std::memory_order_relaxed);
}

bool macAccessibilityTrusted(bool prompt)
{
    if (AXIsProcessTrusted())
        return true;
    static bool prompted = false;
    if (prompt && !prompted) {
        prompted = true;
        NSDictionary* options = @{(__bridge NSString*)kAXTrustedCheckOptionPrompt: @YES};
        AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    }
    return false;
}

bool scrollCaptureSupported()
{
    return true;
}

bool hasScreenCapturePermission()
{
    return CGPreflightScreenCaptureAccess();
}

void requestScreenCapturePermission()
{
    CGRequestScreenCaptureAccess();
}

void openScreenCapturePermissionSettings()
{
    NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
    [[NSWorkspace sharedWorkspace] openURL:url];
}

// 开机自启：使用 macOS 13+ 的 SMAppService 注册为系统登录项（系统设置 > 通用 > 登录项）
// 旧版本写入的 ~/Library/LaunchAgents plist 在新系统上容易受后台项 / TCC 限制无法拉起，切换时顺手清理
bool autostartSupported()
{
    return true;
}

bool autostartEnabled()
{
    return SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
}

bool setAutostartEnabled(bool enabled)
{
    QFile::remove(legacyAgentPath());

    SMAppService* service = SMAppService.mainAppService;
    NSError* error = nil;
    if (enabled) {
        if (service.status == SMAppServiceStatusEnabled)
            return true;
        if ([service registerAndReturnError:&error])
            return true;
        // 若用户曾在系统设置里手动禁用过，打开“登录项”页面以便重新允许
        if (service.status == SMAppServiceStatusRequiresApproval)
            [SMAppService openSystemSettingsLoginItems];
        return false;
    }
    if (service.status == SMAppServiceStatusNotRegistered)
        return true;
    return [service unregisterAndReturnError:&error];
}
