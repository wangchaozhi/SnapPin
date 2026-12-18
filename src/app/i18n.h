#pragma once

#include <QString>

class QCoreApplication;

// 根据用户语言设置（"auto" / "zh" / "en" / "ja"）或环境变量 SNAPPIN_LANG 热切换内置翻译器。
// 支持运行中随时重复调用（自动卸载旧翻译器并安装新翻译器）。
void installAppTranslator(QCoreApplication& app, const QString& languagePref = QStringLiteral("auto"));
