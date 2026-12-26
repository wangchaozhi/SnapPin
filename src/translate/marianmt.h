#pragma once

#include <QString>
#include <atomic>
#include <memory>

// 基于 ONNX Runtime 的本地 MarianMT（OPUS-MT）离线神经翻译模型，支持中英互译（零外部 Tokenizer 依赖）
class MarianMtModel {
public:
    MarianMtModel();
    ~MarianMtModel();
    MarianMtModel(const MarianMtModel&) = delete;
    MarianMtModel& operator=(const MarianMtModel&) = delete;

    // 从指定目录加载 config.json、source.spm、vocab.json 以及编码器/解码器 ONNX 模型
    bool load(const QString& modelDir, QString* error);
    bool isLoaded() const { return bool(d); }

    // 翻译一段文本（保留显式换行）；cancel 置位时尽快中止并返回空串
    QString translate(const QString& text, bool targetIsCjk, const std::atomic<bool>* cancel = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
