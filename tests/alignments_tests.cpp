// Suggested boxes (alignments.h, loudestbox.h):
//   1. the flat vented box really is flat in the circuit the plots use, for low
//      and high Qts alike
//   2. the loudest box at one frequency stays within every limit, and no other
//      box of the size allowed plays it louder
#include "alignments.h"
#include "portphysics.h"
#include <chrono>
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// One driver whose motor strength is set to give the Qts asked for.
static BoxModel driverWithQts(double qts)
{
    using namespace pp;
    BoxModel m;
    m.fs = 30.0; m.Qms = 6.0; m.Re = 6.0; m.mms_g = 60.0; m.Sd_cm2 = 220.0;
    const double ws = 2.0 * PI * m.fs, mms = m.mms_g * 1e-3, Sd = m.Sd_cm2 * 1e-4;
    m.Qts   = qts;
    m.Qes   = qts * m.Qms / (m.Qms - qts);
    m.BL    = std::sqrt(ws * mms * m.Re / m.Qes);
    m.Vas_L = RHO * g_C * g_C * Sd * Sd / (ws * ws * mms) * 1e3;
    m.numDrivers = 1; m.wiringMode = BoxModel::WiringMode::Series;
    m.encType = BoxModel::EncType::Vented;
    m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 100.0; m.numPorts = 1;
    return m;
}

int main()
{
    double lastFb = 1e9;
    for (double qts : { 0.25, 0.30, 0.35, 0.40, 0.45, 0.50, 0.60 }) {
        BoxModel m = driverWithQts(qts);
        const alignments::Suggestion s = alignments::ventedB4(m);
        alignments::apply(s, m);

        const double ref = pp::portedSplRaw(m, 1000.0, 0.0);
        auto level = [&](double f) { return 20.0 * std::log10(pp::portedSplRaw(m, f, 0.0) / ref); };
        double peak = -1e9, f3 = 0.0;
        for (double f = 10.0; f < 500.0; f *= 1.002) {
            peak = std::max(peak, level(f));
            if (level(f) < -3.0) f3 = f;
        }
        // Published closed-form fit for the f3 of a flat vented box (QL = 7).
        const double f3Book = 0.26 * m.fs * std::pow(qts, -1.4);

        std::printf("Qts %.2f: %.1f L, fb %.1f Hz -> peak %+.2f dB, f3 %.1f Hz (published fit %.1f)\n",
                    qts, s.volumeL, s.fb, peak, f3, f3Book);
        check(s.ok, "suggested");
        check(peak < 1.0, "no peak of 1 dB or more");
        check(std::fabs(f3 / f3Book - 1.0) < 0.15, "f3 where the published fit puts it");
        check(s.fb < lastFb, "a higher Qts is tuned lower");
        lastFb = s.fb;
    }

    // ── Loudest at one frequency ─────────────────────────────────────
    for (bool vented : { false, true }) for (double f : { 25.0, 40.0, 60.0 }) for (double pe : { 0.0, 80.0, 400.0 }) {
        BoxModel m = driverWithQts(0.40);
        m.encType = vented ? BoxModel::EncType::Vented : BoxModel::EncType::Sealed;
        m.xmax_mm = 8.0; m.pe_W = pe;
        m.loudFreq_Hz = f; m.loudMaxVolume_L = 60.0;
        const auto t0 = std::chrono::steady_clock::now();
        const loudest::Result r = loudest::find(m, f, 60.0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s %.0f Hz, Pe %.0f: %.1f L, fb %.1f, %.1f dB at %.0f W, limit %d, hump %.1f dB (%.0f ms)\n",
                    vented ? "vented" : "sealed", f, pe, r.volumeL, r.fb, r.out.db, r.out.powerW,
                    int(r.out.limit), r.humpDb, ms);
        check(r.ok && r.volumeL <= 60.0 + 1e-9, "found, within the volume allowed");

        const alignments::Suggestion s = alignments::loudestAt(m);
        check(s.ok && s.volumeL == r.volumeL && s.fb == r.fb, "the suggestion passes it on");
        alignments::apply(s, m);
        auto settle = [](BoxModel &b) {
            const pp::SealedSystem y = pp::sealedSystem(b);
            b.alpha = y.alpha; b.Fc = y.Fc; b.Qtc = y.Qtc;
        };
        if (!vented) settle(m);
        const loudest::Drive d = loudest::driveAt(m, f, r.out.powerW);
        check(d.travel_mm <= 8.0 * 1.001 && d.speed <= pp::chuffLimit(m.portFlare) * 1.001
              && (pe <= 0.0 || r.out.powerW <= pe * 1.001), "every limit respected");

        // Level from first principles: a piston at Xmax in a sealed box.
        if (!vented && r.out.limit == loudest::Limit::Travel) {
            const double w = 2.0 * pp::PI * f;
            const double p = pp::RHO * w * w * (m.Sd_cm2 * 1e-4) * 8e-3 / std::sqrt(2.0) / (2.0 * pp::PI);
            check(std::fabs(r.out.db - 20.0 * std::log10(p / 20e-6)) < 0.02, "at Xmax: the level of a piston that size");
        }

        // An independent, off-grid sweep must not find anything louder.
        double other = -1e9;
        for (double v = 6.3; v < 60.0; v *= 1.13) for (double fb = 0.63 * f; fb < 1.45 * f; fb *= 1.047) {
            BoxModel b = m; b.volumeL = v;
            if (vented) { b.fb = fb; if (!loudest::portFits(b)) continue; }
            else settle(b);
            other = std::max(other, loudest::outputAt(b, f).db);
            if (!vented) break;
        }
        check(other <= r.out.db + loudest::kTie_dB + 0.1, "no other box of that size is louder");
        check(loudest::find(m, f, 120.0).out.db >= r.out.db - loudest::kTie_dB - 0.05, "more room is never quieter");
    }
    {
        BoxModel m = driverWithQts(0.40);
        check(!alignments::loudestAt(m).ok && alignments::loudestAt(m).why.contains("Xmax"), "no Xmax: says so");
        m.xmax_mm = 8.0; m.portWidth_mm = 400.0; m.loudMaxVolume_L = 10.0;
        check(!alignments::loudestAt(m).ok && alignments::loudestAt(m).why.contains("port"), "port that cannot fit: says so");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll alignment tests passed.\n");
    return g_failures;
}
