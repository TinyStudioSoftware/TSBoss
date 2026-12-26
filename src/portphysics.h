#pragma once
#include "boxmodel.h"
#include "stuffing.h"
#include "tscalculator.h"
#include <algorithm>
#include <complex>
#include <cmath>

namespace pp {

using Cpx = std::complex<double>;
inline constexpr double PI  = TSCalculator::PI;
inline constexpr double RHO = 1.2;            // kg/m³ air density

inline double g_C = TSCalculator::C;          // speed of sound [m/s], adjustable
inline void   setSpeedOfSound(double c) { g_C = c; }

/// Power is an average, so every circuit solved for a power yields RMS; what
/// swings as a sine peaks √2 higher. Xmax, Xlim and the port speed limits are
/// peak figures, so cone travel and port speed are reported as peaks.
inline constexpr double kPeakOfRms = 1.4142135623730951;

// ─────────────────────────────────────────────────────────────────
//  One air chamber of a box, as the circuits see it
// ─────────────────────────────────────────────────────────────────

// The springiness of its air and, when it is stuffed, the loss in series with
// it (stuffing.h). Every box model reads its chambers through here, so an
// empty chamber is exactly the plain Cab = Vb/(ρc²) with no resistance.
struct Chamber {
    double Cab = 0.0;   ///< acoustic compliance [m³/Pa], stuffing included
    double Rab = 0.0;   ///< absorption resistance [Pa·s/m³]; 0 when empty
};

inline Chamber chamberOf(double volume_L, double stuffing_kgm3)
{
    const double Vb = volume_L * 1e-3;
    return { Vb * stuffing::apparentVolumeFactor(stuffing_kgm3) / (RHO * g_C * g_C),
             stuffing::chamberResistance(Vb, stuffing_kgm3) };
}

inline Cpx chamberZ(const Chamber &c, double omega)
{ return Cpx(c.Rab, -1.0 / (omega * c.Cab)); }

/// Absorption Q of the chamber at f: its compliance against its loss.
/// 0 stands for "none" (an empty chamber has no such loss).
inline double chamberAbsorptionQ(const Chamber &c, double f)
{
    return c.Rab > 0.0 && c.Cab > 0.0 && f > 0.0 ? 1.0 / (2.0 * PI * f * c.Cab * c.Rab) : 0.0;
}

/// The volume a chamber acts like [L]: what was built, times what its
/// stuffing adds. Alignments and port lengths go by this one.
inline double apparentVolume_L(double volume_L, double stuffing_kgm3)
{ return volume_L * stuffing::apparentVolumeFactor(stuffing_kgm3); }

// ─────────────────────────────────────────────────────────────────
//  Sealed box
// ─────────────────────────────────────────────────────────────────

/// What the stuffing of a sealed box adds to 1/Q of the driver in it, given
/// the box's compliance ratio α and resonance Fc. The loss sits in series with
/// the box air, so it acts on the box's share α/(α+1) of the total stiffness:
///     Δ(1/Q) = α/(α+1) · 1/Qa(Fc)
/// 0 for an empty box and for every other enclosure type.
inline double sealedStuffingLoss(const BoxModel &m, double alpha, double Fc)
{
    if (m.encType != BoxModel::EncType::Sealed || alpha <= 0.0 || Fc <= 0.0) return 0.0;
    const Chamber c = chamberOf(m.volumeL, m.stuffing_kgm3);
    if (c.Rab <= 0.0) return 0.0;
    return alpha / (alpha + 1.0) * (2.0 * PI * Fc * c.Cab * c.Rab);
}

/// A sealed box as the driver in it behaves. `me` is the driver the
/// simulations see (added mass and mounting baked in). All zero when the
/// driver or the box is incomplete.
///     α = N·Vas / (Vb as it acts)     Fc = fs·√(α+1)
///     1/Qtc = 1/(Qts·√(α+1)) + what the stuffing adds
struct SealedSystem { double alpha = 0.0, Fc = 0.0, Qtc = 0.0; };
inline SealedSystem sealedSystem(const BoxModel &me)
{
    SealedSystem s;
    const double Vas = me.Vas_L * 1e-3 * double(std::max(1, me.numDrivers));   // N drivers share the box
    const double Vb  = me.volumeL * 1e-3 * stuffing::apparentVolumeFactor(me.stuffing_kgm3);
    if (me.fs <= 0.0 || me.Qts <= 0.0 || Vas <= 0.0 || Vb <= 0.0) return s;
    s.alpha = Vas / Vb;
    const double k = std::sqrt(s.alpha + 1.0);
    s.Fc  = me.fs  * k;
    s.Qtc = me.Qts * k;
    const double loss = sealedStuffingLoss(me, s.alpha, s.Fc);
    if (loss > 0.0) s.Qtc = 1.0 / (1.0 / s.Qtc + loss);
    return s;
}

// ─────────────────────────────────────────────────────────────────
//  Ported-box numerical simulation helpers
// ─────────────────────────────────────────────────────────────────

// Per-port cross-sectional area [m²]
inline double portArea_m2(const BoxModel &m)
{
    if (m.portShape == 0) {
        const double Dp = m.portWidth_mm / 1000.0;
        return PI * (Dp / 2.0) * (Dp / 2.0);
    }
    return (m.portWidth_mm / 1000.0) * (m.portHeight_mm / 1000.0);
}

// Per-port cross-sectional area of the FRONT chamber port [m²] (bandpass).
inline double portFrontArea_m2(const BoxModel &m)
{
    if (m.portFrontShape == 0) {
        const double Dp = m.portFrontWidth_mm / 1000.0;
        return PI * (Dp / 2.0) * (Dp / 2.0);
    }
    return (m.portFrontWidth_mm / 1000.0) * (m.portFrontHeight_mm / 1000.0);
}

// The port that tunes a bandpass FRONT chamber, as the simulation needs it.
//
// Which model fields describe it depends on the order, because it follows
// the controls the Port tab offers:
//   BP6 – the dedicated portFront* fields (the tab's FRONT PORT column;
//         the main port* fields are the rear chamber's port);
//   BP4 – the box has a single port, and the tab edits it through the main
//         port* controls, the same ones a vented box uses. portFront* is
//         not reachable for a BP4 and must not be read for one.
// portgeo::mainPort / portgeo::frontPort make the same choice for the
// port-length readout and the enclosure drawing; a test holds them together.
struct ChamberPort {
    double area_m2 = 0.0;   ///< cross-section of ONE port
    int    flare   = 0;     ///< 0 straight, 1 one end flared, 2 both
    int    count   = 1;     ///< identical ports in parallel
};
inline ChamberPort frontChamberPort(const BoxModel &m)
{
    if (m.encType == BoxModel::EncType::Bandpass4)
        return { portArea_m2(m), m.portFlare, std::max(1, m.numPorts) };
    return { portFrontArea_m2(m), m.portFrontFlare, std::max(1, m.numPortsFront) };
}

// True when the model has the full set of driver + box data needed
// for ported simulation.
inline bool hasPortedData(const BoxModel &m)
{
    return m.fs > 0 && m.Qms > 0 && m.Re > 0 && m.mms_g > 0
        && m.BL > 0 && m.Sd_cm2 > 0 && m.volumeL > 0
        && m.fb > 0 && m.QL > 0;
}

// Effective driver parameters scaled for multi-driver wiring mode — the one
// composite driver the circuit solves for.
// Series  (default): BL×N, Re×N — impedances add, force adds.
// Parallel:          BL×1, Re/N — all coils see same voltage.
// Separate:          one amp channel per driver. Every coil sits across its
//                    own amp's voltage, so the DYNAMICS are exactly the
//                    parallel case; only what one amp sees differs — a single
//                    driver, i.e. N× the parallel combination (zScale).
//                    (BL×N with Re×1 — series coils on one coil's resistance —
//                    is not that system: it has N× the electrical damping.)
// mms and Sd always scale by N (mechanical loads add coherently).
// zScale converts the composite's electrical impedance into the impedance ONE
// amplifier sees; the solvers report that as Zin.
struct DriverScaling { double BL, Re_eff, mms, Sd; double zScale = 1.0; };
inline DriverScaling driverScaling(const BoxModel &m)
{
    const double N   = m.numDrivers;
    const double mms = m.mms_g * 1e-3 * N;
    const double Sd  = m.Sd_cm2 * 1e-4 * N;
    switch (m.wiringMode) {
        case BoxModel::WiringMode::Parallel: return { m.BL,       m.Re / N, mms, Sd, 1.0 };
        case BoxModel::WiringMode::Separate: return { m.BL,       m.Re / N, mms, Sd, N   };
        default:                             return { m.BL * N,   m.Re * N, mms, Sd, 1.0 };
    }
}

// Amplifier channels sharing the total power: one per driver in Separate
// mode, otherwise a single amp feeds the whole system.
inline double ampChannels(const BoxModel &m)
{
    return m.wiringMode == BoxModel::WiringMode::Separate
         ? double(std::max(1, m.numDrivers)) : 1.0;
}

// Terminal voltage [V RMS] when `power` [W] is the TOTAL electrical power
// into the whole system and Zin is the impedance one amp sees. Each amp
// delivers its equal share: V = √((P / channels) · Zin).
inline double driveVoltage(const BoxModel &m, double power, double Zin)
{
    return (Zin > 0.0 && power > 0.0)
         ? std::sqrt(power / ampChannels(m) * Zin) : 0.0;
}

// Turbulent end-loss coefficient from the existing portFlare field:
//   0 = straight (both ends sharp), 1 = one end flared, 2 = both ends flared.
// K is the minor-loss coefficient for the port ends: flared ends shed far less
// turbulence than sharp ones. Values are engineering defaults (sharp ~1.0,
// radiused ~0.5-0.6, well-flared ~0.2); see docs/superpowers/specs/2026-05-23-port-friction-compression-design.md.
inline double flareK(int portFlare)
{
    switch (portFlare) {
        case 2:  return 0.2;   // both ends flared
        case 1:  return 0.6;   // one end flared
        default: return 1.0;   // straight / sharp
    }
}

// Turbulent end-loss acoustic resistance of nPorts identical ports in parallel,
// each at air velocity u [m/s] with per-port area Ap [m²].
// The minor-loss pressure drop Δp = ½·ρ·K·u² is common to all the ports, while
// the volume velocity through them is U = nPorts·Ap·u, so
//   R = Δp / U = ½·ρ·K·|u| / (nPorts·Ap)
// — N ports are exactly one port of N× the area. (Leaving the port count out
// made the loss, and with it the port compression, N× too strong.)
inline double portTurbR(double u, double Ap, int flare, int nPorts = 1)
{
    return 0.5 * RHO * flareK(flare) * std::abs(u)
         / (std::max(1, nPorts) * std::max(Ap, 1e-9));
}

// Chuffing-onset air velocity [m/s] for the displayed reference line, by flare.
// A flare/radius keeps the flow attached through the area change, delaying the
// turbulent jetting that causes audible chuffing — so flared ports tolerate a
// higher velocity than the classic ~17 m/s (≈5% Mach) sharp-port rule of thumb.
inline double chuffLimit(int portFlare)
{
    switch (portFlare) {
        case 2:  return 28.0;  // both ends flared
        case 1:  return 22.0;  // one end flared
        default: return 17.0;  // straight / sharp
    }
}

// Velocity-aware complex port impedance. u = port particle velocity [m/s].
//   Zport(u) = (Rp_visc + Rp_turb(u)) + jω·Map(u)
// `box` is the chamber the port tunes (pp::chamberOf). fb is the tuning of the
// box as built, so the port's air mass follows the compliance the stuffing
// leaves it with. The solvers work the chamber out once and hand it in; it
// does not change with frequency or drive level.
inline Cpx portZ(const BoxModel &m, double f, double u, const Chamber &box)
{
    const double omega  = 2.0 * PI * f;
    const double omegab = 2.0 * PI * m.fb;
    const double Cab    = box.Cab;
    const double Map0   = 1.0 / (omegab * omegab * Cab);
    const double Rp_visc = omegab * Map0 / m.QL;

    const double Ap      = std::max(portArea_m2(m), 1e-9);
    const double Rp_turb = portTurbR(u, Ap, m.portFlare, m.numPorts);
    // mapVelCoeff is a BoxModel field defaulting to 0 (tuning-shift hook, off in v1),
    // so Map == Map0 today; wired in for later validation.
    const double Map     = Map0 * (1.0 - m.mapVelCoeff * std::abs(u));
    return Cpx(Rp_visc + Rp_turb, omega * Map);
}
inline Cpx portZ(const BoxModel &m, double f, double u)
{ return portZ(m, f, u, chamberOf(m.volumeL, m.stuffing_kgm3)); }

struct PortCoreResult { Cpx cone, port; double Zin; };

// Solve the driver/box/port circuit for a 1 V drive given a fixed port impedance.
inline PortCoreResult portCore(const BoxModel &m, double f, const Cpx &Zport, const Chamber &box)
{
    const auto   ds   = driverScaling(m);
    const double omega = 2.0 * PI * f;
    const double mms   = ds.mms, Sd = ds.Sd, BL = ds.BL, Re_eff = ds.Re_eff;
    const double Cms   = 1.0 / (4.0*PI*PI * m.fs*m.fs * mms);
    const double Rms   = 2.0*PI * m.fs * mms / m.Qms;

    const Cpx Ze(Re_eff, 0.0);
    const Cpx Zm(Rms, omega*mms - 1.0/(omega*Cms));
    const Cpx Zcab = chamberZ(box, omega);
    const Cpx Za    = Zcab * Zport / (Zcab + Zport);
    const Cpx denom = Ze*Zm + Cpx(BL*BL) + Ze*(Sd*Sd*Za);
    // Degenerate solve: no motion. Zin falls back to Re (unloaded voice-coil impedance).
    if (std::abs(denom) < 1e-100) return { Cpx(0.0), Cpx(0.0), m.Re };
    const Cpx v   = Cpx(BL) / denom;
    const Cpx Up  = (Sd * v * Za) / Zport;
    const Cpx Zmot = Zm + Cpx(Sd*Sd)*Za;
    const double Zin = ds.zScale * std::abs(Ze + Cpx(BL*BL) / Zmot);   // per amp
    return { Sd * v, Up, Zin };
}
inline PortCoreResult portCore(const BoxModel &m, double f, const Cpx &Zport)
{ return portCore(m, f, Zport, chamberOf(m.volumeL, m.stuffing_kgm3)); }

// Decomposed acoustic output: cone = Sd·v,  port = Up
struct PortedAmps { Cpx cone, port; };

/// Per 1 V RMS; `u` is the port air speed at the power solved for, RMS (the
/// loss model works in RMS). portAirVelocity() gives the peak.
struct PortedSolution { Cpx cone, port; double Zin; double u; };

// Fixed-point solve: port loss depends on velocity u, and u depends on the
// drive voltage (driveVoltage(): `power` is the TOTAL into the system, Zin what
// one amp sees). Iterate to convergence using under-relaxation
// (alpha=0.5) to guarantee contraction for small port areas / high power where the
// plain map has gain >1 and diverges. Cold start u=0; tolerance 1e-4 relative.
inline PortedSolution portedSolve(const BoxModel &m, double f, double power)
{
    if (!hasPortedData(m)) return { Cpx(0.0), Cpx(0.0), m.Re, 0.0 };
    const int    N  = std::max(1, m.numPorts);
    const double Ap = std::max(portArea_m2(m), 1e-9);
    constexpr double alpha = 0.5;   // under-relaxation: damps the u-update for stability
    const Chamber box = chamberOf(m.volumeL, m.stuffing_kgm3);
    double u = 0.0;
    PortCoreResult c{};             // populated on the first loop iteration (cold start u=0)
    for (int i = 0; i < 24; ++i) {
        c = portCore(m, f, portZ(m, f, u, box), box);
        const double V = driveVoltage(m, power, c.Zin);
        const double target = std::abs(c.port) * V / (N * Ap);
        const double u_new  = u + alpha * (target - u);   // relaxed step toward fixed point
        if (std::abs(u_new - u) <= 1e-4 * std::max(u_new, 1.0)) { u = u_new; break; }
        u = u_new;
    }
    // Recompute c with the final converged u so cone/port/Zin are self-consistent.
    c = portCore(m, f, portZ(m, f, u, box), box);
    return { c.cone, c.port, c.Zin, u };
}

inline PortedAmps portedAmplitudes(const BoxModel &m, double f, double power)
{ auto s = portedSolve(m, f, power); return { s.cone, s.port }; }

// Total radiated acoustic volume velocity.
// Cone and port are acoustically anti-phase: positive cone velocity (inward)
// compresses the box, driving the port outward. From the listener the cone
// contribution is −Sd·v and the port is +Up, so the net is proportional to
// Sd·v − Up.  Using the opposite sign would give a null at ≈√2·fb and only
// a 12 dB/oct rolloff below fb instead of the correct 24 dB/oct (4th order).
inline Cpx portedUa(const BoxModel &m, double f, double power)
{ auto a = portedAmplitudes(m, f, power); return a.cone - a.port; }

// ω·|Ua|  (total, cone-only, port-only) — unnormalised far-field pressure proxy
inline double portedSplRaw(const BoxModel &m, double f, double power)
{ return (2.0*PI*f) * std::abs(portedUa(m, f, power)); }

inline double portedConeSplRaw(const BoxModel &m, double f, double power)
{ auto a = portedAmplitudes(m, f, power); return (2.0*PI*f) * std::abs(a.cone); }

inline double portedPortSplRaw(const BoxModel &m, double f, double power)
{ auto a = portedAmplitudes(m, f, power); return (2.0*PI*f) * std::abs(a.port); }

// Group delay [ms] via numerical phase derivative of Ua
inline double portedGroupDelay(const BoxModel &m, double f, double power)
{
    const double df = std::max(f * 0.002, 0.02);
    const Cpx ua1 = portedUa(m, f + df, power);
    const Cpx ua2 = portedUa(m, f - df, power);
    if (std::abs(ua1) < 1e-100 || std::abs(ua2) < 1e-100) return 0.0;
    // Group delay τ = −dφ/dω.  Central-difference: dφ ≈ arg(conj(ua2)·ua1)
    // which equals φ(f+df)−φ(f−df).  For a causal system the phase decreases
    // with frequency, so dφ/dω < 0 and τ = −dφ/dω > 0.
    const double dphi   = std::arg(std::conj(ua2) * ua1);
    const double domega = 2.0*PI * 2.0*df;
    return -dphi / domega * 1000.0;   // negate: τ = −dφ/dω, result in ms
}

// Input electrical impedance magnitude [Ω] for a ported box
inline double portedImpedance(const BoxModel &m, double f, double power)
{ if (!hasPortedData(m)) return m.Re; return portedSolve(m, f, power).Zin; }

// Peak port air velocity [m/s] at given input power [W]
inline double portAirVelocity(const BoxModel &m, double f, double power)
{ return kPeakOfRms * portedSolve(m, f, power).u; }

inline bool hasPortVelocityData(const BoxModel &m)
{
    return m.encType == BoxModel::EncType::Vented && hasPortedData(m) && m.Re > 0 && portArea_m2(m) > 0;
}

} // namespace pp
