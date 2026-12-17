// Characterization tests for the transmission-line (open pipe) model.
// Locks the three limits that anchor linephysics.h to known physics:
//   1. closed end at kL << 1  ==  sealed box of volume S·L
//   2. open end at L -> 0     ==  dipole cancellation (extended-baffle limit)
//   3. open-pipe input impedance peaks at f-quarter = c / 4(L + 0.6133 a)
#include "linephysics.h"
#include <cstdio>
#include <cmath>
#include <vector>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// Same reference driver the port/bandpass suites use.
static BoxModel makeLine() {
    BoxModel m;
    m.encType = BoxModel::EncType::TransmissionLine;
    m.fs = 30.0; m.Qms = 4.0; m.Qes = 0.4; m.Qts = 0.36;
    m.Re = 6.0;  m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    m.lineLength_cm = 170.0; m.lineDiameter_mm = 100.0; m.lineClosedEnd = 0;
    m.numDrivers = 1; m.wiringMode = BoxModel::WiringMode::Series;
    return m;
}

int main() {
    using namespace pp;

    // ── 1. Closed far end, kL << 1  →  sealed box of volume S·L ─────────
    {
        BoxModel m = makeLine();
        m.lineClosedEnd = 1;
        const double L = m.lineLength_cm / 100.0;
        const double S = lineArea_m2(m);
        const double f = 5.0;                       // kL ≈ 0.155 — deep lumped regime
        const double Cab = S * L / (RHO * g_C * g_C);
        const Cpx Zbox(0.0, -1.0 / (2.0 * PI * f * Cab));
        const Cpx Za = lineDuct(m, f).Za;
        const double relErr = std::abs(Za - Zbox) / std::abs(Zbox);
        std::printf("      closed@%gHz: |Za|=%.1f  |Zbox|=%.1f  relErr=%.4f\n",
                    f, std::abs(Za), std::abs(Zbox), relErr);
        check(relErr < 0.02, "closed-end duct reduces to sealed box (S*L) at kL<<1");
        check(std::abs(lineSolve(m, f).exit) == 0.0, "closed end emits nothing");
    }

    // ── 2. Open end, L -> 0  →  exit cancels cone (dipole null) ─────────
    {
        BoxModel m = makeLine();
        m.lineLength_cm = 1.0;                      // 1 cm stub
        const auto s = lineSolve(m, 20.0);
        const double cancel = std::abs(s.cone - s.exit) / std::abs(s.cone);
        std::printf("      L=1cm@20Hz: |Ua|/|cone| = %.3e\n", cancel);
        check(cancel < 0.01, "L->0 open pipe cancels the cone (extended-baffle limit)");
    }

    // ── 3. Open-pipe Za peaks at the quarter-wave frequency ─────────────
    {
        BoxModel m = makeLine();
        const double fq = lineQuarterWave(m);       // 344/(4*(1.7+0.0307)) ≈ 49.7 Hz
        double fPeak = 0.0, zPeak = 0.0;
        for (double f = 30.0; f <= 70.0; f += 0.05) {
            const double za = std::abs(lineDuct(m, f).Za);
            if (za > zPeak) { zPeak = za; fPeak = f; }
        }
        std::printf("      f_quarter formula=%.2f Hz  Za-peak=%.2f Hz\n", fq, fPeak);
        check(std::fabs(fPeak - fq) / fq < 0.03,
              "duct input impedance peaks at c/4(L+0.6133a)");
        check(fq > 45.0 && fq < 55.0, "quarter-wave readout in the expected range");
    }

    // ── 3b. The readout under stuffing ──────────────────────────────────
    // Regression: the highest impedance between 10 and 300 Hz was reported,
    // which is not the first resonance. A heavily stuffed line read 10.0 Hz
    // (the edge of the search), a widening line its second mode.
    {
        BoxModel m = makeLine();
        m.lineLength_cm = 200.0; m.lineDiameter_mm = 160.0;
        const double empty = lineQuarterWave(m);
        check(std::fabs(empty - 42.0) < 0.1 && lineEmptyQuarterWave(m) == empty,
              "2 m line reads 42.0 Hz when empty");
        double last = empty;
        bool falls = true, close = true, gone = false, staysGone = true;
        for (double d = 0.5; d <= 30.0; d += 0.5) {
            m.lineStuffing_kgm3 = d;
            const double fq = lineQuarterWave(m);
            if (fq <= 0.0) { gone = true; continue; }
            if (gone) staysGone = false;
            if (fq > last + 1e-3) falls = false;
            if (fq < 0.75 * empty) close = false;
            last = fq;
        }
        check(falls,     "stuffing only lowers the quarter-wave");
        check(close,     "a quarter-wave that is shown is near the empty line's");
        check(gone,      "heavy stuffing absorbs the resonance: no figure");
        check(staysGone, "more stuffing does not bring it back");

        m.lineStuffing_kgm3 = 4.0;
        check(!lineResonanceDamped(m), "light stuffing leaves the resonance");
        m.lineStuffing_kgm3 = 10.0;
        check(lineResonanceDamped(m), "10 kg/m3 in a 2 m line is reported as damped");
        check(lineEmptyQuarterWave(m) == empty, "the empty figure ignores the stuffing");
        m.lineClosedEnd = 1;
        check(!lineResonanceDamped(m), "a closed line has no quarter-wave to damp");

        BoxModel wide = makeLine();
        wide.lineLength_cm = 200.0; wide.lineDiameter_mm = 160.0; wide.lineMouthDiameter_mm = 320.0;
        const double wideEmpty = lineQuarterWave(wide);
        wide.lineStuffing_kgm3 = 2.0;
        const double wideStuffed = lineQuarterWave(wide);
        std::printf("      widening line: %.1f Hz empty, %.1f Hz with 2 kg/m3\n", wideEmpty, wideStuffed);
        check(wideEmpty > empty && std::fabs(wideStuffed - wideEmpty) < 0.05 * wideEmpty,
              "a widening line reads its first mode, not the second");

        BoxModel lng = makeLine(), shrt = makeLine();
        lng.lineLength_cm = 1000.0; shrt.lineLength_cm = 20.0;
        lng.lineStuffing_kgm3 = shrt.lineStuffing_kgm3 = 0.5;
        check(std::fabs(lineQuarterWave(lng)  / lineEmptyQuarterWave(lng)  - 1.0) < 0.05
           && std::fabs(lineQuarterWave(shrt) / lineEmptyQuarterWave(shrt) - 1.0) < 0.05,
              "lines tuned below 10 Hz and above 300 Hz are found too");
    }

    // ── 4. Sanity across the band: finite, positive, no NaN ─────────────
    {
        BoxModel m = makeLine();
        bool ok = true;
        for (double f : {10.0, 20.0, 49.7, 100.0, 149.0, 300.0, 1000.0}) {
            const double spl = lineSplRaw(m, f);
            const double zin = lineImpedance(m, f);
            if (!(spl >= 0.0) || !std::isfinite(spl) ||
                !(zin > 0.0)  || !std::isfinite(zin)) ok = false;
        }
        check(ok, "SPL and impedance finite and positive across 10 Hz – 1 kHz");
        // Electrical minimum sanity: |Zin| can dip toward (but not below) ~Re
        // where the duct unloads the cone.
        check(lineImpedance(m, 1000.0) > 0.8 * m.Re, "Zin stays near/above Re at high f");
    }

    // ── 5. Data gating ──────────────────────────────────────────────────
    {
        BoxModel m = makeLine();
        m.lineDiameter_mm = 0.0;
        check(!hasLineData(m), "zero diameter fails hasLineData");
        m = makeLine(); m.lineLength_cm = 0.0;
        check(!hasLineData(m), "zero length fails hasLineData");
        check(hasLineData(makeLine()), "reference model passes hasLineData");
    }

    // ── 6. Taper: degenerate == straight; direction shifts the mode ─────
    {
        BoxModel s = makeLine();                       // straight reference
        BoxModel t = makeLine();
        t.lineMouthDiameter_mm = t.lineDiameter_mm * (1.0 + 1e-6);  // forces cascade
        bool close = true;
        for (double f : {20.0, 49.7, 100.0, 200.0}) {
            const double a = std::abs(lineDuct(s, f).Za);
            const double b = std::abs(lineDuct(t, f).Za);
            if (std::fabs(a - b) / a > 1e-4) close = false;
        }
        check(close, "near-degenerate taper cascade matches the uniform duct");

        auto zaPeak = [](const BoxModel &m) {
            double fP = 0, zP = 0;
            for (double f = 20.0; f <= 100.0; f += 0.05) {
                const double z = std::abs(lineDuct(m, f).Za);
                if (z > zP) { zP = z; fP = f; }
            }
            return fP;
        };
        BoxModel contr = makeLine(); contr.lineMouthDiameter_mm = 50.0;   // narrows to mouth
        BoxModel expd  = makeLine(); expd.lineMouthDiameter_mm  = 200.0;  // widens to mouth
        const double fS = zaPeak(makeLine()), fC = zaPeak(contr), fE = zaPeak(expd);
        std::printf("      Za-peak: straight=%.1f  contracting=%.1f  expanding=%.1f Hz\n",
                    fS, fC, fE);
        check(fC < fS, "contracting taper tunes the pipe below the straight f-quarter");
        check(fE > fS, "expanding taper tunes the pipe above the straight f-quarter");
    }

    // ── 7. Stuffing: kills the comb, keeps the passband ─────────────────
    {
        BoxModel bare = makeLine();
        BoxModel stuf = makeLine();
        stuf.lineStuffing_kgm3 = 16.0;
        const double f3q = 149.0;                       // 3rd quarter-wave mode
        const double combBare = lineSplRaw(bare, f3q);
        const double combStuf = lineSplRaw(stuf, f3q);
        const double humpBare = lineSplRaw(bare, 70.0);
        const double humpStuf = lineSplRaw(stuf, 70.0);
        std::printf("      3rd-mode omega|Ua|: bare=%.3f stuffed=%.3f;  70Hz: bare=%.3f stuffed=%.3f\n",
                    combBare, combStuf, humpBare, humpStuf);
        check(combStuf < 0.5 * combBare,
              "16 kg/m3 stuffing damps the 3rd pipe mode by > 6 dB");
        // Heavy full-length fill legitimately trades away much of the resonant
        // hump (resistance dominates the air mass below ~100 Hz) — assert it
        // damps without annihilating, and that a moderate fill keeps more.
        check(humpStuf < humpBare,
              "stuffing damps (never boosts) the quarter-wave hump");
        check(humpStuf > 0.10 * humpBare,
              "heavy stuffing does not annihilate the passband");
        BoxModel mild = makeLine();
        mild.lineStuffing_kgm3 = 6.0;
        const double humpMild = lineSplRaw(mild, 70.0);
        std::printf("      70Hz mild(6kg/m3)=%.3f\n", humpMild);
        check(humpMild > humpStuf,
              "lighter fill keeps more of the hump than heavy fill");
        bool finite = true;
        for (double f : {10.0, 50.0, 149.0, 500.0, 1000.0}) {
            const double s = lineSplRaw(stuf, f), z = lineImpedance(stuf, f);
            if (!std::isfinite(s) || !(z > 0.0) || !std::isfinite(z)) finite = false;
        }
        check(finite, "stuffed line stays finite across the band");
    }

    // ── 8. Voigt offset: driver at 1/3 suppresses the 3rd pipe mode ─────
    {
        BoxModel end = makeLine();
        BoxModel off = makeLine();
        // Stub null at the pipe's ACTUAL 3rd mode (≈149 Hz incl. the mouth's
        // end correction): L1 = c/4f3rd → ≈34 % of this 1.7 m line.
        off.lineDriverOffset_pct = 34.0;
        double fMode = 0.0, sMode = 0.0;
        for (double f = 135.0; f <= 165.0; f += 0.05) {
            const double s = lineSplRaw(end, f);
            if (s > sMode) { sMode = s; fMode = f; }
        }
        const double sOffAtMode = lineSplRaw(off, fMode);
        auto bandMax = [](const BoxModel &m, double lo, double hi) {
            double best = 0.0;
            for (double f = lo; f <= hi; f += 0.25)
                best = std::max(best, lineSplRaw(m, f));
            return best;
        };
        const double fundEnd = bandMax(end, 40.0, 60.0);
        const double fundOff = bandMax(off, 40.0, 60.0);
        std::printf("      3rd mode @%.1f Hz: end=%.3f offset=%.3f;  fundamental: end=%.3f offset=%.3f\n",
                    fMode, sMode, sOffAtMode, fundEnd, fundOff);
        check(sOffAtMode < 0.4 * sMode,
              "driver offset (stub null on the 3rd mode) cuts it by > 8 dB");
        check(fundOff > 0.5 * fundEnd,
              "fundamental survives the offset (within ~6 dB)");

        BoxModel eps = makeLine();
        eps.lineDriverOffset_pct = 0.01;          // 0.17 mm stub
        const double d0 = lineSplRaw(end, 70.0), dE = lineSplRaw(eps, 70.0);
        check(std::fabs(d0 - dE) / d0 < 0.01,
              "offset -> 0 is continuous with the end-driven pipe");
    }

    // ── 9. Rectangular bore == round bore of equal area ─────────────────
    {
        BoxModel rect = makeLine();
        rect.lineShape = 1;
        rect.lineWidth_mm = 200.0; rect.lineHeight_mm = 100.0;
        BoxModel round = makeLine();
        round.lineShape = 0;
        round.lineDiameter_mm = 2.0 * std::sqrt(200.0 * 100.0 / PI);  // equal area
        bool same = true;
        for (double f : {20.0, 49.7, 100.0, 200.0}) {
            const double a = lineSplRaw(rect, f), b = lineSplRaw(round, f);
            if (std::fabs(a - b) > 1e-9 * std::max(1.0, b)) same = false;
        }
        check(same, "rectangular W*H duct behaves as its equal-area round bore");
        rect.lineWidth_mm = 0.0;
        check(!hasLineData(rect), "rect shape with zero width fails hasLineData");
    }

    // ── 10. Rect mouth taper + wall areas ───────────────────────────────
    {
        BoxModel rect = makeLine();
        rect.lineShape = 1;
        rect.lineWidth_mm = 200.0;      rect.lineHeight_mm = 100.0;
        rect.lineMouthWidth_mm = 100.0; rect.lineMouthHeight_mm = 100.0;
        BoxModel round = makeLine();
        round.lineDiameter_mm      = 2.0 * std::sqrt(200.0 * 100.0 / PI);
        round.lineMouthDiameter_mm = 2.0 * std::sqrt(100.0 * 100.0 / PI);
        bool same = true;
        for (double f : {20.0, 49.7, 100.0, 200.0}) {
            const double a = lineSplRaw(rect, f), b = lineSplRaw(round, f);
            if (std::fabs(a - b) > 1e-9 * std::max(1.0, b)) same = false;
        }
        check(same, "rect mouth W*H tapers identically to the equal-area round taper");

        // The f-quarter readout must follow a rectangular taper too. Regression:
        // the taper test only looked at the round MOUTH Ø field, so a tapered
        // rectangular line reported the straight-pipe quarter-wave.
        BoxModel rectStraight = makeLine();
        rectStraight.lineShape = 1;
        rectStraight.lineWidth_mm = 200.0; rectStraight.lineHeight_mm = 100.0;
        const double fqRect     = lineQuarterWave(rect);
        const double fqRound    = lineQuarterWave(round);
        const double fqStraight = lineQuarterWave(rectStraight);
        std::printf("      f-quarter: rect taper=%.2f  round taper=%.2f  rect straight=%.2f Hz\n",
                    fqRect, fqRound, fqStraight);
        check(std::fabs(fqRect - fqRound) < 1e-6,
              "f-quarter of a rect taper equals the equal-area round taper");
        check(fqRect < fqStraight - 1.0,
              "contracting rect taper reads a lower f-quarter than the straight duct");

        // A stale round MOUTH Ø left in the model must not affect a rect line.
        BoxModel stale = rectStraight;
        stale.lineMouthDiameter_mm = 50.0;
        check(std::fabs(lineQuarterWave(stale) - fqStraight) < 1e-9,
              "round MOUTH Ø is ignored when the line is rectangular");

        BoxModel r = makeLine();                       // straight round Ø100, 1.7 m
        const double wallsRound = lineWallArea_m2(r);
        std::printf("      walls: round=%.4f m² (expect %.4f)", wallsRound, PI * 0.1 * 1.7);
        BoxModel q = makeLine();
        q.lineShape = 1; q.lineWidth_mm = 200.0; q.lineHeight_mm = 100.0;
        const double wallsRect = lineWallArea_m2(q);
        std::printf("  rect=%.4f m² (expect %.4f)\n", wallsRect, 2.0 * 0.3 * 1.7);
        check(std::fabs(wallsRound - PI * 0.1 * 1.7) < 1e-9, "round wall area = pi*D*L");
        check(std::fabs(wallsRect - 2.0 * 0.3 * 1.7) < 1e-9, "rect wall area = 2(W+H)*L");
    }

    // ── 11. Dual-driver isobaric TL: virtual-wall equivalence ───────────
    {
        BoxModel d = makeLine();
        d.lineDualDriver = 1;                  // drivers at each end, closed duct
        d.lineClosedEnd  = 1;
        BoxModel h = makeLine();               // ONE driver, closed line of L/2
        h.lineLength_cm = d.lineLength_cm / 2.0;
        h.lineClosedEnd = 1;
        bool sameUa = true, sameZ = true, symm = true;
        for (double f : {15.0, 40.0, 80.0, 150.0, 300.0}) {
            const auto s = lineSolve(d, f);
            if (std::abs(s.cone + s.exit) > 1e-9 * std::abs(s.cone)) symm = false;
            const double ua_d = lineSplRaw(d, f), ua_h = lineSplRaw(h, f);
            if (std::fabs(ua_d - ua_h) > 1e-9 * std::max(1e-12, ua_h)) sameUa = false;
            const double z_d = lineImpedance(d, f), z_h = lineImpedance(h, f);
            if (std::fabs(z_d - 2.0 * z_h) > 1e-6 * z_h) sameZ = false;
        }
        check(symm,   "dual symmetric pair: v1 == v2 (virtual wall at L/2)");
        check(sameUa, "dual pair on L == single driver on closed L/2 (exact)");
        check(sameZ,  "dual (series pair) impedance == 2x the half-line driver");

        BoxModel d2 = d;
        d2.lineDriver2Offset_pct = 12.0;       // break the symmetry
        const auto s2 = lineSolve(d2, 80.0);
        check(std::abs(s2.cone + s2.exit) > 1e-4 * std::abs(s2.cone),
              "unequal offsets break the symmetry (v1 != v2)");
        bool finite = true;
        for (double f : {10.0, 101.0, 202.0, 500.0, 1000.0}) {
            const double s = lineSplRaw(d2, f), z = lineImpedance(d2, f);
            if (!std::isfinite(s) || !(z > 0.0) || !std::isfinite(z)) finite = false;
        }
        check(finite, "dual-driver line stays finite across the band");

        // Reversed driver-2 polarity (push-pull): a symmetric pair cancels
        // EXACTLY (v2 = −v1 → Ua ≡ 0); asymmetry restores odd-mode output.
        BoxModel pp1 = d;  pp1.lineDualFlip = 1;
        bool null_ = true;
        for (double f : {20.0, 101.0, 202.0, 400.0}) {
            const auto s = lineSolve(pp1, f);
            if (std::abs(s.cone - s.exit) > 1e-9 * std::abs(s.cone)) null_ = false;
        }
        check(null_, "flipped symmetric pair cancels exactly (push-pull null)");
        BoxModel pp2 = pp1; pp2.lineDriver2Offset_pct = 25.0;
        const double out = lineSplRaw(pp2, 101.0);
        std::printf("      push-pull offset output @101 Hz: %.4f\n", out);
        check(out > 1e-3 && std::isfinite(out),
              "flipped asymmetric pair radiates via the odd modes");
    }

    // ── 12. Separate wiring: one amp per driver ─────────────────────────
    {
        // Each coil sits across its own amp: the motion per volt is exactly
        // the parallel case, and one amp sees N x the parallel combination.
        BoxModel par = makeLine(); par.numDrivers = 2;
        par.wiringMode = BoxModel::WiringMode::Parallel;
        BoxModel sep = par; sep.wiringMode = BoxModel::WiringMode::Separate;
        BoxModel ser = par; ser.wiringMode = BoxModel::WiringMode::Series;
        bool coneOk = true, zOk = true, shapeOk = true;
        const double rS = lineSplRaw(ser, 1000.0), rX = lineSplRaw(sep, 1000.0);
        for (double f : {15.0, 30.0, 49.7, 80.0, 149.0, 300.0}) {
            const auto p = lineSolve(par, f), s = lineSolve(sep, f);
            if (std::abs(s.cone - p.cone) > 1e-9 * std::abs(p.cone)) coneOk = false;
            if (std::fabs(s.Zin - 2.0 * p.Zin) > 1e-9 * p.Zin)       zOk = false;
            const double a = lineSplRaw(ser, f) / rS, b = lineSplRaw(sep, f) / rX;
            if (std::fabs(a - b) > 1e-9 * a) shapeOk = false;
        }
        check(coneOk,  "separate line: same motion per volt as parallel wiring");
        check(zOk,     "separate line: each amp sees N x the parallel impedance");
        check(shapeOk, "separate line: same response shape as series wiring");
    }

    // ── Informational: response snapshot (not asserted) ─────────────────
    {
        BoxModel m = makeLine();
        std::printf("      f[Hz]   omega|Ua|   omega|cone|  omega|exit|  Zin[ohm]\n");
        for (double f : {20.0, 35.0, 49.7, 70.0, 100.0, 149.0, 200.0}) {
            std::printf("      %5.1f   %9.4f   %9.4f    %9.4f   %7.2f\n",
                        f, lineSplRaw(m, f), lineConeSplRaw(m, f),
                        lineExitSplRaw(m, f), lineImpedance(m, f));
        }
    }

    if (g_failures) { std::printf("%d FAILURES\n", g_failures); return 1; }
    std::printf("all linephysics tests passed\n");
    return 0;
}
