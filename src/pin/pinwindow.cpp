#include "pinwindow.h"

#include "app/imageutil.h"
#include "platform/platform.h"

#include <QClipboard>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QPainter>
#include <QWheelEvent>
#include <QWindow>

namespace {
constexpr int kShadow = 10;         // 阴影宽度（逻辑像素），窗口比图片四周各大这么多
constexpr qreal kThumbnail = 64.0;  // 缩略图最长边
constexpr int kHintMs = 800;        // 缩放 / 不透明度提示显示时长
constexpr qreal kClickThroughOpacity = 0.5; // 鼠标穿透时贴图最多这么不透明
}

PinWindow::PinWindow(const QImage& image)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool)
    , m_source(image)
    , m_view(image)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground); // 阴影区域透明
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setupFloatingWindow(this, FloatingLayer::Pin);
    m_hintTimer.setSingleShot(true);
    m_hintTimer.setInterval(kHintMs);
    connect(&m_hintTimer, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    setScale(1.0, QPoint());
}

void PinWindow::setImage(const QImage& image)
{
    m_original = m_translated = QImage(); // 内容换了，之前的译文不再对应
    m_showingTranslation = false;
    m_peekingOriginal = false;
    applyImage(image);
}

void PinWindow::showTranslation(const QImage& translated)
{
    if (!hasTranslation()) // 重新翻译时原图还是第一次翻译前的那张
        m_original = m_view;
    m_translated = translated;
    m_showingTranslation = true;
    m_peekingOriginal = false;
    applyImage(translated);
}

void PinWindow::setShowingTranslation(bool show)
{
    if (!hasTranslation())
        return;
    m_peekingOriginal = false;
    if (m_showingTranslation == show)
        return;
    m_showingTranslation = show;
    m_source = m_showingTranslation ? m_translated : m_original;
    updateView();
    showHint(m_showingTranslation ? tr("译文") : tr("原文"));
}

void PinWindow::toggleTranslation()
{
    if (!hasTranslation())
        return;
    setShowingTranslation(!m_showingTranslation);
}

void PinWindow::endPeekOriginal()
{
    if (!m_peekingOriginal)
        return;
    m_peekingOriginal = false;
    if (hasTranslation() && m_showingTranslation) {
        m_source = m_translated;
        updateView();
    }
}

QRectF PinWindow::translationPillRect() const
{
    if (!hasTranslation() || !m_hovered || m_thumbnail || clickThrough() || !m_status.isEmpty())
        return QRectF();
    const QRect img = imageRect();
    QFont f = font();
    f.setPixelSize(12);
    const QFontMetricsF fm(f);
    const qreal segW = qMax<qreal>(38.0, qMax(fm.horizontalAdvance(tr("原文")), fm.horizontalAdvance(tr("译文"))) + 16.0);
    const qreal pillW = segW * 2.0 + 4.0;
    const qreal pillH = 24.0;
    constexpr qreal kMargin = 8.0;
    if (img.width() < pillW + kMargin * 2 || img.height() < pillH + kMargin * 2)
        return QRectF();
    return QRectF(img.right() + 1 - kMargin - pillW, img.bottom() + 1 - kMargin - pillH, pillW, pillH);
}

void PinWindow::applyImage(const QImage& image)
{
    m_source = image;
    m_rotation = 0;
    m_flipH = m_flipV = false;
    m_view = image;
    m_scale = 1.0;
    m_thumbnail = false;
    setScale(1.0, QPoint());
}

QPoint PinWindow::imagePos() const
{
    return pos() + QPoint(kShadow, kShadow);
}

void PinWindow::moveImageTo(const QPoint& globalTopLeft)
{
    move(globalTopLeft - QPoint(kShadow, kShadow));
}

QRect PinWindow::imageRect() const
{
    return rect().adjusted(kShadow, kShadow, -kShadow, -kShadow);
}

void PinWindow::setScale(qreal scale, const QPoint& anchorGlobal)
{
    const QSizeF base = QSizeF(m_view.size()) / m_view.devicePixelRatio();
    const qreal maxSide = qMax<qreal>(1.0, qMax(base.width(), base.height()));
    const qreal minScale = m_thumbnail ? qMin(0.1, kThumbnail / maxSide) : 0.1;
    scale = qBound(minScale, scale, 8.0);
    const QSize imageSize = (base * scale).toSize().expandedTo(QSize(8, 8));
    if (!anchorGlobal.isNull()) {
        // 以光标为中心缩放：光标下的图像点保持不动
        const QPointF offset = QPointF(anchorGlobal - imagePos()) * (scale / m_scale);
        moveImageTo(anchorGlobal - offset.toPoint());
    }
    m_scale = scale;
    // 固定尺寸：sway 等平铺式合成器才会让它浮动，而不是铺满整个工作区
    setFixedSize(imageSize + QSize(2 * kShadow, 2 * kShadow));
    setToolTip(tr("缩放 %1%").arg(qRound(m_scale * 100)));
    update();
}

void PinWindow::updateView()
{
    const QPoint center = imagePos() + imageRect().center() - imageRect().topLeft();
    QTransform t;
    t.rotate(90 * m_rotation);
    QImage view = m_source.transformed(t);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    view = view.flipped((m_flipH ? Qt::Horizontal : Qt::Orientations()) | (m_flipV ? Qt::Vertical : Qt::Orientations()));
#else
    view = view.mirrored(m_flipH, m_flipV);
#endif
    view.setDevicePixelRatio(m_source.devicePixelRatio());
    m_view = view;
    setScale(m_scale, QPoint());
    // 旋转后宽高互换：保持图片中心位置不变
    moveImageTo(center - (imageRect().center() - imageRect().topLeft()));
}

void PinWindow::rotate(int quarterTurns)
{
    // 显示图 = 翻转(旋转(原图))。对已翻转的图再转 90°，等价于先多转 90° 再沿另一个方向翻转
    if (quarterTurns % 2 != 0 && m_flipH != m_flipV)
        std::swap(m_flipH, m_flipV);
    m_rotation = (m_rotation + quarterTurns + 4) % 4;
    updateView();
}

void PinWindow::flip(bool horizontal)
{
    // 翻转在旋转之后进行，方向就是屏幕上的方向
    if (horizontal)
        m_flipH = !m_flipH;
    else
        m_flipV = !m_flipV;
    updateView();
}

void PinWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRect img = imageRect();

    // 柔和的阴影：由外向内逐圈加深；获得焦点时带一点主题蓝
    const QColor shade = hasFocus() ? QColor(0, 110, 255) : QColor(0, 0, 0);
    p.setBrush(Qt::NoBrush);
    for (int i = kShadow; i > 0; --i) {
        const qreal t = 1.0 - qreal(i) / kShadow;
        QColor c = shade;
        c.setAlphaF((hasFocus() ? 0.22 : 0.16) * t * t);
        p.setPen(QPen(c, 1.0));
        p.drawRoundedRect(QRectF(img).adjusted(-i + 0.5, -i + 0.5, i - 0.5, i - 0.5), i, i);
    }

    const bool smooth = !qFuzzyCompare(m_scale, 1.0) || !qFuzzyCompare(m_view.devicePixelRatio(), devicePixelRatioF());
    p.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    p.drawImage(img, m_view);
    p.setRenderHint(QPainter::Antialiasing, false);
    if (clickThrough()) // 鼠标穿透：虚线边框提示
        p.setPen(QPen(QColor(0, 120, 255, 200), 1, Qt::DashLine));
    else
        p.setPen(hasFocus() ? QColor(0, 120, 255, 200) : QColor(0, 0, 0, 50));
    p.drawRect(img.adjusted(0, 0, -1, -1));

    // 鼠标移入已翻译贴图时在右下角浮出半透明「原文 | 译文」切换胶囊（不写入图片，移出即消失）
    const QRectF pill = translationPillRect();
    if (!pill.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(255, 255, 255, 48), 1.0));
        p.setBrush(QColor(22, 24, 28, 195));
        p.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), pill.height() / 2.0, pill.height() / 2.0);

        const QRectF inner = pill.adjusted(2.0, 2.0, -2.0, -2.0);
        const QRectF origRect(inner.left(), inner.top(), inner.width() / 2.0, inner.height());
        const QRectF transRect(inner.left() + inner.width() / 2.0, inner.top(), inner.width() / 2.0, inner.height());
        const bool showingTrans = m_showingTranslation && !m_peekingOriginal;
        const QRectF activeRect = showingTrans ? transRect : origRect;
        const QRectF inactiveRect = showingTrans ? origRect : transRect;

        if (inactiveRect.contains(m_hoverPos)) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 36));
            p.drawRoundedRect(inactiveRect, inactiveRect.height() / 2.0, inactiveRect.height() / 2.0);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 235));
        p.drawRoundedRect(activeRect, activeRect.height() / 2.0, activeRect.height() / 2.0);

        QFont pillFont = font();
        pillFont.setPixelSize(12);
        pillFont.setWeight(showingTrans ? QFont::Normal : QFont::DemiBold);
        p.setFont(pillFont);
        p.setPen(showingTrans ? QColor(255, 255, 255, 200) : QColor(20, 22, 26));
        p.drawText(origRect, Qt::AlignCenter, tr("原文"));

        pillFont.setWeight(showingTrans ? QFont::DemiBold : QFont::Normal);
        p.setFont(pillFont);
        p.setPen(showingTrans ? QColor(20, 22, 26) : QColor(255, 255, 255, 200));
        p.drawText(transRect, Qt::AlignCenter, tr("译文"));
    }

    // 缩放比例 / 不透明度的临时提示优先，其次是“正在翻译”或报错这类常驻状态（过长时自动换行）
    const QString hint = m_hintTimer.isActive() ? m_hint : m_status;
    if (!hint.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing);
        const QFontMetrics fm(font());
        const int maxTextW = qMax(120, img.width() - 32);
        const QRect textRect = fm.boundingRect(QRect(0, 0, maxTextW, 0), Qt::AlignCenter | Qt::TextWordWrap, hint);
        QRectF box(0, 0, qMin<qreal>(textRect.width() + 20, img.width() - 12), textRect.height() + 12);
        box.moveCenter(QRectF(img).center());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 185));
        p.drawRoundedRect(box, 6, 6);
        p.setPen(Qt::white);
        p.drawText(box.adjusted(8, 4, -8, -4), Qt::AlignCenter | Qt::TextWordWrap, hint);
    }
}

void PinWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        if (translationPillRect().contains(e->position())) {
            m_pillPressed = true;
            m_dragging = false;
            return;
        }
        m_pillPressed = false;
        m_dragging = true;
        m_moved = false;
        m_pressGlobal = e->globalPosition().toPoint();
        m_dragOffset = m_pressGlobal - pos();
    }
}

void PinWindow::mouseMoveEvent(QMouseEvent* e)
{
    m_hoverPos = e->position().toPoint();
    if (!m_dragging) {
        const QRectF pill = translationPillRect();
        if (!pill.isEmpty()) {
            setCursor(pill.contains(e->position()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        } else if (cursor().shape() != Qt::ArrowCursor) {
            unsetCursor();
        }
        return;
    }
    const QPoint globalPos = e->globalPosition().toPoint();
    if (!m_moved) {
        if ((globalPos - m_pressGlobal).manhattanLength() <= 4)
            return;
        m_moved = true;
    }
    if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        // Wayland 不允许程序自己摆放窗口，交给合成器拖动（放在移动时而不是按下时，双击关闭才不受影响）
        m_dragging = false;
        windowHandle()->startSystemMove();
        return;
    }
    move(globalPos - m_dragOffset);
}

void PinWindow::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        if (m_pillPressed) {
            m_pillPressed = false;
            const QRectF pill = translationPillRect();
            if (pill.contains(e->position())) {
                const bool clickedTrans = e->position().x() >= pill.center().x();
                setShowingTranslation(clickedTrans);
            }
            return;
        }
        m_dragging = false;
    }
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    if (translationPillRect().contains(e->position())) {
        // 连续点击切换胶囊不触发双击关闭
        const bool clickedTrans = e->position().x() >= translationPillRect().center().x();
        setShowingTranslation(clickedTrans);
        return;
    }
    m_dragging = false;
    m_moved = true;
    if (e->modifiers() & Qt::ShiftModifier) // Shift+双击：缩略图 / 还原
        toggleThumbnail();
    else
        close();
}

void PinWindow::wheelEvent(QWheelEvent* e)
{
    const int delta = e->angleDelta().y();
    if (delta == 0)
        return;
    // 触控板 / 高精度滚轮的细小增量累积到整格（120）再触发一次，避免一滑就缩放到极限
    m_wheelAccum += delta;
    const int steps = m_wheelAccum / 120;
    if (steps == 0)
        return;
    m_wheelAccum -= steps * 120;
    if (e->modifiers() & Qt::ControlModifier) {
        setWindowOpacity(qBound(0.2, windowOpacity() + steps * 0.1, 1.0));
        showHint(tr("不透明度 %1%").arg(qRound(windowOpacity() * 100)));
        return;
    }
    m_thumbnail = false;
    qreal factor = 1.0;
    const int n = qAbs(steps);
    for (int i = 0; i < n; ++i)
        factor *= (steps > 0 ? 1.1 : 1 / 1.1);
    setScale(m_scale * factor, e->globalPosition().toPoint());
    showHint(QStringLiteral("%1%").arg(qRound(m_scale * 100)));
}

void PinWindow::setStatus(const QString& text)
{
    m_status = text;
    update();
}

void PinWindow::showHint(const QString& text)
{
    m_hint = text;
    m_hintTimer.start();
    update();
}

void PinWindow::toggleThumbnail()
{
    // 缩成最长边 kThumbnail 的小图，再次切换恢复原来的缩放；以图片左上角为锚点
    if (!m_thumbnail) {
        const QSizeF base = QSizeF(m_view.size()) / m_view.devicePixelRatio();
        const qreal fit = kThumbnail / qMax(base.width(), base.height());
        if (fit >= m_scale)
            return; // 本来就很小
        m_scaleBeforeThumbnail = m_scale;
        m_thumbnail = true;
        setScale(fit, QPoint());
    } else {
        m_thumbnail = false;
        setScale(m_scaleBeforeThumbnail, QPoint());
    }
}

void PinWindow::setClickThrough(bool on)
{
    if (clickThrough() == on)
        return;
    // 穿透时变淡，透出后面的窗口；取消时恢复原来的透明度
    if (on) {
        m_opacityBeforeClickThrough = windowOpacity();
        setWindowOpacity(qMin(m_opacityBeforeClickThrough, kClickThroughOpacity));
    } else {
        setWindowOpacity(m_opacityBeforeClickThrough);
    }
    // 改窗口标志会把窗口隐藏，需要重新显示
    const bool visible = isVisible();
    setWindowFlag(Qt::WindowTransparentForInput, on);
    if (visible)
        show();
    update();
    emit clickThroughChanged(on);
}

bool PinWindow::clickThrough() const
{
    return windowFlags().testFlag(Qt::WindowTransparentForInput);
}

PinSnapshot PinWindow::snapshot() const
{
    // 穿透时的变淡是临时的，记下穿透前的透明度
    const qreal opacity = clickThrough() ? m_opacityBeforeClickThrough : windowOpacity();
    return {m_source, m_rotation, m_flipH, m_flipV, m_scale, opacity, imagePos()};
}

void PinWindow::applySnapshot(const PinSnapshot& s)
{
    m_source = s.source;
    m_rotation = s.rotation;
    m_flipH = s.flipH;
    m_flipV = s.flipV;
    m_scale = s.scale;
    setWindowOpacity(s.opacity);
    updateView();
    moveImageTo(s.imagePos);
}

void PinWindow::closeEvent(QCloseEvent* e)
{
    emit closing(snapshot());
    QWidget::closeEvent(e);
}

void PinWindow::keyPressEvent(QKeyEvent* e)
{
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    if (e->key() == Qt::Key_Escape || (ctrl && e->key() == Qt::Key_W))
        close();
    else if (ctrl && e->key() == Qt::Key_C)
        copyToClipboard();
    else if (ctrl && e->key() == Qt::Key_S)
        save();
    else if (e->key() == Qt::Key_0 && !ctrl) {
        m_thumbnail = false;
        setScale(1.0, QPoint());
    }
    else if (e->key() == Qt::Key_1 && !ctrl) // 与 Snipaste 一致：1/2 旋转，3/4 翻转
        rotate(-1);
    else if (e->key() == Qt::Key_2 && !ctrl)
        rotate(1);
    else if (e->key() == Qt::Key_3 && !ctrl)
        flip(true);
    else if (e->key() == Qt::Key_4 && !ctrl)
        flip(false);
    else if (e->key() == Qt::Key_Space)
        emit editRequested();
    else if (e->key() == Qt::Key_R && !ctrl)
        emit ocrRequested();
    else if (e->key() == Qt::Key_T && !ctrl)
        hasTranslation() ? toggleTranslation() : emit translateRequested();
    else if (e->key() == Qt::Key_Alt && !e->isAutoRepeat() && hasTranslation() && m_showingTranslation
             && !m_peekingOriginal) {
        // 按住 Alt/Option 临时对照原文，松手自动恢复译文
        m_peekingOriginal = true;
        m_source = m_original;
        updateView();
    } else
        QWidget::keyPressEvent(e);
}

void PinWindow::keyReleaseEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Alt && !e->isAutoRepeat())
        endPeekOriginal();
    QWidget::keyReleaseEvent(e);
}

void PinWindow::enterEvent(QEnterEvent* e)
{
    m_hovered = true;
    m_hoverPos = e->position().toPoint();
    if (hasTranslation())
        update();
    QWidget::enterEvent(e);
}

void PinWindow::leaveEvent(QEvent* e)
{
    m_hovered = false;
    m_pillPressed = false;
    unsetCursor();
    if (hasTranslation())
        update();
    QWidget::leaveEvent(e);
}

void PinWindow::contextMenuEvent(QContextMenuEvent* e)
{
    QMenu menu(this);
    menu.addAction(tr("编辑标注\t空格"), this, &PinWindow::editRequested);
    menu.addAction(tr("识别文字\tR"), this, &PinWindow::ocrRequested);
    if (hasTranslation()) {
        menu.addAction((m_showingTranslation ? tr("显示原文") : tr("显示译文")) + QStringLiteral("\tT"), this,
                       &PinWindow::toggleTranslation);
        menu.addAction(tr("重新翻译"), this, &PinWindow::translateRequested);
    } else {
        menu.addAction(tr("翻译\tT"), this, &PinWindow::translateRequested);
    }
    menu.addSeparator();
    menu.addAction(tr("复制\tCtrl+C"), this, &PinWindow::copyToClipboard);
    menu.addAction(tr("另存为...\tCtrl+S"), this, &PinWindow::save);
    menu.addAction(tr("原始大小\t0"), this, [this] {
        m_thumbnail = false;
        setScale(1.0, QPoint());
    });
    QMenu* transform = menu.addMenu(tr("旋转 / 翻转"));
    transform->addAction(tr("向左旋转\t1"), this, [this] { rotate(-1); });
    transform->addAction(tr("向右旋转\t2"), this, [this] { rotate(1); });
    transform->addAction(tr("水平翻转\t3"), this, [this] { flip(true); });
    transform->addAction(tr("垂直翻转\t4"), this, [this] { flip(false); });
    QMenu* opacity = menu.addMenu(tr("透明度"));
    for (int pct : {100, 80, 60, 40}) {
        QAction* a = opacity->addAction(QStringLiteral("%1%").arg(pct), this, [this, pct] { setWindowOpacity(pct / 100.0); });
        a->setCheckable(true);
        a->setChecked(qRound(windowOpacity() * 100) == pct);
    }
    QAction* thumb = menu.addAction(tr("缩略图\tShift+双击"), this, &PinWindow::toggleThumbnail);
    thumb->setCheckable(true);
    thumb->setChecked(m_thumbnail);
    // 穿透后贴图收不到鼠标：把光标移到贴图上按快捷键切换回来（没设快捷键时从托盘菜单取消）
    const QString keys = s_clickThroughKeys.isEmpty()
                             ? QString()
                             : QLatin1Char('\t') + QKeySequence(s_clickThroughKeys).toString(QKeySequence::NativeText);
    menu.addAction(tr("鼠标穿透") + keys, this, [this] { setClickThrough(true); });
    menu.addSeparator();
    menu.addAction(tr("关闭\tEsc"), this, &QWidget::close);
    menu.addAction(tr("关闭所有贴图"), this, &PinWindow::closeAllRequested);
    menu.exec(e->globalPos());
}

void PinWindow::focusInEvent(QFocusEvent*)
{
    update();
}

void PinWindow::focusOutEvent(QFocusEvent*)
{
    endPeekOriginal();
    update();
}

void PinWindow::copyToClipboard()
{
    QGuiApplication::clipboard()->setImage(m_view);
}

void PinWindow::save()
{
    saveImageInteractive(m_view, this);
}
