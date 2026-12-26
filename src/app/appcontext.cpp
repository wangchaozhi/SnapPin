#include "appcontext.h"

#include "appicon.h"
#include "i18n.h"
#include "capture/capturesession.h"
#include "capture/scrollcapture.h"
#include "record/recordcapture.h"
#include "history/historystore.h"
#include "history/historywindow.h"
#include "imageutil.h"
#include "ocr/ocrwindow.h"
#include "ocr/textrecognizer.h"
#include "pin/pinmanager.h"
#include "pin/pinwindow.h"
#include "translate/overlayrender.h"
#include "translate/translator.h"
#include "permissiondialog.h"
#include "settingsdialog.h"
#include "update/updater.h"

#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextEdit>
#include <QUrl>
#include <QScreen>
#include <QSignalBlocker>
#include <QSystemTrayIcon>
#include <QTimer>

namespace {

constexpr int kPinHideDelayMs = 120; // 隐藏贴图后等 DWM 把它从屏幕上移除再截图
constexpr int kFirstUpdateCheckMs = 10 * 1000;          // 启动后稍等再检查，不拖慢开机
constexpr int kUpdateIntervalMs = 24 * 60 * 60 * 1000;  // 之后每天检查一次

} // namespace

AppContext::AppContext(QObject* parent)
    : QObject(parent)
    , m_platform(createPlatform())
    , m_settings(AppSettings::load())
    , m_pins(new PinManager(this))
    , m_history(new HistoryStore(this))
    , m_ocr(new TextRecognizer(this))
    , m_translator(new Translator(this))
    , m_updater(new Updater(this))
    , m_firstUpdateTimer(new QTimer(this))
    , m_updateTimer(new QTimer(this))
{
    connect(m_pins, &PinManager::editRequested, this, &AppContext::editPin);
    connect(m_pins, &PinManager::ocrRequested, this, &AppContext::recognizeText);
    connect(m_pins, &PinManager::translateRequested, this,
            [this](PinWindow* pin) { translatePin(pin, false); });
    // 贴图穿透后收不到鼠标，提示怎么恢复
    connect(m_pins, &PinManager::clickThroughEnabled, this, [this] {
        const QString keys = m_settings.hotkeys.value(QStringLiteral("toggle_click_through"));
        const QString how = keys.isEmpty()
                                ? tr("从托盘菜单“切换贴图的鼠标穿透”恢复")
                                : tr("把光标移到贴图上按 %1 恢复").arg(QKeySequence(keys).toString(QKeySequence::NativeText));
        m_tray->showMessage(tr("SnapPin"), tr("贴图已开启鼠标穿透，%1").arg(how), QSystemTrayIcon::Information, 3000);
    });
    connect(m_updater, &Updater::notify, this, [this](const QString& title, const QString& text) {
        if (m_tray)
            m_tray->showMessage(title, text, QSystemTrayIcon::Information, 4000);
    });
    m_firstUpdateTimer->setSingleShot(true);
    m_firstUpdateTimer->setInterval(kFirstUpdateCheckMs);
    connect(m_firstUpdateTimer, &QTimer::timeout, this, [this] { m_updater->check(false); });
    m_updateTimer->setInterval(kUpdateIntervalMs);
    connect(m_updateTimer, &QTimer::timeout, this, [this] { m_updater->check(false); });
}

AppContext::~AppContext()
{
    delete m_session;
    delete m_scrollSession;
    delete m_recordSession;
    delete m_historyWindow;
}

void AppContext::start()
{
    setupActions();
    setupTray();
    connect(m_platform.hotkeys.get(), &IHotkeyManager::activated, this,
            [this](const QString& id) { m_actions.trigger(id); });
    applySettings();
    if (!hasScreenCapturePermission()) {
        QTimer::singleShot(400, this, [this] {
            if (!hasScreenCapturePermission())
                showPermissionGuide();
        });
    }
}

void AppContext::setupActions()
{
    m_actions.add(QStringLiteral("capture"), tr("截图"), [this] { startCapture(); });
    m_actions.add(QStringLiteral("record_capture"), tr("录屏"), [this] { startCapture(FinishAction::Record); });
    m_actions.add(QStringLiteral("ocr_capture"), tr("截图识字"), [this] { startCapture(FinishAction::Ocr); });
    m_actions.add(QStringLiteral("translate_capture"), tr("截图翻译"), [this] { startCapture(FinishAction::Translate); });
    m_actions.add(QStringLiteral("pin_clipboard"), tr("贴图"), [this] {
        if (!m_pins->pinClipboard() && m_tray)
            m_tray->showMessage(tr("SnapPin"), tr("剪贴板中没有图片或文字"), QSystemTrayIcon::Information, 2000);
    });
    m_actions.add(QStringLiteral("toggle_pins"), tr("隐藏 / 显示全部"), [this] { m_pins->toggleVisible(); });
    m_actions.add(QStringLiteral("close_pins"), tr("关闭全部"), [this] { m_pins->closeAll(); });
    m_actions.add(QStringLiteral("restore_pin"), tr("恢复关闭的贴图"), [this] {
        if (!m_pins->restoreClosed())
            m_tray->showMessage(tr("SnapPin"), tr("没有可恢复的贴图"), QSystemTrayIcon::Information, 2000);
    });
    m_actions.add(QStringLiteral("toggle_click_through"), tr("切换鼠标穿透"), [this] {
        switch (m_pins->toggleClickThroughAt(QCursor::pos())) {
        case PinManager::ClickThroughToggle::ClearedAll:
            m_tray->showMessage(tr("SnapPin"), tr("已取消所有贴图的鼠标穿透"), QSystemTrayIcon::Information, 2000);
            break;
        case PinManager::ClickThroughToggle::Nothing:
            m_tray->showMessage(tr("SnapPin"), tr("把光标移到贴图上再按，可以切换它的鼠标穿透"),
                                QSystemTrayIcon::Information, 2000);
            break;
        default:
            break;
        }
    });
    m_actions.add(QStringLiteral("history"), tr("截图历史"), [this] { openHistory(); });
    m_actions.add(QStringLiteral("settings"), tr("设置..."), [this] { openSettings(); });
    m_actions.add(QStringLiteral("check_update"), tr("检查更新"), [this] { m_updater->check(true); });
    m_actions.add(QStringLiteral("quit"), tr("退出"), [] { QApplication::quit(); });
    // 截图会话期间的全局 Esc 兜底：即使多屏 / 全屏空间下遮罩未拿到系统键盘焦点，按 Esc 也能立刻退出截图
    m_actions.add(QStringLiteral("capture_escape"), QString(), [this] {
        if (!m_session)
            return;
        if (QWidget* focus = QApplication::focusWidget()) {
            if (qobject_cast<QTextEdit*>(focus) || qobject_cast<QPlainTextEdit*>(focus) || qobject_cast<QLineEdit*>(focus)) {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QApplication::sendEvent(focus, &press);
                return;
            }
        }
        m_session->cancel();
    });
    // 长截图会话期间的全局 Esc 退出（不抢目标窗口焦点，按 Esc 直接取消长截图）
    m_actions.add(QStringLiteral("scroll_escape"), QString(), [this] {
        if (m_scrollSession)
            m_scrollSession->cancel();
    });
}

void AppContext::setupTray()
{
    m_trayMenu = std::make_unique<QMenu>();
    m_tray = new QSystemTrayIcon(makeAppIcon(m_settings.iconPalette), this);
    m_tray->setContextMenu(m_trayMenu.get());
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
#ifdef Q_OS_WIN
        // Windows 沿用 Snipaste 的习惯：左键截图、中键贴剪贴板、右键菜单
        if (r == QSystemTrayIcon::Trigger)
            m_actions.trigger(QStringLiteral("capture"));
        else if (r == QSystemTrayIcon::MiddleClick)
            m_actions.trigger(QStringLiteral("pin_clipboard"));
#else
        // macOS / Linux 按平台惯例：单击托盘图标只弹出菜单，截图用快捷键或菜单第一项。
        // macOS 上 Qt 自己会在左右键单击时弹出菜单；Linux 左键只上报 Trigger，要手动弹出
#ifndef Q_OS_MACOS
        if (r == QSystemTrayIcon::Trigger)
            m_trayMenu->popup(QCursor::pos());
#endif
        Q_UNUSED(r)
#endif
    });
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this] {
        if (!m_quickSavedFolder.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_quickSavedFolder));
        m_quickSavedFolder.clear();
    });
    m_tray->show();
}

void AppContext::rebuildTrayMenu()
{
    m_trayMenu->clear();
    auto addActionItem = [this](QMenu* menu, const QString& actionId) -> QAction* {
        QString text = m_actions.text(actionId);
        const QString keys = m_settings.hotkeys.value(actionId);
        if (!keys.isEmpty())
            text += QLatin1Char('\t') + QKeySequence(keys).toString(QKeySequence::NativeText);
        return menu->addAction(text, this, [this, actionId] { m_actions.trigger(actionId); });
    };

    // 核心高频操作：仅保留 截图 / 录屏 / 贴图 3 项
    addActionItem(m_trayMenu.get(), QStringLiteral("capture"));
    addActionItem(m_trayMenu.get(), QStringLiteral("record_capture"));
    QAction* pinClipAct = addActionItem(m_trayMenu.get(), QStringLiteral("pin_clipboard"));

    m_trayMenu->addSeparator();

    // 识字 / 翻译 / 历史收进「更多工具」子菜单，快捷键与命令行动作照常生效
    QMenu* toolsMenu = m_trayMenu->addMenu(tr("更多工具"));
    addActionItem(toolsMenu, QStringLiteral("ocr_capture"));
    addActionItem(toolsMenu, QStringLiteral("translate_capture"));
    toolsMenu->addSeparator();
    addActionItem(toolsMenu, QStringLiteral("history"));

    // 贴图批量操作收进「贴图管理」子菜单
    QMenu* pinMenu = m_trayMenu->addMenu(tr("贴图管理"));
    QAction* togglePinsAct = addActionItem(pinMenu, QStringLiteral("toggle_pins"));
    QAction* restorePinAct = addActionItem(pinMenu, QStringLiteral("restore_pin"));
    QAction* closePinsAct = addActionItem(pinMenu, QStringLiteral("close_pins"));
    if (m_settings.hotkeys.value(QStringLiteral("toggle_click_through")).isEmpty())
        addActionItem(pinMenu, QStringLiteral("toggle_click_through"));

    // 每次展开托盘菜单时实时检测剪贴板与贴图状态，无可用内容时自动置灰（绑定到 pinClipAct，菜单重建时自动断开）
    connect(m_trayMenu.get(), &QMenu::aboutToShow, pinClipAct, [this, pinClipAct, togglePinsAct, restorePinAct, closePinsAct] {
        pinClipAct->setEnabled(PinManager::canPinClipboard());
        const bool hasPins = m_pins->count() > 0;
        togglePinsAct->setEnabled(hasPins);
        closePinsAct->setEnabled(hasPins);
        restorePinAct->setEnabled(m_pins->closedCount() > 0);
    });

    m_trayMenu->addSeparator();
    addActionItem(m_trayMenu.get(), QStringLiteral("settings"));
    addActionItem(m_trayMenu.get(), QStringLiteral("quit"));

    const QString captureKeys = m_settings.hotkeys.value(QStringLiteral("capture"));
    m_tray->setToolTip(captureKeys.isEmpty()
                           ? QStringLiteral("SnapPin " APP_VERSION)
                           : tr("SnapPin %1\n单击或按 %2 截图，中键贴剪贴板").arg(QStringLiteral(APP_VERSION), captureKeys));
}

void AppContext::applySettings()
{
    installAppTranslator(*qApp, m_settings.language);
    setupActions();
    m_platform.capturer->setBackend(m_settings.captureBackend);
    m_history->setEnabled(m_settings.historyEnabled);
    m_history->setMaxCount(m_settings.historyMax);
    m_translator->configure(m_settings);
    registerHotkeys();
    rebuildTrayMenu();
    PinWindow::setClickThroughShortcut(m_settings.hotkeys.value(QStringLiteral("toggle_click_through")));
    const QIcon icon = makeAppIcon(m_settings.iconPalette);
    m_tray->setIcon(icon);
    QApplication::setWindowIcon(icon);

    if (m_settings.autoUpdate && !m_updateTimer->isActive()) {
        m_firstUpdateTimer->start();
        m_updateTimer->start();
    } else if (!m_settings.autoUpdate) {
        m_firstUpdateTimer->stop();
        m_updateTimer->stop();
    }
}

void AppContext::registerHotkeys()
{
    m_platform.hotkeys->unregisterAll();
    const QString unavailable = m_platform.hotkeys->unavailableReason();
    if (!unavailable.isEmpty()) {
        m_tray->showMessage(tr("不支持全局快捷键"), unavailable, QSystemTrayIcon::Information, 8000);
        return;
    }
    QStringList failed;
    for (auto it = m_settings.hotkeys.cbegin(); it != m_settings.hotkeys.cend(); ++it) {
        if (it.value().isEmpty())
            continue;
        if (!m_platform.hotkeys->registerHotkey(it.key(), QKeySequence(it.value())))
            failed << QStringLiteral("%1（%2）").arg(it.value(), m_actions.text(it.key()));
    }
    if (!failed.isEmpty()) {
        m_tray->showMessage(tr("快捷键注册失败"),
                            tr("以下快捷键可能已被其他程序占用：\n%1").arg(failed.join(QLatin1Char('\n'))),
                            QSystemTrayIcon::Warning, 5000);
    }
}

void AppContext::openSettings()
{
    if (m_settingsOpen)
        return;
    m_settingsOpen = true;
    // 编辑快捷键时先注销全局快捷键，否则按下的组合键会被系统拦截
    m_platform.hotkeys->unregisterAll();

    SettingsDialog dlg(m_settings, m_actions, m_history->directory());
    connect(&dlg, &SettingsDialog::checkUpdateRequested, this, [this] { m_updater->check(true); });
    connect(&dlg, &SettingsDialog::languagePreviewChanged, this, [this](const QString&) {
        setupActions();
        rebuildTrayMenu();
    });
    if (dlg.exec() == QDialog::Accepted) {
        m_settings = dlg.settings();
        m_settings.save();
        dlg.saveSecrets();
        if (autostartSupported() && dlg.autostart() != autostartEnabled() && !setAutostartEnabled(dlg.autostart()))
            m_tray->showMessage(tr("设置"), tr("无法修改开机自启设置"), QSystemTrayIcon::Warning, 3000);
    }
    applySettings();
    m_settingsOpen = false;
}

void AppContext::openHistory()
{
    if (!m_historyWindow) {
        m_historyWindow = new HistoryWindow(m_history);
        connect(m_historyWindow, &HistoryWindow::pinRequested, this, &AppContext::pinImage);
    }
    m_historyWindow->show();
    m_historyWindow->raise();
    m_historyWindow->activateWindow();
}

CaptureSession* AppContext::newSession(PinWindow* editTarget, FinishAction copyAction)
{
    m_session = new CaptureSession(m_platform.capturer.get(), m_platform.windowFinder.get(), this);
    m_platform.hotkeys->registerHotkey(QStringLiteral("capture_escape"), QKeySequence(Qt::Key_Escape));
    QPointer<PinWindow> target(editTarget);
    connect(m_session, &CaptureSession::finished, this,
            [this, target, copyAction](const QImage& image, const QRect& rect, FinishAction action) {
                if (action == FinishAction::Copy)
                    action = copyAction;
                // 延后到遮罩销毁后再处理，避免保存对话框在遮罩事件处理中弹出
                QTimer::singleShot(0, this, [this, image, rect, action, target] {
                    handleCaptureResult(image, rect, action, target);
                });
            });
    connect(m_session, &CaptureSession::closed, this, [this, target] {
        m_platform.hotkeys->unregisterHotkey(QStringLiteral("capture_escape"));
        if (target) // 编辑结束（无论完成或取消）恢复原贴图
            target->show();
    });
    connect(m_session, &CaptureSession::closed, m_session, &QObject::deleteLater);
    return m_session;
}

void AppContext::startCapture(FinishAction copyAction)
{
    if (m_session || m_scrollSession || m_recordSession || m_settingsOpen || QApplication::activeModalWidget()) // 已在截图中，或有模态弹窗打开
        return;
    if (!ensureScreenCapturePermission())
        return;
    CaptureSession* session = newSession(nullptr, copyAction);
    session->setIncludeCursor(m_settings.captureCursor);
    session->start();
}

bool AppContext::ensureScreenCapturePermission()
{
    if (hasScreenCapturePermission())
        return true;
    showPermissionGuide();
    return false;
}

void AppContext::showPermissionGuide()
{
    if (!m_permissionDialog) {
        m_permissionDialog = new ScreenPermissionDialog(m_settings.iconPalette);
        m_permissionDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_permissionDialog->show();
    m_permissionDialog->raise();
    m_permissionDialog->activateWindow();
}

void AppContext::editPin(PinWindow* pin)
{
    if (m_session || m_scrollSession || m_recordSession || m_settingsOpen || QApplication::activeModalWidget())
        return;
    const QImage image = pin->image();
    const QPoint pos = pin->imagePos();
    CaptureSession* session = newSession(pin);
    pin->hide();
    QPointer<CaptureSession> guard(session);
    QTimer::singleShot(kPinHideDelayMs, this, [guard, image, pos] {
        if (guard)
            guard->startEdit(image, pos);
    });
}

void AppContext::handleCaptureResult(const QImage& image, const QRect& globalRect, FinishAction action,
                                     PinWindow* editTarget)
{
    if (action == FinishAction::LongCapture) {
        startLongCapture(globalRect);
        return;
    }
    if (action == FinishAction::Record) {
        startRecordCapture(globalRect);
        return;
    }
    m_history->add(image);
    switch (action) {
    case FinishAction::LongCapture:
    case FinishAction::Record:
        break;
    case FinishAction::Copy:
        QGuiApplication::clipboard()->setImage(image);
        break;
    case FinishAction::Ocr:
        recognizeText(image);
        break;
    case FinishAction::Translate:
        translatePin(m_pins->pin(image, globalRect.topLeft()), true);
        break;
    case FinishAction::Save:
        saveImageInteractive(image);
        break;
    case FinishAction::QuickSave: {
        const QString path = quickSaveImage(image);
        if (path.isEmpty()) {
            m_tray->showMessage(tr("保存失败"), tr("无法写入快速保存目录：\n%1").arg(quickSaveDir()), QSystemTrayIcon::Warning, 4000);
        } else {
            m_quickSavedFolder = QFileInfo(path).absolutePath(); // 点击通知打开所在文件夹
            m_tray->showMessage(tr("已保存"), QDir::toNativeSeparators(path), QSystemTrayIcon::Information, 3000);
        }
        break;
    }
    case FinishAction::Pin:
        if (editTarget) {
            editTarget->setImage(image);
            editTarget->moveImageTo(globalRect.topLeft());
            editTarget->show();
            editTarget->activateWindow();
        } else {
            m_pins->pin(image, globalRect.topLeft());
        }
        break;
    }
}

void AppContext::recognizeText(const QImage& image)
{
    auto* window = new OcrWindow(m_translator);
    window->show();
    window->raise();
    window->activateWindow();
    m_ocr->recognize(image, window, [window](const OcrResult& r) { window->setResult(r); });
}

void AppContext::translatePin(PinWindow* pin, bool /*closeOnFail*/)
{
    // 原文在 m_original 里时（重新翻译）用原文，不翻译译文
    const QImage image = pin->hasTranslation() ? pin->originalImage() : pin->image();
    pin->setStatus(tr("正在识别文字…"));
    QPointer<PinWindow> safePin(pin);
    auto fail = [this](const QPointer<PinWindow>& pin, const QString& message) {
        // 失败时保留贴图并把具体错误直接显示在图上（避免窗口突然消失像闪退，且 macOS 未开通知权限时也能看到原因）
        if (pin)
            pin->setStatus(message + tr("\n按 T 重试 · 双击关闭"));
        m_tray->showMessage(tr("翻译"), message, QSystemTrayIcon::Warning, 4000);
    };
    m_ocr->recognize(image, pin, [this, safePin, image, fail](const OcrResult& r) {
        if (!safePin)
            return;
        if (!r.error.isEmpty())
            return fail(safePin, r.error);
        const QList<TextBlock> blocks = groupTextBlocks(r.fragments, image);
        if (blocks.isEmpty())
            return fail(safePin, tr("没有识别到文字"));
        QStringList texts;
        for (const TextBlock& b : blocks)
            texts << b.text;
        safePin->setStatus(m_translator->remoteHost().isEmpty()
                               ? tr("正在翻译…（双击取消）")
                               : tr("正在翻译（%1）… 双击取消").arg(m_translator->remoteHost()));
        m_translator->translate(texts, Translator::targetLanguage(), safePin,
                                [safePin, image, blocks, fail](const TranslateResult& t) {
                                    if (!safePin)
                                        return;
                                    if (!t.error.isEmpty())
                                        return fail(safePin, tr("翻译失败：%1").arg(t.error));
                                    safePin->setStatus(QString());
                                    safePin->showTranslation(renderTranslatedImage(image, blocks, t.texts));
                                });
    });
}

void AppContext::startLongCapture(const QRect& globalRect)
{
    if (m_scrollSession)
        return;
    QScreen* screen = QGuiApplication::screenAt(globalRect.center());
    if (!screen)
        return;
    if (!screen->geometry().contains(globalRect) && m_tray)
        m_tray->showMessage(tr("长截图"), tr("选区跨越多块屏幕，已自动贴合当前主选区所在屏幕"), QSystemTrayIcon::Information, 2500);
    m_scrollSession = new ScrollCaptureSession(m_platform.capturer.get(), screen, globalRect, this);
    m_platform.hotkeys->registerHotkey(QStringLiteral("scroll_escape"), QKeySequence(Qt::Key_Escape));
    connect(m_scrollSession, &ScrollCaptureSession::finished, this,
            [this](const QImage& image, const QRect& rect, FinishAction action) {
                QTimer::singleShot(0, this, [this, image, rect, action] { handleCaptureResult(image, rect, action, nullptr); });
            });
    connect(m_scrollSession, &ScrollCaptureSession::closed, this, [this, session = m_scrollSession] {
        m_platform.hotkeys->unregisterHotkey(QStringLiteral("scroll_escape"));
        if (session)
            session->deleteLater();
    });
    m_scrollSession->start();
}

void AppContext::startRecordCapture(const QRect& globalRect)
{
    if (m_recordSession || m_scrollSession)
        return;
    QScreen* screen = QGuiApplication::screenAt(globalRect.center());
    if (!screen)
        return;
    if (!screen->geometry().contains(globalRect) && m_tray)
        m_tray->showMessage(tr("录屏"), tr("选区跨越多块屏幕，已自动贴合当前主选区所在屏幕"), QSystemTrayIcon::Information, 2500);
    m_recordSession = new RecordCaptureSession(m_platform.capturer.get(), m_settings, screen, globalRect, this);
    connect(m_recordSession, &RecordCaptureSession::finished, this,
            [this](const QString& path, RecordCaptureSession::Format) {
                m_quickSavedFolder = QFileInfo(path).absolutePath();
            });
    connect(m_recordSession, &RecordCaptureSession::closed, m_recordSession, &QObject::deleteLater);
    m_recordSession->start();
}

void AppContext::pinImage(QImage image)
{
    const QPoint cursor = QCursor::pos();
    QScreen* screen = QGuiApplication::screenAt(cursor);
    image.setDevicePixelRatio(screen ? screen->devicePixelRatio() : 1.0); // 按物理像素 1:1 显示
    const QSize logical = (QSizeF(image.size()) / image.devicePixelRatio()).toSize();
    m_pins->pin(image, cursor - QPoint(logical.width() / 2, logical.height() / 2));
}
