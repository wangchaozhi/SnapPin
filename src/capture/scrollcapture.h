#pragma once

#include "overlaywindow.h"
#include "scrollstitcher.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <array>
#include <cstdint>
#include <vector>

class IScreenCapturer;
class IWheelThrottle;
class QLabel;
class QScreen;
class QWidget;

// 长截图会话：在选区外画一圈边框（鼠标可穿透），用户用滚轮滚动内容，
// 定时截取选区并交给 ScrollStitcher 拼接；旁边的控制面板显示预览和完成按钮。
// 选区内的滚轮输入由 IWheelThrottle 接管，每拼接完一步才放出下一步，滚得再快也能接上
class ScrollCaptureSession : public QObject {
    Q_OBJECT
public:
    // globalRect：选区的全局逻辑坐标，必须位于 screen 内
    ScrollCaptureSession(IScreenCapturer* capturer, IWheelThrottle* throttle, QScreen* screen,
                         const QRect& globalRect, QObject* parent = nullptr);
    ~ScrollCaptureSession() override;

    void start();

signals:
    void finished(const QImage& image, const QRect& globalRect, FinishAction action);
    void closed();

private:
    void tick();
    void replayNextStep();
    void adaptReplayStep();
    void beginAwaiting();
    void recoverFromNoMatch();
    void debugLog(const QString& line, const QImage* frame = nullptr);
    void updatePanel(ScrollStitcher::Result r);
    void updateStatus();
    void finish(FinishAction action);
    void close();
    QWidget* createPanel();

    IScreenCapturer* m_capturer;
    IWheelThrottle* m_throttle;
    QPointer<QScreen> m_screen;
    QRect m_globalRect;
    QRect m_physRect; // 截图中的物理像素区域
    qreal m_dpr;
    int m_ignoreRight; // 物理像素
    ScrollStitcher m_stitcher;
    QTimer m_timer;
    QWidget* m_frame = nullptr;
    QWidget* m_panel = nullptr;
    QLabel* m_preview = nullptr;
    QLabel* m_sizeBadge = nullptr;
    QLabel* m_status = nullptr;
    QWidget* m_permissionRow = nullptr; // 缺少系统权限、无法接管滚动时的授权提示
    QString m_statusBase;
    bool m_statusWarning = false;
    bool m_closed = false;
    struct FrameSig {
        static constexpr int kBins = 32;
        static constexpr int kDim = kBins * 3;
        int x0 = 0;
        int x1 = 0;
        std::vector<std::array<uint8_t, kDim>> profile;
        std::vector<bool> uniform;
    };
    FrameSig signature(const QImage& img) const;
    static bool nearlyIdentical(const FrameSig& a, const FrameSig& b);
    static bool noMotion(const FrameSig& a, const FrameSig& b);

    FrameSig m_lastSig;          // 上一次截到的帧
    QElapsedTimer m_stillClock;  // 画面停止上下移动的时长
    bool m_settled = false;      // 当前静止画面已交给拼接器

    bool m_throttleActive = false;
    bool m_awaitingResponse = false; // 已重放一步，等画面滚动并停稳
    bool m_motionSinceReplay = false;
    QElapsedTimer m_sinceReplay;
    int m_replayStep = 120;          // 每步重放的滚轮量，按实际滚动距离自适应
    int m_stepCeiling = 360;         // 步长上限；接不上后降低
    int m_lastReplayDelta = 0;
    int m_lastReplaySigned = 0;  // 上一步重放的滚轮量（带方向），对不上时据此退回
    bool m_recovering = false;   // 正在退回上一步
};
