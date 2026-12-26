#include "marianmt.h"

#include "ocr/ocrtext.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

QByteArray readAllBytes(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// 轻量纯 C++ SentencePiece Unigram 分词器（直接解析 source.spm protobuf 与 vocab.json）
struct SentencePieceTokenizer {
    struct TrieNode {
        std::unordered_map<char32_t, int> next;
        int pieceIdx = -1;
    };
    struct Piece {
        std::string text;
        float score = 0.f;
        int64_t vocabId = 1;
        int type = 1; // 1 = NORMAL
    };

    std::vector<Piece> pieces;
    std::vector<TrieNode> trie;
    std::vector<std::string> idToPiece;
    int64_t eosId = 0;
    int64_t unkId = 1;
    int64_t padId = 65000;

    static bool readVarint(const uint8_t* p, size_t n, size_t& i, uint64_t& val)
    {
        val = 0;
        int shift = 0;
        while (i < n && shift < 64) {
            const uint8_t b = p[i++];
            val |= uint64_t(b & 0x7F) << shift;
            if (!(b & 0x80))
                return true;
            shift += 7;
        }
        return false;
    }

    static std::vector<char32_t> toUcs4(const std::string& s)
    {
        const QString qs = QString::fromUtf8(s.data(), int(s.size()));
        const auto u = qs.toUcs4();
        return std::vector<char32_t>(u.begin(), u.end());
    }

    bool load(const QString& spmPath, const QString& vocabPath, QString* error)
    {
        const QByteArray vocabRaw = readAllBytes(vocabPath);
        if (vocabRaw.isEmpty()) {
            *error = QStringLiteral("缺少词表文件 vocab.json");
            return false;
        }
        const QJsonObject vobj = QJsonDocument::fromJson(vocabRaw).object();
        if (vobj.isEmpty()) {
            *error = QStringLiteral("词表文件 vocab.json 损坏");
            return false;
        }
        int64_t maxId = 0;
        std::unordered_map<std::string, int64_t> vocab;
        vocab.reserve(size_t(vobj.size()));
        for (auto it = vobj.constBegin(); it != vobj.constEnd(); ++it) {
            const int64_t id = it.value().toInteger();
            const std::string key = it.key().toUtf8().toStdString();
            vocab[key] = id;
            maxId = std::max(maxId, id);
        }
        idToPiece.assign(size_t(maxId + 1), {});
        for (const auto& kv : vocab) {
            if (kv.second >= 0 && size_t(kv.second) < idToPiece.size())
                idToPiece[size_t(kv.second)] = kv.first;
        }
        if (auto it = vocab.find("</s>"); it != vocab.end())
            eosId = it->second;
        if (auto it = vocab.find("<unk>"); it != vocab.end())
            unkId = it->second;
        if (auto it = vocab.find("<pad>"); it != vocab.end())
            padId = it->second;

        const QByteArray spmRaw = readAllBytes(spmPath);
        if (spmRaw.isEmpty()) {
            *error = QStringLiteral("缺少分词模型 source.spm");
            return false;
        }
        const auto* p = reinterpret_cast<const uint8_t*>(spmRaw.constData());
        const size_t n = size_t(spmRaw.size());
        size_t i = 0;
        pieces.clear();
        trie.clear();
        trie.emplace_back();
        while (i < n) {
            uint64_t tag = 0;
            if (!readVarint(p, n, i, tag))
                break;
            const uint64_t fn = tag >> 3;
            const uint64_t wt = tag & 7;
            if (wt == 2) {
                uint64_t ln = 0;
                if (!readVarint(p, n, i, ln) || i + ln > n)
                    break;
                if (fn == 1) {
                    const uint8_t* sp = p + i;
                    size_t j = 0;
                    const size_t sn = size_t(ln);
                    Piece pc;
                    while (j < sn) {
                        uint64_t stag = 0;
                        if (!readVarint(sp, sn, j, stag))
                            break;
                        const uint64_t sfn = stag >> 3;
                        const uint64_t swt = stag & 7;
                        if (swt == 2) {
                            uint64_t sln = 0;
                            if (!readVarint(sp, sn, j, sln) || j + sln > sn)
                                break;
                            if (sfn == 1)
                                pc.text.assign(reinterpret_cast<const char*>(sp + j), size_t(sln));
                            j += size_t(sln);
                        } else if (swt == 5) {
                            if (j + 4 > sn)
                                break;
                            if (sfn == 2)
                                std::memcpy(&pc.score, sp + j, 4);
                            j += 4;
                        } else if (swt == 0) {
                            uint64_t v = 0;
                            if (!readVarint(sp, sn, j, v))
                                break;
                            if (sfn == 3)
                                pc.type = int(v);
                        } else if (swt == 1) {
                            j += 8;
                        } else {
                            break;
                        }
                    }
                    auto vit = vocab.find(pc.text);
                    pc.vocabId = (vit != vocab.end()) ? vit->second : unkId;
                    const int idx = int(pieces.size());
                    pieces.push_back(pc);
                    if (pc.type == 1 && !pc.text.empty()) {
                        int cur = 0;
                        for (char32_t ch : toUcs4(pc.text)) {
                            auto it = trie[size_t(cur)].next.find(ch);
                            if (it == trie[size_t(cur)].next.end()) {
                                const int nxt = int(trie.size());
                                trie[size_t(cur)].next[ch] = nxt;
                                trie.emplace_back();
                                cur = nxt;
                            } else {
                                cur = it->second;
                            }
                        }
                        trie[size_t(cur)].pieceIdx = idx;
                    }
                }
                i += size_t(ln);
            } else if (wt == 0) {
                uint64_t dummy = 0;
                if (!readVarint(p, n, i, dummy))
                    break;
            } else if (wt == 5) {
                i += 4;
            } else if (wt == 1) {
                i += 8;
            } else {
                break;
            }
        }
        if (pieces.empty()) {
            *error = QStringLiteral("分词模型 source.spm 解析失败");
            return false;
        }
        return true;
    }

    std::vector<int64_t> encode(const QString& input, int maxLen) const
    {
        QString norm = input.normalized(QString::NormalizationForm_KC).simplified();
        if (norm.isEmpty())
            return {eosId};
        norm.replace(QLatin1Char(' '), QChar(0x2581));
        norm.prepend(QChar(0x2581));
        const auto u = norm.toUcs4();
        const int L = int(u.size());
        constexpr double kNegInf = -1e18;
        std::vector<double> dp(size_t(L + 1), kNegInf);
        std::vector<int> prevPos(size_t(L + 1), -1);
        std::vector<int> bestPiece(size_t(L + 1), -1);
        dp[0] = 0.0;

        for (int i = 0; i < L; ++i) {
            if (dp[size_t(i)] <= kNegInf / 2)
                continue;
            int cur = 0;
            bool matched = false;
            for (int j = i; j < L; ++j) {
                auto it = trie[size_t(cur)].next.find(u[j]);
                if (it == trie[size_t(cur)].next.end())
                    break;
                cur = it->second;
                if (trie[size_t(cur)].pieceIdx >= 0) {
                    matched = true;
                    const double cand = dp[size_t(i)] + pieces[size_t(trie[size_t(cur)].pieceIdx)].score;
                    if (cand > dp[size_t(j + 1)]) {
                        dp[size_t(j + 1)] = cand;
                        prevPos[size_t(j + 1)] = i;
                        bestPiece[size_t(j + 1)] = trie[size_t(cur)].pieceIdx;
                    }
                }
            }
            if (!matched) {
                const double cand = dp[size_t(i)] - 100.0;
                if (cand > dp[size_t(i + 1)]) {
                    dp[size_t(i + 1)] = cand;
                    prevPos[size_t(i + 1)] = i;
                    bestPiece[size_t(i + 1)] = -1;
                }
            }
        }

        std::vector<int64_t> ids;
        for (int pos = L; pos > 0;) {
            const int pi = bestPiece[size_t(pos)];
            const int pr = prevPos[size_t(pos)];
            ids.push_back(pi >= 0 ? pieces[size_t(pi)].vocabId : unkId);
            pos = pr >= 0 ? pr : pos - 1;
        }
        std::reverse(ids.begin(), ids.end());
        if (int(ids.size()) >= maxLen)
            ids.resize(size_t(maxLen - 1));
        ids.push_back(eosId);
        return ids;
    }

    QString decode(const std::vector<int64_t>& ids, bool targetIsCjk) const
    {
        std::string out;
        for (int64_t id : ids) {
            if (id == eosId || id == padId)
                continue;
            if (id >= 0 && size_t(id) < idToPiece.size())
                out += idToPiece[size_t(id)];
        }
        QString s = QString::fromUtf8(out.data(), int(out.size()));
        s.replace(QChar(0x2581), QLatin1Char(' '));
        s = s.simplified();
        if (targetIsCjk) {
            s = tidyCjkSpacing(s);
            static const QRegularExpression kSpaceBeforePunc(QStringLiteral("\\s+([，。！？：；、,.!?:;])"));
            s.replace(kSpaceBeforePunc, QStringLiteral("\\1"));
            // 把模型在中文句子里输出的半角标点空格收紧
            s.replace(QRegularExpression(QStringLiteral("([，。！？：；、])\\s+")), QStringLiteral("\\1"));
        } else {
            static const QRegularExpression kSpaceBeforeEnPunc(QStringLiteral("\\s+([,.!?:;])"));
            s.replace(kSpaceBeforeEnPunc, QStringLiteral("\\1"));
        }
        return s.trimmed();
    }
};

// no_repeat_ngram_size = 3：禁止生成已经出现过的 3-gram，彻底杜绝自回归解码死循环
bool violatesNoRepeat3Gram(const std::vector<int64_t>& gen, int64_t cand)
{
    const size_t n = gen.size();
    if (n < 2)
        return false;
    const int64_t a = gen[n - 2];
    const int64_t b = gen[n - 1];
    for (size_t i = 0; i + 2 < n; ++i) {
        if (gen[i] == a && gen[i + 1] == b && gen[i + 2] == cand)
            return true;
    }
    return false;
}

} // namespace

struct MarianMtModel::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "SnapPinMT"};
    std::unique_ptr<Ort::Session> encoder;
    std::unique_ptr<Ort::Session> decoder;
    SentencePieceTokenizer tokenizer;
    int numLayers = 6;
    int numHeads = 8;
    int headDim = 64;
    int maxLength = 512;
    int64_t decoderStartId = 65000;
    int64_t eosId = 0;
    int64_t padId = 65000;
    std::vector<std::string> decInNameStrs;
    std::vector<std::string> decOutNameStrs;
    std::vector<const char*> decInNames;
    std::vector<const char*> decOutNames;

    QString translateLine(const QString& line, bool targetIsCjk, const std::atomic<bool>* cancel) const;
};

MarianMtModel::MarianMtModel() = default;
MarianMtModel::~MarianMtModel() = default;

bool MarianMtModel::load(const QString& modelDir, QString* error)
{
    try {
        const QDir dir(modelDir);
        auto impl = std::make_unique<Impl>();

        // 1. 读取模型配置（层数、头数、起始与终止 token）
        const QByteArray cfgRaw = readAllBytes(dir.filePath(QStringLiteral("config.json")));
        if (!cfgRaw.isEmpty()) {
            const QJsonObject cfg = QJsonDocument::fromJson(cfgRaw).object();
            impl->numLayers = cfg.value(QStringLiteral("decoder_layers")).toInt(6);
            impl->numHeads = cfg.value(QStringLiteral("decoder_attention_heads")).toInt(8);
            const int dModel = cfg.value(QStringLiteral("d_model")).toInt(512);
            impl->headDim = impl->numHeads > 0 ? (dModel / impl->numHeads) : 64;
            impl->maxLength = cfg.value(QStringLiteral("max_length")).toInt(512);
            impl->decoderStartId = cfg.value(QStringLiteral("decoder_start_token_id")).toInteger(65000);
            impl->eosId = cfg.value(QStringLiteral("eos_token_id")).toInteger(0);
            impl->padId = cfg.value(QStringLiteral("pad_token_id")).toInteger(65000);
        }

        // 2. 加载分词器
        if (!impl->tokenizer.load(dir.filePath(QStringLiteral("source.spm")), dir.filePath(QStringLiteral("vocab.json")),
                                  error))
            return false;
        impl->tokenizer.eosId = impl->eosId;
        impl->tokenizer.padId = impl->padId;

        // 3. 加载 ONNX 编码器与带 KV-Cache 的合并解码器
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        opts.DisableMemPattern();
        opts.DisableCpuMemArena();

        const QByteArray encBytes = readAllBytes(dir.filePath(QStringLiteral("encoder_model_quantized.onnx")));
        if (encBytes.isEmpty()) {
            *error = QStringLiteral("缺少编码器模型文件 encoder_model_quantized.onnx");
            return false;
        }
        impl->encoder = std::make_unique<Ort::Session>(impl->env, encBytes.constData(), size_t(encBytes.size()), opts);

        const QByteArray decBytes = readAllBytes(dir.filePath(QStringLiteral("decoder_model_merged_quantized.onnx")));
        if (decBytes.isEmpty()) {
            *error = QStringLiteral("缺少解码器模型文件 decoder_model_merged_quantized.onnx");
            return false;
        }
        impl->decoder = std::make_unique<Ort::Session>(impl->env, decBytes.constData(), size_t(decBytes.size()), opts);

        impl->decInNameStrs = {"encoder_attention_mask", "input_ids", "encoder_hidden_states"};
        impl->decOutNameStrs = {"logits"};
        for (int l = 0; l < impl->numLayers; ++l) {
            const std::string ls = std::to_string(l);
            impl->decInNameStrs.push_back("past_key_values." + ls + ".decoder.key");
            impl->decInNameStrs.push_back("past_key_values." + ls + ".decoder.value");
            impl->decInNameStrs.push_back("past_key_values." + ls + ".encoder.key");
            impl->decInNameStrs.push_back("past_key_values." + ls + ".encoder.value");
            impl->decOutNameStrs.push_back("present." + ls + ".decoder.key");
            impl->decOutNameStrs.push_back("present." + ls + ".decoder.value");
            impl->decOutNameStrs.push_back("present." + ls + ".encoder.key");
            impl->decOutNameStrs.push_back("present." + ls + ".encoder.value");
        }
        impl->decInNameStrs.push_back("use_cache_branch");
        for (const std::string& s : impl->decInNameStrs)
            impl->decInNames.push_back(s.c_str());
        for (const std::string& s : impl->decOutNameStrs)
            impl->decOutNames.push_back(s.c_str());

        d = std::move(impl);
        return true;
    } catch (const std::exception& e) {
        *error = QString::fromUtf8(e.what());
        return false;
    }
}

QString MarianMtModel::Impl::translateLine(const QString& line, bool targetIsCjk, const std::atomic<bool>* cancel) const
{
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty())
        return QString();
    if (cancel && cancel->load(std::memory_order_relaxed))
        return QString();

    std::vector<int64_t> inputIds = tokenizer.encode(trimmed, maxLength);
    const int64_t S = int64_t(inputIds.size());
    std::vector<int64_t> attnMask(size_t(S), 1);
    const int64_t inShape[2] = {1, S};
    const Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    std::vector<Ort::Value> encIns;
    encIns.reserve(2);
    encIns.push_back(Ort::Value::CreateTensor<int64_t>(mem, inputIds.data(), inputIds.size(), inShape, 2));
    encIns.push_back(Ort::Value::CreateTensor<int64_t>(mem, attnMask.data(), attnMask.size(), inShape, 2));
    const char* encInNames[] = {"input_ids", "attention_mask"};
    const char* encOutNames[] = {"last_hidden_state"};
    std::vector<Ort::Value> encOuts = encoder->Run(Ort::RunOptions{nullptr}, encInNames, encIns.data(), 2, encOutNames, 1);

    const auto hsInfo = encOuts[0].GetTensorTypeAndShapeInfo();
    const auto hsShape = hsInfo.GetShape();
    float* hsData = encOuts[0].GetTensorMutableData<float>();
    const size_t hsCount = hsInfo.GetElementCount();

    std::vector<int64_t> generated;
    int64_t curTok = decoderStartId;
    std::vector<Ort::Value> pastDec(size_t(numLayers * 2));
    std::vector<Ort::Value> pastEnc(size_t(numLayers * 2));
    const int maxSteps = std::min(192, std::max(32, int(S) * 3));
    float dummyFloat = 0.f;
    const int64_t emptyKvShape[4] = {1, numHeads, 0, headDim};
    const int64_t decIdShape[2] = {1, 1};
    const int64_t boolShape[1] = {1};

    for (int step = 0; step < maxSteps; ++step) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return QString();
        bool useCache = (step > 0);
        std::vector<Ort::Value> decIns;
        decIns.reserve(decInNames.size());
        decIns.push_back(Ort::Value::CreateTensor<int64_t>(mem, attnMask.data(), attnMask.size(), inShape, 2));
        decIns.push_back(Ort::Value::CreateTensor<int64_t>(mem, &curTok, 1, decIdShape, 2));
        decIns.push_back(Ort::Value::CreateTensor<float>(mem, hsData, hsCount, hsShape.data(), hsShape.size()));
        for (int l = 0; l < numLayers; ++l) {
            if (step == 0) {
                for (int k = 0; k < 4; ++k)
                    decIns.push_back(Ort::Value::CreateTensor<float>(mem, &dummyFloat, 0, emptyKvShape, 4));
            } else {
                auto pushPast = [&](Ort::Value& v) {
                    const auto ti = v.GetTensorTypeAndShapeInfo();
                    const auto sh = ti.GetShape();
                    decIns.push_back(
                        Ort::Value::CreateTensor<float>(mem, v.GetTensorMutableData<float>(), ti.GetElementCount(),
                                                        sh.data(), sh.size()));
                };
                pushPast(pastDec[size_t(l * 2)]);
                pushPast(pastDec[size_t(l * 2 + 1)]);
                pushPast(pastEnc[size_t(l * 2)]);
                pushPast(pastEnc[size_t(l * 2 + 1)]);
            }
        }
        decIns.push_back(Ort::Value::CreateTensor<bool>(mem, &useCache, 1, boolShape, 1));

        std::vector<Ort::Value> decOuts = decoder->Run(Ort::RunOptions{nullptr}, decInNames.data(), decIns.data(),
                                                       decIns.size(), decOutNames.data(), decOutNames.size());

        const float* logits = decOuts[0].GetTensorData<float>();
        const size_t vocabSz = decOuts[0].GetTensorTypeAndShapeInfo().GetElementCount();

        // 对近 16 步出现过的 token 施加轻度重复惩罚（1.15），并禁用重复 3-gram 与 padId
        int64_t bestId = eosId;
        float bestVal = -std::numeric_limits<float>::infinity();
        const size_t recentStart = generated.size() > 16 ? (generated.size() - 16) : 0;
        for (size_t v = 0; v < vocabSz; ++v) {
            const int64_t id = int64_t(v);
            if (id == padId)
                continue;
            float score = logits[v];
            if (id != eosId) {
                bool recent = false;
                for (size_t r = recentStart; r < generated.size(); ++r) {
                    if (generated[r] == id) {
                        recent = true;
                        break;
                    }
                }
                if (recent)
                    score = score > 0.f ? (score / 1.15f) : (score * 1.15f);
            }
            if (score > bestVal) {
                if (id != eosId && violatesNoRepeat3Gram(generated, id))
                    continue;
                bestVal = score;
                bestId = id;
            }
        }
        if (bestId == eosId)
            break;
        generated.push_back(bestId);
        curTok = bestId;

        for (int l = 0; l < numLayers; ++l) {
            pastDec[size_t(l * 2)] = std::move(decOuts[size_t(1 + l * 4)]);
            pastDec[size_t(l * 2 + 1)] = std::move(decOuts[size_t(1 + l * 4 + 1)]);
            if (step == 0) {
                pastEnc[size_t(l * 2)] = std::move(decOuts[size_t(1 + l * 4 + 2)]);
                pastEnc[size_t(l * 2 + 1)] = std::move(decOuts[size_t(1 + l * 4 + 3)]);
            }
        }
    }
    return tokenizer.decode(generated, targetIsCjk);
}

QString MarianMtModel::translate(const QString& text, bool targetIsCjk, const std::atomic<bool>* cancel) const
{
    if (!d || text.trimmed().isEmpty())
        return text;
    if (!text.contains(QLatin1Char('\n')))
        return d->translateLine(text, targetIsCjk, cancel);

    const QStringList lines = text.split(QLatin1Char('\n'));
    QStringList out;
    out.reserve(lines.size());
    for (const QString& ln : lines) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return QString();
        out << (ln.trimmed().isEmpty() ? QString() : d->translateLine(ln, targetIsCjk, cancel));
    }
    return out.join(QLatin1Char('\n'));
}
