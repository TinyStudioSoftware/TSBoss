#include "plotbase.h"
#include <QFont>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QWheelEvent>
#include <cmath>

using axisscale::Kind;
using axisscale::Range;

PlotBase::PlotBase(int minHeight, double defaultPower, QWidget *parent)
    : QWidget(parent), m_power(defaultPower)
{
    setMinimumSize(400, minHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    connect(&Theme::instance(), &Theme::themeChanged, this, [this]{ update(); });
}

void PlotBase::setModels(const QList<BoxModel> &models, int activeIndex)
{
    m_models    = models;
    m_activeIdx = activeIndex;
    update();
}

void PlotBase::clear()
{
    m_models.clear();
    m_activeIdx = -1;
    update();
}

void PlotBase::setYRange(double min, double max) { m_yMin = min; m_yMax = max; update(); }
void PlotBase::resetYRange()                     { m_yMin.reset(); m_yMax.reset(); update(); }
void PlotBase::setPower(double watts)            { m_power = watts; update(); }
void PlotBase::setPerDriverMode(bool on)         { m_perDriverMode = on; update(); }
void PlotBase::setPrintMode(bool on)             { m_printMode = on; update(); }

double PlotBase::modelPower(const BoxModel &m) const
{
    return m_power * (m_perDriverMode ? std::max(1, m.numDrivers) : 1);
}

// ─────────────────────────────────────────────────────────────────
//  Scales
// ─────────────────────────────────────────────────────────────────

std::optional<Range> PlotBase::axisRange(AxisId id) const
{
    switch (id) {
    case AxisId::Y:    return m_yMin && m_yMax ? std::optional<Range>({*m_yMin, *m_yMax})
                                               : std::nullopt;
    case AxisId::Y2:   return m_y2;
    case AxisId::Y3:   return m_y3;
    case AxisId::Freq: return m_freq;
    }
    return std::nullopt;
}

void PlotBase::setAxisRange(AxisId id, const std::optional<Range> &r)
{
    if (r && !(r->hi > r->lo)) return;
    switch (id) {
    case AxisId::Y:    if (r) { m_yMin = r->lo; m_yMax = r->hi; }
                       else   { m_yMin.reset(); m_yMax.reset(); }
                       break;
    case AxisId::Y2:   m_y2   = r; break;
    case AxisId::Y3:   m_y3   = r; break;
    case AxisId::Freq: m_freq = r; break;
    }
    update();
}

bool PlotBase::levelsLocked() const { return (m_yMin && m_yMax) || m_y2 || m_y3; }

void PlotBase::setLevelsLocked(bool on)
{
    for (AxisId id : {AxisId::Y, AxisId::Y2, AxisId::Y3}) {
        if (!on) { setAxisRange(id, std::nullopt); continue; }
        if (const Shown *s = shown(id); s && !axisRange(id)) setAxisRange(id, s->r);
    }
}

void PlotBase::setFreqLocked(bool on)
{
    setAxisRange(AxisId::Freq, on ? std::optional<Range>({freqLo(), freqHi()}) : std::nullopt);
}

QString PlotBase::freqLabel(double hz)
{
    return hz >= 1000.0 ? QString::number(hz / 1000.0, 'g', 3) + 'k'
                        : QString::number(hz, 'g', 4);
}

void PlotBase::beginArea(QPainter &p, const QRectF &area)
{
    m_area = area;
    m_shown.clear();
    if (m_printMode) return;
    const std::optional<AxisId> lit = m_drag ? std::optional<AxisId>(m_drag->id) : m_hover;
    if (lit) p.fillRect(axisStrip(*lit), Theme::instance().inputBg());
}

void PlotBase::setShown(AxisId id, double lo, double hi, Kind kind)
{
    m_shown.append({id, {lo, hi}, kind});
}

QColor PlotBase::axisInk(AxisId id, const QColor &normal) const
{
    return !m_printMode && axisRange(id) ? Theme::instance().accentLight() : normal;
}

const PlotBase::Shown *PlotBase::shown(AxisId id) const
{
    for (const Shown &s : m_shown) if (s.id == id) return &s;
    return nullptr;
}

QRectF PlotBase::axisStrip(AxisId id) const
{
    switch (id) {
    case AxisId::Y:    return {0.0, m_area.top(), m_area.left() - 1.0, m_area.height()};
    case AxisId::Y2:   return {m_area.right() + 2.0,  m_area.top(), 29.0, m_area.height()};
    case AxisId::Y3:   return {m_area.right() + 32.0, m_area.top(), 27.0, m_area.height()};
    case AxisId::Freq: return {m_area.left(), m_area.bottom() + 1.0, m_area.width(),
                               height() - m_area.bottom() - 1.0};
    }
    return {};
}

std::optional<AxisId> PlotBase::axisAt(const QPointF &pos) const
{
    for (const Shown &s : m_shown)
        if (axisStrip(s.id).contains(pos)) return s.id;
    if (m_area.isValid() && axisStrip(AxisId::Freq).contains(pos)) return AxisId::Freq;
    return std::nullopt;
}

double PlotBase::axisFraction(AxisId id, const QPointF &pos) const
{
    return id == AxisId::Freq ? (pos.x() - m_area.left()) / std::max(1.0, m_area.width())
                              : (m_area.bottom() - pos.y()) / std::max(1.0, m_area.height());
}

void PlotBase::applyGesture(AxisId id, Range r, Kind kind, bool done)
{
    r = axisscale::tidy(r, kind);
    if (kind == Kind::LogFreq) r = {std::pow(10.0, r.lo), std::pow(10.0, r.hi)};
    setAxisRange(id, r);
    emit scaleEdited(done);
}

void PlotBase::updateHover(const QPointF &pos)
{
    const auto h = axisAt(pos);
    if (h == m_hover) return;
    m_hover = h;
    if (!h) { unsetCursor(); setToolTip({}); }
    else {
        setCursor(*h == AxisId::Freq ? Qt::SizeHorCursor : Qt::SizeVerCursor);
        setToolTip(*h == AxisId::Freq
            ? "Drag to set the frequency range (all plots); wheel zooms.\n"
              "Double-click to go back to the full range."
            : "Drag to set this scale; wheel zooms.\n"
              "Double-click to go back to autoscale.");
    }
    update();
}

void PlotBase::mousePressEvent(QMouseEvent *e)
{
    const auto id = e->button() == Qt::LeftButton ? axisAt(e->position()) : std::nullopt;
    if (!id) { QWidget::mousePressEvent(e); return; }
    Drag d;
    d.id = *id;
    if (*id == AxisId::Freq) {
        d.r0 = {std::log10(freqLo()), std::log10(freqHi())};
        d.kind = Kind::LogFreq;
    } else {
        const Shown *s = shown(*id);
        d.r0 = s->r; d.kind = s->kind;
    }
    d.t0    = axisFraction(*id, e->position());
    d.grip  = axisscale::gripAt(d.t0, d.kind);
    d.press = e->position();
    d.moved = false;
    m_drag  = d;
}

void PlotBase::mouseMoveEvent(QMouseEvent *e)
{
    if (m_drag) {
        if (!m_drag->moved && (e->position() - m_drag->press).manhattanLength() < 3.0) return;
        m_drag->moved = true;
        applyGesture(m_drag->id,
                     axisscale::drag(m_drag->r0, m_drag->t0,
                                     axisFraction(m_drag->id, e->position()), m_drag->grip),
                     m_drag->kind, false);
        return;
    }
    updateHover(e->position());

    // Crosshair
    double freq = -1.0;
    if (m_area.contains(e->position())) {
        const double lo = std::log10(freqLo()), hi = std::log10(freqHi());
        freq = std::pow(10.0, lo + axisFraction(AxisId::Freq, e->position()) * (hi - lo));
    }
    if (std::abs(freq - m_cursorFreq) > 0.05) { m_cursorFreq = freq; update(); }
}

void PlotBase::mouseReleaseEvent(QMouseEvent *e)
{
    if (!m_drag) { QWidget::mouseReleaseEvent(e); return; }
    const bool moved = m_drag->moved;
    m_drag.reset();
    updateHover(e->position());
    update();
    if (moved) emit scaleEdited(true);
}

void PlotBase::mouseDoubleClickEvent(QMouseEvent *e)
{
    const auto id = axisAt(e->position());
    if (!id) { QWidget::mouseDoubleClickEvent(e); return; }
    m_drag.reset();
    if (!axisRange(*id)) return;
    setAxisRange(*id, std::nullopt);
    emit scaleEdited(true);
}

void PlotBase::wheelEvent(QWheelEvent *e)
{
    const auto id = axisAt(e->position());
    const double notches = e->angleDelta().y() / 120.0;
    if (!id || notches == 0.0) { e->ignore(); return; }
    const double factor = std::pow(0.88, notches);
    const double t = axisFraction(*id, e->position());
    if (*id == AxisId::Freq)
        applyGesture(*id, axisscale::zoom({std::log10(freqLo()), std::log10(freqHi())},
                                          t, factor, Kind::LogFreq), Kind::LogFreq, true);
    else if (const Shown *s = shown(*id)) {
        const Kind kind = s->kind;
        applyGesture(*id, axisscale::zoom(s->r, t, factor, kind), kind, true);
    }
    e->accept();
}

void PlotBase::leaveEvent(QEvent *)
{
    m_cursorFreq = -1.0;
    m_hover.reset();
    unsetCursor();
    update();
}

// ─────────────────────────────────────────────────────────────────
//  Legend / marker helpers (shared by every plot)
// ─────────────────────────────────────────────────────────────────

void drawLegend(QPainter &p, const QRectF &area,
                const QVector<LegendEntry> &entries, bool anchorRight)
{
    if (entries.isEmpty()) return;

    QFont main;  main.setPointSize(8);
    QFont mainB = main; mainB.setBold(true);
    QFont subF;  subF.setPointSize(7);

    constexpr int sampleMain = 20, sampleSub = 16, gap = 4, subIndent = 8;
    qreal w = 0;
    for (const auto &e : entries) {
        const QFontMetricsF fm(e.sub ? subF : (e.active ? mainB : main));
        const int lead = e.sub ? subIndent + sampleSub : sampleMain;
        w = std::max(w, lead + gap + fm.horizontalAdvance(e.text));
    }
    w = std::min(w, area.width() * 0.45);
    const qreal lx = anchorRight ? area.right() - w - 6 : area.left() + 8;
    qreal ly = area.top() + 8;

    // Curves and markers run behind the names; keep the names readable.
    qreal h = 0;
    for (const auto &e : entries) h += e.sub ? 13 : 16;
    QColor bg = Theme::instance().plotBg(); bg.setAlpha(205);
    p.fillRect(QRectF(lx - 6, ly - 4, w + 10, h + 8), bg);

    for (const auto &e : entries) {
        const int  rowH   = e.sub ? 13 : 16;
        const int  lead   = e.sub ? subIndent : 0;
        const int  sample = e.sub ? sampleSub : sampleMain;
        QColor c = e.color;
        if (e.sub)          c.setAlpha(e.active ? 160 : 90);
        else if (!e.active) c.setAlpha(140);
        p.setPen(QPen(c, e.sub ? (e.active ? 1.6 : 1.1)
                               : (e.active ? 2.5 : 1.5), e.style));
        p.drawLine(QPointF(lx + lead, ly + 6), QPointF(lx + lead + sample, ly + 6));

        const QFont &tf = e.sub ? subF : (e.active ? mainB : main);
        p.setFont(tf);
        p.setPen(e.sub ? (e.active ? CLR_GREY() : CLR_GREY_LT())
                       : (e.active ? CLR_GREY_DK() : CLR_GREY()));
        const QFontMetricsF fm(tf);
        const qreal tw = w - lead - sample - gap;
        p.drawText(QRectF(lx + lead + sample + gap, ly, tw, rowH),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(e.text, Qt::ElideMiddle, tw));
        ly += rowH;
    }
}

void drawMarkerLabel(QPainter &p, const QRectF &area, double x, double yTop,
                     const QColor &color, const QString &text)
{
    QFont bf; bf.setPointSize(8); bf.setBold(true);
    const QFontMetricsF fm(bf);
    QRectF r(0, 0, fm.horizontalAdvance(text) + 8, fm.height() + 2);
    r.moveTop(yTop);
    r.moveLeft(x + 4 + r.width() > area.right() ? x - 4 - r.width() : x + 4);

    QColor bg = Theme::instance().plotBg(); bg.setAlpha(215);
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(r, 2, 2);
    p.restore();
    p.setFont(bf);
    p.setPen(color);
    p.drawText(r, Qt::AlignCenter, text);
}

// ─────────────────────────────────────────────────────────────────
//  Cursor helpers (shared by every plot)
// ─────────────────────────────────────────────────────────────────

void drawCursorOverlay(QPainter &p, const QRectF &area,
                       double cursorPx, double freqHz,
                       const QVector<CursorEntry> &entries)
{
    if (cursorPx < area.left() || cursorPx > area.right()) return;

    // Vertical crosshair — amber, more present than the gridlines
    QColor crosshair = Theme::instance().accent(); crosshair.setAlpha(160);
    p.setPen(QPen(crosshair, 1.0, Qt::DashLine));
    p.drawLine(QPointF(cursorPx, area.top()), QPointF(cursorPx, area.bottom()));

    // Dots on curves — filled with curve colour, page-bg hairline rim
    for (const auto &e : entries) {
        if (e.yPix < area.top() || e.yPix > area.bottom()) continue;
        p.setPen(QPen(Theme::instance().pageBg(), 1.0));
        p.setBrush(e.color);
        p.drawEllipse(QPointF(cursorPx, e.yPix), 4.0, 4.0);
    }

    // Annotation box — monospace on a panel
    QFont af = Theme::monoFont(8); p.setFont(af);
    const QFontMetrics fm(af);
    const QString freqStr = freqHz >= 1000.0
        ? QString("f = %1 kHz").arg(freqHz/1000.0, 0, 'f', 2)
        : QString("f = %1 Hz").arg(freqHz, 0, 'f', 1);

    QStringList lines; lines << freqStr;
    for (const auto &e : entries)
        lines << QString("  %1: %2").arg(e.name, e.valStr);

    int boxW = fm.horizontalAdvance(freqStr);
    for (int i = 0; i < entries.size(); ++i)
        boxW = std::max(boxW, fm.horizontalAdvance(lines[i + 1]));
    boxW += 16;
    const int lineH = fm.height() + 2;
    const int boxH  = lines.size() * lineH + 10;

    int bx = int(cursorPx) + 10;
    if (bx + boxW > int(area.right()) - 2)
        bx = int(cursorPx) - boxW - 10;
    const int by = int(area.top()) + 8;

    QColor boxBg = Theme::instance().plotCursorBg(); boxBg.setAlpha(230);
    p.setPen(QPen(Theme::instance().borderStrong(), 1.0));
    p.setBrush(boxBg);
    p.drawRoundedRect(bx, by, boxW, boxH, 1, 1);
    // Amber accent rule on the left edge
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::instance().accent());
    p.drawRect(bx, by, 2, boxH);

    QFont bf = af; bf.setBold(true); p.setFont(bf);
    p.setPen(Theme::instance().accentLight());
    p.drawText(bx + 10, by + 6 + fm.ascent(), freqStr);

    p.setFont(af);
    for (int i = 0; i < entries.size(); ++i) {
        p.setPen(entries[i].color);
        p.drawText(bx + 10, by + 6 + (i + 1)*lineH + fm.ascent(), lines[i + 1]);
    }
}
