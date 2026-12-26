#include "translate/modeldownloader.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FAIL [%d]: %s\n", __LINE__, msg);           \
            return 1;                                                         \
        }                                                                     \
    } while (0)

namespace {

QByteArray makePayload(int size)
{
    QByteArray data;
    data.resize(size);
    uint32_t x = 0x12345678u;
    for (int i = 0; i < size; ++i) {
        x = x * 1664525u + 1013904223u;
        data[i] = static_cast<char>((x >> 16) & 0xFF);
    }
    return data;
}

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// 轻量本地 HTTP 服务器，支持模拟断线、HTTP 206 Range 续传、503 故障与忽略 Range 的 200 回退
class MockHttpServer : public QTcpServer {
public:
    using Handler = std::function<void(QTcpSocket* sock, const QString& path, qint64 rangeStart)>;

    explicit MockHttpServer(Handler h, QObject* parent = nullptr)
        : QTcpServer(parent)
        , m_handler(std::move(h))
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* sock = nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                connect(sock, &QTcpSocket::readyRead, sock, [this, sock, buf] {
                    buf->append(sock->readAll());
                    const int hdrEnd = buf->indexOf("\r\n\r\n");
                    if (hdrEnd < 0)
                        return;
                    const QByteArray headerBlock = buf->left(hdrEnd);
                    buf->clear();
                    const QList<QByteArray> lines = headerBlock.split('\n');
                    QString path;
                    if (!lines.isEmpty()) {
                        const QList<QByteArray> parts = lines.first().trimmed().split(' ');
                        if (parts.size() >= 2)
                            path = QString::fromLatin1(parts[1]);
                    }
                    qint64 rangeStart = -1;
                    static const QRegularExpression kRangeRe(QStringLiteral("^Range:\\s*bytes=(\\d+)-"),
                                                             QRegularExpression::CaseInsensitiveOption);
                    for (const QByteArray& ln : lines) {
                        const auto m = kRangeRe.match(QString::fromLatin1(ln).trimmed());
                        if (m.hasMatch())
                            rangeStart = m.captured(1).toLongLong();
                    }
                    m_handler(sock, path, rangeStart);
                });
                connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            }
        });
    }

    QString urlFor(const QString& path) const
    {
        return QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(path);
    }

private:
    Handler m_handler;
};

void sendRangeOrFull(QTcpSocket* sock, const QByteArray& payload, qint64 rangeStart, qint64 maxBytesToSend,
                     bool honorRange)
{
    const qint64 total = payload.size();
    qint64 start = 0;
    QByteArray header;
    if (honorRange && rangeStart > 0 && rangeStart < total) {
        start = rangeStart;
        const qint64 remain = total - start;
        header = "HTTP/1.1 206 Partial Content\r\n"
                 "Accept-Ranges: bytes\r\n"
                 "Content-Range: bytes "
                 + QByteArray::number(start) + "-" + QByteArray::number(total - 1) + "/" + QByteArray::number(total)
                 + "\r\nContent-Length: " + QByteArray::number(remain) + "\r\nConnection: close\r\n\r\n";
    } else {
        header = "HTTP/1.1 200 OK\r\n"
                 "Accept-Ranges: bytes\r\n"
                 "Content-Length: "
                 + QByteArray::number(total) + "\r\nConnection: close\r\n\r\n";
    }
    const qint64 toSend = maxBytesToSend > 0 ? qMin(maxBytesToSend, total - start) : (total - start);
    sock->write(header);
    sock->write(payload.mid(int(start), int(toSend)));
    sock->flush();
    // 若模拟中途断线，等缓冲区发完立即强行关闭
    if (toSend < total - start) {
        QTimer::singleShot(30, sock, [sock] { sock->abort(); });
    } else {
        sock->disconnectFromHost();
    }
}

bool waitForFinish(ModelDownloader& dl, const QString& packId, bool* outOk, QString* outErr, int timeoutMs = 15000)
{
    QEventLoop loop;
    bool done = false;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto conn = QObject::connect(&dl, &ModelDownloader::finished, &loop,
                                 [&](const QString& id, bool ok, const QString& err) {
                                     if (id != packId)
                                         return;
                                     done = true;
                                     if (outOk)
                                         *outOk = ok;
                                     if (outErr)
                                         *outErr = err;
                                     loop.quit();
                                 });
    timer.start(timeoutMs);
    loop.exec();
    QObject::disconnect(conn);
    return done;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    // 用例 1：中途两次断线后，通过 HTTP 206 Range 断点续传完整拼接文件
    {
        const QByteArray payload = makePayload(256 * 1024);
        int reqCount = 0;
        QList<qint64> seenRanges;
        MockHttpServer server([&](QTcpSocket* sock, const QString&, qint64 rangeStart) {
            ++reqCount;
            seenRanges.append(rangeStart);
            if (reqCount == 1)
                sendRangeOrFull(sock, payload, rangeStart, 90000, true);
            else if (reqCount == 2)
                sendRangeOrFull(sock, payload, rangeStart, 70000, true);
            else
                sendRangeOrFull(sock, payload, rangeStart, -1, true);
        });
        CHECK(server.listen(QHostAddress::LocalHost, 0), "server 1 listen failed");

        QTemporaryDir tmp;
        CHECK(tmp.isValid(), "temp dir 1 invalid");
        ModelPackSpec spec;
        spec.id = QStringLiteral("resume-test");
        spec.displayName = QStringLiteral("Resume Test");
        spec.files = {{QStringLiteral("model.onnx"), {server.urlFor(QStringLiteral("/model.onnx"))}, payload.size()}};

        ModelDownloader dl;
        bool ok = false;
        QString err;
        dl.startCustom(spec, tmp.path());
        CHECK(waitForFinish(dl, spec.id, &ok, &err), "test 1 timed out");
        CHECK(ok, qPrintable(QStringLiteral("test 1 failed: ") + err));
        CHECK(reqCount >= 3, "expected >= 3 requests with breakpoint resume");
        CHECK(seenRanges.size() >= 3 && seenRanges[1] > 0 && seenRanges[2] > seenRanges[1],
              "expected strictly increasing Range offsets");
        CHECK(!QFileInfo::exists(QDir(tmp.path()).filePath(QStringLiteral("model.onnx.part"))),
              ".part file should be renamed after completion");
        CHECK(readFile(QDir(tmp.path()).filePath(QStringLiteral("model.onnx"))) == payload,
              "assembled file content mismatch after resume");
    }

    // 用例 2：用户手动暂停（保留 .part 断点）后再恢复续传
    {
        const QByteArray payload = makePayload(192 * 1024);
        QList<qint64> seenRanges;
        MockHttpServer server([&](QTcpSocket* sock, const QString&, qint64 rangeStart) {
            seenRanges.append(rangeStart);
            if (seenRanges.size() == 1) {
                // 分两次发前 64KB（间隔 150ms 跨过进度节流窗口）再保持连接，确保触发 progressChanged 并稳定 pause()
                const qint64 total = payload.size();
                QByteArray hdr = "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: "
                                 + QByteArray::number(total) + "\r\nConnection: close\r\n\r\n";
                sock->write(hdr);
                sock->write(payload.left(32768));
                sock->flush();
                QTimer::singleShot(150, sock, [sock, payload] {
                    if (sock->state() == QAbstractSocket::ConnectedState) {
                        sock->write(payload.mid(32768, 32768));
                        sock->flush();
                    }
                });
            } else {
                sendRangeOrFull(sock, payload, rangeStart, -1, true);
            }
        });
        CHECK(server.listen(QHostAddress::LocalHost, 0), "server 2 listen failed");

        QTemporaryDir tmp;
        CHECK(tmp.isValid(), "temp dir 2 invalid");
        ModelPackSpec spec;
        spec.id = QStringLiteral("pause-test");
        spec.files = {{QStringLiteral("weights.onnx"), {server.urlFor(QStringLiteral("/weights.onnx"))}, payload.size()}};

        ModelDownloader dl;
        QEventLoop pauseLoop;
        bool paused = false;
        QObject::connect(&dl, &ModelDownloader::progressChanged, &pauseLoop,
                         [&](const QString& id, const ModelPackProgress& p) {
                             if (!paused && id == spec.id && p.downloadedBytes >= 32768) {
                                 paused = true;
                                 dl.pause(spec.id);
                                 pauseLoop.quit();
                             }
                         });
        QTimer::singleShot(5000, &pauseLoop, &QEventLoop::quit);
        dl.startCustom(spec, tmp.path());
        pauseLoop.exec();
        CHECK(paused, "failed to pause mid-download");

        const ModelPackProgress mid = ModelDownloader::inspectPack(spec, tmp.path());
        CHECK(mid.status == ModelPackStatus::Partial, "paused pack should report Partial status");
        CHECK(mid.downloadedBytes >= 32768 && mid.downloadedBytes < payload.size(),
              "paused .part byte count out of range");

        bool ok = false;
        QString err;
        dl.startCustom(spec, tmp.path());
        CHECK(waitForFinish(dl, spec.id, &ok, &err), "test 2 resume timed out");
        CHECK(ok, qPrintable(QStringLiteral("test 2 resume failed: ") + err));
        CHECK(seenRanges.size() >= 2 && seenRanges[1] == mid.downloadedBytes,
              "resume request should start exactly at paused .part offset");
        CHECK(readFile(QDir(tmp.path()).filePath(QStringLiteral("weights.onnx"))) == payload,
              "resumed file content mismatch");
    }

    // 用例 3：主镜像返回 503 自动切换备用镜像；服务器不支持 Range（返回 200）时安全覆盖 .part
    {
        const QByteArray payload = makePayload(64 * 1024);
        MockHttpServer server([&](QTcpSocket* sock, const QString& path, qint64 rangeStart) {
            if (path == QLatin1String("/bad")) {
                sock->write("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                sock->flush();
                sock->disconnectFromHost();
                return;
            }
            // 刻意忽略 Range 头返回 200 OK，验证下载器能清空旧 .part 从头写齐
            sendRangeOrFull(sock, payload, rangeStart, -1, false);
        });
        CHECK(server.listen(QHostAddress::LocalHost, 0), "server 3 listen failed");

        QTemporaryDir tmp;
        CHECK(tmp.isValid(), "temp dir 3 invalid");
        // 预先写入一段旧的 .part 脏数据
        {
            QFile f(QDir(tmp.path()).filePath(QStringLiteral("vocab.json.part")));
            CHECK(f.open(QIODevice::WriteOnly), "failed to seed .part file");
            f.write(QByteArray(512, 'X'));
        }

        ModelPackSpec spec;
        spec.id = QStringLiteral("fallback-test");
        spec.files = {{QStringLiteral("vocab.json"),
                       {server.urlFor(QStringLiteral("/bad")), server.urlFor(QStringLiteral("/good"))},
                       payload.size()}};

        ModelDownloader dl;
        bool ok = false;
        QString err;
        dl.startCustom(spec, tmp.path());
        CHECK(waitForFinish(dl, spec.id, &ok, &err), "test 3 timed out");
        CHECK(ok, qPrintable(QStringLiteral("test 3 failed: ") + err));
        CHECK(readFile(QDir(tmp.path()).filePath(QStringLiteral("vocab.json"))) == payload,
              "200 OK fallback should overwrite stale .part cleanly");
    }

    std::printf("modeldownloader_test OK\n");
    return 0;
}
