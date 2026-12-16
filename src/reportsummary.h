#pragma once
#include "effectivemodel.h"
#include "plots/modeleval.h"
#include <QString>
#include <QStringList>
#include <QVector>
#include <cmath>
#include <limits>

// ─────────────────────────────────────────────────────────────────
//  reportsummary – the per-model "what does this mean" figures and
//  plain-language findings the PDF report opens with.
//
//  Nothing here is new physics: every number comes from the same
//  functions the plots draw (modeleval.h), evaluated on the same
//  effective model (effectivemodel.h) at the same applied power, so
//  the summary can never disagree with the curves beside it.
//  Header-only and UI-free; covered by tests/reportsummary_tests.cpp.
// ─────────────────────────────────────────────────────────────────

namespace report {

/// The limit checks look from here up: below 20 Hz there is little programme
/// material, and an unfiltered vented box always runs out of travel there.
inline constexpr double kBandLo = 20.0;
inline constexpr double kBandHi = F_MAX;

struct Band { double lo = 0.0, hi = 0.0; };
struct Peak { double value = 0.0, freq = 0.0; };

/// Largest value(f) on a log sweep of [fLo, fHi].
template <typename F>
inline Peak peakOf(F value, double fLo = kBandLo, double fHi = kBandHi, int steps = 160)
{
    Peak pk;
    for (int i = 0; i <= steps; ++i) {
        const double f = fLo * std::pow(fHi / fLo, double(i) / steps);
        const double v = value(f);
        if (std::isfinite(v) && v > pk.value) { pk.value = v; pk.freq = f; }
    }
    return pk;
}

/// Smallest value(f) on a log sweep of [fLo, fHi] (value 0 if none is finite).
template <typename F>
inline Peak minOf(F value, double fLo, double fHi, int steps = 160)
{
    Peak pk; bool any = false;
    for (int i = 0; i <= steps; ++i) {
        const double f = fLo * std::pow(fHi / fLo, double(i) / steps);
        const double v = value(f);
        if (!std::isfinite(v)) continue;
        if (!any || v < pk.value) { pk.value = v; pk.freq = f; any = true; }
    }
    return pk;
}

/// Frequency bands inside [fLo, fHi] where value(f) exceeds `limit`. Band
/// edges are bisected, so they are accurate well beyond the sweep step.
template <typename F>
inline QVector<Band> bandsOver(F value, double limit,
                               double fLo = kBandLo, double fHi = kBandHi, int steps = 160)
{
    QVector<Band> out;
    auto over = [&](double f) { const double v = value(f); return std::isfinite(v) && v > limit; };
    auto edge = [&](double a, double b, bool aOver) {      // crossing between a and b
        for (int k = 0; k < 24; ++k) {
            const double mid = std::sqrt(a * b);
            (over(mid) == aOver ? a : b) = mid;
        }
        return std::sqrt(a * b);
    };
    double fPrev = fLo, start = fLo;
    bool   in = over(fLo);
    for (int i = 1; i <= steps; ++i) {
        const double f   = fLo * std::pow(fHi / fLo, double(i) / steps);
        const bool   now = over(f);
        if (now && !in)  start = edge(fPrev, f, false);
        if (!now && in)  out.push_back({ start, edge(fPrev, f, true) });
        in = now; fPrev = f;
    }
    if (in) out.push_back({ start, fHi });
    return out;
}

struct PortCheck {
    QString       label;          ///< "Port", "Front port", "Rear port"
    Peak          speed;          ///< peak air speed [m/s] and where
    double        limit = 0.0;    ///< chuffing-onset speed for this port's flare
    QVector<Band> over;           ///< where the limit is exceeded
};

struct ModelSummary {
    int     units       = 1;       ///< driver units sharing the power (pairs when isobaric)
    bool    isobaric    = false;
    double  totalPowerW = 0.0;     ///< electrical power into the whole system
    double  ampPowerW   = 0.0;     ///< share one amplifier delivers (separate wiring: per channel)
    double  passbandDb  = std::numeric_limits<double>::quiet_NaN();
    Peak    travel;                ///< peak cone travel [mm] from kBandLo up
    double  xmax = 0.0, xlim = 0.0;
    QVector<Band> overXmax, overXlim;
    QVector<PortCheck> ports;
    /// Lowest impedance one amplifier sees [Ω]. The model has no voice-coil
    /// inductance, so this is essentially the coil resistance as wired; where
    /// in the band it occurs is not meaningful and is not reported.
    Peak    zMin;
    double  ampVolts() const { return zMin.value > 0 ? std::sqrt(ampPowerW * zMin.value) : 0.0; }
    double  ampAmps()  const { return zMin.value > 0 ? std::sqrt(ampPowerW / zMin.value) : 0.0; }
    double  ratedPowerW = 0.0;     ///< thermal capacity of the whole system, 0 = unknown

    bool overPower() const { return ratedPowerW > 0.0 && totalPowerW > ratedPowerW * 1.001; }
    bool overPort()  const { for (const auto &p : ports) if (!p.over.isEmpty()) return true; return false; }
    bool anyLimitExceeded() const { return !overXmax.isEmpty() || overPort() || overPower(); }
};

/// Evaluate one model at the report's drive level. `raw` is the model as the
/// user entered it; `appliedPower` / `perDriver` mirror the on-screen control
/// (per driver: every driver unit gets that power).
inline ModelSummary summarise(const BoxModel &raw, double appliedPower, bool perDriver)
{
    const BoxModel m = effmodel::simulated(raw);
    ModelSummary s;
    s.units       = std::max(1, m.numDrivers);
    s.isobaric    = mounting::isIsobaric(raw);
    s.totalPowerW = appliedPower * (perDriver ? s.units : 1);
    s.ampPowerW   = s.totalPowerW / pp::ampChannels(m);
    s.xmax = m.xmax_mm; s.xlim = m.xlim_mm;
    s.ratedPowerW = thermalPowerLimit(m);

    // Same per-frequency power the plots use (subsonic filter included).
    auto powerAt = [&](double f) { return s.totalPowerW * hpfPowerScale(m, f); };

    const double refDb = isBandpass(m) ? m.peakSpl : m.spl;
    if (refDb > 0.0 && s.totalPowerW > 0.0)
        s.passbandDb = refDb + 10.0 * std::log10(s.totalPowerW);

    if (hasExcursionData(m) && s.totalPowerW > 0.0) {
        auto x = [&](double f) { return coneDisplacement_mm(m, f, powerAt(f)); };
        s.travel = peakOf(x);
        if (s.xmax > 0.0) s.overXmax = bandsOver(x, s.xmax);
        if (s.xlim > 0.0) s.overXlim = bandsOver(x, s.xlim);
    }

    auto addPort = [&](const QString &label, int flare, auto speedFn) {
        PortCheck pc;
        pc.label = label;
        pc.limit = pp::chuffLimit(flare);
        pc.speed = peakOf(speedFn);
        pc.over  = bandsOver(speedFn, pc.limit);
        s.ports.push_back(pc);
    };
    if (s.totalPowerW > 0.0) {
        if (isVented(m) && pp::hasPortVelocityData(m)) {
            addPort("Port", m.portFlare,
                    [&](double f) { return pp::portAirVelocity(m, f, powerAt(f)); });
        } else if (isBandpass(m)) {
            const bool bp6 = isBP6(m);
            if (pp::hasBandpassPortVelocityData(m, true))
                addPort(bp6 ? "Front port" : "Port", pp::frontChamberPort(m).flare,
                        [&](double f) { return pp::bandpassPortVelocity(m, f, powerAt(f), true); });
            if (pp::hasBandpassPortVelocityData(m, false))
                addPort("Rear port", m.portFlare,
                        [&](double f) { return pp::bandpassPortVelocity(m, f, powerAt(f), false); });
        }
    }

    if (hasSystemZData(m))
        s.zMin = minOf([&](double f) { return systemImpedance(m, f, powerAt(f)); },
                       F_MIN, F_MAX);
    return s;
}

// ── Plain-language output ─────────────────────────────────────────

inline QString hzText(double f)
{ return QString::number(f, 'f', f < 20.0 ? 1 : 0) + QStringLiteral(" Hz"); }

/// "below 31 Hz and from 47 to 62 Hz" — bands touching the sweep limits read
/// as open-ended, because the excess continues past them.
inline QString bandsText(const QVector<Band> &bands,
                         double fLo = kBandLo, double fHi = kBandHi)
{
    QStringList parts;
    for (const Band &b : bands) {
        const bool fromBottom = b.lo <= fLo * 1.001;
        const bool toTop      = b.hi >= fHi * 0.999;
        if (fromBottom && toTop) parts << QStringLiteral("across the whole range");
        else if (fromBottom)     parts << QStringLiteral("below %1").arg(hzText(b.hi));
        else if (toTop)          parts << QStringLiteral("above %1").arg(hzText(b.lo));
        else parts << QStringLiteral("from %1 to %2")
                          .arg(QString::number(b.lo, 'f', 0), hzText(b.hi));
    }
    if (parts.size() <= 1) return parts.value(0);
    const QString last = parts.takeLast();
    return parts.join(QStringLiteral(", ")) + QStringLiteral(" and ") + last;
}

/// What a reader should double-check about this model at the applied power.
/// Empty when nothing is exceeded and nothing is missing.
inline QStringList findings(const ModelSummary &s)
{
    QStringList out;
    auto num = [](double v, int d) { return QString::number(v, 'f', d); };

    if (s.travel.value > 0.0) {
        if (!s.overXmax.isEmpty()) {
            QString t = QStringLiteral("Cone travel exceeds Xmax (%1 mm) %2, peaking at %3 mm at %4.")
                .arg(num(s.xmax, 1), bandsText(s.overXmax),
                     num(s.travel.value, 1), hzText(s.travel.freq));
            if (!s.overXlim.isEmpty())
                t += QStringLiteral(" It also passes the mechanical limit Xlim (%1 mm) %2.")
                        .arg(num(s.xlim, 1), bandsText(s.overXlim));
            out << t;
        } else if (s.xmax <= 0.0) {
            out << QStringLiteral("No Xmax on record, so cone travel (peak %1 mm at %2) could not be checked.")
                       .arg(num(s.travel.value, 1), hzText(s.travel.freq));
        }
    }
    for (const PortCheck &p : s.ports)
        if (!p.over.isEmpty())
            out << QStringLiteral("%1 air speed exceeds the %2 m/s limit %3, peaking at %4 m/s at %5 "
                                  "— expect audible port noise.")
                       .arg(p.label, num(p.limit, 0), bandsText(p.over),
                            num(p.speed.value, 1), hzText(p.speed.freq));
    if (s.overPower())
        out << QStringLiteral("Applied power (%1 W) is above the rated continuous power (%2 W).")
                   .arg(num(s.totalPowerW, 0), num(s.ratedPowerW, 0));
    return out;
}

} // namespace report
