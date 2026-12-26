#pragma once

#include "translationengine.h"

#include <QThreadPool>
#include <QTimer>
#include <memory>

class MarianMtModel;

// 本机离线神经翻译引擎：基于 ONNX Runtime 运行按需下载的 OPUS-MT 中英模型包，零网络依赖
class LocalEngine final : public TranslationEngine {
    Q_OBJECT
public:
    explicit LocalEngine(QObject* parent = nullptr);
    ~LocalEngine() override;

    QString name() const override;
    QString remoteHost() const override { return {}; }
    QString setupError() const override;
    QStringList supportedLanguages() const override
    {
        return {QStringLiteral("auto"), QStringLiteral("zh-Hans"), QStringLiteral("en")};
    }
    void translate(const QStringList& texts, const QString& target, Callback onDone) override;
    void translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone) override;

private:
    QThreadPool m_pool;
    QTimer m_idle;
    QString m_loadedPack;
    std::unique_ptr<MarianMtModel> m_model;
};
