#pragma once

#include "ocr/ocrtext.h"

#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>

// 翻译用到的文字处理，与界面和引擎无关（单元测试覆盖）

struct TranslateLanguage {
    QString code;    // BCP 47：zh-Hans、en…；"auto" 表示中英互译
    QString name;    // 界面上显示的名字（用该语言自己的写法）
    QString english; // 写进大模型提示词的英文名
};
const QList<TranslateLanguage>& translateLanguages();
QString englishLanguageName(const QString& code);

// "auto"：原文以中文为主时译成英文，否则译成简体中文；其他目标原样返回
QString resolveTargetLanguage(const QString& target, const QString& text);

// 判断一段文字是否真的需要发给翻译引擎：纯数字/符号/短时间标签（如 7d、33s）/路径网址，
// 以及已经完全是目标语言文字（例如目标为 en 时的纯英文/代码、目标为 zh 时的纯中文）直接跳过
bool needsTranslation(const QString& text, const QString& targetLanguage);

// 截图上的一段文字：位置相邻、行高相近的几行合成一段，一起翻译、一起排版
struct TextBlock {
    QRectF box;            // 整段的外框（图像坐标）
    QList<QRectF> lines;   // 每个文字片段的框，覆盖译文前先擦掉
    qreal lineHeight = 0;  // 原文的平均行高，作为兜底字号参考
    QString text;          // 合并后的原文（不再按行断开）
    QStringList lineTexts; // 与 lines 一一对应的片段原文，用于逐行校准原文字号与样式
};
QList<TextBlock> groupTextBlocks(const QList<OcrFragment>& fragments, const QImage& image = QImage());

// 把多行原文接成一段：中日文直接相连，其他语言用空格，行尾的连字符去掉
QString joinLines(const QStringList& lines);

// 解析大模型返回的 JSON 字符串数组（容忍外面包了 ``` 代码块或多余的说明文字）；数量不对时返回空
QStringList parseTranslationArray(const QString& reply, int expected);
