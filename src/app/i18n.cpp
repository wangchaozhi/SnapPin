#include "i18n.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QPointer>
#include <QTranslator>

namespace {

class JsonTranslator final : public QTranslator {
public:
    explicit JsonTranslator(QObject* parent = nullptr)
        : QTranslator(parent)
    {
    }

    bool loadFromResource(const QString& langCode)
    {
        QFile f(QStringLiteral(":/i18n/%1.json").arg(langCode));
        if (!f.open(QIODevice::ReadOnly))
            return false;
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject())
            return false;
        const QJsonObject obj = doc.object();
        m_dict.clear();
        m_dict.reserve(obj.size());
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (it.value().isString())
                m_dict.insert(it.key().toUtf8(), it.value().toString());
        }
        return !m_dict.isEmpty();
    }

    QString translate(const char* /*context*/, const char* sourceText, const char* /*disambiguation*/,
                      int /*n*/) const override
    {
        if (!sourceText)
            return {};
        return m_dict.value(QByteArray(sourceText));
    }

    bool isEmpty() const override { return m_dict.isEmpty(); }

private:
    QHash<QByteArray, QString> m_dict;
};

QString matchSupportedPrefix(const QString& raw)
{
    const QString s = raw.trimmed().toLower();
    if (s.isEmpty() || s == QLatin1String("auto"))
        return {};
    for (const AppLanguage& lang : supportedLanguages()) {
        if (s == lang.code || s.startsWith(lang.code + QLatin1Char('-')) || s.startsWith(lang.code + QLatin1Char('_')))
            return lang.code;
    }
    return {};
}

QPointer<QTranslator> g_activeTranslator;

} // namespace

const QList<AppLanguage>& supportedLanguages()
{
    static const QList<AppLanguage> kLanguages = {
        {QStringLiteral("zh"), QStringLiteral("简体中文")},
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("ja"), QStringLiteral("日本語")},
    };
    return kLanguages;
}

QString resolveAppLanguage(const QString& languagePref)
{
    if (const QString forced = matchSupportedPrefix(qEnvironmentVariable("SNAPPIN_LANG")); !forced.isEmpty())
        return forced;
    if (const QString explicitLang = matchSupportedPrefix(languagePref); !explicitLang.isEmpty())
        return explicitLang;

    // 跟随系统首选显示语言（uiLanguages），未匹配到的语言默认回退英文
    const QStringList uiLangs = QLocale::system().uiLanguages();
    if (!uiLangs.isEmpty()) {
        if (const QString hit = matchSupportedPrefix(uiLangs.first()); !hit.isEmpty())
            return hit;
        return QStringLiteral("en");
    }
    switch (QLocale::system().language()) {
    case QLocale::Chinese:
        return QStringLiteral("zh");
    case QLocale::Japanese:
        return QStringLiteral("ja");
    default:
        return QStringLiteral("en");
    }
}

void installAppTranslator(QCoreApplication& app, const QString& languagePref)
{
    if (g_activeTranslator) {
        app.removeTranslator(g_activeTranslator);
        delete g_activeTranslator;
        g_activeTranslator = nullptr;
    }

    const QString code = resolveAppLanguage(languagePref);
    if (code == QLatin1String("zh"))
        return; // 源字符串本身为中文，无需安装翻译器

    auto* tr = new JsonTranslator(&app);
    if (tr->loadFromResource(code)) {
        g_activeTranslator = tr;
        app.installTranslator(tr);
    } else {
        delete tr;
    }
}
