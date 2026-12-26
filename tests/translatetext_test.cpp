#include "translate/translatetext.h"

#include <cstdio>

static int failures = 0;

static void expect(const char* name, const QString& got, const QString& want)
{
    if (got != want) {
        std::printf("FAIL %s:\n  got  \"%s\"\n  want \"%s\"\n", name, qPrintable(got), qPrintable(want));
        ++failures;
    } else {
        std::printf("ok   %s\n", name);
    }
}

int main()
{
    // 目标语言：中文为主译成英文，其他译成中文；指定了就不变
    expect("auto zh->en", resolveTargetLanguage(QStringLiteral("auto"), QStringLiteral("打开文件 File")), QStringLiteral("en"));
    expect("auto en->zh", resolveTargetLanguage(QStringLiteral("auto"), QStringLiteral("Open the file 文")), QStringLiteral("zh-Hans"));
    expect("fixed target", resolveTargetLanguage(QStringLiteral("ja"), QStringLiteral("hello")), QStringLiteral("ja"));

    expect("join latin", joinLines({QStringLiteral("This is a"), QStringLiteral("sentence.")}), QStringLiteral("This is a sentence."));
    expect("join cjk", joinLines({QStringLiteral("这是一个"), QStringLiteral("句子。")}), QStringLiteral("这是一个句子。"));
    expect("join hyphen", joinLines({QStringLiteral("trans-"), QStringLiteral("lation")}), QStringLiteral("translation"));

    // 段落：左对齐、行距小的两行合成一段；远处的按钮单独一段；大标题不和正文合并
    const QList<OcrFragment> frags = {
        {QRectF(10, 10, 300, 40), QStringLiteral("Big Title")},
        {QRectF(10, 70, 280, 20), QStringLiteral("The quick brown fox jumps over")},
        {QRectF(10, 94, 200, 20), QStringLiteral("the lazy dog.")},
        {QRectF(400, 300, 60, 20), QStringLiteral("OK")},
    };
    const QList<TextBlock> blocks = groupTextBlocks(frags);
    expect("block count", QString::number(blocks.size()), QStringLiteral("3"));
    if (blocks.size() == 3) {
        expect("block title", blocks[0].text, QStringLiteral("Big Title"));
        expect("block paragraph", blocks[1].text, QStringLiteral("The quick brown fox jumps over the lazy dog."));
        expect("block button", blocks[2].text, QStringLiteral("OK"));
        expect("paragraph lines", QString::number(blocks[1].lines.size()), QStringLiteral("2"));
    }

    // 一行一项的列表不合并：短行、大写开头、句末标点
    const QList<TextBlock> list = groupTextBlocks({{QRectF(10, 10, 120, 20), QStringLiteral("feat/translate")},
                                                   {QRectF(10, 32, 130, 20), QStringLiteral("Remote Control")},
                                                   {QRectF(10, 54, 300, 20), QStringLiteral("This line is long enough to wrap.")},
                                                   {QRectF(10, 76, 300, 20), QStringLiteral("but this one starts a new item")}});
    expect("list kept apart", QString::number(list.size()), QStringLiteral("4"));

    // 同一行被检测切开的两段合成一句
    const QList<TextBlock> row = groupTextBlocks({{QRectF(10, 10, 60, 20), QStringLiteral("你好")},
                                                  {QRectF(80, 11, 60, 20), QStringLiteral("世界")}});
    expect("same row merged", row.value(0).text, QStringLiteral("你好世界"));

    // 带图像上下文：不同底色（如红绿 diff 行）和跨纵向分隔线不合并
    {
        QImage panelImg(300, 100, QImage::Format_ARGB32);
        panelImg.fill(QColor(22, 24, 28));
        // x=120 画一条纵向分隔线
        for (int y = 0; y < 100; ++y)
            panelImg.setPixelColor(120, y, QColor(65, 68, 76));
        const QList<TextBlock> splitCols = groupTextBlocks(
            {{QRectF(10, 20, 100, 24), QStringLiteral("左侧项")}, {QRectF(126, 20, 120, 24), QStringLiteral("右侧正文")}},
            panelImg);
        expect("vertical divider kept apart", QString::number(splitCols.size()), QStringLiteral("2"));

        QImage diffImg(400, 80, QImage::Format_ARGB32);
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 400; ++x)
                diffImg.setPixelColor(x, y, QColor(65, 28, 30));
        for (int y = 40; y < 80; ++y)
            for (int x = 0; x < 400; ++x)
                diffImg.setPixelColor(x, y, QColor(24, 62, 38));
        const QList<TextBlock> diffRows = groupTextBlocks(
            {{QRectF(10, 12, 360, 22), QStringLiteral("qreal lineHeight = 0; // 原文的平均行高，决定译文字号")},
             {QRectF(10, 44, 360, 22), QStringLiteral("qreal lineHeight = 0; // 原文的平均行高，作为兜底字号参考")}},
            diffImg);
        expect("diff bg kept apart", QString::number(diffRows.size()), QStringLiteral("2"));
    }

    // 编号列表折行的悬挂缩进合并成一段
    const QList<TextBlock> numbered = groupTextBlocks(
        {{QRectF(273, 520, 480, 24), QStringLiteral("1. 翻译速度与错误提示：大图会分批并发翻译，若接口报错（如模型名")},
         {QRectF(292, 544, 294, 24), QStringLiteral("问题）会直接显示在贴图中央，不再静默关闭；")}});
    expect("hanging indent merged", QString::number(numbered.size()), QStringLiteral("1"));

    // needsTranslation：跳过数字、时间标签、路径及已属目标语言的文本
    expect("skip pure number", QString::number(needsTranslation(QStringLiteral("156"), QStringLiteral("en"))), QStringLiteral("0"));
    expect("skip short unit", QString::number(needsTranslation(QStringLiteral("13d"), QStringLiteral("en"))), QStringLiteral("0"));
    expect("skip ascii for en", QString::number(needsTranslation(QStringLiteral("QRectF box;"), QStringLiteral("en"))), QStringLiteral("0"));
    expect("need zh for en", QString::number(needsTranslation(QStringLiteral("// 原文的平均行高"), QStringLiteral("en"))), QStringLiteral("1"));
    expect("skip zh for zh", QString::number(needsTranslation(QStringLiteral("新建对话"), QStringLiteral("zh-Hans"))), QStringLiteral("0"));
    expect("need en for zh", QString::number(needsTranslation(QStringLiteral("Open Settings"), QStringLiteral("zh-Hans"))), QStringLiteral("1"));

    expect("parse plain", parseTranslationArray(QStringLiteral("[\"a\",\"b\"]"), 2).join(u'|'), QStringLiteral("a|b"));
    expect("parse fenced", parseTranslationArray(QStringLiteral("```json\n[\"你好\"]\n```"), 1).join(u'|'), QStringLiteral("你好"));
    expect("parse think block",
           parseTranslationArray(QStringLiteral("<think>note [1]</think>\n[\"你好\",\"世界\"]"), 2).join(u'|'),
           QStringLiteral("你好|世界"));
    expect("parse numeric element", parseTranslationArray(QStringLiteral("[\"版本\", 2026]"), 2).join(u'|'),
           QStringLiteral("版本|2026"));
    expect("parse wrapped object",
           parseTranslationArray(QStringLiteral("{\"translations\":[\"一\",\"二\"]}"), 2).join(u'|'),
           QStringLiteral("一|二"));
    expect("parse indexed object",
           parseTranslationArray(QStringLiteral("{\"0\":\"甲\",\"1\":\"乙\"}"), 2).join(u'|'),
           QStringLiteral("甲|乙"));
    expect("parse wrong count", parseTranslationArray(QStringLiteral("[\"a\"]"), 2).join(u'|'), QString());
    expect("parse garbage", parseTranslationArray(QStringLiteral("sorry"), 1).join(u'|'), QString());

    return failures ? 1 : 0;
}
