#pragma once

#include "translationengine.h"
#include "translatetext.h"

#include <QObject>
#include <QPointer>

struct AppSettings;

struct TranslateResult {
    QStringList texts; // 与请求一一对应
    QString error;     // 为空表示成功
    QString engine;    // 引擎名，界面上注明译文来源
    QString host;      // 文字发到了哪个服务器；本机翻译为空
};

// 按设置选择翻译引擎
class Translator : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const TranslateResult&)>;

    explicit Translator(QObject* parent = nullptr);

    void configure(const AppSettings& settings); // 设置变化后重建引擎
    QString engineName() const;
    QString remoteHost() const;
    // 当前翻译引擎支持的目标语言选项（供 OCR 窗口下拉列表适配）
    QList<TranslateLanguage> supportedLanguages() const;

    // 目标语言（"auto" 表示中英互译），在结果窗口里选过的会记住
    static QString targetLanguage();
    static void setTargetLanguage(const QString& code);

    // target 可以是 "auto"，按 texts 的内容决定；context 销毁后不再回调
    void translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone);

signals:
    void engineChanged();

private:
    QPointer<TranslationEngine> m_engine;
};
