#pragma once
#include "tscalculator.h"

// ─────────────────────────────────────────────────────────────────
//  dualcoil – one driver, two equal voice coils, wired in series or in
//  parallel. Pure arithmetic, no UI.
//
//  Everything TSBoss stores and simulates is "as connected": Rₑ, BL and Lₑ
//  are what the amplifier sees for the wiring in use. Rewiring the coils
//  changes only those three (and what belongs to them, Znom and KLe):
//
//               one coil   series   parallel
//      Rₑ          R         2R       R/2
//      BL          B         2B       B
//      Lₑ          –         4L'      L'        (both coils share one gap)
//
//  Series has four times the resistance and twice the BL, so BL²/Rₑ, and
//  with it Qes, Qts and the sensitivity for 1 W, is the same either way.
//
//  That is also what gives a datasheet away: BL and Qes together say which
//  connected Rₑ they were measured with.
// ─────────────────────────────────────────────────────────────────
namespace dualcoil {

enum class Wiring { Series = 0, Parallel = 1 };   ///< values as in DriverRecord::dvcWiring

inline Wiring other(Wiring w)
{ return w == Wiring::Series ? Wiring::Parallel : Wiring::Series; }

inline double connectedRe(double oneCoil, Wiring w)
{ return w == Wiring::Series ? oneCoil * 2.0 : oneCoil / 2.0; }

inline double oneCoilRe(double connected, Wiring w)
{ return w == Wiring::Series ? connected / 2.0 : connected * 2.0; }

/// Factor on BL when the coils are rewired from one wiring to the other.
inline double blFactor(Wiring from, Wiring to)
{ return from == to ? 1.0 : to == Wiring::Series ? 2.0 : 0.5; }

/// The same for every impedance: Rₑ, Lₑ, KLe, Znom.
inline double impedanceFactor(Wiring from, Wiring to)
{ return blFactor(from, to) * blFactor(from, to); }

/// Connected Rₑ [Ω] that BL [Tm] and Qes belong to; 0 when a value is missing.
/// fs in Hz, mms in kg.
inline double impliedRe(double fs, double mms, double Qes, double BL)
{
    if (fs <= 0.0 || mms <= 0.0 || Qes <= 0.0 || BL <= 0.0) return 0.0;
    return BL * BL * Qes / (2.0 * TSCalculator::PI * fs * mms);
}

enum class Fit {
    Unknown,       ///< not enough values to tell
    Matches,       ///< BL and Qes belong to the Rₑ entered
    OtherWiring,   ///< … to the same two coils in the other wiring
    OneCoil,       ///< … to twice or half of it: Rₑ is probably one coil's
    Neither        ///< … to something else; a value is mistyped
};

/// What BL and Qes (as `implied`, from impliedRe) say about the connected `Re`
/// entered for wiring `w`. The candidates are a factor of two apart, so ±30 %
/// separates them cleanly and still forgives a datasheet's rounding.
inline Fit judge(double Re, double implied, Wiring w)
{
    if (Re <= 0.0 || implied <= 0.0) return Fit::Unknown;
    const auto is = [q = implied / Re](double target)
    { return q > target / 1.3 && q < target * 1.3; };
    if (is(1.0))                                  return Fit::Matches;
    if (is(impedanceFactor(w, other(w))))         return Fit::OtherWiring;
    if (is(2.0) || is(0.5))                       return Fit::OneCoil;
    return Fit::Neither;
}

} // namespace dualcoil
