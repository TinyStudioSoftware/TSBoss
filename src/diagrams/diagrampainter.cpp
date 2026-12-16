#include "diagrams/diagrampainter.h"
#include "theme.h"
#include <QFont>
#include <QFontMetricsF>
#include <QPolygonF>
#include <cmath>

namespace {
const QColor kAirflow(0x4a, 0x90, 0xd9);   // semantic "air" accent (not the UI amber)
constexpr double kOutlineW = 1.25;
constexpr double kDimW     = 0.8;
constexpr double kHatchW   = 0.6;
constexpr double kTickW    = 0.6;
}

DiagramPainter::DiagramPainter(QPainter &p, const QRectF &area) : m_p(p), m_area(area) {}

void DiagramPainter::arrowHead(QPointF tip, QPointF from, const QColor &c)
{
    QPointF d = tip - from;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-6) return;
    d /= len;
    const QPointF n(-d.y(), d.x());
    const double arrowHalfW = 4.0, arrowLen = 7.0;
    const QPointF base = tip - d * arrowLen;
    QPolygonF tri; tri << tip << (base + n * arrowHalfW) << (base - n * arrowHalfW);
    m_p.setPen(Qt::NoPen);
    m_p.setBrush(c);
    m_p.drawPolygon(tri);
}

void DiagramPainter::airflow(QPointF a, QPointF b)
{
    m_p.save();
    QPen pen(kAirflow, kOutlineW, Qt::DashLine);
    pen.setDashPattern({5, 3});
    m_p.setPen(pen);
    m_p.setBrush(Qt::NoBrush);
    m_p.drawLine(a, b);
    arrowHead(b, a, kAirflow);
    m_p.restore();
}

QColor DiagramPainter::ink() const    { return Theme::instance().textPrimary(); }
QColor DiagramPainter::muted() const  { return Theme::instance().textSecondary(); }
QColor DiagramPainter::danger() const { return Theme::instance().statusError(); }

void DiagramPainter::solid(const QPainterPath &path)
{
    m_p.save();
    // 45-degree hatch as real lines, clipped to the material.
    QColor hc = ink();
    hc.setAlphaF(0.42);
    m_p.setClipPath(path, Qt::IntersectClip);
    m_p.setPen(QPen(hc, kHatchW));
    const QRectF b = path.boundingRect();
    constexpr double step = 4.5;
    for (double o = -b.height(); o < b.width() + step; o += step)
        m_p.drawLine(QPointF(b.left() + o, b.bottom()), QPointF(b.left() + o + b.height(), b.top()));
    m_p.restore();
    outline(path, ink());
}

void DiagramPainter::outline(const QPainterPath &path, const QColor &c, double width,
                             Qt::PenStyle style)
{
    m_p.save();
    QPen pen(c, width, style);
    pen.setJoinStyle(Qt::MiterJoin);
    pen.setCapStyle(Qt::FlatCap);
    m_p.setPen(pen);
    m_p.setBrush(Qt::NoBrush);
    m_p.drawPath(path);
    m_p.restore();
}

void DiagramPainter::fill(const QPainterPath &path, const QColor &c)
{
    m_p.save();
    m_p.setPen(Qt::NoPen);
    m_p.setBrush(c);
    m_p.drawPath(path);
    m_p.restore();
}

void DiagramPainter::dots(const QPainterPath &region)
{
    m_p.save();
    QColor dc = muted();
    dc.setAlphaF(0.75);
    m_p.setClipPath(region, Qt::IntersectClip);
    m_p.setPen(Qt::NoPen);
    m_p.setBrush(dc);
    const QRectF b = region.boundingRect();
    constexpr double step = 6.0;
    int row = 0;
    for (double y = b.top() + step / 2.0; y < b.bottom(); y += step, ++row)
        for (double x = b.left() + ((row & 1) ? step : step / 2.0); x < b.right(); x += step)
            m_p.drawEllipse(QPointF(x, y), 0.8, 0.8);
    m_p.restore();
}

QFont DiagramPainter::textFont(bool bold, double pt) const
{
    QFont f = m_p.font();
    f.setPointSizeF(pt);
    f.setBold(bold);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 0.0);
    return f;
}

QSizeF DiagramPainter::textSize(const QString &t, bool bold, double pt) const
{
    const QFontMetricsF fm(textFont(bold, pt));
    return { fm.horizontalAdvance(t), fm.height() };
}

void DiagramPainter::text(QPointF at, const QString &t, Align align, const QColor &c,
                          bool bold, double pt)
{
    m_p.save();
    const QFont f = textFont(bold, pt);
    m_p.setFont(f);
    m_p.setPen(c);
    const double w = QFontMetricsF(f).horizontalAdvance(t);
    if (align == Align::Center)     at.rx() -= w / 2.0;
    else if (align == Align::Right) at.rx() -= w;
    m_p.drawText(at, t);
    m_p.restore();
}

double DiagramPainter::paragraphHeight(double width, const QString &t, double pt) const
{
    const QFontMetricsF fm(textFont(false, pt));
    return fm.boundingRect(QRectF(0, 0, width, 10000), Qt::AlignLeft | Qt::TextWordWrap, t).height();
}

double DiagramPainter::paragraph(const QRectF &box, const QString &t, const QColor &c, double pt)
{
    m_p.save();
    m_p.setFont(textFont(false, pt));
    m_p.setPen(c);
    QRectF used;
    m_p.drawText(box, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, t, &used);
    m_p.restore();
    return used.height();
}

void DiagramPainter::measure(QPointF a, QPointF b, const QString &label, const QColor &c, Side side)
{
    QPointF d = b - a;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-6) return;
    d /= len;
    const QPointF n(-d.y(), d.x());
    m_p.save();
    m_p.setBrush(Qt::NoBrush);
    m_p.setPen(QPen(c, kTickW));
    m_p.drawLine(a - n * 3.5, a + n * 3.5);
    m_p.drawLine(b - n * 3.5, b + n * 3.5);
    m_p.setPen(QPen(c, kDimW));
    m_p.drawLine(a, b);
    if (len > 22.0) {                 // room for arrowheads
        arrowHead(a, a + d * 8, c);
        arrowHead(b, b - d * 8, c);
    }
    m_p.restore();

    const QPointF mid = (a + b) / 2.0;
    const QSizeF  ts  = textSize(label);
    switch (side) {
    case Side::Below: text(QPointF(mid.x(), mid.y() + ts.height() + 1.0), label, Align::Center, c); break;
    case Side::Above: text(QPointF(mid.x(), mid.y() - 5.0),               label, Align::Center, c); break;
    case Side::Right: text(QPointF(mid.x() + 6.0, mid.y() + ts.height() * 0.3), label, Align::Left,  c); break;
    case Side::Left:  text(QPointF(mid.x() - 6.0, mid.y() + ts.height() * 0.3), label, Align::Right, c); break;
    }
}
