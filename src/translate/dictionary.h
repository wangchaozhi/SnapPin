#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <vector>

struct DictEntry {
    QString word;        // 命中的词典原形词条
    QString query;       // 用户输入的原始词
    QString phonetic;    // 音标（可能为空）
    QString translation; // 多行中文释义（以 \n 分隔）
    QString tag;         // 考试/词频标签（如 牛津 · CET4）

    bool isValid() const { return !word.isEmpty() && !translation.isEmpty(); }
};

// 内置轻量离线英汉词典（数据来自 MIT 协议开源项目 ECDICT，压缩嵌在 resources/dict/ecdict.bin）
class Dictionary {
public:
    static const Dictionary& instance();

    bool loadFromResource(const QString& resourcePath = QStringLiteral(":/dict/ecdict.bin"));
    bool isLoaded() const { return !m_offsets.empty(); }
    qsizetype entryCount() const { return qsizetype(m_offsets.size()); }

    // 查单个英文单词（自动去掉首尾标点并尝试常见词形还原）
    DictEntry lookup(const QString& rawWord) const;

    // 提取最简洁的首选中文词义（用于单词快捷兜底翻译）
    QString briefMeaning(const QString& rawWord) const;

    // 判断文本是否为适合弹窗查词的单个英文单词
    static bool isLookupWord(const QString& text);

private:
    DictEntry exactLookup(const QByteArray& lowerAscii) const;
    QByteArray wordAt(size_t index) const;
    DictEntry parseLine(size_t index, const QString& query) const;

    QByteArray m_data;
    std::vector<uint32_t> m_offsets;
};
