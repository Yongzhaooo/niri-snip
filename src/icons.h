// The five toolbar icons, drawn with QPainter on a 22x22 grid. Drawing them (instead of loading
// image files) keeps the program free of data files and of an SVG library, and they stay crisp at
// fractional scales because they are rendered at the exact pixel size.
#pragma once
#include <QtGui>

enum class Icon { Annotate, Save, Cancel, Pin, Copy };

inline QImage renderIcon(Icon icon, int pixels, const QColor &ink = QColor(0x23, 0x26, 0x29)) {
    QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(pixels / 22., pixels / 22.);
    QPen pen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    switch (icon) {
    case Icon::Annotate: { // a pencil pointing to the lower left
        p.translate(11, 11);
        p.rotate(-45);
        QPainterPath body;
        body.moveTo(-9, 0);
        body.lineTo(-5.5, -2.6);
        body.lineTo(8, -2.6);
        body.lineTo(8, 2.6);
        body.lineTo(-5.5, 2.6);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(-5.5, -2.6), QPointF(-5.5, 2.6));
        p.drawLine(QPointF(4.5, -2.6), QPointF(4.5, 2.6));
        break;
    }
    case Icon::Save: { // a floppy disk
        QPainterPath outline;
        outline.moveTo(4, 3.5);
        outline.lineTo(15, 3.5);
        outline.lineTo(18, 6.5);
        outline.lineTo(18, 18.5);
        outline.lineTo(4, 18.5);
        outline.closeSubpath();
        p.drawPath(outline);
        p.drawRect(QRectF(7, 3.5, 6.5, 4.5)); // shutter
        p.drawRect(QRectF(7, 12, 8, 6.5));    // label
        break;
    }
    case Icon::Cancel: // an X
        pen.setWidthF(1.9);
        p.setPen(pen);
        p.drawLine(QPointF(6, 6), QPointF(16, 16));
        p.drawLine(QPointF(16, 6), QPointF(6, 16));
        break;
    case Icon::Pin: { // a push pin, head up and right, needle down and left
        p.translate(11, 10);
        p.rotate(45);
        p.setBrush(ink);
        p.drawRoundedRect(QRectF(-2.6, -8.5, 5.2, 3), 1, 1); // head
        QPainterPath body;
        body.moveTo(-1.8, -5.5);
        body.lineTo(1.8, -5.5);
        body.lineTo(2.3, -0.5);
        body.lineTo(4.8, 1.8);
        body.lineTo(-4.8, 1.8);
        body.lineTo(-2.3, -0.5);
        body.closeSubpath();
        p.drawPath(body);
        pen.setWidthF(1.3);
        p.setPen(pen);
        p.drawLine(QPointF(0, 2), QPointF(0, 9));
        break;
    }
    case Icon::Copy: { // a check mark
        pen.setWidthF(2);
        p.setPen(pen);
        QPolygonF tick;
        tick << QPointF(4.8, 11.5) << QPointF(9.3, 16) << QPointF(17.5, 6);
        p.drawPolyline(tick);
        break;
    }
    }
    return image;
}
