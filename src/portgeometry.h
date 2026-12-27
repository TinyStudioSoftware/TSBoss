#pragma once
#include "boxmodel.h"
#include "portphysics.h"
#include <algorithm>
#include <cmath>

// ─────────────────────────────────────────────────────────────────
//  portgeometry – the physical port a tuning needs.
//
//  One place for "how long must this port be": the Port tab readout
//  and the enclosure diagram both use it, so the drawing can never
//  disagree with the number beside it. Pure functions, no UI.
//
//      Lp = Map·Ap/ρ − Δl        Map = 1 / (ωb²·Cab), Cab = Vb / (ρc²)
//
//  End correction Δl (both ends together), De = equivalent diameter:
//    round port  0.732·De  with the inner end free in the box,
//                rising to 0.8216·De as the tube is inserted (both
//                ends then behave as flanged);
//    rect port   by the number of enclosure walls it shares:
//                0.732 / 0.8216 / 0.8730 / 0.8860 · De  for 0–3 walls.
// ─────────────────────────────────────────────────────────────────

namespace portgeo {

/// Which ends of a port are flared. BoxModel::portFlare: 0 none, 1 the outer
/// (baffle-side) end, 2 both ends.
inline bool flaredOuter(int portFlare) { return portFlare >= 1; }
inline bool flaredInner(int portFlare) { return portFlare >= 2; }


struct PortSpec {
    bool   valid     = false;   ///< this enclosure type has such a port
    int    shape     = 0;       ///< 0 = round, 1 = rectangular
    double width_m   = 0.0;     ///< round: inner diameter; rect: width
    double height_m  = 0.0;     ///< rect: height
    int    count     = 1;       ///< identical parallel ports
    int    walls     = 0;       ///< rect: enclosure walls shared (0–3)
    double insert_m  = 0.0;     ///< round: how far the tube reaches into the box
    double wall_m    = 0.0;     ///< round: tube wall thickness
    int    flare     = 0;       ///< 0 straight, 1 outer end, 2 both ends
    double volume_m3 = 0.0;     ///< chamber the port tunes, as large as it acts (stuffing included)
    double fb        = 0.0;     ///< tuning frequency [Hz]
};

/// Cross-section of ONE port [m²].
inline double area_m2(const PortSpec &p)
{
    if (p.shape == 0) return pp::PI * (p.width_m / 2.0) * (p.width_m / 2.0);
    return p.width_m * p.height_m;
}

/// Diameter of the circle with the same area (the port itself when round).
inline double equivDiameter_m(const PortSpec &p)
{
    return p.shape == 0 ? p.width_m : 2.0 * std::sqrt(std::max(area_m2(p), 0.0) / pp::PI);
}

struct PortLength {
    double effective_m     = 0.0;   ///< acoustic length = physical + end correction
    double endCorrection_m = 0.0;
    double physical_m      = 0.0;   ///< what gets built; ≤ 0 when the port is too small to tune this high
};

inline PortLength portLength(const PortSpec &p)
{
    PortLength out;
    const double Ap = area_m2(p);
    if (!p.valid || p.volume_m3 <= 0.0 || p.fb <= 0.0 || Ap <= 0.0) return out;

    const double De       = equivDiameter_m(p);
    const double Cab      = p.volume_m3 / (pp::RHO * pp::g_C * pp::g_C);
    const double omega_b  = 2.0 * pp::PI * p.fb;
    const double MapTotal = 1.0 / (omega_b * omega_b * Cab);
    out.effective_m = std::max(1, p.count) * MapTotal * Ap / pp::RHO;

    if (p.shape == 0) {
        // Two-pass: the insertion ratio is resolved against the length at 0 %
        // insertion, which avoids a circular dependency.
        const double ec0   = 0.732  * De;    // outer flanged, inner free
        const double ec100 = 0.8216 * De;    // both ends flanged
        const double base  = out.effective_m - ec0;
        const double r     = base > 0.0 ? std::clamp(p.insert_m / base, 0.0, 1.0) : 0.0;
        out.endCorrection_m = ec0 + (ec100 - ec0) * r;
    } else {
        static constexpr double kByWalls[] = { 0.732, 0.8216, 0.8730, 0.8860 };
        out.endCorrection_m = kByWalls[std::clamp(p.walls, 0, 3)] * De;
    }
    out.physical_m = out.effective_m - out.endCorrection_m;
    return out;
}

/// Resonance n (1, 2, …) of the port as an organ pipe open at both ends:
///     f = n·c / (2·L)      L = effective length, end correction included
/// 0 when there is no such port.
inline double pipeResonance(const PortLength &len, int n)
{ return len.effective_m > 0.0 ? n * pp::g_C / (2.0 * len.effective_m) : 0.0; }

/// The port the Port tab's main controls describe:
///   vented  – the box's port;
///   BP4     – the FRONT chamber's port (edited through the same controls);
///   BP6     – the REAR chamber's port.
/// Invalid for enclosure types without a port.
inline PortSpec mainPort(const BoxModel &m)
{
    using ET = BoxModel::EncType;
    PortSpec p;
    if (m.encType != ET::Vented && m.encType != ET::Bandpass4 && m.encType != ET::Bandpass6)
        return p;
    const bool bp4 = m.encType == ET::Bandpass4;
    p.valid     = true;
    p.shape     = m.portShape == 1 ? 1 : 0;
    p.width_m   = m.portWidth_mm  / 1000.0;
    p.height_m  = m.portHeight_mm / 1000.0;
    p.count     = std::max(1, m.numPorts);
    p.walls     = m.portWalls;
    p.insert_m  = m.portInsertDepth_mm / 1000.0;
    p.wall_m    = m.portWallThick_mm   / 1000.0;
    p.flare     = m.portFlare;
    // Stuffing makes the chamber act larger, so the same tuning takes a
    // shorter port (pp::portZ tunes against the same compliance).
    p.volume_m3 = (bp4 ? pp::apparentVolume_L(m.volumeFront_L, m.stuffingFront_kgm3)
                       : pp::apparentVolume_L(m.volumeL,       m.stuffing_kgm3)) * 1e-3;
    p.fb        = bp4 ? m.fbFront : m.fb;
    return p;
}

/// The BP6 front-chamber port. Invalid for every other type.
inline PortSpec frontPort(const BoxModel &m)
{
    PortSpec p;
    if (m.encType != BoxModel::EncType::Bandpass6) return p;
    p.valid     = true;
    p.shape     = m.portFrontShape == 1 ? 1 : 0;
    p.width_m   = m.portFrontWidth_mm  / 1000.0;
    p.height_m  = m.portFrontHeight_mm / 1000.0;
    p.count     = std::max(1, m.numPortsFront);
    p.walls     = m.portFrontWalls;
    p.insert_m  = m.portFrontInsertDepth_mm / 1000.0;
    p.wall_m    = m.portFrontWallThick_mm   / 1000.0;
    p.flare     = m.portFrontFlare;
    p.volume_m3 = pp::apparentVolume_L(m.volumeFront_L, m.stuffingFront_kgm3) * 1e-3;
    p.fb        = m.fbFront;
    return p;
}

} // namespace portgeo
