#pragma once
#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include <QPointF>
#include <QString>

// Drawing primitives shared by every diagram. Owns the whole visual language —
// line weights, hatch, dimension arrows, text, theme colours. Diagrams draw
// ONLY through this; change a convention here and all diagrams update.
// Construct one over a target QPainter + rect.
//
// Drawings are to scale, so material is drawn as hatched solids and dimensions
// carry their actual values. Hatch and dots are drawn as lines and points — not
// pattern brushes, which are device-pixel bitmaps and turn to grey mush on a
// high-dpi render.
class DiagramPainter
{
public:
    enum class Align { Left, Center, Right };
    enum class Side  { Below, Above, Right, Left };

    DiagramPainter(QPainter &p, const QRectF &area);

    const QRectF &area() const { return m_area; }
    QPainter     &p() const { return m_p; }   // escape hatch for cases DiagramPainter doesn't cover; prefer adding a method

    QColor ink() const;      ///< outlines and primary text
    QColor muted() const;    ///< dimensions and secondary text
    QColor danger() const;   ///< something that does not fit

    void solid(const QPainterPath &path);                  ///< cut material: hatch + outline
    void outline(const QPainterPath &path, const QColor &c, double width = 1.25,
                 Qt::PenStyle style = Qt::SolidLine);      ///< DashLine: beyond the section plane
    void fill(const QPainterPath &path, const QColor &c);
    void dots(const QPainterPath &region);                 ///< damping material in an air space
    void airflow(QPointF a, QPointF b);                    ///< dashed blue arrow a -> b

    /// Dimension line a–b with end ticks and its label on the given side.
    void measure(QPointF a, QPointF b, const QString &label, const QColor &c, Side side);

    /// Single line of text; `at` is the baseline anchor.
    void text(QPointF at, const QString &t, Align align, const QColor &c,
              bool bold = false, double pt = 8.0);
    QSizeF textSize(const QString &t, bool bold = false, double pt = 8.0) const;
    /// Word-wrapped text in `box` (top-aligned); returns the height it took.
    double paragraph(const QRectF &box, const QString &t, const QColor &c, double pt = 8.0);
    double paragraphHeight(double width, const QString &t, double pt = 8.0) const;

private:
    QFont textFont(bool bold, double pt) const;
    void arrowHead(QPointF tip, QPointF from, const QColor &c); // filled triangle at tip
    QPainter &m_p;
    QRectF    m_area;
};
