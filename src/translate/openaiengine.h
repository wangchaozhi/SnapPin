#pragma once

#include "translationengine.h"

#include <QNetworkReply>
#include <QPointer>
#include <functional>

class QNetworkAccessManager;

// 大模型翻译接口：同时支持 OpenAI 兼容接口（DeepSeek、通义千问、OpenAI、本机 Ollama 等）
// 与 Google Gemini 原生 API（按接口地址自动识别）
class OpenAiEngine : public TranslationEngine {
    Q_OBJECT
public:
    using ModelsCallback = std::function<void(const QStringList& models, const QString& error)>;

    // API Key 在翻译时才从系统钥匙串读取（Linux 的钥匙环锁着时会弹出解锁，不能在启动时读）
    OpenAiEngine(const QString& baseUrl, const QString& model, QObject* parent = nullptr);

    QString name() const override;
    QString remoteHost() const override;
    QString setupError() const override;
    void translate(const QStringList& texts, const QString& target, Callback onDone) override;
    void translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone) override;

    // 从当前接口获取可用模型列表（支持 OpenAI 兼容 /models 与 Gemini 原生 /models）
    static QNetworkReply* fetchModels(QNetworkAccessManager* net, const QString& baseUrl, const QString& apiKey,
                                      QObject* context, ModelsCallback onDone);

    static QString defaultBaseUrl() { return QStringLiteral("https://api.deepseek.com"); }
    static QString defaultModel() { return QStringLiteral("deepseek-chat"); }
    static QString apiKeySecret() { return QStringLiteral("openai_api_key"); } // 旧版全局键名（用于一次性迁移）
    static QString apiKeySecretFor(const QString& baseUrl);                    // 按接口主机名隔离保存，各供应商互不覆盖
    static QString readApiKeyFor(const QString& baseUrl, bool migrateLegacy = false);

private:
    bool isGeminiNative() const;
    void sendRequest(const QStringList& texts, const QString& target, const QString& apiKey, int attempt,
                     bool allowDisableThinking, QPointer<QObject> context, bool hasContext, Callback onDone);

    QNetworkAccessManager* m_net;
    QString m_baseUrl;
    QString m_model;
};
