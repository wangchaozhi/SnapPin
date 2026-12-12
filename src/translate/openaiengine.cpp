#include "openaiengine.h"

#include "secretstore.h"
#include "translatetext.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <algorithm>

namespace {
constexpr int kTimeoutMs = 60 * 1000;
constexpr int kModelsTimeoutMs = 15 * 1000;
constexpr int kMaxRetries = 1;
constexpr int kRetryDelayMs = 600;

bool isLocalHost(const QString& host)
{
    return host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1")
           || host.endsWith(QLatin1String(".localhost"));
}

bool isGeminiNativeUrl(const QString& baseUrl)
{
    const QUrl url(baseUrl);
    const QString path = url.path();
    if (path.endsWith(QLatin1String("/chat/completions")) || path.contains(QLatin1String("/openai")))
        return false;
    return url.host().compare(QLatin1String("generativelanguage.googleapis.com"), Qt::CaseInsensitive) == 0
           || path.contains(QLatin1String(":generateContent"));
}

// 从 OpenAI 响应中提取文本（兼容 string 和 content-parts 数组）
QString extractOpenAiContent(const QJsonObject& json)
{
    const QJsonValue content = json.value(QStringLiteral("choices"))
                                   .toArray()
                                   .at(0)
                                   .toObject()
                                   .value(QStringLiteral("message"))
                                   .toObject()
                                   .value(QStringLiteral("content"));
    if (content.isString())
        return content.toString();
    if (content.isArray()) {
        QString out;
        for (const QJsonValue& part : content.toArray()) {
            const QJsonObject obj = part.toObject();
            if (obj.value(QStringLiteral("type")).toString() == QLatin1String("text") || obj.contains(QStringLiteral("text")))
                out += obj.value(QStringLiteral("text")).toString();
        }
        return out;
    }
    return QString();
}

// 从 Gemini 原生响应中提取文本，跳过 thinking 模型标记了 thought:true 的思考段
QString extractGeminiContent(const QJsonObject& json, QString* finishReason)
{
    const QJsonObject candidate = json.value(QStringLiteral("candidates")).toArray().at(0).toObject();
    if (finishReason)
        *finishReason = candidate.value(QStringLiteral("finishReason")).toString();
    const QJsonArray parts = candidate.value(QStringLiteral("content")).toObject().value(QStringLiteral("parts")).toArray();
    QString out;
    for (const QJsonValue& p : parts) {
        const QJsonObject obj = p.toObject();
        if (obj.value(QStringLiteral("thought")).toBool())
            continue;
        out += obj.value(QStringLiteral("text")).toString();
    }
    return out;
}

bool isRetryableHttpStatus(int status)
{
    return status == 0 || status == 408 || status == 429 || status >= 500;
}

} // namespace

OpenAiEngine::OpenAiEngine(const QString& baseUrl, const QString& model, QObject* parent)
    : TranslationEngine(parent)
    , m_net(new QNetworkAccessManager(this))
    , m_baseUrl(baseUrl.trimmed().isEmpty() ? defaultBaseUrl() : baseUrl.trimmed())
    , m_model(model.trimmed().isEmpty() ? defaultModel() : model.trimmed())
{
}

bool OpenAiEngine::isGeminiNative() const
{
    return isGeminiNativeUrl(m_baseUrl);
}

QNetworkReply* OpenAiEngine::fetchModels(QNetworkAccessManager* net, const QString& baseUrl, const QString& apiKey,
                                         QObject* context, ModelsCallback onDone)
{
    QString endpoint = baseUrl.trimmed().isEmpty() ? defaultBaseUrl() : baseUrl.trimmed();
    const QUrl parsed(endpoint);
    const QString scheme = parsed.scheme().toLower();
    if (!parsed.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        || parsed.host().isEmpty()) {
        onDone({}, tr("接口地址无效"));
        return nullptr;
    }
    const QString key = apiKey.trimmed();
    if (!isLocalHost(parsed.host()) && key.isEmpty()) {
        onDone({}, tr("请先填写 API Key"));
        return nullptr;
    }

    const bool gemini = isGeminiNativeUrl(endpoint);
    while (endpoint.endsWith(QLatin1Char('/')))
        endpoint.chop(1);

    QNetworkRequest request;
    if (gemini) {
        const qsizetype modelsIdx = endpoint.indexOf(QLatin1String("/models"));
        if (modelsIdx >= 0) {
            endpoint = endpoint.left(modelsIdx + 7);
        } else {
            if (!endpoint.contains(QLatin1String("/v1")))
                endpoint += QLatin1String("/v1beta");
            endpoint += QLatin1String("/models");
        }
        request.setUrl(QUrl(endpoint));
        if (!key.isEmpty())
            request.setRawHeader("x-goog-api-key", key.toUtf8());
    } else {
        if (endpoint.endsWith(QLatin1String("/chat/completions")))
            endpoint.chop(17);
        if (!endpoint.endsWith(QLatin1String("/models")))
            endpoint += QLatin1String("/models");
        request.setUrl(QUrl(endpoint));
        if (!key.isEmpty())
            request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
    }
    request.setTransferTimeout(kModelsTimeoutMs);

    QNetworkReply* reply = net->get(request);
    QPointer<QObject> guard(context);
    connect(reply, &QNetworkReply::finished, context, [reply, gemini, guard, onDone] {
        reply->deleteLater();
        if (!guard)
            return;
        const QByteArray data = reply->readAll();
        const QJsonObject json = QJsonDocument::fromJson(data).object();
        if (reply->error() != QNetworkReply::NoError) {
            if (reply->error() == QNetworkReply::OperationCanceledError)
                return;
            QString message = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
            if (message.isEmpty())
                message = json.value(QStringLiteral("error")).toString();
            if (message.isEmpty())
                message = reply->errorString();
            onDone({}, message);
            return;
        }

        QStringList models;
        QSet<QString> seen;
        auto addModel = [&](const QString& id) {
            const QString s = id.trimmed();
            if (!s.isEmpty() && !seen.contains(s)) {
                seen.insert(s);
                models << s;
            }
        };

        if (gemini) {
            for (const QJsonValue& v : json.value(QStringLiteral("models")).toArray()) {
                const QJsonObject obj = v.toObject();
                const QJsonArray methods = obj.value(QStringLiteral("supportedGenerationMethods")).toArray();
                bool canGenerate = methods.isEmpty();
                for (const QJsonValue& m : methods) {
                    if (m.toString() == QLatin1String("generateContent")) {
                        canGenerate = true;
                        break;
                    }
                }
                if (!canGenerate)
                    continue;
                QString name = obj.value(QStringLiteral("name")).toString();
                if (name.startsWith(QLatin1String("models/")))
                    name = name.mid(7);
                addModel(name);
            }
        } else {
            // OpenAI 兼容格式 {"data":[{"id":"..."}]}，也兼容 Ollama {"models":[{"name":"..."}]}
            for (const QJsonValue& v : json.value(QStringLiteral("data")).toArray())
                addModel(v.toObject().value(QStringLiteral("id")).toString());
            for (const QJsonValue& v : json.value(QStringLiteral("models")).toArray()) {
                const QJsonObject obj = v.toObject();
                QString name = obj.value(QStringLiteral("name")).toString();
                if (name.isEmpty())
                    name = obj.value(QStringLiteral("id")).toString();
                addModel(name);
            }
        }

        std::sort(models.begin(), models.end(), [](const QString& a, const QString& b) {
            return a.compare(b, Qt::CaseInsensitive) < 0;
        });
        if (models.isEmpty())
            onDone({}, tr("未获取到可用模型"));
        else
            onDone(models, QString());
    });
    return reply;
}

QString OpenAiEngine::name() const
{
    return tr("大模型 %1").arg(m_model);
}

QString OpenAiEngine::remoteHost() const
{
    const QUrl url(m_baseUrl);
    const QString host = url.host();
    if (host.isEmpty())
        return QString();
    return isLocalHost(host) ? QString() : host;
}

QString OpenAiEngine::apiKeySecretFor(const QString& baseUrl)
{
    const QString raw = baseUrl.trimmed().isEmpty() ? defaultBaseUrl() : baseUrl.trimmed();
    const QString host = QUrl(raw).host().toLower();
    return host.isEmpty() ? apiKeySecret() : QStringLiteral("openai_api_key_") + host;
}

QString OpenAiEngine::readApiKeyFor(const QString& baseUrl, bool migrateLegacy)
{
    const QString secretKey = apiKeySecretFor(baseUrl);
    QString key = readSecret(secretKey).trimmed();
    if (!key.isEmpty() || !migrateLegacy || secretKey == apiKeySecret())
        return key;
    // 兼容旧版本：首次读取时把旧的全局 openai_api_key 迁移到当前配置的主机下，避免升级后丢 Key，也不会串到其他供应商
    const QString legacy = readSecret(apiKeySecret()).trimmed();
    if (!legacy.isEmpty()) {
        if (writeSecret(secretKey, legacy))
            writeSecret(apiKeySecret(), QString());
        return legacy;
    }
    return QString();
}

QString OpenAiEngine::setupError() const
{
    const QUrl url(m_baseUrl);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")) || url.host().isEmpty())
        return tr("翻译服务的接口地址无效（需要以 http:// 或 https:// 开头），请在“设置 → 翻译”里检查");
    // 本机服务（Ollama）可以不要 Key
    if (!remoteHost().isEmpty() && readApiKeyFor(m_baseUrl, true).isEmpty())
        return tr("还没有填写翻译服务的 API Key，请在“设置 → 翻译”里填写");
    return QString();
}

void OpenAiEngine::translate(const QStringList& texts, const QString& target, Callback onDone)
{
    const QString apiKey = readApiKeyFor(m_baseUrl, true);
    sendRequest(texts, target, apiKey, 0, std::move(onDone));
}

void OpenAiEngine::sendRequest(const QStringList& texts, const QString& target, const QString& apiKey, int attempt,
                               Callback onDone)
{
    const bool gemini = isGeminiNative();
    const QString system = QStringLiteral(
        "You are a translation engine. The user message is a JSON array of %1 strings recognized from a screenshot. "
        "Translate each string into %2. Reply with ONLY a valid JSON array of %1 translated strings in the exact same "
        "order. Keep line breaks, numbers, URLs, code and product names as they are. If a string is already in %2, "
        "return it unchanged. Do not merge or split items, and do not add any explanation.")
                               .arg(texts.size())
                               .arg(englishLanguageName(target));
    const QString userPayload = QString::fromUtf8(
        QJsonDocument(QJsonArray::fromStringList(texts)).toJson(QJsonDocument::Compact));

    QString endpoint = m_baseUrl;
    while (endpoint.endsWith(QLatin1Char('/')))
        endpoint.chop(1);

    QJsonObject body;
    QNetworkRequest request;
    if (gemini) {
        if (!endpoint.endsWith(QLatin1String(":generateContent"))) {
            // 支持填 https://generativelanguage.googleapis.com 或 .../v1beta 或 .../v1beta/models
            if (!endpoint.endsWith(QLatin1String("/models"))) {
                if (!endpoint.contains(QLatin1String("/v1")))
                    endpoint += QLatin1String("/v1beta");
                endpoint += QLatin1String("/models");
            }
            const QString modelName = m_model.startsWith(QLatin1String("models/")) ? m_model.mid(7) : m_model;
            endpoint += QLatin1Char('/') + modelName + QLatin1String(":generateContent");
        }
        request.setUrl(QUrl(endpoint));
        if (!apiKey.isEmpty())
            request.setRawHeader("x-goog-api-key", apiKey.toUtf8());
        body = QJsonObject{
            {QStringLiteral("systemInstruction"),
             QJsonObject{{QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("text"), system}}}}}},
            {QStringLiteral("contents"),
             QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                    {QStringLiteral("parts"),
                                     QJsonArray{QJsonObject{{QStringLiteral("text"), userPayload}}}}}}},
            {QStringLiteral("generationConfig"),
             QJsonObject{{QStringLiteral("temperature"), 0},
                         {QStringLiteral("responseMimeType"), QStringLiteral("application/json")},
                         {QStringLiteral("responseSchema"),
                          QJsonObject{{QStringLiteral("type"), QStringLiteral("ARRAY")},
                                      {QStringLiteral("items"),
                                       QJsonObject{{QStringLiteral("type"), QStringLiteral("STRING")}}}}}}},
        };
    } else {
        // 地址可以填到 /v1 为止，也可以填完整的 /chat/completions
        if (!endpoint.endsWith(QLatin1String("/chat/completions")))
            endpoint += QLatin1String("/chat/completions");
        request.setUrl(QUrl(endpoint));
        if (!apiKey.isEmpty())
            request.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
        body = QJsonObject{
            {QStringLiteral("model"), m_model},
            {QStringLiteral("stream"), false},
            {QStringLiteral("temperature"), 0},
            {QStringLiteral("messages"),
             QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), system}},
                        QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), userPayload}}}},
        };
    }
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setTransferTimeout(kTimeoutMs);

    QNetworkReply* reply = m_net->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    const int count = int(texts.size());
    connect(reply, &QNetworkReply::finished, this, [this, reply, gemini, texts, target, apiKey, attempt, count, onDone] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        const QJsonObject json = QJsonDocument::fromJson(data).object();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        if (reply->error() != QNetworkReply::NoError) {
            if (attempt < kMaxRetries && reply->error() != QNetworkReply::OperationCanceledError
                && isRetryableHttpStatus(status)) {
                QTimer::singleShot(kRetryDelayMs, this, [this, texts, target, apiKey, attempt, onDone] {
                    sendRequest(texts, target, apiKey, attempt + 1, onDone);
                });
                return;
            }
            // 服务返回的错误说明比 Qt 的网络错误更有用（Key 不对、余额不足、限流…）
            QString message = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
            if (message.isEmpty())
                message = json.value(QStringLiteral("error")).toString();
            if (message.isEmpty())
                message = reply->errorString();
            onDone({}, status ? QStringLiteral("HTTP %1：%2").arg(status).arg(message) : message);
            return;
        }

        QString finishReason;
        const QString content = gemini ? extractGeminiContent(json, &finishReason) : extractOpenAiContent(json);
        QStringList out = parseTranslationArray(content, count);
        if (out.isEmpty() && count == 1 && !content.trimmed().isEmpty()) {
            // 只有一段时，模型没按 JSON 数组回复也能用
            QString single = content.trimmed();
            if (single.startsWith(QLatin1String("```")) && single.endsWith(QLatin1String("```"))) {
                const qsizetype nl = single.indexOf(QLatin1Char('\n'));
                if (nl > 0 && single.size() > nl + 4)
                    single = single.mid(nl + 1, single.size() - nl - 4).trimmed();
            }
            if (!single.isEmpty())
                out << single;
        }
        if (out.isEmpty()) {
            // 模型偶发格式走偏时自动重试一次
            if (attempt < kMaxRetries && finishReason != QLatin1String("SAFETY")) {
                QTimer::singleShot(kRetryDelayMs, this, [this, texts, target, apiKey, attempt, onDone] {
                    sendRequest(texts, target, apiKey, attempt + 1, onDone);
                });
                return;
            }
            if (finishReason == QLatin1String("SAFETY"))
                onDone({}, tr("翻译内容被模型安全策略拦截"));
            else if (finishReason == QLatin1String("MAX_TOKENS"))
                onDone({}, tr("翻译结果过长被截断，请缩小截图范围后重试"));
            else
                onDone({}, tr("翻译服务返回的内容无法解析"));
            return;
        }
        onDone(out, QString());
    });
}
