#include "localengine.h"

#include "dictionary.h"
#include "marianmt.h"
#include "modeldownloader.h"

#include <QMetaObject>
#include <QPointer>
#include <atomic>

namespace {

constexpr int kUnloadAfterMs = 3 * 60 * 1000;

QString packIdForTarget(const QString& target)
{
    if (target == QLatin1String("zh-Hans") || target == QLatin1String("zh-Hant"))
        return QStringLiteral("en-zh");
    if (target == QLatin1String("en"))
        return QStringLiteral("zh-en");
    return QString();
}

} // namespace

LocalEngine::LocalEngine(QObject* parent)
    : TranslationEngine(parent)
{
    m_pool.setMaxThreadCount(1);
    m_idle.setSingleShot(true);
    m_idle.setInterval(kUnloadAfterMs);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        m_pool.start([this] {
            m_model.reset();
            m_loadedPack.clear();
        });
    });
}

LocalEngine::~LocalEngine()
{
    m_pool.clear();
    m_pool.waitForDone();
}

QString LocalEngine::name() const
{
    return tr("离线神经翻译（ONNX）");
}

QString LocalEngine::setupError() const
{
    // 即便模型包未下载，内置英汉词典仍可兜底单词翻译；因此具体方向检查放在 translate() 中给出精确提示
    return QString();
}

void LocalEngine::translate(const QStringList& texts, const QString& target, Callback onDone)
{
    translate(texts, target, nullptr, std::move(onDone));
}

void LocalEngine::translate(const QStringList& texts, const QString& target, QObject* context, Callback onDone)
{
    const QString packId = packIdForTarget(target);
    if (packId.isEmpty()) {
        onDone({}, tr("离线神经翻译仅支持中英互译；翻译成其他语言请在“设置 → 翻译”中切换引擎"));
        return;
    }

    const bool targetIsCjk = (packId == QLatin1String("en-zh"));
    if (!ModelDownloader::isPackInstalled(packId)) {
        // 未下载模型包时，若全部为单个英文单词且目标为中文，优先用内置离线词典毫秒级兜底
        if (targetIsCjk && !texts.isEmpty()) {
            QStringList dictOut;
            dictOut.reserve(texts.size());
            bool allHit = true;
            for (const QString& s : texts) {
                const QString m = Dictionary::isLookupWord(s) ? Dictionary::instance().briefMeaning(s) : QString();
                if (m.isEmpty()) {
                    allHit = false;
                    break;
                }
                dictOut << m;
            }
            if (allHit) {
                onDone(dictOut, QString());
                return;
            }
        }
        const QString dirLabel = targetIsCjk ? tr("英 → 中") : tr("中 → 英");
        onDone({}, tr("尚未下载「%1」离线翻译模型包，请在“设置 → 翻译”中下载（支持断点续传）").arg(dirLabel));
        return;
    }

    m_idle.stop();
    const QPointer<QObject> guard(context);
    const bool hasContext = context != nullptr;
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    if (hasContext && context) {
        connect(context, &QObject::destroyed, this, [cancelled] { cancelled->store(true, std::memory_order_relaxed); });
    }
    const QString modelDir = ModelDownloader::packDir(packId);
    m_pool.start([this, texts, packId, modelDir, targetIsCjk, guard, hasContext, cancelled,
                  onDone = std::move(onDone)]() mutable {
        QStringList out;
        QString error;
        try {
            if (!m_model || m_loadedPack != packId) {
                auto next = std::make_unique<MarianMtModel>();
                if (!next->load(modelDir, &error)) {
                    error = tr("加载离线翻译模型失败：%1").arg(error);
                } else {
                    m_model = std::move(next);
                    m_loadedPack = packId;
                }
            }
            if (error.isEmpty() && m_model) {
                out.reserve(texts.size());
                for (const QString& item : texts) {
                    if (cancelled->load(std::memory_order_relaxed))
                        return;
                    // 单个英文词直接查内置词典会更快且更符合 UI 术语习惯，句子走神经翻译模型
                    if (targetIsCjk && Dictionary::isLookupWord(item)) {
                        const QString brief = Dictionary::instance().briefMeaning(item);
                        if (!brief.isEmpty()) {
                            out << brief;
                            continue;
                        }
                    }
                    out << m_model->translate(item, targetIsCjk, cancelled.get());
                }
            }
        } catch (const std::exception& e) {
            error = tr("离线翻译失败：%1").arg(QString::fromUtf8(e.what()));
        }
        if (cancelled->load(std::memory_order_relaxed))
            return;
        QMetaObject::invokeMethod(
            this,
            [this, guard, hasContext, cancelled, out = std::move(out), error = std::move(error),
             onDone = std::move(onDone)]() mutable {
                m_idle.start();
                if (cancelled->load(std::memory_order_relaxed) || (hasContext && !guard))
                    return;
                onDone(out, error);
            },
            Qt::QueuedConnection);
    });
}
