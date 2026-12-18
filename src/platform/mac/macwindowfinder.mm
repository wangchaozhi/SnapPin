#include "macplatform.h"

#include <QScreen>
#include <cstdio>
#include <unistd.h>
#include <vector>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

namespace {

QRect toQRect(CGRect r)
{
    return QRectF(r.origin.x, r.origin.y, r.size.width, r.size.height).toAlignedRect();
}

QRect cgScreenBoundsFor(QScreen* screen)
{
    const QRect qtGeom = screen->geometry();
    const QPoint c = qtGeom.center();
    CGDirectDisplayID id = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(CGPointMake(c.x(), c.y()), 1, &id, &count) == kCGErrorSuccess && count > 0)
        return toQRect(CGDisplayBounds(id));
    return qtGeom;
}

std::vector<QRect> allDisplayBounds()
{
    std::vector<QRect> out;
    CGDirectDisplayID displays[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, displays, &count) == kCGErrorSuccess) {
        out.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
            out.push_back(toQRect(CGDisplayBounds(displays[i])));
    }
    return out;
}

// 判断窗口是否几乎铺满某块屏幕（用于过滤多屏下的透明覆盖层、壁纸层、系统占位窗）
bool coversAnyDisplay(const QRect& r, const std::vector<QRect>& displays)
{
    for (const QRect& d : displays) {
        const QRect inter = r & d;
        if (!inter.isEmpty() && inter.width() >= d.width() * 85 / 100 && inter.height() >= d.height() * 85 / 100)
            return true;
    }
    return false;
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

bool isSystemBackgroundOrOverlay(const QString& owner, const QString& name, int layer, const QRect& r,
                                 const std::vector<QRect>& displays)
{
    const bool fullScreen = coversAnyDisplay(r, displays);
    // 高于普通窗口层的窗口（Dock / 菜单栏 / 状态栏）绝不会铺满整块屏幕；铺满的一定是透明占位或系统覆盖层
    if (layer > 0 && fullScreen)
        return true;

    // 系统桌面/壁纸/窗口管理进程（macOS 14+ 多屏下常在副屏产生铺满整屏的窗口，挡住其下的普通程序）
    if (owner.startsWith(QLatin1String("Wallpaper")) || owner == QLatin1String("WindowManager")
        || owner == QLatin1String("Desktop"))
        return true;

    // Window Server 只保留菜单栏等细条，排除全屏背景/覆盖层
    if (owner == QLatin1String("Window Server") && (fullScreen || r.height() > 80))
        return true;

    // Dock 在多屏下常有全屏透明辅助窗口；只保留真正的 Dock 条
    if (owner == QLatin1String("Dock") && fullScreen)
        return true;

    // Finder 的桌面图标背景层（无标题且铺满整屏）
    if (owner == QLatin1String("Finder") && name.isEmpty() && fullScreen)
        return true;

    return false;
}

QList<QRect> enumerateWindows()
{
    QList<QRect> result;
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                                 kCGNullWindowID);
    if (!list)
        return result;
    const int self = int(getpid());
    const std::vector<QRect> displays = allDisplayBounds();
    const bool debug = qEnvironmentVariableIsSet("SNAPPIN_WINDOW_DEBUG");

    auto* windows = (__bridge NSArray<NSDictionary*>*)list;
    for (NSDictionary* info in windows) { // 按 Z 序从上到下
        const int pid = [info[(__bridge NSString*)kCGWindowOwnerPID] intValue];
        if (pid == self)
            continue;
        NSNumber* onScreen = info[(__bridge NSString*)kCGWindowIsOnscreen];
        if (onScreen && !onScreen.boolValue)
            continue;
        const int layer = [info[(__bridge NSString*)kCGWindowLayer] intValue];
        if (!acceptedLayer(layer))
            continue;
        NSNumber* alpha = info[(__bridge NSString*)kCGWindowAlpha];
        if (alpha && alpha.doubleValue <= 0.01)
            continue;
        CGRect bounds{};
        if (!CGRectMakeWithDictionaryRepresentation(
                (__bridge CFDictionaryRef)info[(__bridge NSString*)kCGWindowBounds], &bounds))
            continue;
        const QRect r = toQRect(bounds);
        if (r.width() < 4 || r.height() < 4)
            continue;

        NSString* nsOwner = info[(__bridge NSString*)kCGWindowOwnerName];
        NSString* nsName = info[(__bridge NSString*)kCGWindowName];
        const QString owner = nsOwner ? QString::fromNSString(nsOwner) : QString();
        const QString name = nsName ? QString::fromNSString(nsName) : QString();
        if (isSystemBackgroundOrOverlay(owner, name, layer, r, displays)) {
            if (debug)
                std::fprintf(stderr, "  skip overlay/bg: layer=%d rect=(%d,%d,%dx%d) owner=%s name=%s\n", layer, r.x(),
                             r.y(), r.width(), r.height(), owner.toUtf8().constData(), name.toUtf8().constData());
            continue;
        }
        if (debug)
            std::fprintf(stderr, "  keep window:     layer=%d rect=(%d,%d,%dx%d) owner=%s name=%s\n", layer, r.x(),
                         r.y(), r.width(), r.height(), owner.toUtf8().constData(), name.toUtf8().constData());
        result.append(r);
    }
    CFRelease(list);
    return result;
}

} // namespace

QList<DetectedWindow> MacWindowFinder::windowsOnScreen(QScreen* screen)
{
    const QList<QRect> topLevels = enumerateWindows();
    // 使用原生 CoreGraphics 显示器边界，与 CGWindowBounds 保持同一坐标系，避免多屏坐标偏移
    const QRect screenRect = cgScreenBoundsFor(screen);
    QList<DetectedWindow> result;
    for (int i = 0; i < topLevels.size(); ++i) {
        const QRect local = toScreenLocal(topLevels[i], screenRect);
        if (!local.isEmpty())
            result.append({local, i, false});
    }
    return result;
}
