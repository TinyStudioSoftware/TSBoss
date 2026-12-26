#pragma once
#include "portphysics.h"
#include <algorithm>
#include <complex>
#include <cmath>

// Transmission-line (pipe) enclosure model.
//
// The duct is a 1-D acoustic waveguide handled with the lossy transfer
// matrix of a (possibly tapered, possibly stuffed) line. Each uniform
// segment of length ℓ, cross-section S contributes
//
//   [p1]   [ cosh(γℓ)        Zc·sinh(γℓ) ] [p2]
//   [U1] = [ sinh(γℓ)/Zc     cosh(γℓ)    ] [U2]
//
// with complex propagation constant γ and characteristic impedance Zc.
// Stuffing is modelled as series flow resistance per unit length (flow
// resistivity σ [N·s/m⁴], derived from the fill density):
//
//   γ  = (jω/c)·√(1 + σ/(jωρ)) + α_wall     Zc = (ρc/S)·√(1 + σ/(jωρ))
//
// σ = 0 reduces exactly to the lossless line (plus the small Kirchhoff
// viscothermal wall term α_wall). A tapered duct is a cascade of stepped
// segments (conical: diameter interpolates linearly driver → mouth).
//
// Far-end termination: unflanged-open radiation impedance (its imaginary
// part IS the 0.6133·a end correction) or a rigid wall (closed variant).
//
// Anchors locked by tests/linephysics_tests.cpp:
//   closed, kL ≪ 1 : sealed box of the duct volume
//   open,  L → 0   : exit cancels the cone (extended-baffle dipole null)
//   open, straight : input impedance peaks at f¼ = c / 4(L + 0.6133·a)
//   taper = Ø      : segmented cascade equals the single-segment duct
//
// Total radiation is the coherent sum  Ua = cone − exit  (the same sign
// convention as the vented model's cone − port).

namespace pp {

// Internal bore at the rear/driver end, as an equivalent diameter [m].
// Rectangular ducts use the equal-area circle De = 2·√(W·H/π) — the same
// convention the port calculator uses — so one waveguide model covers both.
inline double lineThroatDiameter_m(const BoxModel &m)
{
    if (m.lineShape == 1) {
        const double A = (m.lineWidth_mm / 1000.0) * (m.lineHeight_mm / 1000.0);
        return 2.0 * std::sqrt(std::max(A, 0.0) / PI);
    }
    return m.lineDiameter_mm / 1000.0;
}

inline double lineArea_m2(const BoxModel &m)
{
    const double D = lineThroatDiameter_m(m);
    return PI * (D / 2.0) * (D / 2.0);
}

// Mouth (exit) equivalent diameter [m]. Round lines use MOUTH Ø; rectangular
// lines use the equal-area diameter of MOUTH W × MOUTH H. Zero (either rect
// dimension) means "same bore as the line" — a straight duct.
inline double lineMouthDiameter_m(const BoxModel &m)
{
    if (m.lineShape == 1) {
        if (m.lineMouthWidth_mm > 0.0 && m.lineMouthHeight_mm > 0.0) {
            const double A = (m.lineMouthWidth_mm / 1000.0)
                           * (m.lineMouthHeight_mm / 1000.0);
            return 2.0 * std::sqrt(A / PI);
        }
        return lineThroatDiameter_m(m);
    }
    if (m.lineMouthDiameter_mm > 0.0) return m.lineMouthDiameter_mm / 1000.0;
    return lineThroatDiameter_m(m);
}

// Internal wall surface area of the duct [m²] — the stuffing/lining surface a
// builder cuts, and the input for a future wall-loss factor. Round: mean
// perimeter π·(D_in+D_out)/2 · L; rectangular: mean of 2(W+H) at throat and
// mouth · L (axial approximation — exact for gentle tapers).
inline double lineWallArea_m2(const BoxModel &m)
{
    const double L = m.lineLength_cm / 100.0;
    if (L <= 0.0) return 0.0;
    double Pin, Pout;
    if (m.lineShape == 1) {
        Pin = 2.0 * (m.lineWidth_mm + m.lineHeight_mm) / 1000.0;
        if (m.lineMouthWidth_mm > 0.0 && m.lineMouthHeight_mm > 0.0)
            Pout = 2.0 * (m.lineMouthWidth_mm + m.lineMouthHeight_mm) / 1000.0;
        else
            Pout = Pin;
    } else {
        Pin  = PI * lineThroatDiameter_m(m);
        Pout = PI * lineMouthDiameter_m(m);
    }
    return 0.5 * (Pin + Pout) * L;
}

inline bool hasLineData(const BoxModel &m)
{
    const bool bore = (m.lineShape == 1)
        ? (m.lineWidth_mm > 0 && m.lineHeight_mm > 0)
        : (m.lineDiameter_mm > 0);
    return m.fs > 0 && m.Qms > 0 && m.Re > 0 && m.mms_g > 0
        && m.BL > 0 && m.Sd_cm2 > 0
        && m.lineLength_cm > 0 && bore;
}

// Air volume of the duct [m³]: what its stuffing has to fill. A straight
// line is S·L; a taper is the cone frustum between the two equal-area bores.
inline double lineVolume_m3(const BoxModel &m)
{
    const double L  = m.lineLength_cm / 100.0;
    const double d0 = lineThroatDiameter_m(m), d1 = lineMouthDiameter_m(m);
    if (L <= 0.0 || d0 <= 0.0 || d1 <= 0.0) return 0.0;
    return PI / 12.0 * L * (d0 * d0 + d0 * d1 + d1 * d1);
}

// Flow resistivity [N·s/m⁴] from stuffing density [kg/m³]: the same wool,
// and the same fit, as in a box chamber (stuffing.h).
inline double lineFlowResistivity(double density_kgm3)
{
    return stuffing::flowResistivity(density_kgm3);
}

// Kirchhoff wide-tube viscothermal wall attenuation [Np/m].
inline double lineWallAlpha(double f, double a)
{
    const double omega = 2.0 * PI * f;
    constexpr double nu    = 1.51e-5;   // kinematic viscosity of air [m²/s]
    constexpr double gamma = 1.402;     // ratio of specific heats
    constexpr double Pr    = 0.71;      // Prandtl number
    return std::sqrt(nu * omega / 2.0)
         * (1.0 + (gamma - 1.0) / std::sqrt(Pr)) / (a * g_C);
}

// Radiation impedance of the unflanged open end (Levine–Schwinger, ka ≲ 1).
inline Cpx lineRadZ(double f, double a, double S)
{
    const double k  = 2.0 * PI * f / g_C;
    const double Zc = RHO * g_C / S;
    return Zc * Cpx((k * a) * (k * a) / 4.0, 0.6133 * k * a);
}

// ABCD cascade of the duct between fractional positions t0 → t1 along the
// line (t = 0 is the closed/rear end, t = 1 the mouth), marching from t0
// toward t1. The bore interpolates linearly over the FULL length (conical
// taper), so a partial section inherits its local diameters.
inline void lineCascade(const BoxModel &m, double f, double t0, double t1,
                        Cpx &A, Cpx &B, Cpx &C, Cpx &D)
{
    const double L     = m.lineLength_cm / 100.0;
    const double dIn   = lineThroatDiameter_m(m);
    const double dOut  = lineMouthDiameter_m(m);
    const double omega = 2.0 * PI * f;
    const double sigma = lineFlowResistivity(m.lineStuffing_kgm3);
    const Cpx    j(0.0, 1.0);

    // √(1+σ/(jωρ)) — shared by γ and Zc; 1 exactly when unstuffed.
    const Cpx stuff = std::sqrt(Cpx(1.0, 0.0) + sigma / (j * omega * RHO));

    const bool taper  = std::fabs(dOut - dIn) > 1e-9;
    const double span = std::fabs(t1 - t0);
    const int NSEG = taper ? std::max(2, int(32.0 * span + 0.5)) : 1;

    A = Cpx(1.0); B = Cpx(0.0); C = Cpx(0.0); D = Cpx(1.0);
    if (span <= 0.0 || L <= 0.0) return;
    for (int i = 0; i < NSEG; ++i) {
        const double t  = t0 + (t1 - t0) * (i + 0.5) / NSEG;   // segment centre
        const double d  = dIn + (dOut - dIn) * t;              // conical taper
        const double a  = d / 2.0;
        const double S  = PI * a * a;
        const double lseg = L * span / NSEG;
        const Cpx gamma = j * (omega / g_C) * stuff + lineWallAlpha(f, a);
        const Cpx Zc    = (RHO * g_C / S) * stuff;
        const Cpx gl = gamma * lseg;
        const Cpx ch = std::cosh(gl), sh = std::sinh(gl);
        const Cpx A2 = A * ch + B * (sh / Zc);
        const Cpx B2 = A * (Zc * sh) + B * ch;
        const Cpx C2 = C * ch + D * (sh / Zc);
        const Cpx D2 = C * (Zc * sh) + D * ch;
        A = A2; B = B2; C = C2; D = D2;
    }
}

// Duct load seen by the driver and the exit/driver volume-velocity ratio.
// Pure duct properties — no driver circuit involved.
//
// The driver sits at fraction β of the length from the closed/rear end
// (β = 0: classic end-driven pipe). For β > 0 the rear section is a closed
// stub in PARALLEL with the run to the mouth — and wherever that stub is an
// odd quarter-wave long its impedance vanishes, short-circuiting the
// junction and suppressing that pipe mode (the Voigt offset trick: β = 1/3
// nulls the 3rd harmonic).
struct LineDuct { Cpx Za, exitRatio; };
inline LineDuct lineDuct(const BoxModel &m, double f)
{
    const double beta =
        std::clamp(m.lineDriverOffset_pct, 0.0, 45.0) / 100.0;

    // Main run: junction → mouth.
    Cpx A, B, C, D;
    lineCascade(m, f, beta, 1.0, A, B, C, D);
    Cpx Zmain, exitR;
    if (m.lineClosedEnd) {
        Zmain = A / C;                        // rigid far end: U2 = 0
        exitR = Cpx(0.0, 0.0);
    } else {
        const double aM = lineMouthDiameter_m(m) / 2.0;
        const Cpx Zr  = lineRadZ(f, aM, PI * aM * aM);
        const Cpx den = C * Zr + D;           // = U_junction / U_exit
        Zmain = (A * Zr + B) / den;
        exitR = Cpx(1.0, 0.0) / den;
    }
    if (beta <= 1e-9)
        return { Zmain, exitR };

    // Rear stub: junction → closed end (marching backwards along the line).
    Cpx As, Bs, Cs, Ds;
    lineCascade(m, f, beta, 0.0, As, Bs, Cs, Ds);
    const Cpx Zstub = As / Cs;                // rigid termination: U2 = 0

    const Cpx Za = Zstub * Zmain / (Zstub + Zmain);
    return { Za, (Za / Zmain) * exitR };      // only U_main reaches the mouth
}

struct LineSolution { Cpx cone, exit; double Zin; };

// Dual-driver ("drivers at each end") solve — the isobaric-TL experiment.
// Topology: closed end A — stub1 — driver1 — main duct — driver2 — stub2 —
// closed end B. Each driver's rear drives its junction; the two are coupled
// through the duct two-port and (Series wiring) share one voice-coil
// current, exactly like the app's isobaric pair convention. Both fronts
// radiate: Ua = Sd·(v1 + v2). Mapping into LineSolution: cone = Sd·v1,
// exit = −Sd·v2, so the standard total (cone − exit) and the plot's two
// decomposition curves (driver 1 / driver 2) fall out unchanged.
//
// Anchor (locked by tests): a symmetric pair on a closed line of length L is
// EXACTLY one driver on a closed line of L/2 — the midpoint is a virtual
// rigid wall — with twice the electrical impedance (series pair).
inline LineSolution lineDualSolve(const BoxModel &m, double f)
{
    const double L     = m.lineLength_cm / 100.0;
    const double omega = 2.0 * PI * f;
    const double b1 = std::clamp(m.lineDriverOffset_pct,  0.0, 45.0) / 100.0;
    const double b2 = std::clamp(m.lineDriver2Offset_pct, 0.0, 45.0) / 100.0;

    // Raw per-driver parameters — the composite isobaric transform is skipped
    // for this mode (numDrivers is ignored: one pair, v1 of the experiment).
    const double mms = m.mms_g * 1e-3, Sd = m.Sd_cm2 * 1e-4;
    const double BL = m.BL, Re = m.Re;
    const double Cms = 1.0 / (4.0 * PI * PI * m.fs * m.fs * mms);
    const double Rms = 2.0 * PI * m.fs * mms / m.Qms;
    const Cpx Ze(Re, 0.0);
    const Cpx Zm(Rms, omega * mms - 1.0 / (omega * Cms));

    // Duct sections. Stub admittances: closed stub Zs = A/C ⇒ Ys = C/A
    // (zero-length stub → Ys = 0, driver sits at the rigid end).
    Cpx A, B, C, D;
    auto stubY = [&](double tFrom, double tTo) -> Cpx {
        if (std::fabs(tFrom - tTo) < 1e-12) return Cpx(0.0, 0.0);
        Cpx As, Bs, Cs, Ds;
        lineCascade(m, f, tFrom, tTo, As, Bs, Cs, Ds);
        return Cs / As;
    };
    const Cpx Ys1 = stubY(b1, 0.0);            // behind driver 1 → end A
    const Cpx Ys2 = stubY(1.0 - b2, 1.0);      // behind driver 2 → end B
    lineCascade(m, f, b1, 1.0 - b2, A, B, C, D);   // main run between drivers

    // Node algebra: P2 = e1·v1 + e2·v2,  P1 = a·P2 + B·Sd·v2.
    const Cpx a   = A + B * Ys2;
    const Cpx c   = C + D * Ys2;
    const Cpx den = c + Ys1 * a;
    if (std::abs(den) < 1e-100) return { Cpx(0.0), Cpx(0.0), m.Re };
    const Cpx e1 = Cpx(-Sd) / den;
    const Cpx e2 = Cpx(-Sd) * (Ys1 * B + D) / den;

    // Driver equations (V = 1), with σ = driver 2's polarity sign (−1 when
    // reversed — the push-pull experiment; flips its motor force AND back-EMF).
    // Series pair: common current,
    //   Zm·v1 − Sd·P1 + k·(v1+σv2) =  g
    //   Zm·v2 − Sd·P2 + σk·(v1+σv2) = σg,   k = BL²/(2Ze), g = BL/(2Ze).
    // Parallel pair: each coil across the full voltage,
    //   Zm·vi − Sd·Pi + kp·vi = σi·gp,      kp = BL²/Ze,  gp = BL/Ze.
    const bool   par = (m.wiringMode == BoxModel::WiringMode::Parallel);
    const double s   = m.lineDualFlip ? -1.0 : 1.0;
    const Cpx k = Cpx(BL * BL) / ((par ? 1.0 : 2.0) * Ze);
    const Cpx g = Cpx(BL)      / ((par ? 1.0 : 2.0) * Ze);

    const Cpx dP1dv1 = a * e1;
    const Cpx dP1dv2 = a * e2 + B * Sd;
    Cpx M11 = Zm + k - Sd * dP1dv1;
    Cpx M12 =     - Sd * dP1dv2;
    Cpx M21 =     - Sd * e1;
    Cpx M22 = Zm + k - Sd * e2;
    if (!par) { M12 += s * k; M21 += s * k; }  // series: shared-current coupling

    const Cpx r1 = g, r2 = s * g;
    const Cpx det = M11 * M22 - M12 * M21;
    if (std::abs(det) < 1e-100) return { Cpx(0.0), Cpx(0.0), m.Re };
    const Cpx v1 = (r1 * M22 - r2 * M12) / det;
    const Cpx v2 = (M11 * r2 - M21 * r1) / det;

    const Cpx I = par ? (Cpx(2.0) - Cpx(BL) * (v1 + s * v2)) / Ze
                      : (Cpx(1.0) - Cpx(BL) * (v1 + s * v2)) / (2.0 * Ze);
    const double Zin = (std::abs(I) > 1e-100) ? std::abs(Cpx(1.0) / I) : m.Re;
    return { Sd * v1, -Sd * v2, Zin };
}

// Full solve: driver electrical/mechanical circuit with the duct as the
// rear acoustic load. Volume velocities are per 1 V drive, like the other
// models; the line is a linear system, so there is no power fixed-point.
inline LineSolution lineSolve(const BoxModel &m, double f)
{
    if (!hasLineData(m)) return { Cpx(0.0), Cpx(0.0), m.Re };
    if (m.lineDualDriver) return lineDualSolve(m, f);

    const auto   ds    = driverScaling(m);
    const double omega = 2.0 * PI * f;
    const double mms = ds.mms, Sd = ds.Sd, BL = ds.BL, Re_eff = ds.Re_eff;
    const double Cms = 1.0 / (4.0 * PI * PI * m.fs * m.fs * mms);
    const double Rms = 2.0 * PI * m.fs * mms / m.Qms;

    const LineDuct duct = lineDuct(m, f);

    const Cpx Ze(Re_eff, 0.0);
    const Cpx Zm(Rms, omega * mms - 1.0 / (omega * Cms));
    const Cpx denom = Ze * Zm + Cpx(BL * BL) + Ze * (Cpx(Sd * Sd) * duct.Za);
    if (std::abs(denom) < 1e-100) return { Cpx(0.0), Cpx(0.0), m.Re };

    const Cpx v    = Cpx(BL) / denom;
    const Cpx cone = Sd * v;
    const Cpx Zmot = Zm + Cpx(Sd * Sd) * duct.Za;
    const double Zin = ds.zScale * std::abs(Ze + Cpx(BL * BL) / Zmot);   // per amp
    return { cone, cone * duct.exitRatio, Zin };
}

// Total radiated volume velocity. As L → 0 the exit wave emerges in
// anti-phase with the front of the cone, so the coherent sum is cone − exit
// (identical convention to portedUa = cone − port, and it reproduces the
// open-baffle dipole null in that limit).
inline Cpx lineUa(const BoxModel &m, double f)
{ auto s = lineSolve(m, f); return s.cone - s.exit; }

// ω·|Ua| far-field pressure proxies. The power argument exists only for
// signature symmetry with the ported/bandpass helpers (linear model).
inline double lineSplRaw(const BoxModel &m, double f, double /*power*/ = 0.0)
{ return (2.0 * PI * f) * std::abs(lineUa(m, f)); }

inline double lineConeSplRaw(const BoxModel &m, double f, double /*power*/ = 0.0)
{ return (2.0 * PI * f) * std::abs(lineSolve(m, f).cone); }

inline double lineExitSplRaw(const BoxModel &m, double f, double /*power*/ = 0.0)
{ return (2.0 * PI * f) * std::abs(lineSolve(m, f).exit); }

// Piston-band reference amplitude the SPL curves are normalised against: the
// level that corresponds to the model's rated sensitivity (BoxModel::spl).
// The TOTAL combs at high f, so referencing it at one frequency would shift
// the whole curve by whatever ripple lands there — the reference is built
// from the cone alone at 1 kHz instead. In the dual-driver line both fronts
// radiate, so the pair's piston-band output is twice driver 1's (its rated
// sensitivity is the PAIR's: +3 dB over one driver at equal total power).
inline double lineSplRef(const BoxModel &m)
{
    const double cone = lineConeSplRaw(m, 1000.0);
    return m.lineDualDriver ? 2.0 * cone : cone;
}

// Group delay [ms] via numerical phase derivative of Ua.
inline double lineGroupDelay(const BoxModel &m, double f, double /*power*/ = 0.0)
{
    const double df = std::max(f * 0.002, 0.02);
    const Cpx ua1 = lineUa(m, f + df);
    const Cpx ua2 = lineUa(m, f - df);
    if (std::abs(ua1) < 1e-100 || std::abs(ua2) < 1e-100) return 0.0;
    const double dphi   = std::arg(std::conj(ua2) * ua1);
    const double domega = 2.0 * PI * 2.0 * df;
    return -dphi / domega * 1000.0;
}

inline double lineImpedance(const BoxModel &m, double f, double /*power*/ = 0.0)
{
    if (!hasLineData(m)) return m.Re;
    return lineSolve(m, f).Zin;
}

// First peak of the duct's input impedance between fLo and fHi, and how far
// it stands above the lowest impedance before it. f = 0 when there is none.
struct LinePeak { double f = 0.0, rise = 0.0; };
inline LinePeak lineFirstPeak(const BoxModel &m, double fLo, double fHi)
{
    auto za = [&](double f) { return std::abs(lineDuct(m, f).Za); };
    constexpr int N = 200;
    const double step = std::pow(fHi / fLo, 1.0 / N);
    double floor = za(fLo), prev = floor, f = fLo * step, here = za(f);
    for (int i = 1; i < N; ++i) {
        const double next = za(f * step);
        if (here > prev && here >= next) {
            double lo = f / step, hi = f * step;           // peak is in between
            for (int k = 0; k < 24; ++k) {
                const double a = lo + (hi - lo) / 3.0, b = hi - (hi - lo) / 3.0;
                if (za(a) < za(b)) lo = a; else hi = b;
            }
            const double fPeak = 0.5 * (lo + hi);
            return { fPeak, za(fPeak) / floor };
        }
        floor = std::min(floor, here);
        prev = here; here = next; f *= step;
    }
    return {};
}

// First resonance of the OPEN pipe without its stuffing. Straight: closed
// form with the end correction. A taper moves the mode (a narrowing line
// tunes lower, a widening one up to twice as high), so find the peak.
inline double lineEmptyQuarterWave(const BoxModel &m)
{
    const double L = m.lineLength_cm / 100.0;
    const double a = lineThroatDiameter_m(m) / 2.0;
    if (L <= 0.0 || a <= 0.0) return 0.0;
    const double straight = g_C / (4.0 * (L + 0.6133 * a));
    if (std::fabs(lineMouthDiameter_m(m) / 2.0 - a) <= 5e-10) return straight;
    BoxModel empty = m;
    empty.lineStuffing_kgm3 = 0.0;
    return lineFirstPeak(empty, 0.02 * straight, 2.5 * straight).f;
}

// First resonance of the OPEN pipe (display readout — analogous to fb).
// Stuffing lowers it a little and flattens it; returns 0 once the fill has
// absorbed it, i.e. the peak stands less than 3 dB above the impedance below
// it. The frequency of what is left of the peak then runs down to zero and
// says nothing about the line (see lineResonanceDamped).
inline double lineQuarterWave(const BoxModel &m)
{
    const double L = m.lineLength_cm / 100.0;
    if (L <= 0.0) return 0.0;

    // Dual-driver: the symmetric pair sees a virtual rigid wall at L/2, so
    // the characteristic (per-driver unload) frequency is c / 2L.
    if (m.lineDualDriver) return g_C / (2.0 * L);

    const double empty = lineEmptyQuarterWave(m);
    if (m.lineStuffing_kgm3 <= 0.0 || empty <= 0.0) return empty;

    // Stuffing only lowers the mode. Searching no further than just above the
    // empty line keeps the next mode (two to three times as high) out of it.
    const LinePeak peak = lineFirstPeak(m, 0.02 * empty, 1.2 * empty);
    return peak.rise >= std::sqrt(2.0) ? peak.f : 0.0;
}

// The open line has a quarter-wave resonance, but the stuffing absorbs it.
inline bool lineResonanceDamped(const BoxModel &m)
{
    return hasLineData(m) && !m.lineClosedEnd && !m.lineDualDriver
        && m.lineStuffing_kgm3 > 0.0
        && lineEmptyQuarterWave(m) > 0.0 && lineQuarterWave(m) <= 0.0;
}

} // namespace pp
