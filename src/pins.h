// Pinned pictures: one transparent layer that only takes input on the pictures themselves.
// Everywhere else the compositor sends clicks to the window underneath.
#pragma once
#include "canvas.h"
#include "theme.h"
#include "util.h"
#include <cmath>
#include <optional>

class Pins : public Canvas {
    struct Pin {
        QImage image;
        QPointF pos; // top left, device pixels
        qreal zoom = 1;
        QImage scaled; // `image` at the current zoom (the same object as `image` at zoom 1)
        QRect rect() const { return QRect(pos.toPoint(), scaled.size()); }
    };
    Theme &theme;
    QList<Pin> pins;
    int held = -1; // index of the pin being dragged
    QPointF grabOffset;

    static QRect withBorder(const QRect &r) { return r.adjusted(-3, -3, 3, 3); }

    // Only the pictures take input. The mask is in logical units, so it is computed with the
    // pixel ratio of the capture: the window may not know its scale yet when the first pin is added.
    void updateInputRegion() {
        QRegion mask;
        for (auto &pin : pins) {
            const QRect r = pin.rect();
            mask +=
                QRectF(r.x() / captureRatio, r.y() / captureRatio, r.width() / captureRatio, r.height() / captureRatio)
                    .toAlignedRect();
        }
        setMask(mask);
    }
    int pinAt(QPointF px) const {
        for (int i = pins.size() - 1; i >= 0; --i)
            if (pins[i].rect().contains(px.toPoint()))
                return i;
        return -1;
    }
    void closePin(int i) {
        const QRect r = withBorder(pins[i].rect());
        pins.removeAt(i);
        held = -1;
        if (pins.isEmpty()) {
            hide();
        } else {
            updateInputRegion();
            touch(r);
        }
    }

  public:
    qreal captureRatio = 1; // device pixels per logical unit, known from the last capture
    qint64 asked = 0;       // time of the key press that added the newest pin, for the timing line

    Pins(Theme &t) : Canvas("niri-snip-pins", true), theme(t) {
        Layer::get(this)->setKeyboardInteractivity(Layer::KeyboardInteractivityNone);
        setCursor(Qt::SizeAllCursor);
    }

    // Pin `image` at `where` (device pixels), or centred when no place is given.
    void add(const QImage &image, std::optional<QPoint> where, qint64 askedAt) {
        // This may see a new palette before the file watcher does, which then finds nothing to do.
        if (theme.reload())
            repaintAllPins();
        asked = askedAt;
        const QSize screenPx = (screen()->size().toSizeF() * captureRatio).toSize();
        Pin pin{image,
                where ? QPointF(*where)
                      : QPointF((screenPx.width() - image.width()) / 2, (screenPx.height() - image.height()) / 2),
                1, image};
        pins << pin;
        updateInputRegion();
        if (!isVisible())
            show();
        else
            touch(withBorder(pin.rect()));
    }
    void clear() {
        pins.clear();
        held = -1;
        hide();
    }

    void shown() override {
        if (!asked)
            return;
        if (timingEnabled())
            qInfo("pin: visible %.1f ms after the key", (nowUs() - asked) / 1000.);
        asked = 0;
        // A repaint commits the input region; without it the first click would go through.
        updateInputRegion();
        touch({0, 0, 1, 1});
    }

    void repaintAllPins() {
        if (isVisible() && !pins.isEmpty()) {
            touch({0, 0, qRound(width() * ratio()) + 2, qRound(height() * ratio()) + 2});
        }
    }

    void draw(QPainter &p, QImage &, const QRect &clip) override {
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(clip, Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        for (auto &pin : pins) {
            const QRect r = pin.rect();
            if (!withBorder(r).intersects(clip))
                continue;
            p.drawImage(r.topLeft(), pin.scaled);
            p.setPen(QPen(theme.pinBorder, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(-1, -1, 1, 1));
        }
    }

  protected:
    void mousePressEvent(QMouseEvent *e) override {
        const QPointF px = e->position() * ratio();
        const int i = pinAt(px);
        if (i < 0)
            return;
        if (e->button() == Qt::RightButton)
            return closePin(i);
        pins.move(i, pins.size() - 1); // raise
        held = pins.size() - 1;
        grabOffset = px - pins[held].pos;
        touch(withBorder(pins[held].rect()));
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (held < 0 || !(e->buttons() & Qt::LeftButton))
            return;
        const QRect old = withBorder(pins[held].rect());
        pins[held].pos = e->position() * ratio() - grabOffset;
        updateInputRegion();
        touch(old);
        touch(withBorder(pins[held].rect()));
    }
    void mouseReleaseEvent(QMouseEvent *) override { held = -1; }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        const int i = pinAt(e->position() * ratio());
        if (i >= 0 && e->button() == Qt::LeftButton)
            closePin(i);
    }
    void wheelEvent(QWheelEvent *e) override {
        const QPointF px = e->position() * ratio();
        const int i = pinAt(px);
        if (i < 0 || !e->angleDelta().y())
            return;
        Pin &pin = pins[i];
        const QRect old = withBorder(pin.rect());
        const qreal before = pin.zoom;
        pin.zoom = qBound(.1, pin.zoom * std::pow(1.1, e->angleDelta().y() / 120.), 8.);
        if (qAbs(pin.zoom - 1) < .04)
            pin.zoom = 1; // snap back to the real size
        const QSize size = (pin.image.size().toSizeF() * pin.zoom).toSize().expandedTo({8, 8});
        pin.scaled =
            pin.zoom == 1 ? pin.image : pin.image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        pin.pos = px - (px - pin.pos) * (pin.zoom / before); // zoom around the pointer
        updateInputRegion();
        touch(old);
        touch(withBorder(pin.rect()));
    }
};
