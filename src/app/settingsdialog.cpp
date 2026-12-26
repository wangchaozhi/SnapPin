#include "settingsdialog.h"

#include "actionregistry.h"
#include "appicon.h"
#include "i18n.h"
#include "imageutil.h"
#include "platform/platform.h"
#include "translate/modeldownloader.h"
#include "translate/openaiengine.h"
#include "translate/secretstore.h"
#ifdef Q_OS_MACOS
#include "translate/systemengine.h"
#endif

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFocusEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QGroupBox>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QAction>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {

// 增强版快捷键输入框：Qt 默认的 QKeySequenceEdit 将内部 QLineEdit 设为只读导致不显示闪烁光标，
// 在 macOS/Windows 上点击后难以察觉是否进入录入状态。此处恢复原生闪烁光标与焦点提示，并屏蔽输入法/粘贴干扰。
class HotkeyEdit final : public QKeySequenceEdit {
public:
    HotkeyEdit(const QKeySequence& seq, QWidget* parent)
        : QKeySequenceEdit(seq, parent)
    {
        setMaximumSequenceLength(1);
        setClearButtonEnabled(true);
        m_line = findChild<QLineEdit*>();
        if (m_line) {
            m_line->setReadOnly(false);
            m_line->setAttribute(Qt::WA_InputMethodEnabled, false);
            m_line->setContextMenuPolicy(Qt::NoContextMenu);
            m_line->installEventFilter(this);
            m_line->setStyleSheet(QStringLiteral(
                "QLineEdit:focus{border:1.5px solid #007aff;border-radius:4px;padding:1px 3px;}"));
        }
    }

protected:
    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (obj == m_line) {
            if (e->type() == QEvent::FocusIn) {
                m_line->setPlaceholderText(SettingsDialog::tr("请按下快捷键…"));
                QTimer::singleShot(0, m_line, [line = m_line] {
                    if (line)
                        line->setCursorPosition(line->text().size());
                });
            } else if (e->type() == QEvent::FocusOut) {
                m_line->setPlaceholderText(QString());
            } else if (e->type() == QEvent::KeyPress) {
                keyPressEvent(static_cast<QKeyEvent*>(e));
                return true;
            } else if (e->type() == QEvent::KeyRelease) {
                keyReleaseEvent(static_cast<QKeyEvent*>(e));
                return true;
            } else if (e->type() == QEvent::InputMethod) {
                return true;
            }
        }
        return QKeySequenceEdit::eventFilter(obj, e);
    }

private:
    QLineEdit* m_line = nullptr;
};

} // namespace

SettingsDialog::SettingsDialog(const AppSettings& settings, const ActionRegistry& actions, const QString& historyDir,
                               QWidget* parent)
    : QDialog(parent)
    , m_settings(settings)
    , m_actions(actions)
    , m_historyDir(historyDir)
    , m_autostartChecked(autostartEnabled())
    , m_downloader(new ModelDownloader(this))
{
    setWindowFlags((windowFlags() | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint)
                   & ~Qt::WindowMaximizeButtonHint & ~Qt::WindowFullscreenButtonHint);
    setMinimumWidth(460);

    m_rootLayout = new QVBoxLayout(this);
    m_rootLayout->setSizeConstraint(QLayout::SetFixedSize);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okBtn = buttons->button(QDialogButtonBox::Ok);
    m_cancelBtn = buttons->button(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_rootLayout->addWidget(buttons);

    rebuildUi();
}

void SettingsDialog::rebuildUi()
{
    const int prevTab = m_tabs ? m_tabs->currentIndex() : 0;
    if (m_tabs) {
        m_rootLayout->removeWidget(m_tabs);
        delete m_tabs;
        m_tabs = nullptr;
    }
    m_hotkeyEdits.clear();

    setWindowTitle(tr("设置 - SnapPin"));
    if (m_okBtn)
        m_okBtn->setText(tr("确定"));
    if (m_cancelBtn)
        m_cancelBtn->setText(tr("取消"));

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(createGeneralPage(m_historyDir), tr("常规"));
    m_tabs->addTab(createHotkeyPage(m_actions), tr("快捷键"));
    m_tabs->addTab(createTranslatePage(), tr("翻译"));
    m_tabs->setCurrentIndex(qBound(0, prevTab, m_tabs->count() - 1));
    m_rootLayout->insertWidget(0, m_tabs);
}

QWidget* SettingsDialog::createGeneralPage(const QString& historyDir)
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);

    auto* startup = new QGroupBox(tr("启动"), page);
    auto* startupLayout = new QVBoxLayout(startup);
    m_autostart = new QCheckBox(tr("开机时自动启动"), startup);
    m_autostart->setEnabled(autostartSupported());
    m_autostart->setChecked(m_autostartChecked);
    startupLayout->addWidget(m_autostart);
    m_autoUpdate = new QCheckBox(tr("自动检查更新（当前版本 %1）").arg(QStringLiteral(APP_VERSION)), startup);
    m_autoUpdate->setChecked(m_settings.autoUpdate);
    auto* checkNow = new QPushButton(tr("检查更新"), startup);
    connect(checkNow, &QPushButton::clicked, this, &SettingsDialog::checkUpdateRequested);
    auto* updateRow = new QHBoxLayout;
    updateRow->addWidget(m_autoUpdate);
    updateRow->addStretch();
    updateRow->addWidget(checkNow);
    startupLayout->addLayout(updateRow);
    layout->addWidget(startup);

    auto* appearance = new QGroupBox(tr("外观"), page);
    auto* appearanceForm = new QFormLayout(appearance);
    m_iconPalette = new QComboBox(appearance);
    m_iconPalette->setIconSize(QSize(24, 24));
    for (const IconPalette& c : iconPalettes())
        m_iconPalette->addItem(makeAppIcon(c.id), c.name, c.id);
    m_iconPalette->setCurrentIndex(qMax(0, m_iconPalette->findData(m_settings.iconPalette)));
    m_iconPalette->setToolTip(tr("托盘和窗口图标的配色；程序文件本身的图标固定为默认配色"));
    appearanceForm->addRow(tr("图标配色："), m_iconPalette);
    m_language = new QComboBox(appearance);
    m_language->addItem(tr("跟随系统"), QStringLiteral("auto"));
    for (const AppLanguage& lang : supportedLanguages())
        m_language->addItem(lang.nativeName, lang.code);
    m_language->setCurrentIndex(qMax(0, m_language->findData(m_settings.language)));
    connect(m_language, &QComboBox::currentIndexChanged, this, [this] {
        const QString nextLang = m_language->currentData().toString();
        if (nextLang == m_settings.language)
            return;
        // 暂存当前未提交的编辑内容，立刻切换语言并刷新整个设置对话框（延后到事件循环，避免销毁自身信号源）
        m_autostartChecked = m_autostart->isChecked();
        if (m_openAiKey && !m_currentKeySecret.isEmpty())
            m_pendingKeys.insert(m_currentKeySecret, m_openAiKey->text().trimmed());
        m_settings = settings();
        m_settings.language = nextLang;
        installAppTranslator(*qApp, nextLang);
        emit languagePreviewChanged(nextLang);
        QTimer::singleShot(0, this, &SettingsDialog::rebuildUi);
    });
    appearanceForm->addRow(tr("语言："), m_language);
    layout->addWidget(appearance);

    auto* capture = new QGroupBox(tr("截图"), page);
    auto* captureForm = new QFormLayout(capture);
    m_backend = new QComboBox(capture);
    m_backend->addItem(tr("自动（DXGI 优先，失败时用 GDI）"), QStringLiteral("auto"));
    m_backend->addItem(tr("GDI（兼容性最好）"), QStringLiteral("gdi"));
    m_backend->setCurrentIndex(qMax(0, m_backend->findData(m_settings.captureBackend)));
#ifdef Q_OS_WIN
    captureForm->addRow(tr("截屏方式："), m_backend);
#else
    m_backend->hide(); // 其他平台只有一种截屏方式
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    m_cursor = new QCheckBox(tr("截图时包含鼠标指针"), capture);
#else
    m_cursor = new QCheckBox(tr("截图时包含鼠标指针（当前平台暂不支持）"), capture);
    m_cursor->setEnabled(false);
#endif
    m_cursor->setChecked(m_settings.captureCursor);
    captureForm->addRow(m_cursor);
    layout->addWidget(capture);

    auto* save = new QGroupBox(tr("保存"), page);
    auto* saveForm = new QFormLayout(save);
    m_pattern = new QLineEdit(m_settings.fileNamePattern, save);
    m_pattern->setToolTip(tr("$ 与 $ 之间按日期时间格式替换：yyyy 年、MM 月、dd 日、HH 时、mm 分、ss 秒、zzz 毫秒"));
    auto* preview = new QLabel(save);
    preview->setStyleSheet(QStringLiteral("color:gray;"));
    auto updatePreview = [this, preview] {
        preview->setText(tr("示例：%1.%2").arg(expandFileNamePattern(m_pattern->text(), QDateTime::currentDateTime()),
                                              m_format->currentData().toString()));
    };
    saveForm->addRow(tr("文件名："), m_pattern);
    m_format = new QComboBox(save);
    m_format->addItem(QStringLiteral("PNG"), QStringLiteral("png"));
    m_format->addItem(QStringLiteral("JPG"), QStringLiteral("jpg"));
    m_format->setCurrentIndex(qMax(0, m_format->findData(m_settings.saveFormat)));
    saveForm->addRow(tr("默认格式："), m_format);
    saveForm->addRow(QString(), preview);
    m_quality = new QSpinBox(save);
    m_quality->setRange(1, 100);
    m_quality->setValue(m_settings.jpgQuality);
    saveForm->addRow(tr("JPG 质量："), m_quality);
    auto updateQuality = [this] { m_quality->setEnabled(m_format->currentData().toString() == QLatin1String("jpg")); };
    connect(m_pattern, &QLineEdit::textChanged, this, updatePreview);
    connect(m_format, &QComboBox::currentIndexChanged, this, [updatePreview, updateQuality] {
        updatePreview();
        updateQuality();
    });
    updatePreview();
    updateQuality();

    m_quickDir = new QLineEdit(m_settings.quickSaveDir, save);
    m_quickDir->setPlaceholderText(QDir::toNativeSeparators(
        QDir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).filePath(QStringLiteral("SnapPin"))));
    auto* browse = new QPushButton(tr("浏览…"), save);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("快速保存目录"), m_quickDir->text());
        if (!dir.isEmpty())
            m_quickDir->setText(QDir::toNativeSeparators(dir));
    });
    auto* quickRow = new QHBoxLayout;
    quickRow->addWidget(m_quickDir);
    quickRow->addWidget(browse);
    saveForm->addRow(tr("快速保存到："), quickRow);
    layout->addWidget(save);

    auto* history = new QGroupBox(tr("截图历史"), page);
    auto* historyForm = new QFormLayout(history);
    m_history = new QCheckBox(tr("保存每次截图到历史"), history);
    m_history->setChecked(m_settings.historyEnabled);
    historyForm->addRow(m_history);
    m_historyMax = new QSpinBox(history);
    m_historyMax->setRange(1, 1000);
    m_historyMax->setValue(m_settings.historyMax);
    m_historyMax->setSuffix(tr(" 张"));
    historyForm->addRow(tr("最多保留："), m_historyMax);
    auto* openDir = new QPushButton(tr("打开历史文件夹"), history);
    connect(openDir, &QPushButton::clicked, this, [historyDir] { QDesktopServices::openUrl(QUrl::fromLocalFile(historyDir)); });
    historyForm->addRow(openDir);
    connect(m_history, &QCheckBox::toggled, m_historyMax, &QWidget::setEnabled);
    m_historyMax->setEnabled(m_history->isChecked());
    layout->addWidget(history);

    layout->addStretch();
    return page;
}

QWidget* SettingsDialog::createHotkeyPage(const ActionRegistry& actions)
{
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);
    for (const auto& d : AppSettings::hotkeyDefaults()) {
        auto* edit = new HotkeyEdit(QKeySequence(m_settings.hotkeys.value(d.action)), page);
        m_hotkeyEdits.insert(d.action, edit);
        form->addRow(actions.text(d.action) + QStringLiteral("："), edit);
    }
    auto* hint = new QLabel(tr("点击输入框后按下新的组合键；清空表示不使用快捷键。"), page);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color:gray;"));
    form->addRow(hint);
    return page;
}

QWidget* SettingsDialog::createTranslatePage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);

    auto* engineForm = new QFormLayout;
    m_translateEngine = new QComboBox(page);
#ifdef Q_OS_MACOS
    if (SystemEngine::isSupported())
        m_translateEngine->addItem(tr("macOS 系统翻译（本机离线）"), QStringLiteral("system"));
    else
        m_translateEngine->addItem(tr("macOS 系统翻译（需要 macOS 26）"), QStringLiteral("system"));
#endif
    m_translateEngine->addItem(tr("离线神经翻译（ONNX 本机免费，中英互译）"), QStringLiteral("local"));
    m_translateEngine->addItem(tr("大模型 API（OpenAI / Gemini）"), QStringLiteral("openai"));
    engineForm->addRow(tr("翻译引擎："), m_translateEngine);
    layout->addLayout(engineForm);

    auto* offline = new QGroupBox(tr("离线翻译模型"), page);
    auto* offlineLayout = new QVBoxLayout(offline);
    offlineLayout->setSpacing(8);

    auto formatMB = [](qint64 bytes) {
        return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB");
    };
    auto formatSpeed = [](double bps) {
        if (bps >= 1024.0 * 1024.0)
            return QString::number(bps / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB/s");
        if (bps >= 1024.0)
            return QString::number(bps / 1024.0, 'f', 0) + QStringLiteral(" KB/s");
        return QString();
    };

    for (const ModelPackSpec& spec : ModelDownloader::builtinPacks()) {
        const QString packId = spec.id;
        auto* header = new QHBoxLayout;
        auto* nameLabel = new QLabel(spec.displayName, offline);
        QFont nf = nameLabel->font();
        nf.setBold(true);
        nameLabel->setFont(nf);
        auto* statusLabel = new QLabel(offline);
        statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        header->addWidget(nameLabel);
        header->addStretch();
        header->addWidget(statusLabel);
        offlineLayout->addLayout(header);

        auto* bar = new QProgressBar(offline);
        bar->setRange(0, 1000);
        bar->setTextVisible(false);
        bar->setFixedHeight(10);
        auto* actionBtn = new QPushButton(offline);
        actionBtn->setFocusPolicy(Qt::NoFocus);
        auto* deleteBtn = new QPushButton(tr("删除"), offline);
        deleteBtn->setFocusPolicy(Qt::NoFocus);

        auto* row = new QHBoxLayout;
        row->addWidget(bar, 1);
        row->addWidget(actionBtn);
        row->addWidget(deleteBtn);
        offlineLayout->addLayout(row);

        auto* errorLabel = new QLabel(offline);
        errorLabel->setWordWrap(true);
        errorLabel->setStyleSheet(QStringLiteral("color:#e05252;"));
        errorLabel->hide();
        offlineLayout->addWidget(errorLabel);

        auto applyProgress = [statusLabel, errorLabel, bar, actionBtn, deleteBtn, formatMB, formatSpeed](
                                 const ModelPackProgress& p) {
            const int pct = p.totalBytes > 0 ? qBound(0, int(p.downloadedBytes * 1000 / p.totalBytes), 1000) : 0;
            bar->setValue(p.status == ModelPackStatus::Installed ? 1000 : pct);
            statusLabel->setStyleSheet(QStringLiteral("color:gray;"));
            errorLabel->setVisible(!p.error.isEmpty());
            errorLabel->setText(p.error);
            switch (p.status) {
            case ModelPackStatus::NotInstalled:
                statusLabel->setText(tr("未下载 · %1").arg(formatMB(p.totalBytes)));
                actionBtn->setText(tr("下载"));
                actionBtn->setEnabled(true);
                deleteBtn->setEnabled(false);
                break;
            case ModelPackStatus::Partial:
                statusLabel->setText(tr("已暂停 %1 / %2")
                                         .arg(formatMB(p.downloadedBytes), formatMB(p.totalBytes)));
                actionBtn->setText(tr("继续下载"));
                actionBtn->setEnabled(true);
                deleteBtn->setEnabled(true);
                break;
            case ModelPackStatus::Downloading: {
                const QString speed = formatSpeed(p.bytesPerSec);
                const QString pctText = QString::number(pct / 10) + QLatin1Char('%');
                statusLabel->setText(speed.isEmpty()
                                         ? tr("下载中 %1（%2 / %3）")
                                               .arg(pctText, formatMB(p.downloadedBytes), formatMB(p.totalBytes))
                                         : tr("下载中 %1 · %2").arg(pctText, speed));
                actionBtn->setText(tr("暂停"));
                actionBtn->setEnabled(true);
                deleteBtn->setEnabled(true);
                break;
            }
            case ModelPackStatus::Installed:
                statusLabel->setText(tr("已就绪 · %1").arg(formatMB(p.totalBytes)));
                statusLabel->setStyleSheet(QStringLiteral("color:#2da44e;"));
                actionBtn->setText(tr("已下载"));
                actionBtn->setEnabled(false);
                deleteBtn->setEnabled(true);
                break;
            }
        };

        applyProgress(m_downloader->packProgress(packId));

        connect(actionBtn, &QPushButton::clicked, page, [this, packId] {
            if (m_downloader->isDownloading(packId))
                m_downloader->pause(packId);
            else
                m_downloader->start(packId);
        });
        connect(deleteBtn, &QPushButton::clicked, page, [this, packId] { m_downloader->removePack(packId); });
        connect(m_downloader, &ModelDownloader::progressChanged, page,
                [packId, applyProgress](const QString& id, const ModelPackProgress& p) {
                    if (id == packId)
                        applyProgress(p);
                });
    }

    auto* offlineFooter = new QHBoxLayout;
    offlineFooter->addStretch();
    auto* openModelsDir = new QPushButton(tr("打开模型目录"), offline);
    openModelsDir->setFocusPolicy(Qt::NoFocus);
    connect(openModelsDir, &QPushButton::clicked, page, [] {
        const QString dir = ModelDownloader::modelsRootDir();
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    offlineFooter->addWidget(openModelsDir);
    offlineLayout->addLayout(offlineFooter);
    layout->addWidget(offline);

    auto* online = new QGroupBox(tr("大模型 API"), page);
    auto* form = new QFormLayout(online);
    // 常见服务的地址和模型名，选了直接填进去；也可以自己填任何 OpenAI 兼容的接口
    struct Preset {
        QString name, url, model;
    };
    const QList<Preset> presets = {
        {tr("Google Gemini"), QStringLiteral("https://generativelanguage.googleapis.com/v1beta"), QStringLiteral("gemini-3.5-flash-lite")},
        {tr("DeepSeek"), QStringLiteral("https://api.deepseek.com"), QStringLiteral("deepseek-chat")},
        {tr("通义千问"), QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1"), QStringLiteral("qwen-plus")},
        {tr("本机 Ollama（离线）"), QStringLiteral("http://localhost:11434/v1"), QStringLiteral("qwen2.5:7b")},
    };
    auto* preset = new QComboBox(online);
    preset->addItem(tr("自定义"));
    for (const Preset& p : presets)
        preset->addItem(p.name, QStringList{p.url, p.model});
    m_openAiUrl = new QLineEdit(m_settings.openAiBaseUrl, online);
    m_openAiUrl->setPlaceholderText(OpenAiEngine::defaultBaseUrl());
    m_openAiModel = new QComboBox(online);
    m_openAiModel->setEditable(true);
    m_openAiModel->setInsertPolicy(QComboBox::NoInsert);
    m_openAiModel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_openAiModel->lineEdit()->setPlaceholderText(OpenAiEngine::defaultModel());
    m_openAiModel->setCurrentText(m_settings.openAiModel);
    m_refreshModels = new QPushButton(tr("刷新"), online);
    m_refreshModels->setToolTip(tr("从接口自动获取最新可用模型列表"));
    m_refreshModels->setFocusPolicy(Qt::NoFocus);
    auto* modelRow = new QHBoxLayout;
    modelRow->addWidget(m_openAiModel, 1);
    modelRow->addWidget(m_refreshModels);

    m_currentKeySecret = OpenAiEngine::apiKeySecretFor(m_settings.openAiBaseUrl);
    const QString initialKey = OpenAiEngine::readApiKeyFor(m_settings.openAiBaseUrl, true);
    m_loadedKeys.insert(m_currentKeySecret, initialKey);
    m_openAiKey = new QLineEdit(initialKey, online);
    m_openAiKey->setEchoMode(QLineEdit::Password);
    m_openAiKey->setPlaceholderText(tr("本机服务（如 Ollama）可以不填"));
    auto* reveal = new QPushButton(tr("显示"), online);
    reveal->setCheckable(true);
    reveal->setFocusPolicy(Qt::NoFocus);
    connect(reveal, &QPushButton::toggled, m_openAiKey, [this, reveal](bool shown) {
        m_openAiKey->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
        reveal->setText(shown ? tr("隐藏") : tr("显示"));
    });
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(m_openAiKey);
    keyRow->addWidget(reveal);
    for (int i = 1; i < preset->count(); ++i) {
        const QStringList d = preset->itemData(i).toStringList();
        if (d.value(0) == m_settings.openAiBaseUrl) {
            preset->setCurrentIndex(i);
            break;
        }
    }
    connect(preset, &QComboBox::activated, this, [this, preset](int i) {
        const QStringList d = preset->itemData(i).toStringList();
        if (d.size() == 2) {
            m_openAiUrl->setText(d[0]);
            m_openAiModel->setCurrentText(d[1]);
            switchApiKeyForUrl(d[0]);
            refreshModels(false);
        }
    });
    connect(m_refreshModels, &QPushButton::clicked, this, [this] { refreshModels(true); });
    connect(m_openAiUrl, &QLineEdit::editingFinished, this, [this] {
        switchApiKeyForUrl(m_openAiUrl->text());
        refreshModels(false);
    });
    connect(m_openAiKey, &QLineEdit::editingFinished, this, [this] { refreshModels(false); });
    form->addRow(tr("服务："), preset);
    form->addRow(tr("接口地址："), m_openAiUrl);
    form->addRow(tr("模型："), modelRow);
    form->addRow(tr("API Key："), keyRow);
    auto* keyHint = new QLabel(tr("每个服务商的 API Key 独立保存在%1，切换服务时自动切换。").arg(secretStoreName()),
                               online);
    keyHint->setWordWrap(true);
    keyHint->setStyleSheet(QStringLiteral("color:gray;"));
    form->addRow(keyHint);
    layout->addWidget(online);

    auto* dictHint = new QLabel(tr("已内置 6 万词条离线英汉词典（OCR 窗口划词即查）。"), page);
    dictHint->setWordWrap(true);
    dictHint->setStyleSheet(QStringLiteral("color:gray;"));
    layout->addWidget(dictHint);

    auto updateEnginePanel = [this, offline, online] {
        const QString eng = m_translateEngine->currentData().toString();
        offline->setVisible(eng == QLatin1String("local"));
        online->setVisible(eng == QLatin1String("openai"));
        if (eng == QLatin1String("openai"))
            refreshModels(false);
    };
    connect(m_translateEngine, &QComboBox::currentIndexChanged, this, updateEnginePanel);
    const int engineIndex = m_translateEngine->findData(m_settings.translateEngine);
    m_translateEngine->setCurrentIndex(engineIndex >= 0 ? engineIndex : m_translateEngine->count() - 1);
    updateEnginePanel();

    layout->addStretch();
    return page;
}

void SettingsDialog::refreshModels(bool interactive)
{
    if (!m_openAiModel || !m_refreshModels)
        return;
    if (m_modelsReply) {
        m_modelsReply->abort();
        m_modelsReply = nullptr;
    }
    if (!m_net)
        m_net = new QNetworkAccessManager(this);

    m_refreshModels->setEnabled(false);
    m_refreshModels->setText(tr("获取中…"));
    m_modelsReply = OpenAiEngine::fetchModels(
        m_net, m_openAiUrl->text(), m_openAiKey->text(), this,
        [this, interactive](const QStringList& models, const QString& error) {
            m_refreshModels->setEnabled(true);
            m_refreshModels->setText(tr("刷新"));
            if (!error.isEmpty()) {
                m_refreshModels->setToolTip(tr("获取模型列表失败：%1").arg(error));
                if (interactive)
                    QMessageBox::warning(this, tr("获取模型列表"), tr("无法获取模型列表：\n%1").arg(error));
                return;
            }
            const QString current = m_openAiModel->currentText().trimmed();
            const QSignalBlocker block(m_openAiModel);
            m_openAiModel->clear();
            m_openAiModel->addItems(models);
            if (!current.isEmpty())
                m_openAiModel->setCurrentText(current);
            else if (!models.isEmpty())
                m_openAiModel->setCurrentIndex(0);
            m_refreshModels->setToolTip(tr("已获取 %1 个可用模型，点击可重新刷新").arg(models.size()));
            if (interactive)
                m_openAiModel->showPopup();
        });
    if (!m_modelsReply) {
        m_refreshModels->setEnabled(true);
        m_refreshModels->setText(tr("刷新"));
    }
}

void SettingsDialog::switchApiKeyForUrl(const QString& url)
{
    const QString nextSecret = OpenAiEngine::apiKeySecretFor(url);
    if (nextSecret == m_currentKeySecret)
        return;
    // 暂存当前服务商输入框里的 Key，再切换到目标服务商已保存的 Key
    m_pendingKeys.insert(m_currentKeySecret, m_openAiKey->text().trimmed());
    m_currentKeySecret = nextSecret;
    QString key;
    if (m_pendingKeys.contains(nextSecret)) {
        key = m_pendingKeys.value(nextSecret);
    } else if (m_loadedKeys.contains(nextSecret)) {
        key = m_loadedKeys.value(nextSecret);
    } else {
        key = OpenAiEngine::readApiKeyFor(url, false);
        m_loadedKeys.insert(nextSecret, key);
    }
    const QSignalBlocker block(m_openAiKey);
    m_openAiKey->setText(key);
}

void SettingsDialog::saveSecrets() const
{
    QMap<QString, QString> toSave = m_pendingKeys;
    toSave.insert(m_currentKeySecret, m_openAiKey->text().trimmed());
    for (auto it = toSave.cbegin(); it != toSave.cend(); ++it) {
        const QString orig = m_loadedKeys.value(it.key());
        if (it.value() != orig && !writeSecret(it.key(), it.value())) {
            QMessageBox::warning(const_cast<SettingsDialog*>(this), tr("保存失败"),
                                 tr("无法将 API Key 写入%1。").arg(secretStoreName()));
            break;
        }
    }
}

AppSettings SettingsDialog::settings() const
{
    AppSettings s = m_settings;
    for (auto it = m_hotkeyEdits.cbegin(); it != m_hotkeyEdits.cend(); ++it)
        s.hotkeys[it.key()] = it.value()->keySequence().toString(QKeySequence::PortableText);
    s.captureBackend = m_backend->currentData().toString();
    s.historyEnabled = m_history->isChecked();
    s.historyMax = m_historyMax->value();
    s.autoUpdate = m_autoUpdate->isChecked();
    s.captureCursor = m_cursor->isChecked();
    s.iconPalette = m_iconPalette->currentData().toString();
    s.language = m_language->currentData().toString();
    s.fileNamePattern = m_pattern->text().trimmed().isEmpty() ? AppSettings().fileNamePattern : m_pattern->text().trimmed();
    s.saveFormat = m_format->currentData().toString();
    s.jpgQuality = m_quality->value();
    s.quickSaveDir = m_quickDir->text().trimmed();
    s.translateEngine = m_translateEngine->currentData().toString();
    s.openAiBaseUrl = m_openAiUrl->text().trimmed();
    s.openAiModel = m_openAiModel->currentText().trimmed();
    return s;
}

bool SettingsDialog::autostart() const
{
    return m_autostart->isChecked();
}
