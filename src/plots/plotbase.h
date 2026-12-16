#pragma once
#include "boxmodel.h"
#include "axisscale.h"
#include "plotsupport.h"
#include <QList>
#include <QWidget>
#include <optional>

class QMouseEvent;
class QPainter;
class QWheelEvent;

/// The scales of a plot. Y is the left one; Y2 and Y3 exist only on the
/// voltage / current / impedance plot. Freq is shared by every plot.
enum class AxisId { Y, Y2, Y3, Freq };

// ─────────────────────────────────────────────────────────────────
//  PlotBase – common state and behaviour of the log-frequency model
//  plots: model list, scales, applied power, cursor tracking.
//  Subclasses implement paintEvent only.
//
//  Scales follow the data until they are locked. The numbers beside an axis
//  are a handle: drag them to set the range by hand (which locks it), turn
//  the wheel over them to zoom, double-click them to return to autoscale.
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

    // ── Scales ───────────────────────────────────────────────────
    /// Hand-set range of one scale (frequency in Hz), or nothing when it
    /// follows the data.
    std::optional<axisscale::Range> axisRange(AxisId id) const;
    void setAxisRange(AxisId id, const std::optional<axisscale::Range> &r);
    /// True when any level scale (Y, Y2, Y3) is hand-set.
    bool levelsLocked() const;
    /// Freeze the level scales where they are now, or release them.
    void setLevelsLocked(bool on);
    bool freqLocked() const { return m_freq.has_value(); }
    void setFreqLocked(bool on);
    /// Unit of the left scale, for the lock checkbox.
    virtual QString levelUnit() const { return QStringLiteral("dB"); }
    void setPower(double watts);
    void setPerDriverMode(bool on);
    /// Print rendering (PDF report): every model is drawn at full strength —
    /// there is no "active" model on paper — and the in-plot legend is left
    /// out, because the report carries its own colour key and captions.
    void setPrintMode(bool on);

signals:
    /// A scale changed under the pointer; `done` once the gesture is over.
    void scaleEdited(bool done);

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
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void leaveEvent(QEvent *) override;

    // ── For paintEvent ───────────────────────────────────────────
    double freqLo() const { return m_freq ? m_freq->lo : F_MIN; }
    double freqHi() const { return m_freq ? m_freq->hi : F_MAX; }
    QVector<double> gridFreqs() const { return axisscale::freqTicks(freqLo(), freqHi()); }
    static QString  freqLabel(double hz);
    /// Announce the plot rectangle (before the labels are drawn: it also
    /// paints the highlight behind a scale the pointer is over).
    void beginArea(QPainter &p, const QRectF &area);
    /// Announce the range a level scale is drawn with.
    void setShown(AxisId id, double lo, double hi, axisscale::Kind kind);
    /// Colour of a scale's numbers: accented while the scale is locked.
    QColor axisInk(AxisId id, const QColor &normal) const;

    QList<BoxModel>       m_models;
    int                   m_activeIdx     = -1;
    double                m_power         = 1.0;
    bool                  m_perDriverMode = false;
    bool                  m_printMode     = false;
    double                m_cursorFreq    = -1.0;
    std::optional<double> m_yMin, m_yMax;                 ///< hand-set Y
    std::optional<axisscale::Range> m_y2, m_y3, m_freq;   ///< hand-set others (Hz for m_freq)

private:
    struct Shown { AxisId id; axisscale::Range r; axisscale::Kind kind; };
    const Shown *shown(AxisId id) const;
    QRectF axisStrip(AxisId id) const;
    std::optional<AxisId> axisAt(const QPointF &pos) const;
    double axisFraction(AxisId id, const QPointF &pos) const;
    void   applyGesture(AxisId id, axisscale::Range r, axisscale::Kind kind, bool done);
    void   updateHover(const QPointF &pos);

    QRectF                m_area;
    QVector<Shown>        m_shown;       ///< ranges as last painted
    std::optional<AxisId> m_hover;       ///< scale under the pointer
    struct Drag { AxisId id; axisscale::Range r0; axisscale::Kind kind;
                  axisscale::Grip grip; double t0; QPointF press; bool moved; };
    std::optional<Drag>   m_drag;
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

/// Crosshair + curve dots + annotation box at the cursor frequency.
void drawCursorOverlay(QPainter &p, const QRectF &area,
                       double cursorPx, double freqHz,
                       const QVector<CursorEntry> &entries);
