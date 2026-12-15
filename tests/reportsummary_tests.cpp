// Tests for the PDF report's per-model summary and plain-language findings
// (reportsummary.h). Everything it states must agree with the functions the
// plots draw, evaluated on the effective model at the report's drive level.
#include "reportsummary.h"
#include <cstdio>
#include <cmath>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// Reference driver shared with the modeleval suite, results filled the way
// recalculate() would.
static BoxModel makeSealed()
{
    BoxModel m;
    m.encType = BoxModel::EncType::Sealed;
    m.fs = 30.0; m.Qms = 4.0; m.Qes = 0.4; m.Qts = 0.36;
    m.Re = 6.0;  m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    m.Vas_L = 80.0; m.volumeL = 40.0;
    m.alpha = 2.0;
    m.Fc  = m.fs  * std::sqrt(3.0);
    m.Qtc = m.Qts * std::sqrt(3.0);
    m.eta = 0.005; m.spl = 89.0;
    m.xmax_mm = 8.0; m.xlim_mm = 12.0; m.pe_W = 150.0;
    m.numDrivers = 1;
    m.wiringMode = BoxModel::WiringMode::Series;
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
static BoxModel makeBP6()
{
    BoxModel m = makeVented();
    m.encType = BoxModel::EncType::Bandpass6;
    m.volumeL = 30.0; m.fb = 35.0;
    m.volumeFront_L = 40.0; m.fbFront = 60.0; m.QLFront = 7.0;
    m.portFrontShape = 0; m.portFrontWidth_mm = 100.0; m.numPortsFront = 1;
    m.peakSpl = 92.0;
    return m;
}

int main()
{
    using namespace report;

    // ── Band finder ───────────────────────────────────────────────
    {
        const auto rising = bandsOver([](double f) { return f; }, 100.0);
        check(rising.size() == 1 && std::fabs(rising[0].lo - 100.0) < 0.01
              && rising[0].hi == kBandHi, "bandsOver: rising value gives one band open at the top");
        check(bandsText(rising) == "above 100 Hz", "bandsText: open at the top reads 'above'");

        auto notch = [](double f) { return (f < 50.0 || f > 200.0) ? 10.0 : 1.0; };
        const auto two = bandsOver(notch, 5.0);
        check(two.size() == 2 && std::fabs(two[0].hi - 50.0) < 0.01
              && std::fabs(two[1].lo - 200.0) < 0.01, "bandsOver: edges are bisected to the crossing");
        check(bandsText(two) == "below 50 Hz and above 200 Hz", "bandsText: two bands joined with 'and'");

        const auto mid = bandsOver([](double f) { return (f > 80.0 && f < 120.0) ? 10.0 : 1.0; }, 5.0);
        check(bandsText(mid) == "from 80 to 120 Hz", "bandsText: inner band reads 'from … to'");

        const auto all = bandsOver([](double) { return 10.0; }, 5.0);
        check(bandsText(all) == "across the whole range", "bandsText: full range");
        check(bandsOver([](double) { return 1.0; }, 5.0).isEmpty()
              && bandsText({}).isEmpty(), "bandsOver: nothing over the limit gives no bands");

        // Three bands exercise the comma: "a, b and c".
        const auto three = bandsOver([](double f) {
            return (f < 30.0 || (f > 60.0 && f < 90.0) || f > 400.0) ? 10.0 : 1.0; }, 5.0);
        check(bandsText(three) == "below 30 Hz, from 60 to 90 Hz and above 400 Hz",
              "bandsText: three bands use a comma then 'and'");
    }

    // ── Peak / minimum on a sweep ─────────────────────────────────
    {
        const Peak pk = peakOf([](double f) { return 100.0 - std::fabs(f - 60.0); });
        check(std::fabs(pk.freq - 60.0) < 1.5 && pk.value > 99.0, "peakOf: finds the maximum and where");
        const Peak mn = minOf([](double f) { return 5.0 + std::fabs(f - 200.0); }, F_MIN, F_MAX);
        check(std::fabs(mn.freq - 200.0) < 4.0 && mn.value < 9.0, "minOf: finds the minimum and where");
    }

    // ── Power bookkeeping ─────────────────────────────────────────
    {
        const BoxModel one = makeVented();
        BoxModel two = one; two.numDrivers = 2;
        const auto a = summarise(one, 10.0, true);
        const auto b = summarise(two, 10.0, true);
        const auto c = summarise(two, 10.0, false);
        check(a.totalPowerW == 10.0 && b.totalPowerW == 20.0, "power: per-driver mode multiplies by the driver count");
        check(c.totalPowerW == 10.0, "power: total mode does not");
        check(std::fabs(a.passbandDb - (one.spl + 10.0)) < 1e-9, "level: sensitivity + 10*log10(power)");
        check(std::fabs(b.passbandDb - (two.spl + 10.0 * std::log10(20.0))) < 1e-9,
              "level: uses the model's total power");
        check(b.ratedPowerW == 300.0, "rated power: all drivers");

        BoxModel sep = two; sep.wiringMode = BoxModel::WiringMode::Separate;
        const auto s = summarise(sep, 10.0, true);
        check(s.ampPowerW == 10.0 && b.ampPowerW == 20.0, "amp power: one channel when wired separately");
        check(std::fabs(s.ampVolts() - std::sqrt(s.ampPowerW * s.zMin.value)) < 1e-12
              && std::fabs(s.ampVolts() / s.ampAmps() - s.zMin.value) < 1e-9,
              "amp voltage and current are consistent with the minimum load");
    }

    // ── Nothing exceeded at low power ─────────────────────────────
    {
        const auto s = summarise(makeVented(), 1.0, true);
        check(!s.anyLimitExceeded() && findings(s).isEmpty(), "low power: no findings");
        check(s.travel.value > 0.0 && s.ports.size() == 1 && s.ports[0].label == "Port"
              && s.ports[0].limit == 17.0, "vented: travel and one straight-port check reported");
        check(s.zMin.value > 0.0 && s.zMin.value < 1.2 * 6.0 && s.zMin.value >= 6.0,
              "minimum impedance is about the coil resistance");
    }

    // ── Limits exceeded at high power: figures match the plot functions ──
    {
        const BoxModel m = makeVented();
        const double P = 400.0;
        const auto s = summarise(m, P, true);
        check(!s.overXmax.isEmpty() && s.anyLimitExceeded(), "high power: Xmax is flagged");

        // Independent sweep of the very function the excursion plot draws.
        const BoxModel eff = effmodel::simulated(m);
        double worst = 0.0;
        for (int i = 0; i <= 160; ++i) {
            const double f = kBandLo * std::pow(kBandHi / kBandLo, i / 160.0);
            worst = std::max(worst, coneDisplacement_mm(eff, f, P));
        }
        check(std::fabs(s.travel.value - worst) < 1e-9, "peak travel equals the excursion curve's maximum");
        // Inside a flagged band the curve really is over Xmax; just outside it is not.
        const Band b = s.overXmax.first();
        const double inside = std::sqrt(b.lo * b.hi);
        check(coneDisplacement_mm(eff, inside, P) > m.xmax_mm, "flagged band lies over Xmax");
        if (b.hi < kBandHi * 0.999)
            check(coneDisplacement_mm(eff, b.hi * 1.02, P) <= m.xmax_mm, "just past the band it is back under");

        const QStringList f = findings(s);
        bool saysTravel = false, saysPort = false, saysPower = false;
        for (const QString &line : f) {
            saysTravel = saysTravel || line.startsWith("Cone travel exceeds Xmax (8.0 mm)");
            saysPort   = saysPort   || line.contains("air speed exceeds the 17 m/s limit");
            saysPower  = saysPower  || line.contains("above the rated continuous power (150 W)");
        }
        check(saysTravel, "finding: cone travel, with the limit named");
        check(saysPort == s.overPort(), "finding: port speed appears exactly when the port is over");
        check(saysPower && s.overPower(), "finding: applied power above the rated power");
    }

    // ── Missing Xmax is reported rather than silently passed ──────
    {
        BoxModel m = makeSealed(); m.xmax_mm = 0.0; m.xlim_mm = 0.0;
        const auto s = summarise(m, 20.0, true);
        check(s.overXmax.isEmpty() && !s.anyLimitExceeded(), "no Xmax: nothing can be exceeded");
        const QStringList f = findings(s);
        check(f.size() == 1 && f[0].startsWith("No Xmax on record"), "no Xmax: finding says it was not checked");
    }

    // ── The summary describes the SIMULATED driver ────────────────
    {
        // Isobaric pair: the plots draw the composite driver, so must the summary.
        BoxModel iso = makeVented();
        iso.mounting = BoxModel::Mounting::Isobaric;
        const auto s = summarise(iso, 50.0, true);
        check(s.isobaric && s.units == 1 && s.ratedPowerW == 300.0, "isobaric: one pair, both coils rated");
        const BoxModel eff = effmodel::simulated(iso);
        check(std::fabs(s.travel.value - coneDisplacement_mm(eff, s.travel.freq, 50.0)) < 1e-9,
              "isobaric: travel is the composite driver's");
        check(std::fabs(coneDisplacement_mm(iso, s.travel.freq, 50.0) - s.travel.value)
              > 0.01 * s.travel.value, "isobaric: and differs from the bare driver's");

        // Added cone mass likewise.
        BoxModel heavy = makeVented(); heavy.addedMass_g = 30.0;
        const auto h = summarise(heavy, 50.0, true);
        check(std::fabs(h.travel.value
                        - coneDisplacement_mm(effmodel::simulated(heavy), h.travel.freq, 50.0)) < 1e-9,
              "added mass: travel is the loaded driver's");

        // A subsonic filter reduces the travel it is there to control.
        BoxModel hp = makeVented(); hp.hpfOrder = 4; hp.hpfFreq = 30.0;
        check(summarise(hp, 50.0, true).travel.value < summarise(makeVented(), 50.0, true).travel.value,
              "subsonic filter lowers the reported peak travel");
    }

    // ── Ports per enclosure type ──────────────────────────────────
    {
        check(summarise(makeSealed(), 10.0, true).ports.isEmpty(), "sealed: no port check");
        const auto bp6 = summarise(makeBP6(), 10.0, true);
        check(bp6.ports.size() == 2 && bp6.ports[0].label == "Front port"
              && bp6.ports[1].label == "Rear port", "BP6: front and rear port checked separately");
        check(std::fabs(bp6.passbandDb - (92.0 + 10.0)) < 1e-9, "bandpass: level from the passband peak");
        // A BP4's one port is the Port tab's main port: its flare sets the limit,
        // and the 6th-order front-port fields (not editable for a BP4) do not.
        BoxModel bp4 = makeBP6(); bp4.encType = BoxModel::EncType::Bandpass4;
        bp4.portFlare = 2; bp4.portFrontFlare = 0;
        const auto s4 = summarise(bp4, 10.0, true);
        check(s4.ports.size() == 1 && s4.ports[0].label == "Port" && s4.ports[0].limit == 28.0,
              "BP4: one port, limit follows its flare");
        BoxModel bp4b = bp4; bp4b.portFlare = 0; bp4b.portFrontFlare = 2;
        check(summarise(bp4b, 10.0, true).ports[0].limit == 17.0,
              "BP4: the 6th-order front-port flare does not set the limit");
        BoxModel bp4c = bp4; bp4c.portWidth_mm = 40.0;
        check(summarise(bp4c, 10.0, true).ports[0].speed.value > 2.0 * s4.ports[0].speed.value,
              "BP4: port air speed follows the Port tab's port size");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll reportsummary tests passed.\n");
    return g_failures;
}
