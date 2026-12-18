#include "app/i18n.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <cstdio>

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++failures;
}

QJsonObject loadLocale(const QString& code)
{
    QFile f(QStringLiteral(":/i18n/%1.json").arg(code));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    return (err.error == QJsonParseError::NoError && doc.isObject()) ? doc.object() : QJsonObject();
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);

    // 1. 验证支持的语言元数据与资源文件完整性
    const auto& langs = supportedLanguages();
    check(langs.size() >= 3, "supportedLanguages contains zh/en/ja");

    const QJsonObject en = loadLocale(QStringLiteral("en"));
    const QJsonObject ja = loadLocale(QStringLiteral("ja"));
    check(!en.isEmpty(), "en.json loads from Qt resource");
    check(!ja.isEmpty(), "ja.json loads from Qt resource");

    const QStringList enKeys = en.keys();
    const QStringList jaKeys = ja.keys();
    const QSet<QString> enSet(enKeys.begin(), enKeys.end());
    const QSet<QString> jaSet(jaKeys.begin(), jaKeys.end());
    check(enSet == jaSet, "en.json and ja.json have identical key sets");

    bool noEmptyValues = true;
    for (const QString& k : enKeys) {
        if (en.value(k).toString().trimmed().isEmpty() || ja.value(k).toString().trimmed().isEmpty()) {
            noEmptyValues = false;
            break;
        }
    }
    check(noEmptyValues, "all EN/JA translations are non-empty");

    // 2. 验证语言热切换（zh -> en -> ja -> zh）
    qunsetenv("SNAPPIN_LANG");
    installAppTranslator(app, QStringLiteral("zh"));
    check(QCoreApplication::translate("AppContext", "截图") == QStringLiteral("截图"), "zh translation active");

    installAppTranslator(app, QStringLiteral("en"));
    check(QCoreApplication::translate("AppContext", "截图") == QStringLiteral("Capture"), "en live switch works");
    check(QCoreApplication::translate("SettingsDialog", "语言：") == QStringLiteral("Language:"), "en settings label");

    installAppTranslator(app, QStringLiteral("ja"));
    check(QCoreApplication::translate("AppContext", "截图") == QStringLiteral("キャプチャ"), "ja live switch works");
    check(QCoreApplication::translate("SettingsDialog", "语言：") == QStringLiteral("言語："), "ja settings label");

    installAppTranslator(app, QStringLiteral("zh"));
    check(QCoreApplication::translate("AppContext", "截图") == QStringLiteral("截图"), "zh restore works");

    return failures == 0 ? 0 : 1;
}
