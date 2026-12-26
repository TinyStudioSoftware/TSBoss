#pragma once
#include <cmath>

// ─────────────────────────────────────────────────────────────────
//  stuffing – damping wool in the air of an enclosure. Pure.
//
//  One figure describes it everywhere: how much wool per volume of air,
//  in kg/m³ (the same number as grams per litre). The transmission line
//  uses it as a flow resistance along the duct (linephysics.h); a box
//  chamber is small next to the wavelength, so there it comes down to
//  two lumped effects:
//
//  1. The air gets springier. Fibres take up the heat of compression,
//     which moves the air from adiabatic toward isothermal: the chamber
//     acts like a larger one. The ceiling is γ = 1.4 (+40 %); real wool
//     is too coarse to get there, and filled boxes measure 15 to 25 %
//     (Small, "Closed-Box Loudspeaker Systems", JAES 1972). The fit below
//     is an estimate inside that range: +14 % at 8 kg/m³, +21 % at 16,
//     +24 % at 30. The wool and how it is packed move the true figure.
//
//  2. It costs energy. Air moving through the wool meets a resistance in
//     series with the chamber's compliance. It is the low-frequency limit
//     of the stuffed-duct model, a closed duct of length L and section S:
//
//         Z = 1/(jωC) + σ·L/(3·S)        σ = flow resistivity
//
//     taken for a chamber as deep as it is wide, L = ∛V, so that the
//     acoustics keep depending on the volume alone:  Rab = σ / (3·∛V).
//     A test holds it against the duct model. In the usual terms it is
//     the absorption Q of a box: about 77 lightly lined, 28 half filled,
//     10 filled (40 L at 40 Hz and 4, 8 and 16 kg/m³).
//
//  Not modelled: the weight of wool that moves with the air, and wool in
//  front of a port, which chokes it far more than this even spread does.
// ─────────────────────────────────────────────────────────────────
namespace stuffing {

/// Flow resistivity [N·s/m⁴] of polyester wool packed to `density` [kg/m³]:
/// an engineering fit, σ ≈ 25·d^1.4 (10 kg/m³ → about 630, 24 → about 2100).
inline double flowResistivity(double density_kgm3)
{
    if (density_kgm3 <= 0.0) return 0.0;
    return 25.0 * std::pow(density_kgm3, 1.4);
}

/// How far the compression has moved from adiabatic (0) to isothermal (1).
inline double isothermalFraction(double density_kgm3)
{
    if (density_kgm3 <= 0.0) return 0.0;
    return 0.7 * (1.0 - std::exp(-density_kgm3 / 8.0));
}

/// The chamber acts like one this many times larger. Exactly 1 when empty.
inline double apparentVolumeFactor(double density_kgm3)
{
    if (density_kgm3 <= 0.0) return 1.0;
    constexpr double gamma = 1.4;
    return gamma / (gamma - (gamma - 1.0) * isothermalFraction(density_kgm3));
}

/// Acoustic resistance [Pa·s/m³] in series with the compliance of a stuffed
/// chamber of `volume_m3`. 0 when empty.
inline double chamberResistance(double volume_m3, double density_kgm3)
{
    if (volume_m3 <= 0.0 || density_kgm3 <= 0.0) return 0.0;
    return flowResistivity(density_kgm3) / (3.0 * std::cbrt(volume_m3));
}

/// Wool to buy [g] for `volume_L` of air: litres × kg/m³ is grams.
inline double mass_g(double volume_L, double density_kgm3)
{
    return volume_L > 0.0 && density_kgm3 > 0.0 ? volume_L * density_kgm3 : 0.0;
}

} // namespace stuffing
