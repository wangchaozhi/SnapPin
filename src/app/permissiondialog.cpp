#include "permissiondialog.h"

#include "appicon.h"
#include "platform/platform.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QStyleHints>
#include <QTimer>
#include <QVBoxLayout>

namespace {

bool isDarkTheme()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

QString dialogStyle(bool dark)
{
    if (dark) {
        return QStringLiteral(
            "QDialog{background:#23252a;}"
            "#PermTitle{color:#f2f3f5;font-size:16px;font-weight:600;}"
            "#PermSub{color:#a8adb8;font-size:12.5px;}"
            "#PermCard{background:#1b1d21;border:1px solid #353841;border-radius:10px;}"
            "#PermStepNum{color:#9ecbff;background:rgba(10,132,255,0.2);border-radius:10px;"
            "  font-size:11px;font-weight:700;}"
            "#PermStepText{color:#dfe2e8;font-size:12.5px;}"
            "#PermPrimary{color:#ffffff;background:#0a84ff;border:none;border-radius:7px;"
            "  padding:7px 16px;font-size:12.5px;font-weight:600;}"
            "#PermPrimary:hover{background:#2493ff;}"
            "#PermPrimary:pressed{background:#006ee6;}"
            "#PermSec{color:#e6e8ec;background:#34373e;border:1px solid #444852;border-radius:7px;"
            "  padding:7px 14px;font-size:12.5px;}"
            "#PermSec:hover{background:#40444d;}"
            "#PermGhost{color:#9ea2ab;background:transparent;border:none;border-radius:6px;"
            "  padding:7px 10px;font-size:12.5px;}"
            "#PermGhost:hover{color:#f2f3f5;background:rgba(255,255,255,0.08);}");
    }
    return QStringLiteral(
        "QDialog{background:#fcfcfd;}"
        "#PermTitle{color:#1c1e22;font-size:16px;font-weight:600;}"
        "#PermSub{color:#5e6470;font-size:12.5px;}"
        "#PermCard{background:#f4f5f8;border:1px solid #dfe2e8;border-radius:10px;}"
        "#PermStepNum{color:#0066d6;background:rgba(0,122,255,0.12);border-radius:10px;"
        "  font-size:11px;font-weight:700;}"
        "#PermStepText{color:#2c3038;font-size:12.5px;}"
        "#PermPrimary{color:#ffffff;background:#007aff;border:none;border-radius:7px;"
        "  padding:7px 16px;font-size:12.5px;font-weight:600;}"
        "#PermPrimary:hover{background:#1888ff;}"
        "#PermPrimary:pressed{background:#0066d6;}"
        "#PermSec{color:#25282e;background:#eff1f5;border:1px solid #dcdfe6;border-radius:7px;"
        "  padding:7px 14px;font-size:12.5px;}"
        "#PermSec:hover{background:#e4e7ee;}"
        "#PermGhost{color:#686d78;background:transparent;border:none;border-radius:6px;"
        "  padding:7px 10px;font-size:12.5px;}"
        "#PermGhost:hover{color:#1c1e22;background:rgba(0,0,0,0.06);}");
}

QString badgeStyle(bool granted, bool dark)
{
    if (granted) {
        return dark ? QStringLiteral("color:#6ee7b7;background:rgba(16,185,129,0.2);border-radius:10px;"
                                     "padding:2px 9px;font-size:11.5px;font-weight:600;")
                    : QStringLiteral("color:#047857;background:rgba(16,185,129,0.14);border-radius:10px;"
                                     "padding:2px 9px;font-size:11.5px;font-weight:600;");
    }
    return dark ? QStringLiteral("color:#fcd34d;background:rgba(245,158,11,0.2);border-radius:10px;"
                                 "padding:2px 9px;font-size:11.5px;font-weight:600;")
                : QStringLiteral("color:#b45309;background:rgba(245,158,11,0.15);border-radius:10px;"
                                 "padding:2px 9px;font-size:11.5px;font-weight:600;");
}

QWidget* makeStepRow(int number, const QString& text, QWidget* parent)
{
    auto* row = new QWidget(parent);
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(10);

    auto* badge = new QLabel(QString::number(number), row);
    badge->setObjectName(QStringLiteral("PermStepNum"));
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedSize(20, 20);

    auto* label = new QLabel(text, row);
    label->setObjectName(QStringLiteral("PermStepText"));
    label->setWordWrap(true);

    lay->addWidget(badge, 0, Qt::AlignTop);
    lay->addWidget(label, 1);
    return row;
}

} // namespace

ScreenPermissionDialog::ScreenPermissionDialog(const QString& iconPalette, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("权限引导 - SnapPin"));
    setWindowFlag(Qt::WindowMaximizeButtonHint, false);
    setWindowFlag(Qt::WindowFullscreenButtonHint, false);
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
    setFixedWidth(452);
    setStyleSheet(dialogStyle(isDarkTheme()));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(22, 20, 22, 18);
    root->setSpacing(14);
    root->setSizeConstraint(QLayout::SetFixedSize);

    // 顶部：应用图标 + 标题 + 实时权限状态徽章
    auto* header = new QHBoxLayout;
    header->setSpacing(12);

    auto* iconLabel = new QLabel(this);
    iconLabel->setPixmap(makeAppIcon(iconPalette).pixmap(44, 44));
    iconLabel->setFixedSize(44, 44);

    auto* titleCol = new QVBoxLayout;
    titleCol->setSpacing(4);
    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(8);

    auto* title = new QLabel(tr("需要「屏幕录制」权限"), this);
    title->setObjectName(QStringLiteral("PermTitle"));
    m_statusBadge = new QLabel(this);
    titleRow->addWidget(title);
    titleRow->addWidget(m_statusBadge);
    titleRow->addStretch();

    auto* sub = new QLabel(
        tr("SnapPin 需要 macOS 的「屏幕录制」权限才能截取屏幕、识别窗口与录制视频。所有画面均在本地处理，不会上传任何内容。"),
        this);
    sub->setObjectName(QStringLiteral("PermSub"));
    sub->setWordWrap(true);

    titleCol->addLayout(titleRow);
    titleCol->addWidget(sub);

    header->addWidget(iconLabel, 0, Qt::AlignTop);
    header->addLayout(titleCol, 1);
    root->addLayout(header);

    // 3 步操作指引卡片
    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("PermCard"));
    auto* cardLay = new QVBoxLayout(card);
    cardLay->setContentsMargins(14, 12, 14, 12);
    cardLay->setSpacing(10);
    cardLay->addWidget(makeStepRow(
        1, tr("点击下方「打开系统设置」，进入 系统设置 → 隐私与安全性 → 屏幕录制。"), card));
    cardLay->addWidget(makeStepRow(
        2, tr("打开 SnapPin 右侧开关（若列表中没有，点左下角 + 添加应用程序中的 SnapPin）。"), card));
    cardLay->addWidget(makeStepRow(
        3, tr("授权后点击下方「重启 SnapPin」使系统权限立即生效。"), card));
    root->addWidget(card);

    // 底部按钮行
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);

    m_laterBtn = new QPushButton(tr("稍后再说"), this);
    m_laterBtn->setObjectName(QStringLiteral("PermGhost"));
    connect(m_laterBtn, &QPushButton::clicked, this, &QDialog::reject);

    m_restartBtn = new QPushButton(tr("重启 SnapPin"), this);
    m_restartBtn->setObjectName(QStringLiteral("PermSec"));
    connect(m_restartBtn, &QPushButton::clicked, this, &ScreenPermissionDialog::restartApp);

    m_openBtn = new QPushButton(tr("打开系统设置"), this);
    m_openBtn->setObjectName(QStringLiteral("PermPrimary"));
    m_openBtn->setDefault(true);
    connect(m_openBtn, &QPushButton::clicked, this, [this] {
        if (m_granted)
            accept();
        else
            openSettings();
    });

    buttons->addWidget(m_laterBtn);
    buttons->addStretch();
    buttons->addWidget(m_restartBtn);
    buttons->addWidget(m_openBtn);
    root->addLayout(buttons);

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(1000);
    connect(m_pollTimer, &QTimer::timeout, this, &ScreenPermissionDialog::refreshStatus);
    m_pollTimer->start();

    refreshStatus();
}

void ScreenPermissionDialog::refreshStatus()
{
    const bool granted = hasScreenCapturePermission();
    const bool dark = isDarkTheme();
    m_granted = granted;
    m_statusBadge->setStyleSheet(badgeStyle(granted, dark));
    if (granted) {
        m_statusBadge->setText(tr("已授权"));
        m_openBtn->setText(tr("开始使用"));
        m_laterBtn->setVisible(false);
    } else {
        m_statusBadge->setText(tr("未授权"));
        m_openBtn->setText(tr("打开系统设置"));
        m_laterBtn->setVisible(true);
    }
}

void ScreenPermissionDialog::openSettings()
{
    requestScreenCapturePermission();
    openScreenCapturePermissionSettings();
}

void ScreenPermissionDialog::restartApp()
{
#ifdef Q_OS_MACOS
    QDir dir(QCoreApplication::applicationDirPath());
    if (dir.dirName() == QLatin1String("MacOS") && dir.cdUp() && dir.dirName() == QLatin1String("Contents")
        && dir.cdUp() && dir.absolutePath().endsWith(QLatin1String(".app"))) {
        // 延时 0.4s 等当前单实例退出后再重新拉起 .app
        const QString cmd = QStringLiteral("sleep 0.4; open -n \"%1\"").arg(dir.absolutePath());
        QProcess::startDetached(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), cmd});
        QApplication::quit();
        return;
    }
#endif
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    QApplication::quit();
}
