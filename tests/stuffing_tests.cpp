// Stuffing in a box chamber (stuffing.h, pp::chamberOf): what it is anchored
// to, and that every box type takes it up the same way.
//   1. an empty chamber is exactly what it was before stuffing existed
//   2. the apparent volume stays inside the range measured for filled boxes
//   3. the loss is the low-frequency limit of the stuffed-duct model
//   4. sealed: the closed form (Fc, Qtc) equals the circuit with the same box
//   5. vented and bandpass: the tuning stays where it is set, the port loses
//      output, and the port gets shorter by what the box gained
//   6. suggested sizes are for the box that is built
#include "alignments.h"
#include "bandpassphysics.h"
#include "linephysics.h"
#include "plots/modeleval.h"
#include "portgeometry.h"
#include "portphysics.h"
#include "stuffing.h"
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}
static double dB(double ratio) { return 20.0 * std::log10(ratio); }

// A 12-inch driver whose Q values and Vas follow from its motor, mass and
// suspension, so that the closed forms and the circuit describe one driver.
static BoxModel driver()
{
    using namespace pp;
    BoxModel m;
    m.fs = 30.0; m.Qms = 4.0; m.Re = 6.0; m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    const double ws = 2.0 * PI * m.fs, mms = m.mms_g * 1e-3, Sd = m.Sd_cm2 * 1e-4;
    m.Qes   = ws * mms * m.Re / (m.BL * m.BL);
    m.Qts   = m.Qms * m.Qes / (m.Qms + m.Qes);
    m.Vas_L = RHO * g_C * g_C * Sd * Sd / (ws * ws * mms) * 1e3;
    m.numDrivers = 1; m.wiringMode = BoxModel::WiringMode::Series;
    return m;
}
static BoxModel sealed(double litres, double stuffing_kgm3)
{
    BoxModel m = driver();
    m.encType = BoxModel::EncType::Sealed;
    m.volumeL = litres; m.stuffing_kgm3 = stuffing_kgm3;
    const pp::SealedSystem s = pp::sealedSystem(m);      // what recalculate() stores
    m.alpha = s.alpha; m.Fc = s.Fc; m.Qtc = s.Qtc;
    return m;
}
static BoxModel vented(double litres, double fb, double stuffing_kgm3)
{
    BoxModel m = driver();
    m.encType = BoxModel::EncType::Vented;
    m.volumeL = litres; m.fb = fb; m.QL = 7.0; m.stuffing_kgm3 = stuffing_kgm3;
    m.portShape = 0; m.portWidth_mm = 100.0; m.numPorts = 1;
    return m;
}
static BoxModel bandpass(BoxModel::EncType t)
{
    BoxModel m = driver();
    m.encType = t;
    m.volumeL = 30.0; m.fb = 28.0; m.QL = 7.0;
    m.volumeFront_L = 25.0; m.fbFront = 60.0; m.QLFront = 7.0;
    m.portShape = 0; m.portWidth_mm = 100.0; m.numPorts = 1;
    m.portFrontShape = 0; m.portFrontWidth_mm = 100.0; m.numPortsFront = 1;
    return m;
}
// Loudest point of a bandpass box, small signal.
static double bandpassPeak(const BoxModel &m)
{
    double peak = 0.0;
    for (double f = 15.0; f < 300.0; f *= 1.01) peak = std::max(peak, pp::bandpassSplRaw(m, f, 0.0));
    return peak;
}

int main()
{
    using namespace pp;

    // ── 1. Empty: exactly as before ─────────────────────────────────────
    {
        check(stuffing::apparentVolumeFactor(0.0) == 1.0 && stuffing::chamberResistance(0.04, 0.0) == 0.0
              && stuffing::flowResistivity(0.0) == 0.0 && stuffing::mass_g(40.0, 0.0) == 0.0,
              "no stuffing: no factor, no loss, no wool");
        const Chamber c = chamberOf(40.0, 0.0);
        check(c.Cab == 40.0 * 1e-3 / (RHO * g_C * g_C) && c.Rab == 0.0
              && chamberZ(c, 100.0) == Cpx(0.0, -1.0 / (100.0 * c.Cab)),
              "empty chamber: the plain compliance, bit for bit");
        const BoxModel m = sealed(40.0, 0.0);
        const double k = std::sqrt(m.alpha + 1.0);
        check(m.alpha == m.Vas_L * 1e-3 / (40.0 * 1e-3) && m.Fc == m.fs * k && m.Qtc == m.Qts * k,
              "empty sealed box: the textbook Fc and Qtc, bit for bit");
        check(sealedStuffingLoss(m, m.alpha, m.Fc) == 0.0, "empty sealed box: no added loss");
    }

    // ── 2. Apparent volume ─────────────────────────────────────────────
    {
        bool rises = true;
        double prev = 1.0;
        for (double d = 0.5; d <= 30.0; d += 0.5) {
            const double k = stuffing::apparentVolumeFactor(d);
            rises = rises && k > prev;
            prev = k;
        }
        std::printf("      acts like: x%.3f at 4, x%.3f at 8, x%.3f at 16, x%.3f at 30 kg/m3\n",
                    stuffing::apparentVolumeFactor(4.0), stuffing::apparentVolumeFactor(8.0),
                    stuffing::apparentVolumeFactor(16.0), stuffing::apparentVolumeFactor(30.0));
        check(rises, "more wool, larger apparent box");
        check(prev < 1.4, "never past the isothermal limit of 1.4");
        check(stuffing::apparentVolumeFactor(16.0) > 1.15 && stuffing::apparentVolumeFactor(30.0) < 1.25,
              "a filled box gains 15 to 25 % (Small 1972)");
        check(apparentVolume_L(40.0, 16.0) == 40.0 * stuffing::apparentVolumeFactor(16.0)
              && stuffing::mass_g(40.0, 16.0) == 640.0, "40 L at 16 kg/m3: 640 g of wool");
    }

    // ── 3. The loss: low-frequency limit of the stuffed duct ───────────
    {
        // A closed duct as long as it is wide, holding the same volume.
        const double V = 0.040, L = std::cbrt(V), S = V / L;
        BoxModel duct = driver();
        duct.encType = BoxModel::EncType::TransmissionLine;
        duct.lineClosedEnd = 1; duct.lineShape = 0;
        duct.lineLength_cm = L * 100.0;
        duct.lineDiameter_mm = 2.0 * std::sqrt(S / PI) * 1000.0;
        check(std::fabs(lineVolume_m3(duct) - V) < 1e-9 * V, "the test duct holds the box volume");
        // The duct model also has a wall loss, there with or without wool. At
        // low frequency it is a leak G across the compliance, and the wool
        // divides it by √(1 + σ/(jωρ)) (linephysics: y = γ/Zc). Take it from
        // the EMPTY duct, so that what the wool adds can be told apart.
        const double f = 5.0, w = 2.0 * PI * f;                         // kL = 0.03
        duct.lineStuffing_kgm3 = 0.0;
        const Cpx yEmpty = Cpx(1.0) / lineDuct(duct, f).Za;             // jωC + G
        bool agrees = true;
        for (double d : { 4.0, 8.0, 16.0, 30.0 }) {
            duct.lineStuffing_kgm3 = d;
            const Cpx wool = std::sqrt(Cpx(1.0) + stuffing::flowResistivity(d) / (Cpx(0.0, 1.0) * w * RHO));
            const double wallPart = (Cpx(1.0) / (Cpx(0.0, yEmpty.imag()) + yEmpty.real() / wool)).real();
            const double fromDuct = lineDuct(duct, f).Za.real() - wallPart;
            const double lumped   = stuffing::chamberResistance(V, d);
            std::printf("      %4.0f kg/m3: the wool adds %.1f in the duct, %.1f in the chamber (Pa.s/m3)\n",
                        d, fromDuct, lumped);
            agrees = agrees && std::fabs(fromDuct - lumped) < 0.01 * lumped;
        }
        check(agrees, "chamber loss equals what the wool adds to a duct at low frequency (1 %)");
        check(lineFlowResistivity(10.0) == stuffing::flowResistivity(10.0)
              && std::fabs(stuffing::flowResistivity(10.0) - 628.0) < 1.0,
              "one flow-resistivity fit for line and box");

        // In the usual terms: the absorption Q of a 40 L box at 40 Hz.
        const double q4 = chamberAbsorptionQ(chamberOf(40.0, 4.0), 40.0);
        const double q8 = chamberAbsorptionQ(chamberOf(40.0, 8.0), 40.0);
        const double q16 = chamberAbsorptionQ(chamberOf(40.0, 16.0), 40.0);
        std::printf("      absorption Q of 40 L at 40 Hz: %.0f, %.0f, %.0f (4, 8, 16 kg/m3)\n", q4, q8, q16);
        check(q4 > 50.0 && q4 < 100.0 && q8 > 20.0 && q8 < 50.0 && q16 > 5.0 && q16 < 20.0,
              "absorption Q in the usual ranges: lined 50-100, half 20-50, filled 5-20");
        check(chamberAbsorptionQ(chamberOf(40.0, 0.0), 40.0) == 0.0, "empty: no absorption figure");
    }

    // ── 4. Sealed: closed form against the circuit ─────────────────────
    {
        const BoxModel empty = sealed(30.0, 0.0), full = sealed(30.0, 16.0);
        std::printf("      30 L sealed: Fc %.2f -> %.2f Hz, Qtc %.3f -> %.3f\n",
                    empty.Fc, full.Fc, empty.Qtc, full.Qtc);
        check(full.Fc < empty.Fc && full.Qtc < empty.Qtc, "stuffing lowers Fc and Qtc");
        // The larger apparent box alone accounts for part of the Qtc drop.
        const BoxModel bigger = sealed(apparentVolume_L(30.0, 16.0), 0.0);
        check(std::fabs(full.Fc - bigger.Fc) < 1e-9 * full.Fc, "Fc is that of the box it acts like");
        check(full.Qtc < bigger.Qtc, "and its loss takes Qtc lower than the size alone");

        // The same box as a circuit: the ported solve with its port blocked.
        for (int n : { 1, 2 }) {
            BoxModel m = driver();
            m.encType = BoxModel::EncType::Sealed;
            m.numDrivers = n;
            m.wiringMode = n > 1 ? BoxModel::WiringMode::Parallel : BoxModel::WiringMode::Series;
            m.volumeL = 30.0; m.stuffing_kgm3 = 16.0;
            const SealedSystem s = sealedSystem(m);
            m.alpha = s.alpha; m.Fc = s.Fc; m.Qtc = s.Qtc; m.spl = 90.0;
            const Cpx blocked(1e15, 0.0);
            auto circuit = [&](double f) { return portCore(m, f, blocked); };

            double worstZ = 0.0, worstX = 0.0, worstSpl = 0.0;
            const double refCircuit = 2.0 * PI * 2000.0 * std::abs(circuit(2000.0).cone);
            const double refForm    = splSmallSignalDb(m, {}, 2000.0);
            for (double f : { 15.0, 0.5 * s.Fc, s.Fc, 1.5 * s.Fc, 120.0, 300.0 }) {
                const PortCoreResult c = circuit(f);
                worstZ = std::max(worstZ, std::fabs(systemImpedance(m, f, 0.0) / c.Zin - 1.0));
                const double power = 50.0;
                const double xCircuit = std::abs(c.cone) / driverScaling(m).Sd
                                      * driveVoltage(m, power, c.Zin) / (2.0 * PI * f)
                                      * std::sqrt(2.0) * 1000.0;      // RMS -> peak
                worstX = std::max(worstX, std::fabs(coneDisplacement_mm(m, f, power) / xCircuit - 1.0));
                const double splCircuit = dB(2.0 * PI * f * std::abs(c.cone) / refCircuit);
                worstSpl = std::max(worstSpl, std::fabs(splSmallSignalDb(m, {}, f) - refForm - splCircuit));
            }
            std::printf("      %d driver(s): impedance %.2e, excursion %.2e, level %.3f dB off the circuit\n",
                        n, worstZ, worstX, worstSpl);
            check(worstZ < 1e-6,     n == 1 ? "stuffed sealed box: impedance equals the circuit"
                                            : "two drivers: impedance equals the circuit");
            check(worstX < 1e-6,     n == 1 ? "stuffed sealed box: excursion equals the circuit"
                                            : "two drivers: excursion equals the circuit");
            check(worstSpl < 0.01,   n == 1 ? "stuffed sealed box: Fc and Qtc give the circuit's response"
                                            : "two drivers: Fc and Qtc give the circuit's response");
        }
    }

    // ── 5. Vented ──────────────────────────────────────────────────────
    {
        const BoxModel empty = vented(50.0, 32.0, 0.0), lined = vented(50.0, 32.0, 4.0),
                       full = vented(50.0, 32.0, 16.0);
        // Chamber and port still resonate at fb: their reactances cancel there.
        const double wb = 2.0 * PI * full.fb;
        const Cpx loop = chamberZ(chamberOf(full.volumeL, full.stuffing_kgm3), wb) + portZ(full, full.fb, 0.0);
        check(std::fabs(loop.imag()) < 1e-9 * std::abs(portZ(full, full.fb, 0.0)),
              "stuffed vented box: still tuned to fb");

        // What the loss alone costs the port: against an EMPTY box as large as
        // the stuffed one acts, so that only the resistance differs. The
        // port's share of the cone's air falls with the loss ratio QL/QB, but
        // the cone is also less held back at fb, so the port loses less.
        auto portLoss = [&](const BoxModel &stuffed) {
            const BoxModel same = vented(apparentVolume_L(stuffed.volumeL, stuffed.stuffing_kgm3), 32.0, 0.0);
            return -dB(portedPortSplRaw(stuffed, 32.0, 0.0) / portedPortSplRaw(same, 32.0, 0.0));
        };
        auto lossRatio = [&](const BoxModel &stuffed) {
            const double Qa = chamberAbsorptionQ(chamberOf(stuffed.volumeL, stuffed.stuffing_kgm3), 32.0);
            return dB(stuffed.QL / (1.0 / (1.0 / stuffed.QL + 1.0 / Qa)));
        };
        const double lossLined = portLoss(lined), lossFull = portLoss(full);
        std::printf("      port output at fb: -%.2f dB lined (4), -%.2f dB filled (16 kg/m3);"
                    " loss ratios %.2f and %.2f dB\n", lossLined, lossFull, lossRatio(lined), lossRatio(full));
        check(lossLined > 0.0 && lossFull > lossLined, "the more wool, the more the port loses");
        check(lossLined < lossRatio(lined) && lossFull < lossRatio(full),
              "but less than the loss ratio, as the cone moves more freely");
        check(std::fabs(dB(portedSplRaw(full, 400.0, 0.0) / portedSplRaw(empty, 400.0, 0.0))) < 0.05,
              "the level above the bass is not touched");

        const double lenEmpty = portgeo::portLength(portgeo::mainPort(empty)).effective_m;
        const double lenFull  = portgeo::portLength(portgeo::mainPort(full)).effective_m;
        check(std::fabs(lenFull * stuffing::apparentVolumeFactor(16.0) / lenEmpty - 1.0) < 1e-12,
              "the port is shorter by what the box gained");
        check(portedSolve(full, 32.0, 100.0).u > 0.0 && portedSolve(full, 32.0, 100.0).u
                  < portedSolve(empty, 32.0, 100.0).u, "less air moves through the port of a stuffed box");
    }

    // ── 5b. Bandpass ───────────────────────────────────────────────────
    for (BoxModel::EncType t : { BoxModel::EncType::Bandpass4, BoxModel::EncType::Bandpass6 }) {
        const bool bp6 = t == BoxModel::EncType::Bandpass6;
        const BoxModel empty = bandpass(t);
        BoxModel front = empty, rear = empty;
        front.stuffingFront_kgm3 = 16.0;
        rear.stuffing_kgm3 = 16.0;

        // Each chamber takes its own stuffing, and only its own.
        const double w = 2.0 * PI * 45.0;
        auto zFront = [&](const BoxModel &m, double om) {
            return chamberAcousticZ(chamberOf(m.volumeFront_L, m.stuffingFront_kgm3), m.fbFront, m.QLFront,
                                    om, 0.0, 1e-2, 0, 1);
        };
        check(bandpassSolve(front, 45.0, 0.0).Zin != bandpassSolve(empty, 45.0, 0.0).Zin
              && bandpassSolve(rear, 45.0, 0.0).Zin != bandpassSolve(empty, 45.0, 0.0).Zin
              && bandpassSolve(front, 45.0, 0.0).Zin != bandpassSolve(rear, 45.0, 0.0).Zin,
              bp6 ? "6th order: front and rear stuffing each change the box, differently"
                  : "4th order: front and rear stuffing each change the box, differently");
        check(zFront(rear, w) == zFront(empty, w), bp6 ? "6th order: rear stuffing leaves the front chamber alone"
                                                       : "4th order: rear stuffing leaves the front chamber alone");

        // The stuffed front chamber still resonates at its tuning.
        const double wf = 2.0 * PI * front.fbFront;
        check(std::abs(zFront(front, wf)) > std::abs(zFront(front, 0.97 * wf))
              && std::abs(zFront(front, wf)) > std::abs(zFront(front, 1.03 * wf)),
              bp6 ? "6th order: stuffed front chamber still tuned to its fb"
                  : "4th order: stuffed front chamber still tuned to its fb");

        // What the loss alone costs: against an empty front chamber as large
        // as the stuffed one acts (a larger chamber by itself moves the peak).
        auto peakLoss = [&](double density) {
            BoxModel stuffed = empty, same = empty;
            stuffed.stuffingFront_kgm3 = density;
            same.volumeFront_L = apparentVolume_L(empty.volumeFront_L, density);
            return -dB(bandpassPeak(stuffed) / bandpassPeak(same));
        };
        const double drop = peakLoss(16.0), dropLight = peakLoss(4.0);
        std::printf("      %s: front stuffing takes %.2f dB (4) and %.2f dB (16 kg/m3) off the peak\n",
                    bp6 ? "BP6" : "BP4", dropLight, drop);
        check(dropLight > 0.0 && drop > dropLight,
              bp6 ? "6th order: stuffing the front chamber costs output, more wool more"
                  : "4th order: stuffing the front chamber costs output, more wool more");

        // The port that tunes the front chamber follows the front stuffing.
        const portgeo::PortSpec p0 = bp6 ? portgeo::frontPort(empty) : portgeo::mainPort(empty);
        const portgeo::PortSpec p1 = bp6 ? portgeo::frontPort(front) : portgeo::mainPort(front);
        const portgeo::PortSpec p2 = bp6 ? portgeo::frontPort(rear)  : portgeo::mainPort(rear);
        check(p1.volume_m3 > p0.volume_m3 && p2.volume_m3 == p0.volume_m3,
              bp6 ? "6th order: front port length goes by the front chamber's stuffing"
                  : "4th order: its port length goes by the front chamber's stuffing");
        if (bp6)
            check(portgeo::mainPort(rear).volume_m3 > portgeo::mainPort(empty).volume_m3
                  && portgeo::mainPort(front).volume_m3 == portgeo::mainPort(empty).volume_m3,
                  "6th order: rear port length goes by the rear chamber's stuffing");
    }

    // ── 6. Suggested sizes ─────────────────────────────────────────────
    {
        BoxModel m = driver();
        m.encType = BoxModel::EncType::Sealed;
        const alignments::Suggestion empty = alignments::sealedFor(m, 0.7071);
        m.stuffing_kgm3 = 16.0;
        const alignments::Suggestion full = alignments::sealedFor(m, 0.7071);
        check(empty.ok && full.ok && full.volumeL < empty.volumeL, "stuffed: a smaller sealed box is suggested");
        BoxModel built = m;
        built.volumeL = full.volumeL;
        std::printf("      Qtc 0.707: %.2f L empty, %.2f L stuffed (Qtc there %.4f)\n",
                    empty.volumeL, full.volumeL, sealedSystem(built).Qtc);
        check(std::fabs(sealedSystem(built).Qtc - 0.7071) < 1e-4, "and it lands on the Qtc asked for");
        built.stuffing_kgm3 = 0.0; built.volumeL = empty.volumeL;
        check(std::fabs(sealedSystem(built).Qtc - 0.7071) < 1e-4, "as the empty suggestion does");

        BoxModel v = driver();
        v.encType = BoxModel::EncType::Vented;
        const alignments::Suggestion ve = alignments::ventedB4(v);
        v.stuffing_kgm3 = 8.0;
        const alignments::Suggestion vf = alignments::ventedB4(v);
        check(ve.ok && vf.ok && vf.fb == ve.fb
              && std::fabs(vf.volumeL * stuffing::apparentVolumeFactor(8.0) / ve.volumeL - 1.0) < 1e-12,
              "vented: same tuning, box smaller by what the stuffing adds");

        BoxModel b = bandpass(BoxModel::EncType::Bandpass4);
        const BP4FlatResult be = bp4MaxFlat(b);
        b.stuffing_kgm3 = 16.0;
        const BP4FlatResult bf = bp4MaxFlat(b);
        check(be.ok && bf.ok && bf.Vf_L == be.Vf_L
              && std::fabs(bf.Vr_L * stuffing::apparentVolumeFactor(16.0) / be.Vr_L - 1.0) < 1e-12,
              "bandpass: only the stuffed chamber is built smaller");
    }

    // ── 7. How much wool a line takes ──────────────────────────────────
    {
        BoxModel tl = driver();
        tl.encType = BoxModel::EncType::TransmissionLine;
        tl.lineLength_cm = 200.0; tl.lineShape = 1; tl.lineWidth_mm = 200.0; tl.lineHeight_mm = 100.0;
        check(std::fabs(lineVolume_m3(tl) - 0.040) < 1e-9, "straight line: section times length");
        tl.lineMouthWidth_mm = 100.0; tl.lineMouthHeight_mm = 100.0;       // half the area at the mouth
        const double v = lineVolume_m3(tl);
        check(v > 0.020 && v < 0.040, "tapered line: between its two ends");
        check(lineVolume_m3(BoxModel()) > 0.0 && stuffing::mass_g(lineVolume_m3(tl) * 1e3, 10.0) > 0.0,
              "a line's wool is its volume times the density");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll stuffing tests passed.\n");
    return g_failures;
}
