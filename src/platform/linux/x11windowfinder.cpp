#include "linuxplatform.h"

#include <QScreen>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace {

xcb_intern_atom_cookie_t requestAtom(xcb_connection_t* conn, const char* name)
{
    return xcb_intern_atom(conn, 0, uint16_t(std::strlen(name)), name);
}

xcb_atom_t finishAtom(xcb_connection_t* conn, xcb_intern_atom_cookie_t cookie)
{
    xcb_intern_atom_reply_t* r = xcb_intern_atom_reply(conn, cookie, nullptr);
    const xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

// 读取 32 位的数组属性（CARDINAL / WINDOW / ATOM），拆分为发送与接收以便流水线合并往返
xcb_get_property_cookie_t requestProperty32(xcb_connection_t* conn, xcb_window_t w, xcb_atom_t prop,
                                            xcb_atom_t type, uint32_t maxItems = 4096)
{
    return xcb_get_property(conn, 0, w, prop, type, 0, maxItems);
}

QList<uint32_t> finishProperty32(xcb_connection_t* conn, xcb_get_property_cookie_t cookie)
{
    QList<uint32_t> out;
    xcb_get_property_reply_t* r = xcb_get_property_reply(conn, cookie, nullptr);
    if (r && r->format == 32) {
        const auto* data = static_cast<const uint32_t*>(xcb_get_property_value(r));
        const int n = xcb_get_property_value_length(r) / 4;
        out.reserve(n);
        for (int i = 0; i < n; ++i)
            out.append(data[i]);
    }
    free(r);
    return out;
}

struct Atoms {
    xcb_atom_t stacking = XCB_ATOM_NONE;
    xcb_atom_t currentDesktop = XCB_ATOM_NONE;
    xcb_atom_t wmDesktop = XCB_ATOM_NONE;
    xcb_atom_t pid = XCB_ATOM_NONE;
    xcb_atom_t frameExtents = XCB_ATOM_NONE;
    xcb_atom_t gtkFrameExtents = XCB_ATOM_NONE;
    xcb_atom_t windowType = XCB_ATOM_NONE;
    xcb_atom_t typeDesktop = XCB_ATOM_NONE;
    xcb_atom_t state = XCB_ATOM_NONE;
    xcb_atom_t stateHidden = XCB_ATOM_NONE;
};

const Atoms& getAtoms(xcb_connection_t* conn)
{
    static xcb_connection_t* s_conn = nullptr;
    static Atoms s_atoms;
    if (s_conn != conn) {
        const auto cStacking = requestAtom(conn, "_NET_CLIENT_LIST_STACKING");
        const auto cCurrentDesktop = requestAtom(conn, "_NET_CURRENT_DESKTOP");
        const auto cWmDesktop = requestAtom(conn, "_NET_WM_DESKTOP");
        const auto cPid = requestAtom(conn, "_NET_WM_PID");
        const auto cFrameExtents = requestAtom(conn, "_NET_FRAME_EXTENTS");
        const auto cGtkFrameExtents = requestAtom(conn, "_GTK_FRAME_EXTENTS");
        const auto cWindowType = requestAtom(conn, "_NET_WM_WINDOW_TYPE");
        const auto cTypeDesktop = requestAtom(conn, "_NET_WM_WINDOW_TYPE_DESKTOP");
        const auto cState = requestAtom(conn, "_NET_WM_STATE");
        const auto cStateHidden = requestAtom(conn, "_NET_WM_STATE_HIDDEN");

        s_atoms.stacking = finishAtom(conn, cStacking);
        s_atoms.currentDesktop = finishAtom(conn, cCurrentDesktop);
        s_atoms.wmDesktop = finishAtom(conn, cWmDesktop);
        s_atoms.pid = finishAtom(conn, cPid);
        s_atoms.frameExtents = finishAtom(conn, cFrameExtents);
        s_atoms.gtkFrameExtents = finishAtom(conn, cGtkFrameExtents);
        s_atoms.windowType = finishAtom(conn, cWindowType);
        s_atoms.typeDesktop = finishAtom(conn, cTypeDesktop);
        s_atoms.state = finishAtom(conn, cState);
        s_atoms.stateHidden = finishAtom(conn, cStateHidden);
        s_conn = conn;
    }
    return s_atoms;
}

// 窗口在根窗口坐标系中的外框（含窗口管理器的标题栏，不含 GTK 客户端阴影），物理像素
QRect frameRect(xcb_connection_t* conn, xcb_window_t root, xcb_window_t w, const Atoms& a)
{
    const auto cGeom = xcb_get_geometry(conn, w);
    const auto cTrans = xcb_translate_coordinates(conn, w, root, 0, 0);
    const auto cFrame = requestProperty32(conn, w, a.frameExtents, XCB_ATOM_CARDINAL, 4);
    const auto cShadow = requestProperty32(conn, w, a.gtkFrameExtents, XCB_ATOM_CARDINAL, 4);

    xcb_get_geometry_reply_t* g = xcb_get_geometry_reply(conn, cGeom, nullptr);
    xcb_translate_coordinates_reply_t* t = xcb_translate_coordinates_reply(conn, cTrans, nullptr);
    QRect r;
    if (g && t)
        r = QRect(t->dst_x, t->dst_y, g->width, g->height);
    free(g);
    free(t);
    const QList<uint32_t> frame = finishProperty32(conn, cFrame);
    const QList<uint32_t> shadow = finishProperty32(conn, cShadow);

    if (r.isEmpty())
        return r;
    if (frame.size() == 4) // left, right, top, bottom
        r.adjust(-int(frame[0]), -int(frame[2]), int(frame[1]), int(frame[3]));
    if (shadow.size() == 4)
        r.adjust(int(shadow[0]), int(shadow[2]), -int(shadow[1]), -int(shadow[3]));
    return r;
}

bool skipWindow(xcb_connection_t* conn, xcb_window_t w, const Atoms& a,
                bool hasCurrentDesktop, uint32_t currentDesktop, uint32_t selfPid)
{
    const auto cAttrs = xcb_get_window_attributes(conn, w);
    const auto cPid = requestProperty32(conn, w, a.pid, XCB_ATOM_CARDINAL, 1);
    const auto cType = requestProperty32(conn, w, a.windowType, XCB_ATOM_ATOM);
    const auto cState = requestProperty32(conn, w, a.state, XCB_ATOM_ATOM);
    const auto cDesktop = hasCurrentDesktop
        ? requestProperty32(conn, w, a.wmDesktop, XCB_ATOM_CARDINAL, 1)
        : xcb_get_property_cookie_t{0};

    xcb_get_window_attributes_reply_t* attrs = xcb_get_window_attributes_reply(conn, cAttrs, nullptr);
    const bool viewable = attrs && attrs->map_state == XCB_MAP_STATE_VIEWABLE;
    free(attrs);
    const QList<uint32_t> pid = finishProperty32(conn, cPid);
    const QList<uint32_t> winType = finishProperty32(conn, cType);
    const QList<uint32_t> state = finishProperty32(conn, cState);
    const QList<uint32_t> desktop = hasCurrentDesktop ? finishProperty32(conn, cDesktop) : QList<uint32_t>{};

    if (!viewable) // 最小化或在其他工作区
        return true;
    if (hasCurrentDesktop && !desktop.isEmpty() && desktop[0] != 0xFFFFFFFFu && desktop[0] != currentDesktop)
        return true;
    if (!pid.isEmpty() && pid[0] == selfPid)
        return true;
    if (winType.contains(a.typeDesktop))
        return true;
    return state.contains(a.stateHidden);
}

} // namespace

X11WindowFinder::X11WindowFinder(xcb_connection_t* conn)
    : m_conn(conn)
{
}

QList<DetectedWindow> X11WindowFinder::windowsOnScreen(QScreen* screen)
{
    if (!m_conn || !screen)
        return {};
    const xcb_screen_t* xcbScr = xcb_setup_roots_iterator(xcb_get_setup(m_conn)).data;
    if (!xcbScr)
        return {};
    const Atoms& a = getAtoms(m_conn);
    const xcb_window_t root = xcbScr->root;
    const auto cStacking = requestProperty32(m_conn, root, a.stacking, XCB_ATOM_WINDOW);
    const auto cCurDesktop = requestProperty32(m_conn, root, a.currentDesktop, XCB_ATOM_CARDINAL, 1);
    const QList<uint32_t> stacking = finishProperty32(m_conn, cStacking); // 从下到上
    const QList<uint32_t> curDesktopProp = finishProperty32(m_conn, cCurDesktop);
    const bool hasCurrentDesktop = !curDesktopProp.isEmpty();
    const uint32_t currentDesktop = hasCurrentDesktop ? curDesktopProp[0] : 0;
    const uint32_t selfPid = uint32_t(getpid());

    const QRect phys = nativeScreenRect(screen);
    const qreal dpr = screen->devicePixelRatio();
    QList<DetectedWindow> result;
    int group = 0;
    for (auto it = stacking.crbegin(); it != stacking.crend(); ++it) {
        if (skipWindow(m_conn, *it, a, hasCurrentDesktop, currentDesktop, selfPid))
            continue;
        const QRect r = frameRect(m_conn, root, *it, a);
        if (r.width() < 4 || r.height() < 4)
            continue;
        const QRect clipped = r & phys;
        if (!clipped.isEmpty()) {
            const QRect local = QRectF((clipped.x() - phys.x()) / dpr, (clipped.y() - phys.y()) / dpr,
                                       clipped.width() / dpr, clipped.height() / dpr).toRect();
            result.append({local, group, false});
        }
        ++group; // 按全局 Z 序编号，与屏幕无关
    }
    return result;
}
