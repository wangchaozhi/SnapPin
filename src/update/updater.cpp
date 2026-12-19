#include "updater.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkReply>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>
#include <memory>

namespace {

constexpr int kReportDelayMs = 3000;
const char* const kPortableMarker = "snipmacaron.portable";

QString assetSuffix()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("-windows-x64.zip");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("-macos-arm64.dmg"); // 只有 Apple 芯片版本
#elif defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
    return QStringLiteral("-linux-x86_64.AppImage");
#else
    return QString(); // 没有对应的安装包，只打开发布页
#endif
}

QNetworkRequest apiRequest(const QUrl& url)
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SnipMacaron/" APP_VERSION));
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setTransferTimeout(30000);
    return req;
}

QString updateDir()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return QDir(base.isEmpty() ? QDir::tempPath() : base).filePath(QStringLiteral("update"));
}

bool ensurePrivateUpdateDir()
{
    const QString dir = updateDir();
    if (!QDir().mkpath(dir))
        return false;
#ifndef Q_OS_WIN
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    return true;
}

bool isHttpsUrl(const QUrl& url)
{
    return url.isValid() && url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0 && !url.host().isEmpty();
}

bool isDarkTheme()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

QString formatBytes(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

QString updateDialogStyle(bool dark)
{
    if (dark) {
        return QStringLiteral(
            "QDialog{background:#23252a;}"
            "#UpdateTitle{color:#f2f3f5;font-size:15px;font-weight:600;}"
            "#UpdateVersion{color:#9ecbff;background:rgba(10,132,255,0.18);border-radius:10px;"
            "  padding:2px 9px;font-size:12px;font-weight:600;}"
            "#UpdateSub{color:#9ea2ab;font-size:12px;}"
            "#UpdateNotes{background:#1b1d21;color:#dfe2e8;border:1px solid #363941;border-radius:8px;"
            "  padding:8px 10px;font-size:12px;}"
            "#UpdatePrimary{color:#ffffff;background:#0a84ff;border:none;border-radius:7px;"
            "  padding:6px 16px;font-size:12px;font-weight:600;}"
            "#UpdatePrimary:hover{background:#2493ff;}"
            "#UpdatePrimary:pressed{background:#006ee6;}"
            "#UpdateSec{color:#e6e8ec;background:#34373e;border:1px solid #444852;border-radius:7px;"
            "  padding:6px 14px;font-size:12px;}"
            "#UpdateSec:hover{background:#40444d;}"
            "#UpdateGhost{color:#9ea2ab;background:transparent;border:none;border-radius:6px;"
            "  padding:6px 8px;font-size:12px;}"
            "#UpdateGhost:hover{color:#f2f3f5;background:rgba(255,255,255,0.08);}"
            "QProgressBar{background:#34373e;border:none;border-radius:4px;}"
            "QProgressBar::chunk{background:#0a84ff;border-radius:4px;}");
    }
    return QStringLiteral(
        "QDialog{background:#fcfcfd;}"
        "#UpdateTitle{color:#1c1e22;font-size:15px;font-weight:600;}"
        "#UpdateVersion{color:#0066d6;background:rgba(0,122,255,0.11);border-radius:10px;"
        "  padding:2px 9px;font-size:12px;font-weight:600;}"
        "#UpdateSub{color:#686d78;font-size:12px;}"
        "#UpdateNotes{background:#f4f5f8;color:#2c3038;border:1px solid #dfe2e8;border-radius:8px;"
        "  padding:8px 10px;font-size:12px;}"
        "#UpdatePrimary{color:#ffffff;background:#007aff;border:none;border-radius:7px;"
        "  padding:6px 16px;font-size:12px;font-weight:600;}"
        "#UpdatePrimary:hover{background:#1888ff;}"
        "#UpdatePrimary:pressed{background:#0066d6;}"
        "#UpdateSec{color:#25282e;background:#eff1f5;border:1px solid #dcdfe6;border-radius:7px;"
        "  padding:6px 14px;font-size:12px;}"
        "#UpdateSec:hover{background:#e4e7ee;}"
        "#UpdateGhost{color:#686d78;background:transparent;border:none;border-radius:6px;"
        "  padding:6px 8px;font-size:12px;}"
        "#UpdateGhost:hover{color:#1c1e22;background:rgba(0,0,0,0.06);}"
        "QProgressBar{background:#e6e8ee;border:none;border-radius:4px;}"
        "QProgressBar::chunk{background:#007aff;border-radius:4px;}");
}

class UpdateDownloadDialog : public QDialog {
public:
    explicit UpdateDownloadDialog(const QString& version, const QString& assetName)
        : QDialog(nullptr)
    {
        setWindowTitle(tr("SnipMacaron 更新"));
        setWindowFlag(Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_DeleteOnClose);
        setFixedWidth(380);
        setStyleSheet(updateDialogStyle(isDarkTheme()));

        auto* icon = new QLabel(this);
        icon->setPixmap(QApplication::windowIcon().pixmap(32, 32));
        icon->setFixedSize(32, 32);

        auto* title = new QLabel(tr("正在下载 SnipMacaron %1").arg(version), this);
        title->setObjectName(QStringLiteral("UpdateTitle"));
        m_percent = new QLabel(QStringLiteral("0%"), this);
        m_percent->setObjectName(QStringLiteral("UpdateVersion"));

        auto* fileLabel = new QLabel(assetName, this);
        fileLabel->setObjectName(QStringLiteral("UpdateSub"));

        auto* titleCol = new QVBoxLayout;
        titleCol->setSpacing(2);
        auto* titleRow = new QHBoxLayout;
        titleRow->setSpacing(8);
        titleRow->addWidget(title);
        titleRow->addStretch();
        titleRow->addWidget(m_percent);
        titleCol->addLayout(titleRow);
        titleCol->addWidget(fileLabel);

        auto* header = new QHBoxLayout;
        header->setSpacing(10);
        header->addWidget(icon, 0, Qt::AlignTop);
        header->addLayout(titleCol, 1);

        m_bar = new QProgressBar(this);
        m_bar->setRange(0, 100);
        m_bar->setValue(0);
        m_bar->setTextVisible(false);
        m_bar->setFixedHeight(8);

        m_detail = new QLabel(tr("正在连接服务器…"), this);
        m_detail->setObjectName(QStringLiteral("UpdateSub"));

        auto* cancel = new QPushButton(tr("取消"), this);
        cancel->setObjectName(QStringLiteral("UpdateSec"));
        cancel->setCursor(Qt::PointingHandCursor);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);

        auto* footer = new QHBoxLayout;
        footer->addWidget(m_detail, 1);
        footer->addWidget(cancel);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 16, 18, 16);
        layout->setSpacing(12);
        layout->addLayout(header);
        layout->addWidget(m_bar);
        layout->addLayout(footer);

        m_clock.start();
    }

    void setProgress(qint64 got, qint64 total)
    {
        if (total > 0) {
            if (m_bar->maximum() == 0)
                m_bar->setRange(0, 100);
            const int pct = qBound(0, int(got * 100 / total), 100);
            m_bar->setValue(pct);
            m_percent->setText(QStringLiteral("%1%").arg(pct));
        } else {
            m_bar->setRange(0, 0);
            m_percent->setText(QStringLiteral("…"));
        }
        const qint64 elapsedMs = m_clock.elapsed();
        QString info = total > 0 ? QStringLiteral("%1 / %2").arg(formatBytes(got), formatBytes(total)) : formatBytes(got);
        if (elapsedMs > 400 && got > 0) {
            const qint64 bps = got * 1000 / elapsedMs;
            info += QStringLiteral("  ·  %1/s").arg(formatBytes(bps));
        }
        m_detail->setText(info);
    }

private:
    QProgressBar* m_bar = nullptr;
    QLabel* m_percent = nullptr;
    QLabel* m_detail = nullptr;
    QElapsedTimer m_clock;
};

// 安装脚本写的结果，重启后读取并提示
QString installLogPath()
{
    return QDir(updateDir()).filePath(QStringLiteral("update.log"));
}

// 替换程序需要所在目录可写（装在 Program Files、/usr 等目录时没有写权限）
bool isDirWritable(const QDir& dir)
{
    QFile probe(dir.filePath(QStringLiteral(".snipmacaron-write-test")));
    if (!probe.open(QIODevice::WriteOnly))
        return false;
    probe.close();
    probe.remove();
    return true;
}

#ifdef Q_OS_MACOS
// 当前程序所在的 .app（…/SnapPin.app/Contents/MacOS/SnapPin），不在 .app 里时为空
QString bundlePath()
{
    QDir dir(QCoreApplication::applicationDirPath());
    if (dir.dirName() != QLatin1String("MacOS") || !dir.cdUp() || dir.dirName() != QLatin1String("Contents") || !dir.cdUp())
        return QString();
    return dir.absolutePath().endsWith(QLatin1String(".app")) ? dir.absolutePath() : QString();
}

// 等待旧进程退出 → 解压 → 校验新包的签名与当前程序一致 → 替换 .app（失败回滚）→ 启动新版本；失败时启动原程序。
// - 旧进程 30 秒内没退出时不再启动程序（否则单实例会把启动转成一次截图）
// - 程序自己下载的文件不带隔离属性，保险起见仍清除，避免 Gatekeeper 拦截
// - 新包必须满足当前程序的签名要求（同一证书、同一 bundle ID），系统权限才能延续，也防止被替换成别人签名的程序
// 注意：脚本里不能有以 # 开头的行（shebang 除外），MSVC 会把 #ifdef 排除的原始字符串里的这种行当作预处理指令
const char* const kInstallScript = R"SH(#!/bin/sh
pid=$1; pkg=$2; app=$3
dir=$(dirname "$pkg")
staging="$dir/staging"
mnt="$dir/dmg-mount"
backup="${app%.app}.old-update.app"
exec >"$dir/update.log" 2>&1
cleanup_mount() {
    if [ -d "$mnt" ]; then
        hdiutil detach "$mnt" -quiet 2>/dev/null || hdiutil detach "$mnt" -force -quiet 2>/dev/null || true
        rm -rf "$mnt"
    fi
}
fail() { echo "failed $(date): $*"; cleanup_mount; rm -rf "$staging" "$pkg"; open "$app"; exit 1; }

i=0
while kill -0 "$pid" 2>/dev/null; do
    i=$((i + 1)); [ $i -gt 150 ] && { echo "failed $(date): old process did not exit"; exit 1; }
    sleep 0.2
done

rm -rf "$staging"
mkdir -p "$staging"
case "$pkg" in
    *.dmg)
        cleanup_mount
        mkdir -p "$mnt"
        hdiutil attach "$pkg" -nobrowse -readonly -mountpoint "$mnt" >/dev/null || fail "cannot mount $pkg"
        src=$(find "$mnt" -maxdepth 1 -name '*.app' | head -n 1)
        [ -n "$src" ] || fail "no .app in $pkg"
        ditto "$src" "$staging/$(basename "$src")" || fail "cannot copy .app from $pkg"
        cleanup_mount
        ;;
    *)
        ditto -x -k "$pkg" "$staging" || fail "cannot extract $pkg"
        ;;
esac
new=$(find "$staging" -maxdepth 1 -name '*.app' | head -n 1)
[ -n "$new" ] || fail "no .app in $pkg"
xattr -dr com.apple.quarantine "$new" 2>/dev/null
req=$(codesign -d -r- "$app" 2>/dev/null | sed -n 's/^designated => //p')
[ -n "$req" ] || fail "cannot read designated requirement of $app"
codesign --verify --deep --strict -R="$req" "$new" || fail "signature of new version does not match"

rm -rf "$backup"
mv "$app" "$backup" || fail "cannot move $app"
if ! mv "$new" "$app"; then
    rm -rf "$app"
    mv "$backup" "$app"
    fail "cannot install new version, rolled back"
fi
rm -rf "$backup" "$staging" "$pkg"
echo "updated $(date)"
open "$app"
)SH";
#elif defined(Q_OS_WIN)
// 等待旧进程退出 → 解压 → 覆盖安装目录 → 启动新版本；失败时记录日志并启动原程序
const char* const kInstallScript = R"PS(param([int]$ProcessId, [string]$Zip, [string]$Target, [string]$Exe)
$log = Join-Path ([IO.Path]::GetDirectoryName($Zip)) 'update.log'
try {
    Wait-Process -Id $ProcessId -Timeout 30 -ErrorAction SilentlyContinue
    if (Get-Process -Id $ProcessId -ErrorAction SilentlyContinue) {
        "failed $(Get-Date): old process did not exit" | Out-File $log -Encoding utf8
        exit 1
    }
    Start-Sleep -Milliseconds 300
    $staging = Join-Path ([IO.Path]::GetDirectoryName($Zip)) 'staging'
    if (Test-Path $staging) { Remove-Item $staging -Recurse -Force }
    Expand-Archive -Path $Zip -DestinationPath $staging -Force
    $items = @(Get-ChildItem $staging)
    $src = if ($items.Count -eq 1 -and $items[0].PSIsContainer) { $items[0].FullName } else { $staging }
    Copy-Item -Path (Join-Path $src '*') -Destination $Target -Recurse -Force -ErrorAction Stop
    Remove-Item $staging -Recurse -Force
    Remove-Item $Zip -Force
    "updated $(Get-Date)" | Out-File $log -Encoding utf8
} catch {
    "failed $(Get-Date): $_" | Out-File $log -Encoding utf8
}
Start-Process -FilePath $Exe
)PS";
#else
// 当前运行的 AppImage 文件（由 AppImage 运行时设置），不是 AppImage 时为空
QString appImagePath()
{
    return qEnvironmentVariable("APPIMAGE");
}

// 等待旧进程退出 → 复制到 AppImage 同目录 → 改名覆盖（原子替换，文件名不变，快捷方式继续有效）→ 启动新版本；
// 失败时启动原程序；旧进程 30 秒内没退出时不再启动。脚本里同样不能有以 # 开头的行
const char* const kInstallScript = R"SH(#!/bin/sh
pid=$1; new=$2; target=$3
dir=$(dirname "$new")
tmp="$(dirname "$target")/.$(basename "$target").update"
exec >"$dir/update.log" 2>&1
fail() { echo "failed $(date): $*"; rm -f "$tmp" "$new"; nohup "$target" >/dev/null 2>&1 & exit 1; }

i=0
while kill -0 "$pid" 2>/dev/null; do
    i=$((i + 1)); [ $i -gt 150 ] && { echo "failed $(date): old process did not exit"; exit 1; }
    sleep 0.2
done

[ "$(head -c 4 "$new" | od -An -tx1 | tr -d ' \n')" = "7f454c46" ] || fail "$new is not an AppImage"
cp "$new" "$tmp" && chmod 755 "$tmp" || fail "cannot copy new version next to $target"
mv -f "$tmp" "$target" || fail "cannot replace $target"
rm -f "$new"
echo "updated $(date)"
nohup "$target" >/dev/null 2>&1 &
)SH";
#endif

} // namespace

Updater::Updater(QObject* parent)
    : QObject(parent)
{
    // 等事件循环和托盘就绪后再提示
    QTimer::singleShot(kReportDelayMs, this, &Updater::reportLastInstall);
}

void Updater::reportLastInstall()
{
    QFile log(installLogPath());
    if (!log.open(QIODevice::ReadOnly))
        return;
    QString text = QString::fromUtf8(log.readAll());
    log.close();
    log.remove();
    text.remove(QChar(0xFEFF)); // PowerShell 写的 UTF-8 带 BOM
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
    if (last.startsWith(QLatin1String("updated")))
        emit notify(tr("SnipMacaron 已更新"), tr("当前版本 %1").arg(QStringLiteral(APP_VERSION)));
    else if (last.startsWith(QLatin1String("failed")))
        emit notify(tr("更新失败"), tr("自动安装没有完成，请到发布页手动下载。\n%1").arg(last));
}

bool Updater::canSelfInstall()
{
#ifdef Q_OS_WIN
    const QDir appDir(QCoreApplication::applicationDirPath());
    return appDir.exists(QString::fromLatin1(kPortableMarker)) && isDirWritable(appDir);
#elif defined(Q_OS_MACOS)
    // 只有 CI 打的发布包（Contents/Resources 里有标记）才覆盖，开发构建不动
    const QString bundle = bundlePath();
    if (bundle.isEmpty() || !QFile::exists(bundle + QStringLiteral("/Contents/Resources/") + QString::fromLatin1(kPortableMarker)))
        return false;
    // 从“下载”直接打开时系统会把程序转移到只读位置，这里也会失败
    if (!isDirWritable(QFileInfo(bundle).dir()) || !QFileInfo(bundle).isWritable())
        return false;
    // ad-hoc 签名（没配证书的构建）的签名要求是 cdhash，任何新版本都通不过校验
    QProcess codesign;
    codesign.start(QStringLiteral("/usr/bin/codesign"), {QStringLiteral("-d"), QStringLiteral("-r-"), bundle});
    if (!codesign.waitForFinished(5000) || codesign.exitCode() != 0)
        return false;
    return codesign.readAllStandardOutput().contains("certificate leaf");
#elif defined(Q_OS_LINUX)
    // 只替换 AppImage（发布包）；从源码编译或装进系统目录的不动
    const QString appImage = appImagePath();
    return !appImage.isEmpty() && QFileInfo(appImage).isFile() && isDirWritable(QFileInfo(appImage).dir());
#else
    return false;
#endif
}

void Updater::check(bool interactive)
{
    if (m_busy)
        return;
    m_busy = true;
    const QUrl url(QStringLiteral("https://api.github.com/repos/" SNAPPIN_GITHUB_REPO "/releases/latest"));
    QNetworkReply* reply = m_net.get(apiRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, interactive] {
        reply->deleteLater();
        handleRelease(reply, interactive);
    });
}

void Updater::handleRelease(QNetworkReply* reply, bool interactive)
{
    if (reply->error() != QNetworkReply::NoError) {
        m_busy = false;
        if (interactive)
            emit notify(tr("检查更新失败"), reply->errorString());
        return;
    }

    const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
    ReleaseInfo info;
    info.tag = obj.value(QStringLiteral("tag_name")).toString();
    info.version = QVersionNumber::fromString(info.tag.startsWith(QLatin1Char('v')) ? info.tag.mid(1) : info.tag);
    info.notes = obj.value(QStringLiteral("body")).toString();
    info.pageUrl = QUrl(obj.value(QStringLiteral("html_url")).toString());
    const QString suffix = assetSuffix();
    for (const QJsonValue& v : obj.value(QStringLiteral("assets")).toArray()) {
        const QJsonObject a = v.toObject();
        const QString name = QFileInfo(a.value(QStringLiteral("name")).toString()).fileName();
        if (suffix.isEmpty() || name.isEmpty() || !name.endsWith(suffix))
            continue;
        const QUrl assetUrl(a.value(QStringLiteral("browser_download_url")).toString());
        if (!isHttpsUrl(assetUrl))
            continue;
        info.assetName = name;
        info.assetUrl = assetUrl;
        info.assetSize = a.value(QStringLiteral("size")).toInteger();
        const QString digest = a.value(QStringLiteral("digest")).toString();
        if (digest.startsWith(QLatin1String("sha256:")))
            info.sha256 = digest.mid(7).toLatin1().toLower();
    }

    const QVersionNumber current = QVersionNumber::fromString(QStringLiteral(APP_VERSION));
    if (info.version.isNull() || info.version <= current) {
        m_busy = false;
        if (interactive)
            emit notify(tr("检查更新"), tr("当前已是最新版本（%1）").arg(current.toString()));
        return;
    }
    if (!interactive && QSettings().value(QStringLiteral("update/skipVersion")).toString() == info.version.toString()) {
        m_busy = false;
        return;
    }
    prompt(info);
}

void Updater::prompt(const ReleaseInfo& info)
{
    QDialog dlg;
    dlg.setWindowTitle(tr("SnipMacaron 更新"));
    dlg.setWindowFlag(Qt::WindowStaysOnTopHint);
    dlg.setMinimumWidth(440);
    dlg.setMaximumWidth(520);
    dlg.setStyleSheet(updateDialogStyle(isDarkTheme()));

    const bool selfInstall = canSelfInstall() && isHttpsUrl(info.assetUrl);

    auto* icon = new QLabel(&dlg);
    icon->setPixmap(QApplication::windowIcon().pixmap(44, 44));
    icon->setFixedSize(44, 44);

    auto* title = new QLabel(tr("发现新版本"), &dlg);
    title->setObjectName(QStringLiteral("UpdateTitle"));
    auto* ver = new QLabel(QStringLiteral("%1  →  %2").arg(QStringLiteral(APP_VERSION), info.version.toString()), &dlg);
    ver->setObjectName(QStringLiteral("UpdateVersion"));

    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(8);
    titleRow->addWidget(title);
    titleRow->addWidget(ver);
    titleRow->addStretch();

    auto* sub = new QLabel(selfInstall ? tr("下载完成后将自动安装并重启 SnipMacaron。")
                                       : tr("当前安装位置不支持自动替换，将打开发布页手动下载。"),
                           &dlg);
    sub->setObjectName(QStringLiteral("UpdateSub"));
    sub->setWordWrap(true);

    auto* headerText = new QVBoxLayout;
    headerText->setSpacing(4);
    headerText->addLayout(titleRow);
    headerText->addWidget(sub);

    auto* header = new QHBoxLayout;
    header->setSpacing(12);
    header->addWidget(icon, 0, Qt::AlignTop);
    header->addLayout(headerText, 1);

    auto* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(14);
    layout->addLayout(header);

    if (!info.notes.trimmed().isEmpty()) {
        auto* notes = new QTextBrowser(&dlg);
        notes->setObjectName(QStringLiteral("UpdateNotes"));
        notes->setOpenExternalLinks(true);
        notes->setMarkdown(info.notes);
        notes->setMinimumHeight(110);
        notes->setMaximumHeight(220);
        layout->addWidget(notes);
    }

    enum class Choice { Later, Skip, Update };
    Choice choice = Choice::Later;

    auto* skipBtn = new QPushButton(tr("跳过此版本"), &dlg);
    skipBtn->setObjectName(QStringLiteral("UpdateGhost"));
    skipBtn->setCursor(Qt::PointingHandCursor);
    auto* laterBtn = new QPushButton(tr("稍后"), &dlg);
    laterBtn->setObjectName(QStringLiteral("UpdateSec"));
    laterBtn->setCursor(Qt::PointingHandCursor);
    auto* updateBtn = new QPushButton(selfInstall ? tr("立即更新") : tr("打开发布页"), &dlg);
    updateBtn->setObjectName(QStringLiteral("UpdatePrimary"));
    updateBtn->setCursor(Qt::PointingHandCursor);
    updateBtn->setDefault(true);

    connect(skipBtn, &QPushButton::clicked, &dlg, [&] {
        choice = Choice::Skip;
        dlg.accept();
    });
    connect(laterBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(updateBtn, &QPushButton::clicked, &dlg, [&] {
        choice = Choice::Update;
        dlg.accept();
    });

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(skipBtn);
    buttons->addStretch();
    buttons->addWidget(laterBtn);
    buttons->addWidget(updateBtn);
    layout->addLayout(buttons);

    dlg.adjustSize();
    dlg.exec();

    if (choice == Choice::Skip) {
        m_busy = false;
        QSettings().setValue(QStringLiteral("update/skipVersion"), info.version.toString());
    } else if (choice == Choice::Update) {
        if (selfInstall) {
            download(info);
        } else {
            m_busy = false;
            if (isHttpsUrl(info.pageUrl))
                QDesktopServices::openUrl(info.pageUrl);
        }
    } else {
        m_busy = false;
    }
}

void Updater::download(const ReleaseInfo& info)
{
    if (!ensurePrivateUpdateDir()) {
        m_busy = false;
        emit notify(tr("更新失败"), tr("无法创建临时更新目录"));
        return;
    }
    const QString path = QDir(updateDir()).filePath(QFileInfo(info.assetName).fileName());
    auto* file = new QSaveFile(path, this);
    if (!file->open(QIODevice::WriteOnly)) {
        m_busy = false;
        emit notify(tr("更新失败"), tr("无法写入临时文件：%1").arg(path));
        delete file;
        return;
    }

    m_busy = true;
    QNetworkRequest req = apiRequest(info.assetUrl);
    req.setRawHeader("Accept", "application/octet-stream");
    req.setTransferTimeout(0); // 大文件下载不设总超时
    QNetworkReply* reply = m_net.get(req);

    QPointer<UpdateDownloadDialog> progress = new UpdateDownloadDialog(info.version.toString(), info.assetName);
    connect(progress, &QDialog::rejected, reply, &QNetworkReply::abort);
    progress->show();

    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto writeFailed = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file, hash, writeFailed] {
        const QByteArray data = reply->readAll();
        hash->addData(data);
        if (file->write(data) != data.size()) {
            *writeFailed = true;
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, progress, [progress, info](qint64 got, qint64 total) {
        if (!progress)
            return;
        if (total <= 0)
            total = info.assetSize;
        progress->setProgress(got, total);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, hash, writeFailed, progress, info, path] {
        m_busy = false;
        reply->deleteLater();
        const QByteArray digest = hash->result().toHex();
        if (progress)
            progress->close();

        if (*writeFailed) {
            file->cancelWriting();
            file->deleteLater();
            emit notify(tr("更新失败"), tr("写入安装包失败，磁盘空间可能不足"));
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            file->cancelWriting();
            file->deleteLater();
            if (reply->error() != QNetworkReply::OperationCanceledError)
                emit notify(tr("更新失败"), reply->errorString());
            return;
        }
        if (!info.sha256.isEmpty() && digest != info.sha256) {
            file->cancelWriting();
            file->deleteLater();
            emit notify(tr("更新失败"), tr("安装包校验失败（SHA-256 不一致），已放弃安装"));
            return;
        }
        const bool ok = file->commit();
        file->deleteLater();
        if (!ok) {
            emit notify(tr("更新失败"), tr("无法保存安装包"));
            return;
        }
        install(path);
    });
}

void Updater::install(const QString& packagePath)
{
#ifdef Q_OS_WIN
    const QString script = QDir(updateDir()).filePath(QStringLiteral("install.ps1"));
#else
    const QString script = QDir(updateDir()).filePath(QStringLiteral("install.sh"));
#endif
    QFile f(script);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit notify(tr("更新失败"), tr("无法写入安装脚本"));
        return;
    }
#ifdef Q_OS_WIN
    f.write("\xEF\xBB\xBF"); // UTF-8 BOM：Windows PowerShell 5 才能正确识别路径中的中文
#endif
    f.write(kInstallScript);
    f.close();
    QFile::remove(installLogPath());

    QProcess proc;
    const QString pid = QString::number(QCoreApplication::applicationPid());
#if defined(Q_OS_WIN)
    proc.setProgram(QStringLiteral("powershell.exe"));
    proc.setArguments({
        QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
        QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"), QStringLiteral("-File"), QDir::toNativeSeparators(script),
        QStringLiteral("-ProcessId"), pid,
        QStringLiteral("-Zip"), QDir::toNativeSeparators(packagePath),
        QStringLiteral("-Target"), QDir::toNativeSeparators(QCoreApplication::applicationDirPath()),
        QStringLiteral("-Exe"), QDir::toNativeSeparators(QCoreApplication::applicationFilePath()),
    });
#elif defined(Q_OS_MACOS)
    proc.setProgram(QStringLiteral("/bin/sh"));
    proc.setArguments({script, pid, packagePath, bundlePath()});
#else
    proc.setProgram(QStringLiteral("/bin/sh"));
    proc.setArguments({script, pid, packagePath, appImagePath()});
    // 去掉 AppImage 运行时为当前进程设置的环境（指向即将卸载的挂载目录），新版本启动时由它自己重新设置
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString appDir = env.value(QStringLiteral("APPDIR"));
    for (const QString& key : env.keys()) {
        if (key == QLatin1String("APPIMAGE") || key == QLatin1String("APPDIR") || key == QLatin1String("ARGV0")
            || key == QLatin1String("OWD") || (!appDir.isEmpty() && env.value(key).contains(appDir)))
            env.remove(key);
    }
    proc.setProcessEnvironment(env);
#endif
    if (!proc.startDetached()) {
        emit notify(tr("更新失败"), tr("无法启动安装程序"));
        return;
    }
    QApplication::quit();
}
