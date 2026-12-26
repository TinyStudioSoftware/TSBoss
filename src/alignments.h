#pragma once
#include "bandpassalign.h"
#include "boxmodel.h"
#include "effectivemodel.h"
#include "loudestbox.h"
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
//  drivers sharing the box. The volumes are the ones to BUILD: a stuffed
//  box acts larger than it is, so it is suggested that much smaller.
// ─────────────────────────────────────────────────────────────────
namespace alignments {

struct Suggestion {
    QString id;          ///< stable key: "bessel", "butterworth", "b4", "loudest", "bp4", "bp6"
    QString goal;        ///< what it is good for, in plain words
    QString name;        ///< the textbook name
    QString detail;      ///< shown instead of the name when it says more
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
    BoxModel d = effectiveDriver(m);
    d.encType  = BoxModel::EncType::Sealed;
    const double vas = d.Vas_L * std::max(1, d.numDrivers);
    if (d.Qts <= 0.0 || d.Qts >= qtc || vas <= 0.0) {
        s.why = qtsProblem(d.Qts, qtc);
        return s;
    }
    s.volumeL = vas / ((qtc / d.Qts) * (qtc / d.Qts) - 1.0);
    s.ok = true;
    if (d.stuffing_kgm3 <= 0.0 || d.fs <= 0.0) return s;

    // Stuffed: the box acts larger and its wool takes some Q away as well, so
    // the box that lands on this Qtc is smaller than the empty one. Qtc falls
    // steadily as the box grows; halve the range until it is found.
    auto qtcAt = [&d](double litres) { d.volumeL = litres; return pp::sealedSystem(d).Qtc; };
    double lo = s.volumeL * 1e-3, hi = s.volumeL;      // Qtc(lo) > target >= Qtc(hi)
    if (qtcAt(lo) <= qtc) return s;                    // wool this lossy: keep the empty size
    for (int i = 0; i < 60; ++i) {
        const double mid = std::sqrt(lo * hi);
        (qtcAt(mid) > qtc ? lo : hi) = mid;
    }
    s.volumeL = std::sqrt(lo * hi);
    return s;
}

/// Vented box, flat: α ≈ (0.4/Qts)^2.87 and fb/fs ≈ α^0.32, so the tuning FALLS
/// as Qts rises. Exactly B4 at Qts 0.4, near QB3 below it and near C4 above it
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
    s.volumeL = vas / std::pow(0.4 / d.Qts, 2.87)
              / stuffing::apparentVolumeFactor(d.stuffing_kgm3);
    s.fb      = d.fs * std::pow(0.4 / d.Qts, 2.87 * 0.32);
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

/// The box that plays one frequency loudest, within the volume allowed.
inline Suggestion loudestAt(const BoxModel &m)
{
    Suggestion s;
    const BoxModel d = effectiveDriver(m);
    if (d.fs <= 0.0 || d.Qts <= 0.0) { s.why = QStringLiteral("Choose a driver first"); return s; }
    if (d.xmax_mm <= 0.0) {
        s.why = QStringLiteral("Needs the Xmax of this driver");
        return s;
    }
    const loudest::Result r = loudest::find(d, m.loudFreq_Hz, m.loudMaxVolume_L);
    if (!r.ok) {
        s.why = d.encType == BoxModel::EncType::Vented
              ? QStringLiteral("No box this size fits the port; change the port or the volume")
              : QStringLiteral("Needs complete driver values");
        return s;
    }
    s.ok = true;
    s.volumeL = r.volumeL;
    s.fb      = r.fb;
    switch (r.out.limit) {
    case loudest::Limit::Travel: s.detail = "limit: cone travel";  break;
    case loudest::Limit::Port:   s.detail = "limit: port noise";   break;
    case loudest::Limit::Power:  s.detail = "limit: rated power";  break;
    case loudest::Limit::None:   s.detail = "no limit reached";    break;
    }
    if (s.fb > 0.0) s.detail.prepend(QString("Port %1 Hz, ").arg(s.fb, 0, 'f', 1));
    if (r.humpDb >= 3.0)      // loud here because it booms here: say so before it is chosen
        s.detail += QString(", +%1 dB peak").arg(r.humpDb, 0, 'f', 0);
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
        add(loudestAt(m), "loudest", "Loudest at one frequency", "Most output within the limits of the driver");
        break;
    case BoxModel::EncType::Vented:
        add(ventedB4(m), "b4", "Flat, extended bass", "4th-order Butterworth (B4)");
        add(loudestAt(m), "loudest", "Loudest at one frequency", "Most output within the limits of driver and port");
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
