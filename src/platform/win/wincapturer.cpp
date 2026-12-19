#include "winplatform.h"

#include <QImage>
#include <QPainter>
#include <QScreen>
#include <QtGui/qscreen_platform.h>

#include <cstring>
#include <windows.h>

HMONITOR monitorHandle(QScreen* screen)
{
    if (!screen)
        return nullptr;
    auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
    return native ? native->handle() : nullptr;
}

QRect physicalScreenRect(QScreen* screen)
{
    if (HMONITOR mon = monitorHandle(screen)) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            const RECT& r = mi.rcMonitor;
            return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
        }
    }
    const qreal dpr = screen->devicePixelRatio();
    const QRect g = screen->geometry();
    return QRect(g.topLeft() * dpr, g.size() * dpr);
}

void WinScreenCapturer::paintCursor(QPixmap& shot, QScreen* screen)
{
    if (!screen || shot.isNull())
        return;
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor)
        return;
    ICONINFO ii{};
    if (!GetIconInfo(ci.hCursor, &ii))
        return;
    const QRect phys = physicalScreenRect(screen);
    const int x = ci.ptScreenPos.x - int(ii.xHotspot) - phys.left();
    const int y = ci.ptScreenPos.y - int(ii.yHotspot) - phys.top();

    int cw = GetSystemMetrics(SM_CXCURSOR);
    int ch = GetSystemMetrics(SM_CYCURSOR);
    BITMAP bm{};
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm)) {
        cw = qMax(cw, qAbs(int(bm.bmWidth)));
        ch = qMax(ch, qAbs(int(bm.bmHeight)));
    } else if (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof(bm), &bm)) {
        cw = qMax(cw, qAbs(int(bm.bmWidth)));
        ch = qMax(ch, qAbs(int(bm.bmHeight)) / 2);
    }
    if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);

    // 只对指针覆盖的小块区域做 DIB 绘制，避免高分屏下整屏格式转换与拷贝
    const QRect patch = QRect(x, y, qMax(cw, 32), qMax(ch, 32)).intersected(QRect(0, 0, shot.width(), shot.height()));
    if (patch.isEmpty())
        return;

    // 用 GDI 的 DrawIconEx 画，彩色指针、反色的 I 形光标都和系统显示一致
    QImage img = shot.copy(patch).toImage().convertToFormat(QImage::Format_RGB32);
    const int pw = img.width(), ph = img.height();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = pw;
    bi.bmiHeader.biHeight = -ph;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;
    void* bits = nullptr;
    HBITMAP bmp = memDc ? CreateDIBSection(screenDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(memDc, bmp);
        std::memcpy(bits, img.constBits(), size_t(img.sizeInBytes()));
        if (DrawIconEx(memDc, x - patch.x(), y - patch.y(), ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL | DI_DEFAULTSIZE)) {
            GdiFlush();
            std::memcpy(img.bits(), bits, size_t(img.sizeInBytes()));
            img.setDevicePixelRatio(1.0);
            const qreal dpr = shot.devicePixelRatio();
            shot.setDevicePixelRatio(1.0);
            QPainter painter(&shot);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(patch.topLeft(), img);
            painter.end();
            shot.setDevicePixelRatio(dpr);
        }
        SelectObject(memDc, old);
    }
    if (bmp)
        DeleteObject(bmp);
    if (memDc)
        DeleteDC(memDc);
    if (screenDc)
        ReleaseDC(nullptr, screenDc);
}

QPixmap GdiScreenCapturer::grab(QScreen* screen)
{
    if (!screen)
        return {};
    const QRect r = physicalScreenRect(screen);
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0)
        return screen->grabWindow(0);

    HDC screenDc = GetDC(nullptr);
    HDC memDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // 自上而下
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP bmp = memDc ? CreateDIBSection(screenDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;

    QImage image;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(memDc, bmp);
        // CAPTUREBLT：把分层（半透明）窗口也截进来
        if (BitBlt(memDc, 0, 0, w, h, screenDc, r.left(), r.top(), SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            // RGB32 忽略 alpha 通道（BitBlt 不保证 alpha 有效）
            image = QImage(static_cast<const uchar*>(bits), w, h, w * 4, QImage::Format_RGB32).copy();
        }
        SelectObject(memDc, old);
    }
    if (bmp)
        DeleteObject(bmp);
    if (memDc)
        DeleteDC(memDc);
    if (screenDc)
        ReleaseDC(nullptr, screenDc);

    if (image.isNull()) // GDI 失败时退回 Qt 实现
        return screen->grabWindow(0);

    QPixmap pixmap = QPixmap::fromImage(std::move(image));
    pixmap.setDevicePixelRatio(screen->devicePixelRatio());
    return pixmap;
}
