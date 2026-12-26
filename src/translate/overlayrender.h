#pragma once

#include "translatetext.h"

#include <QFont>
#include <QImage>
#include <QList>

enum class FontCategory {
    Sans,
    Serif,
    Mono,
};

struct DetectedTextStyle {
    FontCategory category = FontCategory::Sans;
    QFont::Weight weight = QFont::Normal;
    bool italic = false;
    qreal pixelSize = 0;
    qreal baselineY = 0;
    bool hasBaseline = false;
    qreal linePitch = 0;
};

// 从原图和文字框里分析每段原文的字体样式（字号、粗细、斜体、无衬线/衬线/等宽、基线与行距）
QList<DetectedTextStyle> detectBlockStyles(const QImage& image, const QList<TextBlock>& blocks);

// 把译文贴回截图原处：用段落周围的背景色盖住原文，再在同一个框里按接近原图的字体样式排译文，放不下时缩小。
// translations 与 blocks 一一对应；和原文相同的段落保持不动
QImage renderTranslatedImage(const QImage& image, const QList<TextBlock>& blocks, const QStringList& translations);
