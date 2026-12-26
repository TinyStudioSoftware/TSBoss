#pragma once
#include "plots/modeleval.h"
#include "portgeometry.h"
#include "portphysics.h"
#include <algorithm>
#include <cmath>
#include <vector>

// ─────────────────────────────────────────────────────────────────
//  loudestbox – the sealed or vented box that plays ONE frequency as
//  loud as this driver can, in at most a given volume.
//
//  Not a textbook alignment but a search. Every candidate box is driven
//  until the first limit is met: cone travel (Xmax), air speed in the
//  port as set on the Port tab, or the rated power (Pe, when known).
//  What it radiates then is its score.
//
//  Many boxes score the same: once the cone is at Xmax, a sealed box is
//  as loud as any other, and a box limited by its port likewise. Out of
//  those within kTie_dB of the loudest, take one whose response has no
//  hump beyond kHump_dB (or the smallest hump there is), and of those the
//  smallest. Without that, the answer is a tiny box that booms.
//
//  The driver handed in is the one the simulations see (added mass and
//  mounting baked in). The subsonic filter is left out: it is there to
//  protect the box, not to shape it.
// ─────────────────────────────────────────────────────────────────
namespace loudest {

enum class Limit { None, Travel, Port, Power };

/// What a box can do at one frequency.
struct Output {
    double db     = -1e9;            ///< loudest level at 1 m, half space [dB]
    double powerW = 0.0;             ///< total power that takes
    Limit  limit  = Limit::None;
};

struct Result {
    bool   ok = false;
    double volumeL = 0.0;
    double fb = 0.0;                 ///< vented only
    double humpDb = 0.0;             ///< highest point of the response over its midband
    Output out;
};

inline constexpr double kTie_dB      = 0.25;
inline constexpr double kHump_dB     = 1.3;   ///< a sealed box of Qtc 1.0
inline constexpr double kPortShare   = 0.2;   ///< most of the box its port may fill with air
inline constexpr double kMinPort_m   = 0.01;
inline constexpr double kNoRating_W  = 2e4;   ///< Pe unknown: travel or the port decides

/// Peak cone travel [mm], peak port air speed [m/s] and level [dB] at power P.
struct Drive { double travel_mm = 0.0, speed = 0.0, db = -1e9; };

inline Drive driveAt(const BoxModel &m, double f, double P)
{
    Drive d;
    const double w = 2.0 * pp::PI * f;
    double Urms = 0.0;                             // net volume velocity [m³/s]
    if (isVented(m)) {
        const pp::PortedSolution s = pp::portedSolve(m, f, P);
        const double V  = pp::driveVoltage(m, P, s.Zin);
        d.travel_mm = kPeakOfRms * std::abs(s.cone) / pp::driverScaling(m).Sd * V / w * 1e3;
        d.speed     = kPeakOfRms * s.u;
        Urms        = std::abs(s.cone - s.port) * V;
    } else {
        d.travel_mm = coneDisplacement_mm(m, f, P);
        Urms        = d.travel_mm / kPeakOfRms * 1e-3 * w * pp::driverScaling(m).Sd;
    }
    if (Urms > 0.0) d.db = levelOfFlowDb(f, Urms);
    return d;
}

/// Drive the box at f until something gives.
inline Output outputAt(const BoxModel &m, double f)
{
    Output o;
    const double rated = thermalPowerLimit(m);
    const double chuff = pp::chuffLimit(m.portFlare);
    const auto within = [&](const Drive &d)
    { return d.travel_mm <= m.xmax_mm && d.speed <= chuff; };

    double hi = rated > 0.0 ? rated : kNoRating_W, lo = hi * 1e-7;
    Drive at = driveAt(m, f, hi);
    if (within(at)) {
        o.powerW = hi; o.db = at.db;
        o.limit  = rated > 0.0 ? Limit::Power : Limit::None;
        return o;
    }
    for (int i = 0; i < 18; ++i) {
        const double mid = std::sqrt(lo * hi);
        const Drive d = driveAt(m, f, mid);
        if (within(d)) lo = mid;
        else { hi = mid; at = d; }
    }
    o.limit  = at.travel_mm > m.xmax_mm ? Limit::Travel : Limit::Port;
    o.powerW = lo;
    o.db     = driveAt(m, f, lo).db;
    return o;
}

/// How far the small-signal response rises above its midband [dB].
inline double humpDb(const BoxModel &m)
{
    if (isSealed(m)) {
        const double q2 = m.Qtc * m.Qtc;
        return q2 <= 0.5 ? 0.0 : 10.0 * std::log10(q2 * q2 / (q2 - 0.25));
    }
    const double ref = pp::portedSplRaw(m, 1000.0, 0.0);
    double top = ref;
    for (double f = 0.4 * std::min(m.fs, m.fb); f < 500.0; f *= 1.04)
        top = std::max(top, pp::portedSplRaw(m, f, 0.0));
    return ref > 0.0 ? 20.0 * std::log10(top / ref) : 0.0;
}

/// Can the port that is set on the Port tab be built for this box?
inline bool portFits(const BoxModel &m)
{
    const portgeo::PortSpec p = portgeo::mainPort(m);
    const double len = portgeo::portLength(p).physical_m;
    return len >= kMinPort_m
        && len * portgeo::area_m2(p) * p.count <= kPortShare * m.volumeL * 1e-3;
}

inline Result find(BoxModel m, double f, double maxVolumeL)
{
    Result best;
    const bool vented = isVented(m);
    if ((!vented && !isSealed(m)) || f <= 0.0 || maxVolumeL <= 0.0 || m.xmax_mm <= 0.0) return best;

    std::vector<Result> all;
    const auto consider = [&](double volume, double fb) {
        m.volumeL = volume;
        if (vented) {
            m.fb = fb;
            if (!pp::hasPortedData(m) || !portFits(m)) return;
        } else {
            const pp::SealedSystem s = pp::sealedSystem(m);
            m.alpha = s.alpha; m.Fc = s.Fc; m.Qtc = s.Qtc;
            if (!hasSystemZData(m)) return;
        }
        Result r;
        r.ok = true; r.volumeL = volume; r.fb = vented ? fb : 0.0;
        r.out = outputAt(m, f);
        all.push_back(r);
    };

    // From a tenth of the volume allowed up to all of it; tunings around f.
    constexpr int kVolumes = 32;
    for (int i = 0; i <= kVolumes; ++i) {
        const double v = maxVolumeL * std::pow(10.0, double(i) / kVolumes - 1.0);
        if (!vented) { consider(v, 0.0); continue; }
        for (double k = 0.60; k < 1.51; k *= 1.03) consider(v, k * f);
    }
    if (all.empty()) return best;

    double top = -1e9;
    for (const Result &r : all) top = std::max(top, r.out.db);
    double bestCost = 1e9;
    for (Result &r : all) {                         // smallest volume first
        if (r.out.db < top - kTie_dB) continue;
        m.volumeL = r.volumeL;
        if (vented) m.fb = r.fb;
        else        m.Qtc = pp::sealedSystem(m).Qtc;
        r.humpDb = humpDb(m);
        const double cost = std::max(r.humpDb, kHump_dB);
        // Same box size, same class: the louder tuning.
        const bool sameSize = best.ok && r.volumeL == best.volumeL;
        if (cost < bestCost - 1e-3
            || (sameSize && cost < bestCost + 1e-3 && r.out.db > best.out.db)) {
            best = r; bestCost = cost;
        }
    }
    return best;
}

} // namespace loudest
