// Draggable plot scales (plots/axisscale.h) and sizing suggestions
// (alignments.h): the pure logic behind two interactive parts of the
// enclosure page.
#include "alignments.h"
#include "plots/axisscale.h"
#include <cmath>
#include <cstdio>

using namespace axisscale;

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}
static bool near(double a, double b, double tol = 1e-9) { return std::abs(a - b) <= tol; }
static double at(Range r, double t) { return r.lo + t * r.span(); }

static BoxModel driver()
{
    BoxModel m;                       // an 8-inch woofer
    m.fs = 41.6; m.Vas_L = 15.9; m.Qts = 0.350; m.Qes = 0.370; m.Qms = 5.46;
    m.Re = 3.6;  m.mms_g = 56.2; m.BL = 11.96; m.Sd_cm2 = 208.7;
    return m;
}

int main()
{
    // ── Dragging: the value held stays under the pointer ─────────────
    const Range db{60.0, 110.0};
    for (double t1 : {0.4, 0.7, 0.95}) {
        const Range r = drag(db, 0.8, t1, Grip::High);
        check(near(at(r, t1), at(db, 0.8)) && r.lo == db.lo, "top of the scale: value held, floor fixed");
    }
    for (double t1 : {0.1, 0.3, 0.6}) {
        const Range r = drag(db, 0.2, t1, Grip::Low);
        check(near(at(r, t1), at(db, 0.2)) && r.hi == db.hi, "foot of the scale: value held, ceiling fixed");
    }
    {
        const Range r = drag(db, 0.5, 0.7, Grip::Pan);
        check(near(r.span(), db.span()) && near(at(r, 0.7), at(db, 0.5)), "middle: the whole scale moves");
        const Range same = drag(db, 0.9, 0.9, Grip::High);
        check(near(same.lo, db.lo) && near(same.hi, db.hi), "no movement, no change");
    }
    {
        // Grabbed right at zero, or dragged far past the end: still a range.
        for (double t0 : {0.0, 0.02, 0.5, 1.0})
            for (double t1 : {-2.0, 0.0, 0.5, 3.0}) {
                const Range r = tidy(drag({0.0, 20.0}, t0, t1, Grip::High), Kind::ZeroBased);
                if (!(r.lo == 0.0 && r.hi > 0.0 && std::isfinite(r.hi) && r.hi <= 1.0e5)) {
                    check(false, "zero-based scale: extreme drags stay sane");
                    std::printf("      t0=%g t1=%g -> %g..%g\n", t0, t1, r.lo, r.hi);
                }
            }
        check(true, "zero-based scale: extreme drags checked");
    }
    check(gripAt(0.9, Kind::Level) == Grip::High && gripAt(0.5, Kind::Level) == Grip::Pan
          && gripAt(0.1, Kind::Level) == Grip::Low, "dB scale: top, middle and foot");
    check(gripAt(0.1, Kind::ZeroBased) == Grip::High, "zero-based scale: zero is never dragged away");

    // ── Zoom and rounding ────────────────────────────────────────────
    {
        const Range r = zoom(db, 0.25, 0.5, Kind::Level);
        check(near(at(r, 0.25), at(db, 0.25)) && near(r.span(), 25.0), "wheel: zooms about the pointer");
        check(zoom({0.0, 20.0}, 0.7, 0.5, Kind::ZeroBased).lo == 0.0, "wheel: zero stays zero");
        const Range t = tidy({61.3, 62.1}, Kind::Level);
        check(t.lo == 61.0 && t.hi == 67.0, "dB: whole numbers, at least 6 dB");
        check(near(tidy({0.0, 23.46}, Kind::ZeroBased).hi, 23.0)
              && near(tidy({0.0, 2.346}, Kind::ZeroBased).hi, 2.3), "zero-based: two figures");
        const Range f = tidy({std::log10(0.5), std::log10(90000.0)}, Kind::LogFreq);
        check(near(std::pow(10.0, f.lo), 5.0, 1e-6) && near(std::pow(10.0, f.hi), 2000.0, 1e-6),
              "frequency: 5 Hz to 2 kHz at most");
        const Range n = tidy({std::log10(1900.0), std::log10(1950.0)}, Kind::LogFreq);
        check(near(std::pow(10.0, n.hi - n.lo), 2.0, 1e-6) && std::pow(10.0, n.hi) <= 2000.0001,
              "frequency: at least an octave");
    }

    // ── Ticks ────────────────────────────────────────────────────────
    check(freqTicks(10.0, 1000.0) == QVector<double>{20, 30, 50, 70, 100, 200, 300, 500, 700, 1000},
          "full frequency range: the usual grid");
    check(freqTicks(20.0, 100.0).contains(40.0) && freqTicks(20.0, 100.0).last() == 100.0,
          "zoomed frequency range: a finer grid");
    check(freqTicks(40.0, 80.0).size() >= 5, "one octave still has labels");
    check(ticks(63.0, 81.0, 5.0) == QVector<double>{65, 70, 75, 80}, "ticks fall on round values");
    check(levelStep(50.0) == 5.0 && levelStep(12.0) == 2.0 && levelStep(120.0) == 10.0, "dB grid follows the span");

    // ── Suggestions ──────────────────────────────────────────────────
    using ET = BoxModel::EncType;
    BoxModel m = driver();
    {
        const auto s = alignments::suggest(m);
        check(s.size() == 3 && s[0].id == "butterworth" && s[1].id == "bessel" && s[2].id == "loudest",
              "sealed: two alignments and the loudest box");
        check(near(s[0].volumeL, 5.16, 0.01) && near(s[1].volumeL, 9.24, 0.01),
              "sealed: 5.16 L (Butterworth) and 9.24 L (Bessel)");
        BoxModel b = m;
        check(!alignments::matches(s[0], b), "40 L is not the suggestion");
        alignments::apply(s[0], b);
        check(alignments::matches(s[0], b) && !alignments::matches(s[1], b), "applied: that one is in use");
        const double qtc = b.Qts * std::sqrt(b.Vas_L / b.volumeL + 1.0);
        check(near(qtc, 0.7071, 1e-4), "applied: the box has Qtc 0.707");
    }
    {
        BoxModel two = m; two.numDrivers = 2;
        check(near(alignments::suggest(two)[0].volumeL, 2.0 * alignments::suggest(m)[0].volumeL, 1e-9),
              "two drivers: twice the box");
        BoxModel iso = m; iso.mounting = BoxModel::Mounting::Isobaric;
        check(near(alignments::suggest(iso)[0].volumeL, 0.5 * alignments::suggest(m)[0].volumeL, 1e-9),
              "isobaric pair: half the box");
    }
    {
        BoxModel loose = m; loose.Qts = 0.82;
        for (const auto &s : alignments::suggest(loose))
            if (s.id != "loudest")          // not an alignment: no Qts to reach
                check(!s.ok && s.why.contains("0.82"), "Qts too high: says so instead of suggesting");
        BoxModel none;
        check(!alignments::suggest(none)[0].ok, "no driver: nothing suggested");
        BoxModel same = loose;
        alignments::apply(alignments::suggest(loose)[0], same);
        check(same.volumeL == loose.volumeL, "an impossible suggestion changes nothing");
    }
    for (ET t : {ET::Vented, ET::Bandpass4, ET::Bandpass6}) {
        BoxModel v = m; v.encType = t;
        const auto s = alignments::suggest(v);
        check(s.size() == (t == ET::Vented ? 2 : 1) && s[0].ok && s[0].volumeL > 0.0,
              "ported type: one alignment, and the loudest box when vented");
        check((t == ET::Bandpass4) == (s[0].fb == 0.0) && (t == ET::Vented) == (s[0].fbFront == 0.0),
              "ported type: sets the tunings this box has");
    }
    for (ET t : {ET::IB, ET::TransmissionLine}) {
        BoxModel v = m; v.encType = t;
        check(alignments::suggest(v).isEmpty(), "no box: no suggestion");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll axisscale tests passed.\n");
    return g_failures;
}
