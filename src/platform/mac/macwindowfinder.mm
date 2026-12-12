#include "macplatform.h"

#include <QScreen>
#include <unistd.h>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

namespace {

QRect toQRect(CGRect r)
{
    return QRectF(r.origin.x, r.origin.y, r.size.width, r.size.height).toAlignedRect();
}

QRect toScreenLocal(const QRect& globalRect, const QRect& screenRect)
{
    return (globalRect & screenRect).translated(-screenRect.topLeft());
}

// 菜单栏、状态栏图标、Dock 也识别；更高层的（通知、屏保、各种全屏覆盖层）不识别
bool acceptedLayer(int layer)
{
    return layer >= 0 && layer <= int(kCGStatusWindowLevel);
}

QList<QRect> enumerateWindows()
{
    QList<QRect> result;
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                                 kCGNullWindowID);
    if (!list)
        return result;
    const int self = int(getpid());
    auto* windows = (__bridge NSArray<NSDictionary*>*)list;
    for (NSDictionary* info in windows) { // 按 Z 序从上到下
        const int pid = [info[(__bridge NSString*)kCGWindowOwnerPID] intValue];
        if (pid == self)
            continue;
        if (!acceptedLayer([info[(__bridge NSString*)kCGWindowLayer] intValue]))
            continue;
        NSNumber* alpha = info[(__bridge NSString*)kCGWindowAlpha];
        if (alpha && alpha.doubleValue <= 0.01)
            continue;
        CGRect bounds{};
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)info[(__bridge NSString*)kCGWindowBounds], &bounds))
            continue;
        const QRect r = toQRect(bounds);
        if (r.width() < 4 || r.height() < 4)
            continue;
        result.append(r);
    }
    CFRelease(list);
    return result;
}

} // namespace

QList<DetectedWindow> MacWindowFinder::windowsOnScreen(QScreen* screen)
{
    const QList<QRect> topLevels = enumerateWindows();
    const QRect screenRect = screen->geometry();
    QList<DetectedWindow> result;
    for (int i = 0; i < topLevels.size(); ++i) {
        const QRect local = toScreenLocal(topLevels[i], screenRect);
        if (!local.isEmpty())
            result.append({local, i, false});
    }
    return result;
}
