#pragma once
#include "boxmodel.h"
#include "plotsupport.h"
#include <QList>
#include <QWidget>
#include <optional>

class QMouseEvent;
class QPainter;

// ─────────────────────────────────────────────────────────────────
//  PlotBase – common state and behaviour of the log-frequency model
//  plots: model list, optional fixed Y range, applied power, cursor
//  tracking.  Subclasses implement paintEvent only.
// ─────────────────────────────────────────────────────────────────
class PlotBase : public QWidget
{
    Q_OBJECT
public:
    QSize sizeHint() const override { return {640, 320}; }

    void setModels(const QList<BoxModel> &models, int activeIndex);
    void clear();
    void setYRange(double min, double max);
    void resetYRange();
    void setPower(double watts);
    void setPerDriverMode(bool on);
    /// Print rendering (PDF report): every model is drawn at full strength —
    /// there is no "active" model on paper — and the in-plot legend is left
    /// out, because the report carries its own colour key and captions.
    void setPrintMode(bool on);

protected:
    /// minHeight: minimum widget height; defaultPower: initial applied power [W].
    explicit PlotBase(int minHeight, double defaultPower, QWidget *parent = nullptr);

    double modelPower(const BoxModel &m) const;
    bool   printMode() const { return m_printMode; }
    /// True when model i is drawn emphasised: the active one on screen, all
    /// of them in print mode.
    bool   emphasised(int i) const { return m_printMode || i == m_activeIdx; }
    /// Curve stroke width: several full-strength curves on paper need a
    /// lighter line than one highlighted curve on screen.
    double lw(double w) const { return m_printMode ? w * 0.7 : w; }

    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *) override;

    QList<BoxModel>       m_models;
    int                   m_activeIdx     = -1;
    double                m_power         = 1.0;
    bool                  m_perDriverMode = false;
    bool                  m_printMode     = false;
    double                m_cursorFreq    = -1.0;
    std::optional<double> m_yMin, m_yMax;
};

/// One legend row. `sub` rows are indented small entries used for curve
/// decompositions (Cone/Port) and axis keys (Voltage/Current).
struct LegendEntry {
    QColor       color;
    QString      text;
    Qt::PenStyle style  = Qt::SolidLine;
    bool         active = false;
    bool         sub    = false;
};

/// Legend column at the top of the plot area. Width adapts to the longest
/// entry (clamped to 45% of the area width); texts elide instead of clipping.
void drawLegend(QPainter &p, const QRectF &area,
                const QVector<LegendEntry> &entries, bool anchorRight = true);

/// Bold marker caption on a translucent plot-bg chip so it stays readable
/// where it crosses a curve. Flips to the left of x near the right edge.
void drawMarkerLabel(QPainter &p, const QRectF &area, double x, double yTop,
                     const QColor &color, const QString &text);

/// Track the cursor frequency from a mouse move inside the plot area.
void plotUpdateCursor(QWidget *w, QMouseEvent *e, double &cursorFreq);

/// Crosshair + curve dots + annotation box at the cursor frequency.
void drawCursorOverlay(QPainter &p, const QRectF &area,
                       double cursorPx, double freqHz,
                       const QVector<CursorEntry> &entries);
