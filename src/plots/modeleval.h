#pragma once
#include "plotsupport.h"
#include "portphysics.h"
#include "bandpassphysics.h"
#include "linephysics.h"
#include "filters.h"
#include <algorithm>
#include <cmath>
#include <limits>

// ─────────────────────────────────────────────────────────────────
//  modeleval – model evaluation shared by the plots: electrical
//  impedance, cone displacement, small-signal SPL and the maximum
//  power/SPL solver. Header-only and Qt-Widgets-free so it is
//  unit-testable (see tests/modeleval_tests.cpp).
// ─────────────────────────────────────────────────────────────────

// ── Subsonic filter (line-level, before the amp) ──────────────────
// Off (hpfOrder < 2) is exact unity, so models without a filter are
// bit-identical to the pre-filter behaviour.

inline filt::Cpx hpfH(const BoxModel &m, double f)
{
    return (m.hpfOrder >= 2) ? filt::butterworthHP(m.hpfOrder, m.hpfFreq, f)
                             : filt::Cpx(1.0, 0.0);
}

/// Level shift [dB] the filter applies at f.
inline double hpfDb(const BoxModel &m, double f)
{
    if (m.hpfOrder < 2) return 0.0;
    return 20.0 * std::log10(std::max(std::abs(hpfH(m, f)), 1e-12));
}

/// Power reaching the driver scales by |H|².
inline double hpfPowerScale(const BoxModel &m, double f)
{
    if (m.hpfOrder < 2) return 1.0;
    const double a = std::abs(hpfH(m, f));
    return a * a;
}

/// Group delay [ms] the filter adds.
inline double hpfGroupDelayMs(const BoxModel &m, double f)
{
    return (m.hpfOrder >= 2) ? filt::groupDelayMs(m.hpfOrder, m.hpfFreq, f) : 0.0;
}

// systemImpedance(): |Z(f)| that ONE amplifier sees — all N drivers for series
// and parallel wiring, a single driver per channel for Separate. `power` is
// the TOTAL electrical power into the system (it sets the port-compression
// state of the ported/bandpass solves; sealed/IB ignore it).
inline bool hasSystemZData(const BoxModel &m)
{
    if (isVented(m))         return pp::hasPortedData(m);
    if (isBP4(m))            return pp::hasBP4Data(m);
    if (isBP6(m))            return pp::hasBP6Data(m);
    if (isTL(m))             return pp::hasLineData(m);
    if (isIB(m)) return m.Re > 0 && m.BL > 0 && m.mms_g > 0 && m.Qms > 0 && m.Fc > 0;
    return m.Re > 0 && m.BL > 0 && m.mms_g > 0 && m.Qms > 0 && m.Fc > 0 && m.alpha > 0;
}

// Sealed / IB: mechanical resistance of ONE driver at the system resonance:
// its suspension's, plus what the stuffing of a sealed box takes out of the
// air (pp::sealedStuffingLoss; nothing for an empty box or a baffle).
inline double sealedMechResistance(const BoxModel &m)
{
    const double wc    = 2.0 * pp::PI * m.Fc;
    const double mms   = m.mms_g * 1e-3;
    const double Qms_c = m.Qms * (isIB(m) ? 1.0 : std::sqrt(m.alpha + 1.0));
    return wc * mms / Qms_c + wc * mms * pp::sealedStuffingLoss(m, m.alpha, m.Fc);
}

// Sealed / IB: |Z(f)| of ONE driver in its share of the box. Uses the
// pre-computed Fc (which already incorporates box stiffness and N*Vas), so the
// single-driver equivalent circuit is exact for every wiring mode.
inline double sealedDriverImpedance(const BoxModel &m, double f)
{
    const double wc      = 2.0 * pp::PI * m.Fc;
    const double mms     = m.mms_g * 1e-3;
    const double Cms_box = 1.0 / (wc * wc * mms);
    const double Rms_box = sealedMechResistance(m);
    const double w       = 2.0 * pp::PI * f;
    const double Zm_i    = w * mms - 1.0 / (w * Cms_box);
    const double Zm2     = Rms_box * Rms_box + Zm_i * Zm_i;
    const double Zr      = m.Re + m.BL * m.BL * Rms_box / Zm2;
    const double Zi      = -m.BL * m.BL * Zm_i / Zm2;
    return std::sqrt(Zr * Zr + Zi * Zi);
}

inline double systemImpedance(const BoxModel &m, double f, double power)
{
    if (isVented(m))   return pp::portedImpedance(m, f, power);   // portedImpedance already scales for N
    if (isBandpass(m)) return pp::bandpassImpedance(m, f, power); // bandpassImpedance scales for N
    if (isTL(m))       return pp::lineImpedance(m, f, power);     // driverScaling handles N inside
    const double N = m.numDrivers;
    if (!hasSystemZData(m)) return m.Re * N;
    // Sealed / IB: single-driver circuit, scaled by wiring mode.
    // Series: N impedances in series. Parallel: N in parallel. Separate: per-channel = single.
    double scale = N;
    if      (m.wiringMode == BoxModel::WiringMode::Parallel)  scale = 1.0 / N;
    else if (m.wiringMode == BoxModel::WiringMode::Separate)  scale = 1.0;
    return scale * sealedDriverImpedance(m, f);
}

// Displacement [mm peak] of ONE cone for a given applied power.
// `power` is the TOTAL electrical power into the whole system (the plots pass
// per-driver power × N in "Per Driver" mode), shared equally by the N drivers.
// Uses the same motional-impedance circuit as the voltage/impedance plots.
using pp::kPeakOfRms;   // the circuit yields RMS, Xmax is a peak
inline double coneDisplacement_mm(const BoxModel &m, double f, double power)
{
    if (power <= 0) return 0.0;
    const double omega = 2.0 * pp::PI * f;
    if (omega < 1e-10) return 0.0;
    if (isTL(m)) {
        if (!pp::hasLineData(m)) return 0.0;
        auto s = pp::lineSolve(m, f);          // volume velocities for 1 V input
        if (s.Zin <= 0) return 0.0;
        double v_1V = 0.0;                     // velocity of ONE cone per volt
        double V    = 0.0;                     // terminal voltage at `power`
        if (m.lineDualDriver) {
            // Dual-driver line is solved per driver: cone = Sd·v1 and
            // exit = −Sd·v2 with the single-driver Sd. Unequal offsets or a
            // reversed driver make the two cones move differently, so report
            // the harder-worked one — it is the driver that reaches Xmax first.
            const double Sd = m.Sd_cm2 * 1e-4;
            if (Sd <= 0) return 0.0;
            v_1V = std::max(std::abs(s.cone), std::abs(s.exit)) / Sd;
            V    = std::sqrt(power * s.Zin);   // one amp drives the explicit pair
        } else {
            // cone = (N·Sd)·v — divide by the same scaled area the solve used.
            const double Sd = pp::driverScaling(m).Sd;
            if (Sd <= 0) return 0.0;
            v_1V = std::abs(s.cone) / Sd;
            V    = pp::driveVoltage(m, power, s.Zin);
        }
        return kPeakOfRms * v_1V * V / omega * 1000.0;
    }

    if (isVented(m)) {
        if (!pp::hasPortedData(m)) return 0.0;
        // The solve returns cone = (N·Sd)·v for 1 V input: divide by the same
        // scaled area to get the velocity of ONE cone (dividing by a single
        // driver's Sd overstated the excursion N-fold with several drivers).
        const double Sd = pp::driverScaling(m).Sd;
        if (Sd <= 0) return 0.0;
        auto a = pp::portedAmplitudes(m, f, power);
        const double v_1V = std::abs(a.cone) / Sd;
        const double Z = pp::portedImpedance(m, f, power);
        if (Z <= 0) return 0.0;
        // |x| = |v_1V|·V / ω, with V the terminal voltage for this total power
        return kPeakOfRms * v_1V * pp::driveVoltage(m, power, Z) / omega * 1000.0;
    } else if (isBandpass(m)) {
        if (isBP6(m) ? !pp::hasBP6Data(m) : !pp::hasBP4Data(m)) return 0.0;
        const double Sd = pp::driverScaling(m).Sd;   // cone = (N·Sd)·v, as above
        if (Sd <= 0) return 0.0;
        auto a = pp::bandpassAmplitudes(m, f, power);
        const double v_1V = std::abs(a.cone) / Sd;
        const double Z = pp::bandpassImpedance(m, f, power);
        if (Z <= 0) return 0.0;
        return kPeakOfRms * v_1V * pp::driveVoltage(m, power, Z) / omega * 1000.0;
    } else {
        if (!hasSystemZData(m)) return 0.0;
        const double wc      = 2.0 * pp::PI * m.Fc;
        const double mms     = m.mms_g * 1e-3;
        const double Cms_box = 1.0 / (wc * wc * mms);
        const double Rms_box = sealedMechResistance(m);
        const double Zm_i    = omega * mms - 1.0 / (omega * Cms_box);
        const double Zm_abs  = std::sqrt(Rms_box * Rms_box + Zm_i * Zm_i);
        const double Z_drv   = sealedDriverImpedance(m, f);
        if (Z_drv <= 0 || Zm_abs <= 0) return 0.0;
        // The N drivers share the power equally, each into its own impedance,
        // whatever the wiring — so the current through ONE voice coil is
        // |I| = sqrt((P/N) / Z_driver). (Using the total current against the
        // system impedance was only right for series wiring.)
        // |x| = BL · |I| / (|Zm| · ω)
        const double N = std::max(1, m.numDrivers);
        return kPeakOfRms * m.BL * std::sqrt(power / (N * Z_drv)) / (Zm_abs * omega) * 1000.0;
    }
}

inline bool hasExcursionData(const BoxModel &m)
{
    if (isVented(m)) return pp::hasPortedData(m);
    if (isBP4(m))    return pp::hasBP4Data(m);
    if (isBP6(m))    return pp::hasBP6Data(m);
    if (isTL(m))     return pp::hasLineData(m);
    return hasSystemZData(m);
}

// ─────────────────────────────────────────────────────────────────
//  Maximum-SPL solver
// ─────────────────────────────────────────────────────────────────

/// Max-SPL needs the excursion machinery plus a known Xmax.
inline bool hasMaxSplData(const BoxModel &m)
{
    return hasExcursionData(m) && m.xmax_mm > 0.0;
}

/// Largest power [W] in [pLo, pHi] for which value(P) <= limit.
/// value must be monotonically non-decreasing in P. Returns pHi when the
/// limit is never reached, 0 when it is exceeded even at pLo.
template <typename F>
inline double solveMaxPower(F value, double limit,
                            double pLo = 1e-4, double pHi = 2e4)
{
    if (value(pHi) <= limit) return pHi;
    if (value(pLo) >  limit) return 0.0;
    for (int i = 0; i < 20; ++i) {           // log-domain bisection
        const double pm = std::sqrt(pLo * pHi);
        (value(pm) <= limit ? pLo : pHi) = pm;
    }
    return std::sqrt(pLo * pHi);
}

/// Model-specific small-signal reference amplitude (computed once per model).
struct SplContext { double ref = 0.0; };

inline SplContext makeSplContext(const BoxModel &m)
{
    SplContext c;
    if (isVented(m)) {
        if (pp::hasPortedData(m)) c.ref = pp::portedSplRaw(m, 1000.0, 0.0);
    } else if (isTL(m)) {
        // Cone piston band — same anchor the SPL plot uses (the total combs).
        if (pp::hasLineData(m)) c.ref = pp::lineSplRef(m);
    } else if (isBandpass(m)) {
        if (isBP6(m) ? pp::hasBP6Data(m) : pp::hasBP4Data(m)) {
            // Band peak at the small-signal limit (mirrors the SPL plot's scan)
            const double lfMin = std::log10(F_MIN), lfMax = std::log10(F_MAX);
            for (int i = 0; i <= 240; ++i) {
                const double f = std::pow(10.0, lfMin + (lfMax - lfMin) * i / 240.0);
                c.ref = std::max(c.ref, pp::bandpassSplRaw(m, f, 0.0));
            }
        }
    }
    return c;
}

/// Small-signal SPL [dB, 1 W / 1 m] — the same normalization the SPL plot
/// draws. NaN when the model can't produce a curve.
inline double splSmallSignalDb(const BoxModel &m, const SplContext &c, double f)
{
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    if (isVented(m)) {
        if (!pp::hasPortedData(m) || m.spl <= 0 || c.ref <= 0) return kNaN;
        const double raw = pp::portedSplRaw(m, f, 0.0);
        if (raw <= 0) return kNaN;
        return m.spl + 20.0 * std::log10(raw / c.ref);
    }
    if (isBandpass(m)) {
        if ((isBP6(m) ? !pp::hasBP6Data(m) : !pp::hasBP4Data(m)) || c.ref <= 0) return kNaN;
        const double raw = pp::bandpassSplRaw(m, f, 0.0);
        if (raw <= 0) return kNaN;
        const double peakDb = (m.peakSpl > 0) ? m.peakSpl : 100.0;
        return peakDb + 20.0 * std::log10(raw / c.ref);
    }
    if (isTL(m)) {
        if (!pp::hasLineData(m) || m.spl <= 0 || c.ref <= 0) return kNaN;
        const double raw = pp::lineSplRaw(m, f, 0.0);
        if (raw <= 0) return kNaN;
        return m.spl + 20.0 * std::log10(raw / c.ref);
    }
    // Sealed / IB: closed-form 2nd-order highpass around Fc/Qtc
    if (m.Fc <= 0 || m.Qtc <= 0 || m.spl <= 0) return kNaN;
    const double x   = f / m.Fc;
    const double xsq = x * x;
    const double d1  = 1.0 - xsq;
    const double den = d1 * d1 + (x / m.Qtc) * (x / m.Qtc);
    if (den <= 0) return kNaN;
    return m.spl + 10.0 * std::log10(xsq * xsq / den);
}

struct MaxSplPoint {
    enum Limiter { None = -1, Xmax = 0, Port = 1 };
    double  pMax    = 0.0;
    Limiter limiter = None;
};

/// Largest power at frequency f before exceeding Xmax or the port
/// chuffing limit (whichever binds first).
inline MaxSplPoint maxPowerAt(const BoxModel &m, double f)
{
    MaxSplPoint out;
    if (!hasMaxSplData(m)) return out;

    const double pX = solveMaxPower(
        [&](double P) { return coneDisplacement_mm(m, f, P); }, m.xmax_mm);

    double pV = std::numeric_limits<double>::infinity();
    if (isVented(m) && pp::hasPortVelocityData(m)) {
        pV = solveMaxPower(
            [&](double P) { return pp::portAirVelocity(m, f, P); },
            pp::chuffLimit(m.portFlare));
    } else if (isBandpass(m)) {
        if (pp::hasBandpassPortVelocityData(m, true))
            pV = solveMaxPower(
                [&](double P) { return pp::bandpassPortVelocity(m, f, P, true); },
                pp::chuffLimit(pp::frontChamberPort(m).flare));
        if (pp::hasBandpassPortVelocityData(m, false))
            pV = std::min(pV, solveMaxPower(
                [&](double P) { return pp::bandpassPortVelocity(m, f, P, false); },
                pp::chuffLimit(m.portFlare)));
    }

    if (pV < pX) { out.pMax = pV; out.limiter = MaxSplPoint::Port; }
    else         { out.pMax = pX; out.limiter = MaxSplPoint::Xmax; }
    return out;
}

/// Level [dB, 1 m, half space] of a net volume velocity [m³/s RMS] at f.
inline double levelOfFlowDb(double f, double Urms)
{
    const double p = pp::RHO * f * Urms;           // ρ·ω·U / 2π
    return p > 0.0 ? 20.0 * std::log10(p / 20e-6) : std::numeric_limits<double>::quiet_NaN();
}

/// SPL [dB, 1 m] with `power` [W] actually going into the system at f.
///
/// From the same circuit, voltage and power as coneDisplacement_mm, so a cone
/// at Xmax always gives the level a piston of that size and travel gives. (The
/// 1 W curve plus 10·log10(P) does not: that watt is a fixed voltage, while the
/// limits count watts into the impedance at f, which differs by up to 10 times
/// at an impedance peak.) Port compression at this power is included.
inline double splAtPowerDb(const BoxModel &m, double f, double power)
{
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    if (!hasExcursionData(m) || power <= 0.0 || f <= 0.0) return kNaN;
    const double w = 2.0 * pp::PI * f;
    double Urms = 0.0;
    if (isVented(m)) {
        const auto s = pp::portedSolve(m, f, power);
        Urms = std::abs(s.cone - s.port) * pp::driveVoltage(m, power, s.Zin);
    } else if (isBandpass(m)) {
        Urms = pp::bandpassSplRaw(m, f, power) / w
             * pp::driveVoltage(m, power, pp::bandpassImpedance(m, f, power));
    } else if (isTL(m)) {
        const double Z = pp::lineImpedance(m, f, power);
        Urms = pp::lineSplRaw(m, f) / w
             * (m.lineDualDriver ? std::sqrt(power * Z) : pp::driveVoltage(m, power, Z));
    } else {
        Urms = coneDisplacement_mm(m, f, power) / kPeakOfRms * 1e-3 * w * pp::driverScaling(m).Sd;
    }
    return levelOfFlowDb(f, Urms);
}

/// SPL [dB] at the maximum allowed power.
inline double maxSplDb(const BoxModel &m, double f, const MaxSplPoint &mp)
{ return splAtPowerDb(m, f, mp.pMax); }

// ── Thermal (rated RMS power) limit ───────────────────────────────

/// Total thermal capacity [W]: rated continuous power per driver × driver
/// count. 0 when the driver record carries no Pe.
inline double thermalPowerLimit(const BoxModel &m)
{
    return m.pe_W > 0.0 ? m.pe_W * std::max(1, m.numDrivers) : 0.0;
}

/// SPL [dB] ceiling at the thermal limit: the full rated power into the system.
/// Where the mechanical (Xmax/port) ceiling exceeds this line, the design would cook the voice coil before hitting Xmax.
/// NaN when Pe is unknown or the model has no curve.
inline double thermalSplDb(const BoxModel &m, double f)
{ return splAtPowerDb(m, f, thermalPowerLimit(m)); }
