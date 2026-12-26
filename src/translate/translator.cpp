#include "translator.h"

#include "app/appsettings.h"
#include "openaiengine.h"
#include "translatetext.h"
#ifdef Q_OS_MACOS
#include "systemengine.h"
#endif

#include <QPointer>
#include <QSettings>
#include <memory>

namespace {
const QString kTargetKey = QStringLiteral("translate/target");
} // namespace

Translator::Translator(QObject* parent)
    : QObject(parent)
{
}

void Translator::configure(const AppSettings& s)
{
    delete m_engine;
#ifdef Q_OS_MACOS
    if (s.translateEngine == QLatin1String("system") && SystemEngine::isSupported()) {
        m_engine = new SystemEngine(this);
        return;
    }
#endif
    m_engine = new OpenAiEngine(s.openAiBaseUrl, s.openAiModel, this);
}

QString Translator::engineName() const
{
    return m_engine ? m_engine->name() : QString();
}

QString Translator::remoteHost() const
{
    return m_engine ? m_engine->remoteHost() : QString();
}

QString Translator::targetLanguage()
{
    return QSettings().value(kTargetKey, QStringLiteral("auto")).toString();
}

void Translator::setTargetLanguage(const QString& code)
{
    QSettings().setValue(kTargetKey, code);
}

void Translator::translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone)
{
    TranslateResult result;
    if (!m_engine) {
        result.error = tr("没有可用的翻译引擎");
        onDone(result);
        return;
    }
    QPointer<QObject> guard(context);
    QPointer<TranslationEngine> engine(m_engine);
    result.engine = engine->name();
    result.host = engine->remoteHost();
    result.error = engine->setupError();
    if (!result.error.isEmpty()) {
        onDone(result);
        return;
    }
    const QString lang = resolveTargetLanguage(target, texts.join(QLatin1Char('\n')));
    auto settled = std::make_shared<bool>(false);
    auto cancelConn = std::make_shared<QMetaObject::Connection>();
    auto contextConn = std::make_shared<QMetaObject::Connection>();
    // 宿主开始析构时立即封口：QObject::destroyed 早于 QPointer 置空，避免引擎在析构期同步回调访问已销毁的窗口
    if (context) {
        *contextConn = connect(context, &QObject::destroyed, this, [settled, cancelConn] {
            *settled = true;
            QObject::disconnect(*cancelConn);
        });
    }
    // 若请求进行中切换了引擎（configure 删除旧引擎），立刻回调错误，避免界面一直卡在“正在翻译…”
    *cancelConn = connect(engine, &QObject::destroyed, this, [guard, onDone, result, settled, contextConn]() mutable {
        QObject::disconnect(*contextConn);
        if (*settled || !guard)
            return;
        *settled = true;
        result.error = tr("翻译设置已更改，请重试");
        onDone(result);
    });
    engine->translate(texts, lang, context,
                      [guard, onDone, result, settled, cancelConn, contextConn](const QStringList& out,
                                                                                const QString& error) mutable {
                          QObject::disconnect(*cancelConn);
                          QObject::disconnect(*contextConn);
                          if (*settled || !guard)
                              return;
                          *settled = true;
                          result.texts = out;
                          result.error = error;
                          onDone(result);
                      });
}
