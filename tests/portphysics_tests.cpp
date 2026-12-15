#include "portphysics.h"
#include "bandpassphysics.h"
#include "bandpassalign.h"
#include "portgeometry.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// A known, fully-populated vented model used by every test.
static BoxModel makeModel() {
    BoxModel m;
    m.encType = BoxModel::EncType::Vented;
    m.fs = 30.0; m.Qms = 4.0; m.Qes = 0.4; m.Qts = 0.36;
    m.Re = 6.0;  m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    m.volumeL = 40.0; m.fb = 32.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 75.0; m.numPorts = 1;
    m.portFlare = 0; m.numDrivers = 1;
    m.wiringMode = BoxModel::WiringMode::Series;
    return m;
}

static const std::vector<double> kFreqs = {20, 25, 32, 40, 60, 100, 1000};

// A 4th-order bandpass has ONE port, on its front chamber. The Port tab edits
// it through the main port* controls, so those fields describe it.
static BoxModel makeBP4() {
    BoxModel m = makeModel();
    m.encType = BoxModel::EncType::Bandpass4;
    m.volumeL = 30.0;                                   // rear sealed
    m.volumeFront_L = 40.0; m.fbFront = 60.0; m.QLFront = 7.0;
    m.portShape = 0; m.portWidth_mm = 100.0; m.numPorts = 1; m.portFlare = 0;
    return m;
}
// 6th order: main port* = the rear chamber's port, portFront* = the front's.
static BoxModel makeBP6() {
    BoxModel m = makeBP4();
    m.encType = BoxModel::EncType::Bandpass6;
    m.fb = 35.0; m.QL = 7.0;                            // rear vented
    m.portShape = 0; m.portWidth_mm = 80.0; m.numPorts = 1; m.portFlare = 0;
    m.portFrontShape = 0; m.portFrontWidth_mm = 100.0; m.numPortsFront = 1; m.portFrontFlare = 0;
    return m;
}
static const std::vector<double> kBPFreqs = {25, 40, 60, 80, 120};

int main() {
    using namespace pp;
    BoxModel m = makeModel();

    // spl = portedSplRaw = raw far-field proxy ω·|Ua| (linear, NOT dB); Z = |Zin| [ohm].
    struct Golden { double f, spl, Z; };
    const std::vector<Golden> golden = {
        {   20, 0.1196436595, 29.32942691 },
        {   25, 0.2944007142, 14.43456184 },
        {   32, 0.7195503445,  8.273506682},
        {   40, 0.9105795037, 15.00972248 },
        {   60, 0.7963812178, 15.78208455 },
        {  100, 0.7473100746,  7.876039923},
        { 1000, 0.7334199631,  6.015052579},
    };
    // Golden now evaluated at the linear limit (power -> 0):
    for (auto &g : golden) {
        const double spl = portedSplRaw(m, g.f, 1e-12);
        const double Z   = portedImpedance(m, g.f, 1e-12);
        char msgSpl[64], msgZ[64];
        std::snprintf(msgSpl, sizeof(msgSpl), "golden SPL @ %.0f Hz (power->0)", g.f);
        std::snprintf(msgZ,   sizeof(msgZ),   "golden Z   @ %.0f Hz (power->0)", g.f);
        check(std::abs(spl - g.spl) <= 1e-6 * std::max(std::abs(g.spl), 1e-12), msgSpl);
        check(std::abs(Z   - g.Z)   <= 1e-6 * std::max(std::abs(g.Z),   1e-12), msgZ);
    }
    // Convergence: solve returns finite u across the sweep at high power.
    for (double f : kFreqs) {
        const double u = portAirVelocity(m, f, 1000.0);
        check(std::isfinite(u) && u >= 0.0, "portedSolve converges to finite u");
    }

    // Small-port / high-power convergence: the returned u must actually satisfy the
    // fixed-point equation u = |port(Rp(u))|·sqrt(power·Zin)/(N·Ap), not just be the
    // arbitrary value left after the iteration cap. Verify the residual is small.
    {
        BoxModel sp = makeModel();
        sp.portWidth_mm = 20.0;          // small round port — provokes divergence
        const double power = 1000.0, f = sp.fb;
        const auto   s  = pp::portedSolve(sp, f, power);
        const double Ap = std::max(pp::portArea_m2(sp), 1e-9);
        const int    N  = std::max(1, sp.numPorts);
        const auto   c  = pp::portCore(sp, f, pp::portZ(sp, f, s.u));
        const double V  = std::sqrt(power * c.Zin);
        const double u_check = std::abs(c.port) * V / (N * Ap);
        check(std::isfinite(s.u) && s.u >= 0.0, "small-port solve returns finite u");
        check(std::abs(u_check - s.u) <= 1e-2 * std::max(s.u, 1.0),
              "small-port high-power solve converges (fixed-point residual small)");
    }

    // Compression: at high power the port-region output gains less than the
    // small-signal case (normalised to 1 kHz, where the cone dominates).
    {
        auto gainAtFb = [&](double power) {
            const double ref = portedSplRaw(m, 1000.0, power);
            return 20.0 * std::log10(portedSplRaw(m, m.fb, power) / ref);
        };
        const double lowP  = gainAtFb(1e-3);
        const double highP = gainAtFb(2000.0);
        check(highP <= lowP + 1e-6, "port-region gain compresses at high power");
        check(lowP - highP > 0.1,   "compression is non-trivial (>0.1 dB)");
    }
    // Saddle fill: the impedance minimum between the two ported peaks rises with power.
    {
        auto saddleZ = [&](double power) {
            double zmin = 1e9;
            for (double f = m.fb*0.7; f <= m.fb*1.4; f += 0.5)
                zmin = std::min(zmin, portedImpedance(m, f, power));
            return zmin;
        };
        check(saddleZ(2000.0) >= saddleZ(1e-3) - 1e-6, "impedance saddle fills with power");
    }
    // Flare ranking: straight ports lose more (lower gain at fb) than flared.
    {
        BoxModel straight = m; straight.portFlare = 0;
        BoxModel flared   = m; flared.portFlare   = 2;
        auto relGain = [](const BoxModel &mm, double power) {
            return 20.0*std::log10(pp::portedSplRaw(mm, mm.fb, power)
                                 / pp::portedSplRaw(mm, 1000.0, power));
        };
        check(relGain(flared, 2000.0) >= relGain(straight, 2000.0) - 1e-6,
              "flared port compresses less than straight");
    }
    // Chuffing limit rises with flare (sharp 17 < one-end 22 < both-ends 28).
    {
        check(chuffLimit(0) == 17.0, "chuffLimit(straight) == 17 m/s");
        check(chuffLimit(1) == 22.0, "chuffLimit(one-end flared) == 22 m/s");
        check(chuffLimit(2) == 28.0, "chuffLimit(both-ends flared) == 28 m/s");
        check(chuffLimit(2) > chuffLimit(0), "flared chuffing limit exceeds sharp");
    }

    // Which ends of a port are flared.
    {
        check(!portgeo::flaredOuter(0) && portgeo::flaredOuter(1) && portgeo::flaredOuter(2),
              "flaredOuter: flares for one-end and both-ends");
        check(!portgeo::flaredInner(0) && !portgeo::flaredInner(1) && portgeo::flaredInner(2),
              "flaredInner: inner flares only for both-ends");
    }

    // portFrontArea_m2: front-port area from the portFront* fields.
    {
        BoxModel fr;  fr.portFrontShape = 0; fr.portFrontWidth_mm = 100.0;   // round Ø100mm
        const double aRound = pp::PI * 0.05 * 0.05;                          // π r², r=0.05 m
        check(std::abs(pp::portFrontArea_m2(fr) - aRound) <= 1e-12, "front round area = πr²");
        BoxModel frr; frr.portFrontShape = 1; frr.portFrontWidth_mm = 80.0; frr.portFrontHeight_mm = 50.0;
        check(std::abs(pp::portFrontArea_m2(frr) - (0.08 * 0.05)) <= 1e-12, "front rect area = w·h");
    }

    // Bandpass golden: power=0 (linear limit) must equal the pre-rewrite linear model.
    struct BPGolden { const char *kind; double f, spl, Z; };
    const std::vector<BPGolden> bpGolden = {
        {"BP4", 25, /*spl*/0.2581972151, /*Z*/11.45103385}, {"BP4", 40, 0.6766645385, 31.47770956}, {"BP4", 60, 1.965624925, 10.03944402}, {"BP4", 80, 0.8888582925, 13.01865426}, {"BP4", 120, 0.243480655, 7.441158685},
        {"BP6", 25, /*spl*/0.1579857001, /*Z*/13.88499792}, {"BP6", 40, 1.06044503, 10.29991499}, {"BP6", 60, 1.948257759, 10.07235777}, {"BP6", 80, 0.7327091872, 13.82830906}, {"BP6", 120, 0.1762961827, 7.46249356},
    };
    for (auto &g : bpGolden) {
        BoxModel bm = (std::string(g.kind) == "BP6") ? makeBP6() : makeBP4();
        const double spl = pp::bandpassSplRaw(bm, g.f, 0.0);     // power=0 -> linear
        const double Z   = pp::bandpassImpedance(bm, g.f, 0.0);
        char ms[80], mz[80];
        std::snprintf(ms, sizeof ms, "%s golden SPL @ %.0f Hz (power=0==linear)", g.kind, g.f);
        std::snprintf(mz, sizeof mz, "%s golden Z   @ %.0f Hz (power=0==linear)", g.kind, g.f);
        check(std::abs(spl - g.spl) <= 1e-6 * std::max(std::abs(g.spl), 1e-12), ms);
        check(std::abs(Z   - g.Z)   <= 1e-6 * std::max(std::abs(g.Z),   1e-12), mz);
    }

    // Velocity-aware bandpass: power-aware fixed-point convergence + flare ranking.
    {
        BoxModel bp6 = makeBP6();
        for (double f : kBPFreqs) {
            const auto s = pp::bandpassSolve(bp6, f, 500.0);
            check(std::isfinite(s.uFront) && s.uFront >= 0.0, "BP6 uFront finite");
            check(std::isfinite(s.uRear)  && s.uRear  >= 0.0, "BP6 uRear finite");
        }
        // BP4 rear chamber is sealed -> no rear port -> uRear == 0.
        BoxModel bp4 = makeBP4();
        const auto s4 = pp::bandpassSolve(bp4, bp4.fbFront, 500.0);
        check(s4.uRear == 0.0, "BP4 uRear == 0 (rear sealed)");
        check(std::isfinite(s4.uFront) && s4.uFront > 0.0, "BP4 uFront > 0");
        // power=0 -> velocities zero (linear limit, no drive).
        const auto s0 = pp::bandpassSolve(bp6, bp6.fbFront, 0.0);
        check(s0.uFront == 0.0 && s0.uRear == 0.0, "BP6 power=0 -> zero velocity");
        // Flare ranking: flared front port has lower turbulent resistance -> lower port
        // impedance -> higher port flow -> higher velocity than sharp at the same power.
        BoxModel sharp = makeBP6();  sharp.portFrontFlare = 0;
        BoxModel flared = makeBP6(); flared.portFrontFlare = 2;
        const double us = pp::bandpassSolve(sharp,  sharp.fbFront,  2000.0).uFront;
        const double uf = pp::bandpassSolve(flared, flared.fbFront, 2000.0).uFront;
        check(uf >= us - 1e-9, "flared front port velocity >= sharp at high power");
    }

    // Maximally-flat BP4 alignment: rear pinned at Qbc=1/√2, symmetric front
    // (Vf=Vr), front tuning refined for the flattest passband. A single-reflex
    // BP4 has inherent passband ripple, so "flat" here means ~1.5-1.7 dB for this
    // driver (much flatter than an arbitrary box, not as flat as a sealed B2).
    {
        BoxModel d = makeBP4();
        d.Vas_L = 50.0;                       // makeModel() leaves Vas unset
        const pp::BP4FlatResult r = pp::bp4MaxFlat(d);
        check(r.ok, "BP4 max-flat: ok for Qts < 0.707");

        // Rear volume must satisfy the Butterworth sealed anchor Qbc = 1/√2.
        constexpr double Qbc = 0.70710678;
        const double alphaR = (Qbc / d.Qts) * (Qbc / d.Qts) - 1.0;
        const double VrExpect = d.Vas_L / alphaR;
        const double Fc = d.fs * (Qbc / d.Qts);
        check(std::abs(r.Vr_L - VrExpect) <= 1e-6 * VrExpect,
              "BP4 max-flat: rear volume matches Qbc=0.707 anchor");
        check(std::abs(r.Vf_L - r.Vr_L) <= 1e-9, "BP4 max-flat: symmetric chambers (Vf=Vr)");

        BoxModel t = d;
        t.volumeL = r.Vr_L; t.volumeFront_L = r.Vf_L; t.fbFront = r.fbFront;
        const pp::BPResponse p = pp::bandpassResponse(t);
        const double bw = p.f3High / p.f3Low;
        const double f0 = std::sqrt(p.f3Low * p.f3High);
        std::printf("     BP4 flat: Vr=%.1f L Vf=%.1f L fb=%.1f Hz | "
                    "f3=%.1f-%.1f Hz bw=%.2f ripple=%.3f dB (Fc=%.1f f0/Fc=%.2f)\n",
                    r.Vr_L, r.Vf_L, r.fbFront, p.f3Low, p.f3High, bw, p.rippleDb, Fc, f0/Fc);
        check(p.valid, "BP4 max-flat: passband is valid");
        check(p.rippleDb < 1.8, "BP4 max-flat: interior ripple < 1.8 dB");
        check(p.f3Low < Fc && Fc < p.f3High, "BP4 max-flat: passband brackets Fc");
        check(bw > 1.5 && bw < 3.0, "BP4 max-flat: controlled (~octave) bandwidth");

        // Out-of-range Qts must be rejected.
        BoxModel hi = d; hi.Qts = 0.9;
        check(!pp::bp4MaxFlat(hi).ok, "BP4 max-flat: rejects Qts >= 0.707");
    }

    // Maximally-flat BP6 alignment: dual-reflex (both vented), symmetric volumes,
    // rear port tuned low + front high for the flattest controlled passband. The
    // extra DOF lets BP6 beat BP4 on flatness (~1.2 dB here vs ~1.6 dB).
    {
        BoxModel d = makeBP6();
        d.Vas_L = 50.0;
        const pp::BP6FlatResult r = pp::bp6MaxFlat(d);
        check(r.ok, "BP6 max-flat: ok for Qts < 0.707");

        constexpr double Qbc = 0.70710678;
        const double alphaR = (Qbc / d.Qts) * (Qbc / d.Qts) - 1.0;
        const double VrExpect = d.Vas_L / alphaR;
        const double Fc = d.fs * (Qbc / d.Qts);
        check(std::abs(r.Vr_L - VrExpect) <= 1e-6 * VrExpect,
              "BP6 max-flat: rear volume matches Qbc=0.707 anchor");
        check(std::abs(r.Vf_L - r.Vr_L) <= 1e-9, "BP6 max-flat: symmetric chambers (Vf=Vr)");
        check(r.fbRear < r.fbFront, "BP6 max-flat: rear tuned below front (dual-reflex)");

        BoxModel t = d;
        t.volumeL = r.Vr_L; t.fb = r.fbRear; t.volumeFront_L = r.Vf_L; t.fbFront = r.fbFront;
        const pp::BPResponse p = pp::bandpassResponse(t);
        const double bw = p.f3High / p.f3Low;
        const double f0 = std::sqrt(p.f3Low * p.f3High);
        std::printf("     BP6 flat: Vr=%.1f L fbR=%.1f Hz Vf=%.1f L fbF=%.1f Hz | "
                    "f3=%.1f-%.1f Hz bw=%.2f ripple=%.3f dB (Fc=%.1f f0/Fc=%.2f)\n",
                    r.Vr_L, r.fbRear, r.Vf_L, r.fbFront, p.f3Low, p.f3High, bw,
                    p.rippleDb, Fc, f0 / Fc);
        check(p.valid, "BP6 max-flat: passband is valid");
        check(p.rippleDb < 1.5, "BP6 max-flat: interior ripple < 1.5 dB");
        check(p.f3Low < Fc && Fc < p.f3High, "BP6 max-flat: passband brackets Fc");
        check(bw > 1.5 && bw < 3.0, "BP6 max-flat: controlled (~octave) bandwidth");

        BoxModel hi = d; hi.Qts = 0.9;
        check(!pp::bp6MaxFlat(hi).ok, "BP6 max-flat: rejects Qts >= 0.707");
    }

    // ── Separate wiring: one amp channel per driver ───────────────────────
    // Every driver sits across its own amp, so N of them in N× the enclosure
    // are exactly N independent copies of the single-driver system: the same
    // cone motion per volt, and each amp sees the single-driver impedance.
    // Electrically that is the parallel case — only the impedance one amp
    // sees differs (N× the parallel combination).
    {
        using WM = BoxModel::WiringMode;
        auto doubled = [](BoxModel b, WM wm) {       // 2 drivers, 2x the enclosure
            b.numDrivers = 2; b.wiringMode = wm;
            b.volumeL *= 2;       b.numPorts *= 2;
            b.volumeFront_L *= 2; b.numPortsFront *= 2;
            return b;
        };
        struct Sol { double cone, Zin; };
        auto solve = [](const BoxModel &b, double f) -> Sol {      // small signal, per volt
            if (b.encType == BoxModel::EncType::Vented) {
                const auto s = portedSolve(b, f, 0.0);
                return { std::abs(s.cone), s.Zin };
            }
            const auto s = bandpassSolve(b, f, 0.0);
            return { std::abs(s.cone), s.Zin };
        };
        struct Case { const char *name; BoxModel one; };
        const Case cases[] = { {"vented", makeModel()}, {"BP4", makeBP4()}, {"BP6", makeBP6()} };
        for (const Case &c : cases) {
            bool coneOk = true, zOk = true, parConeOk = true, parZOk = true;
            for (double f : {20.0, 25.0, 32.0, 40.0, 60.0, 100.0}) {
                const Sol one = solve(c.one, f);
                const Sol sep = solve(doubled(c.one, WM::Separate), f);
                const Sol par = solve(doubled(c.one, WM::Parallel), f);
                // cone = (N·Sd)·v, so half of it is ONE cone's volume velocity.
                if (std::fabs(sep.cone / 2.0 - one.cone) > 1e-9 * one.cone) coneOk = false;
                if (std::fabs(sep.Zin - one.Zin) > 1e-9 * one.Zin)         zOk = false;
                if (std::fabs(sep.cone - par.cone) > 1e-9 * par.cone)      parConeOk = false;
                if (std::fabs(sep.Zin - 2.0 * par.Zin) > 1e-9 * par.Zin)   parZOk = false;
            }
            char msg[112];
            std::snprintf(msg, sizeof(msg), "separate %s: each cone moves like the lone driver per volt", c.name);
            check(coneOk, msg);
            std::snprintf(msg, sizeof(msg), "separate %s: each amp sees the single-driver impedance", c.name);
            check(zOk, msg);
            std::snprintf(msg, sizeof(msg), "separate %s: same motion per volt as parallel wiring", c.name);
            check(parConeOk, msg);
            std::snprintf(msg, sizeof(msg), "separate %s: impedance is N x the parallel combination", c.name);
            check(parZOk, msg);
        }

        // `power` is the TOTAL into the system. Each driver takes P/N whatever
        // the wiring, so the physical state — port velocity, and with it the
        // port compression — must agree between series, parallel and separate.
        bool ventOk = true, bpOk = true;
        for (double P : {1.0, 100.0})
            for (double f : {25.0, 32.0, 45.0}) {
                const double uS = portAirVelocity(doubled(makeModel(), WM::Series),   f, P);
                const double uP = portAirVelocity(doubled(makeModel(), WM::Parallel), f, P);
                const double uX = portAirVelocity(doubled(makeModel(), WM::Separate), f, P);
                if (!(uS > 0.0) || std::fabs(uP - uS) > 2e-3 * uS
                                || std::fabs(uX - uS) > 2e-3 * uS) ventOk = false;
                const double bS = bandpassPortVelocity(doubled(makeBP6(), WM::Series),   f, P, true);
                const double bP = bandpassPortVelocity(doubled(makeBP6(), WM::Parallel), f, P, true);
                const double bX = bandpassPortVelocity(doubled(makeBP6(), WM::Separate), f, P, true);
                if (!(bS > 0.0) || std::fabs(bP - bS) > 2e-3 * bS
                                || std::fabs(bX - bS) > 2e-3 * bS) bpOk = false;
            }
        check(ventOk, "vented: port velocity at equal total power is wiring-independent");
        check(bpOk,   "BP6: port velocity at equal total power is wiring-independent");

        // The response SHAPE does not depend on how the coils are wired.
        bool shapeOk = true;
        const BoxModel ser = doubled(makeModel(), WM::Series);
        const BoxModel sep = doubled(makeModel(), WM::Separate);
        const double rS = portedSplRaw(ser, 1000.0, 0.0), rX = portedSplRaw(sep, 1000.0, 0.0);
        for (double f : {20.0, 25.0, 32.0, 40.0, 60.0, 100.0}) {
            const double a = portedSplRaw(ser, f, 0.0) / rS;
            const double b = portedSplRaw(sep, f, 0.0) / rX;
            if (std::fabs(a - b) > 1e-9 * a) shapeOk = false;
        }
        check(shapeOk, "vented: separate wiring has the same response shape as series");
    }

    // ── Port compression with several ports ───────────────────────────────
    // N identical ports in parallel share the pressure drop ½ρK·u² while the
    // volume velocity is N·Ap·u, so their combined turbulent resistance is the
    // single-port value / N. In this model (viscous loss comes from QL, there
    // is no perimeter term) N ports are therefore EXACTLY one port of N× the
    // area — at every drive level, not just small signal.
    {
        auto relDiff = [](double a, double b) { return std::fabs(a - b) / std::max(std::fabs(b), 1e-30); };

        // The loss term itself: N ports = single port / N = one port of N x the area.
        check(relDiff(portTurbR(12.0, 0.004, 0, 3), portTurbR(12.0, 0.004, 0) / 3.0) < 1e-12,
              "portTurbR: N ports in parallel have 1/N the single-port resistance");
        check(relDiff(portTurbR(12.0, 0.004, 1, 2), portTurbR(12.0, 0.008, 1)) < 1e-12,
              "portTurbR: N ports equal one port of N times the area");
        check(portTurbR(12.0, 0.004, 0, 0) == portTurbR(12.0, 0.004, 0, 1),
              "portTurbR: a port count below 1 is treated as 1");

        // Vented, round: 2 × Ø75 ≡ 1 × Ø(75·√2).  Rectangular: 3 × 60×40 ≡ 1 × 180×40.
        BoxModel two = makeModel(); two.numPorts = 2;
        BoxModel fat = makeModel(); fat.portWidth_mm = 75.0 * std::sqrt(2.0);
        BoxModel three = makeModel(); three.portShape = 1;
        three.portWidth_mm = 60.0; three.portHeight_mm = 40.0; three.numPorts = 3;
        BoxModel slot = three; slot.portWidth_mm = 180.0; slot.numPorts = 1;
        bool roundOk = true, rectOk = true;
        double worst = 0.0;
        for (double P : {1.0, 50.0, 200.0})
            for (double f : {22.0, 32.0, 45.0}) {
                const auto a = portedSolve(two, f, P),   b = portedSolve(fat, f, P);
                const double d = std::max({ relDiff(a.u, b.u), relDiff(std::abs(a.cone), std::abs(b.cone)),
                                            relDiff(std::abs(a.port), std::abs(b.port)), relDiff(a.Zin, b.Zin) });
                worst = std::max(worst, d);
                if (d > 1e-6) roundOk = false;
                const auto c = portedSolve(three, f, P), e = portedSolve(slot, f, P);
                if (std::max({ relDiff(c.u, e.u), relDiff(std::abs(c.cone), std::abs(e.cone)),
                               relDiff(c.Zin, e.Zin) }) > 1e-6) rectOk = false;
            }
        std::printf("     2 ports vs 1 port of equal area: worst relative difference %.3g\n", worst);
        check(roundOk, "vented: 2 round ports compress exactly like 1 port of twice the area");
        check(rectOk,  "vented: 3 slot ports compress exactly like 1 slot of three times the area");

        // A system doubled in every respect (2 drivers, 2x box, 2 ports) at the
        // same power per driver is two copies of the single one.
        BoxModel one = makeModel();
        BoxModel dbl = makeModel(); dbl.numDrivers = 2; dbl.volumeL *= 2; dbl.numPorts = 2;
        bool dblOk = true;
        for (double P : {50.0, 200.0})
            for (double f : {22.0, 32.0, 45.0}) {
                const double u1 = portAirVelocity(one, f, P), u2 = portAirVelocity(dbl, f, 2.0 * P);
                if (relDiff(u2, u1) > 1e-3) dblOk = false;
            }
        std::printf("     32 Hz, 200 W/driver: port velocity 1 driver/1 port = %.3f m/s, 2 drivers/2 ports = %.3f m/s\n",
                    portAirVelocity(one, 32.0, 200.0), portAirVelocity(dbl, 32.0, 400.0));
        check(dblOk, "vented: doubled system (2 drivers, 2 ports) keeps the single system's port velocity");

        // Bandpass: the same holds for each chamber's ports independently.
        auto bpSame = [&](const BoxModel &a, const BoxModel &b) {
            for (double P : {1.0, 100.0})
                for (double f : {30.0, 45.0, 60.0, 80.0}) {
                    const auto x = bandpassSolve(a, f, P), y = bandpassSolve(b, f, P);
                    if (std::max({ relDiff(x.uFront, y.uFront), relDiff(std::abs(x.cone), std::abs(y.cone)),
                                   relDiff(x.Zin, y.Zin),
                                   y.uRear > 0.0 ? relDiff(x.uRear, y.uRear) : 0.0 }) > 1e-6)
                        return false;
                }
            return true;
        };
        BoxModel b4two = makeBP4(); b4two.numPorts = 2;
        BoxModel b4fat = makeBP4(); b4fat.portWidth_mm *= std::sqrt(2.0);
        check(bpSame(b4two, b4fat), "BP4: 2 ports compress like 1 port of twice the area");
        BoxModel b6twoF = makeBP6(); b6twoF.numPortsFront = 2;
        BoxModel b6fatF = makeBP6(); b6fatF.portFrontWidth_mm *= std::sqrt(2.0);
        check(bpSame(b6twoF, b6fatF), "BP6: 2 front ports compress like 1 port of twice the area");
        BoxModel b6twoR = makeBP6(); b6twoR.numPorts = 2;
        BoxModel b6fatR = makeBP6(); b6fatR.portWidth_mm *= std::sqrt(2.0);
        check(bpSame(b6twoR, b6fatR), "BP6: 2 rear ports compress like 1 port of twice the area");
    }

    // ── 4th-order bandpass: the simulation uses the Port tab's port ──────
    // The Port tab shows a BP4's single port through the main port* controls
    // and sizes its length from them. The solver used to read the separate
    // portFront* fields, which a BP4 cannot edit, so port speed, compression
    // and the chuffing limit ignored what the user had entered.
    {
        const double f = 60.0;                     // at the front tuning
        auto relDiff = [](double a, double b) { return std::fabs(a - b) / std::max(std::fabs(b), 1e-30); };
        auto u = [&](const BoxModel &b, double P) { return bandpassPortVelocity(b, f, P, true); };
        auto same = [&](const BoxModel &a, const BoxModel &b) {
            for (double P : {1.0, 200.0})
                for (double fr : {40.0, 60.0, 80.0}) {
                    const auto x = bandpassSolve(a, fr, P), y = bandpassSolve(b, fr, P);
                    if (std::max({ relDiff(x.uFront, y.uFront), relDiff(x.Zin, y.Zin),
                                   relDiff(std::abs(x.cone), std::abs(y.cone)),
                                   relDiff(std::abs(x.frontPort), std::abs(y.frontPort)) }) > 1e-9)
                        return false;
                }
            return true;
        };
        const BoxModel base = makeBP4();           // Ø100, 1 port, straight

        BoxModel narrow = base; narrow.portWidth_mm = 50.0;   // a quarter of the area
        std::printf("     BP4 port speed at 200 W: 100 mm port %.2f m/s, 50 mm port %.2f m/s\n",
                    u(base, 200.0), u(narrow, 200.0));
        check(u(narrow, 200.0) > 1.5 * u(base, 200.0),
              "BP4: a narrower port on the Port tab runs faster");
        // Same volume velocity through a quarter of the area: 4x the speed, a
        // little under once the narrow port starts to compress (3.82 here).
        const double lowRatio = u(narrow, 0.01) / u(base, 0.01);
        check(lowRatio > 3.5 && lowRatio < 4.0,
              "BP4: at low power, port speed scales with 1/area of the Port tab's port");

        BoxModel decoy = base;                     // fields a BP4 cannot edit
        decoy.portFrontShape = 1; decoy.portFrontWidth_mm = 30.0; decoy.portFrontHeight_mm = 20.0;
        decoy.numPortsFront = 4;  decoy.portFrontFlare = 2;
        check(same(base, decoy), "BP4: the 6th-order front-port fields change nothing");

        BoxModel slot = base; slot.portShape = 1;  // same area as the 100 mm round port
        slot.portWidth_mm = 200.0; slot.portHeight_mm = pp::PI * 50.0 * 50.0 / 200.0;
        check(same(base, slot), "BP4: an equal-area slot port behaves like the round one");

        BoxModel flared = base; flared.portFlare = 2;
        check(u(flared, 2000.0) > u(base, 2000.0) * 1.001,
              "BP4: flaring the Port tab's port lowers its compression");

        BoxModel none = base; none.portWidth_mm = 0.0;
        check(hasBandpassPortVelocityData(base, true) && !hasBandpassPortVelocityData(none, true),
              "BP4: port-speed data follows the Port tab's port");

        // The port the diagram draws and the Port tab sizes IS the simulated one.
        BoxModel odd = base; odd.portShape = 1; odd.portWidth_mm = 180.0; odd.portHeight_mm = 35.0;
        odd.numPorts = 3; odd.portFlare = 1;
        const auto sim4 = frontChamberPort(odd);
        const auto geo4 = portgeo::mainPort(odd);
        check(relDiff(sim4.area_m2, portgeo::area_m2(geo4)) < 1e-12 && sim4.count == geo4.count
              && sim4.flare == geo4.flare && relDiff(geo4.fb, odd.fbFront) < 1e-12,
              "BP4: simulated port == the Port tab / diagram port");
        BoxModel six = makeBP6(); six.portFrontShape = 1; six.portFrontWidth_mm = 150.0;
        six.portFrontHeight_mm = 40.0; six.numPortsFront = 2; six.portFrontFlare = 2;
        const auto sim6 = frontChamberPort(six);
        const auto geo6 = portgeo::frontPort(six);
        check(relDiff(sim6.area_m2, portgeo::area_m2(geo6)) < 1e-12 && sim6.count == geo6.count
              && sim6.flare == geo6.flare,
              "BP6: simulated front port == the Port tab / diagram front port");
        BoxModel sixDecoy = six; sixDecoy.portWidth_mm = 80.0 * 1.5;      // rear port only
        check(relDiff(frontChamberPort(sixDecoy).area_m2, sim6.area_m2) < 1e-12,
              "BP6: the rear port's size does not leak into the front port");
    }

    return g_failures == 0 ? 0 : 1;
}
