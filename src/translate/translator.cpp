#include "translator.h"

#include "app/appsettings.h"
#include "dictionary.h"
#include "localengine.h"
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
        emit engineChanged();
        return;
    }
    if (s.translateEngine == QLatin1String("system")) {
        // macOS 14/15 不支持系统翻译时，优先回落到本机离线引擎而非直接要求 API Key
        m_engine = new LocalEngine(this);
        emit engineChanged();
        return;
    }
#endif
    if (s.translateEngine == QLatin1String("local")) {
        m_engine = new LocalEngine(this);
        emit engineChanged();
        return;
    }
    m_engine = new OpenAiEngine(s.openAiBaseUrl, s.openAiModel, this);
    emit engineChanged();
}

QList<TranslateLanguage> Translator::supportedLanguages() const
{
    const QList<TranslateLanguage>& all = translateLanguages();
    if (!m_engine)
        return all;
    const QStringList allowed = m_engine->supportedLanguages();
    if (allowed.isEmpty())
        return all;
    QList<TranslateLanguage> out;
    for (const TranslateLanguage& l : all) {
        if (allowed.contains(l.code))
            out.append(l);
    }
    return out.isEmpty() ? all : out;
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
    QString effectiveTarget = target;
    const QStringList allowed = engine->supportedLanguages();
    if (!allowed.isEmpty() && !allowed.contains(effectiveTarget))
        effectiveTarget = QStringLiteral("auto");
    const QString lang = resolveTargetLanguage(effectiveTarget, texts.join(QLatin1Char('\n')));
    // 只把确实需要翻译的段落发给引擎，跳过纯数字、时间标签、网址路径及已属目标语言的英文/代码段，
    // 显著减少请求量并避免误改代码与原文
    QList<int> activeIndices;
    QStringList activeTexts;
    activeIndices.reserve(texts.size());
    activeTexts.reserve(texts.size());
    for (int i = 0; i < texts.size(); ++i) {
        if (needsTranslation(texts[i], lang)) {
            activeIndices.append(i);
            activeTexts << texts[i];
        }
    }
    if (!result.error.isEmpty()) {
        // 即使尚未配置 API Key，若待翻译内容全是英文单词且目标是中文，直接用内置离线词典毫秒级兜底
        if ((lang == QLatin1String("zh-Hans") || lang == QLatin1String("zh-Hant")) && !activeTexts.isEmpty()) {
            QStringList merged = texts;
            bool allHit = true;
            for (int k = 0; k < activeIndices.size(); ++k) {
                const QString& item = activeTexts[k];
                const QString brief = Dictionary::isLookupWord(item) ? Dictionary::instance().briefMeaning(item) : QString();
                if (brief.isEmpty()) {
                    allHit = false;
                    break;
                }
                merged[activeIndices[k]] = brief;
            }
            if (allHit) {
                result.engine = tr("内置离线词典");
                result.host.clear();
                result.error.clear();
                result.texts = merged;
                onDone(result);
                return;
            }
        }
        onDone(result);
        return;
    }
    if (activeTexts.isEmpty()) {
        result.texts = texts;
        onDone(result);
        return;
    }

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
    engine->translate(activeTexts, lang, context,
                      [guard, onDone, result, texts, activeIndices, settled, cancelConn, contextConn](
                          const QStringList& out, const QString& error) mutable {
                          QObject::disconnect(*cancelConn);
                          QObject::disconnect(*contextConn);
                          if (*settled || !guard)
                              return;
                          *settled = true;
                          result.error = error;
                          if (error.isEmpty()) {
                              QStringList merged = texts;
                              for (int k = 0; k < activeIndices.size() && k < out.size(); ++k)
                                  merged[activeIndices[k]] = out[k];
                              result.texts = merged;
                          }
                          onDone(result);
                      });
}
