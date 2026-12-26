#include "dictionary.h"

#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>

namespace {

QString cleanToken(const QString& raw)
{
    QString s = raw.trimmed();
    while (!s.isEmpty() && !s.front().isLetterOrNumber())
        s.remove(0, 1);
    while (!s.isEmpty() && !s.back().isLetterOrNumber())
        s.chop(1);
    return s;
}

bool isPureAsciiWord(const QString& s)
{
    if (s.size() < 2 || s.size() > 32)
        return false;
    bool hasLetter = false;
    for (QChar c : s) {
        const ushort u = c.unicode();
        if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')) {
            hasLetter = true;
        } else if ((u >= '0' && u <= '9') || u == '-' || u == '\'') {
            continue;
        } else {
            return false;
        }
    }
    return hasLetter;
}

QStringList candidateLemmas(const QString& w)
{
    static const QHash<QString, QString> kIrregular = {
        {QStringLiteral("am"), QStringLiteral("be")},         {QStringLiteral("is"), QStringLiteral("be")},
        {QStringLiteral("are"), QStringLiteral("be")},        {QStringLiteral("was"), QStringLiteral("be")},
        {QStringLiteral("were"), QStringLiteral("be")},       {QStringLiteral("been"), QStringLiteral("be")},
        {QStringLiteral("has"), QStringLiteral("have")},      {QStringLiteral("had"), QStringLiteral("have")},
        {QStringLiteral("does"), QStringLiteral("do")},       {QStringLiteral("did"), QStringLiteral("do")},
        {QStringLiteral("done"), QStringLiteral("do")},       {QStringLiteral("went"), QStringLiteral("go")},
        {QStringLiteral("gone"), QStringLiteral("go")},       {QStringLiteral("better"), QStringLiteral("good")},
        {QStringLiteral("best"), QStringLiteral("good")},     {QStringLiteral("worse"), QStringLiteral("bad")},
        {QStringLiteral("worst"), QStringLiteral("bad")},     {QStringLiteral("children"), QStringLiteral("child")},
        {QStringLiteral("men"), QStringLiteral("man")},       {QStringLiteral("women"), QStringLiteral("woman")},
        {QStringLiteral("feet"), QStringLiteral("foot")},     {QStringLiteral("teeth"), QStringLiteral("tooth")},
        {QStringLiteral("mice"), QStringLiteral("mouse")},    {QStringLiteral("indices"), QStringLiteral("index")},
        {QStringLiteral("vertices"), QStringLiteral("vertex")},{QStringLiteral("matrices"), QStringLiteral("matrix")},
        {QStringLiteral("wrote"), QStringLiteral("write")},   {QStringLiteral("written"), QStringLiteral("write")},
        {QStringLiteral("found"), QStringLiteral("find")},    {QStringLiteral("built"), QStringLiteral("build")},
        {QStringLiteral("sent"), QStringLiteral("send")},     {QStringLiteral("spent"), QStringLiteral("spend")},
        {QStringLiteral("held"), QStringLiteral("hold")},     {QStringLiteral("kept"), QStringLiteral("keep")},
        {QStringLiteral("left"), QStringLiteral("leave")},    {QStringLiteral("lost"), QStringLiteral("lose")},
        {QStringLiteral("made"), QStringLiteral("make")},     {QStringLiteral("meant"), QStringLiteral("mean")},
        {QStringLiteral("met"), QStringLiteral("meet")},      {QStringLiteral("paid"), QStringLiteral("pay")},
        {QStringLiteral("ran"), QStringLiteral("run")},       {QStringLiteral("said"), QStringLiteral("say")},
        {QStringLiteral("saw"), QStringLiteral("see")},       {QStringLiteral("seen"), QStringLiteral("see")},
        {QStringLiteral("shown"), QStringLiteral("show")},    {QStringLiteral("spoken"), QStringLiteral("speak")},
        {QStringLiteral("taken"), QStringLiteral("take")},    {QStringLiteral("took"), QStringLiteral("take")},
        {QStringLiteral("thought"), QStringLiteral("think")}, {QStringLiteral("told"), QStringLiteral("tell")},
        {QStringLiteral("understood"), QStringLiteral("understand")},
    };
    QStringList out;
    if (auto it = kIrregular.constFind(w); it != kIrregular.constEnd())
        out << it.value();

    auto add = [&](const QString& s) {
        if (s.size() >= 2 && s != w && !out.contains(s))
            out << s;
    };
    if (w.endsWith(QLatin1String("'s")) && w.size() > 3)
        add(w.left(w.size() - 2));
    if (w.endsWith(QLatin1String("ies")) && w.size() > 4)
        add(w.left(w.size() - 3) + QLatin1Char('y'));
    if (w.endsWith(QLatin1String("ves")) && w.size() > 4) {
        add(w.left(w.size() - 3) + QLatin1Char('f'));
        add(w.left(w.size() - 3) + QLatin1String("fe"));
    }
    if (w.endsWith(QLatin1String("es")) && w.size() > 3)
        add(w.left(w.size() - 2));
    if (w.endsWith(QLatin1Char('s')) && w.size() > 2 && !w.endsWith(QLatin1String("ss")))
        add(w.left(w.size() - 1));
    if (w.endsWith(QLatin1String("ied")) && w.size() > 4)
        add(w.left(w.size() - 3) + QLatin1Char('y'));
    if (w.endsWith(QLatin1String("ed")) && w.size() > 3) {
        const QString stem = w.left(w.size() - 2);
        add(stem);
        add(stem + QLatin1Char('e'));
        if (stem.size() >= 3 && stem.back() == stem.at(stem.size() - 2))
            add(stem.left(stem.size() - 1));
    }
    if (w.endsWith(QLatin1String("ing")) && w.size() > 4) {
        const QString stem = w.left(w.size() - 3);
        add(stem);
        add(stem + QLatin1Char('e'));
        if (stem.size() >= 3 && stem.back() == stem.at(stem.size() - 2))
            add(stem.left(stem.size() - 1));
    }
    if (w.endsWith(QLatin1String("ier")) && w.size() > 4)
        add(w.left(w.size() - 3) + QLatin1Char('y'));
    if (w.endsWith(QLatin1String("iest")) && w.size() > 5)
        add(w.left(w.size() - 4) + QLatin1Char('y'));
    if (w.endsWith(QLatin1String("er")) && w.size() > 4) {
        add(w.left(w.size() - 2));
        add(w.left(w.size() - 1));
    }
    if (w.endsWith(QLatin1String("est")) && w.size() > 5) {
        add(w.left(w.size() - 3));
        add(w.left(w.size() - 2));
    }
    if (w.endsWith(QLatin1String("ly")) && w.size() > 4)
        add(w.left(w.size() - 2));
    return out;
}

} // namespace

const Dictionary& Dictionary::instance()
{
    static Dictionary dict = [] {
        Dictionary d;
        d.loadFromResource();
        return d;
    }();
    return dict;
}

bool Dictionary::loadFromResource(const QString& resourcePath)
{
    QFile f(resourcePath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray compressed = f.readAll();
    m_data = qUncompress(compressed);
    m_offsets.clear();
    if (m_data.isEmpty())
        return false;

    const char* p = m_data.constData();
    const size_t n = size_t(m_data.size());
    m_offsets.reserve(42000);
    size_t lineStart = 0;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == '\n') {
            if (i > lineStart)
                m_offsets.push_back(uint32_t(lineStart));
            lineStart = i + 1;
        }
    }
    if (lineStart < n)
        m_offsets.push_back(uint32_t(lineStart));
    return !m_offsets.empty();
}

QByteArray Dictionary::wordAt(size_t index) const
{
    const char* p = m_data.constData();
    const size_t n = size_t(m_data.size());
    const size_t start = m_offsets[index];
    size_t end = start;
    while (end < n && p[end] != '\t' && p[end] != '\n')
        ++end;
    return QByteArray::fromRawData(p + start, qsizetype(end - start));
}

DictEntry Dictionary::parseLine(size_t index, const QString& query) const
{
    const char* p = m_data.constData();
    const size_t n = size_t(m_data.size());
    const size_t start = m_offsets[index];
    size_t end = start;
    while (end < n && p[end] != '\n')
        ++end;
    const QString line = QString::fromUtf8(p + start, qsizetype(end - start));
    const QStringList cols = line.split(QLatin1Char('\t'));
    DictEntry e;
    e.query = query;
    e.word = cols.value(0);
    e.phonetic = cols.value(1);
    e.translation = cols.value(2);
    e.translation.replace(QLatin1Char('|'), QLatin1Char('\n'));
    e.tag = cols.value(3);
    return e;
}

DictEntry Dictionary::exactLookup(const QByteArray& lowerAscii) const
{
    if (m_offsets.empty() || lowerAscii.isEmpty())
        return {};
    size_t lo = 0;
    size_t hi = m_offsets.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const QByteArray w = wordAt(mid);
        const int cmp = w.compare(lowerAscii);
        if (cmp < 0)
            lo = mid + 1;
        else if (cmp > 0)
            hi = mid;
        else
            return parseLine(mid, QString::fromLatin1(lowerAscii));
    }
    return {};
}

bool Dictionary::isLookupWord(const QString& text)
{
    const QString cleaned = cleanToken(text);
    return isPureAsciiWord(cleaned);
}

DictEntry Dictionary::lookup(const QString& rawWord) const
{
    const QString cleaned = cleanToken(rawWord);
    if (!isPureAsciiWord(cleaned))
        return {};
    const QString lower = cleaned.toLower();
    if (DictEntry hit = exactLookup(lower.toLatin1()); hit.isValid()) {
        hit.query = cleaned;
        return hit;
    }
    for (const QString& lemma : candidateLemmas(lower)) {
        if (DictEntry hit = exactLookup(lemma.toLatin1()); hit.isValid()) {
            hit.query = cleaned;
            return hit;
        }
    }
    return {};
}

QString Dictionary::briefMeaning(const QString& rawWord) const
{
    const DictEntry e = lookup(rawWord);
    if (!e.isValid())
        return QString();
    const QStringList lines = e.translation.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    // 优先取常见词性或 [计] 释义的第一项，去掉词性前缀和括号说明
    QString picked;
    for (const QString& ln : lines) {
        if (ln.startsWith(QLatin1String("[计]"))) {
            picked = ln.mid(3).trimmed();
            break;
        }
    }
    if (picked.isEmpty() && !lines.isEmpty())
        picked = lines.first().trimmed();

    static const QRegularExpression kPosPrefix(QStringLiteral("^(?:[a-zA-Z]{1,6}\\.\\s*)+"));
    picked.remove(kPosPrefix);
    static const QRegularExpression kDomainPrefix(QStringLiteral("^\\[[^\\]]+\\]\\s*"));
    picked.remove(kDomainPrefix);
    static const QRegularExpression kParen(QStringLiteral("[（(][^）)]*[）)]"));
    picked.remove(kParen);
    // 按逗号/分号取第一个核心词义
    static const QRegularExpression kSep(QStringLiteral("[,，;；]"));
    const QString first = picked.split(kSep, Qt::SkipEmptyParts).value(0).trimmed();
    return first.isEmpty() ? picked.trimmed() : first;
}
