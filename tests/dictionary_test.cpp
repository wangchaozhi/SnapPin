#include "translate/dictionary.h"

#include <QCoreApplication>
#include <cstdio>

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL [%d]: %s\n", __LINE__, msg);           \
            return 1;                                                         \
        }                                                                     \
    } while (0)

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    const Dictionary& dict = Dictionary::instance();
    CHECK(dict.isLoaded(), "embedded dictionary failed to load");
    CHECK(dict.entryCount() > 30000, "embedded dictionary entry count unexpectedly small");

    // 精确查词
    const DictEntry e1 = dict.lookup(QStringLiteral("translate"));
    CHECK(e1.isValid(), "lookup('translate') failed");
    CHECK(e1.word == QLatin1String("translate"), "exact word mismatch");
    CHECK(e1.translation.contains(QStringLiteral("翻译")), "translate meaning missing '翻译'");
    CHECK(!e1.phonetic.isEmpty(), "phonetic should not be empty for translate");

    // 大小写与前后标点容错
    const DictEntry e2 = dict.lookup(QStringLiteral("  \"Screenshot,\" "));
    CHECK(e2.isValid(), "lookup with punctuation/case failed");
    CHECK(e2.word == QLatin1String("screenshot"), "screenshot normalized word mismatch");

    // 词形还原：复数、过去式、进行时（去 e / 双写辅音）、不规则变化
    const DictEntry pl = dict.lookup(QStringLiteral("settings"));
    CHECK(pl.isValid(), "lemmatization for 'settings' failed");
    const DictEntry ed = dict.lookup(QStringLiteral("copied"));
    CHECK(ed.isValid() && ed.word == QLatin1String("copy"), "lemmatization for 'copied' -> 'copy' failed");
    const DictEntry ing = dict.lookup(QStringLiteral("pausing"));
    CHECK(ing.isValid() && ing.word == QLatin1String("pause"), "lemmatization for 'pausing' -> 'pause' failed");
    const DictEntry ing2 = dict.lookup(QStringLiteral("snapping"));
    CHECK(ing2.isValid() && ing2.word == QLatin1String("snap"), "lemmatization for 'snapping' -> 'snap' failed");
    const DictEntry irr = dict.lookup(QStringLiteral("better"));
    CHECK(irr.isValid(), "lookup for 'better' failed");

    // 简洁释义
    const QString brief = dict.briefMeaning(QStringLiteral("translate"));
    CHECK(!brief.isEmpty() && brief.size() <= 16, "briefMeaning should be concise");

    // 单词判断
    CHECK(Dictionary::isLookupWord(QStringLiteral("hello")), "hello should be a lookup word");
    CHECK(Dictionary::isLookupWord(QStringLiteral("auto-update")), "hyphenated word should be a lookup word");
    CHECK(!Dictionary::isLookupWord(QStringLiteral("hello world")), "multi-word phrase should not be a lookup word");
    CHECK(!Dictionary::isLookupWord(QStringLiteral("12345")), "numbers should not be a lookup word");
    CHECK(!Dictionary::isLookupWord(QStringLiteral("翻译")), "Chinese should not be an English lookup word");

    std::printf("dictionary_test OK (%lld entries)\n", static_cast<long long>(dict.entryCount()));
    return 0;
}
