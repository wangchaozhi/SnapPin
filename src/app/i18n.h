#pragma once

#include <QList>
#include <QString>

class QCoreApplication;

struct AppLanguage {
    QString code;       // "zh" / "en" / "ja"
    QString nativeName; // 原生语言名称，不随当前界面语言翻译
};

// 支持的所有显式界面语言列表（设置页下拉框动态读取）
const QList<AppLanguage>& supportedLanguages();

// 将偏好设置（"auto" / "zh" / "en" / "ja"）解析为最终生效的语言代码
QString resolveAppLanguage(const QString& languagePref = QStringLiteral("auto"));

// 根据用户语言设置或环境变量 SNAPPIN_LANG 热切换内置翻译器（从 :/i18n/<code>.json 加载）。
// 支持运行中随时重复调用（自动卸载旧翻译器并安装新翻译器）。
void installAppTranslator(QCoreApplication& app, const QString& languagePref = QStringLiteral("auto"));
