#pragma once

#include "appsettings.h"

#include <QDialog>
#include <QMap>
#include <QPointer>

class ActionRegistry;
class ModelDownloader;
class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLineEdit;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QVBoxLayout;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(const AppSettings& settings, const ActionRegistry& actions, const QString& historyDir,
                   QWidget* parent = nullptr);

    AppSettings settings() const;
    bool autostart() const;
    void saveSecrets() const; // 点“确定”后把 API Key 写进系统钥匙串

signals:
    void checkUpdateRequested();
    void languagePreviewChanged(const QString& lang);

private:
    void rebuildUi();
    QWidget* createGeneralPage(const QString& historyDir);
    QWidget* createHotkeyPage(const ActionRegistry& actions);
    QWidget* createTranslatePage();
    void switchApiKeyForUrl(const QString& url);
    void refreshModels(bool interactive);

    AppSettings m_settings;
    const ActionRegistry& m_actions;
    QString m_historyDir;
    bool m_autostartChecked = false;
    QVBoxLayout* m_rootLayout = nullptr;
    QTabWidget* m_tabs = nullptr;
    QPushButton* m_okBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
    QCheckBox* m_autostart = nullptr;
    QCheckBox* m_autoUpdate = nullptr;
    QComboBox* m_backend = nullptr;
    QCheckBox* m_history = nullptr;
    QSpinBox* m_historyMax = nullptr;
    QCheckBox* m_cursor = nullptr;
    QComboBox* m_iconPalette = nullptr;
    QComboBox* m_language = nullptr;
    QLineEdit* m_pattern = nullptr;
    QComboBox* m_format = nullptr;
    QSpinBox* m_quality = nullptr;
    QLineEdit* m_quickDir = nullptr;
    QMap<QString, QKeySequenceEdit*> m_hotkeyEdits;
    QComboBox* m_translateEngine = nullptr;
    QLineEdit* m_openAiUrl = nullptr;
    QComboBox* m_openAiModel = nullptr;
    QPushButton* m_refreshModels = nullptr;
    QLineEdit* m_openAiKey = nullptr;
    ModelDownloader* m_downloader = nullptr;
    QNetworkAccessManager* m_net = nullptr;
    QPointer<QNetworkReply> m_modelsReply;
    QString m_currentKeySecret;
    QMap<QString, QString> m_loadedKeys;  // 从钥匙串读出的原值，按主机密钥名隔离
    QMap<QString, QString> m_pendingKeys; // 本次打开设置对话框期间编辑过的值
};
