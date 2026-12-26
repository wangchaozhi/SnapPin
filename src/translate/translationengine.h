#pragma once

#include <QObject>
#include <QStringList>
#include <functional>

// 翻译引擎接口：一次翻译一组文字（一段一条），结果在主线程回调，顺序与输入一致
class TranslationEngine : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const QStringList& texts, const QString& error)>;

    using QObject::QObject;
    virtual QString name() const = 0;       // 界面上显示的名字
    virtual QString remoteHost() const = 0; // 文字会发到的服务器域名；本机翻译为空
    virtual QString setupError() const { return QString(); } // 缺少必要的设置（比如 API Key）时说明原因
    // 支持的目标语言代码（如 "auto"、"zh-Hans"、"en"）；返回空表示支持 translateLanguages() 全部语言
    virtual QStringList supportedLanguages() const { return {}; }
    // target 是具体的语言代码（zh-Hans、en…），不会是 "auto"
    virtual void translate(const QStringList& texts, const QString& target, Callback onDone) = 0;
    // 带生命周期上下文的重载：context 销毁（如用户双击关闭贴图）时可立即中止进行中的网络请求
    virtual void translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone)
    {
        Q_UNUSED(context)
        translate(texts, target, std::move(onDone));
    }
};
