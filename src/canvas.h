// A full-screen layer-shell window that is painted in real pixels, so nothing is ever rescaled
// by the compositor: at a fractional scale such as 2.25 a picture stays sharp and is not blurred.
#pragma once
#include <LayerShellQt/window.h>
#include <QtGui>
#include <algorithm>

using Layer = LayerShellQt::Window;

class Canvas : public QWindow {
  public:
    Canvas(const QString &scope, bool alpha) {
        setSurfaceType(RasterSurface);
        QSurfaceFormat format;
        format.setAlphaBufferSize(alpha ? 8 : 0);
        setFormat(format);
        setFlags(Qt::FramelessWindowHint);
        auto layer = Layer::get(this);
        layer->setScope(scope);
        layer->setLayer(Layer::LayerOverlay);
        layer->setExclusiveZone(-1); // cover panels and bars too
        layer->setAnchors(
            Layer::Anchors(Layer::AnchorTop | Layer::AnchorBottom | Layer::AnchorLeft | Layer::AnchorRight));
    }

    // Device pixels per logical unit (the monitor scale).
    qreal ratio() const { return devicePixelRatio(); }

    // Mark a rectangle in device pixels as needing a repaint.
    void touch(const QRect &pixels) {
        dirty += pixels;
        requestUpdate();
    }

    // Paint `clip` (device pixels) into `dst`, the window's backing image at device resolution.
    virtual void draw(QPainter &painter, QImage &dst, const QRect &clip) = 0;
    // Called on the first update after show(), when the window has really been mapped.
    virtual void shown() {}

  protected:
    void exposeEvent(QExposeEvent *) override {
        if (isExposed())
            repaintAll();
    }
    void resizeEvent(QResizeEvent *) override {
        if (isExposed())
            repaintAll();
    }
    bool event(QEvent *e) override {
        if (e->type() == QEvent::UpdateRequest) {
            if (!dirty.isEmpty())
                render();
            else
                shown();
            return true;
        }
        return QWindow::event(e);
    }

  private:
    QBackingStore backingStore{this};
    QRegion dirty;

    void repaintAll() {
        if (backingStore.size() != size())
            backingStore.resize(size());
        dirty = QRect(0, 0, width() * ratio() + 2, height() * ratio() + 2);
        render();
        requestUpdate(); // a second, empty update tells shown() that the first frame is out
    }

    void render() {
        if (!isExposed())
            return;
        // Qt flushes whole logical units, so round the dirty pixels out to them.
        const qreal r = ratio();
        QRegion logical;
        for (const QRect &px : dirty)
            logical += QRect(QPoint(qFloor(px.x() / r), qFloor(px.y() / r)),
                             QPoint(qCeil((px.right() + 1) / r) - 1, qCeil((px.bottom() + 1) / r) - 1));
        dirty = {};
        logical &= QRect(QPoint(), size());
        if (logical.isEmpty())
            return;
        backingStore.beginPaint(logical);
        auto image = static_cast<QImage *>(backingStore.paintDevice());
        // Paint at ratio 1 so that every coordinate below is a device pixel.
        const qreal keep = image->devicePixelRatio();
        image->setDevicePixelRatio(1);
        {
            QPainter painter(image);
            painter.setRenderHint(QPainter::Antialiasing);
            for (const QRect &lr : logical) {
                QRect clip(QPoint(qFloor(lr.x() * r), qFloor(lr.y() * r)),
                           QPoint(qCeil((lr.right() + 1) * r) - 1, qCeil((lr.bottom() + 1) * r) - 1));
                clip &= image->rect();
                painter.setClipRect(clip);
                draw(painter, *image, clip);
            }
        }
        image->setDevicePixelRatio(keep);
        backingStore.endPaint();
        backingStore.flush(logical);
    }
};

// Copy the part of `src` under `rect` into `dst` (both RGB32); anything outside `src` becomes black.
inline void blit(QImage &dst, const QImage &src, QRect rect) {
    const QRect inside = rect & src.rect();
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
        auto out = reinterpret_cast<quint32 *>(dst.scanLine(y));
        if (y > src.height() - 1 || inside.isEmpty()) {
            std::fill(out + rect.left(), out + rect.right() + 1, 0xff000000u);
            continue;
        }
        memcpy(out + inside.left(), src.constScanLine(y) + inside.left() * 4, size_t(inside.width()) * 4);
        if (rect.right() > inside.right())
            std::fill(out + inside.right() + 1, out + rect.right() + 1, 0xff000000u);
    }
}
