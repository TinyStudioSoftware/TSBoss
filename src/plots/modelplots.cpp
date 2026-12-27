#include "modelplots.h"
#include "modeleval.h"
#include "portphysics.h"
#include "bandpassphysics.h"
#include "linephysics.h"
#include <QFont>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QSettings>
#include <QVector>
#include <cmath>

using namespace pp;
using axisscale::Kind;

// ════════════════════════════════════════════════════════════════════
//  ResponsePlot – multi-curve
// ════════════════════════════════════════════════════════════════════
ResponsePlot::ResponsePlot(QWidget *parent) : PlotBase(300, 1.0, parent) {}

// Peak output of a bandpass box over the whole band. Its curve is drawn
// relative to this, so it must not depend on the frequency range on show.
static double bandpassPeakRaw(const BoxModel &m, double power)
{
    constexpr int N = 500;
    const double lo = std::log10(F_MIN), hi = std::log10(F_MAX);
    double peak = 0.0;
    for (int i = 0; i <= N; ++i)
        peak = std::max(peak, bandpassSplRaw(m, std::pow(10.0, lo + (hi - lo)*i/double(N)), power));
    return peak;
}

void ResponsePlot::setCabinEnv(const std::optional<cabingain::CabinEnv> &env)
{
    m_cabin = env;
    update();
}

void ResponsePlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    // In-cabin correction: shadow hpfDb locally so every SPL expression in
    // this paint routine — range scan, all curve branches, the cursor —
    // picks up the cabin term without scattered per-site edits. The
    // correction is 0 at/above 80 Hz, so the ref/±3 dB passband anchors
    // stay consistent with the curves.
    auto hpfDb = [this](const BoxModel &mm, double ff) {
        return ::hpfDb(mm, ff)
             + (m_cabin ? cabingain::correctionDb(*m_cabin, ff) : 0.0);
    };

    const int ml = 58, mr = 16, mt = 16, mb = 42;
    const QRectF area(ml, mt, width() - ml - mr, height() - mt - mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    // Determine Y range by scanning the actual curve data for every model
    constexpr int SPL_SCAN = 300;
    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());

    double yMax = -1e9, yMin = 1e9;
    bool anyValid = false;
    for (const auto &m : m_models) {
        const double mp = modelPower(m);
        const double pwrOffset = mp > 0.0 ? 10.0 * std::log10(mp) : 0.0;
        if (isVented(m)) {
            if (!hasPortedData(m) || m.spl <= 0) continue;
            const double ref = portedSplRaw(m, 1000.0, mp);
            if (ref <= 0) continue;
            for (int i = 0; i <= SPL_SCAN; ++i) {
                const double f   = std::pow(10.0, lfMin + (lfMax - lfMin)*i/double(SPL_SCAN));
                const double raw = portedSplRaw(m, f, mp);
                if (raw <= 0) continue;
                const double db  = m.spl + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                if (std::isfinite(db)) { yMax = std::max(yMax, db); yMin = std::min(yMin, db); }
            }
            anyValid = true;
        } else if (isBandpass(m)) {
            const bool bp6 = isBP6(m);
            if (bp6 ? !hasBP6Data(m) : !hasBP4Data(m)) continue;
            const double ref = bandpassPeakRaw(m, mp);
            if (ref <= 0) continue;
            const double peakDb = (m.peakSpl > 0) ? m.peakSpl : 100.0;
            for (int i = 0; i <= SPL_SCAN; ++i) {
                const double f   = std::pow(10.0, lfMin + (lfMax - lfMin)*i/double(SPL_SCAN));
                const double raw = bandpassSplRaw(m, f, mp);
                if (raw <= 0) continue;
                const double db  = peakDb + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                if (std::isfinite(db) && db > -100.0) { yMax = std::max(yMax, db); yMin = std::min(yMin, db); }
            }
            anyValid = true;
        } else if (isTL(m)) {
            if (!hasLineData(m) || m.spl <= 0) continue;
            // Anchor on the cone's piston band — the total combs at high f,
            // so referencing it at a single frequency would shift the curve
            // by whatever ripple lands there.
            const double ref = lineSplRef(m);
            if (ref <= 0) continue;
            for (int i = 0; i <= SPL_SCAN; ++i) {
                const double f   = std::pow(10.0, lfMin + (lfMax - lfMin)*i/double(SPL_SCAN));
                const double raw = lineSplRaw(m, f);
                if (raw <= 0) continue;
                const double db  = m.spl + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                if (std::isfinite(db) && db > -100.0) { yMax = std::max(yMax, db); yMin = std::min(yMin, db); }
            }
            anyValid = true;
        } else {
            if (m.Fc <= 0 || m.Qtc <= 0 || m.spl <= 0) continue;
            for (int i = 0; i <= SPL_SCAN; ++i) {
                const double f   = std::pow(10.0, lfMin + (lfMax - lfMin)*i/double(SPL_SCAN));
                const double x   = f / m.Fc;
                const double xsq = x*x;
                const double d1  = 1.0 - xsq;
                const double den = d1*d1 + (x/m.Qtc)*(x/m.Qtc);
                if (den <= 0) continue;
                const double db  = m.spl + pwrOffset + hpfDb(m, f) + 10.0*std::log10(xsq*xsq/den);
                if (std::isfinite(db) && db > -200.0) { yMax = std::max(yMax, db); yMin = std::min(yMin, db); }
            }
            anyValid = true;
        }
    }
    if (!anyValid) { yMax = 100.0; yMin = 70.0; m_autoYMin.reset(); m_autoYMax.reset(); }

    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
    } else {
        // Interference extremes (TL comb peaks and nulls, port anti-resonances)
        // shift with every parameter tweak; a scale that tracks them exactly
        // bounces constantly while tuning. Stabilise it three ways:
        //  - cap the visible span so nulls can't drag the floor down,
        //  - generous 10 dB top headroom on a 5 dB grid (floor on 10 dB grid),
        //  - hysteresis: keep the previous bounds unless data would clip them
        //    or has retreated by more than 5 dB.
        yMin = std::max(yMin, yMax - 55.0);
        double wantMax = std::ceil((yMax + 10.0) / 5.0) * 5.0;
        double wantMin = std::floor((yMin -  5.0) / 10.0) * 10.0;
        if (m_autoYMax.has_value() && m_autoYMin.has_value()) {
            if (yMax <= *m_autoYMax && wantMax >= *m_autoYMax - 5.0) wantMax = *m_autoYMax;
            if (yMin >= *m_autoYMin && wantMin <= *m_autoYMin + 5.0) wantMin = *m_autoYMin;
        }
        if (wantMax - wantMin < 10.0) wantMax = wantMin + 10.0;
        m_autoYMax = wantMax; m_autoYMin = wantMin;
        yMax = wantMax; yMin = wantMin;
    }
    setShown(AxisId::Y, yMin, yMax, Kind::Level);
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, axisscale::levelStep(yMax - yMin));

    auto xPx = [&](double f) {
        return area.left() + area.width() * (std::log10(f) - lfMin) / (lfMax - lfMin);
    };
    auto yPx = [&](double db) {
        return area.top() + area.height() * (yMax - db) / (yMax - yMin);
    };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    for (double db : yTicks)
        p.drawLine(QPointF(area.left(), yPx(db)), QPointF(area.right(), yPx(db)));

    // Axis labels
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f) - 20, area.bottom() + 2, 40, 14),
                   Qt::AlignHCenter, freqLabel(f));
    }
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double db : yTicks)
        p.drawText(QRectF(0, yPx(db) - 8, area.left() - 4, 16),
                   Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(int(db)));

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter,
               QString("SPL  (dB, %1 %2 / 1 m)").arg(m_power, 0, 'g', 3).arg(m_perDriverMode ? "W/driver" : "W"));
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom() + 20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(), area.top()), QPointF(area.left(), area.bottom()));
    p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter,
                   "Add a model to see its frequency response.");
        return;
    }

    // Draw all curves (inactive first, then active on top)
    auto drawCurve = [&](const BoxModel &m, bool active) {
        constexpr int N = 500;
        const double mp = modelPower(m);
        const double pwrOffset = mp > 0.0 ? 10.0 * std::log10(mp) : 0.0;

        if (isVented(m)) {
            if (!hasPortedData(m) || m.spl <= 0) return;
            const double ref = portedSplRaw(m, 1000.0, mp);
            if (ref <= 0) return;

            // Helper: build a path from a raw-SPL function
            auto buildPortedPath = [&](auto rawFn) -> QPainterPath {
                QPainterPath path;
                bool first = true;
                for (int i = 0; i <= N; ++i) {
                    const double lf  = lfMin + (lfMax-lfMin)*i/double(N);
                    const double f   = std::pow(10.0, lf);
                    const double raw = rawFn(m, f);
                    if (raw <= 0) continue;
                    const double db  = m.spl + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                    const QPointF pt(xPx(f), yPx(db));
                    if (first) { path.moveTo(pt); first = false; }
                    else       { path.lineTo(pt); }
                }
                return path;
            };

            // Total — solid, full weight
            {
                QPainterPath path = buildPortedPath([mp](const BoxModel &mm, double ff){ return portedSplRaw(mm, ff, mp); });
                QColor c = m.color; if (!active) c.setAlpha(100);
                p.setPen(QPen(c, lw(active ? 3.0 : 1.8), Qt::SolidLine));
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
            }
            // Cone contribution — dashed
            {
                QPainterPath path = buildPortedPath([mp](const BoxModel &mm, double ff){ return portedConeSplRaw(mm, ff, mp); });
                QColor c = m.color; c.setAlpha(active ? 160 : 70);
                QPen pen(c, lw(active ? 1.8 : 1.2), Qt::DashLine);
                p.setPen(pen); p.setBrush(Qt::NoBrush);
                p.drawPath(path);
            }
            // Port contribution — dotted
            {
                QPainterPath path = buildPortedPath([mp](const BoxModel &mm, double ff){ return portedPortSplRaw(mm, ff, mp); });
                QColor c = m.color; c.setAlpha(active ? 160 : 70);
                QPen pen(c, lw(active ? 1.8 : 1.2), Qt::DotLine);
                p.setPen(pen); p.setBrush(Qt::NoBrush);
                p.drawPath(path);
            }
        } else if (isBandpass(m)) {
            const bool bp6 = isBP6(m);
            const double mp = modelPower(m);
            if (bp6 ? !hasBP6Data(m) : !hasBP4Data(m)) return;
            // Find raw peak; normalise so peak == m.peakSpl
            const double ref = bandpassPeakRaw(m, mp);
            if (ref <= 0) return;
            const double peakDb = (m.peakSpl > 0) ? m.peakSpl : 100.0;
            auto buildBPath = [&](auto rawFn) -> QPainterPath {
                QPainterPath path; bool first = true;
                for (int i = 0; i <= N; ++i) {
                    const double lf  = lfMin + (lfMax-lfMin)*i/double(N);
                    const double f   = std::pow(10.0, lf);
                    const double raw = rawFn(m, f);
                    if (raw <= 0) continue;
                    const double db  = peakDb + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                    const QPointF pt(xPx(f), yPx(db));
                    if (first) { path.moveTo(pt); first = false; }
                    else       { path.lineTo(pt); }
                }
                return path;
            };
            // Total
            {
                QPainterPath path = buildBPath([&](const BoxModel &mm, double ff){ return bandpassSplRaw(mm, ff, mp); });
                QColor c = m.color; if (!active) c.setAlpha(100);
                p.setPen(QPen(c, lw(active ? 3.0 : 1.8), Qt::SolidLine));
                p.setBrush(Qt::NoBrush); p.drawPath(path);
            }
            // For BP6: show individual port contributions (total = front − rear,
            // so the decomposition is meaningful).  For BP4: total == front port,
            // no useful decomposition to draw.
            if (bp6) {
                // Front port — dotted
                QPainterPath fpPath = buildBPath([&](const BoxModel &mm, double ff){ return bandpassFrontPortSplRaw(mm, ff, mp); });
                QColor cf = m.color; cf.setAlpha(active ? 160 : 70);
                p.setPen(QPen(cf, lw(active ? 1.8 : 1.2), Qt::DotLine));
                p.setBrush(Qt::NoBrush); p.drawPath(fpPath);
                // Rear port — dashed
                QPainterPath rpPath = buildBPath([&](const BoxModel &mm, double ff){ return bandpassRearPortSplRaw(mm, ff, mp); });
                QColor cr = m.color; cr.setAlpha(active ? 160 : 70);
                p.setPen(QPen(cr, lw(active ? 1.8 : 1.2), Qt::DashLine));
                p.setBrush(Qt::NoBrush); p.drawPath(rpPath);
            }
        } else if (isTL(m)) {
            if (!hasLineData(m) || m.spl <= 0) return;
            const double ref = lineSplRef(m);
            if (ref <= 0) return;
            auto buildLinePath = [&](auto rawFn) -> QPainterPath {
                QPainterPath path; bool first = true;
                for (int i = 0; i <= N; ++i) {
                    const double lf  = lfMin + (lfMax-lfMin)*i/double(N);
                    const double f   = std::pow(10.0, lf);
                    const double raw = rawFn(m, f);
                    if (raw <= 0) continue;
                    const double db  = m.spl + pwrOffset + hpfDb(m, f) + 20.0*std::log10(raw / ref);
                    if (db < -100.0) { first = true; continue; }   // break path at comb nulls
                    const QPointF pt(xPx(f), yPx(db));
                    if (first) { path.moveTo(pt); first = false; }
                    else       { path.lineTo(pt); }
                }
                return path;
            };
            // Total — solid
            {
                QPainterPath path = buildLinePath([](const BoxModel &mm, double ff){ return lineSplRaw(mm, ff); });
                QColor c = m.color; if (!active) c.setAlpha(100);
                p.setPen(QPen(c, lw(active ? 3.0 : 1.8), Qt::SolidLine));
                p.setBrush(Qt::NoBrush); p.drawPath(path);
            }
            // Cone contribution — dashed
            {
                QPainterPath path = buildLinePath([](const BoxModel &mm, double ff){ return lineConeSplRaw(mm, ff); });
                QColor c = m.color; c.setAlpha(active ? 160 : 70);
                p.setPen(QPen(c, lw(active ? 1.8 : 1.2), Qt::DashLine));
                p.setBrush(Qt::NoBrush); p.drawPath(path);
            }
            // Open-end (exit) contribution — dotted
            {
                QPainterPath path = buildLinePath([](const BoxModel &mm, double ff){ return lineExitSplRaw(mm, ff); });
                QColor c = m.color; c.setAlpha(active ? 160 : 70);
                p.setPen(QPen(c, lw(active ? 1.8 : 1.2), Qt::DotLine));
                p.setBrush(Qt::NoBrush); p.drawPath(path);
            }
        } else {
            if (m.Fc <= 0 || m.Qtc <= 0) return;
            QPainterPath curve;
            bool first = true;
            for (int i = 0; i <= N; ++i) {
                const double lf = lfMin + (lfMax-lfMin)*i/double(N);
                const double f  = std::pow(10.0, lf);
                const double x  = f / m.Fc;
                const double xsq = x*x;
                const double d1  = 1.0-xsq;
                const double den = d1*d1 + (x/m.Qtc)*(x/m.Qtc);
                if (den <= 0.0) continue;
                const double db = m.spl + pwrOffset + hpfDb(m, f) + 10.0*std::log10(xsq*xsq/den);
                const QPointF pt(xPx(f), yPx(db));
                if (first) { curve.moveTo(pt); first = false; }
                else       { curve.lineTo(pt); }
            }
            QColor c = m.color;
            if (!active) c.setAlpha(100);
            p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
            p.setBrush(Qt::NoBrush);
            p.drawPath(curve);
        }
    };

    p.setClipRect(area);
    // De-emphasised curves first, the emphasised one(s) on top — the active
    // model on screen, every model in print mode.
    for (int i = 0; i < m_models.size(); ++i)
        if (!emphasised(i)) drawCurve(m_models[i], false);
    for (int i = 0; i < m_models.size(); ++i)
        if (emphasised(i)) drawCurve(m_models[i], true);
    p.setClipping(false);


    // Key frequency markers for active model
    if (m_activeIdx >= 0 && m_activeIdx < m_models.size()) {
        const auto &am = m_models[m_activeIdx];
        // Fc marker (sealed) or fb marker (vented)
        const double markerFreq = isVented(am) ? am.fb : am.Fc;
        const QString markerLabel = isVented(am)
            ? QString("fb = %1 Hz").arg(am.fb,0,'f',1)
            : isBandpass(am)
            ? QString("front fb = %1 Hz").arg(am.Fc,0,'f',1)
            : isTL(am)
            ? QString("f¼ = %1 Hz").arg(am.Fc,0,'f',1)
            : QString("Fc = %1 Hz").arg(am.Fc,0,'f',1);
        if (markerFreq > freqLo() && markerFreq < freqHi()) {
            const double x = xPx(markerFreq);
            QColor fc_clr = am.color; fc_clr.setAlpha(180);
            p.setPen(QPen(fc_clr, 1.2, Qt::DashLine));
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
            drawMarkerLabel(p, area, x, area.top() + 4, fc_clr, markerLabel);
        }
        if (am.f3 > freqLo() && am.f3 < freqHi()) {
            const double x = xPx(am.f3);
            QColor f3_clr = am.color; f3_clr.setAlpha(140);
            p.setPen(QPen(f3_clr, 1.2, Qt::DashLine));
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
            drawMarkerLabel(p, area, x, area.top() + 22, f3_clr,
                            QString("f₋₃ = %1 Hz").arg(am.f3,0,'f',1));
        }
        for (int n = 1; n <= 2; ++n) {
            const double fPipe = n == 1 ? am.portF1H : am.portF2H;
            if (!isVented(am) || fPipe <= freqLo() || fPipe >= freqHi()) continue;
            const double x = xPx(fPipe);
            QColor pipe_clr = am.color; pipe_clr.setAlpha(110);
            p.setPen(QPen(pipe_clr, 1.0, Qt::DotLine));
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
            drawMarkerLabel(p, area, x, area.bottom() - 22, pipe_clr,
                            QString("%1 port pipe %2 Hz").arg(n == 1 ? "1st" : "2nd").arg(fPipe, 0, 'f', 0));
        }
        // Reference level: rated SPL, or the passband peak of a bandpass box.
        const double refSpl = isBandpass(am) ? am.peakSpl : am.spl;
        if (refSpl > 0) {
            QFont sf; sf.setPointSize(7); p.setFont(sf);
            QColor lnClr = am.color; lnClr.setAlpha(110);
            const double mp = modelPower(am);
            const double pwrOffset = mp > 0.0 ? 10.0 * std::log10(mp) : 0.0;

            // +3 dB line
            const double yp3 = refSpl + pwrOffset + 3.0;
            if (yp3 >= yMin && yp3 <= yMax) {
                p.setPen(QPen(lnClr, 1.0, Qt::DashLine));
                p.drawLine(QPointF(area.left(), yPx(yp3)),
                           QPointF(area.right(), yPx(yp3)));
                p.setPen(lnClr);
                p.drawText(QRectF(area.right() - 42, yPx(yp3) - 13, 40, 12),
                           Qt::AlignRight | Qt::AlignVCenter, "+3 dB");
            }

            // Reference (0 dB = rated SPL, or the bandpass peak)
            const double yRef = refSpl + pwrOffset;
            if (yRef >= yMin && yRef <= yMax) {
                p.setPen(QPen(CLR_GREY_LT(), 1.0, Qt::DashLine));
                p.drawLine(QPointF(area.left(), yPx(yRef)), QPointF(area.right(), yPx(yRef)));
                p.setPen(CLR_GREY());
                p.drawText(QRectF(area.right() - 42, yPx(yRef) - 13, 40, 12),
                           Qt::AlignRight | Qt::AlignVCenter, isBandpass(am) ? "peak" : "ref");
            }

            // −3 dB line
            const double ym3 = refSpl + pwrOffset - 3.0;
            if (ym3 >= yMin && ym3 <= yMax) {
                p.setPen(QPen(lnClr, 1.0, Qt::DashLine));
                p.drawLine(QPointF(area.left(), yPx(ym3)),
                           QPointF(area.right(), yPx(ym3)));
                p.setPen(lnClr);
                p.drawText(QRectF(area.right() - 42, yPx(ym3) + 2, 40, 12),
                           Qt::AlignRight | Qt::AlignVCenter, "−3 dB");
            }
        }
    }

    // Legend (top-right of plot area)
    {
        QVector<LegendEntry> leg;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            const bool bp = isBandpass(m);
            const bool vt = isVented(m);
            const bool tl = isTL(m);
            if (vt ? (!hasPortedData(m) || m.spl <= 0)
                : bp ? ((isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m)) || m.peakSpl <= 0)
                : tl ? (!hasLineData(m) || m.spl <= 0)
                : (m.Fc <= 0 || m.Qtc <= 0)) continue;
            const bool active = (i == m_activeIdx);
            leg.append({m.color, m.name, Qt::SolidLine, active, false});
            if (vt) {
                leg.append({m.color, "Cone", Qt::DashLine, active, true});
                leg.append({m.color, "Port", Qt::DotLine,  active, true});
            } else if (isBP6(m)) {
                leg.append({m.color, "Front port", Qt::DotLine,  active, true});
                leg.append({m.color, "Rear port",  Qt::DashLine, active, true});
            } else if (tl) {
                const bool dual = m.lineDualDriver != 0;
                leg.append({m.color, dual ? "Driver 1" : "Cone",     Qt::DashLine, active, true});
                leg.append({m.color, dual ? "Driver 2" : "Open end", Qt::DotLine,  active, true});
            }
        }
        if (m_cabin && !leg.isEmpty())
            leg.append({CLR_GREY(),
                        QString("in-cabin  f0=%1 Hz  Q=%2  %3%4 dB")
                            .arg(m_cabin->f0, 0, 'f', 0)
                            .arg(m_cabin->Q, 0, 'f', 1)
                            .arg(m_cabin->gain >= 0 ? "+" : "")
                            .arg(m_cabin->gain, 0, 'f', 0),
                        Qt::DotLine, true, true});
        if (!printMode()) drawLegend(p, area, leg);
    }

    // Cursor overlay
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        const double cf = m_cursorFreq;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            bool active = (i == m_activeIdx);
            const double mp = modelPower(m);
            const double pwrOffset = mp > 0.0 ? 10.0 * std::log10(mp) : 0.0;
            if (isVented(m)) {
                if (!hasPortedData(m) || m.spl <= 0) continue;
                const double ref = portedSplRaw(m, 1000.0, mp);
                if (ref <= 0) continue;
                // Total
                const double dbTotal = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(portedSplRaw(m, cf, mp) / ref);
                entries.append({m.color, active,
                                m.name + " (total)",
                                yPx(dbTotal), QString("%1 dB").arg(dbTotal, 0, 'f', 1)});
                // Cone
                QColor cc = m.color; cc.setAlpha(active ? 200 : 120);
                const double rawCone = portedConeSplRaw(m, cf, mp);
                if (rawCone > 0) {
                    const double dbCone = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(rawCone / ref);
                    entries.append({cc, false,
                                    "  cone",
                                    yPx(dbCone), QString("%1 dB").arg(dbCone, 0, 'f', 1)});
                }
                // Port
                const double rawPort = portedPortSplRaw(m, cf, mp);
                if (rawPort > 0) {
                    const double dbPort = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(rawPort / ref);
                    entries.append({cc, false,
                                    "  port",
                                    yPx(dbPort), QString("%1 dB").arg(dbPort, 0, 'f', 1)});
                }
            } else if (isTL(m)) {
                if (!hasLineData(m) || m.spl <= 0) continue;
                const double ref = lineSplRef(m);
                if (ref <= 0) continue;
                const double rawT = lineSplRaw(m, cf);
                if (rawT > 0) {
                    const double dbT = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(rawT / ref);
                    entries.append({m.color, active, m.name + " (total)",
                                    yPx(dbT), QString("%1 dB").arg(dbT, 0, 'f', 1)});
                }
                QColor cc = m.color; cc.setAlpha(active ? 200 : 120);
                const bool dual = m.lineDualDriver != 0;
                const double rawC = lineConeSplRaw(m, cf);
                if (rawC > 0) {
                    const double dbC = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(rawC / ref);
                    entries.append({cc, false, dual ? "  driver 1" : "  cone",
                                    yPx(dbC), QString("%1 dB").arg(dbC, 0, 'f', 1)});
                }
                const double rawE = lineExitSplRaw(m, cf);
                if (rawE > 0) {
                    const double dbE = m.spl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(rawE / ref);
                    entries.append({cc, false, dual ? "  driver 2" : "  open end",
                                    yPx(dbE), QString("%1 dB").arg(dbE, 0, 'f', 1)});
                }
            } else if (isBandpass(m)) {
                if ((isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m)) || m.peakSpl <= 0) continue;
                const double ref = bandpassPeakRaw(m, mp), raw = bandpassSplRaw(m, cf, mp);
                if (ref <= 0 || raw <= 0) continue;
                const double db = m.peakSpl + pwrOffset + hpfDb(m, cf) + 20.0*std::log10(raw / ref);
                entries.append({m.color, active, m.name,
                                yPx(db), QString("%1 dB").arg(db, 0, 'f', 1)});
            } else {
                if (m.Fc <= 0 || m.Qtc <= 0 || m.spl <= 0) continue;
                const double x   = cf / m.Fc;
                const double xsq = x*x;
                const double d1  = 1.0 - xsq;
                const double den = d1*d1 + (x/m.Qtc)*(x/m.Qtc);
                if (den <= 0) continue;
                const double db = m.spl + pwrOffset + hpfDb(m, cf) + 10.0*std::log10(xsq*xsq/den);
                entries.append({m.color, active, m.name,
                                yPx(db), QString("%1 dB").arg(db, 0, 'f', 1)});
            }
        }
        drawCursorOverlay(p, area, xPx(cf), cf, entries);
    }
}

// ════════════════════════════════════════════════════════════════════
//  GroupDelayPlot
// ════════════════════════════════════════════════════════════════════
GroupDelayPlot::GroupDelayPlot(QWidget *parent) : PlotBase(280, 1.0, parent) {}


void GroupDelayPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    const int ml = 58, mr = 16, mt = 16, mb = 42;
    const QRectF area(ml, mt, width()-ml-mr, height()-mt-mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    // Y range: scan the full frequency range to find the true peak group delay
    double yMax = 10.0;
    bool anyValid = false;
    {
        constexpr int GD_SCAN = 200;
        const double lfLo = std::log10(F_MIN), lfHi = std::log10(F_MAX);
        for (const auto &m : m_models) {
            if (isVented(m)) {
                if (!hasPortedData(m)) continue;
                for (int i = 0; i <= GD_SCAN; ++i) {
                    const double f  = std::pow(10.0, lfLo + (lfHi-lfLo)*i/double(GD_SCAN));
                    const double gd = portedGroupDelay(m, f, 0.0 /* linear limit */) + hpfGroupDelayMs(m, f);
                    if (std::isfinite(gd) && gd > 0) yMax = std::max(yMax, gd);
                }
                anyValid = true;
            } else if (isBandpass(m)) {
                if (isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m)) continue;
                for (int i = 0; i <= GD_SCAN; ++i) {
                    const double f  = std::pow(10.0, lfLo + (lfHi-lfLo)*i/double(GD_SCAN));
                    const double gd = bandpassGroupDelay(m, f, 0.0 /* linear limit */) + hpfGroupDelayMs(m, f);
                    if (std::isfinite(gd) && gd > 0) yMax = std::max(yMax, gd);
                }
                anyValid = true;
            } else if (isTL(m)) {
                if (!hasLineData(m)) continue;
                for (int i = 0; i <= GD_SCAN; ++i) {
                    const double f  = std::pow(10.0, lfLo + (lfHi-lfLo)*i/double(GD_SCAN));
                    const double gd = lineGroupDelay(m, f) + hpfGroupDelayMs(m, f);
                    if (std::isfinite(gd) && gd > 0) yMax = std::max(yMax, gd);
                }
                anyValid = true;
            } else if (m.Fc > 0 && m.Qtc > 0) {
                const double peak_ms = 1000.0 / (2.0*PI*m.Fc*m.Qtc) + hpfGroupDelayMs(m, m.hpfFreq);
                yMax = std::max(yMax, peak_ms);
                anyValid = true;
            }
        }
    }
    double yMin = 0.0;
    double niceStep;
    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
        const double rawStep = (yMax - yMin) / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-9))));
        niceStep = std::ceil(rawStep / mag) * mag;
    } else {
        yMax *= 1.15;
        const double rawStep = yMax / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(rawStep)));
        niceStep = std::ceil(rawStep / mag) * mag;
        yMax = std::ceil(yMax / niceStep) * niceStep;
    }
    setShown(AxisId::Y, yMin, yMax, Kind::ZeroBased);
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, niceStep);

    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());
    auto xPx = [&](double f)  { return area.left() + area.width()*(std::log10(f)-lfMin)/(lfMax-lfMin); };
    auto yPx = [&](double ms) { return area.top()  + area.height()*(yMax-ms)/(yMax-yMin); };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    for (double ms : yTicks)
        p.drawLine(QPointF(area.left(), yPx(ms)), QPointF(area.right(), yPx(ms)));

    // Axis labels
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f)-20, area.bottom()+2, 40, 14), Qt::AlignHCenter, freqLabel(f));
    }
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double ms : yTicks)
        p.drawText(QRectF(0, yPx(ms)-8, area.left()-4, 16),
                   Qt::AlignRight|Qt::AlignVCenter, QString::number(ms, 'f', niceStep < 1.0 ? 1 : 0));

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter, "Group Delay  (ms)");
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom()+20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(), area.top()), QPointF(area.left(), area.bottom()));
    p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter, "Add a model to see group delay.");
        return;
    }

    auto drawCurve = [&](const BoxModel &m, bool active) {
        QPainterPath curve; bool first = true;
        if (isVented(m)) {
            if (!hasPortedData(m)) return;
            for (int i = 0; i <= 500; ++i) {
                const double lf = lfMin + (lfMax-lfMin)*i/500.0;
                const double f  = std::pow(10.0, lf);
                const double gd = portedGroupDelay(m, f, 0.0 /* linear limit */) + hpfGroupDelayMs(m, f);
                if (gd < 0 || gd > yMax*2) continue;
                const QPointF pt(xPx(f), yPx(gd));
                if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
            }
        } else if (isBandpass(m)) {
            if (isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m)) return;
            for (int i = 0; i <= 500; ++i) {
                const double lf = lfMin + (lfMax-lfMin)*i/500.0;
                const double f  = std::pow(10.0, lf);
                const double gd = bandpassGroupDelay(m, f, 0.0 /* linear limit */) + hpfGroupDelayMs(m, f);
                if (gd < 0 || gd > yMax*2) continue;
                const QPointF pt(xPx(f), yPx(gd));
                if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
            }
        } else if (isTL(m)) {
            if (!hasLineData(m)) return;
            for (int i = 0; i <= 500; ++i) {
                const double lf = lfMin + (lfMax-lfMin)*i/500.0;
                const double f  = std::pow(10.0, lf);
                const double gd = lineGroupDelay(m, f) + hpfGroupDelayMs(m, f);
                if (gd < 0 || gd > yMax*2) continue;
                const QPointF pt(xPx(f), yPx(gd));
                if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
            }
        } else {
            if (m.Fc <= 0 || m.Qtc <= 0) return;
            const double wc = 2.0*PI*m.Fc;
            for (int i = 0; i <= 500; ++i) {
                const double lf = lfMin + (lfMax-lfMin)*i/500.0;
                const double f  = std::pow(10.0, lf);
                const double x  = f/m.Fc;
                const double x2 = x*x;
                const double den = (x/m.Qtc)*(x/m.Qtc) + (1.0-x2)*(1.0-x2);
                if (den <= 0) continue;
                const double gd = 1000.0/wc * (1.0/m.Qtc) * (1.0+x2)/den + hpfGroupDelayMs(m, f);
                if (gd < 0 || gd > yMax*2) continue;
                const QPointF pt(xPx(f), yPx(gd));
                if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
            }
        }
        QColor c = m.color; if (!active) c.setAlpha(100);
        p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
        p.setBrush(Qt::NoBrush);
        p.drawPath(curve);
    };

    p.setClipRect(area);
    for (int i = 0; i < m_models.size(); ++i)
        if (!emphasised(i)) drawCurve(m_models[i], false);
    for (int i = 0; i < m_models.size(); ++i)
        if (emphasised(i)) drawCurve(m_models[i], true);
    p.setClipping(false);

    // Legend
    {
        QVector<LegendEntry> leg;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            if (isVented(m) ? !hasPortedData(m)
                : isBandpass(m) ? (isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m))
                : (m.Fc <= 0 || m.Qtc <= 0)) continue;
            leg.append({m.color, m.name, Qt::SolidLine, i == m_activeIdx, false});
        }
        if (!printMode()) drawLegend(p, area, leg);
    }

    // Cursor overlay
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        const double cf = m_cursorFreq;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            double gd;
            if (isVented(m)) {
                if (!hasPortedData(m)) continue;
                gd = portedGroupDelay(m, cf, 0.0 /* linear limit */) + hpfGroupDelayMs(m, cf);
            } else if (isBandpass(m)) {
                if (isBP6(m) ? !hasBP6Data(m) : !hasBP4Data(m)) continue;
                gd = bandpassGroupDelay(m, cf, 0.0 /* linear limit */) + hpfGroupDelayMs(m, cf);
            } else {
                if (m.Fc <= 0 || m.Qtc <= 0) continue;
                const double x  = cf/m.Fc;
                const double x2 = x*x;
                const double den = (x/m.Qtc)*(x/m.Qtc) + (1.0-x2)*(1.0-x2);
                if (den <= 0) continue;
                gd = 1000.0/(2.0*PI*m.Fc) * (1.0/m.Qtc) * (1.0+x2)/den + hpfGroupDelayMs(m, cf);
            }
            if (gd < 0) continue;
            entries.append({m.color, i == m_activeIdx, m.name,
                            yPx(gd), QString("%1 ms").arg(gd, 0, 'f', 2)});
        }
        drawCursorOverlay(p, area, xPx(cf), cf, entries);
    }
}

// ════════════════════════════════════════════════════════════════════
//  VoltagePlot
// ════════════════════════════════════════════════════════════════════
VoltagePlot::VoltagePlot(QWidget *parent) : PlotBase(280, 1.0, parent) {}



void VoltagePlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    // Impedance alone (print): it takes the left axis and the right-hand
    // scales disappear. All three (screen): wide right margin, because two
    // scales live there (Current inner, Impedance outer).
    const bool onlyZ = m_traces == Traces::Impedance;
    const int ml = 58, mr = onlyZ ? 16 : 88, mt = 16, mb = 42;
    const QRectF area(ml, mt, width()-ml-mr, height()-mt-mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());

    // The curves show what ONE amp delivers. In Separate mode each driver runs
    // on its own amp, so that is 1/N of the total power; the impedance is
    // still evaluated at the TOTAL power, which is what sets the solve's
    // operating point (port compression).
    auto ampShare = [](const BoxModel &m) { return 1.0 / ampChannels(m); };

    // Y ranges: scan all models for V (left axis), I (inner right axis)
    // and |Z| (outer right axis).
    double yMax = 5.0;
    double iMax = 0.5;
    double zMax = 10.0;
    bool anyValid = false;
    for (const auto &m : m_models) {
        if (!hasSystemZData(m)) continue;
        anyValid = true;
        const double mp = modelPower(m);
        for (int i = 0; i <= 60; ++i) {
            const double lf = lfMin + (lfMax-lfMin)*i/60.0;
            const double f  = std::pow(10.0, lf);
            const double mtf = mp * hpfPowerScale(m, f);          // total
            const double Z  = systemImpedance(m, f, mtf);
            const double mpf = mtf * ampShare(m);                 // one amp
            const double V  = std::sqrt(mpf * Z);
            const double I  = Z > 0 ? std::sqrt(mpf / Z) : 0.0;
            yMax = std::max(yMax, V);
            iMax = std::max(iMax, I);
            if (std::isfinite(Z)) zMax = std::max(zMax, Z);
        }
    }
    double yMin = 0.0;
    double iMin = 0.0;
    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
    } else {
        yMax = std::ceil(yMax * 1.1 / 5.0) * 5.0;
    }
    iMax = std::ceil(iMax * 1.1 * 4.0) / 4.0;  // round to 0.25 A
    if (iMax < 0.5) iMax = 0.5;
    zMax = std::ceil(zMax * 1.1 / 5.0) * 5.0;  // round to 5 Ω
    if (m_y2) { iMin = m_y2->lo; iMax = m_y2->hi; }
    double zMin = 0.0;
    if (m_y3) { zMin = m_y3->lo; zMax = m_y3->hi; }
    // Impedance alone is read on the left axis: give it that axis' range, so
    // yPx() and zPx() coincide and the grid below is in ohms.
    if (onlyZ) { yMin = zMin; yMax = zMax; }
    setShown(AxisId::Y, yMin, yMax, Kind::ZeroBased);
    if (!onlyZ) {
        setShown(AxisId::Y2, iMin, iMax, Kind::ZeroBased);
        setShown(AxisId::Y3, zMin, zMax, Kind::ZeroBased);
    }

    auto xPx = [&](double f) { return area.left() + area.width()*(std::log10(f)-lfMin)/(lfMax-lfMin); };
    auto yPx = [&](double v) { return area.top()  + area.height()*(yMax-v)/(yMax-yMin); };
    auto iPx = [&](double i) { return area.top()  + area.height()*(iMax-i)/(iMax-iMin); };
    auto zPx = [&](double z) { return area.top()  + area.height()*(zMax-z)/(zMax-zMin); };

    auto fmtI = [](double a) -> QString {
        return a < 1.0 ? QString::number(a, 'f', 2)
             : a < 10.0 ? QString::number(a, 'f', 1)
                        : QString::number(qRound(a));
    };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    const double yStep = yMax > 200 ? axisscale::niceStep(yMax, 10)
                       : (onlyZ && yMax > 100) ? 25.0
                       : yMax > 50 ? 10.0 : yMax > 20 ? 5.0 : yMax > 5 ? 2.0 : 1.0;
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, yStep);
    for (double v : yTicks)
        p.drawLine(QPointF(area.left(), yPx(v)), QPointF(area.right(), yPx(v)));

    // Left axis labels — Voltage
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f)-20, area.bottom()+2, 40, 14), Qt::AlignHCenter, freqLabel(f));
    }
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double v : yTicks)
        p.drawText(QRectF(0, yPx(v)-8, area.left()-4, 16),
                   Qt::AlignRight|Qt::AlignVCenter, QString::number(int(v)));

    if (!onlyZ) {
        // Inner right scale — Current (A) at convenient tick steps.
        const double iStep = iMax > 50 ? 10.0 : iMax > 20 ? 5.0 : iMax > 8 ? 2.0 : iMax > 4 ? 1.0
                           : iMax > 2 ? 0.5 : iMax > 1 ? 0.25 : 0.1;
        p.setPen(axisInk(AxisId::Y2, CLR_GREY()));
        for (double a : axisscale::ticks(iMin, iMax, iStep)) {
            p.drawText(QRectF(area.right()+4, iPx(a)-8, 26, 16),
                       Qt::AlignLeft|Qt::AlignVCenter, fmtI(a));
        }

        // Outer right scale — Impedance (Ω), read against the dotted curves.
        const double zStep = zMax > 100 ? 25.0 : zMax > 50 ? 10.0
                           : zMax > 20  ?  5.0 : 2.0;
        p.setPen(axisInk(AxisId::Y3, CLR_GREY()));
        for (double z : axisscale::ticks(zMin, zMax, zStep)) {
            p.drawText(QRectF(area.right()+34, zPx(z)-8, 24, 16),
                       Qt::AlignLeft|Qt::AlignVCenter, QString::number(int(z)));
        }
    }

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter, onlyZ ? "Impedance  (Ω)" : "Voltage  (V RMS)");
    p.restore();

    // Right axis title — both right-hand scales in one line
    if (!onlyZ) {
        p.save();
        p.translate(width()-12, area.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
                   Qt::AlignCenter, "Current  (A RMS)   ·   Impedance  (Ω)");
        p.restore();
    }

    p.drawText(QRectF(area.left(), area.bottom()+20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes — left, bottom, and right
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(),  area.top()),    QPointF(area.left(),  area.bottom()));
    p.drawLine(QPointF(area.left(),  area.bottom()), QPointF(area.right(), area.bottom()));
    if (!onlyZ)
        p.drawLine(QPointF(area.right(), area.top()),    QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter,
                   "Set Rₑ, BL, mms, and Qms to see voltage, current and impedance.");
        return;
    }

    // Rₑ floor for the active model — the DC resistance the amp sees
    // (wiring-scaled); the dotted impedance curve approaches it.
    if (m_activeIdx >= 0 && m_activeIdx < m_models.size()) {
        const auto &am = m_models[m_activeIdx];
        if (hasSystemZData(am)) {
            double scale = std::max(1, am.numDrivers);
            if      (am.wiringMode == BoxModel::WiringMode::Parallel)
                scale = 1.0 / std::max(1, am.numDrivers);
            else if (am.wiringMode == BoxModel::WiringMode::Separate)
                scale = 1.0;
            const double reFloor = am.Re * scale;
            if (reFloor > 0 && reFloor < zMax) {
                p.setPen(QPen(CLR_GREY_LT(), 1.0, Qt::DotLine));
                p.drawLine(QPointF(area.left(),  zPx(reFloor)),
                           QPointF(area.right(), zPx(reFloor)));
                p.setPen(CLR_GREY());
                QFont rf; rf.setPointSize(7); p.setFont(rf);
                p.drawText(QRectF(area.right()-42, zPx(reFloor)-13, 40, 12),
                           Qt::AlignRight|Qt::AlignVCenter, "Rₑ");
                p.setFont(small);
            }
        }
    }

    auto drawCurve = [&](const BoxModel &m, bool active) {
        if (!hasSystemZData(m)) return;
        const double mp = modelPower(m);
        QPainterPath vPath, iPath, zPath;
        bool vFirst = true, iFirst = true, zFirst = true;
        for (int i = 0; i <= 500; ++i) {
            const double lf = lfMin + (lfMax-lfMin)*i/500.0;
            const double f  = std::pow(10.0, lf);
            const double mtf = mp * hpfPowerScale(m, f);          // total
            const double Z  = systemImpedance(m, f, mtf);
            if (Z <= 0) continue;
            const double mpf = mtf * ampShare(m);                 // one amp
            const double V  = std::sqrt(mpf * Z);
            const double I  = std::sqrt(mpf / Z);
            if (V <= yMax * 1.5) {
                const QPointF pt(xPx(f), yPx(V));
                if (vFirst) { vPath.moveTo(pt); vFirst = false; } else vPath.lineTo(pt);
            }
            if (I <= iMax * 1.5) {
                const QPointF pt(xPx(f), iPx(I));
                if (iFirst) { iPath.moveTo(pt); iFirst = false; } else iPath.lineTo(pt);
            }
            if (Z <= zMax * 1.5) {
                const QPointF pt(xPx(f), zPx(Z));
                if (zFirst) { zPath.moveTo(pt); zFirst = false; } else zPath.lineTo(pt);
            }
        }
        QColor c = m.color; if (!active) c.setAlpha(100);
        p.setBrush(Qt::NoBrush);
        // Voltage — solid
        if (!onlyZ) {
            p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
            p.drawPath(vPath);
        }
        // Current — dashed, slightly thinner
        if (!onlyZ) {
            p.setPen(QPen(c, lw(active ? 2.0 : 1.2), Qt::DashLine));
            p.drawPath(iPath);
        }
        // Impedance — dotted on the outer right scale; solid when it is the
        // only quantity drawn.
        if (onlyZ) {
            p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
            p.drawPath(zPath);
        } else {
            QColor cz = m.color; cz.setAlpha(active ? 170 : 70);
            p.setPen(QPen(cz, lw(active ? 1.8 : 1.2), Qt::DotLine));
            p.drawPath(zPath);
        }
    };

    p.setClipRect(area);
    for (int i = 0; i < m_models.size(); ++i)
        if (!emphasised(i)) drawCurve(m_models[i], false);
    for (int i = 0; i < m_models.size(); ++i)
        if (emphasised(i)) drawCurve(m_models[i], true);
    p.setClipping(false);

    // Legend — left-anchored (curves crowd the top-right), with a key for
    // the two line styles sharing each model colour.
    {
        QVector<LegendEntry> leg;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            if (!hasSystemZData(m)) continue;
            leg.append({m.color, m.name, Qt::SolidLine, i == m_activeIdx, false});
        }
        if (!leg.isEmpty()) {
            leg.append({CLR_GREY(), "Voltage (left axis)",     Qt::SolidLine, true, true});
            leg.append({CLR_GREY(), "Current (inner right)",   Qt::DashLine,  true, true});
            leg.append({CLR_GREY(), "Impedance (outer right)", Qt::DotLine,   true, true});
        }
        if (!printMode()) drawLegend(p, area, leg, /*anchorRight=*/false);
    }

    // Cursor overlay
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            if (!hasSystemZData(m)) continue;
            const double mtf = modelPower(m) * hpfPowerScale(m, m_cursorFreq);   // total
            const double Z = systemImpedance(m, m_cursorFreq, mtf);
            if (Z <= 0) continue;
            const double mpf = mtf * ampShare(m);                                // one amp
            const double V = std::sqrt(mpf * Z);
            const double I = std::sqrt(mpf / Z);
            const QString zStr = Z < 10.0 ? QString::number(Z, 'f', 1)
                                          : QString::number(qRound(Z));
            entries.append({m.color, i == m_activeIdx, m.name,
                            yPx(V),
                            QString("%1 V  |  %2 A  |  %3 \u03a9")
                                .arg(V, 0, 'f', 2).arg(I, 0, 'f', 2).arg(zStr)});
        }
        drawCursorOverlay(p, area, xPx(m_cursorFreq), m_cursorFreq, entries);
    }
}


// ════════════════════════════════════════════════════════════════════
//  ExcursionPlot
// ════════════════════════════════════════════════════════════════════
ExcursionPlot::ExcursionPlot(QWidget *parent) : PlotBase(280, 1.0, parent) {}



void ExcursionPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    const int ml = 58, mr = 16, mt = 16, mb = 42;
    const QRectF area(ml, mt, width()-ml-mr, height()-mt-mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());

    // Y range: scan all models
    double yMax = 1.0;
    bool anyValid = false;
    for (const auto &m : m_models) {
        if (!hasExcursionData(m)) continue;
        anyValid = true;
        const double mp = modelPower(m);
        for (int i = 0; i <= 80; ++i) {
            const double f  = std::pow(10.0, lfMin + (lfMax-lfMin)*i/80.0);
            const double x  = coneDisplacement_mm(m, f, mp * hpfPowerScale(m, f));
            if (std::isfinite(x)) yMax = std::max(yMax, x);
        }
        if (m.xmax_mm > 0) yMax = std::max(yMax, m.xmax_mm);
        if (m.xlim_mm > 0) yMax = std::max(yMax, m.xlim_mm);
    }
    double yMin = 0.0;
    double niceStep;
    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
        const double rawStep = (yMax - yMin) / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-9))));
        niceStep = std::ceil(rawStep / mag) * mag;
    } else {
        yMax = std::ceil(yMax * 1.15 / 1.0) * 1.0;
        if (yMax < 1.0) yMax = 1.0;
        const double rawStep = yMax / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-9))));
        niceStep = std::ceil(rawStep / mag) * mag;
        yMax = std::ceil(yMax / niceStep) * niceStep;
    }
    setShown(AxisId::Y, yMin, yMax, Kind::ZeroBased);
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, niceStep);

    auto xPx = [&](double f) { return area.left() + area.width()*(std::log10(f)-lfMin)/(lfMax-lfMin); };
    auto yPx = [&](double x) { return area.top()  + area.height()*(yMax-x)/(yMax-yMin); };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    for (double v : yTicks)
        p.drawLine(QPointF(area.left(), yPx(v)), QPointF(area.right(), yPx(v)));

    // Axis labels
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f)-20, area.bottom()+2, 40, 14), Qt::AlignHCenter, freqLabel(f));
    }
    // Y label: show 1 decimal if step < 1, else integer
    const bool showDec = niceStep < 1.0;
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double v : yTicks) {
        const QString lbl = showDec ? QString::number(v, 'f', 1) : QString::number(int(std::round(v)));
        p.drawText(QRectF(0, yPx(v)-8, area.left()-4, 16),
                   Qt::AlignRight|Qt::AlignVCenter, lbl);
    }

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter, "Cone Displacement  (mm peak)");
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom()+20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(), area.top()),    QPointF(area.left(),  area.bottom()));
    p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter,
                   "Set Rₑ, BL, mms, Qms, and Fc to see cone excursion.");
        return;
    }

    // Xmax / Xlim reference lines (dashed and dotted, per model)
    for (const auto &m : m_models) {
        if (!hasExcursionData(m)) continue;
        QColor c = m.color; c.setAlpha(130);
        p.setBrush(Qt::NoBrush);
        if (m.xmax_mm > 0 && m.xmax_mm <= yMax) {
            p.setPen(QPen(c, 1.2, Qt::DashLine));
            p.drawLine(QPointF(area.left(), yPx(m.xmax_mm)),
                       QPointF(area.right(), yPx(m.xmax_mm)));
        }
        if (m.xlim_mm > 0 && m.xlim_mm <= yMax) {
            p.setPen(QPen(c, 1.2, Qt::DotLine));
            p.drawLine(QPointF(area.left(), yPx(m.xlim_mm)),
                       QPointF(area.right(), yPx(m.xlim_mm)));
        }
    }

    // Curves
    auto drawCurve = [&](const BoxModel &m, bool active) {
        if (!hasExcursionData(m)) return;
        const double mp = modelPower(m);
        QPainterPath curve; bool first = true;
        for (int i = 0; i <= 500; ++i) {
            const double f = std::pow(10.0, lfMin + (lfMax-lfMin)*i/500.0);
            const double x = coneDisplacement_mm(m, f, mp * hpfPowerScale(m, f));
            if (!std::isfinite(x) || x > yMax * 1.5) continue;
            const QPointF pt(xPx(f), yPx(x));
            if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
        }
        QColor c = m.color; if (!active) c.setAlpha(100);
        p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
        p.setBrush(Qt::NoBrush);
        p.drawPath(curve);
    };

    p.setClipRect(area);
    for (int i = 0; i < m_models.size(); ++i)
        if (!emphasised(i)) drawCurve(m_models[i], false);
    for (int i = 0; i < m_models.size(); ++i)
        if (emphasised(i)) drawCurve(m_models[i], true);
    p.setClipping(false);

    // Legend
    {
        QVector<LegendEntry> leg;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            if (!hasExcursionData(m)) continue;
            const bool active = (i == m_activeIdx);
            leg.append({m.color, m.name, Qt::SolidLine, active, false});
            if (m.xmax_mm > 0)
                leg.append({m.color, QString("Xmax %1 mm").arg(m.xmax_mm, 0, 'f', 1),
                            Qt::DashLine, active, true});
            if (m.xlim_mm > 0)
                leg.append({m.color, QString("Xlim %1 mm").arg(m.xlim_mm, 0, 'f', 1),
                            Qt::DotLine, active, true});
        }
        if (!printMode()) drawLegend(p, area, leg);
    }

    // Cursor overlay
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        for (int i = 0; i < m_models.size(); ++i) {
            const auto &m = m_models[i];
            if (!hasExcursionData(m)) continue;
            const double x = coneDisplacement_mm(m, m_cursorFreq, modelPower(m) * hpfPowerScale(m, m_cursorFreq));
            if (!std::isfinite(x)) continue;
            QString valStr = QString("%1 mm").arg(x, 0, 'f', 2);
            if (m.xmax_mm > 0 && x > 0)
                valStr += QString("  (%1% Xmax)").arg(x / m.xmax_mm * 100.0, 0, 'f', 0);
            if (m.xlim_mm > 0 && x > 0)
                valStr += QString("  (%1% Xlim)").arg(x / m.xlim_mm * 100.0, 0, 'f', 0);
            entries.append({m.color, i == m_activeIdx, m.name, yPx(x), valStr});
        }
        drawCursorOverlay(p, area, xPx(m_cursorFreq), m_cursorFreq, entries);
    }
}


// ════════════════════════════════════════════════════════════════════
//  PortVelocityPlot
// ════════════════════════════════════════════════════════════════════


PortVelocityPlot::PortVelocityPlot(QWidget *parent) : PlotBase(280, 100.0, parent) {}


// One drawable velocity curve. A vented model yields one; a BP6 yields two
// (front + rear). Kept as a plain enum dispatch — no std::function in the draw loop.
enum class PVKind { Vented, BPFront, BPRear };

static bool pvHasData(const BoxModel &m, PVKind k)
{
    switch (k) {
        case PVKind::Vented:  return hasPortVelocityData(m);
        case PVKind::BPFront: return hasBandpassPortVelocityData(m, true);
        case PVKind::BPRear:  return hasBandpassPortVelocityData(m, false);
    }
    return false;
}

static double pvVelocity(const BoxModel &m, double f, double power, PVKind k)
{
    switch (k) {
        case PVKind::Vented:  return portAirVelocity(m, f, power);
        case PVKind::BPFront: return bandpassPortVelocity(m, f, power, true);
        case PVKind::BPRear:  return bandpassPortVelocity(m, f, power, false);
    }
    return 0.0;
}

static int pvFlare(const BoxModel &m, PVKind k)
{
    switch (k) {
        case PVKind::BPFront: return frontChamberPort(m).flare;
        case PVKind::BPRear:  return m.portFlare;
        case PVKind::Vented:  return m.portFlare;
    }
    return m.portFlare;
}

struct PVCurve { int modelIdx; PVKind kind; QString suffix; Qt::PenStyle style; };

// Build the list of velocity curves a model contributes (0, 1, or 2).
static QVector<PVCurve> pvCurvesFor(const BoxModel &m, int idx)
{
    QVector<PVCurve> out;
    if (m.encType == BoxModel::EncType::Vented) {
        if (pvHasData(m, PVKind::Vented)) out.push_back({idx, PVKind::Vented, "", Qt::SolidLine});
    } else if (m.encType == BoxModel::EncType::Bandpass4
            || m.encType == BoxModel::EncType::Bandpass6) {
        // BP4 has only a front port (rear chamber sealed): hasBandpassPortVelocityData(m,false)
        // returns false for BP4, so BP4 naturally yields a single front curve; BP6 yields both.
        if (pvHasData(m, PVKind::BPFront)) out.push_back({idx, PVKind::BPFront, " (front)", Qt::SolidLine});
        if (pvHasData(m, PVKind::BPRear))  out.push_back({idx, PVKind::BPRear,  " (rear)",  Qt::DashLine});
    }
    return out;
}

void PortVelocityPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    const int ml = 58, mr = 16, mt = 16, mb = 42;
    const QRectF area(ml, mt, width()-ml-mr, height()-mt-mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());

    // Y range: scan all curves
    QVector<PVCurve> curves;
    for (int i = 0; i < m_models.size(); ++i)
        curves += pvCurvesFor(m_models[i], i);

    double yMax = 1.0;
    bool anyValid = !curves.isEmpty();
    for (const auto &cv : curves) {
        const BoxModel &m = m_models[cv.modelIdx];
        const double mp = modelPower(m);
        for (int i = 0; i <= 80; ++i) {
            const double f = std::pow(10.0, lfMin + (lfMax-lfMin)*i/80.0);
            const double v = pvVelocity(m, f, mp * hpfPowerScale(m, f), cv.kind);
            if (std::isfinite(v)) yMax = std::max(yMax, v);
        }
    }

    double yMin = 0.0;
    double niceStep;
    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
        const double rawStep = (yMax - yMin) / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-9))));
        niceStep = std::ceil(rawStep / mag) * mag;
    } else {
        yMax *= 1.15;
        if (yMax < 1.0) yMax = 1.0;
        const double rawStep = yMax / 5.0;
        const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-9))));
        niceStep = std::ceil(rawStep / mag) * mag;
        yMax = std::ceil(yMax / niceStep) * niceStep;
    }
    setShown(AxisId::Y, yMin, yMax, Kind::ZeroBased);
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, niceStep);

    auto xPx = [&](double f) { return area.left() + area.width()*(std::log10(f)-lfMin)/(lfMax-lfMin); };
    auto yPx = [&](double v) { return area.top()  + area.height()*(yMax-v)/(yMax-yMin); };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    const bool showDec = niceStep < 1.0;
    for (double v : yTicks)
        p.drawLine(QPointF(area.left(), yPx(v)), QPointF(area.right(), yPx(v)));

    // Axis labels
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f)-20, area.bottom()+2, 40, 14), Qt::AlignHCenter, freqLabel(f));
    }
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double v : yTicks) {
        const QString lbl = showDec ? QString::number(v,'f',1) : QString::number(int(std::round(v)));
        p.drawText(QRectF(0, yPx(v)-8, area.left()-4, 16),
                   Qt::AlignRight|Qt::AlignVCenter, lbl);
    }

    // Per-port chuffing limit line(s) for the emphasised model(s) — the active
    // one on screen, all of them in print mode. A BP6 with different front/rear
    // flares shows two; equal flares (and vented/BP4) collapse to one.
    {
        QVector<double> limits;
        for (const auto &cv : curves) {
            if (!emphasised(cv.modelIdx)) continue;
            const double lim = chuffLimit(pvFlare(m_models[cv.modelIdx], cv.kind));
            if (!limits.contains(lim)) limits.push_back(lim);
        }
        for (double lim : limits) {
            if (lim < yMin || lim > yMax) continue;
            p.setPen(QPen(Theme::instance().statusError(), 1.0, Qt::DashLine));
            p.drawLine(QPointF(area.left(), yPx(lim)), QPointF(area.right(), yPx(lim)));
            QFont rf; rf.setPointSize(7); p.setFont(rf);
            p.setPen(Theme::instance().statusError());
            p.drawText(QRectF(area.left()+4, yPx(lim)-13, 90, 12),
                       Qt::AlignLeft|Qt::AlignVCenter,
                       QString("%1 m/s limit").arg(int(std::round(lim))));
        }
        p.setFont(small);   // the limit labels switched to 7 pt
    }

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter, "Port Air Velocity  (m/s peak)");
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom()+20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(), area.top()),    QPointF(area.left(),  area.bottom()));
    p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter, "Select a ported or bandpass enclosure to see port velocity.");
        return;
    }

    // Curves
    auto drawPV = [&](const PVCurve &cv, bool active) {
        const BoxModel &m = m_models[cv.modelIdx];
        const double mp = modelPower(m);
        QPainterPath curve; bool first = true;
        for (int i = 0; i <= 500; ++i) {
            const double f = std::pow(10.0, lfMin + (lfMax-lfMin)*i/500.0);
            const double v = pvVelocity(m, f, mp * hpfPowerScale(m, f), cv.kind);
            if (!std::isfinite(v)) continue;
            const QPointF pt(xPx(f), yPx(v));
            if (first) { curve.moveTo(pt); first = false; } else curve.lineTo(pt);
        }
        QColor c = m.color; if (!active) c.setAlpha(100);
        p.setPen(QPen(c, lw(active ? 3.0 : 1.8), cv.style));
        p.setBrush(Qt::NoBrush);
        p.drawPath(curve);
    };

    p.setClipRect(area);
    for (const auto &cv : curves)
        if (!emphasised(cv.modelIdx)) drawPV(cv, false);
    for (const auto &cv : curves)
        if (emphasised(cv.modelIdx)) drawPV(cv, true);
    p.setClipping(false);

    // Legend
    {
        QVector<LegendEntry> leg;
        for (const auto &cv : curves) {
            const BoxModel &m = m_models[cv.modelIdx];
            leg.append({m.color, m.name + cv.suffix, cv.style,
                        cv.modelIdx == m_activeIdx, false});
        }
        if (!printMode()) drawLegend(p, area, leg);
    }

    // Cursor overlay
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        for (const auto &cv : curves) {
            const BoxModel &m = m_models[cv.modelIdx];
            const double v = pvVelocity(m, m_cursorFreq, modelPower(m) * hpfPowerScale(m, m_cursorFreq), cv.kind);
            if (!std::isfinite(v)) continue;
            entries.append({m.color, cv.modelIdx == m_activeIdx, m.name + cv.suffix,
                            yPx(v), QString("%1 m/s").arg(v, 0, 'f', 2)});
        }
        drawCursorOverlay(p, area, xPx(m_cursorFreq), m_cursorFreq, entries);
    }
}



// ════════════════════════════════════════════════════════════════════
//  MaxSplPlot
// ════════════════════════════════════════════════════════════════════
MaxSplPlot::MaxSplPlot(QWidget *parent) : PlotBase(280, 1.0, parent) {}

void MaxSplPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), CLR_PAGE_BG());

    const int ml = 58, mr = 16, mt = 16, mb = 42;
    const QRectF area(ml, mt, width()-ml-mr, height()-mt-mb);
    beginArea(p, area);
    p.fillRect(area, CLR_PLOT_BG());

    const double lfMin = std::log10(freqLo());
    const double lfMax = std::log10(freqHi());

    // The max-power bisection is comparatively expensive, so each curve is
    // computed once into a point list and reused for range, draw and legend.
    constexpr int N = 200;
    struct Curve {
        int modelIdx;
        QVector<QPointF> pts;         // mechanical ceiling (Xmax/port), x = f, y = dB
        QVector<QPointF> thermalPts;  // SPL at rated RMS power — empty if Pe unknown
    };
    QVector<Curve> curves;
    double yMax = -1e9, yMin = 1e9;
    for (int mi = 0; mi < m_models.size(); ++mi) {
        const BoxModel &m = m_models[mi];
        if (!hasMaxSplData(m)) continue;
        const bool hasPe = thermalPowerLimit(m) > 0.0;
        Curve cv; cv.modelIdx = mi;
        cv.pts.reserve(N + 1);
        for (int i = 0; i <= N; ++i) {
            const double f  = std::pow(10.0, lfMin + (lfMax-lfMin)*i/double(N));
            const double db = maxSplDb(m, f, maxPowerAt(m, f));
            if (std::isfinite(db) && db >= -20.0) {
                cv.pts.append(QPointF(f, db));
                yMax = std::max(yMax, db);
                yMin = std::min(yMin, db);
            }
            if (hasPe) {
                const double dbTh = thermalSplDb(m, f);
                if (std::isfinite(dbTh) && dbTh >= -20.0) {
                    cv.thermalPts.append(QPointF(f, dbTh));
                    yMax = std::max(yMax, dbTh);
                    yMin = std::min(yMin, dbTh);
                }
            }
        }
        if (!cv.pts.isEmpty()) curves.append(cv);
    }
    const bool anyValid = !curves.isEmpty();
    if (!anyValid) { yMax = 120.0; yMin = 80.0; }

    if (m_yMin.has_value() && m_yMax.has_value()) {
        yMin = *m_yMin; yMax = *m_yMax;
    } else {
        yMax = std::ceil((yMax + 3.0) / 5.0) * 5.0;
        yMin = std::floor((yMin - 3.0) / 5.0) * 5.0;
        if (yMax - yMin < 10.0) yMax = yMin + 10.0;
    }
    setShown(AxisId::Y, yMin, yMax, Kind::Level);
    const QVector<double> yTicks = axisscale::ticks(yMin, yMax, axisscale::levelStep(yMax - yMin));

    auto xPx = [&](double f)  { return area.left() + area.width()*(std::log10(f)-lfMin)/(lfMax-lfMin); };
    auto yPx = [&](double db) { return area.top()  + area.height()*(yMax-db)/(yMax-yMin); };

    // Grid
    QFont small; small.setPointSize(8); p.setFont(small);
    p.setPen(QPen(CLR_GRID(), 1.0));
    const QVector<double> gFreqs = gridFreqs();
    for (double f : gFreqs)
        p.drawLine(QPointF(xPx(f), area.top()), QPointF(xPx(f), area.bottom()));
    for (double db : yTicks)
        p.drawLine(QPointF(area.left(), yPx(db)), QPointF(area.right(), yPx(db)));

    // Axis labels
    p.setPen(axisInk(AxisId::Freq, CLR_GREY()));
    for (double f : gFreqs) {
        p.drawText(QRectF(xPx(f)-20, area.bottom()+2, 40, 14), Qt::AlignHCenter, freqLabel(f));
    }
    p.setPen(axisInk(AxisId::Y, CLR_GREY()));
    for (double db : yTicks)
        p.drawText(QRectF(0, yPx(db)-8, area.left()-4, 16),
                   Qt::AlignRight|Qt::AlignVCenter, QString::number(int(db)));

    // Axis titles
    p.setPen(CLR_GREY_DK());
    p.save();
    p.translate(14, area.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-area.height()/2.0, -14.0, area.height(), 28.0),
               Qt::AlignCenter, "Max SPL  (dB / 1 m)");
    p.restore();
    p.drawText(QRectF(area.left(), area.bottom()+20, area.width(), 16),
               Qt::AlignHCenter, "Frequency (Hz)");

    // Axes
    p.setPen(QPen(CLR_GREY_DK(), 1.5));
    p.drawLine(QPointF(area.left(), area.top()),    QPointF(area.left(),  area.bottom()));
    p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));

    if (!anyValid) {
        p.setPen(CLR_GREY_LT());
        QFont f; f.setPointSize(12); f.setItalic(true); p.setFont(f);
        p.drawText(area, Qt::AlignCenter,
                   "Set the driver's Xmax (large-signal data) to see the SPL ceiling.");
        return;
    }

    // Curves — solid mechanical ceiling, dashed thermal (rated Pe) limit.
    // Wherever the solid curve sits above the dashed line, the box would
    // demand more than the driver's rated continuous power.
    auto buildPath = [&](const QVector<QPointF> &pts) {
        QPainterPath path; bool first = true;
        for (const auto &pt : pts) {
            const QPointF px(xPx(pt.x()), yPx(pt.y()));
            if (first) { path.moveTo(px); first = false; } else path.lineTo(px);
        }
        return path;
    };
    auto drawCurve = [&](const Curve &cv, bool active) {
        const BoxModel &m = m_models[cv.modelIdx];
        QColor c = m.color; if (!active) c.setAlpha(100);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(c, lw(active ? 3.0 : 1.8)));
        p.drawPath(buildPath(cv.pts));
        if (!cv.thermalPts.isEmpty()) {
            QColor ct = m.color; ct.setAlpha(active ? 170 : 70);
            p.setPen(QPen(ct, lw(active ? 1.8 : 1.2), Qt::DashLine));
            p.drawPath(buildPath(cv.thermalPts));
        }
    };

    p.setClipRect(area);
    for (const auto &cv : curves)
        if (!emphasised(cv.modelIdx)) drawCurve(cv, false);
    for (const auto &cv : curves)
        if (emphasised(cv.modelIdx)) drawCurve(cv, true);
    p.setClipping(false);

    // Legend
    {
        QVector<LegendEntry> leg;
        for (const auto &cv : curves) {
            const BoxModel &m = m_models[cv.modelIdx];
            const bool active = (cv.modelIdx == m_activeIdx);
            leg.append({m.color, m.name, Qt::SolidLine, active, false});
            if (!cv.thermalPts.isEmpty()) {
                const QString lbl = m.numDrivers > 1
                    ? QString("Pe %1×%2 W (thermal)")
                          .arg(m.numDrivers).arg(m.pe_W, 0, 'f', 0)
                    : QString("Pe %1 W (thermal)").arg(m.pe_W, 0, 'f', 0);
                leg.append({m.color, lbl, Qt::DashLine, active, true});
            }
        }
        if (!printMode()) drawLegend(p, area, leg);
    }

    // Cursor overlay — shows the operative ceiling, allowed power and the
    // limiter; when the rated RMS power binds before Xmax/port, the figures
    // are thermally capped and the limiter reads "Pe".
    if (m_cursorFreq > 0) {
        QVector<CursorEntry> entries;
        for (const auto &cv : curves) {
            const BoxModel &m = m_models[cv.modelIdx];
            const auto mp = maxPowerAt(m, m_cursorFreq);
            double  db  = maxSplDb(m, m_cursorFreq, mp);
            double  pwW = mp.pMax;
            QString lim = mp.limiter == MaxSplPoint::Port ? "port" : "Xmax";
            const double pTh = thermalPowerLimit(m);
            if (pTh > 0.0 && pTh < pwW) {
                const double dbTh = thermalSplDb(m, m_cursorFreq);
                if (std::isfinite(dbTh)) { db = dbTh; pwW = pTh; lim = "Pe"; }
            }
            if (!std::isfinite(db)) continue;
            const QString pw = pwW >= 100 ? QString::number(qRound(pwW))
                                          : QString::number(pwW, 'f', 1);
            entries.append({m.color, cv.modelIdx == m_activeIdx, m.name,
                            yPx(db), QString("%1 dB @ %2 W (%3)").arg(db, 0, 'f', 1)
                                     .arg(pw).arg(lim)});
        }
        drawCursorOverlay(p, area, xPx(m_cursorFreq), m_cursorFreq, entries);
    }
}

// ════════════════════════════════════════════════════════════════════
//  PlotRangeSettings
// ════════════════════════════════════════════════════════════════════
PlotRangeSettings PlotRangeSettings::load()
{
    QSettings s;
    PlotRangeSettings r;
    for (const Entry &e : entries())
        if (s.contains(e.keyMin) && s.contains(e.keyMax)) {
            r.*(e.min) = s.value(e.keyMin).toDouble();
            r.*(e.max) = s.value(e.keyMax).toDouble();
        }
    return r;
}

void PlotRangeSettings::save() const
{
    QSettings s;
    for (const Entry &e : entries()) {
        if (this->*(e.min) && this->*(e.max)) {
            s.setValue(e.keyMin, *(this->*(e.min)));
            s.setValue(e.keyMax, *(this->*(e.max)));
        } else {
            s.remove(e.keyMin);
            s.remove(e.keyMax);
        }
    }
}
