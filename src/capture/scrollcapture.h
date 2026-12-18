#pragma once

#include "overlaywindow.h"
#include "scrollstitcher.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPointer>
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
class QWidget;

// 录制式长截图会话：在选区外画一圈鼠标穿透边框，以高帧率（~25 FPS）持续采集选区画面，
// 交由后台线程的 ScrollStitcher 进行连续帧桥接跟踪与零漂移拼接。
// 无需拦截滚轮或辅助功能权限，支持触控板惯性、滚轮、拖拽滚动条与键盘翻页。
class ScrollCaptureSession : public QObject {
    Q_OBJECT
public:
    // globalRect：选区的全局逻辑坐标，必须位于 screen 内
    ScrollCaptureSession(IScreenCapturer* capturer, QScreen* screen, const QRect& globalRect,
                         QObject* parent = nullptr);
    ~ScrollCaptureSession() override;

    void start();

signals:
    void finished(const QImage& image, const QRect& globalRect, FinishAction action);
    void closed();

private:
    void tick();
    void enqueueFrame(QImage&& frame);
    void workerLoop();
    void stopStream();
    void stopWorker(bool drain);
    void onWorkerUpdate(ScrollStitcher::Result r, int totalHeight, int stitchedFrames, const QImage& preview);
    void togglePause();
    void updateStatus(const QString& text, bool warning);
    void debugLog(const QString& line, const QImage* frame = nullptr);
    void finish(FinishAction action);
    void close();
    QWidget* createPanel();

    IScreenCapturer* m_capturer;
    QPointer<QScreen> m_screen;
    QRect m_globalRect;
    QRect m_physRect; // 截图中的物理像素区域
    qreal m_dpr;
    int m_ignoreRight; // 物理像素
    ScrollStitcher m_stitcher;

    QTimer m_timer;
    QWidget* m_frame = nullptr;
    QWidget* m_panel = nullptr;
    QLabel* m_dot = nullptr;
    QLabel* m_preview = nullptr;
    QLabel* m_sizeBadge = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_pauseBtn = nullptr;

    bool m_paused = false;
    bool m_closed = false;
    bool m_full = false;
    int m_consecutiveNoMatch = 0;
    std::atomic<bool> m_pausedAtomic{false};
    std::atomic<bool> m_fullAtomic{false};
    std::unique_ptr<IRegionStream> m_regionStream;
    int m_previewTargetW = 164;
    int m_previewTargetH = 300;
    qreal m_previewDpr = 1.0;

    // 采集线程（主线程）→ 拼接线程（后台线程）的有界队列
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<QImage> m_queue;
    bool m_stopWorker = false;
    bool m_drainAndStop = false;
    std::thread m_worker;
};
