#pragma once
#include <QVector>
#include <algorithm>
#include <cmath>

// ─────────────────────────────────────────────────────────────────
//  Arithmetic behind the draggable plot scales. Pure and unit-tested:
//  no widget, no painter. Positions along an axis are fractions, t = 0 at
//  the low end and 1 at the high end. A logarithmic axis passes log10
//  values and gets log10 values back.
// ─────────────────────────────────────────────────────────────────
namespace axisscale {

struct Range { double lo = 0.0, hi = 1.0; double span() const { return hi - lo; } };

/// How a scale behaves when it is dragged.
enum class Kind {
    Level,      ///< dB: both ends free
    ZeroBased,  ///< mm, ms, m/s, V, A, Ω: the low end stays put
    LogFreq     ///< log10(Hz): both ends free
};

/// Which part of the scale follows the pointer.
enum class Grip { Low, Pan, High };

inline Grip gripAt(double t, Kind kind)
{
    if (kind == Kind::ZeroBased) return Grip::High;
    return t > 2.0 / 3.0 ? Grip::High : t < 1.0 / 3.0 ? Grip::Low : Grip::Pan;
}

/// The range after dragging from t0 to t1: the value that was under the
/// pointer stays under it. Near the fixed end that rule would need an endless
/// range, so the grab point is treated as at least 15 % away from it.
inline Range drag(Range r, double t0, double t1, Grip grip)
{
    constexpr double kMinLever = 0.15, kMinT = 0.05;
    switch (grip) {
    case Grip::Pan: {
        const double d = (t1 - t0) * r.span();
        return {r.lo - d, r.hi - d};
    }
    case Grip::High: {
        const double lever = std::max(t0, kMinLever);
        return {r.lo, r.lo + r.span() * lever / std::max(t1 + lever - t0, kMinT)};
    }
    case Grip::Low: {
        const double lever = std::max(1.0 - t0, kMinLever);
        return {r.hi - r.span() * lever / std::max(t0 - t1 + lever, kMinT), r.hi};
    }
    }
    return r;
}

/// Wheel zoom about the pointer (about the low end for a zero-based scale).
/// factor < 1 zooms in.
inline Range zoom(Range r, double t, double factor, Kind kind)
{
    const double pivot = kind == Kind::ZeroBased ? r.lo : r.lo + t * r.span();
    return {pivot - (pivot - r.lo) * factor, pivot + (r.hi - pivot) * factor};
}

/// Round a range to numbers worth reading, and keep it inside sane limits.
inline Range tidy(Range r, Kind kind)
{
    switch (kind) {
    case Kind::Level: {
        r.lo = std::round(r.lo);
        r.hi = std::round(r.hi);
        if (r.hi - r.lo < 6.0) r.hi = r.lo + 6.0;
        if (r.lo < -60.0) { r.hi += -60.0 - r.lo; r.lo = -60.0; }
        if (r.hi > 200.0) { r.lo -= r.hi - 200.0; r.hi = 200.0; }
        r.lo = std::max(r.lo, -60.0);
        return r;
    }
    case Kind::ZeroBased: {
        const double top  = std::clamp(r.hi - r.lo, 0.1, 1.0e5);
        const double step = std::pow(10.0, std::floor(std::log10(top)) - 1.0);
        r.hi = r.lo + std::round(top / step) * step;
        return r;
    }
    case Kind::LogFreq: {
        auto hz = [](double lg) {
            const double f = std::pow(10.0, lg);
            const double step = f < 100.0 ? 1.0 : f < 1000.0 ? 10.0 : 100.0;
            return std::clamp(std::round(f / step) * step, 5.0, 2000.0);
        };
        double lo = hz(r.lo), hi = hz(r.hi);
        if (hi < 2.0 * lo) {                         // at least one octave
            hi = std::min(2000.0, 2.0 * lo);
            lo = std::min(lo, hi / 2.0);
        }
        return {std::log10(lo), std::log10(hi)};
    }
    }
    return r;
}

/// 1-2-5 step giving roughly `target` intervals over `span`.
inline double niceStep(double span, int target)
{
    const double raw = std::max(span, 1e-9) / std::max(1, target);
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double n   = raw / mag;
    return (n <= 1.0 ? 1.0 : n <= 2.0 ? 2.0 : n <= 5.0 ? 5.0 : 10.0) * mag;
}

/// Grid step of a dB scale: 5 dB for the ranges autoscale produces, finer or
/// coarser only when a hand-set range needs it.
inline double levelStep(double span)
{
    return span > 90.0 ? 10.0 : span >= 25.0 ? 5.0 : span >= 10.0 ? 2.0 : 1.0;
}

/// Multiples of `step` inside [lo, hi].
inline QVector<double> ticks(double lo, double hi, double step)
{
    QVector<double> out;
    if (!(step > 0.0)) return out;
    const double eps = step * 1e-6;
    for (double n = std::ceil((lo - eps) / step); n * step <= hi + eps && out.size() < 200; n += 1.0)
        out.append(n * step);
    return out;
}

/// Grid frequencies of a logarithmic axis from lo to hi [Hz].
inline QVector<double> freqTicks(double lo, double hi)
{
    const double ratio = hi / std::max(lo, 1e-9);
    QVector<double> out;
    if (ratio < 3.0) {                               // narrow: even steps
        for (double f : ticks(lo, hi, niceStep(hi - lo, 8))) out.append(f);
        return out;
    }
    static const double wide[] = {1, 2, 3, 5, 7}, close[] = {1, 1.5, 2, 3, 4, 5, 6, 7, 8, 9};
    const bool fine = ratio < 12.0;
    for (double dec = 1.0; dec <= 1.0e4; dec *= 10.0) {
        for (int i = 0; i < (fine ? 10 : 5); ++i) {
            const double f = (fine ? close[i] : wide[i]) * dec;
            // The low end carries the axis line and the level labels; its own
            // label would collide with them, so ticks start just above it.
            if (f > lo * 1.02 && f <= hi * 1.0001) out.append(f);
        }
    }
    return out;
}

} // namespace axisscale
