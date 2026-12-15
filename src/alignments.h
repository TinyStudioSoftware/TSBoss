#pragma once
#include "bandpassalign.h"
#include "boxmodel.h"
#include "effectivemodel.h"
#include <QList>
#include <QString>
#include <algorithm>
#include <cmath>

// ─────────────────────────────────────────────────────────────────
//  alignments – textbook starting points for an enclosure.
//
//  Given the model as entered, suggest() says what each alignment that
//  suits its enclosure type would set, BEFORE anything is changed, so the
//  UI can show the outcome instead of a bare name. Computed against the
//  driver the simulation sees: added mass and mounting baked in, N
//  drivers sharing the box.
// ─────────────────────────────────────────────────────────────────
namespace alignments {

struct Suggestion {
    QString id;          ///< stable key: "bessel", "butterworth", "b4", "bp4", "bp6"
    QString goal;        ///< what it is good for, in plain words
    QString name;        ///< the textbook name
    bool    ok = false;  ///< false: this driver cannot do it, see `why`
    QString why;
    double  volumeL = 0.0;        ///< box, or rear chamber
    double  volumeFrontL = 0.0;   ///< bandpass only
    double  fb = 0.0;             ///< vented, or rear port of a 6th-order box
    double  fbFront = 0.0;        ///< bandpass only
};

inline BoxModel effectiveDriver(const BoxModel &m)
{ return mounting::withMounting(effmodel::withEffectiveMass(m)); }

inline QString qtsProblem(double qts, double limit)
{
    if (qts <= 0.0) return QStringLiteral("Choose a driver first");
    return QString("Needs Qts below %1; this driver has %2")
        .arg(limit, 0, 'f', 2).arg(qts, 0, 'f', 2);
}

/// Sealed box with the given system Q.
inline Suggestion sealedFor(const BoxModel &m, double qtc)
{
    Suggestion s;
    const BoxModel d   = effectiveDriver(m);
    const double   vas = d.Vas_L * std::max(1, d.numDrivers);
    if (d.Qts <= 0.0 || d.Qts >= qtc || vas <= 0.0) {
        s.why = qtsProblem(d.Qts, qtc);
        return s;
    }
    s.volumeL = vas / ((qtc / d.Qts) * (qtc / d.Qts) - 1.0);
    s.ok = true;
    return s;
}

/// Vented box, 4th-order Butterworth: α ≈ (0.4/Qts)^2.87, fb/fs ≈ (Qts/0.4)^0.32
/// (fits to Small's 1973 tables for QL = 7).
inline Suggestion ventedB4(const BoxModel &m)
{
    Suggestion s;
    const BoxModel d   = effectiveDriver(m);
    const double   vas = d.Vas_L * std::max(1, d.numDrivers);
    if (d.Qts <= 0.0 || d.Qts > 0.6 || vas <= 0.0 || d.fs <= 0.0) {
        s.why = qtsProblem(d.Qts, 0.6);
        return s;
    }
    s.volumeL = vas / std::pow(0.4 / d.Qts, 2.87);
    s.fb      = d.fs * std::pow(d.Qts / 0.4, 0.32);
    s.ok = true;
    return s;
}

inline Suggestion bandpass4Flat(const BoxModel &m)
{
    Suggestion s;
    const BoxModel d = effectiveDriver(m);
    const pp::BP4FlatResult r = pp::bp4MaxFlat(d);
    if (!r.ok) { s.why = qtsProblem(d.Qts, 0.707); return s; }
    s.volumeL = r.Vr_L; s.volumeFrontL = r.Vf_L; s.fbFront = r.fbFront;
    s.ok = true;
    return s;
}

inline Suggestion bandpass6Flat(const BoxModel &m)
{
    Suggestion s;
    const BoxModel d = effectiveDriver(m);
    const pp::BP6FlatResult r = pp::bp6MaxFlat(d);
    if (!r.ok) { s.why = qtsProblem(d.Qts, 0.707); return s; }
    s.volumeL = r.Vr_L; s.volumeFrontL = r.Vf_L; s.fb = r.fbRear; s.fbFront = r.fbFront;
    s.ok = true;
    return s;
}

/// Every alignment that suits the model's enclosure type, best first.
inline QList<Suggestion> suggest(const BoxModel &m)
{
    QList<Suggestion> out;
    auto add = [&out](Suggestion s, const char *id, const char *goal, const char *name) {
        s.id = id; s.goal = QString::fromUtf8(goal); s.name = QString::fromUtf8(name);
        out.append(s);
    };
    switch (m.encType) {
    case BoxModel::EncType::Sealed:
        add(sealedFor(m, 0.7071), "butterworth", "Flattest response", "Butterworth, Qtc 0.707");
        add(sealedFor(m, 0.5774), "bessel", "Tightest transients", "Bessel, Qtc 0.577");
        break;
    case BoxModel::EncType::Vented:
        add(ventedB4(m), "b4", "Flat, extended bass", "4th-order Butterworth (B4)");
        break;
    case BoxModel::EncType::Bandpass4:
        add(bandpass4Flat(m), "bp4", "Flattest passband", "Maximally flat, equal chambers");
        break;
    case BoxModel::EncType::Bandpass6:
        add(bandpass6Flat(m), "bp6", "Flattest passband", "Maximally flat, equal chambers");
        break;
    default:
        break;
    }
    return out;
}

/// Write a suggestion into a model.
inline void apply(const Suggestion &s, BoxModel &m)
{
    if (!s.ok) return;
    m.volumeL = s.volumeL;
    if (s.volumeFrontL > 0.0) m.volumeFront_L = s.volumeFrontL;
    if (s.fb > 0.0)           m.fb = s.fb;
    if (s.fbFront > 0.0)      m.fbFront = s.fbFront;
}

/// True when the model already has the suggested values (to 1 %).
inline bool matches(const Suggestion &s, const BoxModel &m)
{
    auto same = [](double want, double have) {
        return want <= 0.0 || std::abs(have - want) <= 0.01 * want;
    };
    return s.ok && same(s.volumeL, m.volumeL) && same(s.volumeFrontL, m.volumeFront_L)
        && same(s.fb, m.fb) && same(s.fbFront, m.fbFront);
}

} // namespace alignments
