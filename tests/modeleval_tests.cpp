#include "plots/modeleval.h"
#include <cstdio>
#include <cmath>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// Sealed reference: precomputed Fc/Qtc/spl the way recalculate() fills them.
static BoxModel makeSealed()
{
    BoxModel m;
    m.encType = BoxModel::EncType::Sealed;
    m.fs = 30.0; m.Qms = 4.0; m.Qes = 0.4; m.Qts = 0.36;
    m.Re = 6.0;  m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    m.Vas_L = 80.0; m.volumeL = 40.0;
    m.alpha = 2.0;                       // Vas/Vb
    m.Fc  = m.fs  * std::sqrt(3.0);      // fs*sqrt(alpha+1)
    m.Qtc = m.Qts * std::sqrt(3.0);
    m.eta = 0.005; m.spl = 89.0;
    m.xmax_mm = 8.0;
    m.numDrivers = 1;
    return m;
}

static BoxModel makeVented()
{
    BoxModel m = makeSealed();
    m.encType = BoxModel::EncType::Vented;
    m.fb = 32.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 75.0; m.numPorts = 1; m.portFlare = 0;
    return m;
}

// Open quarter-wave line on the same reference driver (1.7 m, Ø100 mm).
static BoxModel makeLine()
{
    BoxModel m = makeSealed();
    m.encType = BoxModel::EncType::TransmissionLine;
    m.lineLength_cm = 170.0; m.lineDiameter_mm = 100.0; m.lineClosedEnd = 0;
    m.wiringMode = BoxModel::WiringMode::Series;
    return m;
}

// Per-driver excursion [mm] straight from the line solve, for cross-checks.
static double lineDriverX_mm(const BoxModel &m, double f, double power, bool second)
{
    const auto s = pp::lineSolve(m, f);
    const double Sd = m.Sd_cm2 * 1e-4;
    const double v  = std::abs(second ? s.exit : s.cone) / Sd;
    return std::sqrt(2.0) * v * std::sqrt(power * s.Zin) / (2.0 * pp::PI * f) * 1000.0;   // peak
}

int main()
{
    // ── solveMaxPower: bisection basics ───────────────────────────
    {
        // value = sqrt(P): hits limit 10 at P = 100
        const double p = solveMaxPower([](double P){ return std::sqrt(P); }, 10.0);
        check(std::abs(p - 100.0) < 1.0, "solveMaxPower: sqrt law inverts to P=100");

        const double cap = solveMaxPower([](double P){ return P * 1e-9; }, 10.0);
        check(cap >= 1.9e4, "solveMaxPower: unreachable limit returns power cap");

        const double zero = solveMaxPower([](double){ return 50.0; }, 10.0);
        check(zero == 0.0, "solveMaxPower: limit exceeded everywhere returns 0");
    }

    // ── Sealed: bisection matches the analytic sqrt(P) law ────────
    {
        const BoxModel m = makeSealed();
        const double f = 25.0;
        const double x1 = coneDisplacement_mm(m, f, 1.0);
        check(x1 > 0.0, "sealed: 1 W displacement positive");
        // Sealed impedance is power-independent -> x(P) = x1*sqrt(P) exactly.
        const double analytic = (m.xmax_mm / x1) * (m.xmax_mm / x1);
        const auto mp = maxPowerAt(m, f);
        check(mp.limiter == MaxSplPoint::Xmax, "sealed: Xmax is the limiter");
        check(std::abs(mp.pMax - analytic) <= 0.02 * analytic,
              "sealed: bisection matches analytic max power");
    }

    // ── Small-signal SPL curve ────────────────────────────────────
    {
        const BoxModel m = makeSealed();
        const SplContext c = makeSplContext(m);
        // Far above Fc the 2nd-order highpass approaches the rated SPL.
        const double dbHigh = splSmallSignalDb(m, c, 1000.0);
        check(std::isfinite(dbHigh) && std::abs(dbHigh - m.spl) < 0.5,
              "sealed: small-signal SPL approaches rated level at 1 kHz");
        // Far below Fc it must be strongly attenuated.
        const double dbLow = splSmallSignalDb(m, c, 10.0);
        check(dbLow < m.spl - 20.0, "sealed: strong rolloff below Fc");
    }
    {
        const BoxModel m = makeVented();
        const SplContext c = makeSplContext(m);
        const double db = splSmallSignalDb(m, c, 1000.0);
        check(std::isfinite(db) && std::abs(db - m.spl) < 0.5,
              "vented: small-signal SPL anchored at rated level at 1 kHz");
    }

    // ── Vented: max power finite, limiter identified, monotone ────
    {
        const BoxModel m = makeVented();
        const auto below = maxPowerAt(m, 15.0);   // well below fb: excursion rises
        check(below.pMax > 0.0 && std::isfinite(below.pMax),
              "vented: finite max power below fb");
        check(below.limiter == MaxSplPoint::Xmax || below.limiter == MaxSplPoint::Port,
              "vented: limiter identified");

        BoxModel bigger = m; bigger.xmax_mm = 16.0;
        const auto b2 = maxPowerAt(bigger, 15.0);
        check(b2.pMax >= below.pMax,
              "vented: doubling Xmax never lowers max power");

        const double db = maxSplDb(m, 40.0, maxPowerAt(m, 40.0));
        check(std::isfinite(db) && db > m.spl,
              "vented: max SPL above rated 1 W level when P_max > 1 W");
    }

    // ── Gating ────────────────────────────────────────────────────
    {
        BoxModel m = makeSealed();
        check(hasMaxSplData(m), "gating: sealed with Xmax qualifies");
        m.xmax_mm = 0.0;
        check(!hasMaxSplData(m), "gating: missing Xmax disqualifies");
    }

    // ── Several drivers in one enclosure: displacement of EACH cone ─
    // `power` is the total into the system. Regression: the ported and
    // bandpass paths divided the summed volume velocity (N·Sd·v) by ONE
    // cone's area, and the sealed path used the total current for parallel /
    // separate wiring — both overstated the excursion with several drivers.
    {
        using WM = BoxModel::WiringMode;
        // N drivers wired together ARE one driver with scaled parameters (the
        // composite the solvers build), so the same box at the same power must
        // report the same per-cone displacement whichever way it is described.
        auto equivalent = [](BoxModel m, WM wm) {
            m.numDrivers = 1; m.wiringMode = WM::Series;
            m.mms_g *= 2; m.Sd_cm2 *= 2;
            if (wm == WM::Parallel) m.Re /= 2; else { m.BL *= 2; m.Re *= 2; }
            return m;
        };
        BoxModel bp4 = makeVented();
        bp4.encType = BoxModel::EncType::Bandpass4;
        bp4.volumeFront_L = 20.0; bp4.fbFront = 60.0; bp4.QLFront = 7.0;
        bp4.portFrontShape = 0; bp4.portFrontWidth_mm = 75.0; bp4.numPortsFront = 1;
        BoxModel bp6 = bp4; bp6.encType = BoxModel::EncType::Bandpass6;

        struct Case { const char *name; BoxModel m; };
        const Case cases[] = { {"vented", makeVented()}, {"BP4", bp4}, {"BP6", bp6} };
        for (const Case &c : cases) {
            bool ok = true, moved = true;
            for (WM wm : {WM::Series, WM::Parallel})
                for (double P : {0.01, 25.0})
                    for (double f : {20.0, 35.0, 60.0}) {
                        BoxModel two = c.m; two.numDrivers = 2; two.wiringMode = wm;
                        const double a = coneDisplacement_mm(two, f, P);
                        const double b = coneDisplacement_mm(equivalent(c.m, wm), f, P);
                        if (!(b > 0.0)) moved = false;
                        if (std::fabs(a - b) > 1e-9 * b) ok = false;
                    }
            char msg[96];
            std::snprintf(msg, sizeof(msg),
                          "%s: 2 drivers report the equivalent single driver's cone travel", c.name);
            check(moved && ok, msg);
        }

        // BP4: Max SPL's port limit comes from the port the Port tab edits (the
        // main port* fields) — its size and its flare — not from the 6th-order
        // front-port fields a BP4 cannot reach.
        {
            // (Ø50: undersized enough to chuff first, but not so choked that
            // flaring merely speeds the air up as much as it raises the limit.)
            BoxModel small = bp4; small.portWidth_mm = 50.0; small.xmax_mm = 40.0;
            small.portFrontWidth_mm = 150.0;                       // decoy: would never chuff
            const auto straight = maxPowerAt(small, small.fbFront);
            check(straight.limiter == MaxSplPoint::Port,
                  "BP4: a small Port-tab port is what limits Max SPL at tuning");
            BoxModel flared = small; flared.portFlare = 2;
            check(maxPowerAt(flared, flared.fbFront).pMax > 1.5 * straight.pMax,
                  "BP4: flaring the Port-tab port raises the port-limited power");
            BoxModel decoyFlare = small; decoyFlare.portFrontFlare = 2;
            check(std::fabs(maxPowerAt(decoyFlare, small.fbFront).pMax - straight.pMax)
                      <= 1e-9 * straight.pMax,
                  "BP4: the 6th-order front-port flare does not move the limit");
        }

        // Vented, physically doubled (2 drivers, 2x box, 2 ports) with the same
        // power per driver: each cone does the same work as the lone driver.
        BoxModel v1 = makeVented();
        BoxModel v2 = v1; v2.numDrivers = 2; v2.volumeL *= 2; v2.numPorts = 2;
        bool dblOk = true;
        for (double f : {20.0, 35.0, 60.0}) {
            const double r = coneDisplacement_mm(v2, f, 0.02) / coneDisplacement_mm(v1, f, 0.01);
            if (std::fabs(r - 1.0) > 0.005) dblOk = false;
        }
        check(dblOk, "vented: doubled system at the same power per driver keeps cone travel");
        // ... and at real drive levels too, where port compression is at work
        // (it must scale with the port count, or the doubled box drifts off).
        bool dblHot = true;
        for (double P : {50.0, 200.0})
            for (double f : {20.0, 35.0, 60.0}) {
                const double r = coneDisplacement_mm(v2, f, 2.0 * P) / coneDisplacement_mm(v1, f, P);
                if (std::fabs(r - 1.0) > 2e-3) dblHot = false;
            }
        check(dblHot, "vented: doubled system keeps cone travel at 50 and 200 W per driver");

        // Sealed: two drivers in twice the box (same alpha/Fc/Qtc). Same power
        // per driver -> same travel; same TOTAL power -> half each -> 1/sqrt(2).
        const BoxModel s1 = makeSealed();
        bool perDrv = true, total = true, pmax = true;
        for (WM wm : {WM::Series, WM::Parallel, WM::Separate}) {
            BoxModel s2 = s1; s2.numDrivers = 2; s2.wiringMode = wm; s2.volumeL *= 2;
            for (double f : {15.0, 25.0, 60.0}) {
                const double x1 = coneDisplacement_mm(s1, f, 10.0);
                if (std::fabs(coneDisplacement_mm(s2, f, 20.0) / x1 - 1.0) > 1e-9) perDrv = false;
                if (std::fabs(coneDisplacement_mm(s2, f, 10.0) / x1 - std::sqrt(0.5)) > 1e-9)
                    total = false;
            }
            // Max power before Xmax therefore doubles with the second driver.
            const double p1 = maxPowerAt(s1, 25.0).pMax, p2 = maxPowerAt(s2, 25.0).pMax;
            if (std::fabs(p2 / p1 - 2.0) > 0.04) pmax = false;
        }
        // The same holds for every solver-based enclosure: at equal TOTAL power
        // each driver takes P/N, so cone travel cannot depend on the wiring —
        // including Separate (one amp per driver).
        BoxModel line = makeLine();
        const Case solved[] = { {"vented", makeVented()}, {"BP4", bp4}, {"BP6", bp6}, {"line", line} };
        for (const Case &c : solved) {
            bool same = true;
            for (double P : {1.0, 60.0})
                for (double f : {20.0, 35.0, 60.0}) {
                    BoxModel a = c.m; a.numDrivers = 2; a.wiringMode = WM::Series;
                    BoxModel b = a;   b.wiringMode = WM::Parallel;
                    BoxModel x = a;   x.wiringMode = WM::Separate;
                    const double xs = coneDisplacement_mm(a, f, P);
                    if (!(xs > 0.0)
                        || std::fabs(coneDisplacement_mm(b, f, P) - xs) > 2e-3 * xs
                        || std::fabs(coneDisplacement_mm(x, f, P) - xs) > 2e-3 * xs) same = false;
                }
            char msg[96];
            std::snprintf(msg, sizeof(msg),
                          "%s: cone travel at equal total power is wiring-independent", c.name);
            check(same, msg);
        }

        // One amp per driver sees one driver: 2 separate drivers in twice the
        // box read the lone driver's impedance.
        BoxModel vSep = makeVented(); vSep.numDrivers = 2; vSep.wiringMode = WM::Separate;
        vSep.volumeL *= 2; vSep.numPorts = 2;
        bool zSep = true;
        for (double f : {20.0, 32.0, 60.0})
            if (std::fabs(systemImpedance(vSep, f, 0.0) - systemImpedance(makeVented(), f, 0.0))
                > 1e-9 * systemImpedance(makeVented(), f, 0.0)) zSep = false;
        check(zSep, "vented: separate wiring shows the per-amp (single-driver) impedance");

        check(perDrv, "sealed: same power per driver -> same cone travel (series/parallel/separate)");
        check(total,  "sealed: same total power -> each of 2 cones moves 1/sqrt(2) as far");
        check(pmax,   "sealed: two drivers take twice the power before Xmax");
    }

    // ── Transmission line: gating, SPL curve, excursion, max power ─
    {
        const BoxModel m = makeLine();
        check(hasSystemZData(m) && hasExcursionData(m) && hasMaxSplData(m),
              "line: reference model qualifies for Z / excursion / max SPL");
        BoxModel bad = m; bad.lineLength_cm = 0.0;
        check(!hasExcursionData(bad) && !hasMaxSplData(bad),
              "line: zero length disqualifies");

        const SplContext c = makeSplContext(m);
        check(c.ref > 0.0, "line: SPL reference amplitude positive");
        bool finite = true;
        for (double f : {10.0, 25.0, 50.0, 100.0, 250.0, 1000.0})
            if (!std::isfinite(splSmallSignalDb(m, c, f))) finite = false;
        check(finite, "line: small-signal SPL finite across 10 Hz – 1 kHz");
        const double dbLow = splSmallSignalDb(m, c, 10.0);
        const double dbMid = splSmallSignalDb(m, c, 60.0);
        std::printf("      line SPL: 10 Hz = %.1f dB, 60 Hz = %.1f dB (rated %.1f)\n",
                    dbLow, dbMid, m.spl);
        check(dbLow < dbMid - 12.0, "line: strong rolloff below the quarter-wave");

        // The line is a linear system: x scales exactly as sqrt(P).
        const double f  = 25.0;
        const double x1 = coneDisplacement_mm(m, f, 1.0);
        check(x1 > 0.0, "line: 1 W displacement positive");
        check(std::fabs(coneDisplacement_mm(m, f, 4.0) - 2.0 * x1) < 1e-9 * x1,
              "line: displacement scales as sqrt(P)");
        const auto mp = maxPowerAt(m, f);
        const double analytic = (m.xmax_mm / x1) * (m.xmax_mm / x1);
        check(mp.limiter == MaxSplPoint::Xmax, "line: Xmax is the limiter (no port)");
        check(std::fabs(mp.pMax - analytic) <= 0.02 * analytic,
              "line: bisection matches analytic max power");
    }

    // ── Transmission line: several drivers on one line ────────────
    {
        // N drivers wired together are, exactly, one driver with the scaled
        // parameters — so the displacement of each cone must match it.
        bool seriesOk = true, parallelOk = true, zOk = true;
        for (double f : {15.0, 25.0, 50.0, 120.0}) {
            BoxModel two = makeLine(); two.numDrivers = 2;          // series
            BoxModel big = makeLine();
            big.mms_g *= 2; big.Sd_cm2 *= 2; big.BL *= 2; big.Re *= 2;
            const double a = coneDisplacement_mm(two, f, 10.0);
            const double b = coneDisplacement_mm(big, f, 10.0);
            if (std::fabs(a - b) > 1e-9 * b) seriesOk = false;
            if (std::fabs(systemImpedance(two, f, 10.0) - systemImpedance(big, f, 10.0))
                > 1e-9 * systemImpedance(big, f, 10.0)) zOk = false;

            BoxModel par = makeLine(); par.numDrivers = 2;
            par.wiringMode = BoxModel::WiringMode::Parallel;
            BoxModel bigP = makeLine();
            bigP.mms_g *= 2; bigP.Sd_cm2 *= 2; bigP.Re /= 2;
            const double ap = coneDisplacement_mm(par,  f, 10.0);
            const double bp = coneDisplacement_mm(bigP, f, 10.0);
            if (std::fabs(ap - bp) > 1e-9 * bp) parallelOk = false;
        }
        check(seriesOk,   "line: 2 series drivers move like the equivalent single driver");
        check(parallelOk, "line: 2 parallel drivers move like the equivalent single driver");
        check(zOk,        "line: 2-driver impedance equals the equivalent single driver");

        // Physical sanity: doubling drivers, line area and power leaves each
        // cone doing the same work (small differences come from the wider
        // pipe's end correction and wall loss).
        BoxModel one = makeLine();
        BoxModel dbl = makeLine(); dbl.numDrivers = 2;
        dbl.lineDiameter_mm = one.lineDiameter_mm * std::sqrt(2.0);
        bool scaleOk = true;
        for (double f : {20.0, 35.0, 60.0}) {
            const double r = coneDisplacement_mm(dbl, f, 20.0)
                           / coneDisplacement_mm(one, f, 10.0);
            std::printf("      line 2x system @%2.0f Hz: per-cone excursion ratio %.3f\n", f, r);
            if (std::fabs(r - 1.0) > 0.10) scaleOk = false;
        }
        check(scaleOk, "line: doubled system at doubled power keeps per-cone excursion");
    }

    // ── Transmission line: drivers at each end (dual) ─────────────
    {
        BoxModel dual = makeLine();
        dual.lineDualDriver = 1; dual.lineClosedEnd = 1;
        BoxModel half = makeLine();                 // one driver, closed L/2
        half.lineLength_cm = dual.lineLength_cm / 2.0; half.lineClosedEnd = 1;

        // Symmetric pair ≡ single driver on the half line (virtual wall), so at
        // twice the power each cone moves exactly as the single driver does.
        bool xOk = true;
        for (double f : {15.0, 40.0, 80.0, 150.0}) {
            const double xd = coneDisplacement_mm(dual, f, 20.0);
            const double xh = coneDisplacement_mm(half, f, 10.0);
            if (std::fabs(xd - xh) > 1e-6 * xh) xOk = false;
        }
        check(xOk, "dual: pair at 2P moves each cone like the half-line driver at P");

        // Level: rated sensitivity is the PAIR's (+3 dB over one driver), and
        // the curve is the half-line curve shifted by exactly that.
        half.spl = 89.0;
        dual.spl = half.spl + 10.0 * std::log10(2.0);
        const SplContext cd = makeSplContext(dual), ch = makeSplContext(half);
        bool lvlOk = true;
        for (double f : {15.0, 40.0, 80.0, 150.0, 400.0}) {
            const double d = splSmallSignalDb(dual, cd, f) - splSmallSignalDb(half, ch, f);
            if (std::fabs(d - 10.0 * std::log10(2.0)) > 1e-6) lvlOk = false;
        }
        check(lvlOk, "dual: pair plays exactly 3.01 dB above the half-line driver at equal power");

        // Unequal offsets: the two cones move differently and the reported
        // displacement must be the larger one at every frequency.
        BoxModel asym = dual; asym.lineDriver2Offset_pct = 12.0;
        bool maxOk = true; double fWorst = 0.0, worst = 1.0;
        for (int i = 0; i <= 200; ++i) {
            const double f  = 10.0 * std::pow(40.0, i / 200.0);       // 10–400 Hz
            const double x1 = lineDriverX_mm(asym, f, 10.0, false);
            const double x2 = lineDriverX_mm(asym, f, 10.0, true);
            const double x  = coneDisplacement_mm(asym, f, 10.0);
            if (std::fabs(x - std::max(x1, x2)) > 1e-9 * std::max(x1, x2)) maxOk = false;
            if (x2 / x1 > worst) { worst = x2 / x1; fWorst = f; }
        }
        std::printf("      dual asym: driver 2 moves up to %.2fx driver 1 (at %.0f Hz)\n",
                    worst, fWorst);
        check(maxOk, "dual: displacement reports the harder-worked driver");
        check(worst > 1.05, "dual: unequal offsets make driver 2 the limiting cone somewhere");
    }

    // ── Thermal (rated RMS power) limit ───────────────────────────
    {
        BoxModel m = makeSealed();
        m.pe_W = 200.0;
        m.numDrivers = 2;
        check(thermalPowerLimit(m) == 400.0,
              "thermal: capacity scales with driver count");
        m.numDrivers = 1;

        const double th = thermalSplDb(m, 1000.0);
        check(std::isfinite(th) && std::abs(th - splAtPowerDb(m, 1000.0, 200.0)) < 1e-9,
              "thermal: SPL ceiling = the level at the rated power");

        m.pe_W = 0.0;
        check(thermalPowerLimit(m) == 0.0, "thermal: unknown Pe -> no capacity");
        check(!std::isfinite(thermalSplDb(m, 1000.0)),
              "thermal: unknown Pe yields NaN ceiling");
    }

    // ── Travel and level from first principles ────────────────────
    // Drive each box with a sine of known RMS voltage, follow it in time, and
    // compare what the cone and the air do with what the plots are told.
    {
        BoxModel sealed = makeSealed(), ib = makeSealed(), two = makeSealed();
        // A driver whose Q values follow from its motor, so closed form and circuit agree.
        for (BoxModel *b : {&sealed, &ib, &two}) {
            b->Qes = 2.0 * pp::PI * b->fs * b->mms_g * 1e-3 * b->Re / (b->BL * b->BL);
            b->Qts = b->Qms * b->Qes / (b->Qms + b->Qes);
        }
        ib.encType = BoxModel::EncType::IB; ib.alpha = 0.0; ib.Fc = ib.fs; ib.Qtc = ib.Qts;
        two.numDrivers = 2; two.wiringMode = BoxModel::WiringMode::Separate;
        BoxModel bp4 = makeVented(); bp4.encType = BoxModel::EncType::Bandpass4;
        bp4.volumeFront_L = 25.0; bp4.fbFront = 60.0; bp4.QLFront = 7.0;
        BoxModel bp6 = bp4; bp6.encType = BoxModel::EncType::Bandpass6; bp6.fb = 28.0;
        bp6.portFrontWidth_mm = 90.0;
        const struct { const char *name; BoxModel m; } boxes[] = {
            {"sealed", sealed}, {"infinite baffle", ib}, {"two sealed, own amps", two},
            {"vented", makeVented()}, {"BP4", bp4}, {"BP6", bp6}, {"line", makeLine()} };

        for (const auto &b : boxes) {
            const BoxModel &m = b.m;
            const double N = m.numDrivers, Sd = m.Sd_cm2 * 1e-4;
            double worstX = 0.0, worstDb = 0.0;
            for (double f : {20.0, 32.0, 52.0, 90.0}) {
                const double P = 40.0, w = 2.0 * pp::PI * f;
                // Power is the mean of |v·i| at the terminals: P/N per driver.
                std::complex<double> cone, net;    // per RMS volt on the terminals
                double Z;
                if (isVented(m))        { auto s = pp::portedSolve(m, f, P);  cone = s.cone; net = s.cone - s.port; Z = s.Zin; }
                else if (isBandpass(m)) { cone = pp::bandpassAmplitudes(m, f, P).cone; net = pp::bandpassSplRaw(m, f, P) / w; Z = pp::bandpassImpedance(m, f, P); }
                else if (isTL(m))       { auto s = pp::lineSolve(m, f); cone = s.cone; net = s.cone - s.exit; Z = s.Zin; }
                else {
                    const double Cms = 1.0 / (std::pow(2.0 * pp::PI * m.Fc, 2) * m.mms_g * 1e-3);
                    const std::complex<double> Zm(sealedMechResistance(m), w * m.mms_g * 1e-3 - 1.0 / (w * Cms));
                    const std::complex<double> Ze = m.Re + m.BL * m.BL / Zm;
                    cone = net = N * Sd * (m.BL / Ze) / Zm;   // each on its own amp
                    Z = std::abs(Ze);
                }
                const double amps  = m.wiringMode == BoxModel::WiringMode::Separate ? N : 1.0;
                const double Vpeak = std::sqrt(2.0) * std::sqrt(P / amps * Z);
                double xLo = 0.0, xHi = 0.0, p2 = 0.0;
                constexpr int kSteps = 3600;
                for (int i = 0; i < kSteps; ++i) {
                    const std::complex<double> turn = std::polar(1.0, 2.0 * pp::PI * i / kSteps);
                    const double x = (cone / (N * Sd) * Vpeak * turn / std::complex<double>(0.0, w)).real();
                    const double p = (net * Vpeak * turn * std::complex<double>(0.0, w)).real() * pp::RHO / (2.0 * pp::PI);
                    xLo = std::min(xLo, x); xHi = std::max(xHi, x); p2 += p * p / kSteps;
                }
                const double swing = (xHi - xLo) / 2.0 * 1000.0;
                const double db    = 20.0 * std::log10(std::sqrt(p2) / 20e-6);
                worstX  = std::max(worstX,  std::fabs(coneDisplacement_mm(m, f, P) / swing - 1.0));
                worstDb = std::max(worstDb, std::fabs(splAtPowerDb(m, f, P) - db));
            }
            std::printf("      %s: travel %.1e, level %.1e dB off the sine\n", b.name, worstX, worstDb);
            check(worstX < 1e-4 && worstDb < 1e-3, "travel is the peak of the sine, level that of its air");
        }

        // Port speed likewise: the peak of the air swinging through the port.
        {
            const BoxModel v = makeVented();
            bool ok = true, atLimit = false;
            for (double f : {20.0, 32.0, 60.0}) {
                const auto s = pp::portedSolve(v, f, 40.0);
                const double peak = std::sqrt(2.0) * std::abs(s.port) * std::sqrt(40.0 * s.Zin) / pp::portArea_m2(v);
                if (std::fabs(pp::portAirVelocity(v, f, 40.0) / peak - 1.0) > 1e-3) ok = false;
                for (bool front : {true, false}) {
                    const auto b = pp::bandpassSolve(bp6, f, 40.0);
                    const double area = front ? pp::portFrontArea_m2(bp6) : pp::portArea_m2(bp6);
                    const double pk = std::sqrt(2.0) * std::abs(front ? b.frontPort : b.rearPort)
                                    * std::sqrt(40.0 * b.Zin) / area;
                    if (std::fabs(pp::bandpassPortVelocity(bp6, f, 40.0, front) / pk - 1.0) > 1e-3) ok = false;
                }
                const auto mp = maxPowerAt(v, f);
                if (mp.limiter == MaxSplPoint::Port)
                    atLimit = std::fabs(pp::portAirVelocity(v, f, mp.pMax) - 17.0) < 0.05;
            }
            check(ok, "port speed is the peak of the air in the port (vented, BP6 front and rear)");
            check(atLimit, "a port-limited box is driven to a peak of 17 m/s");
        }

        // At Xmax a sealed box plays what a piston of its size does, whatever
        // its impedance is there: at the peak as well as away from it.
        for (double f : {20.0, sealed.Fc, 90.0}) {
            const double w = 2.0 * pp::PI * f;
            const double p = pp::RHO * w * w * sealed.Sd_cm2 * 1e-4 * sealed.xmax_mm * 1e-3 / std::sqrt(2.0) / (2.0 * pp::PI);
            check(std::fabs(maxSplDb(sealed, f, maxPowerAt(sealed, f)) - 20.0 * std::log10(p / 20e-6)) < 0.02,
                  "sealed: max SPL is that of a piston at Xmax");
        }
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll modeleval tests passed.\n");
    return g_failures;
}
