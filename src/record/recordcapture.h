#pragma once

#include "app/appsettings.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

class IRegionStream;
class IScreenCapturer;
class QLabel;
class QPushButton;
class QScreen;
class QStackedWidget;
class QWidget;

// 飞书风格录屏会话：
// 1. 选区外围显示鼠标穿透的录制边框（准备态蓝框 / 录制中红框 / 暂停橙框）
// 2. 选区下方悬浮胶囊控制条：支持 MP4 / GIF 切换、帧率选择、开始/暂停/继续/完成/取消
// 3. 后台独立编码线程实时写入视频或 GIF，不阻塞 UI；完成后自动保存并复制文件到剪贴板，原地展示快捷操作条
class RecordCaptureSession : public QObject {
    Q_OBJECT
public:
    enum class Format { Mp4, Gif };
    enum class Quality { Compact = 0, Standard = 1, High = 2 };

    RecordCaptureSession(IScreenCapturer* capturer, const AppSettings& settings, QScreen* screen,
                         const QRect& globalRect, QObject* parent = nullptr);
    ~RecordCaptureSession() override;

    void start();

signals:
    void finished(const QString& filePath, Format format);
    void closed();

private:
    struct QueuedFrame {
        QImage image;
        qint64 timestampMs = 0;
        int delayMs = 33;
    };

    void createUi();
    void positionBar();
    void updateFormatUi();
    void updateFpsUi();
    void updateQualityUi();
    void updateCursorUi();
    void updateCountdownUi();
    void updateTimerUi();
    void applyRegionRect(const QRect& newGlobalRect);

    void onStartClicked();
    void beginRecording();
    void togglePause();
    void stopAndExport();
    void discardAndClose();
    void captureTick();
    void stopStream();
    void paintClickRipples(QPixmap& shot);
    void paintClickRipplesOnImage(QImage& regionImg);
    void workerLoop();
    void onExportFinished(bool ok, const QString& error);

    QString makeOutputPath() const;
    void openSavedFile();
    void revealSavedFile();
    void saveAsCopy();
    void closeSession();

    IScreenCapturer* m_capturer;
    AppSettings m_settings;
    QPointer<QScreen> m_screen;
    QRect m_globalRect;
    QRect m_physRect;
    qreal m_dpr = 1.0;

    Format m_format = Format::Mp4;
    Quality m_quality = Quality::Standard;
    int m_mp4Fps = 30;
    int m_gifFps = 15;
    int m_activeFps = 30;
    bool m_recordCursor = true;
    bool m_countdownEnabled = false;
    int m_countdownLeft = 0;
    int m_outWidth = 0;
    int m_outHeight = 0;
    QString m_outputPath;

    enum class State { Ready, Countdown, Recording, Paused, Exporting, Done };
    State m_state = State::Ready;
    bool m_closed = false;

    struct ClickRipple {
        QPoint localPos; // 相对屏幕逻辑坐标
        qint64 startMs = 0;
        bool rightButton = false;
    };
    std::vector<ClickRipple> m_ripples;
    bool m_prevLeftDown = false;
    bool m_prevRightDown = false;

    // 录制计时（扣除暂停时长）
    QElapsedTimer m_clock;
    qint64 m_accumulatedMs = 0;
    qint64 m_lastFrameMs = -1;
    QImage m_lastEnqueuedFrame; // MP4 VFR 静止帧检测用
    QTimer m_captureTimer;
    QTimer m_uiTimer;
    QTimer m_countdownTimer;
    QTimer m_autoCloseTimer;
    bool m_blinkOn = true;

    // 原生高帧率区域帧流（macOS SCStream 4K/5K 60fps 直采，非支持平台为空并自动回退 grab）
    std::unique_ptr<IRegionStream> m_regionStream;
    std::mutex m_streamMutex;
    QImage m_streamFrame;

    // 后台编码线程与有界帧队列
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<QueuedFrame> m_queue;
    bool m_stopWorker = false;
    bool m_abortWorker = false;
    std::thread m_worker;

    // UI 控件
    QWidget* m_frame = nullptr;
    QWidget* m_countdownOverlay = nullptr;
    QWidget* m_bar = nullptr;
    QStackedWidget* m_stack = nullptr;

    // Ready 页控件
    QPushButton* m_mp4Btn = nullptr;
    QPushButton* m_gifBtn = nullptr;
    QPushButton* m_fpsBtn = nullptr;
    QPushButton* m_qualityBtn = nullptr;
    QPushButton* m_cursorBtn = nullptr;
    QPushButton* m_countdownBtn = nullptr;
    QLabel* m_sizeLabel = nullptr;

    // Recording 页控件
    QLabel* m_recDot = nullptr;
    QLabel* m_timeLabel = nullptr;
    QLabel* m_formatBadge = nullptr;
    QPushButton* m_pauseBtn = nullptr;

    // Exporting 页控件
    QLabel* m_exportLabel = nullptr;

    // Done 页控件
    QLabel* m_doneLabel = nullptr;
};
