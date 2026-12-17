// Two voice coils, two wirings: the arithmetic, checked against a datasheet
// that mixes them (JBL Stage 122D: "3.6+3.6 Ω" beside a series BL).
#include "dualcoil.h"
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    std::printf("%s %s\n", cond ? "ok:  " : "FAIL:", msg);
    if (!cond) ++g_failures;
}
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

int main()
{
    using namespace dualcoil;
    const Wiring S = Wiring::Series, P = Wiring::Parallel;

    // ── Resistance ────────────────────────────────────────────────
    check(near(connectedRe(3.6, S), 7.2, 1e-12), "3.6 + 3.6 in series is 7.2 ohm");
    check(near(connectedRe(3.6, P), 1.8, 1e-12), "3.6 and 3.6 in parallel is 1.8 ohm");
    check(near(oneCoilRe(7.2, S), 3.6, 1e-12),   "7.2 ohm in series is 3.6 per coil");
    check(near(oneCoilRe(1.8, P), 3.6, 1e-12),   "1.8 ohm in parallel is 3.6 per coil");

    // ── Rewiring ──────────────────────────────────────────────────
    check(near(17.8 * blFactor(S, P), 8.9, 1e-12), "series to parallel halves BL");
    check(near(8.9 * blFactor(P, S), 17.8, 1e-12), "parallel to series doubles BL");
    check(near(3.2 * impedanceFactor(S, P), 0.8, 1e-12), "series to parallel quarters Le");
    check(blFactor(P, P) == 1.0 && impedanceFactor(S, S) == 1.0, "no change, no factor");
    for (Wiring a : {S, P})
        for (Wiring b : {S, P})
            check(near(connectedRe(3.6, b), connectedRe(3.6, a) * impedanceFactor(a, b), 1e-12),
                  "both ways of rewiring Re agree");

    // ── The datasheet gives its wiring away ───────────────────────
    const double fs = 32.0, mms = 0.1456, Qes = 0.68;
    const double series = impliedRe(fs, mms, Qes, 17.8);
    check(near(series, 7.36, 0.005), "JBL: BL 17.8 belongs to 7.36 ohm");
    check(judge(7.2, series, S) == Fit::Matches,     "JBL: 7.2 ohm in series fits");
    check(judge(1.8, series, P) == Fit::OtherWiring, "JBL: 1.8 ohm in parallel has the series BL");
    check(judge(3.6, series, S) == Fit::OneCoil,     "JBL: 3.6 ohm typed as series is one coil");
    check(judge(3.6, series, P) == Fit::OneCoil,     "JBL: 3.6 ohm typed as parallel is one coil");

    const double parallel = impliedRe(fs, mms, Qes, 17.8 * blFactor(S, P));
    check(judge(1.8, parallel, P) == Fit::Matches,     "JBL converted: 1.8 ohm in parallel fits");
    check(judge(7.2, parallel, S) == Fit::OtherWiring, "a parallel BL beside a series Re is noticed");
    check(judge(3.6, parallel, S) == Fit::OneCoil,     "a parallel BL beside one coil's Re is noticed");

    // Four times too high is the other wiring only for coils in parallel.
    check(judge(7.2, 4 * 7.2, S) == Fit::Neither, "series: 4x is no wiring of these coils");
    check(judge(1.8, 1.8 / 4, P) == Fit::Neither, "parallel: a quarter is no wiring of these coils");
    check(judge(1.8, 18.0, P) == Fit::Neither,    "10x is a typing mistake, not a wiring");

    check(impliedRe(0, mms, Qes, 17.8) == 0.0 && impliedRe(fs, 0, Qes, 17.8) == 0.0
          && impliedRe(fs, mms, 0, 17.8) == 0.0 && impliedRe(fs, mms, Qes, 0) == 0.0,
          "a missing value gives no answer");
    check(judge(7.2, 0.0, S) == Fit::Unknown && judge(0.0, series, S) == Fit::Unknown,
          "nothing is judged on missing values");

    // A datasheet's usual rounding (±10 % in Re) changes no verdict.
    for (double k : {0.9, 1.0, 1.1}) {
        check(judge(7.2, series * k, S) == Fit::Matches,     "rounding: still fits");
        check(judge(1.8, series * k, P) == Fit::OtherWiring, "rounding: still the other wiring");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll dual coil tests passed.\n");
    return g_failures;
}
