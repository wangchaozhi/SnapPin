#pragma once

class QCoreApplication;

// 根据系统语言（或环境变量 SNAPPIN_LANG=en / zh）安装内置英文翻译器。
// 中文系统默认不安装，保持原生中文界面；非中文系统自动切换为英文界面。
void installAppTranslator(QCoreApplication& app);
