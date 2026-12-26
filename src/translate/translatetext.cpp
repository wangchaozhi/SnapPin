#include "translatetext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QRegularExpression>
#include <QtMath>
#include <algorithm>
#include <numeric>

namespace {

bool isHan(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x3400 && u <= 0x4DBF) || (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0xF900 && u <= 0xFAFF);
}

bool isCjk(QChar c)
{
    const ushort u = c.unicode();
    return isHan(c) || (u >= 0x3000 && u <= 0x30FF) || (u >= 0xFF00 && u <= 0xFFEF);
}

int findRoot(QList<int>& parent, int i)
{
    while (parent[i] != i)
        i = parent[i] = parent[parent[i]];
    return i;
}

int rgbDist(QRgb a, QRgb b)
{
    return qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b)) + qAbs(qBlue(a) - qBlue(b));
}

// 片段内部多数像素的背景色（文字墨水通常只占 10%~25%，取各通道中位数即可准确命中所在行的底色）
QRgb sampleFragmentBg(const QImage& img, const QRectF& box)
{
    QRect r = box.toAlignedRect().intersected(img.rect());
    if (r.isEmpty())
        return qRgb(0, 0, 0);
    if (r.height() >= 8)
        r.adjust(0, 2, 0, -2);
    const int stepX = qMax(1, r.width() / 24);
    const int stepY = qMax(1, r.height() / 8);
    QList<int> rs, gs, bs;
    for (int y = r.top(); y <= r.bottom(); y += stepY) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = r.left(); x <= r.right(); x += stepX) {
            const QRgb p = row[x];
            rs << qRed(p);
            gs << qGreen(p);
            bs << qBlue(p);
        }
    }
    if (rs.isEmpty())
        return qRgb(0, 0, 0);
    auto mid = [](QList<int>& v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    return qRgb(mid(rs), mid(gs), mid(bs));
}

// 检查左右两个片段之间的空隙里是否存在明显的纵向分隔线或跨面板底色跳变
bool hasVerticalDividerBetween(const QImage& img, const QRectF& leftBox, const QRectF& rightBox, QRgb bg)
{
    const int x0 = qMax(0, qCeil(leftBox.right()) + 1);
    const int x1 = qMin(img.width() - 1, qFloor(rightBox.left()) - 1);
    const int y0 = qMax(0, qRound(qMin(leftBox.top(), rightBox.top())) - 2);
    const int y1 = qMin(img.height() - 1, qRound(qMax(leftBox.bottom(), rightBox.bottom())) + 2);
    if (x1 < x0 || y1 - y0 < 4)
        return false;
    const int spanH = y1 - y0 + 1;
    for (int x = x0; x <= x1; ++x) {
        int diff = 0;
        for (int y = y0; y <= y1; ++y) {
            const QRgb p = reinterpret_cast<const QRgb*>(img.constScanLine(y))[x];
            if (rgbDist(p, bg) > 20)
                ++diff;
        }
        if (diff * 10 >= spanH * 6)
            return true;
    }
    return false;
}

// 检查上下两行之间的空隙里是否存在明显的横向分隔线
bool hasHorizontalDividerBetween(const QImage& img, const QRectF& upperBox, const QRectF& lowerBox, QRgb bg)
{
    const int y0 = qMax(0, qCeil(upperBox.bottom()) + 1);
    const int y1 = qMin(img.height() - 1, qFloor(lowerBox.top()) - 1);
    const int x0 = qMax(0, qRound(qMax(upperBox.left(), lowerBox.left())));
    const int x1 = qMin(img.width() - 1, qRound(qMin(upperBox.right(), lowerBox.right())));
    if (y1 < y0 || x1 - x0 < 8)
        return false;
    const int spanW = x1 - x0 + 1;
    const int step = qMax(1, spanW / 40);
    for (int y = y0; y <= y1; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        int total = 0;
        int diff = 0;
        for (int x = x0; x <= x1; x += step) {
            ++total;
            if (rgbDist(row[x], bg) > 20)
                ++diff;
        }
        if (total > 0 && diff * 10 >= total * 6)
            return true;
    }
    return false;
}

bool startsWithListMarker(const QString& s)
{
    static const QRegularExpression kListRe(QStringLiteral("^(\\d+[\\.、\\)]\\s*|[•·\\-\\*▪▸]\\s+)"));
    return kListRe.match(s).hasMatch();
}

} // namespace

const QList<TranslateLanguage>& translateLanguages()
{
    static const QList<TranslateLanguage> langs = {
        {QStringLiteral("auto"), QObject::tr("中文 ↔ 英文"), QString()},
        {QStringLiteral("zh-Hans"), QStringLiteral("简体中文"), QStringLiteral("Simplified Chinese")},
        {QStringLiteral("zh-Hant"), QStringLiteral("繁體中文"), QStringLiteral("Traditional Chinese")},
        {QStringLiteral("en"), QStringLiteral("English"), QStringLiteral("English")},
        {QStringLiteral("ja"), QStringLiteral("日本語"), QStringLiteral("Japanese")},
        {QStringLiteral("ko"), QStringLiteral("한국어"), QStringLiteral("Korean")},
        {QStringLiteral("fr"), QStringLiteral("Français"), QStringLiteral("French")},
        {QStringLiteral("de"), QStringLiteral("Deutsch"), QStringLiteral("German")},
        {QStringLiteral("es"), QStringLiteral("Español"), QStringLiteral("Spanish")},
        {QStringLiteral("ru"), QStringLiteral("Русский"), QStringLiteral("Russian")},
    };
    return langs;
}

QString englishLanguageName(const QString& code)
{
    for (const TranslateLanguage& l : translateLanguages()) {
        if (l.code == code)
            return l.english;
    }
    return code;
}

QString resolveTargetLanguage(const QString& target, const QString& text)
{
    if (target != QLatin1String("auto"))
        return target;
    int han = 0;
    int letters = 0;
    for (QChar c : text) {
        if (isHan(c))
            ++han;
        if (c.isLetter())
            ++letters;
    }
    // 中文一个字的信息量抵得上好几个字母，汉字占到三成就算中文为主
    return letters > 0 && han * 10 >= letters * 3 ? QStringLiteral("en") : QStringLiteral("zh-Hans");
}

bool needsTranslation(const QString& text, const QString& targetLanguage)
{
    const QString s = text.trimmed();
    if (s.isEmpty())
        return false;

    int letters = 0;
    int han = 0;
    int nonAsciiLetters = 0;
    int nonCjkLetters = 0;
    for (QChar c : s) {
        if (!c.isLetter())
            continue;
        ++letters;
        if (isHan(c))
            ++han;
        if (c.unicode() > 0x7F)
            ++nonAsciiLetters;
        if (!isCjk(c))
            ++nonCjkLetters;
    }
    if (letters == 0)
        return false; // 纯数字、符号、行号（如 "24"、"+10"、"+2-1"）

    // 短时间/单位标签（如 "1d"、"7d"、"13d"、"33s"、"2m"、"40px"）无需翻译
    static const QRegularExpression kShortUnitRe(QStringLiteral("^\\d+(?:\\.\\d+)?[A-Za-z]{1,2}$"));
    if (kShortUnitRe.match(s).hasMatch())
        return false;

    // 不含空格的纯 ASCII 网址或路径（如 "antigravity.google/i18n"、"/Users/..."）无需翻译
    if (nonAsciiLetters == 0 && !s.contains(QLatin1Char(' '))
        && (s.contains(QLatin1String("://")) || s.startsWith(QLatin1Char('/'))
            || (s.contains(QLatin1Char('/')) && s.contains(QLatin1Char('.'))))) {
        return false;
    }

    if (targetLanguage == QLatin1String("en"))
        return nonAsciiLetters > 0; // 纯 ASCII 英文/代码无需再译成英文
    if (targetLanguage == QLatin1String("zh-Hans") || targetLanguage == QLatin1String("zh-Hant"))
        return nonCjkLetters > 0 || han == 0; // 纯中文无需再译成中文
    return true;
}

QString joinLines(const QStringList& lines)
{
    QString out;
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (out.isEmpty()) {
            out = line;
        } else if (out.endsWith(QLatin1Char('-')) && out.size() > 1 && out.at(out.size() - 2).isLetter()
                   && line.front().isLower()) {
            out.chop(1); // 英文单词跨行时的连字符
            out += line;
        } else if (isCjk(out.back()) || isCjk(line.front())) {
            out += line;
        } else {
            out += QLatin1Char(' ') + line;
        }
    }
    return out;
}

QList<TextBlock> groupTextBlocks(const QList<OcrFragment>& input, const QImage& image)
{
    QList<OcrFragment> frags;
    for (const OcrFragment& f : input) {
        if (!f.text.trimmed().isEmpty() && f.box.height() > 0)
            frags.append(f);
    }
    const int n = int(frags.size());
    QList<int> parent(n);
    std::iota(parent.begin(), parent.end(), 0);
    auto unite = [&](int a, int b) { parent[findRoot(parent, a)] = findRoot(parent, b); };

    const bool hasImg = !image.isNull();
    QImage src;
    QList<QRgb> fragBg;
    if (hasImg) {
        src = (image.format() == QImage::Format_RGB32 || image.format() == QImage::Format_ARGB32)
                  ? image
                  : image.convertToFormat(QImage::Format_ARGB32);
        fragBg.reserve(n);
        for (const OcrFragment& f : frags)
            fragBg.append(sampleFragmentBg(src, f.box));
    }

    for (int i = 0; i < n; ++i) {
        const QRectF a = frags[i].box;
        for (int j = i + 1; j < n; ++j) {
            const QRectF b = frags[j].box;
            const qreal h = qMin(a.height(), b.height());
            const qreal hMax = qMax(a.height(), b.height());
            if (hMax > h * 1.5) // 字号差得多（标题和正文）不合并
                continue;
            // 背景色明显不同的区域（如红绿 diff 行、高亮选中项、按钮、不同侧栏）绝不合并
            if (hasImg && rgbDist(fragBg[i], fragBg[j]) > 35)
                continue;
            const qreal vOverlap = qMin(a.bottom(), b.bottom()) - qMax(a.top(), b.top());
            const qreal hGap = qMax(a.left(), b.left()) - qMin(a.right(), b.right());
            const qreal hOverlap = -hGap;
            if (vOverlap > 0.5 * h) {
                // 同一行：靠得近的片段是一句话被检测切开了；收紧间距并检测纵向分隔线，避免跨侧栏/分栏合并
                if (hGap < 0.75 * h) {
                    const QRectF& leftB = a.left() < b.left() ? a : b;
                    const QRectF& rightB = a.left() < b.left() ? b : a;
                    if (!hasImg || !hasVerticalDividerBetween(src, leftB, rightB, fragBg[i]))
                        unite(i, j);
                }
            } else {
                // 上下相邻的两行，只有像是同一段话折行时才合并：行距小、左边对齐（或编号列表悬挂缩进）、
                // 上一行排满了且没有在句末结束。界面截图里更常见的是一行一项的列表，宁可不合并
                const OcrFragment& upper = a.top() < b.top() ? frags[i] : frags[j];
                const OcrFragment& lower = a.top() < b.top() ? frags[j] : frags[i];
                const qreal vGap = lower.box.top() - upper.box.bottom();
                const QString tail = upper.text.trimmed();
                const bool sentenceEnd = !tail.isEmpty() && QStringLiteral(".!?:;。！？：；").contains(tail.back());
                // 折行的上一行足够长：中文至少 12 个字，其他文字至少 28 个字符；避免侧边栏短标题被误合并
                const qsizetype han = std::count_if(tail.cbegin(), tail.cend(), isCjk);
                const bool longLine = han >= 12 || tail.size() >= 28;
                const QString head = lower.text.trimmed();
                const bool newItem = (!head.isEmpty() && head.front().isUpper() && !tail.endsWith(QLatin1Char(','))
                                      && !tail.endsWith(QLatin1Char('-')))
                                     || startsWithListMarker(head);
                const qreal leftDiff = lower.box.left() - upper.box.left();
                const bool leftAligned = qAbs(leftDiff) < 0.6 * h
                                         || (startsWithListMarker(tail) && leftDiff >= 0 && leftDiff <= 2.2 * h);
                if (vGap < 0.6 * h && vGap > -0.5 * h && leftAligned
                    && upper.box.width() >= 0.9 * qMax(upper.box.width(), lower.box.width()) && !sentenceEnd
                    && longLine && !newItem && hOverlap > 0
                    && (!hasImg || !hasHorizontalDividerBetween(src, upper.box, lower.box, fragBg[i])))
                    unite(i, j);
            }
        }
    }

    QMap<int, QList<OcrFragment>> groups;
    for (int i = 0; i < n; ++i)
        groups[findRoot(parent, i)].append(frags[i]);

    QList<TextBlock> blocks;
    for (const QList<OcrFragment>& g : std::as_const(groups)) {
        TextBlock b;
        qreal heights = 0;
        for (const OcrFragment& f : g) {
            b.box = b.box.isNull() ? f.box : b.box.united(f.box);
            b.lines.append(f.box);
            b.lineTexts.append(f.text);
            heights += f.box.height();
        }
        b.lineHeight = heights / g.size();
        b.text = joinLines(assembleOcrText(g).split(QLatin1Char('\n')));
        blocks.append(b);
    }
    // 从上到下、从左到右：先按 top 严格排序，再把大致同一行的段聚类后按 left 排，避免非传递比较器触发 UB
    std::sort(blocks.begin(), blocks.end(), [](const TextBlock& a, const TextBlock& b) {
        if (a.box.top() != b.box.top())
            return a.box.top() < b.box.top();
        return a.box.left() < b.box.left();
    });
    for (qsizetype i = 0; i < blocks.size();) {
        qsizetype j = i + 1;
        qreal rowTop = blocks[i].box.top();
        qreal minH = blocks[i].lineHeight;
        while (j < blocks.size() && blocks[j].box.top() - rowTop <= qMin(minH, blocks[j].lineHeight) / 2) {
            minH = qMin(minH, blocks[j].lineHeight);
            ++j;
        }
        if (j - i > 1) {
            std::sort(blocks.begin() + i, blocks.begin() + j, [](const TextBlock& a, const TextBlock& b) {
                return a.box.left() < b.box.left();
            });
        }
        i = j;
    }
    return blocks;
}

namespace {

QString jsonScalarToString(const QJsonValue& v, bool* ok)
{
    *ok = true;
    if (v.isString())
        return v.toString();
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 15);
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isNull())
        return QString();
    *ok = false;
    return QString();
}

QStringList extractFromJson(const QJsonDocument& doc, int expected)
{
    auto fromArray = [expected](const QJsonArray& array) -> QStringList {
        if (array.size() != expected)
            return {};
        QStringList out;
        out.reserve(array.size());
        for (const QJsonValue& v : array) {
            bool ok = false;
            const QString s = jsonScalarToString(v, &ok);
            if (!ok)
                return {};
            out << s;
        }
        return out;
    };
    if (doc.isArray())
        return fromArray(doc.array());
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        // 支持模型把数组包在对象里（如 {"translations": [...]}）
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (it.value().isArray()) {
                QStringList out = fromArray(it.value().toArray());
                if (!out.isEmpty())
                    return out;
            }
        }
        // 支持按索引返回的对象（{"0": "...", "1": "..."}）
        if (expected > 0 && obj.size() >= expected) {
            QStringList out;
            out.reserve(expected);
            bool allPresent = true;
            for (int i = 0; i < expected; ++i) {
                const QString key = QString::number(i);
                if (!obj.contains(key)) {
                    allPresent = false;
                    break;
                }
                bool ok = false;
                const QString s = jsonScalarToString(obj.value(key), &ok);
                if (!ok) {
                    allPresent = false;
                    break;
                }
                out << s;
            }
            if (allPresent)
                return out;
        }
    }
    return {};
}

} // namespace

QStringList parseTranslationArray(const QString& reply, int expected)
{
    if (expected <= 0)
        return {};
    // 去掉推理模型可能输出的 <think>...</think> 思考段，避免里面的方括号干扰 JSON 提取
    QString cleaned = reply;
    static const QRegularExpression kThinkRe(QStringLiteral("<think>[\\s\\S]*?</think>"),
                                             QRegularExpression::CaseInsensitiveOption);
    cleaned.remove(kThinkRe);
    cleaned = cleaned.trimmed();

    // 1. 优先尝试 markdown 代码块（```json ... ```）里的内容
    static const QRegularExpression kFenceRe(QStringLiteral("```(?:json)?\\s*([\\s\\S]*?)```"),
                                             QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator it = kFenceRe.globalMatch(cleaned);
    while (it.hasNext()) {
        const QString block = it.next().captured(1).trimmed();
        const QJsonDocument doc = QJsonDocument::fromJson(block.toUtf8());
        if (QStringList out = extractFromJson(doc, expected); !out.isEmpty())
            return out;
    }

    // 2. 直接解析整段文本
    if (QStringList out = extractFromJson(QJsonDocument::fromJson(cleaned.toUtf8()), expected); !out.isEmpty())
        return out;

    // 3. 提取最外层 [...] 或 {...}
    const qsizetype arrBegin = cleaned.indexOf(QLatin1Char('['));
    const qsizetype arrEnd = cleaned.lastIndexOf(QLatin1Char(']'));
    if (arrBegin >= 0 && arrEnd > arrBegin) {
        const QJsonDocument doc = QJsonDocument::fromJson(cleaned.mid(arrBegin, arrEnd - arrBegin + 1).toUtf8());
        if (QStringList out = extractFromJson(doc, expected); !out.isEmpty())
            return out;
    }
    const qsizetype objBegin = cleaned.indexOf(QLatin1Char('{'));
    const qsizetype objEnd = cleaned.lastIndexOf(QLatin1Char('}'));
    if (objBegin >= 0 && objEnd > objBegin) {
        const QJsonDocument doc = QJsonDocument::fromJson(cleaned.mid(objBegin, objEnd - objBegin + 1).toUtf8());
        if (QStringList out = extractFromJson(doc, expected); !out.isEmpty())
            return out;
    }
    return {};
}
