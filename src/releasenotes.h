#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

// ─────────────────────────────────────────────────────────────────
//  Release notes – what each version changed, for the person using it.
//
//  Shown under About → What's new. Newest first. The first entry must be
//  the version in CMakeLists.txt; releasenotes_tests fails when a release
//  is made without one.
// ─────────────────────────────────────────────────────────────────
namespace releasenotes {

struct Release {
    QString     version;   ///< as in CMakeLists.txt, e.g. "1.5.0"
    QString     date;      ///< as shown, e.g. "16 December 2026"
    QStringList changes;
};

inline const QVector<Release> &all()
{
    static const QVector<Release> list = {
        {"1.6.0", "27 December 2026", {
            "Stuffing for sealed, ported and bandpass boxes: the box acts larger, its "
            "resonance is damped and the port comes out shorter.",
            "New suggested size, “Loudest at … Hz”: the sealed or ported box that plays "
            "one frequency as loud as the driver can, in the space you have.",
            "Corrected: cone travel and port air speed were shown about 30 % too low. "
            "The power allowed before Xmax or port noise was twice too high. Check "
            "designs that run close to a limit; saved models show different numbers.",
            "Corrected: the Max SPL plot was off by several dB near the impedance peaks.",
            "Corrected: the suggested tuning of ported boxes. It gave a boomy box for "
            "drivers with a Qts above 0.4 and too little bass below that. Saved boxes "
            "keep their old tuning until you use the suggestion again.",
            "Corrected: the port's pipe resonance was the second one, an octave above "
            "where the port starts to ring. The first and second are both shown now.",
        }},
        {"1.5.1", "17 December 2026", {
            "Dual voice coils: type the resistance of one coil and choose the wiring. "
            "TSBoss says which wiring a datasheet's BL is for, and switching between "
            "series and parallel converts Rₑ, BL and Lₑ together.",
            "CSV files keep the dual voice coil setting.",
            "The version is shown in the sidebar; click it for this list.",
            "Corrected: the Zmin voltage field dropped digits while typing, in Quick "
            "Measurement and in the wizard. Check f₃ and Lₑ of drivers measured "
            "with an earlier version.",
            "Corrected: the Integrity Check table was hard to read in the dark theme.",
            "Linux: runs on older systems too, from Ubuntu 22.04, and the Educate page "
            "is included.",
            "Corrected: the quarter-wave frequency of stuffed transmission lines. It "
            "reads “damped” when the stuffing absorbs the resonance.",
        }},
        {"1.5.0", "16 December 2026", {
            "New enclosure type: transmission line.",
            "Enclosure page rebuilt: the results and the drawing stay in view beside "
            "the Driver, Enclosure and Port tabs.",
            "Suggested box sizes say what they are for and what they will set.",
            "Drag the numbers beside or below a plot to change its scale; "
            "“Lock scale” keeps it.",
            "Enclosures are drawn to scale, and you can enter the inside dimensions.",
            "PDF report redone: a summary page, larger text and a glossary.",
            "Corrected: cone travel and maximum SPL with several drivers, port "
            "compression with several ports, and the port of 4th-order bandpass "
            "boxes. Results for those models differ from 1.4.0.",
        }},
        {"1.4.0", "1 August 2026", {
            "Guided wizard reworked: clearer steps, a circuit diagram and "
            "measuring advice.",
            "Your usual measurement settings can be stored under Advanced Settings.",
            "Educate button: opens the interactive Thiele/Small report.",
            "Nominal impedance and sensitivity are filled in when they are missing.",
            "Number columns in the driver database sort by value.",
        }},
        {"1.3.0", "30 July 2026", {
            "Cabin gain: see the response as heard inside a car.",
            "Isobaric (compound) driver mounting.",
        }},
        {"1.2.1", "24 July 2026", {
            "Warnings when driver parameters contradict each other.",
            "Both the point and the comma work as decimal separator.",
            "New app icon.",
        }},
        {"1.2.0", "12 June 2026", {
            "New plots: impedance and maximum SPL.",
            "Subsonic high-pass filter and a thermal power limit.",
            "Filter drivers by parameter range and compare them side by side.",
            "Keyboard shortcuts.",
        }},
        {"1.1.0", "22 May 2026", {
            "PDF report.",
            "Light and dark theme.",
            "Several drivers per box, with a choice of wiring.",
        }},
        {"1.0.0", "7 May 2026", {
            "First version: driver database, guided wizard and enclosure modeller.",
        }},
    };
    return list;
}

/// Release date of @p version, empty when there is no entry for it.
inline QString dateOf(const QString &version)
{
    for (const Release &r : all())
        if (r.version == version) return r.date;
    return {};
}

/// The whole history as rich text, the running version marked.
inline QString html(const QString &runningVersion)
{
    QString out;
    for (const Release &r : all()) {
        out += QStringLiteral("<h4>Version %1 &nbsp;&middot;&nbsp; %2%3</h4><ul>")
                   .arg(r.version.toHtmlEscaped(), r.date.toHtmlEscaped(),
                        r.version == runningVersion
                            ? QStringLiteral(" &nbsp;&middot;&nbsp; this version")
                            : QString());
        for (const QString &c : r.changes)
            out += QStringLiteral("<li>%1</li>").arg(c.toHtmlEscaped());
        out += QStringLiteral("</ul>");
    }
    return out;
}

} // namespace releasenotes
