#include "macplatform.h"

#include <QCursor>
#include <QDateTime>
#include <QImage>
#include <QPainter>
#include <QScreen>

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

namespace {

constexpr qint64 kContentTtlMs = 5000;                 // 显示器列表缓存时长
constexpr int64_t kTimeoutNs = 3 * int64_t(NSEC_PER_SEC); // ScreenCaptureKit 是异步接口，同步等待的上限

CGDirectDisplayID displayIdFor(QScreen* screen)
{
    // Qt 的全局逻辑坐标与 CoreGraphics 全局坐标一致
    const QPoint c = screen->geometry().center();
    CGDirectDisplayID id = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(CGPointMake(c.x(), c.y()), 1, &id, &count) != kCGErrorSuccess || count == 0)
        return CGMainDisplayID();
    return id;
}

// 转成不带 alpha 的 32 位图（与 Windows 实现一致，后续的拼接、取色都按 RGB32 处理）
QImage toImage(CGImageRef cg)
{
    const size_t w = CGImageGetWidth(cg);
    const size_t h = CGImageGetHeight(cg);
    QImage image(int(w), int(h), QImage::Format_RGB32);
    if (image.isNull())
        return {};
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(image.bits(), w, h, 8, size_t(image.bytesPerLine()), cs,
                                             kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(cs);
    if (!ctx)
        return {};
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), cg);
    CGContextRelease(ctx);
    return image;
}

} // namespace

struct MacScreenCapturer::Impl {
    SCShareableContent* content = nil;
    qint64 fetchedAt = 0;
    quint64 excludedRev = 0;

    SCDisplay* display(CGDirectDisplayID id, bool refresh)
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const quint64 rev = macExcludedCaptureRevision();
        if (refresh || !content || now - fetchedAt > kContentTtlMs || rev != excludedRev) {
            __block SCShareableContent* fetched = nil;
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:^(SCShareableContent* c, NSError*) {
                                                             fetched = c;
                                                             dispatch_semaphore_signal(done);
                                                         }];
            if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kTimeoutNs)) != 0)
                return nil;
            content = fetched;
            fetchedAt = now;
            excludedRev = rev;
        }
        for (SCDisplay* d in content.displays) {
            if (d.displayID == id)
                return d;
        }
        return nil;
    }

    QImage capture(SCDisplay* display, const QSize& pixelSize)
    {
        // 默认不排除任何窗口（贴图也要截进去）；只排除标记为截屏不可见的窗口（如长截图控制面板与边框）
        const QSet<quint32> excludedIds = macExcludedCaptureWindowIds();
        NSMutableArray<SCWindow*>* excluded = [NSMutableArray array];
        if (!excludedIds.isEmpty() && content) {
            for (SCWindow* w in content.windows) {
                if (excludedIds.contains(quint32(w.windowID)))
                    [excluded addObject:w];
            }
        }
        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:excluded];
        SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
        config.width = size_t(pixelSize.width());
        config.height = size_t(pixelSize.height());
        config.showsCursor = NO;
        config.captureResolution = SCCaptureResolutionBest;
        config.colorSpaceName = kCGColorSpaceSRGB;

        struct CaptureState {
            std::mutex mutex;
            bool timedOut = false;
            CGImageRef image = nullptr;
        };
        auto state = std::make_shared<CaptureState>();
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [SCScreenshotManager captureImageWithFilter:filter
                                      configuration:config
                                  completionHandler:^(CGImageRef image, NSError*) {
                                      if (image) {
                                          std::lock_guard<std::mutex> lock(state->mutex);
                                          if (!state->timedOut)
                                              state->image = CGImageRetain(image);
                                      }
                                      dispatch_semaphore_signal(done);
                                  }];
        const bool timedOut = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kTimeoutNs)) != 0;
        CGImageRef result = nullptr;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (timedOut)
                state->timedOut = true;
            result = state->image;
            state->image = nullptr;
        }
        if (timedOut) {
            if (result)
                CGImageRelease(result);
            return {};
        }
        if (!result)
            return {};
        QImage image = toImage(result);
        CGImageRelease(result);
        return image;
    }
};

MacScreenCapturer::MacScreenCapturer()
    : d(new Impl)
{
}

MacScreenCapturer::~MacScreenCapturer()
{
    delete d;
}

QPixmap MacScreenCapturer::grab(QScreen* screen)
{
    const qreal dpr = screen->devicePixelRatio();
    const QSize pixelSize = (QSizeF(screen->geometry().size()) * dpr).toSize();
    const CGDirectDisplayID id = displayIdFor(screen);

    QImage image;
    if (CGPreflightScreenCaptureAccess()) {
        SCDisplay* display = d->display(id, false);
        if (!display) // 显示器插拔后缓存失效
            display = d->display(id, true);
        if (display)
            image = d->capture(display, pixelSize);
    }
    if (image.isNull())
        return screen->grabWindow(0);

    QPixmap pixmap = QPixmap::fromImage(std::move(image));
    pixmap.setDevicePixelRatio(dpr);
    return pixmap;
}

namespace {

struct RegionStreamState {
    std::mutex mutex;
    std::function<void(QImage)> callback;
    std::atomic<bool> active{false};
};

} // namespace

@interface SnapPinRegionStreamOutput : NSObject <SCStreamOutput>
- (instancetype)initWithState:(std::shared_ptr<RegionStreamState>)state;
@end

@implementation SnapPinRegionStreamOutput {
    std::shared_ptr<RegionStreamState> _state;
}

- (instancetype)initWithState:(std::shared_ptr<RegionStreamState>)state
{
    self = [super init];
    if (self)
        _state = std::move(state);
    return self;
}

- (void)stream:(SCStream*)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type
{
    Q_UNUSED(stream)
    if (!_state || !_state->active.load(std::memory_order_acquire))
        return;
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sampleBuffer))
        return;

    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    if (attachments && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
        if (dict) {
            CFTypeRef statusRef = CFDictionaryGetValue(dict, (__bridge const void*)SCStreamFrameInfoStatus);
            if (statusRef && CFGetTypeID(statusRef) == CFNumberGetTypeID()) {
                NSInteger status = 0;
                CFNumberGetValue(static_cast<CFNumberRef>(statusRef), kCFNumberNSIntegerType, &status);
                if (status != SCFrameStatusComplete)
                    return;
            }
        }
    }

    CVImageBufferRef pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!pixelBuffer)
        return;

    if (CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
        return;

    const size_t w = CVPixelBufferGetWidth(pixelBuffer);
    const size_t h = CVPixelBufferGetHeight(pixelBuffer);
    const size_t srcStride = CVPixelBufferGetBytesPerRow(pixelBuffer);
    const auto* srcBase = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));

    QImage img;
    if (srcBase && w > 0 && h > 0) {
        img = QImage(int(w), int(h), QImage::Format_RGB32);
        if (!img.isNull()) {
            const size_t copyBytes = std::min(srcStride, size_t(img.bytesPerLine()));
            for (size_t y = 0; y < h; ++y)
                std::memcpy(img.scanLine(int(y)), srcBase + y * srcStride, copyBytes);
        }
    }
    CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);

    if (img.isNull())
        return;

    std::function<void(QImage)> cb;
    {
        std::lock_guard<std::mutex> lock(_state->mutex);
        if (!_state->active.load(std::memory_order_relaxed) || !_state->callback)
            return;
        cb = _state->callback;
    }
    cb(std::move(img));
}

@end

namespace {

class MacRegionStream : public IRegionStream {
public:
    MacRegionStream(CGDirectDisplayID displayId, const QRect& localRect, qreal dpr, int fps, bool showCursor)
        : m_displayId(displayId)
        , m_localRect(localRect)
        , m_dpr(dpr)
        , m_fps(std::max(1, fps))
        , m_showCursor(showCursor)
    {
    }

    ~MacRegionStream() override { stop(); }

    bool start(std::function<void(QImage)> onFrame) override
    {
        if (!CGPreflightScreenCaptureAccess() || m_localRect.isEmpty())
            return false;

        __block SCShareableContent* content = nil;
        dispatch_semaphore_t contentDone = dispatch_semaphore_create(0);
        [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent* c, NSError*) {
                                                         content = c;
                                                         dispatch_semaphore_signal(contentDone);
                                                     }];
        if (dispatch_semaphore_wait(contentDone, dispatch_time(DISPATCH_TIME_NOW, kTimeoutNs)) != 0 || !content)
            return false;

        SCDisplay* display = nil;
        for (SCDisplay* disp in content.displays) {
            if (disp.displayID == m_displayId) {
                display = disp;
                break;
            }
        }
        if (!display)
            return false;

        const QSet<quint32> excludedIds = macExcludedCaptureWindowIds();
        NSMutableArray<SCWindow*>* excluded = [NSMutableArray array];
        if (!excludedIds.isEmpty()) {
            for (SCWindow* w in content.windows) {
                if (excludedIds.contains(quint32(w.windowID)))
                    [excluded addObject:w];
            }
        }

        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:excluded];
        SCStreamConfiguration* config = [[SCStreamConfiguration alloc] init];
        config.sourceRect = CGRectMake(m_localRect.x(), m_localRect.y(), m_localRect.width(), m_localRect.height());
        config.width = size_t(std::max(2, qRound(m_localRect.width() * m_dpr)));
        config.height = size_t(std::max(2, qRound(m_localRect.height() * m_dpr)));
        config.minimumFrameInterval = CMTimeMake(1, m_fps);
        config.queueDepth = 4;
        config.pixelFormat = kCVPixelFormatType_32BGRA;
        config.showsCursor = m_showCursor ? YES : NO;
        config.scalesToFit = NO;
        config.captureResolution = SCCaptureResolutionBest;
        config.colorSpaceName = kCGColorSpaceSRGB;

        m_state = std::make_shared<RegionStreamState>();
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            m_state->callback = std::move(onFrame);
            m_state->active.store(true, std::memory_order_release);
        }

        m_output = [[SnapPinRegionStreamOutput alloc] initWithState:m_state];

        m_queue = dispatch_queue_create("com.snappin.scrollstream", DISPATCH_QUEUE_SERIAL);
        m_stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:nil];

        NSError* addErr = nil;
        if (![m_stream addStreamOutput:m_output type:SCStreamOutputTypeScreen sampleHandlerQueue:m_queue error:&addErr]
            || addErr) {
            stop();
            return false;
        }

        __block BOOL startedOk = NO;
        dispatch_semaphore_t startDone = dispatch_semaphore_create(0);
        [m_stream startCaptureWithCompletionHandler:^(NSError* err) {
            startedOk = (err == nil);
            dispatch_semaphore_signal(startDone);
        }];
        if (dispatch_semaphore_wait(startDone, dispatch_time(DISPATCH_TIME_NOW, kTimeoutNs)) != 0 || !startedOk) {
            stop();
            return false;
        }
        return true;
    }

    void stop() override
    {
        if (m_state) {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            m_state->active.store(false, std::memory_order_release);
            m_state->callback = nullptr;
        }
        if (m_stream) {
            if (m_output)
                [m_stream removeStreamOutput:m_output type:SCStreamOutputTypeScreen error:nil];
            dispatch_semaphore_t stopDone = dispatch_semaphore_create(0);
            [m_stream stopCaptureWithCompletionHandler:^(NSError*) {
                dispatch_semaphore_signal(stopDone);
            }];
            dispatch_semaphore_wait(stopDone, dispatch_time(DISPATCH_TIME_NOW, int64_t(NSEC_PER_SEC)));
            m_stream = nil;
        }
        m_output = nil;
        m_queue = nil;
        m_state.reset();
    }

private:
    CGDirectDisplayID m_displayId;
    QRect m_localRect;
    qreal m_dpr;
    int m_fps;
    bool m_showCursor = false;
    std::shared_ptr<RegionStreamState> m_state;
    SCStream* m_stream = nil;
    SnapPinRegionStreamOutput* m_output = nil;
    dispatch_queue_t m_queue = nil;
};

} // namespace

std::unique_ptr<IRegionStream> MacScreenCapturer::createRegionStream(QScreen* screen, const QRect& localRect, int fps,
                                                                     bool showCursor)
{
    if (!screen || localRect.isEmpty() || !CGPreflightScreenCaptureAccess())
        return nullptr;
    return std::make_unique<MacRegionStream>(displayIdFor(screen), localRect, screen->devicePixelRatio(), fps,
                                             showCursor);
}

void MacScreenCapturer::paintCursor(QPixmap& shot, QScreen* screen)
{
    if (shot.isNull() || !screen)
        return;
    const QRect geom = screen->geometry();
    const QPoint cursorGlobal = QCursor::pos();
    if (!geom.adjusted(-64, -64, 64, 64).contains(cursorGlobal))
        return;

    @autoreleasepool {
        NSCursor* cursor = [NSCursor currentSystemCursor];
        if (!cursor)
            cursor = [NSCursor arrowCursor];
        NSImage* nsImg = cursor.image;
        if (!nsImg)
            return;

        const NSSize ptSize = nsImg.size;
        if (ptSize.width <= 0 || ptSize.height <= 0)
            return;
        const NSPoint hot = cursor.hotSpot;
        const qreal dpr = shot.devicePixelRatio();

        const int pxW = std::max(1, qRound(ptSize.width * dpr));
        const int pxH = std::max(1, qRound(ptSize.height * dpr));
        QImage cursorImg(pxW, pxH, QImage::Format_ARGB32_Premultiplied);
        cursorImg.fill(Qt::transparent);

        NSRect proposed = NSMakeRect(0, 0, ptSize.width, ptSize.height);
        CGImageRef cg = [nsImg CGImageForProposedRect:&proposed context:nil hints:nil];
        if (!cg)
            return;
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(cursorImg.bits(), size_t(pxW), size_t(pxH), 8,
                                                 size_t(cursorImg.bytesPerLine()), cs,
                                                 kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        CGColorSpaceRelease(cs);
        if (!ctx)
            return;
        CGContextDrawImage(ctx, CGRectMake(0, 0, pxW, pxH), cg);
        CGContextRelease(ctx);

        cursorImg.setDevicePixelRatio(dpr);
        const QPointF drawPos(cursorGlobal.x() - geom.left() - hot.x, cursorGlobal.y() - geom.top() - hot.y);
        QPainter p(&shot);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(drawPos, cursorImg);
    }
}
