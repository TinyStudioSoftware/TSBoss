#pragma once
#include "boxmodel.h"
#include "mounting.h"
#include <cmath>

// ─────────────────────────────────────────────────────────────────
//  effectivemodel – the driver the simulations actually see.
//
//  A BoxModel holds the driver as entered (the record's T/S values)
//  plus modifiers: added cone mass and the mounting mode. The
//  simulations know nothing about either, so both are baked into a
//  copy before any curve or scalar is computed. Everything that
//  plots or reports a model — the on-screen plots, the PDF report —
//  must go through simulated() so they agree with each other.
// ─────────────────────────────────────────────────────────────────

namespace effmodel {

/// Added-mass transform — bake an addedMass_g value into the bare T/S so
/// the rest of the simulation can stay mass-agnostic. Cms / Re / BL / Sd /
/// Vas are unchanged. Idempotent: returns a copy with addedMass_g cleared,
/// so applying twice is a no-op.
inline BoxModel withEffectiveMass(BoxModel m)
{
    if (m.addedMass_g <= 0.0 || m.mms_g <= 0.0) {
        m.addedMass_g = 0.0;
        return m;
    }
    const double r    = (m.mms_g + m.addedMass_g) / m.mms_g;   // > 1
    const double sr   = std::sqrt(r);
    if (m.fs  > 0) m.fs  /= sr;
    if (m.Qms > 0) m.Qms *= sr;
    if (m.Qes > 0) m.Qes *= sr;
    m.mms_g += m.addedMass_g;
    if (m.Qms > 0 && m.Qes > 0)
        m.Qts = (m.Qms * m.Qes) / (m.Qms + m.Qes);
    m.addedMass_g = 0.0;
    return m;
}

/// The model as the simulations must see it: added cone mass and the
/// mounting mode (isobaric pair) baked in, with the results recalculate()
/// stored on the original (Fc, Qtc, f3, η, SPL, …) carried over untouched.
inline BoxModel simulated(const BoxModel &m)
{
    BoxModel mm = mounting::withMounting(withEffectiveMass(m));
    mm.alpha = m.alpha; mm.Fc = m.Fc; mm.Qtc = m.Qtc;
    mm.f3 = m.f3; mm.eta = m.eta; mm.spl = m.spl;
    mm.portF1H = m.portF1H; mm.portF2H = m.portF2H;
    return mm;
}

} // namespace effmodel
