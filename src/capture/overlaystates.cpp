#include "overlaystates.h"

#include "overlaywindow.h"

#include <QMouseEvent>
#include <QPainter>

namespace {

constexpr int kDragThreshold = 3;
constexpr int kHandleSize = 7;
constexpr qint64 kQuickDragWindowMs = 650;
const QColor kAccent(0, 174, 255);

QList<QPoint> handlePoints(const QRect& r)
{
    const int cx = r.left() + r.width() / 2;
    const int cy = r.top() + r.height() / 2;
    return {r.topLeft(), {cx, r.top()}, r.topRight(), {r.right(), cy},
            r.bottomRight(), {cx, r.bottom()}, r.bottomLeft(), {r.left(), cy}};
}

} // namespace

void paintSelectionFrame(QPainter& p, const QRect& r, bool handles)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(kAccent, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(0, 0, -1, -1));
    if (handles) {
        p.setBrush(kAccent);
        p.setPen(QPen(Qt::white, 1));
        for (const QPoint& pt : handlePoints(r.adjusted(0, 0, -1, -1)))
            p.drawRect(QRect(0, 0, kHandleSize, kHandleSize).translated(pt - QPoint(kHandleSize / 2, kHandleSize / 2)));
    }
    p.restore();
}

// ---------------- IdleState ----------------

IdleState::IdleState(OverlayWindow* w)
    : OverlayState(w)
{
    w->setCursor(Qt::CrossCursor);
    w->setToolbarVisible(false);
}

void IdleState::mousePress(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) {
        w->cancel();
        return;
    }
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        m_pressPos = e->position().toPoint();
    }
}

void IdleState::mouseMove(QMouseEvent* e)
{
    const QPoint pos = e->position().toPoint();
    if (m_pressed && (pos - m_pressPos).manhattanLength() > kDragThreshold) {
        auto next = std::make_unique<SelectingState>(w, m_pressPos);
        next->mouseMove(e);
        w->setState(std::move(next));
        return;
    }
    w->proposeHover(w->windowAt(pos), pos);
}

void IdleState::mouseRelease(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || !m_pressed)
        return;
    m_pressed = false;
    // 单击：直接选中当前显示的框（和看到的一致，即使新识别到的框还在等稳定）
    if (const QRect hover = w->hover(); !hover.isEmpty()) {
        w->setSelection(hover);
        w->setState(std::make_unique<AdjustingState>(w, true));
    }
}

void IdleState::paint(QPainter& p) const
{
    const QRect hover = w->hover();
    if (hover.isEmpty())
        return;
    p.save();
    p.setPen(QPen(kAccent, 2));
    p.drawRect(hover.adjusted(1, 1, -1, -1));
    p.restore();
}

// ---------------- SelectingState ----------------

SelectingState::SelectingState(OverlayWindow* w, const QPoint& anchor)
    : OverlayState(w)
    , m_anchor(anchor)
{
    w->setCursor(Qt::CrossCursor);
    w->setToolbarVisible(false);
    w->setHover({});
}

void SelectingState::mousePress(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) {
        w->clearSelection();
        w->setState(std::make_unique<IdleState>(w));
    }
}

void SelectingState::mouseMove(QMouseEvent* e)
{
    const QPoint pos = e->position().toPoint();
    // 起点和光标两侧的边都吸附到附近的窗口 / 控件边缘（包含光标所在像素）
    const bool right = pos.x() >= m_anchor.x();
    const bool down = pos.y() >= m_anchor.y();
    const int ax = w->snap(m_anchor.x(), Qt::Horizontal, !right, m_anchor);
    const int ay = w->snap(m_anchor.y(), Qt::Vertical, !down, m_anchor);
    const int px = w->snap(pos.x(), Qt::Horizontal, right, pos);
    const int py = w->snap(pos.y(), Qt::Vertical, down, pos);
    QRect r = QRect(QPoint(ax, ay), QPoint(px, py)).normalized();
    w->setSelection(r & w->bounds()); // 可以拖到其他屏幕上
}

void SelectingState::mouseRelease(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const QRect r = w->selection();
    if (r.width() < 3 || r.height() < 3) {
        w->clearSelection();
        w->setState(std::make_unique<IdleState>(w));
        return;
    }
    w->setState(std::make_unique<AdjustingState>(w));
}

void SelectingState::paint(QPainter& p) const
{
    paintSelectionFrame(p, w->selection(), false);
}

// ---------------- AdjustingState ----------------

AdjustingState::AdjustingState(OverlayWindow* w, bool fromQuickClick)
    : OverlayState(w)
    , m_fromQuickClick(fromQuickClick)
{
    if (m_fromQuickClick)
        m_quickClickTimer.start();
    w->setCursor(Qt::ArrowCursor);
    w->setToolbarVisible(true);
}

bool AdjustingState::withinQuickDragWindow() const
{
    return m_fromQuickClick && m_quickClickTimer.isValid() && m_quickClickTimer.elapsed() <= kQuickDragWindowMs;
}

int AdjustingState::hitTest(const QPoint& pos) const
{
    const QRect sel = w->selection();
    const auto pts = handlePoints(sel.adjusted(0, 0, -1, -1));
    for (int i = 0; i < pts.size(); ++i) {
        if ((pos - pts[i]).manhattanLength() <= kHandleSize + 2)
            return i + 1;
    }
    return sel.contains(pos) ? 9 : 0;
}

void AdjustingState::updateCursor(int hit)
{
    static const Qt::CursorShape shapes[] = {
        Qt::ArrowCursor, Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
        Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor, Qt::SizeAllCursor};
    w->setCursor(shapes[hit]);
}

void AdjustingState::mousePress(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) { // 右键：放弃选区，回到窗口识别
        w->clearSelection();
        w->setState(std::make_unique<IdleState>(w));
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    const QPoint pos = e->position().toPoint();
    m_pressPos = pos;
    m_origin = w->selection();
    m_drag = hitTest(pos);

    // 刚单击选中整块窗口后的短时间窗口内，若再次在非手柄处按下并拖动（触控板轻点后拖移/按压回弹），
    // 先挂起而不立即进入“平移整块选区”，待移动超过阈值时转为自由框选
    if (withinQuickDragWindow() && (m_drag == 0 || m_drag == 9)) {
        m_drag = 0;
        m_quickDragArmed = true;
        m_pendingDblClickCopy = false;
        return;
    }
    m_fromQuickClick = false;
    m_quickDragArmed = false;
    m_pendingDblClickCopy = false;

    // 手柄优先；其次是选区内已画的标注：选中并拖动
    AnnotationDoc* doc = w->toolContext().doc;
    Shape* shape = (m_drag == 9) ? doc->shapeAt(e->position()) : nullptr;
    doc->setSelected(shape);
    if (shape) {
        m_drag = kDragShape;
        m_shapeMoved = QPointF();
        return;
    }
    if (m_drag)
        w->setToolbarVisible(false);
}

void AdjustingState::mouseMove(QMouseEvent* e)
{
    const QPoint pos = e->position().toPoint();
    if (m_quickDragArmed) {
        if ((pos - m_pressPos).manhattanLength() > kDragThreshold) {
            OverlayWindow* host = w;
            const QPoint anchor = m_pressPos;
            m_quickDragArmed = false;
            m_pendingDblClickCopy = false;
            m_fromQuickClick = false;
            host->clearSelection();
            auto next = std::make_unique<SelectingState>(host, anchor);
            next->mouseMove(e);
            host->setState(std::move(next));
        }
        return;
    }
    if (!m_drag) {
        const int hit = hitTest(pos);
        const bool overShape = hit == 9 && w->toolContext().doc->shapeAt(e->position());
        w->setCursor(overShape ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (!overShape)
            updateCursor(hit);
        return;
    }

    if (m_drag == kDragShape) {
        AnnotationDoc* doc = w->toolContext().doc;
        if (Shape* s = doc->selected()) {
            const QPointF total = QPointF(pos - m_pressPos);
            s->translate(total - m_shapeMoved);
            m_shapeMoved = total;
            w->update();
        }
        return;
    }

    const QPoint d = pos - m_pressPos;
    QRect r = m_origin;
    if (m_drag == 9) {
        r.translate(d);
        const QRect bounds = w->bounds();
        r.moveLeft(qBound(bounds.left(), r.left(), bounds.right() - r.width() + 1));
        r.moveTop(qBound(bounds.top(), r.top(), bounds.bottom() - r.height() + 1));
    } else {
        int l = r.left(), t = r.top(), rt = r.right(), b = r.bottom();
        switch (m_drag) {
        case 1: l += d.x(); t += d.y(); break;
        case 2: t += d.y(); break;
        case 3: rt += d.x(); t += d.y(); break;
        case 4: rt += d.x(); break;
        case 5: rt += d.x(); b += d.y(); break;
        case 6: b += d.y(); break;
        case 7: l += d.x(); b += d.y(); break;
        case 8: l += d.x(); break;
        }
        // 拖动的边吸附到附近的窗口 / 控件边缘
        if (m_drag == 1 || m_drag == 7 || m_drag == 8)
            l = w->snap(l, Qt::Horizontal, false, pos);
        if (m_drag == 3 || m_drag == 4 || m_drag == 5)
            rt = w->snap(rt, Qt::Horizontal, true, pos);
        if (m_drag == 1 || m_drag == 2 || m_drag == 3)
            t = w->snap(t, Qt::Vertical, false, pos);
        if (m_drag == 5 || m_drag == 6 || m_drag == 7)
            b = w->snap(b, Qt::Vertical, true, pos);
        r = QRect(QPoint(l, t), QPoint(rt, b)).normalized() & w->bounds();
    }
    if (r.width() >= 1 && r.height() >= 1)
        w->setSelection(r);
}

void AdjustingState::mouseRelease(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    if (m_quickDragArmed) {
        const bool copy = m_pendingDblClickCopy && w->selection().contains(e->position().toPoint());
        m_quickDragArmed = false;
        m_pendingDblClickCopy = false;
        m_fromQuickClick = false;
        if (copy) {
            w->finish(FinishAction::Copy);
            return;
        }
        updateCursor(hitTest(e->position().toPoint()));
        return;
    }
    if (m_drag == kDragShape) {
        AnnotationDoc* doc = w->toolContext().doc;
        if (Shape* s = doc->selected())
            doc->commitMove(s, m_shapeMoved);
    }
    m_drag = 0;
    w->setToolbarVisible(true);
    updateCursor(hitTest(e->position().toPoint()));
}

void AdjustingState::mouseDoubleClick(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const QPoint pos = e->position().toPoint();
    if (withinQuickDragWindow()) {
        // 触控板“轻点两下拖移”在双击间隔内会触发 mouseDoubleClickEvent；
        // 先挂起：若随后拖动则转为自由框选，若直接松手再按正常双击复制整块窗口
        m_pressPos = pos;
        m_drag = 0;
        m_quickDragArmed = true;
        m_pendingDblClickCopy = w->selection().contains(pos);
        return;
    }
    if (w->selection().contains(pos))
        w->finish(FinishAction::Copy);
}

void AdjustingState::paint(QPainter& p) const
{
    paintSelectionFrame(p, w->selection(), true);
    if (const Shape* s = w->toolContext().doc->selected()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(kAccent, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(s->boundingRect().adjusted(-4, -4, 4, 4));
        p.restore();
    }
}

// ---------------- AnnotatingState ----------------

AnnotatingState::AnnotatingState(OverlayWindow* w)
    : OverlayState(w)
{
    w->setCursor(w->toolType() == ToolType::Text ? Qt::IBeamCursor : Qt::CrossCursor);
    w->setToolbarVisible(true);
}

void AnnotatingState::mousePress(QMouseEvent* e)
{
    if (e->button() == Qt::RightButton) { // 右键：退出当前工具
        w->selectTool(ToolType::None);
        return;
    }
    if (e->button() != Qt::LeftButton || !w->tool())
        return;
    m_drawing = true;
    w->toolContext().modifiers = e->modifiers();
    w->tool()->press(e->position(), w->toolContext());
    w->update();
}

void AnnotatingState::mouseMove(QMouseEvent* e)
{
    if (!m_drawing)
        return;
    w->toolContext().modifiers = e->modifiers();
    w->tool()->move(e->position(), w->toolContext());
    w->update();
}

void AnnotatingState::mouseRelease(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || !m_drawing)
        return;
    m_drawing = false;
    w->toolContext().modifiers = e->modifiers();
    w->tool()->release(e->position(), w->toolContext());
    w->update();
}

void AnnotatingState::paint(QPainter& p) const
{
    paintSelectionFrame(p, w->selection(), false);
}
