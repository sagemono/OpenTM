#include "run_icons.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QTransform>

namespace opentm::tm_ui {

namespace {

// medium tones, to be seen on a light and on a dark toolbar
const QColor green(0x2e, 0x9e, 0x4f);
const QColor blue(0x2f, 0x7f, 0xd6);
const QColor red(0xd6, 0x3a, 0x3a);
const QColor amber(0xd9, 0x96, 0x1f);

// half of a plug connection with its cable: round at `back`, flat at `front`
void draw_plug(QPainter& p, const QColor& c, double cable, double back, double front) {
    p.setPen(QPen(c, 2.4, Qt::SolidLine, Qt::FlatCap));
    p.drawLine(QPointF(cable, 12), QPointF(back, 12));
    QPainterPath body;
    body.moveTo(front, 6);
    body.cubicTo(back - (front - back) * 0.25, 6, back - (front - back) * 0.25, 18, front, 18);
    body.closeSubpath();
    p.fillPath(body, c);
}

// on a field of 24 by 24
void draw(QPainter& p, run_icon what) {
    const auto shape = [&p](const QColor& c) { p.setPen(Qt::NoPen); p.setBrush(c); };
    const auto line  = [&p](const QColor& c) { p.setPen(QPen(c, 2.6, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); };

    switch (what) {
    case run_icon::resume:
        shape(green);
        p.drawPolygon(QPolygonF{{6, 3.5}, {20, 12}, {6, 20.5}});
        break;
    case run_icon::halt:
        shape(blue);
        p.drawRoundedRect(QRectF(5.5, 4, 4.5, 16), 1, 1);
        p.drawRoundedRect(QRectF(14, 4, 4.5, 16), 1, 1);
        break;
    case run_icon::step_over: {
        line(blue);
        QPainterPath arc;
        arc.moveTo(3, 13);
        arc.cubicTo(4.5, 4.5, 15, 3, 18.5, 9.5);
        p.drawPath(arc);
        shape(blue);
        p.drawPolygon(QPolygonF{{21.5, 5.5}, {21.5, 14}, {13.5, 12}});
        p.drawEllipse(QPointF(11, 18.5), 2.8, 2.8);
        break;
    }
    case run_icon::step_into:
        line(blue);
        p.drawLine(QPointF(12, 2), QPointF(12, 9));
        shape(blue);
        p.drawPolygon(QPolygonF{{6.5, 8}, {17.5, 8}, {12, 14}});
        p.drawEllipse(QPointF(12, 18.5), 2.8, 2.8);
        break;
    case run_icon::step_out:
        line(blue);
        p.drawLine(QPointF(12, 7), QPointF(12, 14));
        shape(blue);
        p.drawPolygon(QPolygonF{{6.5, 8}, {17.5, 8}, {12, 2}});
        p.drawEllipse(QPointF(12, 18.5), 2.8, 2.8);
        break;
    case run_icon::breakpoint:
        shape(red);
        p.drawEllipse(QPointF(12, 12), 7.5, 7.5);
        break;
    case run_icon::attach:
        draw_plug(p, green, 0.5, 4.5, 11.4);
        draw_plug(p, green, 23.5, 19.5, 12.6);
        break;
    case run_icon::detach:
        draw_plug(p, red, 0, 2.5, 7.5);
        draw_plug(p, red, 24, 21.5, 16.5);
        p.setPen(QPen(red, 2, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(7, 9.3), QPointF(11.5, 9.3));
        p.drawLine(QPointF(7, 14.7), QPointF(11.5, 14.7));
        break;
    case run_icon::load: {
        shape(amber);
        QPainterPath folder;
        folder.addRoundedRect(QRectF(2, 6.5, 20, 13.5), 1.5, 1.5);
        folder.addRoundedRect(QRectF(2, 4, 9, 6), 1.5, 1.5);
        folder.setFillRule(Qt::WindingFill);
        QPainterPath start;
        start.addPolygon(QPolygonF{{9, 8.8}, {16.5, 13.2}, {9, 17.6}});
        start.closeSubpath();
        p.drawPath(folder.subtracted(start));
        break;
    }
    case run_icon::reset: {
        line(blue);
        QPainterPath arc;
        const QRectF circle(4.5, 4.5, 15, 15);
        arc.arcMoveTo(circle, 20);
        arc.arcTo(circle, 20, -300);
        p.drawPath(arc);
        shape(blue);
        p.drawPolygon(QPolygonF{{13, 0.2}, {13, 9}, {19, 4.6}});
        break;
    }
    case run_icon::symbols: {   // { }
        p.setPen(QPen(blue, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath brace;
        brace.moveTo(9.5, 4);
        brace.cubicTo(4.5, 4, 8, 11, 3.5, 12);
        brace.cubicTo(8, 13, 4.5, 20, 9.5, 20);
        p.drawPath(brace);
        p.drawPath(QTransform(-1, 0, 0, 1, 24, 0).map(brace));
        break;
    }
    }
}

} // namespace

QIcon make_run_icon(run_icon what) {
    QIcon icon;
    for (int size : {16, 20, 24, 32, 40, 48, 64}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 24.0, size / 24.0);
        draw(p, what);
        p.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace opentm::tm_ui
